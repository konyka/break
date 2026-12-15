#include "movie_entity_node.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

void movie_entity_node_init(MovieEntityNode *node, const MovieEntityNodeHooks *hooks) {
    if (!node) return;
    memset(node, 0, sizeof(*node));
    for (u32 i = 0u; i < 3u; ++i) {
        movie_float_track_init(&node->tracks.position[i]);
        movie_float_track_init(&node->tracks.rotation[i]);
        movie_float_track_init(&node->tracks.scale[i]);
    }
    for (u32 i = 0u; i < 4u; ++i) movie_float_track_init(&node->tracks.noise[i]);
    movie_track_init(&node->tracks.visible, MOVIE_KEY_BOOL);
    movie_track_init(&node->tracks.look_at, MOVIE_KEY_LOOK_AT);
    movie_track_init(&node->tracks.events, MOVIE_KEY_EVENT);
    movie_track_init(&node->tracks.face, MOVIE_KEY_SELECT);
    if (hooks) node->hooks = *hooks;
    node->scale.x = node->scale.y = node->scale.z = 1.0f;
    node->rotate.w = 1.0f;
    node->visible = true;
    node->time = 0.0f;
    node->last_event_key = -1;
    for (u32 i = 0u; i < MOVIE_ENTITY_CHARACTER_LAYERS; ++i) node->last_character_key[i] = -1;
    node->look_at_allow_additional = true;
    node->look_at_bone_set = MOVIE_LOOK_AT_HEAD_EYES;
}

static void sound_info_init(MovieEntitySound *info) {
    memset(info, 0, sizeof(*info));
    info->last_key = -1;
}

/* ReleaseSounds */
static void release_sounds(MovieEntityNode *node) {
    for (u32 i = 0u; i < node->tracks.sound_count; ++i) {
        MovieEntitySound *info = &node->sounds[i];
        if (info->sound && node->sound_hooks.stop) node->sound_hooks.stop(node->sound_hooks.user, info->sound);
        info->sound = 0u;
        info->last_key = -1;
        info->last_filename[0] = '\0';
    }
}

i32 movie_entity_node_add_sound_track(MovieEntityNode *node) {
    u32 index;
    if (!node || node->tracks.sound_count >= MOVIE_ENTITY_SOUND_TRACKS) return -1;
    index = node->tracks.sound_count++;
    movie_track_init(&node->tracks.sounds[index], MOVIE_KEY_SOUND);
    sound_info_init(&node->sounds[index]);
    return (i32)index;
}

i32 movie_entity_node_add_expression_track(MovieEntityNode *node) {
    u32 index;
    if (!node || node->tracks.expression_count >= MOVIE_ENTITY_EXPRESSION_TRACKS) return -1;
    index = node->tracks.expression_count++;
    movie_track_init(&node->tracks.expressions[index], MOVIE_KEY_EXPRESSION);
    return (i32)index;
}

/* AnimateExpressionTrack: every key, since expressions overlap. The
 * reference's StopExpressions at the start of Animate stops the morphs it
 * remembered, but its insert is commented out, so it never stops any; not
 * ported. */
static void animate_expressions(MovieEntityNode *node, MovieTrack *track, f32 time) {
    const u32 count = movie_track_key_count(track);
    for (u32 i = 0u; i < count; ++i) {
        const MovieKey *key = movie_track_key(track, i);
        const f32 length =
            key->u.expression.blend_in + key->u.expression.hold + key->u.expression.blend_out;
        const f32 offset = time - key->time;
        if (!key->u.expression.name[0]) return;
        if (key->time > time || offset >= length) continue;
        if (node->expression_hooks.morph) {
            node->expression_hooks.morph(node->expression_hooks.user, key, offset);
        }
    }
}

/* ApplySoundKey */
static void apply_sound_key(MovieEntityNode *node, u32 layer, i32 current, MovieKey *key,
                            f32 time) {
    MovieEntitySound *info = &node->sounds[layer];
    const MovieSoundHooks *h = &node->sound_hooks;
    bool new_sound = false;
    i32 offset;
    if (current == -1) {
        if (info->sound) {
            if (h->stop) h->stop(h->user, info->sound);
            info->sound = 0u;
        }
        return;
    }
    if (info->last_key == current) return;
    if (info->sound) {
        if (h->stop) h->stop(h->user, info->sound);
        info->sound = 0u;
    }
    /* the sound was just dropped, so a new one is always made (the
     * reference also checks for a new filename, which this makes moot) */
    if (key->u.sound.filename[0]) {
        i32 length = 0;
        info->sound = h->create ? h->create(h->user, key, &length) : 0u;
        if (info->sound) {
            info->length_ms = length;
            info->is_3d = key->u.sound.is_3d;
            if (length > 0) key->u.sound.duration = ((f32)length + 10.0f) / 1000.0f;
            (void)movie_track_set_key(&node->tracks.sounds[layer], (u32)current, key);
        }
        snprintf(info->last_filename, sizeof(info->last_filename), "%s", key->u.sound.filename);
        new_sound = true;
    }
    if (!info->sound) return;
    {
        const f32 ms = (time - key->time) * 1000.0f;
        offset = ms >= 2147483648.0f ? INT32_MAX : ms < -2147483648.0f ? INT32_MIN : (i32)ms;
    }
    if (info->length_ms != 0 && offset > info->length_ms && !key->u.sound.loop) new_sound = false;
    if (h->start) {
        h->start(h->user, info->sound, key,
                 offset > 30 && offset < info->length_ms ? offset : -1, new_sound);
    }
}

static void animate_sounds(MovieEntityNode *node, f32 time, bool single_frame) {
    for (u32 i = 0u; i < node->tracks.sound_count; ++i) {
        MovieTrack *track = &node->tracks.sounds[i];
        MovieEntitySound *info = &node->sounds[i];
        MovieKey key;
        i32 index;
        if (movie_track_key_count(track) == 0u) continue;
        memset(&key, 0, sizeof(key));
        index = movie_track_active_key(track, time, &key);
        if (!key.u.sound.loop && key.time + key.u.sound.duration < time) index = -1;
        if (index != info->last_key || key.time == time || index == -1 || single_frame) {
            apply_sound_key(node, i, index, &key, time);
        } else if (info->sound && info->is_3d && node->sound_hooks.update) {
            node->sound_hooks.update(node->sound_hooks.user, info->sound);
        }
        info->last_key = index;
    }
}

i32 movie_entity_node_add_character_track(MovieEntityNode *node) {
    u32 index;
    if (!node || node->tracks.character_count >= MOVIE_ENTITY_CHARACTER_TRACKS) return -1;
    index = node->tracks.character_count++;
    movie_track_init(&node->tracks.characters[index], MOVIE_KEY_CHARACTER);
    return (i32)index;
}

/* ReleaseAllAnims; a facial instance means a character. */
static void release_all_anims(MovieEntityNode *node) {
    const bool character = node->character_hooks.start != NULL;
    if (character && node->playing_animations > 0) {
        for (u32 i = 0u; i < MOVIE_ENTITY_CHARACTER_LAYERS; ++i) {
            node->playing_animation_at_layer[i] = false;
        }
        if (node->character_hooks.stop) {
            node->character_hooks.stop(node->character_hooks.user, node->was_driven_motion);
        }
        node->playing_animations = 0;
    }
    if (node->face_hooks.stop) node->face_hooks.stop(node->face_hooks.user);
}

/* PrepareAnimations: needs the character's animation set. */
static void prepare_animations(MovieEntityNode *node) {
    const MovieCharacterHooks *h = &node->character_hooks;
    if (!h->duration) return;
    for (u32 i = 0u; i < node->tracks.character_count; ++i) {
        MovieTrack *track = &node->tracks.characters[i];
        for (u32 k = 0u; k < movie_track_key_count(track); ++k) {
            MovieKey key = *movie_track_key(track, k);
            f32 duration;
            if (h->duration(h->user, key.u.character.animation, &duration) &&
                duration != key.u.character.duration) {
                key.u.character.duration = duration;
                (void)movie_track_set_key(track, k, &key);
            }
        }
    }
    if (node->tracks.has_face && node->face_hooks.load) {
        MovieTrack *track = &node->tracks.face;
        for (u32 k = 0u; k < movie_track_key_count(track); ++k) {
            MovieKey key = *movie_track_key(track, k);
            f32 length;
            if (node->face_hooks.load(node->face_hooks.user, key.u.select.selection, &length)) {
                key.u.select.duration = length;
                (void)movie_track_set_key(track, k, &key);
            }
        }
    }
}

/* AnimateCharacterTrack */
static void animate_character(MovieEntityNode *node, MovieTrack *track, f32 time, f32 dt,
                              u32 layer) {
    const MovieCharacterHooks *h = &node->character_hooks;
    MovieKey key;
    bool active = false;
    i32 index;
    if (!h->start) return;
    memset(&key, 0, sizeof(key));
    key.u.character.blend_time = 0.2f;
    key.u.character.speed = 1.0f;
    index = movie_track_active_key(track, time, &key);
    if (index != node->last_character_key[layer] || key.time == time || time < node->time) {
        const f32 t = key.u.character.start_time + (time - key.time) * key.u.character.speed;
        node->last_character_key[layer] = index;
        if (key.u.character.animation[0] && (t < key.u.character.duration || key.u.character.loop)) {
            f32 duration;
            if (node->playing_animations == 0) {
                node->was_driven_motion = h->driven_motion && h->driven_motion(h->user);
            }
            h->start(h->user, &key, (i32)layer);
            node->playing_animation_at_layer[layer] = true;
            node->playing_animations++;
            if (h->duration && h->duration(h->user, key.u.character.animation, &duration) &&
                duration != key.u.character.duration) {
                key.u.character.duration = duration;
                (void)movie_track_set_key(track, (u32)index, &key);
            }
        }
    }
    if (index >= 0) {
        f32 t = key.u.character.start_time + (time - key.time) * key.u.character.speed;
        const f32 duration = key.u.character.duration;
        if ((t < duration || key.u.character.loop) && duration > 0.0f) {
            active = true;
            if (key.u.character.loop) t = fmodf(t, duration);
            if (h->seek) h->seek(h->user, (i32)layer, t / duration, dt > 0.0001f && duration > 0.0001f);
        }
    }
    if (!active && node->playing_animation_at_layer[layer]) {
        node->playing_animation_at_layer[layer] = false;
        node->playing_animations--;
        if (node->playing_animations == 0 && h->stop) h->stop(h->user, node->was_driven_motion);
    }
}

static void clear_look_at(MovieEntityNode *node) {
    node->look_at_target[0] = '\0';
    node->look_at_entity = 0u;
    node->look_at_allow_additional = true;
    node->look_at_bone_set = MOVIE_LOOK_AT_HEAD_EYES;
}

void movie_entity_node_reset(MovieEntityNode *node) {
    if (!node) return;
    node->last_event_key = -1;
    for (u32 i = 0u; i < MOVIE_ENTITY_CHARACTER_LAYERS; ++i) node->last_character_key[i] = -1;
    clear_look_at(node);
    release_sounds(node);
    release_all_anims(node);
}

void movie_entity_node_activate(MovieEntityNode *node) {
    if (!node) return;
    prepare_animations(node);
    clear_look_at(node);
}

/* AnimateFacialSequence */
static void animate_face(MovieEntityNode *node, f32 time) {
    const MovieFaceHooks *h = &node->face_hooks;
    MovieKey key;
    f32 length = 0.0f;
    f32 t;
    const i32 index = movie_track_active_key(&node->tracks.face, time, &key);
    if (index < 0 || !h->load || !h->load(h->user, key.u.select.selection, &length)) return;
    key.u.select.duration = length;
    movie_track_set_key(&node->tracks.face, (u32)index, &key);
    t = time - key.time;
    if (t <= key.u.select.duration) {
        if (!(h->is_playing && h->is_playing(h->user, key.u.select.selection)) && h->play_paused) {
            h->play_paused(h->user, key.u.select.selection);
        }
        if (h->seek) h->seek(h->user, t);
    } else if (h->is_playing && h->is_playing(h->user, key.u.select.selection) && h->stop) {
        h->stop(h->user);
    }
}

/* SelectLookIKBlends */
static void look_ik_blends(MovieLookAtBoneSet set, f32 blends[5]) {
    static const f32 kEyes[5] = {0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
    static const f32 kSpine[5] = {0.04f, 0.06f, 0.08f, 0.15f, 0.60f};
    static const f32 kHead[5] = {0.0f, 0.0f, 0.0f, 0.0f, 0.60f};
    const f32 *src = set == MOVIE_LOOK_AT_EYES ? kEyes
                     : set == MOVIE_LOOK_AT_SPINE_HEAD_EYES ? kSpine
                                                            : kHead;
    memcpy(blends, src, 5u * sizeof(f32));
}

/* AnimateLookAt */
static void animate_look_at(MovieEntityNode *node, f32 time) {
    MovieKey key;
    u32 entity = 0u;
    bool allow = true;
    MovieLookAtBoneSet set = MOVIE_LOOK_AT_HEAD_EYES;
    const i32 index = movie_track_active_key(&node->tracks.look_at, time, &key);
    if (index >= 0) {
        allow = key.u.look_at.allow_additional_transforms;
        set = (MovieLookAtBoneSet)key.u.look_at.bone_set;
        if ((node->look_at_target[0] && !node->look_at_entity) ||
            strcmp(key.u.look_at.selection, node->look_at_target) != 0) {
            snprintf(node->look_at_target, sizeof(node->look_at_target), "%s",
                     key.u.look_at.selection);
            entity = node->look_at_hooks.find_entity
                         ? node->look_at_hooks.find_entity(node->look_at_hooks.user,
                                                           key.u.look_at.selection)
                         : 0u;
        } else {
            entity = node->look_at_entity;
        }
    } else {
        node->look_at_target[0] = '\0';
    }
    node->look_at_entity = entity;
    node->look_at_allow_additional = allow;
    node->look_at_bone_set = set;
    if (node->look_at_hooks.look_at) {
        f32 blends[5];
        look_ik_blends(node->look_at_bone_set, blends);
        node->look_at_hooks.look_at(node->look_at_hooks.user, node->look_at_entity,
                                    node->look_at_allow_additional, blends);
    }
}

void movie_entity_node_still_update(MovieEntityNode *node) {
    if (!node || !node->tracks.has_look_at || movie_track_key_count(&node->tracks.look_at) == 0u) {
        return;
    }
    animate_look_at(node, node->time);
}

/* Vec3 operator== in the reference is exact. */
static bool v3_eq(MovieVec3 a, MovieVec3 b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

/* Quat operator== in the reference: IsEquivalent with e = 0.0000001,
 * either sign of q. */
static bool q_eq(MovieQuat a, MovieQuat b) {
    const f32 e = 0.0000001f;
    const bool same = fabsf(a.x - b.x) <= e && fabsf(a.y - b.y) <= e && fabsf(a.z - b.z) <= e &&
                      fabsf(a.w - b.w) <= e;
    const bool negated = fabsf(a.x + b.x) <= e && fabsf(a.y + b.y) <= e &&
                         fabsf(a.z + b.z) <= e && fabsf(a.w + b.w) <= e;
    return same || negated;
}

/* (rotate * !old).v, the vector part used by pe_action_set_velocity. */
static MovieVec3 angular_delta(MovieQuat q, MovieQuat old) {
    MovieVec3 delta;
    delta.x = -q.w * old.x + q.x * old.w - q.y * old.z + q.z * old.y;
    delta.y = -q.w * old.y + q.y * old.w - q.z * old.x + q.x * old.z;
    delta.z = -q.w * old.z + q.z * old.w - q.x * old.y + q.y * old.x;
    return delta;
}

/* CCompoundSplineTrack::GetValue(time, Vec3): each sub-track fills its
 * component; an empty sub-track gives its default (0). */
static MovieVec3 compound_value(MovieFloatTrack tracks[3], f32 time) {
    f32 v[3] = {0.0f, 0.0f, 0.0f};
    for (u32 i = 0u; i < 3u; ++i) (void)movie_float_track_get_value(&tracks[i], time, &v[i]);
    return (MovieVec3){v[0], v[1], v[2]};
}

static u32 compound_keys(MovieFloatTrack tracks[3]) {
    return movie_float_track_key_count(&tracks[0]) + movie_float_track_key_count(&tracks[1]) +
           movie_float_track_key_count(&tracks[2]);
}

/* Quat::SetRotationXYZ */
static MovieQuat rotation_xyz(f32 ax, f32 ay, f32 az) {
    const f32 sx = sinf(ax * 0.5f), cx = cosf(ax * 0.5f);
    const f32 sy = sinf(ay * 0.5f), cy = cosf(ay * 0.5f);
    const f32 sz = sinf(az * 0.5f), cz = cosf(az * 0.5f);
    MovieQuat q;
    q.w = cx * cy * cz + sx * sy * sz;
    q.x = cz * cy * sx - sz * sy * cx;
    q.y = cz * sy * cx + sz * cy * sx;
    q.z = sz * cy * cx - cz * sy * sx;
    return q;
}

/* CAnimEntityNode::Noise::Get */
static MovieVec3 noise_at(const MovieNoise *noise, f32 time, f32 amp, f32 freq) {
    const f32 phase = time * freq;
    MovieVec3 n;
    n.x = movie_noise_1d(noise, phase + 15.0f * freq) * amp;
    n.y = movie_noise_1d(noise, phase + 55.1f * freq) * amp;
    n.z = movie_noise_1d(noise, phase + 101.2f * freq) * amp;
    return n;
}

void movie_entity_node_animate(MovieEntityNode *node, f32 time, bool resetting) {
    movie_entity_node_animate_frame(node, time, 0.0f, false, resetting);
}

void movie_entity_node_animate_frame(MovieEntityNode *node, f32 time, f32 dt, bool single_frame,
                                     bool resetting) {
    MovieVec3 pos, scale, entity_pos, entity_scale;
    MovieQuat rotate, entity_rotate;
    bool pos_modified, angles_modified, scale_modified;
    if (!node || !isfinite(time)) return;
    pos = node->pos;
    rotate = node->rotate;
    scale = node->scale;
    entity_pos = node->pos;
    entity_rotate = node->rotate;
    entity_scale = node->scale;
    if (node->hooks.get_transform) {
        node->hooks.get_transform(node->hooks.user, &entity_pos, &entity_rotate, &entity_scale);
    }
    pos_modified = !v3_eq(entity_pos, node->pos);
    angles_modified = !q_eq(entity_rotate, node->rotate);
    scale_modified = !v3_eq(entity_scale, node->scale);

    if (movie_track_type_allowed(node->track_mask, 5) && node->tracks.has_position &&
        compound_keys(node->tracks.position) > 0u) {
        pos = compound_value(node->tracks.position, time);
        if (!v3_eq(pos, node->pos)) pos_modified = true;
    }
    if (movie_track_type_allowed(node->track_mask, 6) && node->tracks.has_rotation &&
        compound_keys(node->tracks.rotation) > 0u) {
        const MovieVec3 deg = compound_value(node->tracks.rotation, time);
        const f32 k = 3.14159265358979323846f / 180.0f;
        rotate = rotation_xyz(deg.x * k, deg.y * k, deg.z * k);
        if (!q_eq(rotate, node->rotate)) angles_modified = true;
    }
    if (movie_track_type_allowed(node->track_mask, 5) && node->tracks.has_scale &&
        compound_keys(node->tracks.scale) > 0u) {
        scale = compound_value(node->tracks.scale, time);
        if (scale.x < 0.01 || scale.y < 0.01 || scale.z < 0.01) scale = node->scale;
        if (!v3_eq(scale, node->scale)) scale_modified = true;
    }
    if (movie_track_type_allowed(node->track_mask, 23) && node->tracks.has_noise && node->noise) {
        /* CCompoundSplineTrack::GetValue(Vec4), skipped without keys */
        u32 keys = 0u;
        f32 v[4] = {0.0f, 0.0f, 0.0f, 0.0f};
        for (u32 i = 0u; i < 4u; ++i) keys += movie_float_track_key_count(&node->tracks.noise[i]);
        if (keys > 0u) {
            for (u32 i = 0u; i < 4u; ++i) (void)movie_float_track_get_value(&node->tracks.noise[i], time, &v[i]);
            if (v[0] != 0.0f) {
                const MovieVec3 n = noise_at(node->noise, time, v[0], v[1]);
                pos.x += n.x;
                pos.y += n.y;
                pos.z += n.z;
                if (!v3_eq(pos, node->pos)) pos_modified = true;
            }
            if (v[2] != 0.0f) {
                const f32 to_deg = 180.0f / 3.14159265358979323846f;
                const f32 to_rad = 3.14159265358979323846f / 180.0f;
                MovieVec3 a = movie_angles_xyz(rotate);
                const MovieVec3 n = noise_at(node->noise, time, v[2], v[3]);
                a.x = (a.x * to_deg + n.x) * to_rad;
                a.y = (a.y * to_deg + n.y) * to_rad;
                a.z = (a.z * to_deg + n.z) * to_rad;
                rotate = rotation_xyz(a.x, a.y, a.z);
                if (!q_eq(rotate, node->rotate)) angles_modified = true;
            }
        }
    }
    if (movie_track_type_allowed(node->track_mask, 8) && node->tracks.has_events &&
        movie_track_key_count(&node->tracks.events) > 0u && !resetting) {
        MovieKey key;
        const i32 index = movie_track_active_key(&node->tracks.events, time, &key);
        if (index != node->last_event_key || (index >= 0 && key.time == time)) {
            node->last_event_key = index;
            if (index >= 0 && node->hooks.event) node->hooks.event(node->hooks.user, &key);
        }
    }
    if (movie_track_type_allowed(node->track_mask, 16) && node->tracks.has_look_at &&
        movie_track_key_count(&node->tracks.look_at) > 0u && !resetting) {
        animate_look_at(node, time);
    }
    if (movie_track_type_allowed(node->track_mask, 11) && !resetting) animate_sounds(node, time, single_frame);
    if (movie_track_type_allowed(node->track_mask, 12) && !resetting) {
        for (u32 i = 0u; i < node->tracks.expression_count; ++i) {
            if (movie_track_key_count(&node->tracks.expressions[i]) > 0u) {
                animate_expressions(node, &node->tracks.expressions[i], time);
            }
        }
    }
    if (movie_track_type_allowed(node->track_mask, 15) && node->tracks.has_face &&
        movie_track_key_count(&node->tracks.face) > 0u && !resetting) {
        animate_face(node, time);
    }
    if (movie_track_type_allowed(node->track_mask, 10) && !resetting) {
        u32 layer = 0u;
        for (u32 i = 0u; i < node->tracks.character_count; ++i) {
            if (movie_track_key_count(&node->tracks.characters[i]) == 0u) continue;
            if (layer < MOVIE_ENTITY_CHARACTER_LAYERS) {
                animate_character(node, &node->tracks.characters[i], time, dt, layer);
                layer++;
            }
        }
    }
    if (movie_track_type_allowed(node->track_mask, 7) && node->tracks.has_visible &&
        movie_track_key_count(&node->tracks.visible) > 0u && !resetting) {
        const bool visible = movie_bool_track_value(&node->tracks.visible, time);
        if (node->hooks.set_hidden) node->hooks.set_hidden(node->hooks.user, !visible);
        node->visible = visible;
    }
    if (!resetting && !single_frame && node->hooks.set_velocity) {
        const bool hidden = node->hooks.is_hidden ? node->hooks.is_hidden(node->hooks.user)
                                                  : !node->visible;
        const f32 step = time - node->time;
        if (!hidden && step < 0.1f) {
            const f32 inverse = step > 1E-5f ? 1.0f / step : 0.0f;
            const MovieVec3 linear = {(pos.x - node->pos.x) * inverse,
                                      (pos.y - node->pos.y) * inverse,
                                      (pos.z - node->pos.z) * inverse};
            const MovieVec3 delta = angular_delta(rotate, node->rotate);
            const MovieVec3 angular = {delta.x * (inverse * 2.0f), delta.y * (inverse * 2.0f),
                                       delta.z * (inverse * 2.0f)};
            node->hooks.set_velocity(node->hooks.user, linear, angular);
        }
    }
    node->time = time;
    if (pos_modified || angles_modified || scale_modified) {
        node->pos = pos;
        node->rotate = rotate;
        node->scale = scale;
        if (pos_modified && node->hooks.set_position) {
            node->hooks.set_position(node->hooks.user, node->pos);
        }
        if (angles_modified && node->hooks.set_rotation) {
            node->hooks.set_rotation(node->hooks.user, node->rotate);
        }
        if (scale_modified && node->hooks.set_scale) {
            node->hooks.set_scale(node->hooks.user, node->scale);
        }
    }
}
