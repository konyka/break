#pragma once

#include <core/types.h>
#include <movie/movie_spline.h>

/* Row-major Matrix33, with the reference m00..m22 layout. */
typedef struct MovieCameraMat3 {
    f32 m[3][3];
} MovieCameraMat3;

/* CCamera::CreateOrientationYPR: x=yaw, y=pitch, z=roll. */
MovieCameraMat3 movie_camera_orientation_ypr(MovieVec3 ypr);
/* CCamera::CreateAnglesYPR(Matrix33). */
MovieVec3 movie_camera_angles_ypr_matrix(const MovieCameraMat3 *matrix);
/* CCamera::CreateAnglesYPR(Vec3 direction, roll). */
MovieVec3 movie_camera_angles_ypr_direction(MovieVec3 direction, f32 roll);
/* CCamera::CreateViewdir. */
MovieVec3 movie_camera_viewdir(MovieVec3 ypr);

/* Cry GetQuatFromMat33 and Quat GetColumn0/1/2. */
MovieQuat movie_camera_quat_from_matrix(const MovieCameraMat3 *matrix);
MovieCameraMat3 movie_camera_matrix_from_quat(MovieQuat rotation);

MovieQuat movie_camera_quat_mul(MovieQuat q, MovieQuat p);
MovieQuat movie_camera_quat_normalize_safe(MovieQuat q);
