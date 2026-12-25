#include "test_framework.h"

#include "core_app_remote_aspect.h"
#include "core_app_remote_combat.h"

#include <network/break_net_message_registry.h>
#include <network/break_online_aspect.h>
#include <network/break_replication_fragment.h>
#include <network/break_replication_wire.h>

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define TEST_CONNECTION UINT64_C(77)
#define TEST_SOURCE_ID ((UINT64_C(1) << 32u) | 1u)
#define TEST_TARGET_ID ((UINT64_C(1) << 32u) | 2u)
#define TEST_SOURCE_IDENTITY UINT64_C(0x1122334455667788)
#define TEST_TARGET_IDENTITY UINT64_C(0x2233445566778899)
#define TEST_PACKET_CAPACITY 2048u
#define TEST_WIRE_CAPACITY (BREAK_REPLICATION_WIRE_HEADER_SIZE + TEST_PACKET_CAPACITY)
#define TEST_COMBAT_MASK ((UINT64_C(1) << 6u) | (UINT64_C(1) << 7u))

typedef struct AspectFixture {
    BreakAspectStore *source;
    BreakOnlineHandle user;
    BreakOnlineHandle chaser;
    CoreAppRemoteAspectReceiver *receiver;
    u64 next_delta;
    u8 encoded_packet[TEST_PACKET_CAPACITY];
} AspectFixture;

static BreakAspectStore *test_source_store(bool persistent_identity)
{
    static const BreakAspectSchema schemas[] = {
        {1u, 1u, BREAK_ASPECT_U32, 4u},
        {2u, 1u, BREAK_ASPECT_U32, 4u},
        {3u, 1u, BREAK_ASPECT_F32, 4u},
        {4u, 1u, BREAK_ASPECT_F32, 4u},
        {5u, 1u, BREAK_ASPECT_F32, 4u},
        {6u, 1u, BREAK_ASPECT_U32, 4u},
        {7u, 1u, BREAK_ASPECT_I32, 4u},
        {8u, 1u, BREAK_ASPECT_U32, 4u}
    };
    BreakAspectStoreConfig config = {3u, 16u, TEST_PACKET_CAPACITY, persistent_identity};
    BreakAspectStore *store = NULL;
    u32 i;
    if (break_aspect_store_create(&config, &store) != BREAK_RUNTIME_OK) return NULL;
    for (i = 0u; i < sizeof(schemas) / sizeof(schemas[0]); ++i) {
        if (break_aspect_schema_register(store, &schemas[i]) != BREAK_RUNTIME_OK) {
            break_aspect_store_destroy(store);
            return NULL;
        }
    }
    return store;
}

static void test_fixture_destroy(AspectFixture *fixture)
{
    core_app_remote_aspect_destroy(fixture->receiver);
    break_aspect_store_destroy(fixture->source);
    memset(fixture, 0, sizeof(*fixture));
}

static bool test_fixture_init_mode(AspectFixture *fixture, bool persistent_identity)
{
    memset(fixture, 0, sizeof(*fixture));
    fixture->user.index = 1u;
    fixture->user.generation = 1u;
    fixture->chaser.index = 2u;
    fixture->chaser.generation = 1u;
    fixture->next_delta = 1u;
    fixture->source = test_source_store(persistent_identity);
    if (!fixture->source ||
        break_aspect_object_adopt(fixture->source, fixture->user) != BREAK_RUNTIME_OK ||
        break_aspect_object_adopt(fixture->source, fixture->chaser) != BREAK_RUNTIME_OK) {
        test_fixture_destroy(fixture);
        return false;
    }
    if (persistent_identity &&
        (break_aspect_object_bind_identity(fixture->source, fixture->user,
                                           TEST_SOURCE_IDENTITY) != BREAK_RUNTIME_OK ||
         break_aspect_object_bind_identity(fixture->source, fixture->chaser,
                                           TEST_TARGET_IDENTITY) != BREAK_RUNTIME_OK)) {
        test_fixture_destroy(fixture);
        return false;
    }
    return true;
}

static bool test_fixture_init(AspectFixture *fixture)
{
    return test_fixture_init_mode(fixture, false);
}

static bool test_fixture_init_identity(AspectFixture *fixture)
{
    return test_fixture_init_mode(fixture, true);
}

static bool test_encode_record(AspectFixture *fixture, BreakOnlineHandle object,
                               u8 kind, u64 epoch, u64 mask,
                               u8 *packet, usize *packet_size)
{
    return break_aspect_encode_with_epoch(fixture->source, object, mask, kind, epoch,
                                          packet, TEST_PACKET_CAPACITY, packet_size) ==
           BREAK_RUNTIME_OK;
}

static bool test_packet_fragments(AspectFixture *fixture, const u8 *packet,
                                  usize packet_size, usize fragment_size,
                                  BreakReplicationFragment **fragments, usize *fragment_count)
{
    BreakReplicationFragmentResult result = break_replication_fragment_payload(
        fixture->next_delta, break_aspect_schema_hash(fixture->source), packet, packet_size,
        fragment_size, fragments, fragment_count);
    if (result != BREAK_REPLICATION_FRAGMENT_OK) return false;
    fixture->next_delta++;
    return true;
}

static bool test_record_fragments(AspectFixture *fixture, BreakOnlineHandle object,
                                  u8 kind, u64 epoch, u64 mask, usize fragment_size,
                                  BreakReplicationFragment **fragments, usize *fragment_count)
{
    usize packet_size = 0u;
    return test_encode_record(fixture, object, kind, epoch, mask,
                              fixture->encoded_packet, &packet_size) &&
           test_packet_fragments(fixture, fixture->encoded_packet, packet_size, fragment_size,
                                 fragments, fragment_count);
}

static bool test_envelope(const BreakReplicationFragment *fragment, u32 sequence,
                          u8 *wire, BreakNetEnvelope *envelope)
{
    usize wire_size = 0u;
    memset(envelope, 0, sizeof(*envelope));
    envelope->protocol_version = BREAK_REPLICATION_WIRE_VERSION;
    envelope->message_id = BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT;
    envelope->sequence = sequence;
    envelope->payload = wire;
    if (break_replication_wire_encode(fragment, wire, TEST_WIRE_CAPACITY, &wire_size) !=
        BREAK_REPLICATION_FRAGMENT_OK) {
        return false;
    }
    envelope->payload_size = wire_size;
    return true;
}

static bool test_accept_fragment(CoreAppRemoteAspectReceiver *receiver,
                                 const BreakReplicationFragment *fragment, u32 sequence,
                                 BreakRuntimeError *result)
{
    u8 wire[TEST_WIRE_CAPACITY];
    BreakNetEnvelope envelope;
    if (!test_envelope(fragment, sequence, wire, &envelope)) return false;
    *result = core_app_remote_aspect_accept(receiver, &envelope);
    return true;
}

static bool test_accept_record(AspectFixture *fixture, BreakOnlineHandle object,
                               u8 kind, u64 epoch, u64 mask, usize fragment_size,
                               u32 first_sequence, BreakRuntimeError *result,
                               u32 *last_sequence)
{
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    usize i;
    if (!test_record_fragments(fixture, object, kind, epoch, mask, fragment_size,
                               &fragments, &fragment_count)) {
        return false;
    }
    *result = BREAK_RUNTIME_OK;
    for (i = 0u; i < fragment_count; ++i) {
        if (!test_accept_fragment(fixture->receiver, &fragments[i],
                                  first_sequence + (u32)i, result)) {
            break_replication_fragments_free(fragments, fragment_count);
            return false;
        }
        if (last_sequence) *last_sequence = first_sequence + (u32)i;
        if (*result != BREAK_RUNTIME_OK) break;
    }
    break_replication_fragments_free(fragments, fragment_count);
    return true;
}

static bool test_open_baseline_mode(AspectFixture *fixture, i32 health, u32 flags,
                                    u32 sequence, BreakRuntimeError *result,
                                    bool persistent_identity)
{
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    u8 wire[TEST_WIRE_CAPACITY];
    BreakNetEnvelope envelope;
    bool prepared =
        break_aspect_set_i32(fixture->source, fixture->chaser, 7u, health) ==
            BREAK_RUNTIME_OK &&
        break_aspect_set_u32(fixture->source, fixture->chaser, 8u, flags) ==
            BREAK_RUNTIME_OK &&
        test_record_fragments(fixture, fixture->chaser, BREAK_ASPECT_BASELINE, 1u,
                              break_aspect_active_mask(fixture->source, fixture->chaser),
                              TEST_PACKET_CAPACITY, &fragments, &fragment_count) &&
        fragment_count == 1u && test_envelope(&fragments[0], sequence, wire, &envelope);
    if (!prepared) {
        break_replication_fragments_free(fragments, fragment_count);
        return false;
    }
    *result = core_app_remote_aspect_open(&fixture->receiver, TEST_CONNECTION,
                                          TEST_SOURCE_ID, TEST_TARGET_ID, &envelope,
                                          persistent_identity);
    break_replication_fragments_free(fragments, fragment_count);
    return true;
}

static bool test_open_baseline(AspectFixture *fixture, i32 health, u32 flags,
                               u32 sequence, BreakRuntimeError *result)
{
    return test_open_baseline_mode(fixture, health, flags, sequence, result, false);
}

static bool test_open_baseline_identity(AspectFixture *fixture, i32 health, u32 flags,
                                        u32 sequence, BreakRuntimeError *result)
{
    return test_open_baseline_mode(fixture, health, flags, sequence, result, true);
}

static void test_expect_state(CoreAppRemoteAspectReceiver *receiver, u64 target,
                              u64 record_epoch, u64 observed_sequence, i32 health,
                              u32 flags, u32 valid)
{
    CoreAppRemoteAspectState state;
    memset(&state, 0xa5, sizeof(state));
    ASSERT_TRUE(core_app_remote_aspect_receiver_state(receiver, &state));
    ASSERT_EQ(state.target, target);
    ASSERT_EQ(state.record_epoch, record_epoch);
    ASSERT_EQ(state.observed_sequence, observed_sequence);
    ASSERT_EQ(state.health, health);
    ASSERT_EQ(state.flags, flags);
    ASSERT_EQ(state.valid, valid);
}

TEST(remote_aspect_open_applies_real_baseline_and_projects_stats)
{
    AspectFixture fixture;
    CoreAppRemoteAspectState state;
    CoreAppRemoteStats stats;
    BreakRuntimeError result;
    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(test_open_baseline(&fixture, 93, 0u, 10u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(fixture.receiver);
    memset(&state, 0xa5, sizeof(state));
    ASSERT_TRUE(core_app_remote_aspect_receiver_state(fixture.receiver, &state));
    ASSERT_EQ(state.valid, 1u);
    ASSERT_EQ(state.target, TEST_TARGET_ID);
    ASSERT_EQ(state.record_epoch, 1u);
    ASSERT_EQ(state.observed_sequence, 10u);
    ASSERT_EQ(state.health, 93);
    ASSERT_EQ(state.flags, 0u);
    ASSERT_EQ(state.source_identity, 0u);
    ASSERT_EQ(state.target_identity, 0u);

    memset(&stats, 0, sizeof(stats));
    stats.combat_health_sequence = 7u;
    stats.combat_aspect_converged = 1u;
    stats.combat_aspect_convergences = 3u;
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_initializations, 1u);
    ASSERT_EQ(stats.aspect_applied_packets, 1u);
    ASSERT_EQ(stats.aspect_rejected_packets, 0u);
    ASSERT_EQ(stats.aspect_drained_packets, 1u);
    ASSERT_EQ(stats.aspect_duplicate_fragments, 0u);
    ASSERT_EQ(stats.aspect_pending_bytes, 0u);
    ASSERT_EQ(stats.aspect_pending_completions, 0u);
    ASSERT_EQ(stats.aspect_target, TEST_TARGET_ID);
    ASSERT_EQ(stats.aspect_record_epoch, 1u);
    ASSERT_EQ(stats.aspect_observed_sequence, 10u);
    ASSERT_EQ(stats.aspect_health, 93);
    ASSERT_EQ(stats.aspect_flags, 0u);
    ASSERT_EQ(stats.aspect_health_valid, 1u);
    ASSERT_EQ(stats.combat_health_sequence, 7u);
    ASSERT_EQ(stats.combat_aspect_converged, 1u);
    ASSERT_EQ(stats.combat_aspect_convergences, 3u);
    ASSERT_EQ(stats.aspect_source_identity, 0u);
    ASSERT_EQ(stats.aspect_target_identity, 0u);
    test_fixture_destroy(&fixture);
}

TEST(remote_aspect_identity_learning_mismatch_atomicity_and_invalidate)
{
    AspectFixture fixture;
    CoreAppRemoteAspectState state;
    CoreAppRemoteStats stats;
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    u8 packet[TEST_PACKET_CAPACITY];
    usize packet_size = 0u;
    BreakRuntimeError result;
    u32 last_sequence = 0u;
    ASSERT_TRUE(test_fixture_init_identity(&fixture));
    ASSERT_TRUE(test_open_baseline_identity(&fixture, 93, 0u, 10u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(fixture.receiver);
    ASSERT_TRUE(core_app_remote_aspect_receiver_state(fixture.receiver, &state));
    ASSERT_EQ(state.source_identity, 0u);
    ASSERT_EQ(state.target_identity, TEST_TARGET_IDENTITY);
    ASSERT_EQ(state.target, TEST_TARGET_ID);
    ASSERT_EQ(state.record_epoch, 1u);
    ASSERT_EQ(state.observed_sequence, 10u);
    ASSERT_EQ(state.health, 93);
    ASSERT_EQ(state.flags, 0u);
    ASSERT_EQ(state.valid, 1u);

    ASSERT_TRUE(test_accept_record(&fixture, fixture.user, BREAK_ASPECT_BASELINE, 1u,
        break_aspect_active_mask(fixture.source, fixture.user), TEST_PACKET_CAPACITY,
        11u, &result, &last_sequence));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(last_sequence, 11u);
    ASSERT_TRUE(core_app_remote_aspect_receiver_state(fixture.receiver, &state));
    ASSERT_EQ(state.source_identity, TEST_SOURCE_IDENTITY);
    ASSERT_EQ(state.target_identity, TEST_TARGET_IDENTITY);
    ASSERT_EQ(state.target, TEST_TARGET_ID);
    memset(&stats, 0, sizeof(stats));
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_source_identity, TEST_SOURCE_IDENTITY);
    ASSERT_EQ(stats.aspect_target_identity, TEST_TARGET_IDENTITY);
    ASSERT_EQ(stats.aspect_target, TEST_TARGET_ID);
    ASSERT_EQ(stats.aspect_applied_packets, 2u);
    ASSERT_EQ(stats.aspect_rejected_packets, 0u);
    ASSERT_EQ(stats.aspect_drained_packets, 2u);

    ASSERT_EQ(break_aspect_set_i32(fixture.source, fixture.chaser, 7u, 92),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_encode_record(&fixture, fixture.chaser, BREAK_ASPECT_DIRTY, 2u,
                                   TEST_COMBAT_MASK, packet, &packet_size));
    ASSERT_TRUE(memcmp(packet, "BRA2", 4u) == 0);
    packet[20] ^= 1u;
    ASSERT_TRUE(test_packet_fragments(&fixture, packet, packet_size, TEST_PACKET_CAPACITY,
                                      &fragments, &fragment_count));
    ASSERT_EQ(fragment_count, 1u);
    ASSERT_TRUE(test_accept_fragment(fixture.receiver, &fragments[0], 12u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_REJECTED);
    break_replication_fragments_free(fragments, fragment_count);
    fragments = NULL;
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 1u, 10u, 93, 0u, 1u);
    ASSERT_TRUE(core_app_remote_aspect_receiver_state(fixture.receiver, &state));
    ASSERT_EQ(state.source_identity, TEST_SOURCE_IDENTITY);
    ASSERT_EQ(state.target_identity, TEST_TARGET_IDENTITY);
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_source_identity, TEST_SOURCE_IDENTITY);
    ASSERT_EQ(stats.aspect_target_identity, TEST_TARGET_IDENTITY);
    ASSERT_EQ(stats.aspect_applied_packets, 2u);
    ASSERT_EQ(stats.aspect_rejected_packets, 1u);
    ASSERT_EQ(stats.aspect_drained_packets, 3u);
    ASSERT_EQ(stats.aspect_record_epoch, 1u);
    ASSERT_EQ(stats.aspect_observed_sequence, 10u);
    ASSERT_EQ(stats.aspect_health, 93);

    core_app_remote_aspect_invalidate(fixture.receiver);
    ASSERT_TRUE(core_app_remote_aspect_receiver_state(fixture.receiver, &state));
    ASSERT_EQ(state.source_identity, TEST_SOURCE_IDENTITY);
    ASSERT_EQ(state.target_identity, TEST_TARGET_IDENTITY);
    ASSERT_EQ(state.target, TEST_TARGET_ID);
    ASSERT_EQ(state.record_epoch, 1u);
    ASSERT_EQ(state.observed_sequence, 10u);
    ASSERT_EQ(state.health, 0);
    ASSERT_EQ(state.flags, 0u);
    ASSERT_EQ(state.valid, 0u);
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_source_identity, TEST_SOURCE_IDENTITY);
    ASSERT_EQ(stats.aspect_target_identity, TEST_TARGET_IDENTITY);
    ASSERT_EQ(stats.aspect_target, 0u);
    ASSERT_EQ(stats.aspect_health_valid, 0u);
    test_fixture_destroy(&fixture);
}

TEST(remote_aspect_identity_store_rejects_bra2_when_disabled)
{
    AspectFixture fixture;
    BreakRuntimeError result;
    ASSERT_TRUE(test_fixture_init_identity(&fixture));
    ASSERT_TRUE(test_open_baseline(&fixture, 93, 0u, 10u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(fixture.receiver == NULL);
    test_fixture_destroy(&fixture);
}

TEST(remote_aspect_open_rejects_bad_first_fragments_without_partial_receivers)
{
    AspectFixture fixture;
    CoreAppRemoteAspectReceiver *receiver;
    BreakReplicationFragment *fragments = NULL;
    BreakReplicationFragment wrong_base;
    usize fragment_count = 0u;
    u8 wire[TEST_WIRE_CAPACITY];
    BreakNetEnvelope envelope;
    BreakNetEnvelope invalid;
    ASSERT_TRUE(test_fixture_init(&fixture));
    receiver = (CoreAppRemoteAspectReceiver *)(uintptr_t)1u;
    ASSERT_EQ(core_app_remote_aspect_open(&receiver, TEST_CONNECTION, TEST_SOURCE_ID,
                                          TEST_TARGET_ID, NULL, false),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(receiver == NULL);
    ASSERT_EQ(core_app_remote_aspect_open(NULL, TEST_CONNECTION, TEST_SOURCE_ID,
                                          TEST_TARGET_ID, NULL, false),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_aspect_set_i32(fixture.source, fixture.chaser, 7u, 93),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(fixture.source, fixture.chaser, 8u, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_record_fragments(
        &fixture, fixture.chaser, BREAK_ASPECT_BASELINE, 1u,
        break_aspect_active_mask(fixture.source, fixture.chaser), TEST_PACKET_CAPACITY,
        &fragments, &fragment_count));
    ASSERT_EQ(fragment_count, 1u);
    ASSERT_TRUE(test_envelope(&fragments[0], 10u, wire, &envelope));

    wrong_base = fragments[0];
    wrong_base.base_id ^= 1u;
    ASSERT_TRUE(test_envelope(&wrong_base, 10u, wire, &invalid));
    receiver = (CoreAppRemoteAspectReceiver *)(uintptr_t)1u;
    ASSERT_EQ(core_app_remote_aspect_open(&receiver, TEST_CONNECTION, TEST_SOURCE_ID,
                                          TEST_TARGET_ID, &invalid, false),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(receiver == NULL);

    ASSERT_TRUE(test_envelope(&fragments[0], 10u, wire, &envelope));
    invalid = envelope;
    invalid.protocol_version++;
    receiver = (CoreAppRemoteAspectReceiver *)(uintptr_t)1u;
    ASSERT_EQ(core_app_remote_aspect_open(&receiver, TEST_CONNECTION, TEST_SOURCE_ID,
                                          TEST_TARGET_ID, &invalid, false),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(receiver == NULL);

    invalid = envelope;
    invalid.payload_size--;
    receiver = (CoreAppRemoteAspectReceiver *)(uintptr_t)1u;
    ASSERT_EQ(core_app_remote_aspect_open(&receiver, TEST_CONNECTION, TEST_SOURCE_ID,
                                          TEST_TARGET_ID, &invalid, false),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(receiver == NULL);

    invalid = envelope;
    wire[invalid.payload_size] = 0u;
    invalid.payload_size++;
    receiver = (CoreAppRemoteAspectReceiver *)(uintptr_t)1u;
    ASSERT_EQ(core_app_remote_aspect_open(&receiver, TEST_CONNECTION, TEST_SOURCE_ID,
                                          TEST_TARGET_ID, &invalid, false),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(receiver == NULL);

    receiver = (CoreAppRemoteAspectReceiver *)(uintptr_t)1u;
    ASSERT_EQ(core_app_remote_aspect_open(&receiver, TEST_CONNECTION, 0u,
                                          TEST_TARGET_ID, &envelope, false),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(receiver == NULL);
    receiver = (CoreAppRemoteAspectReceiver *)(uintptr_t)1u;
    ASSERT_EQ(core_app_remote_aspect_open(&receiver, TEST_CONNECTION, TEST_SOURCE_ID,
                                          TEST_SOURCE_ID, &envelope, false),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(receiver == NULL);

    ASSERT_EQ(core_app_remote_aspect_open(&fixture.receiver, TEST_CONNECTION,
                                          TEST_SOURCE_ID, TEST_TARGET_ID, &envelope, false),
              BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 1u, 10u, 93, 0u, 1u);
    break_replication_fragments_free(fragments, fragment_count);
    test_fixture_destroy(&fixture);
}

TEST(remote_aspect_user_and_duplicate_fragments_do_not_move_target_projection)
{
    AspectFixture fixture;
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    CoreAppRemoteStats stats;
    BreakRuntimeError result;
    u32 last_sequence = 0u;
    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(test_open_baseline(&fixture, 93, 0u, 10u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(fixture.source, fixture.user, 1u, 7u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_accept_record(
        &fixture, fixture.user, BREAK_ASPECT_BASELINE, 1u,
        break_aspect_active_mask(fixture.source, fixture.user), TEST_PACKET_CAPACITY,
        11u, &result, &last_sequence));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(last_sequence, 11u);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 1u, 10u, 93, 0u, 1u);
    memset(&stats, 0, sizeof(stats));
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_applied_packets, 2u);
    ASSERT_EQ(stats.aspect_drained_packets, 2u);

    ASSERT_EQ(break_aspect_set_i32(fixture.source, fixture.chaser, 7u, 92),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_record_fragments(&fixture, fixture.chaser, BREAK_ASPECT_DIRTY, 2u,
                                      TEST_COMBAT_MASK, 17u, &fragments, &fragment_count));
    ASSERT_EQ(fragment_count, 2u);
    ASSERT_TRUE(test_accept_fragment(fixture.receiver, &fragments[0], 12u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 1u, 10u, 93, 0u, 1u);
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_applied_packets, 2u);
    ASSERT_EQ(stats.aspect_drained_packets, 2u);
    ASSERT_EQ(stats.aspect_pending_bytes, 17u);
    ASSERT_EQ(stats.aspect_pending_completions, 0u);
    ASSERT_EQ(stats.aspect_duplicate_fragments, 0u);

    ASSERT_TRUE(test_accept_fragment(fixture.receiver, &fragments[0], 13u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 1u, 10u, 93, 0u, 1u);
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_applied_packets, 2u);
    ASSERT_EQ(stats.aspect_drained_packets, 2u);
    ASSERT_EQ(stats.aspect_pending_bytes, 17u);
    ASSERT_EQ(stats.aspect_pending_completions, 0u);
    ASSERT_EQ(stats.aspect_duplicate_fragments, 1u);

    ASSERT_TRUE(test_accept_fragment(fixture.receiver, &fragments[1], 14u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 2u, 14u, 92, 0u, 1u);
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_applied_packets, 3u);
    ASSERT_EQ(stats.aspect_drained_packets, 3u);
    ASSERT_EQ(stats.aspect_pending_bytes, 0u);
    ASSERT_EQ(stats.aspect_pending_completions, 0u);
    ASSERT_EQ(stats.aspect_duplicate_fragments, 1u);
    break_replication_fragments_free(fragments, fragment_count);
    test_fixture_destroy(&fixture);
}

TEST(remote_aspect_missing_flags_and_control_records_invalidate_health)
{
    AspectFixture fixture;
    CoreAppRemoteStats stats;
    BreakRuntimeError result;
    u32 last_sequence;
    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(test_open_baseline(&fixture, 93, 0u, 10u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);

    ASSERT_TRUE(test_accept_record(&fixture, fixture.chaser, BREAK_ASPECT_DORMANT, 2u, 0u,
                                   TEST_PACKET_CAPACITY, 11u, &result, &last_sequence));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 2u, 11u, 0, 0u, 0u);
    memset(&stats, 0, sizeof(stats));
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_target, 0u);
    ASSERT_EQ(stats.aspect_record_epoch, 2u);
    ASSERT_EQ(stats.aspect_observed_sequence, 11u);
    ASSERT_EQ(stats.aspect_health, 0);
    ASSERT_EQ(stats.aspect_flags, 0u);
    ASSERT_EQ(stats.aspect_health_valid, 0u);

    ASSERT_EQ(break_aspect_set_i32(fixture.source, fixture.chaser, 7u, 80),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_accept_record(&fixture, fixture.chaser, BREAK_ASPECT_DIRTY, 3u,
                                   UINT64_C(1) << 6u, TEST_PACKET_CAPACITY, 12u,
                                   &result, &last_sequence));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 3u, 12u, 0, 0u, 0u);

    ASSERT_EQ(break_aspect_set_u32(fixture.source, fixture.chaser, 8u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_accept_record(&fixture, fixture.chaser, BREAK_ASPECT_DIRTY, 4u,
                                   UINT64_C(1) << 7u, TEST_PACKET_CAPACITY, 13u,
                                   &result, &last_sequence));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 4u, 13u, 80, 1u, 1u);

    ASSERT_TRUE(test_accept_record(&fixture, fixture.chaser, BREAK_ASPECT_DESTROY, 5u, 0u,
                                   TEST_PACKET_CAPACITY, 14u, &result, &last_sequence));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 5u, 14u, 0, 0u, 0u);

    ASSERT_EQ(break_aspect_set_i32(fixture.source, fixture.chaser, 7u, 93),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_u32(fixture.source, fixture.chaser, 8u, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_accept_record(
        &fixture, fixture.chaser, BREAK_ASPECT_BASELINE, 6u,
        break_aspect_active_mask(fixture.source, fixture.chaser), TEST_PACKET_CAPACITY,
        15u, &result, &last_sequence));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 6u, 15u, 93, 0u, 1u);
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_initializations, 1u);
    ASSERT_EQ(stats.aspect_applied_packets, 6u);
    ASSERT_EQ(stats.aspect_rejected_packets, 0u);
    ASSERT_EQ(stats.aspect_drained_packets, 6u);
    test_fixture_destroy(&fixture);
}

TEST(remote_aspect_bad_envelopes_are_invalid_and_preserve_projection)
{
    AspectFixture fixture;
    BreakReplicationFragment *fragments = NULL;
    BreakReplicationFragment wrong_base;
    usize fragment_count = 0u;
    u8 wire[TEST_WIRE_CAPACITY];
    BreakNetEnvelope envelope;
    BreakNetEnvelope invalid;
    CoreAppRemoteStats stats;
    BreakRuntimeError result;
    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(test_open_baseline(&fixture, 93, 0u, 10u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_i32(fixture.source, fixture.chaser, 7u, 92),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_record_fragments(&fixture, fixture.chaser, BREAK_ASPECT_DIRTY, 2u,
                                      TEST_COMBAT_MASK, TEST_PACKET_CAPACITY,
                                      &fragments, &fragment_count));
    ASSERT_EQ(fragment_count, 1u);
    ASSERT_TRUE(test_envelope(&fragments[0], 11u, wire, &envelope));

    wrong_base = fragments[0];
    wrong_base.base_id ^= 1u;
    ASSERT_TRUE(test_envelope(&wrong_base, 11u, wire, &invalid));
    ASSERT_EQ(core_app_remote_aspect_accept(fixture.receiver, &invalid), BREAK_RUNTIME_INVALID);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 1u, 10u, 93, 0u, 1u);

    ASSERT_TRUE(test_envelope(&fragments[0], 12u, wire, &envelope));
    invalid = envelope;
    invalid.payload_size--;
    ASSERT_EQ(core_app_remote_aspect_accept(fixture.receiver, &invalid), BREAK_RUNTIME_INVALID);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 1u, 10u, 93, 0u, 1u);
    invalid = envelope;
    wire[invalid.payload_size] = 0u;
    invalid.payload_size++;
    ASSERT_EQ(core_app_remote_aspect_accept(fixture.receiver, &invalid), BREAK_RUNTIME_INVALID);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 1u, 10u, 93, 0u, 1u);

    ASSERT_TRUE(test_envelope(&fragments[0], 14u, wire, &envelope));
    ASSERT_EQ(core_app_remote_aspect_accept(fixture.receiver, &envelope), BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 2u, 14u, 92, 0u, 1u);
    invalid = envelope;
    invalid.sequence = 15u;
    invalid.protocol_version++;
    ASSERT_EQ(core_app_remote_aspect_accept(fixture.receiver, &invalid), BREAK_RUNTIME_INVALID);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 2u, 14u, 92, 0u, 1u);
    memset(&stats, 0, sizeof(stats));
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_applied_packets, 2u);
    ASSERT_EQ(stats.aspect_rejected_packets, 0u);
    ASSERT_EQ(stats.aspect_drained_packets, 2u);
    ASSERT_EQ(stats.aspect_pending_completions, 0u);
    break_replication_fragments_free(fragments, fragment_count);
    test_fixture_destroy(&fixture);
}

TEST(remote_aspect_rejected_bra1_records_are_atomic)
{
    AspectFixture fixture;
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    u8 packet[TEST_PACKET_CAPACITY];
    usize packet_size;
    CoreAppRemoteStats stats;
    BreakRuntimeError result;
    u32 last_sequence;
    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(test_open_baseline(&fixture, 93, 0u, 10u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(break_aspect_set_i32(fixture.source, fixture.chaser, 7u, 92),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_accept_record(&fixture, fixture.chaser, BREAK_ASPECT_DIRTY, 2u,
                                   TEST_COMBAT_MASK, TEST_PACKET_CAPACITY, 11u,
                                   &result, &last_sequence));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 2u, 11u, 92, 0u, 1u);

    ASSERT_EQ(break_aspect_set_i32(fixture.source, fixture.chaser, 7u, 91),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_accept_record(
        &fixture, fixture.chaser, BREAK_ASPECT_BASELINE, 1u,
        break_aspect_active_mask(fixture.source, fixture.chaser), TEST_PACKET_CAPACITY,
        12u, &result, &last_sequence));
    ASSERT_EQ(result, BREAK_RUNTIME_REJECTED);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 2u, 11u, 92, 0u, 1u);

    ASSERT_EQ(break_aspect_set_i32(fixture.source, fixture.chaser, 7u, 90),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_accept_record(&fixture, fixture.chaser, BREAK_ASPECT_DIRTY, 2u,
                                   TEST_COMBAT_MASK, TEST_PACKET_CAPACITY, 13u,
                                   &result, &last_sequence));
    ASSERT_EQ(result, BREAK_RUNTIME_REJECTED);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 2u, 11u, 92, 0u, 1u);

    ASSERT_EQ(break_aspect_set_i32(fixture.source, fixture.chaser, 7u, 89),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_encode_record(&fixture, fixture.chaser, BREAK_ASPECT_DIRTY, 3u,
                                   TEST_COMBAT_MASK, packet, &packet_size));
    packet[21] = 0u;
    ASSERT_TRUE(test_packet_fragments(&fixture, packet, packet_size, TEST_PACKET_CAPACITY,
                                      &fragments, &fragment_count));
    ASSERT_EQ(fragment_count, 1u);
    ASSERT_TRUE(test_accept_fragment(fixture.receiver, &fragments[0], 14u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_REJECTED);
    break_replication_fragments_free(fragments, fragment_count);
    fragments = NULL;
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 2u, 11u, 92, 0u, 1u);

    ASSERT_TRUE(test_encode_record(&fixture, fixture.chaser, BREAK_ASPECT_DIRTY, 3u,
                                   TEST_COMBAT_MASK, packet, &packet_size));
    ASSERT_TRUE(test_packet_fragments(&fixture, packet, packet_size - 1u,
                                      TEST_PACKET_CAPACITY, &fragments, &fragment_count));
    ASSERT_TRUE(test_accept_fragment(fixture.receiver, &fragments[0], 15u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_REJECTED);
    break_replication_fragments_free(fragments, fragment_count);
    fragments = NULL;
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 2u, 11u, 92, 0u, 1u);

    ASSERT_TRUE(test_encode_record(&fixture, fixture.chaser, BREAK_ASPECT_DIRTY, 3u,
                                   TEST_COMBAT_MASK, packet, &packet_size));
    packet[packet_size++] = 0u;
    ASSERT_TRUE(test_packet_fragments(&fixture, packet, packet_size, TEST_PACKET_CAPACITY,
                                      &fragments, &fragment_count));
    ASSERT_TRUE(test_accept_fragment(fixture.receiver, &fragments[0], 16u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_REJECTED);
    break_replication_fragments_free(fragments, fragment_count);
    fragments = NULL;
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 2u, 11u, 92, 0u, 1u);

    memset(&stats, 0, sizeof(stats));
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_applied_packets, 2u);
    ASSERT_EQ(stats.aspect_rejected_packets, 5u);
    ASSERT_EQ(stats.aspect_drained_packets, 7u);
    ASSERT_EQ(stats.aspect_pending_bytes, 0u);
    ASSERT_EQ(stats.aspect_pending_completions, 0u);
    test_fixture_destroy(&fixture);
}

TEST(remote_aspect_invalidate_preserves_highwater_and_allows_reprojection)
{
    AspectFixture fixture;
    CoreAppRemoteAspectState state;
    CoreAppRemoteAspectState zero;
    CoreAppRemoteStats stats;
    CoreAppRemoteStats before;
    BreakRuntimeError result;
    u32 last_sequence;
    ASSERT_TRUE(test_fixture_init(&fixture));
    ASSERT_TRUE(test_open_baseline(&fixture, 93, 0u, 10u, &result));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    core_app_remote_aspect_invalidate(NULL);
    memset(&state, 0xa5, sizeof(state));
    memset(&zero, 0, sizeof(zero));
    ASSERT_FALSE(core_app_remote_aspect_receiver_state(NULL, &state));
    ASSERT_TRUE(memcmp(&state, &zero, sizeof(state)) == 0);
    ASSERT_FALSE(core_app_remote_aspect_receiver_state(fixture.receiver, NULL));

    core_app_remote_aspect_invalidate(fixture.receiver);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 1u, 10u, 0, 0u, 0u);
    memset(&stats, 0, sizeof(stats));
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_initializations, 1u);
    ASSERT_EQ(stats.aspect_applied_packets, 1u);
    ASSERT_EQ(stats.aspect_rejected_packets, 0u);
    ASSERT_EQ(stats.aspect_drained_packets, 1u);
    ASSERT_EQ(stats.aspect_target, 0u);
    ASSERT_EQ(stats.aspect_record_epoch, 1u);
    ASSERT_EQ(stats.aspect_observed_sequence, 10u);
    ASSERT_EQ(stats.aspect_health, 0);
    ASSERT_EQ(stats.aspect_flags, 0u);
    ASSERT_EQ(stats.aspect_health_valid, 0u);

    ASSERT_EQ(break_aspect_set_i32(fixture.source, fixture.chaser, 7u, 100),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(test_accept_record(&fixture, fixture.chaser, BREAK_ASPECT_DIRTY, 2u,
                                   TEST_COMBAT_MASK, TEST_PACKET_CAPACITY, 11u,
                                   &result, &last_sequence));
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    test_expect_state(fixture.receiver, TEST_TARGET_ID, 2u, 11u, 100, 0u, 1u);
    core_app_remote_aspect_write_stats(fixture.receiver, &stats);
    ASSERT_EQ(stats.aspect_initializations, 1u);
    ASSERT_EQ(stats.aspect_applied_packets, 2u);
    ASSERT_EQ(stats.aspect_drained_packets, 2u);

    memset(&stats, 0xa5, sizeof(stats));
    before = stats;
    core_app_remote_aspect_write_stats(NULL, &stats);
    ASSERT_TRUE(memcmp(&stats, &before, offsetof(CoreAppRemoteStats,
                                                 aspect_initializations)) == 0);
    ASSERT_EQ(stats.aspect_initializations, 0u);
    ASSERT_EQ(stats.aspect_applied_packets, 0u);
    ASSERT_EQ(stats.aspect_rejected_packets, 0u);
    ASSERT_EQ(stats.aspect_drained_packets, 0u);
    ASSERT_EQ(stats.aspect_duplicate_fragments, 0u);
    ASSERT_EQ(stats.aspect_pending_bytes, 0u);
    ASSERT_EQ(stats.aspect_pending_completions, 0u);
    ASSERT_EQ(stats.aspect_target, 0u);
    ASSERT_EQ(stats.aspect_record_epoch, 0u);
    ASSERT_EQ(stats.aspect_observed_sequence, 0u);
    ASSERT_EQ(stats.aspect_health, 0);
    ASSERT_EQ(stats.aspect_flags, 0u);
    ASSERT_EQ(stats.aspect_health_valid, 0u);
    ASSERT_EQ(stats.aspect_source_identity, 0u);
    ASSERT_EQ(stats.aspect_target_identity, 0u);
    ASSERT_TRUE(memcmp((const u8 *)&stats + offsetof(CoreAppRemoteStats,
                                                     combat_health_sequence),
                       (const u8 *)&before + offsetof(CoreAppRemoteStats,
                                                      combat_health_sequence),
                       offsetof(CoreAppRemoteStats, aspect_source_identity) -
                           offsetof(CoreAppRemoteStats, combat_health_sequence)) == 0);
    ASSERT_EQ(stats.fire_requests_sent, before.fire_requests_sent);
    ASSERT_EQ(stats.fire_timeouts, before.fire_timeouts);
    ASSERT_EQ(stats.combat_aspect_convergences, before.combat_aspect_convergences);
    core_app_remote_aspect_write_stats(fixture.receiver, NULL);
    test_fixture_destroy(&fixture);
}

static BreakCombatEvent test_combat_event(BreakCombatEventKind kind, u64 id,
                                          u64 transaction, i32 health)
{
    BreakCombatEvent input;
    BreakCombatEvent decoded;
    u8 bytes[BREAK_COMBAT_EVENT_BYTES];
    memset(&input, 0, sizeof(input));
    input.kind = kind;
    input.level_generation = 1u;
    input.event_id = id;
    input.transaction = transaction;
    input.source = TEST_SOURCE_ID;
    input.target = TEST_TARGET_ID;
    input.weapon_id = 1u;
    input.health = health;
    input.hit_distance = 1.0f;
    if (break_combat_event_encode(&input, bytes, sizeof(bytes)) != BREAK_COMBAT_WIRE_OK ||
        break_combat_event_decode(bytes, sizeof(bytes), &decoded) != BREAK_COMBAT_WIRE_OK) {
        abort();
    }
    return decoded;
}

TEST(remote_combat_aspect_convergence_requires_newer_matching_valid_health)
{
    CoreAppRemoteCombatMirror mirror;
    CoreAppRemoteCombatMirror mirror_before;
    CoreAppRemoteCombatMirror original;
    CoreAppRemoteAspectState aspect = {TEST_TARGET_ID, 2u, 11u, 93, 0u, 1u, 0u, 0u};
    CoreAppRemoteAspectState aspect_before;
    BreakCombatEvent event = test_combat_event(BREAK_COMBAT_EVENT_DAMAGE, 1u, 1u, 93);
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, TEST_SOURCE_ID, TEST_TARGET_ID));
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    original = mirror;
    mirror_before = mirror;
    aspect_before = aspect;
    ASSERT_TRUE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 10u));
    ASSERT_TRUE(memcmp(&mirror, &mirror_before, sizeof(mirror)) == 0);
    ASSERT_TRUE(memcmp(&aspect, &aspect_before, sizeof(aspect)) == 0);

    ASSERT_FALSE(core_app_remote_combat_aspect_converged(NULL, &aspect, 10u));
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, NULL, 10u));
    aspect.observed_sequence = 10u;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 10u));
    aspect.observed_sequence = 9u;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 10u));
    aspect.observed_sequence = 0u;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 10u));
    aspect.observed_sequence = 11u;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 0u));
    aspect.health = 92;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 10u));
    aspect.health = 93;
    aspect.target++;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 10u));
    aspect.target--;
    aspect.flags = 2u;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 10u));
    aspect.flags = 1u;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 10u));
    aspect.flags = 0u;
    aspect.valid = 0u;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 10u));
    aspect.valid = 1u;
    mirror.target.valid = 0u;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 10u));
    mirror = original;

    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 2u), BREAK_RUNTIME_OK);
    aspect.health = 0;
    aspect.observed_sequence = 20u;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 10u));

    mirror = original;
    event = test_combat_event(BREAK_COMBAT_EVENT_DAMAGE, 2u, 2u, 0);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    event = test_combat_event(BREAK_COMBAT_EVENT_DEATH, 3u, 2u, 0);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    aspect.health = 0;
    aspect.flags = 1u;
    ASSERT_TRUE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 12u));
    aspect.flags = 0u;
    ASSERT_FALSE(core_app_remote_combat_aspect_converged(&mirror, &aspect, 12u));
}

TEST_MAIN_BEGIN()
    RUN_TEST(remote_aspect_open_applies_real_baseline_and_projects_stats);
    RUN_TEST(remote_aspect_identity_learning_mismatch_atomicity_and_invalidate);
    RUN_TEST(remote_aspect_identity_store_rejects_bra2_when_disabled);
    RUN_TEST(remote_aspect_open_rejects_bad_first_fragments_without_partial_receivers);
    RUN_TEST(remote_aspect_user_and_duplicate_fragments_do_not_move_target_projection);
    RUN_TEST(remote_aspect_missing_flags_and_control_records_invalidate_health);
    RUN_TEST(remote_aspect_bad_envelopes_are_invalid_and_preserve_projection);
    RUN_TEST(remote_aspect_rejected_bra1_records_are_atomic);
    RUN_TEST(remote_aspect_invalidate_preserves_highwater_and_allows_reprojection);
    RUN_TEST(remote_combat_aspect_convergence_requires_newer_matching_valid_health);
TEST_MAIN_END()
