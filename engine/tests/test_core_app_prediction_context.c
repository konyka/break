#include "test_framework.h"
#include "core_app_prediction_context.h"

#include <string.h>

#define RECORD_CONNECTIONS 2u
#define RECORD_ACCEPTED 16u

typedef struct {
    u64 keys[RECORD_CONNECTIONS];
    u64 next_tick[RECORD_CONNECTIONS];
    bool ready[RECORD_CONNECTIONS];
    CoreAppPredictionContextSendResult send_result[RECORD_CONNECTIONS];
    u32 attempts[RECORD_CONNECTIONS];
    usize attempt_size[RECORD_CONNECTIONS];
    u8 attempt_bytes[RECORD_CONNECTIONS][PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    u32 accepted_for_key[RECORD_CONNECTIONS];
    u32 accepted_count;
    usize accepted_size[RECORD_ACCEPTED];
    u8 accepted_bytes[RECORD_ACCEPTED][PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
} Recording;

static int recording_slot(const Recording *recording, u64 key) {
    for (u32 i = 0u; i < RECORD_CONNECTIONS; ++i) {
        if (recording->keys[i] == key) return (int)i;
    }
    return -1;
}

static CoreAppPredictionContextSendResult recording_send(void *user, u64 key,
                                                          const u8 *data, usize size) {
    Recording *recording = (Recording *)user;
    int slot = recording_slot(recording, key);
    if (slot < 0 || size > PHYSICS_REPLAY_CONTEXT_MAX_BYTES) {
        return CORE_APP_PREDICTION_CONTEXT_SEND_INVALID;
    }
    recording->attempts[slot]++;
    recording->attempt_size[slot] = size;
    memcpy(recording->attempt_bytes[slot], data, size);
    if (recording->send_result[slot] != CORE_APP_PREDICTION_CONTEXT_SEND_ACCEPTED) {
        return recording->send_result[slot];
    }
    if (recording->accepted_count >= RECORD_ACCEPTED) return CORE_APP_PREDICTION_CONTEXT_SEND_OVERLOAD;
    usize index = recording->accepted_count++;
    recording->accepted_size[index] = size;
    memcpy(recording->accepted_bytes[index], data, size);
    recording->accepted_for_key[slot]++;
    return CORE_APP_PREDICTION_CONTEXT_SEND_ACCEPTED;
}

static bool recording_next_tick(void *user, u64 key, u64 *out) {
    Recording *recording = (Recording *)user;
    int slot = recording_slot(recording, key);
    if (slot < 0 || !out) return false;
    *out = recording->next_tick[slot];
    return true;
}

static bool recording_ready(void *user, u64 key) {
    Recording *recording = (Recording *)user;
    int slot = recording_slot(recording, key);
    return slot >= 0 && recording->ready[slot];
}

static void recording_init(Recording *recording) {
    memset(recording, 0, sizeof(*recording));
    recording->keys[0] = 11u;
    recording->keys[1] = 22u;
    recording->next_tick[0] = 4u;
    recording->next_tick[1] = 9u;
    recording->ready[0] = true;
    recording->ready[1] = true;
}

static CoreAppPredictionContextDriver *recording_driver(Recording *recording) {
    CoreAppPredictionContextDriverConfig config;
    memset(&config, 0, sizeof(config));
    config.max_connections = RECORD_CONNECTIONS;
    config.user = recording;
    config.send = recording_send;
    config.next_input_tick = recording_next_tick;
    config.ready = recording_ready;
    return core_app_prediction_context_driver_create(&config);
}

static PhysicsWorld *recording_world(u32 capacity) {
    PhysicsWorld *world = physics_world_create(capacity);
    if (!world) return NULL;
    PhysicsBodyHandle ground = physics_body_create(world, vec3(0,-1,0), vec3(16,1,16),
                                                    0.0f, true, 0u);
    if (!physics_body_handle_is_valid(ground)) {
        physics_world_destroy(world);
        return NULL;
    }
    return world;
}

static void accepted_frame(const Recording *recording, u32 index,
                           PhysicsReplayContextFrame *out) {
    ASSERT_TRUE(index < recording->accepted_count);
    ASSERT_TRUE(physics_replay_context_decode(recording->accepted_bytes[index],
                                               recording->accepted_size[index], out));
}

TEST(driver_uses_per_connection_ticks_and_real_content_revisions) {
    Recording recording;
    recording_init(&recording);
    CoreAppPredictionContextDriver *driver = recording_driver(&recording);
    ASSERT_NOT_NULL(driver);
    ASSERT_TRUE(core_app_prediction_context_driver_open(driver, 11u));
    ASSERT_TRUE(core_app_prediction_context_driver_open(driver, 22u));
    PhysicsWorld *world = recording_world(2u);
    ASSERT_NOT_NULL(world);
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    ASSERT_EQ(recording.accepted_count, 2u);
    PhysicsReplayContextFrame first;
    PhysicsReplayContextFrame second;
    accepted_frame(&recording, 0u, &first);
    accepted_frame(&recording, 1u, &second);
    ASSERT_EQ(first.header.effective_input_tick, 4u);
    ASSERT_EQ(second.header.effective_input_tick, 9u);
    ASSERT_EQ(first.header.revision, 1u);
    ASSERT_EQ(second.header.revision, 1u);
    ASSERT_EQ(first.header.content_fingerprint, second.header.content_fingerprint);
    ASSERT_EQ(first.header.body_count, 1u);
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    ASSERT_EQ(recording.accepted_count, 2u);

    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create(world, vec3(2.5f,1,1.5f), vec3(1.5f,1,0.5f), 0.0f, true, 0u)));
    recording.next_tick[0] = 100u;
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    ASSERT_EQ(recording.accepted_count, 4u);
    accepted_frame(&recording, 2u, &first);
    accepted_frame(&recording, 3u, &second);
    ASSERT_EQ(first.header.revision, 2u);
    ASSERT_EQ(second.header.revision, 2u);
    ASSERT_EQ(first.header.effective_input_tick, 100u);
    ASSERT_EQ(second.header.effective_input_tick, 9u);
    ASSERT_EQ(first.header.body_count, 2u);
    CoreAppPredictionContextDriverStats stats;
    core_app_prediction_context_driver_stats(driver, &stats);
    ASSERT_EQ(stats.published, 2u);
    ASSERT_EQ(stats.sent, 4u);
    ASSERT_EQ(stats.pending, 0u);
    ASSERT_EQ(stats.send_failed, 0u);
    core_app_prediction_context_driver_destroy(driver);
    physics_world_destroy(world);
}

TEST(driver_overload_preserves_pending_bytes_across_input_progress) {
    Recording recording;
    recording_init(&recording);
    CoreAppPredictionContextDriver *driver = recording_driver(&recording);
    ASSERT_NOT_NULL(driver);
    ASSERT_TRUE(core_app_prediction_context_driver_open(driver, 11u));
    ASSERT_TRUE(core_app_prediction_context_driver_open(driver, 22u));
    PhysicsWorld *world = recording_world(2u);
    ASSERT_NOT_NULL(world);
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create(world, vec3(2.5f,1,1.5f), vec3(1.5f,1,0.5f), 0.0f, true, 0u)));
    recording.send_result[0] = CORE_APP_PREDICTION_CONTEXT_SEND_OVERLOAD;
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    ASSERT_EQ(recording.accepted_count, 3u);
    ASSERT_EQ(recording.accepted_for_key[0], 1u);
    ASSERT_EQ(recording.accepted_for_key[1], 2u);
    u8 pending[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    memcpy(pending, recording.attempt_bytes[0], recording.attempt_size[0]);
    usize pending_size = recording.attempt_size[0];
    recording.next_tick[0] = 500u;
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    ASSERT_EQ(recording.attempt_size[0], pending_size);
    ASSERT_TRUE(memcmp(recording.attempt_bytes[0], pending, pending_size) == 0);
    CoreAppPredictionContextDriverStats stats;
    core_app_prediction_context_driver_stats(driver, &stats);
    ASSERT_EQ(stats.pending, 1u);
    ASSERT_EQ(stats.send_failed, 2u);
    recording.send_result[0] = CORE_APP_PREDICTION_CONTEXT_SEND_ACCEPTED;
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    ASSERT_EQ(recording.accepted_for_key[0], 2u);
    PhysicsReplayContextFrame frame;
    accepted_frame(&recording, recording.accepted_count - 1u, &frame);
    ASSERT_EQ(frame.header.revision, 2u);
    ASSERT_EQ(frame.header.effective_input_tick, 4u);
    core_app_prediction_context_driver_stats(driver, &stats);
    ASSERT_EQ(stats.pending, 0u);
    core_app_prediction_context_driver_destroy(driver);
    physics_world_destroy(world);
}

TEST(driver_close_reopen_and_level_reset_clear_pending) {
    Recording recording;
    recording_init(&recording);
    CoreAppPredictionContextDriver *driver = recording_driver(&recording);
    ASSERT_NOT_NULL(driver);
    ASSERT_TRUE(core_app_prediction_context_driver_open(driver, 11u));
    ASSERT_TRUE(core_app_prediction_context_driver_open(driver, 22u));
    PhysicsWorld *world = recording_world(2u);
    ASSERT_NOT_NULL(world);
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create(world, vec3(2.5f,1,1.5f), vec3(1.5f,1,0.5f), 0.0f, true, 0u)));
    recording.send_result[0] = CORE_APP_PREDICTION_CONTEXT_SEND_OVERLOAD;
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    core_app_prediction_context_driver_close(driver, 11u);
    ASSERT_TRUE(core_app_prediction_context_driver_open(driver, 11u));
    recording.send_result[0] = CORE_APP_PREDICTION_CONTEXT_SEND_ACCEPTED;
    recording.next_tick[0] = 40u;
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    PhysicsReplayContextFrame frame;
    accepted_frame(&recording, recording.accepted_count - 1u, &frame);
    ASSERT_EQ(frame.header.revision, 2u);
    ASSERT_EQ(frame.header.effective_input_tick, 40u);

    recording.send_result[0] = CORE_APP_PREDICTION_CONTEXT_SEND_OVERLOAD;
    world->bodies[1].position.e[0] += 1.0f;
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    core_app_prediction_context_driver_reset(driver, 2u);
    recording.send_result[0] = CORE_APP_PREDICTION_CONTEXT_SEND_ACCEPTED;
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 2u));
    accepted_frame(&recording, recording.accepted_count - 2u, &frame);
    ASSERT_EQ(frame.header.level_generation, 2u);
    ASSERT_EQ(frame.header.revision, 1u);
    ASSERT_EQ(frame.header.effective_input_tick, 40u);
    core_app_prediction_context_driver_destroy(driver);
    physics_world_destroy(world);
}

TEST(driver_validates_capacity_and_revision_overflow) {
    Recording recording;
    recording_init(&recording);
    ASSERT_TRUE(core_app_prediction_context_driver_create(NULL) == NULL);
    CoreAppPredictionContextDriverConfig config;
    memset(&config, 0, sizeof(config));
    config.max_connections = 1u;
    config.user = &recording;
    config.send = recording_send;
    config.next_input_tick = recording_next_tick;
    config.ready = recording_ready;
    CoreAppPredictionContextDriver *driver = core_app_prediction_context_driver_create(&config);
    ASSERT_NOT_NULL(driver);
    ASSERT_FALSE(core_app_prediction_context_driver_open(driver, 0u));
    ASSERT_TRUE(core_app_prediction_context_driver_open(driver, 11u));
    ASSERT_FALSE(core_app_prediction_context_driver_open(driver, 11u));
    ASSERT_FALSE(core_app_prediction_context_driver_open(driver, 22u));
    core_app_prediction_context_driver_close(driver, 11u);
    ASSERT_TRUE(core_app_prediction_context_driver_open(driver, 22u));
    core_app_prediction_context_driver_destroy(driver);
    u64 next = 77u;
    ASSERT_TRUE(core_app_prediction_context_next_revision(1u, &next));
    ASSERT_EQ(next, 2u);
    ASSERT_FALSE(core_app_prediction_context_next_revision(UINT64_MAX, &next));
    ASSERT_EQ(next, 2u);
    ASSERT_FALSE(core_app_prediction_context_next_revision(1u, NULL));
    core_app_prediction_context_driver_destroy(NULL);
}

TEST(driver_does_not_publish_to_unready_connections) {
    Recording recording;
    recording_init(&recording);
    recording.ready[1] = false;
    CoreAppPredictionContextDriver *driver = recording_driver(&recording);
    ASSERT_NOT_NULL(driver);
    ASSERT_TRUE(core_app_prediction_context_driver_open(driver, 11u));
    ASSERT_TRUE(core_app_prediction_context_driver_open(driver, 22u));
    PhysicsWorld *world = recording_world(1u);
    ASSERT_NOT_NULL(world);
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    ASSERT_EQ(recording.accepted_for_key[0], 1u);
    ASSERT_EQ(recording.accepted_for_key[1], 0u);
    recording.ready[1] = true;
    ASSERT_TRUE(core_app_prediction_context_driver_publish(driver, world, 1u));
    ASSERT_EQ(recording.accepted_for_key[1], 1u);
    core_app_prediction_context_driver_destroy(driver);
    physics_world_destroy(world);
}

TEST_MAIN_BEGIN()
    RUN_TEST(driver_uses_per_connection_ticks_and_real_content_revisions);
    RUN_TEST(driver_overload_preserves_pending_bytes_across_input_progress);
    RUN_TEST(driver_close_reopen_and_level_reset_clear_pending);
    RUN_TEST(driver_validates_capacity_and_revision_overflow);
    RUN_TEST(driver_does_not_publish_to_unready_connections);
TEST_MAIN_END()
