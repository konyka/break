#pragma once

/* The reference Track View float curve: TAnimSplineTrack<Vec2> over
 * spline::TrackSplineInterpolator<Vec2> (the reference 2DSpline.h and
 * ISplines.h). A key value is (time, y); x is a time-warp curve, so a value
 * is found by solving x(u) = time with the reference Newton search. */

#include <core/types.h>

#define MOVIE_SPLINE_MAX_KEYS 256u

/* Tangent types in the key flags, the reference ESplineKeyTangentType. */
#define MOVIE_SPLINE_TANGENT_CUSTOM 1
#define MOVIE_SPLINE_TANGENT_ZERO 2
#define MOVIE_SPLINE_TANGENT_STEP 3
#define MOVIE_SPLINE_TANGENT_LINEAR 4
#define MOVIE_SPLINE_TANGENT_IN_SHIFT 0
#define MOVIE_SPLINE_TANGENT_IN_MASK 0x07
#define MOVIE_SPLINE_TANGENT_OUT_SHIFT 3
#define MOVIE_SPLINE_TANGENT_OUT_MASK (0x07 << MOVIE_SPLINE_TANGENT_OUT_SHIFT)
#define MOVIE_SPLINE_TANGENT_UNIFY_SHIFT 6
#define MOVIE_SPLINE_TANGENT_UNIFIED                                         \
    ((MOVIE_SPLINE_TANGENT_CUSTOM << MOVIE_SPLINE_TANGENT_IN_SHIFT) |        \
     (MOVIE_SPLINE_TANGENT_CUSTOM << MOVIE_SPLINE_TANGENT_OUT_SHIFT) |       \
     (0x01 << MOVIE_SPLINE_TANGENT_UNIFY_SHIFT))

/* Track flags, the reference IAnimTrack::EAnimTrackFlags. */
#define MOVIE_TRACK_LOOP (1 << 2)
#define MOVIE_TRACK_CYCLE (1 << 3)

typedef struct MovieVec2 {
    f32 x;
    f32 y;
} MovieVec2;

typedef struct MovieSplineKey {
    f32 time;
    i32 flags;
    MovieVec2 value;
    MovieVec2 ds; /* incoming tangent */
    MovieVec2 dd; /* outgoing tangent */
} MovieSplineKey;

typedef struct MovieFloatTrack {
    MovieSplineKey keys[MOVIE_SPLINE_MAX_KEYS];
    u32 key_count;
    bool modified;
    u8 ort;
    i32 track_flags;
    MovieVec2 default_value;
} MovieFloatTrack;

void movie_float_track_init(MovieFloatTrack *track);
/* LOOP and CYCLE wrap time past the last key (fmod by its time); anything
 * else holds the end values. */
void movie_float_track_set_flags(MovieFloatTrack *track, i32 flags);
/* The reference SetValue(time, value, bDefault): with is_default the empty
 * track value; otherwise sets the key within 0.01 of time, or inserts one that
 * keeps the curve shape there. False on NULL, a non-finite input or a full
 * track, with the track unchanged. */
bool movie_float_track_set_value(MovieFloatTrack *track, f32 time, f32 value, bool is_default);
/* The reference GetValue: the default y with no keys, else the curve value.
 * Recomputes tangents first when the keys changed. False on NULL or a
 * non-finite time. */
bool movie_float_track_get_value(MovieFloatTrack *track, f32 time, f32 *out_value);
/* The reference track SetKeyFlags: writes the flags only (the tangents are
 * recomputed on the next evaluation if the keys were already modified). */
bool movie_float_track_set_key_flags(MovieFloatTrack *track, u32 key, i32 flags);
u32 movie_float_track_key_count(const MovieFloatTrack *track);
const MovieSplineKey *movie_float_track_key(const MovieFloatTrack *track, u32 key);
