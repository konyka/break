#pragma once

/* The reference pseudo-random generator (CMTRand_int32, MT19937, in the
 * reference MTPseudoRandom.cpp) and the Perlin noise built from it (CPNoise3,
 * the reference PNoise3.h). */

#include <core/types.h>

#include "movie_spline.h"

typedef struct MovieRandom {
    u32 state[624];
    u32 index;
} MovieRandom;

/* CMTRand_int32::seed (the default constructor uses 5489). */
void movie_random_seed(MovieRandom *r, u32 seed);
/* Generate (rand_int32). */
u32 movie_random_u32(MovieRandom *r);
/* GenerateFloat: Generate() * (1 / 4294967295) in float. */
f32 movie_random_float(MovieRandom *r);

#define MOVIE_NOISE_TABLE_SIZE 256u

typedef struct MovieNoise {
    u8 permutation[MOVIE_NOISE_TABLE_SIZE];
    f32 gx[MOVIE_NOISE_TABLE_SIZE];
    f32 gy[MOVIE_NOISE_TABLE_SIZE];
    f32 gz[MOVIE_NOISE_TABLE_SIZE];
} MovieNoise;

/* CPNoise3::Initialize from a generator seeded with seed: 256 swaps with
 * (Generate() & 255), then 256 gradients of three (GenerateFloat() - 0.5)
 * normalized. The reference builds its table from the system module's
 * generator on the first GetNoiseGen call. */
void movie_noise_init(MovieNoise *noise, u32 seed);
/* CPNoise3::Noise1D. 0 when |x| >= 2^23 (x is a whole number there, where
 * the noise is 0) or x is not finite. */
f32 movie_noise_1d(const MovieNoise *noise, f32 x);

/* Ang3::GetAnglesXYZ(Matrix33(q)) in radians: the matrix in double like
 * the reference constructor, the angles in float. */
MovieVec3 movie_angles_xyz(MovieQuat q);
