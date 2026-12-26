#include "test_framework.h"
#include <core/platform_thread.h>
#include <network/break_online_aspect_replication.h>

#include <stdint.h>
#include <string.h>

#define SINK_MAX_RECORDS 64u
#define SINK_MAX_FRAGMENT 512u

typedef struct RecordedFragment {
    u64 connection;
    BreakReplicationFragment meta;
    u8 bytes[SINK_MAX_FRAGMENT];
} RecordedFragment;

typedef struct SendSink {
    RecordedFragment records[SINK_MAX_RECORDS];
    usize count;
    u64 fail_connection;
    u32 failures;
    u32 calls;
    u32 fail_at_call;
    u32 fail_after_record_call;
} SendSink;

static BreakRuntimeError record_send(void *user, u64 connection,
                                     const BreakReplicationFragment *fragment)
{
    SendSink *sink = (SendSink *)user;
    RecordedFragment *record;
    sink->calls++;
    if (sink->fail_at_call != 0u && sink->calls == sink->fail_at_call) {
        sink->failures++;
        return BREAK_RUNTIME_OVERLOAD;
    }
    if (sink->fail_connection == connection) {
        sink->fail_connection = 0u;
        sink->failures++;
        return BREAK_RUNTIME_OVERLOAD;
    }
    if (sink->count == SINK_MAX_RECORDS || fragment->size > SINK_MAX_FRAGMENT) {
        return BREAK_RUNTIME_OVERLOAD;
    }
    record = &sink->records[sink->count++];
    record->connection = connection;
    record->meta = *fragment;
    record->meta.data = record->bytes;
    memcpy(record->bytes, fragment->data, fragment->size);
    if (sink->fail_after_record_call != 0u &&
        sink->calls == sink->fail_after_record_call) {
        sink->failures++;
        return BREAK_RUNTIME_OVERLOAD;
    }
    return BREAK_RUNTIME_OK;
}

static void sink_reset(SendSink *sink)
{
    sink->count = 0u;
}

typedef struct ReplFixture {
    BreakAspectStore *store;
    BreakAspectStore *remote_a;
    BreakAspectStore *remote_b;
    BreakSpatialIndex *index;
    BreakAspectReplication *replication;
    SendSink sink;
} ReplFixture;

static bool register_schemas(BreakAspectStore *store)
{
    const BreakAspectSchema health = {2u, 1u, BREAK_ASPECT_U32, 4u};
    const BreakAspectSchema blob = {3u, 1u, BREAK_ASPECT_BYTES, 220u};
    return break_aspect_schema_register(store, &health) == BREAK_RUNTIME_OK &&
           break_aspect_schema_register(store, &blob) == BREAK_RUNTIME_OK;
}

static BreakAspectStore *make_aspect_store(bool persistent_identity)
{
    BreakAspectStoreConfig config = {4u, 224u, 512u, persistent_identity};
    BreakAspectStore *store = NULL;
    if (break_aspect_store_create(&config, &store) != BREAK_RUNTIME_OK) return NULL;
    if (!register_schemas(store)) {
        break_aspect_store_destroy(store);
        return NULL;
    }
    return store;
}

static bool fixture_init_mode(ReplFixture *fixture, bool persistent_identity)
{
    BreakAspectReplicationConfig config;
    memset(fixture, 0, sizeof(*fixture));
    fixture->store = make_aspect_store(persistent_identity);
    fixture->remote_a = make_aspect_store(persistent_identity);
    fixture->remote_b = make_aspect_store(persistent_identity);
    fixture->index = break_spatial_index_create(10.0f);
    if (!fixture->store || !fixture->remote_a || !fixture->remote_b || !fixture->index) {
        return false;
    }
    memset(&config, 0, sizeof(config));
    config.max_connections = 2u;
    config.max_objects = 4u;
    config.max_packet_bytes = 512u;
    config.max_fragments = 16u;
    config.send = record_send;
    config.send_user = &fixture->sink;
    return break_aspect_replication_create(&config, fixture->store, fixture->index,
                                           &fixture->replication) == BREAK_RUNTIME_OK;
}

static bool fixture_init(ReplFixture *fixture)
{
    return fixture_init_mode(fixture, false);
}

static void fixture_dispose(ReplFixture *fixture)
{
    break_aspect_replication_destroy(fixture->replication);
    break_spatial_index_destroy(fixture->index);
    break_aspect_store_destroy(fixture->remote_b);
    break_aspect_store_destroy(fixture->remote_a);
    break_aspect_store_destroy(fixture->store);
}

static BreakOnlineHandle register_object(ReplFixture *fixture, u32 priority, u32 flags)
{
    BreakReplicationObject desc;
    BreakOnlineHandle handle = {UINT32_MAX, UINT32_MAX};
    memset(&desc, 0, sizeof(desc));
    desc.priority = priority;
    desc.flags = flags;
    if (break_aspect_object_register(fixture->replication, &desc, &handle) != BREAK_RUNTIME_OK) {
        handle.index = UINT32_MAX;
    }
    return handle;
}

static bool adopt_remote(BreakAspectStore *remote, BreakOnlineHandle handle)
{
    return break_aspect_object_adopt(remote, handle) == BREAK_RUNTIME_OK;
}

static bool consume_one_packet_expect(SendSink *sink, u64 connection, usize *offset,
                                      BreakAspectStore *remote, u8 *out_kind,
                                      BreakRuntimeError expected)
{
    BreakReplicationReassembler *reassembler;
    BreakReplicationReassemblyResult result = BREAK_REPLICATION_REASSEMBLY_INCOMPLETE;
    u64 delta_id;
    u8 *packet = NULL;
    usize packet_size = 0u;
    u8 kind = 0u;
    bool ok = false;
    if (*offset >= sink->count || sink->records[*offset].connection != connection) return false;
    delta_id = sink->records[*offset].meta.delta_id;
    reassembler = break_replication_reassembler_create(sink->records[*offset].meta.base_id);
    if (!reassembler) return false;
    while (*offset < sink->count && sink->records[*offset].connection == connection &&
           sink->records[*offset].meta.delta_id == delta_id) {
        result = break_replication_reassembler_push(reassembler,
            &sink->records[*offset].meta, &packet, &packet_size);
        ++*offset;
        if (result == BREAK_REPLICATION_REASSEMBLY_COMPLETE) break;
        if (result != BREAK_REPLICATION_REASSEMBLY_INCOMPLETE) {
            break_replication_reassembler_destroy(reassembler);
            return false;
        }
    }
    if (result == BREAK_REPLICATION_REASSEMBLY_COMPLETE && packet_size > 22u) {
        usize position = packet_size >= 4u && memcmp(packet, "BRA2", 4u) == 0 ? 28u : 20u;
        u8 byte;
        do {
            if (position >= packet_size) goto done;
            byte = packet[position++];
        } while (byte & 0x80u);
        if (position >= packet_size) goto done;
        kind = packet[position];
        ok = break_aspect_apply(remote, packet, packet_size) == expected;
        if (out_kind) *out_kind = kind;
    }
done:
    break_replication_reassembly_free(packet);
    break_replication_reassembler_destroy(reassembler);
    return ok;
}

static bool consume_one_packet(SendSink *sink, u64 connection, usize *offset,
                               BreakAspectStore *remote, u8 *out_kind)
{
    return consume_one_packet_expect(sink, connection, offset, remote, out_kind,
                                     BREAK_RUNTIME_OK);
}

static bool consume_all(SendSink *sink, u64 connection, BreakAspectStore *remote)
{
    usize offset = 0u;
    while (offset < sink->count) {
        if (sink->records[offset].connection != connection) {
            ++offset;
            continue;
        }
        if (!consume_one_packet(sink, connection, &offset, remote, NULL)) return false;
    }
    return true;
}

static bool prepare_pending_leave(ReplFixture *fixture, BreakOnlineHandle *object,
                                  BreakAoIScope *scope, BreakAoIResult *aoi)
{
    BreakWitness witness;
    BreakAoIEntityId id;
    if (!fixture_init(fixture)) return false;
    *object = register_object(fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    if (object->index == UINT32_MAX || !adopt_remote(fixture->remote_a, *object) ||
        break_aspect_replication_set_u32(fixture->replication, *object, 2u, 1u) != BREAK_RUNTIME_OK ||
        break_aspect_connection_open(fixture->replication, 1u, 1024u, 32u) != BREAK_RUNTIME_OK) {
        return false;
    }
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    if (!break_aoi_compute(fixture->index, &witness, 1u, NULL, aoi) ||
        break_aspect_replication_sync(fixture->replication, 1u, aoi, 1024u) != BREAK_RUNTIME_OK ||
        !consume_all(&fixture->sink, 1u, fixture->remote_a)) return false;
    sink_reset(&fixture->sink);
    id = break_aspect_aoi_id(*object);
    if (!break_aoi_scope_assign(scope, &id, 1u) ||
        break_aspect_replication_set_flags(fixture->replication, *object,
            BREAK_AOI_OBJECT_ALWAYS_RELEVANT | BREAK_AOI_OBJECT_DORMANT) != BREAK_RUNTIME_OK) {
        return false;
    }
    break_aoi_result_clear(aoi);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    return break_aoi_compute(fixture->index, &witness, 1u, scope, aoi) &&
           aoi->leave_count == 1u;
}

typedef struct AspectRetireThreadProbe {
    BreakAspectReplication *replication;
    BreakOnlineHandle object;
    BreakRuntimeError result;
    bool pending;
} AspectRetireThreadProbe;

static PLATFORM_THREAD_RET aspect_retire_off_owner(PLATFORM_THREAD_ARG user)
{
    AspectRetireThreadProbe *probe = (AspectRetireThreadProbe *)user;
    probe->result = break_aspect_object_retire(probe->replication, probe->object);
    probe->pending = break_aspect_object_retirement_pending(probe->replication,
                                                             probe->object);
    return PLATFORM_THREAD_RETURN;
}

TEST(aspect_replication_identity_survives_baseline_dirty_and_leave)
{
    const u64 identity = UINT64_C(0x1020304050607080);
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakOnlineHandle found;
    BreakAoIResult aoi = {0};
    BreakAoIScope scope = {0};
    BreakWitness witness;
    BreakAoIEntityId id;
    usize offset;
    u32 health = 0u;
    u8 kind = 0u;
    ASSERT_TRUE(fixture_init_mode(&fixture, true));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_EQ(break_aspect_object_bind_identity(fixture.store, object, identity),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 10u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), identity);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == object.index && found.generation == object.generation);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 10u);

    id = break_aspect_aoi_id(object);
    ASSERT_TRUE(break_aoi_scope_assign(&scope, &id, 1u));
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    ASSERT_EQ(aoi.stay_count, 1u);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 20u),
              BREAK_RUNTIME_OK);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DIRTY);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), identity);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == object.index && found.generation == object.generation);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 20u);

    ASSERT_EQ(break_aspect_replication_set_flags(fixture.replication, object,
                                                 BREAK_AOI_OBJECT_ALWAYS_RELEVANT |
                                                 BREAK_AOI_OBJECT_DORMANT), BREAK_RUNTIME_OK);
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    ASSERT_EQ(aoi.leave_count, 1u);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DORMANT);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), identity);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == object.index && found.generation == object.generation);
    break_aoi_scope_clear(&scope);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_baselines_and_per_connection_dirty_masks)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakAoIScope scope = {0};
    BreakWitness witness;
    BreakAoIEntityId id;
    usize offset;
    u32 health_a = 0u;
    u32 health_b = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_TRUE(adopt_remote(fixture.remote_b, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 2u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 2u);
    ASSERT_TRUE(consume_all(&fixture.sink, 1u, fixture.remote_a));
    ASSERT_TRUE(consume_all(&fixture.sink, 2u, fixture.remote_b));
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health_a), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_b, object, 2u, &health_b), BREAK_RUNTIME_OK);
    ASSERT_EQ(health_a, 1u);
    ASSERT_EQ(health_b, 1u);
    id = break_aspect_aoi_id(object);
    ASSERT_TRUE(break_aoi_scope_assign(&scope, &id, 1u));
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    ASSERT_EQ(aoi.stay_count, 1u);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 7u),
              BREAK_RUNTIME_OK);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_EQ(fixture.sink.records[0].connection, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, NULL));
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health_a), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_b, object, 2u, &health_b), BREAK_RUNTIME_OK);
    ASSERT_EQ(health_a, 7u);
    ASSERT_EQ(health_b, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 2u);
    ASSERT_EQ(fixture.sink.records[1].connection, 2u);
    offset = 1u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 2u, &offset, fixture.remote_b, NULL));
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_b, object, 2u, &health_b), BREAK_RUNTIME_OK);
    ASSERT_EQ(health_b, 7u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 2u);
    break_aoi_scope_clear(&scope);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_force_baseline_is_per_connection_and_preserves_state)
{
    const u64 identity = UINT64_C(0x1020304050607080);
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakAoIScope scope = {0};
    BreakWitness witness;
    BreakAoIEntityId id;
    usize offset;
    u64 authority_revision;
    u64 epoch_a;
    u64 epoch_b;
    u32 initial_health_a;
    u32 initial_health_b;
    u32 health_a = 0u;
    u32 health_b = 0u;
    u8 kind = 0u;
    ASSERT_TRUE(fixture_init_mode(&fixture, true));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_EQ(break_aspect_object_bind_identity(fixture.store, object, identity),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_TRUE(adopt_remote(fixture.remote_b, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 10u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 2u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 2u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    offset = 1u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 2u, &offset, fixture.remote_b, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health_a), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_b, object, 2u, &health_b), BREAK_RUNTIME_OK);
    ASSERT_EQ(health_a, 10u);
    ASSERT_EQ(health_b, 10u);
    initial_health_a = health_a;
    initial_health_b = health_b;
    epoch_a = break_aspect_object_record_epoch(fixture.remote_a, object);
    epoch_b = break_aspect_object_record_epoch(fixture.remote_b, object);
    ASSERT_EQ(epoch_a, 1u);
    ASSERT_EQ(epoch_b, 2u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), identity);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_b, object), identity);
    authority_revision = break_aspect_object_revision(fixture.store, object);

    id = break_aspect_aoi_id(object);
    ASSERT_TRUE(break_aoi_scope_assign(&scope, &id, 1u));
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    ASSERT_EQ(aoi.stay_count, 1u);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_EQ(break_aspect_replication_force_baseline(NULL, 1u), BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(break_aspect_replication_force_baseline(fixture.replication, 0u),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_replication_force_baseline(fixture.replication, 3u),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, object), epoch_a);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_b, object), epoch_b);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health_a), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_b, object, 2u, &health_b), BREAK_RUNTIME_OK);
    ASSERT_EQ(health_a, initial_health_a);
    ASSERT_EQ(health_b, initial_health_b);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), identity);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_b, object), identity);
    ASSERT_EQ(break_aspect_object_revision(fixture.store, object), authority_revision);
    ASSERT_EQ(break_aspect_replication_force_baseline(fixture.replication, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_EQ(fixture.sink.records[0].connection, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, object), epoch_b + 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_b, object), epoch_b);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health_a), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_b, object, 2u, &health_b), BREAK_RUNTIME_OK);
    ASSERT_EQ(health_a, initial_health_a);
    ASSERT_EQ(health_b, initial_health_b);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), identity);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_b, object), identity);
    ASSERT_EQ(break_aspect_object_revision(fixture.store, object), authority_revision);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);

    ASSERT_EQ(break_aspect_replication_force_baseline(fixture.replication, 2u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 2u);
    ASSERT_EQ(fixture.sink.records[1].connection, 2u);
    offset = 1u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 2u, &offset, fixture.remote_b, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, object), epoch_b + 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_b, object), epoch_b + 2u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health_a), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_b, object, 2u, &health_b), BREAK_RUNTIME_OK);
    ASSERT_EQ(health_a, initial_health_a);
    ASSERT_EQ(health_b, initial_health_b);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), identity);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_b, object), identity);
    ASSERT_EQ(break_aspect_object_revision(fixture.store, object), authority_revision);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 2u);
    break_aoi_scope_clear(&scope);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_force_baseline_retries_and_preserves_pending_leave)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakAoIScope scope = {0};
    BreakWitness witness;
    BreakAoIEntityId id;
    usize offset;
    u64 authority_revision;
    u64 retry_epoch;
    u32 health = 0u;
    u8 kind = 0u;
    u8 old_baseline[SINK_MAX_FRAGMENT];
    usize old_baseline_size;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, object), 1u);
    id = break_aspect_aoi_id(object);
    ASSERT_TRUE(break_aoi_scope_assign(&scope, &id, 1u));
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    ASSERT_EQ(aoi.stay_count, 1u);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    authority_revision = break_aspect_object_revision(fixture.store, object);

    ASSERT_EQ(break_aspect_replication_force_baseline(fixture.replication, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    fixture.sink.fail_after_record_call = fixture.sink.calls + 1u;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(fixture.sink.count, 1u);
    old_baseline_size = fixture.sink.records[0].meta.size;
    ASSERT_TRUE(old_baseline_size <= sizeof(old_baseline));
    memcpy(old_baseline, fixture.sink.records[0].bytes, old_baseline_size);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, object), 2u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 1u);
    ASSERT_EQ(break_aspect_object_revision(fixture.store, object), authority_revision);

    fixture.sink.fail_after_record_call = 0u;
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    retry_epoch = break_aspect_object_record_epoch(fixture.remote_a, object);
    ASSERT_EQ(retry_epoch, 3u);
    ASSERT_EQ(break_aspect_apply(fixture.remote_a, old_baseline, old_baseline_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, object), retry_epoch);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 1u);
    ASSERT_EQ(break_aspect_object_revision(fixture.store, object), authority_revision);

    ASSERT_EQ(break_aspect_replication_set_flags(fixture.replication, object,
                                                 BREAK_AOI_OBJECT_ALWAYS_RELEVANT |
                                                 BREAK_AOI_OBJECT_DORMANT), BREAK_RUNTIME_OK);
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    ASSERT_EQ(aoi.leave_count, 1u);
    sink_reset(&fixture.sink);
    fixture.sink.fail_connection = 1u;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_EQ(break_aspect_replication_force_baseline(fixture.replication, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    break_aoi_result_clear(&aoi);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DORMANT);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, object), retry_epoch + 2u);
    ASSERT_EQ(break_aspect_apply(fixture.remote_a, old_baseline, old_baseline_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_revision(fixture.store, object), authority_revision);
    break_aoi_scope_clear(&scope);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_budget_priority_and_send_failure_retry)
{
    ReplFixture fixture;
    BreakOnlineHandle low;
    BreakOnlineHandle high;
    BreakAoIResult aoi = {0};
    BreakAoIScope scope = {0};
    BreakWitness witness;
    BreakAoIEntityId ids[2];
    ASSERT_TRUE(fixture_init(&fixture));
    low = register_object(&fixture, 1u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    high = register_object(&fixture, 10u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, low));
    ASSERT_TRUE(adopt_remote(fixture.remote_a, high));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, low, 2u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, high, 2u, 2u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 2u);
    ASSERT_EQ(aoi.enter[0], break_aspect_aoi_id(high));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 25u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_TRUE(consume_all(&fixture.sink, 1u, fixture.remote_a));
    {
        u32 high_health = 0u;
        u32 low_health = 99u;
        ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, high, 2u, &high_health), BREAK_RUNTIME_OK);
        ASSERT_EQ(high_health, 2u);
        ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, low, 2u, &low_health), BREAK_RUNTIME_FAILED);
        ASSERT_EQ(low_health, 99u);
    }
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_TRUE(consume_all(&fixture.sink, 1u, fixture.remote_a));
    ids[0] = break_aspect_aoi_id(high);
    ids[1] = break_aspect_aoi_id(low);
    ASSERT_TRUE(break_aoi_scope_assign(&scope, ids, 2u));
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, high, 2u, 9u),
              BREAK_RUNTIME_OK);
    sink_reset(&fixture.sink);
    fixture.sink.fail_connection = 1u;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_EQ(fixture.sink.failures, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_TRUE(consume_all(&fixture.sink, 1u, fixture.remote_a));
    {
        u32 high_health = 0u;
        ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, high, 2u, &high_health), BREAK_RUNTIME_OK);
        ASSERT_EQ(high_health, 9u);
    }
    break_aoi_scope_clear(&scope);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_fragments_leave_and_disconnect)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakAoIScope scope = {0};
    BreakWitness witness;
    BreakAoIEntityId id;
    u8 payload[220];
    u8 kind = 0u;
    usize offset;
    u32 i;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    for (i = 0u; i < sizeof(payload); ++i) payload[i] = (u8)(i & 0xffu);
    ASSERT_EQ(break_aspect_replication_set_bytes(fixture.replication, object, 3u,
                                                 payload, sizeof(payload)), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 32u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(fixture.sink.count > 2u);
    ASSERT_TRUE(consume_all(&fixture.sink, 1u, fixture.remote_a));
    {
        u8 remote_payload[220];
        u32 remote_size = 0u;
        ASSERT_EQ(break_aspect_get_bytes(fixture.remote_a, object, 3u,
                                         remote_payload, sizeof(remote_payload), &remote_size),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(remote_size, sizeof(payload));
        ASSERT_TRUE(memcmp(remote_payload, payload, sizeof(payload)) == 0);
    }
    id = break_aspect_aoi_id(object);
    ASSERT_TRUE(break_aoi_scope_assign(&scope, &id, 1u));
    ASSERT_EQ(break_aspect_replication_set_flags(fixture.replication, object,
                                                 BREAK_AOI_OBJECT_ALWAYS_RELEVANT |
                                                 BREAK_AOI_OBJECT_DORMANT), BREAK_RUNTIME_OK);
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    ASSERT_EQ(aoi.leave_count, 1u);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DORMANT);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_replication_disconnect(fixture.replication, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_connection_count(fixture.replication), 0u);
    ASSERT_EQ(break_aspect_replication_disconnect(fixture.replication, 1u), BREAK_RUNTIME_STALE);
    break_aoi_scope_clear(&scope);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_second_fragment_failure_completes_persistent_reassembler)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakWitness witness;
    RecordedFragment first;
    BreakReplicationReassembler *reassembler;
    BreakReplicationReassemblyResult result;
    u8 payload[220];
    u8 *packet = NULL;
    usize packet_size = 0u;
    usize i;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    for (i = 0u; i < sizeof(payload); ++i) payload[i] = (u8)i;
    ASSERT_EQ(break_aspect_replication_set_bytes(fixture.replication, object, 3u,
                                                 payload, sizeof(payload)), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 32u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    fixture.sink.fail_at_call = 2u;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(fixture.sink.count, 1u);
    first = fixture.sink.records[0];
    reassembler = break_replication_reassembler_create(first.meta.base_id);
    ASSERT_NOT_NULL(reassembler);
    ASSERT_EQ(break_replication_reassembler_push(reassembler, &first.meta,
                                                 &packet, &packet_size),
              BREAK_REPLICATION_REASSEMBLY_INCOMPLETE);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(fixture.sink.count > 0u);
    result = BREAK_REPLICATION_REASSEMBLY_INCOMPLETE;
    for (i = 0u; i < fixture.sink.count; ++i) {
        result = break_replication_reassembler_push(reassembler,
            &fixture.sink.records[i].meta, &packet, &packet_size);
        if (result == BREAK_REPLICATION_REASSEMBLY_COMPLETE) break;
        ASSERT_EQ(result, BREAK_REPLICATION_REASSEMBLY_INCOMPLETE);
    }
    ASSERT_EQ(result, BREAK_REPLICATION_REASSEMBLY_COMPLETE);
    ASSERT_EQ(break_aspect_apply(fixture.remote_a, packet, packet_size), BREAK_RUNTIME_OK);
    {
        u8 remote_payload[220];
        u32 remote_size = 0u;
        ASSERT_EQ(break_aspect_get_bytes(fixture.remote_a, object, 3u,
                                         remote_payload, sizeof(remote_payload), &remote_size),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(remote_size, sizeof(payload));
        ASSERT_TRUE(memcmp(remote_payload, payload, sizeof(payload)) == 0);
    }
    break_replication_reassembly_free(packet);
    break_replication_reassembler_destroy(reassembler);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_leave_retries_with_empty_aoi_after_budget)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIScope scope = {0};
    BreakAoIResult aoi = {0};
    usize offset;
    u8 kind = 0u;
    ASSERT_TRUE(prepare_pending_leave(&fixture, &object, &scope, &aoi));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    break_aoi_result_clear(&aoi);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DORMANT);
    break_aoi_scope_clear(&scope);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_leave_retries_with_empty_aoi_after_send_failure)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIScope scope = {0};
    BreakAoIResult aoi = {0};
    usize offset;
    u8 kind = 0u;
    ASSERT_TRUE(prepare_pending_leave(&fixture, &object, &scope, &aoi));
    fixture.sink.fail_connection = 1u;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(fixture.sink.count, 0u);
    break_aoi_result_clear(&aoi);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DORMANT);
    break_aoi_scope_clear(&scope);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_leave_reentry_and_out_of_order_control)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIScope scope = {0};
    BreakAoIResult aoi = {0};
    BreakWitness witness;
    BreakAoIEntityId id;
    usize offset;
    u8 kind = 0u;
    u8 old_control[64];
    usize old_control_size = 0u;
    u32 health = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 32u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    id = break_aspect_aoi_id(object);
    ASSERT_TRUE(break_aoi_scope_assign(&scope, &id, 1u));
    ASSERT_EQ(break_aspect_replication_set_flags(fixture.replication, object, 0u),
              BREAK_RUNTIME_OK);
    witness.position[0] = 100.0f;
    witness.radius = 0.0f;
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    ASSERT_EQ(aoi.leave_count, 1u);
    witness.position[0] = 0.0f;
    witness.radius = 10.0f;
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_EQ(break_aspect_replication_set_flags(fixture.replication, object,
                                                 BREAK_AOI_OBJECT_ALWAYS_RELEVANT),
              BREAK_RUNTIME_OK);
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(break_aspect_replication_set_flags(fixture.replication, object,
        BREAK_AOI_OBJECT_ALWAYS_RELEVANT | BREAK_AOI_OBJECT_DORMANT), BREAK_RUNTIME_OK);
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DORMANT);
    ASSERT_EQ(break_aspect_replication_set_flags(fixture.replication, object,
                                                 BREAK_AOI_OBJECT_ALWAYS_RELEVANT),
              BREAK_RUNTIME_OK);
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &scope, &aoi));
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 1u);
    ASSERT_EQ(break_aspect_encode_with_epoch(fixture.store, object, 0u, BREAK_ASPECT_DORMANT,
                                  2u, old_control, sizeof(old_control), &old_control_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_apply(fixture.remote_a, old_control, old_control_size),
              BREAK_RUNTIME_STALE);
    break_aoi_scope_clear(&scope);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_post_delivery_failure_retry_uses_new_epoch)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakWitness witness;
    usize offset;
    u32 health = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    fixture.sink.fail_after_record_call = 1u;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, NULL));
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 1u);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 2u),
              BREAK_RUNTIME_OK);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, NULL));
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 2u);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_retire_after_post_delivery_baseline_sends_destroy)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakWitness witness;
    usize offset;
    u8 kind = 0u;
    u32 health = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    fixture.sink.fail_after_record_call = 1u;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OVERLOAD);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, NULL));
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 1u);
    ASSERT_TRUE(break_aspect_active_mask(fixture.remote_a, object) != 0u);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    sink_reset(&fixture.sink);
    break_aoi_result_clear(&aoi);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_budget_failure_keeps_value_dirty_without_attempt)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakWitness witness;
    usize offset;
    u32 health = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 2u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, NULL));
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 2u);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_retire_validates_and_finalizes_without_connections)
{
    ReplFixture fixture;
    AspectRetireThreadProbe probe;
    PlatformThread thread;
    BreakOnlineHandle object;
    BreakOnlineHandle replacement;
    BreakOnlineHandle invalid = {0u, 0u};
    BreakOnlineHandle unknown = {1u, 1u};
    u32 health = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_FALSE(break_aspect_object_retirement_pending(NULL, invalid));
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, invalid),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, unknown),
              BREAK_RUNTIME_STALE);
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_EQ(object.generation, 1u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    probe.replication = fixture.replication;
    probe.object = object;
    ASSERT_TRUE(platform_thread_create(&thread, aspect_retire_off_owner, &probe));
    platform_thread_join(thread);
    ASSERT_EQ(probe.result, BREAK_RUNTIME_REJECTED);
    ASSERT_FALSE(probe.pending);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_get_u32(fixture.store, object, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object),
              BREAK_RUNTIME_STALE);
    replacement = register_object(&fixture, 6u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_EQ(replacement.index, object.index);
    ASSERT_EQ(replacement.generation, 2u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, replacement));
    fixture_dispose(&fixture);
}

TEST(aspect_replication_retire_remove_failure_leaves_real_active)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    u64 revision;
    u32 health = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 8u),
              BREAK_RUNTIME_OK);
    revision = break_aspect_object_revision(fixture.store, object);
    ASSERT_TRUE(break_spatial_index_remove(fixture.index, break_aspect_aoi_id(object)));
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object),
              BREAK_RUNTIME_FAILED);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_object_revision(fixture.store, object), revision);
    ASSERT_EQ(break_aspect_get_u32(fixture.store, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 8u);
    ASSERT_EQ(break_aspect_replication_set_flags(fixture.replication, object,
                                                 BREAK_AOI_OBJECT_ALWAYS_RELEVANT),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    fixture_dispose(&fixture);
}

TEST(aspect_replication_retire_visible_connection_retries_destroy_without_duplicates)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakAoIResult stale = {0};
    BreakWitness witness;
    BreakAoIEntityId id;
    usize offset;
    u64 revision;
    u32 health = 0u;
    u8 payload = 7u;
    u8 kind = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 11u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(consume_all(&fixture.sink, 1u, fixture.remote_a));
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    break_aoi_result_clear(&aoi);
    sink_reset(&fixture.sink);
    id = break_aspect_aoi_id(object);
    stale.enter = &id;
    stale.enter_count = 1u;
    stale.stay = &id;
    stale.stay_count = 1u;
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    revision = break_aspect_object_revision(fixture.store, object);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 12u),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_replication_set_i32(fixture.replication, object, 2u, 12),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_replication_set_f32(fixture.replication, object, 2u, 12.0f),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_replication_set_bytes(fixture.replication, object, 2u,
                                                 &payload, 1u), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_replication_set_flags(fixture.replication, object, 0u),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_revision(fixture.store, object), revision);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &stale, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    fixture.sink.fail_connection = 1u;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &stale, 1024u),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &stale, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_EQ(offset, fixture.sink.count);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.store, object, 2u, &health),
              BREAK_RUNTIME_STALE);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &stale, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    fixture_dispose(&fixture);
}

TEST(aspect_replication_retire_multiple_connections_independent_failure_and_retry)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakWitness witness;
    usize offset;
    u32 calls_after_a;
    u32 calls_after_b;
    u32 health = 0u;
    u8 kind = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_TRUE(adopt_remote(fixture.remote_b, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 21u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 2u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 2u);
    ASSERT_TRUE(consume_all(&fixture.sink, 1u, fixture.remote_a));
    ASSERT_TRUE(consume_all(&fixture.sink, 2u, fixture.remote_b));
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_b, object), 0u);
    break_aoi_result_clear(&aoi);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));

    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_EQ(fixture.sink.records[0].connection, 1u);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_get_u32(fixture.store, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 21u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_EQ(offset, fixture.sink.count);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    calls_after_a = fixture.sink.calls;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_EQ(fixture.sink.calls, calls_after_a);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));

    fixture.sink.fail_connection = 2u;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(fixture.sink.calls, calls_after_a + 1u);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_EQ(fixture.sink.failures, 1u);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_b, object), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.store, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 21u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.calls, calls_after_a + 2u);
    ASSERT_EQ(fixture.sink.count, 2u);
    ASSERT_EQ(fixture.sink.records[1].connection, 2u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_get_u32(fixture.store, object, 2u, &health),
              BREAK_RUNTIME_STALE);
    offset = 1u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 2u, &offset, fixture.remote_b, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_EQ(offset, fixture.sink.count);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_b, object), 0u);

    calls_after_b = fixture.sink.calls;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 2u);
    ASSERT_EQ(fixture.sink.calls, calls_after_b);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_retire_invisible_connection_sends_no_control)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakWitness witness;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object),
              BREAK_RUNTIME_STALE);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_retire_upgrades_pending_dormant_to_destroy)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIScope scope = {0};
    BreakAoIResult aoi = {0};
    usize offset;
    u8 kind = 0u;
    ASSERT_TRUE(prepare_pending_leave(&fixture, &object, &scope, &aoi));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    break_aoi_result_clear(&aoi);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    break_aoi_scope_clear(&scope);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_retire_disconnect_finalizes_without_control)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakWitness witness;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(consume_all(&fixture.sink, 1u, fixture.remote_a));
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_replication_disconnect(fixture.replication, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(fixture.sink.count, 0u);
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object),
              BREAK_RUNTIME_STALE);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_retire_disconnect_last_pending_connection_finalizes)
{
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakAoIResult aoi = {0};
    BreakWitness witness;
    usize offset;
    u32 calls_after_a;
    u32 health = 0u;
    u8 kind = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_TRUE(adopt_remote(fixture.remote_b, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 22u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 2u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(consume_all(&fixture.sink, 1u, fixture.remote_a));
    ASSERT_TRUE(consume_all(&fixture.sink, 2u, fixture.remote_b));
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_b, object), 0u);
    break_aoi_result_clear(&aoi);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_get_u32(fixture.store, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 22u);
    calls_after_a = fixture.sink.calls;

    ASSERT_EQ(break_aspect_replication_disconnect(fixture.replication, 2u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_connection_count(fixture.replication), 1u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_get_u32(fixture.store, object, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_EQ(fixture.sink.calls, calls_after_a);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_b, object), 0u);
    ASSERT_EQ(break_aspect_replication_disconnect(fixture.replication, 2u),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_EQ(fixture.sink.calls, calls_after_a);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_retire_multiple_reals_resume_after_budget)
{
    ReplFixture fixture;
    BreakOnlineHandle first;
    BreakOnlineHandle second;
    BreakAoIResult aoi = {0};
    BreakWitness witness;
    usize offset;
    u32 calls_after_limited;
    u32 health = 0u;
    u8 kind = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    first = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    second = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(first.index, UINT32_MAX);
    ASSERT_NEQ(second.index, UINT32_MAX);
    ASSERT_NEQ(first.index, second.index);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, first));
    ASSERT_TRUE(adopt_remote(fixture.remote_a, second));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, first, 2u, 31u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, second, 2u, 32u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 2u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 2u);
    ASSERT_TRUE(consume_all(&fixture.sink, 1u, fixture.remote_a));
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_a, first), 0u);
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_a, second), 0u);
    break_aoi_result_clear(&aoi);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, first), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, first));
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, second), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, second));

    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 23u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, first));
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, second));
    ASSERT_EQ(break_aspect_get_u32(fixture.store, first, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_u32(fixture.store, second, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 32u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_EQ(offset, fixture.sink.count);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, first), 0u);
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_a, second), 0u);
    calls_after_limited = fixture.sink.calls;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_EQ(fixture.sink.calls, calls_after_limited);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, second));
    ASSERT_EQ(break_aspect_get_u32(fixture.store, second, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 32u);

    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 2u);
    ASSERT_EQ(fixture.sink.calls, calls_after_limited + 1u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, second));
    ASSERT_EQ(break_aspect_get_u32(fixture.store, second, 2u, &health),
              BREAK_RUNTIME_STALE);
    offset = 1u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_EQ(offset, fixture.sink.count);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, second), 0u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 2u);
    ASSERT_EQ(fixture.sink.calls, calls_after_limited + 1u);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_gen2_baseline_without_remote_cutover_is_stale)
{
    const u64 identity = UINT64_C(0x2131415161718191);
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakOnlineHandle replacement;
    BreakOnlineHandle found;
    BreakAoIResult aoi = {0};
    BreakWitness witness;
    u8 old_gen1[256];
    usize old_gen1_size;
    usize offset;
    u32 health = 0u;
    u8 kind = 0u;
    ASSERT_TRUE(fixture_init_mode(&fixture, true));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_EQ(object.generation, 1u);
    ASSERT_EQ(break_aspect_object_bind_identity(fixture.store, object, identity),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 41u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    old_gen1_size = fixture.sink.records[0].meta.size;
    ASSERT_TRUE(old_gen1_size <= sizeof(old_gen1));
    memcpy(old_gen1, fixture.sink.records[0].bytes, old_gen1_size);
    ASSERT_TRUE(old_gen1_size >= 4u && memcmp(old_gen1, "BRA2", 4u) == 0);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_NEQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), identity);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == object.index && found.generation == object.generation);
    break_aoi_result_clear(&aoi);
    sink_reset(&fixture.sink);

    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_get_u32(fixture.store, object, 2u, &health),
              BREAK_RUNTIME_STALE);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), identity);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == object.index && found.generation == object.generation);
    ASSERT_EQ(break_aspect_apply(fixture.remote_a, old_gen1, old_gen1_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), identity);

    replacement = register_object(&fixture, 6u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_EQ(replacement.index, object.index);
    ASSERT_EQ(replacement.generation, 2u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, replacement));
    ASSERT_EQ(break_aspect_object_bind_identity(fixture.store, replacement, identity),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, replacement, 2u, 42u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_u32(fixture.store, replacement, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 42u);
    break_aoi_result_clear(&aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(aoi.enter[0], break_aspect_aoi_id(replacement));
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet_expect(&fixture.sink, 1u, &offset, fixture.remote_a,
                                          &kind, BREAK_RUNTIME_STALE));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(offset, fixture.sink.count);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, replacement, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, replacement), 0u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), identity);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == object.index && found.generation == object.generation);
    ASSERT_FALSE(found.generation == replacement.generation);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_apply(fixture.remote_a, old_gen1, old_gen1_size),
              BREAK_RUNTIME_STALE);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_same_slot_explicit_cutover_applies_fresh_gen2)
{
    const u64 identity = UINT64_C(0x3141592653589793);
    ReplFixture fixture;
    BreakOnlineHandle object;
    BreakOnlineHandle replacement;
    BreakOnlineHandle found;
    BreakAoIResult aoi = {0};
    BreakAoIResult dirty = {0};
    BreakAoIResult empty = {0};
    BreakWitness witness;
    BreakAoIEntityId id;
    u8 old_baseline[256];
    u8 old_dirty[256];
    u8 old_destroy[256];
    usize old_baseline_size;
    usize old_dirty_size;
    usize old_destroy_size;
    usize offset;
    u32 health = 0u;
    u8 kind = 0u;
    ASSERT_TRUE(fixture_init_mode(&fixture, true));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_EQ(object.generation, 1u);
    ASSERT_EQ(break_aspect_object_bind_identity(fixture.store, object, identity),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 61u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    old_baseline_size = fixture.sink.records[0].meta.size;
    ASSERT_TRUE(old_baseline_size <= sizeof(old_baseline));
    memcpy(old_baseline, fixture.sink.records[0].bytes, old_baseline_size);
    ASSERT_TRUE(old_baseline_size >= 4u && memcmp(old_baseline, "BRA2", 4u) == 0);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 61u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, object), 1u);
    break_aoi_result_clear(&aoi);

    id = break_aspect_aoi_id(object);
    dirty.stay = &id;
    dirty.stay_count = 1u;
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 62u),
              BREAK_RUNTIME_OK);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &dirty, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    old_dirty_size = fixture.sink.records[0].meta.size;
    ASSERT_TRUE(old_dirty_size <= sizeof(old_dirty));
    memcpy(old_dirty, fixture.sink.records[0].bytes, old_dirty_size);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DIRTY);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, object, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 62u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, object), 2u);

    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &empty, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_get_u32(fixture.store, object, 2u, &health),
              BREAK_RUNTIME_STALE);
    old_destroy_size = fixture.sink.records[0].meta.size;
    ASSERT_TRUE(old_destroy_size <= sizeof(old_destroy));
    memcpy(old_destroy, fixture.sink.records[0].bytes, old_destroy_size);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, object), 3u);

    replacement = register_object(&fixture, 6u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_EQ(replacement.index, object.index);
    ASSERT_EQ(replacement.generation, 2u);
    ASSERT_EQ(break_aspect_object_bind_identity(fixture.store, replacement, identity),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, replacement, 2u, 63u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote_a, object, replacement,
                                                   identity), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, replacement), identity);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index &&
                found.generation == replacement.generation);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, replacement), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote_a, replacement), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, replacement), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, replacement, 2u, &health),
              BREAK_RUNTIME_FAILED);

    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(aoi.enter[0], break_aspect_aoi_id(replacement));
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_TRUE(fixture.sink.records[0].meta.size >= 4u &&
                memcmp(fixture.sink.records[0].bytes, "BRA2", 4u) == 0);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(offset, fixture.sink.count);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, replacement, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 63u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, replacement), 1u);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index &&
                found.generation == replacement.generation);

    ASSERT_EQ(break_aspect_apply(fixture.remote_a, old_baseline, old_baseline_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(fixture.remote_a, old_dirty, old_dirty_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(fixture.remote_a, old_destroy, old_destroy_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, replacement, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 63u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, replacement), 1u);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index &&
                found.generation == replacement.generation);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_different_slot_explicit_cutover_applies_fresh_epoch)
{
    const u64 identity = UINT64_C(0x2718281828459045);
    ReplFixture fixture;
    BreakReplicationObject occupant_desc;
    BreakOnlineHandle object;
    BreakOnlineHandle occupant;
    BreakOnlineHandle replacement;
    BreakOnlineHandle found;
    BreakAoIResult aoi = {0};
    BreakAoIResult dirty = {0};
    BreakAoIResult empty = {0};
    BreakWitness witness;
    BreakAoIEntityId id;
    u8 old_baseline[256];
    u8 old_dirty[256];
    u8 old_destroy[256];
    usize old_baseline_size;
    usize old_dirty_size;
    usize old_destroy_size;
    usize offset;
    u32 health = 0u;
    u8 kind = 0u;
    ASSERT_TRUE(fixture_init_mode(&fixture, true));
    object = register_object(&fixture, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(object.index, UINT32_MAX);
    ASSERT_EQ(object.generation, 1u);
    ASSERT_EQ(break_aspect_object_bind_identity(fixture.store, object, identity),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(adopt_remote(fixture.remote_a, object));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 71u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.radius = 10.0f;
    witness.connection_id = 1u;
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    old_baseline_size = fixture.sink.records[0].meta.size;
    ASSERT_TRUE(old_baseline_size <= sizeof(old_baseline));
    memcpy(old_baseline, fixture.sink.records[0].bytes, old_baseline_size);
    ASSERT_TRUE(old_baseline_size >= 4u && memcmp(old_baseline, "BRA2", 4u) == 0);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    break_aoi_result_clear(&aoi);

    id = break_aspect_aoi_id(object);
    dirty.stay = &id;
    dirty.stay_count = 1u;
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, object, 2u, 72u),
              BREAK_RUNTIME_OK);
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &dirty, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    old_dirty_size = fixture.sink.records[0].meta.size;
    ASSERT_TRUE(old_dirty_size <= sizeof(old_dirty));
    memcpy(old_dirty, fixture.sink.records[0].bytes, old_dirty_size);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DIRTY);

    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, object), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication, object));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &empty, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication, object));
    old_destroy_size = fixture.sink.records[0].meta.size;
    ASSERT_TRUE(old_destroy_size <= sizeof(old_destroy));
    memcpy(old_destroy, fixture.sink.records[0].bytes, old_destroy_size);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);

    memset(&occupant_desc, 0, sizeof(occupant_desc));
    occupant_desc.position[0] = 100.0f;
    occupant_desc.priority = 1u;
    ASSERT_EQ(break_aspect_object_register(fixture.replication, &occupant_desc, &occupant),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(occupant.index, object.index);
    ASSERT_EQ(occupant.generation, 2u);
    replacement = register_object(&fixture, 6u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(replacement.index, UINT32_MAX);
    ASSERT_NEQ(replacement.index, object.index);
    ASSERT_EQ(replacement.generation, 1u);
    ASSERT_EQ(break_aspect_object_bind_identity(fixture.store, replacement, identity),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, replacement, 2u, 73u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote_a, object, replacement,
                                                   identity), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, object), 0u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote_a, replacement), identity);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index &&
                found.generation == replacement.generation);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote_a, replacement), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote_a, replacement), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, replacement), 0u);

    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &aoi));
    ASSERT_EQ(aoi.enter_count, 1u);
    ASSERT_EQ(aoi.enter[0], break_aspect_aoi_id(replacement));
    sink_reset(&fixture.sink);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.sink.count, 1u);
    ASSERT_TRUE(fixture.sink.records[0].meta.size >= 4u &&
                memcmp(fixture.sink.records[0].bytes, "BRA2", 4u) == 0);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&fixture.sink, 1u, &offset, fixture.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(offset, fixture.sink.count);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, replacement, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 73u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, replacement), 1u);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index &&
                found.generation == replacement.generation);

    ASSERT_EQ(break_aspect_apply(fixture.remote_a, old_baseline, old_baseline_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(fixture.remote_a, old_dirty, old_dirty_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(fixture.remote_a, old_destroy, old_destroy_size),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote_a, replacement, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 73u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote_a, replacement), 1u);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote_a, identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index &&
                found.generation == replacement.generation);
    break_aoi_result_clear(&aoi);
    fixture_dispose(&fixture);
}

TEST(aspect_replication_fragment_size_is_brfg_v1_bounded)
{
    ReplFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 65536u),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_replication_connection_count(fixture.replication), 0u);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, 1u, 1024u, 65496u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_connection_count(fixture.replication), 1u);
    fixture_dispose(&fixture);
}

typedef struct AspectCrossStoreReplProbe {
    ReplFixture a;
    ReplFixture b;
    BreakOnlineHandle source;
    BreakOnlineHandle replacement;
    BreakAoIResult a_aoi;
    BreakAoIResult b_aoi;
    u64 identity;
    u8 old_baseline[256];
    u8 old_dirty[256];
    u8 old_destroy[256];
    usize old_baseline_size;
    usize old_dirty_size;
    usize old_destroy_size;
} AspectCrossStoreReplProbe;

static void prepare_cross_store_repl(AspectCrossStoreReplProbe *probe)
{
    BreakWitness witness;
    BreakAoIResult dirty = {0};
    BreakAoIResult empty = {0};
    BreakAoIEntityId id;
    BreakOnlineHandle temporary;
    usize offset;
    u8 kind = 0u;
    u32 health = 0u;
    memset(probe, 0, sizeof(*probe));
    probe->identity = UINT64_C(0x4152434f53535452);
    ASSERT_TRUE(fixture_init_mode(&probe->a, true));
    ASSERT_TRUE(fixture_init_mode(&probe->b, true));

    probe->source = register_object(&probe->a, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(probe->source.index, UINT32_MAX);
    ASSERT_EQ(probe->source.generation, 1u);
    ASSERT_EQ(break_aspect_object_bind_identity(probe->a.store, probe->source, probe->identity),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(adopt_remote(probe->a.remote_a, probe->source));
    ASSERT_EQ(break_aspect_replication_set_u32(probe->a.replication, probe->source, 2u, 61u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(probe->a.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.connection_id = 1u;
    witness.radius = 10.0f;
    ASSERT_TRUE(break_aoi_compute(probe->a.index, &witness, 1u, NULL, &probe->a_aoi));
    ASSERT_EQ(probe->a_aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(probe->a.replication, 1u, &probe->a_aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(probe->a.sink.count, 1u);
    probe->old_baseline_size = probe->a.sink.records[0].meta.size;
    ASSERT_TRUE(probe->old_baseline_size <= sizeof(probe->old_baseline));
    memcpy(probe->old_baseline, probe->a.sink.records[0].bytes, probe->old_baseline_size);
    ASSERT_TRUE(memcmp(probe->old_baseline, "BRA2", 4u) == 0);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&probe->a.sink, 1u, &offset, probe->a.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(break_aspect_object_record_epoch(probe->a.remote_a, probe->source), 1u);
    break_aoi_result_clear(&probe->a_aoi);

    id = break_aspect_aoi_id(probe->source);
    dirty.stay = &id;
    dirty.stay_count = 1u;
    ASSERT_EQ(break_aspect_replication_set_u32(probe->a.replication, probe->source, 2u, 62u),
              BREAK_RUNTIME_OK);
    sink_reset(&probe->a.sink);
    ASSERT_EQ(break_aspect_replication_sync(probe->a.replication, 1u, &dirty, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(probe->a.sink.count, 1u);
    probe->old_dirty_size = probe->a.sink.records[0].meta.size;
    ASSERT_TRUE(probe->old_dirty_size <= sizeof(probe->old_dirty));
    memcpy(probe->old_dirty, probe->a.sink.records[0].bytes, probe->old_dirty_size);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&probe->a.sink, 1u, &offset, probe->a.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DIRTY);
    ASSERT_EQ(break_aspect_get_u32(probe->a.remote_a, probe->source, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 62u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe->a.remote_a, probe->source), 2u);

    sink_reset(&probe->a.sink);
    ASSERT_EQ(break_aspect_object_retire(probe->a.replication, probe->source), BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(probe->a.replication, probe->source));
    ASSERT_EQ(break_aspect_replication_sync(probe->a.replication, 1u, &empty, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(probe->a.sink.count, 1u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(probe->a.replication, probe->source));
    probe->old_destroy_size = probe->a.sink.records[0].meta.size;
    ASSERT_TRUE(probe->old_destroy_size <= sizeof(probe->old_destroy));
    memcpy(probe->old_destroy, probe->a.sink.records[0].bytes, probe->old_destroy_size);
    offset = 0u;
    ASSERT_TRUE(consume_one_packet(&probe->a.sink, 1u, &offset, probe->a.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_DESTROY);
    ASSERT_EQ(break_aspect_active_mask(probe->a.remote_a, probe->source), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe->a.remote_a, probe->source), 3u);

    temporary = register_object(&probe->b, 5u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_NEQ(temporary.index, UINT32_MAX);
    ASSERT_EQ(temporary.generation, 1u);
    ASSERT_TRUE(adopt_remote(probe->b.remote_a, temporary));
    ASSERT_EQ(break_aspect_object_destroy(probe->b.remote_a, temporary), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_retire(probe->b.replication, temporary), BREAK_RUNTIME_OK);
    ASSERT_FALSE(break_aspect_object_retirement_pending(probe->b.replication, temporary));
    probe->replacement = register_object(&probe->b, 6u, BREAK_AOI_OBJECT_ALWAYS_RELEVANT);
    ASSERT_EQ(probe->replacement.index, temporary.index);
    ASSERT_EQ(probe->replacement.generation, 2u);
    ASSERT_EQ(break_aspect_object_bind_identity(probe->b.store, probe->replacement,
                                                probe->identity), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_u32(probe->b.replication, probe->replacement,
                                               2u, 63u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(probe->b.replication, 1u, 1024u, 512u),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.connection_id = 1u;
    witness.radius = 10.0f;
    ASSERT_TRUE(break_aoi_compute(probe->b.index, &witness, 1u, NULL, &probe->b_aoi));
    ASSERT_EQ(probe->b_aoi.enter_count, 1u);
    ASSERT_EQ(probe->b_aoi.enter[0], break_aspect_aoi_id(probe->replacement));
}

static void destroy_cross_store_repl(AspectCrossStoreReplProbe *probe)
{
    break_aoi_result_clear(&probe->a_aoi);
    break_aoi_result_clear(&probe->b_aoi);
    fixture_dispose(&probe->a);
    fixture_dispose(&probe->b);
}

TEST(aspect_replication_cross_store_without_handoff_is_stale)
{
    AspectCrossStoreReplProbe probe;
    BreakOnlineHandle found = {0u, 0u};
    usize offset = 0u;
    u8 kind = 0u;
    u32 health = 0u;
    prepare_cross_store_repl(&probe);
    ASSERT_EQ(break_aspect_replication_sync(probe.b.replication, 1u, &probe.b_aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(probe.b.sink.count, 1u);
    ASSERT_TRUE(consume_one_packet_expect(&probe.b.sink, 1u, &offset, probe.b.remote_a,
                                          &kind, BREAK_RUNTIME_STALE));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(offset, probe.b.sink.count);
    ASSERT_EQ(break_aspect_get_u32(probe.b.remote_a, probe.replacement, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(probe.b.remote_a, probe.replacement), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe.b.remote_a, probe.replacement), 0u);
    ASSERT_EQ(break_aspect_object_identity(probe.a.remote_a, probe.source), probe.identity);
    ASSERT_EQ(break_aspect_object_find_identity(probe.a.remote_a, probe.identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == probe.source.index && found.generation == probe.source.generation);
    ASSERT_EQ(break_aspect_get_u32(probe.a.remote_a, probe.source, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_active_mask(probe.a.remote_a, probe.source), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe.a.remote_a, probe.source), 3u);
    destroy_cross_store_repl(&probe);
}

TEST(aspect_replication_cross_store_handoff_applies_fresh_baseline)
{
    AspectCrossStoreReplProbe probe;
    BreakAoIResult stay = {0};
    BreakAoIEntityId id;
    BreakOnlineHandle found = {0u, 0u};
    usize offset = 0u;
    u8 kind = 0u;
    u32 health = 0u;
    prepare_cross_store_repl(&probe);
    ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
                  probe.a.remote_a, probe.source, probe.b.remote_a, probe.replacement,
                  probe.identity), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(probe.a.remote_a, probe.source), 0u);
    ASSERT_EQ(break_aspect_get_u32(probe.a.remote_a, probe.source, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_find_identity(probe.a.remote_a, probe.identity, &found),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(probe.b.remote_a, probe.replacement), probe.identity);
    ASSERT_EQ(break_aspect_object_find_identity(probe.b.remote_a, probe.identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == probe.replacement.index &&
                found.generation == probe.replacement.generation);
    ASSERT_EQ(break_aspect_get_u32(probe.b.remote_a, probe.replacement, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_active_mask(probe.b.remote_a, probe.replacement), 0u);
    ASSERT_EQ(break_aspect_object_revision(probe.b.remote_a, probe.replacement), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe.b.remote_a, probe.replacement), 0u);

    ASSERT_EQ(break_aspect_replication_sync(probe.b.replication, 1u, &probe.b_aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(probe.b.sink.count, 1u);
    ASSERT_TRUE(probe.b.sink.records[0].meta.size >= 4u &&
                memcmp(probe.b.sink.records[0].bytes, "BRA2", 4u) == 0);
    ASSERT_TRUE(consume_one_packet(&probe.b.sink, 1u, &offset, probe.b.remote_a, &kind));
    ASSERT_EQ(kind, BREAK_ASPECT_BASELINE);
    ASSERT_EQ(offset, probe.b.sink.count);
    ASSERT_EQ(break_aspect_get_u32(probe.b.remote_a, probe.replacement, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 63u);
    ASSERT_EQ(break_aspect_active_mask(probe.b.remote_a, probe.replacement), UINT64_C(1) << 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe.b.remote_a, probe.replacement), 1u);

    ASSERT_EQ(break_aspect_apply(probe.a.remote_a, probe.old_baseline,
                                 probe.old_baseline_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(probe.a.remote_a, probe.old_dirty,
                                 probe.old_dirty_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(probe.a.remote_a, probe.old_destroy,
                                 probe.old_destroy_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(probe.b.remote_a, probe.old_baseline,
                                 probe.old_baseline_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(probe.b.remote_a, probe.old_dirty,
                                 probe.old_dirty_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_apply(probe.b.remote_a, probe.old_destroy,
                                 probe.old_destroy_size), BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_u32(probe.b.remote_a, probe.replacement, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 63u);
    ASSERT_EQ(break_aspect_object_record_epoch(probe.b.remote_a, probe.replacement), 1u);
    ASSERT_EQ(break_aspect_object_find_identity(probe.b.remote_a, probe.identity, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == probe.replacement.index &&
                found.generation == probe.replacement.generation);

    id = break_aspect_aoi_id(probe.replacement);
    stay.stay = &id;
    stay.stay_count = 1u;
    sink_reset(&probe.b.sink);
    ASSERT_EQ(break_aspect_replication_sync(probe.b.replication, 1u, &stay, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(probe.b.sink.count, 0u);
    destroy_cross_store_repl(&probe);
}

TEST_MAIN_BEGIN()
    RUN_TEST(aspect_replication_retire_validates_and_finalizes_without_connections);
    RUN_TEST(aspect_replication_retire_remove_failure_leaves_real_active);
    RUN_TEST(aspect_replication_retire_visible_connection_retries_destroy_without_duplicates);
    RUN_TEST(aspect_replication_retire_multiple_connections_independent_failure_and_retry);
    RUN_TEST(aspect_replication_retire_invisible_connection_sends_no_control);
    RUN_TEST(aspect_replication_retire_upgrades_pending_dormant_to_destroy);
    RUN_TEST(aspect_replication_retire_disconnect_finalizes_without_control);
    RUN_TEST(aspect_replication_retire_disconnect_last_pending_connection_finalizes);
    RUN_TEST(aspect_replication_retire_multiple_reals_resume_after_budget);
    RUN_TEST(aspect_replication_gen2_baseline_without_remote_cutover_is_stale);
    RUN_TEST(aspect_replication_same_slot_explicit_cutover_applies_fresh_gen2);
    RUN_TEST(aspect_replication_different_slot_explicit_cutover_applies_fresh_epoch);
    RUN_TEST(aspect_replication_cross_store_without_handoff_is_stale);
    RUN_TEST(aspect_replication_cross_store_handoff_applies_fresh_baseline);
    RUN_TEST(aspect_replication_fragment_size_is_brfg_v1_bounded);
    RUN_TEST(aspect_replication_identity_survives_baseline_dirty_and_leave);
    RUN_TEST(aspect_replication_baselines_and_per_connection_dirty_masks);
    RUN_TEST(aspect_replication_force_baseline_is_per_connection_and_preserves_state);
    RUN_TEST(aspect_replication_force_baseline_retries_and_preserves_pending_leave);
    RUN_TEST(aspect_replication_budget_priority_and_send_failure_retry);
    RUN_TEST(aspect_replication_fragments_leave_and_disconnect);
    RUN_TEST(aspect_replication_second_fragment_failure_completes_persistent_reassembler);
    RUN_TEST(aspect_replication_leave_retries_with_empty_aoi_after_budget);
    RUN_TEST(aspect_replication_leave_retries_with_empty_aoi_after_send_failure);
    RUN_TEST(aspect_replication_leave_reentry_and_out_of_order_control);
    RUN_TEST(aspect_replication_post_delivery_failure_retry_uses_new_epoch);
    RUN_TEST(aspect_replication_retire_after_post_delivery_baseline_sends_destroy);
    RUN_TEST(aspect_replication_budget_failure_keeps_value_dirty_without_attempt);
TEST_MAIN_END()
