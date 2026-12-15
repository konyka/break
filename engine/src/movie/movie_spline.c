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

bool movie_float_track_load_key(MovieFloatTrack *track, f32 time, MovieVec2 value, i32 flags,
                                MovieVec2 ds, MovieVec2 dd) {
    MovieSplineKey *key;
    if (!track || track->key_count >= MOVIE_SPLINE_MAX_KEYS || !isfinite(time) ||
        !isfinite(value.x) || !isfinite(value.y) || !isfinite(ds.x) || !isfinite(ds.y) ||
        !isfinite(dd.x) || !isfinite(dd.y)) {
        return false;
    }
    key = &track->keys[track->key_count++];
    key->time = time;
    key->flags = flags;
    key->value = value;
    key->ds = ds;
    key->dd = dd;
    track->modified = true;
    return true;
}

u32 movie_float_track_key_count(const MovieFloatTrack *track) {
    return track ? track->key_count : 0u;
}

const MovieSplineKey *movie_float_track_key(const MovieFloatTrack *track, u32 key) {
    if (!track || key >= track->key_count) return NULL;
    return &track->keys[key];
}

/* ---- TCB vector track (TCBSpline<Vec3>) ---- */

static MovieVec3 v3(f32 x, f32 y, f32 z) {
    MovieVec3 v = {x, y, z};
    return v;
}

static MovieVec3 v3_add(MovieVec3 a, MovieVec3 b) { return v3(a.x + b.x, a.y + b.y, a.z + b.z); }
static MovieVec3 v3_sub(MovieVec3 a, MovieVec3 b) { return v3(a.x - b.x, a.y - b.y, a.z - b.z); }
static MovieVec3 v3_scale(f32 s, MovieVec3 a) { return v3(s * a.x, s * a.y, s * a.z); }

static i32 tcb_in_tangent(const MovieVec3Track *t, u32 k) {
    return (t->keys[k].flags & MOVIE_SPLINE_TANGENT_IN_MASK) >> MOVIE_SPLINE_TANGENT_IN_SHIFT;
}

static i32 tcb_out_tangent(const MovieVec3Track *t, u32 k) {
    return (t->keys[k].flags & MOVIE_SPLINE_TANGENT_OUT_MASK) >> MOVIE_SPLINE_TANGENT_OUT_SHIFT;
}

static bool tcb_closed(const MovieVec3Track *t) { return t->ort == MOVIE_ORT_LOOP; }

/* TCBSpline::compMiddleDeriv */
static void tcb_middle_deriv(MovieVec3Track *t, u32 curr) {
    const u32 last = t->key_count - 1u;
    MovieTcbKey *k = &t->keys[curr];
    f32 ds_a = 0;
    f32 dd_a = 0;
    f32 ds_b, dd_b, a, b, cont1, cont2, c, sa, da;
    MovieVec3 ds0, dd0, qp, qn;
    if (curr == 0u || curr == last) {
        const f32 dts = (t->range_end - t->keys[last].time) + (t->keys[0].time - t->range_start);
        const f32 span = curr == 0u ? t->keys[1].time - t->keys[0].time
                                    : t->keys[last].time - t->keys[last - 1u].time;
        const f32 div = dts + span;
        if (div != 0.0f) {
            const f32 dt = 2.0f / div;
            ds_a = dt * dts;
            dd_a = dt * span;
        }
    } else {
        const f32 div = t->keys[curr + 1u].time - t->keys[curr - 1u].time;
        if (div != 0.f) {
            const f32 dt = 2.0f / div;
            ds_a = dt * (t->keys[curr].time - t->keys[curr - 1u].time);
            dd_a = dt * (t->keys[curr + 1u].time - t->keys[curr].time);
        }
    }
    ds0 = k->ds;
    dd0 = k->dd;
    c = (f32)fabs(k->cont);
    sa = ds_a + c * (1.0f - ds_a);
    da = dd_a + c * (1.0f - dd_a);
    a = 0.5f * (1.0f - k->tens) * (1.0f + k->bias);
    b = 0.5f * (1.0f - k->tens) * (1.0f - k->bias);
    cont1 = (1.0f - k->cont);
    cont2 = (1.0f + k->cont);
    ds_a = sa * a * cont1;
    ds_b = sa * b * cont2;
    dd_a = da * a * cont2;
    dd_b = da * b * cont1;
    qp = curr > 0u ? t->keys[curr - 1u].value : t->keys[last].value;
    qn = curr < last ? t->keys[curr + 1u].value : t->keys[0].value;
    k->ds = v3_add(v3_scale(ds_a, v3_sub(k->value, qp)), v3_scale(ds_b, v3_sub(qn, k->value)));
    k->dd = v3_add(v3_scale(dd_a, v3_sub(k->value, qp)), v3_scale(dd_b, v3_sub(qn, k->value)));
    switch (tcb_in_tangent(t, curr)) {
    case MOVIE_SPLINE_TANGENT_STEP:
    case MOVIE_SPLINE_TANGENT_ZERO:
        k->ds = v3(0.0f, 0.0f, 0.0f);
        break;
    case MOVIE_SPLINE_TANGENT_LINEAR:
        k->ds = v3_sub(k->value, qp);
        break;
    case MOVIE_SPLINE_TANGENT_CUSTOM:
        k->ds = ds0;
        break;
    default:
        break;
    }
    switch (tcb_out_tangent(t, curr)) {
    case MOVIE_SPLINE_TANGENT_STEP:
    case MOVIE_SPLINE_TANGENT_ZERO:
        k->dd = v3(0.0f, 0.0f, 0.0f);
        break;
    case MOVIE_SPLINE_TANGENT_LINEAR:
        k->dd = v3_sub(qn, k->value);
        break;
    case MOVIE_SPLINE_TANGENT_CUSTOM:
        k->dd = dd0;
        break;
    default:
        break;
    }
}

/* TCBSpline::compFirstDeriv */
static void tcb_first_deriv(MovieVec3Track *t) {
    MovieTcbKey *k = &t->keys[0];
    if (tcb_in_tangent(t, 0u) != MOVIE_SPLINE_TANGENT_CUSTOM) k->ds = v3(0.0f, 0.0f, 0.0f);
    if (tcb_out_tangent(t, 0u) != MOVIE_SPLINE_TANGENT_CUSTOM) {
        k->dd = v3_scale(0.5f * (1.0f - k->tens),
                         v3_scale(3.0f, v3_sub(v3_sub(t->keys[1].value, k->value), t->keys[1].ds)));
    }
}

/* TCBSpline::compLastDeriv */
static void tcb_last_deriv(MovieVec3Track *t) {
    const u32 last = t->key_count - 1u;
    MovieTcbKey *k = &t->keys[last];
    if (tcb_in_tangent(t, last) != MOVIE_SPLINE_TANGENT_CUSTOM) {
        k->ds = v3_scale(-0.5f * (1.0f - k->tens),
                         v3_scale(3.0f, v3_add(v3_sub(t->keys[last - 1u].value, k->value),
                                               t->keys[last - 1u].dd)));
    }
    if (tcb_out_tangent(t, last) != MOVIE_SPLINE_TANGENT_CUSTOM) k->dd = v3(0.0f, 0.0f, 0.0f);
}

/* TCBSpline::comp2KeyDeriv */
static void tcb_two_key_deriv(MovieVec3Track *t) {
    MovieTcbKey *k1 = &t->keys[0];
    MovieTcbKey *k2 = &t->keys[1];
    const MovieVec3 val = v3_sub(t->keys[1].value, t->keys[0].value);
    if (tcb_in_tangent(t, 0u) != MOVIE_SPLINE_TANGENT_CUSTOM) k1->ds = v3(0.0f, 0.0f, 0.0f);
    if (tcb_out_tangent(t, 0u) != MOVIE_SPLINE_TANGENT_CUSTOM) k1->dd = v3_scale(1.0f - k1->tens, val);
    if (tcb_in_tangent(t, 1u) != MOVIE_SPLINE_TANGENT_CUSTOM) k2->ds = v3_scale(1.0f - k2->tens, val);
    if (tcb_out_tangent(t, 1u) != MOVIE_SPLINE_TANGENT_CUSTOM) k2->dd = v3(0.0f, 0.0f, 0.0f);
}

/* TCBSpline::comp_deriv */
static void tcb_comp_deriv(MovieVec3Track *t) {
    if (t->key_count > 1u) {
        if (t->key_count == 2u && !tcb_closed(t)) {
            tcb_two_key_deriv(t);
        } else if (tcb_closed(t)) {
            for (u32 i = 0u; i < t->key_count; ++i) tcb_middle_deriv(t, i);
        } else {
            for (u32 i = 1u; i + 1u < t->key_count; ++i) tcb_middle_deriv(t, i);
            tcb_first_deriv(t);
            tcb_last_deriv(t);
        }
    }
    t->modified = false;
}

static void tcb_update(MovieVec3Track *t) {
    if (!t->modified) return;
    for (u32 i = 1u; i < t->key_count; ++i) {
        MovieTcbKey key = t->keys[i];
        u32 j = i;
        while (j > 0u && t->keys[j - 1u].time > key.time) {
            t->keys[j] = t->keys[j - 1u];
            --j;
        }
        t->keys[j] = key;
    }
    tcb_comp_deriv(t);
}

/* TCBSpline::calc_ease */
static f32 tcb_calc_ease(f32 t, f32 a, f32 b) {
    f32 k;
    const f32 s = a + b;
    if (t == 0.0f || t == 1.0f) return t;
    if (s == 0.0f) return t;
    if (s > 1.0f) {
        k = 1.0f / s;
        a *= k;
        b *= k;
    }
    k = 1.0f / (2.0f - a - b);
    if (t < a) return ((k / a) * t * t);
    if (t < 1.0f - b) return (k * (2.0f * t - a));
    t = 1.0f - t;
    return (1.0f - (k / b) * t * t);
}

/* TCBSpline::interp_keys with the Hermite basis */
static MovieVec3 tcb_interp_keys(const MovieVec3Track *t, u32 from, u32 to, f32 u) {
    f32 t2, t3, t3_2, t2_3, t3_t2;
    if (tcb_out_tangent(t, from) == MOVIE_SPLINE_TANGENT_STEP) return t->keys[to].value;
    if (tcb_in_tangent(t, to) == MOVIE_SPLINE_TANGENT_STEP) return t->keys[from].value;
    u = tcb_calc_ease(u, t->keys[from].easefrom, t->keys[to].easeto);
    t2 = u * u;
    t3 = t2 * u;
    t3_2 = t3 + t3;
    t2_3 = 3 * t2;
    t3_t2 = t3 - t2;
    return v3_add(v3_add(v3_add(v3_scale(t3_2 - t2_3 + 1, t->keys[from].value),
                                v3_scale(-t3_2 + t2_3, t->keys[to].value)),
                         v3_scale(t3_t2 - t2 + u, t->keys[from].dd)),
                  v3_scale(t3_t2, t->keys[to].ds));
}

void movie_vec3_track_init(MovieVec3Track *track) {
    if (!track) return;
    memset(track, 0, sizeof(*track));
    track->modified = true;
}

void movie_vec3_track_set_flags(MovieVec3Track *track, i32 flags) {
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

void movie_vec3_track_set_range(MovieVec3Track *track, f32 start, f32 end) {
    if (!track) return;
    track->range_start = start;
    track->range_end = end;
}

static bool v3_finite(MovieVec3 v) { return isfinite(v.x) && isfinite(v.y) && isfinite(v.z); }

bool movie_vec3_track_set_value(MovieVec3Track *track, f32 time, MovieVec3 value,
                                const MovieTcbControls *controls, bool is_default) {
    static const MovieTcbControls zero_controls = {0};
    const MovieTcbControls *c = controls ? controls : &zero_controls;
    u32 index = 0u;
    bool found = false;
    if (!track || !isfinite(time) || !v3_finite(value) || !isfinite(c->tens) ||
        !isfinite(c->cont) || !isfinite(c->bias) || !isfinite(c->easeto) ||
        !isfinite(c->easefrom)) {
        return false;
    }
    if (is_default) {
        track->default_value = value;
        return true;
    }
    for (u32 i = 0u; i < track->key_count; ++i) {
        if (fabsf(track->keys[i].time - time) < MOVIE_MIN_TIME_PRECISION) {
            index = i;
            found = true;
            break;
        }
    }
    if (!found) {
        /* TSpline::insert_key: before the first later key, zero tangents and
         * flags. */
        if (track->key_count >= MOVIE_SPLINE_MAX_KEYS) return false;
        index = track->key_count;
        for (u32 i = 0u; i < track->key_count; ++i) {
            if (track->keys[i].time > time) {
                index = i;
                break;
            }
        }
        memmove(&track->keys[index + 1u], &track->keys[index],
                (track->key_count - index) * sizeof(track->keys[0]));
        memset(&track->keys[index], 0, sizeof(track->keys[0]));
        track->key_count++;
    }
    track->keys[index].time = time;
    track->keys[index].value = value;
    track->keys[index].tens = c->tens;
    track->keys[index].cont = c->cont;
    track->keys[index].bias = c->bias;
    track->keys[index].easeto = c->easeto;
    track->keys[index].easefrom = c->easefrom;
    track->modified = true;
    return true;
}

bool movie_vec3_track_get_value(MovieVec3Track *track, f32 time, MovieVec3 *out_value) {
    u32 curr;
    if (out_value) *out_value = v3(0.0f, 0.0f, 0.0f);
    if (!track || !out_value || !isfinite(time)) return false;
    if (track->key_count == 0u) {
        *out_value = track->default_value;
        return true;
    }
    tcb_update(track);
    if (time < track->keys[0].time) {
        *out_value = track->keys[0].value;
        return true;
    }
    if ((track->ort == MOVIE_ORT_CYCLE || track->ort == MOVIE_ORT_LOOP)) {
        const f32 end_time = track->keys[track->key_count - 1u].time;
        if (time > end_time) time = fmodf(time, end_time);
    }
    curr = 0u;
    while (curr + 1u < track->key_count && track->keys[curr + 1u].time <= time) ++curr;
    if (curr + 1u < track->key_count) {
        const f32 u = (time - track->keys[curr].time) /
                      (track->keys[curr + 1u].time - track->keys[curr].time);
        *out_value = tcb_interp_keys(track, curr, curr + 1u, u);
    } else {
        *out_value = track->keys[track->key_count - 1u].value;
    }
    return true;
}

bool movie_vec3_track_set_key_flags(MovieVec3Track *track, u32 key, i32 flags) {
    if (!track || key >= track->key_count) return false;
    track->keys[key].flags = flags;
    return true;
}

u32 movie_vec3_track_key_count(const MovieVec3Track *track) {
    return track ? track->key_count : 0u;
}

const MovieTcbKey *movie_vec3_track_key(const MovieVec3Track *track, u32 key) {
    if (!track || key >= track->key_count) return NULL;
    return &track->keys[key];
}

/* ---- TCB rotation track (TCBQuatSpline) ---- */

static MovieQuat q4(f32 w, f32 x, f32 y, f32 z) {
    MovieQuat q = {w, x, y, z};
    return q;
}

static MovieQuat q_identity(void) { return q4(1.0f, 0.0f, 0.0f, 0.0f); }

static f32 q_dot(MovieQuat a, MovieQuat b) { return a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z; }

static MovieQuat q_neg(MovieQuat a) { return q4(-a.w, -a.x, -a.y, -a.z); }

static MovieQuat q_conj(MovieQuat a) { return q4(a.w, -a.x, -a.y, -a.z); }

/* The reference operator *: q * p. */
static MovieQuat q_mul(MovieQuat q, MovieQuat p) {
    return q4(q.w * p.w - (q.x * p.x + q.y * p.y + q.z * p.z),
              q.y * p.z - q.z * p.y + q.w * p.x + q.x * p.w,
              q.z * p.x - q.x * p.z + q.w * p.y + q.y * p.w,
              q.x * p.y - q.y * p.x + q.w * p.z + q.z * p.w);
}

static MovieQuat q_normalize(MovieQuat q) {
    const f32 d = 1.0f / sqrtf(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    return q4(q.w * d, q.x * d, q.y * d, q.z * d);
}

static MovieQuat q_normalize_safe(MovieQuat q) {
    f32 d = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (d > 1e-8f) {
        d = 1.0f / sqrtf(d);
        return q4(q.w * d, q.x * d, q.y * d, q.z * d);
    }
    return q_identity();
}

/* The reference log: the imaginary part of the logarithm. */
static MovieVec3 q_log(MovieQuat q) {
    const f32 lensqr = q.x * q.x + q.y * q.y + q.z * q.z;
    if (lensqr > 0.0f) {
        const f32 len = sqrtf(lensqr);
        const f32 angle = atan2f(len, q.w) / len;
        return v3(q.x * angle, q.y * angle, q.z * angle);
    }
    return v3(0.0f, 0.0f, 0.0f);
}

static MovieQuat q_exp(MovieVec3 v) {
    const f32 lensqr = v.x * v.x + v.y * v.y + v.z * v.z;
    if (lensqr > 0.0f) {
        const f32 len = sqrtf(lensqr);
        const f32 s = sinf(len) / len;
        return q4(cosf(len), v.x * s, v.y * s, v.z * s);
    }
    return q_identity();
}

/* LnDif(q1, q2) = (0, log(q2 / q1)), with q2 / q1 = !q1 * q2. */
static MovieVec3 q_ln_dif(MovieQuat q1, MovieQuat q2) { return q_log(q_mul(q_conj(q1), q2)); }

static MovieQuat q_nlerp(MovieQuat p, MovieQuat q, f32 t) {
    MovieQuat r;
    if (q_dot(p, q) < 0) q = q_neg(q);
    r = q4(p.w + ((q.w - p.w) * t), p.x + (q.x - p.x) * t, p.y + (q.y - p.y) * t,
           p.z + (q.z - p.z) * t);
    return q_normalize(r);
}

/* Quat::SetSlerp */
static MovieQuat q_slerp(MovieQuat p, MovieQuat q, f32 t) {
    MovieQuat q2;
    f32 cosine = q_dot(p, q);
    f32 sine, s, c;
    if (cosine < 0.0f) {
        cosine = -cosine;
        q = q_neg(q);
    }
    if (cosine > 0.9999f) return q_nlerp(p, q, t);
    q2 = q4(q.w - p.w * cosine, q.x - p.x * cosine, q.y - p.y * cosine, q.z - p.z * cosine);
    sine = sqrtf(q_dot(q2, q2));
    s = sinf(atan2f(sine, cosine) * t);
    c = cosf(atan2f(sine, cosine) * t);
    return q4(p.w * c + q2.w * s / sine, p.x * c + q2.x * s / sine, p.y * c + q2.y * s / sine,
              p.z * c + q2.z * s / sine);
}

/* Quat::CreateSquad */
static MovieQuat q_squad(MovieQuat p, MovieQuat a, MovieQuat b, MovieQuat q, f32 t) {
    const f32 k = 2.0f * (1.0f - t) * t;
    return q_slerp(q_slerp(p, q, t), q_slerp(a, b, t), k);
}

/* TCBQuatSpline::compKeyDeriv */
static void quat_key_deriv(MovieQuatTrack *t, u32 curr) {
    const u32 last = t->key_count - 1u;
    const bool closed = t->ort == MOVIE_ORT_LOOP;
    MovieQuatKey *k = &t->keys[curr];
    MovieVec3 qm = {0.0f, 0.0f, 0.0f};
    MovieVec3 qp = {0.0f, 0.0f, 0.0f};
    MovieVec3 va, vb;
    f32 fp = 1.0f;
    f32 fn = 1.0f;
    const f32 c = (f32)fabs(k->cont);
    f32 tm, cm, cp, bm, bp, tmcm, tmcp, ksm, ksp, kdm, kdp;
    if (curr > 0u || closed) {
        const u32 prev = curr != 0u ? curr - 1u : last;
        MovieQuat m = t->keys[prev].value;
        if (q_dot(m, t->keys[curr].value) < 0.0f) m = q_neg(m);
        qm = q_ln_dif(q_normalize_safe(m), q_normalize_safe(t->keys[curr].value));
    }
    if (curr < last || closed) {
        const u32 next = curr != last ? curr + 1u : 0u;
        MovieQuat qnext = t->keys[next].value;
        if (q_dot(qnext, t->keys[curr].value) < 0.0f) qnext = q_neg(qnext);
        qp = q_ln_dif(q_normalize_safe(t->keys[curr].value), q_normalize_safe(qnext));
    }
    if (curr == 0u && !closed) qm = qp;
    if (curr == last && !closed) qp = qm;
    if ((curr > 0u && curr < last) || closed) {
        if (curr == 0u || curr == last) {
            const f32 dts =
                (t->range_end - t->keys[last].time) + (t->keys[0].time - t->range_start);
            const f32 span = curr == 0u ? t->keys[1].time - t->keys[0].time
                                        : t->keys[last].time - t->keys[last - 1u].time;
            const f32 div = dts + span;
            if (div != 0.0f) {
                const f32 dt = 2.0f / div;
                fp = dt * dts;
                fn = dt * span;
            }
        } else {
            const f32 div = (t->keys[curr + 1u].time - t->keys[curr - 1u].time);
            if (div != 0.0f) {
                const f32 dt = 2.0f / div;
                fp = dt * (t->keys[curr].time - t->keys[curr - 1u].time);
                fn = dt * (t->keys[curr + 1u].time - t->keys[curr].time);
            }
        }
        fp += c - c * fp;
        fn += c - c * fn;
    }
    cm = 1.0f - k->cont;
    tm = 0.5f * (1.0f - k->tens);
    cp = 2.0f - cm;
    bm = 1.0f - k->bias;
    bp = 2.0f - bm;
    tmcm = tm * cm;
    tmcp = tm * cp;
    ksm = 1.0f - tmcm * bp * fp;
    ksp = -tmcp * bm * fp;
    kdm = tmcp * bp * fn;
    kdp = tmcm * bm * fn - 1.0f;
    /* 0.5 * AddQuat(kdm * qm, kdp * qp); qm and qp have w = 0. */
    va = v3_scale(0.5f, v3_add(v3_scale(kdm, qm), v3_scale(kdp, qp)));
    vb = v3_scale(0.5f, v3_add(v3_scale(ksm, qm), v3_scale(ksp, qp)));
    k->ds = q_mul(k->value, q_exp(vb));
    k->dd = q_mul(k->value, q_exp(va));
}

static void quat_update(MovieQuatTrack *t) {
    if (!t->modified) return;
    for (u32 i = 1u; i < t->key_count; ++i) {
        MovieQuatKey key = t->keys[i];
        u32 j = i;
        while (j > 0u && t->keys[j - 1u].time > key.time) {
            t->keys[j] = t->keys[j - 1u];
            --j;
        }
        t->keys[j] = key;
    }
    if (t->key_count > 1u) {
        for (u32 i = 0u; i < t->key_count; ++i) quat_key_deriv(t, i);
    }
    t->modified = false;
}

void movie_quat_track_init(MovieQuatTrack *track) {
    if (!track) return;
    memset(track, 0, sizeof(*track));
    track->modified = true;
    track->default_value = q_identity();
}

void movie_quat_track_set_flags(MovieQuatTrack *track, i32 flags) {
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

void movie_quat_track_set_range(MovieQuatTrack *track, f32 start, f32 end) {
    if (!track) return;
    track->range_start = start;
    track->range_end = end;
}

static bool q_finite(MovieQuat q) {
    return isfinite(q.w) && isfinite(q.x) && isfinite(q.y) && isfinite(q.z);
}

bool movie_quat_track_set_value(MovieQuatTrack *track, f32 time, MovieQuat value,
                                const MovieTcbControls *controls, bool is_default) {
    static const MovieTcbControls zero_controls = {0};
    const MovieTcbControls *c = controls ? controls : &zero_controls;
    u32 index = 0u;
    bool found = false;
    if (!track || !isfinite(time) || !q_finite(value) || !isfinite(c->tens) ||
        !isfinite(c->cont) || !isfinite(c->bias) || !isfinite(c->easeto) ||
        !isfinite(c->easefrom)) {
        return false;
    }
    if (is_default) {
        track->default_value = value;
        return true;
    }
    for (u32 i = 0u; i < track->key_count; ++i) {
        if (fabsf(track->keys[i].time - time) < MOVIE_MIN_TIME_PRECISION) {
            index = i;
            found = true;
            break;
        }
    }
    if (!found) {
        if (track->key_count >= MOVIE_SPLINE_MAX_KEYS) return false;
        index = track->key_count;
        for (u32 i = 0u; i < track->key_count; ++i) {
            if (track->keys[i].time > time) {
                index = i;
                break;
            }
        }
        memmove(&track->keys[index + 1u], &track->keys[index],
                (track->key_count - index) * sizeof(track->keys[0]));
        memset(&track->keys[index], 0, sizeof(track->keys[0]));
        /* TSpline::insert_key zeroes the tangents; Zero(Quat) is identity. */
        track->keys[index].ds = q_identity();
        track->keys[index].dd = q_identity();
        track->key_count++;
    }
    track->keys[index].time = time;
    track->keys[index].value = value;
    track->keys[index].tens = c->tens;
    track->keys[index].cont = c->cont;
    track->keys[index].bias = c->bias;
    track->keys[index].easeto = c->easeto;
    track->keys[index].easefrom = c->easefrom;
    track->modified = true;
    return true;
}

bool movie_quat_track_get_value(MovieQuatTrack *track, f32 time, MovieQuat *out_value) {
    u32 curr;
    if (out_value) *out_value = q_identity();
    if (!track || !out_value || !isfinite(time)) return false;
    if (track->key_count == 0u) {
        *out_value = track->default_value;
        return true;
    }
    quat_update(track);
    if (time < track->keys[0].time) {
        *out_value = track->keys[0].value;
        return true;
    }
    if (track->ort == MOVIE_ORT_CYCLE || track->ort == MOVIE_ORT_LOOP) {
        const f32 end_time = track->keys[track->key_count - 1u].time;
        if (time > end_time) time = fmodf(time, end_time);
    }
    curr = 0u;
    while (curr + 1u < track->key_count && track->keys[curr + 1u].time <= time) ++curr;
    if (curr + 1u < track->key_count) {
        const MovieQuatKey *from = &track->keys[curr];
        const MovieQuatKey *to = &track->keys[curr + 1u];
        f32 u = (time - from->time) / (to->time - from->time);
        u = tcb_calc_ease(u, from->easefrom, to->easeto);
        *out_value = q_normalize(q_squad(from->value, from->dd, to->ds, to->value, u));
    } else {
        *out_value = track->keys[track->key_count - 1u].value;
    }
    return true;
}

u32 movie_quat_track_key_count(const MovieQuatTrack *track) {
    return track ? track->key_count : 0u;
}

const MovieQuatKey *movie_quat_track_key(const MovieQuatTrack *track, u32 key) {
    if (!track || key >= track->key_count) return NULL;
    return &track->keys[key];
}


/* ---- Legacy angle-axis rotation track (TCBAngleAxisSpline) ---- */

MovieQuat movie_quat_squad_rev(f32 angle, MovieVec3 axis, MovieQuat p, MovieQuat a, MovieQuat b,
                               MovieQuat q, f32 t) {
    const f32 pi = 3.14159265358979323846f;
    f32 omega = 0.5f * angle;
    f32 nrevs = 0.0f;
    f32 s, v;
    MovieQuat pp, r;
    if (omega < pi - 0.00001f) return q_squad(p, a, b, q, t);
    while (omega > pi - 0.00001f) {
        omega -= pi;
        nrevs += 1.0f;
    }
    if (omega < 0.0f) omega = 0.0f;
    s = t * angle / pi;
    if (s < 1.0f) {
        pp = q_mul(p, q4(0.0f, axis.x, axis.y, axis.z));
        r = q_squad(p, a, pp, pp, s);
    } else {
        v = s + 1.0f - 2.0f * (nrevs + omega / pi);
        if (v <= 0.0f) {
            while (s >= 2.0f) s -= 2.0f;
            pp = q_mul(p, q4(0.0f, axis.x, axis.y, axis.z));
            r = q_slerp(p, pp, s);
        } else {
            const MovieQuat qq = q_neg(q_mul(q, q4(0.0f, axis.x, axis.y, axis.z)));
            r = q_squad(qq, qq, b, q, v);
        }
    }
    return r;
}

static MovieQuat q_rotation_aa(f32 angle, MovieVec3 axis) {
    return q4(cosf(angle * 0.5f), axis.x * sinf(angle * 0.5f),
              axis.y * sinf(angle * 0.5f), axis.z * sinf(angle * 0.5f));
}

/* TCBAngleAxisSpline::compKeyDeriv, including its over-2pi previous term. */
static void angle_axis_key_deriv(MovieAngleAxisTrack *t, u32 curr) {
    const u32 last = t->key_count - 1u;
    const bool closed = t->ort == MOVIE_ORT_LOOP;
    MovieAngleAxisKey *k = &t->keys[curr];
    MovieVec3 qm = {0.0f, 0.0f, 0.0f};
    MovieVec3 qp = {0.0f, 0.0f, 0.0f};
    MovieVec3 va, vb;
    f32 fp = 1.0f;
    f32 fn = 1.0f;
    const f32 c = (f32)fabs(k->cont);
    f32 tm, cm, cp, bm, bp, tmcm, tmcp, ksm, ksp, kdm, kdp;
    const f32 pi = 3.14159265358979323846f;
    if (curr > 0u || closed) {
        const u32 prev = curr != 0u ? curr - 1u : last;
        if (k->angle > 2.0f * pi) {
            qm = v3_scale(pi * 0.5f, k->axis);
        } else {
            MovieQuat m = t->keys[prev].value;
            if (q_dot(m, k->value) < 0.0f) m = q_neg(m);
            qm = q_ln_dif(q_normalize_safe(m), q_normalize_safe(k->value));
        }
    }
    if (curr < last || closed) {
        const u32 next = curr != last ? curr + 1u : 0u;
        MovieQuat qnext = t->keys[next].value;
        if (q_dot(qnext, k->value) < 0.0f) qnext = q_neg(qnext);
        qp = q_ln_dif(q_normalize_safe(k->value), q_normalize_safe(qnext));
    }
    if (curr == 0u && !closed) qm = qp;
    if (curr == last && !closed) qp = qm;
    if ((curr > 0u && curr < last) || closed) {
        if (curr == 0u || curr == last) {
            const f32 dts =
                (t->range_end - t->keys[last].time) + (t->keys[0].time - t->range_start);
            const f32 span = curr == 0u ? t->keys[1].time - t->keys[0].time
                                        : t->keys[last].time - t->keys[last - 1u].time;
            const f32 div = dts + span;
            if (div != 0.0f) {
                const f32 dt = 2.0f / div;
                fp = dt * dts;
                fn = dt * span;
            }
        } else {
            const f32 div = (t->keys[curr + 1u].time - t->keys[curr - 1u].time);
            if (div != 0.0f) {
                const f32 dt = 2.0f / div;
                fp = dt * (t->keys[curr].time - t->keys[curr - 1u].time);
                fn = dt * (t->keys[curr + 1u].time - t->keys[curr].time);
            }
        }
        fp += c - c * fp;
        fn += c - c * fn;
    }
    cm = 1.0f - k->cont;
    tm = 0.5f * (1.0f - k->tens);
    cp = 2.0f - cm;
    bm = 1.0f - k->bias;
    bp = 2.0f - bm;
    tmcm = tm * cm;
    tmcp = tm * cp;
    ksm = 1.0f - tmcm * bp * fp;
    ksp = -tmcp * bm * fp;
    kdm = tmcp * bp * fn;
    kdp = tmcm * bm * fn - 1.0f;
    va = v3_scale(0.5f, v3_add(v3_scale(kdm, qm), v3_scale(kdp, qp)));
    vb = v3_scale(0.5f, v3_add(v3_scale(ksm, qm), v3_scale(ksp, qp)));
    k->ds = q_mul(k->value, q_exp(vb));
    k->dd = q_mul(k->value, q_exp(va));
}

static void angle_axis_update(MovieAngleAxisTrack *t) {
    MovieQuat last = q_identity();
    if (!t->modified) return;
    for (u32 i = 1u; i < t->key_count; ++i) {
        MovieAngleAxisKey key = t->keys[i];
        u32 j = i;
        while (j > 0u && t->keys[j - 1u].time > key.time) {
            t->keys[j] = t->keys[j - 1u];
            --j;
        }
        t->keys[j] = key;
    }
    for (u32 i = 0u; i < t->key_count; ++i) {
        const MovieQuat relative = q_normalize_safe(q_rotation_aa(t->keys[i].angle, t->keys[i].axis));
        last = q_mul(last, relative);
        t->keys[i].value = last;
    }
    if (t->key_count > 1u) {
        for (u32 i = 0u; i < t->key_count; ++i) angle_axis_key_deriv(t, i);
    }
    t->modified = false;
}

void movie_angle_axis_track_init(MovieAngleAxisTrack *track) {
    if (!track) return;
    memset(track, 0, sizeof(*track));
    track->modified = true;
    track->default_value = q_identity();
}

void movie_angle_axis_track_set_flags(MovieAngleAxisTrack *track, i32 flags) {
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

void movie_angle_axis_track_set_range(MovieAngleAxisTrack *track, f32 start, f32 end) {
    if (!track) return;
    track->range_start = start;
    track->range_end = end;
}

bool movie_angle_axis_track_set_value(MovieAngleAxisTrack *track, f32 time, f32 angle,
                                      MovieVec3 axis, const MovieTcbControls *controls,
                                      bool is_default) {
    static const MovieTcbControls zero_controls = {0};
    const MovieTcbControls *c = controls ? controls : &zero_controls;
    u32 index = 0u;
    bool found = false;
    if (!track || !isfinite(time) || !isfinite(angle) || !v3_finite(axis) ||
        !isfinite(c->tens) || !isfinite(c->cont) || !isfinite(c->bias) ||
        !isfinite(c->easeto) || !isfinite(c->easefrom)) {
        return false;
    }
    if (is_default) {
        track->default_value = q_normalize_safe(q_rotation_aa(angle, axis));
        return true;
    }
    for (u32 i = 0u; i < track->key_count; ++i) {
        if (fabsf(track->keys[i].time - time) < MOVIE_MIN_TIME_PRECISION) {
            index = i;
            found = true;
            break;
        }
    }
    if (!found) {
        if (track->key_count >= MOVIE_SPLINE_MAX_KEYS) return false;
        index = track->key_count;
        for (u32 i = 0u; i < track->key_count; ++i) {
            if (track->keys[i].time > time) {
                index = i;
                break;
            }
        }
        memmove(&track->keys[index + 1u], &track->keys[index],
                (track->key_count - index) * sizeof(track->keys[0]));
        memset(&track->keys[index], 0, sizeof(track->keys[0]));
        track->keys[index].ds = q_identity();
        track->keys[index].dd = q_identity();
        track->key_count++;
    }
    track->keys[index].time = time;
    track->keys[index].angle = angle;
    track->keys[index].axis = axis;
    track->keys[index].tens = c->tens;
    track->keys[index].cont = c->cont;
    track->keys[index].bias = c->bias;
    track->keys[index].easeto = c->easeto;
    track->keys[index].easefrom = c->easefrom;
    track->modified = true;
    return true;
}

bool movie_angle_axis_track_get_value(MovieAngleAxisTrack *track, f32 time, MovieQuat *out_value) {
    u32 curr;
    if (out_value) *out_value = q_identity();
    if (!track || !out_value || !isfinite(time)) return false;
    if (track->key_count == 0u) {
        *out_value = track->default_value;
        return true;
    }
    angle_axis_update(track);
    if (time < track->keys[0].time) {
        *out_value = track->keys[0].value;
        return true;
    }
    if (track->ort == MOVIE_ORT_CYCLE || track->ort == MOVIE_ORT_LOOP) {
        const f32 end_time = track->keys[track->key_count - 1u].time;
        if (time > end_time) time = fmodf(time, end_time);
    }
    curr = 0u;
    while (curr + 1u < track->key_count && track->keys[curr + 1u].time <= time) ++curr;
    if (curr + 1u < track->key_count) {
        const MovieAngleAxisKey *from = &track->keys[curr];
        const MovieAngleAxisKey *to = &track->keys[curr + 1u];
        f32 u = (time - from->time) / (to->time - from->time);
        u = tcb_calc_ease(u, from->easefrom, to->easeto);
        *out_value = q_normalize(movie_quat_squad_rev(to->angle, to->axis, from->value, from->dd,
                                                      to->ds, to->value, u));
    } else {
        *out_value = track->keys[track->key_count - 1u].value;
    }
    return true;
}

u32 movie_angle_axis_track_key_count(const MovieAngleAxisTrack *track) {
    return track ? track->key_count : 0u;
}

const MovieAngleAxisKey *movie_angle_axis_track_key(MovieAngleAxisTrack *track, u32 key) {
    if (!track || key >= track->key_count) return NULL;
    angle_axis_update(track);
    return &track->keys[key];
}
