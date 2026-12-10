#pragma once

#include <kernel/break_kernel_combat.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BREAK_KERNEL_PROJECTILE_MAX_CAPACITY 4096u

typedef struct BreakKernelProjectileSystem BreakKernelProjectileSystem;

typedef struct {
    BreakKernel *kernel;
    u32 capacity;
} BreakKernelProjectileConfig;

typedef struct {
    Entity shooter;
    Vec3 origin;
    Vec3 direction;
    Vec3 inherited_velocity;
    f32 speed;
    f32 speed_scale;
    f32 lifetime;
    u64 frame_start_ns;
} BreakKernelProjectileLaunch;

typedef struct {
    u64 projectile_id;
    Entity shooter;
    Vec3 position;
    Vec3 velocity;
    u32 weapon_id;
    u32 damage;
    u64 deadline_ns;
} BreakKernelProjectileView;

typedef enum {
    BREAK_KERNEL_PROJECTILE_IMPACT = 1,
    BREAK_KERNEL_PROJECTILE_BLOCKED,
    BREAK_KERNEL_PROJECTILE_EXPIRED
} BreakKernelProjectileCompletion;

typedef void (*BreakKernelProjectileCompletionFn)(
    void *user, u64 projectile_id, BreakKernelProjectileCompletion completion,
    const BreakKernelCombatShot *shot);

typedef struct {
    u32 advanced;
    u32 impacts;
    u32 blocked;
    u32 expired;
    u32 errors;
    BreakKernelError first_error;
} BreakKernelProjectileTickResult;

BreakKernelError break_kernel_projectile_create(
    const BreakKernelProjectileConfig *config, BreakKernelProjectileSystem **out);
BreakKernelError break_kernel_projectile_destroy(BreakKernelProjectileSystem *system);
BreakKernelError break_kernel_projectile_clear(BreakKernelProjectileSystem *system);
BreakKernelError break_kernel_projectile_fire(
    BreakKernelProjectileSystem *system, const BreakKernelProjectileLaunch *launch,
    BreakKernelCombatShot *out);
BreakKernelError break_kernel_projectile_get(
    const BreakKernelProjectileSystem *system, u64 projectile_id,
    BreakKernelProjectileView *out);
BreakKernelError break_kernel_projectile_active_count(
    const BreakKernelProjectileSystem *system, u32 *out);
BreakKernelError break_kernel_projectile_advance(
    BreakKernelProjectileSystem *system, f32 dt, u64 current_tick,
    u64 frame_start_ns, const BreakKernelCombatHitProvider *provider,
    BreakKernelProjectileCompletionFn completion, void *completion_user,
    BreakKernelProjectileTickResult *out);
u32 break_kernel_projectile_capacity(const BreakKernelProjectileSystem *system);
BreakKernel *break_kernel_projectile_kernel(const BreakKernelProjectileSystem *system);

#ifdef __cplusplus
}
#endif
