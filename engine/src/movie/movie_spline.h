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
/* The loading path of TAnimSplineTrack<Vec2>::Serialize: appends a key with
 * its value (time, y), flags and in/out tangents as given and marks the track
 * modified, so the next evaluation runs comp_deriv over them (custom
 * tangents stay). False when full or not finite. */
bool movie_float_track_load_key(MovieFloatTrack *track, f32 time, MovieVec2 value, i32 flags,
                                MovieVec2 ds, MovieVec2 dd);
u32 movie_float_track_key_count(const MovieFloatTrack *track);
const MovieSplineKey *movie_float_track_key(const MovieFloatTrack *track, u32 key);

/* The reference Track View vector track: TAnimSplineTrack<Vec3> over
 * spline::TCBSpline<Vec3> (the reference TCBSpline.h), Hermite segments with
 * Kochanek-Bartels tangents and ease in/out. */
typedef struct MovieVec3 {
    f32 x;
    f32 y;
    f32 z;
} MovieVec3;

typedef struct MovieTcbKey {
    f32 time;
    i32 flags;
    MovieVec3 value;
    MovieVec3 ds;
    MovieVec3 dd;
    f32 tens;
    f32 cont;
    f32 bias;
    f32 easeto;
    f32 easefrom;
} MovieTcbKey;

typedef struct MovieVec3Track {
    MovieTcbKey keys[MOVIE_SPLINE_MAX_KEYS];
    u32 key_count;
    bool modified;
    u8 ort;
    i32 track_flags;
    f32 range_start;
    f32 range_end;
    MovieVec3 default_value;
} MovieVec3Track;

/* The key controls a track key gets from an ITcbKey (all zero by default). */
typedef struct MovieTcbControls {
    f32 tens;
    f32 cont;
    f32 bias;
    f32 easeto;
    f32 easefrom;
} MovieTcbControls;

void movie_vec3_track_init(MovieVec3Track *track);
/* Like the reference SetFlags and SetTimeRange, these do not mark the keys
 * modified: tangents already computed stay until the next key change. */
void movie_vec3_track_set_flags(MovieVec3Track *track, i32 flags);
/* The sequence time range (used by closed, LOOP, tracks for the end keys). */
void movie_vec3_track_set_range(MovieVec3Track *track, f32 start, f32 end);
/* The reference SetValue / SetKeyAtTime with an ITcbKey carrying controls
 * (NULL = the all-zero defaults): updates the key within 0.01 of time
 * (keeping its flags) or inserts one with zero tangents and flags 0. False
 * on NULL, non-finite input or a full track, with the track unchanged. */
bool movie_vec3_track_set_value(MovieVec3Track *track, f32 time, MovieVec3 value,
                                const MovieTcbControls *controls, bool is_default);
bool movie_vec3_track_get_value(MovieVec3Track *track, f32 time, MovieVec3 *out_value);
bool movie_vec3_track_set_key_flags(MovieVec3Track *track, u32 key, i32 flags);
u32 movie_vec3_track_key_count(const MovieVec3Track *track);
const MovieTcbKey *movie_vec3_track_key(const MovieVec3Track *track, u32 key);

/* The reference Track View rotation track: TAnimSplineTrack<Quat> over
 * spline::TCBQuatSpline (the reference TCBSpline.h): squad between key
 * rotations with Kochanek-Bartels tangent quaternions. */
typedef struct MovieQuat {
    f32 w;
    f32 x;
    f32 y;
    f32 z;
} MovieQuat;

typedef struct MovieQuatKey {
    f32 time;
    i32 flags;
    MovieQuat value;
    MovieQuat ds;
    MovieQuat dd;
    f32 tens;
    f32 cont;
    f32 bias;
    f32 easeto;
    f32 easefrom;
} MovieQuatKey;

typedef struct MovieQuatTrack {
    MovieQuatKey keys[MOVIE_SPLINE_MAX_KEYS];
    u32 key_count;
    bool modified;
    u8 ort;
    i32 track_flags;
    f32 range_start;
    f32 range_end;
    MovieQuat default_value;
} MovieQuatTrack;

/* The default value is the identity, like the reference constructor. */
void movie_quat_track_init(MovieQuatTrack *track);
void movie_quat_track_set_flags(MovieQuatTrack *track, i32 flags);
void movie_quat_track_set_range(MovieQuatTrack *track, f32 start, f32 end);
bool movie_quat_track_set_value(MovieQuatTrack *track, f32 time, MovieQuat value,
                                const MovieTcbControls *controls, bool is_default);
/* Squad between the keys, normalized. As in the reference, the tangent
 * flags have no effect (TCBQuatSpline::interp_keys and compKeyDeriv ignore
 * them). */
bool movie_quat_track_get_value(MovieQuatTrack *track, f32 time, MovieQuat *out_value);
u32 movie_quat_track_key_count(const MovieQuatTrack *track);
const MovieQuatKey *movie_quat_track_key(const MovieQuatTrack *track, u32 key);

/* Quat::CreateSquadRev, including rotations beyond 2pi. */
MovieQuat movie_quat_squad_rev(f32 angle, MovieVec3 axis, MovieQuat p, MovieQuat a, MovieQuat b,
                               MovieQuat q, f32 t);

/* The legacy TCBAngleAxisSpline: relative angle-axis inputs converted to
 * cumulative absolute quaternions before TCB tangent computation. */
typedef struct MovieAngleAxisKey {
    f32 time;
    i32 flags;
    f32 angle;
    MovieVec3 axis;
    MovieQuat value;
    MovieQuat ds;
    MovieQuat dd;
    f32 tens;
    f32 cont;
    f32 bias;
    f32 easeto;
    f32 easefrom;
} MovieAngleAxisKey;

typedef struct MovieAngleAxisTrack {
    MovieAngleAxisKey keys[MOVIE_SPLINE_MAX_KEYS];
    u32 key_count;
    bool modified;
    u8 ort;
    i32 track_flags;
    f32 range_start;
    f32 range_end;
    MovieQuat default_value;
} MovieAngleAxisTrack;

void movie_angle_axis_track_init(MovieAngleAxisTrack *track);
void movie_angle_axis_track_set_flags(MovieAngleAxisTrack *track, i32 flags);
void movie_angle_axis_track_set_range(MovieAngleAxisTrack *track, f32 start, f32 end);
bool movie_angle_axis_track_set_value(MovieAngleAxisTrack *track, f32 time, f32 angle,
                                      MovieVec3 axis, const MovieTcbControls *controls,
                                      bool is_default);
bool movie_angle_axis_track_get_value(MovieAngleAxisTrack *track, f32 time, MovieQuat *out_value);
u32 movie_angle_axis_track_key_count(const MovieAngleAxisTrack *track);
const MovieAngleAxisKey *movie_angle_axis_track_key(MovieAngleAxisTrack *track, u32 key);
