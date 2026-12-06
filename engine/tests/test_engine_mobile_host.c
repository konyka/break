#include "test_framework.h"

#include "engine.h"
#include <platform/time.h>

static u64 test_clock_us = 1000u;
static u64 test_clock_step_us = 16000u;

void time_init(void) {}
u64 time_microseconds(void) { test_clock_us += test_clock_step_us; return test_clock_us; }
void time_sleep_us(u64 microseconds) { test_clock_us += microseconds; }

typedef struct {
    u32 calls;
    Engine *last_engine;
    bool resize_result;
} HostProbe;

static bool host_poll(void *context, Engine *engine)
{
    HostProbe *probe = context;
    probe->calls++;
    probe->last_engine = engine;
    if (probe->calls == 1u)
        input_set_key(platform_input(engine->platform), INPUT_MOUSE_LEFT, true);
    return probe->calls < 2u;
}

static bool host_resize(void *context, Engine *engine)
{
    HostProbe *probe = context;
    probe->calls++;
    probe->resize_result = platform_mobile_resize(engine->platform,
                                                  400, 300, 800, 600, 2.0f);
    return false;
}

static bool host_suspend_resume(void *context, Engine *engine)
{
    HostProbe *probe = context;
    probe->calls++;
    if (probe->calls == 1u) platform_mobile_notify_suspend(engine->platform);
    else platform_mobile_notify_resume(engine->platform);
    return probe->calls < 2u;
}

TEST(host_receives_native_handles_and_polls_after_input_reset)
{
    int window, display;
    HostProbe probe = {0};
    EngineHost host = { &probe, host_poll };
    const EngineConfig config = {
        .width = 320, .height = 240, .title = "iOS host", .target_fps = 0.0,
        .native_window = &window, .native_display = &display, .host = &host,
    };
    Engine engine = {0};

    ASSERT_TRUE(engine_init(&engine, &config));
    ASSERT_EQ(engine.host, &host);
    ASSERT_EQ(platform_window_native(engine.platform), &window);
    ASSERT_EQ(platform_display_native(engine.platform), &display);
    ASSERT_EQ(probe.calls, 0u);
    ASSERT_TRUE(engine_frame(&engine));
    ASSERT_EQ(probe.calls, 1u);
    ASSERT_EQ(probe.last_engine, &engine);
    ASSERT_EQ(engine.frame_count, 1u);
    ASSERT_TRUE(input_key_pressed(platform_input(engine.platform), INPUT_MOUSE_LEFT));
    ASSERT_FALSE(engine_frame(&engine));
    ASSERT_EQ(probe.calls, 2u);
    ASSERT_EQ(engine.frame_count, 1u);
    ASSERT_EQ(platform_input(engine.platform)->frame_number, 2u);
    engine_shutdown(&engine);
    ASSERT_EQ(engine.host, NULL);
    ASSERT_EQ(engine.platform, NULL);
}

TEST(host_can_resize_mobile_drawable_before_rendering)
{
    int window;
    HostProbe probe = {0};
    EngineHost host = { &probe, host_resize };
    const EngineConfig config = {
        .width = 320, .height = 240, .title = "iOS viewport",
        .native_window = &window, .host = &host,
    };
    Engine engine = {0};
    PlatformWsiSurface wsi;
    u32 width = 0u, height = 0u;

    ASSERT_TRUE(engine_init(&engine, &config));
    ASSERT_FALSE(engine_frame(&engine));
    ASSERT_TRUE(probe.resize_result);
    ASSERT_EQ(engine.frame_count, 0u);
    platform_get_logical_size(engine.platform, &width, &height);
    ASSERT_EQ(width, 400u);
    ASSERT_EQ(height, 300u);
    platform_get_drawable_size(engine.platform, &width, &height);
    ASSERT_EQ(width, 800u);
    ASSERT_EQ(height, 600u);
    ASSERT_FLOAT_EQ(platform_get_content_scale(engine.platform), 2.0f, 0.001f);
    ASSERT_TRUE(platform_wsi_surface_query(engine.platform, &wsi));
    ASSERT_EQ(wsi.state, PLATFORM_WSI_RESIZED);
    ASSERT_EQ(wsi.drawable_width, 800u);
    ASSERT_EQ(wsi.drawable_height, 600u);
    engine_shutdown(&engine);
}

TEST(host_suspends_and_resumes_mobile_surface_on_engine_thread)
{
    int window;
    HostProbe probe = {0};
    EngineHost host = { &probe, host_suspend_resume };
    const EngineConfig config = {
        .width = 320, .height = 240, .title = "iOS lifecycle",
        .native_window = &window, .host = &host,
    };
    Engine engine = {0};
    PlatformWsiSurface wsi;

    ASSERT_TRUE(engine_init(&engine, &config));
    ASSERT_TRUE(engine_frame(&engine));
    ASSERT_TRUE(platform_wsi_surface_query(engine.platform, &wsi));
    ASSERT_EQ(wsi.state, PLATFORM_WSI_SUSPENDED);
    ASSERT_FALSE(platform_wsi_frame_allowed(&wsi));
    ASSERT_FALSE(engine_frame(&engine));
    ASSERT_TRUE(platform_wsi_surface_query(engine.platform, &wsi));
    ASSERT_EQ(wsi.state, PLATFORM_WSI_CREATED);
    ASSERT_TRUE(platform_wsi_frame_allowed(&wsi));
    engine_shutdown(&engine);
}

TEST(fps_uses_raw_wall_delta_when_simulation_delta_is_clamped)
{
    int window;
    const EngineConfig config = {
        .width = 320, .height = 240, .title = "FPS wall clock", .target_fps = 0.0,
        .native_window = &window,
    };
    Engine engine = {0};
    bool initialized;
    bool frame_completed = false;
    f64 raw_delta_time, delta_time, fps_accum, fps;
    u64 fps_frames;

    test_clock_us = 1000u;
    test_clock_step_us = 300000u;
    initialized = engine_init(&engine, &config);
    if (initialized) frame_completed = engine_frame(&engine);
    raw_delta_time = engine.raw_delta_time;
    delta_time = engine.delta_time;
    fps_accum = engine.fps_accum;
    fps = engine.fps;
    fps_frames = engine.fps_frames;

    test_clock_step_us = 16000u;
    engine_shutdown(&engine);

    ASSERT_TRUE(initialized);
    ASSERT_TRUE(frame_completed);
    ASSERT_FLOAT_EQ(raw_delta_time, 0.6, 1e-6);
    ASSERT_FLOAT_EQ(delta_time, 0.1, 1e-6);
    ASSERT_FLOAT_EQ(fps_accum, 0.0, 1e-6);
    ASSERT_FLOAT_EQ(fps, 1.0 / 0.6, 1e-6);
    ASSERT_EQ(fps_frames, 0u);
    ASSERT_EQ(engine.platform, NULL);
}

static bool init_timer_engine(Engine *engine, int *window)
{
    const EngineConfig config = {
        .width = 320, .height = 240, .title = "Frame timer", .target_fps = 0.0,
        .native_window = window,
    };
    return engine_init(engine, &config);
}

/* With the per-call clock step at zero, a frame lasts exactly what the test
 * sleeps between engine_frame calls. */
static bool frame_after_sleep(Engine *engine, u64 sleep_us)
{
    time_sleep_us(sleep_us);
    return engine_frame(engine);
}

TEST(default_timer_keeps_r147_clamp)
{
    int window;
    Engine engine = {0};
    FrameTimerConfig config;
    bool ok = true;
    f64 short_delta, short_ui, long_delta, long_raw, long_ui;

    test_clock_step_us = 0u;
    ok = ok && init_timer_engine(&engine, &window);
    engine_get_timer_config(&engine, &config);
    ok = ok && frame_after_sleep(&engine, 50000u);
    short_delta = engine.delta_time;
    short_ui = engine.ui_delta_time;
    ok = ok && frame_after_sleep(&engine, 500000u);
    long_delta = engine.delta_time;
    long_raw = engine.raw_delta_time;
    long_ui = engine.ui_delta_time;
    engine_shutdown(&engine);
    test_clock_step_us = 16000u;

    ASSERT_TRUE(ok);
    ASSERT_EQ(config.time_scale, 1.0);
    ASSERT_EQ(config.max_step, 0.1);
    ASSERT_EQ(config.smooth_frames, 0u);
    ASSERT_EQ(config.fixed_step, 0.0);
    ASSERT_FALSE(engine_paused(&engine));
    ASSERT_FLOAT_EQ(short_delta, 0.05, 1e-9);
    ASSERT_FLOAT_EQ(short_ui, 0.05, 1e-9);
    ASSERT_FLOAT_EQ(long_delta, 0.1, 1e-9);
    ASSERT_FLOAT_EQ(long_raw, 0.5, 1e-9);
    ASSERT_FLOAT_EQ(long_ui, 0.1, 1e-9);
}

TEST(time_scale_halves_delta_for_the_same_wall_interval)
{
    int window;
    Engine engine = {0};
    FrameTimerConfig config;
    bool ok = true;
    f64 normal, scaled, scaled_raw, scaled_ui;

    test_clock_step_us = 0u;
    ok = ok && init_timer_engine(&engine, &window);
    ok = ok && frame_after_sleep(&engine, 20000u);
    normal = engine.delta_time;
    engine_get_timer_config(&engine, &config);
    config.time_scale = 0.5;
    ok = ok && engine_set_timer_config(&engine, &config);
    ok = ok && frame_after_sleep(&engine, 20000u);
    scaled = engine.delta_time;
    scaled_raw = engine.raw_delta_time;
    scaled_ui = engine.ui_delta_time;
    engine_get_timer_config(&engine, &config);
    engine_shutdown(&engine);
    test_clock_step_us = 16000u;

    ASSERT_TRUE(ok);
    ASSERT_EQ(config.time_scale, 0.5);
    ASSERT_TRUE(normal > 0.0);
    ASSERT_FLOAT_EQ(scaled, normal * 0.5, 1e-9);
    ASSERT_FLOAT_EQ(scaled_raw, 0.02, 1e-9);
    ASSERT_FLOAT_EQ(scaled_ui, 0.02, 1e-9);
}

TEST(pause_freezes_delta_but_not_ui_delta)
{
    int window;
    Engine engine = {0};
    bool ok = true;
    bool paused, resumed;
    f64 paused_delta, paused_ui, paused_raw, resumed_delta;
    u64 paused_frames;

    test_clock_step_us = 0u;
    ok = ok && init_timer_engine(&engine, &window);
    engine_set_paused(&engine, true);
    paused = engine_paused(&engine);
    ok = ok && frame_after_sleep(&engine, 16000u);
    paused_delta = engine.delta_time;
    paused_ui = engine.ui_delta_time;
    paused_raw = engine.raw_delta_time;
    paused_frames = engine.frame_count;
    engine_set_paused(&engine, false);
    resumed = !engine_paused(&engine);
    ok = ok && frame_after_sleep(&engine, 16000u);
    resumed_delta = engine.delta_time;
    engine_shutdown(&engine);
    test_clock_step_us = 16000u;

    ASSERT_TRUE(ok);
    ASSERT_TRUE(paused);
    ASSERT_TRUE(resumed);
    ASSERT_EQ(paused_delta, 0.0);
    ASSERT_TRUE(paused_ui > 0.0);
    ASSERT_FLOAT_EQ(paused_ui, 0.016, 1e-9);
    ASSERT_FLOAT_EQ(paused_raw, 0.016, 1e-9);
    ASSERT_EQ(paused_frames, 1u);
    ASSERT_FLOAT_EQ(resumed_delta, 0.016, 1e-9);
}

TEST(invalid_timer_config_is_rejected_and_kept)
{
    int window;
    Engine engine = {0};
    FrameTimerConfig config, got;
    bool ok;
    bool accepted;

    test_clock_step_us = 0u;
    ok = init_timer_engine(&engine, &window);
    engine_get_timer_config(&engine, &config);
    config.max_step = 2.0;
    accepted = engine_set_timer_config(&engine, &config);
    engine_get_timer_config(&engine, &got);
    engine_shutdown(&engine);
    test_clock_step_us = 16000u;

    ASSERT_TRUE(ok);
    ASSERT_FALSE(accepted);
    ASSERT_EQ(got.max_step, 0.1);
}

TEST_MAIN_BEGIN()
    RUN_TEST(host_receives_native_handles_and_polls_after_input_reset);
    RUN_TEST(host_can_resize_mobile_drawable_before_rendering);
    RUN_TEST(host_suspends_and_resumes_mobile_surface_on_engine_thread);
    RUN_TEST(fps_uses_raw_wall_delta_when_simulation_delta_is_clamped);
    RUN_TEST(default_timer_keeps_r147_clamp);
    RUN_TEST(time_scale_halves_delta_for_the_same_wall_interval);
    RUN_TEST(pause_freezes_delta_but_not_ui_delta);
    RUN_TEST(invalid_timer_config_is_rejected_and_kept);
TEST_MAIN_END()
