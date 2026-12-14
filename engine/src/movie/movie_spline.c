#include "movie_spline.h"

#include <math.h>
#include <string.h>

/* Out-of-range types, the reference TSpline ORT_*. */
#define MOVIE_ORT_CYCLE 0x02
#define MOVIE_ORT_LOOP 0x03

/* The reference MIN_TIME_PRECISION (AnimSplineTrack.h). */
#define MOVIE_MIN_TIME_PRECISION 0.01f

static const f32 kOneThird = 1 / 3.0f;

static MovieVec2 v2(f32 x, f32 y) {
    MovieVec2 v = {x, y};
    return v;
}

static MovieVec2 v2_sub(MovieVec2 a, MovieVec2 b) { return v2(a.x - b.x, a.y - b.y); }
static MovieVec2 v2_add(MovieVec2 a, MovieVec2 b) { return v2(a.x + b.x, a.y + b.y); }
static MovieVec2 v2_scale(MovieVec2 a, f32 s) { return v2(a.x * s, a.y * s); }
static MovieVec2 v2_scale_l(f32 s, MovieVec2 a) { return v2(s * a.x, s * a.y); }

static i32 in_tangent(const MovieFloatTrack *t, u32 k) {
    return (t->keys[k].flags & MOVIE_SPLINE_TANGENT_IN_MASK) >> MOVIE_SPLINE_TANGENT_IN_SHIFT;
}

static i32 out_tangent(const MovieFloatTrack *t, u32 k) {
    return (t->keys[k].flags & MOVIE_SPLINE_TANGENT_OUT_MASK) >> MOVIE_SPLINE_TANGENT_OUT_SHIFT;
}

/* ConstrainOutTangentsOf / ConstrainInTangentsOf: keep the time curve
 * monotonic. */
static void constrain_out(MovieFloatTrack *t, u32 k) {
    if (k + 1u < t->key_count &&
        t->keys[k].dd.x > (t->keys[k + 1u].time - t->keys[k].time)) {
        t->keys[k].dd =
            v2_scale(t->keys[k].dd, (t->keys[k + 1u].time - t->keys[k].time) / t->keys[k].dd.x);
    }
}

static void constrain_in(MovieFloatTrack *t, u32 k) {
    if (k > 0u && t->keys[k].ds.x > (t->keys[k].time - t->keys[k - 1u].time)) {
        t->keys[k].ds =
            v2_scale(t->keys[k].ds, (t->keys[k].time - t->keys[k - 1u].time) / t->keys[k].ds.x);
    }
}

/* BezierSpline::comp_deriv followed by the TrackSplineInterpolator<Vec2>
 * override for zero tangents and the monotonic constraint. */
static void comp_deriv(MovieFloatTrack *t) {
    const u32 n = t->key_count;
    u32 last;
    t->modified = false;
    if (n <= 1u) return;
    last = n - 1u;
    if (in_tangent(t, 0u) != MOVIE_SPLINE_TANGENT_CUSTOM) t->keys[0].ds = v2(0.0f, 0.0f);
    if (out_tangent(t, 0u) != MOVIE_SPLINE_TANGENT_CUSTOM) {
        t->keys[0].dd = v2_scale_l(kOneThird, v2_sub(t->keys[1].value, t->keys[0].value));
    }
    if (in_tangent(t, last) != MOVIE_SPLINE_TANGENT_CUSTOM) {
        t->keys[last].ds =
            v2_scale_l(kOneThird, v2_sub(t->keys[last].value, t->keys[last - 1u].value));
    }
    if (out_tangent(t, last) != MOVIE_SPLINE_TANGENT_CUSTOM) t->keys[last].dd = v2(0.0f, 0.0f);
    for (u32 i = 1u; i < last; ++i) {
        MovieSplineKey *key = &t->keys[i];
        const MovieVec2 ds0 = key->ds;
        const MovieVec2 dd0 = key->dd;
        const f32 delta_time = t->keys[i + 1u].time - t->keys[i - 1u].time;
        if (delta_time <= 0.0f) {
            key->ds = v2(0.0f, 0.0f);
            key->dd = v2(0.0f, 0.0f);
        } else {
            const f32 k = (t->keys[i].time - t->keys[i - 1u].time) / delta_time;
            const MovieVec2 delta_value = v2_sub(t->keys[i + 1u].value, t->keys[i - 1u].value);
            key->ds = v2_scale(v2_scale_l(kOneThird, delta_value), k);
            key->dd = v2_scale(v2_scale_l(kOneThird, delta_value), 1 - k);
        }
        switch (in_tangent(t, i)) {
        case MOVIE_SPLINE_TANGENT_STEP:
        case MOVIE_SPLINE_TANGENT_ZERO:
            key->ds = v2(0.0f, 0.0f);
            break;
        case MOVIE_SPLINE_TANGENT_LINEAR:
            key->ds = v2_scale_l(kOneThird, v2_sub(t->keys[i].value, t->keys[i - 1u].value));
            break;
        case MOVIE_SPLINE_TANGENT_CUSTOM:
            key->ds = ds0;
            break;
        default:
            break;
        }
        switch (out_tangent(t, i)) {
        case MOVIE_SPLINE_TANGENT_STEP:
        case MOVIE_SPLINE_TANGENT_ZERO:
            key->dd = v2(0.0f, 0.0f);
            break;
        case MOVIE_SPLINE_TANGENT_LINEAR:
            key->dd = v2_scale_l(kOneThird, v2_sub(t->keys[i + 1u].value, t->keys[i].value));
            break;
        case MOVIE_SPLINE_TANGENT_CUSTOM:
            key->dd = dd0;
            break;
        default:
            break;
        }
    }

    if (out_tangent(t, 0u) == MOVIE_SPLINE_TANGENT_ZERO) {
        t->keys[0].dd.x = kOneThird * (t->keys[1].value.x - t->keys[0].value.x);
        t->keys[0].dd.y = 0;
    } else {
        constrain_out(t, 0u);
    }
    if (in_tangent(t, 0u) == MOVIE_SPLINE_TANGENT_ZERO) {
        t->keys[0].ds.x = kOneThird * (t->keys[1].value.x - t->keys[0].value.x);
        t->keys[0].ds.y = 0;
    } else {
        constrain_in(t, 0u);
    }
    if (in_tangent(t, last) == MOVIE_SPLINE_TANGENT_ZERO) {
        t->keys[last].ds.x = kOneThird * (t->keys[last].value.x - t->keys[last - 1u].value.x);
        t->keys[last].ds.y = 0;
    } else {
        constrain_in(t, last);
    }
    if (out_tangent(t, last) == MOVIE_SPLINE_TANGENT_ZERO) {
        t->keys[last].dd.x = kOneThird * (t->keys[last].value.x - t->keys[last - 1u].value.x);
        t->keys[last].dd.y = 0;
    } else {
        constrain_out(t, last);
    }
    for (u32 i = 1u; i < last; ++i) {
        MovieSplineKey *key = &t->keys[i];
        if (in_tangent(t, i) == MOVIE_SPLINE_TANGENT_ZERO) {
            key->ds.x = kOneThird * (t->keys[i].value.x - t->keys[i - 1u].value.x);
            key->ds.y = 0;
        } else {
            constrain_in(t, i);
        }
        if (out_tangent(t, i) == MOVIE_SPLINE_TANGENT_ZERO) {
            key->dd.x = kOneThird * (t->keys[i + 1u].value.x - t->keys[i].value.x);
            key->dd.y = 0;
        } else {
            constrain_out(t, i);
        }
    }
}

/* Stable insertion sort by time; the reference std::sort leaves equal times
 * in an unspecified order. */
static void sort_keys(MovieFloatTrack *t) {
    for (u32 i = 1u; i < t->key_count; ++i) {
        MovieSplineKey key = t->keys[i];
        u32 j = i;
        while (j > 0u && t->keys[j - 1u].time > key.time) {
            t->keys[j] = t->keys[j - 1u];
            --j;
        }
        t->keys[j] = key;
    }
}

static void update(MovieFloatTrack *t) {
    if (t->modified) {
        sort_keys(t);
        comp_deriv(t);
    }
}

/* The key before or equal to this time (TSpline::seek_key). */
static u32 seek_key(const MovieFloatTrack *t, f32 time) {
    u32 curr = 0u;
    while (curr + 1u < t->key_count && t->keys[curr + 1u].time <= time) ++curr;
    return curr;
}

static void adjust_time(const MovieFloatTrack *t, f32 *time) {
    if ((t->ort == MOVIE_ORT_CYCLE || t->ort == MOVIE_ORT_LOOP) && t->key_count > 0u) {
        const f32 end_time = t->keys[t->key_count - 1u].time;
        if (*time > end_time) *time = fmodf(*time, end_time);
    }
}

/* BezierSpline::interp_keys */
static MovieVec2 interp_keys(const MovieFloatTrack *t, u32 from, u32 to, f32 u) {
    if (out_tangent(t, from) == MOVIE_SPLINE_TANGENT_STEP) return t->keys[to].value;
    if (in_tangent(t, to) == MOVIE_SPLINE_TANGENT_STEP) return t->keys[from].value;
    {
        const f32 t2 = u * u;
        const f32 t3 = t2 * u;
        const f32 b0 = -t3 + 3 * t2 - 3 * u + 1;
        const f32 b1 = 3 * t3 - 6 * t2 + 3 * u;
        const f32 b2 = -3 * t3 + 3 * t2;
        const f32 b3 = t3;
        const MovieVec2 p0 = t->keys[from].value;
        const MovieVec2 p3 = t->keys[to].value;
        const MovieVec2 p1 = v2_add(p0, t->keys[from].dd);
        const MovieVec2 p2 = v2_sub(p3, t->keys[to].ds);
        return v2_add(v2_add(v2_add(v2_scale_l(b0, p0), v2_scale_l(b1, p1)), v2_scale_l(b2, p2)),
                      v2_scale_l(b3, p3));
    }
}

/* TSpline::interpolate: the raw (x, y) curve point at a spline time. */
static MovieVec2 interpolate(MovieFloatTrack *t, f32 time) {
    u32 curr;
    update(t);
    if (time < t->keys[0].time) return t->keys[0].value;
    adjust_time(t, &time);
    curr = seek_key(t, time);
    if (curr + 1u < t->key_count) {
        const f32 u = (time - t->keys[curr].time) / (t->keys[curr + 1u].time - t->keys[curr].time);
        return interp_keys(t, curr, curr + 1u, u);
    }
    return t->keys[t->key_count - 1u].value;
}

static f32 bezier_deriv(f32 p0, f32 p1, f32 p2, f32 p3, f32 u) {
    const f32 u2 = u * u;
    const f32 b0 = -3.0f * u2 + 6.0f * u - 3;
    const f32 b1 = 9.0f * u2 - 12.0f * u + 3;
    const f32 b2 = -9.0f * u2 + 6.0f * u;
    const f32 b3 = 3.0f * u2;
    return (b0 * p0) + (b1 * p1) + (b2 * p2) + (b3 * p3);
}

static f32 comp_time_deriv(const MovieFloatTrack *t, u32 from, u32 to, f32 u) {
    const f32 p0 = t->keys[from].value.x;
    const f32 p3 = t->keys[to].value.x;
    return bezier_deriv(p0, p0 + t->keys[from].dd.x, p3 - t->keys[to].ds.x, p3, u);
}

static f32 comp_value_deriv(const MovieFloatTrack *t, u32 from, u32 to, f32 u) {
    const f32 p0 = t->keys[from].value.y;
    const f32 p3 = t->keys[to].value.y;
    return bezier_deriv(p0, p0 + t->keys[from].dd.y, p3 - t->keys[to].ds.y, p3, u);
}

/* TrackSplineInterpolator<Vec2>::search_u: Newton's method for the u where
 * the time curve equals time; *out_value is the curve point there. */
static f32 search_u(MovieFloatTrack *t, f32 time, MovieVec2 *out_value) {
    const f32 epsilon = 0.001f;
    f32 time_to_check = time;
    f32 u = 0;
    int count = 0;
    const u32 curr = seek_key(t, time);
    const u32 next = curr + 1u < t->key_count ? curr + 1u : curr;
    if (time < t->keys[0].time) {
        time = t->keys[0].time;
    } else if (time > t->keys[t->key_count - 1u].time) {
        time = t->keys[t->key_count - 1u].time;
    }
    do {
        *out_value = interpolate(t, time_to_check);
        if (out_tangent(t, curr) == MOVIE_SPLINE_TANGENT_STEP ||
            in_tangent(t, next) == MOVIE_SPLINE_TANGENT_STEP) {
            break;
        }
        if (fabsf(out_value->x - time) < epsilon) break;
        {
            f32 time_delta = t->keys[next].time - t->keys[curr].time;
            f32 dt;
            if (time_delta == 0) time_delta = epsilon;
            u = (time_to_check - t->keys[curr].time) / time_delta;
            dt = comp_time_deriv(t, curr, next, u);
            u = u - (out_value->x - time) / (dt + epsilon);
            if (u < 0) {
                u = 0;
            } else if (u > 1) {
                u = 1;
            }
            time_to_check = u * (t->keys[next].time - t->keys[curr].time) + t->keys[curr].time;
        }
        ++count;
    } while (count < 10);
    return u;
}

static MovieVec2 interpolate_tangent(MovieFloatTrack *t, f32 time, f32 *u) {
    const u32 curr = seek_key(t, time);
    const u32 next = curr + 1u;
    MovieVec2 value;
    MovieVec2 tangent;
    *u = search_u(t, time, &value);
    tangent.x = comp_time_deriv(t, curr, next, *u);
    tangent.y = comp_value_deriv(t, curr, next, *u);
    tangent.x /= 3.0f;
    tangent.y /= 3.0f;
    return tangent;
}

/* TrackSplineInterpolator<Vec2>::InsertKey followed by the track's SetKey
 * of (time, value). */
static u32 insert_key(MovieFloatTrack *t, f32 time, f32 value) {
    MovieVec2 tangent = {0.0f, 0.0f};
    f32 u = 0;
    bool in_range = false;
    u32 index = t->key_count;
    MovieSplineKey key;
    if (t->key_count > 1u && t->keys[0].time <= time &&
        time <= t->keys[t->key_count - 1u].time) {
        tangent = interpolate_tangent(t, time, &u);
        in_range = true;
    }
    for (u32 i = 0u; i < t->key_count; ++i) {
        if (t->keys[i].time > time) {
            index = i;
            break;
        }
    }
    memset(&key, 0, sizeof(key));
    key.time = time;
    key.value = v2(time, value);
    memmove(&t->keys[index + 1u], &t->keys[index],
            (t->key_count - index) * sizeof(t->keys[0]));
    t->keys[index] = key;
    t->key_count++;
    t->modified = true;
    if (in_range) {
        t->keys[index].ds = v2_scale(tangent, u);
        t->keys[index].dd = v2_scale(tangent, 1 - u);
        constrain_in(t, index);
        constrain_out(t, index);
    } else if (index == 0u) {
        u = 0;
        if (t->key_count > 1u) {
            t->keys[0].dd.x = kOneThird * (t->keys[1].value.x - t->keys[0].value.x);
        } else {
            t->keys[0].dd.x = 1.0f;
        }
        t->keys[0].dd.y = 0;
        t->keys[0].ds.x = t->keys[0].dd.x;
        t->keys[0].ds.y = 0;
    } else {
        const u32 last = t->key_count - 1u;
        u = 1;
        t->keys[last].ds.x = kOneThird * (t->keys[last].value.x - t->keys[last - 1u].value.x);
        t->keys[last].ds.y = 0;
        t->keys[last].dd.x = t->keys[last].ds.x;
        t->keys[last].dd.y = 0;
    }
    t->keys[index].flags = MOVIE_SPLINE_TANGENT_UNIFIED;
    if (index >= 1u) {
        t->keys[index - 1u].dd = v2_scale(t->keys[index - 1u].dd, u);
        constrain_out(t, index - 1u);
    }
    if (index + 1u < t->key_count) {
        t->keys[index + 1u].ds = v2_scale(t->keys[index + 1u].ds, 1 - u);
        constrain_in(t, index + 1u);
    }
    return index;
}

void movie_float_track_init(MovieFloatTrack *track) {
    if (!track) return;
    memset(track, 0, sizeof(*track));
    track->modified = true;
}

void movie_float_track_set_flags(MovieFloatTrack *track, i32 flags) {
    if (!track) return;
    track->track_flags = flags;
    if (flags & MOVIE_TRACK_LOOP) {
        track->ort = MOVIE_ORT_LOOP;
    } else if (flags & MOVIE_TRACK_CYCLE) {
        track->ort = MOVIE_ORT_CYCLE;
    } else {
        track->ort = 0x01;
    }
}

bool movie_float_track_set_value(MovieFloatTrack *track, f32 time, f32 value, bool is_default) {
    if (!track || !isfinite(time) || !isfinite(value)) return false;
    if (is_default) {
        track->default_value = v2(time, value);
        return true;
    }
    for (u32 i = 0u; i < track->key_count; ++i) {
        if (fabsf(track->keys[i].time - time) < MOVIE_MIN_TIME_PRECISION) {
            track->keys[i].time = time;
            track->keys[i].value = v2(time, value);
            track->modified = true;
            return true;
        }
    }
    if (track->key_count >= MOVIE_SPLINE_MAX_KEYS) return false;
    /* CreateKey evaluates the track first, which brings its tangents up to
     * date before the insert reads them. */
    if (track->key_count > 0u) update(track);
    (void)insert_key(track, time, value);
    return true;
}

bool movie_float_track_get_value(MovieFloatTrack *track, f32 time, f32 *out_value) {
    MovieVec2 value;
    if (out_value) *out_value = 0.0f;
    if (!track || !out_value || !isfinite(time)) return false;
    if (track->key_count == 0u) {
        *out_value = track->default_value.y;
        return true;
    }
    /* The reference seeks the segment before Interpolate updates; the keys
     * here are always in time order, so updating first is the same. */
    update(track);
    adjust_time(track, &time);
    (void)search_u(track, time, &value);
    *out_value = value.y;
    return true;
}

bool movie_float_track_set_key_flags(MovieFloatTrack *track, u32 key, i32 flags) {
    if (!track || key >= track->key_count) return false;
    track->keys[key].flags = flags;
    return true;
}

u32 movie_float_track_key_count(const MovieFloatTrack *track) {
    return track ? track->key_count : 0u;
}

const MovieSplineKey *movie_float_track_key(const MovieFloatTrack *track, u32 key) {
    if (!track || key >= track->key_count) return NULL;
    return &track->keys[key];
}
