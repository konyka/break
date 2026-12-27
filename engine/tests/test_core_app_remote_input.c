#include "test_framework.h"
#include "core_app_remote_input.h"
#include "core_app_actions.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

static CoreAppSnapshot snapshot_two_actors(u64 level, u64 frame) {
    CoreAppSnapshot snapshot;
    memset(&snapshot, 0, sizeof(snapshot));
    snapshot.schema_hash = core_app_snapshot_schema_hash();
    snapshot.frame_id = frame;
    snapshot.level_generation = level;
    snapshot.entity_count = 2u;
    snapshot.entities[0] = (CoreAppSnapshotEntity){2u, 1u, 0.0f, 1.0f, 0.0f, 1u};
    snapshot.entities[1] = (CoreAppSnapshotEntity){3u, 1u, 0.0f, 1.0f, 4.0f, 2u};
    return snapshot;
}

static BreakCombatEvent shot_event(u64 id, u64 level, u64 transaction) {
    BreakCombatEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_COMBAT_EVENT_SHOT;
    event.event_id = id;
    event.level_generation = level;
    event.transaction = transaction;
    event.source = 4294967297u;
    event.weapon_id = 1u;
    return event;
}

static bool request_is_zero(const BreakCombatFireRequest *request) {
    BreakCombatFireRequest zero;
    memset(&zero, 0, sizeof(zero));
    return memcmp(request, &zero, sizeof(zero)) == 0;
}

static bool write_text(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    usize length = strlen(text);
    bool ok = file != NULL;
    if (ok) ok = fwrite(text, 1u, length, file) == length;
    if (file && fclose(file) != 0) ok = false;
    return ok;
}

TEST(mouse_edge_prepare_send_and_exact_shot_ack) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario", NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatFireRequest request;
    bool ready = true;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 0u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 1u);
    ASSERT_EQ(request.level_generation, 1u);
    ASSERT_EQ(request.view_tick, 1u);
    ASSERT_EQ(request.prediction_handle, 0u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatEvent wrong = shot_event(1u, 1u, 2u);
    core_app_remote_input_acknowledge(input, &wrong);
    ASSERT_FALSE(core_app_remote_input_done(input));
    BreakCombatEvent right = shot_event(2u, 1u, 1u);
    core_app_remote_input_acknowledge(input, &right);
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_acknowledge(input, &right);
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_requests_sent, 1u);
    ASSERT_EQ(stats.fire_shot_acks, 1u);
    core_app_remote_input_destroy(input);
}

TEST(edges_sequences_and_ack_prefix_compaction) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_edges.scenario", NULL);
    ASSERT_NOT_NULL(input);
    BreakCombatFireRequest first;
    BreakCombatFireRequest second;
    BreakCombatFireRequest repeated;
    BreakCombatFireRequest third;
    bool ready = true;
    memset(&first, 0xa5, sizeof(first));
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &first, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_TRUE(request_is_zero(&first));

    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &first, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(first.sequence, 1u);
    ASSERT_EQ(first.view_tick, 1u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &first), BREAK_RUNTIME_OK);

    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &second, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(second.sequence, 2u);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &repeated, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_TRUE(memcmp(&second, &repeated, sizeof(second)) == 0);

    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 2u, &second, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(second.sequence, 2u);
    ASSERT_EQ(second.view_tick, 2u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &second), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 2u, &third, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(third.sequence, 3u);
    ASSERT_EQ(third.view_tick, 2u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &third), BREAK_RUNTIME_OK);

    snapshot = snapshot_two_actors(1u, 3u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 3u);
    ASSERT_EQ(stats.fire_requests_sent, 3u);
    ASSERT_EQ(stats.fire_pending, 3u);
    ASSERT_EQ(stats.quit_requested, 1u);
    ASSERT_FALSE(core_app_remote_input_done(input));

    BreakCombatEvent event = shot_event(10u, 1u, 1u);
    core_app_remote_input_acknowledge(input, &event);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_shot_acks, 1u);
    ASSERT_EQ(stats.fire_pending, 2u);
    core_app_remote_input_acknowledge(input, &event);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_shot_acks, 1u);
    ASSERT_EQ(stats.fire_pending, 2u);

    event = shot_event(12u, 1u, 3u);
    core_app_remote_input_acknowledge(input, &event);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_shot_acks, 2u);
    ASSERT_EQ(stats.fire_pending, 1u);
    ASSERT_FALSE(core_app_remote_input_done(input));
    event = shot_event(11u, 1u, 2u);
    core_app_remote_input_acknowledge(input, &event);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_shot_acks, 3u);
    ASSERT_EQ(stats.fire_pending, 0u);
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_destroy(input);
}

TEST(fire_burst_waits_for_shot_ack_at_server_queue_capacity) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_revive.scenario", NULL);
    BreakCombatFireRequest request;
    CoreAppRemoteInputStats stats;
    bool ready = true;
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 60u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 80u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    for (u32 sequence = 1u; sequence <= 8u; ++sequence) {
        ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 80u, &request, &ready),
                  BREAK_RUNTIME_OK);
        ASSERT_TRUE(ready);
        ASSERT_EQ(request.sequence, sequence);
        ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
    }
    memset(&request, 0xa5, sizeof(request));
    ready = true;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 80u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_TRUE(request_is_zero(&request));

    BreakCombatEvent ack = shot_event(100u, 1u, 1u);
    core_app_remote_input_acknowledge(input, &ack);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 80u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 9u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 15u);
    ASSERT_EQ(stats.fire_requests_sent, 9u);
    ASSERT_EQ(stats.fire_shot_acks, 1u);
    ASSERT_EQ(stats.fire_pending, 14u);
    core_app_remote_input_destroy(input);
}

TEST(reload_keeps_sequence_and_matches_level) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_reload.scenario", NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatFireRequest first;
    BreakCombatFireRequest second;
    bool ready = false;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &first, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(first.sequence, 1u);
    ASSERT_EQ(first.level_generation, 1u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &first), BREAK_RUNTIME_OK);

    snapshot = snapshot_two_actors(2u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 2u, 2u, 2u, &second, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(second.sequence, 2u);
    ASSERT_EQ(second.level_generation, 2u);
    ASSERT_EQ(second.view_tick, 2u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &second), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(2u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);

    BreakCombatEvent event = shot_event(20u, 2u, 2u);
    core_app_remote_input_acknowledge(input, &event);
    ASSERT_FALSE(core_app_remote_input_done(input));
    event = shot_event(21u, 1u, 1u);
    core_app_remote_input_acknowledge(input, &event);
    ASSERT_TRUE(core_app_remote_input_done(input));
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 2u);
    ASSERT_EQ(stats.fire_requests_sent, 2u);
    ASSERT_EQ(stats.fire_shot_acks, 2u);
    ASSERT_EQ(stats.fire_pending, 0u);
    core_app_remote_input_destroy(input);
}

TEST(first_snapshot_skips_old_fire_but_retains_quit) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire.scenario", NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 80u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_TRUE(core_app_remote_input_done(input));
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 0u);
    ASSERT_EQ(stats.fire_pending, 0u);
    ASSERT_EQ(stats.quit_requested, 1u);
    core_app_remote_input_destroy(input);

    input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire.scenario", NULL);
    ASSERT_NOT_NULL(input);
    snapshot = snapshot_two_actors(1u, 81u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 0u);
    ASSERT_EQ(stats.quit_requested, 1u);
    core_app_remote_input_destroy(input);
}

TEST(later_snapshots_replay_input_ticks_skipped_by_server_frames) {
    char path[512];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_skipped_frames.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "3 key mouse-left 1\n3 key mouse-left 0\n"
                           "6 key mouse-left 1\n6 key mouse-left 0\n8 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 0u);

    snapshot = snapshot_two_actors(1u, 5u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.quit_requested, 0u);
    BreakCombatFireRequest first;
    BreakCombatFireRequest second;
    bool ready = false;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 5u, &first, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(first.sequence, 1u);
    ASSERT_EQ(first.view_tick, 5u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &first), BREAK_RUNTIME_OK);

    snapshot = snapshot_two_actors(1u, 9u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 2u);
    ASSERT_EQ(stats.quit_requested, 1u);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 9u, &second, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(second.sequence, 2u);
    ASSERT_EQ(second.view_tick, 9u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &second), BREAK_RUNTIME_OK);
    ASSERT_FALSE(core_app_remote_input_done(input));

    BreakCombatEvent event = shot_event(60u, 1u, 1u);
    core_app_remote_input_acknowledge(input, &event);
    ASSERT_FALSE(core_app_remote_input_done(input));
    event = shot_event(61u, 1u, 2u);
    core_app_remote_input_acknowledge(input, &event);
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_requests_sent, 2u);
    ASSERT_EQ(stats.fire_shot_acks, 2u);
    ASSERT_EQ(stats.fire_pending, 0u);
    core_app_remote_input_destroy(input);
    remove(path);
}

TEST(one_snapshot_replays_each_skipped_tick_in_order_with_own_edges) {
    char path[512];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_multi_tick.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "3 key mouse-left 1\n4 key mouse-left 1\n4 key mouse-left 0\n"
                           "5 key mouse-left 1\n5 key mouse-left 0\n6 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_pending, 1u);
    ASSERT_EQ(stats.quit_requested, 0u);

    snapshot = snapshot_two_actors(1u, 7u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 2u);
    ASSERT_EQ(stats.fire_pending, 2u);
    ASSERT_EQ(stats.quit_requested, 1u);
    core_app_remote_input_destroy(input);
    remove(path);
}

TEST(automatic_fire_repeats_once_per_snapshot_until_release) {
    CoreAppRemoteInput *input;
    CoreAppRemoteInputStats stats;
    ASSERT_EQ(core_app_remote_input_set_automatic_fire(NULL, true), BREAK_RUNTIME_INVALID);
    input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_auto_fire.scenario", NULL);
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_remote_input_set_automatic_fire(input, true), BREAK_RUNTIME_OK);
    for (u64 tick = 1u; tick <= 7u; ++tick) {
        CoreAppSnapshot snapshot = snapshot_two_actors(1u, tick);
        BreakCombatFireRequest request;
        bool ready = true;
        ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
        ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, tick, &request, &ready),
                  BREAK_RUNTIME_OK);
        if (tick <= 5u) {
            ASSERT_TRUE(ready);
            ASSERT_EQ(request.sequence, tick);
            ASSERT_EQ(request.view_tick, tick);
            ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
        } else {
            ASSERT_FALSE(ready);
            ASSERT_TRUE(request_is_zero(&request));
        }
    }
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_repeats, 4u);
    ASSERT_EQ(stats.fire_backpressure, 0u);
    ASSERT_EQ(stats.fire_requests_sent, 5u);
    ASSERT_EQ(stats.fire_pending, 5u);
    ASSERT_EQ(stats.quit_requested, 1u);
    ASSERT_FALSE(core_app_remote_input_done(input));
    for (u64 transaction = 1u; transaction <= 5u; ++transaction) {
        BreakCombatEvent event = shot_event(100u + transaction, 1u, transaction);
        core_app_remote_input_acknowledge(input, &event);
    }
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_shot_acks, 5u);
    ASSERT_EQ(stats.fire_pending, 0u);
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_destroy(input);

    input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_auto_fire.scenario", NULL);
    ASSERT_NOT_NULL(input);
    for (u64 tick = 1u; tick <= 7u; ++tick) {
        CoreAppSnapshot snapshot = snapshot_two_actors(1u, tick);
        BreakCombatFireRequest request;
        bool ready = true;
        ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
        ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, tick, &request, &ready),
                  BREAK_RUNTIME_OK);
        if (tick == 1u) {
            ASSERT_TRUE(ready);
            ASSERT_EQ(request.sequence, 1u);
            ASSERT_EQ(request.view_tick, 1u);
            ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
        } else {
            ASSERT_FALSE(ready);
            ASSERT_TRUE(request_is_zero(&request));
        }
    }
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_repeats, 0u);
    ASSERT_EQ(stats.fire_backpressure, 0u);
    ASSERT_EQ(stats.fire_requests_sent, 1u);
    ASSERT_EQ(stats.fire_pending, 1u);
    {
        BreakCombatEvent event = shot_event(200u, 1u, 1u);
        core_app_remote_input_acknowledge(input, &event);
    }
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_destroy(input);
}

TEST(automatic_fire_same_tick_release_disable_and_stale_are_atomic) {
    char path[512];
    CoreAppRemoteInput *input;
    CoreAppRemoteInputStats stats;
    CoreAppRemoteInputStats before_stale;
    BreakCombatFireRequest request;
    bool ready = true;
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_auto_fire_atomic.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "1 key mouse-left 1\n1 key mouse-left 0\n"
                           "2 key mouse-left 1\n4 quit\n"));
    input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_remote_input_set_automatic_fire(input, true), BREAK_RUNTIME_OK);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_repeats, 0u);
    ASSERT_EQ(stats.fire_pending, 1u);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 1u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);

    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 2u);
    ASSERT_EQ(stats.fire_repeats, 0u);
    ASSERT_EQ(stats.fire_pending, 2u);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 2u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 2u);
    ASSERT_EQ(request.view_tick, 2u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &before_stale);

    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_STALE);
    core_app_remote_input_stats(input, &stats);
    ASSERT_TRUE(memcmp(&stats, &before_stale, sizeof(stats)) == 0);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 2u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_TRUE(request_is_zero(&request));

    ASSERT_EQ(core_app_remote_input_set_automatic_fire(input, false), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 3u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_TRUE(memcmp(&stats, &before_stale, sizeof(stats)) == 0);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 3u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);

    ASSERT_EQ(core_app_remote_input_set_automatic_fire(input, true), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 2u);
    ASSERT_EQ(stats.fire_repeats, 0u);
    ASSERT_EQ(stats.fire_backpressure, 0u);
    ASSERT_EQ(stats.fire_requests_sent, 2u);
    ASSERT_EQ(stats.fire_pending, 2u);
    ASSERT_EQ(stats.quit_requested, 1u);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 4u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    {
        BreakCombatEvent event = shot_event(300u, 1u, 1u);
        core_app_remote_input_acknowledge(input, &event);
    }
    ASSERT_FALSE(core_app_remote_input_done(input));
    {
        BreakCombatEvent event = shot_event(301u, 1u, 2u);
        core_app_remote_input_acknowledge(input, &event);
    }
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_shot_acks, 2u);
    ASSERT_EQ(stats.fire_pending, 0u);
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_destroy(input);
    remove(path);
}

TEST(automatic_fire_disable_release_enable_does_not_repeat) {
    char path[512];
    CoreAppRemoteInput *input;
    CoreAppRemoteInputStats stats;
    BreakCombatFireRequest request;
    bool ready = false;
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_auto_fire_disable_release.scenario"),
                  path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "1 key mouse-left 1\n2 key mouse-left 0\n4 quit\n"));
    input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_remote_input_set_automatic_fire(input, true), BREAK_RUNTIME_OK);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 1u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);

    ASSERT_EQ(core_app_remote_input_set_automatic_fire(input, false), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_repeats, 0u);
    ASSERT_EQ(stats.fire_pending, 1u);

    ASSERT_EQ(core_app_remote_input_set_automatic_fire(input, true), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 3u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_repeats, 0u);
    ASSERT_EQ(stats.fire_requests_sent, 1u);
    ASSERT_EQ(stats.fire_pending, 1u);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 3u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_TRUE(request_is_zero(&request));

    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_repeats, 0u);
    ASSERT_EQ(stats.fire_pending, 1u);
    {
        BreakCombatEvent event = shot_event(500u, 1u, 1u);
        core_app_remote_input_acknowledge(input, &event);
    }
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_destroy(input);
    remove(path);
}

TEST(automatic_fire_enable_after_disabled_press_repeats_held) {
    char path[512];
    CoreAppRemoteInput *input;
    CoreAppRemoteInputStats stats;
    BreakCombatFireRequest request;
    bool ready = false;
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_auto_fire_disabled_press.scenario"),
                  path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "1 key mouse-left 1\n4 quit\n"));
    input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_repeats, 0u);
    ASSERT_EQ(stats.fire_pending, 1u);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 1u);
    ASSERT_EQ(request.view_tick, 1u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);

    ASSERT_EQ(core_app_remote_input_set_automatic_fire(input, true), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_repeats, 1u);
    ASSERT_EQ(stats.fire_requests_sent, 1u);
    ASSERT_EQ(stats.fire_pending, 2u);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 2u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 2u);
    ASSERT_EQ(request.view_tick, 2u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);

    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_repeats, 1u);
    ASSERT_EQ(stats.fire_requests_sent, 2u);
    ASSERT_EQ(stats.fire_pending, 2u);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 4u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    for (u64 transaction = 1u; transaction <= 2u; ++transaction) {
        BreakCombatEvent event = shot_event(510u + transaction, 1u, transaction);
        core_app_remote_input_acknowledge(input, &event);
    }
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_pending, 0u);
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_destroy(input);
    remove(path);
}

TEST(automatic_fire_capacity_backpressure_preserves_fifo) {
    char path[512];
    CoreAppRemoteInput *input;
    CoreAppRemoteInputStats stats;
    CoreAppRemoteInputStats full;
    BreakCombatFireRequest request;
    bool ready = true;
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_auto_fire_capacity.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "1 key mouse-left 1\n1048576 quit\n"));
    input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_remote_input_set_automatic_fire(input, true), BREAK_RUNTIME_OK);
    for (u32 frame = 1u; frame <= CORE_APP_SCENARIO_MAX_EVENTS; ++frame) {
        CoreAppSnapshot snapshot = snapshot_two_actors(1u, frame);
        ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
        core_app_remote_input_stats(input, &stats);
        ASSERT_EQ(stats.fire_edges, 1u);
        ASSERT_EQ(stats.fire_repeats, frame - 1u);
        ASSERT_EQ(stats.fire_pending, frame);
        ASSERT_EQ(stats.fire_backpressure, 0u);
        ASSERT_TRUE(stats.fire_pending <= CORE_APP_SCENARIO_MAX_EVENTS);
        if (frame <= BREAK_COMBAT_FIRE_QUEUE_CAPACITY) {
            ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, frame, &request, &ready),
                      BREAK_RUNTIME_OK);
            ASSERT_TRUE(ready);
            ASSERT_EQ(request.sequence, frame);
            ASSERT_EQ(request.view_tick, frame);
            ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
        }
    }
    core_app_remote_input_stats(input, &full);
    ASSERT_EQ(full.fire_pending, CORE_APP_SCENARIO_MAX_EVENTS);
    for (u32 extra = 1u; extra <= 8u; ++extra) {
        u32 frame = CORE_APP_SCENARIO_MAX_EVENTS + extra;
        CoreAppSnapshot snapshot = snapshot_two_actors(1u, frame);
        ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
        core_app_remote_input_stats(input, &stats);
        ASSERT_EQ(stats.fire_edges, full.fire_edges);
        ASSERT_EQ(stats.fire_repeats, full.fire_repeats);
        ASSERT_EQ(stats.fire_requests_sent, full.fire_requests_sent);
        ASSERT_EQ(stats.fire_shot_acks, full.fire_shot_acks);
        ASSERT_EQ(stats.fire_pending, full.fire_pending);
        ASSERT_EQ(stats.fire_backpressure, extra);
        ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, frame, &request, &ready),
                  BREAK_RUNTIME_OK);
        ASSERT_FALSE(ready);
        ASSERT_TRUE(request_is_zero(&request));
    }

    {
        BreakCombatEvent event = shot_event(400u, 1u, 1u);
        core_app_remote_input_acknowledge(input, &event);
    }
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_pending, CORE_APP_SCENARIO_MAX_EVENTS - 1u);
    {
        u32 frame = CORE_APP_SCENARIO_MAX_EVENTS + 9u;
        CoreAppSnapshot snapshot = snapshot_two_actors(1u, frame);
        ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
        core_app_remote_input_stats(input, &stats);
        ASSERT_EQ(stats.fire_repeats, CORE_APP_SCENARIO_MAX_EVENTS);
        ASSERT_EQ(stats.fire_backpressure, 8u);
        ASSERT_EQ(stats.fire_pending, CORE_APP_SCENARIO_MAX_EVENTS);
        ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, frame, &request, &ready),
                  BREAK_RUNTIME_OK);
        ASSERT_TRUE(ready);
        ASSERT_EQ(request.sequence, 9u);
        ASSERT_EQ(request.view_tick, frame);
        ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
    }
    for (u64 transaction = 2u; transaction <= 9u; ++transaction) {
        BreakCombatEvent event = shot_event(400u + transaction, 1u, transaction);
        core_app_remote_input_acknowledge(input, &event);
        core_app_remote_input_stats(input, &stats);
        ASSERT_EQ(stats.fire_pending, CORE_APP_SCENARIO_MAX_EVENTS + 1u - transaction);
    }
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_requests_sent, 9u);
    ASSERT_EQ(stats.fire_shot_acks, 9u);
    ASSERT_EQ(stats.fire_pending, CORE_APP_SCENARIO_MAX_EVENTS - 8u);
    ASSERT_EQ(stats.fire_backpressure, 8u);
    ASSERT_FALSE(core_app_remote_input_done(input));
    core_app_remote_input_destroy(input);
    remove(path);
}

TEST(snapshot_frames_are_nonzero_strictly_increasing_and_transactional) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_edges.scenario", NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 0u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_INVALID);
    snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_STALE);
    snapshot.frame_id = 0u;
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_INVALID);

    BreakCombatFireRequest request;
    bool ready = false;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 1u);
    ASSERT_EQ(request.view_tick, 1u);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_STALE);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 2u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 1u);
    ASSERT_EQ(request.view_tick, 2u);
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 3u);
    ASSERT_EQ(stats.fire_requests_sent, 0u);
    core_app_remote_input_destroy(input);
}

TEST(legacy_entity_ids_do_not_match_production_identities) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario", NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    snapshot.entities[0].index = 1u;
    snapshot.entities[1].index = 2u;
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatFireRequest request;
    bool ready = true;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_TRUE(request_is_zero(&request));
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_view_waits, 1u);
    ASSERT_EQ(stats.fire_requests_sent, 0u);
    ASSERT_EQ(stats.fire_pending, 1u);
    core_app_remote_input_destroy(input);
}

TEST(view_uses_identity_finite_direction_and_presentation_gates) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario", NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    CoreAppSnapshotEntity swap = snapshot.entities[0];
    snapshot.entities[0] = snapshot.entities[1];
    snapshot.entities[1] = swap;
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatFireRequest request;
    bool ready = false;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_FLOAT_EQ(request.origin.e[0], 0.0f, 1e-6);
    ASSERT_FLOAT_EQ(request.origin.e[1], 1.25f, 1e-6);
    ASSERT_FLOAT_EQ(request.origin.e[2], 0.0f, 1e-6);
    ASSERT_FLOAT_EQ(request.direction.e[0], 0.0f, 1e-6);
    ASSERT_FLOAT_EQ(request.direction.e[1], 0.0f, 1e-6);
    ASSERT_FLOAT_EQ(request.direction.e[2], 1.0f, 1e-6);
    ASSERT_FLOAT_EQ(request.max_distance, 2000.0f, 1e-6);

    ASSERT_EQ(core_app_remote_input_prepare(input, 2u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_TRUE(request_is_zero(&request));
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 2u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_EQ(core_app_remote_input_prepare(input, 0u, 0u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 0u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);

    snapshot = snapshot_two_actors(1u, 2u);
    snapshot.schema_hash ^= 1u;
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 2u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_TRUE(request_is_zero(&request));

    snapshot = snapshot_two_actors(1u, 3u);
    snapshot.entity_count = 1u;
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 3u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);

    snapshot = snapshot_two_actors(1u, 4u);
    snapshot.entities[1] = snapshot.entities[0];
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 4u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);

    snapshot = snapshot_two_actors(1u, 5u);
    snapshot.entities[0].x = NAN;
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 5u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_TRUE(request_is_zero(&request));

    snapshot = snapshot_two_actors(1u, 6u);
    snapshot.entities[1].z = INFINITY;
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 6u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);

    snapshot = snapshot_two_actors(1u, 7u);
    snapshot.entities[1].x = snapshot.entities[0].x;
    snapshot.entities[1].y = snapshot.entities[0].y;
    snapshot.entities[1].z = snapshot.entities[0].z;
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 7u, &request, &ready),
              BREAK_RUNTIME_OK);
    /* Coincident actor positions do not invalidate an independently aimed view. */
    ASSERT_TRUE(ready);

    snapshot = snapshot_two_actors(1u, 8u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 8u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 1u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_view_waits, 9u);
    ASSERT_EQ(stats.fire_requests_sent, 1u);
    BreakCombatEvent event = shot_event(30u, 1u, 1u);
    core_app_remote_input_acknowledge(input, &event);
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_destroy(input);
}

TEST(view_rotation_drives_fire_direction) {
    char path[512];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_view_fire_direction.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "2 mouse-move 1 1\n3 key mouse-left 1\n3 key mouse-left 0\n4 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 3u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatFireRequest request;
    bool ready = false;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 3u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    const double yaw = -0.00333 * 45.0;
    const double pitch = -0.00333 * 45.0;
    ASSERT_FLOAT_EQ(request.direction.e[0], sin(yaw) * cos(pitch), 1e-6);
    ASSERT_FLOAT_EQ(request.direction.e[1], sin(pitch), 1e-6);
    ASSERT_FLOAT_EQ(request.direction.e[2], cos(yaw) * cos(pitch), 1e-6);
    ASSERT_FLOAT_EQ(request.max_distance, 2000.0f, 0.0f);
    core_app_remote_input_destroy(input);
    remove(path);
}

TEST(mark_sent_requires_every_field_and_ack_requires_exact_sent_shot) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario", NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatFireRequest request;
    BreakCombatFireRequest changed;
    bool ready = false;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    BreakCombatEvent event = shot_event(40u, 1u, 1u);
    core_app_remote_input_acknowledge(input, &event);
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_shot_acks, 0u);
    ASSERT_EQ(stats.fire_pending, 1u);

    changed = request;
    changed.sequence++;
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &changed), BREAK_RUNTIME_INVALID);
    changed = request;
    changed.level_generation++;
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &changed), BREAK_RUNTIME_INVALID);
    changed = request;
    changed.view_tick++;
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &changed), BREAK_RUNTIME_INVALID);
    changed = request;
    changed.origin.e[0] += 1.0f;
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &changed), BREAK_RUNTIME_INVALID);
    changed = request;
    changed.direction.e[2] += 1.0f;
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &changed), BREAK_RUNTIME_INVALID);
    changed = request;
    changed.max_distance += 1.0f;
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &changed), BREAK_RUNTIME_INVALID);
    changed = request;
    changed.prediction_handle = 1u;
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &changed), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_INVALID);

    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    event.kind = BREAK_COMBAT_EVENT_DAMAGE;
    core_app_remote_input_acknowledge(input, &event);
    event = shot_event(40u, 1u, 1u);
    event.source++;
    core_app_remote_input_acknowledge(input, &event);
    event = shot_event(40u, 2u, 1u);
    core_app_remote_input_acknowledge(input, &event);
    event = shot_event(40u, 1u, 2u);
    core_app_remote_input_acknowledge(input, &event);
    core_app_remote_input_acknowledge(input, NULL);
    ASSERT_FALSE(core_app_remote_input_done(input));
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_shot_acks, 0u);
    ASSERT_EQ(stats.fire_pending, 1u);
    event = shot_event(40u, 1u, 1u);
    core_app_remote_input_acknowledge(input, &event);
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_requests_sent, 1u);
    ASSERT_EQ(stats.fire_shot_acks, 1u);
    ASSERT_EQ(stats.fire_pending, 0u);
    core_app_remote_input_destroy(input);
}

TEST(invalid_arguments_clear_outputs_and_null_stats_are_zero) {
    ASSERT_FALSE(core_app_remote_input_done(NULL));
    core_app_remote_input_destroy(NULL);
    core_app_remote_input_acknowledge(NULL, NULL);
    BreakCombatFireRequest request;
    bool ready = true;
    memset(&request, 0xa5, sizeof(request));
    ASSERT_EQ(core_app_remote_input_prepare(NULL, 1u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(request_is_zero(&request));
    ASSERT_FALSE(ready);

    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario", NULL);
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, NULL), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(NULL, &(CoreAppSnapshot){0}),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, NULL, &ready),
              BREAK_RUNTIME_INVALID);
    ASSERT_FALSE(ready);
    memset(&request, 0xa5, sizeof(request));
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 1u, &request, NULL),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(request_is_zero(&request));
    ASSERT_EQ(core_app_remote_input_mark_sent(input, NULL), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_remote_input_mark_sent(NULL, &request), BREAK_RUNTIME_INVALID);

    CoreAppRemoteInputStats stats;
    CoreAppRemoteInputStats zero;
    memset(&stats, 0xa5, sizeof(stats));
    memset(&zero, 0, sizeof(zero));
    core_app_remote_input_stats(NULL, &stats);
    ASSERT_TRUE(memcmp(&stats, &zero, sizeof(stats)) == 0);
    memset(&stats, 0xa5, sizeof(stats));
    core_app_remote_input_stats(input, &stats);
    ASSERT_TRUE(memcmp(&stats, &zero, sizeof(stats)) == 0);
    core_app_remote_input_stats(input, NULL);
    core_app_remote_input_destroy(input);
}

TEST(create_validates_commands_and_bindings_and_disabled_never_fires) {
    ASSERT_EQ(core_app_remote_input_create(NULL, NULL), NULL);
    CoreAppRemoteInput *disabled = core_app_remote_input_create(
        NULL, CORE_APP_TEST_DATA_DIR "/core_app_remote_fire.bindings");
    ASSERT_NOT_NULL(disabled);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(disabled, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatFireRequest request;
    bool ready = true;
    ASSERT_EQ(core_app_remote_input_prepare(disabled, 1u, 1u, 1u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_TRUE(request_is_zero(&request));
    ASSERT_FALSE(core_app_remote_input_done(disabled));
    CoreAppRemoteInputStats stats;
    CoreAppRemoteInputStats zero;
    memset(&zero, 0, sizeof(zero));
    core_app_remote_input_stats(disabled, &stats);
    ASSERT_TRUE(memcmp(&stats, &zero, sizeof(stats)) == 0);
    core_app_remote_input_destroy(disabled);

    ASSERT_EQ(core_app_remote_input_create(
                  CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario",
                  CORE_APP_TEST_DATA_DIR "/missing.bindings"), NULL);
    ASSERT_EQ(core_app_remote_input_create(
                  CORE_APP_TEST_DATA_DIR "/missing.scenario", NULL), NULL);

    char bindings_path[512];
    char scenario_path[512];
    ASSERT_STR_EQ(test_tmp(bindings_path, sizeof(bindings_path), "remote_unknown.bindings"),
                  bindings_path);
    ASSERT_STR_EQ(test_tmp(scenario_path, sizeof(scenario_path), "remote_unsupported.scenario"),
                  scenario_path);
    ASSERT_TRUE(write_text(bindings_path, "version 1\nfrowrad key w 0 1\n"));
    ASSERT_EQ(core_app_remote_input_create(
                  CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario",
                  bindings_path), NULL);
    ASSERT_EQ(core_app_remote_input_create(NULL, bindings_path), NULL);

    static const char *const commands[] = {
        "level", "save", "save-to state.bin", "load", "load-from state.bin",
        "unload", "screenshot", "flow 7 0.5", "audio-device",
        "voice-capture-device"
    };
    for (u32 i = 0u; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        char text[512];
        int written = snprintf(text, sizeof(text),
                               "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                               "1 %s\n2 quit\n", commands[i]);
        ASSERT_TRUE(written > 0 && (usize)written < sizeof(text));
        ASSERT_TRUE(write_text(scenario_path, text));
        ASSERT_EQ(core_app_remote_input_create(scenario_path, NULL), NULL);
    }
    remove(bindings_path);
    remove(scenario_path);
}

TEST(create_requires_core_app_fixed_dt) {
    char path[512];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_fixed_dt.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 1000000\n"
                           "1 key mouse-left 1\n2 quit\n"));
    ASSERT_EQ(core_app_remote_input_create(path, NULL), NULL);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "1 key mouse-left 1\n2 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    core_app_remote_input_destroy(input);
    remove(path);
}

TEST(open_reports_invalid_input_files_without_oom) {
    char bindings_path[512];
    char scenario_path[512];
    CoreAppRemoteInput *input = (CoreAppRemoteInput *)&input;
    ASSERT_STR_EQ(test_tmp(bindings_path, sizeof(bindings_path), "remote_open.bindings"),
                  bindings_path);
    ASSERT_STR_EQ(test_tmp(scenario_path, sizeof(scenario_path), "remote_open.scenario"),
                  scenario_path);
    ASSERT_EQ(core_app_remote_input_open(NULL, NULL, NULL), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_remote_input_open(&input, NULL, NULL), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(input, NULL);
    input = (CoreAppRemoteInput *)&input;
    ASSERT_EQ(core_app_remote_input_open(
                  &input, CORE_APP_TEST_DATA_DIR "/missing.scenario", NULL),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(input, NULL);
    ASSERT_EQ(core_app_remote_input_open(
                  &input, CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario",
                  CORE_APP_TEST_DATA_DIR "/missing.bindings"),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(write_text(bindings_path, "version 1\nfrowrad key w 0 1\n"));
    ASSERT_EQ(core_app_remote_input_open(
                  &input, CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario",
                  bindings_path),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(write_text(scenario_path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "1 level\n2 quit\n"));
    ASSERT_EQ(core_app_remote_input_open(&input, scenario_path, NULL), BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(write_text(scenario_path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 1000000\n2 quit\n"));
    ASSERT_EQ(core_app_remote_input_open(&input, scenario_path, NULL), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(input, NULL);
    ASSERT_EQ(core_app_remote_input_open(
                  &input, CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario",
                  CORE_APP_TEST_DATA_DIR "/core_app_remote_fire.bindings"),
              BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(input);
    core_app_remote_input_destroy(input);
    remove(bindings_path);
    remove(scenario_path);
}

/* rotate_yaw is the mouse x delta negated, without the +-1 clamp the
 * digital actions get: the reference adds the raw delta to the rotation. */
TEST(rotate_yaw_reads_the_mouse_x_delta) {
    BreakKernelActionMap *map = break_kernel_action_map_create();
    InputState state;
    BreakKernelActionValue values[CORE_APP_ACTION_COUNT];
    ASSERT_NOT_NULL(map);
    ASSERT_EQ(core_app_actions_bind(map, NULL), BREAK_KERNEL_OK);
    memset(&state, 0, sizeof(state));
    state.mouse_dx = 12.0f;
    ASSERT_EQ(break_kernel_action_map_eval(map, &state, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(values[CORE_APP_ACTION_ROTATE_YAW].delta == -12.0f);
    ASSERT_TRUE(values[CORE_APP_ACTION_ROTATE_YAW].axis == -1.0f);
    ASSERT_TRUE(values[CORE_APP_ACTION_ROTATE_PITCH].delta == 0.0f);
    state.mouse_dx = 0.0f;
    state.mouse_dy = 5.0f;
    ASSERT_EQ(break_kernel_action_map_eval(map, &state, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(values[CORE_APP_ACTION_ROTATE_PITCH].delta == -5.0f);
    ASSERT_TRUE(values[CORE_APP_ACTION_ROTATE_YAW].delta == 0.0f);
    ASSERT_TRUE(values[CORE_APP_ACTION_RIGHT].axis == 0.0f);
    break_kernel_action_map_destroy(map);
}

/* The view yaw the reference computes from rotateyaw: each frame adds
 * delta * 0.00333 * cl_sensitivity (45) radians; Break keeps it as a u32 in
 * 1/65536 turns (wrapping), the client view of component 19. */
TEST(view_yaw_accumulates_the_rotate_yaw_delta) {
    const char *path = CORE_APP_TEST_DATA_DIR "/core_app_remote_view_yaw.scenario";
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    CoreAppSnapshot snapshot;
    u32 yaw = 0u;
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_remote_input_view_yaw(input, &yaw), BREAK_RUNTIME_OK);
    ASSERT_EQ(yaw, 0u);
    /* frame 2: mouse-move 10 0, so rotate_yaw delta -10 */
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_yaw(input, &yaw), BREAK_RUNTIME_OK);
    {
        const double radians = -10.0 * 0.00333 * 45.0;
        const double turns = radians / (2.0 * 3.14159265358979323846);
        const u32 expected = (u32)(i32)lround(turns * 65536.0);
        ASSERT_EQ(yaw, expected);
    }
    /* A frame without motion keeps the yaw. */
    snapshot = snapshot_two_actors(1u, 3u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    {
        u32 again = 0u;
        ASSERT_EQ(core_app_remote_input_view_yaw(input, &again), BREAK_RUNTIME_OK);
        ASSERT_EQ(again, yaw);
    }
    /* frame 4 moves again: the yaw doubles (accumulates, not replaced). */
    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    {
        u32 twice = 0u;
        const double radians = -20.0 * 0.00333 * 45.0;
        const u32 expected =
            (u32)(i32)lround(radians / (2.0 * 3.14159265358979323846) * 65536.0);
        ASSERT_EQ(core_app_remote_input_view_yaw(input, &twice), BREAK_RUNTIME_OK);
        ASSERT_EQ(twice, expected);
    }
    ASSERT_EQ(core_app_remote_input_view_yaw(NULL, &yaw), BREAK_RUNTIME_INVALID);
    core_app_remote_input_destroy(input);
}

/* The view pitch integrates rotate_pitch like the yaw (0.00333 * 45 rad per
 * unit) and is clamped to the reference standing limits, +-80 degrees
 * (the reference stance angle limits and angle clamp). Mouse up (negative
 * dy) looks up, a positive pitch. Radians out. */
TEST(view_pitch_integrates_and_clamps_to_the_standing_limits) {
    const char *path = CORE_APP_TEST_DATA_DIR "/core_app_remote_view_pitch.scenario";
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    CoreAppSnapshot snapshot;
    const double limit = 80.0 * 3.14159265358979323846 / 180.0;
    f64 pitch = 1.0;
    ASSERT_NOT_NULL(input);
    snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(pitch == 0.0);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - 2.0 * 0.00333 * 45.0) < 1e-9);
    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - limit) < 1e-9);
    snapshot = snapshot_two_actors(1u, 6u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch + limit) < 1e-9);
    ASSERT_EQ(core_app_remote_input_view_pitch(NULL, &pitch), BREAK_RUNTIME_INVALID);
    core_app_remote_input_destroy(input);
}

/* The reference clamps the pitch by stance (GetStanceAngleLimits): stand and
 * crouch keep -80..80, prone narrows it to -35..45. FigureOutStance tests
 * crouch before prone, so crouch and prone held together keep the crouch
 * range. The clamp applies to the stored pitch plus this tick's delta, so
 * narrowing a stance pulls the pitch back, while releasing a stance leaves
 * an in-range pitch where it is. */
TEST(view_pitch_clamps_to_the_prone_limits_and_reclamps_on_stance_change) {
    const char *path = CORE_APP_TEST_DATA_DIR "/core_app_remote_view_pitch_stance.scenario";
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    CoreAppSnapshot snapshot;
    const double stand = 80.0 * 3.14159265358979323846 / 180.0;
    const double prone_up = 45.0 * 3.14159265358979323846 / 180.0;
    const double prone_down = -35.0 * 3.14159265358979323846 / 180.0;
    f64 pitch = 0.0;
    ASSERT_NOT_NULL(input);
    snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - stand) < 1e-9);
    /* Crouch and prone both held: the reference stance is crouch. */
    snapshot = snapshot_two_actors(1u, 3u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - stand) < 1e-9);
    /* Prone alone narrows the stored +80 without any mouse input. */
    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_up) < 1e-9);
    snapshot = snapshot_two_actors(1u, 5u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    /* Releasing prone moves nothing: -35 is inside the wider range. */
    snapshot = snapshot_two_actors(1u, 6u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    /* Standing, the wider limit applies again to further downward movement. */
    snapshot = snapshot_two_actors(1u, 7u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch + stand) < 1e-9);
    /* Prone narrows it back without any mouse input, and releasing leaves it. */
    snapshot = snapshot_two_actors(1u, 8u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    snapshot = snapshot_two_actors(1u, 9u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    core_app_remote_input_destroy(input);
}

/* The reference cl_invertMouse negates the pitch delta only (the reference
 * rotatepitch); the yaw is unchanged. */
TEST(invert_mouse_negates_the_pitch_only) {
    const char *path = CORE_APP_TEST_DATA_DIR "/core_app_remote_view_pitch.scenario";
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    CoreAppSnapshot snapshot;
    f64 pitch = 0.0;
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_remote_input_set_invert_mouse(input, true), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch + 2.0 * 0.00333 * 45.0) < 1e-9);
    ASSERT_EQ(core_app_remote_input_set_invert_mouse(NULL, true), BREAK_RUNTIME_INVALID);
    core_app_remote_input_destroy(input);
}

TEST(binding_override_changes_movement_and_cancels_mouse_fire) {
    const char *text = "version 1\nforward key x 0 1\nfire key f 0 1\n";
    InputBindings bindings;
    ASSERT_TRUE(input_bindings_parse(text, strlen(text), &bindings, NULL, NULL));
    BreakKernelActionMap *map = break_kernel_action_map_create();
    ASSERT_NOT_NULL(map);
    ASSERT_EQ(core_app_actions_bind(map, &bindings), BREAK_KERNEL_OK);
    InputState state;
    BreakKernelActionValue values[CORE_APP_ACTION_COUNT];
    memset(&state, 0, sizeof(state));
    input_set_key(&state, 'w', true);
    ASSERT_EQ(break_kernel_action_map_eval(map, &state, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(values[CORE_APP_ACTION_FORWARD].down);
    memset(&state, 0, sizeof(state));
    input_set_key(&state, 'x', true);
    ASSERT_EQ(break_kernel_action_map_eval(map, &state, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(values[CORE_APP_ACTION_FORWARD].down);
    memset(&state, 0, sizeof(state));
    input_set_key(&state, INPUT_MOUSE_LEFT, true);
    ASSERT_EQ(break_kernel_action_map_eval(map, &state, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(values[CORE_APP_ACTION_FIRE].down);
    break_kernel_action_map_destroy(map);

    char path[512];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_override.bindings"), path);
    ASSERT_TRUE(write_text(path, text));
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario", path);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_TRUE(core_app_remote_input_done(input));
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 0u);
    ASSERT_EQ(stats.fire_pending, 0u);
    ASSERT_EQ(stats.quit_requested, 1u);
    core_app_remote_input_destroy(input);
    remove(path);
}

TEST(fire_pressed_maps_exact_key_mouse_pad_and_ignores_other_kinds) {
    BreakKernelActionMap *map = break_kernel_action_map_create();
    ASSERT_NOT_NULL(map);
    ASSERT_EQ(core_app_actions_bind(map, NULL), BREAK_KERNEL_OK);
    InputState before;
    InputState after;
    CoreAppScenarioEvent event;
    memset(&before, 0, sizeof(before));
    memset(&event, 0, sizeof(event));
    after = before;
    input_set_key(&after, INPUT_MOUSE_LEFT, true);
    event.kind = CORE_APP_SCENARIO_KEY;
    event.key_code = INPUT_MOUSE_LEFT;
    event.key_source = CORE_APP_SCENARIO_MOUSE_BUTTON;
    bool pressed = false;
    ASSERT_EQ(core_app_actions_fire_pressed(map, &event, &before, &after, &pressed),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(pressed);
    before = after;
    ASSERT_EQ(core_app_actions_fire_pressed(map, &event, &before, &after, &pressed),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(pressed);
    memset(&before, 0, sizeof(before));
    event.key_source = CORE_APP_SCENARIO_KEYBOARD;
    ASSERT_EQ(core_app_actions_fire_pressed(map, &event, &before, &after, &pressed),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(pressed);

    memset(&before, 0, sizeof(before));
    memset(&after, 0, sizeof(after));
    before.pads[0].connected = true;
    after.pads[0].connected = true;
    input_set_pad_button(&after, 0, PAD_BTN_RB, true);
    memset(&event, 0, sizeof(event));
    event.kind = CORE_APP_SCENARIO_PAD_BUTTON;
    event.pad = 0u;
    event.key_code = PAD_BTN_RB;
    ASSERT_EQ(core_app_actions_fire_pressed(map, &event, &before, &after, &pressed),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(pressed);
    before = after;
    ASSERT_EQ(core_app_actions_fire_pressed(map, &event, &before, &after, &pressed),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(pressed);
    event.kind = CORE_APP_SCENARIO_PAD;
    ASSERT_EQ(core_app_actions_fire_pressed(map, &event, &before, &after, &pressed),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(pressed);
    event.kind = CORE_APP_SCENARIO_QUIT;
    ASSERT_EQ(core_app_actions_fire_pressed(map, &event, &before, &after, &pressed),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(pressed);
    pressed = true;
    ASSERT_EQ(core_app_actions_fire_pressed(map, NULL, &before, &after, &pressed),
              BREAK_RUNTIME_INVALID);
    ASSERT_FALSE(pressed);
    ASSERT_EQ(core_app_actions_fire_pressed(map, &event, &before, &after, NULL),
              BREAK_RUNTIME_INVALID);
    break_kernel_action_map_destroy(map);
}

TEST(production_fixture_and_explicit_binding_complete_one_fire) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire.scenario",
        CORE_APP_TEST_DATA_DIR "/core_app_remote_fire.bindings");
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 25u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatFireRequest request;
    bool ready = false;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 25u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 1u);
    ASSERT_EQ(request.view_tick, 25u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 80u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatEvent event = shot_event(50u, 1u, 1u);
    core_app_remote_input_acknowledge(input, &event);
    ASSERT_TRUE(core_app_remote_input_done(input));
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 1u);
    ASSERT_EQ(stats.fire_requests_sent, 1u);
    ASSERT_EQ(stats.fire_shot_acks, 1u);
    ASSERT_EQ(stats.fire_pending, 0u);
    ASSERT_EQ(stats.quit_requested, 1u);
    core_app_remote_input_destroy(input);
}

static void decode_move(const u8 bytes[CORE_APP_PREDICTION_INPUT_BYTES], i32 out[3]) {
    for (u32 axis = 0u; axis < 3u; ++axis) {
        u32 bits = 0u;
        for (u32 i = 0u; i < 4u; ++i) bits |= (u32)bytes[4u * axis + i] << (8u * i);
        out[axis] = (i32)bits;
    }
}

/* The level-user input the server applies is strafe = ax / 8 and
 * forward = ay / 8 (az unused). The remote client derives it from the held
 * actions exactly as the local simulation derives its intent, quantised to
 * eighths: W is forward 8, A+D cancel, S+D is back-right, and a released
 * key returns to 0. It follows the scenario ticks the snapshots applied. */
TEST(move_input_quantises_the_held_movement_intent) {
    char path[512];
    u8 bytes[CORE_APP_PREDICTION_INPUT_BYTES];
    i32 axes[3];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_move.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "2 key w 1\n4 key a 1\n4 key d 1\n6 key w 0\n6 key a 0\n"
                           "6 key s 1\n8 key s 0\n8 key d 0\n9 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    memset(bytes, 0xAB, sizeof(bytes));
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[0], 0);
    ASSERT_EQ(axes[1], 0);
    ASSERT_EQ(axes[2], 0);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[0], 0);
    ASSERT_EQ(axes[1], 8);
    ASSERT_EQ(axes[2], 0);
    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[0], 0);
    ASSERT_EQ(axes[1], 8);
    snapshot = snapshot_two_actors(1u, 6u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[0], 8);
    ASSERT_EQ(axes[1], -8);
    snapshot = snapshot_two_actors(1u, 8u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[0], 0);
    ASSERT_EQ(axes[1], 0);
    memset(bytes, 0xAB, sizeof(bytes));
    ASSERT_EQ(core_app_remote_input_move(NULL, bytes), BREAK_RUNTIME_INVALID);
    for (u32 i = 0u; i < sizeof(bytes); ++i) ASSERT_EQ(bytes[i], 0u);
    ASSERT_EQ(core_app_remote_input_move(input, NULL), BREAK_RUNTIME_INVALID);
    core_app_remote_input_destroy(input);
    remove(path);
}

/* The third axis carries the held buttons: 1 while interact is held. */
TEST(move_input_sends_the_held_interact_button) {
    char path[512];
    u8 bytes[CORE_APP_PREDICTION_INPUT_BYTES];
    i32 axes[3];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_move_interact.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "2 key e 1\n4 key e 0\n9 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_remote_input_set_latch_interact(input, true), BREAK_RUNTIME_OK);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[2], (i32)CORE_APP_LEVEL_USER_BUTTON_INTERACT);
    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[2], 0);
    core_app_remote_input_destroy(input);
    remove(path);
}

/* A press between two produced inputs is not lost: the next input carries
 * it, and the one after reports released so the server sees one edge per
 * press even while the key stays held across several inputs. */
TEST(move_input_latches_an_interact_press_between_inputs) {
    char path[512];
    u8 bytes[CORE_APP_PREDICTION_INPUT_BYTES];
    i32 axes[3];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_move_interact_latch.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "3 key e 1\n4 key e 0\n"
                           "7 key e 1\n20 key e 0\n"
                           "21 key e 1\n22 key e 0\n23 key e 1\n24 key e 0\n"
                           "28 key e 1\n29 key e 0\n30 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_remote_input_set_latch_interact(input, true), BREAK_RUNTIME_OK);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    /* tap at 3..4 lands between the snapshots at 1 and 5 */
    snapshot = snapshot_two_actors(1u, 5u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[2], (i32)CORE_APP_LEVEL_USER_BUTTON_INTERACT);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[2], 0);
    /* pressed at 7 and held past the snapshots at 10 and 15: one press */
    snapshot = snapshot_two_actors(1u, 10u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[2], (i32)CORE_APP_LEVEL_USER_BUTTON_INTERACT);
    snapshot = snapshot_two_actors(1u, 15u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[2], 0);
    /* two taps before one snapshot: held, released, held */
    snapshot = snapshot_two_actors(1u, 25u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    {
        const i32 expected[4] = {(i32)CORE_APP_LEVEL_USER_BUTTON_INTERACT, 0,
                                 (i32)CORE_APP_LEVEL_USER_BUTTON_INTERACT, 0};
        for (u32 i = 0u; i < 4u; ++i) {
            ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
            decode_move(bytes, axes);
            ASSERT_EQ(axes[2], expected[i]);
        }
    }
    /* a tap just before quit: the scenario is not done until the press and
     * the released input after it have both been produced */
    snapshot = snapshot_two_actors(1u, 31u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_FALSE(core_app_remote_input_done(input));
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[2], (i32)CORE_APP_LEVEL_USER_BUTTON_INTERACT);
    ASSERT_FALSE(core_app_remote_input_done(input));
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[2], 0);
    ASSERT_TRUE(core_app_remote_input_done(input));
    core_app_remote_input_destroy(input);
    remove(path);
}

/* Without movement inputs (a client that is not a level user) nothing would
 * drain a latched press, so presses are not latched and do not hold the
 * scenario open. */
TEST(interact_presses_do_not_hold_a_client_without_movement_inputs) {
    char path[512];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_interact_no_latch.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "3 key e 1\n4 key e 0\n6 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 7u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_TRUE(core_app_remote_input_done(input));
    ASSERT_EQ(core_app_remote_input_set_latch_interact(NULL, true), BREAK_RUNTIME_INVALID);
    core_app_remote_input_destroy(input);
    remove(path);
}

/* With a view yaw the movement goes out in world axes, as the reference
 * client multiplies its local movement by its base rotation before sending
 * (its input GetState): forward at yaw y is (sin y, cos y) in
 * (strafe, forward), the same transform break_kernel_move_wish applies. */
TEST(move_input_turns_with_the_view_yaw) {
    char path[512];
    u8 bytes[CORE_APP_PREDICTION_INPUT_BYTES];
    i32 axes[3];
    u32 yaw_units = 0u;
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_move_yaw.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "2 mouse-move -10 0\n3 key w 1\n9 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 3u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_yaw(input, &yaw_units), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    {
        const double yaw = 10.0 * 0.00333 * 45.0; /* rotate_yaw = -dx */
        const i32 want_strafe = (i32)lround(sin(yaw) * 8.0);
        const i32 want_forward = (i32)lround(cos(yaw) * 8.0);
        ASSERT_TRUE(yaw_units != 0u);
        ASSERT_EQ(axes[0], want_strafe);
        ASSERT_EQ(axes[1], want_forward);
        ASSERT_TRUE(axes[0] != 0);
    }
    core_app_remote_input_destroy(input);
    remove(path);
}

/* A touch stick dragged past its radius is clamped to a unit intent before
 * the view yaw turns it, so the world direction stays the yaw's. */
TEST(move_input_clamps_a_touch_stick_before_turning_it) {
    char path[512];
    u8 bytes[CORE_APP_PREDICTION_INPUT_BYTES];
    i32 axes[3];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_move_touch_yaw.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "2 mouse-move -5 0\n3 touch 1 down 0.5 0.5\n"
                           "4 touch 1 move 0.5 0.3\n9 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    {
        const double yaw = 5.0 * 0.00333 * 45.0;
        ASSERT_EQ(axes[0], (i32)lround(sin(yaw) * 8.0));
        ASSERT_EQ(axes[1], (i32)lround(cos(yaw) * 8.0));
        ASSERT_TRUE(axes[0] < 8);
        ASSERT_TRUE(axes[1] < 8);
    }
    core_app_remote_input_destroy(input);
    remove(path);
}

/* A pad stick is a fractional axis: the intent rounds to the nearest
 * eighth, so 0.35 forward (2.8 eighths) is 3 and -0.5 strafe is -4. */
TEST(move_input_rounds_a_pad_axis_to_eighths) {
    char path[512];
    u8 bytes[CORE_APP_PREDICTION_INPUT_BYTES];
    i32 axes[3];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_move_pad.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "2 pad 0 1 -0.35\n2 pad 0 0 -0.5\n3 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_move(input, bytes), BREAK_RUNTIME_OK);
    decode_move(bytes, axes);
    ASSERT_EQ(axes[0], -4);
    ASSERT_EQ(axes[1], 3);
    core_app_remote_input_destroy(input);
    remove(path);
}

TEST_MAIN_BEGIN()
    RUN_TEST(mouse_edge_prepare_send_and_exact_shot_ack);
    RUN_TEST(edges_sequences_and_ack_prefix_compaction);
    RUN_TEST(fire_burst_waits_for_shot_ack_at_server_queue_capacity);
    RUN_TEST(reload_keeps_sequence_and_matches_level);
    RUN_TEST(first_snapshot_skips_old_fire_but_retains_quit);
    RUN_TEST(later_snapshots_replay_input_ticks_skipped_by_server_frames);
    RUN_TEST(one_snapshot_replays_each_skipped_tick_in_order_with_own_edges);
    RUN_TEST(automatic_fire_repeats_once_per_snapshot_until_release);
    RUN_TEST(automatic_fire_same_tick_release_disable_and_stale_are_atomic);
    RUN_TEST(automatic_fire_disable_release_enable_does_not_repeat);
    RUN_TEST(automatic_fire_enable_after_disabled_press_repeats_held);
    RUN_TEST(automatic_fire_capacity_backpressure_preserves_fifo);
    RUN_TEST(snapshot_frames_are_nonzero_strictly_increasing_and_transactional);
    RUN_TEST(legacy_entity_ids_do_not_match_production_identities);
    RUN_TEST(view_uses_identity_finite_direction_and_presentation_gates);
    RUN_TEST(view_rotation_drives_fire_direction);
    RUN_TEST(mark_sent_requires_every_field_and_ack_requires_exact_sent_shot);
    RUN_TEST(invalid_arguments_clear_outputs_and_null_stats_are_zero);
    RUN_TEST(create_validates_commands_and_bindings_and_disabled_never_fires);
    RUN_TEST(create_requires_core_app_fixed_dt);
    RUN_TEST(open_reports_invalid_input_files_without_oom);
    RUN_TEST(rotate_yaw_reads_the_mouse_x_delta);
    RUN_TEST(view_yaw_accumulates_the_rotate_yaw_delta);
    RUN_TEST(view_pitch_integrates_and_clamps_to_the_standing_limits);
    RUN_TEST(view_pitch_clamps_to_the_prone_limits_and_reclamps_on_stance_change);
    RUN_TEST(invert_mouse_negates_the_pitch_only);
    RUN_TEST(binding_override_changes_movement_and_cancels_mouse_fire);
    RUN_TEST(fire_pressed_maps_exact_key_mouse_pad_and_ignores_other_kinds);
    RUN_TEST(production_fixture_and_explicit_binding_complete_one_fire);
    RUN_TEST(move_input_quantises_the_held_movement_intent);
    RUN_TEST(move_input_sends_the_held_interact_button);
    RUN_TEST(move_input_latches_an_interact_press_between_inputs);
    RUN_TEST(interact_presses_do_not_hold_a_client_without_movement_inputs);
    RUN_TEST(move_input_turns_with_the_view_yaw);
    RUN_TEST(move_input_clamps_a_touch_stick_before_turning_it);
    RUN_TEST(move_input_rounds_a_pad_axis_to_eighths);
TEST_MAIN_END()
