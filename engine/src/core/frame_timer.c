#include <core/frame_timer.h>

#include <math.h>

static bool config_valid(const FrameTimerConfig *c)
{
    if (!isfinite(c->time_scale) || c->time_scale < 0.0 || c->time_scale > 64.0) return false;
    if (!isfinite(c->max_step) || c->max_step <= 0.0 || c->max_step > 1.0) return false;
    if (c->smooth_frames > FRAME_TIMER_SMOOTH_MAX) return false;
    if (c->fixed_step != 0.0 &&
        (!isfinite(c->fixed_step) || c->fixed_step <= 0.0 || c->fixed_step > 1.0)) {
        return false;
    }
    return true;
}

static void smooth_clear(FrameTimer *t)
{
    t->smooth_count = 0u;
    t->smooth_next = 0u;
}

void frame_timer_default_config(FrameTimerConfig *out)
{
    if (!out) return;
    out->time_scale = 1.0;
    out->max_step = 0.1;
    out->smooth_frames = 0u;
    out->fixed_step = 0.0;
}

bool frame_timer_init(FrameTimer *t, const FrameTimerConfig *config, u64 now_us)
{
    if (!t || !config || !config_valid(config)) return false;
    *t = (FrameTimer){0};
    t->config = *config;
    t->last_us = now_us;
    return true;
}

bool frame_timer_set_config(FrameTimer *t, const FrameTimerConfig *config)
{
    if (!t || !config || !config_valid(config)) return false;
    if (config->smooth_frames != t->config.smooth_frames) smooth_clear(t);
    t->config = *config;
    return true;
}

void frame_timer_get_config(const FrameTimer *t, FrameTimerConfig *out)
{
    if (!out) return;
    if (!t) {
        frame_timer_default_config(out);
        return;
    }
    *out = t->config;
}

void frame_timer_set_paused(FrameTimer *t, bool paused)
{
    if (t) t->paused = paused;
}

bool frame_timer_paused(const FrameTimer *t)
{
    return t ? t->paused : false;
}

void frame_timer_reset(FrameTimer *t, u64 now_us)
{
    if (!t) return;
    t->last_us = now_us;
    t->sim_time = 0.0;
    t->real_time = 0.0;
    t->frame = 0u;
    smooth_clear(t);
}

static f64 smooth_push(FrameTimer *t, f64 delta)
{
    u32 window = t->config.smooth_frames;
    f64 sum = 0.0;

    t->smooth[t->smooth_next] = delta;
    t->smooth_next = (t->smooth_next + 1u) % window;
    if (t->smooth_count < window) t->smooth_count++;
    for (u32 i = 0; i < t->smooth_count; i++) sum += t->smooth[i];
    return sum / (f64)t->smooth_count;
}

FrameTimerSample frame_timer_tick(FrameTimer *t, u64 now_us)
{
    FrameTimerSample s = {0};
    f64 base;

    if (!t) return s;
    s.real_delta = now_us >= t->last_us ? (f64)(now_us - t->last_us) / 1e6 : 0.0;
    t->last_us = now_us;
    s.ui_delta = s.real_delta < t->config.max_step ? s.real_delta : t->config.max_step;

    base = s.ui_delta;
    if (t->config.smooth_frames >= 2u) base = smooth_push(t, s.ui_delta);
    if (t->config.fixed_step > 0.0) base = t->config.fixed_step;
    s.sim_delta = t->paused ? 0.0 : base * t->config.time_scale;

    t->sim_time += s.sim_delta;
    t->real_time += s.real_delta;
    t->frame++;
    s.sim_time = t->sim_time;
    s.real_time = t->real_time;
    s.frame = t->frame;
    return s;
}
