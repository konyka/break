#include <kernel/break_kernel_internal.h>
#include <kernel/break_kernel_combat.h>

static BreakKernelError combat_actor(const BreakKernel *kernel, Entity entity, u32 *out_slot) {
    if (!kernel || !out_slot) return BREAK_KERNEL_INVALID;
    if (!break_kernel_is_owner(kernel)) return BREAK_KERNEL_REJECTED;
    u32 slot = break_kernel_actor_slot(kernel, entity);
    if (slot == UINT32_MAX) return BREAK_KERNEL_STALE;
    *out_slot = slot;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_combat_health(const BreakKernel *kernel,
                                             Entity entity, i32 *out_health) {
    if (!out_health) return BREAK_KERNEL_INVALID;
    u32 slot = 0u;
    BreakKernelError result = combat_actor(kernel, entity, &slot);
    if (result != BREAK_KERNEL_OK) return result;
    *out_health = kernel->actors[slot].health;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_combat_apply_damage(BreakKernel *kernel,
                                                  const BreakKernelDamage *damage,
                                                  BreakKernelDamageResult *out) {
    if (!kernel || !damage || !out) return BREAK_KERNEL_INVALID;
    if (!break_kernel_is_owner(kernel)) return BREAK_KERNEL_REJECTED;
    if (damage->weapon_id == 0u || damage->weapon_id > BREAK_KERNEL_MAX_ITEMS ||
        damage->damage > 10000u) {
        return BREAK_KERNEL_INVALID;
    }
    u32 shooter_slot = 0u;
    u32 target_slot = 0u;
    BreakKernelError result = combat_actor(kernel, damage->shooter, &shooter_slot);
    if (result != BREAK_KERNEL_OK) return result;
    result = combat_actor(kernel, damage->target, &target_slot);
    if (result != BREAK_KERNEL_OK) return result;
    BreakKernelActor *shooter = &kernel->actors[shooter_slot];
    BreakKernelActor *target = &kernel->actors[target_slot];
    if (shooter->health <= 0) return BREAK_KERNEL_REJECTED;

    BreakKernelDamageResult next;
    next.target = damage->target;
    next.previous_health = target->health;
    next.health = target->health;
    next.weapon_id = damage->weapon_id;
    next.transaction = kernel->combat_transaction;
    next.died = false;
    if (target->health <= 0) {
        *out = next;
        return BREAK_KERNEL_OK;
    }

    i64 candidate = (i64)target->health - (i64)damage->damage;
    if (candidate < INT32_MIN || candidate > target->max_health) return BREAK_KERNEL_OVERLOAD;
    if (candidate != target->health) {
        if (kernel->combat_transaction == UINT64_MAX) return BREAK_KERNEL_OVERLOAD;
        next.health = (i32)candidate;
        next.transaction = kernel->combat_transaction + 1u;
        next.died = target->health > 0 && next.health <= 0;
        target->health = next.health;
        kernel->combat_transaction = next.transaction;
    }
    *out = next;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_combat_revive(BreakKernel *kernel, Entity entity,
                                            BreakKernelDamageResult *out) {
    if (!kernel || !out) return BREAK_KERNEL_INVALID;
    u32 slot = 0u;
    BreakKernelError result = combat_actor(kernel, entity, &slot);
    if (result != BREAK_KERNEL_OK) return result;
    BreakKernelActor *actor = &kernel->actors[slot];
    if (actor->health > 0) return BREAK_KERNEL_REJECTED;
    if (actor->combat_generation == UINT32_MAX || kernel->combat_transaction == UINT64_MAX) {
        return BREAK_KERNEL_OVERLOAD;
    }

    BreakKernelDamageResult next;
    next.target = entity;
    next.previous_health = actor->health;
    next.health = actor->max_health;
    next.weapon_id = 0u;
    next.transaction = kernel->combat_transaction + 1u;
    next.died = false;
    actor->health = next.health;
    actor->combat_generation++;
    kernel->combat_transaction = next.transaction;
    *out = next;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_combat_fire(
    BreakKernel *kernel, Entity shooter, Vec3 origin, Vec3 direction,
    f32 max_distance, u64 view_tick,
    const BreakKernelCombatHitProvider *provider, BreakKernelCombatShot *out) {
    if (!kernel || !provider || !provider->raycast || !out) return BREAK_KERNEL_INVALID;
    if (!break_kernel_is_owner(kernel)) return BREAK_KERNEL_REJECTED;
    if (!isfinite(max_distance) || max_distance < 0.0f) return BREAK_KERNEL_INVALID;
    for (u32 i = 0u; i < 3u; ++i) {
        if (!isfinite(origin.e[i]) || !isfinite(direction.e[i])) return BREAK_KERNEL_INVALID;
    }
    if (direction.e[0] == 0.0f && direction.e[1] == 0.0f && direction.e[2] == 0.0f) {
        return BREAK_KERNEL_INVALID;
    }

    BreakKernelCombatShot shot;
    memset(&shot, 0, sizeof(shot));
    shot.hit_error = BREAK_KERNEL_OK;
    BreakKernelError result = break_kernel_weapon_fire(kernel, shooter, &shot.fire);
    if (result != BREAK_KERNEL_OK) return result;

    f32 configured = kernel->weapons[shot.fire.weapon_id].max_distance;
    if (configured > 0.0f && max_distance > configured) max_distance = configured;
    shot.hit_error = provider->raycast(provider->user, shooter, origin, direction,
                                       max_distance, view_tick, &shot.hit);
    if (shot.hit_error == BREAK_KERNEL_OK && entity_valid(shot.hit.target)) {
        shot.has_hit = true;
        BreakKernelDamage damage = {shot.fire.shooter, shot.hit.target,
                                    shot.fire.weapon_id, shot.fire.damage};
        shot.hit_error = break_kernel_combat_apply_damage(kernel, &damage, &shot.damage);
    }
    *out = shot;
    return BREAK_KERNEL_OK;
}
