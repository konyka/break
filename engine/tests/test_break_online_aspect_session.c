#include "test_framework.h"

#include <network/break_net_envelope.h>
#include <network/break_net_message.h>
#include <network/break_net_message_registry.h>
#include <network/break_online_aspect_replication.h>
#include <network/break_online_aspect_session.h>
#include <network/break_replication_wire.h>
#include <network/break_session.h>
#include <snow/acceptor.h>
#include <snow/endpoint.h>

#include <arpa/inet.h>
#include <stdint.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

extern int usleep(unsigned int);

#define TEST_PACKET_CAPACITY 256u
#define TEST_COMPLETION_CAPACITY 8u
#define TEST_ASPECT_IDENTITY UINT64_C(0x1020304050607080)

typedef struct AspectSessionFixture {
    BreakAspectStore *authoritative;
    BreakAspectStore *remote;
    BreakAspectSession *session;
    BreakOnlineHandle object;
    uint64_t now;
} AspectSessionFixture;

typedef struct AspectReactorFixture {
    BreakNetReactor *reactor;
    SnowAcceptor *acceptor;
} AspectReactorFixture;

static uint64_t test_aspect_session_clock(void *user)
{
    return *(const uint64_t *)user;
}

static BreakAspectSessionConfig test_aspect_session_config(BreakAspectStore *store,
                                                            uint64_t *now)
{
    BreakAspectSessionConfig config;
    memset(&config, 0, sizeof(config));
    config.store = store;
    config.bridge.max_connections = 2u;
    config.bridge.stream_capacity = 4u;
    config.bridge.max_pending_bytes_per_connection = 1024u;
    config.bridge.max_total_pending_bytes = 2048u;
    config.bridge.max_metadata_bytes_per_connection = 4096u;
    config.bridge.max_total_metadata_bytes = 8192u;
    config.bridge.max_fragment_bytes = 64u;
    config.bridge.max_fragment_count = 16u;
    config.bridge.completion_capacity = TEST_COMPLETION_CAPACITY;
    config.bridge.max_completion_packet_bytes = TEST_PACKET_CAPACITY;
    config.bridge.max_completion_queue_bytes = 2u * TEST_PACKET_CAPACITY;
    config.bridge.expiry_interval = 5u;
    config.bridge.expiry_max_idle = 10u;
    config.bridge.clock = test_aspect_session_clock;
    config.bridge.clock_user = now;
    return config;
}

static BreakAspectStore *test_aspect_store(void)
{
    BreakAspectStoreConfig config = {4u, 16u, TEST_PACKET_CAPACITY, false};
    BreakAspectSchema health = {2u, 1u, BREAK_ASPECT_U32, 4u};
    BreakAspectStore *store = NULL;
    if (break_aspect_store_create(&config, &store) != BREAK_RUNTIME_OK) return NULL;
    if (break_aspect_schema_register(store, &health) != BREAK_RUNTIME_OK) {
        break_aspect_store_destroy(store);
        return NULL;
    }
    return store;
}

static bool test_fixture_init_with(AspectSessionFixture *fixture,
                                   BreakNetReactor *reactor, bool expiry_enabled)
{
    BreakAspectSessionConfig config;
    memset(fixture, 0, sizeof(*fixture));
    fixture->authoritative = test_aspect_store();
    fixture->remote = test_aspect_store();
    if (!fixture->authoritative || !fixture->remote ||
        break_aspect_object_create(fixture->authoritative, &fixture->object) !=
            BREAK_RUNTIME_OK ||
        break_aspect_object_adopt(fixture->remote, fixture->object) != BREAK_RUNTIME_OK) {
        return false;
    }
    config = test_aspect_session_config(fixture->remote, &fixture->now);
    config.bridge.reactor = reactor;
    config.bridge.expiry_enabled = expiry_enabled;
    fixture->session = break_aspect_session_create(&config);
    return fixture->session != NULL;
}

static bool test_fixture_init(AspectSessionFixture *fixture)
{
    return test_fixture_init_with(fixture, NULL, false);
}

static void test_fixture_dispose(AspectSessionFixture *fixture)
{
    break_aspect_session_destroy(fixture->session);
    break_aspect_store_destroy(fixture->remote);
    break_aspect_store_destroy(fixture->authoritative);
    memset(fixture, 0, sizeof(*fixture));
}

static bool test_encode_baseline(AspectSessionFixture *fixture, u32 value, u64 epoch,
                                 u8 *packet, usize *packet_size)
{
    return break_aspect_set_u32(fixture->authoritative, fixture->object, 2u, value) ==
               BREAK_RUNTIME_OK &&
           break_aspect_encode_with_epoch(
               fixture->authoritative, fixture->object,
               break_aspect_active_mask(fixture->authoritative, fixture->object),
               BREAK_ASPECT_BASELINE, epoch, packet, TEST_PACKET_CAPACITY,
               packet_size) == BREAK_RUNTIME_OK;
}

static bool test_encode_dirty(AspectSessionFixture *fixture, u32 value, u64 epoch,
                              u8 *packet, usize *packet_size)
{
    return break_aspect_set_u32(fixture->authoritative, fixture->object, 2u, value) ==
               BREAK_RUNTIME_OK &&
           break_aspect_encode_with_epoch(
               fixture->authoritative, fixture->object, UINT64_C(1) << 1u,
               BREAK_ASPECT_DIRTY, epoch, packet, TEST_PACKET_CAPACITY,
               packet_size) == BREAK_RUNTIME_OK;
}

static bool test_push_fragment(BreakAspectSession *session, BreakConnectionKey connection,
                               const BreakReplicationFragment *fragment)
{
    u8 wire[BREAK_REPLICATION_WIRE_HEADER_SIZE + 64u];
    usize wire_size = 0u;
    BreakNetOwnedMessage message;
    memset(&message, 0, sizeof(message));
    if (break_replication_wire_encode(fragment, wire, sizeof(wire), &wire_size) !=
        BREAK_REPLICATION_FRAGMENT_OK) {
        return false;
    }
    message.message_id = BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT;
    message.protocol_version = BREAK_REPLICATION_WIRE_VERSION;
    message.sequence = 1u;
    message.data = wire;
    message.size = wire_size;
    return break_replication_session_handle_message(
        connection, &message, break_aspect_session_bridge(session));
}

static bool test_push_payload(BreakAspectSession *session, BreakConnectionKey connection,
                              u64 delta_id, u64 base_id, const void *payload,
                              usize payload_size)
{
    BreakReplicationFragment *fragments = NULL;
    usize count = 0u;
    usize i;
    bool handled = true;
    if (break_replication_fragment_payload(delta_id, base_id, payload, payload_size,
                                           17u, &fragments, &count) !=
        BREAK_REPLICATION_FRAGMENT_OK) {
        return false;
    }
    for (i = 0u; i < count; ++i) {
        if (!test_push_fragment(session, connection, &fragments[i])) {
            handled = false;
            break;
        }
    }
    break_replication_fragments_free(fragments, count);
    return handled;
}

static bool test_push_fixture_packet(AspectSessionFixture *fixture,
                                     BreakConnectionKey connection, u64 delta_id,
                                     const void *packet, usize packet_size)
{
    return test_push_payload(fixture->session, connection, delta_id,
                             break_aspect_schema_hash(fixture->remote), packet,
                             packet_size);
}

static void test_store_u64(u8 *out, u64 value)
{
    u32 i;
    for (i = 0u; i < 8u; ++i) out[i] = (u8)(value >> (i * 8u));
}

static bool test_reactor_start(AspectReactorFixture *fixture)
{
    BreakNetReactorConfig config = {BREAK_NET_DRIVE_STEP, 0, 4u, 1000, 1000u, 1u, false};
    SnowEndpoint *endpoint = NULL;
    memset(fixture, 0, sizeof(*fixture));
    if (SnowEndpointCreate(&endpoint) != SNOW_OK ||
        SnowEndpointSetHost(endpoint, "127.0.0.1") != SNOW_OK ||
        SnowEndpointSetPort(endpoint, 0) != SNOW_OK ||
        SnowAcceptorCreate(endpoint, &fixture->acceptor) != SNOW_OK) {
        SnowEndpointDestroy(endpoint);
        return false;
    }
    SnowEndpointDestroy(endpoint);
    if (SnowAcceptorBind(fixture->acceptor, 1) != SNOW_OK) {
        SnowAcceptorDestroy(fixture->acceptor);
        fixture->acceptor = NULL;
        return false;
    }
    fixture->reactor = break_net_reactor_create(&config);
    if (!fixture->reactor ||
        !break_net_reactor_set_acceptor(fixture->reactor, fixture->acceptor) ||
        !break_net_reactor_start(fixture->reactor)) {
        break_net_reactor_destroy(fixture->reactor);
        SnowAcceptorDestroy(fixture->acceptor);
        memset(fixture, 0, sizeof(*fixture));
        return false;
    }
    return true;
}

static void test_reactor_dispose(AspectReactorFixture *fixture)
{
    if (fixture->reactor) {
        (void)break_net_reactor_stop(fixture->reactor, 1000u);
        break_net_reactor_destroy(fixture->reactor);
    }
    if (fixture->acceptor) SnowAcceptorDestroy(fixture->acceptor);
    memset(fixture, 0, sizeof(*fixture));
}

TEST(aspect_session_create_validate_and_null_calls_are_safe)
{
    uint64_t now = 0u;
    BreakAspectStore *store = test_aspect_store();
    BreakAspectSessionConfig config = test_aspect_session_config(store, &now);
    BreakAspectSessionConfig invalid;
    BreakAspectSession *session;
    BreakAspectSessionStats stats;
    BreakAspectSessionStats zero;
    BreakReplicationFragment fragment;

    ASSERT_NOT_NULL(store);
    memset(&fragment, 0, sizeof(fragment));
    memset(&zero, 0, sizeof(zero));
    ASSERT_TRUE(break_aspect_session_create(NULL) == NULL);
    invalid = config;
    invalid.store = NULL;
    ASSERT_TRUE(break_aspect_session_create(&invalid) == NULL);
    invalid = config;
    invalid.bridge.clock = NULL;
    ASSERT_TRUE(break_aspect_session_create(&invalid) == NULL);
    session = break_aspect_session_create(&config);
    ASSERT_NOT_NULL(session);
    ASSERT_NOT_NULL(break_aspect_session_bridge(session));
    ASSERT_TRUE(break_aspect_session_bridge(NULL) == NULL);
    ASSERT_FALSE(break_aspect_session_open(NULL, 1u));
    ASSERT_FALSE(break_aspect_session_open(session, 0u));
    ASSERT_TRUE(break_aspect_session_open(session, 1u));
    ASSERT_FALSE(break_aspect_session_open(session, 1u));
    ASSERT_FALSE(break_aspect_session_close(NULL, 1u));
    ASSERT_FALSE(break_aspect_session_close(session, 2u));
    ASSERT_TRUE(break_aspect_session_close(session, 1u));
    ASSERT_EQ(break_aspect_session_tick(NULL, 0u), 0u);
    ASSERT_EQ(break_aspect_session_drain(NULL, 1u), 0u);
    ASSERT_EQ(break_aspect_session_send(NULL, 1u, &fragment), BREAK_RUNTIME_CLOSED);
    memset(&stats, 0xa5, sizeof(stats));
    break_aspect_session_stats(NULL, &stats);
    ASSERT_TRUE(memcmp(&stats, &zero, sizeof(stats)) == 0);
    break_aspect_session_stats(session, NULL);
    break_aspect_session_stats(session, &stats);
    ASSERT_TRUE(memcmp(&stats, &zero, sizeof(stats)) == 0);
    break_aspect_session_destroy(session);
    break_aspect_session_destroy(NULL);
    break_aspect_store_destroy(store);
}

TEST(aspect_session_handler_queues_valid_bra1_without_mutating_store)
{
    AspectSessionFixture fixture;
    BreakAspectSessionStats stats;
    u8 packet[TEST_PACKET_CAPACITY];
    usize packet_size = 0u;
    u32 value = 0u;

    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 11u));
    ASSERT_TRUE(test_encode_baseline(&fixture, 42u, 1u, packet, &packet_size));
    ASSERT_TRUE(test_push_fixture_packet(&fixture, 11u, 9u, packet, packet_size));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.connections, 1u);
    ASSERT_EQ(stats.bridge.completed_packets, 1u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.applied_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 0u);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, fixture.object), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &value),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(value, 0u);
    test_fixture_dispose(&fixture);
}

TEST(aspect_session_open_uses_schema_base_and_drain_applies_valid_bra1)
{
    AspectSessionFixture fixture;
    BreakAspectSessionStats stats;
    u8 packet[TEST_PACKET_CAPACITY];
    usize packet_size = 0u;
    u32 value = 0u;

    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 11u));
    ASSERT_TRUE(test_encode_baseline(&fixture, 42u, 1u, packet, &packet_size));
    ASSERT_TRUE(test_push_fixture_packet(&fixture, 11u, 9u, packet, packet_size));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.connections, 1u);
    ASSERT_EQ(stats.bridge.completed_packets, 1u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.bridge.completion_bytes, packet_size);
    ASSERT_EQ(stats.applied_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 0u);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, fixture.object), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, fixture.object), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &value),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_session_drain(fixture.session, 1u), 1u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(value, 42u);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, fixture.object), UINT64_C(1) << 1u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 1u);
    ASSERT_EQ(stats.bridge.completed_packets, 1u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.bridge.completion_bytes, 0u);
    test_fixture_dispose(&fixture);
}

TEST(aspect_session_schema_mismatch_is_rejected_then_valid_packet_still_drains)
{
    AspectSessionFixture fixture;
    BreakAspectSessionStats stats;
    u8 packet[TEST_PACKET_CAPACITY];
    u8 mismatched[TEST_PACKET_CAPACITY];
    usize packet_size = 0u;
    u32 value = 0u;

    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 11u));
    ASSERT_EQ(break_aspect_set_u32(fixture.remote, fixture.object, 2u, 99u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, fixture.object), 1u);
    ASSERT_TRUE(test_encode_baseline(&fixture, 7u, 1u, packet, &packet_size));
    memcpy(mismatched, packet, packet_size);
    test_store_u64(mismatched + 4u, break_aspect_schema_hash(fixture.remote) ^ 1u);
    ASSERT_TRUE(test_push_fixture_packet(&fixture, 11u, 1u, mismatched, packet_size));
    ASSERT_EQ(break_aspect_session_drain(fixture.session, 1u), 1u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(value, 99u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, fixture.object), 1u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.applied_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 1u);
    ASSERT_EQ(stats.drained_packets, 1u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.bridge.completion_bytes, 0u);

    ASSERT_TRUE(test_push_fixture_packet(&fixture, 11u, 2u, packet, packet_size));
    ASSERT_EQ(break_aspect_session_drain(fixture.session, 1u), 1u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(value, 7u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.rejected_packets, 1u);
    ASSERT_EQ(stats.drained_packets, 2u);
    ASSERT_EQ(stats.drained_packets, stats.applied_packets + stats.rejected_packets);
    ASSERT_EQ(stats.bridge.completed_packets, 2u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.bridge.completion_bytes, 0u);
    test_fixture_dispose(&fixture);
}

TEST(aspect_session_drain_zero_leaves_completion_and_store_untouched)
{
    AspectSessionFixture fixture;
    BreakAspectSessionStats stats;
    u8 packet[TEST_PACKET_CAPACITY];
    usize packet_size = 0u;
    u32 value = 0u;

    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 11u));
    ASSERT_TRUE(test_encode_baseline(&fixture, 77u, 1u, packet, &packet_size));
    ASSERT_TRUE(test_push_fixture_packet(&fixture, 11u, 1u, packet, packet_size));
    ASSERT_EQ(break_aspect_session_drain(fixture.session, 0u), 0u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.drained_packets, 0u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.bridge.completion_bytes, packet_size);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, fixture.object), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &value),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_session_drain(fixture.session, 1u), 1u);
    ASSERT_EQ(value, 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(value, 77u);
    test_fixture_dispose(&fixture);
}

TEST(aspect_session_drain_preserves_fifo_and_partial_limits)
{
    AspectSessionFixture fixture;
    BreakAspectSessionStats stats;
    u8 baseline[TEST_PACKET_CAPACITY];
    u8 dirty[TEST_PACKET_CAPACITY];
    usize baseline_size = 0u;
    usize dirty_size = 0u;
    u32 value = 0u;

    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 11u));
    ASSERT_TRUE(test_encode_baseline(&fixture, 10u, 1u, baseline, &baseline_size));
    ASSERT_TRUE(test_encode_dirty(&fixture, 11u, 2u, dirty, &dirty_size));
    ASSERT_TRUE(test_push_fixture_packet(&fixture, 11u, 1u, baseline, baseline_size));
    ASSERT_TRUE(test_push_fixture_packet(&fixture, 11u, 2u, dirty, dirty_size));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.completion_count, 2u);
    ASSERT_EQ(break_aspect_session_drain(fixture.session, 1u), 1u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(value, 10u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.drained_packets, 1u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.bridge.completion_bytes, dirty_size);
    ASSERT_EQ(break_aspect_session_drain(fixture.session, 8u), 1u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(value, 11u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 2u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.bridge.completion_bytes, 0u);
    ASSERT_EQ(break_aspect_session_drain(fixture.session, 8u), 0u);
    test_fixture_dispose(&fixture);
}

TEST(aspect_session_close_drops_only_matching_completions)
{
    AspectSessionFixture fixture;
    BreakAspectSessionStats stats;
    u8 packet[TEST_PACKET_CAPACITY];
    usize packet_size = 0u;
    u32 value = 0u;

    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 11u));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 22u));
    ASSERT_TRUE(test_encode_baseline(&fixture, 5u, 1u, packet, &packet_size));
    ASSERT_TRUE(test_push_fixture_packet(&fixture, 11u, 40u, packet, packet_size));
    ASSERT_TRUE(test_push_fixture_packet(&fixture, 22u, 40u, packet, packet_size));
    ASSERT_TRUE(break_aspect_session_close(fixture.session, 11u));
    ASSERT_FALSE(break_aspect_session_close(fixture.session, 11u));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.connections, 1u);
    ASSERT_EQ(stats.bridge.completed_packets, 2u);
    ASSERT_EQ(stats.bridge.dropped_completions, 1u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.bridge.completion_bytes, packet_size);
    ASSERT_EQ(break_aspect_session_drain(fixture.session, 8u), 1u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(value, 5u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.drained_packets, 1u);
    ASSERT_EQ(stats.bridge.dropped_completions, 1u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    test_fixture_dispose(&fixture);
}

TEST(aspect_session_key_reuse_resets_bridge_high_water)
{
    AspectSessionFixture fixture;
    BreakAspectSessionStats stats;
    u8 baseline[TEST_PACKET_CAPACITY];
    u8 dirty[TEST_PACKET_CAPACITY];
    usize baseline_size = 0u;
    usize dirty_size = 0u;
    u32 value = 0u;

    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 7u));
    ASSERT_TRUE(test_encode_baseline(&fixture, 1u, 1u, baseline, &baseline_size));
    ASSERT_TRUE(test_push_fixture_packet(&fixture, 7u, 40u, baseline, baseline_size));
    ASSERT_EQ(break_aspect_session_drain(fixture.session, 1u), 1u);
    ASSERT_TRUE(break_aspect_session_close(fixture.session, 7u));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 7u));
    ASSERT_TRUE(test_encode_dirty(&fixture, 2u, 2u, dirty, &dirty_size));
    ASSERT_TRUE(test_push_fixture_packet(&fixture, 7u, 1u, dirty, dirty_size));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 2u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(break_aspect_session_drain(fixture.session, 1u), 1u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(value, 2u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.drained_packets, 2u);
    ASSERT_EQ(stats.bridge.connections, 1u);
    test_fixture_dispose(&fixture);
}

TEST(aspect_session_tick_forwards_bridge_expiry)
{
    AspectSessionFixture fixture;
    BreakAspectSessionStats stats;
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    u8 packet[TEST_PACKET_CAPACITY];
    usize packet_size = 0u;

    ASSERT_TRUE(test_fixture_init_with(&fixture, NULL, true));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 11u));
    ASSERT_TRUE(test_encode_baseline(&fixture, 3u, 1u, packet, &packet_size));
    fixture.now = 100u;
    ASSERT_EQ(break_replication_fragment_payload(
                  1u, break_aspect_schema_hash(fixture.remote), packet, packet_size,
                  8u, &fragments, &fragment_count),
              BREAK_REPLICATION_FRAGMENT_OK);
    ASSERT_TRUE(fragment_count > 1u);
    ASSERT_TRUE(test_push_fragment(fixture.session, 11u, &fragments[0]));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.pending_bytes, 8u);
    ASSERT_EQ(break_aspect_session_tick(fixture.session, 104u), 0u);
    ASSERT_EQ(break_aspect_session_tick(fixture.session, 110u), 1u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.expired_streams, 1u);
    ASSERT_EQ(stats.bridge.pending_bytes, 0u);
    ASSERT_EQ(stats.drained_packets, 0u);
    break_replication_fragments_free(fragments, fragment_count);
    test_fixture_dispose(&fixture);
}

TEST(aspect_session_send_maps_invalid_and_closed_without_reactor)
{
    AspectSessionFixture fixture;
    BreakReplicationFragment fragment;
    u8 data = 0x5au;

    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 11u));
    memset(&fragment, 0, sizeof(fragment));
    fragment.delta_id = 1u;
    fragment.base_id = break_aspect_schema_hash(fixture.remote);
    fragment.fragment_count = 1u;
    fragment.checksum = 1u;
    fragment.data = &data;
    fragment.size = 1u;
    ASSERT_EQ(break_aspect_session_send(fixture.session, 11u, &fragment),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_session_send(fixture.session, 99u, &fragment),
              BREAK_RUNTIME_CLOSED);
    test_fixture_dispose(&fixture);
}

TEST(aspect_session_send_forwards_brfg_v1_and_maps_overload)
{
    AspectReactorFixture reactor;
    AspectSessionFixture fixture;
    BreakReplicationFragment fragment;
    BreakReplicationFragment decoded;
    BreakNetOwnedMessage outbound;
    BreakConnectionKey outbound_connection = 0u;
    u8 data[] = {0xaau, 0xbbu, 0xccu, 0xddu};
    usize i;

    ASSERT_TRUE(test_reactor_start(&reactor));
    ASSERT_TRUE(test_fixture_init_with(&fixture, reactor.reactor, false));
    ASSERT_TRUE(break_aspect_session_open(fixture.session, 0x123u));
    memset(&fragment, 0, sizeof(fragment));
    fragment.delta_id = 1u;
    fragment.base_id = break_aspect_schema_hash(fixture.remote);
    fragment.fragment_count = 1u;
    fragment.checksum = 0x11223344u;
    fragment.data = data;
    fragment.size = sizeof(data);
    ASSERT_EQ(break_aspect_session_send(fixture.session, 0x123u, &fragment),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  reactor.reactor, &outbound_connection, &outbound),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(outbound_connection, 0x123u);
    ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT);
    ASSERT_EQ(outbound.protocol_version, BREAK_REPLICATION_WIRE_VERSION);
    ASSERT_EQ(break_replication_wire_decode(outbound.data, outbound.size, &decoded),
              BREAK_REPLICATION_FRAGMENT_OK);
    ASSERT_EQ(decoded.delta_id, fragment.delta_id);
    ASSERT_EQ(decoded.base_id, fragment.base_id);
    ASSERT_EQ(decoded.fragment_count, 1u);
    ASSERT_EQ(decoded.checksum, fragment.checksum);
    ASSERT_EQ(decoded.size, sizeof(data));
    ASSERT_TRUE(memcmp(decoded.data, data, sizeof(data)) == 0);
    break_net_message_release(&outbound);

    fragment.base_id++;
    ASSERT_EQ(break_aspect_session_send(fixture.session, 0x123u, &fragment),
              BREAK_RUNTIME_INVALID);
    fragment.base_id--;
    for (i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_net_reactor_send(reactor.reactor, 0x123u,
                                         BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(break_aspect_session_send(fixture.session, 0x123u, &fragment),
              BREAK_RUNTIME_OVERLOAD);
    test_fixture_dispose(&fixture);
    test_reactor_dispose(&reactor);
}

typedef struct AspectSocketFixture {
    AspectReactorFixture transport;
    BreakSessionManager *manager;
    BreakAspectStore *authoritative;
    BreakAspectStore *remote;
    BreakAspectSession *session;
    BreakSpatialIndex *index;
    BreakAspectReplication *replication;
    BreakOnlineHandle object;
    BreakAoIResult aoi;
    BreakAoIScope scope;
    BreakConnectionKey connection;
    BreakConnectionKey connection_b;
    uint64_t now;
    uint64_t delta_override;
    uint32_t sequence;
    uint32_t sequence_b;
    size_t auth_calls;
    size_t auth_calls_b;
    size_t send_calls;
    size_t send_calls_a;
    size_t send_calls_b;
    size_t sent_fragments;
    size_t sent_bra1_fragments;
    size_t sent_bra2_fragments;
    size_t sent_baseline_fragments;
    size_t sent_destroy_fragments;
    size_t sent_destroy_a;
    size_t sent_destroy_b;
    size_t sent_payload_bytes;
    u8 old_baseline[TEST_PACKET_CAPACITY];
    usize old_baseline_size;
    u8 old_destroy[TEST_PACKET_CAPACITY];
    usize old_destroy_size;
    int client_fd;
    int client_fd_b;
    bool persistent_identity;
    bool authenticate_b;
    bool duplicate_next_send;
    bool mutate_schema;
    bool mutate_identity;
} AspectSocketFixture;

size_t break_test_aspect_consumer_count = 0u;

static BreakAspectStore *test_aspect_socket_store(bool persistent_identity)
{
    BreakAspectStoreConfig config = {4u, 16u, TEST_PACKET_CAPACITY, persistent_identity};
    BreakAspectSchema health = {2u, 1u, BREAK_ASPECT_U32, 4u};
    BreakAspectSchema signed_value = {3u, 1u, BREAK_ASPECT_I32, 4u};
    BreakAspectStore *store = NULL;
    if (break_aspect_store_create(&config, &store) != BREAK_RUNTIME_OK) return NULL;
    if (break_aspect_schema_register(store, &health) != BREAK_RUNTIME_OK ||
        break_aspect_schema_register(store, &signed_value) != BREAK_RUNTIME_OK) {
        break_aspect_store_destroy(store);
        return NULL;
    }
    return store;
}

static bool test_aspect_socket_auth_handler(BreakConnectionKey connection,
                                            const BreakNetOwnedMessage *message,
                                            void *user_data)
{
    AspectSocketFixture *fixture = (AspectSocketFixture *)user_data;
    if (!message || message->message_id != BREAK_NET_MESSAGE_ID_AUTH) return false;
    if (fixture->authenticate_b) {
        fixture->connection_b = connection;
        fixture->auth_calls_b++;
    } else {
        fixture->connection = connection;
        fixture->auth_calls++;
    }
    return true;
}

static bool test_aspect_socket_write_all(int fd, const void *data, size_t size)
{
    const u8 *bytes = (const u8 *)data;
    size_t offset = 0u;
    while (offset < size) {
        ssize_t written = write(fd, bytes + offset, size - offset);
        if (written <= 0) return false;
        offset += (size_t)written;
    }
    return true;
}

static void test_aspect_socket_store_u16(u8 *out, uint16_t value)
{
    out[0] = (u8)value;
    out[1] = (u8)(value >> 8u);
}

static void test_aspect_socket_store_u32(u8 *out, uint32_t value)
{
    out[0] = (u8)value;
    out[1] = (u8)(value >> 8u);
    out[2] = (u8)(value >> 16u);
    out[3] = (u8)(value >> 24u);
}

static bool test_aspect_socket_write_frame_to(int client_fd, uint16_t message_id,
                                               uint32_t sequence, const void *payload,
                                               size_t payload_size)
{
    u8 wire[BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_REPLICATION_WIRE_HEADER_SIZE +
            TEST_PACKET_CAPACITY];
    const size_t capacity = BREAK_REPLICATION_WIRE_HEADER_SIZE + TEST_PACKET_CAPACITY;
    if (payload_size > capacity || (payload_size != 0u && !payload)) return false;
    test_aspect_socket_store_u32(wire, BREAK_NET_ENVELOPE_MAGIC);
    test_aspect_socket_store_u16(wire + 4u, BREAK_NET_PROTOCOL_VERSION);
    test_aspect_socket_store_u16(wire + 6u, message_id);
    test_aspect_socket_store_u16(wire + 8u, 0u);
    test_aspect_socket_store_u32(wire + 10u, sequence);
    test_aspect_socket_store_u32(wire + 14u, (uint32_t)payload_size);
    if (payload_size != 0u) {
        memcpy(wire + BREAK_NET_ENVELOPE_HEADER_SIZE, payload, payload_size);
    }
    return test_aspect_socket_write_all(client_fd, wire,
                                        BREAK_NET_ENVELOPE_HEADER_SIZE + payload_size);
}

static uint32_t test_aspect_socket_checksum(const u8 *data, size_t size)
{
    uint32_t hash = 2166136261u;
    size_t i;
    for (i = 0u; i < size; ++i) {
        hash ^= data[i];
        hash *= 16777619u;
    }
    return hash;
}

static u8 test_aspect_socket_record_kind(const BreakReplicationFragment *fragment)
{
    const u8 *data = fragment->data;
    usize offset;
    u8 byte;
    if (fragment->fragment_count != 1u || fragment->size < 22u) return 0u;
    if (memcmp(data, "BRA1", 4u) == 0) {
        offset = 20u;
    } else if (fragment->size >= 30u && memcmp(data, "BRA2", 4u) == 0) {
        offset = 28u;
    } else {
        return 0u;
    }
    do {
        if (offset >= fragment->size) return 0u;
        byte = data[offset++];
    } while ((byte & 0x80u) != 0u);
    return offset < fragment->size ? data[offset] : 0u;
}

static BreakRuntimeError test_aspect_socket_send(void *user, u64 connection,
                                                  const BreakReplicationFragment *fragment)
{
    AspectSocketFixture *fixture = (AspectSocketFixture *)user;
    BreakReplicationFragment outbound = *fragment;
    u8 mutated[TEST_PACKET_CAPACITY];
    u8 wire[BREAK_REPLICATION_WIRE_HEADER_SIZE + TEST_PACKET_CAPACITY];
    usize wire_size = 0u;
    bool duplicate_bra2;
    int client_fd;
    uint32_t *sequence;
    fixture->send_calls++;
    if (fragment->size > TEST_PACKET_CAPACITY) return BREAK_RUNTIME_INVALID;
    if (connection != 0u && connection == fixture->connection) {
        client_fd = fixture->client_fd;
        sequence = &fixture->sequence;
        fixture->send_calls_a++;
    } else if (connection != 0u && connection == fixture->connection_b) {
        client_fd = fixture->client_fd_b;
        sequence = &fixture->sequence_b;
        fixture->send_calls_b++;
    } else {
        return BREAK_RUNTIME_INVALID;
    }
    if (fragment->size >= 4u && memcmp(fragment->data, "BRA1", 4u) == 0) {
        fixture->sent_bra1_fragments++;
    }
    if (fragment->size >= 4u && memcmp(fragment->data, "BRA2", 4u) == 0) {
        fixture->sent_bra2_fragments++;
    }
    if (test_aspect_socket_record_kind(fragment) == BREAK_ASPECT_BASELINE) {
        fixture->sent_baseline_fragments++;
        if (fixture->persistent_identity && fixture->old_baseline_size == 0u) {
            memcpy(fixture->old_baseline, fragment->data, fragment->size);
            fixture->old_baseline_size = fragment->size;
        }
    }
    if (test_aspect_socket_record_kind(fragment) == BREAK_ASPECT_DESTROY) {
        fixture->sent_destroy_fragments++;
        if (fixture->persistent_identity && fixture->old_destroy_size == 0u) {
            memcpy(fixture->old_destroy, fragment->data, fragment->size);
            fixture->old_destroy_size = fragment->size;
        }
        if (connection == fixture->connection) {
            fixture->sent_destroy_a++;
        } else {
            fixture->sent_destroy_b++;
        }
    }
    duplicate_bra2 = fixture->duplicate_next_send && fragment->size >= 4u &&
                     memcmp(fragment->data, "BRA2", 4u) == 0;
    if (fixture->delta_override != 0u) outbound.delta_id = fixture->delta_override;
    if (fixture->mutate_schema) {
        if (fragment->fragment_count != 1u || fragment->size < 12u ||
            memcmp(fragment->data, "BRA1", 4u) != 0) {
            return BREAK_RUNTIME_INVALID;
        }
        memcpy(mutated, fragment->data, fragment->size);
        test_store_u64(mutated + 4u,
                       break_aspect_schema_hash(fixture->authoritative) ^ 1u);
        outbound.data = mutated;
        outbound.checksum = test_aspect_socket_checksum(mutated, fragment->size);
    }
    if (fixture->mutate_identity) {
        if (fragment->fragment_count != 1u || fragment->size < 29u ||
            memcmp(fragment->data, "BRA2", 4u) != 0) {
            return BREAK_RUNTIME_INVALID;
        }
        memcpy(mutated, fragment->data, fragment->size);
        mutated[20] ^= 0x80u;
        outbound.data = mutated;
        outbound.checksum = test_aspect_socket_checksum(mutated, fragment->size);
    }
    if (break_replication_wire_encode(&outbound, wire, sizeof(wire), &wire_size) !=
        BREAK_REPLICATION_FRAGMENT_OK) {
        return BREAK_RUNTIME_INVALID;
    }
    (*sequence)++;
    if (!test_aspect_socket_write_frame_to(client_fd,
                                           BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT,
                                           *sequence, wire, wire_size)) {
        return BREAK_RUNTIME_FAILED;
    }
    if (duplicate_bra2) {
        fixture->duplicate_next_send = false;
        (*sequence)++;
        if (!test_aspect_socket_write_frame_to(
                client_fd, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT,
                *sequence, wire, wire_size)) {
            return BREAK_RUNTIME_FAILED;
        }
    }
    fixture->sent_fragments++;
    fixture->sent_payload_bytes += fragment->size;
    return BREAK_RUNTIME_OK;
}

static bool test_aspect_socket_pump(AspectSocketFixture *fixture)
{
    bool stepped = break_net_reactor_step(fixture->transport.reactor, 1);
    (void)break_session_manager_poll_adapter(fixture->manager, 64u);
    return stepped;
}

static bool test_aspect_socket_wait_closed(AspectSocketFixture *fixture,
                                           BreakConnectionKey connection)
{
    size_t i;
    for (i = 0u; i < 5000u; ++i) {
        if (break_session_manager_state(fixture->manager, connection) ==
            BREAK_SESSION_CLOSED) {
            return true;
        }
        if (!test_aspect_socket_pump(fixture)) return false;
        usleep(1000u);
    }
    return false;
}

static void test_aspect_socket_dispose(AspectSocketFixture *fixture)
{
    if (fixture->client_fd >= 0) {
        close(fixture->client_fd);
        fixture->client_fd = -1;
    }
    if (fixture->client_fd_b >= 0) {
        close(fixture->client_fd_b);
        fixture->client_fd_b = -1;
    }
    if (fixture->manager && fixture->transport.reactor) {
        if (fixture->connection != 0u) {
            (void)test_aspect_socket_wait_closed(fixture, fixture->connection);
        }
        if (fixture->connection_b != 0u) {
            (void)test_aspect_socket_wait_closed(fixture, fixture->connection_b);
        }
        (void)break_session_manager_poll(fixture->manager, 64u);
    }
    break_aoi_result_clear(&fixture->aoi);
    break_aoi_scope_clear(&fixture->scope);
    break_aspect_replication_destroy(fixture->replication);
    break_spatial_index_destroy(fixture->index);
    break_aspect_session_destroy(fixture->session);
    break_aspect_store_destroy(fixture->remote);
    break_aspect_store_destroy(fixture->authoritative);
    break_session_manager_destroy(fixture->manager);
    test_reactor_dispose(&fixture->transport);
    memset(fixture, 0, sizeof(*fixture));
    fixture->client_fd = -1;
    fixture->client_fd_b = -1;
}

static bool test_aspect_socket_start_mode_with_connections(AspectSocketFixture *fixture,
                                                            bool persistent_identity,
                                                            u32 max_connections)
{
    BreakSessionConfig session_config = {0};
    BreakAspectSessionConfig aspect_config;
    BreakAspectReplicationConfig replication_config;
    BreakReplicationObject desc;
    memset(fixture, 0, sizeof(*fixture));
    fixture->client_fd = -1;
    fixture->client_fd_b = -1;
    fixture->persistent_identity = persistent_identity;
    if (!test_reactor_start(&fixture->transport)) return false;
    fixture->authoritative = test_aspect_socket_store(persistent_identity);
    fixture->remote = test_aspect_socket_store(persistent_identity);
    fixture->index = break_spatial_index_create(10.0f);
    if (fixture->remote) {
        aspect_config = test_aspect_session_config(fixture->remote, &fixture->now);
        aspect_config.bridge.max_connections = max_connections;
        aspect_config.bridge.max_total_pending_bytes = max_connections * 1024u;
        fixture->session = break_aspect_session_create(&aspect_config);
    }
    memset(&replication_config, 0, sizeof(replication_config));
    replication_config.max_connections = max_connections;
    replication_config.max_objects = 4u;
    replication_config.max_packet_bytes = TEST_PACKET_CAPACITY;
    replication_config.max_fragments = 4u;
    replication_config.send = test_aspect_socket_send;
    replication_config.send_user = fixture;
    if (fixture->authoritative && fixture->index &&
        break_aspect_replication_create(&replication_config, fixture->authoritative,
                                        fixture->index, &fixture->replication) ==
            BREAK_RUNTIME_OK) {
        memset(&desc, 0, sizeof(desc));
        desc.flags = BREAK_AOI_OBJECT_ALWAYS_RELEVANT;
        if (break_aspect_object_register(fixture->replication, &desc, &fixture->object) !=
                BREAK_RUNTIME_OK ||
            (persistent_identity &&
             break_aspect_object_bind_identity(fixture->authoritative, fixture->object,
                                               TEST_ASPECT_IDENTITY) != BREAK_RUNTIME_OK)) {
            fixture->object.index = UINT32_MAX;
        }
    }
    fixture->manager = break_session_manager_create(&session_config);
    if (!fixture->authoritative || !fixture->remote || !fixture->index || !fixture->session ||
        !fixture->replication || fixture->object.index == UINT32_MAX ||
        break_aspect_object_adopt(fixture->remote, fixture->object) != BREAK_RUNTIME_OK ||
        !fixture->manager ||
        !break_session_manager_attach_reactor(fixture->manager, fixture->transport.reactor) ||
        !break_session_manager_set_message_handler(
            fixture->manager, BREAK_NET_MESSAGE_ID_AUTH,
            test_aspect_socket_auth_handler, fixture) ||
        !break_session_manager_set_message_handler(
            fixture->manager, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT,
            break_replication_session_handle_message,
            break_aspect_session_bridge(fixture->session))) {
        test_aspect_socket_dispose(fixture);
        return false;
    }
    return true;
}

static bool test_aspect_socket_start_mode(AspectSocketFixture *fixture,
                                          bool persistent_identity)
{
    return test_aspect_socket_start_mode_with_connections(fixture, persistent_identity, 1u);
}

static bool test_aspect_socket_start(AspectSocketFixture *fixture)
{
    return test_aspect_socket_start_mode(fixture, false);
}

static bool test_aspect_socket_connect_mode(AspectSocketFixture *fixture, bool secondary)
{
    const SnowEndpoint *bound = SnowAcceptorEndpoint(fixture->transport.acceptor);
    struct sockaddr_in address = {0};
    int *client_fd = secondary ? &fixture->client_fd_b : &fixture->client_fd;
    *client_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (*client_fd < 0) return false;
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons((uint16_t)SnowEndpointPort(bound));
    if (connect(*client_fd, (const struct sockaddr *)&address, sizeof(address)) != 0) {
        close(*client_fd);
        *client_fd = -1;
        return false;
    }
    return true;
}

static bool test_aspect_socket_authenticate_mode(AspectSocketFixture *fixture,
                                                 bool secondary)
{
    static const u8 auth_payload[] = {'a', 'u', 't', 'h'};
    size_t previous_calls = secondary ? fixture->auth_calls_b : fixture->auth_calls;
    size_t i;
    int client_fd;
    BreakConnectionKey connection;
    size_t auth_calls;
    fixture->authenticate_b = secondary;
    if (!test_aspect_socket_connect_mode(fixture, secondary)) return false;
    client_fd = secondary ? fixture->client_fd_b : fixture->client_fd;
    if (secondary) {
        fixture->sequence_b = 1u;
    } else {
        fixture->sequence = 1u;
    }
    if (!test_aspect_socket_write_frame_to(client_fd, BREAK_NET_MESSAGE_ID_AUTH, 1u,
                                           auth_payload, sizeof(auth_payload))) {
        return false;
    }
    for (i = 0u; i < 5000u; ++i) {
        connection = secondary ? fixture->connection_b : fixture->connection;
        auth_calls = secondary ? fixture->auth_calls_b : fixture->auth_calls;
        if (auth_calls == previous_calls + 1u && connection != 0u &&
            break_session_manager_state(fixture->manager, connection) ==
                BREAK_SESSION_AUTHENTICATED) {
            fixture->authenticate_b = false;
            return break_aspect_session_open(fixture->session, connection);
        }
        if (!test_aspect_socket_pump(fixture)) return false;
        usleep(1000u);
    }
    return false;
}

static bool test_aspect_socket_authenticate(AspectSocketFixture *fixture)
{
    return test_aspect_socket_authenticate_mode(fixture, false);
}

static bool test_aspect_socket_wait_completed_on(AspectSocketFixture *fixture,
                                                 BreakConnectionKey connection,
                                                 uint64_t expected,
                                                 uint64_t expected_duplicates)
{
    size_t i;
    for (i = 0u; i < 5000u; ++i) {
        BreakAspectSessionStats stats;
        break_aspect_session_stats(fixture->session, &stats);
        if (stats.bridge.completed_packets >= expected &&
            stats.bridge.duplicate_fragments >= expected_duplicates) return true;
        if (stats.bridge.completed_packets > expected) return false;
        if (stats.bridge.rejected_fragments != 0u ||
            break_session_manager_state(fixture->manager, connection) ==
                BREAK_SESSION_CLOSED) {
            return false;
        }
        if (!test_aspect_socket_pump(fixture)) return false;
        usleep(1000u);
    }
    return false;
}

static bool test_aspect_socket_wait_completed(AspectSocketFixture *fixture,
                                               uint64_t expected,
                                               uint64_t expected_duplicates)
{
    return test_aspect_socket_wait_completed_on(fixture, fixture->connection, expected,
                                                expected_duplicates);
}

static bool test_aspect_socket_replay_payload(AspectSocketFixture *fixture,
                                               const u8 *payload, usize payload_size,
                                               uint64_t delta_id)
{
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    usize i;
    u8 wire[BREAK_REPLICATION_WIRE_HEADER_SIZE + TEST_PACKET_CAPACITY];
    bool written = true;
    if (break_replication_fragment_payload(
            delta_id, break_aspect_schema_hash(fixture->remote), payload, payload_size,
            TEST_PACKET_CAPACITY, &fragments, &fragment_count) !=
            BREAK_REPLICATION_FRAGMENT_OK ||
        fragment_count != 1u) {
        break_replication_fragments_free(fragments, fragment_count);
        return false;
    }
    for (i = 0u; i < fragment_count; ++i) {
        usize wire_size = 0u;
        if (break_replication_wire_encode(&fragments[i], wire, sizeof(wire), &wire_size) !=
            BREAK_REPLICATION_FRAGMENT_OK) {
            written = false;
            break;
        }
        fixture->sequence++;
        if (!test_aspect_socket_write_frame_to(
                fixture->client_fd, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT,
                fixture->sequence, wire, wire_size)) {
            written = false;
            break;
        }
    }
    break_replication_fragments_free(fragments, fragment_count);
    return written;
}

static size_t test_aspect_socket_drain(AspectSocketFixture *fixture, size_t max_packets)
{
    size_t drained = break_aspect_session_drain(fixture->session, max_packets);
    break_test_aspect_consumer_count += drained;
    return drained;
}

static void test_aspect_socket_loopback_run_mode(AspectSocketFixture *fixture,
                                                 bool persistent_identity)
{
    BreakAspectSessionStats stats;
    BreakSessionApplyStats session_stats;
    BreakWitness witness;
    BreakAoIEntityId id;
    BreakOnlineHandle found;
    u64 baseline_epoch = 0u;
    u32 health = 777u;
    i32 signed_value = 777;
    bool wait_succeeded;

    break_test_aspect_consumer_count = 0u;
    ASSERT_TRUE(persistent_identity ? test_aspect_socket_start_mode(fixture, true) :
                                     test_aspect_socket_start(fixture));
    ASSERT_TRUE(test_aspect_socket_authenticate(fixture));
    ASSERT_EQ(fixture->auth_calls, 1u);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, fixture->object), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, fixture->object), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, fixture->object, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_get_i32(fixture->remote, fixture->object, 3u, &signed_value),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(health, 777u);
    ASSERT_EQ(signed_value, 777);

    ASSERT_EQ(break_aspect_replication_set_u32(fixture->replication, fixture->object,
                                                2u, 42u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_i32(fixture->replication, fixture->object,
                                                3u, -17), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture->replication, fixture->connection,
                                            1024u, TEST_PACKET_CAPACITY),
              BREAK_RUNTIME_OK);
    memset(&witness, 0, sizeof(witness));
    witness.connection_id = fixture->connection;
    witness.radius = 10.0f;
    ASSERT_TRUE(break_aoi_compute(fixture->index, &witness, 1u, NULL, &fixture->aoi));
    ASSERT_EQ(fixture->aoi.enter_count, 1u);
    fixture->delta_override = 40u;
    fixture->duplicate_next_send = persistent_identity;
    ASSERT_EQ(break_aspect_replication_sync(fixture->replication, fixture->connection,
                                             &fixture->aoi, 1024u), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture->send_calls, 1u);
    ASSERT_EQ(fixture->sent_fragments, 1u);
    ASSERT_EQ(fixture->sent_bra1_fragments, persistent_identity ? 0u : 1u);
    ASSERT_EQ(fixture->sent_bra2_fragments, persistent_identity ? 1u : 0u);
    ASSERT_TRUE(fixture->sent_payload_bytes > 22u);
    wait_succeeded = test_aspect_socket_wait_completed(fixture, 1u,
                                                       persistent_identity ? 1u : 0u);
    break_aspect_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 1u);
    ASSERT_EQ(stats.bridge.duplicate_fragments, persistent_identity ? 1u : 0u);
    ASSERT_TRUE(wait_succeeded);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.bridge.duplicate_fragments, persistent_identity ? 1u : 0u);
    ASSERT_EQ(stats.applied_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 0u);
    ASSERT_EQ(break_test_aspect_consumer_count, 0u);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, fixture->object), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, fixture->object), 0u);
    if (persistent_identity) {
        ASSERT_EQ(break_aspect_object_identity(fixture->remote, fixture->object), 0u);
        ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, fixture->object), 0u);
    }
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, fixture->object, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_get_i32(fixture->remote, fixture->object, 3u, &signed_value),
              BREAK_RUNTIME_FAILED);
    break_session_manager_apply_stats(fixture->manager, &session_stats);
    ASSERT_EQ(session_stats.applied, persistent_identity ? 4u : 3u);
    ASSERT_EQ(session_stats.invalid, 0u);
    ASSERT_EQ(session_stats.handler_failed, 0u);

    ASSERT_EQ(test_aspect_socket_drain(fixture, 1u), 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, 1u);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, fixture->object, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_i32(fixture->remote, fixture->object, 3u, &signed_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 42u);
    ASSERT_EQ(signed_value, -17);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, fixture->object),
              (UINT64_C(1) << 1u) | (UINT64_C(1) << 2u));
    if (persistent_identity) {
        ASSERT_EQ(break_aspect_object_identity(fixture->remote, fixture->object),
                  TEST_ASPECT_IDENTITY);
        ASSERT_EQ(break_aspect_object_find_identity(fixture->remote, TEST_ASPECT_IDENTITY,
                                                    &found), BREAK_RUNTIME_OK);
        ASSERT_TRUE(found.index == fixture->object.index &&
                    found.generation == fixture->object.generation);
        baseline_epoch = break_aspect_object_record_epoch(fixture->remote, fixture->object);
        ASSERT_EQ(baseline_epoch, 1u);
        break_aspect_session_stats(fixture->session, &stats);
        ASSERT_EQ(stats.bridge.completed_packets, 1u);
        ASSERT_EQ(stats.bridge.duplicate_fragments, 1u);
        ASSERT_EQ(stats.bridge.completion_count, 0u);
        ASSERT_EQ(stats.applied_packets, 1u);
        ASSERT_EQ(stats.rejected_packets, 0u);
        ASSERT_EQ(stats.drained_packets, 1u);
    }
    id = break_aspect_aoi_id(fixture->object);
    ASSERT_TRUE(break_aoi_scope_assign(&fixture->scope, &id, 1u));
    break_aoi_result_clear(&fixture->aoi);
    ASSERT_TRUE(break_aoi_compute(fixture->index, &witness, 1u, &fixture->scope,
                                  &fixture->aoi));
    ASSERT_EQ(fixture->aoi.stay_count, 1u);

    ASSERT_EQ(break_aspect_replication_set_u32(fixture->replication, fixture->object,
                                                2u, 999u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_i32(fixture->replication, fixture->object,
                                                3u, -99), BREAK_RUNTIME_OK);
    fixture->delta_override = 41u;
    fixture->mutate_schema = !persistent_identity;
    fixture->mutate_identity = persistent_identity;
    ASSERT_EQ(break_aspect_replication_sync(fixture->replication, fixture->connection,
                                             &fixture->aoi, 1024u), BREAK_RUNTIME_OK);
    fixture->mutate_schema = false;
    fixture->mutate_identity = false;
    ASSERT_EQ(fixture->send_calls, 2u);
    ASSERT_EQ(fixture->sent_fragments, 2u);
    ASSERT_EQ(fixture->sent_bra1_fragments, persistent_identity ? 0u : 2u);
    ASSERT_EQ(fixture->sent_bra2_fragments, persistent_identity ? 2u : 0u);
    ASSERT_TRUE(test_aspect_socket_wait_completed(fixture, 2u,
                                                  persistent_identity ? 1u : 0u));
    ASSERT_EQ(test_aspect_socket_drain(fixture, 1u), 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, 2u);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, fixture->object, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_i32(fixture->remote, fixture->object, 3u, &signed_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 42u);
    ASSERT_EQ(signed_value, -17);
    if (persistent_identity) {
        ASSERT_EQ(break_aspect_object_identity(fixture->remote, fixture->object),
                  TEST_ASPECT_IDENTITY);
        ASSERT_EQ(break_aspect_object_find_identity(fixture->remote, TEST_ASPECT_IDENTITY,
                                                    &found), BREAK_RUNTIME_OK);
        ASSERT_TRUE(found.index == fixture->object.index &&
                    found.generation == fixture->object.generation);
        ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, fixture->object),
                  baseline_epoch);
    }
    break_aspect_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.rejected_packets, 1u);
    ASSERT_EQ(stats.drained_packets, 2u);
    ASSERT_EQ(stats.drained_packets, stats.applied_packets + stats.rejected_packets);
    ASSERT_EQ(stats.bridge.completed_packets, 2u);
    ASSERT_EQ(stats.bridge.duplicate_fragments, persistent_identity ? 1u : 0u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);

    ASSERT_TRUE(break_aspect_session_close(fixture->session, fixture->connection));
    ASSERT_TRUE(break_aspect_session_open(fixture->session, fixture->connection));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture->replication, fixture->object,
                                                2u, 84u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_i32(fixture->replication, fixture->object,
                                                3u, -34), BREAK_RUNTIME_OK);
    fixture->delta_override = 1u;
    ASSERT_EQ(break_aspect_replication_sync(fixture->replication, fixture->connection,
                                             &fixture->aoi, 1024u), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture->send_calls, 3u);
    ASSERT_EQ(fixture->sent_fragments, 3u);
    ASSERT_EQ(fixture->sent_bra1_fragments, persistent_identity ? 0u : 3u);
    ASSERT_EQ(fixture->sent_bra2_fragments, persistent_identity ? 3u : 0u);
    ASSERT_TRUE(test_aspect_socket_wait_completed(fixture, 3u,
                                                  persistent_identity ? 1u : 0u));
    break_aspect_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 3u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, 2u);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, fixture->object, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 42u);
    ASSERT_EQ(test_aspect_socket_drain(fixture, 1u), 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, 3u);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, fixture->object, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_i32(fixture->remote, fixture->object, 3u, &signed_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 84u);
    ASSERT_EQ(signed_value, -34);
    if (persistent_identity) {
        ASSERT_EQ(break_aspect_object_identity(fixture->remote, fixture->object),
                  TEST_ASPECT_IDENTITY);
        ASSERT_EQ(break_aspect_object_find_identity(fixture->remote, TEST_ASPECT_IDENTITY,
                                                    &found), BREAK_RUNTIME_OK);
        ASSERT_TRUE(found.index == fixture->object.index &&
                    found.generation == fixture->object.generation);
        ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, fixture->object), 3u);
    }
    break_aspect_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.rejected_packets, 1u);
    ASSERT_EQ(stats.drained_packets, 3u);
    ASSERT_EQ(stats.drained_packets, stats.applied_packets + stats.rejected_packets);
    ASSERT_EQ(stats.bridge.completed_packets, 3u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.bridge.duplicate_fragments, persistent_identity ? 1u : 0u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    break_session_manager_apply_stats(fixture->manager, &session_stats);
    ASSERT_EQ(session_stats.applied, persistent_identity ? 6u : 5u);
    ASSERT_EQ(session_stats.invalid, 0u);
    ASSERT_EQ(session_stats.handler_failed, 0u);
}

static void test_aspect_socket_loopback_run(AspectSocketFixture *fixture)
{
    test_aspect_socket_loopback_run_mode(fixture, false);
}

TEST(aspect_session_real_socket_send_drain_reject_and_key_reuse)
{
    AspectSocketFixture fixture;
    test_aspect_socket_loopback_run(&fixture);
    test_aspect_socket_dispose(&fixture);
}

TEST(aspect_session_real_socket_bra2_identity_duplicate_reject_and_key_reuse)
{
    AspectSocketFixture fixture;
    test_aspect_socket_loopback_run_mode(&fixture, true);
    test_aspect_socket_dispose(&fixture);
}

static void test_aspect_socket_assert_identity(AspectSocketFixture *fixture)
{
    BreakOnlineHandle found;
    ASSERT_EQ(break_aspect_object_identity(fixture->remote, fixture->object),
              TEST_ASPECT_IDENTITY);
    ASSERT_EQ(break_aspect_object_find_identity(fixture->remote, TEST_ASPECT_IDENTITY,
                                                &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == fixture->object.index &&
                found.generation == fixture->object.generation);
}

static void test_aspect_socket_assert_visible(AspectSocketFixture *fixture,
                                               bool persistent_identity)
{
    u32 health = 0u;
    i32 signed_value = 0;
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, fixture->object, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_get_i32(fixture->remote, fixture->object, 3u, &signed_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 42u);
    ASSERT_EQ(signed_value, -17);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, fixture->object),
              (UINT64_C(1) << 1u) | (UINT64_C(1) << 2u));
    if (persistent_identity) test_aspect_socket_assert_identity(fixture);
}

static void test_aspect_socket_sync_baseline(AspectSocketFixture *fixture,
                                              BreakConnectionKey connection,
                                              uint64_t expected_completed)
{
    BreakWitness witness;
    memset(&witness, 0, sizeof(witness));
    witness.connection_id = connection;
    witness.radius = 10.0f;
    break_aoi_result_clear(&fixture->aoi);
    ASSERT_TRUE(break_aoi_compute(fixture->index, &witness, 1u, NULL, &fixture->aoi));
    ASSERT_EQ(fixture->aoi.enter_count, 1u);
    ASSERT_EQ(break_aspect_replication_sync(fixture->replication, connection,
                                             &fixture->aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_aspect_socket_wait_completed_on(fixture, connection,
                                                      expected_completed, 0u));
    ASSERT_EQ(test_aspect_socket_drain(fixture, 1u), 1u);
}

static void test_aspect_socket_retire_run_mode(AspectSocketFixture *fixture,
                                                bool persistent_identity)
{
    BreakAspectSessionStats stats;
    u64 baseline_revision;
    u64 baseline_epoch;
    u32 health = 0u;
    break_test_aspect_consumer_count = 0u;
    ASSERT_TRUE(persistent_identity ? test_aspect_socket_start_mode(fixture, true) :
                                     test_aspect_socket_start(fixture));
    ASSERT_TRUE(test_aspect_socket_authenticate(fixture));
    ASSERT_EQ(fixture->auth_calls, 1u);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture->replication, fixture->object,
                                                2u, 42u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_i32(fixture->replication, fixture->object,
                                                3u, -17),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture->replication, fixture->connection,
                                            1024u, TEST_PACKET_CAPACITY),
              BREAK_RUNTIME_OK);
    test_aspect_socket_sync_baseline(fixture, fixture->connection, 1u);
    test_aspect_socket_assert_visible(fixture, persistent_identity);
    ASSERT_EQ(fixture->send_calls, 1u);
    ASSERT_EQ(fixture->send_calls_a, 1u);
    ASSERT_EQ(fixture->send_calls_b, 0u);
    ASSERT_EQ(fixture->sent_bra1_fragments, persistent_identity ? 0u : 1u);
    ASSERT_EQ(fixture->sent_bra2_fragments, persistent_identity ? 1u : 0u);
    ASSERT_EQ(fixture->sent_destroy_fragments, 0u);
    ASSERT_EQ(break_test_aspect_consumer_count, 1u);
    baseline_revision = break_aspect_object_revision(fixture->remote, fixture->object);
    baseline_epoch = break_aspect_object_record_epoch(fixture->remote, fixture->object);
    ASSERT_EQ(baseline_epoch, 1u);
    break_aspect_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.bridge.connections, 1u);
    ASSERT_EQ(stats.bridge.completed_packets, 1u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.drained_packets, 1u);

    break_aoi_result_clear(&fixture->aoi);
    ASSERT_EQ(break_aspect_object_retire(fixture->replication, fixture->object),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture->replication,
                                                        fixture->object));
    test_aspect_socket_assert_visible(fixture, persistent_identity);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, fixture->object),
              baseline_revision);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, fixture->object),
              baseline_epoch);

    ASSERT_EQ(break_aspect_replication_sync(fixture->replication, fixture->connection,
                                             &fixture->aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture->send_calls, 2u);
    ASSERT_EQ(fixture->send_calls_a, 2u);
    ASSERT_EQ(fixture->send_calls_b, 0u);
    ASSERT_EQ(fixture->sent_destroy_fragments, 1u);
    ASSERT_EQ(fixture->sent_destroy_a, 1u);
    ASSERT_EQ(fixture->sent_destroy_b, 0u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture->replication,
                                                         fixture->object));
    ASSERT_EQ(break_aspect_get_u32(fixture->authoritative, fixture->object, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_TRUE(test_aspect_socket_wait_completed(fixture, 2u, 0u));
    break_aspect_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.bridge.connections, 1u);
    ASSERT_EQ(stats.bridge.completed_packets, 2u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.drained_packets, 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, 1u);
    test_aspect_socket_assert_visible(fixture, persistent_identity);
    ASSERT_EQ(break_aspect_object_revision(fixture->remote, fixture->object),
              baseline_revision);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, fixture->object),
              baseline_epoch);

    ASSERT_EQ(test_aspect_socket_drain(fixture, 1u), 1u);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, fixture->object), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, fixture->object, 2u, &health),
              BREAK_RUNTIME_FAILED);
    if (persistent_identity) test_aspect_socket_assert_identity(fixture);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, fixture->object),
              baseline_epoch + 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, 2u);
    break_aspect_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 2u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 2u);

    ASSERT_EQ(break_aspect_replication_sync(fixture->replication, fixture->connection,
                                             &fixture->aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture->send_calls, 2u);
    ASSERT_EQ(fixture->sent_destroy_fragments, 1u);
    break_aspect_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 2u);
}

TEST(aspect_session_real_socket_retire_bra1_send_arrival_and_drain)
{
    AspectSocketFixture fixture;
    test_aspect_socket_retire_run_mode(&fixture, false);
    test_aspect_socket_dispose(&fixture);
}

TEST(aspect_session_real_socket_retire_bra2_preserves_identity)
{
    AspectSocketFixture fixture;
    test_aspect_socket_retire_run_mode(&fixture, true);
    test_aspect_socket_dispose(&fixture);
}

TEST(aspect_session_real_socket_retire_two_connections_close_finalizes)
{
    AspectSocketFixture fixture;
    BreakAspectSessionStats stats;
    size_t calls_after_a;
    u64 baseline_epoch;
    u32 health = 0u;
    break_test_aspect_consumer_count = 0u;
    ASSERT_TRUE(test_aspect_socket_start_mode_with_connections(&fixture, false, 2u));
    ASSERT_TRUE(test_aspect_socket_authenticate(&fixture));
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, fixture.object,
                                                2u, 42u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_i32(fixture.replication, fixture.object,
                                                3u, -17),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, fixture.connection,
                                            1024u, TEST_PACKET_CAPACITY),
              BREAK_RUNTIME_OK);
    test_aspect_socket_sync_baseline(&fixture, fixture.connection, 1u);
    test_aspect_socket_assert_visible(&fixture, false);
    ASSERT_EQ(fixture.send_calls_a, 1u);
    ASSERT_EQ(fixture.send_calls_b, 0u);

    ASSERT_TRUE(test_aspect_socket_authenticate_mode(&fixture, true));
    ASSERT_EQ(fixture.auth_calls, 1u);
    ASSERT_EQ(fixture.auth_calls_b, 1u);
    ASSERT_TRUE(fixture.connection_b != 0u &&
                fixture.connection_b != fixture.connection);
    ASSERT_EQ(break_aspect_connection_open(fixture.replication, fixture.connection_b,
                                            1024u, TEST_PACKET_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_connection_count(fixture.replication), 2u);
    test_aspect_socket_sync_baseline(&fixture, fixture.connection_b, 2u);
    test_aspect_socket_assert_visible(&fixture, false);
    ASSERT_EQ(fixture.send_calls, 2u);
    ASSERT_EQ(fixture.send_calls_a, 1u);
    ASSERT_EQ(fixture.send_calls_b, 1u);
    ASSERT_EQ(fixture.sent_destroy_fragments, 0u);
    ASSERT_EQ(break_test_aspect_consumer_count, 2u);
    baseline_epoch = break_aspect_object_record_epoch(fixture.remote, fixture.object);
    ASSERT_EQ(baseline_epoch, 2u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.connections, 2u);
    ASSERT_EQ(stats.bridge.completed_packets, 2u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.drained_packets, 2u);

    break_aoi_result_clear(&fixture.aoi);
    ASSERT_EQ(break_aspect_object_retire(fixture.replication, fixture.object),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication,
                                                        fixture.object));
    test_aspect_socket_assert_visible(&fixture, false);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, fixture.connection,
                                             &fixture.aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.send_calls, 3u);
    ASSERT_EQ(fixture.send_calls_a, 2u);
    ASSERT_EQ(fixture.send_calls_b, 1u);
    ASSERT_EQ(fixture.sent_destroy_fragments, 1u);
    ASSERT_EQ(fixture.sent_destroy_a, 1u);
    ASSERT_EQ(fixture.sent_destroy_b, 0u);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication,
                                                        fixture.object));
    ASSERT_EQ(break_aspect_get_u32(fixture.authoritative, fixture.object, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 42u);
    ASSERT_TRUE(test_aspect_socket_wait_completed(&fixture, 3u, 0u));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.connections, 2u);
    ASSERT_EQ(stats.bridge.completed_packets, 3u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.drained_packets, 2u);
    test_aspect_socket_assert_visible(&fixture, false);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, fixture.object),
              baseline_epoch);

    ASSERT_EQ(test_aspect_socket_drain(&fixture, 1u), 1u);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, fixture.object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, fixture.object),
              baseline_epoch + 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, 3u);
    calls_after_a = fixture.send_calls;
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, fixture.connection,
                                             &fixture.aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.send_calls, calls_after_a);
    ASSERT_EQ(fixture.send_calls_a, 2u);
    ASSERT_EQ(fixture.send_calls_b, 1u);
    ASSERT_EQ(fixture.sent_destroy_fragments, 1u);
    ASSERT_EQ(fixture.sent_destroy_a, 1u);
    ASSERT_EQ(fixture.sent_destroy_b, 0u);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication,
                                                        fixture.object));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 3u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.applied_packets, 3u);
    ASSERT_EQ(stats.drained_packets, 3u);

    ASSERT_TRUE(fixture.client_fd_b >= 0);
    close(fixture.client_fd_b);
    fixture.client_fd_b = -1;
    ASSERT_TRUE(test_aspect_socket_wait_closed(&fixture, fixture.connection_b));
    ASSERT_EQ(break_session_manager_state(fixture.manager, fixture.connection_b),
              BREAK_SESSION_CLOSED);
    ASSERT_EQ(break_session_manager_state(fixture.manager, fixture.connection),
              BREAK_SESSION_AUTHENTICATED);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication,
                                                        fixture.object));
    ASSERT_TRUE(break_aspect_session_close(fixture.session, fixture.connection_b));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.connections, 1u);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture.replication,
                                                        fixture.object));
    ASSERT_EQ(break_aspect_replication_disconnect(fixture.replication,
                                                   fixture.connection_b),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_connection_count(fixture.replication), 1u);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture.replication,
                                                         fixture.object));
    ASSERT_EQ(break_aspect_get_u32(fixture.authoritative, fixture.object, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(fixture.send_calls, calls_after_a);
    ASSERT_EQ(fixture.send_calls_a, 2u);
    ASSERT_EQ(fixture.send_calls_b, 1u);
    ASSERT_EQ(fixture.sent_destroy_fragments, 1u);
    ASSERT_EQ(fixture.sent_destroy_a, 1u);
    ASSERT_EQ(fixture.sent_destroy_b, 0u);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, fixture.object), 0u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.connections, 1u);
    ASSERT_EQ(stats.bridge.completed_packets, 3u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.applied_packets, 3u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 3u);

    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, fixture.connection,
                                             &fixture.aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.send_calls, calls_after_a);
    ASSERT_EQ(fixture.sent_destroy_fragments, 1u);
    test_aspect_socket_dispose(&fixture);
}

static void test_aspect_socket_prepare_retired_bra2(AspectSocketFixture *fixture)
{
    BreakAspectSessionStats stats;
    u32 health = 0u;
    i32 signed_value = 0;
    break_test_aspect_consumer_count = 0u;
    ASSERT_TRUE(test_aspect_socket_start_mode(fixture, true));
    ASSERT_TRUE(test_aspect_socket_authenticate(fixture));
    ASSERT_EQ(fixture->auth_calls, 1u);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture->replication, fixture->object,
                                                2u, 42u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_i32(fixture->replication, fixture->object,
                                                3u, -17),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_connection_open(fixture->replication, fixture->connection,
                                            1024u, TEST_PACKET_CAPACITY),
              BREAK_RUNTIME_OK);
    test_aspect_socket_sync_baseline(fixture, fixture->connection, 1u);
    test_aspect_socket_assert_visible(fixture, true);
    ASSERT_EQ(fixture->send_calls, 1u);
    ASSERT_EQ(fixture->send_calls_a, 1u);
    ASSERT_EQ(fixture->send_calls_b, 0u);
    ASSERT_EQ(fixture->sent_fragments, 1u);
    ASSERT_EQ(fixture->sent_bra1_fragments, 0u);
    ASSERT_EQ(fixture->sent_bra2_fragments, 1u);
    ASSERT_EQ(fixture->sent_baseline_fragments, 1u);
    ASSERT_EQ(fixture->sent_destroy_fragments, 0u);
    ASSERT_TRUE(fixture->old_baseline_size >= 4u &&
                memcmp(fixture->old_baseline, "BRA2", 4u) == 0);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, fixture->object), 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, 1u);
    break_aspect_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.bridge.connections, 1u);
    ASSERT_EQ(stats.bridge.completed_packets, 1u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 1u);

    break_aoi_result_clear(&fixture->aoi);
    ASSERT_EQ(break_aspect_object_retire(fixture->replication, fixture->object),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_aspect_object_retirement_pending(fixture->replication,
                                                        fixture->object));
    test_aspect_socket_assert_visible(fixture, true);
    ASSERT_EQ(break_aspect_replication_sync(fixture->replication, fixture->connection,
                                             &fixture->aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture->send_calls, 2u);
    ASSERT_EQ(fixture->send_calls_a, 2u);
    ASSERT_EQ(fixture->send_calls_b, 0u);
    ASSERT_EQ(fixture->sent_fragments, 2u);
    ASSERT_EQ(fixture->sent_bra1_fragments, 0u);
    ASSERT_EQ(fixture->sent_bra2_fragments, 2u);
    ASSERT_EQ(fixture->sent_baseline_fragments, 1u);
    ASSERT_EQ(fixture->sent_destroy_fragments, 1u);
    ASSERT_EQ(fixture->sent_destroy_a, 1u);
    ASSERT_EQ(fixture->sent_destroy_b, 0u);
    ASSERT_TRUE(fixture->old_destroy_size >= 4u &&
                memcmp(fixture->old_destroy, "BRA2", 4u) == 0);
    ASSERT_FALSE(break_aspect_object_retirement_pending(fixture->replication,
                                                         fixture->object));
    ASSERT_EQ(break_aspect_get_u32(fixture->authoritative, fixture->object, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_i32(fixture->authoritative, fixture->object, 3u,
                                    &signed_value),
              BREAK_RUNTIME_STALE);
    ASSERT_TRUE(test_aspect_socket_wait_completed(fixture, 2u, 0u));
    break_aspect_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 2u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, 1u);
    test_aspect_socket_assert_visible(fixture, true);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, fixture->object), 1u);

    ASSERT_EQ(test_aspect_socket_drain(fixture, 1u), 1u);
    ASSERT_EQ(break_aspect_active_mask(fixture->remote, fixture->object), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture->remote, fixture->object, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_get_i32(fixture->remote, fixture->object, 3u, &signed_value),
              BREAK_RUNTIME_FAILED);
    test_aspect_socket_assert_identity(fixture);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture->remote, fixture->object), 2u);
    ASSERT_EQ(break_test_aspect_consumer_count, 2u);
    break_aspect_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 2u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 2u);
}

TEST(aspect_session_real_socket_gen2_without_migrate_is_rejected)
{
    AspectSocketFixture fixture;
    BreakAspectSessionStats stats;
    BreakReplicationObject desc;
    BreakOnlineHandle replacement;
    BreakOnlineHandle found;
    BreakWitness witness;
    u32 health = 0u;
    i32 signed_value = 0;
    test_aspect_socket_prepare_retired_bra2(&fixture);

    memset(&desc, 0, sizeof(desc));
    desc.flags = BREAK_AOI_OBJECT_ALWAYS_RELEVANT;
    ASSERT_EQ(break_aspect_object_register(fixture.replication, &desc, &replacement),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(replacement.index, fixture.object.index);
    ASSERT_EQ(replacement.generation, 2u);
    ASSERT_EQ(break_aspect_object_bind_identity(fixture.authoritative, replacement,
                                                 TEST_ASPECT_IDENTITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, replacement, 2u, 63u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_i32(fixture.replication, replacement, 3u, -63),
              BREAK_RUNTIME_OK);

    memset(&witness, 0, sizeof(witness));
    witness.connection_id = fixture.connection;
    witness.radius = 10.0f;
    break_aoi_result_clear(&fixture.aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &fixture.aoi));
    ASSERT_EQ(fixture.aoi.enter_count, 1u);
    ASSERT_EQ(fixture.aoi.enter[0], break_aspect_aoi_id(replacement));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, fixture.connection,
                                             &fixture.aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.send_calls, 3u);
    ASSERT_EQ(fixture.sent_fragments, 3u);
    ASSERT_EQ(fixture.sent_bra1_fragments, 0u);
    ASSERT_EQ(fixture.sent_bra2_fragments, 3u);
    ASSERT_EQ(fixture.sent_baseline_fragments, 2u);
    ASSERT_EQ(fixture.sent_destroy_fragments, 1u);
    ASSERT_TRUE(test_aspect_socket_wait_completed(&fixture, 3u, 0u));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 3u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 2u);
    ASSERT_EQ(break_test_aspect_consumer_count, 2u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, replacement, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_i32(fixture.remote, replacement, 3u, &signed_value),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, replacement), 0u);

    ASSERT_EQ(test_aspect_socket_drain(&fixture, 1u), 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, 3u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 3u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.rejected_packets, 1u);
    ASSERT_EQ(stats.drained_packets, 3u);
    ASSERT_EQ(stats.drained_packets, stats.applied_packets + stats.rejected_packets);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, replacement, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_i32(fixture.remote, replacement, 3u, &signed_value),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, fixture.object),
              TEST_ASPECT_IDENTITY);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote, TEST_ASPECT_IDENTITY,
                                                 &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == fixture.object.index &&
                found.generation == fixture.object.generation);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, fixture.object), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, fixture.object), 2u);
    test_aspect_socket_dispose(&fixture);
}

TEST(aspect_session_real_socket_same_slot_gen2_migrate_arrival_drain_and_stale_replay)
{
    AspectSocketFixture fixture;
    BreakAspectSessionStats stats;
    BreakReplicationObject desc;
    BreakOnlineHandle replacement;
    BreakOnlineHandle found;
    BreakWitness witness;
    BreakAoIEntityId id;
    u32 health = 0u;
    i32 signed_value = 0;
    test_aspect_socket_prepare_retired_bra2(&fixture);

    memset(&desc, 0, sizeof(desc));
    desc.flags = BREAK_AOI_OBJECT_ALWAYS_RELEVANT;
    ASSERT_EQ(break_aspect_object_register(fixture.replication, &desc, &replacement),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(replacement.index, fixture.object.index);
    ASSERT_EQ(replacement.generation, 2u);
    ASSERT_EQ(break_aspect_object_bind_identity(fixture.authoritative, replacement,
                                                 TEST_ASPECT_IDENTITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_u32(fixture.replication, replacement, 2u, 63u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_i32(fixture.replication, replacement, 3u, -63),
              BREAK_RUNTIME_OK);

    ASSERT_EQ(break_aspect_object_migrate_identity(fixture.remote, fixture.object,
                                                    replacement, TEST_ASPECT_IDENTITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, fixture.object), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, fixture.object, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, replacement),
              TEST_ASPECT_IDENTITY);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote, TEST_ASPECT_IDENTITY,
                                                 &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index &&
                found.generation == replacement.generation);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, replacement, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_get_i32(fixture.remote, replacement, 3u, &signed_value),
              BREAK_RUNTIME_FAILED);

    memset(&witness, 0, sizeof(witness));
    witness.connection_id = fixture.connection;
    witness.radius = 10.0f;
    break_aoi_result_clear(&fixture.aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, NULL, &fixture.aoi));
    ASSERT_EQ(fixture.aoi.enter_count, 1u);
    ASSERT_EQ(fixture.aoi.enter[0], break_aspect_aoi_id(replacement));
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, fixture.connection,
                                             &fixture.aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.send_calls, 3u);
    ASSERT_EQ(fixture.send_calls_a, 3u);
    ASSERT_EQ(fixture.send_calls_b, 0u);
    ASSERT_EQ(fixture.sent_fragments, 3u);
    ASSERT_EQ(fixture.sent_bra1_fragments, 0u);
    ASSERT_EQ(fixture.sent_bra2_fragments, 3u);
    ASSERT_EQ(fixture.sent_baseline_fragments, 2u);
    ASSERT_EQ(fixture.sent_destroy_fragments, 1u);
    ASSERT_EQ(fixture.sent_destroy_a, 1u);
    ASSERT_TRUE(test_aspect_socket_wait_completed(&fixture, 3u, 0u));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 3u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 2u);
    ASSERT_EQ(break_test_aspect_consumer_count, 2u);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_object_revision(fixture.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, replacement, 2u, &health),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_get_i32(fixture.remote, replacement, 3u, &signed_value),
              BREAK_RUNTIME_FAILED);

    ASSERT_EQ(test_aspect_socket_drain(&fixture, 1u), 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, 3u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, replacement, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 63u);
    ASSERT_EQ(break_aspect_get_i32(fixture.remote, replacement, 3u, &signed_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(signed_value, -63);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, replacement),
              (UINT64_C(1) << 1u) | (UINT64_C(1) << 2u));
    ASSERT_EQ(break_aspect_object_identity(fixture.remote, replacement),
              TEST_ASPECT_IDENTITY);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote, TEST_ASPECT_IDENTITY,
                                                 &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index &&
                found.generation == replacement.generation);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, replacement), 1u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 3u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.applied_packets, 3u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 3u);

    ASSERT_TRUE(test_aspect_socket_replay_payload(&fixture, fixture.old_baseline,
                                                   fixture.old_baseline_size, 100u));
    ASSERT_TRUE(test_aspect_socket_replay_payload(&fixture, fixture.old_destroy,
                                                   fixture.old_destroy_size, 101u));
    ASSERT_TRUE(test_aspect_socket_wait_completed(&fixture, 5u, 0u));
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 5u);
    ASSERT_EQ(stats.bridge.completion_count, 2u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.bridge.duplicate_fragments, 0u);
    ASSERT_EQ(stats.applied_packets, 3u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 3u);
    ASSERT_EQ(break_test_aspect_consumer_count, 3u);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, replacement, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 63u);
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, replacement), 1u);

    ASSERT_EQ(test_aspect_socket_drain(&fixture, 2u), 2u);
    ASSERT_EQ(break_test_aspect_consumer_count, 5u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 5u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.bridge.duplicate_fragments, 0u);
    ASSERT_EQ(stats.applied_packets, 3u);
    ASSERT_EQ(stats.rejected_packets, 2u);
    ASSERT_EQ(stats.drained_packets, 5u);
    ASSERT_EQ(stats.drained_packets, stats.applied_packets + stats.rejected_packets);
    ASSERT_EQ(break_aspect_get_u32(fixture.remote, replacement, 2u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 63u);
    ASSERT_EQ(break_aspect_get_i32(fixture.remote, replacement, 3u, &signed_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(signed_value, -63);
    ASSERT_EQ(break_aspect_active_mask(fixture.remote, replacement),
              (UINT64_C(1) << 1u) | (UINT64_C(1) << 2u));
    ASSERT_EQ(break_aspect_object_record_epoch(fixture.remote, replacement), 1u);
    ASSERT_EQ(break_aspect_object_find_identity(fixture.remote, TEST_ASPECT_IDENTITY,
                                                 &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index &&
                found.generation == replacement.generation);

    id = break_aspect_aoi_id(replacement);
    ASSERT_TRUE(break_aoi_scope_assign(&fixture.scope, &id, 1u));
    break_aoi_result_clear(&fixture.aoi);
    ASSERT_TRUE(break_aoi_compute(fixture.index, &witness, 1u, &fixture.scope,
                                  &fixture.aoi));
    ASSERT_EQ(fixture.aoi.enter_count, 0u);
    ASSERT_EQ(fixture.aoi.stay_count, 1u);
    ASSERT_EQ(fixture.aoi.leave_count, 0u);
    ASSERT_EQ(fixture.aoi.stay[0], id);
    ASSERT_EQ(break_aspect_replication_sync(fixture.replication, fixture.connection,
                                             &fixture.aoi, 1024u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.send_calls, 3u);
    ASSERT_EQ(fixture.sent_fragments, 3u);
    ASSERT_EQ(fixture.sent_bra1_fragments, 0u);
    ASSERT_EQ(fixture.sent_bra2_fragments, 3u);
    ASSERT_EQ(fixture.sent_baseline_fragments, 2u);
    ASSERT_EQ(fixture.sent_destroy_fragments, 1u);
    break_aspect_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 5u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.applied_packets, 3u);
    ASSERT_EQ(stats.rejected_packets, 2u);
    ASSERT_EQ(stats.drained_packets, 5u);
    test_aspect_socket_dispose(&fixture);
}

static void test_aspect_socket_cross_store_handoff(bool copy_state)
{
    AspectSocketFixture first;
    AspectSocketFixture second;
    BreakAspectSessionStats stats;
    BreakRuntimeError migrate_result;
    BreakReplicationObject desc;
    BreakOnlineHandle replacement;
    BreakOnlineHandle found = {0u, 0u};
    BreakWitness witness;
    BreakAoIResult stay = {0};
    BreakAoIEntityId id;
    size_t consumer_base;
    u32 health = 0u;
    i32 signed_value = 0;
    test_aspect_socket_prepare_retired_bra2(&first);
    test_aspect_socket_prepare_retired_bra2(&second);
    consumer_base = break_test_aspect_consumer_count;
    ASSERT_EQ(consumer_base, 2u);
    if (copy_state) {
        ASSERT_EQ(break_aspect_set_u32(first.remote, first.object, 2u, 63u), BREAK_RUNTIME_OK);
        ASSERT_EQ(break_aspect_set_i32(first.remote, first.object, 3u, -63), BREAK_RUNTIME_OK);
    }

    memset(&desc, 0, sizeof(desc));
    desc.flags = BREAK_AOI_OBJECT_ALWAYS_RELEVANT;
    ASSERT_EQ(break_aspect_object_register(second.replication, &desc, &replacement),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(replacement.index, second.object.index);
    ASSERT_EQ(replacement.generation, 2u);
    ASSERT_EQ(break_aspect_object_bind_identity(second.authoritative, replacement,
                                                 TEST_ASPECT_IDENTITY), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_u32(second.replication, replacement, 2u,
                                                copy_state ? 64u : 63u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_replication_set_i32(second.replication, replacement, 3u,
                                                copy_state ? -64 : -63), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_destroy(second.remote, second.object), BREAK_RUNTIME_OK);

    if (copy_state) {
        migrate_result = break_aspect_object_migrate_state_across_stores(
            first.remote, first.object, second.remote, replacement, TEST_ASPECT_IDENTITY);
    } else {
        migrate_result = break_aspect_object_migrate_identity_across_stores(
            first.remote, first.object, second.remote, replacement, TEST_ASPECT_IDENTITY);
    }
    ASSERT_EQ(migrate_result, BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_object_identity(first.remote, first.object), 0u);
    ASSERT_EQ(break_aspect_object_find_identity(first.remote, TEST_ASPECT_IDENTITY, &found),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_get_u32(first.remote, first.object, 2u, &health),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(break_aspect_object_identity(second.remote, replacement), TEST_ASPECT_IDENTITY);
    ASSERT_EQ(break_aspect_object_find_identity(second.remote, TEST_ASPECT_IDENTITY, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index && found.generation == replacement.generation);
    ASSERT_EQ(break_aspect_active_mask(second.remote, replacement),
              copy_state ? ((UINT64_C(1) << 1u) | (UINT64_C(1) << 2u)) : 0u);
    ASSERT_EQ(break_aspect_object_revision(second.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(second.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_get_u32(second.remote, replacement, 2u, &health),
              copy_state ? BREAK_RUNTIME_OK : BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_get_i32(second.remote, replacement, 3u, &signed_value),
              copy_state ? BREAK_RUNTIME_OK : BREAK_RUNTIME_FAILED);
    if (copy_state) {
        ASSERT_EQ(health, 63u);
        ASSERT_EQ(signed_value, -63);
    }

    memset(&witness, 0, sizeof(witness));
    witness.connection_id = second.connection;
    witness.radius = 10.0f;
    break_aoi_result_clear(&second.aoi);
    ASSERT_TRUE(break_aoi_compute(second.index, &witness, 1u, NULL, &second.aoi));
    ASSERT_EQ(second.aoi.enter_count, 1u);
    ASSERT_EQ(second.aoi.enter[0], break_aspect_aoi_id(replacement));
    ASSERT_EQ(break_aspect_replication_sync(second.replication, second.connection,
                                             &second.aoi, 1024u), BREAK_RUNTIME_OK);
    ASSERT_EQ(second.send_calls, 3u);
    ASSERT_EQ(second.sent_fragments, 3u);
    ASSERT_EQ(second.sent_bra1_fragments, 0u);
    ASSERT_EQ(second.sent_bra2_fragments, 3u);
    ASSERT_EQ(second.sent_baseline_fragments, 2u);
    ASSERT_EQ(second.sent_destroy_fragments, 1u);
    ASSERT_TRUE(test_aspect_socket_wait_completed(&second, 3u, 0u));
    break_aspect_session_stats(second.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 3u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 2u);
    ASSERT_EQ(break_test_aspect_consumer_count, consumer_base);
    ASSERT_EQ(break_aspect_active_mask(second.remote, replacement),
              copy_state ? ((UINT64_C(1) << 1u) | (UINT64_C(1) << 2u)) : 0u);
    ASSERT_EQ(break_aspect_object_revision(second.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_object_record_epoch(second.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_get_u32(second.remote, replacement, 2u, &health),
              copy_state ? BREAK_RUNTIME_OK : BREAK_RUNTIME_FAILED);
    ASSERT_EQ(break_aspect_get_i32(second.remote, replacement, 3u, &signed_value),
              copy_state ? BREAK_RUNTIME_OK : BREAK_RUNTIME_FAILED);
    if (copy_state) {
        ASSERT_EQ(health, 63u);
        ASSERT_EQ(signed_value, -63);
    }

    ASSERT_EQ(test_aspect_socket_drain(&second, 1u), 1u);
    ASSERT_EQ(break_test_aspect_consumer_count, consumer_base + 1u);
    ASSERT_EQ(break_aspect_get_u32(second.remote, replacement, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, copy_state ? 64u : 63u);
    ASSERT_EQ(break_aspect_get_i32(second.remote, replacement, 3u, &signed_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(signed_value, copy_state ? -64 : -63);
    ASSERT_EQ(break_aspect_active_mask(second.remote, replacement),
              (UINT64_C(1) << 1u) | (UINT64_C(1) << 2u));
    ASSERT_EQ(break_aspect_object_record_epoch(second.remote, replacement), 1u);
    ASSERT_EQ(break_aspect_object_revision(second.remote, replacement), 0u);
    ASSERT_EQ(break_aspect_object_find_identity(second.remote, TEST_ASPECT_IDENTITY, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index && found.generation == replacement.generation);
    break_aspect_session_stats(second.session, &stats);
    ASSERT_EQ(stats.applied_packets, 3u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 3u);

    ASSERT_TRUE(test_aspect_socket_replay_payload(&second, first.old_baseline,
                                                   first.old_baseline_size, 100u));
    ASSERT_TRUE(test_aspect_socket_replay_payload(&second, first.old_destroy,
                                                   first.old_destroy_size, 101u));
    ASSERT_TRUE(test_aspect_socket_wait_completed(&second, 5u, 0u));
    break_aspect_session_stats(second.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 5u);
    ASSERT_EQ(stats.bridge.completion_count, 2u);
    ASSERT_EQ(stats.bridge.rejected_fragments, 0u);
    ASSERT_EQ(stats.bridge.duplicate_fragments, 0u);
    ASSERT_EQ(stats.applied_packets, 3u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 3u);
    ASSERT_EQ(break_test_aspect_consumer_count, consumer_base + 1u);
    ASSERT_EQ(break_aspect_get_u32(second.remote, replacement, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, copy_state ? 64u : 63u);
    ASSERT_EQ(break_aspect_object_record_epoch(second.remote, replacement), 1u);

    ASSERT_EQ(test_aspect_socket_drain(&second, 2u), 2u);
    ASSERT_EQ(break_test_aspect_consumer_count, consumer_base + 3u);
    break_aspect_session_stats(second.session, &stats);
    ASSERT_EQ(stats.bridge.completed_packets, 5u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(stats.applied_packets, 3u);
    ASSERT_EQ(stats.rejected_packets, 2u);
    ASSERT_EQ(stats.drained_packets, 5u);
    ASSERT_EQ(stats.drained_packets, stats.applied_packets + stats.rejected_packets);
    ASSERT_EQ(break_aspect_get_u32(second.remote, replacement, 2u, &health), BREAK_RUNTIME_OK);
    ASSERT_EQ(health, copy_state ? 64u : 63u);
    ASSERT_EQ(break_aspect_get_i32(second.remote, replacement, 3u, &signed_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(signed_value, copy_state ? -64 : -63);
    ASSERT_EQ(break_aspect_object_record_epoch(second.remote, replacement), 1u);
    ASSERT_EQ(break_aspect_object_find_identity(second.remote, TEST_ASPECT_IDENTITY, &found),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(found.index == replacement.index && found.generation == replacement.generation);
    ASSERT_EQ(break_aspect_object_find_identity(first.remote, TEST_ASPECT_IDENTITY, &found),
              BREAK_RUNTIME_STALE);

    id = break_aspect_aoi_id(replacement);
    stay.stay = &id;
    stay.stay_count = 1u;
    ASSERT_EQ(break_aspect_replication_sync(second.replication, second.connection,
                                             &stay, 1024u), BREAK_RUNTIME_OK);
    ASSERT_EQ(second.send_calls, 3u);
    ASSERT_EQ(second.sent_fragments, 3u);
    test_aspect_socket_dispose(&second);
    test_aspect_socket_dispose(&first);
}

TEST(aspect_session_real_socket_cross_store_handoff_arrival_drain_and_stale_replay)
{
    test_aspect_socket_cross_store_handoff(false);
}

TEST(aspect_session_real_socket_cross_store_state_handoff_preserves_values_through_baseline)
{
    test_aspect_socket_cross_store_handoff(true);
}

TEST_MAIN_BEGIN()
    RUN_TEST(aspect_session_create_validate_and_null_calls_are_safe);
    RUN_TEST(aspect_session_handler_queues_valid_bra1_without_mutating_store);
    RUN_TEST(aspect_session_open_uses_schema_base_and_drain_applies_valid_bra1);
    RUN_TEST(aspect_session_schema_mismatch_is_rejected_then_valid_packet_still_drains);
    RUN_TEST(aspect_session_drain_zero_leaves_completion_and_store_untouched);
    RUN_TEST(aspect_session_drain_preserves_fifo_and_partial_limits);
    RUN_TEST(aspect_session_close_drops_only_matching_completions);
    RUN_TEST(aspect_session_key_reuse_resets_bridge_high_water);
    RUN_TEST(aspect_session_tick_forwards_bridge_expiry);
    RUN_TEST(aspect_session_send_maps_invalid_and_closed_without_reactor);
    RUN_TEST(aspect_session_send_forwards_brfg_v1_and_maps_overload);
    RUN_TEST(aspect_session_real_socket_send_drain_reject_and_key_reuse);
    RUN_TEST(aspect_session_real_socket_bra2_identity_duplicate_reject_and_key_reuse);
    RUN_TEST(aspect_session_real_socket_retire_bra1_send_arrival_and_drain);
    RUN_TEST(aspect_session_real_socket_retire_bra2_preserves_identity);
    RUN_TEST(aspect_session_real_socket_retire_two_connections_close_finalizes);
    RUN_TEST(aspect_session_real_socket_gen2_without_migrate_is_rejected);
    RUN_TEST(aspect_session_real_socket_same_slot_gen2_migrate_arrival_drain_and_stale_replay);
    RUN_TEST(aspect_session_real_socket_cross_store_handoff_arrival_drain_and_stale_replay);
    RUN_TEST(aspect_session_real_socket_cross_store_state_handoff_preserves_values_through_baseline);
TEST_MAIN_END()
