#include "movie_track.h"

#include "movie_spline.h"

#include <math.h>
#include <string.h>

/* The reference MIN_TIME_PRECISION (GotoTrack.cpp). */
#define MOVIE_TRACK_TIME_PRECISION 0.01f

void movie_track_init(MovieTrack *track, MovieKeyKind kind) {
    if (!track) return;
    memset(track, 0, sizeof(*track));
    track->kind = kind;
    track->current_key = 0;
    track->last_time = -1.0f;
    track->default_discrete_value = -1.0f;
}

void movie_track_set_time_range(MovieTrack *track, f32 start, f32 end) {
    if (!track || !isfinite(start) || !isfinite(end)) return;
    track->range_start = start;
    track->range_end = end;
}

void movie_track_set_flags(MovieTrack *track, i32 flags) {
    if (track) track->flags = flags;
}

/* SortKeys: the reference std::sort on time; stable here. */
static void check_valid(MovieTrack *t) {
    if (!t->modified) return;
    for (u32 i = 1u; i < t->key_count; ++i) {
        MovieKey key = t->keys[i];
        u32 j = i;
        while (j > 0u && t->keys[j - 1u].time > key.time) {
            t->keys[j] = t->keys[j - 1u];
            --j;
        }
        t->keys[j] = key;
    }
    t->modified = false;
}

static bool key_valid(const MovieTrack *t, const MovieKey *key) {
    if (!isfinite(key->time)) return false;
    switch (t->kind) {
    case MOVIE_KEY_DISCRETE_FLOAT:
        return isfinite(key->u.discrete_value);
    case MOVIE_KEY_EVENT:
        return isfinite(key->u.event.duration) &&
               memchr(key->u.event.event, 0, sizeof(key->u.event.event)) &&
               memchr(key->u.event.event_value, 0, sizeof(key->u.event.event_value)) &&
               memchr(key->u.event.animation, 0, sizeof(key->u.event.animation));
    case MOVIE_KEY_CONSOLE:
        return memchr(key->u.command, 0, sizeof(key->u.command)) != NULL;
    case MOVIE_KEY_SELECT:
        return isfinite(key->u.select.duration) &&
               memchr(key->u.select.selection, 0, sizeof(key->u.select.selection));
    case MOVIE_KEY_EXPRESSION:
        return isfinite(key->u.expression.amplitude) && isfinite(key->u.expression.blend_in) &&
               isfinite(key->u.expression.hold) && isfinite(key->u.expression.blend_out) &&
               memchr(key->u.expression.name, 0, sizeof(key->u.expression.name));
    case MOVIE_KEY_SOUND:
        return isfinite(key->u.sound.duration) && isfinite(key->u.sound.volume) &&
               isfinite(key->u.sound.in_radius) && isfinite(key->u.sound.out_radius) &&
               memchr(key->u.sound.filename, 0, sizeof(key->u.sound.filename)) &&
               memchr(key->u.sound.description, 0, sizeof(key->u.sound.description));
    case MOVIE_KEY_CHARACTER:
        return isfinite(key->u.character.duration) && isfinite(key->u.character.start_time) &&
               isfinite(key->u.character.blend_time) && isfinite(key->u.character.speed) &&
               memchr(key->u.character.animation, 0, sizeof(key->u.character.animation));
    case MOVIE_KEY_CAPTURE:
        return isfinite(key->u.capture.duration) && isfinite(key->u.capture.time_step) &&
               memchr(key->u.capture.folder, 0, sizeof(key->u.capture.folder));
    case MOVIE_KEY_MUSIC:
        return isfinite(key->u.music.time) &&
               memchr(key->u.music.mood, 0, sizeof(key->u.music.mood));
    case MOVIE_KEY_LOOK_AT:
        return isfinite(key->u.look_at.duration) &&
               memchr(key->u.look_at.selection, 0, sizeof(key->u.look_at.selection));
    case MOVIE_KEY_SEQUENCE:
        return isfinite(key->u.sequence.duration) && isfinite(key->u.sequence.start_time) &&
               isfinite(key->u.sequence.end_time) &&
               memchr(key->u.sequence.selection, 0, sizeof(key->u.sequence.selection));
    case MOVIE_KEY_BOOL:
    default:
        return true;
    }
}

i32 movie_track_add_key(MovieTrack *track, const MovieKey *key) {
    if (!track || !key || track->key_count >= MOVIE_TRACK_MAX_KEYS || !key_valid(track, key)) {
        return -1;
    }
    track->keys[track->key_count] = *key;
    track->modified = true;
    return (i32)track->key_count++;
}

bool movie_track_set_key(MovieTrack *track, u32 index, const MovieKey *key) {
    if (!track || !key || index >= track->key_count || !key_valid(track, key)) return false;
    track->keys[index] = *key;
    track->modified = true;
    return true;
}

bool movie_track_remove_key(MovieTrack *track, u32 index) {
    if (!track || index >= track->key_count) return false;
    memmove(&track->keys[index], &track->keys[index + 1u],
            (track->key_count - index - 1u) * sizeof(track->keys[0]));
    track->key_count--;
    track->modified = true;
    return true;
}

u32 movie_track_key_count(const MovieTrack *track) { return track ? track->key_count : 0u; }

const MovieKey *movie_track_key(MovieTrack *track, u32 index) {
    if (!track || index >= track->key_count) return NULL;
    check_valid(track);
    return &track->keys[index];
}

/* A looping key lasts until the next key or the track's range end
 * (CSoundTrack / CCharacterTrack::GetKeyInfo). */
static f32 loop_duration(const MovieTrack *t, u32 index) {
    const f32 last = index + 1u < t->key_count ? t->keys[index + 1u].time : t->range_end;
    return last - t->keys[index].time;
}

/* GetKeyInfo's duration */
static f32 key_duration(const MovieTrack *t, u32 index) {
    const MovieKey *k = &t->keys[index];
    switch (t->kind) {
    case MOVIE_KEY_SELECT:
        return k->u.select.duration;
    case MOVIE_KEY_SEQUENCE:
        return k->u.sequence.duration;
    case MOVIE_KEY_SOUND:
        return k->u.sound.loop ? loop_duration(t, index) : k->u.sound.duration;
    case MOVIE_KEY_MUSIC:
        return k->u.music.type == 1 ? k->u.music.time : 0.0f;
    case MOVIE_KEY_CAPTURE:
        return k->u.capture.once ? 0.0f : k->u.capture.duration;
    case MOVIE_KEY_CHARACTER:
        if (!k->u.character.animation[0]) return 0.0f;
        if (k->u.character.loop) return loop_duration(t, index);
        return (k->u.character.duration - k->u.character.start_time) / k->u.character.speed;
    default:
        return 0.0f;
    }
}

i32 movie_track_active_key(MovieTrack *track, f32 time, MovieKey *out_key) {
    i32 nkeys;
    bool wrapped = false;
    if (!track || !out_key || !isfinite(time)) return -1;
    check_valid(track);
    nkeys = (i32)track->key_count;
    if (nkeys == 0) {
        track->last_time = time;
        track->current_key = -1;
        return track->current_key;
    }
    if ((track->flags & MOVIE_TRACK_CYCLE) || (track->flags & MOVIE_TRACK_LOOP)) {
        const f32 end_time =
            track->keys[nkeys - 1].time + key_duration(track, (u32)(nkeys - 1));
        time = fmodf(time, end_time);
        if (time < track->last_time) wrapped = true;
    }
    track->last_time = time;
    if (track->keys[0].time > time) {
        if (wrapped) {
            track->current_key = nkeys - 1;
            *out_key = track->keys[track->current_key];
        } else {
            track->current_key = -1;
        }
        return track->current_key;
    }
    if (track->current_key < 0) track->current_key = 0;
    for (i32 pass = 0; pass < 2; ++pass) {
        for (i32 i = pass == 0 ? track->current_key : 0; i < nkeys; ++i) {
            if (time >= track->keys[i].time) {
                if (i >= nkeys - 1 || time < track->keys[i + 1].time) {
                    track->current_key = i;
                    *out_key = track->keys[i];
                    return i;
                }
            } else {
                break;
            }
        }
    }
    track->current_key = -1;
    return -1;
}

bool movie_bool_track_value(MovieTrack *track, f32 time) {
    u32 key = 0u;
    if (!track) return true;
    check_valid(track);
    if (track->key_count < 1u) return true;
    while (key < track->key_count && time >= track->keys[key].time) key++;
    return !(key & 1u);
}

bool movie_discrete_float_track_set_value(MovieTrack *track, f32 time, f32 value,
                                          bool is_default) {
    MovieKey key;
    if (!track || track->kind != MOVIE_KEY_DISCRETE_FLOAT || !isfinite(time) ||
        !isfinite(value)) {
        return false;
    }
    if (is_default) {
        track->default_discrete_value = value;
        return true;
    }
    memset(&key, 0, sizeof(key));
    key.time = time;
    key.u.discrete_value = value;
    for (u32 i = 0u; i < track->key_count; ++i) {
        if (fabsf(track->keys[i].time - time) < MOVIE_TRACK_TIME_PRECISION) {
            key.flags = track->keys[i].flags;
            return movie_track_set_key(track, i, &key);
        }
    }
    return movie_track_add_key(track, &key) >= 0;
}

f32 movie_discrete_float_track_value(MovieTrack *track, f32 time) {
    f32 value;
    if (!track) return -1.0f;
    value = track->default_discrete_value;
    if (track->key_count < 1u) return value;
    check_valid(track);
    for (u32 i = 0u; i < track->key_count; ++i) {
        if (time >= track->keys[i].time) {
            value = track->keys[i].u.discrete_value;
        } else {
            break;
        }
    }
    return value;
}
