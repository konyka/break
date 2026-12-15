#include "test_framework.h"

#include <math.h>
#include <movie/movie_camera_math.h>

static void assert_vec3(MovieVec3 actual, f32 x, f32 y, f32 z) {
    ASSERT_FLOAT_EQ(actual.x, x, 2e-6f);
    ASSERT_FLOAT_EQ(actual.y, y, 2e-6f);
    ASSERT_FLOAT_EQ(actual.z, z, 2e-6f);
}

TEST(orientation_and_viewdir_match_the_reference_matrix) {
    const MovieVec3 ypr = {0.4f, -0.3f, 0.7f};
    MovieCameraMat3 m = movie_camera_orientation_ypr(ypr);
    const f32 expected[3][3] = {
        {0.778603514f, -0.372025552f, 0.505344988f},
        {0.122492589f, 0.879923176f, 0.459054212f},
        {-0.615444664f, -0.295520207f, 0.730681650f}
    };
    for (u32 r = 0u; r < 3u; ++r) {
        for (u32 c = 0u; c < 3u; ++c) ASSERT_FLOAT_EQ(m.m[r][c], expected[r][c], 2e-6f);
    }
    MovieVec3 direction = movie_camera_viewdir(ypr);
    assert_vec3(direction, -0.372025552f, 0.879923176f, -0.295520207f);
    assert_vec3(movie_camera_angles_ypr_direction(direction, 0.7f), 0.4f, -0.3f, 0.7f);
    assert_vec3(movie_camera_angles_ypr_matrix(&m), 0.4f, -0.3f, 0.7f);
}

TEST(axis_conventions_and_vertical_viewdir_follow_yaw_pitch_roll) {
    const MovieVec3 zero = {0.0f, 0.0f, 0.0f};
    const MovieVec3 yaw = {1.57079632679f, 0.0f, 0.0f};
    const MovieVec3 pitch = {0.0f, 1.57079632679f, 0.0f};
    MovieCameraMat3 identity = movie_camera_orientation_ypr(zero);
    assert_vec3(movie_camera_viewdir(zero), 0.0f, 1.0f, 0.0f);
    assert_vec3(movie_camera_viewdir(yaw), -1.0f, 0.0f, 0.0f);
    assert_vec3(movie_camera_viewdir(pitch), 0.0f, 0.0f, 1.0f);
    ASSERT_FLOAT_EQ(identity.m[0][0], 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(identity.m[1][1], 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(identity.m[2][2], 1.0f, 0.0f);
    assert_vec3(movie_camera_angles_ypr_direction(movie_camera_viewdir(pitch), 0.7f),
                0.0f, 1.57079632679f, 0.7f);
}

TEST(matrix_planar_length_uses_the_strict_reference_threshold) {
    MovieCameraMat3 m = {{{0}}};
    m.m[2][1] = 0.5f;
    m.m[2][2] = 1.0f;
    m.m[2][0] = -0.5f;
    m.m[0][1] = -0.00005f;
    assert_vec3(movie_camera_angles_ypr_matrix(&m), 0.0f, atan2f(0.5f, 0.00005f), 0.0f);
    m.m[0][1] = -0.0001f;
    assert_vec3(movie_camera_angles_ypr_matrix(&m), 0.0f, atan2f(0.5f, 0.0001f), 0.0f);
    m.m[0][1] = -0.0002f;
    assert_vec3(movie_camera_angles_ypr_matrix(&m), 1.57079632679f,
                atan2f(0.5f, 0.0002f), atan2f(0.5f, 1.0f));
}

TEST(direction_planar_length_uses_the_threshold_and_preserves_roll) {
    MovieVec3 direction = {0.00005f, 0.0f, 0.5f};
    assert_vec3(movie_camera_angles_ypr_direction(direction, 0.7f),
                0.0f, atan2f(0.5f, 0.00005f), 0.7f);
    direction.x = -0.0001f;
    assert_vec3(movie_camera_angles_ypr_direction(direction, 0.7f),
                0.0f, atan2f(0.5f, 0.0001f), 0.7f);
    direction.x = -0.0002f;
    assert_vec3(movie_camera_angles_ypr_direction(direction, -0.4f),
                1.57079632679f, atan2f(0.5f, 0.0002f), -0.4f);
}

TEST_MAIN_BEGIN()
    RUN_TEST(orientation_and_viewdir_match_the_reference_matrix);
    RUN_TEST(axis_conventions_and_vertical_viewdir_follow_yaw_pitch_roll);
    RUN_TEST(matrix_planar_length_uses_the_strict_reference_threshold);
    RUN_TEST(direction_planar_length_uses_the_threshold_and_preserves_roll);
TEST_MAIN_END()
