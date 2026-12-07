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

BreakKernelError break_kernel_combat_health(const BreakKernel *kernel,
                                             Entity entity, i32 *out_health);
BreakKernelError break_kernel_combat_apply_damage(BreakKernel *kernel,
                                                  const BreakKernelDamage *damage,
                                                  BreakKernelDamageResult *out);
BreakKernelError break_kernel_combat_revive(BreakKernel *kernel, Entity entity,
                                            BreakKernelDamageResult *out);

#ifdef __cplusplus
}
#endif
