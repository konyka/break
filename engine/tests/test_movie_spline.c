/* test_movie_spline.c - the reference Track View float curve
 * (TAnimSplineTrack<Vec2>, the reference 2DSpline.h over ISplines.h). */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_spline.h>

static f32 value_at(MovieFloatTrack *track, f32 time) {
    f32 value = -12345.0f;
    if (!movie_float_track_get_value(track, time, &value)) return NAN;
    return value;
}

/* Two keys set through SetValue: the first insert gets dd = ds = (1, 0)
 * (2DSpline.h InsertKey, the single-key branch), the second is past the end
 * so ds = dd = ((1 - 0) / 3, 0), and the first key's dd is scaled by u = 1.
 * Both keys are UNIFIED (custom tangents), so the next comp_deriv keeps
 * them. The curve is p0 = (0, 0), p1 = (1, 0), p2 = (2/3, 3), p3 = (1, 3).
 * The exact root of x(u) = 0.75 is u = 0.5, y = 1.5, and of x(u) = 0.5 is
 * u = 0.22816, y = 0.39723. The Newton search stops once x is within 0.001
 * of the time, and dy/dx is about 9 there, so y is within 0.01. */
TEST(two_keys_follow_the_reference_insert_tangents) {
    MovieFloatTrack track;
    movie_float_track_init(&track);
    ASSERT_TRUE(movie_float_track_set_value(&track, 0.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&track, 1.0f, 3.0f, false));
    ASSERT_EQ(movie_float_track_key_count(&track), 2u);
    ASSERT_EQ(movie_float_track_key(&track, 0u)->flags, MOVIE_SPLINE_TANGENT_UNIFIED);
    ASSERT_FLOAT_EQ(movie_float_track_key(&track, 0u)->dd.x, 1.0f, 1e-6);
    ASSERT_FLOAT_EQ(movie_float_track_key(&track, 1u)->ds.x, 1.0f / 3.0f, 1e-6);
    ASSERT_FLOAT_EQ(value_at(&track, 0.75f), 1.5f, 0.01f);
    ASSERT_FLOAT_EQ(value_at(&track, 0.5f), 0.39723f, 0.01f);
    ASSERT_FLOAT_EQ(value_at(&track, 0.0f), 0.0f, 1e-6);
    ASSERT_FLOAT_EQ(value_at(&track, 1.0f), 3.0f, 1e-6);
}

/* Before the first key the value is the first key's; past the last key it is
 * the last key's (ISplines.h interpolate, search_u clamps the time). */
TEST(outside_the_keys_holds_the_end_values) {
    MovieFloatTrack track;
    movie_float_track_init(&track);
    ASSERT_TRUE(movie_float_track_set_value(&track, 1.0f, 2.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&track, 2.0f, 5.0f, false));
    ASSERT_FLOAT_EQ(value_at(&track, -3.0f), 2.0f, 1e-6);
    ASSERT_FLOAT_EQ(value_at(&track, 10.0f), 5.0f, 1e-6);
}

/* With all keys reset to flags 0 (and a key write marking the track
 * modified) the next evaluation runs comp_deriv: the
 * middle key of (0,0) (1,3) (3,0) gets k = 1/3, ds = (3,0)/3 * 1/3 =
 * (1/3, 0), dd = (2/3, 0); the ends get dd0 = (1/3, 1) and ds2 = (2/3, -1).
 * Both segments have x(0.5) at their midpoint in time, so the first Newton
 * step is exact: y(0.5) = 0.125 * 0 + 0.375 * 1 + 0.375 * 3 + 0.125 * 3 =
 * 1.875, and y(2) = 1.875 likewise. */
TEST(three_keys_split_the_middle_tangent_by_time) {
    MovieFloatTrack track;
    movie_float_track_init(&track);
    ASSERT_TRUE(movie_float_track_set_value(&track, 0.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&track, 1.0f, 3.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&track, 3.0f, 0.0f, false));
    for (u32 i = 0u; i < 3u; ++i) ASSERT_TRUE(movie_float_track_set_key_flags(&track, i, 0));
    ASSERT_TRUE(movie_float_track_set_value(&track, 1.0f, 3.0f, false));
    ASSERT_FLOAT_EQ(value_at(&track, 0.5f), 1.875f, 1e-5);
    ASSERT_FLOAT_EQ(movie_float_track_key(&track, 1u)->ds.x, 1.0f / 3.0f, 1e-6);
    ASSERT_FLOAT_EQ(movie_float_track_key(&track, 1u)->dd.x, 2.0f / 3.0f, 1e-6);
    ASSERT_FLOAT_EQ(value_at(&track, 2.0f), 1.875f, 1e-5);
}

/* An outgoing STEP holds the next key's value over the segment and an
 * incoming STEP holds the previous one (BezierSpline::interp_keys). */
TEST(step_tangents_hold_a_key_value) {
    MovieFloatTrack track;
    const i32 out_step = MOVIE_SPLINE_TANGENT_STEP << MOVIE_SPLINE_TANGENT_OUT_SHIFT;
    const i32 in_step = MOVIE_SPLINE_TANGENT_STEP << MOVIE_SPLINE_TANGENT_IN_SHIFT;
    movie_float_track_init(&track);
    ASSERT_TRUE(movie_float_track_set_value(&track, 0.0f, 1.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&track, 2.0f, 4.0f, false));
    ASSERT_TRUE(movie_float_track_set_key_flags(&track, 0u, out_step));
    ASSERT_TRUE(movie_float_track_set_value(&track, 0.0f, 1.0f, false));
    ASSERT_FLOAT_EQ(value_at(&track, 0.5f), 4.0f, 1e-6);
    ASSERT_TRUE(movie_float_track_set_key_flags(&track, 0u, 0));
    ASSERT_TRUE(movie_float_track_set_key_flags(&track, 1u, in_step));
    ASSERT_TRUE(movie_float_track_set_value(&track, 0.0f, 1.0f, false));
    ASSERT_FLOAT_EQ(value_at(&track, 1.5f), 1.0f, 1e-6);
}

/* LOOP wraps a time past the last key by fmod with its time. */
TEST(loop_wraps_past_the_last_key) {
    MovieFloatTrack track;
    movie_float_track_init(&track);
    movie_float_track_set_flags(&track, MOVIE_TRACK_LOOP);
    ASSERT_TRUE(movie_float_track_set_value(&track, 0.0f, 0.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&track, 1.0f, 3.0f, false));
    ASSERT_FLOAT_EQ(value_at(&track, 1.75f), value_at(&track, 0.75f), 1e-6);
    ASSERT_FLOAT_EQ(value_at(&track, 1.75f), 1.5f, 0.01f);
    movie_float_track_set_flags(&track, 0);
    ASSERT_FLOAT_EQ(value_at(&track, 1.75f), 3.0f, 1e-6);
}

/* Keys inserted out of order end up in time order; a value within 0.01 of a
 * key's time updates that key instead of adding one (SetKeyAtTime). */
TEST(keys_stay_sorted_and_close_times_update_a_key) {
    MovieFloatTrack track;
    movie_float_track_init(&track);
    ASSERT_TRUE(movie_float_track_set_value(&track, 2.0f, 1.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&track, 0.0f, 5.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&track, 1.0f, 2.0f, false));
    ASSERT_EQ(movie_float_track_key_count(&track), 3u);
    ASSERT_FLOAT_EQ(movie_float_track_key(&track, 0u)->time, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(movie_float_track_key(&track, 1u)->time, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(movie_float_track_key(&track, 2u)->time, 2.0f, 0.0);
    ASSERT_TRUE(movie_float_track_set_value(&track, 1.005f, 7.0f, false));
    ASSERT_EQ(movie_float_track_key_count(&track), 3u);
    ASSERT_FLOAT_EQ(movie_float_track_key(&track, 1u)->value.y, 7.0f, 0.0);
}

/* No keys: the default value's y; a full track refuses a new key unchanged;
 * NULL and non-finite input fail. */
TEST(empty_full_and_invalid_tracks) {
    static MovieFloatTrack track;
    f32 value = 1.0f;
    movie_float_track_init(&track);
    ASSERT_TRUE(movie_float_track_set_value(&track, 0.0f, 9.0f, true));
    ASSERT_FLOAT_EQ(value_at(&track, 3.0f), 9.0f, 0.0);
    ASSERT_EQ(movie_float_track_key_count(&track), 0u);
    for (u32 i = 0u; i < MOVIE_SPLINE_MAX_KEYS; ++i) {
        ASSERT_TRUE(movie_float_track_set_value(&track, (f32)i, (f32)i, false));
    }
    ASSERT_FALSE(movie_float_track_set_value(&track, 1000.0f, 1.0f, false));
    ASSERT_EQ(movie_float_track_key_count(&track), MOVIE_SPLINE_MAX_KEYS);
    ASSERT_FALSE(movie_float_track_set_value(NULL, 0.0f, 0.0f, false));
    ASSERT_FALSE(movie_float_track_set_value(&track, NAN, 0.0f, false));
    ASSERT_FALSE(movie_float_track_get_value(&track, INFINITY, &value));
    ASSERT_FLOAT_EQ(value, 0.0f, 0.0);
    ASSERT_FALSE(movie_float_track_get_value(NULL, 0.0f, &value));
    ASSERT_FALSE(movie_float_track_set_key_flags(&track, MOVIE_SPLINE_MAX_KEYS, 0));
}

/* ---- TCB vector track (TCBSpline<Vec3>) ---- */

static MovieVec3 vec3_at(MovieVec3Track *track, f32 time) {
    MovieVec3 value = {NAN, NAN, NAN};
    if (!movie_vec3_track_get_value(track, time, &value)) value.x = NAN;
    return value;
}

static MovieVec3 vx(f32 x) {
    MovieVec3 v = {x, 0.0f, 0.0f};
    return v;
}

/* Two open keys (comp2KeyDeriv): dd0 = ds1 = (1 - tens) * (v1 - v0). With x
 * 0 -> 4 over time 0..2, u = 0.25 at time 0.5 and the Hermite value is
 * h0*0 + h1*4 + h2*4 + h3*4 = 1.0. Tension 0.5 halves both tangents: 0.8125.
 * easefrom 0.5 on the first key eases u = 0.25 to 1/12 (calc_ease), 1/3. */
TEST(vec3_two_keys_tension_and_ease) {
    static MovieVec3Track track;
    MovieTcbControls tense = {0.5f, 0.0f, 0.0f, 0.0f, 0.0f};
    MovieTcbControls ease = {0.0f, 0.0f, 0.0f, 0.0f, 0.5f};
    movie_vec3_track_init(&track);
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 0.0f, vx(0.0f), NULL, false));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 2.0f, vx(4.0f), NULL, false));
    ASSERT_FLOAT_EQ(vec3_at(&track, 0.5f).x, 1.0f, 1e-6);
    ASSERT_FLOAT_EQ(vec3_at(&track, 0.5f).y, 0.0f, 0.0);
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 0.0f, vx(0.0f), &tense, false));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 2.0f, vx(4.0f), &tense, false));
    ASSERT_FLOAT_EQ(vec3_at(&track, 0.5f).x, 0.8125f, 1e-6);
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 0.0f, vx(0.0f), &ease, false));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 2.0f, vx(4.0f), NULL, false));
    ASSERT_FLOAT_EQ(vec3_at(&track, 0.5f).x, 1.0f / 3.0f, 1e-6);
    /* easefrom 0.25 and easeto 0.25: k = 1 / (2 - a - b) = 2/3, so u = 0.25
     * eases to (k/a) u^2 = 1/6 (value 2/3) and u = 0.9 to 1 - (k/b) 0.1^2 =
     * 0.97333 (value 3.89333). */
    ease.easefrom = 0.25f;
    ease.easeto = 0.25f;
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 0.0f, vx(0.0f), &ease, false));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 2.0f, vx(4.0f), &ease, false));
    ASSERT_FLOAT_EQ(vec3_at(&track, 0.5f).x, 2.0f / 3.0f, 1e-5);
    ASSERT_FLOAT_EQ(vec3_at(&track, 1.8f).x, 3.8933333f, 1e-5);
    ASSERT_FLOAT_EQ(vec3_at(&track, -1.0f).x, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(vec3_at(&track, 5.0f).x, 4.0f, 0.0);
}

/* Three open keys at times 0, 1, 3 with x 0, 2, 6: compMiddleDeriv gives the
 * middle key dsA = 2/3, ddA = 4/3 and, with A = B = 0.5, ds1 = 2, dd1 = 4;
 * compFirstDeriv dd0 = 1.5 * ((2 - 0) - ds1) = 0; compLastDeriv ds2 =
 * -1.5 * ((2 - 6) + dd1) = 0. The midpoints are 0.75 and 4.5. */
TEST(vec3_three_keys_kochanek_bartels_tangents) {
    static MovieVec3Track track;
    movie_vec3_track_init(&track);
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 3.0f, vx(6.0f), NULL, false));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 0.0f, vx(0.0f), NULL, false));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 1.0f, vx(2.0f), NULL, false));
    ASSERT_FLOAT_EQ(vec3_at(&track, 0.5f).x, 0.75f, 1e-6);
    ASSERT_FLOAT_EQ(movie_vec3_track_key(&track, 1u)->ds.x, 2.0f, 1e-6);
    ASSERT_FLOAT_EQ(movie_vec3_track_key(&track, 1u)->dd.x, 4.0f, 1e-6);
    ASSERT_FLOAT_EQ(vec3_at(&track, 2.0f).x, 4.5f, 1e-5);
}

/* A LOOP track is closed: every key, the ends too, takes compMiddleDeriv, the
 * ends wrapping to each other across the sequence range. Keys 0, 3, 1 at
 * times 0, 1, 2 with range 0..4: dd0 = 2/3, ds1 = 0.5, so time 0.5 gives
 * 1.5208333. Time 2.5 wraps by fmod with the last key time to 0.5. */
TEST(vec3_loop_is_closed_over_the_range) {
    static MovieVec3Track track;
    movie_vec3_track_init(&track);
    movie_vec3_track_set_flags(&track, MOVIE_TRACK_LOOP);
    movie_vec3_track_set_range(&track, 0.0f, 4.0f);
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 0.0f, vx(0.0f), NULL, false));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 1.0f, vx(3.0f), NULL, false));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 2.0f, vx(1.0f), NULL, false));
    ASSERT_FLOAT_EQ(vec3_at(&track, 0.5f).x, 1.5208333f, 1e-5);
    ASSERT_FLOAT_EQ(movie_vec3_track_key(&track, 0u)->dd.x, 2.0f / 3.0f, 1e-6);
    ASSERT_FLOAT_EQ(vec3_at(&track, 2.5f).x, vec3_at(&track, 0.5f).x, 1e-6);
}

/* LINEAR tangents take the whole neighbour difference; an outgoing STEP holds
 * the next key's value. */
TEST(vec3_linear_and_step_tangents) {
    static MovieVec3Track track;
    const i32 linear = (MOVIE_SPLINE_TANGENT_LINEAR << MOVIE_SPLINE_TANGENT_IN_SHIFT) |
                       (MOVIE_SPLINE_TANGENT_LINEAR << MOVIE_SPLINE_TANGENT_OUT_SHIFT);
    movie_vec3_track_init(&track);
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 0.0f, vx(0.0f), NULL, false));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 1.0f, vx(2.0f), NULL, false));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 3.0f, vx(6.0f), NULL, false));
    ASSERT_TRUE(movie_vec3_track_set_key_flags(&track, 1u, linear));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 1.0f, vx(2.0f), NULL, false));
    (void)vec3_at(&track, 0.0f);
    ASSERT_FLOAT_EQ(movie_vec3_track_key(&track, 1u)->ds.x, 2.0f, 1e-6);
    ASSERT_FLOAT_EQ(movie_vec3_track_key(&track, 1u)->dd.x, 4.0f, 1e-6);
    ASSERT_TRUE(movie_vec3_track_set_key_flags(
        &track, 0u, MOVIE_SPLINE_TANGENT_STEP << MOVIE_SPLINE_TANGENT_OUT_SHIFT));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 0.0f, vx(0.0f), NULL, false));
    ASSERT_FLOAT_EQ(vec3_at(&track, 0.5f).x, 2.0f, 0.0);
}

/* Empty: the default value. A close time updates the key and keeps its
 * flags; full and invalid input fail unchanged. */
TEST(vec3_empty_full_and_invalid_tracks) {
    static MovieVec3Track track;
    MovieVec3 value = {1.0f, 1.0f, 1.0f};
    MovieVec3 bad = {NAN, 0.0f, 0.0f};
    movie_vec3_track_init(&track);
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 0.0f, vx(7.0f), NULL, true));
    ASSERT_FLOAT_EQ(vec3_at(&track, 2.0f).x, 7.0f, 0.0);
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 1.0f, vx(1.0f), NULL, false));
    ASSERT_TRUE(movie_vec3_track_set_key_flags(&track, 0u, 9));
    ASSERT_TRUE(movie_vec3_track_set_value(&track, 1.004f, vx(5.0f), NULL, false));
    ASSERT_EQ(movie_vec3_track_key_count(&track), 1u);
    ASSERT_EQ(movie_vec3_track_key(&track, 0u)->flags, 9);
    ASSERT_FLOAT_EQ(movie_vec3_track_key(&track, 0u)->value.x, 5.0f, 0.0);
    movie_vec3_track_init(&track);
    for (u32 i = 0u; i < MOVIE_SPLINE_MAX_KEYS; ++i) {
        ASSERT_TRUE(movie_vec3_track_set_value(&track, (f32)i, vx((f32)i), NULL, false));
    }
    ASSERT_FALSE(movie_vec3_track_set_value(&track, 999.0f, vx(0.0f), NULL, false));
    ASSERT_EQ(movie_vec3_track_key_count(&track), MOVIE_SPLINE_MAX_KEYS);
    ASSERT_FALSE(movie_vec3_track_set_value(&track, 0.0f, bad, NULL, false));
    ASSERT_FALSE(movie_vec3_track_get_value(&track, NAN, &value));
    ASSERT_FLOAT_EQ(value.x, 0.0f, 0.0);
    ASSERT_FALSE(movie_vec3_track_get_value(NULL, 0.0f, &value));
}

/* ---- TCB rotation track (TCBQuatSpline) ----
 * The expected rotations below come from an independent double-precision
 * Python port of the reference compKeyDeriv, CreateSquad, SetSlerp, exp and
 * log (Cry_Quat.h), evaluated at the same times. */

static MovieQuat quat_at(MovieQuatTrack *track, f32 time) {
    MovieQuat value = {NAN, NAN, NAN, NAN};
    if (!movie_quat_track_get_value(track, time, &value)) value.w = NAN;
    return value;
}

static MovieQuat zrot(f32 degrees) {
    const f32 h = degrees * 3.14159265358979f / 360.0f;
    MovieQuat q = {cosf(h), 0.0f, 0.0f, sinf(h)};
    return q;
}

static MovieQuat xrot(f32 degrees) {
    const f32 h = degrees * 3.14159265358979f / 360.0f;
    MovieQuat q = {cosf(h), sinf(h), 0.0f, 0.0f};
    return q;
}

#define ASSERT_QUAT(q, ew, ex, ey, ez, eps) do { \
    MovieQuat q_ = (q); \
    ASSERT_FLOAT_EQ(q_.w, ew, eps); \
    ASSERT_FLOAT_EQ(q_.x, ex, eps); \
    ASSERT_FLOAT_EQ(q_.y, ey, eps); \
    ASSERT_FLOAT_EQ(q_.z, ez, eps); \
} while (0)

/* Two keys about z, 0 and 90 degrees over time 0..2: the end tangents are
 * the key rotations themselves, so squad is a slerp and time 0.5 is 22.5
 * degrees, time 1 is 45. Ease 0.25/0.25 turns u = 0.25 into 1/6 (15 degrees). */
TEST(quat_two_keys_slerp_and_ease) {
    static MovieQuatTrack track;
    MovieTcbControls ease = {0.0f, 0.0f, 0.0f, 0.25f, 0.25f};
    movie_quat_track_init(&track);
    ASSERT_QUAT(quat_at(&track, 1.0f), 1.0f, 0.0f, 0.0f, 0.0f, 0.0);
    ASSERT_TRUE(movie_quat_track_set_value(&track, 0.0f, zrot(0.0f), NULL, false));
    ASSERT_TRUE(movie_quat_track_set_value(&track, 2.0f, zrot(90.0f), NULL, false));
    ASSERT_QUAT(quat_at(&track, 0.5f), 0.98078528f, 0.0f, 0.0f, 0.19509032f, 1e-5);
    ASSERT_QUAT(quat_at(&track, 1.0f), 0.92387953f, 0.0f, 0.0f, 0.38268343f, 1e-5);
    ASSERT_QUAT(quat_at(&track, -1.0f), 1.0f, 0.0f, 0.0f, 0.0f, 0.0);
    ASSERT_TRUE(movie_quat_track_set_value(&track, 0.0f, zrot(0.0f), &ease, false));
    ASSERT_TRUE(movie_quat_track_set_value(&track, 2.0f, zrot(90.0f), &ease, false));
    ASSERT_QUAT(quat_at(&track, 0.5f), 0.99144486f, 0.0f, 0.0f, 0.13052619f, 1e-5);
}

/* Three keys (z 0, z 90, x 90 at times 0, 1, 3): the middle tangents bend the
 * path off the z axis. With tension 0.5, continuity 0.3 and bias -0.2 on the
 * middle key the path changes as the reference coefficients say. A middle
 * key given in the other hemisphere (-q) gives the same path. */
TEST(quat_three_keys_tcb_tangents) {
    static MovieQuatTrack track;
    MovieTcbControls tcb = {0.5f, 0.3f, -0.2f, 0.0f, 0.0f};
    MovieQuat flipped;
    movie_quat_track_init(&track);
    ASSERT_TRUE(movie_quat_track_set_value(&track, 0.0f, zrot(0.0f), NULL, false));
    ASSERT_TRUE(movie_quat_track_set_value(&track, 1.0f, zrot(90.0f), NULL, false));
    ASSERT_TRUE(movie_quat_track_set_value(&track, 3.0f, xrot(90.0f), NULL, false));
    ASSERT_QUAT(quat_at(&track, 0.5f), 0.88520402f, -0.04165357f, 0.0f, 0.46333446f, 1e-5);
    ASSERT_QUAT(quat_at(&track, 2.0f), 0.77290552f, 0.39053992f, 0.0f, 0.50009562f, 1e-5);
    ASSERT_QUAT(movie_quat_track_key(&track, 1u)->dd, 0.40418867f, -0.13892830f, 0.0f,
                0.90406330f, 1e-5);
    ASSERT_TRUE(movie_quat_track_set_value(&track, 1.0f, zrot(90.0f), &tcb, false));
    ASSERT_QUAT(quat_at(&track, 0.5f), 0.87598543f, -0.03803855f, 0.0f, 0.48083531f, 1e-5);
    ASSERT_QUAT(quat_at(&track, 2.0f), 0.79092848f, 0.34453665f, 0.0f, 0.50569421f, 1e-5);
    flipped = zrot(90.0f);
    flipped.w = -flipped.w;
    flipped.z = -flipped.z;
    ASSERT_TRUE(movie_quat_track_set_value(&track, 1.0f, flipped, NULL, false));
    ASSERT_QUAT(quat_at(&track, 0.5f), 0.88520402f, -0.04165357f, 0.0f, 0.46333446f, 1e-5);
}

/* A LOOP track wraps the end keys to each other over the range 0..4 and
 * wraps time 2.5 to 0.5. */
TEST(quat_loop_is_closed_over_the_range) {
    static MovieQuatTrack track;
    movie_quat_track_init(&track);
    movie_quat_track_set_flags(&track, MOVIE_TRACK_LOOP);
    movie_quat_track_set_range(&track, 0.0f, 4.0f);
    ASSERT_TRUE(movie_quat_track_set_value(&track, 0.0f, zrot(0.0f), NULL, false));
    ASSERT_TRUE(movie_quat_track_set_value(&track, 1.0f, zrot(90.0f), NULL, false));
    ASSERT_TRUE(movie_quat_track_set_value(&track, 2.0f, xrot(90.0f), NULL, false));
    ASSERT_QUAT(quat_at(&track, 0.5f), 0.91079775f, -0.10986610f, 0.0f, 0.39796594f, 1e-5);
    ASSERT_QUAT(quat_at(&track, 2.5f), 0.91079775f, -0.10986610f, 0.0f, 0.39796594f, 1e-5);
}

TEST(quat_full_and_invalid_tracks) {
    static MovieQuatTrack track;
    MovieQuat bad = {1.0f, NAN, 0.0f, 0.0f};
    MovieQuat value;
    movie_quat_track_init(&track);
    for (u32 i = 0u; i < MOVIE_SPLINE_MAX_KEYS; ++i) {
        ASSERT_TRUE(movie_quat_track_set_value(&track, (f32)i, zrot((f32)i), NULL, false));
    }
    ASSERT_FALSE(movie_quat_track_set_value(&track, 999.0f, zrot(0.0f), NULL, false));
    ASSERT_EQ(movie_quat_track_key_count(&track), MOVIE_SPLINE_MAX_KEYS);
    ASSERT_FALSE(movie_quat_track_set_value(&track, 0.0f, bad, NULL, false));
    ASSERT_FALSE(movie_quat_track_get_value(&track, NAN, &value));
    ASSERT_QUAT(value, 1.0f, 0.0f, 0.0f, 0.0f, 0.0);
    ASSERT_FALSE(movie_quat_track_get_value(NULL, 0.0f, &value));
}

TEST_MAIN_BEGIN()
    RUN_TEST(two_keys_follow_the_reference_insert_tangents);
    RUN_TEST(outside_the_keys_holds_the_end_values);
    RUN_TEST(three_keys_split_the_middle_tangent_by_time);
    RUN_TEST(step_tangents_hold_a_key_value);
    RUN_TEST(loop_wraps_past_the_last_key);
    RUN_TEST(keys_stay_sorted_and_close_times_update_a_key);
    RUN_TEST(empty_full_and_invalid_tracks);
    RUN_TEST(vec3_two_keys_tension_and_ease);
    RUN_TEST(vec3_three_keys_kochanek_bartels_tangents);
    RUN_TEST(vec3_loop_is_closed_over_the_range);
    RUN_TEST(vec3_linear_and_step_tangents);
    RUN_TEST(vec3_empty_full_and_invalid_tracks);
    RUN_TEST(quat_two_keys_slerp_and_ease);
    RUN_TEST(quat_three_keys_tcb_tangents);
    RUN_TEST(quat_loop_is_closed_over_the_range);
    RUN_TEST(quat_full_and_invalid_tracks);
TEST_MAIN_END()
