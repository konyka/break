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
    i32 qx0 = (i32)floorf(x);
    i32 qx1 = qx0 + 1;
    const f32 tx0 = x - (f32)qx0;
    const f32 tx1 = tx0 - 1.0f;
    f32 v0, v1, wx;
    qx0 &= (i32)(MOVIE_NOISE_TABLE_SIZE - 1u);
    qx1 &= (i32)(MOVIE_NOISE_TABLE_SIZE - 1u);
    v0 = noise->gx[qx0] * tx0;
    v1 = noise->gx[qx1] * tx1;
    wx = (3.0f - 2.0f * tx0) * tx0 * tx0;
    return v0 - wx * (v0 - v1);
}
