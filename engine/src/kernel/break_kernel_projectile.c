#include <kernel/break_kernel_internal.h>
#include <kernel/break_kernel_projectile.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool active;
    BreakKernelProjectileView view;
    Vec3 initial_position;
    Vec3 initial_direction;
    f32 damage_drop_per_meter;
    f32 damage_drop_min_distance_squared;
    f32 max_distance;
    f64 distance_traveled;
} ProjectileSlot;

struct BreakKernelProjectileSystem {
    BreakKernel *kernel;
    u32 capacity;
    ProjectileSlot *slots;
    bool busy;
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

static BreakKernelError projectile_effective_damage(
    const ProjectileSlot *slot, Vec3 hit_point, u32 *out_damage) {
    u32 base = slot->view.damage;
    *out_damage = base;
    if (!(slot->damage_drop_per_meter > 0.0001f)) return BREAK_KERNEL_OK;
    Vec3 offset = vec3(hit_point.e[0] - slot->initial_position.e[0],
                       hit_point.e[1] - slot->initial_position.e[1],
                       hit_point.e[2] - slot->initial_position.e[2]);
    f32 distance_squared = offset.e[0] * offset.e[0] +
                           offset.e[1] * offset.e[1] + offset.e[2] * offset.e[2];
    if (!projectile_vector_finite(offset) || !isfinite(distance_squared)) {
        return BREAK_KERNEL_INVALID;
    }
    if (!(distance_squared > slot->damage_drop_min_distance_squared)) {
        return BREAK_KERNEL_OK;
    }
    f32 minimum = sqrtf(slot->damage_drop_min_distance_squared);
    if (!isfinite(minimum)) return BREAK_KERNEL_INVALID;
    Vec3 drop_origin = vec3(
        slot->initial_position.e[0] + slot->initial_direction.e[0] * minimum,
        slot->initial_position.e[1] + slot->initial_direction.e[1] * minimum,
        slot->initial_position.e[2] + slot->initial_direction.e[2] * minimum);
    if (!projectile_vector_finite(drop_origin)) return BREAK_KERNEL_INVALID;
    Vec3 drop_offset = vec3(hit_point.e[0] - drop_origin.e[0],
                            hit_point.e[1] - drop_origin.e[1],
                            hit_point.e[2] - drop_origin.e[2]);
    f32 drop_distance_squared = drop_offset.e[0] * drop_offset.e[0] +
                                drop_offset.e[1] * drop_offset.e[1] +
                                drop_offset.e[2] * drop_offset.e[2];
    if (!projectile_vector_finite(drop_offset) || !isfinite(drop_distance_squared)) {
        return BREAK_KERNEL_INVALID;
    }
    f32 drop_distance = sqrtf(drop_distance_squared);
    if (!isfinite(drop_distance)) return BREAK_KERNEL_INVALID;
    f32 damage_drop = slot->damage_drop_per_meter * drop_distance;
    if (!isfinite(damage_drop)) return BREAK_KERNEL_INVALID;
    f32 floor_value = floorf(damage_drop);
    if (!isfinite(floor_value)) return BREAK_KERNEL_INVALID;
    if (floor_value >= (f32)base) {
        *out_damage = 5u;
        return BREAK_KERNEL_OK;
    }
    u32 drop = (u32)floor_value;
    u32 adjusted = base - drop;
    *out_damage = adjusted < 5u ? 5u : adjusted;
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

BreakKernelError break_kernel_projectile_destroy(BreakKernelProjectileSystem *system) {
    if (!system) return BREAK_KERNEL_OK;
    if (!break_kernel_is_owner(system->kernel) || system->busy) return BREAK_KERNEL_REJECTED;
    free(system->slots);
    free(system);
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_projectile_clear(BreakKernelProjectileSystem *system) {
    if (!system) return BREAK_KERNEL_INVALID;
    if (!break_kernel_is_owner(system->kernel)) return BREAK_KERNEL_REJECTED;
    if (system->busy) return BREAK_KERNEL_REJECTED;
    memset(system->slots, 0, system->capacity * sizeof(*system->slots));
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_projectile_fire(
    BreakKernelProjectileSystem *system, const BreakKernelProjectileLaunch *launch,
    BreakKernelCombatShot *out) {
    if (!system || !launch || !out) return BREAK_KERNEL_INVALID;
    if (!break_kernel_is_owner(system->kernel)) return BREAK_KERNEL_REJECTED;
    if (system->busy) return BREAK_KERNEL_REJECTED;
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
    available->initial_position = launch->origin;
    available->initial_direction = launch->direction;
    const BreakKernelWeaponDesc *weapon = &system->kernel->weapons[shot.fire.weapon_id];
    available->max_distance = weapon->max_distance;
    available->distance_traveled = 0.0f;
    available->damage_drop_per_meter = weapon->damage_drop_per_meter;
    available->damage_drop_min_distance_squared =
        weapon->damage_drop_min_distance * weapon->damage_drop_min_distance;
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

static void projectile_tick_error(BreakKernelProjectileTickResult *result,
                                  BreakKernelError error) {
    result->errors++;
    if (result->first_error == BREAK_KERNEL_OK) result->first_error = error;
}

BreakKernelError break_kernel_projectile_advance(
    BreakKernelProjectileSystem *system, f32 dt, u64 current_tick,
    u64 frame_start_ns, const BreakKernelCombatHitProvider *provider,
    BreakKernelProjectileCompletionFn completion, void *completion_user,
    BreakKernelProjectileTickResult *out) {
    if (!system || !provider || !provider->raycast || !out || current_tick == 0u ||
        !isfinite(dt) || dt <= 0.0f) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(system->kernel) || system->busy) return BREAK_KERNEL_REJECTED;
    system->busy = true;
    BreakKernelProjectileTickResult result;
    memset(&result, 0, sizeof(result));
    result.first_error = BREAK_KERNEL_OK;
    for (u32 i = 0u; i < system->capacity; ++i) {
        ProjectileSlot *slot = &system->slots[i];
        if (!slot->active) continue;
        u64 projectile_id = slot->view.projectile_id;
        if (frame_start_ns >= slot->view.deadline_ns) {
            memset(slot, 0, sizeof(*slot));
            result.expired++;
            if (completion) {
                completion(completion_user, projectile_id, BREAK_KERNEL_PROJECTILE_EXPIRED, NULL);
            }
            continue;
        }
        Vec3 delta = vec3(slot->view.velocity.e[0] * dt,
                          slot->view.velocity.e[1] * dt,
                          slot->view.velocity.e[2] * dt);
        Vec3 candidate = vec3(slot->view.position.e[0] + delta.e[0],
                              slot->view.position.e[1] + delta.e[1],
                              slot->view.position.e[2] + delta.e[2]);
        if (!projectile_vector_finite(delta) || !projectile_vector_finite(candidate)) {
            projectile_tick_error(&result, BREAK_KERNEL_INVALID);
            continue;
        }
        f32 length_squared = delta.e[0] * delta.e[0] + delta.e[1] * delta.e[1] +
                             delta.e[2] * delta.e[2];
        f32 length = sqrtf(length_squared);
        bool overflowed_length = !isfinite(length);
        bool nonzero_delta = delta.e[0] != 0.0f || delta.e[1] != 0.0f ||
                             delta.e[2] != 0.0f;
        bool use_precise_length = overflowed_length || (length == 0.0f && nonzero_delta);
        f64 exact_length = 0.0;
        Vec3 direction;
        if (use_precise_length) {
            f64 x = delta.e[0];
            f64 y = delta.e[1];
            f64 z = delta.e[2];
            exact_length = sqrt(x * x + y * y + z * z);
            if (!(exact_length > 0.0) || !isfinite(exact_length)) {
                projectile_tick_error(&result, BREAK_KERNEL_INVALID);
                continue;
            }
            length = (f32)exact_length;
            if (length == 0.0f) {
                projectile_tick_error(&result, BREAK_KERNEL_INVALID);
                continue;
            }
            direction = vec3((f32)(x / exact_length), (f32)(y / exact_length),
                             (f32)(z / exact_length));
        } else {
            if (length == 0.0f) continue;
            direction = vec3(delta.e[0] / length, delta.e[1] / length,
                             delta.e[2] / length);
        }
        bool reaches_range = false;
        if (slot->max_distance > 0.0f) {
            f64 remaining = (f64)slot->max_distance - slot->distance_traveled;
            if (!isfinite(remaining)) {
                projectile_tick_error(&result, BREAK_KERNEL_INVALID);
                continue;
            }
            if (remaining <= 0.0) {
                memset(slot, 0, sizeof(*slot));
                result.expired++;
                if (completion) {
                    completion(completion_user, projectile_id,
                               BREAK_KERNEL_PROJECTILE_EXPIRED, NULL);
                }
                continue;
            }
            f64 measured_length = use_precise_length ? exact_length : (f64)length;
            if (measured_length >= remaining) {
                reaches_range = true;
                length = (f32)remaining;
                delta = vec3(direction.e[0] * length, direction.e[1] * length,
                             direction.e[2] * length);
                candidate = vec3(slot->view.position.e[0] + delta.e[0],
                                 slot->view.position.e[1] + delta.e[1],
                                 slot->view.position.e[2] + delta.e[2]);
            }
        }
        if (!isfinite(length) || (overflowed_length && !reaches_range)) {
            projectile_tick_error(&result, BREAK_KERNEL_INVALID);
            continue;
        }
        BreakKernelCombatHit hit;
        BreakKernelError raycast_result = provider->raycast(
            provider->user, slot->view.shooter, slot->view.position, direction, length,
            current_tick, &hit);
        if (raycast_result != BREAK_KERNEL_OK) {
            projectile_tick_error(&result, raycast_result);
            continue;
        }
        if (entity_valid(hit.target)) {
            u32 effective_damage = 0u;
            BreakKernelError damage_error = projectile_effective_damage(
                slot, hit.point, &effective_damage);
            if (damage_error != BREAK_KERNEL_OK) {
                projectile_tick_error(&result, damage_error);
                continue;
            }
            BreakKernelCombatShot shot;
            memset(&shot, 0, sizeof(shot));
            shot.fire.shooter = slot->view.shooter;
            shot.fire.weapon_id = slot->view.weapon_id;
            shot.fire.damage = effective_damage;
            shot.fire.sequence = projectile_id;
            shot.hit = hit;
            shot.hit_error = BREAK_KERNEL_OK;
            shot.has_hit = true;
            BreakKernelDamage damage = {shot.fire.shooter, hit.target,
                                        shot.fire.weapon_id, effective_damage};
            shot.hit_error = break_kernel_combat_apply_damage(system->kernel, &damage,
                                                              &shot.damage);
            if (shot.hit_error != BREAK_KERNEL_OK) {
                projectile_tick_error(&result, shot.hit_error);
                continue;
            }
            memset(slot, 0, sizeof(*slot));
            result.impacts++;
            if (completion) {
                completion(completion_user, projectile_id, BREAK_KERNEL_PROJECTILE_IMPACT, &shot);
            }
            continue;
        }
        if (hit.blocked) {
            memset(slot, 0, sizeof(*slot));
            result.blocked++;
            if (completion) {
                completion(completion_user, projectile_id, BREAK_KERNEL_PROJECTILE_BLOCKED, NULL);
            }
            continue;
        }
        slot->view.position = candidate;
        if (slot->max_distance > 0.0f) slot->distance_traveled += length;
        if (reaches_range) {
            memset(slot, 0, sizeof(*slot));
            result.expired++;
            if (completion) {
                completion(completion_user, projectile_id, BREAK_KERNEL_PROJECTILE_EXPIRED, NULL);
            }
            continue;
        }
        result.advanced++;
    }
    system->busy = false;
    *out = result;
    return BREAK_KERNEL_OK;
}

u32 break_kernel_projectile_capacity(const BreakKernelProjectileSystem *system) {
    if (!system || !break_kernel_is_owner(system->kernel)) return 0u;
    return system->capacity;
}

BreakKernel *break_kernel_projectile_kernel(const BreakKernelProjectileSystem *system) {
    if (!system || !break_kernel_is_owner(system->kernel)) return NULL;
    return system->kernel;
}
