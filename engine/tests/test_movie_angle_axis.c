/* test_movie_angle_axis.c - the legacy TCBAngleAxisSpline and CreateSquadRev. */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_spline.h>
#include <string.h>

static MovieQuat quat(f32 w, f32 x, f32 y, f32 z) {
    MovieQuat q = {w, x, y, z};
    return q;
}

static void assert_quat(MovieQuat q, f32 w, f32 x, f32 y, f32 z) {
    ASSERT_FLOAT_EQ(q.w, w, 2e-4);
    ASSERT_FLOAT_EQ(q.x, x, 2e-4);
    ASSERT_FLOAT_EQ(q.y, y, 2e-4);
    ASSERT_FLOAT_EQ(q.z, z, 2e-4);
}

/* Below pi CreateSquadRev is the ordinary squad. At 5pi/2 the three other
 * branches are first 90 degrees, the great-circle middle and last 90 degrees. */
TEST(squad_rev_covers_the_short_and_revolution_paths) {
    const MovieQuat identity = quat(1.0f, 0.0f, 0.0f, 0.0f);
    const MovieVec3 y = {0.0f, 1.0f, 0.0f};
    const f32 pi = 3.14159265358979323846f;
    const MovieQuat quarter = quat(0.0f, 0.0f, 1.0f, 0.0f);
    const MovieQuat quarter_x = quat(0.0f, 1.0f, 0.0f, 0.0f);
    MovieQuat q = movie_quat_squad_rev(pi * 0.5f, y, identity, identity, identity, quarter, 0.5f);
    assert_quat(q, 0.923879533f, 0.0f, 0.382683432f, 0.0f);
    q = movie_quat_squad_rev(pi * 2.5f, y, identity, quarter_x, identity, identity, 0.2f);
    assert_quat(q, 0.408248290f, 0.408248290f, 0.816496581f, 0.0f);
    q = movie_quat_squad_rev(pi * 2.5f, y, identity, identity, identity, identity, 0.5f);
    assert_quat(q, -0.382683432f, 0.0f, 0.923879533f, 0.0f);
    q = movie_quat_squad_rev(pi * 2.5f, y, identity, identity, identity, identity, 0.9f);
    assert_quat(q, 0.923879533f, 0.0f, -0.382683432f, 0.0f);
}

/* Relative angle-axis keys become cumulative absolute quaternions before
 * their tangents are computed: 0, 90 and another 90 about y reach 180. */
TEST(relative_angle_axis_keys_become_absolute_rotations) {
    static MovieAngleAxisTrack track;
    MovieQuat value;
    const MovieVec3 y = {0.0f, 1.0f, 0.0f};
    const f32 pi = 3.14159265358979323846f;
    movie_angle_axis_track_init(&track);
    ASSERT_TRUE(movie_angle_axis_track_get_value(&track, 1.0f, &value));
    assert_quat(value, 1.0f, 0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(movie_angle_axis_track_set_value(&track, 0.0f, 0.0f, y, NULL, false));
    ASSERT_TRUE(movie_angle_axis_track_set_value(&track, 1.0f, pi * 0.5f, y, NULL, false));
    ASSERT_TRUE(movie_angle_axis_track_set_value(&track, 2.0f, pi * 0.5f, y, NULL, false));
    assert_quat(movie_angle_axis_track_key(&track, 0u)->value, 1.0f, 0.0f, 0.0f, 0.0f);
    assert_quat(movie_angle_axis_track_key(&track, 1u)->value, 0.707106781f, 0.0f, 0.707106781f, 0.0f);
    assert_quat(movie_angle_axis_track_key(&track, 2u)->value, 0.0f, 0.0f, 1.0f, 0.0f);
    ASSERT_TRUE(movie_angle_axis_track_get_value(&track, 1.5f, &value));
    assert_quat(value, 0.382683432f, 0.0f, 0.923879533f, 0.0f);
}

/* The over-2pi previous tangent differs when the preceding absolute
 * rotation is not identity. This is the legacy special branch, not LnDif. */
TEST(over_two_pi_changes_the_tangent) {
    static MovieAngleAxisTrack track;
    MovieQuat value;
    const MovieVec3 x = {1.0f, 0.0f, 0.0f};
    const MovieVec3 y = {0.0f, 1.0f, 0.0f};
    const f32 pi = 3.14159265358979323846f;
    movie_angle_axis_track_init(&track);
    ASSERT_TRUE(movie_angle_axis_track_set_value(&track, 0.0f, pi * 0.5f, x, NULL, false));
    ASSERT_TRUE(movie_angle_axis_track_set_value(&track, 1.0f, pi * 2.5f, y, NULL, false));
    ASSERT_TRUE(movie_angle_axis_track_set_value(&track, 2.0f, 0.0f, y, NULL, false));
    ASSERT_TRUE(movie_angle_axis_track_get_value(&track, 0.9f, &value));
    assert_quat(value, -0.493826582f, -0.493826582f, -0.506098120f, -0.506098120f);
}

/* The same key structure and finite checks as the other TCB tracks. */
TEST(angle_axis_rejects_non_finite_input_and_wraps_after_the_last_key) {
    static MovieAngleAxisTrack track;
    MovieQuat value;
    const MovieVec3 y = {0.0f, 1.0f, 0.0f};
    const f32 pi = 3.14159265358979323846f;
    movie_angle_axis_track_init(&track);
    ASSERT_FALSE(movie_angle_axis_track_set_value(&track, NAN, 0.0f, y, NULL, false));
    ASSERT_FALSE(movie_angle_axis_track_set_value(&track, 0.0f, NAN, y, NULL, false));
    ASSERT_TRUE(movie_angle_axis_track_set_value(&track, 1.0f, pi, y, NULL, false));
    ASSERT_TRUE(movie_angle_axis_track_set_value(&track, 2.0f, pi, y, NULL, false));
    movie_angle_axis_track_set_flags(&track, MOVIE_TRACK_LOOP);
    ASSERT_TRUE(movie_angle_axis_track_get_value(&track, 3.5f, &value));
    assert_quat(value, 0.0f, 0.0f, 1.0f, 0.0f);
}

TEST_MAIN_BEGIN()
    RUN_TEST(squad_rev_covers_the_short_and_revolution_paths);
    RUN_TEST(relative_angle_axis_keys_become_absolute_rotations);
    RUN_TEST(over_two_pi_changes_the_tangent);
    RUN_TEST(angle_axis_rejects_non_finite_input_and_wraps_after_the_last_key);
TEST_MAIN_END()
