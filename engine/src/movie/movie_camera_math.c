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

MovieQuat movie_camera_quat_from_matrix(const MovieCameraMat3 *m) {
    const f32 tr = m->m[0][0] + m->m[1][1] + m->m[2][2];
    if (tr > 0.0f) {
        const f32 s = sqrtf(tr + 1.0f), p = 0.5f / s;
        MovieQuat q = {s * 0.5f, (m->m[2][1] - m->m[1][2]) * p,
                       (m->m[0][2] - m->m[2][0]) * p, (m->m[1][0] - m->m[0][1]) * p};
        return q;
    }
    if (m->m[0][0] >= m->m[1][1] && m->m[0][0] >= m->m[2][2]) {
        const f32 s = sqrtf(m->m[0][0] - m->m[1][1] - m->m[2][2] + 1.0f), p = 0.5f / s;
        MovieQuat q = {(m->m[2][1] - m->m[1][2]) * p, s * 0.5f,
                       (m->m[1][0] + m->m[0][1]) * p, (m->m[2][0] + m->m[0][2]) * p};
        return q;
    }
    if (m->m[1][1] >= m->m[0][0] && m->m[1][1] >= m->m[2][2]) {
        const f32 s = sqrtf(m->m[1][1] - m->m[2][2] - m->m[0][0] + 1.0f), p = 0.5f / s;
        MovieQuat q = {(m->m[0][2] - m->m[2][0]) * p, (m->m[0][1] + m->m[1][0]) * p,
                       s * 0.5f, (m->m[2][1] + m->m[1][2]) * p};
        return q;
    }
    const f32 s = sqrtf(m->m[2][2] - m->m[0][0] - m->m[1][1] + 1.0f), p = 0.5f / s;
    MovieQuat q = {(m->m[1][0] - m->m[0][1]) * p, (m->m[0][2] + m->m[2][0]) * p,
                   (m->m[1][2] + m->m[2][1]) * p, s * 0.5f};
    return q;
}

MovieCameraMat3 movie_camera_matrix_from_quat(MovieQuat q) {
    MovieCameraMat3 m;
    m.m[0][0] = 2.0f * (q.x * q.x + q.w * q.w) - 1.0f;
    m.m[0][1] = 2.0f * (q.x * q.y - q.z * q.w);
    m.m[0][2] = 2.0f * (q.x * q.z + q.y * q.w);
    m.m[1][0] = 2.0f * (q.y * q.x + q.z * q.w);
    m.m[1][1] = 2.0f * (q.y * q.y + q.w * q.w) - 1.0f;
    m.m[1][2] = 2.0f * (q.y * q.z - q.x * q.w);
    m.m[2][0] = 2.0f * (q.z * q.x - q.y * q.w);
    m.m[2][1] = 2.0f * (q.z * q.y + q.x * q.w);
    m.m[2][2] = 2.0f * (q.z * q.z + q.w * q.w) - 1.0f;
    return m;
}

MovieQuat movie_camera_quat_mul(MovieQuat q, MovieQuat p) {
    MovieQuat out = {q.w * p.w - (q.x * p.x + q.y * p.y + q.z * p.z),
                     q.y * p.z - q.z * p.y + q.w * p.x + q.x * p.w,
                     q.z * p.x - q.x * p.z + q.w * p.y + q.y * p.w,
                     q.x * p.y - q.y * p.x + q.w * p.z + q.z * p.w};
    return out;
}

MovieQuat movie_camera_quat_normalize_safe(MovieQuat q) {
    const f32 d = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (d > 1e-8f) {
        if (isfinite(d)) {
            const f32 k = 1.0f / sqrtf(d);
            q.w *= k;
            q.x *= k;
            q.y *= k;
            q.z *= k;
            return q;
        }
        if (isfinite(q.w) && isfinite(q.x) && isfinite(q.y) && isfinite(q.z)) {
            const double wide_d = (double)q.w * q.w + (double)q.x * q.x +
                                  (double)q.y * q.y + (double)q.z * q.z;
            const double k = 1.0 / sqrt(wide_d);
            q.w = (f32)(q.w * k);
            q.x = (f32)(q.x * k);
            q.y = (f32)(q.y * k);
            q.z = (f32)(q.z * k);
            return q;
        }
    }
    MovieQuat identity = {1.0f, 0.0f, 0.0f, 0.0f};
    return identity;
}
