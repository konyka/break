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

TEST_MAIN_BEGIN()
    RUN_TEST(two_keys_follow_the_reference_insert_tangents);
    RUN_TEST(outside_the_keys_holds_the_end_values);
    RUN_TEST(three_keys_split_the_middle_tangent_by_time);
    RUN_TEST(step_tangents_hold_a_key_value);
    RUN_TEST(loop_wraps_past_the_last_key);
    RUN_TEST(keys_stay_sorted_and_close_times_update_a_key);
    RUN_TEST(empty_full_and_invalid_tracks);
TEST_MAIN_END()
