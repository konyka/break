#include "movie_noise.h"

#include <float.h>
#include <math.h>
#include <string.h>

void movie_random_seed(MovieRandom *r, u32 seed) {
    r->state[0] = seed;
    for (u32 i = 1u; i < 624u; ++i) {
        const u32 prev = r->state[i - 1u];
        r->state[i] = 1812433253u * (prev ^ (prev >> 30)) + i;
    }
    r->index = 624u;
}

static u32 twiddle(u32 u, u32 v) {
    return (((u & 0x80000000u) | (v & 0x7fffffffu)) >> 1) ^ ((v & 1u) ? 0x9908b0dfu : 0u);
}

/* rand_int32 with gen_state */
u32 movie_random_u32(MovieRandom *r) {
    u32 x;
    if (r->index >= 624u) {
        for (u32 i = 0u; i < 624u - 397u; ++i) {
            r->state[i] = r->state[i + 397u] ^ twiddle(r->state[i], r->state[i + 1u]);
        }
        for (u32 i = 624u - 397u; i < 623u; ++i) {
            r->state[i] = r->state[i + 397u - 624u] ^ twiddle(r->state[i], r->state[i + 1u]);
        }
        r->state[623] = r->state[396] ^ twiddle(r->state[623], r->state[0]);
        r->index = 0u;
    }
    x = r->state[r->index++];
    x ^= (x >> 11);
    x ^= (x << 7) & 0x9d2c5680u;
    x ^= (x << 15) & 0xefc60000u;
    return x ^ (x >> 18);
}

f32 movie_random_float(MovieRandom *r) {
    return (f32)movie_random_u32(r) * (1.0f / 4294967295.0f);
}

void movie_noise_init(MovieNoise *noise, u32 seed) {
    MovieRandom r;
    movie_random_seed(&r, seed);
    for (u32 i = 0u; i < MOVIE_NOISE_TABLE_SIZE; ++i) noise->permutation[i] = (u8)i;
    for (u32 i = 0u; i < MOVIE_NOISE_TABLE_SIZE; ++i) {
        const u32 j = movie_random_u32(&r) & (MOVIE_NOISE_TABLE_SIZE - 1u);
        const u8 swap = noise->permutation[i];
        noise->permutation[i] = noise->permutation[j];
        noise->permutation[j] = swap;
    }
    for (u32 i = 0u; i < MOVIE_NOISE_TABLE_SIZE; ++i) {
        f32 x, y, z, inv;
        x = -0.5f + movie_random_float(&r);
        y = -0.5f + movie_random_float(&r);
        z = -0.5f + movie_random_float(&r);
        /* Vec3::Normalize: isqrt_safe_tpl, 1 / sqrt(len2 + FLT_MIN) */
        inv = 1.0f / sqrtf(x * x + y * y + z * z + FLT_MIN);
        noise->gx[i] = x * inv;
        noise->gy[i] = y * inv;
        noise->gz[i] = z * inv;
    }
}

f32 movie_noise_1d(const MovieNoise *noise, f32 x) {
    i32 qx0, qx1;
    f32 tx0, tx1, v0, v1, wx;
    if (!(fabsf(x) < 8388608.0f)) return 0.0f;
    qx0 = (i32)floorf(x);
    qx1 = qx0 + 1;
    tx0 = x - (f32)qx0;
    tx1 = tx0 - 1.0f;
    qx0 &= (i32)(MOVIE_NOISE_TABLE_SIZE - 1u);
    qx1 &= (i32)(MOVIE_NOISE_TABLE_SIZE - 1u);
    v0 = noise->gx[qx0] * tx0;
    v1 = noise->gx[qx1] * tx1;
    wx = (3.0f - 2.0f * tx0) * tx0 * tx0;
    return v0 - wx * (v0 - v1);
}

/* Ang3::GetAnglesXYZ(Matrix33(q)): the matrix in double like the
 * reference constructor, the angles in float. */
MovieVec3 movie_angles_xyz(MovieQuat q) {
    const f64 x2 = (f64)q.x + q.x, y2 = (f64)q.y + q.y, z2 = (f64)q.z + q.z;
    const f64 xx = 1.0 - x2 * q.x, yy = y2 * q.y, xw = x2 * q.w;
    const f64 xy = y2 * q.x, yz = z2 * q.y, yw = y2 * q.w;
    const f64 xz = z2 * q.x, zz = z2 * q.z, zw = z2 * q.w;
    const f32 m00 = (f32)(1.0 - yy - zz), m01 = (f32)(xy - zw);
    const f32 m10 = (f32)(xy + zw), m11 = (f32)(xx - zz);
    const f32 m20 = (f32)(xz - yw), m21 = (f32)(yz + xw), m22 = (f32)(xx - yy);
    MovieVec3 a;
    f32 s = -m20;
    if (s > 1.0f) s = 1.0f;
    if (s < -1.0f) s = -1.0f;
    a.y = asinf(s);
    if (fabsf(fabsf(a.y) - 3.14159265358979323846f * 0.5f) < 0.01f) {
        a.x = 0.0f;
        a.z = atan2f(-m01, m11);
    } else {
        a.x = atan2f(m21, m22);
        a.z = atan2f(m10, m00);
    }
    return a;
}
