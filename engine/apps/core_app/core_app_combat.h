#pragma once

#include <ecs/net_entity_map.h>
#include <kernel/break_kernel_combat.h>
#include <network/break_lag_compensation.h>
#include <physics/physics.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CoreAppCombatScene CoreAppCombatScene;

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
