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
    break_projectile_session_stats(NULL, &stats);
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
    RUN_TEST(destroy_rejects_nonowner_without_freeing);
TEST_MAIN_END()
