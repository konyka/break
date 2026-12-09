#include <kernel/break_kernel_internal.h>
#include <kernel/break_kernel_projectile.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool active;
    BreakKernelProjectileView view;
} ProjectileSlot;

struct BreakKernelProjectileSystem {
    BreakKernel *kernel;
    u32 capacity;
    ProjectileSlot *slots;
};

static bool projectile_vector_finite(Vec3 value) {
    return isfinite(value.e[0]) && isfinite(value.e[1]) && isfinite(value.e[2]);
}

static BreakKernelError projectile_launch_values(
    const BreakKernelProjectileLaunch *launch, Vec3 *out_velocity, u64 *out_deadline_ns) {
    if (!projectile_vector_finite(launch->origin) ||
        !projectile_vector_finite(launch->direction) ||
        !projectile_vector_finite(launch->inherited_velocity) ||
        !isfinite(launch->speed) || launch->speed <= 0.0f ||
        !isfinite(launch->speed_scale) || launch->speed_scale <= 0.0f ||
        !isfinite(launch->lifetime) || launch->lifetime <= 0.0f) {
        return BREAK_KERNEL_INVALID;
    }
    f32 length_squared = launch->direction.e[0] * launch->direction.e[0] +
                         launch->direction.e[1] * launch->direction.e[1] +
                         launch->direction.e[2] * launch->direction.e[2];
    f32 length = sqrtf(length_squared);
    if (!(length > 0.0f) || !isfinite(length)) return BREAK_KERNEL_INVALID;
    for (u32 axis = 0u; axis < 3u; ++axis) {
        f32 scaled = launch->direction.e[axis] / length * launch->speed;
        scaled *= launch->speed_scale;
        out_velocity->e[axis] = scaled + launch->inherited_velocity.e[axis];
        if (!isfinite(out_velocity->e[axis])) return BREAK_KERNEL_INVALID;
    }
    if (out_velocity->e[0] == 0.0f && out_velocity->e[1] == 0.0f &&
        out_velocity->e[2] == 0.0f) {
        return BREAK_KERNEL_INVALID;
    }
    f32 lifetime_ms = launch->lifetime * 1000.0f;
    if (!isfinite(lifetime_ms) || lifetime_ms < 1.0f ||
        (f64)lifetime_ms > (f64)(UINT64_MAX / 1000000u)) {
        return BREAK_KERNEL_INVALID;
    }
    u64 lifetime_ns = (u64)lifetime_ms * 1000000u;
    if (launch->frame_start_ns > UINT64_MAX - lifetime_ns) return BREAK_KERNEL_INVALID;
    *out_deadline_ns = launch->frame_start_ns + lifetime_ns;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_projectile_create(
    const BreakKernelProjectileConfig *config, BreakKernelProjectileSystem **out) {
    if (!config || !out) return BREAK_KERNEL_INVALID;
    if (!config->kernel || config->capacity == 0u ||
        config->capacity > BREAK_KERNEL_PROJECTILE_MAX_CAPACITY) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(config->kernel)) return BREAK_KERNEL_REJECTED;
    BreakKernelProjectileSystem *system = calloc(1u, sizeof(*system));
    if (!system) return BREAK_KERNEL_OOM;
    system->slots = calloc(config->capacity, sizeof(*system->slots));
    if (!system->slots) {
        free(system);
        return BREAK_KERNEL_OOM;
    }
    system->kernel = config->kernel;
    system->capacity = config->capacity;
    *out = system;
    return BREAK_KERNEL_OK;
}

void break_kernel_projectile_destroy(BreakKernelProjectileSystem *system) {
    if (!system) return;
    free(system->slots);
    free(system);
}

BreakKernelError break_kernel_projectile_clear(BreakKernelProjectileSystem *system) {
    if (!system) return BREAK_KERNEL_INVALID;
    if (!break_kernel_is_owner(system->kernel)) return BREAK_KERNEL_REJECTED;
    memset(system->slots, 0, system->capacity * sizeof(*system->slots));
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_projectile_fire(
    BreakKernelProjectileSystem *system, const BreakKernelProjectileLaunch *launch,
    BreakKernelCombatShot *out) {
    if (!system || !launch || !out) return BREAK_KERNEL_INVALID;
    if (!break_kernel_is_owner(system->kernel)) return BREAK_KERNEL_REJECTED;
    Vec3 velocity;
    u64 deadline_ns = 0u;
    BreakKernelError result = projectile_launch_values(launch, &velocity, &deadline_ns);
    if (result != BREAK_KERNEL_OK) return result;
    ProjectileSlot *available = NULL;
    for (u32 i = 0u; i < system->capacity; ++i) {
        if (!system->slots[i].active) {
            available = &system->slots[i];
            break;
        }
    }
    if (!available) return BREAK_KERNEL_OVERLOAD;
    BreakKernelCombatShot shot;
    memset(&shot, 0, sizeof(shot));
    shot.hit_error = BREAK_KERNEL_OK;
    result = break_kernel_weapon_fire(system->kernel, launch->shooter, &shot.fire);
    if (result != BREAK_KERNEL_OK) return result;
    available->active = true;
    available->view.projectile_id = shot.fire.sequence;
    available->view.shooter = shot.fire.shooter;
    available->view.position = launch->origin;
    available->view.velocity = velocity;
    available->view.weapon_id = shot.fire.weapon_id;
    available->view.damage = shot.fire.damage;
    available->view.deadline_ns = deadline_ns;
    *out = shot;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_projectile_get(
    const BreakKernelProjectileSystem *system, u64 projectile_id,
    BreakKernelProjectileView *out) {
    if (!system || projectile_id == 0u || !out) return BREAK_KERNEL_INVALID;
    if (!break_kernel_is_owner(system->kernel)) return BREAK_KERNEL_REJECTED;
    for (u32 i = 0u; i < system->capacity; ++i) {
        if (system->slots[i].active && system->slots[i].view.projectile_id == projectile_id) {
            *out = system->slots[i].view;
            return BREAK_KERNEL_OK;
        }
    }
    return BREAK_KERNEL_STALE;
}

BreakKernelError break_kernel_projectile_active_count(
    const BreakKernelProjectileSystem *system, u32 *out) {
    if (!system || !out) return BREAK_KERNEL_INVALID;
    if (!break_kernel_is_owner(system->kernel)) return BREAK_KERNEL_REJECTED;
    u32 count = 0u;
    for (u32 i = 0u; i < system->capacity; ++i) {
        if (system->slots[i].active) count++;
    }
    *out = count;
    return BREAK_KERNEL_OK;
}

u32 break_kernel_projectile_capacity(const BreakKernelProjectileSystem *system) {
    return system ? system->capacity : 0u;
}

BreakKernel *break_kernel_projectile_kernel(const BreakKernelProjectileSystem *system) {
    return system ? system->kernel : NULL;
}
