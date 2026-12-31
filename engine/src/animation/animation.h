#pragma once
/*
 * Layered animation blending + Two-Bone IK
 * -----------------------------------------
 * Sits on top of skeleton.h's AnimClip data. The blend state owns the
 * final per-bone local TRS arrays. IK solving is an optional pass that
 * runs after blending and mutates local rotations in place.
 *
 * Constraints:
 *   - Pose and joint storage is fixed-size; extended FIFO tails are owned
 *     by the blend state and released by anim_blend_state_destroy.
 *   - The first current/pending pair does not allocate; deeper FIFO tails
 *     grow geometrically and must not be shallow-copied between owners.
 *   - The legacy bone mask is a 64-bit bitmask; its zero value means no filtering.
 *     A separate per-layer enable array covers every joint and defaults to enabled.
 *   - Backward compatible with existing skeleton/AnimClip API.
 */

#include <core/types.h>
#include <math/math.h>
#include <animation/skeleton.h>

#define ANIM_MAX_LAYERS        16
#define ANIM_MAX_IK_TARGETS    8
#define ANIM_BLEND_MAX_BONES   SKELETON_MAX_JOINTS

typedef enum {
    ANIM_BLEND_OVERRIDE = 0,
    ANIM_BLEND_ADDITIVE = 1,
} AnimBlendMode;

typedef struct {
    u32 clip_index;
    f32 speed;
    bool looping;
    f32 time;
    f32 transition_priority;
    f32 transition_weight;
    f32 transition_time;
    bool transition_active;
} AnimQueuedClip;

typedef struct {
    u32           clip_index;
    f32           time;
    f32           speed;
    f32           weight;
    f32           additive_weight;
    bool          disable_multilayer;
    f32           layer_blend;
    f32           layer_blend_time;
    AnimBlendMode mode;
    u64           bone_mask;
    u8            joint_enabled[ANIM_BLEND_MAX_BONES];
    bool          looping;
    bool          active;
    u32           queued_clip_index;
    f32           queued_speed;
    bool          queued_looping;
    bool          has_queued_clip;
    AnimQueuedClip *queued_tail;
    u32           queued_tail_count;
    u32           queued_tail_capacity;
    f32           transition_weight;
    f32           queued_time;
    f32           queued_transition_priority;
    f32           queued_transition_weight;
    f32           queued_transition_time;
    bool          queued_transition_active;
    bool          repeat_last_key;
    u32           repeat_count;
    bool          queued_start_after;
    bool          queued_start_at_keytime;
    f32           queued_keytime;
    bool          initial_keytime_pending;
    f32           initial_keytime;
} AnimationLayer;

typedef struct {
    u32  from_clip;
    u32  to_clip;
    u32  layer_index;
    f32  duration;
    f32  inv_duration;  /* 1.0f / duration, precomputed to avoid per-frame division */
    f32  elapsed;
    bool active;
} AnimCrossfade;

typedef void (*AnimEventCallback)(const char *event_name, f32 time, void *user_data);

typedef struct {
    AnimationLayer    layers[ANIM_MAX_LAYERS];
    u32               layer_count;
    AnimCrossfade     crossfade;

    /* Final per-bone local-space TRS (output of anim_blend_evaluate). */
    Vec3              local_positions[ANIM_BLEND_MAX_BONES];
    Quat              local_rotations[ANIM_BLEND_MAX_BONES];
    Vec3              local_scales[ANIM_BLEND_MAX_BONES];
    u32               bone_count;

    AnimEventCallback event_callback;
    void             *event_user_data;
} AnimBlendState;

typedef struct {
    u32  chain_root;
    u32  chain_mid;
    u32  chain_tip;
    Vec3 target_pos;
    Vec3 pole_target;
    f32  weight;
    bool active;
} IKTarget;

typedef struct {
    IKTarget targets[ANIM_MAX_IK_TARGETS];
    u32      target_count;
    bool     physics_suspended;
    u32      physics_ragdoll_count;
} IKSystem;

/* ---- Blend state lifecycle ---- */
void anim_blend_state_init(AnimBlendState *state, u32 bone_count);
void anim_blend_state_destroy(AnimBlendState *state);

/* ---- Layer operations ---- */
void anim_layer_play(AnimBlendState *state, u32 layer, u32 clip_index, f32 speed, bool loop);
u32 anim_layer_queue_count(const AnimBlendState *state, u32 layer);
u32 anim_layer_queue_active_count(const AnimBlendState *state, u32 layer);
bool anim_layer_queue_transition(AnimBlendState *state, u32 layer,
                                 u32 clip_index, f32 speed, bool loop,
                                 f32 transition_time);
bool anim_layer_queue_start_after(AnimBlendState *state, u32 layer,
                                  u32 clip_index, f32 speed, bool loop,
                                  f32 transition_time);
bool anim_layer_queue_start_at_keytime(AnimBlendState *state, u32 layer,
                                       u32 clip_index, f32 speed, bool loop,
                                       f32 transition_time, f32 key_time);
bool anim_layer_queue_clip(AnimBlendState *state, u32 layer,
                           u32 clip_index, f32 speed, bool loop);
bool anim_layer_fade_in(AnimBlendState *state, u32 layer,
                        u32 clip_index, f32 speed, bool loop,
                        f32 duration);
bool anim_layer_fade_out(AnimBlendState *state,
                         u32 layer, f32 duration);
/* Weight is clamped to [0, 1]; NaN is treated as 0. */
void anim_layer_set_weight(AnimBlendState *state, u32 layer, f32 weight);
bool anim_layer_set_additive_weight(AnimBlendState *state,
                                    u32 layer, f32 weight);
bool anim_layer_set_repeat_last_key(AnimBlendState *state,
                                    u32 layer, bool enabled);
bool anim_layer_set_multilayer_disabled(AnimBlendState *state,
                                        u32 layer, bool disabled);
void anim_layer_set_bone_mask(AnimBlendState *state, u32 layer, u64 mask);
bool anim_layer_set_joint_enabled(AnimBlendState *state, u32 layer,
                                  u32 joint, bool enabled);
bool anim_layer_set_all_joints_enabled(AnimBlendState *state,
                                       u32 layer, u8 value);
bool anim_layer_joint_enabled(const AnimBlendState *state,
                              u32 layer, u32 joint);
void anim_layer_set_mode(AnimBlendState *state, u32 layer, AnimBlendMode mode);
void anim_layer_stop(AnimBlendState *state, u32 layer);

/* ---- Crossfade (single, applies to a specific layer) ----
 * duration <= 0 or non-finite (NaN, inf) switches instantly: the layer plays
 * new_clip from time 0, gets weight 1 if its weight was 0, and is counted in
 * layer_count. A finite positive duration blends over that many seconds. */
void anim_crossfade(AnimBlendState *state, u32 layer, u32 new_clip, f32 duration);

/* ---- Per-frame evaluation ---- */
void anim_blend_evaluate(AnimBlendState *state, f32 dt,
                         const AnimClip *clips, u32 clip_count);

/* ---- Animation events ---- */
void anim_set_event_callback(AnimBlendState *state, AnimEventCallback cb, void *user_data);

/* ---- IK system ---- */
void anim_ik_init(IKSystem *ik);
void anim_ik_set_target(IKSystem *ik, u32 index,
                        u32 root, u32 mid, u32 tip,
                        Vec3 target, Vec3 pole);
void anim_ik_set_weight(IKSystem *ik, u32 index, f32 weight);
void anim_ik_set_active(IKSystem *ik, u32 index, bool active);
void anim_ik_set_physics_suspended(IKSystem *ik, bool suspended);
bool anim_ik_physics_acquire(IKSystem *ik);
void anim_ik_physics_release(IKSystem *ik);

/*
 * Apply all active IK targets. `world_transforms` provides the current
 * world-space matrices for each joint (caller computes them from the
 * blend output). `positions` and `rotations` are the per-bone local TRS
 * to be modified in place. The world-space deltas from anim_ik_two_bone are
 * converted into each joint's local frame using its world rotation, so the
 * chain root may hang under a rotated parent. Does nothing while
 * physics_suspended is set or physics_ragdoll_count > 0.
 */
void anim_ik_solve(IKSystem *ik, Vec3 *positions, Quat *rotations,
                   const Mat4 *world_transforms, u32 bone_count);
/* Returns false without changing TRS when ragdoll owns the pose (ragdoll_active,
 * physics_suspended or physics_ragdoll_count > 0) or input is invalid; true
 * only when anim_ik_solve actually ran. */
bool anim_ik_solve_unless_ragdoll(IKSystem *ik, Vec3 *positions, Quat *rotations,
                                  const Mat4 *world_transforms, u32 bone_count,
                                  bool ragdoll_active);

typedef enum AnimIkSlot {
    ANIM_IK_SLOT_AIM = 0,
    ANIM_IK_SLOT_LOOK = 1
} AnimIkSlot;

void anim_ik_set_slot(IKSystem *ik, AnimIkSlot slot,
                      u32 root, u32 mid, u32 tip,
                      Vec3 target, Vec3 pole, f32 weight);

#define ANIM_LOCO_SAMPLES 4

typedef struct AnimLocoSample {
    f32 speed;
    u32 clip_index;
} AnimLocoSample;

typedef struct AnimLoco1D {
    AnimLocoSample samples[ANIM_LOCO_SAMPLES];
    u32 count;
    u32 layer;
} AnimLoco1D;

bool anim_loco1d_init(AnimLoco1D *loco, u32 layer,
                      const AnimLocoSample *samples, u32 count);
/* Writes layers `layer` and `layer + 1` and raises state->layer_count to
 * cover both, so anim_blend_evaluate samples them. */
void anim_loco1d_apply(const AnimLoco1D *loco, AnimBlendState *state, f32 speed);

/*
 * Two-Bone IK analytic solver. Outputs world-space rotation deltas to
 * apply to the root and mid joints so that the tip reaches `target`.
 * A chain that is already bent keeps its bend plane; `pole_target` picks the
 * plane for a straight chain. Uses only IEEE + - * / and sqrt (math_atan2f,
 * math_sincosf), so the result is the same bits on every architecture.
 */
void anim_ik_two_bone(Vec3 root_pos, Vec3 mid_pos, Vec3 tip_pos,
                      Vec3 target, Vec3 pole_target,
                      Quat *out_root_rot, Quat *out_mid_rot);
