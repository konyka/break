#pragma once
/* Frame timer: turns monotonic microsecond timestamps into per-frame deltas.
 *
 * The timer never reads a clock; callers pass now_us (engine_frame passes
 * time_microseconds()). Each tick computes, in order:
 *   1. real_delta = (now_us - last_us) / 1e6, or 0 when the clock went back;
 *      last_us becomes now_us either way.
 *   2. ui_delta = min(real_delta, max_step).
 *   3. base = fixed_step when fixed_step > 0; else, when smooth_frames >= 2,
 *      the mean of the last smooth_frames ui_delta values (fewer while the
 *      window fills); else ui_delta.
 *   4. sim_delta = base * time_scale, or 0 while paused.
 *   5. sim_time += sim_delta, real_time += real_delta, frame++.
 * The smoothing window keeps filling while paused, so resuming does not jump.
 *
 * Fixed size, no allocation, no threads. */
#include <core/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define FRAME_TIMER_SMOOTH_MAX 32u

typedef struct FrameTimerConfig {
    f64 time_scale;      /* finite, [0, 64]; 1.0 = real time; 0 = frozen simulation */
    f64 max_step;        /* seconds, finite, (0, 1]; default 0.1 (R147) */
    u32 smooth_frames;   /* 0 or 1 = off; 2..32 = moving average of clamped deltas */
    f64 fixed_step;      /* 0 = off; else every frame advances by exactly this (seconds, (0, 1]) */
} FrameTimerConfig;

typedef struct FrameTimerSample {
    f64 real_delta;      /* unclamped wall delta (seconds), never negative */
    f64 ui_delta;        /* real_delta clamped to max_step; unaffected by pause/scale */
    f64 sim_delta;       /* simulation delta after clamp, then smoothing or fixed step, scale, pause */
    f64 sim_time;        /* accumulated sim_delta since init/reset */
    f64 real_time;       /* accumulated real_delta since init/reset */
    u64 frame;           /* number of ticks since init/reset */
} FrameTimerSample;

/* The smoothing window keeps filling while paused and while fixed_step is on,
 * so switching either off does not cause a jump.
 *
 * Defined here so owners such as Engine can embed it. All fields are private:
 * use the functions below. */
typedef struct FrameTimer {
    FrameTimerConfig config;
    u64  last_us;
    f64  sim_time;
    f64  real_time;
    u64  frame;
    f64  smooth[FRAME_TIMER_SMOOTH_MAX];
    u32  smooth_count;
    u32  smooth_next;
    bool paused;
} FrameTimer;

/* time_scale 1, max_step 0.1, smoothing off, fixed step off. NULL is ignored. */
void frame_timer_default_config(FrameTimerConfig *out);
/* False, leaving *t untouched, for NULL arguments or an invalid config.
 * Starts unpaused with now_us as the base time. */
bool frame_timer_init(FrameTimer *t, const FrameTimerConfig *config, u64 now_us);
/* False, keeping the old config, for NULL arguments or an invalid config.
 * A change of smooth_frames empties the smoothing window. */
bool frame_timer_set_config(FrameTimer *t, const FrameTimerConfig *config);
/* A NULL t writes the default config. */
void frame_timer_get_config(const FrameTimer *t, FrameTimerConfig *out);
void frame_timer_set_paused(FrameTimer *t, bool paused);
bool frame_timer_paused(const FrameTimer *t);
/* Zeroes sim_time, real_time and frame, empties the smoothing window and
 * takes now_us as the new base time. Config and pause state are kept. */
void frame_timer_reset(FrameTimer *t, u64 now_us);
/* A NULL t returns an all-zero sample. */
FrameTimerSample frame_timer_tick(FrameTimer *t, u64 now_us);

#ifdef __cplusplus
} /* extern "C" */
#endif
