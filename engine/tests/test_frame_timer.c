#include "test_framework.h"

#include <core/frame_timer.h>

#include <math.h>
#include <string.h>

#define EPS 1e-12
#define MS 1000u

static FrameTimerConfig defaults(void)
{
    FrameTimerConfig c;
    frame_timer_default_config(&c);
    return c;
}

TEST(default_config_matches_r147)
{
    FrameTimerConfig c = defaults();
    ASSERT_EQ(c.time_scale, 1.0);
    ASSERT_EQ(c.max_step, 0.1);
    ASSERT_EQ(c.smooth_frames, 0u);
    ASSERT_EQ(c.fixed_step, 0.0);
}

TEST(default_timer_passes_short_frames_and_clamps_long_ones)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    ASSERT_TRUE(frame_timer_init(&t, &c, 1000000u));
    ASSERT_FALSE(frame_timer_paused(&t));

    s = frame_timer_tick(&t, 1000000u + 50u * MS);
    ASSERT_FLOAT_EQ(s.real_delta, 0.05, EPS);
    ASSERT_FLOAT_EQ(s.ui_delta, 0.05, EPS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.05, EPS);

    s = frame_timer_tick(&t, 1000000u + 550u * MS);
    ASSERT_FLOAT_EQ(s.real_delta, 0.5, EPS);
    ASSERT_EQ(s.ui_delta, 0.1);
    ASSERT_EQ(s.sim_delta, 0.1);
}

TEST(custom_max_step_clamps_ui_and_sim_delta)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    c.max_step = 0.25;
    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    s = frame_timer_tick(&t, 200u * MS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.2, EPS);
    s = frame_timer_tick(&t, 700u * MS);
    ASSERT_FLOAT_EQ(s.real_delta, 0.5, EPS);
    ASSERT_EQ(s.ui_delta, 0.25);
    ASSERT_EQ(s.sim_delta, 0.25);
}

TEST(time_scale_multiplies_sim_delta_only)
{
    static const f64 scales[] = {0.25, 0.0, 2.0};
    for (u32 i = 0; i < sizeof(scales) / sizeof(scales[0]); i++) {
        FrameTimer t;
        FrameTimerConfig c = defaults();
        FrameTimerSample s;

        c.time_scale = scales[i];
        ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
        s = frame_timer_tick(&t, 40u * MS);
        ASSERT_FLOAT_EQ(s.real_delta, 0.04, EPS);
        ASSERT_FLOAT_EQ(s.ui_delta, 0.04, EPS);
        ASSERT_FLOAT_EQ(s.sim_delta, 0.04 * scales[i], EPS);

        s = frame_timer_tick(&t, 340u * MS);
        ASSERT_EQ(s.ui_delta, 0.1);
        ASSERT_EQ(s.sim_delta, 0.1 * scales[i]);
    }
}

TEST(pause_zeroes_sim_delta_and_resume_restores_it)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    frame_timer_set_paused(&t, true);
    ASSERT_TRUE(frame_timer_paused(&t));

    s = frame_timer_tick(&t, 20u * MS);
    ASSERT_EQ(s.sim_delta, 0.0);
    ASSERT_FLOAT_EQ(s.ui_delta, 0.02, EPS);
    ASSERT_FLOAT_EQ(s.real_delta, 0.02, EPS);
    ASSERT_EQ(s.sim_time, 0.0);
    ASSERT_FLOAT_EQ(s.real_time, 0.02, EPS);
    ASSERT_EQ(s.frame, 1u);

    frame_timer_set_paused(&t, false);
    ASSERT_FALSE(frame_timer_paused(&t));
    s = frame_timer_tick(&t, 50u * MS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.03, EPS);
    ASSERT_FLOAT_EQ(s.sim_time, 0.03, EPS);
}

TEST(pause_also_zeroes_fixed_step)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    c.fixed_step = 1.0 / 60.0;
    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    frame_timer_set_paused(&t, true);
    s = frame_timer_tick(&t, 16u * MS);
    ASSERT_EQ(s.sim_delta, 0.0);
    ASSERT_FLOAT_EQ(s.ui_delta, 0.016, EPS);
}

TEST(smoothing_converges_on_alternating_frames)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s = {0};
    u64 now = 0u;

    c.smooth_frames = 4u;
    ASSERT_TRUE(frame_timer_init(&t, &c, now));
    for (u32 i = 0; i < 12u; i++) {
        now += (i % 2u == 0u) ? 10u * MS : 30u * MS;
        s = frame_timer_tick(&t, now);
        if (i >= 3u) ASSERT_FLOAT_EQ(s.sim_delta, 0.02, EPS);
    }
    ASSERT_FLOAT_EQ(s.real_delta, 0.03, EPS);
    ASSERT_FLOAT_EQ(s.ui_delta, 0.03, EPS);
}

TEST(smoothing_averages_available_frames_before_window_fills)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    c.smooth_frames = 4u;
    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    s = frame_timer_tick(&t, 10u * MS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.01, EPS);
    s = frame_timer_tick(&t, 40u * MS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.02, EPS);
    s = frame_timer_tick(&t, 50u * MS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.05 / 3.0, EPS);
}

TEST(smoothing_clamps_spikes_before_averaging)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    c.smooth_frames = 4u;
    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    (void)frame_timer_tick(&t, 10u * MS);
    (void)frame_timer_tick(&t, 20u * MS);
    (void)frame_timer_tick(&t, 30u * MS);
    s = frame_timer_tick(&t, 530u * MS);
    ASSERT_FLOAT_EQ(s.real_delta, 0.5, EPS);
    ASSERT_EQ(s.ui_delta, 0.1);
    ASSERT_FLOAT_EQ(s.sim_delta, (0.03 + 0.1) / 4.0, EPS);
}

TEST(smoothing_window_keeps_filling_while_paused)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    c.smooth_frames = 2u;
    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    (void)frame_timer_tick(&t, 100u * MS);
    frame_timer_set_paused(&t, true);
    s = frame_timer_tick(&t, 130u * MS);
    ASSERT_EQ(s.sim_delta, 0.0);
    s = frame_timer_tick(&t, 160u * MS);
    ASSERT_EQ(s.sim_delta, 0.0);
    frame_timer_set_paused(&t, false);
    s = frame_timer_tick(&t, 170u * MS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.02, EPS);
}

TEST(smoothing_is_off_for_zero_and_one)
{
    for (u32 n = 0u; n <= 1u; n++) {
        FrameTimer t;
        FrameTimerConfig c = defaults();
        FrameTimerSample s;

        c.smooth_frames = n;
        ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
        (void)frame_timer_tick(&t, 10u * MS);
        s = frame_timer_tick(&t, 40u * MS);
        ASSERT_FLOAT_EQ(s.sim_delta, 0.03, EPS);
    }
}

TEST(fixed_step_ignores_wall_interval)
{
    static const u64 gaps_us[] = {1u * MS, 16u * MS, 2000u * MS, 0u, 250u};
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;
    u64 now = 0u;

    c.fixed_step = 1.0 / 60.0;
    c.time_scale = 0.5;
    c.smooth_frames = 8u;
    ASSERT_TRUE(frame_timer_init(&t, &c, now));
    for (u32 i = 0; i < sizeof(gaps_us) / sizeof(gaps_us[0]); i++) {
        now += gaps_us[i];
        s = frame_timer_tick(&t, now);
        ASSERT_EQ(s.sim_delta, (1.0 / 60.0) * 0.5);
        ASSERT_FLOAT_EQ(s.real_delta, (f64)gaps_us[i] / 1e6, EPS);
    }
}

TEST(clock_going_back_gives_zero_delta)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    ASSERT_TRUE(frame_timer_init(&t, &c, 5000000u));
    s = frame_timer_tick(&t, 1000000u);
    ASSERT_EQ(s.real_delta, 0.0);
    ASSERT_EQ(s.ui_delta, 0.0);
    ASSERT_EQ(s.sim_delta, 0.0);
    ASSERT_EQ(s.real_time, 0.0);
    ASSERT_EQ(s.frame, 1u);

    s = frame_timer_tick(&t, 1016000u);
    ASSERT_FLOAT_EQ(s.real_delta, 0.016, EPS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.016, EPS);
}

TEST(times_and_frame_accumulate_and_reset_rebases)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    c.time_scale = 0.5;
    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    (void)frame_timer_tick(&t, 20u * MS);
    (void)frame_timer_tick(&t, 60u * MS);
    s = frame_timer_tick(&t, 360u * MS);
    ASSERT_EQ(s.frame, 3u);
    ASSERT_FLOAT_EQ(s.real_time, 0.36, 1e-9);
    ASSERT_FLOAT_EQ(s.sim_time, (0.02 + 0.04 + 0.1) * 0.5, 1e-9);

    frame_timer_reset(&t, 9000000u);
    s = frame_timer_tick(&t, 9000000u + 16u * MS);
    ASSERT_EQ(s.frame, 1u);
    ASSERT_FLOAT_EQ(s.real_delta, 0.016, EPS);
    ASSERT_FLOAT_EQ(s.real_time, 0.016, EPS);
    ASSERT_FLOAT_EQ(s.sim_time, 0.008, EPS);
}

TEST(reset_clears_the_smoothing_window)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    c.smooth_frames = 4u;
    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    (void)frame_timer_tick(&t, 90u * MS);
    (void)frame_timer_tick(&t, 180u * MS);
    frame_timer_reset(&t, 1000000u);
    s = frame_timer_tick(&t, 1010000u);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.01, EPS);
}

TEST(reset_keeps_the_pause_state)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    frame_timer_set_paused(&t, true);
    frame_timer_reset(&t, 5000000u);
    ASSERT_TRUE(frame_timer_paused(&t));
    s = frame_timer_tick(&t, 5000000u + 16u * MS);
    ASSERT_TRUE(s.sim_delta == 0.0);
    ASSERT_FLOAT_EQ(s.ui_delta, 0.016, EPS);
}

static bool config_accepted(FrameTimerConfig c)
{
    FrameTimer t;
    FrameTimerConfig base = defaults();
    if (!frame_timer_init(&t, &base, 0u)) return false;
    return frame_timer_set_config(&t, &c);
}

TEST(config_validation_accepts_boundaries)
{
    FrameTimerConfig c;

    c = defaults(); c.time_scale = 0.0;      ASSERT_TRUE(config_accepted(c));
    c = defaults(); c.time_scale = 64.0;     ASSERT_TRUE(config_accepted(c));
    c = defaults(); c.max_step = 1.0;        ASSERT_TRUE(config_accepted(c));
    c = defaults(); c.max_step = 1e-6;       ASSERT_TRUE(config_accepted(c));
    c = defaults(); c.smooth_frames = 0u;    ASSERT_TRUE(config_accepted(c));
    c = defaults(); c.smooth_frames = 1u;    ASSERT_TRUE(config_accepted(c));
    c = defaults(); c.smooth_frames = FRAME_TIMER_SMOOTH_MAX; ASSERT_TRUE(config_accepted(c));
    c = defaults(); c.fixed_step = 0.0;      ASSERT_TRUE(config_accepted(c));
    c = defaults(); c.fixed_step = 1.0;      ASSERT_TRUE(config_accepted(c));
    c = defaults(); c.fixed_step = 1e-6;     ASSERT_TRUE(config_accepted(c));
}

TEST(config_validation_rejects_out_of_range_values)
{
    FrameTimerConfig c;

    c = defaults(); c.time_scale = -0.25;     ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.time_scale = 64.0001;   ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.time_scale = NAN;       ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.time_scale = INFINITY;  ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.max_step = 0.0;         ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.max_step = -0.1;        ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.max_step = 1.0001;      ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.max_step = NAN;         ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.max_step = INFINITY;    ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.smooth_frames = FRAME_TIMER_SMOOTH_MAX + 1u; ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.fixed_step = -0.01;     ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.fixed_step = 1.0001;    ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.fixed_step = NAN;       ASSERT_FALSE(config_accepted(c));
    c = defaults(); c.fixed_step = INFINITY;  ASSERT_FALSE(config_accepted(c));
}

TEST(invalid_init_leaves_timer_untouched)
{
    FrameTimer t, before;
    FrameTimerConfig c = defaults();

    memset(&t, 0xA5, sizeof(t));
    memcpy(&before, &t, sizeof(t));
    c.max_step = NAN;
    ASSERT_FALSE(frame_timer_init(&t, &c, 0u));
    ASSERT_EQ(memcmp(&t, &before, sizeof(t)), 0);
    ASSERT_FALSE(frame_timer_init(&t, NULL, 0u));
    ASSERT_EQ(memcmp(&t, &before, sizeof(t)), 0);
    ASSERT_FALSE(frame_timer_init(NULL, &c, 0u));
}

TEST(rejected_set_config_keeps_old_config)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerConfig bad, got;
    FrameTimerSample s;

    c.time_scale = 0.5;
    c.smooth_frames = 3u;
    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    bad = c;
    bad.time_scale = 100.0;
    ASSERT_FALSE(frame_timer_set_config(&t, &bad));
    ASSERT_FALSE(frame_timer_set_config(&t, NULL));
    frame_timer_get_config(&t, &got);
    ASSERT_EQ(got.time_scale, 0.5);
    ASSERT_EQ(got.max_step, 0.1);
    ASSERT_EQ(got.smooth_frames, 3u);
    ASSERT_EQ(got.fixed_step, 0.0);
    s = frame_timer_tick(&t, 20u * MS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.01, EPS);
}

TEST(set_config_round_trips_through_get_config)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerConfig next = {2.0, 0.25, 5u, 0.02};
    FrameTimerConfig got;

    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    ASSERT_TRUE(frame_timer_set_config(&t, &next));
    frame_timer_get_config(&t, &got);
    ASSERT_EQ(got.time_scale, 2.0);
    ASSERT_EQ(got.max_step, 0.25);
    ASSERT_EQ(got.smooth_frames, 5u);
    ASSERT_EQ(got.fixed_step, 0.02);
}

TEST(changing_smooth_frames_clears_the_window)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    c.smooth_frames = 4u;
    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    (void)frame_timer_tick(&t, 10u * MS);
    (void)frame_timer_tick(&t, 40u * MS);
    c.smooth_frames = 2u;
    ASSERT_TRUE(frame_timer_set_config(&t, &c));
    s = frame_timer_tick(&t, 90u * MS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.05, EPS);
    s = frame_timer_tick(&t, 100u * MS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.03, EPS);
}

TEST(set_config_with_same_smooth_frames_keeps_the_window)
{
    FrameTimer t;
    FrameTimerConfig c = defaults();
    FrameTimerSample s;

    c.smooth_frames = 2u;
    ASSERT_TRUE(frame_timer_init(&t, &c, 0u));
    (void)frame_timer_tick(&t, 10u * MS);
    c.time_scale = 2.0;
    ASSERT_TRUE(frame_timer_set_config(&t, &c));
    s = frame_timer_tick(&t, 40u * MS);
    ASSERT_FLOAT_EQ(s.sim_delta, 0.04, EPS);
}

TEST(null_timer_arguments_are_safe)
{
    FrameTimerConfig c = defaults();
    FrameTimerConfig got;
    FrameTimerSample s;

    frame_timer_default_config(NULL);
    ASSERT_FALSE(frame_timer_set_config(NULL, &c));
    frame_timer_get_config(NULL, &got);
    ASSERT_EQ(got.time_scale, 1.0);
    ASSERT_EQ(got.max_step, 0.1);
    frame_timer_get_config(NULL, NULL);
    frame_timer_set_paused(NULL, true);
    ASSERT_FALSE(frame_timer_paused(NULL));
    frame_timer_reset(NULL, 0u);
    s = frame_timer_tick(NULL, 1000u);
    ASSERT_EQ(s.sim_delta, 0.0);
    ASSERT_EQ(s.frame, 0u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(default_config_matches_r147);
    RUN_TEST(default_timer_passes_short_frames_and_clamps_long_ones);
    RUN_TEST(custom_max_step_clamps_ui_and_sim_delta);
    RUN_TEST(time_scale_multiplies_sim_delta_only);
    RUN_TEST(pause_zeroes_sim_delta_and_resume_restores_it);
    RUN_TEST(pause_also_zeroes_fixed_step);
    RUN_TEST(smoothing_converges_on_alternating_frames);
    RUN_TEST(smoothing_averages_available_frames_before_window_fills);
    RUN_TEST(smoothing_clamps_spikes_before_averaging);
    RUN_TEST(smoothing_window_keeps_filling_while_paused);
    RUN_TEST(smoothing_is_off_for_zero_and_one);
    RUN_TEST(fixed_step_ignores_wall_interval);
    RUN_TEST(clock_going_back_gives_zero_delta);
    RUN_TEST(times_and_frame_accumulate_and_reset_rebases);
    RUN_TEST(reset_clears_the_smoothing_window);
    RUN_TEST(reset_keeps_the_pause_state);
    RUN_TEST(config_validation_accepts_boundaries);
    RUN_TEST(config_validation_rejects_out_of_range_values);
    RUN_TEST(invalid_init_leaves_timer_untouched);
    RUN_TEST(rejected_set_config_keeps_old_config);
    RUN_TEST(set_config_round_trips_through_get_config);
    RUN_TEST(changing_smooth_frames_clears_the_window);
    RUN_TEST(set_config_with_same_smooth_frames_keeps_the_window);
    RUN_TEST(null_timer_arguments_are_safe);
TEST_MAIN_END()
