#include <animation/animation.h>
#include <core/log.h>
#include <math/math.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* ----------------------------------------------------------------- */
/* Internal helpers                                                  */
/* ----------------------------------------------------------------- */

#ifdef ANIMATION_TESTING
#include <animation/animation_test_hooks.h>
static usize test_realloc_calls;
static bool test_fail_next_realloc;
static usize test_queue_byte_limit = SIZE_MAX;
void anim_queue_test_reset(void) {
    test_realloc_calls = 0u;
    test_fail_next_realloc = false;
    test_queue_byte_limit = SIZE_MAX;
}
void anim_queue_test_fail_next_realloc(void) { test_fail_next_realloc = true; }
void anim_queue_test_set_byte_limit(usize limit) { test_queue_byte_limit = limit; }
usize anim_queue_test_realloc_calls(void) { return test_realloc_calls; }
#define ANIM_QUEUE_BYTE_LIMIT test_queue_byte_limit
#else
#define ANIM_QUEUE_BYTE_LIMIT SIZE_MAX
#endif

static void *queue_realloc(void *ptr, usize bytes) {
#ifdef ANIMATION_TESTING
    ++test_realloc_calls;
    if (test_fail_next_realloc) {
        test_fail_next_realloc = false;
        return NULL;
    }
#endif
    return realloc(ptr, (size_t)bytes);
}

static f32 clampf(f32 v, f32 lo, f32 hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static u32 clip_find_keyframe(const AnimChannel *ch, f32 time) {
    /* Binary search: O(log n) instead of O(n) linear scan. */
    if (ch->keyframe_count <= 1) return 0;
    u32 lo = 0, hi = ch->keyframe_count - 1;
    while (lo + 1 < hi) {
        u32 mid = (lo + hi) >> 1;
        if (ch->times[mid] <= time) lo = mid;
        else                        hi = mid;
    }
    return lo;
}

/*
 * Sample one clip into the provided per-bone TRS arrays.
 * Bones not addressed by any channel keep their current value, so callers
 * should pre-fill identity defaults.
 */
static void clip_sample(const AnimClip *clip, f32 time,
                        Vec3 *out_pos, Quat *out_rot, Vec3 *out_scl,
                        u32 bone_count) {
    if (!clip) return;
    for (u32 ci = 0; ci < clip->channel_count; ci++) {
        const AnimChannel *ch = &clip->channels[ci];
        if (ch->keyframe_count == 0) continue;
        u32 ji = ch->joint_index;
        if (ji >= bone_count) continue;

        const f32 *v0;
        const f32 *v1;
        f32 frac;

        if (ch->keyframe_count == 1) {
            v0 = ch->values[0];
            v1 = v0;
            frac = 0.0f;
        } else {
            u32 k0 = clip_find_keyframe(ch, time);
            u32 k1 = k0 + 1;
            if (k1 >= ch->keyframe_count) k1 = k0;
            f32 t0 = ch->times[k0];
            f32 t1 = ch->times[k1];
            f32 dt = t1 - t0;
            frac = (dt > 0.0f) ? (time - t0) * (1.0f / dt) : 0.0f;
            frac = clampf(frac, 0.0f, 1.0f);
            /* R251: STEP holds keyframe k0 across [t0, t1) and only takes k1's
             * value once time reaches t1 (glTF 2.0) — never an in-between. Snapping
             * frac to 0/1 keeps vec3_lerp / quat_nlerp exact at the endpoints, so
             * the final keyframe (time == duration == t1) still reads correctly. */
            if (ch->interp == ANIM_INTERP_STEP) frac = (time >= t1) ? 1.0f : 0.0f;
            v0 = ch->values[k0];
            v1 = ch->values[k1];
        }

        if (ch->path == ANIM_PATH_TRANSLATION) {
            Vec3 a = (Vec3){{v0[0], v0[1], v0[2]}};
            Vec3 b = (Vec3){{v1[0], v1[1], v1[2]}};
            out_pos[ji] = vec3_lerp(a, b, frac);
        } else if (ch->path == ANIM_PATH_ROTATION) {
            Quat a = (Quat){{v0[0], v0[1], v0[2], v0[3]}};
            Quat b = (Quat){{v1[0], v1[1], v1[2], v1[3]}};
            out_rot[ji] = quat_nlerp(a, b, frac);
        } else if (ch->path == ANIM_PATH_SCALE) {
            Vec3 a = (Vec3){{v0[0], v0[1], v0[2]}};
            Vec3 b = (Vec3){{v1[0], v1[1], v1[2]}};
            out_scl[ji] = vec3_lerp(a, b, frac);
        }
    }
}

static void fill_bind_pose(Vec3 *pos, Quat *rot, Vec3 *scl, u32 count) {
    for (u32 i = 0; i < count; i++) {
        pos[i] = (Vec3){{0, 0, 0}};
        rot[i] = QUAT_IDENTITY;
        scl[i] = (Vec3){{1, 1, 1}};
    }
}

static bool layer_includes_bone(const AnimationLayer *layer, u32 bone) {
    if (bone >= ANIM_BLEND_MAX_BONES || !layer->joint_enabled[bone]) return false;
    if (layer->bone_mask == 0) return true;          /* 0 == no mask */
    if (bone >= 64) return true;                     /* legacy mask spans 0..63 */
    return (layer->bone_mask & (1ULL << bone)) != 0;
}

static const AnimClip *clip_at(const AnimClip *clips, u32 count, u32 idx) {
    if (!clips || idx >= count) return NULL;
    return &clips[idx];
}

static void clear_queued(AnimationLayer *L) {
    L->queued_clip_index = 0u;
    L->queued_speed = 0.0f;
    L->queued_looping = false;
    L->has_queued_clip = false;
    L->queued_tail_count = 0u;
    L->queued_time = 0.0f;
    L->queued_transition_priority = 0.0f;
    L->queued_transition_weight = 0.0f;
    L->queued_transition_time = 0.0f;
    L->queued_transition_active = false;
    L->queued_start_after = false;
    L->queued_start_at_keytime = false;
    L->queued_keytime = 0.0f;
}

static bool grow_queued_tail(AnimationLayer *L) {
    if (L->queued_tail_count < L->queued_tail_capacity) return true;
    if (L->queued_tail_count >= UINT32_MAX - 2u) return false;
    u32 cap = L->queued_tail_capacity;
    if (cap == 0u) cap = 4u;
    else if (cap > (UINT32_MAX - 2u) / 2u) cap = UINT32_MAX - 2u;
    else cap *= 2u;
    if (cap <= L->queued_tail_count) return false;
#if defined(ANIMATION_TESTING) || SIZE_MAX <= UINT32_MAX
    if ((usize)cap > ANIM_QUEUE_BYTE_LIMIT / sizeof(*L->queued_tail)) return false;
#endif
    usize bytes = (usize)cap * sizeof(*L->queued_tail);
    AnimQueuedClip *next = queue_realloc(L->queued_tail, bytes);
    if (!next) return false;
    L->queued_tail = next;
    L->queued_tail_capacity = cap;
    return true;
}

static bool layer_has_current(const AnimationLayer *L) {
    return L->active || L->weight > 0.0f;
}

static bool layer_has_transition(const AnimationLayer *L) {
    return L->queued_transition_active || L->queued_start_after ||
           L->queued_start_at_keytime;
}

static bool layer_has_queued(const AnimationLayer *L) {
    return L->has_queued_clip || L->queued_tail_count > 0u;
}

/* ----------------------------------------------------------------- */
/* Blend state lifecycle                                             */
/* ----------------------------------------------------------------- */

void anim_blend_state_init(AnimBlendState *state, u32 bone_count) {
    if (!state) return;
    memset(state, 0, sizeof(*state));
    if (bone_count > ANIM_BLEND_MAX_BONES) bone_count = ANIM_BLEND_MAX_BONES;
    state->bone_count = bone_count;
    fill_bind_pose(state->local_positions, state->local_rotations,
                   state->local_scales, bone_count);
    for (u32 i = 0; i < ANIM_MAX_LAYERS; i++) {
        state->layers[i].speed   = 1.0f;
        state->layers[i].weight  = 0.0f;
        state->layers[i].additive_weight = (i == 0u) ? 0.0f : 1.0f;
        state->layers[i].disable_multilayer = false;
        state->layers[i].layer_blend = (i == 0u) ? 1.0f : 0.0f;
        state->layers[i].layer_blend_time = 0.0f;
        state->layers[i].mode    = ANIM_BLEND_OVERRIDE;
        state->layers[i].transition_weight = 1.0f;
        state->layers[i].looping = true;
        memset(state->layers[i].joint_enabled, 1,
               sizeof(state->layers[i].joint_enabled));
    }
}

void anim_blend_state_destroy(AnimBlendState *state) {
    if (!state) return;
    for (u32 i = 0; i < ANIM_MAX_LAYERS; ++i)
        free(state->layers[i].queued_tail);
    memset(state, 0, sizeof(*state));
}

/* ----------------------------------------------------------------- */
/* Layer operations                                                  */
/* ----------------------------------------------------------------- */

static void play_current(AnimBlendState *state, u32 layer, u32 clip_index,
                         f32 speed, bool loop) {
    AnimationLayer *L = &state->layers[layer];
    L->disable_multilayer = false;
    L->clip_index = clip_index;
    L->time       = 0.0f;
    L->speed      = speed;
    L->looping    = loop;
    L->active     = true;
    L->layer_blend = 1.0f;
    L->layer_blend_time = 0.0f;
    L->transition_weight = 1.0f;
    L->repeat_count = 0u;
    L->initial_keytime_pending = false;
    L->initial_keytime = 0.0f;
    if (L->weight <= 0.0f) L->weight = 1.0f;
    if (layer >= state->layer_count) state->layer_count = layer + 1;
    /* R351: cancel in-flight crossfade on this layer so fade_done cannot
     * overwrite the clip_index/time we just set. */
    if (state->crossfade.active && state->crossfade.layer_index == layer)
        state->crossfade.active = false;
}

void anim_layer_play(AnimBlendState *state, u32 layer, u32 clip_index,
                     f32 speed, bool loop) {
    if (!state || layer >= ANIM_MAX_LAYERS) return;
    clear_queued(&state->layers[layer]);
    play_current(state, layer, clip_index, speed, loop);
}

u32 anim_layer_queue_count(const AnimBlendState *state, u32 layer) {
    if (!state || layer >= ANIM_MAX_LAYERS) return 0u;
    const AnimationLayer *L = &state->layers[layer];
    return (layer_has_current(L) ? 1u : 0u) +
           (L->has_queued_clip ? 1u : 0u) + L->queued_tail_count;
}

u32 anim_layer_queue_active_count(const AnimBlendState *state, u32 layer) {
    if (!state || layer >= ANIM_MAX_LAYERS) return 0u;
    const AnimationLayer *L = &state->layers[layer];
    u32 third = (L->queued_tail_count > 0u &&
                 L->queued_tail[0].transition_active) ? 1u : 0u;
    u32 fourth = (L->queued_tail_count > 1u &&
                  L->queued_tail[1].transition_active) ? 1u : 0u;
    u32 fifth = (L->queued_tail_count > 2u &&
                 L->queued_tail[2].transition_active) ? 1u : 0u;
    u32 sixth = (L->queued_tail_count > 3u &&
                 L->queued_tail[3].transition_active) ? 1u : 0u;
    u32 seventh = (L->queued_tail_count > 4u &&
                   L->queued_tail[4].transition_active) ? 1u : 0u;
    u32 eighth = (L->queued_tail_count > 5u &&
                  L->queued_tail[5].transition_active) ? 1u : 0u;
    return (layer_has_current(L) ? 1u : 0u) +
           (L->queued_transition_active ? 1u : 0u) +
           third + fourth + fifth + sixth + seventh + eighth;
}

static bool queue_transition_impl(AnimBlendState *state, u32 layer,
                                  u32 clip_index, f32 speed, bool loop,
                                  f32 transition_time, bool start_after,
                                  bool start_at_keytime, f32 key_time) {
    if (!state || layer >= ANIM_MAX_LAYERS || !isfinite(transition_time) ||
        !isfinite(key_time) || key_time < 0.0f || key_time > 1.0f)
        return false;
    AnimationLayer *L = &state->layers[layer];
    if ((start_after || start_at_keytime) && L->queued_transition_active)
        return false;
    if (L->queued_transition_active) {
        if (L->mode == ANIM_BLEND_ADDITIVE && L->queued_tail_count > 5u) return false;
        if (L->queued_tail_count > 5u ||
            (L->queued_tail_count >= 1u &&
             !L->queued_tail[0].transition_active) ||
            (L->queued_tail_count >= 2u &&
             !L->queued_tail[1].transition_active) ||
            (L->queued_tail_count >= 3u &&
             !L->queued_tail[2].transition_active) ||
            (L->queued_tail_count >= 4u &&
             !L->queued_tail[3].transition_active) ||
            (L->queued_tail_count == 5u &&
             !L->queued_tail[4].transition_active)) return false;
        if (L->mode != ANIM_BLEND_OVERRIDE &&
            !(L->mode == ANIM_BLEND_ADDITIVE && L->queued_tail_count <= 5u))
            return false;
        if (state->crossfade.active && state->crossfade.layer_index == layer)
            return false;
        AnimQueuedClip item = {
            .clip_index = clip_index,
            .speed = speed,
            .looping = loop,
            .transition_time = transition_time,
            .transition_active = true,
        };
        if (!grow_queued_tail(L)) return false;
        L->queued_tail[L->queued_tail_count++] = item;
        return true;
    }
    if (L->has_queued_clip || L->queued_tail_count > 0u) return false;
    if (!layer_has_current(L)) {
        anim_layer_play(state, layer, clip_index, speed, loop);
        if (start_at_keytime) {
            L->initial_keytime_pending = true;
            L->initial_keytime = key_time;
        }
        return true;
    }
    if ((layer == 0u && !L->active) ||
        (layer > 0u && !L->active && L->layer_blend <= 0.0f)) return false;
    if (L->mode != ANIM_BLEND_OVERRIDE && L->mode != ANIM_BLEND_ADDITIVE)
        return false;
    if (state->crossfade.active && state->crossfade.layer_index == layer)
        return false;
    L->queued_clip_index = clip_index;
    L->queued_speed = speed;
    L->queued_looping = loop;
    L->has_queued_clip = true;
    L->queued_time = 0.0f;
    L->queued_transition_priority = 0.0f;
    L->queued_transition_weight = 0.0f;
    L->queued_transition_time = transition_time;
    L->queued_start_after = start_after;
    L->queued_start_at_keytime = start_at_keytime;
    L->queued_keytime = key_time;
    L->queued_transition_active = !(start_after || start_at_keytime);
    L->transition_weight = 1.0f;
    return true;
}

bool anim_layer_queue_transition(AnimBlendState *state, u32 layer,
                                 u32 clip_index, f32 speed, bool loop,
                                 f32 transition_time) {
    return queue_transition_impl(state, layer, clip_index, speed, loop,
                                 transition_time, false, false, 0.0f);
}

bool anim_layer_queue_start_after(AnimBlendState *state, u32 layer,
                                  u32 clip_index, f32 speed, bool loop,
                                  f32 transition_time) {
    return queue_transition_impl(state, layer, clip_index, speed, loop,
                                 transition_time, true, false, 0.0f);
}

bool anim_layer_queue_start_at_keytime(AnimBlendState *state, u32 layer,
                                       u32 clip_index, f32 speed, bool loop,
                                       f32 transition_time, f32 key_time) {
    return queue_transition_impl(state, layer, clip_index, speed, loop,
                                 transition_time, false, true, key_time);
}

bool anim_layer_queue_clip(AnimBlendState *state, u32 layer,
                           u32 clip_index, f32 speed, bool loop) {
    if (!state || layer >= ANIM_MAX_LAYERS) return false;
    AnimationLayer *L = &state->layers[layer];
    if (layer_has_transition(L)) return false;
    if (!layer_has_current(L) && !layer_has_queued(L)) {
        anim_layer_play(state, layer, clip_index, speed, loop);
        return true;
    }
    if (!L->has_queued_clip) {
        L->queued_clip_index = clip_index;
        L->queued_speed = speed;
        L->queued_looping = loop;
        L->has_queued_clip = true;
        return true;
    }
    AnimQueuedClip item = {
        .clip_index = clip_index,
        .speed = speed,
        .looping = loop,
    };
    if (!grow_queued_tail(L)) return false;
    L->queued_tail[L->queued_tail_count++] = item;
    u32 count = anim_layer_queue_count(state, layer);
    if (count > 16u) {
        LOG_WARN("Animation-queue overflow. More then %u entries. This is a serious performance problem.",
                 (unsigned)count);
    }
    return true;
}

static void promote_queued(AnimBlendState *state, u32 layer) {
    AnimationLayer *L = &state->layers[layer];
    u32 clip = L->queued_clip_index;
    f32 speed = L->queued_speed;
    bool loop = L->queued_looping;
    bool start_at_keytime = L->queued_start_at_keytime;
    f32 start_time = L->queued_time;
    if (L->queued_transition_active && L->queued_tail_count > 0u &&
        L->queued_tail[0].transition_active) {
        AnimQueuedClip third = L->queued_tail[0];
        AnimQueuedClip fourth = {0};
        bool four_active = L->queued_tail_count > 1u &&
                           L->queued_tail[1].transition_active;
        if (four_active) fourth = L->queued_tail[1];
        AnimQueuedClip fifth = {0};
        bool five_active = L->queued_tail_count > 2u &&
                           L->queued_tail[2].transition_active;
        if (five_active) fifth = L->queued_tail[2];
        AnimQueuedClip sixth = {0};
        bool six_active = L->queued_tail_count > 3u &&
                          L->queued_tail[3].transition_active;
        if (six_active) sixth = L->queued_tail[3];
        AnimQueuedClip seventh = {0};
        bool seven_active = L->queued_tail_count > 4u &&
                            L->queued_tail[4].transition_active;
        if (seven_active) seventh = L->queued_tail[4];
        AnimQueuedClip eighth = {0};
        bool eight_active = L->queued_tail_count > 5u &&
                            L->queued_tail[5].transition_active;
        if (eight_active) eighth = L->queued_tail[5];
        bool was_active = L->active;
        f32 old_blend = L->layer_blend;
        f32 old_blend_time = L->layer_blend_time;
        f32 second_time = L->queued_time;
        clear_queued(L);
        play_current(state, layer, clip, speed, loop);
        L->time = second_time;
        L->transition_weight = 1.0f;
        if (!was_active) {
            L->active = false;
            L->layer_blend = old_blend;
            L->layer_blend_time = old_blend_time;
        }
        L->queued_clip_index = third.clip_index;
        L->queued_speed = third.speed;
        L->queued_looping = third.looping;
        L->has_queued_clip = true;
        L->queued_time = third.time;
        L->queued_transition_priority = third.transition_priority;
        L->queued_transition_weight = third.transition_weight;
        L->queued_transition_time = third.transition_time;
        L->queued_transition_active = third.transition_active;
        if (four_active) {
            L->queued_tail[0] = fourth;
            L->queued_tail_count = 1u;
        }
        if (five_active) {
            L->queued_tail[1] = fifth;
            L->queued_tail_count = 2u;
        }
        if (six_active) {
            L->queued_tail[2] = sixth;
            L->queued_tail_count = 3u;
        }
        if (seven_active) {
            L->queued_tail[3] = seventh;
            L->queued_tail_count = 4u;
        }
        if (eight_active) {
            L->queued_tail[4] = eighth;
            L->queued_tail_count = 5u;
        }
        return;
    }
    if (L->queued_transition_active) {
        bool was_active = L->active;
        f32 old_blend = L->layer_blend;
        f32 old_blend_time = L->layer_blend_time;
        f32 queued_time = L->queued_time;
        f32 queued_priority = 0.0f;
        f32 queued_weight = 0.0f;
        f32 queued_transition_time = 0.0f;
        if (L->mode == ANIM_BLEND_ADDITIVE) {
            queued_priority = L->queued_transition_priority;
            queued_weight = L->queued_transition_weight;
            queued_transition_time = L->queued_transition_time;
        }
        clear_queued(L);
        play_current(state, layer, clip, speed, loop);
        L->time = queued_time;
        L->transition_weight = 1.0f;
        if (L->mode == ANIM_BLEND_ADDITIVE) {
            L->queued_transition_priority = queued_priority;
            L->queued_transition_weight = queued_weight;
            L->queued_transition_time = queued_transition_time;
        }
        if (!was_active) {
            L->active = false;
            L->layer_blend = old_blend;
            L->layer_blend_time = old_blend_time;
        }
        return;
    }
    if (L->queued_tail_count > 0u) {
        L->queued_clip_index = L->queued_tail[0].clip_index;
        L->queued_speed = L->queued_tail[0].speed;
        L->queued_looping = L->queued_tail[0].looping;
        L->has_queued_clip = true;
        if (L->queued_tail_count > 1u) {
            memmove(&L->queued_tail[0], &L->queued_tail[1],
                    (usize)(L->queued_tail_count - 1u) * sizeof(*L->queued_tail));
        }
        --L->queued_tail_count;
    } else {
        clear_queued(L);
    }
    play_current(state, layer, clip, speed, loop);
    if (start_at_keytime) L->time = start_time;
}

void anim_layer_set_weight(AnimBlendState *state, u32 layer, f32 weight) {
    if (!state || layer >= ANIM_MAX_LAYERS) return;
    /* NaN passes clampf unchanged and would poison every bone the layer
     * touches, so it is treated as 0 (layer contributes nothing). */
    if (isnan(weight)) weight = 0.0f;
    state->layers[layer].weight = clampf(weight, 0.0f, 1.0f);
}

bool anim_layer_set_additive_weight(AnimBlendState *state,
                                    u32 layer, f32 weight) {
    if (!state || layer >= ANIM_MAX_LAYERS || !isfinite(weight) ||
        weight < 0.0f || weight > 1.0f) return false;
    state->layers[layer].additive_weight = weight;
    return true;
}

bool anim_layer_set_multilayer_disabled(AnimBlendState *state,
                                        u32 layer, bool disabled) {
    if (!state || layer >= ANIM_MAX_LAYERS) return false;
    state->layers[layer].disable_multilayer = disabled;
    return true;
}

void anim_layer_set_bone_mask(AnimBlendState *state, u32 layer, u64 mask) {
    if (!state || layer >= ANIM_MAX_LAYERS) return;
    state->layers[layer].bone_mask = mask;
}

bool anim_layer_set_joint_enabled(AnimBlendState *state, u32 layer,
                                  u32 joint, bool enabled) {
    if (!state || layer >= ANIM_MAX_LAYERS || joint >= state->bone_count ||
        joint >= ANIM_BLEND_MAX_BONES) return false;
    state->layers[layer].joint_enabled[joint] = enabled ? 1u : 0u;
    return true;
}

bool anim_layer_set_all_joints_enabled(AnimBlendState *state,
                                       u32 layer, u8 value) {
    if (!state || layer >= ANIM_MAX_LAYERS) return false;
    memset(state->layers[layer].joint_enabled, value & 1u,
           state->bone_count * sizeof(state->layers[layer].joint_enabled[0]));
    return true;
}

bool anim_layer_joint_enabled(const AnimBlendState *state,
                              u32 layer, u32 joint) {
    if (!state || layer >= ANIM_MAX_LAYERS || joint >= state->bone_count ||
        joint >= ANIM_BLEND_MAX_BONES) return false;
    return state->layers[layer].joint_enabled[joint] != 0u;
}

void anim_layer_set_mode(AnimBlendState *state, u32 layer, AnimBlendMode mode) {
    if (!state || layer >= ANIM_MAX_LAYERS) return;
    if (layer_has_transition(&state->layers[layer]) &&
        state->layers[layer].mode != mode) return;
    state->layers[layer].mode = mode;
}

bool anim_layer_set_repeat_last_key(AnimBlendState *state,
                                    u32 layer, bool enabled) {
    if (!state || layer >= ANIM_MAX_LAYERS) return false;
    state->layers[layer].repeat_last_key = enabled;
    state->layers[layer].repeat_count = 0u;
    return true;
}

void anim_layer_stop(AnimBlendState *state, u32 layer) {
    if (!state || layer >= ANIM_MAX_LAYERS) return;
    AnimationLayer *L = &state->layers[layer];
    clear_queued(L);
    L->active = false;
    L->weight = 0.0f;
    L->layer_blend = 0.0f;
    L->layer_blend_time = 0.0f;
    L->transition_weight = 0.0f;
    L->repeat_count = 0u;
    L->initial_keytime_pending = false;
    L->initial_keytime = 0.0f;
    /* R351: stop must cancel crossfade or fade_done would revive clip_index. */
    if (state->crossfade.active && state->crossfade.layer_index == layer)
        state->crossfade.active = false;
}

static bool layer_fade_valid(const AnimBlendState *state,
                             u32 layer, f32 duration) {
    return state && layer > 0u && layer < ANIM_MAX_LAYERS &&
           isfinite(duration) && duration >= 0.0f;
}

bool anim_layer_fade_in(AnimBlendState *state, u32 layer,
                        u32 clip_index, f32 speed, bool loop,
                        f32 duration) {
    if (!layer_fade_valid(state, layer, duration)) return false;
    AnimationLayer *L = &state->layers[layer];
    if (layer_has_transition(L)) return false;
    u32 qclip = L->queued_clip_index;
    f32 qspeed = L->queued_speed;
    bool qloop = L->queued_looping;
    bool qvalid = L->has_queued_clip;
    u32 qtail_count = L->queued_tail_count;
    f32 blend = L->layer_blend;
    anim_layer_play(state, layer, clip_index, speed, loop);
    L = &state->layers[layer];
    L->queued_clip_index = qclip;
    L->queued_speed = qspeed;
    L->queued_looping = qloop;
    L->has_queued_clip = qvalid;
    L->queued_tail_count = qtail_count;
    L->layer_blend = blend;
    L->layer_blend_time = duration;
    return true;
}

bool anim_layer_fade_out(AnimBlendState *state,
                         u32 layer, f32 duration) {
    if (!layer_fade_valid(state, layer, duration)) return false;
    if (layer_has_transition(&state->layers[layer])) return false;
    state->layers[layer].active = false;
    state->layers[layer].layer_blend_time = duration;
    return true;
}

/* ----------------------------------------------------------------- */
/* Crossfade                                                         */
/* ----------------------------------------------------------------- */

void anim_crossfade(AnimBlendState *state, u32 layer, u32 new_clip, f32 duration) {
    if (!state || layer >= ANIM_MAX_LAYERS) return;
    if (layer_has_transition(&state->layers[layer])) return;
    /* R352: one global crossfade slot — commit any in-flight fade on another
     * layer before overwrite, else that layer stays mid-transition forever. */
    if (state->crossfade.active && state->crossfade.layer_index != layer) {
        AnimationLayer *prev = &state->layers[state->crossfade.layer_index];
        prev->clip_index = state->crossfade.to_clip;
        prev->repeat_count = 0u;
        prev->initial_keytime_pending = false;
        prev->initial_keytime = 0.0f;
        if (!prev->looping)
            prev->time = 0.0f;
        state->crossfade.active = false;
    }
    AnimationLayer *L = &state->layers[layer];
    if (L->layer_blend <= 0.0f) {
        L->layer_blend = 1.0f;
        L->layer_blend_time = 0.0f;
    }
    if (!(duration > 0.0f) || !isfinite(duration)) {
        /* Instant switch. Non-finite durations (NaN, +inf) are treated as 0:
         * they would arm a fade whose fade_t never reaches 1. Like
         * anim_layer_play, the layer gets full weight if it had none and is
         * counted in layer_count, else anim_blend_evaluate would skip it. */
        L->clip_index = new_clip;
        L->repeat_count = 0u;
        L->initial_keytime_pending = false;
        L->initial_keytime = 0.0f;
        L->time       = 0.0f;
        L->active     = true;
        if (L->weight <= 0.0f) L->weight = 1.0f;
        if (layer >= state->layer_count) state->layer_count = layer + 1;
        state->crossfade.active = false;
        return;
    }
    state->crossfade.from_clip   = L->clip_index;
    state->crossfade.to_clip     = new_clip;
    state->crossfade.layer_index = layer;
    state->crossfade.duration    = duration;
    state->crossfade.inv_duration = 1.0f / duration;
    state->crossfade.elapsed     = 0.0f;
    state->crossfade.active      = true;
    L->active = true;
    if (layer >= state->layer_count) state->layer_count = layer + 1;
}

void anim_set_event_callback(AnimBlendState *state, AnimEventCallback cb,
                             void *user_data) {
    if (!state) return;
    state->event_callback = cb;
    state->event_user_data = user_data;
}

/* ----------------------------------------------------------------- */
/* Per-frame evaluation                                              */
/* ----------------------------------------------------------------- */

static void advance_time_value(f32 *time, f32 speed, bool looping,
                               f32 dt, f32 duration) {
    f32 delta = dt * speed;
    if (looping && delta == 0.0f) return;
    *time += delta;
    if (duration > 0.0f) {
        if (looping) {
            *time = fmodf(*time, duration);
            if (*time < 0.0f) *time += duration;
        } else if (*time > duration) {
            *time = duration;
        } else if (*time < 0.0f) {
            *time = 0.0f;
        }
    }
}

static void advance_layer_time(AnimationLayer *L, f32 dt, f32 duration) {
    f32 previous = L->time;
    f32 delta = dt * L->speed;
    f32 unclamped = previous + delta;
    advance_time_value(&L->time, L->speed, L->looping, dt, duration);
    if (L->looping) {
        L->repeat_count = 0u;
    } else if (L->repeat_last_key && duration > 0.0f) {
        if ((delta > 0.0f && unclamped > duration) ||
            (delta < 0.0f && unclamped < 0.0f)) {
            L->repeat_count = 1u;
        }
    }
}

/* R101: Fire animation events whose timestamps fall in [t0, t1).
 * Called after advance_layer_time to notify the host of timeline crossings.
 * R246: inclusive_end makes the upper bound closed ([t0, t1]) so an event at
 * exactly clip->duration fires when a non-looping clip is clamped to its end;
 * with the default half-open range such an event would be lost forever (the
 * clip stays clamped at duration, so no later frame re-enters this range). */
static void fire_events_in_range(const AnimClip *clip, f32 t0, f32 t1,
                                  bool inclusive_end, AnimBlendState *state) {
    if (!state->event_callback || !clip || clip->event_count == 0) return;
    for (u32 i = 0; i < clip->event_count; i++) {
        f32 et = clip->events[i].time;
        bool hit = (et >= t0) && (inclusive_end ? (et <= t1) : (et < t1));
        if (hit) {
            state->event_callback(clip->events[i].name, et,
                                  state->event_user_data);
        }
    }
}

static void fire_clip_events(const AnimClip *clip, f32 prev, f32 now,
                             f32 speed, bool looping, f32 dt, f32 duration,
                             AnimBlendState *state) {
    if (!state->event_callback || !clip || clip->event_count == 0) return;
    f32 adv = dt * speed;
    if (looping && adv != 0.0f && duration > 0.0f &&
        isfinite(adv) && isfinite(prev) && isfinite(now) && isfinite(duration)) {
        double end = (double)prev + (double)adv;
        double loops = adv > 0.0f ? floor(end / (double)duration)
                                  : -floor(end / (double)duration);
        if (isfinite(loops) && loops > 0.0 && loops <= (double)UINT32_MAX) {
            u32 loop_count = (u32)loops;
            if (adv > 0.0f) {
                fire_events_in_range(clip, prev, duration, true, state);
                for (u32 cycle = 1u; cycle < loop_count; ++cycle)
                    fire_events_in_range(clip, 0.0f, duration, true, state);
                fire_events_in_range(clip, 0.0f, now, false, state);
            } else {
                fire_events_in_range(clip, 0.0f, prev, false, state);
                for (u32 cycle = 1u; cycle < loop_count; ++cycle)
                    fire_events_in_range(clip, 0.0f, duration, true, state);
                fire_events_in_range(clip, now, duration, true, state);
            }
            return;
        }
    }
    if (adv >= 0.0f) {
        if (now > prev) {
            bool at_end = !looping && duration > 0.0f && now >= duration;
            fire_events_in_range(clip, prev, now, at_end, state);
        } else if (now < prev && looping && duration > 0.0f) {
            fire_events_in_range(clip, prev, duration, true, state);
            fire_events_in_range(clip, 0.0f, now, false, state);
        } else if (now == prev && looping && duration > 0.0f && adv >= duration) {
            fire_events_in_range(clip, prev, duration, true, state);
            fire_events_in_range(clip, 0.0f, now, false, state);
        }
    } else {
        if (now < prev) {
            fire_events_in_range(clip, now, prev, false, state);
        } else if (now > prev && looping && duration > 0.0f) {
            fire_events_in_range(clip, 0.0f, prev, false, state);
            fire_events_in_range(clip, now, duration, true, state);
        } else if (now == prev && looping && duration > 0.0f && adv <= -duration) {
            fire_events_in_range(clip, 0.0f, prev, false, state);
            fire_events_in_range(clip, now, duration, true, state);
        }
    }
}

static f32 transition_shape(f32 w) {
    f32 clamped = clampf(w, 0.0f, 1.0f);
    return clamped * clamped / (2.0f * clamped * clamped - 2.0f * clamped + 1.0f);
}

static double transition_shape_f64(double w) {
    double clamped = w;
    if (clamped < 0.0) clamped = 0.0;
    else if (clamped > 1.0) clamped = 1.0;
    return clamped * clamped / (2.0 * clamped * clamped - 2.0 * clamped + 1.0);
}

static f32 advance_transition_priority(f32 *priority, f32 trans_time, f32 dt) {
    f32 time = trans_time;
    if (time < 0.0f) time = 1.0f;
    if (time == 0.0f) time = 0.0001f;
    f32 p = *priority + fabsf(dt) / time;
    p = clampf(p, 0.0f, 1.0f);
    *priority = p;
    return p;
}

static void update_active_weights(AnimationLayer *L, f32 dt) {
    if (L->queued_tail_count > 5u &&
        L->queued_tail[0].transition_active &&
        L->queued_tail[1].transition_active &&
        L->queued_tail[2].transition_active &&
        L->queued_tail[3].transition_active &&
        L->queued_tail[4].transition_active &&
        L->queued_tail[5].transition_active) {
        AnimQueuedClip *third = &L->queued_tail[0];
        AnimQueuedClip *fourth = &L->queued_tail[1];
        AnimQueuedClip *fifth = &L->queued_tail[2];
        AnimQueuedClip *sixth = &L->queued_tail[3];
        AnimQueuedClip *seventh = &L->queued_tail[4];
        AnimQueuedClip *eighth = &L->queued_tail[5];
        f32 p1 = advance_transition_priority(&L->queued_transition_priority,
                                             L->queued_transition_time, dt);
        f32 p2 = advance_transition_priority(&third->transition_priority,
                                             third->transition_time, dt);
        f32 p3 = advance_transition_priority(&fourth->transition_priority,
                                             fourth->transition_time, dt);
        f32 p4 = advance_transition_priority(&fifth->transition_priority,
                                             fifth->transition_time, dt);
        f32 p5 = advance_transition_priority(&sixth->transition_priority,
                                             sixth->transition_time, dt);
        f32 p6 = advance_transition_priority(&seventh->transition_priority,
                                             seventh->transition_time, dt);
        f32 p7 = advance_transition_priority(&eighth->transition_priority,
                                             eighth->transition_time, dt);
        double r0 = (1.0-p1)*(1.0-p2)*(1.0-p3)*(1.0-p4)*(1.0-p5)*(1.0-p6)*(1.0-p7);
        double r1 = p1*(1.0-p2)*(1.0-p3)*(1.0-p4)*(1.0-p5)*(1.0-p6)*(1.0-p7);
        double r2 = p2*(1.0-p3)*(1.0-p4)*(1.0-p5)*(1.0-p6)*(1.0-p7);
        double r3 = p3*(1.0-p4)*(1.0-p5)*(1.0-p6)*(1.0-p7);
        double r4 = p4*(1.0-p5)*(1.0-p6)*(1.0-p7);
        double r5 = p5*(1.0-p6)*(1.0-p7);
        double r6 = p6*(1.0-p7);
        double r7 = p7;
        double s0 = transition_shape_f64(r0), s1 = transition_shape_f64(r1);
        double s2 = transition_shape_f64(r2), s3 = transition_shape_f64(r3);
        double s4 = transition_shape_f64(r4), s5 = transition_shape_f64(r5);
        double s6 = transition_shape_f64(r6), s7 = transition_shape_f64(r7);
        double sum = s0+s1+s2+s3+s4+s5+s6+s7;
        L->transition_weight = (f32)(s0/sum);
        L->queued_transition_weight = (f32)(s1/sum);
        third->transition_weight = (f32)(s2/sum);
        fourth->transition_weight = (f32)(s3/sum);
        fifth->transition_weight = (f32)(s4/sum);
        sixth->transition_weight = (f32)(s5/sum);
        seventh->transition_weight = (f32)(s6/sum);
        eighth->transition_weight = (f32)(s7/sum);
        return;
    }
    if (L->queued_tail_count > 4u &&
        L->queued_tail[0].transition_active &&
        L->queued_tail[1].transition_active &&
        L->queued_tail[2].transition_active &&
        L->queued_tail[3].transition_active &&
        L->queued_tail[4].transition_active) {
        AnimQueuedClip *third = &L->queued_tail[0];
        AnimQueuedClip *fourth = &L->queued_tail[1];
        AnimQueuedClip *fifth = &L->queued_tail[2];
        AnimQueuedClip *sixth = &L->queued_tail[3];
        AnimQueuedClip *seventh = &L->queued_tail[4];
        f32 p1 = advance_transition_priority(&L->queued_transition_priority,
                                             L->queued_transition_time, dt);
        f32 p2 = advance_transition_priority(&third->transition_priority,
                                             third->transition_time, dt);
        f32 p3 = advance_transition_priority(&fourth->transition_priority,
                                             fourth->transition_time, dt);
        f32 p4 = advance_transition_priority(&fifth->transition_priority,
                                             fifth->transition_time, dt);
        f32 p5 = advance_transition_priority(&sixth->transition_priority,
                                             sixth->transition_time, dt);
        f32 p6 = advance_transition_priority(&seventh->transition_priority,
                                             seventh->transition_time, dt);
        f32 r0 = (1.0f-p1)*(1.0f-p2)*(1.0f-p3)*(1.0f-p4)*(1.0f-p5)*(1.0f-p6);
        f32 r1 = p1*(1.0f-p2)*(1.0f-p3)*(1.0f-p4)*(1.0f-p5)*(1.0f-p6);
        f32 r2 = p2*(1.0f-p3)*(1.0f-p4)*(1.0f-p5)*(1.0f-p6);
        f32 r3 = p3*(1.0f-p4)*(1.0f-p5)*(1.0f-p6);
        f32 r4 = p4*(1.0f-p5)*(1.0f-p6);
        f32 r5 = p5*(1.0f-p6);
        f32 r6 = p6;
        f32 s0 = transition_shape(r0), s1 = transition_shape(r1);
        f32 s2 = transition_shape(r2), s3 = transition_shape(r3);
        f32 s4 = transition_shape(r4), s5 = transition_shape(r5);
        f32 s6 = transition_shape(r6);
        f32 sum = s0+s1+s2+s3+s4+s5+s6;
        L->transition_weight = s0/sum;
        L->queued_transition_weight = s1/sum;
        third->transition_weight = s2/sum;
        fourth->transition_weight = s3/sum;
        fifth->transition_weight = s4/sum;
        sixth->transition_weight = s5/sum;
        seventh->transition_weight = s6/sum;
        return;
    }
    if (L->queued_tail_count > 3u &&
        L->queued_tail[0].transition_active &&
        L->queued_tail[1].transition_active &&
        L->queued_tail[2].transition_active &&
        L->queued_tail[3].transition_active) {
        AnimQueuedClip *third = &L->queued_tail[0];
        AnimQueuedClip *fourth = &L->queued_tail[1];
        AnimQueuedClip *fifth = &L->queued_tail[2];
        AnimQueuedClip *sixth = &L->queued_tail[3];
        f32 p1 = advance_transition_priority(&L->queued_transition_priority,
                                             L->queued_transition_time, dt);
        f32 p2 = advance_transition_priority(&third->transition_priority,
                                             third->transition_time, dt);
        f32 p3 = advance_transition_priority(&fourth->transition_priority,
                                             fourth->transition_time, dt);
        f32 p4 = advance_transition_priority(&fifth->transition_priority,
                                             fifth->transition_time, dt);
        f32 p5 = advance_transition_priority(&sixth->transition_priority,
                                             sixth->transition_time, dt);
        f32 r0 = (1.0f - p1) * (1.0f - p2) * (1.0f - p3) *
                 (1.0f - p4) * (1.0f - p5);
        f32 r1 = p1 * (1.0f - p2) * (1.0f - p3) *
                 (1.0f - p4) * (1.0f - p5);
        f32 r2 = p2 * (1.0f - p3) * (1.0f - p4) * (1.0f - p5);
        f32 r3 = p3 * (1.0f - p4) * (1.0f - p5);
        f32 r4 = p4 * (1.0f - p5);
        f32 r5 = p5;
        f32 s0 = transition_shape(r0), s1 = transition_shape(r1);
        f32 s2 = transition_shape(r2), s3 = transition_shape(r3);
        f32 s4 = transition_shape(r4), s5 = transition_shape(r5);
        f32 sum = s0 + s1 + s2 + s3 + s4 + s5;
        L->transition_weight = s0 / sum;
        L->queued_transition_weight = s1 / sum;
        third->transition_weight = s2 / sum;
        fourth->transition_weight = s3 / sum;
        fifth->transition_weight = s4 / sum;
        sixth->transition_weight = s5 / sum;
        return;
    }
    if (L->queued_tail_count > 2u &&
        L->queued_tail[0].transition_active &&
        L->queued_tail[1].transition_active &&
        L->queued_tail[2].transition_active) {
        AnimQueuedClip *third = &L->queued_tail[0];
        AnimQueuedClip *fourth = &L->queued_tail[1];
        AnimQueuedClip *fifth = &L->queued_tail[2];
        f32 p1 = advance_transition_priority(&L->queued_transition_priority,
                                             L->queued_transition_time, dt);
        f32 p2 = advance_transition_priority(&third->transition_priority,
                                             third->transition_time, dt);
        f32 p3 = advance_transition_priority(&fourth->transition_priority,
                                             fourth->transition_time, dt);
        f32 p4 = advance_transition_priority(&fifth->transition_priority,
                                             fifth->transition_time, dt);
        f32 r0 = (1.0f - p1) * (1.0f - p2) * (1.0f - p3) * (1.0f - p4);
        f32 r1 = p1 * (1.0f - p2) * (1.0f - p3) * (1.0f - p4);
        f32 r2 = p2 * (1.0f - p3) * (1.0f - p4);
        f32 r3 = p3 * (1.0f - p4);
        f32 r4 = p4;
        f32 s0 = transition_shape(r0), s1 = transition_shape(r1);
        f32 s2 = transition_shape(r2), s3 = transition_shape(r3);
        f32 s4 = transition_shape(r4);
        f32 sum = s0 + s1 + s2 + s3 + s4;
        L->transition_weight = s0 / sum;
        L->queued_transition_weight = s1 / sum;
        third->transition_weight = s2 / sum;
        fourth->transition_weight = s3 / sum;
        fifth->transition_weight = s4 / sum;
        return;
    }
    if (L->queued_tail_count > 1u &&
        L->queued_tail[0].transition_active &&
        L->queued_tail[1].transition_active) {
        AnimQueuedClip *third = &L->queued_tail[0];
        AnimQueuedClip *fourth = &L->queued_tail[1];
        f32 p1 = advance_transition_priority(&L->queued_transition_priority,
                                             L->queued_transition_time, dt);
        f32 p2 = advance_transition_priority(&third->transition_priority,
                                             third->transition_time, dt);
        f32 p3 = advance_transition_priority(&fourth->transition_priority,
                                             fourth->transition_time, dt);
        f32 r0 = (1.0f - p1) * (1.0f - p2) * (1.0f - p3);
        f32 r1 = p1 * (1.0f - p2) * (1.0f - p3);
        f32 r2 = p2 * (1.0f - p3);
        f32 r3 = p3;
        f32 s0 = transition_shape(r0);
        f32 s1 = transition_shape(r1);
        f32 s2 = transition_shape(r2);
        f32 s3 = transition_shape(r3);
        f32 sum = s0 + s1 + s2 + s3;
        L->transition_weight = s0 / sum;
        L->queued_transition_weight = s1 / sum;
        third->transition_weight = s2 / sum;
        fourth->transition_weight = s3 / sum;
        return;
    }
    f32 p1 = advance_transition_priority(&L->queued_transition_priority,
                                         L->queued_transition_time, dt);
    if (L->queued_tail_count > 0u && L->queued_tail[0].transition_active) {
        AnimQueuedClip *third = &L->queued_tail[0];
        f32 p2 = advance_transition_priority(&third->transition_priority,
                                             third->transition_time, dt);
        f32 r0 = (1.0f - p1) * (1.0f - p2);
        f32 r1 = p1 * (1.0f - p2);
        f32 r2 = p2;
        f32 s0 = transition_shape(r0);
        f32 s1 = transition_shape(r1);
        f32 s2 = transition_shape(r2);
        f32 sum = s0 + s1 + s2;
        L->transition_weight = s0 / sum;
        L->queued_transition_weight = s1 / sum;
        third->transition_weight = s2 / sum;
        return;
    }
    f32 s0 = transition_shape(1.0f - p1);
    f32 s1 = transition_shape(p1);
    f32 sum = s0 + s1;
    L->transition_weight = s0 / sum;
    L->queued_transition_weight = s1 / sum;
}

static Quat blend_rotation_weighted(Quat base, Quat next,
                                    f32 base_weight, f32 next_weight) {
    if (next_weight <= 0.0f) return base;
    if (base_weight <= 0.0f) return next;
    return quat_nlerp(base, next, next_weight / (base_weight + next_weight));
}

void anim_blend_evaluate(AnimBlendState *state, f32 dt,
                         const AnimClip *clips, u32 clip_count) {
    if (!state) return;

    /* Reset output to bind pose. */
    fill_bind_pose(state->local_positions, state->local_rotations,
                   state->local_scales, state->bone_count);

    /* Advance crossfade timer. */
    f32 fade_t = 0.0f;
    bool fade_done = false;
    if (state->crossfade.active && state->crossfade.duration > 0.0f) {
        state->crossfade.elapsed += dt;
        fade_t = state->crossfade.elapsed * state->crossfade.inv_duration;
        if (fade_t >= 1.0f) {
            fade_t = 1.0f;
            fade_done = true;
        }
    }

    /* Per-layer scratch buffers. R418: stack (~5KB), not static — function-local
     * statics made this non-reentrant. */
    Vec3 sample_pos[ANIM_BLEND_MAX_BONES];
    Quat sample_rot[ANIM_BLEND_MAX_BONES];
    Vec3 sample_scl[ANIM_BLEND_MAX_BONES];
    u32 promote_mask = 0u;

    for (u32 li = 0; li < state->layer_count && li < ANIM_MAX_LAYERS; li++) {
        AnimationLayer *L = &state->layers[li];
        if (L->initial_keytime_pending) {
            L->initial_keytime_pending = false;
            const AnimClip *clip = clip_at(clips, clip_count, L->clip_index);
            if (clip && clip->duration > 0.0f)
                L->time = L->initial_keytime * clip->duration;
            L->initial_keytime = 0.0f;
        }
        if (L->queued_start_at_keytime) {
            const AnimClip *queued = clip_at(clips, clip_count, L->queued_clip_index);
            if (queued && queued->duration > 0.0f)
                L->queued_time = L->queued_keytime * queued->duration;
            const AnimClip *current = clip_at(clips, clip_count, L->clip_index);
            if (current && current->duration > 0.0f) {
                f32 atnew = L->time / current->duration;
                f32 atold = atnew - 0.000001f;
                if (atold < L->queued_keytime && atnew > L->queued_keytime) {
                    L->queued_start_at_keytime = false;
                    L->queued_transition_active = true;
                }
            }
        }
        if (L->queued_start_after && (L->looping || L->repeat_count != 0u)) {
            L->queued_start_after = false;
            L->queued_transition_active = true;
        }
        bool had_pose = (li == 0u) ? L->active
                                   : (L->active || L->layer_blend > 0.0f);
        if (li > 0u && had_pose) {
            f32 time = L->layer_blend_time;
            if (time < 0.00001f) time = 0.00001f;
            L->layer_blend += L->active ? dt / time : -dt / time;
            L->layer_blend = clampf(L->layer_blend, 0.0f, 1.0f);
        }
        if (!had_pose) {
            if (L->queued_transition_active) {
                update_active_weights(L, dt);
                const AnimClip *queued_clip =
                    clip_at(clips, clip_count, L->queued_clip_index);
                f32 queued_dur = queued_clip ? queued_clip->duration : 0.0f;
                f32 queued_prev = L->queued_time;
                advance_time_value(&L->queued_time, L->queued_speed,
                                   L->queued_looping, dt, queued_dur);
                fire_clip_events(queued_clip, queued_prev, L->queued_time,
                                 L->queued_speed, L->queued_looping,
                                 dt, queued_dur, state);
                if (L->queued_tail_count > 0u &&
                    L->queued_tail[0].transition_active) {
                    AnimQueuedClip *third = &L->queued_tail[0];
                    const AnimClip *third_clip =
                        clip_at(clips, clip_count, third->clip_index);
                    f32 third_dur = third_clip ? third_clip->duration : 0.0f;
                    f32 third_prev = third->time;
                    advance_time_value(&third->time, third->speed,
                                       third->looping, dt, third_dur);
                    fire_clip_events(third_clip, third_prev, third->time,
                                     third->speed, third->looping,
                                     dt, third_dur, state);
                }
                if (L->queued_tail_count > 1u &&
                    L->queued_tail[0].transition_active &&
                    L->queued_tail[1].transition_active) {
                    AnimQueuedClip *fourth = &L->queued_tail[1];
                    const AnimClip *fourth_clip =
                        clip_at(clips, clip_count, fourth->clip_index);
                    f32 fourth_dur = fourth_clip ? fourth_clip->duration : 0.0f;
                    f32 fourth_prev = fourth->time;
                    advance_time_value(&fourth->time, fourth->speed,
                                       fourth->looping, dt, fourth_dur);
                    fire_clip_events(fourth_clip, fourth_prev, fourth->time,
                                     fourth->speed, fourth->looping,
                                     dt, fourth_dur, state);
                }
                if (L->queued_tail_count > 2u &&
                    L->queued_tail[0].transition_active &&
                    L->queued_tail[1].transition_active &&
                    L->queued_tail[2].transition_active) {
                    AnimQueuedClip *fifth = &L->queued_tail[2];
                    const AnimClip *fifth_clip =
                        clip_at(clips, clip_count, fifth->clip_index);
                    f32 fifth_dur = fifth_clip ? fifth_clip->duration : 0.0f;
                    f32 fifth_prev = fifth->time;
                    advance_time_value(&fifth->time, fifth->speed,
                                       fifth->looping, dt, fifth_dur);
                    fire_clip_events(fifth_clip, fifth_prev, fifth->time,
                                     fifth->speed, fifth->looping,
                                     dt, fifth_dur, state);
                }
                if (L->queued_tail_count > 3u &&
                    L->queued_tail[0].transition_active &&
                    L->queued_tail[1].transition_active &&
                    L->queued_tail[2].transition_active &&
                    L->queued_tail[3].transition_active) {
                    AnimQueuedClip *sixth = &L->queued_tail[3];
                    const AnimClip *sixth_clip =
                        clip_at(clips, clip_count, sixth->clip_index);
                    f32 sixth_dur = sixth_clip ? sixth_clip->duration : 0.0f;
                    f32 sixth_prev = sixth->time;
                    advance_time_value(&sixth->time, sixth->speed,
                                       sixth->looping, dt, sixth_dur);
                    fire_clip_events(sixth_clip, sixth_prev, sixth->time,
                                     sixth->speed, sixth->looping,
                                     dt, sixth_dur, state);
                }
                if (L->queued_tail_count > 4u &&
                    L->queued_tail[0].transition_active &&
                    L->queued_tail[1].transition_active &&
                    L->queued_tail[2].transition_active &&
                    L->queued_tail[3].transition_active &&
                    L->queued_tail[4].transition_active) {
                    AnimQueuedClip *seventh = &L->queued_tail[4];
                    const AnimClip *seventh_clip =
                        clip_at(clips, clip_count, seventh->clip_index);
                    f32 seventh_dur = seventh_clip ? seventh_clip->duration : 0.0f;
                    f32 seventh_prev = seventh->time;
                    advance_time_value(&seventh->time, seventh->speed,
                                       seventh->looping, dt, seventh_dur);
                    fire_clip_events(seventh_clip, seventh_prev, seventh->time,
                                     seventh->speed, seventh->looping,
                                     dt, seventh_dur, state);
                }
                if (L->queued_tail_count > 5u &&
                    L->queued_tail[0].transition_active &&
                    L->queued_tail[1].transition_active &&
                    L->queued_tail[2].transition_active &&
                    L->queued_tail[3].transition_active &&
                    L->queued_tail[4].transition_active &&
                    L->queued_tail[5].transition_active) {
                    AnimQueuedClip *eighth = &L->queued_tail[5];
                    const AnimClip *eighth_clip =
                        clip_at(clips, clip_count, eighth->clip_index);
                    f32 eighth_dur = eighth_clip ? eighth_clip->duration : 0.0f;
                    f32 eighth_prev = eighth->time;
                    advance_time_value(&eighth->time, eighth->speed,
                                       eighth->looping, dt, eighth_dur);
                    fire_clip_events(eighth_clip, eighth_prev, eighth->time,
                                     eighth->speed, eighth->looping,
                                     dt, eighth_dur, state);
                }
                if (L->transition_weight <= 0.0f) promote_mask |= 1u << li;
            } else if (layer_has_queued(L)) {
                promote_mask |= 1u << li;
            } else if (li > 0u && !L->active && L->layer_blend <= 0.0f) {
                L->weight = 0.0f;
                L->repeat_count = 0u;
            }
            continue;
        }
        if (L->weight <= 0.0f && !layer_has_queued(L)) continue;

        const AnimClip *clip = clip_at(clips, clip_count, L->clip_index);
        f32 dur = clip ? clip->duration : 0.0f;
        bool two_active = L->queued_transition_active;
        bool three_active = two_active && L->queued_tail_count > 0u &&
                            L->queued_tail[0].transition_active;
        bool four_active = three_active && L->queued_tail_count > 1u &&
                           L->queued_tail[1].transition_active;
        bool five_active = four_active && L->queued_tail_count > 2u &&
                           L->queued_tail[2].transition_active;
        bool six_active = five_active && L->queued_tail_count > 3u &&
                          L->queued_tail[3].transition_active;
        bool seven_active = six_active && L->queued_tail_count > 4u &&
                            L->queued_tail[4].transition_active;
        bool eight_active = seven_active && L->queued_tail_count > 5u &&
                            L->queued_tail[5].transition_active;
        const AnimClip *queued_clip = NULL;
        f32 queued_dur = 0.0f;
        f32 queued_prev = 0.0f;
        const AnimClip *third_clip = NULL;
        f32 third_dur = 0.0f;
        f32 third_prev = 0.0f;
        const AnimClip *fourth_clip = NULL;
        f32 fourth_dur = 0.0f;
        f32 fourth_prev = 0.0f;
        const AnimClip *fifth_clip = NULL;
        f32 fifth_dur = 0.0f;
        f32 fifth_prev = 0.0f;
        const AnimClip *sixth_clip = NULL;
        f32 sixth_dur = 0.0f;
        f32 sixth_prev = 0.0f;
        const AnimClip *seventh_clip = NULL;
        f32 seventh_dur = 0.0f;
        f32 seventh_prev = 0.0f;
        const AnimClip *eighth_clip = NULL;
        f32 eighth_dur = 0.0f;
        f32 eighth_prev = 0.0f;
        if (two_active) {
            update_active_weights(L, dt);
            queued_clip = clip_at(clips, clip_count, L->queued_clip_index);
            queued_dur = queued_clip ? queued_clip->duration : 0.0f;
            queued_prev = L->queued_time;
        }
        if (three_active) {
            AnimQueuedClip *third = &L->queued_tail[0];
            third_clip = clip_at(clips, clip_count, third->clip_index);
            third_dur = third_clip ? third_clip->duration : 0.0f;
            third_prev = third->time;
        }
        if (four_active) {
            AnimQueuedClip *fourth = &L->queued_tail[1];
            fourth_clip = clip_at(clips, clip_count, fourth->clip_index);
            fourth_dur = fourth_clip ? fourth_clip->duration : 0.0f;
            fourth_prev = fourth->time;
        }
        if (five_active) {
            AnimQueuedClip *fifth = &L->queued_tail[2];
            fifth_clip = clip_at(clips, clip_count, fifth->clip_index);
            fifth_dur = fifth_clip ? fifth_clip->duration : 0.0f;
            fifth_prev = fifth->time;
        }
        if (six_active) {
            AnimQueuedClip *sixth = &L->queued_tail[3];
            sixth_clip = clip_at(clips, clip_count, sixth->clip_index);
            sixth_dur = sixth_clip ? sixth_clip->duration : 0.0f;
            sixth_prev = sixth->time;
        }
        if (seven_active) {
            AnimQueuedClip *seventh = &L->queued_tail[4];
            seventh_clip = clip_at(clips, clip_count, seventh->clip_index);
            seventh_dur = seventh_clip ? seventh_clip->duration : 0.0f;
            seventh_prev = seventh->time;
        }
        if (eight_active) {
            AnimQueuedClip *eighth = &L->queued_tail[5];
            eighth_clip = clip_at(clips, clip_count, eighth->clip_index);
            eighth_dur = eighth_clip ? eighth_clip->duration : 0.0f;
            eighth_prev = eighth->time;
        }
        f32 prev_time = L->time;
        advance_layer_time(L, dt, dur);
        fire_clip_events(clip, prev_time, L->time, L->speed, L->looping,
                         dt, dur, state);
        if (two_active) {
            advance_time_value(&L->queued_time, L->queued_speed,
                               L->queued_looping, dt, queued_dur);
            fire_clip_events(queued_clip, queued_prev, L->queued_time,
                             L->queued_speed, L->queued_looping,
                             dt, queued_dur, state);
        }
        if (three_active) {
            AnimQueuedClip *third = &L->queued_tail[0];
            advance_time_value(&third->time, third->speed, third->looping,
                               dt, third_dur);
            fire_clip_events(third_clip, third_prev, third->time,
                             third->speed, third->looping, dt, third_dur, state);
        }
        if (four_active) {
            AnimQueuedClip *fourth = &L->queued_tail[1];
            advance_time_value(&fourth->time, fourth->speed, fourth->looping,
                               dt, fourth_dur);
            fire_clip_events(fourth_clip, fourth_prev, fourth->time,
                             fourth->speed, fourth->looping,
                             dt, fourth_dur, state);
        }
        if (five_active) {
            AnimQueuedClip *fifth = &L->queued_tail[2];
            advance_time_value(&fifth->time, fifth->speed, fifth->looping,
                               dt, fifth_dur);
            fire_clip_events(fifth_clip, fifth_prev, fifth->time,
                             fifth->speed, fifth->looping,
                             dt, fifth_dur, state);
        }
        if (six_active) {
            AnimQueuedClip *sixth = &L->queued_tail[3];
            advance_time_value(&sixth->time, sixth->speed, sixth->looping,
                               dt, sixth_dur);
            fire_clip_events(sixth_clip, sixth_prev, sixth->time,
                             sixth->speed, sixth->looping,
                             dt, sixth_dur, state);
        }
        if (seven_active) {
            AnimQueuedClip *seventh = &L->queued_tail[4];
            advance_time_value(&seventh->time, seventh->speed, seventh->looping,
                               dt, seventh_dur);
            fire_clip_events(seventh_clip, seventh_prev, seventh->time,
                             seventh->speed, seventh->looping,
                             dt, seventh_dur, state);
        }
        if (eight_active) {
            AnimQueuedClip *eighth = &L->queued_tail[5];
            advance_time_value(&eighth->time, eighth->speed, eighth->looping,
                               dt, eighth_dur);
            fire_clip_events(eighth_clip, eighth_prev, eighth->time,
                             eighth->speed, eighth->looping,
                             dt, eighth_dur, state);
        }
        bool transition_done = two_active &&
            (L->transition_weight <= 0.0f ||
             (L->active && !L->looping && !L->repeat_last_key &&
              dur > 0.0f && L->time >= dur));

        if (L->weight <= 0.0f) {
            if (transition_done) promote_mask |= 1u << li;
            if (!two_active && layer_has_queued(L) && L->active && !L->looping &&
                !L->repeat_last_key && dur > 0.0f && L->time >= dur) {
                promote_mask |= 1u << li;
            }
            if (!two_active && layer_has_queued(L) && li > 0u && !L->active &&
                L->layer_blend <= 0.0f) {
                promote_mask |= 1u << li;
            }
            continue;
        }

        /* Seed the scratch buffer for bones the clip won't address.
         * clip_sample only writes bones that have animation channels. */
        u32 bc = state->bone_count;
        if (L->mode == ANIM_BLEND_ADDITIVE) {
            /* R305 (CORRECTNESS): an additive layer must seed unaddressed bones
             * with the additive-neutral pose (pos 0, identity rot, scale 1) — NOT
             * the running output. The additive mix below computes
             *   pos   += sample_pos * w
             *   rot    = nlerp(identity, sample_rot, w) * rot
             *   scale *= 1 + (sample_scl - 1) * w
             * so any bone the additive clip does NOT animate must contribute the
             * neutral delta. Seeding from state->local_* (as the OVERRIDE path
             * does) made every such bone add its own current transform back onto
             * itself (pos->pos*(1+w), an extra fractional rotation, scale scaled
             * again), corrupting all bones outside the additive clip's channels. */
            fill_bind_pose(sample_pos, sample_rot, sample_scl, bc);
        } else {
            /* OVERRIDE: seed from current output so unaddressed bones pass through
             * unchanged (lerp(x, x, w) == x) rather than snapping to bind pose. */
            memcpy(sample_pos, state->local_positions, bc * sizeof(Vec3));
            memcpy(sample_rot, state->local_rotations, bc * sizeof(Quat));
            memcpy(sample_scl, state->local_scales,    bc * sizeof(Vec3));
        }
        if (clip) clip_sample(clip, L->time, sample_pos, sample_rot,
                              sample_scl, state->bone_count);

        if (two_active &&
            (L->mode == ANIM_BLEND_ADDITIVE || queued_clip || three_active)) {
            Vec3 queued_pos[ANIM_BLEND_MAX_BONES];
            Quat queued_rot[ANIM_BLEND_MAX_BONES];
            Vec3 queued_scl[ANIM_BLEND_MAX_BONES];
            if (L->mode == ANIM_BLEND_ADDITIVE) {
                fill_bind_pose(queued_pos, queued_rot, queued_scl, bc);
            } else {
                memcpy(queued_pos, state->local_positions, bc * sizeof(Vec3));
                memcpy(queued_rot, state->local_rotations, bc * sizeof(Quat));
                memcpy(queued_scl, state->local_scales, bc * sizeof(Vec3));
            }
            if (queued_clip) {
                clip_sample(queued_clip, L->queued_time, queued_pos, queued_rot,
                            queued_scl, state->bone_count);
            }
            for (u32 b = 0; b < state->bone_count; ++b) {
                sample_pos[b] = vec3_add(
                    vec3_scale(sample_pos[b], L->transition_weight),
                    vec3_scale(queued_pos[b], L->queued_transition_weight));
                sample_rot[b] = blend_rotation_weighted(
                    sample_rot[b], queued_rot[b], L->transition_weight,
                    L->queued_transition_weight);
                sample_scl[b] = vec3_add(
                    vec3_scale(sample_scl[b], L->transition_weight),
                    vec3_scale(queued_scl[b], L->queued_transition_weight));
            }
            if (three_active) {
                AnimQueuedClip *third = &L->queued_tail[0];
                Vec3 third_pos[ANIM_BLEND_MAX_BONES];
                Quat third_rot[ANIM_BLEND_MAX_BONES];
                Vec3 third_scl[ANIM_BLEND_MAX_BONES];
                if (L->mode == ANIM_BLEND_ADDITIVE) {
                    fill_bind_pose(third_pos, third_rot, third_scl, bc);
                } else {
                    memcpy(third_pos, state->local_positions, bc * sizeof(Vec3));
                    memcpy(third_rot, state->local_rotations, bc * sizeof(Quat));
                    memcpy(third_scl, state->local_scales, bc * sizeof(Vec3));
                }
                if (third_clip) {
                    clip_sample(third_clip, third->time, third_pos, third_rot,
                                third_scl, state->bone_count);
                }
                for (u32 b = 0; b < state->bone_count; ++b) {
                    sample_pos[b] = vec3_add(
                        sample_pos[b],
                        vec3_scale(third_pos[b], third->transition_weight));
                    sample_rot[b] = blend_rotation_weighted(
                        sample_rot[b], third_rot[b],
                        L->transition_weight + L->queued_transition_weight,
                        third->transition_weight);
                    sample_scl[b] = vec3_add(
                        sample_scl[b],
                        vec3_scale(third_scl[b], third->transition_weight));
                }
            }
            if (four_active) {
                AnimQueuedClip *fourth = &L->queued_tail[1];
                Vec3 fourth_pos[ANIM_BLEND_MAX_BONES];
                Quat fourth_rot[ANIM_BLEND_MAX_BONES];
                Vec3 fourth_scl[ANIM_BLEND_MAX_BONES];
                if (L->mode == ANIM_BLEND_ADDITIVE) {
                    fill_bind_pose(fourth_pos, fourth_rot, fourth_scl, bc);
                } else {
                    memcpy(fourth_pos, state->local_positions, bc * sizeof(Vec3));
                    memcpy(fourth_rot, state->local_rotations, bc * sizeof(Quat));
                    memcpy(fourth_scl, state->local_scales, bc * sizeof(Vec3));
                }
                if (fourth_clip) {
                    clip_sample(fourth_clip, fourth->time, fourth_pos, fourth_rot,
                                fourth_scl, state->bone_count);
                }
                for (u32 b = 0; b < state->bone_count; ++b) {
                    sample_pos[b] = vec3_add(
                        sample_pos[b], vec3_scale(fourth_pos[b], fourth->transition_weight));
                    sample_rot[b] = blend_rotation_weighted(
                        sample_rot[b], fourth_rot[b],
                        L->transition_weight + L->queued_transition_weight +
                            L->queued_tail[0].transition_weight,
                        fourth->transition_weight);
                    sample_scl[b] = vec3_add(
                        sample_scl[b], vec3_scale(fourth_scl[b], fourth->transition_weight));
                }
            }
            if (five_active) {
                AnimQueuedClip *fifth = &L->queued_tail[2];
                Vec3 fifth_pos[ANIM_BLEND_MAX_BONES];
                Quat fifth_rot[ANIM_BLEND_MAX_BONES];
                Vec3 fifth_scl[ANIM_BLEND_MAX_BONES];
                if (L->mode == ANIM_BLEND_ADDITIVE) {
                    fill_bind_pose(fifth_pos, fifth_rot, fifth_scl, bc);
                } else {
                    memcpy(fifth_pos, state->local_positions, bc * sizeof(Vec3));
                    memcpy(fifth_rot, state->local_rotations, bc * sizeof(Quat));
                    memcpy(fifth_scl, state->local_scales, bc * sizeof(Vec3));
                }
                if (fifth_clip) {
                    clip_sample(fifth_clip, fifth->time, fifth_pos, fifth_rot,
                                fifth_scl, state->bone_count);
                }
                for (u32 b = 0; b < state->bone_count; ++b) {
                    sample_pos[b] = vec3_add(
                        sample_pos[b], vec3_scale(fifth_pos[b], fifth->transition_weight));
                    sample_rot[b] = blend_rotation_weighted(
                        sample_rot[b], fifth_rot[b],
                        L->transition_weight + L->queued_transition_weight +
                            L->queued_tail[0].transition_weight +
                            L->queued_tail[1].transition_weight,
                        fifth->transition_weight);
                    sample_scl[b] = vec3_add(
                        sample_scl[b], vec3_scale(fifth_scl[b], fifth->transition_weight));
                }
            }
            if (six_active) {
                AnimQueuedClip *sixth = &L->queued_tail[3];
                Vec3 sixth_pos[ANIM_BLEND_MAX_BONES];
                Quat sixth_rot[ANIM_BLEND_MAX_BONES];
                Vec3 sixth_scl[ANIM_BLEND_MAX_BONES];
                if (L->mode == ANIM_BLEND_ADDITIVE) {
                    fill_bind_pose(sixth_pos, sixth_rot, sixth_scl, bc);
                } else {
                    memcpy(sixth_pos, state->local_positions, bc * sizeof(Vec3));
                    memcpy(sixth_rot, state->local_rotations, bc * sizeof(Quat));
                    memcpy(sixth_scl, state->local_scales, bc * sizeof(Vec3));
                }
                if (sixth_clip) {
                    clip_sample(sixth_clip, sixth->time, sixth_pos, sixth_rot,
                                sixth_scl, state->bone_count);
                }
                for (u32 b = 0; b < state->bone_count; ++b) {
                    sample_pos[b] = vec3_add(
                        sample_pos[b], vec3_scale(sixth_pos[b], sixth->transition_weight));
                    sample_rot[b] = blend_rotation_weighted(
                        sample_rot[b], sixth_rot[b],
                        L->transition_weight + L->queued_transition_weight +
                            L->queued_tail[0].transition_weight +
                            L->queued_tail[1].transition_weight +
                            L->queued_tail[2].transition_weight,
                        sixth->transition_weight);
                    sample_scl[b] = vec3_add(
                        sample_scl[b], vec3_scale(sixth_scl[b], sixth->transition_weight));
                }
            }
            if (seven_active) {
                AnimQueuedClip *seventh = &L->queued_tail[4];
                Vec3 seventh_pos[ANIM_BLEND_MAX_BONES];
                Quat seventh_rot[ANIM_BLEND_MAX_BONES];
                Vec3 seventh_scl[ANIM_BLEND_MAX_BONES];
                if (L->mode == ANIM_BLEND_ADDITIVE) {
                    fill_bind_pose(seventh_pos, seventh_rot, seventh_scl, bc);
                } else {
                    memcpy(seventh_pos, state->local_positions, bc * sizeof(Vec3));
                    memcpy(seventh_rot, state->local_rotations, bc * sizeof(Quat));
                    memcpy(seventh_scl, state->local_scales, bc * sizeof(Vec3));
                }
                if (seventh_clip) {
                    clip_sample(seventh_clip, seventh->time, seventh_pos, seventh_rot,
                                seventh_scl, state->bone_count);
                }
                for (u32 b = 0; b < state->bone_count; ++b) {
                    sample_pos[b] = vec3_add(
                        sample_pos[b], vec3_scale(seventh_pos[b], seventh->transition_weight));
                    sample_rot[b] = blend_rotation_weighted(
                        sample_rot[b], seventh_rot[b],
                        L->transition_weight + L->queued_transition_weight +
                            L->queued_tail[0].transition_weight +
                            L->queued_tail[1].transition_weight +
                            L->queued_tail[2].transition_weight +
                            L->queued_tail[3].transition_weight,
                        seventh->transition_weight);
                    sample_scl[b] = vec3_add(
                        sample_scl[b], vec3_scale(seventh_scl[b], seventh->transition_weight));
                }
            }
            if (eight_active) {
                AnimQueuedClip *eighth = &L->queued_tail[5];
                Vec3 eighth_pos[ANIM_BLEND_MAX_BONES];
                Quat eighth_rot[ANIM_BLEND_MAX_BONES];
                Vec3 eighth_scl[ANIM_BLEND_MAX_BONES];
                if (L->mode == ANIM_BLEND_ADDITIVE) {
                    fill_bind_pose(eighth_pos, eighth_rot, eighth_scl, bc);
                } else {
                    memcpy(eighth_pos, state->local_positions, bc * sizeof(Vec3));
                    memcpy(eighth_rot, state->local_rotations, bc * sizeof(Quat));
                    memcpy(eighth_scl, state->local_scales, bc * sizeof(Vec3));
                }
                if (eighth_clip) {
                    clip_sample(eighth_clip, eighth->time, eighth_pos, eighth_rot,
                                eighth_scl, state->bone_count);
                }
                for (u32 b = 0; b < state->bone_count; ++b) {
                    sample_pos[b] = vec3_add(
                        sample_pos[b], vec3_scale(eighth_pos[b], eighth->transition_weight));
                    sample_rot[b] = blend_rotation_weighted(
                        sample_rot[b], eighth_rot[b],
                        L->transition_weight + L->queued_transition_weight +
                            L->queued_tail[0].transition_weight +
                            L->queued_tail[1].transition_weight +
                            L->queued_tail[2].transition_weight +
                            L->queued_tail[3].transition_weight +
                            L->queued_tail[4].transition_weight,
                        eighth->transition_weight);
                    sample_scl[b] = vec3_add(
                        sample_scl[b], vec3_scale(eighth_scl[b], eighth->transition_weight));
                }
            }
        }

        if (state->crossfade.active && state->crossfade.layer_index == li) {
            /* R269 (CORRECTNESS): during the fade L->clip_index is still the
             * FROM clip (anim_crossfade only switches it at fade_done), so the
             * main clip_sample above already produced the from-pose in sample_*.
             * Blend it TOWARD the incoming TO clip by fade_t (0 -> from, 1 -> to).
             * The old code instead re-sampled the FROM clip into from_* and did
             * lerp(from_*, sample_*, fade_t) = lerp(from, from) — the TO clip was
             * never sampled, so a gradual crossfade held the from-pose the whole
             * duration and then hard-cut to the to-clip when it completed. */
            const AnimClip *to_clip = clip_at(clips, clip_count,
                                              state->crossfade.to_clip);
            if (to_clip) {
                /* R418: stack, not static (non-reentrant) — see sample_* above. */
                Vec3 to_pos[ANIM_BLEND_MAX_BONES];
                Quat to_rot[ANIM_BLEND_MAX_BONES];
                Vec3 to_scl[ANIM_BLEND_MAX_BONES];
                u32 bc2 = state->bone_count;
                /* R350: match the main sample-path seed by mode. OVERRIDE keeps
                 * unaddressed bones as current output; ADDITIVE must seed the
                 * neutral delta (bind) — seeding from local_* made unaddressed
                 * bones lerp toward the running pose and then add that delta. */
                if (L->mode == ANIM_BLEND_ADDITIVE) {
                    fill_bind_pose(to_pos, to_rot, to_scl, bc2);
                } else {
                    memcpy(to_pos, state->local_positions, bc2 * sizeof(Vec3));
                    memcpy(to_rot, state->local_rotations, bc2 * sizeof(Quat));
                    memcpy(to_scl, state->local_scales,    bc2 * sizeof(Vec3));
                }
                /* No separate to-clip time is tracked; wrap the layer time (same
                 * approximation the from side used previously). */
                f32 tt = L->time;
                if (to_clip->duration > 0.0f)
                    tt = fmodf(tt, to_clip->duration);
                clip_sample(to_clip, tt, to_pos, to_rot, to_scl,
                            state->bone_count);
                for (u32 b = 0; b < state->bone_count; b++) {
                    sample_pos[b] = vec3_lerp(sample_pos[b], to_pos[b], fade_t);
                    sample_rot[b] = quat_nlerp(sample_rot[b], to_rot[b], fade_t);
                    sample_scl[b] = vec3_lerp(sample_scl[b], to_scl[b], fade_t);
                }
            }
        }

        /* Mix scratch into output, honoring weight, mask, and mode. */
        f32 w = clampf(L->weight, 0.0f, 1.0f);
        if (li > 0u) w *= L->additive_weight;
        if (li > 0u) w *= L->layer_blend;
        if (li > 0u && state->layers[0].disable_multilayer) w = 0.0f;
        for (u32 b = 0; b < state->bone_count; b++) {
            if (!layer_includes_bone(L, b)) continue;

            if (L->mode == ANIM_BLEND_OVERRIDE) {
                state->local_positions[b] =
                    vec3_lerp(state->local_positions[b], sample_pos[b], w);
                state->local_rotations[b] =
                    quat_nlerp(state->local_rotations[b], sample_rot[b], w);
                state->local_scales[b] =
                    vec3_lerp(state->local_scales[b], sample_scl[b], w);
            } else { /* ANIM_BLEND_ADDITIVE */
                /* Treat sampled rotation as a delta applied on top. */
                Quat delta = quat_nlerp(QUAT_IDENTITY, sample_rot[b], w);
                state->local_rotations[b] =
                    quat_normalize(quat_mul(delta, state->local_rotations[b]));
                state->local_positions[b] =
                    vec3_add(state->local_positions[b], vec3_scale(sample_pos[b], w));
                /* Multiplicative additive scale. */
                Vec3 s = state->local_scales[b];
                s.e[0] *= 1.0f + (sample_scl[b].e[0] - 1.0f) * w;
                s.e[1] *= 1.0f + (sample_scl[b].e[1] - 1.0f) * w;
                s.e[2] *= 1.0f + (sample_scl[b].e[2] - 1.0f) * w;
                state->local_scales[b] = s;
            }
        }

        if (transition_done) promote_mask |= 1u << li;
        if (!two_active && layer_has_queued(L) && L->active && !L->looping &&
            !L->repeat_last_key && dur > 0.0f && L->time >= dur) {
            promote_mask |= 1u << li;
        }
        if (!two_active && li > 0u && !L->active && L->layer_blend <= 0.0f) {
            if (layer_has_queued(L)) {
                promote_mask |= 1u << li;
            } else {
                L->weight = 0.0f;
                L->repeat_count = 0u;
            }
        }
    }

    if (fade_done) {
        AnimationLayer *L = &state->layers[state->crossfade.layer_index];
        L->clip_index = state->crossfade.to_clip;
        L->repeat_count = 0u;
        L->initial_keytime_pending = false;
        L->initial_keytime = 0.0f;
        /* R351: align instant crossfade — non-looping layers restart at the
         * to-clip origin. Leaving the from-clip clock made the next
         * advance_layer_time clamp time to to_duration (hard cut to end pose).
         * Looping layers keep phase via fmod into the to-clip duration. */
        if (!L->looping) {
            L->time = 0.0f;
        } else {
            const AnimClip *to = clip_at(clips, clip_count, L->clip_index);
            if (to && to->duration > 0.0f)
                L->time = fmodf(L->time, to->duration);
        }
        state->crossfade.active = false;
    }

    for (u32 li = 0; li < ANIM_MAX_LAYERS; li++) {
        if (!(promote_mask & (1u << li))) continue;
        promote_queued(state, li);
    }
}

/* ----------------------------------------------------------------- */
/* IK system                                                         */
/* ----------------------------------------------------------------- */

void anim_ik_init(IKSystem *ik) {
    if (!ik) return;
    memset(ik, 0, sizeof(*ik));
}

void anim_ik_set_target(IKSystem *ik, u32 index,
                        u32 root, u32 mid, u32 tip,
                        Vec3 target, Vec3 pole) {
    if (!ik || index >= ANIM_MAX_IK_TARGETS) return;
    IKTarget *T = &ik->targets[index];
    T->chain_root  = root;
    T->chain_mid   = mid;
    T->chain_tip   = tip;
    T->target_pos  = target;
    T->pole_target = pole;
    if (T->weight <= 0.0f) T->weight = 1.0f;
    T->active      = true;
    if (index >= ik->target_count) ik->target_count = index + 1;
}

void anim_ik_set_weight(IKSystem *ik, u32 index, f32 weight) {
    if (!ik || index >= ANIM_MAX_IK_TARGETS) return;
    ik->targets[index].weight = clampf(weight, 0.0f, 1.0f);
}

void anim_ik_set_active(IKSystem *ik, u32 index, bool active) {
    if (!ik || index >= ANIM_MAX_IK_TARGETS) return;
    ik->targets[index].active = active;
}

void anim_ik_set_physics_suspended(IKSystem *ik, bool suspended) {
    if (!ik) return;
    ik->physics_suspended = suspended;
}

bool anim_ik_physics_acquire(IKSystem *ik) {
    if (!ik || ik->physics_ragdoll_count == UINT32_MAX) return false;
    ik->physics_ragdoll_count++;
    return true;
}

void anim_ik_physics_release(IKSystem *ik) {
    if (!ik || ik->physics_ragdoll_count == 0u) return;
    ik->physics_ragdoll_count--;
}

static Vec3 mat4_get_translation(const Mat4 *m) {
    return (Vec3){{m->e[3][0], m->e[3][1], m->e[3][2]}};
}

/* Re-express a world-space rotation delta `d` in the local frame of a joint
 * whose world matrix is `world`: returns inv(W) * d * W, where W is the
 * joint's world rotation (matrix columns normalized to drop scale). Then
 * local * result == inv(parent_world) * d * parent_world * local, i.e. the
 * joint's world rotation becomes d * W. Conjugating by W only rotates the
 * vector part by W^T. Returns false for a degenerate (zero-scale) frame. */
static bool ik_world_delta_to_local(const Mat4 *world, Quat d, Quat *out) {
    Vec3 c[3];
    for (u32 k = 0; k < 3u; k++) {
        c[k] = (Vec3){{world->e[k][0], world->e[k][1], world->e[k][2]}};
        if (!(vec3_dot(c[k], c[k]) > 1e-12f)) return false;
        c[k] = vec3_normalize(c[k]);
    }
    Vec3 v = (Vec3){{d.e[0], d.e[1], d.e[2]}};
    *out = (Quat){{vec3_dot(c[0], v), vec3_dot(c[1], v), vec3_dot(c[2], v),
                   d.e[3]}};
    return true;
}

void anim_ik_two_bone(Vec3 root_pos, Vec3 mid_pos, Vec3 tip_pos,
                      Vec3 target, Vec3 pole_target,
                      Quat *out_root_rot, Quat *out_mid_rot) {
    /*
     * Analytic Two-Bone IK following the standard "law of cosines" derivation.
     * Solves for delta rotations at root and mid joints (in world space) so
     * that the tip reaches `target`. `pole_target` defines the bend plane.
     */
    Vec3 ab = vec3_sub(mid_pos, root_pos);   /* upper bone vector */
    Vec3 cb = vec3_sub(mid_pos, tip_pos);    /* mid->tip reversed  */
    Vec3 ac = vec3_sub(tip_pos, root_pos);   /* current chain vec  */
    Vec3 at = vec3_sub(target, root_pos);    /* desired chain vec  */

    f32 lab = vec3_len(ab);
    f32 lcb = vec3_len(cb);
    f32 lat = clampf(vec3_len(at), 0.001f, lab + lcb - 0.001f);

    f32 eps = 1e-6f;
    if (lab < eps || lcb < eps) {
        if (out_root_rot) *out_root_rot = QUAT_IDENTITY;
        if (out_mid_rot)  *out_mid_rot  = QUAT_IDENTITY;
        return;
    }

    /* Current angles: the arctangent of cross_len over dot avoids the clamp
     * and is more robust near 0 and pi than acosf(clamp(dot)). math_atan2f is
     * built from IEEE + - * / only, so the angles are the same bits on every
     * libm. */
    Vec3 ac_n = vec3_normalize(ac);
    Vec3 ab_n = vec3_normalize(ab);
    Vec3 ba_n = vec3_normalize(vec3_sub(root_pos, mid_pos));
    Vec3 bc_n = vec3_normalize(vec3_sub(tip_pos, mid_pos));
    Vec3 at_n = vec3_normalize(at);

    f32 ac_ab_0 = math_atan2f(vec3_len(vec3_cross(ac_n, ab_n)), vec3_dot(ac_n, ab_n));
    f32 ba_bc_0 = math_atan2f(vec3_len(vec3_cross(ba_n, bc_n)), vec3_dot(ba_n, bc_n));
    f32 ac_at_0 = math_atan2f(vec3_len(vec3_cross(ac_n, at_n)), vec3_dot(ac_n, at_n));

    /* Desired angles (law of cosines via atan2 — avoids clamp + acosf).
     * Use fast_rsqrt for sin computation: sqrt(x) = x * rsqrt(x). */
    f32 lab2 = lab * lab, lcb2 = lcb * lcb, lat2 = lat * lat;
    f32 cos_ac_ab = (lab2 + lat2 - lcb2) / (2.0f * lab * lat);
    f32 sin2_ac_ab = fmaxf(1.0f - cos_ac_ab * cos_ac_ab, 0.0f);
    f32 sin_ac_ab = sin2_ac_ab > 1e-12f ? sin2_ac_ab * fast_rsqrt(sin2_ac_ab) : 0.0f;
    f32 ac_ab_1 = math_atan2f(sin_ac_ab, cos_ac_ab);

    f32 cos_ba_bc = (lab2 + lcb2 - lat2) / (2.0f * lab * lcb);
    f32 sin2_ba_bc = fmaxf(1.0f - cos_ba_bc * cos_ba_bc, 0.0f);
    f32 sin_ba_bc = sin2_ba_bc > 1e-12f ? sin2_ba_bc * fast_rsqrt(sin2_ba_bc) : 0.0f;
    f32 ba_bc_1 = math_atan2f(sin_ba_bc, cos_ba_bc);

    /* Bend axis. The angle corrections below are exact only about the
     * normal of the plane the chain bends in, so a bent chain keeps its own
     * bend plane (the axis that turns ac toward ab). A straight chain has
     * no plane yet: the pole picks it, and an axis perpendicular to ac is
     * used when the pole is collinear with the chain too. */
    Vec3 pole_dir = vec3_sub(pole_target, root_pos);
    Vec3 axis0 = vec3_cross(ac_n, ab_n);
    if (vec3_len(axis0) < 1e-4f) axis0 = vec3_cross(ac, pole_dir);
    if (vec3_len(axis0) < eps) {
        /* Pole degenerate: pick any perpendicular to ac. */
        Vec3 up = (Vec3){{0, 1, 0}};
        if (fabsf(vec3_dot(ac_n, up)) > 0.95f) up = (Vec3){{1, 0, 0}};
        axis0 = vec3_cross(ac, up);
    }
    axis0 = vec3_normalize(axis0);

    /* Reach axis: rotates current chain (ac) to point at target (at). */
    Vec3 axis1 = vec3_cross(ac, at);
    if (vec3_len(axis1) < eps) axis1 = axis0;
    axis1 = vec3_normalize(axis1);

    Quat r0 = quat_from_axis_angle(axis0, ac_ab_1 - ac_ab_0);
    Quat r1 = quat_from_axis_angle(axis0, ba_bc_1 - ba_bc_0);
    Quat r2 = quat_from_axis_angle(axis1, ac_at_0);

    if (out_root_rot) *out_root_rot = quat_normalize(quat_mul(r2, r0));
    if (out_mid_rot)  *out_mid_rot  = quat_normalize(r1);
}

void anim_ik_solve(IKSystem *ik, Vec3 *positions, Quat *rotations,
                   const Mat4 *world_transforms, u32 bone_count) {
    (void)positions;
    if (!ik || !rotations || !world_transforms || bone_count == 0u ||
        ik->physics_suspended || ik->physics_ragdoll_count > 0u) return;

    for (u32 i = 0; i < ik->target_count && i < ANIM_MAX_IK_TARGETS; i++) {
        IKTarget *T = &ik->targets[i];
        if (!T->active || T->weight <= 0.0f) continue;
        /* R352: set_target does not know the caller's bone array length. */
        if (T->chain_root >= bone_count || T->chain_mid >= bone_count ||
            T->chain_tip >= bone_count)
            continue;

        Vec3 root_pos = mat4_get_translation(&world_transforms[T->chain_root]);
        Vec3 mid_pos  = mat4_get_translation(&world_transforms[T->chain_mid]);
        Vec3 tip_pos  = mat4_get_translation(&world_transforms[T->chain_tip]);

        Quat root_delta;
        Quat mid_delta;
        anim_ik_two_bone(root_pos, mid_pos, tip_pos,
                         T->target_pos, T->pole_target,
                         &root_delta, &mid_delta);

        f32 w = clampf(T->weight, 0.0f, 1.0f);
        Quat root_w = quat_nlerp(QUAT_IDENTITY, root_delta, w);
        Quat mid_w  = quat_nlerp(QUAT_IDENTITY, mid_delta,  w);

        /* The deltas are world-space (the mid delta in the frame before the
         * root delta is applied); convert each into its joint's local frame
         * using the pre-solve world rotation, so a rotated parent of the
         * chain root is honoured. */
        Quat root_local;
        Quat mid_local;
        if (!ik_world_delta_to_local(&world_transforms[T->chain_root], root_w,
                                     &root_local) ||
            !ik_world_delta_to_local(&world_transforms[T->chain_mid], mid_w,
                                     &mid_local))
            continue;

        rotations[T->chain_root] =
            quat_normalize(quat_mul(rotations[T->chain_root], root_local));
        rotations[T->chain_mid] =
            quat_normalize(quat_mul(rotations[T->chain_mid], mid_local));
    }
}

bool anim_ik_solve_unless_ragdoll(IKSystem *ik, Vec3 *positions, Quat *rotations,
                                  const Mat4 *world_transforms, u32 bone_count,
                                  bool ragdoll_active) {
    if (ragdoll_active || !ik || !positions || !rotations ||
        !world_transforms || bone_count == 0u) return false;
    /* anim_ik_solve is a no-op while physics owns the pose; report it. */
    if (ik->physics_suspended || ik->physics_ragdoll_count > 0u) return false;
    anim_ik_solve(ik, positions, rotations, world_transforms, bone_count);
    return true;
}

void anim_ik_set_slot(IKSystem *ik, AnimIkSlot slot,
                      u32 root, u32 mid, u32 tip,
                      Vec3 target, Vec3 pole, f32 weight) {
    if (!ik || (slot != ANIM_IK_SLOT_AIM && slot != ANIM_IK_SLOT_LOOK)) {
        return;
    }
    if (root >= SKELETON_MAX_JOINTS || mid >= SKELETON_MAX_JOINTS ||
        tip >= SKELETON_MAX_JOINTS) {
        return;
    }
    u32 index = (u32)slot;
    anim_ik_set_target(ik, index, root, mid, tip, target, pole);
    if (weight < 0.0f) {
        weight = 0.0f;
    } else if (weight > 1.0f) {
        weight = 1.0f;
    }
    ik->targets[index].weight = weight;
    ik->targets[index].active = weight > 0.0f;
}
