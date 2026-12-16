#pragma once

#include "core_app.h"

#include <ecs/net_entity_map.h>
#include <kernel/break_kernel_combat.h>
#include <network/break_combat_session.h>
#include <network/break_lag_compensation.h>
#include <network/break_online_types.h>
#include <network/break_session.h>
#include <physics/physics.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CoreAppCombatScene CoreAppCombatScene;
typedef struct CoreAppCombatRuntime CoreAppCombatRuntime;
typedef struct BreakSessionManager BreakSessionManager;
typedef struct BreakNetReactor BreakNetReactor;
typedef struct BreakAspectReplication BreakAspectReplication;

typedef struct CoreAppCombatTransport {
    BreakSessionManager *sessions;
    BreakNetReactor *reactor;
    BreakAspectReplication *aspects;
    const BreakOnlineHandle *aspect_objects;
    bool projectile;
    f32 projectile_damage_drop_per_meter;
    f32 projectile_damage_drop_min_distance;
    /* Gives the User's weapon the reference SCAR spread and schedules updates
     * after accepted shots and during cooldown; spread_seed seeds the offsets. */
    bool weapon_spread;
    u64 spread_seed;
    /* Revives the Chaser more than 2.5 s after its death (the reference
     * InstantAction RequestRevive threshold) and announces it with REVIVE. */
    bool auto_revive;
} CoreAppCombatTransport;

typedef struct CoreAppCombatStats {
    BreakCombatSessionStats session;
    u64 aspect_errors;
} CoreAppCombatStats;

bool core_app_combat_stats(const CoreAppCombatRuntime *runtime, CoreAppCombatStats *out);
CoreAppCombatRuntime *core_app_combat_create(const CoreAppCombatTransport *transport);
void core_app_combat_destroy(CoreAppCombatRuntime *runtime);
bool core_app_combat_bind(CoreAppCombatRuntime *runtime,
                          const CoreAppCombatBinding *binding);
bool core_app_combat_open(CoreAppCombatRuntime *runtime, BreakConnectionKey connection);
void core_app_combat_close(CoreAppCombatRuntime *runtime, BreakConnectionKey connection);
bool core_app_combat_tick(CoreAppCombatRuntime *runtime, u64 tick);
void core_app_combat_unbind(CoreAppCombatRuntime *runtime, u64 level_generation);
/* The User velocity the runtime measured from its last two combat ticks
 * (zero before the second tick); used for projectile inheritance and the
 * spread speed term. */
bool core_app_combat_user_velocity(const CoreAppCombatRuntime *runtime, Vec3 *out);
bool core_app_combat_user_in_air(const CoreAppCombatRuntime *runtime, f32 *out);
bool core_app_combat_user_spread_state(const CoreAppCombatRuntime *runtime,
                                       BreakCombatSpreadState *out);

CoreAppCombatScene *core_app_combat_scene_create(PhysicsWorld *physics,
                                                  u32 history_ticks,
                                                  u32 max_rewind_ticks);
void core_app_combat_scene_destroy(CoreAppCombatScene *scene);
bool core_app_combat_scene_bind(CoreAppCombatScene *scene, u32 slot, Entity entity,
                                PhysicsBodyHandle body, BreakNetEntityId persistent_id);
bool core_app_combat_scene_record(CoreAppCombatScene *scene, u64 tick,
                                  const BreakLagCompBox *boxes, u32 count);
BreakKernelError core_app_combat_scene_raycast(void *user, Entity shooter,
                                               Vec3 origin, Vec3 direction,
                                               f32 max_distance, u64 view_tick,
                                               BreakKernelCombatHit *out_hit);

#ifdef __cplusplus
}
#endif
