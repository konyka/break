#pragma once
#include <core/types.h>
#include <core/frame_timer.h>
#include <platform/platform.h>

#ifdef __cplusplus
extern "C" {
#endif


typedef struct Engine Engine;

typedef struct {
    void *context;
    bool (*poll)(void *context, Engine *engine);
} EngineHost;

typedef struct {
    u32       width;
    u32       height;
    const char *title;
    f64       target_fps;
    bool      hide_window_until_first_frame;
    bool      start_fullscreen;
    bool      undecorated;      /* windowed window without title bar */
    /* Mobile hosts retain the native objects; the engine only borrows them. */
    void      *native_window;
    void      *native_display;
    f32       native_content_scale; /* zero selects 1.0 */
    /* host and its context must outlive the engine. */
    const EngineHost *host;
} EngineConfig;

struct Engine {
    Platform *platform;
    f64       delta_time;       /* simulation delta from timer (default: clamped to 0.1 s, R147) */
    f64       raw_delta_time;   /* unclamped wall delta used for FPS statistics */
    u64       frame_count;
    f64       fps;
    f64       target_fps;
    u64       last_frame_us;
    f64       fps_accum;
    u64       fps_frames;
    const EngineHost *host;
    FrameTimer timer;           /* private; use the engine_*timer* functions */
    f64       ui_delta_time;    /* wall delta clamped to max_step; ignores pause and scale */
};

bool engine_init(Engine *e, const EngineConfig *cfg);
void engine_shutdown(Engine *e);
bool engine_frame(Engine *e);

/* Timer control. Call only after a successful engine_init: engine_init resets
 * the timer to frame_timer_default_config and unpauses it, discarding any
 * config set before it, and a zero-initialized Engine reads as an all-zero
 * (invalid) config. engine_set_timer_config returns false, keeping the old
 * config, for NULL arguments or an invalid config. A NULL engine reads as the
 * default config and as not paused. */
bool engine_set_timer_config(Engine *e, const FrameTimerConfig *config);
void engine_get_timer_config(const Engine *e, FrameTimerConfig *out);
void engine_set_paused(Engine *e, bool paused);
bool engine_paused(const Engine *e);

#ifdef __cplusplus
} /* extern "C" */
#endif
