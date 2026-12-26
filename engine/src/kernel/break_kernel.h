#pragma once
/*
 * Actor kernel for the core-style runtime prototype.
 * One BreakKernel borrows a World, is owned by the creating thread, and is
 * not linked into engine / engine_demo / dxx_break.
 */
#include <core/types.h>
#include <ecs/ecs.h>
#include <math/math.h>
#include <platform/input.h>

#ifdef __cplusplus
extern "C" {
#endif


#define BREAK_KERNEL_HARD_MAX_CLASSES 64u
#define BREAK_KERNEL_HARD_MAX_ACTORS  4096u
#define BREAK_KERNEL_HARD_MAX_ACTIONS 64u
#define BREAK_KERNEL_HARD_MAX_BINDINGS 8u
#define BREAK_KERNEL_HARD_MAX_AREAS   256u
#define BREAK_KERNEL_NAME_CAP         64u
#define BREAK_KERNEL_MAX_CLASS_COMPONENTS 16u
#define BREAK_KERNEL_POSITION_COMPONENT ((ComponentType)0)
#define BREAK_KERNEL_AREA_EVENT_CAP   64u
#define BREAK_KERNEL_AREA_HYSTERESIS  0.25f
#define BREAK_KERNEL_MAX_ITEMS        64u

typedef enum BreakKernelError {
    BREAK_KERNEL_OK = 0,
    BREAK_KERNEL_INVALID,
    BREAK_KERNEL_CLOSED,
    BREAK_KERNEL_OVERLOAD,
    BREAK_KERNEL_OOM,
    BREAK_KERNEL_TIMEOUT,
    BREAK_KERNEL_STALE,
    BREAK_KERNEL_REJECTED,
    BREAK_KERNEL_FAILED
} BreakKernelError;

typedef struct BreakKernel BreakKernel;
typedef struct BreakKernelActionMap BreakKernelActionMap;

typedef struct BreakKernelConfig {
    u32 max_classes; /* 0 => 64, hard cap 64 */
    u32 max_actors;  /* 0 => 4096, hard cap 4096 */
} BreakKernelConfig;

typedef struct BreakKernelItemDesc {
    u32 item_id;     /* 1..64 */
    u32 stack_limit; /* 1..1000000 */
} BreakKernelItemDesc;

typedef struct BreakKernelWeaponDesc {
    u32 weapon_id;         /* 1..64 */
    u32 ammo_item_id;      /* defined item */
    u32 damage;            /* 1..10000, host configured */
    u32 magazine_capacity; /* 1..1000 */
    u32 fire_interval_ticks;
    u32 reload_ticks;      /* >= 1 */
    f32 damage_drop_per_meter;
    f32 damage_drop_min_distance;
    /* CSingle spread, in degrees; all zero disables spread. */
    f32 spread_min;
    f32 spread_max;
    f32 spread_attack;
    f32 spread_speed_m;  /* degrees per m/s of shooter speed */
    f32 recoil_decay;    /* seconds; the spread decay uses the recoil decay */
    f32 spread_jump_m;   /* in-air multiplier; 0 leaves the spread unscaled */
    /* CSingle spread modifiers: degrees per rad/s of shooter angular speed
     * (the term is clamped to [0, 3]); stance multipliers. 0 disables a
     * term or leaves the spread unscaled. */
    f32 spread_rotation_m;
    f32 spread_crouch_m;
    f32 spread_prone_m;
    f32 spread_zero_g_m;
    /* When has_recoil_max is set, both finite and non-positive maxima apply
     * the reference ResetRecoil spread reset after each spread update. */
    f32 recoil_max_x;
    f32 recoil_max_y;
    bool has_recoil_max;
    f32 max_distance;    /* finite and >= 0; 0 preserves unlimited range */
} BreakKernelWeaponDesc;

typedef struct BreakKernelFireIntent {
    Entity shooter;
    u32 weapon_id;
    u32 damage;
    u64 sequence;          /* from 1, monotonic across BreakKernel */
} BreakKernelFireIntent;

#define BREAK_KERNEL_MAX_ENTITY_ACTIONS 4096u

typedef enum BreakKernelEntityActionType {
    BREAK_KERNEL_ENTITY_SET_POSITION = 1,
    BREAK_KERNEL_ENTITY_INVENTORY_ADD = 2
} BreakKernelEntityActionType;

typedef struct BreakKernelEntityAction {
    BreakKernelEntityActionType type;
    Entity entity;
    Vec3 position;
    u32 item_id;
    u32 count;
} BreakKernelEntityAction;

typedef struct BreakKernelClassDesc {
    const char *name;                /* 1..63 bytes, no whitespace */
    const ComponentType *components; /* may be NULL when count is 0 */
    u32 component_count;             /* hard cap 16 */
    const char *lua_module;          /* stored only; NULL allowed */
} BreakKernelClassDesc;

typedef void (*BreakKernelTickFn)(BreakKernel *kernel, Entity entity, f32 dt, void *user);

typedef struct BreakKernelScriptBridge {
    void *user;
    void (*actor_tick)(void *user, const char *module, Entity entity, f32 dt);
    void (*actor_despawn)(void *user, Entity entity);
} BreakKernelScriptBridge;

BreakKernelError break_kernel_set_script_bridge(
    BreakKernel *kernel, const BreakKernelScriptBridge *bridge);

typedef struct BreakKernelSpawn {
    u32 class_id;
    Vec3 position;
} BreakKernelSpawn;

typedef enum BreakKernelBindSource {
    BREAK_KERNEL_BIND_KEY = 1,
    BREAK_KERNEL_BIND_MOUSE_BUTTON,
    BREAK_KERNEL_BIND_MOUSE_AXIS, /* 0 = dx, 1 = dy, 2 = wheel */
    BREAK_KERNEL_BIND_PAD_BUTTON,
    BREAK_KERNEL_BIND_PAD_AXIS
} BreakKernelBindSource;

typedef struct BreakKernelBinding {
    BreakKernelBindSource source;
    i32 code;
    i32 pad;   /* pad sources only; other sources must be 0 */
    f32 scale;
} BreakKernelBinding;

typedef struct BreakKernelActionDesc {
    const char *name;
    const BreakKernelBinding *bindings;
    u32 binding_count; /* hard cap 8 */
} BreakKernelActionDesc;

typedef struct BreakKernelActionValue {
    bool down;
    f32 axis;  /* sum of the bindings, clamped to [-1, 1] */
    f32 delta; /* the same sum unclamped, for relative axes such as mouse look */
} BreakKernelActionValue;

typedef struct BreakKernelMoveInput {
    f32 forward;    /* [-1, 1] */
    f32 strafe;     /* [-1, 1] */
    f32 camera_yaw; /* radians; 0 faces +Z */
    bool jump;
} BreakKernelMoveInput;

typedef struct BreakKernelMoveOutput {
    Vec3 wish; /* world XZ, y = 0, length at most 1 */
    bool jump;
    f32 yaw;
} BreakKernelMoveOutput;

typedef BreakKernelError (*BreakKernelLevelLoadFn)(void *user, World *world, const char *path);
typedef void (*BreakKernelLevelUnloadFn)(void *user, World *world);

typedef struct BreakKernelLevelHooks {
    BreakKernelLevelLoadFn load;
    BreakKernelLevelUnloadFn unload;
    void *user;
} BreakKernelLevelHooks;

typedef enum BreakKernelAreaEvent {
    BREAK_KERNEL_AREA_ENTER = 1,
    BREAK_KERNEL_AREA_LEAVE = 2
} BreakKernelAreaEvent;

typedef struct BreakKernelAreaDesc {
    Vec3 center;
    Vec3 half_extent; /* any component > 0 selects an AABB; all 0 selects a sphere */
    f32 radius;
} BreakKernelAreaDesc;

typedef void (*BreakKernelAreaFn)(u32 area_id, Entity entity, BreakKernelAreaEvent event, void *user);

BreakKernel *break_kernel_create(World *world, const BreakKernelConfig *config);
void       break_kernel_destroy(BreakKernel *kernel);

BreakKernelError break_kernel_register_class(BreakKernel *kernel,
                                         const BreakKernelClassDesc *desc,
                                         u32 *out_class_id);

BreakKernelError break_kernel_spawn(BreakKernel *kernel, const BreakKernelSpawn *spawn, Entity *out_entity);
BreakKernelError break_kernel_despawn(BreakKernel *kernel, Entity entity);
void           break_kernel_set_tick(BreakKernel *kernel, u32 class_id, BreakKernelTickFn fn, void *user);
void           break_kernel_tick(BreakKernel *kernel, f32 dt);

BreakKernelError break_kernel_item_define(BreakKernel *kernel,
                                      const BreakKernelItemDesc *desc);
BreakKernelError break_kernel_inventory_add(BreakKernel *kernel, Entity entity,
                                        u32 item_id, u32 count);
BreakKernelError break_kernel_inventory_count(BreakKernel *kernel, Entity entity,
                                          u32 item_id, u32 *out_count);
BreakKernelError break_kernel_inventory_transfer(BreakKernel *kernel,
                                             Entity from, Entity to,
                                             u32 item_id, u32 count);
/* The reference inventory clear: every reserve goes to zero and the equipped
 * weapon with its loaded magazine is dropped, not returned. */
BreakKernelError break_kernel_inventory_clear(BreakKernel *kernel, Entity entity);
BreakKernelError break_kernel_entity_actions_apply(BreakKernel *kernel,
                                               const BreakKernelEntityAction *actions,
                                               u32 count);

BreakKernelError break_kernel_weapon_define(BreakKernel *kernel,
                                        const BreakKernelWeaponDesc *desc);
BreakKernelError break_kernel_weapon_equip(BreakKernel *kernel, Entity entity,
                                       u32 weapon_id);
BreakKernelError break_kernel_weapon_unequip(BreakKernel *kernel, Entity entity);
BreakKernelError break_kernel_weapon_begin_reload(BreakKernel *kernel, Entity entity);
BreakKernelError break_kernel_weapon_tick(BreakKernel *kernel, Entity entity,
                                      u32 elapsed_ticks);
BreakKernelError break_kernel_weapon_fire(BreakKernel *kernel, Entity entity,
                                      BreakKernelFireIntent *out_intent);
BreakKernelError break_kernel_weapon_ammo(const BreakKernel *kernel, Entity entity,
                                      u32 *out_magazine);
BreakKernelError break_kernel_weapon_max_distance(const BreakKernel *kernel, Entity entity,
                                                  f32 *out_max_distance);
/* One CSingle::UpdateRecoil spread step: adds attack if the weapon fired
 * since the last step, subtracts frame_seconds*(max-min)/recoil_decay and
 * applies the reference CLAMP(x, min, max) order (min > max yields max);
 * attack 0 keeps min. Explicit non-positive recoil maxima then reset spread
 * to min. A successful update clears the fired flag. */
BreakKernelError break_kernel_weapon_spread_update(BreakKernel *kernel, Entity entity,
                                                   f32 frame_seconds);
/* Runs the above step once per tick after an accepted shot. Cooldown continues
 * only after an initial scheduled update in that equipment cycle, including
 * the expiry and following updates. A valid idle call returns OK/false. */
BreakKernelError break_kernel_weapon_spread_update_if_required(
    BreakKernel *kernel, Entity entity, f32 frame_seconds, bool *out_updated);
/* CSingle::GetSpread without stance/rotation: spread + |velocity|*speed_m;
 * speed_m 0 ignores the velocity. */
BreakKernelError break_kernel_weapon_spread(const BreakKernel *kernel, Entity entity,
                                            Vec3 shooter_velocity, f32 *out_degrees);
typedef enum BreakKernelStance {
    BREAK_KERNEL_STANCE_STAND = 0,
    BREAK_KERNEL_STANCE_CROUCH,
    BREAK_KERNEL_STANCE_PRONE
} BreakKernelStance;

typedef struct BreakKernelSpreadInput {
    Vec3 velocity;
    Vec3 angular_velocity;
    f32 in_air_seconds;
    BreakKernelStance stance;
    bool in_vehicle;
    bool zero_g;
} BreakKernelSpreadInput;

/* CSingle::GetSpread: (|v|*speed_m + clamp(|w|*rotation_m, 0, 3) + spread)
 * * stanceScale. In the air means in_air_seconds >= 0.05 and not in a
 * vehicle; stanceScale is crouch_m / prone_m when not in the air, else
 * jump_m outside zero-g, else zero_g_m in zero-g, else 1. A zero
 * multiplier counts as 1. */
BreakKernelError break_kernel_weapon_spread_full(const BreakKernel *kernel, Entity entity,
                                                 const BreakKernelSpreadInput *input,
                                                 f32 *out_degrees);
/* As break_kernel_weapon_spread, then multiplied by spread_jump_m when the
 * owner has been in the air for at least 0.05 s (CSingle::GetSpread inAir).
 * in_air_seconds must be finite and non-negative. */
BreakKernelError break_kernel_weapon_spread_in_air(const BreakKernel *kernel, Entity entity,
                                                   Vec3 shooter_velocity, f32 in_air_seconds,
                                                   f32 *out_degrees);
/* CSingle::ApplySpread on a unit Y-up direction. rx and rz are the random
 * offsets already shifted by -0.5, each in [-0.5,0.5]. Spread 0 returns the
 * direction unchanged. */
BreakKernelError break_kernel_apply_spread(Vec3 direction, f32 spread_degrees,
                                           f32 rx, f32 rz, Vec3 *out_direction);

BreakKernelActionMap *break_kernel_action_map_create(void);
void break_kernel_action_map_destroy(BreakKernelActionMap *map);
BreakKernelError break_kernel_action_map_bind(
    BreakKernelActionMap *map, const BreakKernelActionDesc *actions, u32 count);
BreakKernelError break_kernel_action_map_eval(
    const BreakKernelActionMap *map, const InputState *input,
    BreakKernelActionValue *out, u32 cap);
BreakKernelError break_kernel_action_map_event_pressed(
    const BreakKernelActionMap *map, u32 action_index,
    BreakKernelBindSource source, i32 code, i32 pad,
    const InputState *before, const InputState *after, bool *out_pressed);

BreakKernelError break_kernel_bind_actions(BreakKernel *kernel,
                                       const BreakKernelActionDesc *actions,
                                       u32 count);
BreakKernelError break_kernel_eval_actions(BreakKernel *kernel, const InputState *input,
                                       BreakKernelActionValue *out, u32 cap);

BreakKernelError break_kernel_move_wish(const BreakKernelMoveInput *in, BreakKernelMoveOutput *out);

BreakKernelError break_kernel_level_open(BreakKernel *kernel, const BreakKernelLevelHooks *hooks,
                                     const char *scene_path, const char *actor_sidecar);
BreakKernelError break_kernel_level_close(BreakKernel *kernel);

BreakKernelError break_kernel_area_add(BreakKernel *kernel, const BreakKernelAreaDesc *desc, u32 *out_id);
void           break_kernel_set_area_callback(BreakKernel *kernel, BreakKernelAreaFn fn, void *user);
BreakKernelError break_kernel_area_tick(BreakKernel *kernel);
#ifdef __cplusplus
} /* extern "C" */
#endif

#include <kernel/break_kernel_combat.h>
