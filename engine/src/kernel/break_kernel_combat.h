#pragma once

#include <kernel/break_kernel.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BREAK_KERNEL_DEFAULT_HEALTH 100

typedef struct BreakKernelDamage {
    Entity shooter;
    Entity target;
    u32 weapon_id;
    u32 damage;
} BreakKernelDamage;

typedef struct BreakKernelDamageResult {
    Entity target;
    i32 previous_health;
    i32 health;
    u32 weapon_id;
    u64 transaction;
    bool died;
} BreakKernelDamageResult;

typedef struct BreakKernelCombatHit {
    Entity target;
    Vec3 point;
    f32 distance;
    bool blocked;
} BreakKernelCombatHit;

typedef BreakKernelError (*BreakKernelCombatRaycastFn)(
    void *user, Entity shooter, Vec3 origin, Vec3 direction,
    f32 max_distance, u64 view_tick, BreakKernelCombatHit *out_hit);

typedef struct BreakKernelCombatHitProvider {
    void *user;
    BreakKernelCombatRaycastFn raycast;
} BreakKernelCombatHitProvider;

typedef struct BreakKernelCombatShot {
    BreakKernelFireIntent fire;
    BreakKernelCombatHit hit;
    BreakKernelDamageResult damage;
    BreakKernelError hit_error;
    bool has_hit;
} BreakKernelCombatShot;

BreakKernelError break_kernel_combat_health(const BreakKernel *kernel,
                                             Entity entity, i32 *out_health);
BreakKernelError break_kernel_combat_apply_damage(BreakKernel *kernel,
                                                  const BreakKernelDamage *damage,
                                                  BreakKernelDamageResult *out);
BreakKernelError break_kernel_combat_revive(BreakKernel *kernel, Entity entity,
                                            BreakKernelDamageResult *out);
BreakKernelError break_kernel_combat_fire(
    BreakKernel *kernel, Entity shooter, Vec3 origin, Vec3 direction,
    f32 max_distance, u64 view_tick,
    const BreakKernelCombatHitProvider *provider, BreakKernelCombatShot *out);

#ifdef __cplusplus
}
#endif
