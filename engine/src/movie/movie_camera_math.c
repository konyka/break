#include <movie/movie_camera_math.h>

#include <math.h>

MovieCameraMat3 movie_camera_orientation_ypr(MovieVec3 ypr) {
    const f32 sz = sinf(ypr.x), cz = cosf(ypr.x);
    const f32 sx = sinf(ypr.y), cx = cosf(ypr.y);
    const f32 sy = sinf(ypr.z), cy = cosf(ypr.z);
    MovieCameraMat3 c;
    c.m[0][0] = cy * cz - sy * sz * sx;
    c.m[0][1] = -sz * cx;
    c.m[0][2] = sy * cz + cy * sz * sx;
    c.m[1][0] = cy * sz + sy * sx * cz;
    c.m[1][1] = cz * cx;
    c.m[1][2] = sy * sz - cy * sx * cz;
    c.m[2][0] = -sy * cx;
    c.m[2][1] = sx;
    c.m[2][2] = cy * cx;
    return c;
}

MovieVec3 movie_camera_angles_ypr_matrix(const MovieCameraMat3 *m) {
    const f32 l = sqrtf(m->m[0][1] * m->m[0][1] + m->m[1][1] * m->m[1][1]);
    MovieVec3 angles = {0.0f, atan2f(m->m[2][1], l), 0.0f};
    if (l > 0.0001f) {
        angles.x = atan2f(-m->m[0][1] / l, m->m[1][1] / l);
        angles.z = atan2f(-m->m[2][0] / l, m->m[2][2] / l);
    }
    return angles;
}

MovieVec3 movie_camera_angles_ypr_direction(MovieVec3 direction, f32 roll) {
    const f32 l = sqrtf(direction.x * direction.x + direction.y * direction.y);
    MovieVec3 angles = {0.0f, atan2f(direction.z, l), roll};
    if (l > 0.0001f) {
        angles.x = atan2f(-direction.x / l, direction.y / l);
    }
    return angles;
}

MovieVec3 movie_camera_viewdir(MovieVec3 ypr) {
    const f32 sz = sinf(ypr.x), cz = cosf(ypr.x);
    const f32 sx = sinf(ypr.y), cx = cosf(ypr.y);
    MovieVec3 direction = {-sz * cx, cz * cx, sx};
    return direction;
}
