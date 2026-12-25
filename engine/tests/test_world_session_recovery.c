#include "test_framework.h"

#include <ecs/world_session.h>
#include <network/break_net_envelope.h>
#include <network/break_net_message_registry.h>
#include <network/break_replication_wire.h>
#include <snow/acceptor.h>
#include <snow/endpoint.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define TEST_COMPONENT 11u
#define TEST_PROTOCOL 1u
#define TEST_LEVEL 7u

typedef struct {
    u32 value;
} Value;

typedef struct {
    BreakComponentSchemaRegistry *schemas;
    World *authoritative;
    World *remote;
    BreakWorldSession *session;
    BreakNetReactor *reactor;
    SnowAcceptor *acceptor;
    u64 now;
    u64 epoch;
} Fixture;

typedef struct {
    u64 delta_id;
    BreakWorldDeltaWireKind kind;
    u64 base_snapshot_id;
    u64 base_tick;
    u64 target_snapshot_id;
    u64 target_tick;
    u64 level_generation;
    u8 *payload;
    usize payload_size;
} AttemptWire;

static u64 test_clock(void *user)
{
    return *(const u64 *)user;
}

static u64 get64(const u8 *bytes)
{
    u64 value = 0u;
    for (u32 i = 0u; i < 8u; ++i) value |= (u64)bytes[i] << (i * 8u);
    return value;
}

static void put16(u8 *out, u16 value)
{
    out[0] = (u8)value;
    out[1] = (u8)(value >> 8u);
}

static void put64(u8 *out, u64 value)
{
    for (u32 i = 0u; i < 8u; ++i) out[i] = (u8)(value >> (i * 8u));
}

static bool reactor_start(Fixture *fixture)
{
    BreakNetReactorConfig config = {BREAK_NET_DRIVE_STEP, 0, 4u, 1000, 1000u, 1u, false};
    SnowEndpoint *endpoint = NULL;
    if (SnowEndpointCreate(&endpoint) != SNOW_OK ||
        SnowEndpointSetHost(endpoint, "127.0.0.1") != SNOW_OK ||
        SnowEndpointSetPort(endpoint, 0) != SNOW_OK ||
        SnowAcceptorCreate(endpoint, &fixture->acceptor) != SNOW_OK) {
        SnowEndpointDestroy(endpoint);
        return false;
    }
    SnowEndpointDestroy(endpoint);
    if (SnowAcceptorBind(fixture->acceptor, 1) != SNOW_OK) return false;
    fixture->reactor = break_net_reactor_create(&config);
    return fixture->reactor &&
           break_net_reactor_set_acceptor(fixture->reactor, fixture->acceptor) &&
           break_net_reactor_start(fixture->reactor);
}

static bool add_value(World *world, Entity entity, u32 value)
{
    Value *component = (Value *)world_add_component(world, entity, TEST_COMPONENT);
    if (!component) return false;
    component->value = value;
    return true;
}

static bool set_value(World *world, u32 value)
{
    Value *component;
    if (break_world_entity_count(world) == 0u) {
        Entity entity = world_create_entity(world);
        return add_value(world, entity, value);
    }
    component = (Value *)world_get_component(world, (Entity){1u, 1u}, TEST_COMPONENT);
    if (!component) return false;
    component->value = value;
    return true;
}

static bool fixture_init_scaled_with_identity(Fixture *fixture, usize history_entries,
                                              usize history_bytes, usize packet_bytes,
                                              usize fragment_bytes, usize completion_capacity,
                                              usize fragment_count,
                                              const BreakNetEntityMap *identity_publisher)
{
    BreakComponentSchema schema;
    BreakWorldSessionConfig config;
    memset(fixture, 0, sizeof(*fixture));
    memset(&schema, 0, sizeof(schema));
    schema.component_id = TEST_COMPONENT;
    schema.version = 1u;
    schema.size = sizeof(Value);
    schema.alignment = _Alignof(Value);
    schema.flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES;
    fixture->schemas = break_schema_registry_create();
    fixture->authoritative = world_create();
    fixture->remote = world_create();
    if (!fixture->schemas || !fixture->authoritative || !fixture->remote ||
        break_schema_register(fixture->schemas, &schema) != BREAK_SCHEMA_OK ||
        !reactor_start(fixture)) {
        return false;
    }
    world_register_component(fixture->authoritative, TEST_COMPONENT, sizeof(Value));
    world_register_component(fixture->remote, TEST_COMPONENT, sizeof(Value));
    memset(&config, 0, sizeof(config));
    config.schemas = fixture->schemas;
    config.protocol_version = TEST_PROTOCOL;
    config.level_generation = TEST_LEVEL;
    config.bridge.reactor = fixture->reactor;
    config.bridge.max_connections = 2u;
    config.bridge.stream_capacity = 4u;
    config.bridge.max_pending_bytes_per_connection = 8192u;
    config.bridge.max_total_pending_bytes = 16384u;
    config.bridge.max_metadata_bytes_per_connection = 8192u;
    config.bridge.max_total_metadata_bytes = 16384u;
    config.bridge.max_fragment_bytes = fragment_bytes;
    config.bridge.max_fragment_count = fragment_count;
    config.bridge.completion_capacity = completion_capacity;
    config.bridge.max_completion_packet_bytes = 8192u;
    config.bridge.max_completion_queue_bytes = 16384u;
    config.bridge.clock = test_clock;
    config.bridge.clock_user = &fixture->now;
    config.history_entry_limit = history_entries;
    config.history_byte_limit = history_bytes;
    config.packet_byte_limit = packet_bytes;
    config.need_full_tick_interval = 5u;
    config.identity_publisher = identity_publisher;
    fixture->session = break_world_session_create(&config);
    if (!fixture->session || !break_world_session_open(fixture->session, 11u)) return false;
    fixture->epoch = break_world_session_stream_epoch(
        TEST_PROTOCOL, break_schema_hash(fixture->schemas), TEST_LEVEL);
    return true;
}

static bool fixture_init_scaled(Fixture *fixture, usize history_entries,
                                usize history_bytes, usize packet_bytes,
                                usize fragment_bytes, usize completion_capacity,
                                usize fragment_count)
{
    return fixture_init_scaled_with_identity(fixture, history_entries, history_bytes, packet_bytes,
                                             fragment_bytes, completion_capacity, fragment_count,
                                             NULL);
}

static bool fixture_init(Fixture *fixture)
{
    return fixture_init_scaled(fixture, 4u, 16384u, 4096u, 4096u, 8u, 64u);
}

static void fixture_dispose(Fixture *fixture)
{
    break_world_session_destroy(fixture->session);
    world_destroy(fixture->remote);
    world_destroy(fixture->authoritative);
    break_schema_registry_destroy(fixture->schemas);
    if (fixture->reactor) {
        (void)break_net_reactor_stop(fixture->reactor, 1000u);
        break_net_reactor_destroy(fixture->reactor);
    }
    if (fixture->acceptor) SnowAcceptorDestroy(fixture->acceptor);
    memset(fixture, 0, sizeof(*fixture));
}

static bool encode_message(BreakWorldDeltaWire *message, u8 **out_wire, usize *out_size)
{
    usize size = 0u;
    u8 *wire;
    bool ok;
    if (break_world_delta_wire_encoded_size(message, &size) != BREAK_WORLD_DELTA_WIRE_OK) {
        free(message->records);
        return false;
    }
    wire = (u8 *)malloc(size);
    if (!wire) {
        free(message->records);
        return false;
    }
    ok = break_world_delta_wire_encode(message, wire, size, &size) ==
         BREAK_WORLD_DELTA_WIRE_OK;
    free(message->records);
    if (!ok) {
        free(wire);
        return false;
    }
    *out_wire = wire;
    *out_size = size;
    return true;
}

static bool encode_full(const BreakWorldSnapshot *snapshot, u8 **out_wire, usize *out_size)
{
    BreakWorldDeltaWire message;
    usize entity_count = break_world_snapshot_entity_count(snapshot);
    usize count = 0u;
    usize slot = 0u;
    memset(&message, 0, sizeof(message));
    for (usize i = 0u; i < entity_count; ++i) {
        Entity entity = break_world_snapshot_entity_at(snapshot, i);
        ++count;
        for (u32 component = 0u; component < ECS_MAX_COMPONENTS; ++component) {
            const void *bytes = NULL;
            usize size = 0u;
            if (break_world_snapshot_component_bytes(snapshot, entity, component,
                                                      &bytes, &size)) {
                ++count;
            }
        }
    }
    if (count > UINT32_MAX) return false;
    message.kind = BREAK_WORLD_DELTA_WIRE_FULL;
    message.schema_hash = break_world_snapshot_schema_hash(snapshot);
    message.level_generation = TEST_LEVEL;
    message.target_snapshot_id = break_world_snapshot_id(snapshot);
    message.target_tick = break_world_snapshot_tick(snapshot);
    message.record_count = (u32)count;
    if (count != 0u) {
        message.records = (BreakWorldDeltaRecord *)calloc(count, sizeof(*message.records));
        if (!message.records) return false;
    }
    for (usize i = 0u; i < entity_count; ++i) {
        Entity entity = break_world_snapshot_entity_at(snapshot, i);
        message.records[slot].kind = BREAK_DELTA_ENTITY_CREATE;
        message.records[slot].entity = entity;
        ++slot;
        for (u32 component = 0u; component < ECS_MAX_COMPONENTS; ++component) {
            const void *bytes = NULL;
            usize size = 0u;
            if (break_world_snapshot_component_bytes(snapshot, entity, component,
                                                      &bytes, &size)) {
                message.records[slot].kind = BREAK_DELTA_COMPONENT_ADD;
                message.records[slot].entity = entity;
                message.records[slot].component = component;
                message.records[slot].bytes = bytes;
                message.records[slot].size = size;
                ++slot;
            }
        }
    }
    return encode_message(&message, out_wire, out_size);
}

static bool encode_delta(const BreakWorldSnapshot *base, const BreakWorldSnapshot *target,
                         u8 **out_wire, usize *out_size)
{
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    BreakWorldDeltaWire message;
    usize count;
    bool ok;
    if (!delta) return false;
    count = break_world_delta_record_count(delta);
    if (count > UINT32_MAX) {
        break_world_delta_release(delta);
        return false;
    }
    memset(&message, 0, sizeof(message));
    message.kind = BREAK_WORLD_DELTA_WIRE_DELTA;
    message.schema_hash = break_world_delta_target_schema_hash(delta);
    message.level_generation = TEST_LEVEL;
    message.base_snapshot_id = break_world_delta_base_id(delta);
    message.target_snapshot_id = break_world_delta_target_id(delta);
    message.base_tick = break_world_delta_base_tick(delta);
    message.target_tick = break_world_delta_target_tick(delta);
    message.record_count = (u32)count;
    if (count != 0u) {
        message.records = (BreakWorldDeltaRecord *)calloc(count, sizeof(*message.records));
        if (!message.records) {
            break_world_delta_release(delta);
            return false;
        }
        for (usize i = 0u; i < count; ++i) {
            if (!break_world_delta_record_at(delta, i, &message.records[i])) {
                free(message.records);
                break_world_delta_release(delta);
                return false;
            }
        }
    }
    ok = encode_message(&message, out_wire, out_size);
    break_world_delta_release(delta);
    return ok;
}

static bool push_bytes_for_connection(Fixture *fixture, BreakConnectionKey connection,
                                      u64 delta_id, const void *bytes, usize size)
{
    BreakReplicationFragment *fragments = NULL;
    usize count = 0u;
    bool handled = true;
    if (break_replication_fragment_payload(delta_id, fixture->epoch, bytes, size, 23u,
                                           &fragments, &count) !=
        BREAK_REPLICATION_FRAGMENT_OK) {
        return false;
    }
    for (usize i = 0u; i < count; ++i) {
        u8 wire[BREAK_REPLICATION_WIRE_HEADER_SIZE + 64u];
        usize wire_size = 0u;
        BreakNetOwnedMessage message;
        memset(&message, 0, sizeof(message));
        if (break_replication_wire_encode(&fragments[i], wire, sizeof(wire), &wire_size) !=
            BREAK_REPLICATION_FRAGMENT_OK) {
            handled = false;
            break;
        }
        message.message_id = BREAK_NET_MESSAGE_ID_WORLD_DELTA;
        message.protocol_version = BREAK_REPLICATION_WIRE_VERSION;
        message.sequence = (u32)i + 1u;
        message.data = wire;
        message.size = wire_size;
        if (!break_replication_session_handle_message(
                connection, &message, break_world_session_bridge(fixture->session))) {
            handled = false;
            break;
        }
    }
    break_replication_fragments_free(fragments, count);
    return handled;
}

static bool push_bytes(Fixture *fixture, u64 delta_id, const void *bytes, usize size)
{
    return push_bytes_for_connection(fixture, 11u, delta_id, bytes, size);
}

static bool receive_full(Fixture *fixture, const BreakWorldSnapshot *snapshot, u64 delta_id)
{
    u8 *wire = NULL;
    usize size = 0u;
    bool ok = encode_full(snapshot, &wire, &size) && push_bytes(fixture, delta_id, wire, size) &&
              break_world_session_drain(fixture->session, 11u, fixture->remote, 1u) == 1u;
    free(wire);
    return ok;
}

static bool receive_bad_delta(Fixture *fixture, const BreakWorldSnapshot *base,
                              const BreakWorldSnapshot *target, u64 delta_id)
{
    u8 *wire = NULL;
    usize size = 0u;
    bool ok;
    if (!encode_delta(base, target, &wire, &size)) return false;
    wire[24] ^= 1u;
    ok = push_bytes(fixture, delta_id, wire, size) &&
         break_world_session_drain(fixture->session, 11u, fixture->remote, 1u) == 1u;
    free(wire);
    return ok;
}

static bool collect_attempt_for_connection(Fixture *fixture, BreakConnectionKey connection,
                                           AttemptWire *out)
{
    BreakReplicationReassembler *reassembler =
        break_replication_reassembler_create(fixture->epoch);
    BreakNetOwnedMessage message;
    u64 outbound_connection = 0u;
    BreakWorldDeltaWire decoded;
    bool ok = reassembler != NULL;
    memset(out, 0, sizeof(*out));
    while (ok && break_net_reactor_poll_outbound_for_test(
                      fixture->reactor, &outbound_connection, &message) ==
                      BREAK_NET_EVENT_OK) {
        BreakReplicationFragment fragment;
        BreakReplicationReassemblyResult result;
        if (outbound_connection != connection ||
            message.message_id != BREAK_NET_MESSAGE_ID_WORLD_DELTA ||
            break_replication_wire_decode(message.data, message.size, &fragment) !=
                BREAK_REPLICATION_FRAGMENT_OK) {
            break_net_message_release(&message);
            ok = false;
            break;
        }
        result = break_replication_reassembler_push(reassembler, &fragment,
                                                    &out->payload, &out->payload_size);
        if (result == BREAK_REPLICATION_REASSEMBLY_COMPLETE) {
            out->delta_id = fragment.delta_id;
        } else if (result != BREAK_REPLICATION_REASSEMBLY_INCOMPLETE) {
            ok = false;
        }
        break_net_message_release(&message);
    }
    break_replication_reassembler_destroy(reassembler);
    if (!ok || !out->payload ||
        break_world_delta_wire_decode(out->payload, out->payload_size, &decoded) !=
            BREAK_WORLD_DELTA_WIRE_OK) {
        break_replication_reassembly_free(out->payload);
        memset(out, 0, sizeof(*out));
        return false;
    }
    out->kind = decoded.kind;
    out->base_snapshot_id = decoded.base_snapshot_id;
    out->base_tick = decoded.base_tick;
    out->target_snapshot_id = decoded.target_snapshot_id;
    out->target_tick = decoded.target_tick;
    out->level_generation = decoded.level_generation;
    break_world_delta_wire_clear(&decoded);
    return true;
}

static void clear_attempt(AttemptWire *attempt)
{
    break_replication_reassembly_free(attempt->payload);
    memset(attempt, 0, sizeof(*attempt));
}

static bool publish_attempt_for_connection(Fixture *fixture, BreakConnectionKey connection,
                                           u32 value, u64 tick, AttemptWire *out)
{
    if (!set_value(fixture->authoritative, value) ||
        break_world_session_publish(fixture->session, connection, fixture->authoritative,
                                    tick) != BREAK_NET_SEND_OK) {
        return false;
    }
    return collect_attempt_for_connection(fixture, connection, out);
}

static bool publish_attempt(Fixture *fixture, u32 value, u64 tick, AttemptWire *out)
{
    return publish_attempt_for_connection(fixture, 11u, value, tick, out);
}

static bool publish_snapshot_attempt_for_connection(Fixture *fixture,
                                                    BreakConnectionKey connection,
                                                    BreakWorldSnapshot *target,
                                                    u64 level_generation, AttemptWire *out)
{
    if (break_world_session_publish_snapshot(fixture->session, connection, target,
                                             level_generation) != BREAK_NET_SEND_OK) {
        return false;
    }
    return collect_attempt_for_connection(fixture, connection, out);
}

static bool send_control_version_to_session(Fixture *fixture, BreakConnectionKey connection,
                                            u16 outer_version, u16 payload_version,
                                            usize payload_size, u64 level_generation,
                                            const BreakWorldSessionControl *control)
{
    u8 payload[BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2 + 1u];
    BreakNetOwnedMessage message;
    memset(payload, 0, sizeof(payload));
    memcpy(payload, "BRWC", 4u);
    put16(payload + 4u, payload_version);
    put16(payload + 6u, (u16)control->kind);
    put64(payload + 8u, control->delta_id);
    put64(payload + 16u, control->target_snapshot_id);
    put64(payload + 24u, control->target_tick);
    put64(payload + 32u, level_generation);
    memset(&message, 0, sizeof(message));
    message.message_id = BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
    message.protocol_version = outer_version;
    message.sequence = 1u;
    message.data = payload;
    message.size = payload_size;
    return break_world_session_handle_control(connection, &message, fixture->session);
}

static bool send_control_to_session(Fixture *fixture,
                                    const BreakWorldSessionControl *control)
{
    return send_control_version_to_session(fixture, 11u, 1u, 1u,
                                           BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE, 0u,
                                           control);
}

static bool send_control_v2_to_session(Fixture *fixture, BreakConnectionKey connection,
                                       u64 level_generation,
                                       const BreakWorldSessionControl *control)
{
    return send_control_version_to_session(fixture, connection, 2u, 2u,
                                           BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2,
                                           level_generation, control);
}

static bool ack_attempt_for_connection(Fixture *fixture, BreakConnectionKey connection,
                                       const AttemptWire *attempt, u16 version,
                                       u64 level_generation)
{
    BreakWorldSessionControl control;
    memset(&control, 0, sizeof(control));
    control.kind = BREAK_WORLD_SESSION_CONTROL_ACK;
    control.delta_id = attempt->delta_id;
    control.target_snapshot_id = attempt->target_snapshot_id;
    control.target_tick = attempt->target_tick;
    control.level_generation = level_generation;
    if (version == 1u) {
        return send_control_version_to_session(fixture, connection, 1u, 1u,
                                               BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE, 0u,
                                               &control);
    }
    return send_control_version_to_session(fixture, connection, version, version,
                                           version == 2u
                                               ? BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2
                                               : BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE,
                                           level_generation, &control);
}

static bool ack_attempt(Fixture *fixture, const AttemptWire *attempt)
{
    return ack_attempt_for_connection(fixture, 11u, attempt, 1u, 0u);
}

static bool ack_attempt_v2(Fixture *fixture, BreakConnectionKey connection,
                           const AttemptWire *attempt, u64 level_generation)
{
    return ack_attempt_for_connection(fixture, connection, attempt, 2u, level_generation);
}

static bool invalid_snapshot_publish_preserves_state(
    Fixture *fixture, BreakConnectionKey connection, BreakWorldSnapshot *target,
    u64 level_generation, const BreakWorldSessionSenderState *before,
    const BreakWorldSessionStats *stats_before)
{
    BreakWorldSessionSenderState after;
    BreakWorldSessionStats stats_after;
    if (break_world_session_publish_snapshot(fixture->session, connection, target,
                                             level_generation) != BREAK_NET_SEND_INVALID) {
        return false;
    }
    if (!break_world_session_sender_state(fixture->session, connection, &after)) return false;
    break_world_session_stats(fixture->session, &stats_after);
    return memcmp(before, &after, sizeof(after)) == 0 &&
           memcmp(stats_before, &stats_after, sizeof(stats_after)) == 0 &&
           break_net_reactor_outbound_count(fixture->reactor) == 0u;
}

static void clear_controls(Fixture *fixture)
{
    BreakWorldSessionControl control;
    while (break_world_session_poll_control(fixture->session, 11u, &control)) {
    }
}

TEST(world_session_need_full_is_rate_limited_and_control_wire_has_last_good)
{
    Fixture fixture;
    BreakWorldSnapshot *base;
    BreakWorldSnapshot *target;
    BreakWorldSessionControl control;
    BreakWorldSessionStats stats;
    BreakNetOwnedMessage outbound;
    u64 outbound_connection = 0u;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(set_value(fixture.authoritative, 10u));
    base = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(base);
    ASSERT_TRUE(receive_full(&fixture, base, 90u));
    clear_controls(&fixture);

    ASSERT_TRUE(set_value(fixture.authoritative, 11u));
    target = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 20u);
    ASSERT_NOT_NULL(target);
    ASSERT_TRUE(receive_bad_delta(&fixture, base, target, 91u));
    break_world_snapshot_release(target);
    ASSERT_TRUE(break_world_session_poll_control(fixture.session, 11u, &control));
    ASSERT_EQ(control.kind, BREAK_WORLD_SESSION_CONTROL_NEED_FULL);
    ASSERT_EQ(control.delta_id, 0u);
    ASSERT_EQ(control.target_snapshot_id, break_world_snapshot_id(base));
    ASSERT_EQ(control.target_tick, 10u);
    ASSERT_EQ(break_world_session_send_control(fixture.session, 11u, &control),
              BREAK_NET_SEND_OK);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &outbound_connection, &outbound),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_WORLD_CONTROL);
    ASSERT_EQ(outbound.protocol_version, 1u);
    ASSERT_EQ(outbound.size, (usize)BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE);
    ASSERT_TRUE(memcmp(outbound.data, "BRWC", 4u) == 0);
    ASSERT_EQ(get64((const u8 *)outbound.data + 16u), break_world_snapshot_id(base));
    ASSERT_EQ(get64((const u8 *)outbound.data + 24u), 10u);
    break_net_message_release(&outbound);
    ASSERT_FALSE(break_world_session_poll_control(fixture.session, 11u, &control));

    target = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 21u);
    ASSERT_NOT_NULL(target);
    ASSERT_TRUE(receive_bad_delta(&fixture, base, target, 92u));
    break_world_snapshot_release(target);
    ASSERT_FALSE(break_world_session_poll_control(fixture.session, 11u, &control));
    break_world_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.need_full_packets, 2u);
    ASSERT_EQ(stats.need_full_suppressed, 1u);

    target = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 25u);
    ASSERT_NOT_NULL(target);
    ASSERT_TRUE(receive_bad_delta(&fixture, base, target, 93u));
    break_world_snapshot_release(target);
    ASSERT_TRUE(break_world_session_poll_control(fixture.session, 11u, &control));
    ASSERT_EQ(control.kind, BREAK_WORLD_SESSION_CONTROL_NEED_FULL);
    ASSERT_EQ(control.target_snapshot_id, break_world_snapshot_id(base));
    break_world_snapshot_release(base);
    fixture_dispose(&fixture);
}

TEST(world_session_ack_trims_history_and_need_full_publishes_fresh_full)
{
    Fixture fixture;
    AttemptWire first;
    AttemptWire second;
    AttemptWire third;
    AttemptWire fourth;
    AttemptWire fifth;
    BreakWorldSessionSenderState state;
    BreakWorldSessionControl recovery;
    BreakWorldSessionStats stats;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &first));
    ASSERT_EQ(first.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(first.delta_id, 1u);
    ASSERT_TRUE(ack_attempt(&fixture, &first));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.confirmed_snapshot_id, first.target_snapshot_id);

    ASSERT_TRUE(publish_attempt(&fixture, 11u, 20u, &second));
    ASSERT_EQ(second.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(second.base_snapshot_id, first.target_snapshot_id);
    ASSERT_TRUE(publish_attempt(&fixture, 12u, 30u, &third));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 2u);
    ASSERT_EQ(state.history_bytes, second.payload_size + third.payload_size);
    ASSERT_TRUE(ack_attempt(&fixture, &second));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 1u);
    ASSERT_EQ(state.history_bytes, third.payload_size);
    ASSERT_EQ(state.confirmed_snapshot_id, second.target_snapshot_id);

    memset(&recovery, 0, sizeof(recovery));
    recovery.kind = BREAK_WORLD_SESSION_CONTROL_NEED_FULL;
    recovery.target_snapshot_id = second.target_snapshot_id;
    recovery.target_tick = second.target_tick;
    ASSERT_TRUE(send_control_to_session(&fixture, &recovery));
    ASSERT_TRUE(publish_attempt(&fixture, 13u, 40u, &fourth));
    ASSERT_EQ(fourth.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(fourth.delta_id, 4u);
    ASSERT_EQ(fourth.base_snapshot_id, 0u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 1u);
    ASSERT_EQ(state.history_bytes, fourth.payload_size);
    ASSERT_EQ(state.confirmed_snapshot_id, 0u);
    ASSERT_EQ(state.next_delta_id, 5u);

    ASSERT_TRUE(ack_attempt(&fixture, &fourth));
    ASSERT_TRUE(publish_attempt(&fixture, 14u, 50u, &fifth));
    ASSERT_EQ(fifth.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(fifth.base_snapshot_id, fourth.target_snapshot_id);
    break_world_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.published_full_packets, 2u);
    ASSERT_EQ(stats.published_delta_packets, 3u);
    ASSERT_EQ(stats.acknowledged_packets, 3u);
    clear_attempt(&fifth);
    clear_attempt(&fourth);
    clear_attempt(&third);
    clear_attempt(&second);
    clear_attempt(&first);
    fixture_dispose(&fixture);
}

TEST(world_session_sender_state_reports_force_full_until_full_is_sent)
{
    Fixture fixture;
    AttemptWire first;
    AttemptWire recovered;
    BreakWorldSessionSenderState state;
    BreakWorldSessionControl recovery;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_FALSE(state.force_full);
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &first));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_FALSE(state.force_full);

    memset(&recovery, 0, sizeof(recovery));
    recovery.kind = BREAK_WORLD_SESSION_CONTROL_NEED_FULL;
    recovery.target_snapshot_id = first.target_snapshot_id;
    recovery.target_tick = first.target_tick;
    ASSERT_TRUE(send_control_to_session(&fixture, &recovery));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_TRUE(state.force_full);
    ASSERT_EQ(state.history_count, 1u);

    ASSERT_TRUE(publish_attempt(&fixture, 11u, 20u, &recovered));
    ASSERT_EQ(recovered.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_FALSE(state.force_full);

    ASSERT_TRUE(break_world_session_rebaseline(fixture.session, TEST_LEVEL + 1u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_TRUE(state.force_full);
    clear_attempt(&recovered);
    clear_attempt(&first);
    fixture_dispose(&fixture);
}

TEST(world_session_ack_after_need_full_does_not_reuse_unconfirmed_baseline)
{
    Fixture fixture;
    AttemptWire initial;
    AttemptWire first;
    AttemptWire second;
    AttemptWire recovered;
    BreakWorldSnapshot *receiver_first;
    BreakWorldSnapshot *receiver_second;
    BreakWorldSessionControl recovery;
    BreakWorldSessionSenderState state;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(publish_attempt(&fixture, 5u, 5u, &initial));
    ASSERT_TRUE(ack_attempt(&fixture, &initial));
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &first));
    receiver_first = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(receiver_first);
    ASSERT_TRUE(receive_full(&fixture, receiver_first, 90u));
    ASSERT_TRUE(publish_attempt(&fixture, 20u, 20u, &second));
    receiver_second = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 20u);
    ASSERT_NOT_NULL(receiver_second);
    ASSERT_TRUE(receive_bad_delta(&fixture, receiver_first, receiver_second, 91u));
    ASSERT_TRUE(break_world_session_poll_control(fixture.session, 11u, &recovery));
    ASSERT_EQ(recovery.kind, BREAK_WORLD_SESSION_CONTROL_NEED_FULL);
    ASSERT_EQ(recovery.target_snapshot_id, first.target_snapshot_id);
    ASSERT_TRUE(send_control_to_session(&fixture, &recovery));
    ASSERT_TRUE(ack_attempt(&fixture, &first));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 1u);
    ASSERT_EQ(state.confirmed_snapshot_id, first.target_snapshot_id);

    ASSERT_TRUE(publish_attempt(&fixture, 30u, 30u, &recovered));
    ASSERT_EQ(recovered.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(recovered.delta_id, 4u);
    ASSERT_EQ(recovered.base_snapshot_id, 0u);
    ASSERT_NEQ(recovered.base_snapshot_id, second.target_snapshot_id);
    clear_attempt(&recovered);
    break_world_snapshot_release(receiver_second);
    break_world_snapshot_release(receiver_first);
    clear_attempt(&second);
    clear_attempt(&first);
    clear_attempt(&initial);
    fixture_dispose(&fixture);
}

static void check_history_fallback(bool byte_limited)
{
    Fixture fixture;
    AttemptWire initial;
    AttemptWire second;
    AttemptWire third;
    AttemptWire fourth;
    BreakWorldSessionSenderState state;
    usize entries = byte_limited ? 8u : 2u;
    usize bytes = byte_limited ? 128u : 16384u;

    ASSERT_TRUE(fixture_init_scaled(&fixture, entries, bytes, 4096u, 4096u, 8u, 64u));
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &initial));
    ASSERT_TRUE(ack_attempt(&fixture, &initial));
    ASSERT_TRUE(publish_attempt(&fixture, 11u, 20u, &second));
    ASSERT_EQ(second.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_TRUE(publish_attempt(&fixture, 12u, 30u, &third));
    if (!byte_limited) {
        ASSERT_EQ(third.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
        ASSERT_TRUE(publish_attempt(&fixture, 13u, 40u, &fourth));
    } else {
        fourth = third;
        memset(&third, 0, sizeof(third));
    }
    ASSERT_EQ(fourth.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 1u);
    ASSERT_EQ(state.history_bytes, fourth.payload_size);
    if (!byte_limited) clear_attempt(&third);
    clear_attempt(&fourth);
    clear_attempt(&second);
    clear_attempt(&initial);
    fixture_dispose(&fixture);
}

TEST(world_session_history_count_and_byte_limits_fall_back_to_full)
{
    check_history_fallback(false);
    check_history_fallback(true);
}

TEST(world_session_packet_limit_rejects_without_allocating_history)
{
    Fixture fixture;
    BreakWorldSessionSenderState state;

    ASSERT_TRUE(fixture_init_scaled(&fixture, 4u, 16384u, 80u, 4096u, 8u, 64u));
    ASSERT_TRUE(set_value(fixture.authoritative, 10u));
    ASSERT_EQ(break_world_session_publish(fixture.session, 11u, fixture.authoritative, 10u),
              BREAK_NET_SEND_INVALID);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.history_bytes, 0u);
    ASSERT_EQ(state.next_delta_id, 1u);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    fixture_dispose(&fixture);
}

TEST(world_session_fragment_count_invalid_releases_attempt)
{
    Fixture fixture;
    BreakWorldSessionSenderState state;

    ASSERT_TRUE(fixture_init_scaled(&fixture, 4u, 16384u, 4096u, 64u, 8u, 1u));
    ASSERT_TRUE(set_value(fixture.authoritative, 42u));
    ASSERT_EQ(break_world_session_publish(fixture.session, 11u, fixture.authoritative, 10u),
              BREAK_NET_SEND_INVALID);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_FALSE(state.attempt_pending);
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.history_bytes, 0u);
    ASSERT_EQ(state.next_delta_id, 1u);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    fixture_dispose(&fixture);
}

TEST(world_session_overload_resumes_same_immutable_attempt)
{
    Fixture fixture;
    BreakWorldSnapshot *expected;
    BreakWorldSessionSenderState state;
    BreakNetOwnedMessage outbound;
    u64 outbound_connection = 0u;
    u8 first_wire[256];
    usize first_size = 0u;
    u8 *expected_wire = NULL;
    usize expected_size = 0u;
    u8 *payload = NULL;
    usize payload_size = 0u;
    BreakReplicationReassembler *reassembler;
    bool found_first = false;

    ASSERT_TRUE(fixture_init_scaled(&fixture, 4u, 16384u, 4096u, 64u, 8u, 64u));
    ASSERT_TRUE(set_value(fixture.authoritative, 42u));
    expected = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(expected);
    ASSERT_TRUE(encode_full(expected, &expected_wire, &expected_size));
    ASSERT_TRUE(expected_size > 64u);
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY - 1u; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, 11u,
                                         BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(break_world_session_publish(fixture.session, 11u, fixture.authoritative, 10u),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_TRUE(state.attempt_pending);
    ASSERT_EQ(state.next_delta_id, 2u);
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_TRUE(set_value(fixture.authoritative, 99u));

    while (break_net_reactor_poll_outbound_for_test(
               fixture.reactor, &outbound_connection, &outbound) == BREAK_NET_EVENT_OK) {
        if (outbound.message_id == BREAK_NET_MESSAGE_ID_WORLD_DELTA) {
            ASSERT_FALSE(found_first);
            ASSERT_TRUE(outbound.size <= sizeof(first_wire));
            memcpy(first_wire, outbound.data, outbound.size);
            first_size = outbound.size;
            found_first = true;
        }
        break_net_message_release(&outbound);
    }
    ASSERT_TRUE(found_first);
    ASSERT_EQ(break_world_session_publish(fixture.session, 11u, fixture.authoritative, 999u),
              BREAK_NET_SEND_OK);

    reassembler = break_replication_reassembler_create(fixture.epoch);
    ASSERT_NOT_NULL(reassembler);
    {
        BreakReplicationFragment fragment;
        ASSERT_EQ(break_replication_wire_decode(first_wire, first_size, &fragment),
                  BREAK_REPLICATION_FRAGMENT_OK);
        ASSERT_EQ(fragment.delta_id, 1u);
        ASSERT_EQ(break_replication_reassembler_push(reassembler, &fragment,
                                                     &payload, &payload_size),
                  BREAK_REPLICATION_REASSEMBLY_INCOMPLETE);
    }
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &outbound_connection, &outbound),
              BREAK_NET_EVENT_OK);
    {
        BreakReplicationFragment fragment;
        ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_WORLD_DELTA);
        ASSERT_EQ(break_replication_wire_decode(outbound.data, outbound.size, &fragment),
                  BREAK_REPLICATION_FRAGMENT_OK);
        ASSERT_EQ(fragment.delta_id, 1u);
        ASSERT_EQ(break_replication_reassembler_push(reassembler, &fragment,
                                                     &payload, &payload_size),
                  BREAK_REPLICATION_REASSEMBLY_COMPLETE);
    }
    break_net_message_release(&outbound);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    ASSERT_EQ(payload_size, expected_size);
    ASSERT_TRUE(memcmp(payload, expected_wire, expected_size) == 0);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_FALSE(state.attempt_pending);
    ASSERT_EQ(state.history_count, 1u);
    ASSERT_EQ(state.history_bytes, expected_size);
    break_replication_reassembly_free(payload);
    break_replication_reassembler_destroy(reassembler);
    free(expected_wire);
    break_world_snapshot_release(expected);
    fixture_dispose(&fixture);
}

TEST(world_session_sender_state_reports_actual_active_snapshot_attempt)
{
    Fixture fixture;
    BreakWorldSnapshot *e1 = NULL, *e2 = NULL, *e3 = NULL;
    BreakWorldSessionSenderState state;
    AttemptWire resumed;
    BreakNetOwnedMessage outbound;
    u64 outbound_key = 0u;

    ASSERT_TRUE(fixture_init_scaled(&fixture, 4u, 16384u, 4096u, 64u, 8u, 64u));
    ASSERT_TRUE(set_value(fixture.authoritative, 42u));
    e1 = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_TRUE(set_value(fixture.authoritative, 99u));
    e2 = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 20u);
    ASSERT_TRUE(set_value(fixture.authoritative, 123u));
    e3 = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 30u);
    ASSERT_NOT_NULL(e1);
    ASSERT_NOT_NULL(e2);
    ASSERT_NOT_NULL(e3);

    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, 11u,
                                         BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(break_world_session_publish_snapshot(fixture.session, 11u, e1, TEST_LEVEL),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_TRUE(state.attempt_pending);
    ASSERT_EQ(state.attempt_target_snapshot_id, break_world_snapshot_id(e1));
    ASSERT_EQ(state.attempt_target_tick, 10u);

    /* E2 与错误 level 都不能替换 active E1。 */
    ASSERT_EQ(break_world_session_publish_snapshot(fixture.session, 11u, e2, TEST_LEVEL),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.attempt_target_snapshot_id, break_world_snapshot_id(e1));
    ASSERT_EQ(state.attempt_target_tick, 10u);
    ASSERT_EQ(break_world_session_publish_snapshot(fixture.session, 11u, e2, 8u),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.attempt_target_snapshot_id, break_world_snapshot_id(e1));
    ASSERT_EQ(state.attempt_target_tick, 10u);

    while (break_net_reactor_poll_outbound_for_test(
               fixture.reactor, &outbound_key, &outbound) == BREAK_NET_EVENT_OK) {
        ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_PING);
        break_net_message_release(&outbound);
    }
    ASSERT_EQ(break_world_session_publish_snapshot(fixture.session, 11u, e2, 8u),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &resumed));
    ASSERT_EQ(resumed.target_snapshot_id, break_world_snapshot_id(e1));
    ASSERT_EQ(resumed.target_tick, 10u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_FALSE(state.attempt_pending);
    ASSERT_EQ(state.attempt_target_snapshot_id, 0u);
    ASSERT_EQ(state.attempt_target_tick, 0u);
    clear_attempt(&resumed);

    /* close/reopen 后身份归零。 */
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, 11u,
                                         BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(break_world_session_publish_snapshot(fixture.session, 11u, e2, TEST_LEVEL),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_world_session_close(fixture.session, 11u));
    ASSERT_FALSE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.attempt_target_snapshot_id, 0u);
    ASSERT_EQ(state.attempt_target_tick, 0u);
    while (break_net_reactor_poll_outbound_for_test(
               fixture.reactor, &outbound_key, &outbound) == BREAK_NET_EVENT_OK) {
        break_net_message_release(&outbound);
    }
    ASSERT_TRUE(break_world_session_open(fixture.session, 11u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_FALSE(state.attempt_pending);
    ASSERT_EQ(state.attempt_target_snapshot_id, 0u);
    ASSERT_EQ(state.attempt_target_tick, 0u);

    /* rebaseline 复用现有 attempt 清理路径，也必须归零。 */
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, 11u,
                                         BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(break_world_session_publish_snapshot(fixture.session, 11u, e3, TEST_LEVEL),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_TRUE(state.attempt_pending);
    ASSERT_EQ(state.attempt_target_snapshot_id, break_world_snapshot_id(e3));
    ASSERT_EQ(state.attempt_target_tick, 30u);
    ASSERT_TRUE(break_world_session_rebaseline(fixture.session, 8u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_FALSE(state.attempt_pending);
    ASSERT_EQ(state.attempt_target_snapshot_id, 0u);
    ASSERT_EQ(state.attempt_target_tick, 0u);

    break_world_snapshot_release(e3);
    break_world_snapshot_release(e2);
    break_world_snapshot_release(e1);
    fixture_dispose(&fixture);
}

TEST(world_session_reconnect_clears_sender_receiver_and_rate_state)
{
    Fixture fixture;
    AttemptWire first;
    AttemptWire reopened;
    BreakWorldSnapshot *receiver_base;
    BreakWorldSnapshot *receiver_target;
    BreakWorldSessionControl control;
    BreakWorldSessionSenderState state;
    BreakNetOwnedMessage outbound;
    u64 outbound_connection = 0u;
    u64 baseline_id = 99u;
    u64 baseline_tick = 99u;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &first));
    receiver_base = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(receiver_base);
    ASSERT_TRUE(receive_full(&fixture, receiver_base, 90u));
    ASSERT_TRUE(ack_attempt(&fixture, &first));
    ASSERT_TRUE(set_value(fixture.authoritative, 20u));
    receiver_target = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 20u);
    ASSERT_NOT_NULL(receiver_target);
    ASSERT_TRUE(receive_bad_delta(&fixture, receiver_base, receiver_target, 91u));
    ASSERT_TRUE(break_world_session_baseline(fixture.session, 11u,
                                             &baseline_id, &baseline_tick));
    ASSERT_EQ(baseline_id, first.target_snapshot_id);
    ASSERT_EQ(baseline_tick, 10u);
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, 11u,
                                         BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(break_world_session_publish(fixture.session, 11u, fixture.authoritative, 30u),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_TRUE(state.attempt_pending);
    ASSERT_EQ(state.next_delta_id, 3u);
    ASSERT_EQ(state.confirmed_snapshot_id, first.target_snapshot_id);
    ASSERT_TRUE(break_world_session_close(fixture.session, 11u));
    ASSERT_FALSE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.next_delta_id, 0u);
    while (break_net_reactor_poll_outbound_for_test(
               fixture.reactor, &outbound_connection, &outbound) == BREAK_NET_EVENT_OK) {
        break_net_message_release(&outbound);
    }
    ASSERT_TRUE(break_world_session_open(fixture.session, 11u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.history_bytes, 0u);
    ASSERT_EQ(state.confirmed_snapshot_id, 0u);
    ASSERT_EQ(state.confirmed_tick, 0u);
    ASSERT_EQ(state.next_delta_id, 1u);
    ASSERT_FALSE(state.attempt_pending);
    ASSERT_TRUE(break_world_session_baseline(fixture.session, 11u,
                                             &baseline_id, &baseline_tick));
    ASSERT_EQ(baseline_id, 0u);
    ASSERT_EQ(baseline_tick, 0u);
    ASSERT_FALSE(break_world_session_poll_control(fixture.session, 11u, &control));
    ASSERT_TRUE(publish_attempt(&fixture, 40u, 40u, &reopened));
    ASSERT_EQ(reopened.delta_id, 1u);
    ASSERT_EQ(reopened.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    clear_attempt(&reopened);
    break_world_snapshot_release(receiver_target);
    break_world_snapshot_release(receiver_base);
    clear_attempt(&first);
    fixture_dispose(&fixture);
}

TEST(world_session_rebaseline_resets_sender_and_requires_current_ack)
{
    Fixture fixture;
    AttemptWire initial;
    AttemptWire old_delta;
    AttemptWire recovered;
    AttemptWire delta;
    BreakWorldSessionSenderState state;
    BreakWorldSessionStats before;
    BreakWorldSessionStats after;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &initial));
    ASSERT_EQ(initial.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(initial.level_generation, TEST_LEVEL);
    ASSERT_TRUE(ack_attempt(&fixture, &initial));
    ASSERT_TRUE(publish_attempt(&fixture, 11u, 20u, &old_delta));
    ASSERT_EQ(old_delta.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 1u);
    ASSERT_EQ(state.confirmed_snapshot_id, initial.target_snapshot_id);
    ASSERT_EQ(state.next_delta_id, 3u);
    break_world_session_stats(fixture.session, &before);

    ASSERT_TRUE(break_world_session_rebaseline(fixture.session, 8u));
    ASSERT_EQ(break_world_session_level_generation(fixture.session), 8u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.history_bytes, 0u);
    ASSERT_EQ(state.confirmed_snapshot_id, 0u);
    ASSERT_EQ(state.confirmed_tick, 0u);
    ASSERT_EQ(state.next_delta_id, 1u);
    ASSERT_FALSE(state.attempt_pending);
    break_world_session_stats(fixture.session, &after);
    ASSERT_TRUE(memcmp(&before, &after, sizeof(before)) == 0);

    fixture.epoch = break_world_session_stream_epoch(
        TEST_PROTOCOL, break_schema_hash(fixture.schemas), 8u);
    ASSERT_TRUE(publish_attempt(&fixture, 11u, 20u, &recovered));
    ASSERT_EQ(recovered.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(recovered.delta_id, 1u);
    ASSERT_EQ(recovered.level_generation, 8u);
    ASSERT_EQ(recovered.target_snapshot_id, old_delta.target_snapshot_id);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 1u);
    ASSERT_EQ(state.confirmed_snapshot_id, 0u);
    ASSERT_EQ(state.next_delta_id, 2u);
    ASSERT_TRUE(ack_attempt_v2(&fixture, 11u, &recovered, 8u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.confirmed_snapshot_id, recovered.target_snapshot_id);

    ASSERT_TRUE(publish_attempt(&fixture, 12u, 30u, &delta));
    ASSERT_EQ(delta.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(delta.delta_id, 2u);
    ASSERT_EQ(delta.base_snapshot_id, recovered.target_snapshot_id);
    ASSERT_EQ(delta.level_generation, 8u);
    break_world_session_stats(fixture.session, &after);
    ASSERT_EQ(after.published_full_packets, 2u);
    ASSERT_EQ(after.published_delta_packets, 2u);
    ASSERT_EQ(after.acknowledged_packets, 2u);

    clear_attempt(&delta);
    clear_attempt(&recovered);
    clear_attempt(&old_delta);
    clear_attempt(&initial);
    fixture_dispose(&fixture);
}

TEST(world_session_rebaseline_discards_old_overload_attempt)
{
    Fixture fixture;
    AttemptWire recovered;
    BreakWorldSessionSenderState state;
    BreakNetOwnedMessage outbound;
    u64 outbound_connection = 0u;

    ASSERT_TRUE(fixture_init_scaled(&fixture, 4u, 16384u, 4096u, 64u, 8u, 64u));
    ASSERT_TRUE(set_value(fixture.authoritative, 42u));
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY - 1u; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, 11u,
                                         BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(break_world_session_publish(fixture.session, 11u, fixture.authoritative, 10u),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_TRUE(state.attempt_pending);
    ASSERT_EQ(state.next_delta_id, 2u);

    ASSERT_TRUE(break_world_session_rebaseline(fixture.session, 8u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_FALSE(state.attempt_pending);
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.confirmed_snapshot_id, 0u);
    ASSERT_EQ(state.next_delta_id, 1u);
    while (break_net_reactor_poll_outbound_for_test(
               fixture.reactor, &outbound_connection, &outbound) == BREAK_NET_EVENT_OK) {
        break_net_message_release(&outbound);
    }
    fixture.epoch = break_world_session_stream_epoch(
        TEST_PROTOCOL, break_schema_hash(fixture.schemas), 8u);
    ASSERT_TRUE(publish_attempt(&fixture, 43u, 20u, &recovered));
    ASSERT_EQ(recovered.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(recovered.delta_id, 1u);
    ASSERT_EQ(recovered.target_tick, 20u);
    ASSERT_EQ(recovered.level_generation, 8u);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    clear_attempt(&recovered);
    fixture_dispose(&fixture);
}

TEST(world_session_rebaseline_rejects_stale_v1_v2_control_collisions)
{
    Fixture fixture;
    AttemptWire old_full;
    AttemptWire new_full;
    AttemptWire delta;
    BreakWorldSessionControl old_ack;
    BreakWorldSessionControl old_need_full;
    BreakWorldSessionSenderState before;
    BreakWorldSessionSenderState after;
    BreakWorldSessionStats stats;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &old_full));
    ASSERT_TRUE(break_world_session_rebaseline(fixture.session, 8u));
    fixture.epoch = break_world_session_stream_epoch(
        TEST_PROTOCOL, break_schema_hash(fixture.schemas), 8u);
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &new_full));
    ASSERT_EQ(old_full.delta_id, 1u);
    ASSERT_EQ(new_full.delta_id, old_full.delta_id);
    ASSERT_EQ(new_full.target_snapshot_id, old_full.target_snapshot_id);
    ASSERT_EQ(new_full.target_tick, old_full.target_tick);
    ASSERT_EQ(old_full.level_generation, TEST_LEVEL);
    ASSERT_EQ(new_full.level_generation, 8u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &before));
    ASSERT_EQ(before.history_count, 1u);
    ASSERT_EQ(before.confirmed_snapshot_id, 0u);

    memset(&old_ack, 0, sizeof(old_ack));
    old_ack.kind = BREAK_WORLD_SESSION_CONTROL_ACK;
    old_ack.delta_id = old_full.delta_id;
    old_ack.target_snapshot_id = old_full.target_snapshot_id;
    old_ack.target_tick = old_full.target_tick;
    old_ack.level_generation = TEST_LEVEL;
    memset(&old_need_full, 0, sizeof(old_need_full));
    old_need_full.kind = BREAK_WORLD_SESSION_CONTROL_NEED_FULL;
    old_need_full.target_snapshot_id = old_full.target_snapshot_id;
    old_need_full.target_tick = old_full.target_tick;
    old_need_full.level_generation = TEST_LEVEL;

    ASSERT_FALSE(send_control_to_session(&fixture, &old_ack));
    ASSERT_FALSE(send_control_to_session(&fixture, &old_need_full));
    ASSERT_FALSE(send_control_v2_to_session(&fixture, 11u, TEST_LEVEL, &old_ack));
    ASSERT_FALSE(send_control_v2_to_session(&fixture, 11u, TEST_LEVEL, &old_need_full));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &after));
    ASSERT_TRUE(memcmp(&before, &after, sizeof(before)) == 0);

    ASSERT_TRUE(send_control_v2_to_session(&fixture, 11u, 8u, &old_ack));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &after));
    ASSERT_EQ(after.history_count, 0u);
    ASSERT_EQ(after.confirmed_snapshot_id, new_full.target_snapshot_id);
    ASSERT_TRUE(publish_attempt(&fixture, 11u, 20u, &delta));
    ASSERT_EQ(delta.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(delta.delta_id, 2u);
    break_world_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.acknowledged_packets, 1u);
    ASSERT_EQ(stats.published_full_packets, 2u);
    ASSERT_EQ(stats.published_delta_packets, 1u);

    clear_attempt(&delta);
    clear_attempt(&new_full);
    clear_attempt(&old_full);
    fixture_dispose(&fixture);
}

TEST(world_session_rebaseline_multi_connection_ack_is_independent)
{
    Fixture fixture;
    AttemptWire a_full;
    AttemptWire b_full;
    AttemptWire a_delta;
    AttemptWire b_next;
    BreakWorldSessionSenderState a_state;
    BreakWorldSessionSenderState b_state;
    BreakWorldSessionStats stats;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_open(fixture.session, 22u));
    ASSERT_TRUE(break_world_session_rebaseline(fixture.session, 8u));
    fixture.epoch = break_world_session_stream_epoch(
        TEST_PROTOCOL, break_schema_hash(fixture.schemas), 8u);
    ASSERT_TRUE(publish_attempt_for_connection(&fixture, 11u, 10u, 10u, &a_full));
    ASSERT_TRUE(publish_attempt_for_connection(&fixture, 22u, 10u, 10u, &b_full));
    ASSERT_EQ(a_full.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(b_full.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(a_full.delta_id, 1u);
    ASSERT_EQ(b_full.delta_id, 1u);

    ASSERT_TRUE(ack_attempt_v2(&fixture, 11u, &a_full, 8u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_state));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(a_state.history_count, 0u);
    ASSERT_EQ(a_state.confirmed_snapshot_id, a_full.target_snapshot_id);
    ASSERT_EQ(b_state.history_count, 1u);
    ASSERT_EQ(b_state.confirmed_snapshot_id, 0u);

    ASSERT_TRUE(publish_attempt_for_connection(&fixture, 11u, 11u, 20u, &a_delta));
    ASSERT_TRUE(publish_attempt_for_connection(&fixture, 22u, 11u, 20u, &b_next));
    ASSERT_EQ(a_delta.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(a_delta.delta_id, 2u);
    ASSERT_EQ(b_next.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(b_next.delta_id, 2u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(b_state.confirmed_snapshot_id, 0u);
    ASSERT_EQ(b_state.history_count, 1u);
    break_world_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.acknowledged_packets, 1u);
    ASSERT_EQ(stats.published_full_packets, 3u);
    ASSERT_EQ(stats.published_delta_packets, 1u);

    clear_attempt(&b_next);
    clear_attempt(&a_delta);
    clear_attempt(&b_full);
    clear_attempt(&a_full);
    fixture_dispose(&fixture);
}

TEST(world_session_control_send_uses_exact_v1_and_v2_wire)
{
    static const u8 expected_v1[BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE] = {
        0x42, 0x52, 0x57, 0x43, 0x01, 0x00, 0x02, 0x00,
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    static const u8 expected_v2[BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2] = {
        0x42, 0x52, 0x57, 0x43, 0x02, 0x00, 0x02, 0x00,
        0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x02, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x03, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x08, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
    };
    Fixture fixture;
    BreakWorldSessionControl control;
    BreakNetOwnedMessage outbound;
    u64 outbound_connection = 0u;

    ASSERT_EQ(BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE, 32u);
    ASSERT_EQ(BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2, 40u);
    ASSERT_TRUE(fixture_init(&fixture));
    memset(&control, 0, sizeof(control));
    control.kind = BREAK_WORLD_SESSION_CONTROL_ACK;
    control.delta_id = 1u;
    control.target_snapshot_id = 2u;
    control.target_tick = 3u;
    ASSERT_EQ(break_world_session_send_control(fixture.session, 11u, &control),
              BREAK_NET_SEND_OK);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &outbound_connection, &outbound), BREAK_NET_EVENT_OK);
    ASSERT_EQ(outbound_connection, 11u);
    ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_WORLD_CONTROL);
    ASSERT_EQ(outbound.protocol_version, 1u);
    ASSERT_EQ(outbound.correlation_id, 0u);
    ASSERT_EQ(outbound.size, 32u);
    ASSERT_TRUE(memcmp(outbound.data, expected_v1, sizeof(expected_v1)) == 0);
    break_net_message_release(&outbound);

    control.level_generation = TEST_LEVEL;
    ASSERT_EQ(break_world_session_send_control_correlated(
                  fixture.session, 11u, &control, UINT64_C(0xF123456789ABCDEF)),
              BREAK_NET_SEND_OK);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &outbound_connection, &outbound), BREAK_NET_EVENT_OK);
    ASSERT_EQ(outbound.protocol_version, 1u);
    ASSERT_EQ(outbound.correlation_id, UINT64_C(0xF123456789ABCDEF));
    ASSERT_EQ(outbound.size, 32u);
    ASSERT_TRUE(memcmp(outbound.data, expected_v1, sizeof(expected_v1)) == 0);
    break_net_message_release(&outbound);
    control.level_generation = 8u;
    ASSERT_EQ(break_world_session_send_control(fixture.session, 11u, &control),
              BREAK_NET_SEND_INVALID);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);

    ASSERT_TRUE(break_world_session_rebaseline(fixture.session, 8u));
    control.level_generation = 0u;
    ASSERT_EQ(break_world_session_send_control(fixture.session, 11u, &control),
              BREAK_NET_SEND_INVALID);
    control.level_generation = TEST_LEVEL;
    ASSERT_EQ(break_world_session_send_control(fixture.session, 11u, &control),
              BREAK_NET_SEND_INVALID);
    control.level_generation = 9u;
    ASSERT_EQ(break_world_session_send_control(fixture.session, 11u, &control),
              BREAK_NET_SEND_INVALID);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    control.level_generation = 8u;
    ASSERT_EQ(break_world_session_send_control_correlated(
                  fixture.session, 11u, &control, UINT64_C(0xE123456789ABCDEF)),
              BREAK_NET_SEND_OK);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &outbound_connection, &outbound), BREAK_NET_EVENT_OK);
    ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_WORLD_CONTROL);
    ASSERT_EQ(outbound.protocol_version, 2u);
    ASSERT_EQ(outbound.correlation_id, UINT64_C(0xE123456789ABCDEF));
    ASSERT_EQ(outbound.size, 40u);
    ASSERT_TRUE(memcmp(outbound.data, expected_v2, sizeof(expected_v2)) == 0);
    break_net_message_release(&outbound);
    fixture_dispose(&fixture);
}

TEST(world_session_control_rejects_version_length_and_level_mismatch)
{
    Fixture fixture;
    AttemptWire current;
    BreakWorldSessionControl control;
    BreakWorldSessionSenderState state;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_rebaseline(fixture.session, 8u));
    fixture.epoch = break_world_session_stream_epoch(
        TEST_PROTOCOL, break_schema_hash(fixture.schemas), 8u);
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &current));
    memset(&control, 0, sizeof(control));
    control.kind = BREAK_WORLD_SESSION_CONTROL_ACK;
    control.delta_id = current.delta_id;
    control.target_snapshot_id = current.target_snapshot_id;
    control.target_tick = current.target_tick;
    control.level_generation = 8u;

    ASSERT_FALSE(send_control_version_to_session(
        &fixture, 11u, 1u, 2u, BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2, 8u, &control));
    ASSERT_FALSE(send_control_version_to_session(
        &fixture, 11u, 3u, 2u, BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2, 8u, &control));
    ASSERT_FALSE(send_control_version_to_session(
        &fixture, 11u, 2u, 1u, BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2, 8u, &control));
    ASSERT_FALSE(send_control_version_to_session(
        &fixture, 11u, 2u, 3u, BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2, 8u, &control));
    ASSERT_FALSE(send_control_version_to_session(&fixture, 11u, 2u, 2u, 31u, 8u, &control));
    ASSERT_FALSE(send_control_version_to_session(&fixture, 11u, 2u, 2u, 32u, 8u, &control));
    ASSERT_FALSE(send_control_version_to_session(&fixture, 11u, 2u, 2u, 39u, 8u, &control));
    ASSERT_FALSE(send_control_version_to_session(&fixture, 11u, 2u, 2u, 41u, 8u, &control));
    ASSERT_FALSE(send_control_v2_to_session(&fixture, 11u, 0u, &control));
    ASSERT_FALSE(send_control_v2_to_session(&fixture, 11u, TEST_LEVEL, &control));
    ASSERT_FALSE(send_control_v2_to_session(&fixture, 11u, 9u, &control));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 1u);
    ASSERT_EQ(state.confirmed_snapshot_id, 0u);
    ASSERT_TRUE(send_control_v2_to_session(&fixture, 11u, 8u, &control));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.confirmed_snapshot_id, current.target_snapshot_id);
    clear_attempt(&current);
    fixture_dispose(&fixture);
}

TEST(world_session_rebaseline_close_reopen_keeps_level_and_clears_connection)
{
    Fixture fixture;
    AttemptWire initial;
    AttemptWire current;
    AttemptWire reopened;
    BreakWorldSessionControl control;
    BreakWorldSessionSenderState state;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &initial));
    ASSERT_TRUE(break_world_session_rebaseline(fixture.session, 8u));
    fixture.epoch = break_world_session_stream_epoch(
        TEST_PROTOCOL, break_schema_hash(fixture.schemas), 8u);
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &current));
    ASSERT_EQ(current.delta_id, 1u);
    ASSERT_TRUE(break_world_session_close(fixture.session, 11u));
    ASSERT_EQ(break_world_session_level_generation(fixture.session), 8u);
    ASSERT_FALSE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.next_delta_id, 0u);
    ASSERT_TRUE(break_world_session_open(fixture.session, 11u));
    ASSERT_EQ(break_world_session_level_generation(fixture.session), 8u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.history_bytes, 0u);
    ASSERT_EQ(state.confirmed_snapshot_id, 0u);
    ASSERT_EQ(state.next_delta_id, 1u);
    ASSERT_FALSE(state.attempt_pending);
    ASSERT_FALSE(break_world_session_poll_control(fixture.session, 11u, &control));
    ASSERT_TRUE(publish_attempt(&fixture, 11u, 20u, &reopened));
    ASSERT_EQ(reopened.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(reopened.delta_id, 1u);
    ASSERT_EQ(reopened.level_generation, 8u);
    clear_attempt(&reopened);
    clear_attempt(&current);
    clear_attempt(&initial);
    fixture_dispose(&fixture);
}

TEST(world_session_shared_snapshot_fanout_uses_per_connection_base)
{
    Fixture fixture;
    BreakWorldSnapshot *first;
    BreakWorldSnapshot *second;
    BreakWorldSnapshot *third;
    AttemptWire a_first;
    AttemptWire b_first;
    AttemptWire a_second;
    AttemptWire b_second;
    AttemptWire a_third;
    AttemptWire b_third;
    BreakWorldSessionSenderState a_state;
    BreakWorldSessionSenderState b_state;
    u64 first_id;
    u64 second_id;
    u64 third_id;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_open(fixture.session, 22u));
    ASSERT_TRUE(set_value(fixture.authoritative, 10u));
    first = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(first);
    first_id = break_world_snapshot_id(first);
    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 11u, first, TEST_LEVEL,
                                                        &a_first));
    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 22u, first, TEST_LEVEL,
                                                        &b_first));
    ASSERT_EQ(a_first.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(b_first.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(a_first.target_snapshot_id, first_id);
    ASSERT_EQ(b_first.target_snapshot_id, first_id);
    ASSERT_EQ(a_first.target_tick, 10u);
    ASSERT_EQ(b_first.target_tick, 10u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_state));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(a_state.history_count, 1u);
    ASSERT_EQ(b_state.history_count, 1u);
    ASSERT_EQ(a_state.history_bytes, a_first.payload_size);
    ASSERT_EQ(b_state.history_bytes, b_first.payload_size);
    ASSERT_EQ(a_state.confirmed_snapshot_id, 0u);
    ASSERT_EQ(b_state.confirmed_snapshot_id, 0u);

    break_world_snapshot_release(first);
    ASSERT_TRUE(ack_attempt(&fixture, &a_first));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_state));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(a_state.history_count, 0u);
    ASSERT_EQ(a_state.confirmed_snapshot_id, first_id);
    ASSERT_EQ(a_state.confirmed_tick, 10u);
    ASSERT_EQ(b_state.history_count, 1u);
    ASSERT_EQ(b_state.history_bytes, b_first.payload_size);
    ASSERT_EQ(b_state.confirmed_snapshot_id, 0u);

    ASSERT_TRUE(set_value(fixture.authoritative, 11u));
    second = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 20u);
    ASSERT_NOT_NULL(second);
    second_id = break_world_snapshot_id(second);
    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 11u, second, TEST_LEVEL,
                                                        &a_second));
    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 22u, second, TEST_LEVEL,
                                                        &b_second));
    ASSERT_EQ(a_second.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(a_second.base_snapshot_id, first_id);
    ASSERT_EQ(a_second.base_tick, 10u);
    ASSERT_EQ(a_second.target_snapshot_id, second_id);
    ASSERT_EQ(a_second.target_tick, 20u);
    ASSERT_EQ(b_second.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(b_second.base_snapshot_id, 0u);
    ASSERT_EQ(b_second.target_snapshot_id, second_id);
    ASSERT_EQ(b_second.target_tick, 20u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_state));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(a_state.history_count, 1u);
    ASSERT_EQ(a_state.history_bytes, a_second.payload_size);
    ASSERT_EQ(a_state.confirmed_snapshot_id, first_id);
    ASSERT_EQ(b_state.history_count, 1u);
    ASSERT_EQ(b_state.history_bytes, b_second.payload_size);
    ASSERT_EQ(b_state.confirmed_snapshot_id, 0u);

    break_world_snapshot_release(second);
    ASSERT_TRUE(ack_attempt(&fixture, &a_second));
    ASSERT_TRUE(ack_attempt_for_connection(&fixture, 22u, &b_second, 1u, 0u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_state));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(a_state.confirmed_snapshot_id, second_id);
    ASSERT_EQ(b_state.confirmed_snapshot_id, second_id);
    ASSERT_EQ(a_state.confirmed_tick, 20u);
    ASSERT_EQ(b_state.confirmed_tick, 20u);
    ASSERT_EQ(a_state.history_count, 0u);
    ASSERT_EQ(b_state.history_count, 0u);

    ASSERT_TRUE(set_value(fixture.authoritative, 12u));
    third = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 30u);
    ASSERT_NOT_NULL(third);
    third_id = break_world_snapshot_id(third);
    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 11u, third, TEST_LEVEL,
                                                        &a_third));
    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 22u, third, TEST_LEVEL,
                                                        &b_third));
    ASSERT_EQ(a_third.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(b_third.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(a_third.base_snapshot_id, second_id);
    ASSERT_EQ(b_third.base_snapshot_id, second_id);
    ASSERT_EQ(a_third.base_tick, 20u);
    ASSERT_EQ(b_third.base_tick, 20u);
    ASSERT_EQ(a_third.target_snapshot_id, third_id);
    ASSERT_EQ(b_third.target_snapshot_id, third_id);
    ASSERT_EQ(a_third.target_tick, 30u);
    ASSERT_EQ(b_third.target_tick, 30u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_state));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(a_state.history_count, 1u);
    ASSERT_EQ(b_state.history_count, 1u);
    ASSERT_EQ(a_state.history_bytes, a_third.payload_size);
    ASSERT_EQ(b_state.history_bytes, b_third.payload_size);
    ASSERT_EQ(a_state.confirmed_snapshot_id, second_id);
    ASSERT_EQ(b_state.confirmed_snapshot_id, second_id);

    break_world_snapshot_release(third);
    ASSERT_TRUE(ack_attempt(&fixture, &a_third));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_state));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(a_state.history_count, 0u);
    ASSERT_EQ(a_state.confirmed_snapshot_id, third_id);
    ASSERT_EQ(b_state.history_count, 1u);
    ASSERT_EQ(b_state.confirmed_snapshot_id, second_id);
    ASSERT_TRUE(ack_attempt_for_connection(&fixture, 22u, &b_third, 1u, 0u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(b_state.history_count, 0u);
    ASSERT_EQ(b_state.confirmed_snapshot_id, third_id);

    clear_attempt(&b_third);
    clear_attempt(&a_third);
    clear_attempt(&b_second);
    clear_attempt(&a_second);
    clear_attempt(&b_first);
    clear_attempt(&a_first);
    fixture_dispose(&fixture);
}

TEST(world_session_snapshot_overload_is_independent_and_ignores_new_target)
{
    Fixture fixture;
    BreakWorldSnapshot *first;
    BreakWorldSnapshot *other;
    AttemptWire a_resumed;
    AttemptWire b_full;
    BreakWorldSessionSenderState a_state;
    BreakWorldSessionSenderState b_state;
    BreakNetOwnedMessage outbound;
    u64 outbound_connection = 0u;
    u64 first_id;
    u64 other_id;
    usize drained = 0u;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_open(fixture.session, 22u));
    ASSERT_TRUE(set_value(fixture.authoritative, 42u));
    first = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(first);
    first_id = break_world_snapshot_id(first);
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, 11u,
                                         BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(break_world_session_publish_snapshot(fixture.session, 11u, first, TEST_LEVEL),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_state));
    ASSERT_TRUE(a_state.attempt_pending);
    ASSERT_EQ(a_state.next_delta_id, 2u);
    ASSERT_EQ(a_state.history_count, 0u);
    while (break_net_reactor_poll_outbound_for_test(
               fixture.reactor, &outbound_connection, &outbound) == BREAK_NET_EVENT_OK) {
        ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_PING);
        break_net_message_release(&outbound);
        drained++;
    }
    ASSERT_EQ(drained, (usize)BREAK_NET_OUTBOUND_QUEUE_CAPACITY);

    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 22u, first, TEST_LEVEL,
                                                        &b_full));
    ASSERT_EQ(b_full.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(b_full.target_snapshot_id, first_id);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_state));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_TRUE(a_state.attempt_pending);
    ASSERT_EQ(a_state.history_count, 0u);
    ASSERT_FALSE(b_state.attempt_pending);
    ASSERT_EQ(b_state.history_count, 1u);

    ASSERT_TRUE(set_value(fixture.authoritative, 99u));
    other = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 30u);
    ASSERT_NOT_NULL(other);
    other_id = break_world_snapshot_id(other);
    break_world_snapshot_release(first);
    ASSERT_EQ(break_world_session_publish_snapshot(fixture.session, 11u, other, 8u),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &a_resumed));
    break_world_snapshot_release(other);
    ASSERT_EQ(a_resumed.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(a_resumed.delta_id, b_full.delta_id);
    ASSERT_EQ(a_resumed.target_snapshot_id, first_id);
    ASSERT_NEQ(a_resumed.target_snapshot_id, other_id);
    ASSERT_EQ(a_resumed.target_tick, 10u);
    ASSERT_EQ(a_resumed.payload_size, b_full.payload_size);
    ASSERT_TRUE(memcmp(a_resumed.payload, b_full.payload, b_full.payload_size) == 0);

    ASSERT_TRUE(ack_attempt(&fixture, &a_resumed));
    ASSERT_TRUE(ack_attempt_for_connection(&fixture, 22u, &b_full, 1u, 0u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_state));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(a_state.confirmed_snapshot_id, first_id);
    ASSERT_EQ(b_state.confirmed_snapshot_id, first_id);
    ASSERT_EQ(a_state.confirmed_tick, 10u);
    ASSERT_EQ(b_state.confirmed_tick, 10u);
    ASSERT_EQ(a_state.history_count, 0u);
    ASSERT_EQ(b_state.history_count, 0u);

    clear_attempt(&a_resumed);
    clear_attempt(&b_full);
    fixture_dispose(&fixture);
}

TEST(world_session_legacy_unacknowledged_full_can_refresh_same_tick)
{
    Fixture fixture;
    AttemptWire first;
    AttemptWire refreshed;
    BreakWorldSnapshot *strict;
    BreakWorldSessionSenderState state;
    BreakWorldSessionStats stats;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(publish_attempt(&fixture, 10u, 10u, &first));
    ASSERT_EQ(first.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(publish_attempt(&fixture, 11u, 10u, &refreshed));
    ASSERT_EQ(refreshed.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(refreshed.delta_id, 2u);
    ASSERT_EQ(refreshed.target_tick, 10u);
    ASSERT_NEQ(refreshed.target_snapshot_id, first.target_snapshot_id);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 1u);
    ASSERT_EQ(state.confirmed_snapshot_id, 0u);
    ASSERT_EQ(state.next_delta_id, 3u);
    break_world_session_stats(fixture.session, &stats);

    ASSERT_TRUE(set_value(fixture.authoritative, 12u));
    strict = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(strict);
    ASSERT_TRUE(invalid_snapshot_publish_preserves_state(&fixture, 11u, strict, TEST_LEVEL,
                                                         &state, &stats));
    break_world_snapshot_release(strict);

    ASSERT_TRUE(ack_attempt(&fixture, &refreshed));
    ASSERT_EQ(break_world_session_publish(fixture.session, 11u, fixture.authoritative, 10u),
              BREAK_NET_SEND_INVALID);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.confirmed_snapshot_id, refreshed.target_snapshot_id);
    ASSERT_EQ(state.next_delta_id, 3u);

    clear_attempt(&refreshed);
    clear_attempt(&first);
    fixture_dispose(&fixture);
}

TEST(world_session_legacy_need_full_can_refresh_same_tick)
{
    Fixture fixture;
    AttemptWire initial;
    AttemptWire refreshed;
    BreakWorldSnapshot *strict;
    BreakWorldSessionControl control;
    BreakWorldSessionSenderState state;
    BreakWorldSessionStats stats;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(publish_attempt(&fixture, 20u, 20u, &initial));
    ASSERT_TRUE(ack_attempt(&fixture, &initial));
    memset(&control, 0, sizeof(control));
    control.kind = BREAK_WORLD_SESSION_CONTROL_NEED_FULL;
    control.target_snapshot_id = initial.target_snapshot_id;
    control.target_tick = initial.target_tick;
    ASSERT_TRUE(send_control_to_session(&fixture, &control));
    ASSERT_TRUE(publish_attempt(&fixture, 21u, 20u, &refreshed));
    ASSERT_EQ(refreshed.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(refreshed.delta_id, 2u);
    ASSERT_EQ(refreshed.target_tick, 20u);
    ASSERT_NEQ(refreshed.target_snapshot_id, initial.target_snapshot_id);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 1u);
    ASSERT_EQ(state.confirmed_snapshot_id, 0u);
    ASSERT_EQ(state.next_delta_id, 3u);

    ASSERT_TRUE(ack_attempt(&fixture, &refreshed));
    ASSERT_EQ(break_world_session_publish(fixture.session, 11u, fixture.authoritative, 20u),
              BREAK_NET_SEND_INVALID);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_EQ(state.history_count, 0u);
    ASSERT_EQ(state.confirmed_snapshot_id, refreshed.target_snapshot_id);
    ASSERT_EQ(state.next_delta_id, 3u);

    ASSERT_TRUE(send_control_to_session(&fixture, &control));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_TRUE(state.force_full);
    break_world_session_stats(fixture.session, &stats);
    ASSERT_TRUE(set_value(fixture.authoritative, 22u));
    strict = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 20u);
    ASSERT_NOT_NULL(strict);
    ASSERT_TRUE(invalid_snapshot_publish_preserves_state(&fixture, 11u, strict, TEST_LEVEL,
                                                         &state, &stats));
    break_world_snapshot_release(strict);

    clear_attempt(&refreshed);
    clear_attempt(&initial);
    fixture_dispose(&fixture);
}

TEST(world_session_snapshot_invalid_input_is_atomic_and_preserves_delta_id)
{
    Fixture fixture;
    BreakComponentSchemaRegistry *other_schemas;
    BreakComponentSchema other_schema;
    BreakWorldSnapshot *initial;
    BreakWorldSnapshot *wrong_schema;
    BreakWorldSnapshot *zero_tick;
    BreakWorldSnapshot *older;
    BreakWorldSnapshot *second;
    AttemptWire initial_attempt;
    AttemptWire second_attempt;
    BreakWorldSessionSenderState before;
    BreakWorldSessionSenderState after;
    BreakWorldSessionStats stats_before;
    BreakWorldSessionStats stats_after;
    u64 initial_id;
    u64 second_id;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(set_value(fixture.authoritative, 10u));
    initial = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(initial);
    initial_id = break_world_snapshot_id(initial);
    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 11u, initial, TEST_LEVEL,
                                                        &initial_attempt));
    ASSERT_TRUE(ack_attempt(&fixture, &initial_attempt));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &before));
    ASSERT_EQ(before.confirmed_snapshot_id, initial_id);
    ASSERT_EQ(before.next_delta_id, 2u);
    break_world_session_stats(fixture.session, &stats_before);

    other_schemas = break_schema_registry_create();
    ASSERT_NOT_NULL(other_schemas);
    memset(&other_schema, 0, sizeof(other_schema));
    other_schema.component_id = TEST_COMPONENT;
    other_schema.version = 2u;
    other_schema.size = sizeof(Value);
    other_schema.alignment = _Alignof(Value);
    other_schema.flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES;
    ASSERT_EQ(break_schema_register(other_schemas, &other_schema), BREAK_SCHEMA_OK);
    ASSERT_NEQ(break_schema_hash(other_schemas), break_schema_hash(fixture.schemas));
    wrong_schema = break_world_snapshot_build(fixture.authoritative, other_schemas, 20u);
    zero_tick = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 0u);
    older = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 9u);
    ASSERT_NOT_NULL(wrong_schema);
    ASSERT_NOT_NULL(zero_tick);
    ASSERT_NOT_NULL(older);
    ASSERT_TRUE(set_value(fixture.authoritative, 11u));
    second = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 20u);
    ASSERT_NOT_NULL(second);
    second_id = break_world_snapshot_id(second);

    ASSERT_TRUE(invalid_snapshot_publish_preserves_state(&fixture, 11u, NULL, TEST_LEVEL,
                                                         &before, &stats_before));
    ASSERT_TRUE(invalid_snapshot_publish_preserves_state(&fixture, 11u, wrong_schema,
                                                         TEST_LEVEL, &before, &stats_before));
    ASSERT_TRUE(invalid_snapshot_publish_preserves_state(&fixture, 11u, zero_tick, TEST_LEVEL,
                                                         &before, &stats_before));
    ASSERT_TRUE(invalid_snapshot_publish_preserves_state(&fixture, 11u, initial, TEST_LEVEL,
                                                         &before, &stats_before));
    ASSERT_TRUE(invalid_snapshot_publish_preserves_state(&fixture, 11u, older, TEST_LEVEL,
                                                         &before, &stats_before));
    ASSERT_TRUE(invalid_snapshot_publish_preserves_state(&fixture, 11u, second, 0u, &before,
                                                         &stats_before));
    ASSERT_TRUE(invalid_snapshot_publish_preserves_state(&fixture, 11u, second, 8u, &before,
                                                         &stats_before));
    ASSERT_EQ(break_world_snapshot_tick(zero_tick), 0u);
    ASSERT_EQ(break_world_snapshot_tick(older), 9u);
    ASSERT_EQ(break_world_snapshot_id(second), second_id);

    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 11u, second, TEST_LEVEL,
                                                        &second_attempt));
    ASSERT_EQ(second_attempt.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(second_attempt.delta_id, 2u);
    ASSERT_EQ(second_attempt.base_snapshot_id, initial_id);
    ASSERT_EQ(second_attempt.base_tick, 10u);
    ASSERT_EQ(second_attempt.target_snapshot_id, second_id);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &before));
    ASSERT_EQ(before.next_delta_id, 3u);
    ASSERT_EQ(before.history_count, 1u);
    ASSERT_EQ(before.confirmed_snapshot_id, initial_id);
    break_world_session_stats(fixture.session, &stats_before);
    ASSERT_TRUE(invalid_snapshot_publish_preserves_state(&fixture, 11u, second, TEST_LEVEL,
                                                         &before, &stats_before));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &after));
    break_world_session_stats(fixture.session, &stats_after);
    ASSERT_EQ(after.next_delta_id, 3u);
    ASSERT_EQ(after.history_count, 1u);
    ASSERT_EQ(after.confirmed_snapshot_id, initial_id);

    clear_attempt(&second_attempt);
    clear_attempt(&initial_attempt);
    break_world_snapshot_release(second);
    break_world_snapshot_release(older);
    break_world_snapshot_release(zero_tick);
    break_world_snapshot_release(wrong_schema);
    break_world_snapshot_release(initial);
    break_schema_registry_destroy(other_schemas);
    fixture_dispose(&fixture);
}

TEST(world_session_snapshot_rebaseline_rejects_old_lease_and_refills_both)
{
    Fixture fixture;
    BreakWorldSnapshot *old_snapshot;
    BreakWorldSnapshot *current;
    AttemptWire a_old;
    AttemptWire b_old;
    AttemptWire a_current;
    AttemptWire b_current;
    BreakWorldSessionSenderState a_reset;
    BreakWorldSessionSenderState b_reset;
    BreakWorldSessionSenderState a_state;
    BreakWorldSessionSenderState b_state;
    BreakWorldSessionStats stats_reset;
    const void *bytes = NULL;
    usize size = 0u;
    Value old_value;
    u64 old_id;
    u64 current_id;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_open(fixture.session, 22u));
    ASSERT_TRUE(set_value(fixture.authoritative, 10u));
    old_snapshot = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(old_snapshot);
    old_id = break_world_snapshot_id(old_snapshot);
    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 11u, old_snapshot,
                                                        TEST_LEVEL, &a_old));
    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 22u, old_snapshot,
                                                        TEST_LEVEL, &b_old));
    ASSERT_TRUE(ack_attempt(&fixture, &a_old));
    ASSERT_TRUE(break_world_session_rebaseline(fixture.session, 8u));
    fixture.epoch = break_world_session_stream_epoch(
        TEST_PROTOCOL, break_schema_hash(fixture.schemas), 8u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_reset));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_reset));
    ASSERT_EQ(a_reset.next_delta_id, 1u);
    ASSERT_EQ(b_reset.next_delta_id, 1u);
    ASSERT_EQ(a_reset.history_count, 0u);
    ASSERT_EQ(b_reset.history_count, 0u);
    ASSERT_EQ(a_reset.confirmed_snapshot_id, 0u);
    ASSERT_EQ(b_reset.confirmed_snapshot_id, 0u);
    break_world_session_stats(fixture.session, &stats_reset);

    ASSERT_TRUE(break_world_snapshot_component_bytes(old_snapshot, (Entity){1u, 1u},
                                                      TEST_COMPONENT, &bytes, &size));
    ASSERT_EQ(size, sizeof(Value));
    memcpy(&old_value, bytes, sizeof(old_value));
    ASSERT_EQ(old_value.value, 10u);
    ASSERT_EQ(break_world_snapshot_id(old_snapshot), old_id);
    ASSERT_EQ(break_world_snapshot_tick(old_snapshot), 10u);
    ASSERT_TRUE(invalid_snapshot_publish_preserves_state(&fixture, 11u, old_snapshot,
                                                         TEST_LEVEL, &a_reset, &stats_reset));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_TRUE(memcmp(&b_reset, &b_state, sizeof(b_state)) == 0);

    ASSERT_TRUE(set_value(fixture.authoritative, 20u));
    current = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 5u);
    ASSERT_NOT_NULL(current);
    current_id = break_world_snapshot_id(current);
    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 11u, current, 8u,
                                                        &a_current));
    ASSERT_TRUE(publish_snapshot_attempt_for_connection(&fixture, 22u, current, 8u,
                                                        &b_current));
    ASSERT_EQ(a_current.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(b_current.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(a_current.delta_id, 1u);
    ASSERT_EQ(b_current.delta_id, 1u);
    ASSERT_EQ(a_current.level_generation, 8u);
    ASSERT_EQ(b_current.level_generation, 8u);
    ASSERT_EQ(a_current.target_snapshot_id, current_id);
    ASSERT_EQ(b_current.target_snapshot_id, current_id);
    ASSERT_EQ(a_current.target_tick, 5u);
    ASSERT_EQ(b_current.target_tick, 5u);
    break_world_snapshot_release(current);

    ASSERT_TRUE(ack_attempt_v2(&fixture, 11u, &a_current, 8u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &a_state));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(a_state.history_count, 0u);
    ASSERT_EQ(a_state.confirmed_snapshot_id, current_id);
    ASSERT_EQ(a_state.confirmed_tick, 5u);
    ASSERT_EQ(b_state.history_count, 1u);
    ASSERT_EQ(b_state.history_bytes, b_current.payload_size);
    ASSERT_EQ(b_state.confirmed_snapshot_id, 0u);
    ASSERT_TRUE(ack_attempt_v2(&fixture, 22u, &b_current, 8u));
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 22u, &b_state));
    ASSERT_EQ(b_state.history_count, 0u);
    ASSERT_EQ(b_state.confirmed_snapshot_id, current_id);
    ASSERT_EQ(b_state.confirmed_tick, 5u);

    bytes = NULL;
    size = 0u;
    ASSERT_TRUE(break_world_snapshot_component_bytes(old_snapshot, (Entity){1u, 1u},
                                                      TEST_COMPONENT, &bytes, &size));
    ASSERT_EQ(size, sizeof(Value));
    memcpy(&old_value, bytes, sizeof(old_value));
    ASSERT_EQ(old_value.value, 10u);
    break_world_snapshot_release(old_snapshot);
    clear_attempt(&b_current);
    clear_attempt(&a_current);
    clear_attempt(&b_old);
    clear_attempt(&a_old);
    fixture_dispose(&fixture);
}

static Entity spawn_value(World *world, u32 value)
{
    Entity entity = world_create_entity(world);
    if (!add_value(world, entity, value)) {
        Entity zero = {0u, 0u};
        return zero;
    }
    return entity;
}

static bool keep_value_below(void *user, const BreakWorldSnapshot *snapshot, Entity entity)
{
    const void *bytes = NULL;
    usize size = 0u;
    if (!break_world_snapshot_component_bytes(snapshot, entity, TEST_COMPONENT, &bytes, &size))
        return false;
    return ((const Value *)bytes)->value < *(const u32 *)user;
}

static bool keep_value_above(void *user, const BreakWorldSnapshot *snapshot, Entity entity)
{
    const void *bytes = NULL;
    usize size = 0u;
    if (!break_world_snapshot_component_bytes(snapshot, entity, TEST_COMPONENT, &bytes, &size))
        return false;
    return ((const Value *)bytes)->value > *(const u32 *)user;
}

TEST(world_session_publish_filtered_sends_only_scoped_entities)
{
    Fixture fixture;
    AttemptWire attempt;
    BreakWorldSnapshot *full;
    BreakWorldSnapshot *view;
    BreakWorldSnapshot *remote_snapshot;
    u32 limit = 100u;

    ASSERT_TRUE(fixture_init(&fixture));
    (void)spawn_value(fixture.authoritative, 10u);
    (void)spawn_value(fixture.authoritative, 200u);
    (void)spawn_value(fixture.authoritative, 40u);

    full = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(full);
    view = break_world_snapshot_filter(full, keep_value_below, &limit);
    ASSERT_NOT_NULL(view);
    ASSERT_EQ(break_world_snapshot_entity_count(view), 2u);
    ASSERT_NEQ(break_world_snapshot_id(view), break_world_snapshot_id(full));

    ASSERT_EQ(break_world_session_publish_filtered(fixture.session, 11u, fixture.authoritative,
                                                   10u, keep_value_below, &limit),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.target_snapshot_id, break_world_snapshot_id(view));
    ASSERT_EQ(attempt.target_tick, 10u);

    ASSERT_TRUE(push_bytes(&fixture, attempt.delta_id, attempt.payload, attempt.payload_size));
    ASSERT_EQ(break_world_session_drain(fixture.session, 11u, fixture.remote, 1u), 1u);
    remote_snapshot = break_world_snapshot_build(fixture.remote, fixture.schemas, 10u);
    ASSERT_NOT_NULL(remote_snapshot);
    ASSERT_EQ(break_world_snapshot_entity_count(remote_snapshot), 2u);
    ASSERT_EQ(break_world_snapshot_id(remote_snapshot), break_world_snapshot_id(view));

    break_world_snapshot_release(remote_snapshot);
    clear_attempt(&attempt);
    break_world_snapshot_release(view);
    break_world_snapshot_release(full);
    fixture_dispose(&fixture);
}

TEST(world_session_publish_filtered_null_keep_matches_unfiltered)
{
    Fixture fixture;
    AttemptWire attempt;
    BreakWorldSnapshot *full;

    ASSERT_TRUE(fixture_init(&fixture));
    (void)spawn_value(fixture.authoritative, 10u);
    (void)spawn_value(fixture.authoritative, 200u);
    full = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(full);

    ASSERT_EQ(break_world_session_publish_filtered(fixture.session, 11u, fixture.authoritative,
                                                   10u, NULL, NULL),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.target_snapshot_id, break_world_snapshot_id(full));

    clear_attempt(&attempt);
    break_world_snapshot_release(full);
    fixture_dispose(&fixture);
}

TEST(world_session_publish_filtered_scopes_each_connection_independently)
{
    Fixture fixture;
    AttemptWire a_attempt;
    AttemptWire b_attempt;
    BreakWorldSnapshot *full;
    BreakWorldSnapshot *low_view;
    BreakWorldSnapshot *high_view;
    u32 limit = 100u;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_open(fixture.session, 22u));
    (void)spawn_value(fixture.authoritative, 10u);
    (void)spawn_value(fixture.authoritative, 200u);

    full = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(full);
    low_view = break_world_snapshot_filter(full, keep_value_below, &limit);
    high_view = break_world_snapshot_filter(full, keep_value_above, &limit);
    ASSERT_NOT_NULL(low_view);
    ASSERT_NOT_NULL(high_view);
    ASSERT_EQ(break_world_snapshot_entity_count(low_view), 1u);
    ASSERT_EQ(break_world_snapshot_entity_count(high_view), 1u);
    ASSERT_NEQ(break_world_snapshot_id(low_view), break_world_snapshot_id(high_view));

    ASSERT_EQ(break_world_session_publish_filtered(fixture.session, 11u, fixture.authoritative,
                                                   10u, keep_value_below, &limit),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &a_attempt));
    ASSERT_EQ(break_world_session_publish_filtered(fixture.session, 22u, fixture.authoritative,
                                                   10u, keep_value_above, &limit),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 22u, &b_attempt));
    ASSERT_EQ(a_attempt.target_snapshot_id, break_world_snapshot_id(low_view));
    ASSERT_EQ(b_attempt.target_snapshot_id, break_world_snapshot_id(high_view));

    clear_attempt(&b_attempt);
    clear_attempt(&a_attempt);
    break_world_snapshot_release(high_view);
    break_world_snapshot_release(low_view);
    break_world_snapshot_release(full);
    fixture_dispose(&fixture);
}

TEST(world_session_publish_snapshot_filtered_fans_shared_target_per_scope)
{
    Fixture fixture;
    AttemptWire a_attempt;
    AttemptWire b_attempt;
    BreakWorldSnapshot *full;
    BreakWorldSnapshot *low_view;
    BreakWorldSnapshot *high_view;
    u32 limit = 100u;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_open(fixture.session, 22u));
    (void)spawn_value(fixture.authoritative, 10u);
    (void)spawn_value(fixture.authoritative, 200u);
    full = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(full);
    low_view = break_world_snapshot_filter(full, keep_value_below, &limit);
    high_view = break_world_snapshot_filter(full, keep_value_above, &limit);
    ASSERT_NOT_NULL(low_view);
    ASSERT_NOT_NULL(high_view);

    ASSERT_EQ(break_world_session_publish_snapshot_filtered(fixture.session, 11u, full,
                                                            TEST_LEVEL, keep_value_below, &limit),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &a_attempt));
    ASSERT_EQ(break_world_session_publish_snapshot_filtered(fixture.session, 22u, full,
                                                            TEST_LEVEL, keep_value_above, &limit),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 22u, &b_attempt));
    ASSERT_EQ(a_attempt.target_snapshot_id, break_world_snapshot_id(low_view));
    ASSERT_EQ(b_attempt.target_snapshot_id, break_world_snapshot_id(high_view));
    ASSERT_EQ(break_world_snapshot_entity_count(full), 2u);

    clear_attempt(&b_attempt);
    clear_attempt(&a_attempt);
    break_world_snapshot_release(high_view);
    break_world_snapshot_release(low_view);
    break_world_snapshot_release(full);
    fixture_dispose(&fixture);
}

TEST(world_session_publish_snapshot_filtered_null_keep_matches_unfiltered)
{
    Fixture fixture;
    AttemptWire attempt;
    BreakWorldSnapshot *full;

    ASSERT_TRUE(fixture_init(&fixture));
    (void)spawn_value(fixture.authoritative, 10u);
    (void)spawn_value(fixture.authoritative, 200u);
    full = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(full);

    ASSERT_EQ(break_world_session_publish_snapshot_filtered(fixture.session, 11u, full,
                                                            TEST_LEVEL, NULL, NULL),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.target_snapshot_id, break_world_snapshot_id(full));

    clear_attempt(&attempt);
    break_world_snapshot_release(full);
    fixture_dispose(&fixture);
}

TEST(world_session_publish_snapshot_filtered_id_reports_view_identity)
{
    Fixture fixture;
    AttemptWire attempt;
    BreakWorldSnapshot *full;
    BreakWorldSnapshot *view;
    u32 limit = 100u;
    u64 out_id = 0u;
    u64 out_tick = 0u;

    ASSERT_TRUE(fixture_init(&fixture));
    (void)spawn_value(fixture.authoritative, 10u);
    (void)spawn_value(fixture.authoritative, 200u);
    full = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(full);
    view = break_world_snapshot_filter(full, keep_value_below, &limit);
    ASSERT_NOT_NULL(view);
    ASSERT_NEQ(break_world_snapshot_id(view), break_world_snapshot_id(full));

    /* Filtered: the reported id/tick are the connection's view, not the shared target. */
    ASSERT_EQ(break_world_session_publish_snapshot_filtered_id(fixture.session, 11u, full,
                                                               TEST_LEVEL, keep_value_below,
                                                               &limit, &out_id, &out_tick),
              BREAK_NET_SEND_OK);
    ASSERT_EQ(out_id, break_world_snapshot_id(view));
    ASSERT_EQ(out_tick, break_world_snapshot_tick(view));
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.target_snapshot_id, break_world_snapshot_id(view));
    clear_attempt(&attempt);

    break_world_snapshot_release(view);
    break_world_snapshot_release(full);
    fixture_dispose(&fixture);
}

TEST(world_session_publish_snapshot_filtered_id_null_keep_reports_target_identity)
{
    Fixture fixture;
    AttemptWire attempt;
    BreakWorldSnapshot *full;
    u64 out_id = 7u;
    u64 out_tick = 7u;

    ASSERT_TRUE(fixture_init(&fixture));
    (void)spawn_value(fixture.authoritative, 10u);
    full = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(full);

    /* NULL keep: reported id/tick are the shared target's own; NULL outs are allowed. */
    ASSERT_EQ(break_world_session_publish_snapshot_filtered_id(fixture.session, 11u, full,
                                                               TEST_LEVEL, NULL, NULL, &out_id,
                                                               &out_tick),
              BREAK_NET_SEND_OK);
    ASSERT_EQ(out_id, break_world_snapshot_id(full));
    ASSERT_EQ(out_tick, break_world_snapshot_tick(full));
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.target_snapshot_id, break_world_snapshot_id(full));
    clear_attempt(&attempt);
    break_world_snapshot_release(full);
    fixture_dispose(&fixture);
}

TEST(world_session_publish_filtered_delta_chain_follows_scope_changes)
{
    Fixture fixture;
    AttemptWire first;
    AttemptWire second;
    BreakWorldSnapshot *full1;
    BreakWorldSnapshot *view1;
    BreakWorldSnapshot *full2;
    BreakWorldSnapshot *view2;
    BreakWorldSnapshot *remote_snapshot;
    Value *far_value;
    Entity far_entity;
    u32 limit = 100u;

    ASSERT_TRUE(fixture_init(&fixture));
    (void)spawn_value(fixture.authoritative, 10u);
    far_entity = spawn_value(fixture.authoritative, 200u);
    full1 = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(full1);
    view1 = break_world_snapshot_filter(full1, keep_value_below, &limit);
    ASSERT_NOT_NULL(view1);
    ASSERT_EQ(break_world_snapshot_entity_count(view1), 1u);

    ASSERT_EQ(break_world_session_publish_filtered(fixture.session, 11u, fixture.authoritative,
                                                   10u, keep_value_below, &limit),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &first));
    ASSERT_EQ(first.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(push_bytes(&fixture, first.delta_id, first.payload, first.payload_size));
    ASSERT_EQ(break_world_session_drain(fixture.session, 11u, fixture.remote, 1u), 1u);
    ASSERT_TRUE(ack_attempt(&fixture, &first));

    far_value = (Value *)world_get_component(fixture.authoritative, far_entity, TEST_COMPONENT);
    ASSERT_NOT_NULL(far_value);
    far_value->value = 50u; /* enters the connection's scope */
    full2 = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 20u);
    ASSERT_NOT_NULL(full2);
    view2 = break_world_snapshot_filter(full2, keep_value_below, &limit);
    ASSERT_NOT_NULL(view2);
    ASSERT_EQ(break_world_snapshot_entity_count(view2), 2u);

    ASSERT_EQ(break_world_session_publish_filtered(fixture.session, 11u, fixture.authoritative,
                                                   20u, keep_value_below, &limit),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &second));
    ASSERT_EQ(second.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(second.base_snapshot_id, break_world_snapshot_id(view1));
    ASSERT_EQ(second.target_snapshot_id, break_world_snapshot_id(view2));
    ASSERT_TRUE(push_bytes(&fixture, second.delta_id, second.payload, second.payload_size));
    ASSERT_EQ(break_world_session_drain(fixture.session, 11u, fixture.remote, 1u), 1u);
    remote_snapshot = break_world_snapshot_build(fixture.remote, fixture.schemas, 20u);
    ASSERT_NOT_NULL(remote_snapshot);
    ASSERT_EQ(break_world_snapshot_id(remote_snapshot), break_world_snapshot_id(view2));

    break_world_snapshot_release(remote_snapshot);
    clear_attempt(&second);
    clear_attempt(&first);
    break_world_snapshot_release(view2);
    break_world_snapshot_release(full2);
    break_world_snapshot_release(view1);
    break_world_snapshot_release(full1);
    fixture_dispose(&fixture);
}

static bool publish_filtered_and_receive(Fixture *fixture, u64 tick, u32 *limit,
                                         BreakWorldDeltaWireKind expected_kind)
{
    AttemptWire attempt;
    bool ok;
    if (break_world_session_publish_filtered(fixture->session, 11u, fixture->authoritative,
                                             tick, keep_value_below, limit) !=
            BREAK_NET_SEND_OK ||
        !collect_attempt_for_connection(fixture, 11u, &attempt)) {
        return false;
    }
    ok = attempt.kind == expected_kind &&
         push_bytes(fixture, attempt.delta_id, attempt.payload, attempt.payload_size) &&
         break_world_session_drain(fixture->session, 11u, fixture->remote, 1u) == 1u &&
         ack_attempt(fixture, &attempt);
    clear_attempt(&attempt);
    return ok;
}

static bool remote_matches_filtered_view(Fixture *fixture, u64 tick, u32 limit)
{
    BreakWorldSnapshot *full = break_world_snapshot_build(fixture->authoritative,
                                                          fixture->schemas, tick);
    BreakWorldSnapshot *view = full ? break_world_snapshot_filter(full, keep_value_below, &limit)
                                    : NULL;
    BreakWorldSnapshot *remote = break_world_snapshot_build(fixture->remote, fixture->schemas,
                                                            tick);
    bool same = view && remote &&
                break_world_snapshot_id(remote) == break_world_snapshot_id(view);
    break_world_snapshot_release(remote);
    break_world_snapshot_release(view);
    break_world_snapshot_release(full);
    return same;
}

TEST(world_session_publish_filtered_entity_reenters_scope_without_need_full)
{
    Fixture fixture;
    BreakWorldSessionStats stats;
    Value *roamer_value;
    Entity roamer;
    u32 limit = 100u;

    ASSERT_TRUE(fixture_init(&fixture));
    (void)spawn_value(fixture.authoritative, 10u);
    roamer = spawn_value(fixture.authoritative, 20u);
    ASSERT_EQ(roamer.index, 2u);

    ASSERT_TRUE(publish_filtered_and_receive(&fixture, 10u, &limit,
                                             BREAK_WORLD_DELTA_WIRE_FULL));
    ASSERT_TRUE(remote_matches_filtered_view(&fixture, 10u, limit));

    roamer_value = (Value *)world_get_component(fixture.authoritative, roamer, TEST_COMPONENT);
    ASSERT_NOT_NULL(roamer_value);
    roamer_value->value = 200u;
    ASSERT_TRUE(publish_filtered_and_receive(&fixture, 20u, &limit,
                                             BREAK_WORLD_DELTA_WIRE_DELTA));
    ASSERT_TRUE(remote_matches_filtered_view(&fixture, 20u, limit));
    ASSERT_FALSE(world_entity_exists(fixture.remote, roamer));

    roamer_value->value = 30u;
    ASSERT_TRUE(publish_filtered_and_receive(&fixture, 30u, &limit,
                                             BREAK_WORLD_DELTA_WIRE_DELTA));
    ASSERT_TRUE(remote_matches_filtered_view(&fixture, 30u, limit));
    ASSERT_TRUE(world_entity_exists(fixture.remote, roamer));

    break_world_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.need_full_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.applied_packets, 3u);
    fixture_dispose(&fixture);
}

static BreakWorldSnapshotLog *make_log(Fixture *fixture, u32 capacity, bool evict)
{
    BreakWorldSnapshotLogConfig config;
    memset(&config, 0, sizeof(config));
    config.schema_hash = break_schema_hash(fixture->schemas);
    config.capacity = capacity;
    config.max_readers = 2u;
    config.evict_slow_readers = evict;
    return break_world_snapshot_log_create(&config);
}

static bool log_publish_value(Fixture *fixture, BreakWorldSnapshotLog *log, u32 value, u64 tick)
{
    BreakWorldSnapshot *snapshot;
    BreakWorldSnapshotLogResult result;
    if (!set_value(fixture->authoritative, value)) return false;
    snapshot = break_world_snapshot_build(fixture->authoritative, fixture->schemas, tick);
    if (!snapshot) return false;
    result = break_world_snapshot_log_publish(log, snapshot, NULL);
    break_world_snapshot_release(snapshot);
    return result == BREAK_WORLD_SNAPSHOT_LOG_OK;
}

/* Two connections drain the same log. B's transport is full while epochs 1
 * and 2 are pending; once it drains, B still receives epochs 1, 2, 3 in
 * order, each acknowledged so the chain moves from full to deltas, while A
 * independently receives every epoch too. */
TEST(world_session_publish_from_log_delivers_every_epoch_in_order)
{
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId ra;
    BreakWorldSnapshotReaderId rb;
    AttemptWire attempt;
    u64 epoch = 0u;
    u64 a_ticks[3] = {0u, 0u, 0u};
    u64 b_ticks[3] = {0u, 0u, 0u};

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_open(fixture.session, 22u));
    log = make_log(&fixture, 4u, false);
    ASSERT_NOT_NULL(log);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &ra));
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &rb));
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, ra, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_IDLE);
    for (u32 i = 0u; i < 3u; ++i) ASSERT_TRUE(log_publish_value(&fixture, log, 100u + i, 10u + i));

    /* A: each epoch in turn, ACKed so the next one is a delta on it */
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, ra, TEST_LEVEL,
                                                       &epoch),
                  BREAK_WORLD_SESSION_LOG_SENT);
        ASSERT_EQ(epoch, (u64)i + 1u);
        ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
        ASSERT_EQ(attempt.kind, i == 0u ? BREAK_WORLD_DELTA_WIRE_FULL : BREAK_WORLD_DELTA_WIRE_DELTA);
        a_ticks[i] = attempt.target_tick;
        ASSERT_TRUE(ack_attempt(&fixture, &attempt));
        clear_attempt(&attempt);
    }
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, ra, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_IDLE);

    /* B: the transport is full, so epoch 1 stays an active attempt */
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        if (break_net_reactor_send(fixture.reactor, 22u, BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u) !=
            BREAK_NET_SEND_OK) {
            break;
        }
    }
    epoch = 0u;
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 22u, log, rb, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_OVERLOAD);
    ASSERT_EQ(epoch, 1u);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, rb), 2u);
    /* still full: the same attempt resumes, no further epoch is read */
    epoch = 0u;
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 22u, log, rb, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_OVERLOAD);
    ASSERT_EQ(epoch, 1u);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, rb), 2u);
    {
        BreakNetOwnedMessage message;
        u64 outbound_connection = 0u;
        while (break_net_reactor_poll_outbound_for_test(fixture.reactor, &outbound_connection,
                                                        &message) == BREAK_NET_EVENT_OK) {
            ASSERT_EQ(message.message_id, BREAK_NET_MESSAGE_ID_PING);
            break_net_message_release(&message);
        }
    }
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 22u, log, rb, TEST_LEVEL,
                                                       &epoch),
                  BREAK_WORLD_SESSION_LOG_SENT);
        ASSERT_EQ(epoch, (u64)i + 1u);
        ASSERT_TRUE(collect_attempt_for_connection(&fixture, 22u, &attempt));
        ASSERT_EQ(attempt.kind, i == 0u ? BREAK_WORLD_DELTA_WIRE_FULL : BREAK_WORLD_DELTA_WIRE_DELTA);
        b_ticks[i] = attempt.target_tick;
        ASSERT_TRUE(ack_attempt_for_connection(&fixture, 22u, &attempt, 1u, 0u));
        clear_attempt(&attempt);
    }
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(a_ticks[i], 10u + i);
        ASSERT_EQ(b_ticks[i], 10u + i);
    }
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 22u, log, rb, TEST_LEVEL,
                                                   NULL),
              BREAK_WORLD_SESSION_LOG_IDLE);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

/* An evicted reader lost epochs, so its baseline no longer describes a
 * contiguous chain: the next packet must be full even though an ACKed
 * baseline exists. */
TEST(world_session_publish_from_log_sends_full_after_lagged)
{
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId ra;
    BreakWorldSnapshotReaderId rb;
    AttemptWire attempt;
    u64 epoch = 0u;

    ASSERT_TRUE(fixture_init(&fixture));
    log = make_log(&fixture, 2u, true);
    ASSERT_NOT_NULL(log);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &ra));
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &rb)); /* never drained: holds nothing back */
    ASSERT_TRUE(log_publish_value(&fixture, log, 1u, 10u));
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, ra, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(ack_attempt(&fixture, &attempt));
    clear_attempt(&attempt);
    for (u32 i = 0u; i < 4u; ++i) ASSERT_TRUE(log_publish_value(&fixture, log, 2u + i, 11u + i));
    /* epochs 2 and 3 were evicted before A read them; 4 and 5 are retained.
     * The full skips 4 and carries the newest, 5. */
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, ra, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 5u);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.target_tick, 14u);
    ASSERT_TRUE(ack_attempt(&fixture, &attempt));
    clear_attempt(&attempt);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, ra), 0u);
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, ra, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_IDLE);
    /* back on a contiguous chain: a delta again */
    ASSERT_TRUE(log_publish_value(&fixture, log, 9u, 15u));
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, ra, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 6u);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(attempt.base_tick, 14u);
    clear_attempt(&attempt);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

/* An epoch whose packet cannot be built (over the packet limit) is not
 * consumed: the call fails and the same epoch is offered again. */
TEST(world_session_publish_from_log_keeps_an_epoch_that_failed_to_build)
{
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId reader;
    BreakWorldSessionSenderState state;
    u64 epoch = 55u;

    ASSERT_TRUE(fixture_init_scaled(&fixture, 4u, 16384u, 80u, 4096u, 8u, 64u));
    log = make_log(&fixture, 2u, false);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &reader));
    ASSERT_TRUE(log_publish_value(&fixture, log, 1u, 10u));
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, reader, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_INVALID);
    ASSERT_EQ(epoch, 55u);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 1u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_FALSE(state.attempt_pending);
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, reader, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_INVALID);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 1u);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

/* A resumed attempt keeps its epoch and maps the transport's result: no log
 * is still INVALID without touching the attempt, and a stopped reactor is
 * CLOSED. */
TEST(world_session_publish_from_log_resume_reports_epoch_invalid_and_closed)
{
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId reader;
    u64 epoch = 55u;

    ASSERT_TRUE(fixture_init(&fixture));
    log = make_log(&fixture, 2u, false);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &reader));
    ASSERT_TRUE(log_publish_value(&fixture, log, 1u, 10u));
    {
        /* an active attempt with no log: still refused, the attempt is kept */
        BreakWorldSessionSenderState state;
        for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
            if (break_net_reactor_send(fixture.reactor, 11u, BREAK_NET_MESSAGE_ID_PING, 1u, "x",
                                       1u) != BREAK_NET_SEND_OK) {
                break;
            }
        }
        ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, reader,
                                                       TEST_LEVEL, &epoch),
                  BREAK_WORLD_SESSION_LOG_OVERLOAD);
        ASSERT_EQ(epoch, 1u);
        epoch = 55u;
        ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, NULL, reader,
                                                       TEST_LEVEL, &epoch),
                  BREAK_WORLD_SESSION_LOG_INVALID);
        ASSERT_EQ(epoch, 55u);
        ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
        ASSERT_TRUE(state.attempt_pending);
        /* the reactor stops: a resumed attempt reports CLOSED */
        ASSERT_TRUE(break_net_reactor_stop(fixture.reactor, 1000u));
        ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, reader,
                                                       TEST_LEVEL, &epoch),
                  BREAK_WORLD_SESSION_LOG_CLOSED);
        ASSERT_EQ(epoch, 55u);
    }
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

/* An attempt started by publish_snapshot is resumed by publish_from_log
 * without reading the log, and reports epoch 0; the log's next epoch then
 * follows. */
TEST(world_session_publish_from_log_resumes_a_foreign_attempt_as_epoch_zero)
{
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId reader;
    BreakWorldSnapshot *direct;
    AttemptWire attempt;
    u64 epoch = 55u;

    ASSERT_TRUE(fixture_init(&fixture));
    log = make_log(&fixture, 2u, false);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &reader));
    ASSERT_TRUE(log_publish_value(&fixture, log, 1u, 10u));
    ASSERT_TRUE(set_value(fixture.authoritative, 9u));
    direct = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 20u);
    ASSERT_NOT_NULL(direct);
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        if (break_net_reactor_send(fixture.reactor, 11u, BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u) !=
            BREAK_NET_SEND_OK) {
            break;
        }
    }
    /* first a log epoch overloads and is then finished, so a stale epoch would show */
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, reader, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_OVERLOAD);
    ASSERT_EQ(epoch, 1u);
    {
        BreakNetOwnedMessage message;
        u64 outbound_connection = 0u;
        while (break_net_reactor_poll_outbound_for_test(fixture.reactor, &outbound_connection,
                                                        &message) == BREAK_NET_EVENT_OK) {
            break_net_message_release(&message);
        }
    }
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, reader, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 1u);
    (void)collect_attempt_for_connection(&fixture, 11u, &attempt);
    clear_attempt(&attempt);
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        if (break_net_reactor_send(fixture.reactor, 11u, BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u) !=
            BREAK_NET_SEND_OK) {
            break;
        }
    }
    ASSERT_EQ(break_world_session_publish_snapshot(fixture.session, 11u, direct, TEST_LEVEL),
              BREAK_NET_SEND_OVERLOAD);
    break_world_snapshot_release(direct);
    {
        BreakNetOwnedMessage message;
        u64 outbound_connection = 0u;
        while (break_net_reactor_poll_outbound_for_test(fixture.reactor, &outbound_connection,
                                                        &message) == BREAK_NET_EVENT_OK) {
            ASSERT_EQ(message.message_id, BREAK_NET_MESSAGE_ID_PING);
            break_net_message_release(&message);
        }
    }
    epoch = 55u;
    ASSERT_TRUE(log_publish_value(&fixture, log, 2u, 30u));
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, reader, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 0u);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.target_tick, 20u);
    clear_attempt(&attempt);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 1u);
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, reader, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 2u);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

static bool log_no_attempt_overload_keeps_epoch(u32 kind)
{
    Fixture fixture;
    BreakNetEntityMapConfig map_config = {8u, 1u};
    BreakNetEntityMap *publisher = NULL;
    BreakWorldSnapshotLog *log = NULL;
    BreakWorldSnapshotReaderId reader = 0u;
    BreakWorldSessionSenderState sender;
    AttemptWire attempt;
    BreakWorldSessionLogResult result;
    u64 epoch = 55u;
    u64 expected_epoch = kind == 1u ? 2u : 1u;
    bool ok = false;
    memset(&fixture, 0, sizeof(fixture));
    memset(&attempt, 0, sizeof(attempt));
    if (!break_net_entity_map_create(&map_config, &publisher)) goto cleanup;
    if (!fixture_init_scaled_with_identity(&fixture, 4u, 16384u, 4096u, 64u, 8u, 2u,
                                           publisher)) {
        goto cleanup;
    }
    log = make_log(&fixture, 4u, false);
    if (!log || !break_world_snapshot_log_add_reader(log, &reader) ||
        !log_publish_value(&fixture, log, 1u, 10u) ||
        break_net_entity_map_adopt(publisher, 100u, 1u, (Entity){1u, 1u}) !=
            BREAK_NET_ENTITY_OK) {
        goto cleanup;
    }
    if (kind == 1u) {
        epoch = 0u;
        result = break_world_session_publish_from_log(fixture.session, 11u, log, reader,
                                                      TEST_LEVEL, &epoch);
        if (result != BREAK_WORLD_SESSION_LOG_SENT || epoch != 1u ||
            !collect_attempt_for_connection(&fixture, 11u, &attempt) ||
            !ack_attempt(&fixture, &attempt)) {
            goto cleanup;
        }
        clear_attempt(&attempt);
        if (!log_publish_value(&fixture, log, 2u, 20u)) goto cleanup;
        break_world_session_test_fail_identity_delta_once();
    } else if (kind == 2u) {
        break_world_session_test_fail_fragment_once();
    } else {
        break_net_entity_map_test_set_alloc_budget(0u);
    }

    epoch = 55u;
    result = break_world_session_publish_from_log(fixture.session, 11u, log, reader,
                                                  TEST_LEVEL, &epoch);
    break_net_entity_map_test_set_alloc_budget(BREAK_NET_ENTITY_MAP_TEST_ALLOC_DISABLED);
    if (result != BREAK_WORLD_SESSION_LOG_OVERLOAD || epoch != 55u ||
        break_world_snapshot_log_backlog(log, reader) != 1u ||
        break_net_reactor_outbound_count(fixture.reactor) != 0u ||
        !break_world_session_sender_state(fixture.session, 11u, &sender) ||
        sender.attempt_pending) {
        goto cleanup;
    }
    epoch = 55u;
    result = break_world_session_publish_from_log(fixture.session, 11u, log, reader,
                                                  TEST_LEVEL, &epoch);
    if (result != BREAK_WORLD_SESSION_LOG_SENT || epoch != expected_epoch ||
        !collect_attempt_for_connection(&fixture, 11u, &attempt) ||
        attempt.kind != (kind == 1u ? BREAK_WORLD_DELTA_WIRE_DELTA
                                    : BREAK_WORLD_DELTA_WIRE_FULL) ||
        break_world_snapshot_log_backlog(log, reader) != 0u) {
        goto cleanup;
    }
    clear_attempt(&attempt);
    ok = true;

cleanup:
    break_net_entity_map_test_set_alloc_budget(BREAK_NET_ENTITY_MAP_TEST_ALLOC_DISABLED);
    clear_attempt(&attempt);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
    break_net_entity_map_destroy(publisher);
    return ok;
}

TEST(world_session_log_clone_failure_keeps_epoch)
{
    ASSERT_TRUE(log_no_attempt_overload_keeps_epoch(0u));
}

TEST(world_session_log_delta_encode_failure_keeps_epoch)
{
    ASSERT_TRUE(log_no_attempt_overload_keeps_epoch(1u));
}

TEST(world_session_log_fragment_failure_keeps_epoch)
{
    ASSERT_TRUE(log_no_attempt_overload_keeps_epoch(2u));
}

TEST(world_session_publish_from_log_validates_arguments)
{
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId reader;
    u64 epoch = 55u;

    ASSERT_TRUE(fixture_init(&fixture));
    log = make_log(&fixture, 2u, false);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &reader));
    ASSERT_TRUE(log_publish_value(&fixture, log, 1u, 10u));
    ASSERT_EQ(break_world_session_publish_from_log(NULL, 11u, log, reader, TEST_LEVEL, &epoch),
              BREAK_WORLD_SESSION_LOG_CLOSED);
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 99u, log, reader, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_CLOSED);
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, NULL, reader, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_INVALID);
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, reader + 1u,
                                                   TEST_LEVEL, &epoch),
              BREAK_WORLD_SESSION_LOG_INVALID);
    ASSERT_EQ(epoch, 55u);
    /* nothing was consumed by the refused calls */
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 1u);
    ASSERT_EQ(break_world_session_publish_from_log(fixture.session, 11u, log, reader, TEST_LEVEL,
                                                   &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 1u);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

static bool log_publish_world(Fixture *fixture, BreakWorldSnapshotLog *log, u64 tick)
{
    BreakWorldSnapshot *snapshot = break_world_snapshot_build(fixture->authoritative,
                                                              fixture->schemas, tick);
    BreakWorldSnapshotLogResult result;
    if (!snapshot) return false;
    result = break_world_snapshot_log_publish(log, snapshot, NULL);
    break_world_snapshot_release(snapshot);
    return result == BREAK_WORLD_SNAPSHOT_LOG_OK;
}

static u64 filtered_view_id(Fixture *fixture, u64 tick, BreakWorldSnapshotEntityFilter keep,
                            u32 limit)
{
    BreakWorldSnapshot *full = break_world_snapshot_build(fixture->authoritative,
                                                          fixture->schemas, tick);
    BreakWorldSnapshot *view = full ? break_world_snapshot_filter(full, keep, &limit) : NULL;
    u64 id = view ? break_world_snapshot_id(view) : 0u;
    break_world_snapshot_release(view);
    break_world_snapshot_release(full);
    return id;
}

static void fill_outbound(Fixture *fixture, BreakConnectionKey connection)
{
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        if (break_net_reactor_send(fixture->reactor, connection, BREAK_NET_MESSAGE_ID_PING, 1u,
                                   "x", 1u) != BREAK_NET_SEND_OK) {
            break;
        }
    }
}

static usize drain_pings(Fixture *fixture)
{
    BreakNetOwnedMessage message;
    u64 outbound_connection = 0u;
    usize others = 0u;
    while (break_net_reactor_poll_outbound_for_test(fixture->reactor, &outbound_connection,
                                                    &message) == BREAK_NET_EVENT_OK) {
        if (message.message_id != BREAK_NET_MESSAGE_ID_PING) ++others;
        break_net_message_release(&message);
    }
    return others;
}

/* world_session.h: the outputs are written on OK or OVERLOAD, including when a
 * resumed attempt finishes. They report the resumed attempt's view, not the
 * newly passed target (which a resume ignores). */
TEST(world_session_publish_snapshot_filtered_id_resume_reports_attempt_identity)
{
    Fixture fixture;
    AttemptWire attempt;
    BreakWorldSnapshot *first;
    BreakWorldSnapshot *view;
    BreakWorldSnapshot *other;
    u32 limit = 100u;
    u64 out_id = 0u;
    u64 out_tick = 0u;
    u64 view_id;

    ASSERT_TRUE(fixture_init(&fixture));
    (void)spawn_value(fixture.authoritative, 10u);
    (void)spawn_value(fixture.authoritative, 200u);
    first = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(first);
    view = break_world_snapshot_filter(first, keep_value_below, &limit);
    ASSERT_NOT_NULL(view);
    view_id = break_world_snapshot_id(view);
    break_world_snapshot_release(view);

    fill_outbound(&fixture, 11u);
    ASSERT_EQ(break_world_session_publish_snapshot_filtered_id(fixture.session, 11u, first,
                                                               TEST_LEVEL, keep_value_below,
                                                               &limit, &out_id, &out_tick),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_EQ(out_id, view_id);
    ASSERT_EQ(out_tick, 10u);
    ASSERT_EQ(drain_pings(&fixture), (usize)0u);

    other = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 30u);
    ASSERT_NOT_NULL(other);
    out_id = 0u;
    out_tick = 0u;
    ASSERT_EQ(break_world_session_publish_snapshot_filtered_id(fixture.session, 11u, other,
                                                               TEST_LEVEL, keep_value_below,
                                                               &limit, &out_id, &out_tick),
              BREAK_NET_SEND_OK);
    ASSERT_EQ(out_id, view_id);
    ASSERT_EQ(out_tick, 10u);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.target_snapshot_id, view_id);
    ASSERT_EQ(attempt.target_tick, 10u);
    clear_attempt(&attempt);

    break_world_snapshot_release(other);
    break_world_snapshot_release(first);
    fixture_dispose(&fixture);
}

TEST(world_session_publish_from_log_filtered_sends_each_connection_its_view)
{
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId ra;
    BreakWorldSnapshotReaderId rb;
    AttemptWire attempt;
    BreakWorldSnapshot *remote_snapshot;
    BreakWorldSessionStats stats;
    Entity near;
    Entity far;
    Value *near_value;
    Value *far_value;
    u64 low_ids[3];
    u64 high_ids[3];
    u64 epoch = 0u;
    u32 limit = 100u;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_open(fixture.session, 22u));
    log = make_log(&fixture, 4u, false);
    ASSERT_NOT_NULL(log);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &ra));
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &rb));
    near = spawn_value(fixture.authoritative, 10u);
    far = spawn_value(fixture.authoritative, 200u);
    near_value = (Value *)world_get_component(fixture.authoritative, near, TEST_COMPONENT);
    far_value = (Value *)world_get_component(fixture.authoritative, far, TEST_COMPONENT);
    ASSERT_NOT_NULL(near_value);
    ASSERT_NOT_NULL(far_value);
    for (u32 i = 0u; i < 3u; ++i) {
        near_value->value = 10u + i;
        far_value->value = 200u + i;
        low_ids[i] = filtered_view_id(&fixture, 10u + i, keep_value_below, limit);
        high_ids[i] = filtered_view_id(&fixture, 10u + i, keep_value_above, limit);
        ASSERT_NEQ(low_ids[i], 0u);
        ASSERT_NEQ(high_ids[i], 0u);
        ASSERT_NEQ(low_ids[i], high_ids[i]);
        ASSERT_TRUE(log_publish_world(&fixture, log, 10u + i));
    }

    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 11u, log, ra,
                                                                TEST_LEVEL, keep_value_below,
                                                                &limit, &epoch),
                  BREAK_WORLD_SESSION_LOG_SENT);
        ASSERT_EQ(epoch, (u64)i + 1u);
        ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
        ASSERT_EQ(attempt.kind, i == 0u ? BREAK_WORLD_DELTA_WIRE_FULL : BREAK_WORLD_DELTA_WIRE_DELTA);
        ASSERT_EQ(attempt.target_snapshot_id, low_ids[i]);
        ASSERT_EQ(attempt.target_tick, 10u + i);
        if (i != 0u) ASSERT_EQ(attempt.base_snapshot_id, low_ids[i - 1u]);
        ASSERT_TRUE(push_bytes(&fixture, attempt.delta_id, attempt.payload, attempt.payload_size));
        ASSERT_EQ(break_world_session_drain(fixture.session, 11u, fixture.remote, 1u), 1u);
        remote_snapshot = break_world_snapshot_build(fixture.remote, fixture.schemas, 10u + i);
        ASSERT_NOT_NULL(remote_snapshot);
        ASSERT_EQ(break_world_snapshot_id(remote_snapshot), low_ids[i]);
        break_world_snapshot_release(remote_snapshot);
        ASSERT_TRUE(ack_attempt(&fixture, &attempt));
        clear_attempt(&attempt);

        ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 22u, log, rb,
                                                                TEST_LEVEL, keep_value_above,
                                                                &limit, &epoch),
                  BREAK_WORLD_SESSION_LOG_SENT);
        ASSERT_EQ(epoch, (u64)i + 1u);
        ASSERT_TRUE(collect_attempt_for_connection(&fixture, 22u, &attempt));
        ASSERT_EQ(attempt.kind, i == 0u ? BREAK_WORLD_DELTA_WIRE_FULL : BREAK_WORLD_DELTA_WIRE_DELTA);
        ASSERT_EQ(attempt.target_snapshot_id, high_ids[i]);
        if (i != 0u) ASSERT_EQ(attempt.base_snapshot_id, high_ids[i - 1u]);
        ASSERT_TRUE(ack_attempt_for_connection(&fixture, 22u, &attempt, 1u, 0u));
        clear_attempt(&attempt);
    }
    ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 11u, log, ra,
                                                            TEST_LEVEL, keep_value_below, &limit,
                                                            NULL),
              BREAK_WORLD_SESSION_LOG_IDLE);
    ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 22u, log, rb,
                                                            TEST_LEVEL, keep_value_above, &limit,
                                                            NULL),
              BREAK_WORLD_SESSION_LOG_IDLE);
    ASSERT_FALSE(world_entity_exists(fixture.remote, far));
    break_world_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.need_full_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.applied_packets, 3u);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

static bool log_filtered_send_and_receive(Fixture *fixture, BreakWorldSnapshotLog *log,
                                          BreakWorldSnapshotReaderId reader, u32 *limit,
                                          u64 expected_epoch,
                                          BreakWorldDeltaWireKind expected_kind)
{
    AttemptWire attempt;
    u64 epoch = 0u;
    bool ok;
    if (break_world_session_publish_from_log_filtered(fixture->session, 11u, log, reader,
                                                      TEST_LEVEL, keep_value_below, limit,
                                                      &epoch) != BREAK_WORLD_SESSION_LOG_SENT ||
        epoch != expected_epoch || !collect_attempt_for_connection(fixture, 11u, &attempt)) {
        return false;
    }
    ok = attempt.kind == expected_kind &&
         push_bytes(fixture, attempt.delta_id, attempt.payload, attempt.payload_size) &&
         break_world_session_drain(fixture->session, 11u, fixture->remote, 1u) == 1u &&
         ack_attempt(fixture, &attempt);
    clear_attempt(&attempt);
    return ok;
}
TEST(world_session_publish_from_log_filtered_entity_reenters_view_as_delta)
{
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId reader;
    BreakWorldSessionStats stats;
    Value *roamer_value;
    Entity roamer;
    u32 limit = 100u;

    ASSERT_TRUE(fixture_init(&fixture));
    log = make_log(&fixture, 4u, false);
    ASSERT_NOT_NULL(log);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &reader));
    (void)spawn_value(fixture.authoritative, 10u);
    roamer = spawn_value(fixture.authoritative, 20u);
    ASSERT_EQ(roamer.index, 2u);
    roamer_value = (Value *)world_get_component(fixture.authoritative, roamer, TEST_COMPONENT);
    ASSERT_NOT_NULL(roamer_value);

    ASSERT_TRUE(log_publish_world(&fixture, log, 10u));
    ASSERT_TRUE(log_filtered_send_and_receive(&fixture, log, reader, &limit, 1u,
                                              BREAK_WORLD_DELTA_WIRE_FULL));
    ASSERT_TRUE(remote_matches_filtered_view(&fixture, 10u, limit));
    ASSERT_TRUE(world_entity_exists(fixture.remote, roamer));

    roamer_value->value = 200u;
    ASSERT_TRUE(log_publish_world(&fixture, log, 20u));
    ASSERT_TRUE(log_filtered_send_and_receive(&fixture, log, reader, &limit, 2u,
                                              BREAK_WORLD_DELTA_WIRE_DELTA));
    ASSERT_TRUE(remote_matches_filtered_view(&fixture, 20u, limit));
    ASSERT_FALSE(world_entity_exists(fixture.remote, roamer));

    roamer_value->value = 30u;
    ASSERT_TRUE(log_publish_world(&fixture, log, 30u));
    ASSERT_TRUE(log_filtered_send_and_receive(&fixture, log, reader, &limit, 3u,
                                              BREAK_WORLD_DELTA_WIRE_DELTA));
    ASSERT_TRUE(remote_matches_filtered_view(&fixture, 30u, limit));
    ASSERT_TRUE(world_entity_exists(fixture.remote, roamer));

    roamer_value->value = 300u;
    ASSERT_TRUE(log_publish_world(&fixture, log, 40u));
    ASSERT_TRUE(log_filtered_send_and_receive(&fixture, log, reader, &limit, 4u,
                                              BREAK_WORLD_DELTA_WIRE_DELTA));
    ASSERT_TRUE(remote_matches_filtered_view(&fixture, 40u, limit));
    ASSERT_FALSE(world_entity_exists(fixture.remote, roamer));

    break_world_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.need_full_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.applied_packets, 4u);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 0u);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

TEST(world_session_publish_from_log_filtered_full_after_lagged_is_the_view)
{
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId ra;
    BreakWorldSnapshotReaderId rb;
    AttemptWire attempt;
    BreakWorldSessionStats stats;
    Value *leaver_value;
    Entity leaver;
    Entity far;
    u64 view_id;
    u64 epoch = 0u;
    u32 limit = 100u;

    ASSERT_TRUE(fixture_init(&fixture));
    log = make_log(&fixture, 2u, true);
    ASSERT_NOT_NULL(log);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &ra));
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &rb));
    (void)spawn_value(fixture.authoritative, 10u);
    far = spawn_value(fixture.authoritative, 200u);
    leaver = spawn_value(fixture.authoritative, 50u);
    leaver_value = (Value *)world_get_component(fixture.authoritative, leaver, TEST_COMPONENT);
    ASSERT_NOT_NULL(leaver_value);
    ASSERT_TRUE(log_publish_world(&fixture, log, 10u));
    ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 11u, log, ra,
                                                            TEST_LEVEL, keep_value_below, &limit,
                                                            &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.target_snapshot_id,
              filtered_view_id(&fixture, 10u, keep_value_below, limit));
    ASSERT_TRUE(push_bytes(&fixture, attempt.delta_id, attempt.payload, attempt.payload_size));
    ASSERT_EQ(break_world_session_drain(fixture.session, 11u, fixture.remote, 1u), 1u);
    ASSERT_TRUE(remote_matches_filtered_view(&fixture, 10u, limit));
    ASSERT_TRUE(world_entity_exists(fixture.remote, leaver));
    ASSERT_TRUE(ack_attempt(&fixture, &attempt));
    clear_attempt(&attempt);
    for (u32 i = 0u; i < 4u; ++i) {
        leaver_value->value = 300u + i;
        ASSERT_TRUE(log_publish_world(&fixture, log, 11u + i));
    }
    view_id = filtered_view_id(&fixture, 14u, keep_value_below, limit);
    ASSERT_NEQ(view_id, 0u);
    ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 11u, log, ra,
                                                            TEST_LEVEL, keep_value_below, &limit,
                                                            &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 5u);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.target_tick, 14u);
    ASSERT_EQ(attempt.target_snapshot_id, view_id);
    ASSERT_TRUE(push_bytes(&fixture, attempt.delta_id, attempt.payload, attempt.payload_size));
    ASSERT_EQ(break_world_session_drain(fixture.session, 11u, fixture.remote, 1u), 1u);
    ASSERT_TRUE(remote_matches_filtered_view(&fixture, 14u, limit));
    ASSERT_FALSE(world_entity_exists(fixture.remote, leaver));
    ASSERT_FALSE(world_entity_exists(fixture.remote, far));
    ASSERT_TRUE(ack_attempt(&fixture, &attempt));
    clear_attempt(&attempt);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, ra), 0u);
    break_world_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.need_full_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.applied_packets, 2u);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

static BreakWorldSessionLogResult pre_change_log_result(BreakNetSendResult result)
{
    switch (result) {
    case BREAK_NET_SEND_OK: return BREAK_WORLD_SESSION_LOG_SENT;
    case BREAK_NET_SEND_OVERLOAD: return BREAK_WORLD_SESSION_LOG_OVERLOAD;
    case BREAK_NET_SEND_CLOSED: return BREAK_WORLD_SESSION_LOG_CLOSED;
    default: return BREAK_WORLD_SESSION_LOG_INVALID;
    }
}

static BreakWorldSessionLogResult pre_change_log_publish(Fixture *fixture,
                                                         BreakWorldSnapshotLog *log,
                                                         BreakWorldSnapshotReaderId reader,
                                                         u64 level_generation, u64 *pending_epoch,
                                                         u64 *out_epoch)
{
    BreakWorldSnapshotLogLease lease;
    BreakWorldSnapshotLogResult read;
    BreakWorldSessionSenderState state;
    BreakNetSendResult result;
    if (!break_world_session_sender_state(fixture->session, 11u, &state))
        return BREAK_WORLD_SESSION_LOG_CLOSED;
    if (state.attempt_pending) {
        result = break_world_session_publish_snapshot(fixture->session, 11u, NULL,
                                                      level_generation);
        if (result == BREAK_NET_SEND_OK || result == BREAK_NET_SEND_OVERLOAD)
            *out_epoch = *pending_epoch;
        return pre_change_log_result(result);
    }
    for (bool skip = false;;) {
        read = break_world_snapshot_log_peek(log, reader, &lease);
        if (read == BREAK_WORLD_SNAPSHOT_LOG_LAGGED) {
            BreakWorldSessionControl need_full;
            memset(&need_full, 0, sizeof(need_full));
            need_full.kind = BREAK_WORLD_SESSION_CONTROL_NEED_FULL;
            if (!send_control_to_session(fixture, &need_full))
                return BREAK_WORLD_SESSION_LOG_CLOSED;
            skip = true;
            continue;
        }
        if (read != BREAK_WORLD_SNAPSHOT_LOG_OK || !skip ||
            break_world_snapshot_log_backlog(log, reader) <= 1u) {
            break;
        }
        {
            u64 skipped = lease.epoch;
            break_world_snapshot_log_lease_release(&lease);
            (void)break_world_snapshot_log_advance(log, reader, skipped);
        }
    }
    if (read == BREAK_WORLD_SNAPSHOT_LOG_EMPTY) return BREAK_WORLD_SESSION_LOG_IDLE;
    if (read != BREAK_WORLD_SNAPSHOT_LOG_OK) return BREAK_WORLD_SESSION_LOG_INVALID;
    result = break_world_session_publish_snapshot(fixture->session, 11u, lease.snapshot,
                                                  level_generation);
    if (result == BREAK_NET_SEND_OK || result == BREAK_NET_SEND_OVERLOAD) {
        (void)break_world_snapshot_log_advance(log, reader, lease.epoch);
        *pending_epoch = lease.epoch;
        *out_epoch = lease.epoch;
    }
    break_world_snapshot_log_lease_release(&lease);
    return pre_change_log_result(result);
}

typedef struct {
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId pre_change_reader;
    BreakWorldSnapshotReaderId null_reader;
    u64 pending_epoch;
} NullKeepComparison;

static bool null_keep_round_matches(Fixture *fixture, NullKeepComparison *comparison,
                                    u64 level_generation, BreakWorldSessionLogResult expected,
                                    BreakWorldDeltaWireKind expected_kind)
{
    AttemptWire pre_change;
    AttemptWire nulled;
    u64 pre_change_epoch = 0u;
    u64 null_epoch = 0u;
    bool ok;
    if (expected == BREAK_WORLD_SESSION_LOG_OVERLOAD) {
        fill_outbound(fixture, 11u);
        if (pre_change_log_publish(fixture, comparison->log, comparison->pre_change_reader,
                                   level_generation, &comparison->pending_epoch,
                                   &pre_change_epoch) != BREAK_WORLD_SESSION_LOG_OVERLOAD ||
            drain_pings(fixture) != 0u) {
            return false;
        }
        fill_outbound(fixture, 22u);
        if (break_world_session_publish_from_log_filtered(
                fixture->session, 22u, comparison->log, comparison->null_reader,
                level_generation, NULL, NULL, &null_epoch) != BREAK_WORLD_SESSION_LOG_OVERLOAD ||
            drain_pings(fixture) != 0u || pre_change_epoch != null_epoch ||
            break_world_snapshot_log_backlog(comparison->log, comparison->pre_change_reader) !=
                break_world_snapshot_log_backlog(comparison->log, comparison->null_reader)) {
            return false;
        }
        expected = BREAK_WORLD_SESSION_LOG_SENT;
    }
    if (pre_change_log_publish(fixture, comparison->log, comparison->pre_change_reader,
                               level_generation, &comparison->pending_epoch,
                               &pre_change_epoch) != expected) {
        return false;
    }
    if (expected != BREAK_WORLD_SESSION_LOG_SENT) {
        return break_world_session_publish_from_log_filtered(
                   fixture->session, 22u, comparison->log, comparison->null_reader,
                   level_generation, NULL, NULL, &null_epoch) == expected &&
               break_net_reactor_outbound_count(fixture->reactor) == 0u &&
               break_world_snapshot_log_backlog(comparison->log,
                                                comparison->pre_change_reader) ==
                   break_world_snapshot_log_backlog(comparison->log, comparison->null_reader);
    }
    if (!collect_attempt_for_connection(fixture, 11u, &pre_change)) return false;
    if (break_world_session_publish_from_log_filtered(
            fixture->session, 22u, comparison->log, comparison->null_reader, level_generation,
            NULL, NULL, &null_epoch) != expected ||
        pre_change_epoch != null_epoch ||
        break_world_snapshot_log_backlog(comparison->log, comparison->pre_change_reader) !=
            break_world_snapshot_log_backlog(comparison->log, comparison->null_reader) ||
        !collect_attempt_for_connection(fixture, 22u, &nulled)) {
        clear_attempt(&pre_change);
        return false;
    }
    ok = pre_change.kind == expected_kind && pre_change.delta_id == nulled.delta_id &&
         pre_change.payload_size == nulled.payload_size &&
         memcmp(pre_change.payload, nulled.payload, pre_change.payload_size) == 0 &&
         ack_attempt_for_connection(fixture, 11u, &pre_change, 1u, 0u) &&
         ack_attempt_for_connection(fixture, 22u, &nulled, 1u, 0u);
    clear_attempt(&nulled);
    clear_attempt(&pre_change);
    return ok;
}

TEST(world_session_publish_from_log_filtered_null_keep_matches_pre_change_bytes)
{
    Fixture fixture;
    NullKeepComparison comparison;
    u64 tick = 10u;

    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_open(fixture.session, 22u));
    memset(&comparison, 0, sizeof(comparison));
    comparison.log = make_log(&fixture, 2u, true);
    ASSERT_NOT_NULL(comparison.log);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(comparison.log, &comparison.pre_change_reader));
    ASSERT_TRUE(break_world_snapshot_log_add_reader(comparison.log, &comparison.null_reader));
    (void)spawn_value(fixture.authoritative, 10u);
    (void)spawn_value(fixture.authoritative, 200u);

    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_TRUE(log_publish_value(&fixture, comparison.log, 100u + i, tick++));
        ASSERT_TRUE(null_keep_round_matches(&fixture, &comparison, TEST_LEVEL,
                                            BREAK_WORLD_SESSION_LOG_SENT,
                                            i == 0u ? BREAK_WORLD_DELTA_WIRE_FULL
                                                    : BREAK_WORLD_DELTA_WIRE_DELTA));
    }
    ASSERT_TRUE(null_keep_round_matches(&fixture, &comparison, TEST_LEVEL,
                                        BREAK_WORLD_SESSION_LOG_IDLE,
                                        BREAK_WORLD_DELTA_WIRE_DELTA));

    ASSERT_TRUE(log_publish_value(&fixture, comparison.log, 500u, tick++));
    ASSERT_TRUE(null_keep_round_matches(&fixture, &comparison, TEST_LEVEL + 1u,
                                        BREAK_WORLD_SESSION_LOG_INVALID,
                                        BREAK_WORLD_DELTA_WIRE_DELTA));
    ASSERT_EQ(break_world_snapshot_log_backlog(comparison.log, comparison.null_reader), 1u);
    ASSERT_TRUE(null_keep_round_matches(&fixture, &comparison, TEST_LEVEL,
                                        BREAK_WORLD_SESSION_LOG_OVERLOAD,
                                        BREAK_WORLD_DELTA_WIRE_DELTA));

    for (u32 i = 0u; i < 4u; ++i)
        ASSERT_TRUE(log_publish_value(&fixture, comparison.log, 600u + i, tick++));
    ASSERT_TRUE(null_keep_round_matches(&fixture, &comparison, TEST_LEVEL,
                                        BREAK_WORLD_SESSION_LOG_SENT,
                                        BREAK_WORLD_DELTA_WIRE_FULL));
    ASSERT_EQ(break_world_snapshot_log_backlog(comparison.log, comparison.null_reader), 0u);

    ASSERT_TRUE(log_publish_value(&fixture, comparison.log, 700u, tick++));
    ASSERT_TRUE(null_keep_round_matches(&fixture, &comparison, TEST_LEVEL,
                                        BREAK_WORLD_SESSION_LOG_SENT,
                                        BREAK_WORLD_DELTA_WIRE_DELTA));
    ASSERT_TRUE(null_keep_round_matches(&fixture, &comparison, TEST_LEVEL,
                                        BREAK_WORLD_SESSION_LOG_IDLE,
                                        BREAK_WORLD_DELTA_WIRE_DELTA));
    break_world_snapshot_log_destroy(comparison.log);
    fixture_dispose(&fixture);
}

TEST(world_session_publish_from_log_filtered_overload_resume_keeps_original_view)
{
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId reader;
    BreakWorldSessionSenderState state;
    AttemptWire attempt;
    u64 low_id;
    u64 wide_id;
    u64 epoch = 0u;
    u32 limit = 100u;

    ASSERT_TRUE(fixture_init(&fixture));
    log = make_log(&fixture, 4u, false);
    ASSERT_NOT_NULL(log);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &reader));
    (void)spawn_value(fixture.authoritative, 10u);
    (void)spawn_value(fixture.authoritative, 200u);
    ASSERT_TRUE(log_publish_world(&fixture, log, 10u));
    ASSERT_TRUE(log_publish_world(&fixture, log, 11u));
    low_id = filtered_view_id(&fixture, 10u, keep_value_below, 100u);
    wide_id = filtered_view_id(&fixture, 10u, keep_value_below, 1000u);
    ASSERT_NEQ(low_id, wide_id);

    fill_outbound(&fixture, 11u);
    ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 11u, log, reader,
                                                            TEST_LEVEL, keep_value_below, &limit,
                                                            &epoch),
              BREAK_WORLD_SESSION_LOG_OVERLOAD);
    ASSERT_EQ(epoch, 1u);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 1u);
    limit = 1000u;
    epoch = 0u;
    ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 11u, log, reader,
                                                            TEST_LEVEL, keep_value_below, &limit,
                                                            &epoch),
              BREAK_WORLD_SESSION_LOG_OVERLOAD);
    ASSERT_EQ(epoch, 1u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_TRUE(state.attempt_pending);
    ASSERT_EQ(state.attempt_target_snapshot_id, low_id);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 1u);
    ASSERT_EQ(drain_pings(&fixture), 0u);

    epoch = 0u;
    ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 11u, log, reader,
                                                            TEST_LEVEL, keep_value_below, &limit,
                                                            &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 1u);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.target_snapshot_id, low_id);
    ASSERT_TRUE(ack_attempt(&fixture, &attempt));
    clear_attempt(&attempt);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 1u);

    ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 11u, log, reader,
                                                            TEST_LEVEL, keep_value_below, &limit,
                                                            &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 2u);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(attempt.base_snapshot_id, low_id);
    ASSERT_EQ(attempt.target_snapshot_id,
              filtered_view_id(&fixture, 11u, keep_value_below, 1000u));
    clear_attempt(&attempt);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

TEST(world_session_publish_from_log_filtered_keeps_an_epoch_that_failed_to_build)
{
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId reader;
    BreakWorldSessionSenderState state;
    BreakWorldSessionStats stats;
    AttemptWire attempt;
    u64 epoch = 55u;
    u32 limit = 1000u;

    ASSERT_TRUE(fixture_init_scaled(&fixture, 4u, 16384u, 80u, 4096u, 8u, 64u));
    log = make_log(&fixture, 2u, false);
    ASSERT_NOT_NULL(log);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &reader));
    (void)spawn_value(fixture.authoritative, 10u);
    (void)spawn_value(fixture.authoritative, 200u);
    ASSERT_TRUE(log_publish_world(&fixture, log, 10u));
    ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 11u, log, reader,
                                                            TEST_LEVEL, keep_value_below, &limit,
                                                            &epoch),
              BREAK_WORLD_SESSION_LOG_INVALID);
    ASSERT_EQ(epoch, 55u);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 1u);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_FALSE(state.attempt_pending);

    limit = 0u;
    ASSERT_EQ(break_world_session_publish_from_log_filtered(fixture.session, 11u, log, reader,
                                                            TEST_LEVEL, keep_value_below, &limit,
                                                            &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 1u);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 0u);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.target_snapshot_id, filtered_view_id(&fixture, 10u, keep_value_below, 0u));
    ASSERT_TRUE(push_bytes(&fixture, attempt.delta_id, attempt.payload, attempt.payload_size));
    ASSERT_EQ(break_world_session_drain(fixture.session, 11u, fixture.remote, 1u), 1u);
    ASSERT_TRUE(ack_attempt(&fixture, &attempt));
    clear_attempt(&attempt);
    ASSERT_EQ(break_world_entity_count(fixture.remote), 0u);

    ASSERT_TRUE(set_value(fixture.authoritative, 20u));
    ASSERT_TRUE(log_publish_world(&fixture, log, 20u));
    ASSERT_TRUE(log_filtered_send_and_receive(&fixture, log, reader, &limit, 2u,
                                              BREAK_WORLD_DELTA_WIRE_DELTA));
    ASSERT_TRUE(remote_matches_filtered_view(&fixture, 20u, limit));
    ASSERT_EQ(break_world_entity_count(fixture.remote), 0u);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 0u);
    break_world_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.need_full_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.applied_packets, 2u);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

typedef struct {
    u32 calls;
    bool keep;
} ComponentViewChoice;

static bool keep_component_by_flag(void *user, const BreakWorldSnapshot *snapshot,
                                   Entity entity, ComponentType component) {
    ComponentViewChoice *choice = (ComponentViewChoice *)user;
    (void)snapshot;
    (void)entity;
    (void)component;
    choice->calls++;
    return choice->keep;
}

static u64 component_view_id(Fixture *fixture, u64 tick, bool keep) {
    BreakWorldSnapshot *full = break_world_snapshot_build(fixture->authoritative,
                                                          fixture->schemas, tick);
    ComponentViewChoice choice = {0u, keep};
    BreakWorldSnapshotViewFilter filter = {0};
    BreakWorldSnapshot *view;
    u64 id;
    filter.keep_component = keep_component_by_flag;
    filter.user = &choice;
    view = full ? break_world_snapshot_filter_view(full, &filter) : NULL;
    id = view ? break_world_snapshot_id(view) : 0u;
    break_world_snapshot_release(view);
    break_world_snapshot_release(full);
    return id;
}

static bool receive_view_attempt(Fixture *fixture, BreakConnectionKey connection,
                                 World *remote, const AttemptWire *attempt) {
    return push_bytes_for_connection(fixture, connection, attempt->delta_id,
                                     attempt->payload, attempt->payload_size) &&
           break_world_session_drain(fixture->session, connection, remote, 1u) == 1u;
}

TEST(world_session_snapshot_view_filters_components_per_connection) {
    Fixture fixture;
    World *remote_a = world_create();
    World *remote_b = world_create();
    Entity first;
    Entity second;
    BreakWorldSnapshot *first_target;
    BreakWorldSnapshot *second_target;
    BreakWorldSnapshotViewFilter filter = {0};
    ComponentViewChoice choice = {0u, false};
    AttemptWire attempt;
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(break_world_session_open(fixture.session, 22u));
    ASSERT_NOT_NULL(remote_a);
    ASSERT_NOT_NULL(remote_b);
    world_register_component(remote_a, TEST_COMPONENT, sizeof(Value));
    world_register_component(remote_b, TEST_COMPONENT, sizeof(Value));
    first = spawn_value(fixture.authoritative, 10u);
    first_target = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 10u);
    ASSERT_NOT_NULL(first_target);
    filter.keep_component = keep_component_by_flag;
    filter.user = &choice;

    ASSERT_EQ(break_world_session_publish_snapshot_view_id(
                  fixture.session, 11u, first_target, TEST_LEVEL, &filter, NULL, NULL),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.target_snapshot_id, component_view_id(&fixture, 10u, false));
    ASSERT_TRUE(receive_view_attempt(&fixture, 11u, remote_a, &attempt));
    ASSERT_TRUE(ack_attempt_for_connection(&fixture, 11u, &attempt, 1u, 0u));
    clear_attempt(&attempt);
    ASSERT_TRUE(world_entity_exists(remote_a, first));
    ASSERT_TRUE(world_get_component(remote_a, first, TEST_COMPONENT) == NULL);

    choice.keep = true;
    ASSERT_EQ(break_world_session_publish_snapshot_view_id(
                  fixture.session, 22u, first_target, TEST_LEVEL, &filter, NULL, NULL),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 22u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.target_snapshot_id, component_view_id(&fixture, 10u, true));
    ASSERT_TRUE(receive_view_attempt(&fixture, 22u, remote_b, &attempt));
    ASSERT_TRUE(ack_attempt_for_connection(&fixture, 22u, &attempt, 1u, 0u));
    clear_attempt(&attempt);
    ASSERT_EQ(((const Value *)world_get_component(remote_b, first, TEST_COMPONENT))->value, 10u);

    second = spawn_value(fixture.authoritative, 20u);
    second_target = break_world_snapshot_build(fixture.authoritative, fixture.schemas, 20u);
    ASSERT_NOT_NULL(second_target);
    choice.keep = false;
    ASSERT_EQ(break_world_session_publish_snapshot_view_id(
                  fixture.session, 11u, second_target, TEST_LEVEL, &filter, NULL, NULL),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_TRUE(receive_view_attempt(&fixture, 11u, remote_a, &attempt));
    ASSERT_TRUE(ack_attempt_for_connection(&fixture, 11u, &attempt, 1u, 0u));
    clear_attempt(&attempt);
    ASSERT_TRUE(world_entity_exists(remote_a, second));
    ASSERT_TRUE(world_get_component(remote_a, second, TEST_COMPONENT) == NULL);

    choice.keep = true;
    ASSERT_EQ(break_world_session_publish_snapshot_view_id(
                  fixture.session, 22u, second_target, TEST_LEVEL, &filter, NULL, NULL),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 22u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_TRUE(receive_view_attempt(&fixture, 22u, remote_b, &attempt));
    ASSERT_TRUE(ack_attempt_for_connection(&fixture, 22u, &attempt, 1u, 0u));
    clear_attempt(&attempt);
    ASSERT_EQ(((const Value *)world_get_component(remote_b, second, TEST_COMPONENT))->value, 20u);

    break_world_snapshot_release(second_target);
    break_world_snapshot_release(first_target);
    world_destroy(remote_b);
    world_destroy(remote_a);
    fixture_dispose(&fixture);
}

TEST(world_session_log_view_filters_every_epoch) {
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId reader;
    BreakWorldSnapshotViewFilter filter = {0};
    ComponentViewChoice choice = {0u, false};
    Entity first;
    Entity second;
    AttemptWire attempt;
    u64 epoch = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    log = make_log(&fixture, 4u, false);
    ASSERT_NOT_NULL(log);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &reader));
    first = spawn_value(fixture.authoritative, 10u);
    ASSERT_TRUE(log_publish_world(&fixture, log, 10u));
    filter.keep_component = keep_component_by_flag;
    filter.user = &choice;

    ASSERT_EQ(break_world_session_publish_from_log_view(
                  fixture.session, 11u, log, reader, TEST_LEVEL, &filter, &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 1u);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(receive_view_attempt(&fixture, 11u, fixture.remote, &attempt));
    ASSERT_TRUE(ack_attempt(&fixture, &attempt));
    clear_attempt(&attempt);
    ASSERT_TRUE(world_entity_exists(fixture.remote, first));
    ASSERT_TRUE(world_get_component(fixture.remote, first, TEST_COMPONENT) == NULL);

    second = spawn_value(fixture.authoritative, 20u);
    ASSERT_TRUE(log_publish_world(&fixture, log, 20u));
    ASSERT_EQ(break_world_session_publish_from_log_view(
                  fixture.session, 11u, log, reader, TEST_LEVEL, &filter, &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 2u);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_TRUE(receive_view_attempt(&fixture, 11u, fixture.remote, &attempt));
    ASSERT_TRUE(ack_attempt(&fixture, &attempt));
    clear_attempt(&attempt);
    ASSERT_TRUE(world_entity_exists(fixture.remote, second));
    ASSERT_TRUE(world_get_component(fixture.remote, second, TEST_COMPONENT) == NULL);
    ASSERT_EQ(break_world_session_publish_from_log_view(
                  fixture.session, 11u, log, reader, TEST_LEVEL, &filter, NULL),
              BREAK_WORLD_SESSION_LOG_IDLE);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 0u);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

TEST(world_session_view_resume_does_not_refilter) {
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId reader;
    BreakWorldSessionSenderState state;
    BreakWorldSnapshotViewFilter filter = {0};
    ComponentViewChoice choice = {0u, true};
    AttemptWire attempt;
    u64 expected_id;
    u64 epoch = 0u;
    u32 calls_after_first;
    ASSERT_TRUE(fixture_init(&fixture));
    log = make_log(&fixture, 4u, false);
    ASSERT_NOT_NULL(log);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &reader));
    (void)spawn_value(fixture.authoritative, 10u);
    ASSERT_TRUE(log_publish_world(&fixture, log, 10u));
    ASSERT_TRUE(log_publish_world(&fixture, log, 11u));
    expected_id = component_view_id(&fixture, 10u, true);
    filter.keep_component = keep_component_by_flag;
    filter.user = &choice;

    fill_outbound(&fixture, 11u);
    ASSERT_EQ(break_world_session_publish_from_log_view(
                  fixture.session, 11u, log, reader, TEST_LEVEL, &filter, &epoch),
              BREAK_WORLD_SESSION_LOG_OVERLOAD);
    ASSERT_EQ(epoch, 1u);
    ASSERT_TRUE(choice.calls > 0u);
    calls_after_first = choice.calls;
    choice.keep = false;
    epoch = 0u;
    ASSERT_EQ(break_world_session_publish_from_log_view(
                  fixture.session, 11u, log, reader, TEST_LEVEL, &filter, &epoch),
              BREAK_WORLD_SESSION_LOG_OVERLOAD);
    ASSERT_EQ(epoch, 1u);
    ASSERT_EQ(choice.calls, calls_after_first);
    ASSERT_TRUE(break_world_session_sender_state(fixture.session, 11u, &state));
    ASSERT_TRUE(state.attempt_pending);
    ASSERT_EQ(state.attempt_target_snapshot_id, expected_id);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 1u);
    ASSERT_EQ(drain_pings(&fixture), 0u);

    epoch = 0u;
    ASSERT_EQ(break_world_session_publish_from_log_view(
                  fixture.session, 11u, log, reader, TEST_LEVEL, &filter, &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 1u);
    ASSERT_EQ(choice.calls, calls_after_first);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.target_snapshot_id, expected_id);
    ASSERT_TRUE(ack_attempt(&fixture, &attempt));
    clear_attempt(&attempt);

    epoch = 0u;
    ASSERT_EQ(break_world_session_publish_from_log_view(
                  fixture.session, 11u, log, reader, TEST_LEVEL, &filter, &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 2u);
    ASSERT_TRUE(choice.calls > calls_after_first);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(attempt.base_snapshot_id, expected_id);
    ASSERT_EQ(attempt.target_snapshot_id, component_view_id(&fixture, 11u, false));
    clear_attempt(&attempt);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

TEST(world_session_invalid_view_does_not_consume_log_epoch) {
    Fixture fixture;
    BreakWorldSnapshotLog *log;
    BreakWorldSnapshotReaderId reader;
    BreakWorldSnapshotViewFilter filter = {0};
    ComponentViewChoice choice = {0u, true};
    AttemptWire attempt;
    u64 epoch = 55u;
    ASSERT_TRUE(fixture_init(&fixture));
    log = make_log(&fixture, 2u, false);
    ASSERT_NOT_NULL(log);
    ASSERT_TRUE(break_world_snapshot_log_add_reader(log, &reader));
    (void)spawn_value(fixture.authoritative, 10u);
    ASSERT_TRUE(log_publish_world(&fixture, log, 10u));

    ASSERT_EQ(break_world_session_publish_from_log_view(
                  fixture.session, 11u, log, reader, TEST_LEVEL, &filter, &epoch),
              BREAK_WORLD_SESSION_LOG_INVALID);
    ASSERT_EQ(epoch, 55u);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 1u);
    filter.keep_component = keep_component_by_flag;
    filter.user = &choice;
    ASSERT_EQ(break_world_session_publish_from_log_view(
                  fixture.session, 11u, log, reader, TEST_LEVEL, &filter, &epoch),
              BREAK_WORLD_SESSION_LOG_SENT);
    ASSERT_EQ(epoch, 1u);
    ASSERT_EQ(break_world_snapshot_log_backlog(log, reader), 0u);
    ASSERT_TRUE(collect_attempt_for_connection(&fixture, 11u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    clear_attempt(&attempt);
    break_world_snapshot_log_destroy(log);
    fixture_dispose(&fixture);
}

TEST_MAIN_BEGIN()
    RUN_TEST(world_session_publish_filtered_delta_chain_follows_scope_changes);
    RUN_TEST(world_session_publish_filtered_entity_reenters_scope_without_need_full);
    RUN_TEST(world_session_publish_snapshot_filtered_fans_shared_target_per_scope);
    RUN_TEST(world_session_publish_snapshot_filtered_null_keep_matches_unfiltered);
    RUN_TEST(world_session_publish_snapshot_filtered_id_reports_view_identity);
    RUN_TEST(world_session_publish_snapshot_filtered_id_null_keep_reports_target_identity);
    RUN_TEST(world_session_publish_snapshot_filtered_id_resume_reports_attempt_identity);
    RUN_TEST(world_session_publish_filtered_sends_only_scoped_entities);
    RUN_TEST(world_session_publish_filtered_null_keep_matches_unfiltered);
    RUN_TEST(world_session_publish_filtered_scopes_each_connection_independently);
    RUN_TEST(world_session_need_full_is_rate_limited_and_control_wire_has_last_good);
    RUN_TEST(world_session_ack_trims_history_and_need_full_publishes_fresh_full);
    RUN_TEST(world_session_sender_state_reports_force_full_until_full_is_sent);
    RUN_TEST(world_session_ack_after_need_full_does_not_reuse_unconfirmed_baseline);
    RUN_TEST(world_session_history_count_and_byte_limits_fall_back_to_full);
    RUN_TEST(world_session_packet_limit_rejects_without_allocating_history);
    RUN_TEST(world_session_fragment_count_invalid_releases_attempt);
    RUN_TEST(world_session_overload_resumes_same_immutable_attempt);
    RUN_TEST(world_session_sender_state_reports_actual_active_snapshot_attempt);
    RUN_TEST(world_session_reconnect_clears_sender_receiver_and_rate_state);
    RUN_TEST(world_session_rebaseline_resets_sender_and_requires_current_ack);
    RUN_TEST(world_session_rebaseline_discards_old_overload_attempt);
    RUN_TEST(world_session_rebaseline_rejects_stale_v1_v2_control_collisions);
    RUN_TEST(world_session_rebaseline_multi_connection_ack_is_independent);
    RUN_TEST(world_session_control_send_uses_exact_v1_and_v2_wire);
    RUN_TEST(world_session_control_rejects_version_length_and_level_mismatch);
    RUN_TEST(world_session_rebaseline_close_reopen_keeps_level_and_clears_connection);
    RUN_TEST(world_session_shared_snapshot_fanout_uses_per_connection_base);
    RUN_TEST(world_session_snapshot_overload_is_independent_and_ignores_new_target);
    RUN_TEST(world_session_legacy_unacknowledged_full_can_refresh_same_tick);
    RUN_TEST(world_session_legacy_need_full_can_refresh_same_tick);
    RUN_TEST(world_session_snapshot_invalid_input_is_atomic_and_preserves_delta_id);
    RUN_TEST(world_session_snapshot_rebaseline_rejects_old_lease_and_refills_both);
    RUN_TEST(world_session_publish_from_log_delivers_every_epoch_in_order);
    RUN_TEST(world_session_publish_from_log_sends_full_after_lagged);
    RUN_TEST(world_session_publish_from_log_keeps_an_epoch_that_failed_to_build);
    RUN_TEST(world_session_publish_from_log_resume_reports_epoch_invalid_and_closed);
    RUN_TEST(world_session_publish_from_log_resumes_a_foreign_attempt_as_epoch_zero);
    RUN_TEST(world_session_log_clone_failure_keeps_epoch);
    RUN_TEST(world_session_log_delta_encode_failure_keeps_epoch);
    RUN_TEST(world_session_log_fragment_failure_keeps_epoch);
    RUN_TEST(world_session_publish_from_log_validates_arguments);
    RUN_TEST(world_session_publish_from_log_filtered_sends_each_connection_its_view);
    RUN_TEST(world_session_publish_from_log_filtered_entity_reenters_view_as_delta);
    RUN_TEST(world_session_publish_from_log_filtered_full_after_lagged_is_the_view);
    RUN_TEST(world_session_publish_from_log_filtered_null_keep_matches_pre_change_bytes);
    RUN_TEST(world_session_publish_from_log_filtered_overload_resume_keeps_original_view);
    RUN_TEST(world_session_publish_from_log_filtered_keeps_an_epoch_that_failed_to_build);
    RUN_TEST(world_session_snapshot_view_filters_components_per_connection);
    RUN_TEST(world_session_log_view_filters_every_epoch);
    RUN_TEST(world_session_view_resume_does_not_refilter);
    RUN_TEST(world_session_invalid_view_does_not_consume_log_epoch);
TEST_MAIN_END()
