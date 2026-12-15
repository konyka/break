#pragma once

/* The reference Track View discrete tracks over TAnimTrack<KeyType> (the
 * reference AnimTrack.h): keys sorted on demand, the active key found by the
 * stateful GetActiveKey, and the bool, goto, event, console and select key
 * types. */

#include <core/types.h>

#define MOVIE_TRACK_MAX_KEYS 256u

/* The reference key string sizes (AnimKey.h). */
#define MOVIE_EVENT_NAME_SIZE 64u
#define MOVIE_CONSOLE_COMMAND_SIZE 64u
#define MOVIE_SELECT_NAME_SIZE 128u

typedef enum MovieKeyKind {
    MOVIE_KEY_BOOL = 0,     /* CBoolTrack: IBoolKey, time only */
    MOVIE_KEY_DISCRETE_FLOAT, /* CGototTrack: IDiscreteFloatKey */
    MOVIE_KEY_EVENT,        /* CEventTrack: IEventKey */
    MOVIE_KEY_CONSOLE,      /* CConsoleTrack: IConsoleKey */
    MOVIE_KEY_SELECT,       /* CSelectTrack: ISelectKey */
    MOVIE_KEY_SEQUENCE,     /* CSequenceTrack: ISequenceKey */
    MOVIE_KEY_LOOK_AT,      /* CLookAtTrack: ILookAtKey */
    MOVIE_KEY_SOUND,        /* CSoundTrack: ISoundKey */
    MOVIE_KEY_EXPRESSION,   /* CExprTrack: IExprKey */
    MOVIE_KEY_CHARACTER,    /* CCharacterTrack: ICharacterKey */
    MOVIE_KEY_MUSIC,        /* CMusicTrack: IMusicKey */
    MOVIE_KEY_CAPTURE,      /* CCaptureTrack: ICaptureKey */
} MovieKeyKind;

typedef enum MovieCaptureFormat {
    MOVIE_CAPTURE_TGA = 0,
    MOVIE_CAPTURE_JPG = 1,
    MOVIE_CAPTURE_BMP = 2,
    MOVIE_CAPTURE_HDR = 3,
} MovieCaptureFormat;

typedef struct MovieKey {
    f32 time;
    i32 flags;
    union {
        f32 discrete_value; /* m_fValue, -1 by default */
        struct {
            char event[MOVIE_EVENT_NAME_SIZE];
            char event_value[MOVIE_EVENT_NAME_SIZE];
            char animation[MOVIE_EVENT_NAME_SIZE];
            f32 duration;
        } event;
        char command[MOVIE_CONSOLE_COMMAND_SIZE];
        struct {
            char selection[MOVIE_SELECT_NAME_SIZE];
            f32 duration;
        } select;
        /* ISequenceKey: the sequence name, its duration, the override range
         * and bDoNotStop (keep the previous key's sequence playing). */
        struct {
            char selection[MOVIE_SELECT_NAME_SIZE];
            f32 duration;
            f32 start_time;
            f32 end_time;
            bool override_times;
            bool do_not_stop;
        } sequence;
        /* IExprKey: a morph target and its amplitude and blend times */
        struct {
            char name[MOVIE_SELECT_NAME_SIZE];
            f32 amplitude; /* 1 */
            f32 blend_in;  /* 0.5 */
            f32 hold;      /* 1 */
            f32 blend_out; /* 0.5 */
        } expression;
        /* ISoundKey */
        struct {
            char filename[MOVIE_SELECT_NAME_SIZE];
            f32 volume; /* 1 */
            u8 pan;     /* 127 */
            f32 in_radius;
            f32 out_radius;
            bool stream;
            bool is_3d;
            bool loop;
            bool voice;
            bool lip_sync; /* true */
            f32 duration;
            char description[32];
        } sound;
        /* ILookAtKey: the target node name, whether additional transforms
         * are allowed ("relative") and the ELookAtKeyBoneSet. */
        struct {
            char selection[MOVIE_SELECT_NAME_SIZE];
            f32 duration;
            bool allow_additional_transforms;
            i32 bone_set;
        } look_at;
        /* ICharacterKey: the animation, its length, the start offset into
         * it, the blend time, the speed multiplier, and loop / unload /
         * in place (do not move the root). */
        struct {
            char animation[MOVIE_EVENT_NAME_SIZE];
            f32 duration;
            f32 start_time;
            f32 blend_time; /* 0.2 */
            f32 speed;      /* 1 */
            bool loop;
            bool unload;
            bool in_place;
        } character;
        /* IMusicKey: SetMood (0) or VolumeRamp (1) and volramp_time. */
        struct {
            i32 type;
            char mood[MOVIE_EVENT_NAME_SIZE];
            f32 time;
        } music;
        /* ICaptureKey: format, duration, timeStep, folder and once. */
        struct {
            i32 format; /* MovieCaptureFormat */
            f32 duration;
            f32 time_step; /* 0.033 by default */
            char folder[256];
            bool once;
        } capture;
    } u;
} MovieKey;

/* SAnimContext::trackMask: zero enables every track, otherwise bit
 * (1u << EAnimTrackType). */
static inline bool movie_track_type_allowed(u32 mask, i32 type) {
    return mask == 0u || (type >= 0 && type < 32 && (mask & (1u << type)) != 0u);
}

typedef struct MovieTrack {
    MovieKey keys[MOVIE_TRACK_MAX_KEYS];
    u32 key_count;
    MovieKeyKind kind;
    i32 flags;
    bool modified;
    i32 current_key;
    f32 last_time;
    f32 default_discrete_value;
    /* m_timeRange: where a looping key's duration ends after the last key */
    f32 range_start;
    f32 range_end;
} MovieTrack;

/* m_currKey = 0, m_lastTime = -1, not modified; the goto default is -1;
 * the time range 0..0. */
void movie_track_init(MovieTrack *track, MovieKeyKind kind);
/* SetTimeRange */
void movie_track_set_time_range(MovieTrack *track, f32 start, f32 end);
/* The track flags (MOVIE_TRACK_LOOP / MOVIE_TRACK_CYCLE wrap the time in
 * movie_track_active_key). */
void movie_track_set_flags(MovieTrack *track, i32 flags);
/* CreateKey + SetKey: appends a copy of key with the given time and marks the
 * track for sorting. -1 when full or invalid. */
i32 movie_track_add_key(MovieTrack *track, const MovieKey *key);
bool movie_track_set_key(MovieTrack *track, u32 index, const MovieKey *key);
bool movie_track_remove_key(MovieTrack *track, u32 index);
u32 movie_track_key_count(const MovieTrack *track);
/* The key at index after any pending sort. */
const MovieKey *movie_track_key(MovieTrack *track, u32 index);
/* The reference GetActiveKey: the last key at or before time, or -1. With
 * LOOP or CYCLE the time wraps by fmod with the last key's end, its time plus
 * GetKeyInfo's duration: the select, sequence and sound key duration, a
 * character key's (length - start) / speed when it has an animation, a
 * VolumeRamp music key's volramp_time, a non-once capture key's duration,
 * and for a looping sound or character
 * key the time to the track's range end (the next key for keys before the
 * last); other kinds have none. And a time before the first
 * key right after a wrap gives the last key. Updates the track's current key
 * and last time like the reference. *out_key gets the active key when one is
 * found. */
i32 movie_track_active_key(MovieTrack *track, f32 time, MovieKey *out_key);
/* CBoolTrack::GetValue: true with no keys; otherwise true before an even
 * number of keys at or before time (each key toggles, starting true). */
bool movie_bool_track_value(MovieTrack *track, f32 time);
/* CGototTrack::SetValue(time, value, bDefault) / GetValue: a key within 0.01
 * of time is updated keeping its flags, else one is added; the value is the
 * last key at or before time, or the default (-1 until set). */
bool movie_discrete_float_track_set_value(MovieTrack *track, f32 time, f32 value,
                                          bool is_default);
f32 movie_discrete_float_track_value(MovieTrack *track, f32 time);
