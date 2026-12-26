#include <kernel/break_kernel_internal.h>

#include <float.h>
#include <math.h>
#include <string.h>

enum {
    WEAPON_SPREAD_COOLDOWN_NONE = 0,
    WEAPON_SPREAD_COOLDOWN_ACTIVE,
    WEAPON_SPREAD_COOLDOWN_EXPIRED
};

static BreakKernelError weapon_error(const BreakKernel *kernel, u32 weapon_id) {
    if (weapon_id == 0 || weapon_id > BREAK_KERNEL_MAX_ITEMS) {
        return BREAK_KERNEL_INVALID;
    }
    if (kernel->weapons[weapon_id].weapon_id == 0) {
        return BREAK_KERNEL_STALE;
    }
    return BREAK_KERNEL_OK;
}

static BreakKernelError equipped_slot(const BreakKernel *kernel, Entity entity, u32 *out_slot) {
    u32 slot = break_kernel_actor_slot(kernel, entity);
    if (slot == UINT32_MAX) {
        return BREAK_KERNEL_STALE;
    }
    if (kernel->actors[slot].weapon_id == 0) {
        return BREAK_KERNEL_REJECTED;
    }
    BreakKernelError weapon = weapon_error(kernel, kernel->actors[slot].weapon_id);
    if (weapon != BREAK_KERNEL_OK) {
        return weapon;
    }
    *out_slot = slot;
    return BREAK_KERNEL_OK;
}

static void clear_weapon(BreakKernelActor *actor) {
    actor->weapon_id = 0;
    actor->magazine = 0;
    actor->now_tick = 0;
    actor->next_fire_tick = 0;
    actor->reload_finish_tick = 0;
    actor->reloading = false;
    actor->spread = 0.0f;
    actor->fired = false;
    actor->spread_update_required = false;
    actor->last_spread_update_tick = UINT32_MAX;
    actor->last_spread_update_tick_valid = false;
    actor->spread_update_cooldown_stage = WEAPON_SPREAD_COOLDOWN_NONE;
}

static void clear_equipment(BreakKernelActor *actor) {
    actor->weapon_id = 0;
    actor->magazine = 0;
    actor->reload_finish_tick = 0;
    actor->reloading = false;
    actor->spread = 0.0f;
    actor->fired = false;
    actor->spread_update_required = false;
    actor->last_spread_update_tick = UINT32_MAX;
    actor->last_spread_update_tick_valid = false;
    actor->spread_update_cooldown_stage = WEAPON_SPREAD_COOLDOWN_NONE;
}

void break_kernel_weapons_on_despawn(BreakKernel *kernel, u32 slot) {
    if (!kernel || !kernel->actors || slot >= kernel->max_actors) {
        return;
    }
    clear_weapon(&kernel->actors[slot]);
}

BreakKernelError break_kernel_weapon_define(BreakKernel *kernel, const BreakKernelWeaponDesc *desc) {
    if (!kernel || !desc) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    if (desc->weapon_id == 0 || desc->weapon_id > BREAK_KERNEL_MAX_ITEMS ||
        desc->ammo_item_id == 0 || desc->ammo_item_id > BREAK_KERNEL_MAX_ITEMS ||
        desc->damage == 0 || desc->damage > 10000u ||
        desc->magazine_capacity == 0 || desc->magazine_capacity > 1000u ||
        desc->reload_ticks == 0) {
        return BREAK_KERNEL_INVALID;
    }
    if (kernel->items[desc->ammo_item_id].stack_limit == 0) {
        return BREAK_KERNEL_STALE;
    }
    if (kernel->weapons[desc->weapon_id].weapon_id != 0) {
        return BREAK_KERNEL_REJECTED;
    }
    f32 minimum_squared = desc->damage_drop_min_distance * desc->damage_drop_min_distance;
    if (!isfinite(desc->damage_drop_per_meter) ||
        !isfinite(desc->damage_drop_min_distance) || !isfinite(minimum_squared)) {
        return BREAK_KERNEL_INVALID;
    }
    const f32 spread_values[10] = {desc->spread_min, desc->spread_max, desc->spread_attack,
                                   desc->spread_speed_m, desc->recoil_decay,
                                   desc->spread_jump_m, desc->spread_rotation_m,
                                   desc->spread_crouch_m, desc->spread_prone_m,
                                   desc->spread_zero_g_m};
    for (u32 i = 0; i < 10u; ++i) {
        if (!isfinite(spread_values[i]) || spread_values[i] < 0.0f) {
            return BREAK_KERNEL_INVALID;
        }
    }
    if (desc->spread_attack > 0.0f && !(desc->recoil_decay > 0.0f)) {
        return BREAK_KERNEL_INVALID;
    }
    if (desc->has_recoil_max &&
        (!isfinite(desc->recoil_max_x) || !isfinite(desc->recoil_max_y))) {
        return BREAK_KERNEL_INVALID;
    }
    if (!isfinite(desc->max_distance) || desc->max_distance < 0.0f) {
        return BREAK_KERNEL_INVALID;
    }
    kernel->weapons[desc->weapon_id] = *desc;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_weapon_equip(BreakKernel *kernel, Entity entity, u32 weapon_id) {
    if (!kernel) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    BreakKernelError weapon = weapon_error(kernel, weapon_id);
    if (weapon != BREAK_KERNEL_OK) {
        return weapon;
    }
    u32 slot = break_kernel_actor_slot(kernel, entity);
    if (slot == UINT32_MAX) {
        return BREAK_KERNEL_STALE;
    }
    BreakKernelActor *actor = &kernel->actors[slot];
    if (actor->weapon_id != 0) {
        return BREAK_KERNEL_REJECTED;
    }
    clear_equipment(actor);
    actor->weapon_id = weapon_id;
    actor->magazine = 0;
    actor->spread = kernel->weapons[weapon_id].spread_min;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_weapon_unequip(BreakKernel *kernel, Entity entity) {
    if (!kernel) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    u32 slot = 0;
    BreakKernelError equipped = equipped_slot(kernel, entity, &slot);
    if (equipped != BREAK_KERNEL_OK) {
        return equipped;
    }
    BreakKernelActor *actor = &kernel->actors[slot];
    if (actor->magazine != 0) {
        u32 ammo_item_id = kernel->weapons[actor->weapon_id].ammo_item_id;
        BreakKernelError added = break_kernel_items_add_slot(kernel, slot, ammo_item_id, actor->magazine);
        if (added != BREAK_KERNEL_OK) {
            return added;
        }
    }
    clear_equipment(actor);
    return BREAK_KERNEL_OK;
}

static BreakKernelError complete_reload(BreakKernel *kernel, u32 slot, u32 now_tick) {
    BreakKernelActor *actor = &kernel->actors[slot];
    const BreakKernelWeaponDesc *weapon = &kernel->weapons[actor->weapon_id];
    u32 needed = weapon->magazine_capacity - actor->magazine;
    if (needed == 0) {
        actor->now_tick = now_tick;
        actor->reloading = false;
        actor->reload_finish_tick = 0;
        return BREAK_KERNEL_OK;
    }
    BreakKernelError removed = break_kernel_items_remove_slot(kernel, slot, weapon->ammo_item_id, needed);
    if (removed != BREAK_KERNEL_OK) {
        return removed;
    }
    actor->now_tick = now_tick;
    actor->magazine += needed;
    actor->reloading = false;
    actor->reload_finish_tick = 0;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_weapon_begin_reload(BreakKernel *kernel, Entity entity) {
    if (!kernel) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    u32 slot = 0;
    BreakKernelError equipped = equipped_slot(kernel, entity, &slot);
    if (equipped != BREAK_KERNEL_OK) {
        return equipped;
    }
    BreakKernelActor *actor = &kernel->actors[slot];
    const BreakKernelWeaponDesc *weapon = &kernel->weapons[actor->weapon_id];
    if (actor->reloading) {
        if (actor->now_tick < actor->reload_finish_tick) {
            return BREAK_KERNEL_REJECTED;
        }
        return complete_reload(kernel, slot, actor->now_tick);
    }
    if (actor->magazine >= weapon->magazine_capacity) {
        return BREAK_KERNEL_REJECTED;
    }
    u32 reserve = 0;
    BreakKernelError counted = break_kernel_inventory_count(kernel, entity, weapon->ammo_item_id, &reserve);
    if (counted != BREAK_KERNEL_OK) {
        return counted;
    }
    if (reserve == 0) {
        return BREAK_KERNEL_REJECTED;
    }
    if (weapon->reload_ticks > UINT32_MAX - actor->now_tick) {
        return BREAK_KERNEL_OVERLOAD;
    }
    actor->reload_finish_tick = actor->now_tick + weapon->reload_ticks;
    actor->reloading = true;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_weapon_tick(BreakKernel *kernel, Entity entity, u32 elapsed_ticks) {
    if (!kernel || elapsed_ticks == 0) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    u32 slot = 0;
    BreakKernelError equipped = equipped_slot(kernel, entity, &slot);
    if (equipped != BREAK_KERNEL_OK) {
        return equipped;
    }
    BreakKernelActor *actor = &kernel->actors[slot];
    if (elapsed_ticks > UINT32_MAX - actor->now_tick) {
        return BREAK_KERNEL_OVERLOAD;
    }
    u32 now_tick = actor->now_tick + elapsed_ticks;
    if (!actor->reloading || now_tick < actor->reload_finish_tick) {
        actor->now_tick = now_tick;
        return BREAK_KERNEL_OK;
    }
    return complete_reload(kernel, slot, now_tick);
}

BreakKernelError break_kernel_weapon_fire(BreakKernel *kernel, Entity entity, BreakKernelFireIntent *out_intent) {
    if (!kernel || !out_intent) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    u32 slot = 0;
    BreakKernelError equipped = equipped_slot(kernel, entity, &slot);
    if (equipped != BREAK_KERNEL_OK) {
        return equipped;
    }
    BreakKernelActor *actor = &kernel->actors[slot];
    if (actor->health <= 0) {
        return BREAK_KERNEL_REJECTED;
    }
    if (actor->reloading || actor->magazine == 0 || actor->now_tick < actor->next_fire_tick) {
        return BREAK_KERNEL_REJECTED;
    }
    if (kernel->fire_sequence == UINT64_MAX) {
        return BREAK_KERNEL_OVERLOAD;
    }
    const BreakKernelWeaponDesc *weapon = &kernel->weapons[actor->weapon_id];
    if (weapon->fire_interval_ticks > UINT32_MAX - actor->now_tick) {
        return BREAK_KERNEL_OVERLOAD;
    }
    u32 next_fire_tick = actor->now_tick + weapon->fire_interval_ticks;
    u64 sequence = kernel->fire_sequence + 1u;
    actor->magazine--;
    actor->next_fire_tick = next_fire_tick;
    actor->fired = true;
    actor->spread_update_required = true;
    actor->spread_update_cooldown_stage = weapon->fire_interval_ticks != 0u
                                              ? WEAPON_SPREAD_COOLDOWN_ACTIVE
                                              : WEAPON_SPREAD_COOLDOWN_NONE;
    kernel->fire_sequence = sequence;
    out_intent->shooter = entity;
    out_intent->weapon_id = actor->weapon_id;
    out_intent->damage = weapon->damage;
    out_intent->sequence = sequence;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_weapon_ammo(const BreakKernel *kernel, Entity entity, u32 *out_magazine) {
    if (!kernel || !out_magazine) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    u32 slot = 0;
    BreakKernelError equipped = equipped_slot(kernel, entity, &slot);
    if (equipped != BREAK_KERNEL_OK) {
        return equipped;
    }
    *out_magazine = kernel->actors[slot].magazine;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_weapon_max_distance(const BreakKernel *kernel, Entity entity,
                                                  f32 *out_max_distance) {
    if (!kernel || !out_max_distance) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    u32 slot = 0;
    BreakKernelError equipped = equipped_slot(kernel, entity, &slot);
    if (equipped != BREAK_KERNEL_OK) {
        return equipped;
    }
    *out_max_distance = kernel->weapons[kernel->actors[slot].weapon_id].max_distance;
    return BREAK_KERNEL_OK;
}

/* CLAMP from the reference TArray.h: below mn gives mn, otherwise below mx
 * keeps x, otherwise mx (so mn > mx yields mx). */
static f32 spread_clamp(f32 x, f32 mn, f32 mx) {
    return x < mn ? mn : (x < mx ? x : mx);
}

BreakKernelError break_kernel_weapon_spread_update(BreakKernel *kernel, Entity entity,
                                                   f32 frame_seconds) {
    if (!kernel || !isfinite(frame_seconds) || frame_seconds < 0.0f) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    u32 slot = 0;
    BreakKernelError equipped = equipped_slot(kernel, entity, &slot);
    if (equipped != BREAK_KERNEL_OK) {
        return equipped;
    }
    BreakKernelActor *actor = &kernel->actors[slot];
    const BreakKernelWeaponDesc *weapon = &kernel->weapons[actor->weapon_id];
    f32 next = weapon->spread_min;
    if (weapon->spread_attack > 0.0f) {
        f32 add = actor->fired ? weapon->spread_attack : 0.0f;
        f32 sub = frame_seconds * (weapon->spread_max - weapon->spread_min) /
                  weapon->recoil_decay;
        next = spread_clamp(actor->spread + (add - sub), weapon->spread_min,
                            weapon->spread_max);
        if (!isfinite(next)) {
            return BREAK_KERNEL_INVALID;
        }
    }
    if (weapon->has_recoil_max &&
        weapon->recoil_max_x <= 0.0f && weapon->recoil_max_y <= 0.0f) {
        next = weapon->spread_min;
    }
    actor->spread = next;
    actor->fired = false;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_weapon_spread_update_if_required(
    BreakKernel *kernel, Entity entity, f32 frame_seconds, bool *out_updated) {
    if (out_updated) *out_updated = false;
    if (!kernel || !out_updated || !isfinite(frame_seconds) || frame_seconds < 0.0f) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) return BREAK_KERNEL_REJECTED;
    u32 slot = 0u;
    BreakKernelError result = equipped_slot(kernel, entity, &slot);
    if (result != BREAK_KERNEL_OK) return result;
    BreakKernelActor *actor = &kernel->actors[slot];
    if ((!actor->spread_update_required &&
         actor->spread_update_cooldown_stage == WEAPON_SPREAD_COOLDOWN_NONE) ||
        (actor->last_spread_update_tick_valid &&
         actor->last_spread_update_tick == actor->now_tick)) {
        return BREAK_KERNEL_OK;
    }
    result = break_kernel_weapon_spread_update(kernel, entity, frame_seconds);
    if (result != BREAK_KERNEL_OK) return result;
    actor->spread_update_required = false;
    actor->last_spread_update_tick = actor->now_tick;
    actor->last_spread_update_tick_valid = true;
    if (actor->spread_update_cooldown_stage == WEAPON_SPREAD_COOLDOWN_ACTIVE &&
        actor->now_tick >= actor->next_fire_tick) {
        actor->spread_update_cooldown_stage = WEAPON_SPREAD_COOLDOWN_EXPIRED;
    } else if (actor->spread_update_cooldown_stage == WEAPON_SPREAD_COOLDOWN_EXPIRED) {
        actor->spread_update_cooldown_stage = WEAPON_SPREAD_COOLDOWN_NONE;
    }
    *out_updated = true;
    return BREAK_KERNEL_OK;
}

static f64 spread_vector_product_wide(Vec3 v, f32 multiplier) {
    const f64 x = v.e[0];
    const f64 y = v.e[1];
    const f64 z = v.e[2];
    return sqrt(x * x + y * y + z * z) * (f64)multiplier;
}

static f32 spread_vector_product(Vec3 v, f32 multiplier) {
    const f32 len2 = v.e[0] * v.e[0] + v.e[1] * v.e[1] + v.e[2] * v.e[2];
    const f32 product = sqrtf(len2) * multiplier;
    if (len2 >= FLT_MIN && isfinite(product) && product != 0.0f) {
        return product;
    }
    if (v.e[0] == 0.0f && v.e[1] == 0.0f && v.e[2] == 0.0f) {
        return product;
    }
    return (f32)spread_vector_product_wide(v, multiplier);
}

BreakKernelError break_kernel_weapon_spread(const BreakKernel *kernel, Entity entity,
                                            Vec3 shooter_velocity, f32 *out_degrees) {
    if (!kernel || !out_degrees || !isfinite(shooter_velocity.e[0]) ||
        !isfinite(shooter_velocity.e[1]) || !isfinite(shooter_velocity.e[2])) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) {
        return BREAK_KERNEL_REJECTED;
    }
    u32 slot = 0;
    BreakKernelError equipped = equipped_slot(kernel, entity, &slot);
    if (equipped != BREAK_KERNEL_OK) {
        return equipped;
    }
    const BreakKernelActor *actor = &kernel->actors[slot];
    const BreakKernelWeaponDesc *weapon = &kernel->weapons[actor->weapon_id];
    f32 spread = actor->spread;
    if (weapon->spread_speed_m != 0.0f) {
        spread += spread_vector_product(shooter_velocity, weapon->spread_speed_m);
    }
    if (!isfinite(spread)) {
        return BREAK_KERNEL_INVALID;
    }
    *out_degrees = spread;
    return BREAK_KERNEL_OK;
}

static f32 spread_scale(f32 m) {
    return m != 0.0f ? m : 1.0f;
}

BreakKernelError break_kernel_weapon_spread_full(const BreakKernel *kernel, Entity entity,
                                                 const BreakKernelSpreadInput *input,
                                                 f32 *out_degrees) {
    if (!out_degrees || !input || !isfinite(input->in_air_seconds) ||
        input->in_air_seconds < 0.0f || !isfinite(input->angular_velocity.e[0]) ||
        !isfinite(input->angular_velocity.e[1]) || !isfinite(input->angular_velocity.e[2]) ||
        (input->stance != BREAK_KERNEL_STANCE_STAND &&
         input->stance != BREAK_KERNEL_STANCE_CROUCH &&
         input->stance != BREAK_KERNEL_STANCE_PRONE)) {
        return BREAK_KERNEL_INVALID;
    }
    f32 spread = 0.0f;
    BreakKernelError result = break_kernel_weapon_spread(kernel, entity, input->velocity, &spread);
    if (result != BREAK_KERNEL_OK) return result;
    u32 slot = 0;
    result = equipped_slot(kernel, entity, &slot);
    if (result != BREAK_KERNEL_OK) return result;
    const BreakKernelWeaponDesc *weapon = &kernel->weapons[kernel->actors[slot].weapon_id];
    if (weapon->spread_rotation_m != 0.0f) {
        Vec3 w = input->angular_velocity;
        f32 rotation = spread_vector_product(w, weapon->spread_rotation_m);
        if (!isfinite(rotation)) {
            f64 wide = spread_vector_product_wide(w, weapon->spread_rotation_m);
            if (wide < 0.0) wide = 0.0;
            if (wide > 3.0) wide = 3.0;
            rotation = (f32)wide;
        }
        if (rotation < 0.0f) rotation = 0.0f;
        if (rotation > 3.0f) rotation = 3.0f;
        spread += rotation;
    }
    bool in_air = input->in_air_seconds >= 0.05f && !input->in_vehicle;
    f32 stance_scale = 1.0f;
    if (input->stance == BREAK_KERNEL_STANCE_CROUCH && !in_air)
        stance_scale = spread_scale(weapon->spread_crouch_m);
    else if (input->stance == BREAK_KERNEL_STANCE_PRONE && !in_air)
        stance_scale = spread_scale(weapon->spread_prone_m);
    else if (in_air && !input->zero_g)
        stance_scale = spread_scale(weapon->spread_jump_m);
    else if (input->zero_g)
        stance_scale = spread_scale(weapon->spread_zero_g_m);
    spread *= stance_scale;
    if (!isfinite(spread)) return BREAK_KERNEL_INVALID;
    *out_degrees = spread;
    return BREAK_KERNEL_OK;
}

BreakKernelError break_kernel_weapon_spread_in_air(const BreakKernel *kernel, Entity entity,
                                                   Vec3 shooter_velocity, f32 in_air_seconds,
                                                   f32 *out_degrees) {
    BreakKernelSpreadInput input;
    memset(&input, 0, sizeof(input));
    input.velocity = shooter_velocity;
    input.in_air_seconds = in_air_seconds;
    return break_kernel_weapon_spread_full(kernel, entity, &input, out_degrees);
}

BreakKernelError break_kernel_apply_spread(Vec3 direction, f32 spread_degrees,
                                           f32 rx, f32 rz, Vec3 *out_direction) {
    if (!out_direction || !isfinite(spread_degrees) || spread_degrees < 0.0f ||
        !(rx >= -0.5f && rx <= 0.5f) || !(rz >= -0.5f && rz <= 0.5f) ||
        !isfinite(direction.e[0]) || !isfinite(direction.e[1]) || !isfinite(direction.e[2])) {
        return BREAK_KERNEL_INVALID;
    }
    f32 length = sqrtf(direction.e[0] * direction.e[0] + direction.e[1] * direction.e[1] +
                       direction.e[2] * direction.e[2]);
    if (!(length > 0.0f) || !isfinite(length)) {
        return BREAK_KERNEL_INVALID;
    }
    if (spread_degrees == 0.0f) {
        *out_direction = direction;
        return BREAK_KERNEL_OK;
    }
    /* Break (x, y-up, z) as the reference Z-up frame: (x, -z, y). */
    f32 vx = direction.e[0] / length;
    f32 vy = -direction.e[2] / length;
    f32 vz = direction.e[1] / length;
    /* Matrix33::SetRotationVDir */
    f32 m00 = 1.0f, m01 = 0.0f, m10 = 0.0f, m11 = 0.0f, m20 = 0.0f, m21 = vz, m22 = 0.0f;
    f64 l = sqrt((f64)vx * vx + (f64)vy * vy);
    if (l > 0.0001) {
        f64 xl = -vx / l;
        f64 yl = vy / l;
        m00 = (f32)yl;
        m01 = vx;
        m10 = (f32)xl;
        m11 = vy;
        m20 = 0.0f;
        m21 = vz;
        m22 = (f32)l;
    }
    /* Ang3(Matrix33) */
    f32 m20_clamped = -m20 > 1.0f ? 1.0f : (-m20 < -1.0f ? -1.0f : -m20);
    f32 ay = asinf(m20_clamped);
    f32 ax;
    f32 az;
    if (fabsf(fabsf(ay) - 3.14159265358979323846f * 0.5f) < 0.01f) {
        ax = 0.0f;
        az = atan2f(-m01, m11);
    } else {
        ax = atan2f(m21, m22);
        az = atan2f(m10, m00);
    }
    f32 radians = spread_degrees * (3.14159265358979323846f / 180.0f);
    ax += rx * radians;
    az += rz * radians;
    /* Matrix33::SetRotationXYZ, column 1 */
    f32 sx = sinf(ax), cx = cosf(ax);
    f32 sy = sinf(ay), cy = cosf(ay);
    f32 sz = sinf(az), cz = cosf(az);
    f32 c0 = sy * cz * sx - cx * sz;
    f32 c1 = sy * sz * sx + cx * cz;
    f32 c2 = cy * sx;
    f32 n = sqrtf(c0 * c0 + c1 * c1 + c2 * c2);
    if (!(n > 0.0f) || !isfinite(n)) {
        return BREAK_KERNEL_INVALID;
    }
    *out_direction = vec3(c0 / n, c2 / n, -c1 / n);
    return BREAK_KERNEL_OK;
}
