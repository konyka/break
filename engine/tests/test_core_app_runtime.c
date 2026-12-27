#include "test_framework.h"

#include <animation/anim_compression.h>

#include <system/break_cvar.h>

#include "../apps/core_app/scenario.h"
#include "../apps/core_app/core_app.h"
#include "../apps/core_app/core_app_audio.h"
#include "../apps/core_app/core_app_checkpoint.h"
#include "../apps/core_app/core_app_input.h"
#include "../apps/core_app/core_app_render.h"
#include "../apps/core_app/core_app_simulation.h"
#include "../apps/core_app/core_app_test_hooks.h"
#include <core/platform_thread.h>
#include <script/break_lua_internal.h>
#include <script/break_lua_test_hooks.h>
#include <kernel/break_flow.h>
#include <kernel/break_kernel_combat.h>
#include <platform/platform_fs.h>
#include <physics/vehicle.h>

#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static CoreAppScenario *scenario_new(void) {
    return (CoreAppScenario *)calloc(1u, sizeof(CoreAppScenario));
}

static void scenario_free(CoreAppScenario *scenario) {
    if (!scenario) return;
    free(scenario->events);
    free(scenario);
}

static CoreAppScenarioStatus parse(const char *text, CoreAppScenario *out) {
    return core_app_scenario_parse(text, strlen(text), out);
}

TEST(scenario_rejects_tick_regression_without_partial_events) {
    CoreAppScenario *scenario = scenario_new();
    const char *text =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "2 key w 1\n"
        "1 key w 0\n"
        "3 quit\n";
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    ASSERT_FALSE(scenario->has_quit);
    scenario_free(scenario);
}

TEST(scenario_parses_audio_device_switches) {
    CoreAppScenario *scenario = scenario_new();
    const char *text =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "2 audio-device NULL Playback Device\n"
        "3 audio-device\n"
        "4 quit\n";
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario->event_count, 3u);
    ASSERT_EQ(scenario->events[0].kind, CORE_APP_SCENARIO_AUDIO_DEVICE);
    ASSERT_EQ(scenario->events[0].tick, 2u);
    ASSERT_STR_EQ(scenario->events[0].path, "NULL Playback Device");
    ASSERT_EQ(scenario->events[1].kind, CORE_APP_SCENARIO_AUDIO_DEVICE);
    ASSERT_STR_EQ(scenario->events[1].path, "");
    scenario_free(scenario);
}

TEST(scenario_rejects_malformed_audio_device_names) {
    char text[1024];
    char name[129];
    CoreAppScenario *scenario = scenario_new();
    ASSERT_NOT_NULL(scenario);
    memset(name, 'n', 128u);
    name[128] = '\0';
    snprintf(text, sizeof(text),
             "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n2 audio-device %s\n3 quit\n",
             name);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    name[127] = '\0';
    snprintf(text, sizeof(text),
             "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n2 audio-device %s\n3 quit\n",
             name);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(strlen(scenario->events[0].path), 127u);
    scenario_free(scenario);
    scenario = scenario_new();
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse("core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                    "2 audio-device bad\tname\n3 quit\n",
                    scenario),
              CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(parse("core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                    "2 audio-device  leading\n3 quit\n",
                    scenario),
              CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(parse("core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                    "2 audio-device trailing \n3 quit\n",
                    scenario),
              CORE_APP_SCENARIO_INVALID);
    scenario_free(scenario);
}

TEST(scenario_parses_voice_capture_device_switches) {
    CoreAppScenario *scenario = scenario_new();
    char text[1024];
    char name[129];
    const char *valid =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "2 voice-capture-device NULL Capture Device\n"
        "3 voice-capture-device\n"
        "4 quit\n";
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse(valid, scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario->event_count, 3u);
    ASSERT_EQ(scenario->events[0].kind, CORE_APP_SCENARIO_VOICE_CAPTURE_DEVICE);
    ASSERT_EQ(scenario->events[0].tick, 2u);
    ASSERT_STR_EQ(scenario->events[0].path, "NULL Capture Device");
    ASSERT_EQ(scenario->events[1].kind, CORE_APP_SCENARIO_VOICE_CAPTURE_DEVICE);
    ASSERT_STR_EQ(scenario->events[1].path, "");
    memset(name, 'n', 128u);
    name[128] = '\0';
    snprintf(text, sizeof(text),
             "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
             "2 voice-capture-device %s\n3 quit\n", name);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    ASSERT_EQ(parse("core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                    "2 voice-capture-device bad\tname\n3 quit\n", scenario),
              CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(parse("core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                    "2 voice-capture-device  leading\n3 quit\n", scenario),
              CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(parse("core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                    "2 voice-capture-device trailing \n3 quit\n", scenario),
              CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(parse("core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                    "2 voice-capture-devicex\n3 quit\n", scenario),
              CORE_APP_SCENARIO_INVALID);
    scenario_free(scenario);
}

TEST(scenario_rejects_too_many_events_without_partial_events) {
    CoreAppScenario *scenario = scenario_new();
    char *text = (char *)malloc(900000u);
    usize used = 0u;
    u32 i;
    ASSERT_NOT_NULL(scenario);
    ASSERT_NOT_NULL(text);
    used = (usize)snprintf(text, 900000u,
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n");
    for (i = 1u; i <= CORE_APP_SCENARIO_MAX_EVENTS; ++i) {
        int written = snprintf(text + used, 900000u - used, "%u key w 1\n", i);
        ASSERT_TRUE(written > 0);
        used += (usize)written;
    }
    used += (usize)snprintf(text + used, 900000u - used, "%u quit\n", i);
    ASSERT_EQ(core_app_scenario_parse(text, used, scenario),
              CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    free(text);
    scenario_free(scenario);
}

TEST(scenario_accepts_exactly_max_events) {
    CoreAppScenario *scenario = scenario_new();
    char *text = (char *)malloc(900000u);
    usize used = 0u;
    u32 i;
    ASSERT_NOT_NULL(scenario);
    ASSERT_NOT_NULL(text);
    used = (usize)snprintf(text, 900000u,
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n");
    for (i = 1u; i < CORE_APP_SCENARIO_MAX_EVENTS; ++i) {
        int written = snprintf(text + used, 900000u - used, "%u key w 1\n", i);
        ASSERT_TRUE(written > 0);
        used += (usize)written;
    }
    used += (usize)snprintf(text + used, 900000u - used, "%u quit\n", i);
    ASSERT_TRUE(used <= CORE_APP_SCENARIO_MAX_BYTES);
    ASSERT_EQ(core_app_scenario_parse(text, used, scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario->event_count, CORE_APP_SCENARIO_MAX_EVENTS);
    ASSERT_TRUE(scenario->has_quit);
    free(text);
    scenario_free(scenario);
}

TEST(scenario_rejects_oversized_file_without_partial_events) {
    CoreAppScenario *scenario = scenario_new();
    char *text = (char *)malloc(CORE_APP_SCENARIO_MAX_BYTES + 8u);
    usize used;
    ASSERT_NOT_NULL(scenario);
    ASSERT_NOT_NULL(text);
    memset(text, ' ', CORE_APP_SCENARIO_MAX_BYTES + 1u);
    memcpy(text, "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n", 39u);
    text[CORE_APP_SCENARIO_MAX_BYTES + 1u] = '\0';
    used = strlen(text);
    ASSERT_TRUE(used > CORE_APP_SCENARIO_MAX_BYTES);
    ASSERT_EQ(core_app_scenario_parse(text, used, scenario),
              CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    free(text);
    scenario_free(scenario);
}

TEST(scenario_rejects_unknown_command_and_nan_without_partial_events) {
    CoreAppScenario *scenario = scenario_new();
    const char *unknown =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 teleport 1\n2 quit\n";
    const char *nan_text =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n"
        "1 touch 7 move nan 0.5\n2 quit\n";
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse(unknown, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    ASSERT_EQ(parse(nan_text, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    scenario_free(scenario);
}

TEST(scenario_rejects_pad_index_and_axis_beyond_limit) {
    CoreAppScenario *scenario = scenario_new();
    const char *axis_six =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 pad 0 6 0.5\n2 quit\n";
    const char *pad_four =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 pad 4 0 0.5\n2 quit\n";
    const char *at_limit =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 pad 3 5 0.5\n2 quit\n";
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse(axis_six, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    ASSERT_EQ(parse(pad_four, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    ASSERT_EQ(parse(at_limit, scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario->event_count, 2u);
    ASSERT_EQ(scenario->events[0].pad, 3u);
    ASSERT_EQ(scenario->events[0].axis, 5u);
    scenario_free(scenario);
}

TEST(scenario_rejects_duplicate_quit_without_partial_events) {
    CoreAppScenario *scenario = scenario_new();
    const char *text =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 quit\n2 quit\n";
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    ASSERT_FALSE(scenario->has_quit);
    scenario_free(scenario);
}

TEST(scenario_parses_ordered_input_and_header) {
    CoreAppScenario *scenario = scenario_new();
    const char *text =
        "core-app-scenario 1\n"
        "# comment\n"
        "\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 key w 1\n"
        "1 touch 42 move 0.25 0.5\n"
        "1 pad 0 1 -0.5\n"
        "1 flow 7 1.25\n"
        "2 quit\n";
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario->seed, 12648430ull);
    ASSERT_EQ(scenario->fixed_dt_ns, 16666667ull);
    ASSERT_EQ(scenario->event_count, 5u);
    ASSERT_EQ(scenario->events[0].kind, CORE_APP_SCENARIO_KEY);
    ASSERT_EQ(scenario->events[0].key_code, (i32)'w');
    ASSERT_EQ(scenario->events[0].key_down, 1);
    ASSERT_EQ(scenario->events[1].kind, CORE_APP_SCENARIO_TOUCH);
    ASSERT_EQ(scenario->events[1].touch_source, 42);
    ASSERT_EQ(scenario->events[1].touch_phase, CORE_APP_SCENARIO_TOUCH_MOVE);
    ASSERT_EQ(scenario->events[2].kind, CORE_APP_SCENARIO_PAD);
    ASSERT_EQ(scenario->events[2].pad, 0u);
    ASSERT_EQ(scenario->events[2].axis, 1u);
    ASSERT_EQ(scenario->events[3].kind, CORE_APP_SCENARIO_FLOW);
    ASSERT_EQ(scenario->events[3].flow_key, 7u);
    ASSERT_TRUE(scenario->has_quit);
    scenario_free(scenario);
}

TEST(scenario_parses_space_key) {
    CoreAppScenario *scenario = scenario_new();
    const char *text =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 key space 1\n2 quit\n";
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario->event_count, 2u);
    ASSERT_EQ(scenario->events[0].kind, CORE_APP_SCENARIO_KEY);
    ASSERT_EQ(scenario->events[0].key_code, 32);
    ASSERT_EQ(scenario->events[0].key_down, 1);
    scenario_free(scenario);
}

TEST(scenario_rejects_event_after_quit_without_partial_events) {
    CoreAppScenario *scenario = scenario_new();
    const char *text =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 key w 1\n2 quit\n3 key w 0\n";
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    ASSERT_FALSE(scenario->has_quit);
    scenario_free(scenario);
}

TEST(scenario_rejects_tick_beyond_limit_without_partial_events) {
    CoreAppScenario *scenario = scenario_new();
    char text[160];
    ASSERT_NOT_NULL(scenario);
    snprintf(text, sizeof(text),
             "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 key w 1\n%u quit\n",
             CORE_APP_SCENARIO_MAX_TICK + 1u);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    snprintf(text, sizeof(text),
             "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 key w 1\n%u quit\n",
             CORE_APP_SCENARIO_MAX_TICK);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario->events[1].tick, CORE_APP_SCENARIO_MAX_TICK);
    ASSERT_EQ(parse("core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n0 key w 1\n1 quit\n",
                    scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    scenario_free(scenario);
}

TEST(scenario_parses_level_with_and_without_asset_root) {
    CoreAppScenario *scenario = scenario_new();
    const char *text =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n"
        "1 level\n2 level /tmp/core-app/assets\n3 quit\n";
    const char *extra =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 level a b\n2 quit\n";
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario->event_count, 3u);
    ASSERT_EQ(scenario->events[0].kind, CORE_APP_SCENARIO_LEVEL);
    ASSERT_EQ(scenario->events[0].path[0], '\0');
    ASSERT_EQ(scenario->events[1].kind, CORE_APP_SCENARIO_LEVEL);
    ASSERT_EQ(strcmp(scenario->events[1].path, "/tmp/core-app/assets"), 0);
    ASSERT_EQ(parse(extra, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(scenario->event_count, 0u);
    scenario_free(scenario);
}

/* movie-play and movie-stop take no argument (the sequence is --movie's). */
TEST(scenario_parses_movie_play_and_stop) {
    CoreAppScenario *scenario = scenario_new();
    const char *text =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n"
        "1 movie-play\n2 movie-stop\n3 quit\n";
    const char *extra =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 movie-play intro\n2 quit\n";
    /* or the PlaySequence node's BlendPosSpeed, BlendRotSpeed and
     * PerformBlendOut ports */
    const char *blend =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 movie-play 5 10 1\n2 quit\n";
    static const char *const bad_blend[] = {
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 movie-play 5 10\n2 quit\n",
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 movie-play 5 10 2\n2 quit\n",
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 movie-play -1 10 1\n2 quit\n",
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 movie-play 5 nan 1\n2 quit\n",
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 1\n1 movie-stop 5 10 1\n2 quit\n",
    };
    ASSERT_NOT_NULL(scenario);
    ASSERT_EQ(parse(text, scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario->event_count, 3u);
    ASSERT_EQ(scenario->events[0].kind, CORE_APP_SCENARIO_MOVIE_PLAY);
    ASSERT_FALSE(scenario->events[0].movie_blend);
    ASSERT_EQ(scenario->events[1].kind, CORE_APP_SCENARIO_MOVIE_STOP);
    ASSERT_EQ(parse(extra, scenario), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(parse(blend, scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario->events[0].kind, CORE_APP_SCENARIO_MOVIE_PLAY);
    ASSERT_TRUE(scenario->events[0].movie_blend);
    ASSERT_FLOAT_EQ(scenario->events[0].x, 5.0f, 0.0);
    ASSERT_FLOAT_EQ(scenario->events[0].y, 10.0f, 0.0);
    ASSERT_EQ(scenario->events[0].key_down, 1);
    for (u32 i = 0u; i < sizeof(bad_blend) / sizeof(bad_blend[0]); ++i) {
        ASSERT_EQ(parse(bad_blend[i], scenario), CORE_APP_SCENARIO_INVALID);
    }
    scenario_free(scenario);
}

TEST(formal_scenarios_parse) {
    static const char *const names[] = {
        "deterministic.scenario", "load_unload.scenario", "rollback.scenario"
    };
    u32 i;
    for (i = 0u; i < sizeof(names) / sizeof(names[0]); ++i) {
        char path[512];
        CoreAppScenario *scenario = scenario_new();
        int written = snprintf(path, sizeof(path), "%s/%s",
                               CORE_APP_SOURCE_ASSET_DIR, names[i]);
        ASSERT_NOT_NULL(scenario);
        ASSERT_TRUE(written > 0 && (usize)written < sizeof(path));
        if (core_app_scenario_load(path, scenario) != CORE_APP_SCENARIO_OK) {
            printf("  formal scenario rejected: %s\n", names[i]);
            scenario_free(scenario);
            ASSERT_TRUE(false);
        }
        ASSERT_TRUE(scenario->has_quit);
        scenario_free(scenario);
    }
}

/* mouse-move DX DY adds a relative mouse motion to that tick's frame, as a
 * platform mouse event would; the next tick starts at zero again. */
TEST(scenario_mouse_move_reaches_the_frame_delta) {
    static const char text[] =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
        "1 mouse-move 12 -3\n"
        "1 mouse-move 4 0\n"
        "3 quit\n";
    static const char bad_range[] =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n1 mouse-move 100001 0\n2 quit\n";
    static const char bad_count[] =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n1 mouse-move 1\n2 quit\n";
    CoreAppScenario scenario = {0};
    CoreAppScenario rejected = {0};
    CoreAppInput *input;
    CoreAppInputFrame frame;
    ASSERT_EQ(core_app_scenario_parse(text, strlen(text), &scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario.event_count, 3u);
    ASSERT_EQ(scenario.events[0].kind, CORE_APP_SCENARIO_MOUSE_MOVE);
    ASSERT_TRUE(scenario.events[0].x == 12.0f && scenario.events[0].y == -3.0f);
    ASSERT_NEQ(core_app_scenario_parse(bad_range, strlen(bad_range), &rejected),
              CORE_APP_SCENARIO_OK);
    free(rejected.events);
    rejected.events = NULL;
    ASSERT_NEQ(core_app_scenario_parse(bad_count, strlen(bad_count), &rejected),
              CORE_APP_SCENARIO_OK);
    free(rejected.events);
    rejected.events = NULL;
    input = core_app_input_create();
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_input_begin_tick(input, 1u, 16u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_apply(input, &scenario.events[0]), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_apply(input, &scenario.events[1]), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_TRUE(frame.state.mouse_dx == 16.0f && frame.state.mouse_dy == -3.0f);
    ASSERT_EQ(core_app_input_begin_tick(input, 2u, 33u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_TRUE(frame.state.mouse_dx == 0.0f && frame.state.mouse_dy == 0.0f);
    core_app_input_destroy(input);
    free(scenario.events);
}

TEST(scenario_mouse_and_pad_button_reach_input_state) {
    static const char text[] =
        "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
        "1 key mouse-left 1\n"
        "1 key mouse-left 0\n"
        "2 pad 0 0 0\n"
        "2 pad-button 0 5 1\n"
        "2 pad-button 0 5 0\n"
        "3 quit\n";
    CoreAppScenario scenario = {0};
    CoreAppInput *input;
    CoreAppInputFrame frame;
    CoreAppScenarioEvent disconnected;
    ASSERT_EQ(core_app_scenario_parse(text, strlen(text), &scenario), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(scenario.event_count, 6u);
    ASSERT_EQ(scenario.events[0].key_code, INPUT_MOUSE_LEFT);
    ASSERT_EQ(scenario.events[0].key_source, CORE_APP_SCENARIO_MOUSE_BUTTON);
    ASSERT_EQ(scenario.events[1].key_source, CORE_APP_SCENARIO_MOUSE_BUTTON);
    ASSERT_EQ(scenario.events[3].kind, CORE_APP_SCENARIO_PAD_BUTTON);
    ASSERT_EQ(scenario.events[3].pad, 0u);
    ASSERT_EQ(scenario.events[3].key_code, PAD_BTN_RB);
    ASSERT_EQ(scenario.events[3].key_down, 1);
    ASSERT_EQ(scenario.events[3].axis, 0u);

    input = core_app_input_create();
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_input_begin_tick(input, 1u, 16u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_EQ(frame.state.keys[INPUT_MOUSE_LEFT], 0u);
    ASSERT_EQ(core_app_input_apply(input, &scenario.events[0]), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_TRUE(input_key_pressed(&frame.state, INPUT_MOUSE_LEFT));
    ASSERT_EQ(core_app_input_apply(input, &scenario.events[1]), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_TRUE(input_key_released(&frame.state, INPUT_MOUSE_LEFT));
    ASSERT_FALSE(input_key_down(&frame.state, INPUT_MOUSE_LEFT));

    ASSERT_EQ(core_app_input_begin_tick(input, 2u, 33u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_apply(input, &scenario.events[2]), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_TRUE(frame.state.pads[0].connected);
    ASSERT_EQ(core_app_input_apply(input, &scenario.events[3]), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_TRUE(input_pad_button_pressed(&frame.state, 0, PAD_BTN_RB));
    ASSERT_EQ(core_app_input_apply(input, &scenario.events[4]), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_TRUE(input_pad_button_released(&frame.state, 0, PAD_BTN_RB));
    ASSERT_FALSE(input_pad_button_down(&frame.state, 0, PAD_BTN_RB));

    disconnected = scenario.events[3];
    disconnected.pad = 1u;
    ASSERT_EQ(core_app_input_apply(input, &disconnected), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_FALSE(frame.state.pads[1].connected);
    ASSERT_TRUE(input_pad_button_pressed(&frame.state, 1, PAD_BTN_RB));
    disconnected.pad = INPUT_MAX_PADS;
    ASSERT_EQ(core_app_input_apply(input, &disconnected), BREAK_RUNTIME_INVALID);
    disconnected.pad = 1u;
    disconnected.key_code = -1;
    ASSERT_EQ(core_app_input_apply(input, &disconnected), BREAK_RUNTIME_INVALID);
    disconnected.key_code = INPUT_MAX_PAD_BUTTONS;
    ASSERT_EQ(core_app_input_apply(input, &disconnected), BREAK_RUNTIME_INVALID);

    core_app_input_destroy(input);
    free(scenario.events);
}

TEST(scenario_rejects_invalid_mouse_and_pad_button_fields) {
    static const char *const events[] = {
        "1 pad-button 4 0 1\n",
        "1 pad-button 0 32 1\n",
        "1 pad-button 0 16 1\n",
        "1 pad-button -1 0 1\n",
        "1 pad-button 0 -1 1\n",
        "1 pad-button 0 5 2\n",
        "1 pad-button 0 5\n",
        "1 pad-button 0 5 1 0\n",
        "1 key mouse-right 1\n",
        "1 key mouse-leftx 1\n",
        "1 key Mouse-left 1\n",
        "1 key mouse-left 2\n"
    };
    CoreAppScenario scenario = {0};
    for (u32 i = 0u; i < sizeof(events) / sizeof(events[0]); ++i) {
        char text[256];
        int written = snprintf(text, sizeof(text),
                               "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n%s2 quit\n",
                               events[i]);
        ASSERT_TRUE(written > 0 && (usize)written < sizeof(text));
        ASSERT_EQ(parse(text, &scenario), CORE_APP_SCENARIO_INVALID);
        ASSERT_EQ(scenario.event_count, 0u);
        ASSERT_EQ(scenario.events, NULL);
        ASSERT_FALSE(scenario.has_quit);
    }
}

TEST(scenario_preserves_legacy_key_names_and_digits) {
    static const char *const names[] = {"w", "space", "7"};
    static const i32 codes[] = {(i32)'w', 32, (i32)'7'};
    CoreAppScenario scenario = {0};
    for (u32 i = 0u; i < sizeof(names) / sizeof(names[0]); ++i) {
        char text[256];
        int written = snprintf(text, sizeof(text),
                               "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                               "1 key %s 1\n2 quit\n", names[i]);
        ASSERT_TRUE(written > 0 && (usize)written < sizeof(text));
        ASSERT_EQ(parse(text, &scenario), CORE_APP_SCENARIO_OK);
        ASSERT_EQ(scenario.event_count, 2u);
        ASSERT_EQ(scenario.events[0].kind, CORE_APP_SCENARIO_KEY);
        ASSERT_EQ(scenario.events[0].key_code, codes[i]);
        ASSERT_EQ(scenario.events[0].key_source, CORE_APP_SCENARIO_KEYBOARD);
        free(scenario.events);
        memset(&scenario, 0, sizeof(scenario));
    }
}

static CoreAppScenarioEvent event_key(u32 tick, i32 code, i32 down) {
    CoreAppScenarioEvent event;
    memset(&event, 0, sizeof(event));
    event.tick = tick;
    event.kind = CORE_APP_SCENARIO_KEY;
    event.key_code = code;
    event.key_down = down;
    return event;
}

static CoreAppScenarioEvent event_touch(u32 tick, i64 source,
                                        CoreAppScenarioTouchPhase phase,
                                        f32 x, f32 y) {
    CoreAppScenarioEvent event;
    memset(&event, 0, sizeof(event));
    event.tick = tick;
    event.kind = CORE_APP_SCENARIO_TOUCH;
    event.touch_source = source;
    event.touch_phase = phase;
    event.x = x;
    event.y = y;
    return event;
}

TEST(input_diagnostics_reduces_real_frame_to_counts_and_status) {
    CoreAppInput *input = core_app_input_create();
    CoreAppInputFrame frame;
    CoreAppInputDiagnostics diagnostics;
    CoreAppScenarioEvent key = event_key(7u, (i32)'w', 1);
    CoreAppScenarioEvent pad;
    memset(&pad, 0, sizeof(pad));
    pad.tick = 7u;
    pad.kind = CORE_APP_SCENARIO_PAD;
    pad.pad = 0u;
    pad.axis = 0u;
    pad.value = 0.5f;
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_input_begin_tick(input, 7u, 7000u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_apply(input, &key), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_apply(input, &pad), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    core_app_input_diagnostics(&frame, &diagnostics);
    ASSERT_EQ(diagnostics.tick, 7u);
    ASSERT_EQ(diagnostics.key_down_count, 1u);
    ASSERT_EQ(diagnostics.pad_connected_count, 1u);
    ASSERT_EQ(diagnostics.touch_count, 0u);
    ASSERT_EQ(diagnostics.gesture_count, 0u);
    ASSERT_EQ(diagnostics.touch_status, (u32)frame.touch_status);
    ASSERT_EQ(diagnostics.haptic_status, (u32)frame.haptic_status);
    core_app_input_diagnostics(&frame, NULL);
    core_app_input_destroy(input);
}

TEST(invalid_diagnostics_hooks_fail_before_io) {
    CoreAppDiagnosticsHooks hooks = {0};
    CoreAppConfig config = {0};
    config.diagnostics = &hooks;
    int exit_code = 0;
    ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
}

TEST(invalid_diagnostics_hooks_rejected_before_trace_creation) {
    CoreAppDiagnosticsHooks hooks = {0};
    CoreAppConfig config = {0};
    char scenario_path[512];
    char trace_path[512];
    FILE *trace;
    BreakRuntimeError result;
    int exit_code = 0;
    int remove_result = 0;
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_missing_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_invalid_diagnostics_trace");
    (void)remove(scenario_path);
    (void)remove(trace_path);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = ".";
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.diagnostics = &hooks;
    result = core_app_run(&config, &exit_code);
    trace = fopen(trace_path, "rb");
    if (trace) {
        fclose(trace);
        remove_result = remove(trace_path);
    }
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
    ASSERT_TRUE(trace == NULL);
    ASSERT_EQ(remove_result, 0);
}

TEST(combat_requires_network_and_hooks_before_trace_creation) {
    char scenario_path[512];
    char trace_path[512];
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_combat_missing_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_combat_invalid_trace");
    (void)remove(scenario_path);
    (void)remove(trace_path);
    CoreAppConfig config;
    memset(&config, 0, sizeof(config));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = ".";
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.combat = true;
    int exit_code = 0;
    ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
    FILE *trace = fopen(trace_path, "rb");
    ASSERT_TRUE(trace == NULL);
}

static void prediction_context_noop(void *user, u32 tick, u64 generation,
                                    const PhysicsWorld *physics) {
    (void)user;
    (void)tick;
    (void)generation;
    (void)physics;
}

TEST(prediction_context_hooks_require_paired_unbind) {
    char scenario_path[512];
    char trace_path[512];
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_prediction_half_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_prediction_half_trace");
    (void)remove(scenario_path);
    (void)remove(trace_path);
    CoreAppNetworkHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.prediction_context = prediction_context_noop;
    CoreAppConfig config;
    memset(&config, 0, sizeof(config));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = ".";
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.network_hooks = &hooks;
    int exit_code = 0;
    ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
    FILE *trace = fopen(trace_path, "rb");
    ASSERT_TRUE(trace == NULL);
}

#define RUNTIME_DIAGNOSTICS_CAPTURE_MAX 8u

typedef struct RuntimeDiagnosticsCapture {
    CoreAppDiagnosticsSnapshot snapshots[RUNTIME_DIAGNOSTICS_CAPTURE_MAX];
    char backends[RUNTIME_DIAGNOSTICS_CAPTURE_MAX][16];
    char gpu_names[RUNTIME_DIAGNOSTICS_CAPTURE_MAX][16];
    u32 count;
} RuntimeDiagnosticsCapture;

static void capture_runtime_diagnostics(void *user,
                                        const CoreAppDiagnosticsSnapshot *snapshot) {
    RuntimeDiagnosticsCapture *capture = (RuntimeDiagnosticsCapture *)user;
    u32 index;
    if (!capture || !snapshot || capture->count >= RUNTIME_DIAGNOSTICS_CAPTURE_MAX) return;
    index = capture->count++;
    capture->snapshots[index] = *snapshot;
    (void)snprintf(capture->backends[index], sizeof(capture->backends[index]), "%s",
                   snapshot->rhi_backend ? snapshot->rhi_backend : "");
    (void)snprintf(capture->gpu_names[index], sizeof(capture->gpu_names[index]), "%s",
                   snapshot->gpu_name ? snapshot->gpu_name : "");
    capture->snapshots[index].rhi_backend = capture->backends[index];
    capture->snapshots[index].gpu_name = capture->gpu_names[index];
}

static void run_diagnostics_capture(const char *scenario_text, u32 max_frames,
                                    RuntimeDiagnosticsCapture *capture,
                                    BreakRuntimeError *result, int *exit_code) {
    char scenario_path[512];
    char trace_path[512];
    FILE *scenario_file;
    int write_result = -1;
    int close_result = -1;
    CoreAppDiagnosticsHooks hooks;
    CoreAppConfig config;

    memset(capture, 0, sizeof(*capture));
    memset(&hooks, 0, sizeof(hooks));
    memset(&config, 0, sizeof(config));
    *result = BREAK_RUNTIME_FAILED;
    *exit_code = -1;
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_diagnostics_runtime");
    test_tmp(trace_path, sizeof(trace_path), "core_app_diagnostics_runtime_trace");
    (void)remove(scenario_path);
    (void)remove(trace_path);
    scenario_file = fopen(scenario_path, "wb");
    if (scenario_file) {
        write_result = fputs(scenario_text, scenario_file);
        close_result = fclose(scenario_file);
    }
    ASSERT_NOT_NULL(scenario_file);
    ASSERT_TRUE(write_result >= 0);
    ASSERT_EQ(close_result, 0);

    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = ".";
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.max_frames = max_frames;
    hooks.user = capture;
    hooks.publish = capture_runtime_diagnostics;
    config.diagnostics = &hooks;
    *result = core_app_run(&config, exit_code);
    (void)remove(scenario_path);
    (void)remove(trace_path);
}

TEST(diagnostics_capture_runtime_tick_zero_and_completed_tick) {
    const char *scenario_text =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 key w 1\n"
        "2 quit\n";
    RuntimeDiagnosticsCapture capture;
    BreakRuntimeError result;
    int exit_code;
    u32 index;

    run_diagnostics_capture(scenario_text, 0u, &capture, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(capture.count, 2u);
    for (index = 0u; index < 2u; ++index) {
        ASSERT_STR_EQ(capture.snapshots[index].rhi_backend, "record");
        ASSERT_STR_EQ(capture.snapshots[index].gpu_name, "none");
        ASSERT_FALSE(capture.snapshots[index].network_live);
        ASSERT_EQ(capture.snapshots[index].network_events_seen, 0u);
        ASSERT_EQ(capture.snapshots[index].network_events_dropped, 0u);
        ASSERT_EQ(capture.snapshots[index].pad_connected_count, 0u);
        ASSERT_EQ(capture.snapshots[index].touch_count, 0u);
        ASSERT_EQ(capture.snapshots[index].gesture_count, 0u);
    }
    ASSERT_EQ(capture.snapshots[0].tick, 0u);
    ASSERT_EQ(capture.snapshots[0].key_down_count, 0u);
    ASSERT_EQ(capture.snapshots[1].tick, 1u);
    ASSERT_EQ(capture.snapshots[1].key_down_count, 1u);
    ASSERT_EQ(capture.snapshots[capture.count - 1u].tick, 1u);
}

TEST(diagnostics_max_frames_excludes_unfinished_tick) {
    const char *scenario_text =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 key w 1\n"
        "3 quit\n";
    const u32 max_frames = 2u;
    RuntimeDiagnosticsCapture capture;
    BreakRuntimeError result;
    int exit_code;

    run_diagnostics_capture(scenario_text, max_frames, &capture, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(capture.count, max_frames + 1u);
    ASSERT_EQ(capture.snapshots[0].tick, 0u);
    ASSERT_EQ(capture.snapshots[1].tick, 1u);
    ASSERT_EQ(capture.snapshots[2].tick, 2u);
    ASSERT_EQ(capture.snapshots[capture.count - 1u].tick, max_frames);
    ASSERT_EQ(capture.snapshots[capture.count - 1u].key_down_count, 1u);
}

static bool offline_pad_button_user_y(const char *trace_path, u32 tick, double *out_y) {
    char line[1024];
    char prefix[64];
    FILE *trace = fopen(trace_path, "rb");
    bool found = false;
    if (!trace) return false;
    (void)snprintf(prefix, sizeof(prefix), "event=user tick=%u generation=1 ", tick);
    while (!found && fgets(line, (int)sizeof(line), trace)) {
        const char *at = strstr(line, prefix);
        const char *y = at ? strstr(at, " y=") : NULL;
        if (y) found = sscanf(y, " y=%lf", out_y) == 1;
    }
    fclose(trace);
    return found;
}

static void offline_pad_button_run(const char *down, BreakRuntimeError *result,
                                   int *exit_code, bool *found, double *jump_y) {
    char scenario_path[512];
    char trace_path[512];
    char text[256];
    FILE *file;
    CoreAppConfig config;
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_offline_pad_button");
    test_tmp(trace_path, sizeof(trace_path), "core_app_offline_pad_button_trace");
    (void)remove(trace_path);
    (void)snprintf(text, sizeof(text),
                   "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                   "1 level\n2 pad 0 0 0\n60 pad-button 0 0 %s\n90 quit\n", down);
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    ASSERT_TRUE(fputs(text, file) >= 0);
    ASSERT_EQ(fclose(file), 0);
    memset(&config, 0, sizeof(config));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    *result = core_app_run(&config, exit_code);
    *found = offline_pad_button_user_y(trace_path, 62u, jump_y);
    (void)remove(scenario_path);
    (void)remove(trace_path);
}

TEST(offline_run_applies_pad_button_to_jump) {
    BreakRuntimeError result;
    int exit_code = -1;
    bool found = false;
    double pressed_y = 0.0;
    double released_y = 0.0;
    offline_pad_button_run("1", &result, &exit_code, &found, &pressed_y);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_TRUE(found);
    offline_pad_button_run("0", &result, &exit_code, &found, &released_y);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_TRUE(found);
    ASSERT_TRUE(released_y < 0.01 && released_y > -0.01);
    ASSERT_TRUE(pressed_y > 0.3);
}

typedef struct HalfWorldAdapterHooksProbe {
    u32 start_calls;
    u32 register_calls;
    u32 query_calls;
    u32 destroy_calls;
} HalfWorldAdapterHooksProbe;

static BreakRuntimeError half_world_network_start(void *user, FILE *trace) {
    HalfWorldAdapterHooksProbe *probe = (HalfWorldAdapterHooksProbe *)user;
    (void)trace;
    probe->start_calls++;
    return BREAK_RUNTIME_OK;
}

static void half_world_network_tick(void *user, u32 tick, u64 level_generation,
                                    const CoreAppSnapshotEntity *entities, u32 entity_count,
                                    u64 physics_hash) {
    (void)user;
    (void)tick;
    (void)level_generation;
    (void)entities;
    (void)entity_count;
    (void)physics_hash;
}

static BreakRuntimeError half_world_network_noop(void *user) {
    (void)user;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError half_world_network_destroy(void *user) {
    HalfWorldAdapterHooksProbe *probe = (HalfWorldAdapterHooksProbe *)user;
    probe->destroy_calls++;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError half_world_adapter_register(void *user, struct BreakRuntimeBus *bus,
                                                     struct BreakRuntimeCoordinator *coordinator) {
    HalfWorldAdapterHooksProbe *probe = (HalfWorldAdapterHooksProbe *)user;
    (void)bus;
    (void)coordinator;
    probe->register_calls++;
    return BREAK_RUNTIME_OK;
}

static struct BreakRuntimeWorldSession *half_world_adapter_query(void *user) {
    HalfWorldAdapterHooksProbe *probe = (HalfWorldAdapterHooksProbe *)user;
    probe->query_calls++;
    return NULL;
}

static void run_half_world_adapter_hooks(bool register_present, bool query_present,
                                         HalfWorldAdapterHooksProbe *probe,
                                         BreakRuntimeError *out_result, int *out_exit_code) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 quit\n";
    char scenario_path[512];
    char trace_path[512];
    FILE *scenario_file;
    CoreAppNetworkHooks hooks;
    CoreAppConfig config;
    memset(probe, 0, sizeof(*probe));
    memset(&hooks, 0, sizeof(hooks));
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_half_world_adapter");
    test_tmp(trace_path, sizeof(trace_path), "core_app_half_world_adapter_trace");
    (void)remove(scenario_path);
    (void)remove(trace_path);
    scenario_file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(scenario_file);
    ASSERT_TRUE(fputs(scenario_text, scenario_file) >= 0);
    ASSERT_EQ(fclose(scenario_file), 0);

    hooks.user = probe;
    hooks.start = half_world_network_start;
    hooks.tick = half_world_network_tick;
    hooks.stop_admission = half_world_network_noop;
    hooks.stop_producers = half_world_network_noop;
    hooks.drain = half_world_network_noop;
    hooks.destroy = half_world_network_destroy;
    if (register_present) hooks.world_adapter_register = half_world_adapter_register;
    if (query_present) hooks.world_adapter = half_world_adapter_query;
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.network = true;
    config.network_hooks = &hooks;
    config.asset_root = ".";
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    *out_result = core_app_run(&config, out_exit_code);
    (void)remove(scenario_path);
    (void)remove(trace_path);
}

TEST(world_adapter_query_without_register_is_rejected) {
    HalfWorldAdapterHooksProbe probe;
    BreakRuntimeError result;
    int exit_code = 0;
    run_half_world_adapter_hooks(false, true, &probe, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
    ASSERT_EQ(probe.start_calls, 1u);
    ASSERT_EQ(probe.register_calls, 0u);
    ASSERT_EQ(probe.query_calls, 0u);
    ASSERT_EQ(probe.destroy_calls, 1u);
}

TEST(world_adapter_register_without_query_is_rejected) {
    HalfWorldAdapterHooksProbe probe;
    BreakRuntimeError result;
    int exit_code = 0;
    run_half_world_adapter_hooks(true, false, &probe, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
    ASSERT_EQ(probe.start_calls, 1u);
    ASSERT_EQ(probe.register_calls, 0u);
    ASSERT_EQ(probe.query_calls, 0u);
    ASSERT_EQ(probe.destroy_calls, 1u);
}

TEST(world_adapter_complete_pair_follows_transport_support) {
    HalfWorldAdapterHooksProbe probe;
    BreakRuntimeError result;
    int exit_code = 0;
    run_half_world_adapter_hooks(true, true, &probe, &result, &exit_code);
#if defined(CORE_APP_NET_TRANSPORT) && CORE_APP_NET_TRANSPORT
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(probe.register_calls, 1u);
    ASSERT_EQ(probe.query_calls, 1u);
#else
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
    ASSERT_EQ(probe.register_calls, 0u);
    ASSERT_EQ(probe.query_calls, 0u);
#endif
    ASSERT_EQ(probe.start_calls, 1u);
    ASSERT_EQ(probe.destroy_calls, 1u);
}

TEST(input_reuses_touch_id_with_new_generation) {
    CoreAppInput *input = core_app_input_create();
    CoreAppInputFrame frame;
    CoreAppScenarioEvent down = event_touch(1u, 42, CORE_APP_SCENARIO_TOUCH_DOWN,
                                            0.5f, 0.5f);
    CoreAppScenarioEvent up = event_touch(1u, 42, CORE_APP_SCENARIO_TOUCH_UP,
                                          0.5f, 0.5f);
    CoreAppScenarioEvent again = event_touch(2u, 42, CORE_APP_SCENARIO_TOUCH_DOWN,
                                             0.4f, 0.4f);
    InputTouchId first = 0u;
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_input_begin_tick(input, 1u, 1000u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_apply(input, &down), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_EQ(frame.touch_count, 1u);
    first = frame.touches[0].id;
    ASSERT_EQ(core_app_input_apply(input, &up), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_begin_tick(input, 2u, 1016u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_apply(input, &again), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_EQ(frame.touch_count, 1u);
    ASSERT_NEQ(frame.touches[0].id, first);
    core_app_input_destroy(input);
}

TEST(input_cancel_emits_no_gesture_and_next_tick_is_idle) {
    CoreAppInput *input = core_app_input_create();
    CoreAppInputFrame frame;
    CoreAppScenarioEvent down = event_touch(1u, 7, CORE_APP_SCENARIO_TOUCH_DOWN,
                                            0.2f, 0.2f);
    CoreAppScenarioEvent cancel = event_touch(1u, 7, CORE_APP_SCENARIO_TOUCH_CANCEL,
                                              0.9f, 0.9f);
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_input_begin_tick(input, 1u, 1000u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_apply(input, &down), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_apply(input, &cancel), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_EQ(frame.gesture_count, 0u);
    ASSERT_EQ(frame.touch_count, 0u);
    ASSERT_EQ(core_app_input_begin_tick(input, 2u, 1016u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_EQ(frame.touch_count, 0u);
    core_app_input_destroy(input);
}

TEST(input_key_hold_survives_tick_and_release_clears_it) {
    CoreAppInput *input = core_app_input_create();
    CoreAppInputFrame frame;
    CoreAppScenarioEvent down = event_key(1u, (i32)'w', 1);
    CoreAppScenarioEvent up = event_key(3u, (i32)'w', 0);
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_input_begin_tick(input, 1u, 1000u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_apply(input, &down), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_TRUE(input_key_down(&frame.state, 'w'));
    ASSERT_EQ(core_app_input_begin_tick(input, 2u, 1016u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_TRUE(input_key_down(&frame.state, 'w'));
    ASSERT_EQ(core_app_input_begin_tick(input, 3u, 1032u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_apply(input, &up), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_FALSE(input_key_down(&frame.state, 'w'));
    core_app_input_destroy(input);
}

static InputExtResult haptic_ok(void *context, const InputHapticCommand *command) {
    (void)command;
    if (context) (*(u32 *)context)++;
    return INPUT_EXT_OK;
}

TEST(input_haptic_unsupported_and_disconnected_requests_are_not_executed) {
    CoreAppInput *input = core_app_input_create();
    CoreAppInputFrame frame;
    InputExtResult result = INPUT_EXT_OK;
    u64 request_id;
    u32 executed = 0u;
    ASSERT_NOT_NULL(input);
    ASSERT_EQ(core_app_input_request_area_haptic(input, 0u, 0.5f, 0.5f, 100u),
              BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_EQ(frame.haptic_status, INPUT_EXT_DISCONNECTED);
    core_app_input_backend_pad(input, 0u, true, false, 1u);
    ASSERT_EQ(core_app_input_request_area_haptic(input, 0u, 0.5f, 0.5f, 100u),
              BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    ASSERT_EQ(frame.haptic_status, INPUT_EXT_UNSUPPORTED);
    core_app_input_backend_pad(input, 0u, true, true, 1u);
    ASSERT_EQ(core_app_input_request_area_haptic(input, 0u, 0.5f, 0.5f, 100u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    request_id = frame.haptic_request_id;
    ASSERT_NEQ(request_id, 0u);
    core_app_input_backend_pad(input, 0u, false, false, 1u);
    ASSERT_EQ(core_app_input_pump_haptics(input, haptic_ok, &executed),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(executed, 0u);
    ASSERT_EQ(core_app_input_haptic_result(input, request_id, &result),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(result == INPUT_EXT_DISCONNECTED || result == INPUT_EXT_STALE);
    core_app_input_destroy(input);
}

typedef struct HapticRecorder {
    u32 executed;
    u32 generation;
    u64 request_id;
} HapticRecorder;

static InputExtResult haptic_record(void *context, const InputHapticCommand *command) {
    HapticRecorder *recorder = (HapticRecorder *)context;
    recorder->executed++;
    recorder->generation = command->generation;
    recorder->request_id = command->request_id;
    return INPUT_EXT_OK;
}

TEST(input_haptic_carries_pad_generation_and_reconnect_is_stale) {
    CoreAppInput *input = core_app_input_create();
    CoreAppInputFrame frame;
    HapticRecorder recorder;
    InputExtResult result = INPUT_EXT_INVALID;
    u32 generation = 0u;
    u32 reconnected = 0u;
    u64 first;
    u64 second;
    memset(&recorder, 0, sizeof(recorder));
    ASSERT_NOT_NULL(input);
    core_app_input_backend_pad(input, 0u, true, true, 1u);
    ASSERT_EQ(core_app_input_pad_generation(input, 0u, &generation), BREAK_RUNTIME_OK);
    ASSERT_NEQ(generation, 0u);
    ASSERT_EQ(core_app_input_request_area_haptic(input, 0u, 0.5f, 0.5f, 100u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    first = frame.haptic_request_id;
    ASSERT_EQ(core_app_input_pump_haptics(input, haptic_record, &recorder),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(recorder.executed, 1u);
    ASSERT_EQ(recorder.generation, generation);
    ASSERT_EQ(recorder.request_id, first);
    ASSERT_EQ(core_app_input_haptic_result(input, first, &result), BREAK_RUNTIME_OK);
    ASSERT_EQ(result, INPUT_EXT_OK);

    ASSERT_EQ(core_app_input_request_area_haptic(input, 0u, 0.5f, 0.5f, 100u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_input_frame(input, &frame), BREAK_RUNTIME_OK);
    second = frame.haptic_request_id;
    core_app_input_backend_pad(input, 0u, true, true, 2u);
    ASSERT_EQ(core_app_input_pad_generation(input, 0u, &reconnected), BREAK_RUNTIME_OK);
    ASSERT_NEQ(reconnected, generation);
    ASSERT_EQ(core_app_input_pump_haptics(input, haptic_record, &recorder),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(recorder.executed, 1u);
    ASSERT_EQ(core_app_input_haptic_result(input, second, &result), BREAK_RUNTIME_OK);
    ASSERT_EQ(result, INPUT_EXT_STALE);
    core_app_input_destroy(input);
}

TEST(input_snapshot_copies_platform_touches_without_mutating_source) {
    InputState state;
    InputExtended *extended = (InputExtended *)calloc(1u, sizeof(InputExtended));
    CoreAppInputFrame frame;
    InputTouchId id = 0u;
    u32 count_before;
    ASSERT_NOT_NULL(extended);
    input_init(&state);
    input_set_key(&state, 'w', true);
    input_extended_init(extended);
    ASSERT_EQ(input_extended_touch(extended, INPUT_TOUCH_PRESS, 9, 0.5f, 0.5f,
                                   1000u, &id), INPUT_EXT_OK);
    count_before = extended->touch_count;
    ASSERT_EQ(core_app_input_snapshot(&state, extended, &frame), BREAK_RUNTIME_OK);
    ASSERT_TRUE(input_key_down(&frame.state, 'w'));
    ASSERT_EQ(frame.touch_count, 1u);
    ASSERT_EQ(frame.touches[0].id, id);
    ASSERT_EQ(extended->touch_count, count_before);
    extended->abi_version++;
    ASSERT_EQ(core_app_input_snapshot(&state, extended, &frame), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(frame.touch_count, 0u);
    extended->abi_version--;
    extended->struct_size--;
    ASSERT_EQ(core_app_input_snapshot(&state, extended, &frame), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_input_snapshot(&state, NULL, &frame), BREAK_RUNTIME_INVALID);
    free(extended);
}

typedef struct SimFixture {
    World *world;
    BreakKernel *actor_runtime;
    PhysicsWorld *physics;
    Entity user;
    CoreAppSimulation *simulation;
    CoreAppInput *input;
} SimFixture;

static bool sim_fixture_init_bound(SimFixture *fixture, const InputBindings *bindings) {
    CoreAppSimulationDesc desc;
    Vec3 *position;
    memset(fixture, 0, sizeof(*fixture));
    fixture->world = world_create();
    if (!fixture->world) return false;
    world_register_component(fixture->world, BREAK_KERNEL_POSITION_COMPONENT,
                             sizeof(Vec3));
    fixture->user = world_create_entity(fixture->world);
    position = (Vec3 *)world_add_component(fixture->world, fixture->user,
                                           BREAK_KERNEL_POSITION_COMPONENT);
    if (!position) return false;
    *position = vec3(0.0f, 1.5f, 0.0f);
    fixture->actor_runtime = break_kernel_create(fixture->world, NULL);
    fixture->physics = physics_world_create(16u);
    if (!fixture->actor_runtime || !fixture->physics) return false;
    physics_body_create(fixture->physics, vec3(0.0f, 0.0f, 0.0f),
                        vec3(50.0f, 0.5f, 50.0f), 0.0f, true, 0u);
    memset(&desc, 0, sizeof(desc));
    desc.world = fixture->world;
    desc.actor_runtime = fixture->actor_runtime;
    desc.physics = fixture->physics;
    desc.user = fixture->user;
    desc.spawn = *position;
    desc.bindings = bindings;
    fixture->simulation = core_app_simulation_create(&desc);
    fixture->input = core_app_input_create();
    return fixture->simulation && fixture->input;
}

static bool sim_fixture_init(SimFixture *fixture) {
    return sim_fixture_init_bound(fixture, NULL);
}

static void sim_fixture_dispose(SimFixture *fixture) {
    core_app_input_destroy(fixture->input);
    core_app_simulation_destroy(fixture->simulation);
    if (fixture->physics) physics_world_destroy(fixture->physics);
    if (fixture->actor_runtime) break_kernel_destroy(fixture->actor_runtime);
    if (fixture->world) world_destroy(fixture->world);
}

/* Forward intent on the first tick after `key` goes down. */
static bool sim_forward_for_key(SimFixture *fixture, i32 key, f32 *out_forward) {
    CoreAppScenarioEvent down = event_key(1u, key, 1);
    CoreAppInputFrame frame;
    CoreAppMoveIntent intent;
    if (core_app_input_begin_tick(fixture->input, 1u, 16u) != BREAK_RUNTIME_OK ||
        core_app_input_apply(fixture->input, &down) != BREAK_RUNTIME_OK ||
        core_app_input_frame(fixture->input, &frame) != BREAK_RUNTIME_OK ||
        core_app_simulation_intent(fixture->simulation, &frame, &intent) != BREAK_RUNTIME_OK) {
        return false;
    }
    *out_forward = intent.forward;
    return true;
}

/* A loaded asset replaces the bindings of the actions it names and leaves
 * the others on their defaults. */
TEST(simulation_bindings_asset_replaces_the_named_action) {
    static const char k_text[] = "version 1\nforward key i 0 1\n";
    InputBindings bindings;
    SimFixture sim;
    f32 forward = 0.0f;
    const char *err = NULL;
    u32 line = 0u;
    ASSERT_TRUE(input_bindings_parse(k_text, sizeof(k_text) - 1u, &bindings, &err, &line));
    ASSERT_TRUE(sim_fixture_init_bound(&sim, &bindings));
    ASSERT_TRUE(sim_forward_for_key(&sim, (i32)'i', &forward));
    ASSERT_FLOAT_EQ(forward, 1.0f, 1e-6f);
    sim_fixture_dispose(&sim);
    ASSERT_TRUE(sim_fixture_init_bound(&sim, &bindings));
    ASSERT_TRUE(sim_forward_for_key(&sim, (i32)'w', &forward));
    ASSERT_FLOAT_EQ(forward, 0.0f, 1e-6f);
    sim_fixture_dispose(&sim);
    /* back keeps its default 's' */
    ASSERT_TRUE(sim_fixture_init_bound(&sim, &bindings));
    ASSERT_TRUE(sim_forward_for_key(&sim, (i32)'s', &forward));
    ASSERT_FLOAT_EQ(forward, -1.0f, 1e-6f);
    sim_fixture_dispose(&sim);
    ASSERT_TRUE(sim_fixture_init(&sim));
    ASSERT_TRUE(sim_forward_for_key(&sim, (i32)'w', &forward));
    ASSERT_FLOAT_EQ(forward, 1.0f, 1e-6f);
    sim_fixture_dispose(&sim);
}

TEST(simulation_intent_prioritizes_crouch_over_prone) {
    SimFixture sim;
    ASSERT_TRUE(sim_fixture_init(&sim));
    CoreAppInputFrame frame;
    memset(&frame, 0, sizeof(frame));
    input_set_key(&frame.state, 'c', true);
    input_set_key(&frame.state, 'z', true);
    CoreAppMoveIntent intent;
    ASSERT_EQ(core_app_simulation_intent(sim.simulation, &frame, &intent), BREAK_RUNTIME_OK);
    ASSERT_EQ(intent.stance, BREAK_KERNEL_STANCE_CROUCH);
    input_set_key(&frame.state, 'c', false);
    ASSERT_EQ(core_app_simulation_intent(sim.simulation, &frame, &intent), BREAK_RUNTIME_OK);
    ASSERT_EQ(intent.stance, BREAK_KERNEL_STANCE_PRONE);
    input_set_key(&frame.state, 'z', false);
    ASSERT_EQ(core_app_simulation_intent(sim.simulation, &frame, &intent), BREAK_RUNTIME_OK);
    ASSERT_EQ(intent.stance, BREAK_KERNEL_STANCE_STAND);
    sim_fixture_dispose(&sim);
}

static u64 g_sim_ms_per_tick = 16u;

static bool sim_step(SimFixture *fixture, u32 tick,
                     const CoreAppScenarioEvent *events, u32 event_count) {
    CoreAppInputFrame frame;
    u32 i;
    if (core_app_input_begin_tick(fixture->input, tick,
                                  (u64)tick * g_sim_ms_per_tick) !=
        BREAK_RUNTIME_OK) {
        return false;
    }
    for (i = 0u; i < event_count; ++i) {
        if (core_app_input_apply(fixture->input, &events[i]) != BREAK_RUNTIME_OK) {
            return false;
        }
    }
    return core_app_input_frame(fixture->input, &frame) == BREAK_RUNTIME_OK &&
           core_app_simulation_tick(fixture->simulation, &frame) == BREAK_RUNTIME_OK;
}

static bool sim_run_key(SimFixture *fixture, u32 ticks) {
    CoreAppScenarioEvent down = event_key(1u, (i32)'w', 1);
    u32 tick;
    for (tick = 1u; tick <= ticks; ++tick) {
        if (!sim_step(fixture, tick, &down, tick == 1u ? 1u : 0u)) return false;
    }
    return true;
}

static bool sim_run_touch(SimFixture *fixture, u32 ticks) {
    CoreAppScenarioEvent drag[2];
    u32 tick;
    drag[0] = event_touch(1u, 3, CORE_APP_SCENARIO_TOUCH_DOWN, 0.5f, 0.5f);
    drag[1] = event_touch(1u, 3, CORE_APP_SCENARIO_TOUCH_MOVE, 0.5f, 0.3f);
    for (tick = 1u; tick <= ticks; ++tick) {
        if (!sim_step(fixture, tick, drag, tick == 1u ? 2u : 0u)) return false;
    }
    return true;
}

TEST(simulation_key_and_touch_drag_reach_same_position) {
    SimFixture key;
    SimFixture touch;
    Vec3 key_position;
    Vec3 touch_position;
    Vec3 *component;
    ASSERT_TRUE(sim_fixture_init(&key));
    ASSERT_TRUE(sim_fixture_init(&touch));
    ASSERT_TRUE(sim_run_key(&key, 180u));
    ASSERT_TRUE(sim_run_touch(&touch, 180u));
    ASSERT_EQ(core_app_simulation_user_position(key.simulation, &key_position),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_simulation_user_position(touch.simulation, &touch_position),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_simulation_tick_count(key.simulation), 180u);
    ASSERT_TRUE(key_position.e[2] > 2.0f);
    ASSERT_FLOAT_EQ(key_position.e[0], touch_position.e[0], 1e-5);
    ASSERT_FLOAT_EQ(key_position.e[1], touch_position.e[1], 1e-5);
    ASSERT_FLOAT_EQ(key_position.e[2], touch_position.e[2], 1e-5);
    component = (Vec3 *)world_get_component(key.world, key.user,
                                            BREAK_KERNEL_POSITION_COMPONENT);
    ASSERT_NOT_NULL(component);
    ASSERT_EQ(memcmp(component, &key_position, sizeof(Vec3)), 0);
    sim_fixture_dispose(&key);
    sim_fixture_dispose(&touch);
}

TEST(simulation_release_and_cancel_stop_on_next_tick) {
    SimFixture key;
    SimFixture touch;
    CoreAppScenarioEvent up = event_key(11u, (i32)'w', 0);
    CoreAppScenarioEvent cancel = event_touch(11u, 3, CORE_APP_SCENARIO_TOUCH_CANCEL,
                                              0.5f, 0.3f);
    Vec3 before;
    Vec3 after;
    ASSERT_TRUE(sim_fixture_init(&key));
    ASSERT_TRUE(sim_fixture_init(&touch));
    ASSERT_TRUE(sim_run_key(&key, 10u));
    ASSERT_EQ(core_app_simulation_user_position(key.simulation, &before),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(sim_step(&key, 11u, &up, 1u));
    ASSERT_EQ(core_app_simulation_user_position(key.simulation, &after),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabsf(after.e[0] - before.e[0]) < 1e-6f);
    ASSERT_TRUE(fabsf(after.e[2] - before.e[2]) < 1e-6f);
    ASSERT_TRUE(sim_run_touch(&touch, 10u));
    ASSERT_EQ(core_app_simulation_user_position(touch.simulation, &before),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(before.e[2] > 0.0f);
    ASSERT_TRUE(sim_step(&touch, 11u, &cancel, 1u));
    ASSERT_TRUE(sim_step(&touch, 12u, NULL, 0u));
    ASSERT_EQ(core_app_simulation_user_position(touch.simulation, &after),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabsf(after.e[0] - before.e[0]) < 1e-6f);
    ASSERT_TRUE(fabsf(after.e[2] - before.e[2]) < 1e-6f);
    sim_fixture_dispose(&key);
    sim_fixture_dispose(&touch);
}

/* The reference UpdateStats: inAir grows by the frame time while off the ground
 * and resets on landing. The fixture spawns the User above the floor. */
TEST(simulation_user_in_air_accumulates_and_resets_on_landing) {
    SimFixture fixture;
    CoreAppScenarioEvent jump = event_key(121u, 32, 1);
    f32 in_air = -1.0f;
    u32 tick;
    ASSERT_TRUE(sim_fixture_init(&fixture));
    ASSERT_EQ(core_app_simulation_user_in_air(fixture.simulation, &in_air), BREAK_RUNTIME_OK);
    ASSERT_EQ(in_air, 0.0f);
    ASSERT_TRUE(sim_step(&fixture, 1u, NULL, 0u));
    ASSERT_EQ(core_app_simulation_user_in_air(fixture.simulation, &in_air), BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(in_air, 1.0f / 60.0f, 1e-6f);
    ASSERT_TRUE(sim_step(&fixture, 2u, NULL, 0u));
    ASSERT_EQ(core_app_simulation_user_in_air(fixture.simulation, &in_air), BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(in_air, 2.0f / 60.0f, 1e-6f);
    for (tick = 3u; tick <= 120u; ++tick) ASSERT_TRUE(sim_step(&fixture, tick, NULL, 0u));
    ASSERT_EQ(core_app_simulation_user_in_air(fixture.simulation, &in_air), BREAK_RUNTIME_OK);
    ASSERT_EQ(in_air, 0.0f);
    ASSERT_TRUE(sim_step(&fixture, 121u, &jump, 1u));
    for (tick = 122u; tick <= 126u; ++tick) ASSERT_TRUE(sim_step(&fixture, tick, NULL, 0u));
    ASSERT_EQ(core_app_simulation_user_in_air(fixture.simulation, &in_air), BREAK_RUNTIME_OK);
    ASSERT_TRUE(in_air >= 0.05f);
    ASSERT_EQ(core_app_simulation_user_in_air(NULL, &in_air), BREAK_RUNTIME_INVALID);
    sim_fixture_dispose(&fixture);
}

TEST(simulation_repeated_runs_are_bitwise_identical) {
    SimFixture first;
    SimFixture second;
    Vec3 a;
    Vec3 b;
    ASSERT_TRUE(sim_fixture_init(&first));
    ASSERT_TRUE(sim_fixture_init(&second));
    ASSERT_TRUE(sim_run_key(&first, 120u));
    ASSERT_TRUE(sim_run_key(&second, 120u));
    ASSERT_EQ(core_app_simulation_user_position(first.simulation, &a),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_simulation_user_position(second.simulation, &b),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(memcmp(&a, &b, sizeof(a)), 0);
    sim_fixture_dispose(&first);
    sim_fixture_dispose(&second);
}

TEST(simulation_ignores_wall_clock_pacing) {
    SimFixture fast;
    SimFixture slow;
    Vec3 a;
    Vec3 b;
    ASSERT_TRUE(sim_fixture_init(&fast));
    ASSERT_TRUE(sim_fixture_init(&slow));
    g_sim_ms_per_tick = 8u;
    ASSERT_TRUE(sim_run_key(&fast, 90u));
    g_sim_ms_per_tick = 33u;
    ASSERT_TRUE(sim_run_key(&slow, 90u));
    g_sim_ms_per_tick = 16u;
    ASSERT_EQ(core_app_simulation_user_position(fast.simulation, &a),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_simulation_user_position(slow.simulation, &b),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(a.e[2] > 1.0f);
    ASSERT_EQ(memcmp(&a, &b, sizeof(a)), 0);
    sim_fixture_dispose(&fast);
    sim_fixture_dispose(&slow);
}

TEST(accumulator_caps_substeps_and_records_dropped_time) {
    CoreAppAccumulator accumulator;
    memset(&accumulator, 0, sizeof(accumulator));
    ASSERT_EQ(core_app_accumulator_advance(&accumulator, 10000000ull), 0u);
    ASSERT_EQ(accumulator.remainder_ns, 10000000ull);
    ASSERT_EQ(core_app_accumulator_advance(&accumulator, 10000000ull), 1u);
    ASSERT_EQ(accumulator.remainder_ns, 20000000ull - CORE_APP_FIXED_DT_NS);
    memset(&accumulator, 0, sizeof(accumulator));
    ASSERT_EQ(core_app_accumulator_advance(&accumulator, 1000000000ull),
              CORE_APP_MAX_SUBSTEPS);
    ASSERT_EQ(accumulator.dropped_ns, 51ull * CORE_APP_FIXED_DT_NS);
    ASSERT_EQ(accumulator.remainder_ns, 1000000000ull - 59ull * CORE_APP_FIXED_DT_NS);
}

static u32 level_user_view_test_bits(f32 value);

static CoreAppLevelUserIntent level_intent(u32 slot, u64 session, i32 ax, i32 ay) {
    CoreAppLevelUserIntent intent;
    memset(&intent, 0, sizeof(intent));
    intent.slot = slot;
    intent.flags = CORE_APP_LEVEL_USER_PRESENT | CORE_APP_LEVEL_USER_HAS_INPUT;
    intent.session = session;
    intent.ax = ax;
    intent.ay = ay;
    return intent;
}

TEST(level_user_view_target_allows_only_valid_dot_winner) {
    const Vec3 eye = vec3(0.0f, 0.0f, 0.0f);
    const Vec3 boundary = vec3(0.6f, 0.0f, 0.8f);
    CoreAppLevelUserIntent intent = level_intent(0u, 7u, 0, 0);
    ASSERT_FALSE(core_app_level_user_view_target_allows(NULL, eye, boundary));
    ASSERT_TRUE(core_app_level_user_view_target_allows(&intent, eye, eye));

    intent.view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED;
    ASSERT_FALSE(core_app_level_user_view_target_allows(&intent, eye, boundary));

    intent.view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;
    intent.view_direction[0] = 1.0f;
    ASSERT_TRUE(core_app_level_user_view_target_allows(&intent, eye, vec3(1.0f, 0.0f, 0.0f)));
    ASSERT_FALSE(core_app_level_user_view_target_allows(&intent, eye, vec3(-1.0f, 0.0f, 0.0f)));
    ASSERT_FALSE(core_app_level_user_view_target_allows(&intent, eye, eye));
    ASSERT_TRUE(core_app_level_user_view_target_allows(&intent, eye, vec3(1000.0f, 0.0f, 0.0f)));

    intent.view_direction[0] = 0.0f;
    intent.view_direction[2] = 1.0f;
    ASSERT_FALSE(core_app_level_user_view_target_allows(&intent, eye, boundary));
    ASSERT_TRUE(core_app_level_user_view_target_allows(&intent, eye, vec3(0.59f, 0.0f, 0.8f)));
    intent.view_direction[0] = 0.6f;
    intent.view_direction[2] = 0.8f;
    ASSERT_TRUE(core_app_level_user_view_target_allows(&intent, eye, boundary));
}

TEST(level_user_view_vehicle_fixture_uses_box_fallback_not_dot) {
    static const u32 expected_bits[3] = {3210656048u, 1050693244u, 1052966569u};
    const Vec3 eye = vec3(-3.35f, 0.25f, 0.0f);
    CoreAppLevelUserIntent intent = level_intent(0u, 7u, 0, 0);
    RigidBody chassis;
    AABB bounds;
    Vec3 target;
    Vec3 to_center;
    Vec3 to_target;
    f32 center_distance;
    f32 target_distance;
    f32 view_length;
    f32 center_dot;
    memset(&chassis, 0, sizeof(chassis));
    chassis.shape = SHAPE_BOX;
    chassis.position = vec3(-4.14908266f, 0.825474977f, 2.2f);
    chassis.half_extent = vec3(0.9f, 0.35f, 1.8f);
    chassis.orientation = QUAT_IDENTITY;
    target = vec3(chassis.position.e[0] - 0.8f, chassis.position.e[1],
                  chassis.position.e[2] - 1.5f);
    intent.view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;
    for (u32 axis = 0u; axis < 3u; ++axis) {
        memcpy(&intent.view_direction[axis], &expected_bits[axis], sizeof(expected_bits[axis]));
        ASSERT_EQ(level_user_view_test_bits(intent.view_direction[axis]), expected_bits[axis]);
    }
    ASSERT_TRUE(vehicle_chassis_world_aabb(&chassis, &bounds));
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_TRUE(bounds.min.e[axis] <= target.e[axis]);
        ASSERT_TRUE(target.e[axis] <= bounds.max.e[axis]);
        to_center.e[axis] = chassis.position.e[axis] - eye.e[axis];
        to_target.e[axis] = target.e[axis] - eye.e[axis];
    }
    ASSERT_NEQ(level_user_view_test_bits(target.e[0]),
               level_user_view_test_bits(chassis.position.e[0]));
    ASSERT_NEQ(level_user_view_test_bits(target.e[2]),
               level_user_view_test_bits(chassis.position.e[2]));
    center_distance = sqrtf(to_center.e[0] * to_center.e[0] +
                            to_center.e[1] * to_center.e[1] +
                            to_center.e[2] * to_center.e[2]);
    target_distance = sqrtf(to_target.e[0] * to_target.e[0] +
                            to_target.e[1] * to_target.e[1] +
                            to_target.e[2] * to_target.e[2]);
    view_length = sqrtf(intent.view_direction[0] * intent.view_direction[0] +
                        intent.view_direction[1] * intent.view_direction[1] +
                        intent.view_direction[2] * intent.view_direction[2]);
    center_dot = (to_center.e[0] * intent.view_direction[0] +
                  to_center.e[1] * intent.view_direction[1] +
                  to_center.e[2] * intent.view_direction[2]) /
                 (center_distance * view_length);
    ASSERT_FLOAT_EQ(target_distance, 1.837998f, 1e-6f);
    ASSERT_FLOAT_EQ(center_dot, 0.710799f, 1e-6f);
    ASSERT_FALSE(core_app_level_user_view_target_allows(&intent, eye, chassis.position));
    ASSERT_TRUE(core_app_level_user_view_segment_aabb_allows(
        &intent, eye, 3.0f, bounds));
}

TEST(level_user_view_segment_aabb_matches_reference_sat) {
    CoreAppLevelUserIntent intent = level_intent(0u, 7u, 0, 0);
    AABB bounds;
    AABB cube;
    AABB invalid;
    Vec3 eye = vec3(1.5f, 0.0f, -1.5f);
    bounds.min = vec3(-0.9f, -0.35f, -1.8f);
    bounds.max = vec3(0.9f, 0.35f, 1.8f);
    cube.min = vec3(-1.0f, -1.0f, -1.0f);
    cube.max = vec3(1.0f, 1.0f, 1.0f);
    intent.view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;
    intent.view_direction[0] = -1.0f;

    ASSERT_FALSE(core_app_level_user_view_target_allows(&intent, eye, vec3(0.0f, 0.0f, 0.0f)));
    ASSERT_TRUE(core_app_level_user_view_segment_aabb_allows(&intent, eye, 3.0f, bounds));
    eye.e[2] = -2.0f;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(&intent, eye, 3.0f, bounds));

    ASSERT_TRUE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(2.0f, 0.0f, 0.0f), 1.0f, cube));
    ASSERT_TRUE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(2.0f, 1.0f, -1.0f), 4.0f, cube));
    ASSERT_TRUE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(2.0f, 1.0f, -1.0f), 1.0f, cube));
    ASSERT_TRUE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, bounds));

    intent.view_direction[0] = 3.0f;
    intent.view_direction[1] = 2.0f;
    intent.view_direction[2] = 5.0f;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(-3.0f, -3.0f, -3.0f), 1.0f, cube));
    intent.view_direction[0] = 2.0f;
    intent.view_direction[1] = 3.0f;
    intent.view_direction[2] = 5.0f;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(-3.0f, -3.0f, -3.0f), 1.0f, cube));
    intent.view_direction[0] = 2.0f;
    intent.view_direction[1] = 5.0f;
    intent.view_direction[2] = 3.0f;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(-3.0f, -3.0f, -3.0f), 1.0f, cube));

    intent.view_direction[0] = -1.0f;
    intent.view_direction[1] = 0.0f;
    intent.view_direction[2] = 0.0f;
    invalid = bounds;
    invalid.min = vec3(-0.9f, 0.0f, -1.8f);
    invalid.max = vec3(0.9f, 0.0f, 1.8f);
    ASSERT_TRUE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(1.5f, 0.0f, -1.5f), 3.0f, invalid));
    invalid.min = vec3(0.0f, 0.0f, 0.0f);
    invalid.max = invalid.min;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, invalid));
    for (u32 i = 0; i < 3u; ++i) {
        f32 saved;
        invalid = bounds;
        saved = invalid.min.e[i];
        invalid.min.e[i] = invalid.max.e[i];
        invalid.max.e[i] = saved;
        ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
            &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, invalid));
    }

    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        NULL, vec3(0.0f, 0.0f, 0.0f), 3.0f, bounds));
    intent.view_flags = 0u;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, bounds));
    intent.view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, bounds));
    intent.view_flags = CORE_APP_LEVEL_USER_VIEW_VALID;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, bounds));
    intent.view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID | 4u;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, bounds));
    intent.view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;

    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), 0.0f, bounds));
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), -1.0f, bounds));
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), NAN, bounds));
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), INFINITY, bounds));
    intent.view_direction[0] = 0.0f;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, bounds));
    intent.view_direction[0] = 1e-7f;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, bounds));
    intent.view_direction[0] = -1.0f;

    for (u32 i = 0; i < 3u; ++i) {
        Vec3 bad_eye = vec3(0.0f, 0.0f, 0.0f);
        f32 saved = intent.view_direction[i];
        bad_eye.e[i] = NAN;
        ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(&intent, bad_eye, 3.0f, bounds));
        bad_eye.e[i] = INFINITY;
        ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(&intent, bad_eye, 3.0f, bounds));
        intent.view_direction[i] = NAN;
        ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
            &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, bounds));
        intent.view_direction[i] = INFINITY;
        ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
            &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, bounds));
        intent.view_direction[i] = saved;
        invalid = bounds;
        invalid.min.e[i] = NAN;
        ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
            &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, invalid));
        invalid = bounds;
        invalid.max.e[i] = NAN;
        ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
            &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, invalid));
        invalid = bounds;
        invalid.min.e[i] = INFINITY;
        ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
            &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, invalid));
        invalid = bounds;
        invalid.max.e[i] = INFINITY;
        ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
            &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, invalid));
    }

    intent.view_direction[0] = 1.0f;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(FLT_MAX, 0.0f, 0.0f), FLT_MAX, bounds));
    intent.view_direction[0] = -1.0f;
    invalid.min = vec3(-FLT_MAX, -FLT_MAX, -FLT_MAX);
    invalid.max = vec3(FLT_MAX, FLT_MAX, FLT_MAX);
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.0f, 0.0f, 0.0f), 3.0f, invalid));

    intent.view_direction[0] = 0.0f;
    intent.view_direction[2] = -2.0f;
    ASSERT_FALSE(core_app_level_user_view_segment_aabb_allows(
        &intent, vec3(0.5f, 0.0f, 2.0f), 0.5f, cube));
}

static bool level_users_fixture(SimFixture *fixture, CoreAppLevelUsers *users) {
    if (!sim_fixture_init(fixture)) return false;
    return core_app_level_users_reset(users, vec3(0.0f, 0.5f, 0.0f)) == BREAK_RUNTIME_OK;
}

TEST(level_users_join_at_the_slot_spawn_offset) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent intents[2];
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    intents[0] = level_intent(0u, 11u, 0, 0);
    intents[1] = level_intent(5u, 66u, 0, 0);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, intents, 2u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.rejected, 0u);
    ASSERT_EQ(events.leave_count, 0u);
    ASSERT_EQ(events.join_count, 2u);
    ASSERT_EQ(events.joins[0].slot, 0u);
    ASSERT_EQ(events.joins[0].session, 11u);
    ASSERT_FLOAT_EQ(events.joins[0].x, 0.9f, 1e-6);
    ASSERT_FLOAT_EQ(events.joins[0].y, 0.5f, 1e-6);
    ASSERT_FLOAT_EQ(events.joins[0].z, 0.0f, 1e-6);
    ASSERT_EQ(events.joins[1].slot, 5u);
    ASSERT_EQ(events.joins[1].session, 66u);
    ASSERT_FLOAT_EQ(events.joins[1].x, 0.9f * 6.0f, 1e-5);
    ASSERT_EQ(events.joins[1].flags & CORE_APP_LEVEL_USER_LIVE, CORE_APP_LEVEL_USER_LIVE);
    ASSERT_EQ(events.state_count, 2u);
    ASSERT_EQ(events.states[0].slot, 0u);
    ASSERT_EQ(events.states[1].slot, 5u);
    ASSERT_EQ(events.states[1].session, 66u);
    ASSERT_TRUE(users.slots[5].live);
    ASSERT_FALSE(users.slots[1].live);
    sim_fixture_dispose(&fixture);
}

TEST(level_users_forward_input_moves_on_the_floor) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent intent = level_intent(2u, 7u, 0, CORE_APP_PREDICTION_MAX_ACCEL);
    u32 tick;
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    for (tick = 0u; tick < 30u; ++tick) {
        ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(events.state_count, 1u);
        ASSERT_EQ(events.join_count, tick == 0u ? 1u : 0u);
    }
    ASSERT_EQ(events.states[0].slot, 2u);
    ASSERT_EQ(events.states[0].session, 7u);
    ASSERT_EQ(events.states[0].flags,
              CORE_APP_LEVEL_USER_LIVE | CORE_APP_LEVEL_USER_GROUNDED);
    ASSERT_FLOAT_EQ(events.states[0].x, 0.9f * 3.0f, 1e-5);
    ASSERT_FLOAT_EQ(events.states[0].y, 0.5f, 1e-3);
    ASSERT_TRUE(events.states[0].z > 2.0f);
    ASSERT_TRUE(users.slots[2].character.grounded);
    sim_fixture_dispose(&fixture);
}

/* Like the reference's network input handler (its PreUpdate), a frame
 * without a queued input moves the character with the last input it
 * consumed, not with a zero input; the step count advances every frame. */
TEST(level_users_idle_frames_reuse_the_last_input) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent strafe = level_intent(1u, 9u, CORE_APP_PREDICTION_MAX_ACCEL, 0);
    CoreAppLevelUserIntent idle = level_intent(1u, 9u, 0, 0);
    f32 x_after_input;
    idle.flags = CORE_APP_LEVEL_USER_PRESENT;
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &idle, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(users.slots[1].steps, 1u);
    ASSERT_FLOAT_EQ(events.states[0].x, 0.9f * 2.0f, 1e-6);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &strafe, 1u, &events),
              BREAK_RUNTIME_OK);
    x_after_input = events.states[0].x;
    ASSERT_TRUE(x_after_input > 0.9f * 2.0f);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &idle, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(events.states[0].x > x_after_input + 0.05f);
    ASSERT_EQ(events.applied[0].ax, 0);
    ASSERT_EQ(events.stepped_ax[0], CORE_APP_PREDICTION_MAX_ACCEL);
    ASSERT_EQ(users.slots[1].steps, 3u);
    ASSERT_EQ(users.slots[1].last_ax, CORE_APP_PREDICTION_MAX_ACCEL);
    sim_fixture_dispose(&fixture);
}

/* A leave and a rejoin start the step count and the last input over. */
TEST(level_users_rejoin_resets_steps_and_last_input) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent strafe = level_intent(0u, 4u, CORE_APP_PREDICTION_MAX_ACCEL, 0);
    CoreAppLevelUserIntent rejoin = level_intent(0u, 5u, 0, 0);
    rejoin.flags = CORE_APP_LEVEL_USER_PRESENT;
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &strafe, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &strafe, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(users.slots[0].steps, 2u);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &rejoin, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.join_count, 1u);
    ASSERT_EQ(users.slots[0].steps, 1u);
    ASSERT_EQ(users.slots[0].last_ax, 0);
    ASSERT_FLOAT_EQ(events.states[0].x, 0.9f, 1e-6);
    sim_fixture_dispose(&fixture);
}

TEST(level_users_leave_clears_the_slot) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent intents[2];
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    intents[0] = level_intent(1u, 21u, 0, 0);
    intents[1] = level_intent(3u, 41u, 0, 0);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, intents, 2u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intents[1], 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.leave_count, 1u);
    ASSERT_EQ(events.leaves[0].slot, 1u);
    ASSERT_EQ(events.leaves[0].session, 21u);
    ASSERT_EQ(events.leaves[0].flags & CORE_APP_LEVEL_USER_LIVE, 0u);
    ASSERT_EQ(events.join_count, 0u);
    ASSERT_EQ(events.state_count, 1u);
    ASSERT_EQ(events.states[0].slot, 3u);
    ASSERT_FALSE(users.slots[1].live);
    ASSERT_EQ(users.slots[1].session, 0u);
    intents[0].flags = 0u;
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, intents, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.applied_count, 0u);
    ASSERT_EQ(events.leave_count, 1u);
    ASSERT_EQ(events.leaves[0].slot, 3u);
    ASSERT_EQ(events.state_count, 0u);
    ASSERT_EQ(events.rejected, 0u);
    sim_fixture_dispose(&fixture);
}

TEST(level_users_session_change_is_a_leave_then_a_join) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent intent = level_intent(4u, 100u, 0, CORE_APP_PREDICTION_MAX_ACCEL);
    u32 tick;
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    for (tick = 0u; tick < 10u; ++tick) {
        ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
                  BREAK_RUNTIME_OK);
    }
    ASSERT_TRUE(events.states[0].z > 0.5f);
    intent.session = 101u;
    intent.ay = 0;
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.leave_count, 1u);
    ASSERT_EQ(events.leaves[0].slot, 4u);
    ASSERT_EQ(events.leaves[0].session, 100u);
    ASSERT_EQ(events.join_count, 1u);
    ASSERT_EQ(events.joins[0].slot, 4u);
    ASSERT_EQ(events.joins[0].session, 101u);
    ASSERT_FLOAT_EQ(events.joins[0].x, 0.9f * 5.0f, 1e-5);
    ASSERT_FLOAT_EQ(events.joins[0].z, 0.0f, 1e-6);
    ASSERT_EQ(events.state_count, 1u);
    ASSERT_EQ(events.states[0].session, 101u);
    ASSERT_FLOAT_EQ(events.states[0].z, 0.0f, 1e-6);
    sim_fixture_dispose(&fixture);
}

static u32 level_user_actor_class(SimFixture *fixture) {
    BreakKernelClassDesc desc;
    u32 class_id = 0u;
    memset(&desc, 0, sizeof(desc));
    desc.name = "RemoteUser";
    if (break_kernel_register_class(fixture->actor_runtime, &desc, &class_id) != BREAK_KERNEL_OK) {
        return 0u;
    }
    return class_id;
}

TEST(level_user_actors_follow_character_position) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserActors actors;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent intent = level_intent(0u, 7u, 0, 0);
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    u32 class_id = level_user_actor_class(&fixture);
    ASSERT_NEQ(class_id, 0u);
    memset(&actors, 0, sizeof(actors));
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_level_user_actors_sync(&actors, fixture.world, fixture.actor_runtime,
                                              class_id, &users),
              BREAK_RUNTIME_OK);
    Entity entity = actors.entities[0];
    ASSERT_TRUE(world_entity_exists(fixture.world, entity));
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(fixture.actor_runtime, entity, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, BREAK_KERNEL_DEFAULT_HEALTH);
    Vec3 *position = (Vec3 *)world_get_component(fixture.world, entity,
                                                 BREAK_KERNEL_POSITION_COMPONENT);
    ASSERT_NOT_NULL(position);
    ASSERT_FLOAT_EQ(position->e[0], 0.9f, 1e-6);
    ASSERT_FLOAT_EQ(position->e[1], 0.5f, 1e-6);
    ASSERT_FLOAT_EQ(position->e[2], 0.0f, 1e-6);
    users.slots[0].character.position = vec3(1.25f, 0.75f, 3.5f);
    ASSERT_EQ(core_app_level_user_actors_sync(&actors, fixture.world, fixture.actor_runtime,
                                              class_id, &users),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(actors.entities[0].index, entity.index);
    ASSERT_EQ(actors.entities[0].generation, entity.generation);
    ASSERT_FLOAT_EQ(position->e[0], 1.25f, 0.0f);
    ASSERT_FLOAT_EQ(position->e[1], 0.75f, 0.0f);
    ASSERT_FLOAT_EQ(position->e[2], 3.5f, 0.0f);
    ASSERT_EQ(core_app_level_user_actors_clear(&actors, fixture.actor_runtime), BREAK_RUNTIME_OK);
    sim_fixture_dispose(&fixture);
}

TEST(level_user_actors_match_slot_session_lifetime) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserActors actors;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent intent = level_intent(0u, 7u, 0, 0);
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    u32 class_id = level_user_actor_class(&fixture);
    ASSERT_NEQ(class_id, 0u);
    memset(&actors, 0, sizeof(actors));
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_level_user_actors_sync(&actors, fixture.world, fixture.actor_runtime,
                                              class_id, &users),
              BREAK_RUNTIME_OK);
    Entity first = actors.entities[0];
    intent.session = 8u;
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.leave_count, 1u);
    ASSERT_EQ(events.join_count, 1u);
    ASSERT_EQ(core_app_level_user_actors_sync(&actors, fixture.world, fixture.actor_runtime,
                                              class_id, &users),
              BREAK_RUNTIME_OK);
    Entity second = actors.entities[0];
    ASSERT_FALSE(world_entity_exists(fixture.world, first));
    ASSERT_TRUE(world_entity_exists(fixture.world, second));
    ASSERT_TRUE(first.index != second.index || first.generation != second.generation);
    ASSERT_EQ(actors.sessions[0], 8u);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, NULL, 0u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_level_user_actors_sync(&actors, fixture.world, fixture.actor_runtime,
                                              class_id, &users),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(world_entity_exists(fixture.world, second));
    ASSERT_EQ(actors.entities[0].index, 0u);
    ASSERT_EQ(actors.entities[0].generation, 0u);
    ASSERT_EQ(actors.sessions[0], 0u);
    sim_fixture_dispose(&fixture);
}

TEST(level_user_actors_clear_allows_a_fresh_level_join) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserActors actors;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent intent = level_intent(0u, 7u, 0, 0);
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    u32 class_id = level_user_actor_class(&fixture);
    ASSERT_NEQ(class_id, 0u);
    memset(&actors, 0, sizeof(actors));
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_level_user_actors_sync(&actors, fixture.world, fixture.actor_runtime,
                                              class_id, &users),
              BREAK_RUNTIME_OK);
    Entity old = actors.entities[0];
    ASSERT_EQ(core_app_level_user_actors_clear(&actors, fixture.actor_runtime), BREAK_RUNTIME_OK);
    ASSERT_FALSE(world_entity_exists(fixture.world, old));
    ASSERT_EQ(core_app_level_users_reset(&users, vec3(0.0f, 0.5f, 0.0f)), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_level_user_actors_sync(&actors, fixture.world, fixture.actor_runtime,
                                              class_id, &users),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(world_entity_exists(fixture.world, actors.entities[0]));
    ASSERT_TRUE(old.index != actors.entities[0].index ||
                old.generation != actors.entities[0].generation);
    ASSERT_EQ(core_app_level_user_actors_clear(&actors, fixture.actor_runtime), BREAK_RUNTIME_OK);
    sim_fixture_dispose(&fixture);
}

TEST(level_users_reject_invalid_intents) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent intents[8];
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    intents[0] = level_intent(CORE_APP_LEVEL_USERS_MAX, 1u, 0, 0);
    intents[1] = level_intent(2u, 3u, 0, 0);
    intents[2] = level_intent(2u, 4u, 0, 0);
    intents[3] = level_intent(1u, 5u, 0, 0);
    intents[4] = level_intent(3u, 0u, 0, 0);
    intents[5] = level_intent(4u, 6u, CORE_APP_PREDICTION_MAX_ACCEL + 1, 0);
    intents[6] = level_intent(5u, 7u, 0, -CORE_APP_PREDICTION_MAX_ACCEL - 1);
    intents[7] = level_intent(6u, 8u, -CORE_APP_PREDICTION_MAX_ACCEL,
                              CORE_APP_PREDICTION_MAX_ACCEL);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, intents, 8u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.rejected, 6u);
    ASSERT_EQ(events.applied_count, 2u);
    ASSERT_EQ(events.applied[0].slot, 2u);
    ASSERT_EQ(events.applied[0].session, 3u);
    ASSERT_EQ(events.applied[1].slot, 6u);
    ASSERT_EQ(events.applied[1].ax, -CORE_APP_PREDICTION_MAX_ACCEL);
    ASSERT_EQ(events.join_count, 2u);
    ASSERT_EQ(events.joins[0].slot, 2u);
    ASSERT_EQ(events.joins[0].session, 3u);
    ASSERT_EQ(events.joins[1].slot, 6u);
    ASSERT_FALSE(users.slots[3].live);
    ASSERT_FALSE(users.slots[4].live);
    ASSERT_FALSE(users.slots[5].live);
    ASSERT_EQ(core_app_level_users_apply(&users, NULL, intents, 1u, &events),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, NULL, 1u, &events),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_level_users_reset(&users, vec3(NAN, 0.0f, 0.0f)),
              BREAK_RUNTIME_INVALID);
    sim_fixture_dispose(&fixture);
}

TEST(level_users_report_interact_presses_as_edges) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent intent;
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    intent = level_intent(1u, 9u, 0, 0);
    intent.buttons = CORE_APP_LEVEL_USER_BUTTON_INTERACT;
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.interact_count, 1u);
    ASSERT_EQ(events.interact_slots[0], 1u);
    /* held: no second press; an intent without new input keeps the buttons */
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.interact_count, 0u);
    intent.flags = CORE_APP_LEVEL_USER_PRESENT;
    intent.buttons = 0u;
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.interact_count, 0u);
    /* released, then pressed again */
    intent = level_intent(1u, 9u, 0, 0);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.interact_count, 0u);
    intent.buttons = CORE_APP_LEVEL_USER_BUTTON_INTERACT;
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.interact_count, 1u);
    /* a new session in the slot starts released, so a held button presses */
    intent.session = 10u;
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.leave_count, 1u);
    ASSERT_EQ(events.join_count, 1u);
    ASSERT_EQ(events.interact_count, 1u);
    /* unknown button bits are rejected like an out-of-range axis */
    intent.buttons = 2u;
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.rejected, 1u);
    sim_fixture_dispose(&fixture);
}

TEST(level_users_seated_slot_keeps_input_and_counts_but_does_not_move) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent intent;
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    intent = level_intent(2u, 5u, 0, 0);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    const u64 steps = users.slots[2].steps;
    const Vec3 before = users.slots[2].character.position;
    users.slots[2].seated = true;
    intent = level_intent(2u, 5u, 8, -8);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    /* the step count still advances, so a client predicting this character
     * sees one step per consumed input and corrects to the seat instead of
     * resetting its predictor */
    ASSERT_EQ(users.slots[2].steps, steps + 1u);
    ASSERT_EQ(users.slots[2].last_ax, 8);
    ASSERT_EQ(users.slots[2].last_ay, -8);
    ASSERT_FLOAT_EQ(users.slots[2].character.position.e[0], before.e[0], 0.0f);
    ASSERT_FLOAT_EQ(users.slots[2].character.position.e[2], before.e[2], 0.0f);
    ASSERT_EQ(events.state_count, 1u);
    ASSERT_EQ(events.states[0].slot, 2u);
    ASSERT_EQ(events.stepped_ax[0], 8);
    /* a leave clears the seat with the rest of the slot */
    intent.session = 6u;
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &intent, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(users.slots[2].seated);
    sim_fixture_dispose(&fixture);
}

TEST(level_users_step_in_ascending_slot_order) {
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent intents[3];
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    intents[0] = level_intent(0u, 1u, 0, 0);
    intents[1] = level_intent(3u, 2u, 0, 0);
    intents[2] = level_intent(7u, 3u, 0, 0);
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, intents, 3u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.state_count, 3u);
    ASSERT_EQ(events.states[0].slot, 0u);
    ASSERT_EQ(events.states[1].slot, 3u);
    ASSERT_EQ(events.states[2].slot, 7u);
    ASSERT_EQ(events.states[2].session, 3u);
    sim_fixture_dispose(&fixture);
}

static CoreAppScenarioStatus parse_level_log(const char *text, CoreAppLevelUserLog *out) {
    return core_app_level_user_log_parse(text, strlen(text), out);
}

TEST(level_user_log_parses_header_and_entries) {
    CoreAppLevelUserLog log;
    memset(&log, 0, sizeof(log));
    ASSERT_EQ(parse_level_log("core-app-level-users 1\n", &log), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(log.entry_count, 0u);
    ASSERT_EQ(parse_level_log("core-app-level-users 1\n"
                              "1 5 0 77 1 -8 8\n"
                              "1 5 3 78 0 0 0\n"
                              "1 6 0 77 1 2 -3 1\n"
                              "2 9 0 79 1 0 1\n", &log),
              CORE_APP_SCENARIO_OK);
    ASSERT_EQ(log.entry_count, 4u);
    ASSERT_EQ(log.entries[0].intent.buttons, 0u);
    ASSERT_EQ(log.entries[2].intent.buttons, CORE_APP_LEVEL_USER_BUTTON_INTERACT);
    ASSERT_EQ(log.entries[0].generation, 1u);
    ASSERT_EQ(log.entries[0].tick, 5u);
    ASSERT_EQ(log.entries[0].intent.slot, 0u);
    ASSERT_EQ(log.entries[0].intent.session, 77u);
    ASSERT_EQ(log.entries[0].intent.flags,
              CORE_APP_LEVEL_USER_PRESENT | CORE_APP_LEVEL_USER_HAS_INPUT);
    ASSERT_EQ(log.entries[0].intent.ax, -8);
    ASSERT_EQ(log.entries[0].intent.ay, 8);
    ASSERT_EQ(log.entries[1].intent.slot, 3u);
    ASSERT_EQ(log.entries[1].intent.flags, CORE_APP_LEVEL_USER_PRESENT);
    ASSERT_EQ(log.entries[2].tick, 6u);
    ASSERT_EQ(log.entries[2].intent.ay, -3);
    ASSERT_EQ(log.entries[3].generation, 2u);
    ASSERT_EQ(log.entries[3].tick, 9u);
    core_app_level_user_log_clear(&log);
    ASSERT_EQ(log.entry_count, 0u);
    ASSERT_TRUE(log.entries == NULL);
}

TEST(level_user_log_rejects_invalid_files_without_partial_entries) {
    static const char *const rejected[] = {
        "",
        "core-app-level-users 2\n1 1 0 1 1 0 0\n",
        "core-app-scenario 1\n",
        "core-app-level-users 1\n1 1 0 1 1 9 0\n",
        "core-app-level-users 1\n1 1 0 1 1 0 -9\n",
        "core-app-level-users 1\n1 1 8 1 1 0 0\n",
        "core-app-level-users 1\n1 1 2 1 1 0 0\n1 1 2 2 1 0 0\n",
        "core-app-level-users 1\n1 1 3 1 1 0 0\n1 1 2 2 1 0 0\n",
        "core-app-level-users 1\n1 5 0 1 1 0 0\n1 4 0 1 1 0 0\n",
        "core-app-level-users 1\n2 5 0 1 1 0 0\n1 6 0 1 1 0 0\n",
        "core-app-level-users 1\n2 5 1 1 1 0 0\n1 5 2 1 1 0 0\n",
        "core-app-level-users 1\n1 1 0 0 1 0 0\n",
        "core-app-level-users 1\n0 1 0 1 1 0 0\n",
        "core-app-level-users 1\n1 0 0 1 1 0 0\n",
        "core-app-level-users 1\n1 1 0 1 2 0 0\n",
        "core-app-level-users 1\n1 1 0 1 1 0\n",
        "core-app-level-users 1\n1 1 0 1 1 0 0 0 0\n",
        "core-app-level-users 1\n1 1 0 1 1 0 0 2\n",
        "core-app-level-users 1\n1  1 0 1 1 0 0\n",
        "core-app-level-users 1\n1 1 0 1 1 0 x\n"
    };
    CoreAppLevelUserLog log;
    u32 i;
    memset(&log, 0, sizeof(log));
    for (i = 0u; i < sizeof(rejected) / sizeof(rejected[0]); ++i) {
        CoreAppScenarioStatus status = parse_level_log(rejected[i], &log);
        if (status != CORE_APP_SCENARIO_INVALID) {
            printf("  level user log accepted case %u\n", i);
            ASSERT_TRUE(false);
        }
        ASSERT_EQ(log.entry_count, 0u);
        ASSERT_TRUE(log.entries == NULL);
    }
}

TEST(level_user_log_caps_size_and_entries) {
    CoreAppLevelUserLog log;
    char *text = (char *)malloc(CORE_APP_LEVEL_USER_LOG_MAX_BYTES + 64u);
    usize used;
    u32 i;
    memset(&log, 0, sizeof(log));
    ASSERT_NOT_NULL(text);
    used = (usize)snprintf(text, 64u, "core-app-level-users 1\n");
    for (i = 0u; i < CORE_APP_LEVEL_USER_LOG_MAX_ENTRIES; ++i) {
        used += (usize)snprintf(text + used, 64u, "1 %u %u 1 0 0 0\n",
                                i / CORE_APP_LEVEL_USERS_MAX + 1u,
                                i % CORE_APP_LEVEL_USERS_MAX);
        ASSERT_TRUE(used <= CORE_APP_LEVEL_USER_LOG_MAX_BYTES);
    }
    ASSERT_EQ(core_app_level_user_log_parse(text, used, &log), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(log.entry_count, CORE_APP_LEVEL_USER_LOG_MAX_ENTRIES);
    ASSERT_EQ(log.entries[CORE_APP_LEVEL_USER_LOG_MAX_ENTRIES - 1u].tick,
              CORE_APP_LEVEL_USER_LOG_MAX_ENTRIES / CORE_APP_LEVEL_USERS_MAX);
    core_app_level_user_log_clear(&log);
    used += (usize)snprintf(text + used, 64u, "1 %u 0 1 0 0 0\n",
                            CORE_APP_LEVEL_USER_LOG_MAX_ENTRIES / CORE_APP_LEVEL_USERS_MAX + 1u);
    ASSERT_TRUE(used <= CORE_APP_LEVEL_USER_LOG_MAX_BYTES);
    ASSERT_EQ(core_app_level_user_log_parse(text, used, &log), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(log.entry_count, 0u);
    memset(text, ' ', CORE_APP_LEVEL_USER_LOG_MAX_BYTES + 1u);
    memcpy(text, "core-app-level-users 1\n", 23u);
    ASSERT_EQ(core_app_level_user_log_parse(text, CORE_APP_LEVEL_USER_LOG_MAX_BYTES + 1u,
                                            &log),
              CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(log.entry_count, 0u);
    free(text);
}

TEST(level_user_log_loads_a_file) {
    char path[512];
    CoreAppLevelUserLog log;
    FILE *file;
    memset(&log, 0, sizeof(log));
    test_tmp(path, sizeof(path), "core_app_level_user_log");
    file = fopen(path, "wb");
    ASSERT_NOT_NULL(file);
    fputs("core-app-level-users 1\n3 12 1 9 1 4 -4\n", file);
    fclose(file);
    ASSERT_EQ(core_app_level_user_log_load(path, &log), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(log.entry_count, 1u);
    ASSERT_EQ(log.entries[0].generation, 3u);
    ASSERT_EQ(log.entries[0].intent.ax, 4);
    core_app_level_user_log_clear(&log);
    remove(path);
    ASSERT_EQ(core_app_level_user_log_load(path, &log), CORE_APP_SCENARIO_IO);
    ASSERT_EQ(log.entry_count, 0u);
}

static CoreAppResourceTable *resource_table_new(void) {
    CoreAppResourceTable *table = (CoreAppResourceTable *)calloc(1u, sizeof(*table));
    if (table) core_app_resource_table_init(table);
    return table;
}

TEST(resource_late_completion_after_reload_is_stale) {
    CoreAppResourceTable *table = resource_table_new();
    const u8 old_bytes[4] = {1u, 2u, 3u, 4u};
    const u8 new_bytes[4] = {9u, 8u, 7u, 6u};
    u32 slot_a = UINT32_MAX;
    u32 slot_b = UINT32_MAX;
    u64 request_a = 0u;
    u64 request_b = 0u;
    ASSERT_NOT_NULL(table);
    ASSERT_EQ(core_app_resource_request(table, 1u, &slot_a, &request_a), BREAK_RUNTIME_OK);
    ASSERT_NEQ(request_a, 0u);
    ASSERT_EQ(core_app_resource_retire_generation(table, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_resource_request(table, 2u, &slot_b, &request_b), BREAK_RUNTIME_OK);
    ASSERT_EQ(slot_b, slot_a);
    ASSERT_NEQ(request_b, request_a);
    ASSERT_EQ(core_app_resource_complete(table, slot_a, request_a, 1u, old_bytes, 4u),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(table->stale_completions, 1u);
    ASSERT_EQ(table->slots[slot_b].state, CORE_APP_RESOURCE_PENDING);
    ASSERT_EQ(table->slots[slot_b].byte_count, 0u);
    ASSERT_EQ(core_app_resource_complete(table, slot_b, request_b, 1u, old_bytes, 4u),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(table->stale_completions, 2u);
    ASSERT_EQ(core_app_resource_complete(table, slot_b, request_b, 2u, new_bytes, 4u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(table->slots[slot_b].state, CORE_APP_RESOURCE_LIVE);
    ASSERT_EQ(table->slots[slot_b].version, 1u);
    ASSERT_EQ(memcmp(table->slots[slot_b].bytes, new_bytes, 4u), 0);
    ASSERT_EQ(core_app_resource_complete(table, slot_b, request_b, 2u, old_bytes, 4u),
              BREAK_RUNTIME_STALE);
    ASSERT_EQ(memcmp(table->slots[slot_b].bytes, new_bytes, 4u), 0);
    ASSERT_EQ(table->slots[slot_b].version, 1u);
    free(table);
}

TEST(resource_failed_staging_keeps_live_bytes) {
    CoreAppResourceTable *table = resource_table_new();
    const u8 bytes[4] = {5u, 5u, 5u, 5u};
    u8 huge[CORE_APP_RESOURCE_MAX_BYTES + 1u];
    u32 slot = UINT32_MAX;
    u64 request = 0u;
    memset(huge, 0xEE, sizeof(huge));
    ASSERT_NOT_NULL(table);
    ASSERT_EQ(core_app_resource_request(table, 3u, &slot, &request), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_resource_complete(table, slot, request, 3u, bytes, 4u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_resource_reload(table, slot, 3u, &request), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_resource_complete(table, slot, request, 3u, huge, sizeof(huge)),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(table->slots[slot].state, CORE_APP_RESOURCE_LIVE);
    ASSERT_EQ(table->slots[slot].version, 1u);
    ASSERT_EQ(table->slots[slot].byte_count, 4u);
    ASSERT_EQ(memcmp(table->slots[slot].bytes, bytes, 4u), 0);
    free(table);
}

TEST(resource_table_overload_does_not_touch_live_slots) {
    CoreAppResourceTable *table = resource_table_new();
    CoreAppResourceTable *before = (CoreAppResourceTable *)calloc(1u, sizeof(*before));
    u32 slot = UINT32_MAX;
    u64 request = 0u;
    u32 i;
    ASSERT_NOT_NULL(table);
    ASSERT_NOT_NULL(before);
    for (i = 0u; i < CORE_APP_RESOURCE_SLOTS; ++i) {
        u8 byte = (u8)i;
        ASSERT_EQ(core_app_resource_request(table, 4u, &slot, &request), BREAK_RUNTIME_OK);
        ASSERT_EQ(slot, i);
        ASSERT_EQ(core_app_resource_complete(table, slot, request, 4u, &byte, 1u),
                  BREAK_RUNTIME_OK);
    }
    memcpy(before, table, sizeof(*before));
    slot = 77u;
    request = 77u;
    ASSERT_EQ(core_app_resource_request(table, 4u, &slot, &request), BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(slot, 77u);
    ASSERT_EQ(request, 77u);
    ASSERT_EQ(memcmp(table->slots, before->slots, sizeof(table->slots)), 0);
    ASSERT_EQ(table->overloads, 1u);
    free(before);
    free(table);
}

static FILE *audio_trace_open(void) {
    return test_tmpfile();
}

static void audio_trace_read(FILE *trace, char *out, usize capacity) {
    usize used = 0u;
    if (!trace || !out || capacity == 0u) return;
    fflush(trace);
    rewind(trace);
    for (;;) {
        size_t read = fread(out + used, 1u, capacity - 1u - used, trace);
        used += (usize)read;
        if (read == 0u || used >= capacity - 1u) break;
    }
    out[used] = '\0';
}

TEST(audio_queue_admits_two_hundred_fifty_six_commands) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(core_app_audio_start(&audio, trace), BREAK_RUNTIME_OK);
    ASSERT_EQ(CORE_APP_AUDIO_QUEUE_CAPACITY, 256u);
    for (u32 i = 0u; i < CORE_APP_AUDIO_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_LISTENER, 1u), BREAK_RUNTIME_OK);
    }
    ASSERT_EQ(audio.count, CORE_APP_AUDIO_QUEUE_CAPACITY);
    ASSERT_EQ(audio.overloads, 0u);
    fclose(trace);
}

TEST(audio_full_queue_reports_overload_and_keeps_oldest) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(core_app_audio_start(&audio, trace), BREAK_RUNTIME_OK);
    for (u32 i = 0u; i < CORE_APP_AUDIO_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_LISTENER, 1u), BREAK_RUNTIME_OK);
    }
    ASSERT_EQ(audio.commands[audio.head].sequence, 1u);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_LISTENER, 1u), BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(audio.overloads, 1u);
    ASSERT_EQ(audio.count, CORE_APP_AUDIO_QUEUE_CAPACITY);
    ASSERT_EQ(audio.commands[audio.head].sequence, 1u);
    ASSERT_EQ(core_app_audio_drain_record(&audio, 1u), BREAK_RUNTIME_TIMEOUT);
    ASSERT_EQ(audio.count, CORE_APP_AUDIO_QUEUE_CAPACITY - 1u);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_LISTENER, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.count, CORE_APP_AUDIO_QUEUE_CAPACITY);
    fclose(trace);
}

TEST(audio_record_trace_keeps_command_order_and_generation) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    char text[4096];
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(core_app_audio_start(&audio, trace), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_LISTENER, 3u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_PLAY_3D, 3u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_POSITION, 3u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_STOP, 3u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_record(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio kind=listener generation=3 sequence=1 source=0 sound=none\n"));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio kind=play_3d generation=3 sequence=2 source=1 sound=chaser\n"));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio kind=position generation=3 sequence=3 source=1 sound=chaser\n"));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio kind=stop generation=3 sequence=4 source=1 sound=chaser\n"));
    fclose(trace);
}

TEST(audio_source_generation_rejects_late_stop_for_new_level) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(core_app_audio_start(&audio, trace), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_PLAY_3D, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_record(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    u32 old_slot = audio.play_slots[0].slot;
    ASSERT_NEQ(old_slot, CORE_APP_AUDIO_SOURCE_INVALID);
    ASSERT_EQ(audio.play_slots[0].generation, 1u);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_STOP, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_record(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.stale_commands, 0u);
    ASSERT_EQ(audio.play_slots[0].slot, CORE_APP_AUDIO_SOURCE_INVALID);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_PLAY_3D, 2u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_record(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.play_slots[0].slot, old_slot);
    ASSERT_EQ(audio.play_slots[0].generation, 2u);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_STOP, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_record(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.stale_commands, 1u);
    ASSERT_EQ(audio.play_slots[0].slot, old_slot);
    ASSERT_EQ(audio.play_slots[0].generation, 2u);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_STOP, 2u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_record(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.stale_commands, 1u);
    ASSERT_EQ(audio.play_slots[0].slot, CORE_APP_AUDIO_SOURCE_INVALID);
    fclose(trace);
}

TEST(audio_shutdown_drains_and_refuses_new_commands) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(core_app_audio_start(&audio, trace), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_LISTENER, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_stop_admission(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_LISTENER, 1u), BREAK_RUNTIME_CLOSED);
    ASSERT_EQ(core_app_audio_stop_producers(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_close_queues(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_join(&audio), BREAK_RUNTIME_TIMEOUT);
    ASSERT_EQ(core_app_audio_drain_record(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_join(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_destroy(&audio), BREAK_RUNTIME_OK);
    fclose(trace);
}

TEST(audio_null_mode_accepts_commands_without_a_trace) {
    CoreAppAudio audio;
    ASSERT_EQ(core_app_audio_start_null(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_LISTENER, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_null(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_stop_admission(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_stop_producers(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_close_queues(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_join(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_destroy(&audio), BREAK_RUNTIME_OK);
}

TEST(audio_device_mode_reports_unavailable_and_degrades_to_null) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    char text[4096];
    ASSERT_NOT_NULL(trace);
    /* miniaudio's Null backend opens without hardware, so it is the
     * deterministic stand-in for a host with no playback device. */
    ASSERT_EQ(core_app_audio_start_device_backend(&audio, trace, false, CORE_APP_SOURCE_ASSET_DIR,
                                                  AUDIO_BACKEND_NULL),
              BREAK_RUNTIME_UNAVAILABLE);
    ASSERT_EQ(audio.mode, CORE_APP_AUDIO_BACKEND_NULL);
    ASSERT_EQ(audio.device_fallbacks, 1u);
    ASSERT_TRUE(audio.system == NULL);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio mode=device result=unavailable backend=Null fallback=null\n"));
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_LISTENER, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_stop_admission(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_stop_producers(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_close_queues(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_record(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_join(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_destroy(&audio), BREAK_RUNTIME_OK);
    fclose(trace);
}

TEST(audio_device_required_mode_fails_when_no_device_exists) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    char text[4096];
    ASSERT_EQ(core_app_audio_start_device_backend(&audio, trace, true, CORE_APP_SOURCE_ASSET_DIR,
                                                  AUDIO_BACKEND_NULL),
              BREAK_RUNTIME_UNAVAILABLE);
    ASSERT_EQ(audio.device_fallbacks, 0u);
    ASSERT_TRUE(audio.system == NULL);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio mode=device result=unavailable backend=Null fallback=none\n"));
    fclose(trace);
}

/* A FAKE system has no device and must never be reported as one either. */
TEST(audio_device_mode_rejects_a_system_without_a_device) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    char text[4096];
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(core_app_audio_start_device_backend(&audio, trace, true, CORE_APP_SOURCE_ASSET_DIR,
                                                  AUDIO_BACKEND_FAKE),
              BREAK_RUNTIME_UNAVAILABLE);
    ASSERT_TRUE(audio.system == NULL);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio mode=device result=unavailable backend=fake fallback=none\n"));
    fclose(trace);
}

TEST(audio_device_mode_rejects_an_unknown_device_name) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    char text[4096];
    ASSERT_NOT_NULL(trace);
    /* the rejection does not depend on hardware and is never degraded */
    ASSERT_EQ(core_app_audio_start_device_named(&audio, trace, false, CORE_APP_SOURCE_ASSET_DIR,
                                                AUDIO_BACKEND_NULL, "no such speaker"),
              BREAK_RUNTIME_REJECTED);
    ASSERT_TRUE(audio.system == NULL);
    ASSERT_EQ(audio.device_fallbacks, 0u);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text,
        "COREAPPTRACE version=1 event=audio mode=device result=rejected reason=device_name\n"));
    ASSERT_TRUE(strstr(text, "result=unavailable") == NULL);
    fclose(trace);

    trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(core_app_audio_start_device_named(&audio, trace, true, CORE_APP_SOURCE_ASSET_DIR,
                                                AUDIO_BACKEND_FAKE, "fake"),
              BREAK_RUNTIME_REJECTED);
    ASSERT_TRUE(audio.system == NULL);
    fclose(trace);
}

/* The named Null device opens, but it is still not a playback device. */
TEST(audio_device_mode_named_null_device_is_unavailable) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    char text[4096];
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(core_app_audio_start_device_named(&audio, trace, true, CORE_APP_SOURCE_ASSET_DIR,
                                                AUDIO_BACKEND_NULL, "NULL Playback Device"),
              BREAK_RUNTIME_UNAVAILABLE);
    ASSERT_TRUE(audio.system == NULL);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio mode=device result=unavailable backend=Null fallback=none\n"));
    fclose(trace);
}

static void audio_shutdown(CoreAppAudio *audio) {
    ASSERT_EQ(core_app_audio_stop_admission(audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_stop_producers(audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_close_queues(audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_join(audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_destroy(audio), BREAK_RUNTIME_OK);
}

/* The device drain must turn each queued command into the matching
 * AudioSystem call. A FAKE system has no hardware but real sources, so the
 * listener position and the source handles are observable. */
TEST(audio_device_drain_drives_the_audio_system) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    char text[8192];
    ASSERT_NOT_NULL(trace);
    AudioSystem *system = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    ASSERT_NOT_NULL(system);
    ASSERT_EQ(core_app_audio_start_system(&audio, trace, system, CORE_APP_SOURCE_ASSET_DIR),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.mode, CORE_APP_AUDIO_BACKEND_DEVICE);

    ASSERT_EQ(core_app_audio_enqueue_at(&audio, CORE_APP_AUDIO_LISTENER, 4u,
                                        vec3(1.0f, 2.0f, 3.0f)), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue_at(&audio, CORE_APP_AUDIO_PLAY_3D, 4u,
                                        vec3(5.0f, 0.0f, 0.0f)), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(system->listener_pos.e[0], 1.0f, 1e-6);
    ASSERT_FLOAT_EQ(system->listener_pos.e[1], 2.0f, 1e-6);
    ASSERT_FLOAT_EQ(system->listener_pos.e[2], 3.0f, 1e-6);
    u32 slot = audio.play_slots[0].slot;
    ASSERT_NEQ(slot, CORE_APP_AUDIO_SOURCE_INVALID);
    u32 handle = audio.device_sources[slot - 1u];
    ASSERT_TRUE(handle != 0u);
    ASSERT_FALSE(audio_source_at_end(system, handle));
    ASSERT_EQ(audio.device_plays, 1u);

    ASSERT_EQ(core_app_audio_enqueue_at(&audio, CORE_APP_AUDIO_POSITION, 4u,
                                        vec3(6.0f, 0.0f, 0.0f)), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.device_moves, 1u);
    ASSERT_EQ(audio.device_sources[slot - 1u], handle);

    /* A STOP from another level's generation never reaches the device. */
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_STOP, 3u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.device_stops, 0u);
    ASSERT_FALSE(audio_source_at_end(system, handle));

    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_STOP, 4u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.device_stops, 1u);
    ASSERT_EQ(audio.device_sources[slot - 1u], 0u);
    ASSERT_TRUE(audio_source_at_end(system, handle));

    audio_shutdown(&audio);
    ASSERT_TRUE(audio.system == NULL);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text, "event=audio mode=device result=ready backend=fake"));
    ASSERT_NOT_NULL(strstr(text, "listener_updates=1 plays=1 moves=1 stops=1 evictions=0 "
                                 "item_plays=0 owner_thread=0 device_recoveries=0 device_reopen_failures=0 device_switches=0"
                                 " device_switch_rejected=0 device_switch_failures=0\n"));
    fclose(trace);
}

/* The movie fade-out volume (the reference CSoundSystem::SetMovieFadeoutVolume,
 * which every non-movie sound's CalcSoundVolume multiplies in): on a device
 * it is the master fader, so a source already playing is muted too; record
 * mode traces it in queue order. */
TEST(audio_world_volume_sets_the_master_fader) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    char text[8192];
    ASSERT_NOT_NULL(trace);
    AudioSystem *system = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    ASSERT_NOT_NULL(system);
    ASSERT_EQ(core_app_audio_start_system(&audio, trace, system, CORE_APP_SOURCE_ASSET_DIR),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_PLAY_3D, 4u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_set_world_volume(&audio, 0.0f), BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(audio_bus_gain(system, AUDIO_BUS_MASTER), 1.0f, 1e-6);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(audio_bus_gain(system, AUDIO_BUS_MASTER), 0.0f, 1e-6);
    ASSERT_EQ(core_app_audio_set_world_volume(&audio, 1.0f), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(audio_bus_gain(system, AUDIO_BUS_MASTER), 1.0f, 1e-6);
    ASSERT_EQ(core_app_audio_set_world_volume(&audio, -1.0f), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_audio_set_world_volume(&audio, 2.0f), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_audio_set_world_volume(NULL, 1.0f), BREAK_RUNTIME_INVALID);
    audio_shutdown(&audio);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text, "event=audio kind=world_volume sequence=2 volume=0\n"));
    ASSERT_NOT_NULL(strstr(text, "event=audio kind=world_volume sequence=3 volume=1\n"));
    ASSERT_EQ(core_app_audio_set_world_volume(&audio, 1.0f), BREAK_RUNTIME_CLOSED);
    fclose(trace);
}

/* When every slot is taken a new PLAY_3D reuses one; the source it displaces
 * must be stopped, not leaked on the device. */
TEST(audio_device_slot_reuse_stops_the_displaced_source) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    AudioSystem *system = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    ASSERT_NOT_NULL(system);
    ASSERT_EQ(core_app_audio_start_system(&audio, trace, system, CORE_APP_SOURCE_ASSET_DIR),
              BREAK_RUNTIME_OK);
    for (u64 generation = 1u; generation <= CORE_APP_AUDIO_SOURCE_SLOTS; ++generation) {
        ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_PLAY_3D, generation),
                  BREAK_RUNTIME_OK);
    }
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    u32 first = audio.device_sources[0];
    ASSERT_TRUE(first != 0u);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_PLAY_3D,
                                     CORE_APP_AUDIO_SOURCE_SLOTS + 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.device_plays, CORE_APP_AUDIO_SOURCE_SLOTS + 1u);
    ASSERT_EQ(audio.device_evictions, 1u);
    ASSERT_TRUE(audio_source_at_end(system, first));
    ASSERT_TRUE(audio.device_sources[0] != first);
    audio_shutdown(&audio);
    fclose(trace);
}

/* A STOP queued for a level whose slot is reclaimed before the STOP drains
 * must not stop the new owner's source on the device. */
TEST(audio_device_stale_stop_never_reaches_a_reclaimed_slot) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    AudioSystem *system = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    ASSERT_NOT_NULL(system);
    ASSERT_EQ(core_app_audio_start_system(&audio, trace, system, CORE_APP_SOURCE_ASSET_DIR),
              BREAK_RUNTIME_OK);
    for (u64 generation = 1u; generation <= CORE_APP_AUDIO_SOURCE_SLOTS; ++generation) {
        ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_PLAY_3D, generation),
                  BREAK_RUNTIME_OK);
    }
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    /* STOP for generation 1 resolves to slot 1; the next PLAY_3D reclaims
     * that slot for a new generation before the STOP is drained. */
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_STOP, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_PLAY_3D,
                                     CORE_APP_AUDIO_SOURCE_SLOTS + 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.stale_commands, 1u);
    ASSERT_EQ(audio.device_stops, 0u);
    ASSERT_EQ(audio.device_evictions, 1u);
    ASSERT_EQ(audio.play_slots[0].generation, CORE_APP_AUDIO_SOURCE_SLOTS + 1u);
    ASSERT_FALSE(audio_source_at_end(system, audio.device_sources[0]));
    audio_shutdown(&audio);
    fclose(trace);
}

static void audio_start_owned(CoreAppAudio *audio, FILE *trace, AudioSystem **out) {
    AudioSystem *system = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    ASSERT_NOT_NULL(system);
    ASSERT_EQ(core_app_audio_start_system_owned(audio, trace, system,
                                                CORE_APP_SOURCE_ASSET_DIR),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(audio->owner != NULL);
    *out = system;
}

/* With an owner thread the frame only enqueues: every AudioSystem call is
 * made by the owner, none by the thread that produced the commands. */
TEST(audio_owner_thread_makes_every_device_call) {
    CoreAppAudio audio;
    AudioSystem *system = NULL;
    FILE *trace = audio_trace_open();
    char text[8192];
    ASSERT_NOT_NULL(trace);
    audio_start_owned(&audio, trace, &system);
    ASSERT_EQ(core_app_audio_enqueue_at(&audio, CORE_APP_AUDIO_LISTENER, 4u,
                                        vec3(1.0f, 2.0f, 3.0f)), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue_at(&audio, CORE_APP_AUDIO_PLAY_3D, 4u,
                                        vec3(5.0f, 0.0f, 0.0f)), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue_at(&audio, CORE_APP_AUDIO_POSITION, 4u,
                                        vec3(6.0f, 0.0f, 0.0f)), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_flush(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.count, 0u);
    ASSERT_EQ(audio.device_plays, 1u);
    ASSERT_EQ(audio.device_moves, 1u);
    ASSERT_EQ(audio.device_calls_on_owner, 3u);
    ASSERT_EQ(audio.device_calls_off_owner, 0u);
    ASSERT_FLOAT_EQ(system->listener_pos.e[0], 1.0f, 1e-6);
    ASSERT_FLOAT_EQ(system->listener_pos.e[2], 3.0f, 1e-6);
    audio_shutdown(&audio);
    ASSERT_TRUE(audio.system == NULL);
    ASSERT_TRUE(audio.owner == NULL);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text, "listener_updates=1 plays=1 moves=1 stops=0 evictions=0 "
                                 "item_plays=0 owner_thread=1 device_recoveries=0 device_reopen_failures=0 device_switches=0"
                                 " device_switch_rejected=0 device_switch_failures=0\n"));
    fclose(trace);
}

/* A running system switches its playback device on the owner thread: by
 * name, refused for a name no device has (the old device keeps playing),
 * and back to the default. */
TEST(audio_owner_thread_switches_the_playback_device) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    char text[8192];
    ASSERT_NOT_NULL(trace);
    AudioSystem *system = audio_system_create_ex(AUDIO_BACKEND_NULL);
    ASSERT_NOT_NULL(system);
    ASSERT_EQ(core_app_audio_start_system_owned(&audio, trace, system,
                                                CORE_APP_SOURCE_ASSET_DIR),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_request_device(&audio, "NULL Playback Device"), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_request_device(&audio, "no such speaker"), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_request_device(&audio, NULL), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_flush(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.device_switches, 2u);
    ASSERT_EQ(audio.device_switch_rejected, 1u);
    ASSERT_EQ(audio.device_switch_failures, 0u);
    ASSERT_EQ(audio.device_calls_on_owner, 3u);
    ASSERT_EQ(audio.device_calls_off_owner, 0u);
    audio_shutdown(&audio);
    audio_trace_read(trace, text, sizeof(text));
    const char *named = strstr(text,
        "COREAPPTRACE version=1 event=audio_device result=switched device=NULL_Playback_Device\n");
    const char *refused = strstr(text,
        "COREAPPTRACE version=1 event=audio_device result=rejected reason=device_name\n");
    const char *back = strstr(text,
        "COREAPPTRACE version=1 event=audio_device result=switched device=default\n");
    ASSERT_NOT_NULL(named);
    ASSERT_NOT_NULL(refused);
    ASSERT_NOT_NULL(back);
    ASSERT_TRUE(named < refused && refused < back);
    ASSERT_NOT_NULL(strstr(text, " device_switches=2 device_switch_rejected=1"
                                 " device_switch_failures=0\n"));
    fclose(trace);
}

/* Record and null modes have no device to switch: the request is refused
 * and nothing is queued. */
TEST(audio_device_request_is_rejected_without_a_device) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(core_app_audio_start(&audio, trace), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_request_device(&audio, "NULL Playback Device"),
              BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(core_app_audio_request_device(&audio, NULL), BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(audio.count, 0u);
    ASSERT_EQ(core_app_audio_request_device(NULL, NULL), BREAK_RUNTIME_INVALID);
    audio_shutdown(&audio);
    fclose(trace);
}

/* join must not drop queued commands: the owner drains everything first. */
TEST(audio_owner_thread_drains_the_queue_before_join) {
    CoreAppAudio audio;
    AudioSystem *system = NULL;
    FILE *trace = audio_trace_open();
    char text[16384];
    ASSERT_NOT_NULL(trace);
    audio_start_owned(&audio, trace, &system);
    for (u64 generation = 1u; generation <= CORE_APP_AUDIO_SOURCE_SLOTS; ++generation) {
        ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_PLAY_3D, generation),
                  BREAK_RUNTIME_OK);
    }
    audio_shutdown(&audio);
    ASSERT_EQ(audio.device_plays, CORE_APP_AUDIO_SOURCE_SLOTS);
    ASSERT_EQ(audio.device_calls_off_owner, 0u);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text, "kind=play_3d generation=8 sequence=8 source=8 sound=chaser\n"));
    ASSERT_NOT_NULL(strstr(text, "plays=8 moves=0 stops=0 evictions=0 item_plays=0 owner_thread=1 "
                                 "device_recoveries=0 device_reopen_failures=0 device_switches=0"
                                 " device_switch_rejected=0 device_switch_failures=0\n"));
    fclose(trace);
}

/* The generation check still runs on the owner: a STOP for a level whose
 * slot another level already reclaimed is counted stale and never reaches the
 * device. The reclaiming PLAY_3D is queued first, so the outcome does not
 * depend on when the owner drains; the variant where the STOP resolves its
 * slot before the reclaim is audio_device_stale_stop_never_reaches_a_reclaimed_slot,
 * which drains synchronously. */
TEST(audio_owner_thread_keeps_the_stale_stop_check) {
    CoreAppAudio audio;
    AudioSystem *system = NULL;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    audio_start_owned(&audio, trace, &system);
    for (u64 generation = 1u; generation <= CORE_APP_AUDIO_SOURCE_SLOTS; ++generation) {
        ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_PLAY_3D, generation),
                  BREAK_RUNTIME_OK);
    }
    ASSERT_EQ(core_app_audio_flush(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_PLAY_3D,
                                     CORE_APP_AUDIO_SOURCE_SLOTS + 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_STOP, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_flush(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.stale_commands, 1u);
    ASSERT_EQ(audio.device_stops, 0u);
    ASSERT_EQ(audio.device_evictions, 1u);
    ASSERT_FALSE(audio_source_at_end(system, audio.device_sources[0]));
    audio_shutdown(&audio);
    fclose(trace);
}

/* A frame drain with the owner never waits for the device, even with a
 * full queue; the owner works the backlog off on its own. */
TEST(audio_owner_thread_rejects_a_frame_drain_wait) {
    CoreAppAudio audio;
    AudioSystem *system = NULL;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    audio_start_owned(&audio, trace, &system);
    u32 admitted = 0u;
    for (u32 i = 0u; i < CORE_APP_AUDIO_QUEUE_CAPACITY; ++i) {
        BreakRuntimeError result = core_app_audio_enqueue_at(
            &audio, CORE_APP_AUDIO_LISTENER, 2u, vec3((f32)i, 0.0f, 0.0f));
        ASSERT_TRUE(result == BREAK_RUNTIME_OK || result == BREAK_RUNTIME_OVERLOAD);
        if (result == BREAK_RUNTIME_OK) admitted++;
        ASSERT_EQ(core_app_audio_drain_device(&audio, 0u), BREAK_RUNTIME_OK);
    }
    audio_shutdown(&audio);
    ASSERT_EQ(audio.device_listener_updates, (u64)admitted);
    ASSERT_EQ(audio.device_listener_updates + audio.overloads,
              (u64)CORE_APP_AUDIO_QUEUE_CAPACITY);
    ASSERT_EQ(audio.device_calls_off_owner, 0u);
    fclose(trace);
}

#define AUDIO_STRESS_PRODUCERS 4u
#define AUDIO_STRESS_COMMANDS 4096u

typedef struct AudioStressProducer {
    CoreAppAudio *audio;
    PlatformThread thread;
    u64 generation;
    u64 overloads;
    u64 unexpected;
} AudioStressProducer;

static PLATFORM_THREAD_RET audio_stress_produce(PLATFORM_THREAD_ARG arg) {
    AudioStressProducer *producer = (AudioStressProducer *)arg;
    for (u32 i = 0u; i < AUDIO_STRESS_COMMANDS; ++i) {
        for (;;) {
            BreakRuntimeError result = core_app_audio_enqueue_at(
                producer->audio, CORE_APP_AUDIO_LISTENER, producer->generation,
                vec3((f32)i, 0.0f, 0.0f));
            if (result == BREAK_RUNTIME_OK) break;
            if (result != BREAK_RUNTIME_OVERLOAD) {
                producer->unexpected++;
                break;
            }
            producer->overloads++;
            platform_thread_yield();
        }
    }
    return PLATFORM_THREAD_RETURN;
}

/* Several producers keep the 256-entry queue full while the owner drains it
 * and the frame keeps calling the non-waiting drain. Every command is
 * executed exactly once, in the order its sequence number was assigned, and
 * every OVERLOAD a producer saw is counted. */
TEST(audio_owner_thread_survives_concurrent_full_queue_producers) {
    CoreAppAudio audio;
    AudioSystem *system = NULL;
    AudioStressProducer producers[AUDIO_STRESS_PRODUCERS];
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    audio_start_owned(&audio, trace, &system);
    for (u32 p = 0u; p < AUDIO_STRESS_PRODUCERS; ++p) {
        memset(&producers[p], 0, sizeof(producers[p]));
        producers[p].audio = &audio;
        producers[p].generation = p + 1u;
        ASSERT_TRUE(platform_thread_create(&producers[p].thread, audio_stress_produce,
                                           &producers[p]));
    }
    for (u32 i = 0u; i < 2000u; ++i) {
        ASSERT_EQ(core_app_audio_drain_device(&audio, 0u), BREAK_RUNTIME_OK);
        platform_thread_yield();
    }
    u64 seen_overloads = 0u;
    for (u32 p = 0u; p < AUDIO_STRESS_PRODUCERS; ++p) {
        platform_thread_join(producers[p].thread);
        ASSERT_EQ(producers[p].unexpected, 0u);
        seen_overloads += producers[p].overloads;
    }
    audio_shutdown(&audio);
    const u64 total = (u64)AUDIO_STRESS_PRODUCERS * AUDIO_STRESS_COMMANDS;
    ASSERT_EQ(audio.device_listener_updates, total);
    ASSERT_EQ(audio.overloads, seen_overloads);
    ASSERT_EQ(audio.device_calls_off_owner, 0u);

    u64 per_generation[AUDIO_STRESS_PRODUCERS + 1u] = {0u};
    u64 expected_sequence = 1u;
    u64 lines = 0u;
    char line[256];
    fflush(trace);
    rewind(trace);
    while (fgets(line, sizeof(line), trace)) {
        unsigned long long generation = 0u;
        unsigned long long sequence = 0u;
        const char *event = strstr(line, "event=audio kind=listener ");
        if (!event) continue;
        ASSERT_EQ(sscanf(event, "event=audio kind=listener generation=%llu sequence=%llu",
                         &generation, &sequence), 2);
        ASSERT_EQ((u64)sequence, expected_sequence);
        ASSERT_TRUE(generation >= 1u && generation <= AUDIO_STRESS_PRODUCERS);
        per_generation[generation]++;
        expected_sequence++;
        lines++;
    }
    ASSERT_EQ(lines, total);
    for (u32 p = 1u; p <= AUDIO_STRESS_PRODUCERS; ++p) {
        ASSERT_EQ(per_generation[p], (u64)AUDIO_STRESS_COMMANDS);
    }
    fclose(trace);
}

/* The chaser loop and the item pick-up are two sources of one level: each
 * sound claims its own slot, and a STOP ends only the sound it names. */
TEST(audio_sound_selection_keeps_two_sources_per_level) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    char text[4096];
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(core_app_audio_start(&audio, trace), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_PLAY_3D, 5u,
                                           CORE_APP_AUDIO_SOUND_CHASER, vec3(1.0f, 0.0f, 0.0f)),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_PLAY_3D, 5u,
                                           CORE_APP_AUDIO_SOUND_ITEM, vec3(0.0f, 0.0f, 2.0f)),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_POSITION, 5u,
                                           CORE_APP_AUDIO_SOUND_CHASER, vec3(2.0f, 0.0f, 0.0f)),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_STOP, 5u,
                                           CORE_APP_AUDIO_SOUND_ITEM, vec3(0.0f, 0.0f, 0.0f)),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_record(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio kind=play_3d generation=5 sequence=1 source=1 sound=chaser\n"));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio kind=play_3d generation=5 sequence=2 source=2 sound=item\n"));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio kind=position generation=5 sequence=3 source=1 sound=chaser\n"));
    ASSERT_NOT_NULL(strstr(text,
        "event=audio kind=stop generation=5 sequence=4 source=2 sound=item\n"));
    ASSERT_EQ(audio.stale_commands, 0u);
    ASSERT_EQ(audio.play_slots[0].slot, 1u);
    ASSERT_EQ(audio.play_slots[0].sound, CORE_APP_AUDIO_SOUND_CHASER);
    ASSERT_EQ(audio.play_slots[1].slot, CORE_APP_AUDIO_SOURCE_INVALID);
    /* With the item slot retired, an item POSITION finds nothing to move. */
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_POSITION, 5u,
                                           CORE_APP_AUDIO_SOUND_ITEM, vec3(0.0f, 0.0f, 0.0f)),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_record(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.stale_commands, 1u);
    fclose(trace);
}

TEST(audio_enqueue_sound_rejects_mismatched_sound) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    Vec3 origin = vec3(0.0f, 0.0f, 0.0f);
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(core_app_audio_start(&audio, trace), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_LISTENER, 1u,
                                           CORE_APP_AUDIO_SOUND_ITEM, origin),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_PLAY_3D, 1u,
                                           CORE_APP_AUDIO_SOUND_NONE, origin),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_STOP, 1u,
                                           (CoreAppAudioSound)99, origin),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(audio.count, 0u);
    ASSERT_EQ(audio.next_sequence, 1u);
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_LISTENER, 1u,
                                           CORE_APP_AUDIO_SOUND_NONE, origin),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.count, 1u);
    fclose(trace);
}

/* The device plays the file the event chose: two distinct sources, and the
 * item one is counted on its own. */
TEST(audio_device_plays_the_sound_chosen_by_the_event) {
    CoreAppAudio audio;
    FILE *trace = audio_trace_open();
    char text[8192];
    ASSERT_NOT_NULL(trace);
    AudioSystem *system = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    ASSERT_NOT_NULL(system);
    ASSERT_EQ(core_app_audio_start_system(&audio, trace, system, CORE_APP_SOURCE_ASSET_DIR),
              BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(strstr(audio.sound_paths[CORE_APP_AUDIO_SOUND_CHASER], "/tone.wav"));
    ASSERT_NOT_NULL(strstr(audio.sound_paths[CORE_APP_AUDIO_SOUND_ITEM], "/chime.wav"));
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_PLAY_3D, 6u,
                                           CORE_APP_AUDIO_SOUND_CHASER, vec3(1.0f, 0.0f, 0.0f)),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_PLAY_3D, 6u,
                                           CORE_APP_AUDIO_SOUND_ITEM, vec3(0.0f, 0.0f, 3.0f)),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    u32 chaser = audio.device_sources[0];
    u32 item = audio.device_sources[1];
    ASSERT_TRUE(chaser != 0u);
    ASSERT_TRUE(item != 0u);
    ASSERT_TRUE(chaser != item);
    ASSERT_EQ(audio.device_plays, 2u);
    ASSERT_EQ(audio.device_failures, 0u);
    ASSERT_EQ(audio.device_plays_by_sound[CORE_APP_AUDIO_SOUND_CHASER], 1u);
    ASSERT_EQ(audio.device_plays_by_sound[CORE_APP_AUDIO_SOUND_ITEM], 1u);
    ASSERT_EQ(core_app_audio_enqueue_sound(&audio, CORE_APP_AUDIO_STOP, 6u,
                                           CORE_APP_AUDIO_SOUND_CHASER, vec3(0.0f, 0.0f, 0.0f)),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(audio_source_at_end(system, chaser));
    ASSERT_FALSE(audio_source_at_end(system, item));
    audio_shutdown(&audio);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text, "plays=2 moves=0 stops=1 evictions=0 item_plays=1 "
                                 "owner_thread=0 device_recoveries=0 device_reopen_failures=0 device_switches=0"
                                 " device_switch_rejected=0 device_switch_failures=0\n"));
    fclose(trace);
}

/* Without an owner the drain is synchronous: flush reports the backlog. */
TEST(audio_flush_without_owner_reports_the_backlog) {
    CoreAppAudio audio;
    ASSERT_EQ(core_app_audio_start_null(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_flush(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_enqueue(&audio, CORE_APP_AUDIO_LISTENER, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_flush(&audio), BREAK_RUNTIME_TIMEOUT);
    ASSERT_EQ(core_app_audio_drain_null(&audio, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_flush(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_flush(NULL), BREAK_RUNTIME_INVALID);
}

/* Draining the device queue without a device is a caller error. */
TEST(audio_device_drain_requires_a_device) {
    CoreAppAudio audio;
    ASSERT_EQ(core_app_audio_start_null(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, 1u), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_audio_start_system(&audio, NULL, NULL, CORE_APP_SOURCE_ASSET_DIR),
              BREAK_RUNTIME_INVALID);
}

static void audio_start_recovering(CoreAppAudio *audio, FILE *trace, AudioSystem **out,
                                   u32 interval_ms, u32 max_failures) {
    AudioSystem *system = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    ASSERT_NOT_NULL(system);
    ASSERT_EQ(core_app_audio_start_system(audio, trace, system, CORE_APP_SOURCE_ASSET_DIR),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio->reopen_interval_ms, 100u);
    ASSERT_EQ(audio->max_reopen_failures, 50u);
    audio->reopen_interval_ms = interval_ms;
    audio->max_reopen_failures = max_failures;
    *out = system;
}

TEST(audio_device_drain_reopens_a_lost_playback_device) {
    CoreAppAudio audio;
    AudioSystem *system = NULL;
    FILE *trace = audio_trace_open();
    char text[8192];
    ASSERT_NOT_NULL(trace);
    audio_start_recovering(&audio, trace, &system, 0u, 3u);
    ASSERT_EQ(audio_system_simulate_event(system, AUDIO_SYSTEM_EVENT_DEVICE_LOST), AUDIO_OK);
    ASSERT_EQ(core_app_audio_enqueue_at(&audio, CORE_APP_AUDIO_LISTENER, 4u,
                                        vec3(1.0f, 2.0f, 3.0f)), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(audio_system_lost(system));
    ASSERT_EQ(audio.device_recoveries, 1u);
    ASSERT_EQ(audio.device_reopen_failures, 0u);
    ASSERT_EQ(audio.device_listener_updates, 1u);
    audio_shutdown(&audio);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text, "owner_thread=0 device_recoveries=1 device_reopen_failures=0 device_switches=0"
                                 " device_switch_rejected=0 device_switch_failures=0\n"));
    fclose(trace);
}

TEST(audio_device_refused_reopens_fail_the_drain_at_the_limit) {
    CoreAppAudio audio;
    AudioSystem *system = NULL;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    audio_start_recovering(&audio, trace, &system, 0u, 3u);
    ASSERT_EQ(audio_system_simulate_event(system, AUDIO_SYSTEM_EVENT_DEVICE_LOST), AUDIO_OK);
    for (u32 i = 0u; i < 2u; ++i) {
        ASSERT_EQ(audio_system_simulate_event(system, AUDIO_SYSTEM_EVENT_REOPEN_REFUSED),
                  AUDIO_OK);
    }
    /* commands keep reaching the system while it is lost */
    ASSERT_EQ(core_app_audio_enqueue_at(&audio, CORE_APP_AUDIO_LISTENER, 4u,
                                        vec3(1.0f, 0.0f, 0.0f)), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.device_reopen_failures, 1u);
    ASSERT_EQ(audio.device_listener_updates, 1u);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.device_reopen_failures, 2u);
    ASSERT_EQ(audio.device_recoveries, 0u);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.device_recoveries, 1u);
    ASSERT_FALSE(audio_system_lost(system));
    /* a recovery resets the consecutive count: three more refusals end the
     * run on the third, not the first */
    ASSERT_EQ(audio_system_simulate_event(system, AUDIO_SYSTEM_EVENT_DEVICE_LOST), AUDIO_OK);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(audio_system_simulate_event(system, AUDIO_SYSTEM_EVENT_REOPEN_REFUSED),
                  AUDIO_OK);
    }
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_FAILED);
    ASSERT_EQ(audio.device_reopen_failures, 5u);
    ASSERT_EQ(audio.device_recoveries, 1u);
    audio_shutdown(&audio);
    fclose(trace);
}

TEST(audio_device_reopen_attempts_wait_for_the_interval) {
    CoreAppAudio audio;
    AudioSystem *system = NULL;
    FILE *trace = audio_trace_open();
    ASSERT_NOT_NULL(trace);
    audio_start_recovering(&audio, trace, &system, 10000u, 3u);
    ASSERT_EQ(audio_system_simulate_event(system, AUDIO_SYSTEM_EVENT_DEVICE_LOST), AUDIO_OK);
    ASSERT_EQ(audio_system_simulate_event(system, AUDIO_SYSTEM_EVENT_REOPEN_REFUSED), AUDIO_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, CORE_APP_AUDIO_QUEUE_CAPACITY),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.device_reopen_failures, 1u);
    ASSERT_EQ(audio.device_recoveries, 0u);
    ASSERT_TRUE(audio_system_lost(system));
    audio_shutdown(&audio);
    fclose(trace);
}

TEST(audio_owner_thread_reopens_a_lost_playback_device) {
    CoreAppAudio audio;
    AudioSystem *system = NULL;
    FILE *trace = audio_trace_open();
    char text[8192];
    ASSERT_NOT_NULL(trace);
    audio_start_owned(&audio, trace, &system);
    ASSERT_EQ(audio.reopen_interval_ms, 100u);
    audio.reopen_interval_ms = 0u;
    ASSERT_EQ(audio_system_simulate_event(system, AUDIO_SYSTEM_EVENT_DEVICE_LOST), AUDIO_OK);
    ASSERT_EQ(core_app_audio_enqueue_at(&audio, CORE_APP_AUDIO_LISTENER, 4u,
                                        vec3(1.0f, 2.0f, 3.0f)), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_drain_device(&audio, 1u), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_audio_flush(&audio), BREAK_RUNTIME_OK);
    ASSERT_EQ(audio.device_recoveries, 1u);
    ASSERT_FALSE(audio_system_lost(system));
    ASSERT_EQ(audio.device_calls_off_owner, 0u);
    audio_shutdown(&audio);
    audio_trace_read(trace, text, sizeof(text));
    ASSERT_NOT_NULL(strstr(text, "owner_thread=1 device_recoveries=1 device_reopen_failures=0 device_switches=0"
                                 " device_switch_rejected=0 device_switch_failures=0\n"));
    fclose(trace);
}


/* ---- Level users through core_app_run (Task 2) ---- */

typedef struct LevelUserProbe {
    /* 0: no intents; 1: slot 2 joins on tick 1 with ay=8 and leaves after
     * tick 3; 2: invalid entries every tick. */
    int mode;
    u32 intent_calls;
    u32 states_calls;
    u32 last_states;
    u32 character_calls;
    u32 character_live_calls;
    u32 character_physics_calls;
    u32 first_character_intent_calls;
    u64 character_generation;
    f32 first_character_z;
} LevelUserProbe;

static BreakRuntimeError level_user_probe_start(void *user, FILE *trace) {
    (void)user;
    (void)trace;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError level_user_probe_destroy(void *user) {
    (void)user;
    return BREAK_RUNTIME_OK;
}

static u32 level_user_probe_intents(void *user, u32 tick, CoreAppLevelUserIntent *out,
                                    u32 capacity) {
    LevelUserProbe *probe = (LevelUserProbe *)user;
    (void)capacity;
    probe->intent_calls++;
    if (probe->mode == 0) return 0u;
    memset(out, 0, sizeof(*out) * 2u);
    if (probe->mode == 3) {
        for (u32 i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
            memset(&out[i], 0, sizeof(out[i]));
            out[i].slot = i;
            out[i].flags = CORE_APP_LEVEL_USER_PRESENT | CORE_APP_LEVEL_USER_HAS_INPUT;
            out[i].session = i + 1u;
            out[i].ax = (i32)i;
            out[i].ay = 1;
        }
        return CORE_APP_LEVEL_USERS_MAX;
    }
    if (probe->mode == 2) {
        out[0].slot = 8u;
        out[0].flags = CORE_APP_LEVEL_USER_PRESENT;
        out[0].session = 4u;
        out[1].slot = 1u;
        out[1].flags = CORE_APP_LEVEL_USER_PRESENT;
        out[1].session = 4u;
        out[1].ax = CORE_APP_PREDICTION_MAX_ACCEL + 1;
        return 2u;
    }
    if (tick > 3u) return 0u;
    out[0].slot = 2u;
    out[0].flags = CORE_APP_LEVEL_USER_PRESENT | CORE_APP_LEVEL_USER_HAS_INPUT;
    out[0].session = 5u;
    out[0].ax = 3;
    out[0].ay = 8;
    return 1u;
}

static void level_user_probe_states(void *user, u32 tick, u64 generation,
                                    const CoreAppLevelUserState *states, u32 count) {
    LevelUserProbe *probe = (LevelUserProbe *)user;
    (void)tick;
    (void)generation;
    (void)states;
    probe->states_calls++;
    probe->last_states = count;
}

static void level_user_probe_character_prediction(void *user, u64 generation,
                                                  const CoreAppLevelUsers *users,
                                                  const PhysicsWorld *physics) {
    LevelUserProbe *probe = (LevelUserProbe *)user;
    const CoreAppLevelUserSlot *slot = &users->slots[2];
    probe->character_calls++;
    probe->character_generation = generation;
    if (probe->character_calls == 1u) {
        probe->first_character_intent_calls = probe->intent_calls;
        probe->first_character_z = slot->character.position.e[2];
    }
    if (slot->live && slot->session == 5u) probe->character_live_calls++;
    if (physics && physics->count != 0u) probe->character_physics_calls++;
}

typedef struct LevelUserRunConfig {
    bool network;
    bool with_intents;
    bool with_states;
    bool with_character_prediction;
    const char *record_path;
    const char *replay_path;
    const char *input_bindings_path;
} LevelUserRunConfig;

static void level_user_run(const LevelUserRunConfig *run, LevelUserProbe *probe,
                           BreakRuntimeError *out_result, int *out_exit_code,
                           const char *scenario_text) {
    char scenario_path[512];
    char trace_path[512];
    FILE *scenario_file;
    CoreAppNetworkHooks hooks;
    CoreAppConfig config;
    memset(&hooks, 0, sizeof(hooks));
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_level_users_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_level_users_trace");
    (void)remove(scenario_path);
    (void)remove(trace_path);
    scenario_file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(scenario_file);
    ASSERT_TRUE(fputs(scenario_text, scenario_file) >= 0);
    ASSERT_EQ(fclose(scenario_file), 0);
    hooks.user = probe;
    hooks.start = level_user_probe_start;
    hooks.tick = half_world_network_tick;
    hooks.stop_admission = half_world_network_noop;
    hooks.stop_producers = half_world_network_noop;
    hooks.drain = half_world_network_noop;
    hooks.destroy = level_user_probe_destroy;
    if (run->with_intents) hooks.level_user_intents = level_user_probe_intents;
    if (run->with_states) hooks.level_user_states = level_user_probe_states;
    if (run->with_character_prediction)
        hooks.character_prediction = level_user_probe_character_prediction;
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.network = run->network;
    config.network_hooks = run->network ? &hooks : NULL;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.level_users_record_path = run->record_path;
    config.level_users_replay_path = run->replay_path;
    config.input_bindings_path = run->input_bindings_path;
    *out_result = core_app_run(&config, out_exit_code);
    (void)remove(scenario_path);
}

/* Core trace lines with the network/keyring diagnostics removed, exactly the
 * lines the networked-vs-offline comparison uses. */
static size_t level_user_core_trace(char *out, size_t cap) {
    char trace_path[512];
    char line[1024];
    FILE *trace;
    size_t used = 0u;
    test_tmp(trace_path, sizeof(trace_path), "core_app_level_users_trace");
    trace = fopen(trace_path, "rb");
    if (!trace) return 0u;
    while (fgets(line, (int)sizeof(line), trace)) {
        const char *event = strstr(line, "event=");
        /* network/keyring lines belong to the transport, and event=memory
         * samples process RSS: none of them repeat run to run */
        if (event && (strncmp(event, "event=network", 13u) == 0 ||
                      strncmp(event, "event=keyring", 13u) == 0 ||
                      strncmp(event, "event=memory ", 13u) == 0)) {
            continue;
        }
        if (used + strlen(line) + 1u >= cap) {
            /* never let a truncated prefix pass as a whole-trace comparison */
            fclose(trace);
            return (size_t)-1;
        }
        memcpy(out + used, line, strlen(line));
        used += strlen(line);
        out[used] = '\0';
    }
    fclose(trace);
    return used;
}

static const char k_level_user_scenario[] =
    "core-app-scenario 1\n"
    "seed 12648430\n"
    "fixed-dt-ns 16666667\n"
    "1 level\n"
    "6 quit\n";

TEST(level_user_intents_without_states_is_rejected) {
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    run.network = true;
    run.with_intents = true;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
}

TEST(level_user_states_without_intents_is_rejected) {
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    run.network = true;
    run.with_states = true;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
}

TEST(level_users_zero_intents_matches_the_plain_trace) {
    char plain[65536];
    char hooked[65536];
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    memset(plain, 0, sizeof(plain));
    memset(hooked, 0, sizeof(hooked));
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_TRUE(level_user_core_trace(plain, sizeof(plain)) > 0u);
    run.network = true;
    run.with_intents = true;
    run.with_states = true;
    probe.mode = 0;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(level_user_core_trace(hooked, sizeof(hooked)), strlen(plain));
    ASSERT_STR_EQ(hooked, plain);
    ASSERT_EQ(probe.intent_calls, 5u);
    ASSERT_EQ(probe.states_calls, 5u);
    ASSERT_EQ(probe.last_states, 0u);
    ASSERT_TRUE(strstr(hooked, "event=level_user") == NULL);
}

TEST(level_users_character_callback_runs_after_real_apply) {
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    run.network = true;
    run.with_intents = true;
    run.with_states = true;
    run.with_character_prediction = true;
    probe.mode = 1;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(probe.character_calls, 5u);
    ASSERT_EQ(probe.character_live_calls, 3u);
    ASSERT_EQ(probe.character_physics_calls, 5u);
    ASSERT_EQ(probe.first_character_intent_calls, 1u);
    ASSERT_TRUE(probe.first_character_z > 0.0f);
    ASSERT_EQ(probe.character_generation, 1u);
}

TEST(level_users_record_replays_to_the_same_trace) {
    char networked[65536];
    char replayed[65536];
    char record_path[512];
    char line[1024];
    FILE *record;
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    memset(networked, 0, sizeof(networked));
    memset(replayed, 0, sizeof(replayed));
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    test_tmp(record_path, sizeof(record_path), "core_app_level_users_record");
    (void)remove(record_path);
    run.network = true;
    run.with_intents = true;
    run.with_states = true;
    run.record_path = record_path;
    probe.mode = 1;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(level_user_core_trace(networked, sizeof(networked)), strlen(networked));
    ASSERT_TRUE(strstr(networked, "event=level_user_join tick=1") != NULL);
    ASSERT_TRUE(strstr(networked, "event=level_user_leave tick=4") != NULL);
    ASSERT_TRUE(strstr(networked, "event=level_user tick=1") != NULL);
    ASSERT_TRUE(probe.last_states == 0u);
    record = fopen(record_path, "rb");
    ASSERT_NOT_NULL(record);
    ASSERT_NOT_NULL(fgets(line, (int)sizeof(line), record));
    ASSERT_STR_EQ(line, "core-app-level-users 1\n");
    ASSERT_NOT_NULL(fgets(line, (int)sizeof(line), record));
    ASSERT_TRUE(strstr(line, " 1 2 5 1 3 8 0 0 0 0 0\n") != NULL);
    fclose(record);
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    run.replay_path = record_path;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(level_user_core_trace(replayed, sizeof(replayed)), strlen(networked));
    ASSERT_STR_EQ(replayed, networked);
    (void)remove(record_path);
}

TEST(level_users_invalid_entries_are_dropped_and_not_recorded) {
    char record_path[512];
    char line[1024];
    FILE *record;
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    test_tmp(record_path, sizeof(record_path), "core_app_level_users_record");
    (void)remove(record_path);
    run.network = true;
    run.with_intents = true;
    run.with_states = true;
    run.record_path = record_path;
    probe.mode = 2;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    record = fopen(record_path, "rb");
    ASSERT_NOT_NULL(record);
    ASSERT_NOT_NULL(fgets(line, (int)sizeof(line), record));
    ASSERT_STR_EQ(line, "core-app-level-users 1\n");
    ASSERT_TRUE(fgets(line, (int)sizeof(line), record) == NULL);
    fclose(record);
    (void)remove(record_path);
}

typedef struct ChaserDeathProbe {
    bool kill;
    u32 damage;
    bool killed;
    BreakKernelError kill_result;
    bool died;
    u32 bind_calls;
    u32 unbind_calls;
    u32 kill_at_bind;
    u32 revive_at_bind;
    bool revived;
} ChaserDeathProbe;

static bool chaser_death_bind(void *user, const CoreAppCombatBinding *binding) {
    ChaserDeathProbe *probe = (ChaserDeathProbe *)user;
    probe->bind_calls++;
    if (probe->kill && !probe->killed && probe->bind_calls >= probe->kill_at_bind) {
        BreakKernelDamage damage = {binding->user, binding->chaser, 1u, probe->damage};
        BreakKernelDamageResult outcome;
        memset(&outcome, 0, sizeof(outcome));
        probe->kill_result = break_kernel_combat_apply_damage(binding->actors, &damage, &outcome);
        probe->died = outcome.died;
        probe->killed = true;
    }
    if (probe->revive_at_bind != 0u && probe->bind_calls == probe->revive_at_bind) {
        BreakKernelDamageResult outcome;
        probe->revived = break_kernel_combat_revive(binding->actors, binding->chaser, &outcome) ==
                         BREAK_KERNEL_OK;
    }
    return true;
}

static void chaser_death_unbind(void *user, u64 level_generation) {
    ChaserDeathProbe *probe = (ChaserDeathProbe *)user;
    (void)level_generation;
    probe->unbind_calls++;
}

/* Collects event=sim chaser positions by tick from the run's trace. */
static u32 chaser_death_positions(const char *trace_path, f64 *xs, f64 *zs, u32 cap) {
    char line[1024];
    u32 last = 0u;
    FILE *trace = fopen(trace_path, "rb");
    if (!trace) return 0u;
    while (fgets(line, (int)sizeof(line), trace)) {
        const char *sim = strstr(line, "event=sim tick=");
        unsigned tick = 0u;
        unsigned long long generation = 0u;
        double x = 0.0;
        double z = 0.0;
        if (!sim || sscanf(sim, "event=sim tick=%u generation=%llu chaser_x=%lf chaser_z=%lf",
                           &tick, &generation, &x, &z) != 4) {
            continue;
        }
        if (tick == 0u || tick >= cap || generation != 1u) continue;
        xs[tick] = x;
        zs[tick] = z;
        if (tick > last) last = tick;
    }
    fclose(trace);
    return last;
}

static void chaser_death_run(ChaserDeathProbe *probe, f64 *xs, f64 *zs, u32 cap,
                             u32 *out_last, BreakRuntimeError *out_result, int *out_exit_code) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "1 key w 1\n"
        "40 quit\n";
    char scenario_path[512];
    char trace_path[512];
    FILE *scenario_file;
    CoreAppNetworkHooks hooks;
    CoreAppConfig config;
    memset(&hooks, 0, sizeof(hooks));
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_chaser_death_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_chaser_death_trace");
    (void)remove(scenario_path);
    (void)remove(trace_path);
    scenario_file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(scenario_file);
    ASSERT_TRUE(fputs(scenario_text, scenario_file) >= 0);
    ASSERT_EQ(fclose(scenario_file), 0);
    hooks.user = probe;
    hooks.start = level_user_probe_start;
    hooks.tick = half_world_network_tick;
    hooks.stop_admission = half_world_network_noop;
    hooks.stop_producers = half_world_network_noop;
    hooks.drain = half_world_network_noop;
    hooks.destroy = level_user_probe_destroy;
    hooks.combat_bind = chaser_death_bind;
    hooks.combat_unbind = chaser_death_unbind;
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.network = true;
    config.network_hooks = &hooks;
    config.combat = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    *out_result = core_app_run(&config, out_exit_code);
    *out_last = chaser_death_positions(trace_path, xs, zs, cap);
    (void)remove(scenario_path);
    (void)remove(trace_path);
}

/* A dead AI agent is disabled, so the Chaser stops chasing once its Actor
 * health reaches zero. The living control run proves the same window does
 * move, and a wounded Chaser one point short of death keeps chasing. */
TEST(dead_chaser_stops_chasing) {
    f64 alive_x[64];
    f64 alive_z[64];
    f64 wounded_x[64];
    f64 wounded_z[64];
    f64 dead_x[64];
    f64 dead_z[64];
    ChaserDeathProbe alive;
    ChaserDeathProbe wounded;
    ChaserDeathProbe dead;
    BreakRuntimeError result;
    int exit_code = 0;
    u32 last = 0u;
    memset(alive_x, 0, sizeof(alive_x));
    memset(alive_z, 0, sizeof(alive_z));
    memset(wounded_x, 0, sizeof(wounded_x));
    memset(wounded_z, 0, sizeof(wounded_z));
    memset(dead_x, 0, sizeof(dead_x));
    memset(dead_z, 0, sizeof(dead_z));
    memset(&alive, 0, sizeof(alive));
    memset(&wounded, 0, sizeof(wounded));
    memset(&dead, 0, sizeof(dead));
    chaser_death_run(&alive, alive_x, alive_z, 64u, &last, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(last, 39u);
    ASSERT_TRUE(alive.bind_calls >= 39u);
    ASSERT_TRUE(alive_x[39] != alive_x[1] || alive_z[39] != alive_z[1]);

    wounded.kill = true;
    wounded.damage = (u32)BREAK_KERNEL_DEFAULT_HEALTH - 1u;
    chaser_death_run(&wounded, wounded_x, wounded_z, 64u, &last, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(last, 39u);
    ASSERT_TRUE(wounded.killed);
    ASSERT_EQ(wounded.kill_result, BREAK_KERNEL_OK);
    ASSERT_FALSE(wounded.died);
    for (u32 tick = 1u; tick <= 39u; ++tick) {
        ASSERT_TRUE(wounded_x[tick] == alive_x[tick]);
        ASSERT_TRUE(wounded_z[tick] == alive_z[tick]);
    }

    dead.kill = true;
    dead.damage = (u32)BREAK_KERNEL_DEFAULT_HEALTH;
    chaser_death_run(&dead, dead_x, dead_z, 64u, &last, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(last, 39u);
    ASSERT_TRUE(dead.killed);
    ASSERT_EQ(dead.kill_result, BREAK_KERNEL_OK);
    ASSERT_TRUE(dead.died);
    ASSERT_TRUE(dead.unbind_calls >= 1u);
    ASSERT_TRUE(dead_x[1] == alive_x[1] && dead_z[1] == alive_z[1]);
    for (u32 tick = 2u; tick <= 39u; ++tick) {
        ASSERT_TRUE(dead_x[tick] == dead_x[1]);
        ASSERT_TRUE(dead_z[tick] == dead_z[1]);
    }
}

static PhysicsWorld *occupancy_chassis_fixture(Vehicle *vehicle, RigidBody **out_body) {
    PhysicsWorld *physics = physics_world_create(2u);
    if (!physics) return NULL;
    if (!vehicle_create(vehicle, physics, vec3(3.0f, 0.0f, 0.0f))) {
        physics_world_destroy(physics);
        return NULL;
    }
    *out_body = physics_body_resolve(physics, vehicle->chassis);
    if (!*out_body) {
        vehicle_destroy(vehicle, physics);
        physics_world_destroy(physics);
        return NULL;
    }
    return physics;
}

static void occupancy_chassis_fixture_destroy(PhysicsWorld *physics, Vehicle *vehicle) {
    vehicle_destroy(vehicle, physics);
    physics_world_destroy(physics);
}

TEST(occupancy_user_candidate_ignores_linked_user) {
    Vehicle vehicle;
    RigidBody *body = NULL;
    PhysicsWorld *physics = occupancy_chassis_fixture(&vehicle, &body);
    ASSERT_NOT_NULL(physics);
    BreakSteerOccupancyCandidate candidate;
    bool include = false;
    ASSERT_EQ(core_app_occupancy_user_candidate(vec3(1.0f, 0.5f, 2.0f),
              vec3(0.0f, 0.0f, 3.0f), false, &candidate, &include), BREAK_NAV_OK);
    ASSERT_TRUE(include);
    ASSERT_FLOAT_EQ(candidate.radius, 0.4f, 0.0f);
    ASSERT_FLOAT_EQ(candidate.bottom, 0.5f, 0.0f);
    ASSERT_FLOAT_EQ(candidate.top, 2.5f, 0.0f);
    ASSERT_FLOAT_EQ(candidate.neighbor.velocity.e[2], 3.0f, 0.0f);
    ASSERT_EQ(core_app_occupancy_user_candidate(vec3(1.0f, 0.5f, 2.0f),
              vec3(0.0f, 0.0f, 3.0f), true, &candidate, &include), BREAK_NAV_OK);
    ASSERT_FALSE(include);
    ASSERT_EQ(core_app_occupancy_user_candidate(vec3(NAN, 0.0f, 0.0f),
              vec3(0.0f, 0.0f, 0.0f), false, &candidate, &include), BREAK_NAV_INVALID);
    BreakSteerOccupancyCandidate candidates[2];
    u32 count = 0u;
    ASSERT_EQ(core_app_occupancy_candidates(vec3(1.0f, 0.5f, 2.0f),
              vec3(0.0f, 0.0f, 3.0f), false, body, candidates, &count), BREAK_NAV_OK);
    ASSERT_EQ(count, 2u);
    ASSERT_FALSE(candidates[0].neighbor.vehicle);
    ASSERT_TRUE(candidates[1].neighbor.vehicle);
    ASSERT_EQ(core_app_occupancy_candidates(vec3(1.0f, 0.5f, 2.0f),
              vec3(0.0f, 0.0f, 3.0f), true, body, candidates, &count), BREAK_NAV_OK);
    ASSERT_EQ(count, 1u);
    ASSERT_TRUE(candidates[0].neighbor.vehicle);
    occupancy_chassis_fixture_destroy(physics, &vehicle);
}

TEST(occupancy_steer_gathers_real_chassis_and_filters_seated_user) {
    Vehicle vehicle;
    RigidBody *body = NULL;
    PhysicsWorld *physics = occupancy_chassis_fixture(&vehicle, &body);
    ASSERT_NOT_NULL(physics);
    for (u32 linked = 0u; linked <= 1u; ++linked) {
        CoreAppOccupancySteering steering;
        memset(&steering, 0, sizeof(steering));
        steering.physics = physics;
        steering.chassis = vehicle.chassis;
        Vec3 velocity = vec3(3.0f, 0.0f, 0.0f);
        ASSERT_EQ(core_app_occupancy_steer(&steering, 1u, vec3(1.0f, 0.0f, 0.0f),
                  vec3(0.0f, 0.0f, 0.0f), linked != 0u, vec3(0.0f, 0.0f, 0.0f),
                  vec3(10.0f, 0.0f, 0.0f), vec3(3.0f, 0.0f, 0.0f), &velocity),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(steering.gather.count, linked == 0u ? 2u : 1u);
        ASSERT_TRUE(steering.gather.neighbors[linked == 0u ? 1u : 0u].vehicle);
        f32 speed = sqrtf(velocity.e[0] * velocity.e[0] + velocity.e[2] * velocity.e[2]);
        ASSERT_TRUE(speed > 0.0f && speed <= 3.0f);
    }
    occupancy_chassis_fixture_destroy(physics, &vehicle);
}

TEST(occupancy_vehicle_candidate_uses_real_chassis_box) {
    Vehicle vehicle;
    RigidBody *body = NULL;
    PhysicsWorld *physics = occupancy_chassis_fixture(&vehicle, &body);
    ASSERT_NOT_NULL(physics);
    body->orientation = quat_from_axis_angle(vec3(0.0f, 1.0f, 0.0f),
                                             1.57079632679489661923f);
    BreakSteerOccupancyCandidate candidate;
    ASSERT_EQ(core_app_vehicle_occupancy_candidate(body, &candidate), BREAK_NAV_OK);
    ASSERT_TRUE(candidate.neighbor.vehicle);
    ASSERT_FLOAT_EQ(candidate.neighbor.axis_right.e[2], -1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.axis_forward.e[0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.axis_up.e[1], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_min.e[0], -0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_min.e[1], -1.8f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_min.e[2], -0.35f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_max.e[0], 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_max.e[1], 1.8f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_max.e[2], 0.35f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.bottom, -0.35f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.top, 0.35f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.radius, sqrtf(0.9f * 0.9f + 0.35f * 0.35f + 1.8f * 1.8f), 1e-6f);
    BreakSteerOccupancyAgent agent;
    memset(&agent, 0, sizeof(agent));
    agent.body_dir = vec3(1.0f, 0.0f, 0.0f);
    agent.move_dir = agent.body_dir;
    agent.desired_speed = 3.0f;
    agent.path_radius = 0.4f;
    agent.avoidance_radius = 1.5f;
    BreakSteerOccupancyState state = {0.0f, 0.0f};
    BreakSteerOccupancyResult result;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &candidate.neighbor, 1u,
              1.0f / 60.0f, &result), BREAK_NAV_OK);
    f32 edge = atan2f(1.3f, 0.8f);
    ASSERT_TRUE(result.steering);
    ASSERT_EQ(state.bias, 1.0f);
    ASSERT_FLOAT_EQ(result.move_dir.e[0], cosf(edge), 1e-5f);
    ASSERT_FLOAT_EQ(result.move_dir.e[2], sinf(edge), 1e-5f);
    body->position.e[1] = 3.0f;
    body->orientation = quat_from_axis_angle(vec3(0.0f, 0.0f, 1.0f),
                                             0.78539816339744830962f);
    ASSERT_EQ(core_app_vehicle_occupancy_candidate(body, &candidate), BREAK_NAV_OK);
    f32 vertical_half = (0.9f + 0.35f) * sqrtf(0.5f);
    ASSERT_FLOAT_EQ(candidate.bottom, 3.0f - vertical_half, 1e-5f);
    ASSERT_FLOAT_EQ(candidate.top, 3.0f + vertical_half, 1e-5f);
    BreakSteerOccupancyGather gather;
    memset(&gather, 0, sizeof(gather));
    bool gathered = false;
    ASSERT_EQ(break_steer_occupancy_gather(&gather, true, 0.0, vec3(0.0f, 0.0f, 0.0f),
              vec3(10.0f, 0.0f, 0.0f), &candidate, 1u, &gathered), BREAK_NAV_OK);
    ASSERT_TRUE(gathered);
    ASSERT_EQ(gather.count, 1u);
    body->half_extent.e[0] = NAN;
    ASSERT_EQ(core_app_vehicle_occupancy_candidate(body, &candidate), BREAK_NAV_INVALID);
    occupancy_chassis_fixture_destroy(physics, &vehicle);
}

static void occupancy_chase_run(bool steering, f64 *xs, f64 *zs, u32 cap, u32 *out_last,
                                BreakRuntimeError *out_result, int *out_exit_code) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "600 quit\n";
    char scenario_path[512];
    char trace_path[512];
    FILE *scenario_file;
    CoreAppConfig config;
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_occupancy_chase_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_occupancy_chase_trace");
    (void)remove(scenario_path);
    (void)remove(trace_path);
    scenario_file = fopen(scenario_path, "wb");
    if (!scenario_file) {
        *out_result = BREAK_RUNTIME_FAILED;
        return;
    }
    (void)fputs(scenario_text, scenario_file);
    (void)fclose(scenario_file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.ai_occupancy_steering = steering;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    *out_result = core_app_run(&config, out_exit_code);
    *out_last = chaser_death_positions(trace_path, xs, zs, cap);
    (void)remove(scenario_path);
    (void)remove(trace_path);
}

/* With ai_occupancy_steering the Chaser steers around the standing User as
 * CPuppet::NavigateAroundObjects does. The blocked circle is the Chaser's
 * path radius plus the User's (0.8 m), but after more than 1 s of slowed
 * steering m_steeringAdjustTime shrinks the Chaser's own radius towards 0,
 * so it may close in to the User's 0.4 m and never below. Off, the run is
 * the existing one, which walks to 0.2 m. */
TEST(occupancy_steering_keeps_the_chaser_off_the_user) {
    static f64 base_x[640];
    static f64 base_z[640];
    static f64 steer_x[640];
    static f64 steer_z[640];
    BreakRuntimeError result = BREAK_RUNTIME_FAILED;
    int exit_code = -1;
    u32 last = 0u;
    occupancy_chase_run(false, base_x, base_z, 640u, &last, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(last, 599u);
    f64 base_min = 1e9;
    for (u32 t = 1u; t <= 599u; ++t) {
        f64 d = sqrt(base_x[t] * base_x[t] + base_z[t] * base_z[t]);
        if (d < base_min) base_min = d;
    }
    ASSERT_TRUE(base_min < 0.3);
    occupancy_chase_run(true, steer_x, steer_z, 640u, &last, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(last, 599u);
    f64 steer_min = 1e9;
    for (u32 t = 1u; t <= 599u; ++t) {
        f64 d = sqrt(steer_x[t] * steer_x[t] + steer_z[t] * steer_z[t]);
        if (d < steer_min) steer_min = d;
    }
    ASSERT_TRUE(steer_min >= 0.4 - 0.01);
    ASSERT_TRUE(steer_min < 0.8);
    ASSERT_TRUE(steer_x[1] == base_x[1] && steer_z[1] == base_z[1]);
}

/* With movie_path set the run plays the reference Track View sequence from
 * the level's first tick: the Chaser node's position track moves the Chaser
 * (x from 0 to 3 over 0..1 s at z = 5), the trace reports event=movie each
 * tick with the camera the director picked, and after the end the Chaser is
 * the AI's again and the camera is dropped. */
TEST(movie_drives_the_chaser_and_the_camera) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "120 quit\n";
    static const char movie_text[] =
        "<Sequence Name=\"intro\" StartTime=\"0\" EndTime=\"1\"><Nodes>"
        "<Node Id=\"1\" Type=\"1\" Name=\"Chaser\">"
        "<Track ParamId=\"1\" Type=\"5\">"
        "<NewSubTrack><Key time=\"0\" value=\"0,0\" ds=\"0,0\" dd=\"0,0\"/>"
        "<Key time=\"1\" value=\"1,3\" ds=\"0,0\" dd=\"0,0\"/></NewSubTrack>"
        "<NewSubTrack/><NewSubTrack defaultValue=\"0,5\"/></Track></Node>"
        "<Node Id=\"2\" Type=\"3\" Name=\"shot\" Pos=\"1,4,-6\">"
        "<Track ParamId=\"0\" Type=\"4\" defaultValue=\"0,40\"/></Node>"
        "<Node Id=\"3\" Type=\"2\" Name=\"Director\">"
        "<Track ParamId=\"6\" Type=\"9\"><Key time=\"0\" node=\"shot\"/></Track></Node>"
        "</Nodes></Sequence>";
    static f64 xs[160];
    static f64 zs[160];
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    char line[1024];
    FILE *file;
    CoreAppConfig config;
    BreakRuntimeError result;
    int exit_code = -1;
    u32 movie_lines = 0u;
    u32 camera_lines = 0u;
    bool stopped = false;
    memset(&config, 0, sizeof(config));
    memset(xs, 0, sizeof(xs));
    memset(zs, 0, sizeof(zs));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_xml");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    result = core_app_run(&config, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    (void)chaser_death_positions(trace_path, xs, zs, 160u);
    file = fopen(trace_path, "rb");
    ASSERT_NOT_NULL(file);
    while (fgets(line, (int)sizeof(line), file)) {
        unsigned tick = 0u, playing = 0u, camera = 0u;
        if (!strstr(line, "event=movie ")) continue;
        if (sscanf(strstr(line, "event=movie "), "event=movie tick=%u playing=%u camera=%u",
                   &tick, &playing, &camera) != 3) {
            continue;
        }
        movie_lines++;
        if (playing && camera != 0u) camera_lines++;
        if (!playing && camera == 0u) stopped = true;
    }
    (void)fclose(file);
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
    ASSERT_TRUE(movie_lines > 60u);
    ASSERT_TRUE(camera_lines >= 59u);
    ASSERT_TRUE(stopped);
    /* while it plays the Chaser follows the track (z held at 5) */
    ASSERT_FLOAT_EQ(zs[10], 5.0, 1e-5);
    ASSERT_TRUE(xs[30] > xs[10]);
    ASSERT_TRUE(xs[60] <= 3.0 + 1e-5);
}

/* With movie-play in the scenario the sequence does not start on the first
 * level tick: it starts on that tick (the reference PlaySequence from a
 * trigger), and movie-stop stops it (StopSequence: the last frame at the
 * range end, then the director's reset drops its camera). */
TEST(scenario_movie_play_and_stop_control_the_sequence) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "20 movie-play\n"
        "40 movie-stop\n"
        "80 quit\n";
    static const char movie_text[] =
        "<Sequence StartTime=\"0\" EndTime=\"5\"><Nodes>"
        "<Node Id=\"2\" Type=\"3\" Name=\"shot\" Pos=\"1,4,-6\"/>"
        "<Node Id=\"3\" Type=\"2\" Name=\"Director\">"
        "<Track ParamId=\"6\" Type=\"9\"><Key time=\"0\" node=\"shot\"/></Track></Node>"
        "</Nodes></Sequence>";
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    char line[1024];
    FILE *file;
    CoreAppConfig config;
    BreakRuntimeError result;
    int exit_code = -1;
    u32 first_playing = 0u, last_playing = 0u, lines = 0u;
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_play_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_play_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_play_xml");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    result = core_app_run(&config, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    file = fopen(trace_path, "rb");
    ASSERT_NOT_NULL(file);
    while (fgets(line, (int)sizeof(line), file)) {
        unsigned tick = 0u, playing = 0u, camera = 0u;
        const char *m = strstr(line, "event=movie ");
        if (!m || sscanf(m, "event=movie tick=%u playing=%u camera=%u", &tick, &playing,
                         &camera) != 3) {
            continue;
        }
        lines++;
        if (playing) {
            if (first_playing == 0u) first_playing = tick;
            last_playing = tick;
            ASSERT_TRUE(camera != 0u);
        } else {
            ASSERT_EQ(camera, 0u);
        }
    }
    (void)fclose(file);
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
    ASSERT_TRUE(lines > 70u);
    ASSERT_EQ(first_playing, 20u);
    ASSERT_EQ(last_playing, 39u);
}

/* The view system decides the camera core_app renders from: the follow
 * camera, the sequence camera while it plays, and the blend between them
 * that movie-play's blend ports ask for. event=view traces it each tick. */
static u32 movie_view_run(const char *play, f64 eye_z[100], u32 view_id[100],
                          u32 just_activated[100]) {
    char scenario_text[256];
    static const char movie_text[] =
        "<Sequence StartTime=\"0\" EndTime=\"5\"><Nodes>"
        "<Node Id=\"2\" Type=\"3\" Name=\"shot\" Pos=\"1,4,30\"/>"
        "<Node Id=\"3\" Type=\"2\" Name=\"Director\">"
        "<Track ParamId=\"6\" Type=\"9\"><Key time=\"0\" node=\"shot\"/></Track></Node>"
        "</Nodes></Sequence>";
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    char line[1024];
    FILE *file;
    CoreAppConfig config;
    int exit_code = -1;
    u32 lines = 0u;
    (void)snprintf(scenario_text, sizeof(scenario_text),
                   "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n"
                   "20 %s\n40 movie-stop\n80 quit\n", play);
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_view_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_view_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_view_xml");
    file = fopen(scenario_path, "wb");
    if (!file) return 0u;
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    if (!file) return 0u;
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    if (core_app_run(&config, &exit_code) != BREAK_RUNTIME_OK || exit_code != 0) return 0u;
    file = fopen(trace_path, "rb");
    if (!file) return 0u;
    while (fgets(line, (int)sizeof(line), file)) {
        unsigned tick = 0u, view = 0u, just = 0u;
        double x = 0.0, y = 0.0, z = 0.0;
        const char *m = strstr(line, "event=view ");
        if (!m || sscanf(m, "event=view tick=%u view=%u eye_x=%lf eye_y=%lf eye_z=%lf"
                         " just_activated=%u", &tick, &view, &x, &y, &z, &just) != 6) {
            continue;
        }
        if (tick >= 100u) continue;
        lines++;
        eye_z[tick] = z;
        view_id[tick] = view;
        just_activated[tick] = just;
    }
    (void)fclose(file);
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
    return lines;
}

TEST(movie_view_cuts_to_the_sequence_camera_and_back) {
    static f64 z[100];
    static u32 view[100];
    static u32 just[100];
    memset(z, 0, sizeof(z));
    ASSERT_TRUE(movie_view_run("movie-play", z, view, just) > 70u);
    /* the follow camera sits 10 behind the User, well short of z = 30 */
    ASSERT_TRUE(z[19] < 10.0);
    ASSERT_EQ(just[19], 0u);
    ASSERT_FLOAT_EQ(z[20], 30.0, 1e-5);
    ASSERT_EQ(just[20], 1u);
    ASSERT_TRUE(view[20] != view[19]);
    ASSERT_FLOAT_EQ(z[39], 30.0, 1e-5);
    /* movie-stop at 40: the director's reset hands the view back */
    ASSERT_EQ(view[40], view[19]);
    ASSERT_EQ(just[40], 1u);
    ASSERT_TRUE(z[40] < 10.0);
}

TEST(movie_play_blend_ports_blend_the_view_in_and_out) {
    static f64 z[100];
    static u32 view[100];
    static u32 just[100];
    memset(z, 0, sizeof(z));
    ASSERT_TRUE(movie_view_run("movie-play 5 10 1", z, view, just) > 70u);
    /* the first camera frame stays where the follow camera was, then each
     * frame closes 5 / 60 of the gap */
    ASSERT_FLOAT_EQ(z[20], z[19], 1e-4);
    ASSERT_FLOAT_EQ(z[21], z[20] + (30.0 - z[20]) * (5.0 / 60.0), 1e-3);
    ASSERT_TRUE(z[39] < 30.0 - 1e-3);
    ASSERT_TRUE(z[39] > z[30]);
    /* blend-out: the follow view starts at the camera view's last eye */
    ASSERT_EQ(view[40], view[19]);
    ASSERT_FLOAT_EQ(z[40], z[39], 1e-4);
    ASSERT_TRUE(z[45] < z[40]);
    ASSERT_TRUE(z[45] > 10.0);
    /* PerformBlendOut 0: the hand-back is a cut to the follow camera (the
     * copied params keep only what is left of the blend-in offset) */
    memset(z, 0, sizeof(z));
    ASSERT_TRUE(movie_view_run("movie-play 5 10 0", z, view, just) > 70u);
    ASSERT_EQ(view[40], view[19]);
    ASSERT_TRUE(z[40] < z[39] - 1.0);
}

typedef struct MovieViewTrace {
    f64 eye[91][3];
    u32 view_id[91];
    u32 just_activated[91];
    u32 frames;
    u32 flow_posts;
    u32 flow_post_tick;
    bool seen[91];
} MovieViewTrace;

static bool copy_core_app_asset(const char *source_root, const char *dest_root,
                                const char *name) {
    char source[PLATFORM_FS_PATH_CAPACITY];
    char dest[PLATFORM_FS_PATH_CAPACITY];
    char buffer[4096];
    FILE *in;
    FILE *out;
    bool ok = false;
    int a = snprintf(source, sizeof(source), "%s/%s", source_root, name);
    int b = snprintf(dest, sizeof(dest), "%s/%s", dest_root, name);
    if (a <= 0 || b <= 0 || (usize)a >= sizeof(source) || (usize)b >= sizeof(dest)) return false;
    in = fopen(source, "rb");
    if (!in) return false;
    out = fopen(dest, "wb");
    if (!out) {
        fclose(in);
        return false;
    }
    for (;;) {
        size_t count = fread(buffer, 1u, sizeof(buffer), in);
        if (count > 0u && fwrite(buffer, 1u, count, out) != count) goto finished;
        if (count < sizeof(buffer)) {
            ok = !ferror(in) && fclose(out) == 0;
            out = NULL;
            goto finished;
        }
    }
finished:
    if (out) fclose(out);
    fclose(in);
    return ok;
}

static bool remove_core_app_test_dir(const char *root) {
    PlatformDirEntry entries[64];
    u32 count = 0u;
    bool ok = platform_list_dir(root, entries, 64u, &count) && count <= 64u;
    if (!ok) return false;
    for (u32 i = 0u; i < count; ++i) {
        char path[PLATFORM_FS_PATH_CAPACITY];
        int written = snprintf(path, sizeof(path), "%s/%s", root, entries[i].name);
        if (entries[i].is_dir || written <= 0 || (usize)written >= sizeof(path) ||
            remove(path) != 0) {
            ok = false;
        }
    }
    return TEST_RMDIR(root) == 0 && ok;
}

static u32 checkpoint_le32(const u8 *bytes) {
    return (u32)bytes[0] | ((u32)bytes[1] << 8u) |
           ((u32)bytes[2] << 16u) | ((u32)bytes[3] << 24u);
}

static void checkpoint_put_le32(u8 *bytes, u32 value) {
    bytes[0] = (u8)value;
    bytes[1] = (u8)(value >> 8u);
    bytes[2] = (u8)(value >> 16u);
    bytes[3] = (u8)(value >> 24u);
}

static f32 checkpoint_f32(const u8 *bytes) {
    const u32 bits = checkpoint_le32(bytes);
    f32 value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static u64 checkpoint_fnv1a64(const u8 *bytes, usize size) {
    u64 hash = 14695981039346656037ULL;
    for (usize i = 0u; i < size; ++i) {
        hash ^= bytes[i];
        hash *= 1099511628211ULL;
    }
    return hash;
}

static bool checkpoint_rewrite_runtime(const char *root, u32 version, u32 body_bytes,
                                       usize output_size, u32 enabled_override) {
    if (output_size == 0u || output_size > 544u ||
        (enabled_override > 1u && enabled_override != UINT32_MAX)) return false;
    static const u32 kinds[] = {
        CORE_APP_CHECKPOINT_SCENE, CORE_APP_CHECKPOINT_FLOW,
        CORE_APP_CHECKPOINT_ACTORS, CORE_APP_CHECKPOINT_RUNTIME
    };
    CoreAppCheckpointFile files[4];
    u64 generation = 0u, other_generation = 0u;
    for (u32 i = 0u; i < 4u; ++i) {
        if (core_app_checkpoint_find(root, kinds[i], &files[i],
                                     i == 3u ? &generation : &other_generation) !=
            BREAK_RUNTIME_OK) {
            return false;
        }
    }
    char path[PLATFORM_FS_PATH_CAPACITY];
    if (snprintf(path, sizeof(path), "%s/%s", root, files[3].name) >= (int)sizeof(path)) {
        return false;
    }
    u8 runtime[544];
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    const bool read = fread(runtime, 1u, sizeof(runtime), file) == sizeof(runtime) &&
                      fgetc(file) == EOF;
    if (fclose(file) != 0 || !read || files[3].size != sizeof(runtime) ||
        memcmp(runtime, "CORERUN1", 8u) != 0 || checkpoint_le32(runtime + 8u) != 6u ||
        checkpoint_le32(runtime + 12u) != 528u) {
        return false;
    }
    checkpoint_put_le32(runtime + 8u, version);
    checkpoint_put_le32(runtime + 12u, body_bytes);
    if (enabled_override != UINT32_MAX) {
        if (output_size < 544u) return false;
        checkpoint_put_le32(runtime + 540u, enabled_override);
    }
    if (generation != 1u) return false;
    for (u32 i = 0u; i < 4u; ++i) {
        char old_path[PLATFORM_FS_PATH_CAPACITY];
        char *suffix = strrchr(files[i].name, '_');
        if (!suffix || suffix[1] != '1' || suffix[2] != '.' ||
            snprintf(old_path, sizeof(old_path), "%s/%s", root, files[i].name) >=
                (int)sizeof(old_path)) {
            return false;
        }
        suffix[1] = '2';
        if (snprintf(path, sizeof(path), "%s/%s", root, files[i].name) >= (int)sizeof(path) ||
            rename(old_path, path) != 0) {
            return false;
        }
    }
    file = fopen(path, "wb");
    if (!file) return false;
    const bool written = fwrite(runtime, 1u, output_size, file) == output_size;
    if (fclose(file) != 0 || !written) return false;
    files[3].size = output_size;
    files[3].hash = checkpoint_fnv1a64(runtime, output_size);
    return core_app_checkpoint_write_manifest(root, files, 4u, 2u) == BREAK_RUNTIME_OK;
}

static bool prepare_view_shake_assets(const char *root, u32 mode) {
    static const char *const names[] = {
        "level.bscn", "actors.sidecar", "director.lua", "user.lua", "chaser.lua",
        "level.banm", "run.banm", "tone.wav", "chime.wav", "shake.lua"
    };
    BreakFlowGraph *graph = NULL;
    BreakFlowNodeDesc node;
    BreakFlowLinkDesc link;
    u32 event = 0u, shake = 0u, link_id = 0u;
    u8 bytes[1024];
    usize size = 0u;
    char path[PLATFORM_FS_PATH_CAPACITY];
    FILE *file = NULL;
    bool ok = false;
    if (!platform_mkdir(root)) return false;
    for (u32 i = 0u; i < sizeof(names) / sizeof(names[0]); ++i) {
        if (!copy_core_app_asset(CORE_APP_SOURCE_ASSET_DIR, root, names[i])) return false;
    }
    graph = break_flow_graph_create(NULL);
    if (!graph) return false;
    memset(&node, 0, sizeof(node));
    node.type = BREAK_FLOW_NODE_EVENT;
    node.event_key = 1001u;
    if (break_flow_node_add(graph, &node, &event) != BREAK_FLOW_OK) goto finished;
    if (mode >= 3u) {
        node.type = mode == 3u || mode == 5u ? BREAK_FLOW_NODE_CAMERA_YPR
                                             : BREAK_FLOW_NODE_CAMERA;
        node.entity = (Entity){2u, mode == 5u ? 2u : 1u};
        if (mode == 4u) {
            node.a = 4.0f;
            node.b = 5.0f;
            node.c = 6.0f;
            node.e = 1.0f;
            node.g = 0.7f;
            node.h = 1.0f;
        }
        u32 camera = 0u;
        if (break_flow_node_add(graph, &node, &camera) != BREAK_FLOW_OK) goto finished;
        link = (BreakFlowLinkDesc){BREAK_FLOW_PORT_VALUE, event, BREAK_FLOW_EVENT_VALUE_OUT,
                                   camera, mode == 3u || mode == 5u ? 0u : 2u};
        if (break_flow_link_add(graph, &link, &link_id) != BREAK_FLOW_OK) goto finished;
        if (mode == 3u || mode == 5u) {
            link.target_port = 1u;
            if (break_flow_link_add(graph, &link, &link_id) != BREAK_FLOW_OK) goto finished;
            link.target_port = 2u;
            if (break_flow_link_add(graph, &link, &link_id) != BREAK_FLOW_OK) goto finished;
        }
        goto write_graph;
    }
    node.type = mode != 0u ? BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX
                           : BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE;
    node.entity = (Entity){2u, 1u};
    node.e = 5.0f;
    node.g = mode != 0u ? 0.0f : 1.0f;
    node.h = mode != 0u ? 12.0f : 10.0f;
    node.i = mode != 0u ? 1.0f : 0.0f;
    node.l = mode != 0u ? 30.0f : 0.0f;
    node.n = mode != 0u ? 3.0f : 0.0f;
    if (break_flow_node_add(graph, &node, &shake) != BREAK_FLOW_OK) goto finished;
    link = (BreakFlowLinkDesc){BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                               shake, BREAK_FLOW_EXEC_IN};
    if (break_flow_link_add(graph, &link, &link_id) != BREAK_FLOW_OK) goto finished;
    if (mode != 0u) {
        u32 update = 0u, stop = 0u, first_delay = 0u, second_delay = 0u;
        memset(&node, 0, sizeof(node));
        node.type = BREAK_FLOW_NODE_DELAY;
        node.delay_ticks = 5u;
        if (break_flow_node_add(graph, &node, &first_delay) != BREAK_FLOW_OK) goto finished;
        link = (BreakFlowLinkDesc){BREAK_FLOW_PORT_EXEC, shake, BREAK_FLOW_ACTION_EXEC_OUT,
                                   first_delay, BREAK_FLOW_EXEC_IN};
        if (break_flow_link_add(graph, &link, &link_id) != BREAK_FLOW_OK) goto finished;
        if (mode == 1u) {
            memset(&node, 0, sizeof(node));
            node.type = BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX;
            node.entity = (Entity){2u, 1u};
            node.e = 5.0f;
            node.h = 18.0f;
            node.i = 1.0f;
            node.l = 30.0f;
            node.n = 3.0f;
            if (break_flow_node_add(graph, &node, &update) != BREAK_FLOW_OK) goto finished;
            link = (BreakFlowLinkDesc){BREAK_FLOW_PORT_EXEC, first_delay,
                BREAK_FLOW_DELAY_EXEC_OUT, update, BREAK_FLOW_VIEW_SHAKE_FREQUENCY_IN};
            if (break_flow_link_add(graph, &link, &link_id) != BREAK_FLOW_OK) goto finished;
        }
        memset(&node, 0, sizeof(node));
        node.type = BREAK_FLOW_NODE_DELAY;
        node.delay_ticks = 5u;
        if (break_flow_node_add(graph, &node, &second_delay) != BREAK_FLOW_OK) goto finished;
        link = (BreakFlowLinkDesc){BREAK_FLOW_PORT_EXEC,
            mode == 1u ? update : first_delay,
            mode == 1u ? BREAK_FLOW_ACTION_EXEC_OUT : BREAK_FLOW_DELAY_EXEC_OUT,
            second_delay, BREAK_FLOW_EXEC_IN};
        if (break_flow_link_add(graph, &link, &link_id) != BREAK_FLOW_OK) goto finished;
        memset(&node, 0, sizeof(node));
        node.type = BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX;
        node.entity = (Entity){2u, 1u};
        node.a = 0.7f;
        node.e = 5.0f;
        node.h = 12.0f;
        node.i = 1.0f;
        node.l = 30.0f;
        node.n = 3.0f;
        if (break_flow_node_add(graph, &node, &stop) != BREAK_FLOW_OK) goto finished;
        link = (BreakFlowLinkDesc){BREAK_FLOW_PORT_EXEC, second_delay, BREAK_FLOW_DELAY_EXEC_OUT,
                                   stop, BREAK_FLOW_VIEW_SHAKE_STOP_IN};
        if (break_flow_link_add(graph, &link, &link_id) != BREAK_FLOW_OK) goto finished;
    }
write_graph:
    if (break_flow_serialize(graph, bytes, sizeof(bytes), &size) != BREAK_FLOW_OK) goto finished;
    int written = snprintf(path, sizeof(path), "%s/level.fg", root);
    if (written <= 0 || (usize)written >= sizeof(path)) goto finished;
    file = fopen(path, "wb");
    if (!file) goto finished;
    ok = fwrite(bytes, 1u, size, file) == size && fclose(file) == 0;
    file = NULL;
finished:
    if (file) fclose(file);
    break_flow_graph_destroy(graph);
    return ok;
}

static bool trace_contains(const char *path, const char *text) {
    FILE *file = fopen(path, "rb");
    if (!file) return false;
    char line[2048];
    bool found = false;
    while (fgets(line, (int)sizeof(line), file)) {
        if (strstr(line, text)) {
            found = true;
            break;
        }
    }
    return fclose(file) == 0 && found;
}

static bool movie_view_trace_run_source(const char *asset_root, const char *scenario_path,
                                        const char *trace_path, const char *movie_path,
                                        const char *checkpoint_dir, MovieViewTrace *out,
                                        bool environment_shake, Vec3 source_position,
                                        f32 source_radius) {
    CoreAppConfig config;
    int exit_code = -1;
    char line[1024];
    FILE *file;
    memset(&config, 0, sizeof(config));
    memset(out, 0, sizeof(*out));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = asset_root;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    config.checkpoint_dir = checkpoint_dir;
    config.environment_shake = environment_shake;
    config.environment_shake_position = source_position;
    config.environment_shake_radius = source_radius;
    config.environment_shake_amount = 0.05f;
    if (core_app_run(&config, &exit_code) != BREAK_RUNTIME_OK || exit_code != 0) return false;
    file = fopen(trace_path, "rb");
    if (!file) return false;
    while (fgets(line, (int)sizeof(line), file)) {
        unsigned tick = 0u, view = 0u, just = 0u;
        double x = 0.0, y = 0.0, z = 0.0;
        const char *flow = strstr(line, "event=flow kind=post key=1001 ");
        if (flow && sscanf(flow, "event=flow kind=post key=1001 generation=%*u tick=%u",
                           &tick) == 1) {
            out->flow_posts++;
            out->flow_post_tick = tick;
            continue;
        }
        const char *m = strstr(line, "event=view ");
        if (!m || sscanf(m, "event=view tick=%u view=%u eye_x=%lf eye_y=%lf eye_z=%lf"
                         " just_activated=%u", &tick, &view, &x, &y, &z, &just) != 6) {
            continue;
        }
        if (tick == 0u || tick > 90u || out->seen[tick]) {
            fclose(file);
            return false;
        }
        out->seen[tick] = true;
        out->frames++;
        out->eye[tick][0] = x;
        out->eye[tick][1] = y;
        out->eye[tick][2] = z;
        out->view_id[tick] = view;
        out->just_activated[tick] = just;
    }
    fclose(file);
    if (out->frames != 89u) return false;
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        if (!out->seen[tick]) return false;
    }
    return true;
}

static bool movie_view_trace_run(const char *asset_root, const char *scenario_path,
                                 const char *trace_path, const char *movie_path,
                                 const char *checkpoint_dir, MovieViewTrace *out,
                                 bool environment_shake) {
    return movie_view_trace_run_source(asset_root, scenario_path, trace_path, movie_path,
                                       checkpoint_dir, out, environment_shake,
                                       vec3(0.0f, 1.0f, 0.0f), 30.0f);
}

TEST(flow_view_shake_changes_the_core_app_movie_view) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n1 key w 1\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    static MovieViewTrace plain;
    static MovieViewTrace shaken;
    char assets[512], scenario_path[512], movie_path[512];
    char plain_trace[512], shake_trace[512];
    FILE *file;
    u32 changed = 0u, before_trigger = 0u;
    f64 peak = 0.0, residual = 0.0;
    test_tmp(assets, sizeof(assets), "core_app_view_shake_assets");
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_view_shake_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_view_shake_xml");
    test_tmp(plain_trace, sizeof(plain_trace), "core_app_view_plain_trace");
    test_tmp(shake_trace, sizeof(shake_trace), "core_app_view_shake_trace");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 0u));
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    ASSERT_TRUE(fputs(scenario_text, file) >= 0);
    ASSERT_EQ(fclose(file), 0);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    ASSERT_TRUE(fputs(movie_text, file) >= 0);
    ASSERT_EQ(fclose(file), 0);
    ASSERT_TRUE(movie_view_trace_run(CORE_APP_SOURCE_ASSET_DIR, scenario_path, plain_trace,
                                     movie_path, NULL, &plain, false));
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, shake_trace, movie_path, NULL,
                                     &shaken, false));
    ASSERT_EQ(shaken.flow_posts, 1u);
    ASSERT_TRUE(shaken.flow_post_tick > 0u && shaken.flow_post_tick < 60u);
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        for (u32 axis = 0u; axis < 3u; ++axis) {
            f64 difference = fabs(plain.eye[tick][axis] - shaken.eye[tick][axis]);
            if (difference <= 1e-4) continue;
            if (tick <= shaken.flow_post_tick) before_trigger++;
            else changed++;
            if (tick > shaken.flow_post_tick && tick <= shaken.flow_post_tick + 30u) {
                if (difference > peak) peak = difference;
            } else if (tick > shaken.flow_post_tick + 30u && difference > residual) {
                residual = difference;
            }
        }
    }
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(plain_trace);
    (void)remove(shake_trace);
    ASSERT_TRUE(remove_core_app_test_dir(assets));
    ASSERT_EQ(before_trigger, 0u);
    ASSERT_TRUE(changed > 0u);
    ASSERT_TRUE(peak > 1.0);
    ASSERT_TRUE(residual < peak);
}

TEST(flow_view_shake_ex_trigger_frequency_and_stop_reach_core_app) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n1 key w 1\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    static MovieViewTrace plain;
    static MovieViewTrace shaken;
    static MovieViewTrace no_frequency;
    char assets[2][512], scenario_path[512], movie_path[512];
    char plain_trace[512], shake_trace[512], no_frequency_trace[512];
    FILE *file;
    u32 changed = 0u, before_trigger = 0u, frequency_changes = 0u, early_frequency_changes = 0u;
    f64 peak = 0.0, residual = 0.0;
    test_tmp(assets[0], sizeof(assets[0]), "core_app_view_shake_ex_assets");
    test_tmp(assets[1], sizeof(assets[1]), "core_app_view_no_frequency_assets");
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_view_shake_ex_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_view_shake_ex_xml");
    test_tmp(plain_trace, sizeof(plain_trace), "core_app_view_ex_plain_trace");
    test_tmp(shake_trace, sizeof(shake_trace), "core_app_view_shake_ex_trace");
    test_tmp(no_frequency_trace, sizeof(no_frequency_trace), "core_app_view_no_frequency_trace");
    ASSERT_TRUE(prepare_view_shake_assets(assets[0], 1u));
    ASSERT_TRUE(prepare_view_shake_assets(assets[1], 2u));
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    ASSERT_TRUE(fputs(scenario_text, file) >= 0);
    ASSERT_EQ(fclose(file), 0);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    ASSERT_TRUE(fputs(movie_text, file) >= 0);
    ASSERT_EQ(fclose(file), 0);
    ASSERT_TRUE(movie_view_trace_run(CORE_APP_SOURCE_ASSET_DIR, scenario_path, plain_trace,
                                     movie_path, NULL, &plain, false));
    ASSERT_TRUE(movie_view_trace_run(assets[0], scenario_path, shake_trace, movie_path, NULL,
                                     &shaken, false));
    ASSERT_TRUE(movie_view_trace_run(assets[1], scenario_path, no_frequency_trace, movie_path,
                                     NULL, &no_frequency, false));
    ASSERT_EQ(shaken.flow_posts, 1u);
    ASSERT_TRUE(shaken.flow_post_tick > 0u && shaken.flow_post_tick < 40u);
    const u32 frequency_tick = shaken.flow_post_tick + 6u;
    const u32 stop_tick = shaken.flow_post_tick + 11u;
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        for (u32 axis = 0u; axis < 3u; ++axis) {
            f64 difference = fabs(plain.eye[tick][axis] - shaken.eye[tick][axis]);
            f64 frequency_difference = fabs(shaken.eye[tick][axis] -
                                            no_frequency.eye[tick][axis]);
            if (frequency_difference > 1e-4) {
                if (tick < frequency_tick) early_frequency_changes++;
                if (tick >= frequency_tick && tick < stop_tick) frequency_changes++;
            }
            if (difference <= 1e-4) continue;
            if (tick <= shaken.flow_post_tick) before_trigger++;
            else changed++;
            if (tick > shaken.flow_post_tick && tick <= shaken.flow_post_tick + 15u) {
                if (difference > peak) peak = difference;
            } else if (tick > shaken.flow_post_tick + 40u && difference > residual) {
                residual = difference;
            }
        }
    }
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(plain_trace);
    (void)remove(shake_trace);
    (void)remove(no_frequency_trace);
    ASSERT_TRUE(remove_core_app_test_dir(assets[0]));
    ASSERT_TRUE(remove_core_app_test_dir(assets[1]));
    ASSERT_EQ(before_trigger, 0u);
    ASSERT_EQ(early_frequency_changes, 0u);
    ASSERT_TRUE(frequency_changes > 0u);
    ASSERT_TRUE(changed > 0u);
    ASSERT_TRUE(peak > 1.0);
    ASSERT_TRUE(residual < peak * 0.25);
}

TEST(checkpoint_load_clears_a_flow_view_shake) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n1 key w 1\n45 save\n45 key w 0\n60 load\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    static MovieViewTrace plain;
    static MovieViewTrace restored;
    char assets[512], checkpoints[2][512], scenario_path[512], movie_path[512];
    char plain_trace[512], restored_trace[512];
    FILE *file;
    u32 different = 0u;
    test_tmp(assets, sizeof(assets), "core_app_view_shake_load_assets");
    test_tmp(checkpoints[0], sizeof(checkpoints[0]), "core_app_view_plain_checkpoint");
    test_tmp(checkpoints[1], sizeof(checkpoints[1]), "core_app_view_shake_checkpoint");
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_view_shake_load_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_view_shake_load_xml");
    test_tmp(plain_trace, sizeof(plain_trace), "core_app_view_plain_load_trace");
    test_tmp(restored_trace, sizeof(restored_trace), "core_app_view_shake_load_trace");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 0u));
    ASSERT_TRUE(platform_mkdir(checkpoints[0]));
    ASSERT_TRUE(platform_mkdir(checkpoints[1]));
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    ASSERT_TRUE(fputs(scenario_text, file) >= 0);
    ASSERT_EQ(fclose(file), 0);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    ASSERT_TRUE(fputs(movie_text, file) >= 0);
    ASSERT_EQ(fclose(file), 0);
    ASSERT_TRUE(movie_view_trace_run(CORE_APP_SOURCE_ASSET_DIR, scenario_path, plain_trace,
                                     movie_path, checkpoints[0], &plain, false));
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, restored_trace, movie_path,
                                     checkpoints[1], &restored, false));
    for (u32 tick = 61u; tick <= 89u; ++tick) {
        for (u32 axis = 0u; axis < 3u; ++axis) {
            if (fabs(plain.eye[tick][axis] - restored.eye[tick][axis]) > 1e-4) different++;
        }
    }
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(plain_trace);
    (void)remove(restored_trace);
    ASSERT_TRUE(remove_core_app_test_dir(assets));
    ASSERT_TRUE(remove_core_app_test_dir(checkpoints[0]));
    ASSERT_TRUE(remove_core_app_test_dir(checkpoints[1]));
    ASSERT_EQ(different, 0u);
}

static void movie_flag_run(const char *movie_text, f64 *xs, f64 *zs, u32 cap,
                           BreakRuntimeError *out_result, int *out_exit_code) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "100 quit\n";
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    FILE *file;
    CoreAppConfig config;
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_flag_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_flag_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_flag_xml");
    file = fopen(scenario_path, "wb");
    if (!file) return;
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    if (!file) return;
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    *out_result = core_app_run(&config, out_exit_code);
    (void)chaser_death_positions(trace_path, xs, zs, cap);
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
}

/* A CUT_SCENE sequence with NO_AI (flags 0x88) stops the AI update while it
 * plays, as the reference BeginCutScene sets ai_systemupdate 0 and
 * EndCutScene sets it back: the Chaser stands still for the second it plays
 * and chases again after. Without CUT_SCENE (0x80 alone) BeginCutScene is
 * not called and the Chaser chases as usual. */
TEST(cut_scene_no_ai_stops_the_chaser_while_it_plays) {
    static const char cut_scene[] =
        "<Sequence Flags=\"136\" StartTime=\"0\" EndTime=\"1\"><Nodes/></Sequence>";
    static const char plain[] =
        "<Sequence Flags=\"128\" StartTime=\"0\" EndTime=\"1\"><Nodes/></Sequence>";
    static f64 cut_x[128], cut_z[128], plain_x[128], plain_z[128];
    BreakRuntimeError result = BREAK_RUNTIME_FAILED;
    int exit_code = -1;
    memset(cut_x, 0, sizeof(cut_x));
    memset(cut_z, 0, sizeof(cut_z));
    memset(plain_x, 0, sizeof(plain_x));
    memset(plain_z, 0, sizeof(plain_z));
    movie_flag_run(cut_scene, cut_x, cut_z, 128u, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    movie_flag_run(plain, plain_x, plain_z, 128u, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    /* the plain run chases during the first second */
    ASSERT_TRUE(plain_x[50] != plain_x[10] || plain_z[50] != plain_z[10]);
    /* the cut scene holds the Chaser where the level put it */
    ASSERT_TRUE(cut_x[50] == cut_x[10] && cut_z[50] == cut_z[10]);
    /* and lets it chase again once it ended (it plays ticks 1..60) */
    ASSERT_TRUE(cut_x[95] != cut_x[65] || cut_z[95] != cut_z[65]);
}

static u32 movie_trigger_run(const char *movie_text, u32 *out_max_nav_version,
                             BreakRuntimeError *out_result, int *out_exit_code) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "1 key w 1\n"
        "181 quit\n";
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    char line[1024];
    FILE *file;
    CoreAppConfig config;
    u32 posts = 0u;
    *out_max_nav_version = 0u;
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_trigger_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_trigger_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_trigger_xml");
    file = fopen(scenario_path, "wb");
    if (!file) return 0u;
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    if (!file) return 0u;
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    *out_result = core_app_run(&config, out_exit_code);
    file = fopen(trace_path, "rb");
    if (file) {
        while (fgets(line, (int)sizeof(line), file)) {
            if (strstr(line, "event=flow kind=post key=1001 ")) posts++;
            if (strstr(line, "event=sim ")) {
                const char *nav = strstr(line, "nav_version=");
                if (nav) {
                    u32 version = (u32)strtoul(nav + 12, NULL, 10);
                    if (version > *out_max_nav_version) *out_max_nav_version = version;
                }
            }
        }
        (void)fclose(file);
    }
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
    return posts;
}

/* NO_TRIGGERS (0x1000) on a cut scene drops the area enter events while it
 * plays (the reference es_DisableTriggers makes CEntity::SendEvent swallow
 * ENTERAREA / LEAVEAREA for area triggers). The User walks into the trigger
 * area at about tick 30, so a 3 s cut scene swallows that enter and the
 * flow post it causes; a plain cut scene keeps it. */
TEST(cut_scene_no_triggers_drops_the_area_enter) {
    static const char swallow[] =
        "<Sequence Flags=\"4104\" StartTime=\"0\" EndTime=\"3\"><Nodes/></Sequence>";
    static const char keep[] =
        "<Sequence Flags=\"8\" StartTime=\"0\" EndTime=\"3\"><Nodes/></Sequence>";
    BreakRuntimeError result = BREAK_RUNTIME_FAILED;
    int exit_code = -1;
    u32 max_nav_version = 0u;
    u32 posts = movie_trigger_run(keep, &max_nav_version, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(posts, 1u);
    ASSERT_TRUE(max_nav_version > 1u);
    max_nav_version = 0u;
    posts = movie_trigger_run(swallow, &max_nav_version, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(posts, 0u);
    /* The sight area is AI perception, not an area-trigger entity. Its enter
     * still adds the dynamic wall while ProximityTrigger/AreaTrigger events
     * are disabled. */
    ASSERT_TRUE(max_nav_version > 1u);
}

/* The world-sound flag (0x200) on a cut scene: the reference BeginCutScene
 * sets the movie fade-out volume to 0 and EndCutScene sets it back to 1. The
 * 1 s cut scene mutes the world in its first tick and restores it in the
 * tick it stops playing; a plain cut scene, and the flag on a sequence that
 * is not a cut scene, never change the volume. */
static void movie_volume_run(const char *movie_text, char *out, usize capacity,
                             BreakRuntimeError *out_result, int *out_exit_code) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "100 quit\n";
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    char line[1024];
    FILE *file;
    CoreAppConfig config;
    usize used = 0u;
    out[0] = '\0';
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_volume_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_volume_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_volume_xml");
    file = fopen(scenario_path, "wb");
    if (!file) return;
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    if (!file) return;
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    *out_result = core_app_run(&config, out_exit_code);
    file = fopen(trace_path, "rb");
    if (file) {
        while (fgets(line, (int)sizeof(line), file)) {
            const char *volume = strstr(line, "kind=world_volume ");
            const char *movie = strstr(line, "event=movie tick=");
            unsigned tick = 0u, playing = 0u;
            int written;
            if (volume) {
                written = snprintf(out + used, capacity - used, "%s", strstr(volume, "volume="));
            } else if (movie &&
                       sscanf(movie, "event=movie tick=%u playing=%u", &tick, &playing) == 2) {
                written = snprintf(out + used, capacity - used, "tick=%u playing=%u\n", tick,
                                   playing);
            } else {
                continue;
            }
            if (written < 0 || (usize)written >= capacity - used) break;
            used += (usize)written;
        }
        (void)fclose(file);
    }
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
}

TEST(cut_scene_no_world_sounds_mutes_the_world_while_it_plays) {
    static const char muted[] =
        "<Sequence Flags=\"520\" StartTime=\"0\" EndTime=\"1\"><Nodes/></Sequence>";
    static const char plain[] =
        "<Sequence Flags=\"8\" StartTime=\"0\" EndTime=\"1\"><Nodes/></Sequence>";
    static const char loose[] =
        "<Sequence Flags=\"512\" StartTime=\"0\" EndTime=\"1\"><Nodes/></Sequence>";
    static char text[16384];
    BreakRuntimeError result = BREAK_RUNTIME_FAILED;
    int exit_code = -1;
    const char *mute;
    const char *restore;
    movie_volume_run(muted, text, sizeof(text), &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    mute = strstr(text, "volume=0\n");
    restore = strstr(text, "volume=1\n");
    ASSERT_NOT_NULL(mute);
    ASSERT_NOT_NULL(restore);
    /* The audio queue drains at the end of the tick, after the movie line:
     * muted in the first movie tick, restored in the tick the sequence
     * stops playing. */
    ASSERT_TRUE(strncmp(text, "tick=1 playing=1\nvolume=0\ntick=2 ",
                        strlen("tick=1 playing=1\nvolume=0\ntick=2 ")) == 0);
    {
        const char *stopped = strstr(text, "playing=0\n");
        ASSERT_NOT_NULL(stopped);
        ASSERT_TRUE(strstr(text, "playing=1\n") < stopped);
        ASSERT_TRUE(strncmp(stopped, "playing=0\nvolume=1\n",
                            strlen("playing=0\nvolume=1\n")) == 0);
        ASSERT_TRUE(strstr(stopped, "playing=1\n") == NULL);
    }
    ASSERT_TRUE((strstr(mute + 1, "volume=0\n")) == NULL);
    ASSERT_TRUE((strstr(restore + 1, "volume=")) == NULL);
    movie_volume_run(plain, text, sizeof(text), &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_TRUE((strstr(text, "volume=")) == NULL);
    movie_volume_run(loose, text, sizeof(text), &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_TRUE((strstr(text, "volume=")) == NULL);
}

/* The controlled-actor flag (0x20) on a cut scene makes the AI ignore the
 * controlled actor: the reference BeginCutScene hides it and sets the AI
 * ignore CVar, so CAIActor::IsHostile returns false for it, which the
 * perception pass checks before line of sight. The Chaser starts chasing
 * only once it sees the User, so for the 1 s cut scene it stays where the
 * level put it, then sees the User and chases. */
TEST(cut_scene_controlled_actor_flag_hides_the_user_from_the_chaser) {
    static const char hidden[] =
        "<Sequence Flags=\"40\" StartTime=\"0\" EndTime=\"1\"><Nodes/></Sequence>";
    static const char plain[] =
        "<Sequence Flags=\"8\" StartTime=\"0\" EndTime=\"1\"><Nodes/></Sequence>";
    static f64 hid_x[128], hid_z[128], plain_x[128], plain_z[128];
    BreakRuntimeError result = BREAK_RUNTIME_FAILED;
    int exit_code = -1;
    memset(hid_x, 0, sizeof(hid_x));
    memset(hid_z, 0, sizeof(hid_z));
    memset(plain_x, 0, sizeof(plain_x));
    memset(plain_z, 0, sizeof(plain_z));
    movie_flag_run(plain, plain_x, plain_z, 128u, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    movie_flag_run(hidden, hid_x, hid_z, 128u, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_TRUE(plain_x[50] != plain_x[10] || plain_z[50] != plain_z[10]);
    ASSERT_TRUE(hid_x[50] == hid_x[10] && hid_z[50] == hid_z[10]);
    ASSERT_TRUE(hid_x[95] != hid_x[65] || hid_z[95] != hid_z[65]);
}

/* The controlled-actor flag also hides the controlled actor's entity (the
 * reference CEntity::Hide, whose ENTITY_EVENT_HIDE stops its render proxy):
 * while the cut scene plays, the User's world object (scene node 1, object
 * id 2) is not drawn; after it ends it is drawn again. */
TEST(cut_scene_controlled_actor_flag_hides_the_user_object) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "100 quit\n";
    static const char movie_text[] =
        "<Sequence Flags=\"40\" StartTime=\"0\" EndTime=\"1\"><Nodes/></Sequence>";
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    char line[2048];
    FILE *file;
    CoreAppConfig config;
    BreakRuntimeError result;
    int exit_code = -1;
    u32 hidden_frames = 0u, shown_frames = 0u, shown_during = 0u, hidden_after = 0u;
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_hide_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_hide_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_hide_xml");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    result = core_app_run(&config, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    file = fopen(trace_path, "rb");
    ASSERT_NOT_NULL(file);
    while (fgets(line, (int)sizeof(line), file)) {
        unsigned frame = 0u;
        const char *w = strstr(line, "kind=world frame=");
        const char *objects = strstr(line, " objects=");
        bool has_user;
        if (!w || !objects || sscanf(w, "kind=world frame=%u", &frame) != 1) continue;
        has_user = strncmp(objects, " objects=1,2,", 13) == 0;
        if (frame >= 1u && frame <= 59u) {
            if (has_user) shown_during++;
            else hidden_frames++;
        } else if (frame >= 62u) {
            if (has_user) shown_frames++;
            else hidden_after++;
        }
    }
    (void)fclose(file);
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
    ASSERT_EQ(shown_during, 0u);
    ASSERT_EQ(hidden_frames, 59u);
    ASSERT_EQ(hidden_after, 0u);
    ASSERT_TRUE(shown_frames > 30u);
}

/* The reference rules revive moves the actor to a spawn point. A Chaser that
 * comes back to life returns to its level spawn on the next tick and
 * starts chasing again from there. */
TEST(revived_chaser_returns_to_its_spawn) {
    f64 alive_x[64];
    f64 alive_z[64];
    f64 x[64];
    f64 z[64];
    ChaserDeathProbe alive;
    ChaserDeathProbe probe;
    BreakRuntimeError result;
    int exit_code = 0;
    u32 last = 0u;
    memset(&alive, 0, sizeof(alive));
    memset(&probe, 0, sizeof(probe));
    memset(alive_x, 0, sizeof(alive_x));
    memset(alive_z, 0, sizeof(alive_z));
    memset(x, 0, sizeof(x));
    memset(z, 0, sizeof(z));
    chaser_death_run(&alive, alive_x, alive_z, 64u, &last, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    probe.kill = true;
    probe.damage = (u32)BREAK_KERNEL_DEFAULT_HEALTH;
    probe.kill_at_bind = 15u;
    probe.revive_at_bind = 25u;
    chaser_death_run(&probe, x, z, 64u, &last, &result, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(last, 39u);
    ASSERT_TRUE(probe.died);
    ASSERT_TRUE(probe.revived);
    /* alive until the kill, so the frozen position is away from the spawn */
    u32 frozen = 0u;
    for (u32 tick = 2u; tick <= 39u; ++tick) {
        if (x[tick] == x[tick - 1u] && z[tick] == z[tick - 1u]) {
            frozen = tick - 1u;
            break;
        }
    }
    ASSERT_TRUE(frozen >= 10u);
    u32 moved = 0u;
    for (u32 tick = frozen + 1u; tick <= 39u; ++tick) {
        if (x[tick] != x[frozen] || z[tick] != z[frozen]) {
            moved = tick;
            break;
        }
    }
    ASSERT_TRUE(moved > frozen + 5u);
    ASSERT_TRUE(moved < 39u);
    /* the first tick after the revive takes the living run's first step from
     * the spawn, away from the frozen position */
    ASSERT_TRUE(x[moved] == alive_x[1] && z[moved] == alive_z[1]);
    ASSERT_TRUE(x[moved + 1u] == alive_x[2] && z[moved + 1u] == alive_z[2]);
    f64 dx = x[moved] - x[frozen];
    f64 dz = z[moved] - z[frozen];
    ASSERT_TRUE(sqrt(dx * dx + dz * dz) > 0.1);
}

TEST(level_users_replay_requires_network_off) {
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    char record_path[512];
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    test_tmp(record_path, sizeof(record_path), "core_app_level_users_record");
    run.network = true;
    run.with_intents = true;
    run.with_states = true;
    run.replay_path = record_path;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
}

TEST(level_users_record_requires_the_hook_pair) {
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    char record_path[512];
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    test_tmp(record_path, sizeof(record_path), "core_app_level_users_record");
    (void)remove(record_path);
    run.network = true;
    run.record_path = record_path;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
    run.with_intents = true;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
    (void)remove(record_path);
}

/* A rejected bindings file stops the run before the level-user record is
 * opened, so an existing record survives the typo. */
TEST(bad_input_bindings_keep_an_existing_level_user_record) {
    char record_path[512];
    char bindings_path[512];
    char line[64];
    FILE *f;
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    test_tmp(record_path, sizeof(record_path), "core_app_level_users_record");
    test_tmp(bindings_path, sizeof(bindings_path), "core_app_bad_bindings");
    f = fopen(record_path, "wb");
    ASSERT_NOT_NULL(f);
    ASSERT_TRUE(fputs("previous record\n", f) >= 0);
    ASSERT_EQ(fclose(f), 0);
    f = fopen(bindings_path, "wb");
    ASSERT_NOT_NULL(f);
    ASSERT_TRUE(fputs("version 1\nfrowrad key w 0 1\n", f) >= 0);
    ASSERT_EQ(fclose(f), 0);
    run.network = true;
    run.with_intents = true;
    run.with_states = true;
    run.record_path = record_path;
    run.input_bindings_path = bindings_path;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
    f = fopen(record_path, "rb");
    ASSERT_NOT_NULL(f);
    ASSERT_NOT_NULL(fgets(line, (int)sizeof(line), f));
    fclose(f);
    ASSERT_STR_EQ(line, "previous record\n");
    (void)remove(record_path);
    (void)remove(bindings_path);
}

TEST(level_users_replay_rejects_stale_entries) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "3 level\n"
        "6 quit\n";
    char record_path[512];
    FILE *record;
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    test_tmp(record_path, sizeof(record_path), "core_app_level_users_record");
    record = fopen(record_path, "wb");
    ASSERT_NOT_NULL(record);
    ASSERT_TRUE(fputs("core-app-level-users 1\n1 1 0 5 1 3 8\n", record) >= 0);
    ASSERT_EQ(fclose(record), 0);
    run.replay_path = record_path;
    level_user_run(&run, &probe, &result, &exit_code, scenario_text);
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
    (void)remove(record_path);
}

TEST(level_users_replay_rejects_unconsumed_entries) {
    char record_path[512];
    FILE *record;
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    test_tmp(record_path, sizeof(record_path), "core_app_level_users_record");
    record = fopen(record_path, "wb");
    ASSERT_NOT_NULL(record);
    ASSERT_TRUE(fputs("core-app-level-users 1\n1 1 0 5 1 3 8\n1 100 0 5 1 3 8\n", record) >= 0);
    ASSERT_EQ(fclose(record), 0);
    run.replay_path = record_path;
    level_user_run(&run, &probe, &result, &exit_code, k_level_user_scenario);
    ASSERT_EQ(result, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(exit_code, 2);
    (void)remove(record_path);
}

TEST(level_users_replay_streams_beyond_the_whole_file_cap) {
    /* the whole filtered trace is compared, several hundred KB per run */
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "514 quit\n";
    static char networked[4u * 1024u * 1024u];
    static char replayed[4u * 1024u * 1024u];
    char record_path[512];
    LevelUserProbe probe;
    LevelUserRunConfig run;
    BreakRuntimeError result;
    int exit_code = 0;
    u32 record_lines = 0u;
    FILE *record;
    char line[256];
    memset(networked, 0, sizeof(networked));
    memset(replayed, 0, sizeof(replayed));
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    test_tmp(record_path, sizeof(record_path), "core_app_level_users_record");
    (void)remove(record_path);
    run.network = true;
    run.with_intents = true;
    run.with_states = true;
    run.record_path = record_path;
    probe.mode = 3;
    level_user_run(&run, &probe, &result, &exit_code, scenario_text);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(level_user_core_trace(networked, sizeof(networked)), strlen(networked));
    record = fopen(record_path, "rb");
    ASSERT_NOT_NULL(record);
    while (fgets(line, (int)sizeof(line), record)) record_lines++;
    fclose(record);
    /* 8 slots x 513 ticks = 4104 applied entries plus the header: more than
     * the whole-file parser's 4096-entry cap (the file stays under 64 KiB). */
    ASSERT_TRUE(record_lines > 4097u);
    ASSERT_TRUE(strstr(networked, "event=level_user_join tick=1") != NULL);
    memset(&probe, 0, sizeof(probe));
    memset(&run, 0, sizeof(run));
    run.replay_path = record_path;
    level_user_run(&run, &probe, &result, &exit_code, scenario_text);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    ASSERT_EQ(level_user_core_trace(replayed, sizeof(replayed)), strlen(networked));
    ASSERT_STR_EQ(replayed, networked);
    (void)remove(record_path);
}


static const char *level_stream_file(const char *name, const void *bytes, usize size,
                                     char *path, usize capacity) {
    FILE *file;
    test_tmp(path, (int)capacity, name);
    file = fopen(path, "wb");
    if (!file) return NULL;
    if (size != 0u && fwrite(bytes, 1u, size, file) != size) {
        fclose(file);
        return NULL;
    }
    if (fclose(file) != 0) return NULL;
    return path;
}

static u32 level_user_view_test_bits(f32 value) {
    u32 bits = 0u;
    memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static void level_user_view_assert_rejected_in_both(const char *text) {
    char path[512];
    CoreAppLevelUserLog log;
    CoreAppLevelUserLogStream stream;
    CoreAppLevelUserLogEntry entry;
    bool has = false;
    memset(&log, 0, sizeof(log));
    ASSERT_EQ(parse_level_log(text, &log), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(log.entry_count, 0u);
    ASSERT_TRUE(log.entries == NULL);
    ASSERT_NOT_NULL(level_stream_file("core_app_level_view_rejected", text, strlen(text), path,
                                      sizeof(path)));
    ASSERT_EQ(core_app_level_user_log_stream_open(path, &stream), CORE_APP_SCENARIO_OK);
    {
        CoreAppScenarioStatus status;
        do {
            status = core_app_level_user_log_stream_next(&stream, &entry, &has);
        } while (status == CORE_APP_SCENARIO_OK && has);
        ASSERT_EQ(status, CORE_APP_SCENARIO_INVALID);
    }
    ASSERT_FALSE(has);
    core_app_level_user_log_stream_close(&stream);
    (void)remove(path);
}

TEST(level_user_view_log_roundtrip_preserves_bits_and_legacy) {
    static const char text[] =
        "core-app-level-users 1\n"
        "1 5 0 77 1 -8 8\n"
        "1 5 1 78 0 0 0 1\n"
        "1 5 2 79 1 2 -3 1 3 3204448256 1056964608 3207922931\n";
    static const u32 expected_bits[3] = {0xbf000000u, 0x3f000000u, 0xbf3504f3u};
    char path[512];
    CoreAppLevelUserLog log;
    CoreAppLevelUserLogStream stream;
    CoreAppLevelUserLogEntry entry;
    bool has = false;
    memset(&log, 0, sizeof(log));
    ASSERT_EQ(parse_level_log(text, &log), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(log.entry_count, 3u);
    for (u32 i = 0u; i < 2u; ++i) {
        ASSERT_EQ(log.entries[i].intent.view_flags, 0u);
        ASSERT_EQ(log.entries[i].intent.view_direction[0], 0.0f);
        ASSERT_EQ(log.entries[i].intent.view_direction[1], 0.0f);
        ASSERT_EQ(log.entries[i].intent.view_direction[2], 0.0f);
    }
    ASSERT_EQ(log.entries[2].intent.view_flags,
              CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_EQ(level_user_view_test_bits(log.entries[2].intent.view_direction[axis]),
                  expected_bits[axis]);
    }

    ASSERT_NOT_NULL(level_stream_file("core_app_level_view_roundtrip", text, strlen(text), path,
                                      sizeof(path)));
    ASSERT_EQ(core_app_level_user_log_stream_open(path, &stream), CORE_APP_SCENARIO_OK);
    for (u32 i = 0u; i < 3u; ++i) {
        const CoreAppLevelUserLogEntry *whole = &log.entries[i];
        ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has),
                  CORE_APP_SCENARIO_OK);
        ASSERT_TRUE(has);
        ASSERT_EQ(entry.generation, whole->generation);
        ASSERT_EQ(entry.tick, whole->tick);
        ASSERT_EQ(entry.intent.slot, whole->intent.slot);
        ASSERT_EQ(entry.intent.flags, whole->intent.flags);
        ASSERT_EQ(entry.intent.session, whole->intent.session);
        ASSERT_EQ(entry.intent.ax, whole->intent.ax);
        ASSERT_EQ(entry.intent.ay, whole->intent.ay);
        ASSERT_EQ(entry.intent.buttons, whole->intent.buttons);
        ASSERT_EQ(entry.intent.view_flags, whole->intent.view_flags);
        for (u32 axis = 0u; axis < 3u; ++axis) {
            ASSERT_EQ(level_user_view_test_bits(entry.intent.view_direction[axis]),
                      level_user_view_test_bits(whole->intent.view_direction[axis]));
        }
    }
    ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has), CORE_APP_SCENARIO_OK);
    ASSERT_FALSE(has);
    core_app_level_user_log_stream_close(&stream);
    (void)remove(path);
    core_app_level_user_log_clear(&log);
}

TEST(level_user_view_intent_validation_rejects_malformed) {
    static const char *const rejected_logs[] = {
        "core-app-level-users 1\n1 1 0 1 1 0 0 0 0\n",
        "core-app-level-users 1\n1 1 0 1 1 0 0 0 3 0 0\n",
        "core-app-level-users 1\n"
        "1 1 0 1 1 0 0 0 3 3204448256 1056964608 3207922931 0\n",
        "core-app-level-users 1\n1 1 0 1 1 0 0 0 2 0 0 0\n",
        "core-app-level-users 1\n1 1 0 1 1 0 0 0 4 0 0 0\n",
        "core-app-level-users 1\n1 1 0 1 1 0 0 0 4294967296 0 0 0\n",
        "core-app-level-users 1\n"
        "1 1 1 1 0 0 0 0 0 0 0 0\n"
        "1 1 0 2 0 0 0 0 0 0 0 0\n"
    };
    SimFixture fixture;
    CoreAppLevelUsers users;
    CoreAppLevelUserEvents events;
    CoreAppLevelUserIntent accepted[5];
    CoreAppLevelUserIntent malformed[9];
    ASSERT_TRUE(level_users_fixture(&fixture, &users));
    for (u32 i = 0u; i < 5u; ++i) accepted[i] = level_intent(i, i + 1u, 0, 0);
    accepted[1].view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED;
    accepted[2].view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;
    accepted[2].view_direction[0] = -0.5f;
    accepted[2].view_direction[1] = 0.5f;
    accepted[2].view_direction[2] = -0.707106781f;
    accepted[3].view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;
    accepted[3].view_direction[0] = 1.00005f;
    accepted[4].view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;
    accepted[4].view_direction[0] = 0.99995f;
    ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, accepted, 5u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.rejected, 0u);
    ASSERT_EQ(events.applied_count, 5u);
    ASSERT_EQ(events.join_count, 5u);
    for (u32 i = 0u; i < 5u; ++i) {
        ASSERT_EQ(events.applied[i].view_flags, accepted[i].view_flags);
        for (u32 axis = 0u; axis < 3u; ++axis) {
            ASSERT_EQ(level_user_view_test_bits(events.applied[i].view_direction[axis]),
                      level_user_view_test_bits(accepted[i].view_direction[axis]));
        }
    }

    for (u32 i = 0u; i < 9u; ++i) malformed[i] = level_intent(0u, 9u, 0, 0);
    malformed[0].view_flags = CORE_APP_LEVEL_USER_VIEW_VALID;
    malformed[1].view_flags = 4u;
    malformed[2].view_direction[0] = 1.0f;
    malformed[3].view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED;
    malformed[3].view_direction[1] = -0.5f;
    malformed[4].view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;
    malformed[4].view_direction[0] = NAN;
    malformed[5].view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;
    malformed[5].view_direction[1] = INFINITY;
    malformed[6].view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;
    malformed[6].view_direction[2] = -INFINITY;
    malformed[7].view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;
    malformed[7].view_direction[0] = 1.0f;
    malformed[7].view_direction[1] = 1.0f;
    malformed[8].view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID;
    malformed[8].view_direction[0] = 1.0002f;
    for (u32 i = 0u; i < 9u; ++i) {
        ASSERT_EQ(core_app_level_users_reset(&users, vec3(0.0f, 0.5f, 0.0f)), BREAK_RUNTIME_OK);
        ASSERT_EQ(core_app_level_users_apply(&users, fixture.physics, &malformed[i], 1u, &events),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(events.rejected, 1u);
        ASSERT_EQ(events.applied_count, 0u);
        ASSERT_EQ(events.join_count, 0u);
        ASSERT_EQ(events.state_count, 0u);
        ASSERT_FALSE(users.slots[0].live);
    }
    for (u32 i = 0u; i < sizeof(rejected_logs) / sizeof(rejected_logs[0]); ++i) {
        level_user_view_assert_rejected_in_both(rejected_logs[i]);
    }
    sim_fixture_dispose(&fixture);
}

TEST(level_user_log_stream_validates_lines_and_latches_failures) {
    char path[512];
    CoreAppLevelUserLogStream stream;
    CoreAppLevelUserLogEntry entry;
    bool has = false;
    /* CRLF, then a final line without a trailing newline, then EOF twice. */
    const char *text = "core-app-level-users 1\r\n1 5 0 77 1 -8 8 1\r\n1 6 0 77 0 0 0";
    ASSERT_NOT_NULL(level_stream_file("core_app_level_stream", text, strlen(text), path,
                                      sizeof(path)));
    ASSERT_EQ(core_app_level_user_log_stream_open(path, &stream), CORE_APP_SCENARIO_OK);
    ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has), CORE_APP_SCENARIO_OK);
    ASSERT_TRUE(has);
    ASSERT_EQ(entry.generation, 1u);
    ASSERT_EQ(entry.tick, 5u);
    ASSERT_EQ(entry.intent.ax, -8);
    ASSERT_EQ(entry.intent.buttons, CORE_APP_LEVEL_USER_BUTTON_INTERACT);
    ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has), CORE_APP_SCENARIO_OK);
    ASSERT_TRUE(has);
    ASSERT_EQ(entry.tick, 6u);
    ASSERT_EQ(entry.intent.buttons, 0u);
    ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has), CORE_APP_SCENARIO_OK);
    ASSERT_FALSE(has);
    ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has), CORE_APP_SCENARIO_OK);
    ASSERT_FALSE(has);
    core_app_level_user_log_stream_close(&stream);
    (void)remove(path);

    /* a bad header fails at open */
    ASSERT_NOT_NULL(level_stream_file("core_app_level_stream", "nope\n1 5 0 77 1 -8 8\n", 22u,
                                      path, sizeof(path)));
    ASSERT_EQ(core_app_level_user_log_stream_open(path, &stream), CORE_APP_SCENARIO_INVALID);
    ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has),
              CORE_APP_SCENARIO_INVALID);
    core_app_level_user_log_stream_close(&stream);
    (void)remove(path);

    /* an embedded NUL is invalid, and the failure is latched */
    {
        static const char with_nul[] = "core-app-level-users 1\n1 5 0 77 1 -8 8\n\0junk";
        ASSERT_NOT_NULL(level_stream_file("core_app_level_stream", with_nul,
                                          sizeof(with_nul) - 1u, path, sizeof(path)));
        ASSERT_EQ(core_app_level_user_log_stream_open(path, &stream), CORE_APP_SCENARIO_OK);
        ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has),
                  CORE_APP_SCENARIO_OK);
        ASSERT_TRUE(has);
        ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has),
                  CORE_APP_SCENARIO_INVALID);
        ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has),
                  CORE_APP_SCENARIO_INVALID);
        core_app_level_user_log_stream_close(&stream);
        (void)remove(path);
    }

    /* a line of exactly CORE_APP_SCENARIO_MAX_LINE bytes followed by CRLF is
     * accepted by the stream and the whole-file parser alike */
    {
        static const char header[] = "core-app-level-users 1\r\n";
        static const char rest[] = " 5 0 77 1 -8 8\r\n";
        char crlf_text[sizeof(header) + CORE_APP_SCENARIO_MAX_LINE + 4u];
        const usize pad = CORE_APP_SCENARIO_MAX_LINE - (sizeof(rest) - 3u);
        usize at = sizeof(header) - 1u;
        CoreAppLevelUserLog log;
        memcpy(crlf_text, header, at);
        memset(crlf_text + at, '0', pad - 1u);
        at += pad - 1u;
        crlf_text[at++] = '1';
        memcpy(crlf_text + at, rest, sizeof(rest) - 1u);
        at += sizeof(rest) - 1u;
        ASSERT_EQ(at - (sizeof(header) - 1u) - 2u, (usize)CORE_APP_SCENARIO_MAX_LINE);
        memset(&log, 0, sizeof(log));
        ASSERT_EQ(core_app_level_user_log_parse(crlf_text, at, &log), CORE_APP_SCENARIO_OK);
        ASSERT_EQ(log.entry_count, 1u);
        core_app_level_user_log_clear(&log);
        ASSERT_NOT_NULL(level_stream_file("core_app_level_stream", crlf_text, at, path, sizeof(path)));
        ASSERT_EQ(core_app_level_user_log_stream_open(path, &stream), CORE_APP_SCENARIO_OK);
        ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has),
                  CORE_APP_SCENARIO_OK);
        ASSERT_TRUE(has);
        ASSERT_EQ(entry.generation, 1u);
        ASSERT_EQ(entry.intent.ax, -8);
        core_app_level_user_log_stream_close(&stream);
        (void)remove(path);
    }

    /* an overlong line is invalid */
    {
        char big[700];
        FILE *file;
        memset(big, '1', sizeof(big));
        test_tmp(path, sizeof(path), "core_app_level_stream");
        file = fopen(path, "wb");
        ASSERT_NOT_NULL(file);
        ASSERT_TRUE(fputs("core-app-level-users 1\n", file) >= 0);
        ASSERT_EQ(fwrite(big, 1u, sizeof(big), file), sizeof(big));
        ASSERT_EQ(fclose(file), 0);
        ASSERT_EQ(core_app_level_user_log_stream_open(path, &stream), CORE_APP_SCENARIO_OK);
        ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has),
                  CORE_APP_SCENARIO_INVALID);
        ASSERT_EQ(core_app_level_user_log_stream_next(&stream, &entry, &has),
                  CORE_APP_SCENARIO_INVALID);
        core_app_level_user_log_stream_close(&stream);
        (void)remove(path);
    }
}

/* core_app binds the movie's console variable nodes to the console
 * variables the host gives in CoreAppConfig.cvars: a float variable
 * follows the node's track, a missing one is left alone. */
TEST(movie_cvar_node_drives_a_console_variable) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n90 quit\n";
    static const char movie_text[] =
        "<Sequence EndTime=\"1\"><Nodes><Node Id=\"1\" Type=\"4\" Name=\"test.fade\">"
        "<Track ParamId=\"19\" Type=\"4\"><Key time=\"0\" value=\"0,0\" ds=\"0,0\" dd=\"0,0\"/>"
        "<Key time=\"1\" value=\"1,0.75\" ds=\"0,0\" dd=\"0,0\"/></Track></Node>"
        "<Node Id=\"2\" Type=\"4\" Name=\"test.missing\">"
        "<Track ParamId=\"19\" Type=\"4\" defaultValue=\"0,3\"/></Node>"
        "</Nodes></Sequence>";
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    FILE *file;
    CoreAppConfig config;
    BreakCVarRegistry *cvars = break_cvar_create(8u);
    BreakCVarDesc fade;
    BreakCVarDesc procedural;
    BreakCVarValue value;
    int exit_code = -1;
    ASSERT_NOT_NULL(cvars);
    memset(&fade, 0, sizeof(fade));
    fade.name = "test.fade";
    fade.type = BREAK_CVAR_FLOAT;
    fade.default_value.number = 0.25;
    fade.min_number = -10.0;
    fade.max_number = 10.0;
    ASSERT_EQ(break_cvar_register(cvars, &fade), BREAK_CVAR_OK);
    memset(&procedural, 0, sizeof(procedural));
    procedural.name = "ca_eyes_procedural";
    procedural.type = BREAK_CVAR_INT;
    procedural.default_value.integer = 7;
    procedural.min_integer = 0;
    procedural.max_integer = 10;
    ASSERT_EQ(break_cvar_register(cvars, &procedural), BREAK_CVAR_OK);
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_cvar_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_cvar_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_cvar_xml");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    config.cvars = cvars;
    ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    {
        char line[512];
        u32 sets = 0u, refused = 0u;
        u32 proc_disabled = 0u, proc_restored = 0u;
        file = fopen(trace_path, "rb");
        ASSERT_NOT_NULL(file);
        while (fgets(line, (int)sizeof(line), file)) {
            if (!strstr(line, "event=movie_cvar ")) continue;
            if (strstr(line, "name=test.fade") && strstr(line, "set=1")) sets++;
            if (strstr(line, "name=test.missing")) refused++;
            if (strstr(line, "name=ca_eyes_procedural") && strstr(line, "value=0 ") &&
                strstr(line, "set=1")) {
                proc_disabled++;
            }
            if (strstr(line, "name=ca_eyes_procedural") && strstr(line, "value=1 ") &&
                strstr(line, "set=1")) {
                proc_restored++;
            }
        }
        (void)fclose(file);
        ASSERT_TRUE(sets > 10u);
        /* a missing variable is never handed to the set hook */
        ASSERT_EQ(refused, 0u);
        ASSERT_EQ(proc_disabled, 1u);
        ASSERT_EQ(proc_restored, 1u);
    }
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
    ASSERT_EQ(break_cvar_get(cvars, "test.fade", BREAK_CVAR_FLOAT, &value), BREAK_CVAR_OK);
    /* the stop frame at the range end sets the last key */
    ASSERT_FLOAT_EQ(value.number, 0.75, 1e-6);
    ASSERT_FALSE(break_cvar_exists(cvars, "test.missing"));
    /* Stop restores 1, not the original value 7. */
    ASSERT_EQ(break_cvar_get(cvars, "ca_eyes_procedural", BREAK_CVAR_INT, &value), BREAK_CVAR_OK);
    ASSERT_EQ(value.integer, 1);
    break_cvar_destroy(cvars);
}

/* A CVar node value no i64 holds is not set on an int variable, even one
 * whose range is all of i64: the variable keeps its value and the trace
 * says set=0. */
TEST(movie_cvar_node_value_outside_i64_is_not_set) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n20 quit\n";
    static const char movie_text[] =
        "<Sequence EndTime=\"1\"><Nodes><Node Id=\"1\" Type=\"4\" Name=\"test.count\">"
        "<Track ParamId=\"19\" Type=\"4\" defaultValue=\"0,1e30\"/></Node>"
        "</Nodes></Sequence>";
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    FILE *file;
    CoreAppConfig config;
    BreakCVarRegistry *cvars = break_cvar_create(8u);
    BreakCVarDesc count;
    BreakCVarValue value;
    int exit_code = -1;
    u32 traced = 0u, set = 0u;
    ASSERT_NOT_NULL(cvars);
    memset(&count, 0, sizeof(count));
    count.name = "test.count";
    count.type = BREAK_CVAR_INT;
    count.default_value.integer = 5;
    count.min_integer = INT64_MIN;
    count.max_integer = INT64_MAX;
    ASSERT_EQ(break_cvar_register(cvars, &count), BREAK_CVAR_OK);
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_cvar_i64_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_cvar_i64_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_cvar_i64_xml");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    config.cvars = cvars;
    ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    {
        char line[512];
        file = fopen(trace_path, "rb");
        ASSERT_NOT_NULL(file);
        while (fgets(line, (int)sizeof(line), file)) {
            if (!strstr(line, "event=movie_cvar ") || !strstr(line, "name=test.count")) continue;
            traced++;
            if (strstr(line, "set=1")) set++;
        }
        (void)fclose(file);
    }
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
    ASSERT_TRUE(traced > 0u);
    ASSERT_EQ(set, 0u);
    ASSERT_EQ(break_cvar_get(cvars, "test.count", BREAK_CVAR_INT, &value), BREAK_CVAR_OK);
    ASSERT_EQ(value.integer, 5);
    break_cvar_destroy(cvars);
}

/* Track events from an event node are traced as event=movie_track_event
 * on the tick they fire, with their name and value. */
TEST(movie_track_events_are_traced) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n90 quit\n";
    static const char movie_text[] =
        "<Sequence EndTime=\"1\"><Nodes><Node Id=\"1\" Type=\"7\" Name=\"E\">"
        "<Track ParamId=\"22\" Type=\"17\"><Key time=\"0.5\" event=\"bell\" eventValue=\"ring\"/>"
        "</Track></Node></Nodes></Sequence>";
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    char line[512];
    FILE *file;
    CoreAppConfig config;
    int exit_code = -1;
    unsigned fired_tick = 0u, lines = 0u;
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_event_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_event_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_event_xml");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    file = fopen(trace_path, "rb");
    ASSERT_NOT_NULL(file);
    while (fgets(line, (int)sizeof(line), file)) {
        const char *m = strstr(line, "event=movie_track_event ");
        unsigned tick = 0u;
        if (!m) continue;
        lines++;
        ASSERT_EQ(sscanf(m, "event=movie_track_event tick=%u", &tick), 1);
        ASSERT_NOT_NULL(strstr(m, " count=1 name=bell value=ring"));
        fired_tick = tick;
    }
    (void)fclose(file);
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
    ASSERT_EQ(lines, 1u);
    /* the sequence starts on tick 1 at time 0; tick n animates time
     * (n - 1) / 60, so the key at 0.5 fires on tick 31 */
    ASSERT_EQ(fired_tick, 31u);
}

/* ScriptVar nodes write the level's director module: a global and an
 * existing state-table field succeed, while a missing table is refused
 * instead of being created. Each write is traced with its result. */
TEST(movie_script_vars_write_the_director_lua_module) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "4 quit\n";
    static const char movie_text[] =
        "<Sequence Name=\"scripts\" StartTime=\"0\" EndTime=\"0.05\"><Nodes>"
        "<Node Id=\"1\" Type=\"5\" Name=\"movie_speed\"><Track ParamId=\"19\" Type=\"4\">"
        "<Key time=\"0\" value=\"0,1.5\" ds=\"0,0\" dd=\"0,0\"/></Track></Node>"
        "<Node Id=\"2\" Type=\"5\" Name=\"state.movie_time\"><Track ParamId=\"19\" Type=\"4\">"
        "<Key time=\"0\" value=\"0,2.5\" ds=\"0,0\" dd=\"0,0\"/></Track></Node>"
        "<Node Id=\"3\" Type=\"5\" Name=\"missing.value\"><Track ParamId=\"19\" Type=\"4\">"
        "<Key time=\"0\" value=\"0,3.5\" ds=\"0,0\" dd=\"0,0\"/></Track></Node>"
        "</Nodes></Sequence>";
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    char line[1024];
    FILE *file;
    CoreAppConfig config;
    BreakRuntimeError result;
    int exit_code = -1;
    u32 writes = 0u;
    bool global_set = false;
    bool state_set = false;
    bool missing_refused = false;
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_script_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_script_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_script_xml");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    result = core_app_run(&config, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    file = fopen(trace_path, "rb");
    ASSERT_NOT_NULL(file);
    while (fgets(line, (int)sizeof(line), file)) {
        unsigned tick = 0u, set = 0u;
        char name[128];
        char key[128];
        char value[32];
        char *event = strstr(line, "event=movie_script ");
        if (!event) continue;
        ASSERT_EQ(sscanf(event, "event=movie_script tick=%u name=%127s key=%127s value=%31s set=%u",
                         &tick, name, key, value, &set),
                  5);
        writes++;
        if (strcmp(name, "movie_speed") == 0 && strcmp(key, "-") == 0 && set == 1u &&
            strcmp(value, "1.5") == 0) {
            global_set = true;
        } else if (strcmp(name, "state") == 0 && strcmp(key, "movie_time") == 0 && set == 1u &&
                   strcmp(value, "2.5") == 0) {
            state_set = true;
        } else if (strcmp(name, "missing") == 0 && strcmp(key, "value") == 0 && set == 0u) {
            missing_refused = true;
        }
    }
    (void)fclose(file);
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
    ASSERT_EQ(writes, 3u);
    ASSERT_TRUE(global_set);
    ASSERT_TRUE(state_set);
    ASSERT_TRUE(missing_refused);
}

/* The locomotion state evaluates the loaded animation clip, not just its
 * walk/run weights. The first frame is idle; the second has both locomotion
 * layers active, both mapped to the one loaded clip. They sample at dt and
 * 2*dt without the missing-second-clip fallback attenuating the pose. */
TEST(locomotion_evaluates_the_loaded_animation_clip) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "2 key w 1\n"
        "4 quit\n";
    char scenario_path[512];
    char trace_path[512];
    char line[1024];
    FILE *file;
    CoreAppConfig config;
    BreakRuntimeError result;
    int exit_code = -1;
    f32 px[2] = {0.0f, 0.0f};
    f32 py[2] = {0.0f, 0.0f};
    f32 qy[2] = {0.0f, 0.0f};
    f32 sx[2] = {0.0f, 0.0f};
    u32 poses = 0u;
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_loco_pose_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_loco_pose_trace");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    result = core_app_run(&config, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    file = fopen(trace_path, "rb");
    ASSERT_NOT_NULL(file);
    while (fgets(line, (int)sizeof(line), file) && poses < 2u) {
        char *event = strstr(line, "event=loco ");
        char *pose = event ? strstr(event, "px=") : NULL;
        f32 pz = 0.0f;
        if (!pose) continue;
        ASSERT_EQ(sscanf(pose, "px=%f py=%f pz=%f qy=%f sx=%f",
                         &px[poses], &py[poses], &pz, &qy[poses], &sx[poses]),
                  5);
        poses++;
    }
    (void)fclose(file);
    (void)remove(scenario_path);
    (void)remove(trace_path);
    ASSERT_EQ(poses, 2u);
    ASSERT_FLOAT_EQ(px[0], 1.0f / 30.0f, 2e-5);
    ASSERT_FLOAT_EQ(px[1], 2.0f / 30.0f, 2e-5);
    ASSERT_FLOAT_EQ(py[0], 1.0f / 15.0f, 2e-5);
    ASSERT_FLOAT_EQ(py[1], 2.0f / 15.0f, 2e-5);
    ASSERT_TRUE(qy[0] > 0.0f);
    ASSERT_TRUE(qy[1] > qy[0]);
    ASSERT_FLOAT_EQ(sx[0], 1.0f + 1.0f / 30.0f, 2e-5);
    ASSERT_FLOAT_EQ(sx[1], 1.0f + 2.0f / 30.0f, 2e-5);
}

/* A Character track owns the pose while it plays: the first seek is to
 * zero, subsequent frames use the normalized key time, and its blend timer
 * advances without advancing the speed-zero clip. At the end ordinary
 * locomotion resumes from the time saved before the takeover. */
TEST(movie_character_track_drives_the_pose_and_restores_locomotion) {
    static const char scenario_text[] =
        "core-app-scenario 1\n"
        "seed 12648430\n"
        "fixed-dt-ns 16666667\n"
        "1 level\n"
        "1 pad 0 1 0.5\n"
        "2 movie-play\n"
        "4 pad 0 1 0\n"
        "6 quit\n";
    static const char movie_text[] =
        "<Sequence Name=\"anim\" StartTime=\"0\" EndTime=\"0.06\"><Nodes>"
        "<Node Id=\"1\" Type=\"1\" Name=\"User\"><Track ParamId=\"10\" Type=\"10\">"
        "<Key time=\"0\" anim=\"walk\" blend=\"0.025\"/></Track></Node></Nodes></Sequence>";
    char scenario_path[512];
    char trace_path[512];
    char movie_path[512];
    char line[1024];
    FILE *file;
    CoreAppConfig config;
    BreakRuntimeError result;
    int exit_code = -1;
    f32 px[5] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    u32 fade[5] = {0u, 0u, 0u, 0u, 0u};
    u32 poses = 0u;
    memset(&config, 0, sizeof(config));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_pose_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_pose_trace");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_pose_xml");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    result = core_app_run(&config, &exit_code);
    ASSERT_EQ(result, BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    file = fopen(trace_path, "rb");
    ASSERT_NOT_NULL(file);
    while (fgets(line, (int)sizeof(line), file) && poses < 5u) {
        char *event = strstr(line, "event=loco ");
        char *pose = event ? strstr(event, "px=") : NULL;
        f32 py = 0.0f, pz = 0.0f, qy = 0.0f, sx = 0.0f;
        if (!pose) continue;
        ASSERT_EQ(sscanf(pose, "px=%f py=%f pz=%f qy=%f sx=%f fade=%u",
                         &px[poses], &py, &pz, &qy, &sx, &fade[poses]),
                  6);
        poses++;
    }
    (void)fclose(file);
    ASSERT_EQ(poses, 5u);
    ASSERT_FLOAT_EQ(px[0], 1.0f / 30.0f, 2e-5);
    ASSERT_FLOAT_EQ(px[1], 0.0f, 2e-5);
    ASSERT_FLOAT_EQ(px[2], 1.0f / 30.0f, 2e-5);
    ASSERT_FLOAT_EQ(px[3], 2.0f / 30.0f, 2e-5);
    ASSERT_FLOAT_EQ(px[4], 2.0f / 30.0f, 2e-5);
    ASSERT_EQ(fade[0], 0u);
    ASSERT_EQ(fade[1], 1u);
    ASSERT_EQ(fade[2], 0u);
    ASSERT_EQ(fade[3], 0u);
    ASSERT_EQ(fade[4], 0u);

    /* An animation the set does not contain never takes over the pose. */
    {
        static const char unknown[] =
            "<Sequence Name=\"unknown\" StartTime=\"0\" EndTime=\"0.06\"><Nodes>"
            "<Node Id=\"1\" Type=\"1\" Name=\"User\"><Track ParamId=\"10\" Type=\"10\">"
            "<Key time=\"0\" anim=\"nobody\"/></Track></Node></Nodes></Sequence>";
        static const char idle_scenario[] =
            "core-app-scenario 1\n"
            "seed 12648430\n"
            "fixed-dt-ns 16666667\n"
            "1 level\n"
            "2 movie-play\n"
            "6 quit\n";
        file = fopen(scenario_path, "wb");
        ASSERT_NOT_NULL(file);
        (void)fputs(idle_scenario, file);
        (void)fclose(file);
        file = fopen(movie_path, "wb");
        ASSERT_NOT_NULL(file);
        (void)fputs(unknown, file);
        (void)fclose(file);
        exit_code = -1;
        result = core_app_run(&config, &exit_code);
        ASSERT_EQ(result, BREAK_RUNTIME_OK);
        ASSERT_EQ(exit_code, 0);
        file = fopen(trace_path, "rb");
        ASSERT_NOT_NULL(file);
        poses = 0u;
        while (fgets(line, (int)sizeof(line), file) && poses < 2u) {
            char *event = strstr(line, "event=loco ");
            char *pose = event ? strstr(event, "px=") : NULL;
            f32 py = 0.0f, pz = 0.0f, qy = 0.0f, sx = 0.0f;
            if (!pose) continue;
            ASSERT_EQ(sscanf(pose, "px=%f py=%f pz=%f qy=%f sx=%f fade=%u",
                             &px[poses], &py, &pz, &qy, &sx, &fade[poses]),
                      6);
            poses++;
        }
        (void)fclose(file);
        ASSERT_EQ(poses, 2u);
        ASSERT_FLOAT_EQ(px[0], 1.0f / 30.0f, 2e-5);
        ASSERT_FLOAT_EQ(px[1], 2.0f / 30.0f, 2e-5);
        ASSERT_EQ(fade[0], 0u);
        ASSERT_EQ(fade[1], 0u);
    }
    (void)remove(scenario_path);
    (void)remove(trace_path);
    (void)remove(movie_path);
}

TEST(environment_shake_changes_the_real_core_app_view_from_the_first_tick) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n1 key w 1\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    static MovieViewTrace plain;
    static MovieViewTrace shaken;
    static MovieViewTrace without_movie;
    char scenario_path[512], movie_path[512];
    char plain_trace[512], shake_trace[512], no_movie_trace[512];
    FILE *file;
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_environment_shake_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_environment_shake_xml");
    test_tmp(plain_trace, sizeof(plain_trace), "core_app_environment_plain_trace");
    test_tmp(shake_trace, sizeof(shake_trace), "core_app_environment_shake_trace");
    test_tmp(no_movie_trace, sizeof(no_movie_trace), "core_app_environment_no_movie_trace");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run(CORE_APP_SOURCE_ASSET_DIR, scenario_path, plain_trace,
                                     movie_path, NULL, &plain, false));
    ASSERT_TRUE(movie_view_trace_run(CORE_APP_SOURCE_ASSET_DIR, scenario_path, shake_trace,
                                     movie_path, NULL, &shaken, true));
    ASSERT_TRUE(movie_view_trace_run(CORE_APP_SOURCE_ASSET_DIR, scenario_path, no_movie_trace,
                                     NULL, NULL, &without_movie, true));
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(plain_trace);
    (void)remove(shake_trace);
    (void)remove(no_movie_trace);
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        ASSERT_FLOAT_EQ(without_movie.eye[tick][0], shaken.eye[tick][0], 1e-9);
        ASSERT_FLOAT_EQ(without_movie.eye[tick][1], shaken.eye[tick][1], 1e-9);
        ASSERT_FLOAT_EQ(without_movie.eye[tick][2], shaken.eye[tick][2], 1e-9);
        ASSERT_EQ(without_movie.view_id[tick], shaken.view_id[tick]);
        ASSERT_EQ(without_movie.just_activated[tick], shaken.just_activated[tick]);
    }
    u32 changed = 0u;
    f64 peak = 0.0;
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        const f64 dx = shaken.eye[tick][0] - plain.eye[tick][0];
        const f64 dz = shaken.eye[tick][2] - plain.eye[tick][2];
        const f64 delta = sqrt(dx * dx + dz * dz);
        if (delta > 1e-9) changed++;
        if (delta > peak) peak = delta;
    }
    ASSERT_EQ(changed, 89u);
    ASSERT_TRUE(shaken.eye[1][0] != plain.eye[1][0] ||
                shaken.eye[1][2] != plain.eye[1][2]);
    ASSERT_TRUE(peak > 0.001);
}

TEST(environment_shake_placeholder_keeps_no_movie_scenario_rejections) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n1 movie-play\n2 movie-stop\n10 quit\n";
    char scenario_path[512], trace_path[512], line[1024];
    CoreAppConfig config;
    FILE *file;
    int exit_code = -1;
    u32 rejected = 0u;
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_environment_no_movie_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_environment_no_movie_reject_trace");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    memset(&config, 0, sizeof(config));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.environment_shake = true;
    config.environment_shake_position = vec3(0.0f, 1.0f, 0.0f);
    config.environment_shake_radius = 30.0f;
    config.environment_shake_amount = 0.05f;
    ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    file = fopen(trace_path, "rb");
    ASSERT_NOT_NULL(file);
    while (fgets(line, (int)sizeof(line), file)) {
        if (strstr(line, "event=movie_rejected ") &&
            strstr(line, "reason=no_movie")) {
            rejected++;
        }
    }
    (void)fclose(file);
    (void)remove(scenario_path);
    (void)remove(trace_path);
    ASSERT_EQ(rejected, 2u);
}

TEST(camera_flow_nodes_drive_the_core_app_system_camera_with_or_without_a_sequence) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n1 key w 1\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    char assets[512], scenario_path[512], movie_path[512], trace_with[512], trace_without[512];
    FILE *file;
    test_tmp(assets, sizeof(assets), "core_app_camera_flow_assets");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 3u));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_camera_flow_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_camera_flow_xml");
    test_tmp(trace_with, sizeof(trace_with), "core_app_camera_flow_with_trace");
    test_tmp(trace_without, sizeof(trace_without), "core_app_camera_flow_without_trace");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    for (u32 run = 0u; run < 2u; ++run) {
        CoreAppConfig config;
        memset(&config, 0, sizeof(config));
        config.render_mode = CORE_APP_RENDER_RECORD;
        config.audio_mode = CORE_APP_AUDIO_RECORD;
        config.fixed_step = true;
        config.asset_root = assets;
        config.scenario_path = scenario_path;
        config.trace_path = run == 0u ? trace_with : trace_without;
        config.movie_path = run == 0u ? movie_path : NULL;
        int exit_code = -1;
        ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
        ASSERT_EQ(exit_code, 0);
    }
    double after[2][3] = {{0.0}};
    u32 after_ticks[2] = {0u, 0u};
    for (u32 run = 0u; run < 2u; ++run) {
        const char *path = run == 0u ? trace_with : trace_without;
        file = fopen(path, "rb");
        ASSERT_NOT_NULL(file);
        char line[1024];
        while (fgets(line, (int)sizeof(line), file)) {
            unsigned tick = 0u;
            double x = 0.0, y = 0.0, z = 0.0, dx = 0.0, dy = 0.0, dz = 0.0;
            const char *m = strstr(line, "event=camera_flow ");
            if (!m || sscanf(m, "event=camera_flow tick=%u pos=%lf,%lf,%lf dir=%lf,%lf,%lf",
                             &tick, &x, &y, &z, &dx, &dy, &dz) != 7) {
                continue;
            }
            if (tick > 35u) {
                after[run][0] = dx;
                after[run][1] = dy;
                after[run][2] = dz;
                after_ticks[run]++;
            }
        }
        (void)fclose(file);
        (void)remove(path);
    }
    ASSERT_TRUE(after_ticks[0] > 40u && after_ticks[1] > 40u);
    for (u32 run = 0u; run < 2u; ++run) {
        MovieVec3 expected = movie_camera_viewdir((MovieVec3){1.0f, 1.0f, 1.0f});
        ASSERT_FLOAT_EQ(after[run][0], expected.x, 2e-4);
        ASSERT_FLOAT_EQ(after[run][1], expected.y, 2e-4);
        ASSERT_FLOAT_EQ(after[run][2], expected.z, 2e-4);
    }
    ASSERT_FLOAT_EQ(after[0][0], after[1][0], 1e-9);
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)TEST_RMDIR(assets);
}

TEST(camera_flow_position_and_roll_activate_and_non_local_nodes_do_nothing) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n1 key w 1\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    char scenario_path[512], movie_path[512];
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_camera_position_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_camera_position_xml");
    FILE *file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    for (u32 mode = 4u; mode <= 5u; ++mode) {
        char assets[512], trace_path[512];
        test_tmp(assets, sizeof(assets), "core_app_camera_position_assets");
        ASSERT_TRUE(prepare_view_shake_assets(assets, mode));
        test_tmp(trace_path, sizeof(trace_path), "core_app_camera_position_trace");
        CoreAppConfig config;
        memset(&config, 0, sizeof(config));
        config.render_mode = CORE_APP_RENDER_RECORD;
        config.audio_mode = CORE_APP_AUDIO_RECORD;
        config.fixed_step = true;
        config.asset_root = assets;
        config.scenario_path = scenario_path;
        config.trace_path = trace_path;
        config.movie_path = movie_path;
        int exit_code = -1;
        ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
        ASSERT_EQ(exit_code, 0);
        file = fopen(trace_path, "rb");
        ASSERT_NOT_NULL(file);
        char line[1024];
        double last_pos[3] = {0.0}, last_ypr[3] = {0.0}, before_pos[3] = {0.0};
        u32 after = 0u, applied = 0u;
        while (fgets(line, (int)sizeof(line), file)) {
            unsigned tick = 0u;
            double x = 0.0, y = 0.0, z = 0.0, dx = 0.0, dy = 0.0, dz = 0.0;
            const char *m = strstr(line, "event=camera_flow ");
            double yaw = 0.0, pitch = 0.0, roll = 0.0;
            unsigned count = 0u;
            if (!m || sscanf(m, "event=camera_flow tick=%u pos=%lf,%lf,%lf dir=%lf,%lf,%lf ypr=%lf,%lf,%lf applied=%u",
                             &tick, &x, &y, &z, &dx, &dy, &dz, &yaw, &pitch, &roll,
                             &count) != 11) continue;
            if (tick < 30u) {
                before_pos[0] = x;
                before_pos[1] = y;
                before_pos[2] = z;
            }
            if (tick > 35u) {
                last_pos[0] = x;
                last_pos[1] = y;
                last_pos[2] = z;
                last_ypr[0] = yaw;
                last_ypr[1] = pitch;
                last_ypr[2] = roll;
                applied = count;
                after++;
            }
        }
        (void)fclose(file);
        (void)remove(trace_path);
        (void)TEST_RMDIR(assets);
        ASSERT_TRUE(after > 40u);
        if (mode == 4u) {
            ASSERT_TRUE(last_pos[0] < 4.0f);
            ASSERT_FLOAT_EQ(last_ypr[2], 1.0f, 1e-5);
            ASSERT_TRUE(applied > 0u);
        } else {
            ASSERT_TRUE(last_pos[0] < 4.0f);
            ASSERT_EQ(applied, 0u);
            ASSERT_TRUE(last_pos[2] > before_pos[2] + 1.0);
        }
    }
    (void)remove(scenario_path);
    (void)remove(movie_path);
}

TEST(movie_material_node_reaches_named_core_app_material_state) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n8 quit\n";
    static const char movie_text[] =
        "<Sequence EndTime=\"1\"><Nodes><Node Type=\"6\" Name=\"VisibleColor\">"
        "<Track ParamId=\"101\" Type=\"4\" defaultValue=\"0,0.25\"/>"
        "<Track ParamId=\"103\" Type=\"5\"><NewSubTrack defaultValue=\"0,0.25\"/>"
        "<NewSubTrack defaultValue=\"0,0.5\"/><NewSubTrack defaultValue=\"0,1\"/></Track>"
        "<Track ParamId=\"104\" Type=\"5\"><NewSubTrack defaultValue=\"0,0.1\"/>"
        "<NewSubTrack defaultValue=\"0,0.2\"/><NewSubTrack defaultValue=\"0,0.3\"/></Track>"
        "<Track ParamId=\"105\" Type=\"5\"><NewSubTrack defaultValue=\"0,0.4\"/>"
        "<NewSubTrack defaultValue=\"0,0.5\"/><NewSubTrack defaultValue=\"0,0.6\"/></Track>"
        "<Track ParamId=\"106\" Type=\"4\" defaultValue=\"0,32\"/>"
        "<Track ParamId=\"200\" Type=\"4\" defaultValue=\"0,3\"/>"
        "<Track ParamId=\"201\" Type=\"4\" defaultValue=\"0,4\"/>"
        "<Track ParamId=\"202\" Type=\"4\" defaultValue=\"0,5\"/>"
        "<Track ParamId=\"203\" Type=\"4\" defaultValue=\"0,6\"/>"
        "<Track ParamId=\"204\" Type=\"4\" defaultValue=\"0,7\"/>"
        "<Track ParamId=\"205\" Type=\"4\" defaultValue=\"0,8\"/>"
        "<Track ParamId=\"206\" Type=\"4\" defaultValue=\"0,9\"/>"
        "<Track ParamId=\"207\" Type=\"4\" defaultValue=\"0,10\"/>"
        "<Track ParamId=\"208\" Type=\"4\" defaultValue=\"0,11\"/>"
        "</Node></Nodes></Sequence>";
    char scenario_path[512], movie_path[512], trace_path[512], line[1024];
    FILE *file;
    CoreAppConfig config;
    int exit_code = -1;
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_material_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_material_xml");
    test_tmp(trace_path, sizeof(trace_path), "core_app_material_trace");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    memset(&config, 0, sizeof(config));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    file = fopen(trace_path, "rb");
    ASSERT_NOT_NULL(file);
    u32 seen[15] = {0u};
    while (fgets(line, (int)sizeof(line), file)) {
        if (!strstr(line, "event=movie_material ")) continue;
        if (strstr(line, "param=101 ") && strstr(line, "value=0.25")) seen[0]++;
        if (strstr(line, "param=103 ") && strstr(line, "value=0.25,0.5,1")) seen[1]++;
        if (strstr(line, "param=104 ") && strstr(line, "value=0.100000") && strstr(line, "0.200000") && strstr(line, "0.300000")) seen[2]++;
        if (strstr(line, "param=105 ") && strstr(line, "value=0.400000") && strstr(line, "0.5") && strstr(line, "0.600000")) seen[3]++;
        if (strstr(line, "param=106 ") && strstr(line, "value=32")) seen[4]++;
        if (strstr(line, "param=200 ") && strstr(line, "index=0 ") &&
            strstr(line, "value=3")) seen[5]++;
        if (strstr(line, "name=VisibleColor ")) seen[6]++;
        for (u32 param = 201u; param <= 208u; ++param) {
            char needle[32], expected[32];
            (void)snprintf(needle, sizeof(needle), "param=200 index=%u ", param - 200u);
            (void)snprintf(expected, sizeof(expected), "value=%u", param - 197u);
            if (strstr(line, needle) && strstr(line, expected)) seen[param - 194u]++;
        }
    }
    (void)fclose(file);
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(trace_path);
    for (u32 i = 0u; i < 15u; ++i) ASSERT_TRUE(seen[i] > 0u);
}

TEST(movie_run_track_uses_the_run_clip_not_a_shared_walk_clip) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n2 movie-play\n10 quit\n";
    static const char movie_text[] =
        "<Sequence Name=\"anim\" StartTime=\"0\" EndTime=\"0.12\"><Nodes>"
        "<Node Id=\"1\" Type=\"1\" Name=\"User\"><Track ParamId=\"10\" Type=\"10\">"
        "<Key time=\"0\" anim=\"run\" blend=\"0.025\"/></Track></Node></Nodes></Sequence>";
    char assets[512], scenario_path[512], movie_path[512], trace_path[512];
    FILE *file;
    test_tmp(assets, sizeof(assets), "core_app_movie_run_assets");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 0u));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_movie_run_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_movie_run_xml");
    test_tmp(trace_path, sizeof(trace_path), "core_app_movie_run_trace");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    char run_path[PLATFORM_FS_PATH_CAPACITY];
    (void)snprintf(run_path, sizeof(run_path), "%s/run.banm", assets);
    file = fopen(run_path, "rb");
    ASSERT_NOT_NULL(file);
    ASSERT_TRUE(fseek(file, 0, SEEK_END) == 0);
    long size = ftell(file);
    ASSERT_TRUE(size > 0 && (usize)size <= ANIM_CODEC_MAX_BYTES);
    ASSERT_TRUE(fseek(file, 0, SEEK_SET) == 0);
    u8 *bytes = (u8 *)malloc((usize)size);
    ASSERT_NOT_NULL(bytes);
    ASSERT_EQ(fread(bytes, 1u, (usize)size, file), (usize)size);
    (void)fclose(file);
    AnimClip run;
    ASSERT_EQ(anim_codec_decode(bytes, (usize)size, &run), ANIM_CODEC_OK);
    free(bytes);
    for (u32 i = 0u; i < run.channels[0].keyframe_count; ++i) {
        run.channels[0].values[i][0] += 10.0f;
    }
    u8 encoded[ANIM_CODEC_MAX_BYTES];
    usize written = 0u;
    ASSERT_EQ(anim_codec_encode(&run, 3u, encoded, sizeof(encoded), &written), ANIM_CODEC_OK);
    file = fopen(run_path, "wb");
    ASSERT_NOT_NULL(file);
    ASSERT_EQ(fwrite(encoded, 1u, written, file), written);
    (void)fclose(file);
    CoreAppConfig config;
    memset(&config, 0, sizeof(config));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = assets;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.movie_path = movie_path;
    int exit_code = -1;
    ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    file = fopen(trace_path, "rb");
    ASSERT_NOT_NULL(file);
    char line[1024];
    f32 peak = 0.0f, after_fade = 0.0f;
    while (fgets(line, (int)sizeof(line), file)) {
        char *event = strstr(line, "event=loco ");
        char *pose = event ? strstr(event, "px=") : NULL;
        f32 px = 0.0f, py = 0.0f, pz = 0.0f, qy = 0.0f, sx = 0.0f;
        u32 fade = 0u;
        if (pose && sscanf(pose, "px=%f py=%f pz=%f qy=%f sx=%f fade=%u",
                           &px, &py, &pz, &qy, &sx, &fade) == 6) {
            unsigned tick = 0u;
            if (sscanf(event, "event=loco tick=%u", &tick) == 1 && tick >= 4u && after_fade == 0.0f) {
                after_fade = px;
            }
            if (px > peak) peak = px;
        }
    }
    (void)fclose(file);
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(trace_path);
    (void)TEST_RMDIR(assets);
    ASSERT_TRUE(peak > 5.0f);
    ASSERT_TRUE(after_fade > 5.0f);
}

TEST(environment_shake_properties_come_from_the_lua_script) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n1 key w 1\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    static MovieViewTrace plain, normal, custom;
    char scenario_path[512], movie_path[512], plain_trace[512], normal_trace[512], custom_trace[512];
    FILE *file;
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_shake_lua_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_shake_lua_xml");
    test_tmp(plain_trace, sizeof(plain_trace), "core_app_shake_lua_plain_trace");
    test_tmp(normal_trace, sizeof(normal_trace), "core_app_shake_lua_normal_trace");
    test_tmp(custom_trace, sizeof(custom_trace), "core_app_shake_lua_custom_trace");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    char normal_assets[512], custom_assets[512];
    test_tmp(normal_assets, sizeof(normal_assets), "core_app_shake_lua_normal_assets");
    test_tmp(custom_assets, sizeof(custom_assets), "core_app_shake_lua_custom_assets");
    ASSERT_TRUE(prepare_view_shake_assets(normal_assets, 0u));
    ASSERT_TRUE(prepare_view_shake_assets(custom_assets, 0u));
    char script_path[PLATFORM_FS_PATH_CAPACITY];
    (void)snprintf(script_path, sizeof(script_path), "%s/shake.lua", custom_assets);
    file = fopen(script_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs("Properties = {Radius = 30.0, Shake = 0.2}\n"
                "function get_radius() return Properties.Radius end\n"
                "function get_shake() return Properties.Shake end\n", file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run(normal_assets, scenario_path, plain_trace,
                                     movie_path, NULL, &plain, false));
    ASSERT_TRUE(movie_view_trace_run(normal_assets, scenario_path, normal_trace,
                                     movie_path, NULL, &normal, true));
    ASSERT_TRUE(movie_view_trace_run(custom_assets, scenario_path, custom_trace,
                                     movie_path, NULL, &custom, true));
    f64 normal_peak = 0.0, custom_peak = 0.0;
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        const f64 nx = normal.eye[tick][0] - plain.eye[tick][0];
        const f64 nz = normal.eye[tick][2] - plain.eye[tick][2];
        const f64 cx = custom.eye[tick][0] - plain.eye[tick][0];
        const f64 cz = custom.eye[tick][2] - plain.eye[tick][2];
        const f64 normal_delta = sqrt(nx * nx + nz * nz);
        const f64 custom_delta = sqrt(cx * cx + cz * cz);
        if (normal_delta > normal_peak) normal_peak = normal_delta;
        if (custom_delta > custom_peak) custom_peak = custom_delta;
    }
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(plain_trace);
    (void)remove(normal_trace);
    (void)remove(custom_trace);
    (void)TEST_RMDIR(normal_assets);
    (void)TEST_RMDIR(custom_assets);
    ASSERT_TRUE(custom_peak > normal_peak * 1.5);
}

TEST(environment_shake_rejects_out_of_range_lua_values) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n10 quit\n";
    char assets[512], scenario_path[512], trace_path[512], script_path[PLATFORM_FS_PATH_CAPACITY];
    FILE *file;
    test_tmp(assets, sizeof(assets), "core_app_shake_overflow_assets");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 0u));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_shake_overflow_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_shake_overflow_trace");
    (void)snprintf(script_path, sizeof(script_path), "%s/shake.lua", assets);
    file = fopen(script_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs("Properties = {Radius = 1e39, Shake = 0.05}\n"
                "function get_radius() return Properties.Radius end\n"
                "function get_shake() return Properties.Shake end\n", file);
    (void)fclose(file);
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);
    CoreAppConfig config;
    memset(&config, 0, sizeof(config));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = assets;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.environment_shake = true;
    config.environment_shake_radius = 30.0f;
    config.environment_shake_amount = 0.05f;
    int exit_code = -1;
    ASSERT_NEQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
    ASSERT_NEQ(exit_code, 0);
    file = fopen(trace_path, "rb");
    ASSERT_NOT_NULL(file);
    char contents[4096] = {0};
    const usize got = fread(contents, 1u, sizeof(contents) - 1u, file);
    (void)got;
    (void)fclose(file);
    (void)remove(trace_path);
    ASSERT_NOT_NULL(strstr(contents, "stage=simulation"));
    (void)remove(scenario_path);
    (void)TEST_RMDIR(assets);
}

typedef struct CoreAppShakeUserdataProbe {
    u32 modules_loaded_count;
    u32 rejection_count;
    bool fixture_installed;
    u32 used_refs;
    int stack_top;
} CoreAppShakeUserdataProbe;

static void shake_userdata_modules_loaded(void *user, BreakLuaRuntime *runtime) {
    CoreAppShakeUserdataProbe *probe = (CoreAppShakeUserdataProbe *)user;
    lua_State *L = (lua_State *)break_lua_test_lua_state(runtime);
    probe->modules_loaded_count++;
    for (u32 i = 0u; i < runtime->max_modules; ++i) {
        BreakLuaModule *module = &runtime->modules[i];
        if (module->occupied && strcmp(module->name, "shake") == 0) {
            lua_rawgeti(L, LUA_REGISTRYINDEX, module->env_ref);
            lua_newuserdatauv(L, 0u, 0u);
            lua_setfield(L, -2, "_test_full_userdata");
            lua_pop(L, 1);
            probe->fixture_installed = lua_gettop(L) == 0;
            return;
        }
    }
}

static void shake_userdata_rejected(void *user, BreakLuaRuntime *runtime) {
    CoreAppShakeUserdataProbe *probe = (CoreAppShakeUserdataProbe *)user;
    lua_State *L = (lua_State *)break_lua_test_lua_state(runtime);
    probe->rejection_count++;
    probe->used_refs = break_lua_test_userdata_ref_count(runtime);
    probe->stack_top = lua_gettop(L);
}

TEST(environment_shake_releases_userdata_on_non_number_result) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n10 quit\n";
    char assets[512], scenario_path[512], trace_path[512];
    char script_path[PLATFORM_FS_PATH_CAPACITY];
    CoreAppShakeUserdataProbe probe;
    CoreAppTestLuaHooks hooks;
    CoreAppConfig config;
    BreakRuntimeError run_result;
    FILE *file;
    bool trace_rejected;
    int exit_code = -1;
    memset(&probe, 0, sizeof(probe));
    probe.used_refs = UINT32_MAX;
    probe.stack_top = -1;
    test_tmp(assets, sizeof(assets), "core_app_shake_userdata_assets");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 0u));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_shake_userdata_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_shake_userdata_trace");
    (void)snprintf(script_path, sizeof(script_path), "%s/shake.lua", assets);
    file = fopen(script_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs("function get_radius() return _test_full_userdata end\n"
                "function get_shake() return 0.05 end\n", file);
    (void)fclose(file);
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(scenario_text, file);
    (void)fclose(file);

    memset(&hooks, 0, sizeof(hooks));
    hooks.user = &probe;
    hooks.modules_loaded = shake_userdata_modules_loaded;
    hooks.shake_rejected = shake_userdata_rejected;
    memset(&config, 0, sizeof(config));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = assets;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    config.environment_shake = true;
    config.environment_shake_radius = 30.0f;
    config.environment_shake_amount = 0.05f;
    core_app_test_lua_hooks_set(&hooks);
    run_result = core_app_run(&config, &exit_code);
    core_app_test_lua_hooks_set(NULL);
    trace_rejected = trace_contains(trace_path, "stage=simulation");
    (void)remove(trace_path);
    (void)remove(scenario_path);
    (void)TEST_RMDIR(assets);

    ASSERT_EQ(probe.modules_loaded_count, 1u);
    ASSERT_TRUE(probe.fixture_installed);
    ASSERT_EQ(probe.rejection_count, 1u);
    ASSERT_EQ(run_result, BREAK_RUNTIME_FAILED);
    ASSERT_NEQ(exit_code, 0);
    ASSERT_TRUE(trace_rejected);
    ASSERT_EQ(probe.stack_top, 0);
    ASSERT_EQ(probe.used_refs, 0u);
}

static void write_formal_text(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    ASSERT_NOT_NULL(file);
    ASSERT_TRUE(fputs(text, file) >= 0);
    ASSERT_EQ(fclose(file), 0);
}

static void write_formal_shake_script(const char *root, const char *properties) {
    char path[PLATFORM_FS_PATH_CAPACITY];
    char script[512];
    const int path_length = snprintf(path, sizeof(path), "%s/shake.lua", root);
    ASSERT_TRUE(path_length > 0 && (usize)path_length < sizeof(path));
    const int script_length = snprintf(script, sizeof(script),
        "Shake = {type = \"Shake\", Properties = {%s}}\n", properties);
    ASSERT_TRUE(script_length > 0 && (usize)script_length < sizeof(script));
    write_formal_text(path, script);
}

TEST(environment_shake_checkpoint_restores_script_properties) {
    static const char save_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n45 save\n90 quit\n";
    static const char load_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n1 load\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    static MovieViewTrace saved, restored;
    char save_assets[512], load_assets[512], checkpoint[512];
    char scenario_path[512], movie_path[512];
    char save_trace[512], load_trace[512];
    char script_path[PLATFORM_FS_PATH_CAPACITY], runtime_path[PLATFORM_FS_PATH_CAPACITY];
    FILE *file;
    test_tmp(save_assets, sizeof(save_assets), "core_app_shake_save_assets");
    test_tmp(load_assets, sizeof(load_assets), "core_app_shake_load_assets");
    test_tmp(checkpoint, sizeof(checkpoint), "core_app_shake_checkpoint");
    ASSERT_TRUE(prepare_view_shake_assets(save_assets, 0u));
    ASSERT_TRUE(prepare_view_shake_assets(load_assets, 0u));
    ASSERT_TRUE(platform_mkdir(checkpoint));
    (void)snprintf(script_path, sizeof(script_path), "%s/shake.lua", save_assets);
    file = fopen(script_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs("Properties = {Radius = 30.0, Shake = 0.2}\n"
                "function get_radius() return Properties.Radius end\n"
                "function get_shake() return Properties.Shake end\n", file);
    (void)fclose(file);
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_shake_save_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_shake_save_xml");
    test_tmp(save_trace, sizeof(save_trace), "core_app_shake_save_trace");
    test_tmp(load_trace, sizeof(load_trace), "core_app_shake_load_trace");
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(save_scenario, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run_source(save_assets, scenario_path, save_trace,
                                            movie_path, checkpoint, &saved, true,
                                            vec3(4.0f, 1.0f, 0.0f), 30.0f));
    CoreAppCheckpointFile runtime_file;
    u64 generation = 0u;
    ASSERT_EQ(core_app_checkpoint_find(checkpoint, CORE_APP_CHECKPOINT_RUNTIME,
                                       &runtime_file, &generation), BREAK_RUNTIME_OK);
    ASSERT_EQ(runtime_file.size, 544u);
    ASSERT_EQ(generation, 1u);
    (void)snprintf(runtime_path, sizeof(runtime_path), "%s/%s", checkpoint, runtime_file.name);
    file = fopen(runtime_path, "rb");
    ASSERT_NOT_NULL(file);
    u8 runtime[544];
    ASSERT_EQ(fread(runtime, 1u, sizeof(runtime), file), sizeof(runtime));
    ASSERT_EQ(fclose(file), 0);
    ASSERT_EQ(memcmp(runtime, "CORERUN1", 8u), 0);
    ASSERT_EQ(checkpoint_le32(runtime + 8u), 6u);
    ASSERT_EQ(checkpoint_le32(runtime + 12u), 528u);
    ASSERT_EQ(checkpoint_f32(runtime + 520u), 4.0f);
    ASSERT_EQ(checkpoint_f32(runtime + 524u), 1.0f);
    ASSERT_EQ(checkpoint_f32(runtime + 528u), 0.0f);
    ASSERT_EQ(checkpoint_f32(runtime + 532u), 30.0f);
    ASSERT_EQ(checkpoint_f32(runtime + 536u), 0.2f);
    ASSERT_EQ(checkpoint_le32(runtime + 540u), 1u);
    (void)snprintf(script_path, sizeof(script_path), "%s/shake.lua", load_assets);
    file = fopen(script_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs("Properties = {Radius = 4.0, Shake = 0.05}\n"
                "function get_radius() return Properties.Radius end\n"
                "function get_shake() return Properties.Shake end\n", file);
    (void)fclose(file);
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(load_scenario, file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run_source(load_assets, scenario_path, load_trace,
                                            movie_path, checkpoint, &restored, true,
                                            vec3(0.0f, 1.0f, 0.0f), 4.0f));
    u32 different = 0u;
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        for (u32 axis = 0u; axis < 3u; ++axis) {
            if (fabs(saved.eye[tick][axis] - restored.eye[tick][axis]) > 1e-4) different++;
        }
    }
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(save_trace);
    (void)remove(load_trace);
    ASSERT_TRUE(remove_core_app_test_dir(save_assets));
    ASSERT_TRUE(remove_core_app_test_dir(load_assets));
    ASSERT_TRUE(remove_core_app_test_dir(checkpoint));
    ASSERT_EQ(different, 0u);
}

TEST(environment_shake_v5_checkpoint_loads_without_a_saved_source) {
    static const char save_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n45 save\n90 quit\n";
    static const char load_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n1 load\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    static MovieViewTrace saved, expected, restored;
    char assets[512], checkpoint[512], scenario_path[512], movie_path[512];
    char save_trace[512], expected_trace[512], load_trace[512];
    char script_path[PLATFORM_FS_PATH_CAPACITY];
    FILE *file;
    test_tmp(assets, sizeof(assets), "core_app_shake_v5_assets");
    test_tmp(checkpoint, sizeof(checkpoint), "core_app_shake_v5_checkpoint");
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_shake_v5_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_shake_v5_xml");
    test_tmp(save_trace, sizeof(save_trace), "core_app_shake_v5_save_trace");
    test_tmp(expected_trace, sizeof(expected_trace), "core_app_shake_v5_expected_trace");
    test_tmp(load_trace, sizeof(load_trace), "core_app_shake_v5_load_trace");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 0u));
    ASSERT_TRUE(platform_mkdir(checkpoint));
    (void)snprintf(script_path, sizeof(script_path), "%s/shake.lua", assets);
    file = fopen(script_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs("Shake = {type = \"Shake\", Properties = {Radius = 30.0, Shake = 0.2}}\n"
                "function get_radius() return Shake.Properties.Radius end\n"
                "function get_shake() return Shake.Properties.Shake end\n", file);
    (void)fclose(file);
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(save_scenario, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, save_trace,
                                     movie_path, checkpoint, &saved, true));
    ASSERT_TRUE(checkpoint_rewrite_runtime(checkpoint, 5u, 504u, 520u, UINT32_MAX));
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(load_scenario, file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, expected_trace,
                                     movie_path, checkpoint, &expected, false));
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, load_trace,
                                     movie_path, checkpoint, &restored, true));
    u32 different = 0u;
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        for (u32 axis = 0u; axis < 3u; ++axis) {
            if (fabs(expected.eye[tick][axis] - restored.eye[tick][axis]) > 1e-4) different++;
        }
    }
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(save_trace);
    (void)remove(expected_trace);
    (void)remove(load_trace);
    ASSERT_TRUE(remove_core_app_test_dir(assets));
    ASSERT_TRUE(remove_core_app_test_dir(checkpoint));
    ASSERT_EQ(different, 0u);
}

TEST(environment_shake_checkpoint_preserves_disabled_source) {
    static const char save_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n45 save\n90 quit\n";
    static const char load_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n1 load\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    static MovieViewTrace saved, expected, restored;
    char assets[512], checkpoint[512], scenario_path[512], movie_path[512];
    char save_trace[512], expected_trace[512], load_trace[512];
    char runtime_path[PLATFORM_FS_PATH_CAPACITY];
    FILE *file;
    test_tmp(assets, sizeof(assets), "core_app_shake_disabled_assets");
    test_tmp(checkpoint, sizeof(checkpoint), "core_app_shake_disabled_checkpoint");
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_shake_disabled_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_shake_disabled_xml");
    test_tmp(save_trace, sizeof(save_trace), "core_app_shake_disabled_save_trace");
    test_tmp(expected_trace, sizeof(expected_trace), "core_app_shake_disabled_expected_trace");
    test_tmp(load_trace, sizeof(load_trace), "core_app_shake_disabled_load_trace");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 0u));
    ASSERT_TRUE(platform_mkdir(checkpoint));
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(save_scenario, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, save_trace,
                                     movie_path, checkpoint, &saved, false));
    ASSERT_TRUE(checkpoint_rewrite_runtime(checkpoint, 6u, 528u, 544u, 0u));
    (void)snprintf(runtime_path, sizeof(runtime_path), "%s/runtime_2.bin", checkpoint);
    file = fopen(runtime_path, "rb");
    ASSERT_NOT_NULL(file);
    u8 runtime[544];
    ASSERT_EQ(fread(runtime, 1u, sizeof(runtime), file), sizeof(runtime));
    ASSERT_EQ(fclose(file), 0);
    ASSERT_EQ(checkpoint_le32(runtime + 540u), 0u);
    ASSERT_EQ(checkpoint_f32(runtime + 532u), 30.0f);
    ASSERT_EQ(checkpoint_f32(runtime + 536u), 0.05f);
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(load_scenario, file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, expected_trace,
                                     movie_path, checkpoint, &expected, false));
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, load_trace,
                                     movie_path, checkpoint, &restored, true));
    u32 different = 0u;
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        for (u32 axis = 0u; axis < 3u; ++axis) {
            if (fabs(expected.eye[tick][axis] - restored.eye[tick][axis]) > 1e-4) different++;
        }
    }
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(save_trace);
    (void)remove(expected_trace);
    (void)remove(load_trace);
    ASSERT_TRUE(remove_core_app_test_dir(assets));
    ASSERT_TRUE(remove_core_app_test_dir(checkpoint));
    ASSERT_EQ(different, 0u);
}

TEST(environment_shake_rejects_a_truncated_runtime_header) {
    static const char save_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n45 save\n90 quit\n";
    static const char load_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n1 load\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    static MovieViewTrace saved, loaded;
    char assets[512], checkpoint[512], scenario_path[512], movie_path[512];
    char save_trace[512], load_trace[512];
    FILE *file;
    test_tmp(assets, sizeof(assets), "core_app_shake_truncated_assets");
    test_tmp(checkpoint, sizeof(checkpoint), "core_app_shake_truncated_checkpoint");
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_shake_truncated_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_shake_truncated_xml");
    test_tmp(save_trace, sizeof(save_trace), "core_app_shake_truncated_save_trace");
    test_tmp(load_trace, sizeof(load_trace), "core_app_shake_truncated_load_trace");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 0u));
    ASSERT_TRUE(platform_mkdir(checkpoint));
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(save_scenario, file);
    (void)fclose(file);
    file = fopen(movie_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(movie_text, file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, save_trace,
                                     movie_path, checkpoint, &saved, true));
    ASSERT_TRUE(checkpoint_rewrite_runtime(checkpoint, 6u, 528u, 8u, UINT32_MAX));
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(load_scenario, file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, load_trace,
                                     movie_path, checkpoint, &loaded, true));
    const bool rejected = trace_contains(
        load_trace, "event=load_rejected tick=1 generation=1 stage=checkpoint");
    const bool load_committed = trace_contains(load_trace, "event=load tick=");
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(save_trace);
    (void)remove(load_trace);
    ASSERT_TRUE(remove_core_app_test_dir(assets));
    ASSERT_TRUE(remove_core_app_test_dir(checkpoint));
    ASSERT_TRUE(rejected);
    ASSERT_FALSE(load_committed);
}

TEST(environment_shake_checkpoint_recreates_view_without_movie_or_startup_source) {
    static const char save_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n45 save\n90 quit\n";
    static const char load_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n1 load\n90 quit\n";
    static MovieViewTrace saved, expected, restored;
    char assets[512], checkpoint[512], scenario_path[512];
    char save_trace[512], expected_trace[512], load_trace[512];
    FILE *file;
    test_tmp(assets, sizeof(assets), "core_app_shake_no_movie_assets");
    test_tmp(checkpoint, sizeof(checkpoint), "core_app_shake_no_movie_checkpoint");
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_shake_no_movie_scenario");
    test_tmp(save_trace, sizeof(save_trace), "core_app_shake_no_movie_save_trace");
    test_tmp(expected_trace, sizeof(expected_trace), "core_app_shake_no_movie_expected_trace");
    test_tmp(load_trace, sizeof(load_trace), "core_app_shake_no_movie_load_trace");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 0u));
    ASSERT_TRUE(platform_mkdir(checkpoint));
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(save_scenario, file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, save_trace,
                                     NULL, checkpoint, &saved, true));
    file = fopen(scenario_path, "wb");
    ASSERT_NOT_NULL(file);
    (void)fputs(load_scenario, file);
    (void)fclose(file);
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, expected_trace,
                                     NULL, checkpoint, &expected, true));
    ASSERT_TRUE(movie_view_trace_run(assets, scenario_path, load_trace,
                                     NULL, checkpoint, &restored, false));
    u32 different = 0u;
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        for (u32 axis = 0u; axis < 3u; ++axis) {
            if (fabs(expected.eye[tick][axis] - restored.eye[tick][axis]) > 1e-4) different++;
        }
    }
    (void)remove(scenario_path);
    (void)remove(save_trace);
    (void)remove(expected_trace);
    (void)remove(load_trace);
    ASSERT_TRUE(remove_core_app_test_dir(assets));
    ASSERT_TRUE(remove_core_app_test_dir(checkpoint));
    ASSERT_EQ(different, 0u);
}

TEST(formal_shake_out_of_range_preserves_no_movie_baseline) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n12 quit\n";
    char scenario_path[512], trace_path[512];
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_formal_shake_baseline_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_formal_shake_baseline_trace");
    write_formal_text(scenario_path, scenario_text);
    CoreAppConfig config;
    memset(&config, 0, sizeof(config));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    int exit_code = -1;
    ASSERT_EQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
    ASSERT_EQ(exit_code, 0);
    const bool has_view = trace_contains(trace_path, "event=view ");
    const bool has_movie = trace_contains(trace_path, "event=movie ");
    const bool stopped = trace_contains(trace_path, "event=runtime_stopped");
    (void)remove(scenario_path);
    (void)remove(trace_path);
    ASSERT_FALSE(has_view);
    ASSERT_FALSE(has_movie);
    ASSERT_TRUE(stopped);
}

TEST(formal_shake_entity_properties_create_view_on_demand) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    static MovieViewTrace control, restored;
    char assets[2][512], scenario_path[512], movie_path[512];
    char control_trace[512], restored_trace[512];
    for (u32 i = 0u; i < 2u; ++i) {
        test_tmp(assets[i], sizeof(assets[i]), i == 0u ? "core_app_formal_shake_control_assets"
                                                      : "core_app_formal_shake_near_assets");
        ASSERT_TRUE(prepare_view_shake_assets(assets[i], 0u));
    }
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_formal_shake_near_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_formal_shake_near_xml");
    test_tmp(control_trace, sizeof(control_trace), "core_app_formal_shake_control_trace");
    test_tmp(restored_trace, sizeof(restored_trace), "core_app_formal_shake_near_trace");
    write_formal_text(scenario_path, scenario_text);
    write_formal_text(movie_path, movie_text);
    write_formal_shake_script(assets[0], "Radius = 30.0, Shake = 0.05");
    write_formal_shake_script(assets[1], "Radius = 35.0, Shake = 0.2");
    ASSERT_TRUE(movie_view_trace_run(assets[0], scenario_path, control_trace,
                                     movie_path, NULL, &control, false));
    ASSERT_TRUE(movie_view_trace_run(assets[1], scenario_path, restored_trace,
                                     NULL, NULL, &restored, false));
    u32 different = 0u, first_tick_differences = 0u;
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        for (u32 axis = 0u; axis < 3u; ++axis) {
            if (fabs(control.eye[tick][axis] - restored.eye[tick][axis]) <= 1e-4) continue;
            different++;
            if (tick == 1u) first_tick_differences++;
        }
    }
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(control_trace);
    (void)remove(restored_trace);
    ASSERT_TRUE(remove_core_app_test_dir(assets[0]));
    ASSERT_TRUE(remove_core_app_test_dir(assets[1]));
    ASSERT_TRUE(different > 0u);
    ASSERT_TRUE(first_tick_differences > 0u);
}

TEST(formal_shake_missing_property_fields_keep_reference_defaults) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n"
        "1 level\n1 key s 1\n30 key s 0\n90 quit\n";
    static const char movie_text[] = "<Sequence EndTime=\"5\"><Nodes/></Sequence>";
    static MovieViewTrace control, restored;
    char assets[2][512], scenario_path[512], movie_path[512];
    char control_trace[512], restored_trace[512];
    for (u32 i = 0u; i < 2u; ++i) {
        test_tmp(assets[i], sizeof(assets[i]), i == 0u ? "core_app_formal_default_control_assets"
                                                      : "core_app_formal_default_assets");
        ASSERT_TRUE(prepare_view_shake_assets(assets[i], 0u));
    }
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_formal_default_scenario");
    test_tmp(movie_path, sizeof(movie_path), "core_app_formal_default_xml");
    test_tmp(control_trace, sizeof(control_trace), "core_app_formal_default_control_trace");
    test_tmp(restored_trace, sizeof(restored_trace), "core_app_formal_default_trace");
    write_formal_text(scenario_path, scenario_text);
    write_formal_text(movie_path, movie_text);
    write_formal_shake_script(assets[0], "Radius = 0.0");
    write_formal_shake_script(assets[1], "");
    ASSERT_TRUE(movie_view_trace_run(assets[0], scenario_path, control_trace,
                                     movie_path, NULL, &control, false));
    ASSERT_TRUE(movie_view_trace_run(assets[1], scenario_path, restored_trace,
                                     movie_path, NULL, &restored, false));
    u32 early_differences = 0u, late_differences = 0u;
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        for (u32 axis = 0u; axis < 3u; ++axis) {
            if (fabs(control.eye[tick][axis] - restored.eye[tick][axis]) <= 1e-4) continue;
            if (tick <= 15u) early_differences++;
            if (tick >= 30u) late_differences++;
        }
    }
    (void)remove(scenario_path);
    (void)remove(movie_path);
    (void)remove(control_trace);
    (void)remove(restored_trace);
    ASSERT_TRUE(remove_core_app_test_dir(assets[0]));
    ASSERT_TRUE(remove_core_app_test_dir(assets[1]));
    ASSERT_EQ(early_differences, 0u);
    ASSERT_TRUE(late_differences > 0u);
}

TEST(formal_shake_missing_properties_table_is_rejected) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n12 quit\n";
    char assets[512], scenario_path[512], trace_path[512], script_path[PLATFORM_FS_PATH_CAPACITY];
    test_tmp(assets, sizeof(assets), "core_app_formal_shake_missing_assets");
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_formal_shake_missing_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_formal_shake_missing_trace");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 0u));
    (void)snprintf(script_path, sizeof(script_path), "%s/shake.lua", assets);
    write_formal_text(script_path, "Shake = {}\n");
    write_formal_text(scenario_path, scenario_text);
    CoreAppConfig config;
    memset(&config, 0, sizeof(config));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = assets;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    int exit_code = -1;
    ASSERT_NEQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
    ASSERT_NEQ(exit_code, 0);
    const bool rejected = trace_contains(trace_path, "stage=simulation");
    (void)remove(scenario_path);
    (void)remove(trace_path);
    ASSERT_TRUE(remove_core_app_test_dir(assets));
    ASSERT_TRUE(rejected);
}

TEST(formal_shake_checkpoint_restores_entity_properties) {
    static const char save_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n45 save\n90 quit\n";
    static const char load_scenario[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n1 load\n90 quit\n";
    static MovieViewTrace saved, restored;
    char save_assets[512], load_assets[512], checkpoint[512];
    char scenario_path[512], save_trace[512], load_trace[512];
    test_tmp(save_assets, sizeof(save_assets), "core_app_formal_checkpoint_save_assets");
    test_tmp(load_assets, sizeof(load_assets), "core_app_formal_checkpoint_load_assets");
    test_tmp(checkpoint, sizeof(checkpoint), "core_app_formal_checkpoint");
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_formal_checkpoint_scenario");
    test_tmp(save_trace, sizeof(save_trace), "core_app_formal_checkpoint_save_trace");
    test_tmp(load_trace, sizeof(load_trace), "core_app_formal_checkpoint_load_trace");
    ASSERT_TRUE(prepare_view_shake_assets(save_assets, 0u));
    ASSERT_TRUE(prepare_view_shake_assets(load_assets, 0u));
    ASSERT_TRUE(platform_mkdir(checkpoint));
    write_formal_shake_script(save_assets, "Radius = 35.0, Shake = 0.2");
    write_formal_shake_script(load_assets, "Radius = 30.0, Shake = 0.05");
    write_formal_text(scenario_path, save_scenario);
    ASSERT_TRUE(movie_view_trace_run(save_assets, scenario_path, save_trace,
                                     NULL, checkpoint, &saved, false));
    write_formal_text(scenario_path, load_scenario);
    ASSERT_TRUE(movie_view_trace_run(load_assets, scenario_path, load_trace,
                                     NULL, checkpoint, &restored, false));
    u32 different = 0u;
    for (u32 tick = 1u; tick <= 89u; ++tick) {
        for (u32 axis = 0u; axis < 3u; ++axis) {
            if (fabs(saved.eye[tick][axis] - restored.eye[tick][axis]) > 1e-4) different++;
        }
    }
    (void)remove(scenario_path);
    (void)remove(save_trace);
    (void)remove(load_trace);
    ASSERT_TRUE(remove_core_app_test_dir(save_assets));
    ASSERT_TRUE(remove_core_app_test_dir(load_assets));
    ASSERT_TRUE(remove_core_app_test_dir(checkpoint));
    ASSERT_EQ(different, 0u);
}

TEST(formal_shake_rejects_a_misclassified_source_entity) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n12 quit\n";
    static const char wrong_sidecar[] =
        "1 Ground\n2 User\n3 Chaser\n4 DynamicWall\n5 Vehicle\n"
        "6 VisibleColor\n7 HiddenColor\n8 Ground\n";
    char assets[512], scenario_path[512], trace_path[512], sidecar_path[PLATFORM_FS_PATH_CAPACITY];
    test_tmp(assets, sizeof(assets), "core_app_formal_shake_wrong_class_assets");
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_formal_shake_wrong_class_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_formal_shake_wrong_class_trace");
    ASSERT_TRUE(prepare_view_shake_assets(assets, 0u));
    (void)snprintf(sidecar_path, sizeof(sidecar_path), "%s/actors.sidecar", assets);
    write_formal_text(sidecar_path, wrong_sidecar);
    write_formal_shake_script(assets, "Radius = 35.0, Shake = 0.2");
    write_formal_text(scenario_path, scenario_text);
    CoreAppConfig config;
    memset(&config, 0, sizeof(config));
    config.render_mode = CORE_APP_RENDER_RECORD;
    config.audio_mode = CORE_APP_AUDIO_RECORD;
    config.fixed_step = true;
    config.asset_root = assets;
    config.scenario_path = scenario_path;
    config.trace_path = trace_path;
    int exit_code = -1;
    ASSERT_NEQ(core_app_run(&config, &exit_code), BREAK_RUNTIME_OK);
    ASSERT_NEQ(exit_code, 0);
    const bool rejected = trace_contains(trace_path, "stage=simulation");
    (void)remove(scenario_path);
    (void)remove(trace_path);
    ASSERT_TRUE(remove_core_app_test_dir(assets));
    ASSERT_TRUE(rejected);
}

typedef struct CoreAppUploadFailureProbe {
    u32 uploads;
    u32 create_count;
    u32 destroy_count;
} CoreAppUploadFailureProbe;

static BreakRuntimeError fail_every_second_upload(void *user, const u8 *vertices,
                                                  u32 vertex_count, const u32 *indices,
                                                  u32 index_count, MeshGpu *out_gpu,
                                                  MeshDrawDesc *out_draw) {
    CoreAppUploadFailureProbe *probe = (CoreAppUploadFailureProbe *)user;
    (void)vertices;
    (void)indices;
    probe->uploads++;
    if ((probe->uploads & 1u) == 0u) return BREAK_RUNTIME_FAILED;
    out_gpu->vertex = (RHIHandle){probe->uploads, 1u};
    out_gpu->index = (RHIHandle){probe->uploads + 1u, 1u};
    out_draw->vertex_count = vertex_count;
    out_draw->index_count = index_count;
    out_draw->stride = (u32)sizeof(MeshVertex);
    probe->create_count += 2u;
    return BREAK_RUNTIME_OK;
}

static void count_uploaded_mesh_destroy(void *user, MeshGpu *gpu) {
    CoreAppUploadFailureProbe *probe = (CoreAppUploadFailureProbe *)user;
    if (rhi_handle_valid(gpu->index)) probe->destroy_count++;
    if (rhi_handle_valid(gpu->vertex)) probe->destroy_count++;
}

TEST(ordinary_level_second_upload_failure_releases_partial_buffers) {
    static const char scenario_text[] =
        "core-app-scenario 1\nseed 12648430\nfixed-dt-ns 16666667\n1 level\n2 quit\n";
    char scenario_path[512], trace_path[512];
    CoreAppUploadFailureProbe probe;
    CoreAppTestGpuHooks hooks;
    BreakRuntimeError results[2];
    bool rejected[2];
    int exit_codes[2];
    memset(&probe, 0, sizeof(probe));
    memset(&hooks, 0, sizeof(hooks));
    test_tmp(scenario_path, sizeof(scenario_path), "core_app_second_upload_scenario");
    test_tmp(trace_path, sizeof(trace_path), "core_app_second_upload_trace");
    write_formal_text(scenario_path, scenario_text);
    hooks.user = &probe;
    hooks.upload_mesh = fail_every_second_upload;
    hooks.destroy_mesh = count_uploaded_mesh_destroy;
    core_app_test_gpu_hooks_set(&hooks);
    for (u32 attempt = 0u; attempt < 2u; ++attempt) {
        CoreAppConfig config;
        memset(&config, 0, sizeof(config));
        config.render_mode = CORE_APP_RENDER_RECORD;
        config.audio_mode = CORE_APP_AUDIO_RECORD;
        config.fixed_step = true;
        config.asset_root = CORE_APP_SOURCE_ASSET_DIR;
        config.scenario_path = scenario_path;
        config.trace_path = trace_path;
        exit_codes[attempt] = -1;
        results[attempt] = core_app_run(&config, &exit_codes[attempt]);
        rejected[attempt] = trace_contains(trace_path, "stage=gpu_upload");
        (void)remove(trace_path);
    }
    core_app_test_gpu_hooks_set(NULL);
    (void)remove(scenario_path);
    ASSERT_EQ(probe.uploads, 4u);
    ASSERT_EQ(probe.create_count, 4u);
    for (u32 attempt = 0u; attempt < 2u; ++attempt) {
        ASSERT_EQ(results[attempt], BREAK_RUNTIME_FAILED);
        ASSERT_NEQ(exit_codes[attempt], 0);
        ASSERT_TRUE(rejected[attempt]);
    }
    ASSERT_EQ(probe.destroy_count, probe.create_count);
}

TEST_MAIN_BEGIN()
    RUN_TEST(scenario_rejects_tick_regression_without_partial_events);
    RUN_TEST(scenario_parses_audio_device_switches);
    RUN_TEST(scenario_rejects_malformed_audio_device_names);
    RUN_TEST(scenario_parses_voice_capture_device_switches);
    RUN_TEST(scenario_rejects_too_many_events_without_partial_events);
    RUN_TEST(scenario_accepts_exactly_max_events);
    RUN_TEST(scenario_rejects_oversized_file_without_partial_events);
    RUN_TEST(scenario_rejects_unknown_command_and_nan_without_partial_events);
    RUN_TEST(scenario_rejects_pad_index_and_axis_beyond_limit);
    RUN_TEST(scenario_rejects_duplicate_quit_without_partial_events);
    RUN_TEST(scenario_parses_ordered_input_and_header);
    RUN_TEST(scenario_parses_space_key);
    RUN_TEST(scenario_rejects_event_after_quit_without_partial_events);
    RUN_TEST(scenario_rejects_tick_beyond_limit_without_partial_events);
    RUN_TEST(scenario_parses_level_with_and_without_asset_root);
    RUN_TEST(scenario_parses_movie_play_and_stop);
    RUN_TEST(formal_scenarios_parse);
    RUN_TEST(scenario_mouse_move_reaches_the_frame_delta);
    RUN_TEST(scenario_mouse_and_pad_button_reach_input_state);
    RUN_TEST(scenario_rejects_invalid_mouse_and_pad_button_fields);
    RUN_TEST(scenario_preserves_legacy_key_names_and_digits);
    RUN_TEST(input_diagnostics_reduces_real_frame_to_counts_and_status);
    RUN_TEST(invalid_diagnostics_hooks_fail_before_io);
    RUN_TEST(invalid_diagnostics_hooks_rejected_before_trace_creation);
    RUN_TEST(combat_requires_network_and_hooks_before_trace_creation);
    RUN_TEST(prediction_context_hooks_require_paired_unbind);
    RUN_TEST(diagnostics_capture_runtime_tick_zero_and_completed_tick);
    RUN_TEST(diagnostics_max_frames_excludes_unfinished_tick);
    RUN_TEST(offline_run_applies_pad_button_to_jump);
    RUN_TEST(world_adapter_query_without_register_is_rejected);
    RUN_TEST(world_adapter_register_without_query_is_rejected);
    RUN_TEST(world_adapter_complete_pair_follows_transport_support);
    RUN_TEST(input_reuses_touch_id_with_new_generation);
    RUN_TEST(input_cancel_emits_no_gesture_and_next_tick_is_idle);
    RUN_TEST(input_key_hold_survives_tick_and_release_clears_it);
    RUN_TEST(input_haptic_unsupported_and_disconnected_requests_are_not_executed);
    RUN_TEST(input_haptic_carries_pad_generation_and_reconnect_is_stale);
    RUN_TEST(input_snapshot_copies_platform_touches_without_mutating_source);
    RUN_TEST(simulation_key_and_touch_drag_reach_same_position);
    RUN_TEST(simulation_release_and_cancel_stop_on_next_tick);
    RUN_TEST(simulation_user_in_air_accumulates_and_resets_on_landing);
    RUN_TEST(simulation_repeated_runs_are_bitwise_identical);
    RUN_TEST(simulation_ignores_wall_clock_pacing);
    RUN_TEST(accumulator_caps_substeps_and_records_dropped_time);
    RUN_TEST(level_user_view_target_allows_only_valid_dot_winner);
    RUN_TEST(level_user_view_vehicle_fixture_uses_box_fallback_not_dot);
    RUN_TEST(level_user_view_segment_aabb_matches_reference_sat);
    RUN_TEST(level_users_join_at_the_slot_spawn_offset);
    RUN_TEST(level_users_forward_input_moves_on_the_floor);
    RUN_TEST(level_users_idle_frames_reuse_the_last_input);
    RUN_TEST(level_users_rejoin_resets_steps_and_last_input);
    RUN_TEST(level_users_leave_clears_the_slot);
    RUN_TEST(level_users_session_change_is_a_leave_then_a_join);
    RUN_TEST(level_user_actors_follow_character_position);
    RUN_TEST(level_user_actors_match_slot_session_lifetime);
    RUN_TEST(level_user_actors_clear_allows_a_fresh_level_join);
    RUN_TEST(level_users_reject_invalid_intents);
    RUN_TEST(level_users_report_interact_presses_as_edges);
    RUN_TEST(level_users_seated_slot_keeps_input_and_counts_but_does_not_move);
    RUN_TEST(level_users_step_in_ascending_slot_order);
    RUN_TEST(level_user_log_parses_header_and_entries);
    RUN_TEST(level_user_log_rejects_invalid_files_without_partial_entries);
    RUN_TEST(level_user_log_caps_size_and_entries);
    RUN_TEST(level_user_log_loads_a_file);
    RUN_TEST(resource_late_completion_after_reload_is_stale);
    RUN_TEST(resource_failed_staging_keeps_live_bytes);
    RUN_TEST(resource_table_overload_does_not_touch_live_slots);
    RUN_TEST(audio_queue_admits_two_hundred_fifty_six_commands);
    RUN_TEST(audio_full_queue_reports_overload_and_keeps_oldest);
    RUN_TEST(audio_record_trace_keeps_command_order_and_generation);
    RUN_TEST(audio_source_generation_rejects_late_stop_for_new_level);
    RUN_TEST(audio_shutdown_drains_and_refuses_new_commands);
    RUN_TEST(audio_null_mode_accepts_commands_without_a_trace);
    RUN_TEST(audio_device_mode_reports_unavailable_and_degrades_to_null);
    RUN_TEST(audio_device_required_mode_fails_when_no_device_exists);
    RUN_TEST(audio_device_mode_rejects_a_system_without_a_device);
    RUN_TEST(audio_device_mode_rejects_an_unknown_device_name);
    RUN_TEST(audio_device_mode_named_null_device_is_unavailable);
    RUN_TEST(audio_device_drain_drives_the_audio_system);
    RUN_TEST(audio_world_volume_sets_the_master_fader);
    RUN_TEST(audio_device_slot_reuse_stops_the_displaced_source);
    RUN_TEST(audio_device_stale_stop_never_reaches_a_reclaimed_slot);
    RUN_TEST(audio_owner_thread_makes_every_device_call);
    RUN_TEST(audio_owner_thread_switches_the_playback_device);
    RUN_TEST(audio_device_request_is_rejected_without_a_device);
    RUN_TEST(audio_owner_thread_drains_the_queue_before_join);
    RUN_TEST(audio_owner_thread_keeps_the_stale_stop_check);
    RUN_TEST(audio_owner_thread_rejects_a_frame_drain_wait);
    RUN_TEST(audio_owner_thread_survives_concurrent_full_queue_producers);
    RUN_TEST(audio_sound_selection_keeps_two_sources_per_level);
    RUN_TEST(audio_enqueue_sound_rejects_mismatched_sound);
    RUN_TEST(audio_device_plays_the_sound_chosen_by_the_event);
    RUN_TEST(audio_flush_without_owner_reports_the_backlog);
    RUN_TEST(audio_device_drain_requires_a_device);
    RUN_TEST(audio_device_drain_reopens_a_lost_playback_device);
    RUN_TEST(audio_device_refused_reopens_fail_the_drain_at_the_limit);
    RUN_TEST(audio_device_reopen_attempts_wait_for_the_interval);
    RUN_TEST(audio_owner_thread_reopens_a_lost_playback_device);
    RUN_TEST(level_user_intents_without_states_is_rejected);
    RUN_TEST(level_user_states_without_intents_is_rejected);
    RUN_TEST(level_users_zero_intents_matches_the_plain_trace);
    RUN_TEST(level_users_character_callback_runs_after_real_apply);
    RUN_TEST(level_users_record_replays_to_the_same_trace);
    RUN_TEST(dead_chaser_stops_chasing);
    RUN_TEST(occupancy_user_candidate_ignores_linked_user);
    RUN_TEST(occupancy_steer_gathers_real_chassis_and_filters_seated_user);
    RUN_TEST(occupancy_vehicle_candidate_uses_real_chassis_box);
    RUN_TEST(occupancy_steering_keeps_the_chaser_off_the_user);
    RUN_TEST(movie_drives_the_chaser_and_the_camera);
    RUN_TEST(scenario_movie_play_and_stop_control_the_sequence);
    RUN_TEST(movie_view_cuts_to_the_sequence_camera_and_back);
    RUN_TEST(movie_play_blend_ports_blend_the_view_in_and_out);
    RUN_TEST(flow_view_shake_changes_the_core_app_movie_view);
    RUN_TEST(flow_view_shake_ex_trigger_frequency_and_stop_reach_core_app);
    RUN_TEST(checkpoint_load_clears_a_flow_view_shake);
    RUN_TEST(movie_cvar_node_drives_a_console_variable);
    RUN_TEST(movie_cvar_node_value_outside_i64_is_not_set);
    RUN_TEST(movie_track_events_are_traced);
    RUN_TEST(movie_script_vars_write_the_director_lua_module);
    RUN_TEST(locomotion_evaluates_the_loaded_animation_clip);
    RUN_TEST(movie_character_track_drives_the_pose_and_restores_locomotion);
    RUN_TEST(cut_scene_no_ai_stops_the_chaser_while_it_plays);
    RUN_TEST(cut_scene_no_triggers_drops_the_area_enter);
    RUN_TEST(environment_shake_changes_the_real_core_app_view_from_the_first_tick);
    RUN_TEST(environment_shake_placeholder_keeps_no_movie_scenario_rejections);
    RUN_TEST(environment_shake_properties_come_from_the_lua_script);
    RUN_TEST(environment_shake_rejects_out_of_range_lua_values);
    RUN_TEST(environment_shake_releases_userdata_on_non_number_result);
    RUN_TEST(environment_shake_checkpoint_restores_script_properties);
    RUN_TEST(environment_shake_v5_checkpoint_loads_without_a_saved_source);
    RUN_TEST(environment_shake_checkpoint_preserves_disabled_source);
    RUN_TEST(environment_shake_rejects_a_truncated_runtime_header);
    RUN_TEST(environment_shake_checkpoint_recreates_view_without_movie_or_startup_source);
    RUN_TEST(formal_shake_out_of_range_preserves_no_movie_baseline);
    RUN_TEST(formal_shake_entity_properties_create_view_on_demand);
    RUN_TEST(formal_shake_missing_property_fields_keep_reference_defaults);
    RUN_TEST(formal_shake_missing_properties_table_is_rejected);
    RUN_TEST(formal_shake_checkpoint_restores_entity_properties);
    RUN_TEST(formal_shake_rejects_a_misclassified_source_entity);
    RUN_TEST(camera_flow_nodes_drive_the_core_app_system_camera_with_or_without_a_sequence);
    RUN_TEST(camera_flow_position_and_roll_activate_and_non_local_nodes_do_nothing);
    RUN_TEST(movie_material_node_reaches_named_core_app_material_state);
    RUN_TEST(movie_run_track_uses_the_run_clip_not_a_shared_walk_clip);
    RUN_TEST(cut_scene_no_world_sounds_mutes_the_world_while_it_plays);
    RUN_TEST(cut_scene_controlled_actor_flag_hides_the_user_from_the_chaser);
    RUN_TEST(cut_scene_controlled_actor_flag_hides_the_user_object);
    RUN_TEST(revived_chaser_returns_to_its_spawn);
    RUN_TEST(level_users_invalid_entries_are_dropped_and_not_recorded);
    RUN_TEST(level_users_replay_requires_network_off);
    RUN_TEST(level_users_record_requires_the_hook_pair);
    RUN_TEST(level_users_replay_rejects_stale_entries);
    RUN_TEST(level_users_replay_rejects_unconsumed_entries);
    RUN_TEST(level_users_replay_streams_beyond_the_whole_file_cap);
    RUN_TEST(level_user_view_log_roundtrip_preserves_bits_and_legacy);
    RUN_TEST(level_user_view_intent_validation_rejects_malformed);
    RUN_TEST(level_user_log_stream_validates_lines_and_latches_failures);
    RUN_TEST(bad_input_bindings_keep_an_existing_level_user_record);
    RUN_TEST(simulation_bindings_asset_replaces_the_named_action);
    RUN_TEST(simulation_intent_prioritizes_crouch_over_prone);
    RUN_TEST(ordinary_level_second_upload_failure_releases_partial_buffers);
TEST_MAIN_END()
