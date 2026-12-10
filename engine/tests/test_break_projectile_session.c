#include "test_framework.h"

#include <network/break_projectile_session.h>

#include <core/platform_thread.h>
#include <network/break_net_message.h>
#include <string.h>

typedef struct {
    BreakSessionManager *manager;
    BreakProjectileSession *session;
} Fixture;

static bool fixture_init(Fixture *fixture, u32 capacity, u64 level) {
    memset(fixture, 0, sizeof(*fixture));
    BreakSessionConfig manager_config = {0};
    fixture->manager = break_session_manager_create(&manager_config);
    BreakProjectileSessionConfig config = {capacity, level};
    fixture->session = break_projectile_session_create(&config);
    return fixture->manager && fixture->session &&
           break_projectile_session_attach(fixture->session, fixture->manager);
}

static bool authenticate(Fixture *fixture, BreakConnectionKey connection) {
    return break_session_manager_bind(fixture->manager, connection) &&
           break_session_manager_begin_auth(fixture->manager, connection) &&
           break_session_manager_auth_succeeded(fixture->manager, connection);
}

static bool open_authenticated(Fixture *fixture, BreakConnectionKey connection) {
    return authenticate(fixture, connection) &&
           break_projectile_session_open(fixture->session, connection);
}

static BreakProjectileReplicaEvent spawn_event(u64 event_id, u64 projectile_id, u64 level) {
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_SPAWN;
    event.event_id = event_id;
    event.projectile_id = projectile_id;
    event.level_generation = level;
    event.owner_id = 1u;
    event.host_id = 2u;
    event.weapon_id = 1u;
    event.initial_position = vec3(1.0f, 2.0f, 3.0f);
    event.initial_direction = vec3(0.0f, 0.0f, 2.0f);
    event.inherited_velocity = vec3(4.0f, 5.0f, 6.0f);
    return event;
}

static BreakProjectileReplicaEvent retire_event(u64 event_id, u64 projectile_id, u64 level) {
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_RETIRE;
    event.retirement = BREAK_PROJECTILE_RETIRE_IMPACT;
    event.event_id = event_id;
    event.projectile_id = projectile_id;
    event.level_generation = level;
    return event;
}

static bool deliver_wire(Fixture *fixture, BreakConnectionKey connection,
                         const u8 *bytes, usize size, u16 version, u32 sequence) {
    BreakNetEvent event;
    memset(&event, 0, sizeof(event));
    event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    event.connection_key = connection;
    event.message.message_id = BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA;
    event.message.protocol_version = version;
    event.message.sequence = sequence;
    event.message.data = (void *)bytes;
    event.message.size = size;
    return break_session_manager_apply_adapter_event(fixture->manager, &event);
}

static bool deliver_event(Fixture *fixture, BreakConnectionKey connection,
                          const BreakProjectileReplicaEvent *event, u32 sequence) {
    u8 bytes[BREAK_PROJECTILE_WIRE_BYTES];
    if (break_projectile_replica_encode(event, bytes, sizeof(bytes)) !=
        BREAK_PROJECTILE_WIRE_OK) return false;
    return deliver_wire(fixture, connection, bytes, sizeof(bytes),
                        BREAK_PROJECTILE_WIRE_VERSION, sequence);
}

static void fixture_destroy(Fixture *fixture) {
    break_session_manager_destroy(fixture->manager);
    ASSERT_EQ(break_projectile_session_destroy(fixture->session),
              BREAK_PROJECTILE_REPLICA_OK);
}

TEST(create_validates_arguments_and_exposes_empty_store) {
    ASSERT_TRUE(break_projectile_session_create(NULL) == NULL);
    BreakProjectileSessionConfig config = {0u, 7u};
    ASSERT_TRUE(break_projectile_session_create(&config) == NULL);
    config.capacity = 65u;
    ASSERT_TRUE(break_projectile_session_create(&config) == NULL);
    config.capacity = 1u;
    config.level_generation = 0u;
    ASSERT_TRUE(break_projectile_session_create(&config) == NULL);
    config.level_generation = 7u;
    BreakProjectileSession *session = break_projectile_session_create(&config);
    ASSERT_NOT_NULL(session);
    ASSERT_EQ(break_projectile_session_last_result(session), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(break_projectile_session_last_result(NULL), BREAK_PROJECTILE_REPLICA_INVALID);
    u32 count = 99u;
    ASSERT_EQ(break_projectile_replica_active_count(
                  break_projectile_session_store(session), &count),
              BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 0u);
    BreakProjectileSessionStats stats;
    break_projectile_session_stats(session, &stats);
    ASSERT_EQ(stats.spawned + stats.retired + stats.stale +
              stats.rejected + stats.overloaded, 0u);
    memset(&stats, 0xa5, sizeof(stats));
    break_projectile_session_stats(NULL, &stats);
    ASSERT_EQ(stats.spawned, 0u);
    ASSERT_EQ(stats.retired, 0u);
    ASSERT_EQ(stats.stale, 0u);
    ASSERT_EQ(stats.rejected, 0u);
    ASSERT_EQ(stats.overloaded, 0u);
    break_projectile_session_stats(session, NULL);
    ASSERT_EQ(break_projectile_session_destroy(session), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(break_projectile_session_destroy(NULL), BREAK_PROJECTILE_REPLICA_OK);
}

TEST(attach_open_close_require_single_authenticated_upstream) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init(&fixture, 1u, 7u));
    ASSERT_FALSE(break_projectile_session_attach(fixture.session, fixture.manager));
    ASSERT_FALSE(break_projectile_session_attach(fixture.session, NULL));
    ASSERT_FALSE(break_projectile_session_open(fixture.session, 0u));
    ASSERT_FALSE(break_projectile_session_open(fixture.session, 11u));
    ASSERT_TRUE(open_authenticated(&fixture, 11u));
    ASSERT_FALSE(break_projectile_session_open(fixture.session, 11u));
    ASSERT_FALSE(break_projectile_session_close(fixture.session, 12u));
    ASSERT_TRUE(break_projectile_session_close(fixture.session, 11u));
    ASSERT_FALSE(break_projectile_session_close(fixture.session, 11u));
    ASSERT_FALSE(break_projectile_session_open(fixture.session, 11u));
    fixture_destroy(&fixture);
}

TEST(rebaseline_forwards_to_real_store_without_touching_connection_stats) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init(&fixture, 1u, 7u));
    ASSERT_TRUE(open_authenticated(&fixture, 11u));
    ASSERT_FALSE(break_projectile_session_rebaseline(fixture.session, 7u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_REJECTED);
    ASSERT_FALSE(break_projectile_session_rebaseline(fixture.session, 0u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_TRUE(break_projectile_session_rebaseline(fixture.session, 8u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OK);
    BreakProjectileSessionStats stats;
    break_projectile_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.spawned + stats.retired + stats.stale +
              stats.rejected + stats.overloaded, 0u);
    fixture_destroy(&fixture);
}

static void assert_stats(const Fixture *fixture, u64 spawned, u64 retired, u64 stale,
                         u64 rejected, u64 overloaded) {
    BreakProjectileSessionStats stats;
    break_projectile_session_stats(fixture->session, &stats);
    ASSERT_EQ(stats.spawned, spawned);
    ASSERT_EQ(stats.retired, retired);
    ASSERT_EQ(stats.stale, stale);
    ASSERT_EQ(stats.rejected, rejected);
    ASSERT_EQ(stats.overloaded, overloaded);
}

static void assert_count(const Fixture *fixture, u32 expected) {
    u32 count = 99u;
    ASSERT_EQ(break_projectile_replica_active_count(
                  break_projectile_session_store(fixture->session), &count),
              BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, expected);
}

static void assert_spawn_fields(const BreakProjectileReplicaEvent *event,
                                u64 event_id, u64 projectile_id, u64 level) {
    ASSERT_EQ(event->kind, BREAK_PROJECTILE_REPLICA_SPAWN);
    ASSERT_EQ(event->retirement, BREAK_PROJECTILE_RETIRE_NONE);
    ASSERT_EQ(event->flags, 0u);
    ASSERT_EQ(event->event_id, event_id);
    ASSERT_EQ(event->projectile_id, projectile_id);
    ASSERT_EQ(event->level_generation, level);
    ASSERT_EQ(event->owner_id, 1u);
    ASSERT_EQ(event->host_id, 2u);
    ASSERT_EQ(event->weapon_id, 1u);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_FLOAT_EQ(event->initial_position.e[i], (f32)(i + 1u), 0.0f);
        ASSERT_FLOAT_EQ(event->initial_direction.e[i], i == 2u ? 2.0f : 0.0f, 0.0f);
        ASSERT_FLOAT_EQ(event->inherited_velocity.e[i], (f32)(i + 4u), 0.0f);
    }
}

TEST(canonical_spawn_and_retire_reach_owned_store) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init(&fixture, 2u, 7u));
    ASSERT_TRUE(open_authenticated(&fixture, 11u));
    BreakProjectileReplicaEvent spawn = spawn_event(41u, 2u, 7u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &spawn, 1u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&fixture, 1u, 0u, 0u, 0u, 0u);
    assert_count(&fixture, 1u);
    BreakProjectileReplicaEvent fetched;
    memset(&fetched, 0xa5, sizeof(fetched));
    ASSERT_EQ(break_projectile_replica_get(
                  break_projectile_session_store(fixture.session), 2u, &fetched),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_spawn_fields(&fetched, 41u, 2u, 7u);
    ASSERT_TRUE(memcmp(&fetched, &spawn, sizeof(spawn)) == 0);

    BreakProjectileReplicaEvent retire = retire_event(42u, 2u, 7u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &retire, 2u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&fixture, 1u, 1u, 0u, 0u, 0u);
    assert_count(&fixture, 0u);
    memset(&fetched, 0xa5, sizeof(fetched));
    BreakProjectileReplicaEvent before = fetched;
    ASSERT_EQ(break_projectile_replica_get(
                  break_projectile_session_store(fixture.session), 2u, &fetched),
              BREAK_PROJECTILE_REPLICA_STALE);
    ASSERT_TRUE(memcmp(&fetched, &before, sizeof(fetched)) == 0);
    fixture_destroy(&fixture);
}

TEST(wrong_connection_and_closed_upstream_cannot_mutate_store) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init(&fixture, 2u, 7u));
    ASSERT_TRUE(open_authenticated(&fixture, 11u));
    ASSERT_TRUE(authenticate(&fixture, 12u));
    BreakProjectileReplicaEvent spawn = spawn_event(41u, 2u, 7u);
    ASSERT_FALSE(deliver_event(&fixture, 12u, &spawn, 1u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_REJECTED);
    assert_stats(&fixture, 0u, 0u, 0u, 1u, 0u);
    assert_count(&fixture, 0u);
    ASSERT_EQ(break_session_manager_state(fixture.manager, 12u),
              BREAK_SESSION_AUTHENTICATED);

    ASSERT_TRUE(deliver_event(&fixture, 11u, &spawn, 1u));
    ASSERT_TRUE(break_projectile_session_close(fixture.session, 11u));
    assert_count(&fixture, 1u);
    ASSERT_FALSE(deliver_event(&fixture, 11u, &spawn, 2u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_REJECTED);
    assert_stats(&fixture, 1u, 0u, 0u, 2u, 0u);
    assert_count(&fixture, 1u);
    BreakProjectileReplicaEvent fetched;
    memset(&fetched, 0xa5, sizeof(fetched));
    ASSERT_EQ(break_projectile_replica_get(
                  break_projectile_session_store(fixture.session), 2u, &fetched),
              BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_TRUE(memcmp(&fetched, &spawn, sizeof(spawn)) == 0);
    ASSERT_FALSE(break_projectile_session_open(fixture.session, 11u));
    fixture_destroy(&fixture);
}

static void assert_missing_projectile(const Fixture *fixture, u64 projectile_id) {
    BreakProjectileReplicaEvent output;
    memset(&output, 0xa5, sizeof(output));
    BreakProjectileReplicaEvent before = output;
    ASSERT_EQ(break_projectile_replica_get(
                  break_projectile_session_store(fixture->session), projectile_id, &output),
              BREAK_PROJECTILE_REPLICA_STALE);
    ASSERT_TRUE(memcmp(&output, &before, sizeof(output)) == 0);
}

TEST(duplicate_and_stale_events_are_idempotent_without_new_state) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init(&fixture, 2u, 7u));
    ASSERT_TRUE(open_authenticated(&fixture, 11u));
    BreakProjectileReplicaEvent spawn = spawn_event(1u, 1u, 7u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &spawn, 1u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&fixture, 1u, 0u, 0u, 0u, 0u);
    assert_count(&fixture, 1u);

    ASSERT_TRUE(deliver_event(&fixture, 11u, &spawn, 1u));
    ASSERT_EQ(break_session_manager_last_result(fixture.manager), BREAK_SESSION_APPLY_OK);
    assert_stats(&fixture, 1u, 0u, 0u, 0u, 0u);
    assert_count(&fixture, 1u);

    ASSERT_TRUE(deliver_event(&fixture, 11u, &spawn, 2u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_STALE);
    assert_stats(&fixture, 1u, 0u, 1u, 0u, 0u);
    assert_count(&fixture, 1u);

    BreakProjectileReplicaEvent reused_event = spawn_event(1u, 2u, 7u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &reused_event, 3u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_STALE);
    assert_stats(&fixture, 1u, 0u, 2u, 0u, 0u);
    assert_count(&fixture, 1u);
    assert_missing_projectile(&fixture, 2u);
    BreakProjectileReplicaEvent fetched;
    memset(&fetched, 0xa5, sizeof(fetched));
    ASSERT_EQ(break_projectile_replica_get(
                  break_projectile_session_store(fixture.session), 1u, &fetched),
              BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_TRUE(memcmp(&fetched, &spawn, sizeof(spawn)) == 0);

    BreakProjectileReplicaEvent retire = retire_event(2u, 1u, 7u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &retire, 4u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&fixture, 1u, 1u, 2u, 0u, 0u);
    assert_count(&fixture, 0u);
    assert_missing_projectile(&fixture, 1u);

    BreakProjectileReplicaEvent unknown_retire = retire_event(3u, 99u, 7u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &unknown_retire, 5u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_STALE);
    assert_stats(&fixture, 1u, 1u, 3u, 0u, 0u);
    assert_count(&fixture, 0u);

    ASSERT_TRUE(deliver_event(&fixture, 11u, &retire, 6u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_STALE);
    assert_stats(&fixture, 1u, 1u, 4u, 0u, 0u);
    assert_count(&fixture, 0u);

    BreakProjectileReplicaEvent respawn = spawn_event(4u, 1u, 7u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &respawn, 7u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_STALE);
    assert_stats(&fixture, 1u, 1u, 5u, 0u, 0u);
    assert_count(&fixture, 0u);
    assert_missing_projectile(&fixture, 1u);
    fixture_destroy(&fixture);
}

static void assert_codec_rejected(Fixture *fixture, const u8 *bytes, usize size,
                                  u32 sequence, u64 rejected) {
    ASSERT_FALSE(deliver_wire(fixture, 11u, bytes, size,
                              BREAK_PROJECTILE_WIRE_VERSION, sequence));
    ASSERT_EQ(break_projectile_session_last_result(fixture->session),
              BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_EQ(break_session_manager_last_result(fixture->manager),
              BREAK_SESSION_APPLY_HANDLER_FAILED);
    ASSERT_EQ(break_session_manager_state(fixture->manager, 11u),
              BREAK_SESSION_AUTHENTICATED);
    assert_stats(fixture, 0u, 0u, 0u, rejected, 0u);
    assert_count(fixture, 0u);
}

static void set_u32(u8 *bytes, usize offset, u32 value) {
    for (u32 i = 0u; i < 4u; ++i) bytes[offset + i] = (u8)(value >> (8u * i));
}

TEST(malformed_payloads_fail_at_codec_without_mutating_store) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init(&fixture, 2u, 7u));
    ASSERT_TRUE(open_authenticated(&fixture, 11u));
    BreakProjectileReplicaEvent spawn = spawn_event(1u, 1u, 7u);
    u8 golden[BREAK_PROJECTILE_WIRE_BYTES];
    ASSERT_EQ(break_projectile_replica_encode(&spawn, golden, sizeof(golden)),
              BREAK_PROJECTILE_WIRE_OK);
    u32 sequence = 0u;
    u64 rejected = 0u;
    for (usize size = 0u; size < BREAK_PROJECTILE_WIRE_BYTES; ++size) {
        assert_codec_rejected(&fixture, golden, size, ++sequence, ++rejected);
    }

    u8 invalid[BREAK_PROJECTILE_WIRE_BYTES];
    memcpy(invalid, golden, sizeof(invalid));
    invalid[0] ^= 1u;
    ASSERT_EQ(invalid[BREAK_PROJECTILE_WIRE_BYTES - 1u],
              golden[BREAK_PROJECTILE_WIRE_BYTES - 1u]);
    assert_codec_rejected(&fixture, invalid, sizeof(invalid), ++sequence, ++rejected);

    memcpy(invalid, golden, sizeof(invalid));
    invalid[4] = BREAK_PROJECTILE_WIRE_VERSION + 1u;
    ASSERT_EQ(invalid[BREAK_PROJECTILE_WIRE_BYTES - 1u],
              golden[BREAK_PROJECTILE_WIRE_BYTES - 1u]);
    assert_codec_rejected(&fixture, invalid, sizeof(invalid), ++sequence, ++rejected);

    memcpy(invalid, golden, sizeof(invalid));
    invalid[5] = 0xffu;
    ASSERT_EQ(invalid[BREAK_PROJECTILE_WIRE_BYTES - 1u],
              golden[BREAK_PROJECTILE_WIRE_BYTES - 1u]);
    assert_codec_rejected(&fixture, invalid, sizeof(invalid), ++sequence, ++rejected);

    memcpy(invalid, golden, sizeof(invalid));
    invalid[7] = 1u;
    ASSERT_EQ(invalid[BREAK_PROJECTILE_WIRE_BYTES - 1u],
              golden[BREAK_PROJECTILE_WIRE_BYTES - 1u]);
    assert_codec_rejected(&fixture, invalid, sizeof(invalid), ++sequence, ++rejected);

    memcpy(invalid, golden, sizeof(invalid));
    set_u32(invalid, 52u, 0x7fc00000u);
    assert_codec_rejected(&fixture, invalid, sizeof(invalid), ++sequence, ++rejected);

    memcpy(invalid, golden, sizeof(invalid));
    memset(invalid + 64u, 0, 12u);
    assert_codec_rejected(&fixture, invalid, sizeof(invalid), ++sequence, ++rejected);

    BreakProjectileReplicaEvent retire = retire_event(1u, 1u, 7u);
    ASSERT_EQ(break_projectile_replica_encode(&retire, invalid, sizeof(invalid)),
              BREAK_PROJECTILE_WIRE_OK);
    invalid[36] = 1u;
    assert_codec_rejected(&fixture, invalid, sizeof(invalid), ++sequence, ++rejected);
    ASSERT_EQ(rejected, 95u);
    fixture_destroy(&fixture);
}

TEST(over_limit_and_wrong_envelope_version_stop_before_receiver) {
    BreakProjectileReplicaEvent spawn = spawn_event(1u, 1u, 7u);
    u8 golden[BREAK_PROJECTILE_WIRE_BYTES];
    ASSERT_EQ(break_projectile_replica_encode(&spawn, golden, sizeof(golden)),
              BREAK_PROJECTILE_WIRE_OK);

    Fixture over_limit;
    ASSERT_TRUE(fixture_init(&over_limit, 1u, 7u));
    ASSERT_TRUE(open_authenticated(&over_limit, 11u));
    u8 trailing[BREAK_PROJECTILE_WIRE_BYTES + 1u];
    memcpy(trailing, golden, BREAK_PROJECTILE_WIRE_BYTES);
    trailing[BREAK_PROJECTILE_WIRE_BYTES] = 0u;
    ASSERT_FALSE(deliver_wire(&over_limit, 11u, trailing, sizeof(trailing),
                              BREAK_PROJECTILE_WIRE_VERSION, 1u));
    ASSERT_EQ(break_session_manager_last_result(over_limit.manager),
              BREAK_SESSION_APPLY_INVALID);
    ASSERT_EQ(break_session_manager_state(over_limit.manager, 11u), BREAK_SESSION_CLOSING);
    ASSERT_EQ(break_projectile_session_last_result(over_limit.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&over_limit, 0u, 0u, 0u, 0u, 0u);
    assert_count(&over_limit, 0u);
    fixture_destroy(&over_limit);

    Fixture wrong_version;
    ASSERT_TRUE(fixture_init(&wrong_version, 1u, 7u));
    ASSERT_TRUE(open_authenticated(&wrong_version, 11u));
    ASSERT_FALSE(deliver_wire(&wrong_version, 11u, golden, sizeof(golden), 2u, 1u));
    ASSERT_EQ(break_session_manager_last_result(wrong_version.manager),
              BREAK_SESSION_APPLY_INVALID);
    ASSERT_EQ(break_session_manager_state(wrong_version.manager, 11u), BREAK_SESSION_CLOSING);
    ASSERT_EQ(break_projectile_session_last_result(wrong_version.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&wrong_version, 0u, 0u, 0u, 0u, 0u);
    assert_count(&wrong_version, 0u);
    fixture_destroy(&wrong_version);

    Fixture wrong_phase;
    ASSERT_TRUE(fixture_init(&wrong_phase, 1u, 7u));
    ASSERT_TRUE(break_session_manager_bind(wrong_phase.manager, 11u));
    ASSERT_FALSE(deliver_wire(&wrong_phase, 11u, golden, sizeof(golden),
                              BREAK_PROJECTILE_WIRE_VERSION, 1u));
    ASSERT_EQ(break_session_manager_last_result(wrong_phase.manager),
              BREAK_SESSION_APPLY_PHASE_REJECTED);
    ASSERT_EQ(break_session_manager_state(wrong_phase.manager, 11u), BREAK_SESSION_NEW);
    ASSERT_EQ(break_projectile_session_last_result(wrong_phase.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&wrong_phase, 0u, 0u, 0u, 0u, 0u);
    assert_count(&wrong_phase, 0u);
    fixture_destroy(&wrong_phase);
}

static void assert_stored_spawn(const Fixture *fixture,
                                const BreakProjectileReplicaEvent *expected) {
    BreakProjectileReplicaEvent fetched;
    memset(&fetched, 0xa5, sizeof(fetched));
    ASSERT_EQ(break_projectile_replica_get(
                  break_projectile_session_store(fixture->session),
                  expected->projectile_id, &fetched),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_spawn_fields(&fetched, expected->event_id, expected->projectile_id,
                        expected->level_generation);
    ASSERT_TRUE(memcmp(&fetched, expected, sizeof(fetched)) == 0);
}

TEST(overload_rebaseline_and_generation_replay_preserve_store) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init(&fixture, 1u, 7u));
    ASSERT_TRUE(open_authenticated(&fixture, 11u));
    BreakProjectileReplicaEvent first = spawn_event(1u, 1u, 7u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &first, 1u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&fixture, 1u, 0u, 0u, 0u, 0u);
    assert_count(&fixture, 1u);
    assert_stored_spawn(&fixture, &first);

    BreakProjectileReplicaEvent second = spawn_event(2u, 2u, 7u);
    ASSERT_FALSE(deliver_event(&fixture, 11u, &second, 2u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OVERLOAD);
    assert_stats(&fixture, 1u, 0u, 0u, 0u, 1u);
    assert_count(&fixture, 1u);
    assert_stored_spawn(&fixture, &first);
    assert_missing_projectile(&fixture, 2u);

    BreakProjectileReplicaEvent retire = retire_event(3u, 1u, 7u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &retire, 3u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&fixture, 1u, 1u, 0u, 0u, 1u);
    assert_count(&fixture, 0u);
    assert_missing_projectile(&fixture, 1u);

    BreakProjectileReplicaEvent third = spawn_event(4u, 3u, 7u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &third, 4u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&fixture, 2u, 1u, 0u, 0u, 1u);
    assert_count(&fixture, 1u);
    assert_stored_spawn(&fixture, &third);

    ASSERT_FALSE(break_projectile_session_rebaseline(fixture.session, 7u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_REJECTED);
    assert_stats(&fixture, 2u, 1u, 0u, 0u, 1u);
    assert_count(&fixture, 1u);
    assert_stored_spawn(&fixture, &third);

    ASSERT_FALSE(break_projectile_session_rebaseline(fixture.session, 0u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_INVALID);
    assert_stats(&fixture, 2u, 1u, 0u, 0u, 1u);
    assert_count(&fixture, 1u);
    assert_stored_spawn(&fixture, &third);

    ASSERT_TRUE(break_projectile_session_rebaseline(fixture.session, 8u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&fixture, 2u, 1u, 0u, 0u, 1u);
    assert_count(&fixture, 0u);
    assert_missing_projectile(&fixture, 3u);

    BreakProjectileReplicaEvent replayed_new_generation = spawn_event(1u, 1u, 8u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &replayed_new_generation, 5u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_STALE);
    assert_stats(&fixture, 2u, 1u, 1u, 0u, 1u);
    assert_count(&fixture, 0u);
    assert_missing_projectile(&fixture, 1u);

    BreakProjectileReplicaEvent new_generation = spawn_event(5u, 1u, 8u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &new_generation, 6u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OK);
    assert_stats(&fixture, 3u, 1u, 1u, 0u, 1u);
    assert_count(&fixture, 1u);
    assert_stored_spawn(&fixture, &new_generation);

    BreakProjectileReplicaEvent old_generation = spawn_event(6u, 2u, 7u);
    ASSERT_TRUE(deliver_event(&fixture, 11u, &old_generation, 7u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_STALE);
    assert_stats(&fixture, 3u, 1u, 2u, 0u, 1u);
    assert_count(&fixture, 1u);
    assert_stored_spawn(&fixture, &new_generation);
    assert_missing_projectile(&fixture, 2u);
    fixture_destroy(&fixture);
}

typedef struct {
    BreakProjectileSession *session;
    BreakProjectileReplicaResult result;
} DestroyProbe;

static PLATFORM_THREAD_RET destroy_off_thread(PLATFORM_THREAD_ARG arg) {
    DestroyProbe *probe = (DestroyProbe *)arg;
    probe->result = break_projectile_session_destroy(probe->session);
    return PLATFORM_THREAD_RETURN;
}

TEST(destroy_rejects_nonowner_without_freeing) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init(&fixture, 1u, 7u));
    DestroyProbe probe;
    memset(&probe, 0, sizeof(probe));
    probe.session = fixture.session;
    PlatformThread thread;
    ASSERT_TRUE(platform_thread_create(&thread, destroy_off_thread, &probe));
    platform_thread_join(thread);
    ASSERT_EQ(probe.result, BREAK_PROJECTILE_REPLICA_REJECTED);
    u32 count = 99u;
    ASSERT_EQ(break_projectile_replica_active_count(
                  break_projectile_session_store(fixture.session), &count),
              BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 0u);
    fixture_destroy(&fixture);
}

TEST_MAIN_BEGIN()
    RUN_TEST(create_validates_arguments_and_exposes_empty_store);
    RUN_TEST(attach_open_close_require_single_authenticated_upstream);
    RUN_TEST(rebaseline_forwards_to_real_store_without_touching_connection_stats);
    RUN_TEST(canonical_spawn_and_retire_reach_owned_store);
    RUN_TEST(wrong_connection_and_closed_upstream_cannot_mutate_store);
    RUN_TEST(duplicate_and_stale_events_are_idempotent_without_new_state);
    RUN_TEST(malformed_payloads_fail_at_codec_without_mutating_store);
    RUN_TEST(over_limit_and_wrong_envelope_version_stop_before_receiver);
    RUN_TEST(overload_rebaseline_and_generation_replay_preserve_store);
    RUN_TEST(destroy_rejects_nonowner_without_freeing);
TEST_MAIN_END()
