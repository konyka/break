#include "test_framework.h"
#include <kernel/break_kernel_internal.h>
#include <core/platform_thread.h>
#include <math.h>
#include <stdint.h>

#define AMMO_ID   1u
#define WEAPON_ID 1u

static World *make_world(void) {
    World *world = world_create();
    world_register_component(world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    return world;
}

static BreakKernel *make_kernel(World *world, u32 max_actors) {
    BreakKernelConfig cfg;
    cfg.max_classes = 0;
    cfg.max_actors = max_actors;
    return break_kernel_create(world, &cfg);
}

static Entity spawn_pawn(BreakKernel *kernel) {
    ComponentType comps[1] = {BREAK_KERNEL_POSITION_COMPONENT};
    BreakKernelClassDesc desc;
    desc.name = "pawn";
    desc.components = comps;
    desc.component_count = 1;
    desc.lua_module = NULL;
    u32 class_id = 0;
    BreakKernelError registered = break_kernel_register_class(kernel, &desc, &class_id);
    if (registered == BREAK_KERNEL_REJECTED) {
        class_id = 1;
    } else if (registered != BREAK_KERNEL_OK) {
        return ENTITY_NULL;
    }
    BreakKernelSpawn spawn;
    spawn.class_id = class_id;
    spawn.position = vec3(0, 0, 0);
    Entity entity = ENTITY_NULL;
    if (break_kernel_spawn(kernel, &spawn, &entity) != BREAK_KERNEL_OK) {
        return ENTITY_NULL;
    }
    return entity;
}

static bool define_standard_weapon(BreakKernel *kernel) {
    BreakKernelItemDesc ammo = {AMMO_ID, 30u};
    BreakKernelWeaponDesc weapon = {WEAPON_ID, AMMO_ID, 7u, 2u, 2u, 3u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    return break_kernel_item_define(kernel, &ammo) == BREAK_KERNEL_OK &&
           break_kernel_weapon_define(kernel, &weapon) == BREAK_KERNEL_OK;
}

static bool load_standard_weapon(BreakKernel *kernel, Entity actor, u32 ammo_count) {
    return break_kernel_inventory_add(kernel, actor, AMMO_ID, ammo_count) == BREAK_KERNEL_OK &&
           break_kernel_weapon_begin_reload(kernel, actor) == BREAK_KERNEL_OK &&
           break_kernel_weapon_tick(kernel, actor, 3u) == BREAK_KERNEL_OK;
}

static BreakKernelFireIntent sentinel_intent(void) {
    BreakKernelFireIntent intent;
    intent.shooter = ENTITY_NULL;
    intent.weapon_id = 88u;
    intent.damage = 99u;
    intent.sequence = 77u;
    return intent;
}

static void destroy_kernel(BreakKernel *kernel, World *world) {
    break_kernel_destroy(kernel);
    world_destroy(world);
}

static bool define_spread_weapon(BreakKernel *kernel, f32 minimum, f32 maximum, f32 attack,
                                 f32 speed_m, f32 recoil_decay) {
    BreakKernelItemDesc ammo = {AMMO_ID, 30u};
    BreakKernelWeaponDesc weapon = {WEAPON_ID, AMMO_ID, 7u, 10u, 0u, 1u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    weapon.spread_min = minimum;
    weapon.spread_max = maximum;
    weapon.spread_attack = attack;
    weapon.spread_speed_m = speed_m;
    weapon.recoil_decay = recoil_decay;
    return break_kernel_item_define(kernel, &ammo) == BREAK_KERNEL_OK &&
           break_kernel_weapon_define(kernel, &weapon) == BREAK_KERNEL_OK;
}

static bool define_recoil_spread_weapon(BreakKernel *kernel, f32 minimum, f32 maximum,
                                        f32 max_x, f32 max_y) {
    BreakKernelItemDesc ammo = {AMMO_ID, 30u};
    BreakKernelWeaponDesc weapon;
    memset(&weapon, 0, sizeof(weapon));
    weapon.weapon_id = WEAPON_ID;
    weapon.ammo_item_id = AMMO_ID;
    weapon.damage = 7u;
    weapon.magazine_capacity = 10u;
    weapon.reload_ticks = 1u;
    weapon.spread_min = minimum;
    weapon.spread_max = maximum;
    weapon.spread_attack = 0.8f;
    weapon.recoil_decay = 1.25f;
    weapon.recoil_max_x = max_x;
    weapon.recoil_max_y = max_y;
    weapon.has_recoil_max = true;
    return break_kernel_item_define(kernel, &ammo) == BREAK_KERNEL_OK &&
           break_kernel_weapon_define(kernel, &weapon) == BREAK_KERNEL_OK;
}

static f32 spread_now(BreakKernel *kernel, Entity actor, Vec3 velocity) {
    f32 spread = -1.0f;
    if (break_kernel_weapon_spread(kernel, actor, velocity, &spread) != BREAK_KERNEL_OK) {
        return -1.0f;
    }
    return spread;
}

/* CSingle::UpdateRecoil spread part with the SCAR values (min 1.5, max 3,
 * attack 0.8, recoil decay 1.25): equip resets to min; a shot uses the
 * spread before this frame's update; the next update adds attack and
 * subtracts frameTime*(max-min)/recoil_decay; CLAMP keeps it in [min,max]. */
TEST(weapon_spread_follows_attack_decay_and_clamp) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_TRUE(define_spread_weapon(kernel, 1.5f, 3.0f, 0.8f, 1.5f, 1.25f));
    Entity actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.5f, 0.0f);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(3.0f, 0.0f, 4.0f)), 1.5f + 7.5f, 1e-6f);
    BreakKernelFireIntent intent;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.5f, 0.0f);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.1f), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.5f + 0.8f - 0.12f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.1f), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.5f + 0.8f - 0.24f, 1e-6f);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
        ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
        ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.0f), BREAK_KERNEL_OK);
    }
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 3.0f, 0.0f);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 10.0f), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.5f, 0.0f);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.0f), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.3f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread(kernel, actor, vec3(0, 0, 0), &(f32){0.0f}),
              BREAK_KERNEL_REJECTED);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.5f, 0.0f);
    /* the shot before unequip does not carry over into the new equip */
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.0f), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.5f, 0.0f);
    destroy_kernel(kernel, world);
}

TEST(weapon_spread_updates_only_when_fire_mode_requires_it) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_TRUE(define_spread_weapon(kernel, 1.5f, 3.0f, 0.8f, 0.0f, 1.25f));
    Entity actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
    bool updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    BreakKernelFireIntent intent;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.18f, 1e-6f);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.18f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.18f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.1f), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.06f, 1e-6f);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.06f, 1e-6f);
    destroy_kernel(kernel, world);

    world = make_world();
    kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_TRUE(define_spread_weapon(kernel, 1.5f, 3.0f, 0.8f, 0.0f, 1.25f));
    kernel->weapons[WEAPON_ID].fire_interval_ticks = 3u;
    actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.18f, 1e-6f);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.06f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.94f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.82f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.70f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.70f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.5f, 0.0f);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, NAN, &updated),
              BREAK_KERNEL_INVALID);
    ASSERT_FALSE(updated);
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, NULL),
              BREAK_KERNEL_INVALID);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 1.5f, 0.0f);
    destroy_kernel(kernel, world);
}

TEST(weapon_spread_schedule_batches_and_defers_same_tick_shots) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_TRUE(define_spread_weapon(kernel, 1.5f, 3.0f, 0.8f, 0.0f, 1.25f));
    Entity actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
    BreakKernelFireIntent intent;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    bool updated = false;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.18f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    ASSERT_TRUE(kernel->actors[slot].spread_update_required);
    ASSERT_TRUE(kernel->actors[slot].fired);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.86f, 1e-6f);
    destroy_kernel(kernel, world);
}

TEST(weapon_spread_schedule_runs_once_at_max_tick) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_TRUE(define_spread_weapon(kernel, 1.5f, 3.0f, 0.8f, 0.0f, 1.25f));
    Entity actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    kernel->actors[slot].now_tick = UINT32_MAX;
    BreakKernelFireIntent intent;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    bool updated = false;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    ASSERT_FALSE(kernel->actors[slot].spread_update_required);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.18f, 1e-6f);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.18f, 1e-6f);
    destroy_kernel(kernel, world);
}

TEST(weapon_spread_schedule_rejections_preserve_pending_and_history) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_TRUE(define_spread_weapon(kernel, 1.5f, 3.0f, 0.8f, 0.0f, 1.25f));
    Entity actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
    BreakKernelFireIntent intent;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    bool updated = false;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    BreakKernelActor before = kernel->actors[slot];
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, NAN, &updated),
              BREAK_KERNEL_INVALID);
    ASSERT_FALSE(updated);
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, NULL),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, ENTITY_NULL, 0.1f, &updated),
              BREAK_KERNEL_STALE);
    u32 weapon_id = kernel->actors[slot].weapon_id;
    kernel->actors[slot].weapon_id = 0u;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_REJECTED);
    kernel->actors[slot].weapon_id = weapon_id;
    ASSERT_TRUE(memcmp(&before, &kernel->actors[slot], sizeof(before)) == 0);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.86f, 1e-6f);
    u32 last_tick = kernel->actors[slot].last_spread_update_tick;
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.1f), BREAK_KERNEL_OK);
    ASSERT_EQ(kernel->actors[slot].last_spread_update_tick, last_tick);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.74f, 1e-6f);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    destroy_kernel(kernel, world);

    world = make_world();
    kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_TRUE(define_spread_weapon(kernel, 1.5f, 3.0f, 0.8f, 0.0f, 1.25f));
    kernel->weapons[WEAPON_ID].fire_interval_ticks = 3u;
    actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(updated);
    last_tick = kernel->actors[break_kernel_actor_slot(kernel, actor)].last_spread_update_tick;
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.1f), BREAK_KERNEL_OK);
    ASSERT_EQ(kernel->actors[break_kernel_actor_slot(kernel, actor)].last_spread_update_tick,
              last_tick);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.06f, 1e-6f);
    updated = true;
    ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
              BREAK_KERNEL_OK);
    ASSERT_FALSE(updated);
    destroy_kernel(kernel, world);
}

/* attack 0 keeps m_spread at min; CLAMP(X, mn, mx) with min > max yields max. */
TEST(weapon_spread_attack_zero_and_inverted_clamp) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    /* min 2, max 1 through the reference CLAMP(x, mn, mx): equip sets 2; an
     * idle update gives CLAMP(2, 2, 1) = 1 (not below mn, not below mx);
     * after a shot x = 1 + 0.5 is below mn, so the result is mn = 2. */
    ASSERT_TRUE(define_spread_weapon(kernel, 2.0f, 1.0f, 0.5f, 0.0f, 1.0f));
    Entity actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(1.0f, 0, 0)), 2.0f, 0.0f);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.0f), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(1.0f, 0, 0)), 1.0f, 0.0f);
    BreakKernelFireIntent shot;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &shot), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.0f), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(1.0f, 0, 0)), 2.0f, 0.0f);
    destroy_kernel(kernel, world);

    world = make_world();
    kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_TRUE(define_spread_weapon(kernel, 0.7f, 3.0f, 0.0f, 0.0f, 0.0f));
    actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
    BreakKernelFireIntent intent;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.5f), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 0.7f, 0.0f);
    destroy_kernel(kernel, world);
}

/* CSingle::GetSpread: (spread + |v|*speed_m) * stanceScale, where
 * stanceScale is spread_jump_m once the owner has been in the air for at
 * least 0.05 s. spread_jump_m 0 leaves the spread unscaled. */
TEST(weapon_spread_in_air_scales_by_jump_multiplier) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    BreakKernelItemDesc ammo = {AMMO_ID, 30u};
    ASSERT_EQ(break_kernel_item_define(kernel, &ammo), BREAK_KERNEL_OK);
    BreakKernelWeaponDesc weapon = {WEAPON_ID, AMMO_ID, 7u, 10u, 0u, 1u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    weapon.spread_min = 1.5f;
    weapon.spread_max = 3.0f;
    weapon.spread_speed_m = 1.5f;
    weapon.spread_jump_m = 1.5f;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &weapon), BREAK_KERNEL_OK);
    Entity actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    f32 spread = -1.0f;
    Vec3 v = vec3(3.0f, 0.0f, 4.0f);
    ASSERT_EQ(break_kernel_weapon_spread_in_air(kernel, actor, v, 0.0f, &spread), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 9.0f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_spread_in_air(kernel, actor, v, 0.049f, &spread),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 9.0f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_spread_in_air(kernel, actor, v, 0.05f, &spread),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 13.5f, 1e-5f);
    ASSERT_EQ(break_kernel_weapon_spread_in_air(kernel, actor, vec3(0, 0, 0), 2.0f, &spread),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 2.25f, 1e-6f);
    ASSERT_EQ(break_kernel_weapon_spread(kernel, actor, v, &spread), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 9.0f, 1e-6f);
    spread = 7.0f;
    ASSERT_EQ(break_kernel_weapon_spread_in_air(kernel, actor, v, NAN, &spread),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_spread_in_air(kernel, actor, v, -0.1f, &spread),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(spread, 7.0f);
    destroy_kernel(kernel, world);

    world = make_world();
    kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_TRUE(define_spread_weapon(kernel, 1.5f, 3.0f, 0.0f, 0.0f, 0.0f));
    actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_in_air(kernel, actor, vec3(0, 0, 0), 1.0f, &spread),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 1.5f, 0.0f);
    destroy_kernel(kernel, world);
}

static BreakKernelWeaponDesc full_spread_desc(void) {
    BreakKernelWeaponDesc weapon;
    memset(&weapon, 0, sizeof(weapon));
    weapon.weapon_id = WEAPON_ID;
    weapon.ammo_item_id = AMMO_ID;
    weapon.damage = 7u;
    weapon.magazine_capacity = 10u;
    weapon.reload_ticks = 1u;
    weapon.spread_min = 1.5f;
    weapon.spread_max = 3.0f;
    weapon.spread_speed_m = 1.5f;
    /* SSpreadParams defaults (Single.h:300-310) */
    weapon.spread_rotation_m = 0.35f;
    weapon.spread_crouch_m = 0.85f;
    weapon.spread_prone_m = 0.75f;
    weapon.spread_jump_m = 1.5f;
    weapon.spread_zero_g_m = 1.0f;
    return weapon;
}

static f32 spread_full(BreakKernel *kernel, Entity actor, const BreakKernelSpreadInput *in) {
    f32 out = -1.0f;
    if (break_kernel_weapon_spread_full(kernel, actor, in, &out) != BREAK_KERNEL_OK) return -1.0f;
    return out;
}

/* CSingle::GetSpread: (|v|*speed_m + clamp(|w|*rotation_m, 0, 3) + spread)
 * * stanceScale. stanceScale is crouch_m or prone_m when not in the air,
 * jump_m in the air outside zero-g, zeroG_m in zero-g; inAir needs 0.05 s
 * off the ground and no linked vehicle. */
TEST(weapon_spread_full_matches_reference_get_spread) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    BreakKernelItemDesc ammo = {AMMO_ID, 30u};
    ASSERT_EQ(break_kernel_item_define(kernel, &ammo), BREAK_KERNEL_OK);
    BreakKernelWeaponDesc weapon = full_spread_desc();
    ASSERT_EQ(break_kernel_weapon_define(kernel, &weapon), BREAK_KERNEL_OK);
    Entity actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    BreakKernelSpreadInput in;
    memset(&in, 0, sizeof(in));
    in.velocity = vec3(3.0f, 0.0f, 4.0f);
    in.angular_velocity = vec3(0.0f, 2.0f, 0.0f);
    /* standing: 7.5 + 0.7 + 1.5 */
    ASSERT_FLOAT_EQ(spread_full(kernel, actor, &in), 9.7f, 1e-5f);
    /* the rotation term clamps at 3 */
    in.angular_velocity = vec3(0.0f, 100.0f, 0.0f);
    ASSERT_FLOAT_EQ(spread_full(kernel, actor, &in), 12.0f, 1e-5f);
    in.angular_velocity = vec3(0.0f, 2.0f, 0.0f);
    in.stance = BREAK_KERNEL_STANCE_CROUCH;
    ASSERT_FLOAT_EQ(spread_full(kernel, actor, &in), 9.7f * 0.85f, 1e-5f);
    in.stance = BREAK_KERNEL_STANCE_PRONE;
    ASSERT_FLOAT_EQ(spread_full(kernel, actor, &in), 9.7f * 0.75f, 1e-5f);
    /* crouching in the air uses the jump multiplier */
    in.stance = BREAK_KERNEL_STANCE_CROUCH;
    in.in_air_seconds = 0.05f;
    ASSERT_FLOAT_EQ(spread_full(kernel, actor, &in), 9.7f * 1.5f, 1e-5f);
    /* a linked vehicle cancels inAir, so the crouch multiplier applies */
    in.in_vehicle = true;
    ASSERT_FLOAT_EQ(spread_full(kernel, actor, &in), 9.7f * 0.85f, 1e-5f);
    in.in_vehicle = false;
    /* zero-g overrides the stance even on the ground, and in the air */
    in.zero_g = true;
    in.in_air_seconds = 0.0f;
    in.stance = BREAK_KERNEL_STANCE_STAND;
    weapon.spread_zero_g_m = 2.0f;
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OK);
    destroy_kernel(kernel, world);

    world = make_world();
    kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_EQ(break_kernel_item_define(kernel, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_define(kernel, &weapon), BREAK_KERNEL_OK);
    actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_full(kernel, actor, &in), 9.7f * 2.0f, 1e-5f);
    in.in_air_seconds = 1.0f;
    ASSERT_FLOAT_EQ(spread_full(kernel, actor, &in), 9.7f * 2.0f, 1e-5f);
    /* crouching in zero-g on the ground: crouch is checked first */
    in.in_air_seconds = 0.0f;
    in.stance = BREAK_KERNEL_STANCE_CROUCH;
    ASSERT_FLOAT_EQ(spread_full(kernel, actor, &in), 9.7f * 0.85f, 1e-5f);
    /* the in-air wrapper agrees with the full form */
    BreakKernelSpreadInput air;
    memset(&air, 0, sizeof(air));
    air.velocity = vec3(3.0f, 0.0f, 4.0f);
    air.in_air_seconds = 0.2f;
    f32 wrapped = -1.0f;
    ASSERT_EQ(break_kernel_weapon_spread_in_air(kernel, actor, air.velocity, 0.2f, &wrapped),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(wrapped, spread_full(kernel, actor, &air), 0.0f);
    /* invalid input leaves the output alone */
    f32 kept = 7.0f;
    in.angular_velocity = vec3(NAN, 0, 0);
    ASSERT_EQ(break_kernel_weapon_spread_full(kernel, actor, &in, &kept), BREAK_KERNEL_INVALID);
    in.angular_velocity = vec3(0, 0, 0);
    in.stance = (BreakKernelStance)7;
    ASSERT_EQ(break_kernel_weapon_spread_full(kernel, actor, &in, &kept), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_spread_full(kernel, actor, NULL, &kept), BREAK_KERNEL_INVALID);
    ASSERT_EQ(kept, 7.0f);
    destroy_kernel(kernel, world);
}

TEST(weapon_spread_nonpositive_recoil_max_resets_to_minimum) {
    const struct {
        f32 x, y, minimum, maximum, expected;
    } cases[] = {
        {0.0f, 0.0f, 1.5f, 3.0f, 1.5f},
        {-1.0f, 0.0f, 1.5f, 3.0f, 1.5f},
        {0.0f, -1.0f, 1.5f, 3.0f, 1.5f},
        {8.0f, 0.0f, 1.5f, 3.0f, 2.18f},
        {0.0f, 4.0f, 1.5f, 3.0f, 2.18f},
        {0.0f, 0.0f, 2.0f, 1.0f, 2.0f},
    };
    for (u32 i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        World *world = make_world();
        BreakKernel *kernel = make_kernel(world, 4u);
        ASSERT_NOT_NULL(kernel);
        ASSERT_TRUE(define_recoil_spread_weapon(kernel, cases[i].minimum, cases[i].maximum,
                                                cases[i].x, cases[i].y));
        Entity actor = spawn_pawn(kernel);
        ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
        ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
        BreakKernelFireIntent intent;
        ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
        if (i == 0u) {
            u32 slot = break_kernel_actor_slot(kernel, actor);
            ASSERT_NEQ(slot, UINT32_MAX);
            ASSERT_TRUE(kernel->actors[slot].fired);
            kernel->actors[slot].spread = 2.5f;
            ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, NAN), BREAK_KERNEL_INVALID);
            ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, -0.1f), BREAK_KERNEL_INVALID);
            ASSERT_TRUE(kernel->actors[slot].fired);
            ASSERT_FLOAT_EQ(kernel->actors[slot].spread, 2.5f, 0.0f);
        }
        ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.1f), BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), cases[i].expected, 1e-6f);
        ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.1f), BREAK_KERNEL_OK);
        f32 idle_expected = cases[i].x <= 0.0f && cases[i].y <= 0.0f
                                ? cases[i].minimum : 2.06f;
        ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), idle_expected, 1e-6f);
        destroy_kernel(kernel, world);
    }
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    BreakKernelItemDesc ammo = {AMMO_ID, 30u};
    BreakKernelWeaponDesc weapon = full_spread_desc();
    weapon.spread_attack = 0.8f;
    weapon.recoil_decay = 1.25f;
    weapon.recoil_max_x = NAN;
    weapon.recoil_max_y = INFINITY;
    weapon.has_recoil_max = false;
    ASSERT_EQ(break_kernel_item_define(kernel, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_define(kernel, &weapon), BREAK_KERNEL_OK);
    Entity actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
    BreakKernelFireIntent intent;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.0f), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.3f, 1e-6f);
    destroy_kernel(kernel, world);
}

TEST(weapon_spread_definition_and_argument_validation) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    BreakKernelItemDesc ammo = {AMMO_ID, 30u};
    ASSERT_EQ(break_kernel_item_define(kernel, &ammo), BREAK_KERNEL_OK);
    BreakKernelWeaponDesc weapon = {WEAPON_ID, AMMO_ID, 7u, 10u, 0u, 1u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    for (u32 mode = 0u; mode < 15u; ++mode) {
        BreakKernelWeaponDesc bad = weapon;
        if (mode == 0u) bad.spread_min = -0.1f;
        if (mode == 1u) bad.spread_max = NAN;
        if (mode == 2u) bad.spread_attack = INFINITY;
        if (mode == 3u) bad.spread_speed_m = -1.0f;
        if (mode == 4u) bad.recoil_decay = -1.0f;
        if (mode == 5u) bad.spread_attack = 0.5f;
        if (mode == 6u) bad.spread_max = -1.0f;
        if (mode == 7u) bad.spread_jump_m = -1.0f;
        if (mode == 8u) bad.spread_jump_m = INFINITY;
        if (mode == 9u) bad.spread_rotation_m = -1.0f;
        if (mode == 10u) bad.spread_crouch_m = NAN;
        if (mode == 11u) bad.spread_prone_m = -0.5f;
        if (mode == 12u) bad.spread_zero_g_m = INFINITY;
        if (mode >= 13u) bad.has_recoil_max = true;
        if (mode == 13u) bad.recoil_max_x = NAN;
        if (mode == 14u) bad.recoil_max_y = INFINITY;
        ASSERT_EQ(break_kernel_weapon_define(kernel, &bad), BREAK_KERNEL_INVALID);
    }
    ASSERT_EQ(break_kernel_weapon_define(kernel, &weapon), BREAK_KERNEL_OK);
    Entity actor = spawn_pawn(kernel);
    f32 spread = 9.0f;
    ASSERT_EQ(break_kernel_weapon_spread(kernel, actor, vec3(0, 0, 0), &spread),
              BREAK_KERNEL_REJECTED);
    ASSERT_EQ(spread, 9.0f);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread(kernel, actor, vec3(NAN, 0, 0), &spread),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_spread(kernel, actor, vec3(0, 0, 0), NULL),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, -0.1f), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, NAN), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_spread(kernel, actor, vec3(0, 0, 0), &spread), BREAK_KERNEL_OK);
    ASSERT_EQ(spread, 0.0f);
    /* without speed_m the velocity is not read, so an overflowing speed
     * cannot turn a weapon without spread into a rejection */
    ASSERT_EQ(break_kernel_weapon_spread(kernel, actor, vec3(3e38f, 3e38f, 0), &spread),
              BREAK_KERNEL_OK);
    ASSERT_EQ(spread, 0.0f);
    destroy_kernel(kernel, world);
}

/* Values from the reference formulas (reference Cry_Matrix.h SetRotationVDir and
 * SetRotationXYZ, Cry_Vector3.h Ang3(Matrix33)) evaluated in double
 * precision, mapped between Break Y-up and Cry Z-up as (x, -z, y). */
TEST(apply_spread_matches_reference_rotation) {
    static const struct {
        f32 dir[3];
        f32 spread;
        f32 rx;
        f32 rz;
        f32 expected[3];
    } cases[] = {
        {{0.0f, 0.0f, 1.0f}, 10.0f, 0.5f, 0.0f, {0.0f, 0.0871557f, 0.9961947f}},
        {{0.0f, 0.0f, 1.0f}, 10.0f, 0.0f, 0.5f, {0.0871557f, 0.0f, 0.9961947f}},
        {{1.0f, 0.0f, 0.0f}, 4.0f, -0.5f, 0.25f, {0.9992386f, -0.0348995f, -0.0174418f}},
        {{0.6007213f, 0.3003607f, -0.7408897f}, 7.5f, 0.3f, -0.2f,
         {0.6117678f, 0.3375761f, -0.7153897f}},
        {{0.0f, 1.0f, 0.0f}, 6.0f, 0.25f, 0.5f, {0.0013700f, 0.9996573f, 0.0261411f}},
    };
    for (u32 i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        Vec3 out = vec3(0, 0, 0);
        ASSERT_EQ(break_kernel_apply_spread(vec3(cases[i].dir[0], cases[i].dir[1], cases[i].dir[2]),
                                            cases[i].spread, cases[i].rx, cases[i].rz, &out),
                  BREAK_KERNEL_OK);
        for (u32 axis = 0u; axis < 3u; ++axis) {
            ASSERT_FLOAT_EQ(out.e[axis], cases[i].expected[axis], 2e-6f);
        }
    }
    Vec3 same = vec3(0, 0, 0);
    Vec3 unit = vec3(0.6007213f, 0.3003607f, -0.7408897f);
    ASSERT_EQ(break_kernel_apply_spread(unit, 0.0f, 0.4f, -0.4f, &same), BREAK_KERNEL_OK);
    ASSERT_EQ(same.e[0], unit.e[0]);
    ASSERT_EQ(same.e[1], unit.e[1]);
    ASSERT_EQ(same.e[2], unit.e[2]);
    Vec3 out = vec3(0, 0, 0);
    ASSERT_EQ(break_kernel_apply_spread(vec3(0, 0, 0), 1.0f, 0.0f, 0.0f, &out),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_apply_spread(vec3(0, 0, 1), NAN, 0.0f, 0.0f, &out),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_apply_spread(vec3(0, 0, 1), -1.0f, 0.0f, 0.0f, &out),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_apply_spread(vec3(0, 0, 1), 1.0f, 0.6f, 0.0f, &out),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_apply_spread(vec3(0, 0, 1), 1.0f, 0.0f, 0.0f, NULL),
              BREAK_KERNEL_INVALID);
}

TEST(fire_cooldown_reload_and_intent_follow_authoritative_state) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 2);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(define_standard_weapon(kernel));
    BreakKernelFireIntent fire = sentinel_intent();
    BreakKernelFireIntent before = fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, 2u), BREAK_KERNEL_STALE);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    u32 magazine = 0;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 7u));
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 2u);

    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(fire.shooter.index, actor.index);
    ASSERT_EQ(fire.shooter.generation, actor.generation);
    ASSERT_EQ(fire.weapon_id, WEAPON_ID);
    ASSERT_EQ(fire.damage, 7u);
    ASSERT_EQ(fire.sequence, 1u);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 1u);

    fire = sentinel_intent();
    before = fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_REJECTED);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(fire.sequence, 2u);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);

    fire = sentinel_intent();
    before = fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_OK);
    u32 reload_slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(reload_slot, UINT32_MAX);
    u32 reload_now = kernel->actors[reload_slot].now_tick;
    u32 reload_next_fire = kernel->actors[reload_slot].next_fire_tick;
    u32 reload_finish = kernel->actors[reload_slot].reload_finish_tick;
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_REJECTED);
    ASSERT_EQ(kernel->actors[reload_slot].now_tick, reload_now);
    ASSERT_EQ(kernel->actors[reload_slot].next_fire_tick, reload_next_fire);
    ASSERT_EQ(kernel->actors[reload_slot].reload_finish_tick, reload_finish);
    ASSERT_TRUE(kernel->actors[reload_slot].reloading);
    u32 reload_reserve = 0;
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reload_reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reload_reserve, 5u);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 2u);
    u32 reserve = 0;
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 3u);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(fire.sequence, 3u);
    destroy_kernel(kernel, world);
}

TEST(reload_without_reserve_rejects_and_failed_deduction_can_retry) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 2);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    Entity other = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(entity_valid(other));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 2u));
    BreakKernelFireIntent fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_REJECTED);
    ASSERT_EQ(break_kernel_inventory_add(kernel, actor, AMMO_ID, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_transfer(kernel, actor, other, AMMO_ID, 1u), BREAK_KERNEL_OK);
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    u32 now = kernel->actors[slot].now_tick;
    u32 next_fire = kernel->actors[slot].next_fire_tick;
    u32 reload_finish = kernel->actors[slot].reload_finish_tick;

    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 3u), BREAK_KERNEL_OVERLOAD);
    ASSERT_EQ(kernel->actors[slot].now_tick, now);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, next_fire);
    ASSERT_EQ(kernel->actors[slot].reload_finish_tick, reload_finish);
    ASSERT_TRUE(kernel->actors[slot].reloading);
    u32 magazine = 99u;
    u32 reserve = 99u;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 1u);
    BreakKernelFireIntent before = sentinel_intent();
    fire = before;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);

    ASSERT_EQ(break_kernel_inventory_add(kernel, actor, AMMO_ID, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 3u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 2u);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 0u);
    destroy_kernel(kernel, world);
}

TEST(fire_rejects_during_reload_with_round_and_expired_cooldown) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 1);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 2u));
    BreakKernelFireIntent fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(fire.sequence, 1u);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_add(kernel, actor, AMMO_ID, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_OK);
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    ASSERT_EQ(kernel->actors[slot].magazine, 1u);
    ASSERT_EQ(kernel->actors[slot].now_tick, 5u);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, 5u);
    ASSERT_TRUE(kernel->actors[slot].reloading);
    u32 reload_finish = kernel->actors[slot].reload_finish_tick;

    fire = sentinel_intent();
    BreakKernelFireIntent before = fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    ASSERT_EQ(kernel->actors[slot].weapon_id, WEAPON_ID);
    ASSERT_EQ(kernel->actors[slot].magazine, 1u);
    ASSERT_EQ(kernel->actors[slot].now_tick, 5u);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, 5u);
    ASSERT_EQ(kernel->actors[slot].reload_finish_tick, reload_finish);
    ASSERT_TRUE(kernel->actors[slot].reloading);
    ASSERT_EQ(kernel->fire_sequence, 1u);
    destroy_kernel(kernel, world);
}

TEST(fire_with_unknown_equipped_weapon_is_stale_and_atomic) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 1);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 2u));
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    kernel->actors[slot].weapon_id = 2u;
    BreakKernelFireIntent fire = sentinel_intent();
    BreakKernelFireIntent before = fire;

    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_STALE);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    ASSERT_EQ(kernel->actors[slot].weapon_id, 2u);
    ASSERT_EQ(kernel->actors[slot].magazine, 2u);
    ASSERT_EQ(kernel->actors[slot].now_tick, 3u);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, 0u);
    ASSERT_EQ(kernel->actors[slot].reload_finish_tick, 0u);
    ASSERT_FALSE(kernel->actors[slot].reloading);
    ASSERT_EQ(kernel->fire_sequence, 0u);
    destroy_kernel(kernel, world);
}

/* The reference revive with clearInventory destroys every item entity and
 * clears the slots: ammo reserves go to zero and the equipped weapon with its
 * loaded magazine is gone (not returned to the reserve). */
TEST(inventory_clear_drops_reserves_and_the_equipped_weapon) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 2);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    Entity other = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(entity_valid(other));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 7u));
    ASSERT_EQ(break_kernel_inventory_add(kernel, other, AMMO_ID, 4u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_clear(kernel, actor), BREAK_KERNEL_OK);
    u32 count = 99u;
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &count), BREAK_KERNEL_OK);
    ASSERT_EQ(count, 0u);
    u32 magazine = 99u;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_REJECTED);
    BreakKernelFireIntent fire = sentinel_intent();
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_REJECTED);
    ASSERT_EQ(break_kernel_inventory_count(kernel, other, AMMO_ID, &count), BREAK_KERNEL_OK);
    ASSERT_EQ(count, 4u);
    /* the actor can be equipped again from an empty inventory */
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);
    ASSERT_EQ(break_kernel_inventory_clear(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_clear(NULL, actor), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_despawn(kernel, other), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_clear(kernel, other), BREAK_KERNEL_STALE);
    destroy_kernel(kernel, world);
}

TEST(unequip_returns_magazine_atomically_and_rolls_back_capacity_failure) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 2);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    Entity other = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(entity_valid(other));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 2u));
    ASSERT_EQ(break_kernel_inventory_add(kernel, actor, AMMO_ID, 29u), BREAK_KERNEL_OK);
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    u32 now = kernel->actors[slot].now_tick;
    u32 next_fire = kernel->actors[slot].next_fire_tick;
    u32 reload_finish = kernel->actors[slot].reload_finish_tick;
    bool reloading = kernel->actors[slot].reloading;

    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OVERLOAD);
    ASSERT_EQ(kernel->actors[slot].weapon_id, WEAPON_ID);
    ASSERT_EQ(kernel->actors[slot].now_tick, now);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, next_fire);
    ASSERT_EQ(kernel->actors[slot].reload_finish_tick, reload_finish);
    ASSERT_EQ(kernel->actors[slot].reloading, reloading);
    u32 magazine = 0;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 2u);
    u32 reserve = 0;
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 29u);
    ASSERT_EQ(break_kernel_inventory_transfer(kernel, actor, other, AMMO_ID, 29u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 2u);
    magazine = 99u;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_REJECTED);
    ASSERT_EQ(magazine, 99u);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_REJECTED);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 2u);
    destroy_kernel(kernel, world);
}

TEST(unequip_capacity_failure_preserves_reload_and_cooldown) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 2);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    Entity other = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(entity_valid(other));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 2u));
    BreakKernelFireIntent fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_add(kernel, actor, AMMO_ID, 30u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_OK);
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    ASSERT_EQ(kernel->actors[slot].now_tick, 5u);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, 5u);
    ASSERT_EQ(kernel->actors[slot].reload_finish_tick, 8u);
    ASSERT_TRUE(kernel->actors[slot].reloading);

    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OVERLOAD);
    ASSERT_EQ(kernel->actors[slot].weapon_id, WEAPON_ID);
    ASSERT_EQ(kernel->actors[slot].magazine, 1u);
    ASSERT_EQ(kernel->actors[slot].now_tick, 5u);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, 5u);
    ASSERT_EQ(kernel->actors[slot].reload_finish_tick, 8u);
    ASSERT_TRUE(kernel->actors[slot].reloading);
    ASSERT_EQ(kernel->fire_sequence, 1u);
    u32 reserve = 0;
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 30u);
    ASSERT_EQ(break_kernel_inventory_transfer(kernel, actor, other, AMMO_ID, 30u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 1u);
    destroy_kernel(kernel, world);
}

TEST(weapon_max_distance_definition_query_and_failures_are_atomic) {
    const f32 configured_values[2] = {0.0f, 5.0f};
    const f32 invalid_values[3] = {-1.0f, NAN, INFINITY};
    for (u32 mode = 0u; mode < 2u; ++mode) {
        World *world = make_world();
        BreakKernel *kernel = make_kernel(world, 1);
        ASSERT_NOT_NULL(kernel);
        BreakKernelItemDesc ammo = {AMMO_ID, 30u};
        ASSERT_EQ(break_kernel_item_define(kernel, &ammo), BREAK_KERNEL_OK);
        BreakKernelWeaponDesc desc;
        memset(&desc, 0, sizeof(desc));
        desc.weapon_id = WEAPON_ID;
        desc.ammo_item_id = AMMO_ID;
        desc.damage = 7u;
        desc.magazine_capacity = 2u;
        desc.fire_interval_ticks = 2u;
        desc.reload_ticks = 3u;
        desc.max_distance = configured_values[mode];
        ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_OK);
        Entity actor = spawn_pawn(kernel);
        ASSERT_TRUE(entity_valid(actor));
        f32 max_distance = 77.0f;
        ASSERT_EQ(break_kernel_weapon_max_distance(kernel, actor, &max_distance),
                  BREAK_KERNEL_REJECTED);
        ASSERT_FLOAT_EQ(max_distance, 77.0f, 0.0f);
        ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
        ASSERT_EQ(break_kernel_weapon_max_distance(kernel, actor, &max_distance),
                  BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(max_distance, configured_values[mode], 0.0f);

        const BreakKernelWeaponDesc registered = kernel->weapons[WEAPON_ID];
        for (u32 invalid = 0u; invalid < 3u; ++invalid) {
            BreakKernelWeaponDesc bad = desc;
            bad.weapon_id = 2u;
            bad.max_distance = invalid_values[invalid];
            ASSERT_EQ(break_kernel_weapon_define(kernel, &bad), BREAK_KERNEL_INVALID);
            ASSERT_EQ(kernel->weapons[2].weapon_id, 0u);
            ASSERT_TRUE(memcmp(&kernel->weapons[WEAPON_ID], &registered,
                               sizeof(registered)) == 0);
            max_distance = 88.0f;
            ASSERT_EQ(break_kernel_weapon_max_distance(kernel, actor, &max_distance),
                      BREAK_KERNEL_OK);
            ASSERT_FLOAT_EQ(max_distance, configured_values[mode], 0.0f);
        }

        max_distance = 99.0f;
        ASSERT_EQ(break_kernel_weapon_max_distance(NULL, actor, &max_distance),
                  BREAK_KERNEL_INVALID);
        ASSERT_FLOAT_EQ(max_distance, 99.0f, 0.0f);
        ASSERT_EQ(break_kernel_weapon_max_distance(kernel, actor, NULL),
                  BREAK_KERNEL_INVALID);
        ASSERT_FLOAT_EQ(max_distance, 99.0f, 0.0f);
        Entity stale = actor;
        stale.generation++;
        ASSERT_EQ(break_kernel_weapon_max_distance(kernel, stale, &max_distance),
                  BREAK_KERNEL_STALE);
        ASSERT_FLOAT_EQ(max_distance, 99.0f, 0.0f);
        destroy_kernel(kernel, world);
    }
}

TEST(definition_and_equipment_validate_descriptors_and_state) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 1);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    BreakKernelWeaponDesc desc = {WEAPON_ID, AMMO_ID, 7u, 2u, 2u, 3u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_STALE);
    BreakKernelItemDesc ammo = {AMMO_ID, 30u};
    ASSERT_EQ(break_kernel_item_define(kernel, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_define(kernel, NULL), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_define(NULL, &desc), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_REJECTED);

    desc.weapon_id = 0;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    desc.weapon_id = 65;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    desc.weapon_id = 2;
    desc.ammo_item_id = 0;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    desc.ammo_item_id = 65;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    desc.ammo_item_id = 2;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_STALE);
    desc.ammo_item_id = AMMO_ID;
    desc.damage = 0;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    desc.damage = 10001u;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    desc.damage = 7;
    desc.magazine_capacity = 0;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    desc.magazine_capacity = 1001u;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    desc.magazine_capacity = 2;
    desc.reload_ticks = 0;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    desc.reload_ticks = 3;
    desc.weapon_id = 64;
    desc.damage = 10000u;
    desc.magazine_capacity = 1000u;
    desc.fire_interval_ticks = UINT32_MAX;
    desc.reload_ticks = 1;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_OK);

    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, 0), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, 2), BREAK_KERNEL_STALE);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_REJECTED);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, 64u), BREAK_KERNEL_REJECTED);
    u32 equipped_slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(equipped_slot, UINT32_MAX);
    ASSERT_EQ(kernel->actors[equipped_slot].weapon_id, WEAPON_ID);
    ASSERT_EQ(kernel->actors[equipped_slot].magazine, 0u);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_REJECTED);
    u32 magazine = 0;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);
    destroy_kernel(kernel, world);
}

TEST(projectile_damage_drop_definition_validation) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 1);
    ASSERT_NOT_NULL(kernel);
    BreakKernelItemDesc ammo = {AMMO_ID, 30u};
    ASSERT_EQ(break_kernel_item_define(kernel, &ammo), BREAK_KERNEL_OK);
    BreakKernelWeaponDesc desc = {WEAPON_ID, AMMO_ID, 7u, 2u, 2u, 3u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    desc.damage_drop_per_meter = -1.0f;
    desc.damage_drop_min_distance = -4.0f;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(kernel->weapons[WEAPON_ID].damage_drop_per_meter, -1.0f, 0.0f);
    ASSERT_FLOAT_EQ(kernel->weapons[WEAPON_ID].damage_drop_min_distance, -4.0f, 0.0f);

    desc.weapon_id = 2u;
    desc.damage_drop_per_meter = -1.0f;
    desc.damage_drop_min_distance = -4.0f;
    desc.damage_drop_per_meter = NAN;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    ASSERT_EQ(kernel->weapons[2].weapon_id, 0u);

    desc.damage_drop_per_meter = -1.0f;
    desc.damage_drop_min_distance = -4.0f;
    desc.damage_drop_per_meter = INFINITY;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    ASSERT_EQ(kernel->weapons[2].weapon_id, 0u);

    desc.damage_drop_per_meter = -1.0f;
    desc.damage_drop_min_distance = -4.0f;
    desc.damage_drop_min_distance = NAN;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    ASSERT_EQ(kernel->weapons[2].weapon_id, 0u);

    desc.damage_drop_per_meter = -1.0f;
    desc.damage_drop_min_distance = -4.0f;
    desc.damage_drop_min_distance = INFINITY;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    ASSERT_EQ(kernel->weapons[2].weapon_id, 0u);

    desc.damage_drop_per_meter = -1.0f;
    desc.damage_drop_min_distance = -4.0f;
    desc.damage_drop_min_distance = 1e30f;
    ASSERT_EQ(break_kernel_weapon_define(kernel, &desc), BREAK_KERNEL_INVALID);
    ASSERT_EQ(kernel->weapons[2].weapon_id, 0u);
    destroy_kernel(kernel, world);
}

TEST(stale_handles_and_invalid_arguments_leave_weapon_state_unchanged) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 1);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 2u));
    Entity stale = actor;
    stale.generation++;
    BreakKernelFireIntent fire = sentinel_intent();
    BreakKernelFireIntent before = fire;
    u32 magazine = 99u;
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);

    ASSERT_EQ(break_kernel_weapon_equip(kernel, stale, WEAPON_ID), BREAK_KERNEL_STALE);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, stale), BREAK_KERNEL_STALE);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, stale), BREAK_KERNEL_STALE);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, stale, 1u), BREAK_KERNEL_STALE);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, stale, &fire), BREAK_KERNEL_STALE);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, stale, &magazine), BREAK_KERNEL_STALE);
    ASSERT_EQ(magazine, 99u);
    ASSERT_EQ(break_kernel_weapon_equip(NULL, actor, WEAPON_ID), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_unequip(NULL, actor), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_begin_reload(NULL, actor), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, NULL), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, NULL), BREAK_KERNEL_INVALID);
    ASSERT_EQ(kernel->actors[slot].weapon_id, WEAPON_ID);
    ASSERT_EQ(kernel->actors[slot].magazine, 2u);
    ASSERT_EQ(kernel->actors[slot].now_tick, 3u);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, 0u);
    ASSERT_EQ(kernel->actors[slot].reload_finish_tick, 0u);
    ASSERT_FALSE(kernel->actors[slot].reloading);
    ASSERT_EQ(kernel->fire_sequence, 0u);
    ASSERT_EQ(break_kernel_weapon_tick(NULL, actor, 1u), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_weapon_fire(NULL, actor, &fire), BREAK_KERNEL_INVALID);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    ASSERT_EQ(break_kernel_weapon_ammo(NULL, actor, &magazine), BREAK_KERNEL_INVALID);
    ASSERT_EQ(magazine, 99u);

    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 0), BREAK_KERNEL_INVALID);
    ASSERT_EQ(kernel->actors[slot].now_tick, 3u);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(fire.sequence, 1u);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 1u);
    destroy_kernel(kernel, world);
}

typedef struct {
    BreakKernel *kernel;
    Entity actor;
    Entity equip_actor;
    Entity reload_actor;
    BreakKernelWeaponDesc desc;
    BreakKernelError errors[8];
    BreakKernelFireIntent fire;
    u32 magazine;
    f32 max_distance;
    BreakKernelError spread_error;
    bool spread_updated;
} ThreadProbe;

static PLATFORM_THREAD_RET weapon_calls_off_thread(PLATFORM_THREAD_ARG arg) {
    ThreadProbe *probe = (ThreadProbe *)arg;
    probe->errors[0] = break_kernel_weapon_define(probe->kernel, &probe->desc);
    probe->errors[1] = break_kernel_weapon_equip(probe->kernel, probe->equip_actor, WEAPON_ID);
    probe->errors[2] = break_kernel_weapon_unequip(probe->kernel, probe->actor);
    probe->errors[3] = break_kernel_weapon_begin_reload(probe->kernel, probe->reload_actor);
    probe->errors[4] = break_kernel_weapon_tick(probe->kernel, probe->actor, 1u);
    probe->errors[5] = break_kernel_weapon_fire(probe->kernel, probe->actor, &probe->fire);
    probe->errors[6] = break_kernel_weapon_ammo(probe->kernel, probe->actor, &probe->magazine);
    probe->errors[7] = break_kernel_weapon_max_distance(probe->kernel, probe->actor,
                                                        &probe->max_distance);
    probe->spread_updated = true;
    probe->spread_error = break_kernel_weapon_spread_update_if_required(
        probe->kernel, probe->reload_actor, 0.1f, &probe->spread_updated);
    return PLATFORM_THREAD_RETURN;
}

TEST(all_public_calls_reject_non_owner_without_mutating_state) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 3);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    Entity equip_actor = spawn_pawn(kernel);
    Entity reload_actor = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(entity_valid(equip_actor));
    ASSERT_TRUE(entity_valid(reload_actor));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 2u));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, reload_actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, reload_actor, 2u));
    BreakKernelFireIntent setup_fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, reload_actor, &setup_fire), BREAK_KERNEL_OK);
    ASSERT_EQ(setup_fire.sequence, 1u);
    ASSERT_EQ(break_kernel_inventory_add(kernel, reload_actor, AMMO_ID, 5u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, reload_actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_transfer(kernel, reload_actor, actor, AMMO_ID, 5u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, reload_actor, 3u), BREAK_KERNEL_OVERLOAD);
    ASSERT_EQ(break_kernel_inventory_add(kernel, reload_actor, AMMO_ID, 5u), BREAK_KERNEL_OK);
    u32 setup_reload_slot = break_kernel_actor_slot(kernel, reload_actor);
    ASSERT_NEQ(setup_reload_slot, UINT32_MAX);
    kernel->actors[setup_reload_slot].now_tick = 6u;
    ThreadProbe probe = {0};
    probe.kernel = kernel;
    probe.actor = actor;
    probe.equip_actor = equip_actor;
    probe.reload_actor = reload_actor;
    probe.desc.weapon_id = 2;
    probe.desc.ammo_item_id = AMMO_ID;
    probe.desc.damage = 9;
    probe.desc.magazine_capacity = 3;
    probe.desc.fire_interval_ticks = 1;
    probe.desc.reload_ticks = 1;
    probe.fire = sentinel_intent();
    BreakKernelFireIntent before = probe.fire;
    probe.magazine = 99u;
    probe.max_distance = 88.0f;
    PlatformThread thread;
    BreakKernelActor pending_before = kernel->actors[break_kernel_actor_slot(kernel, reload_actor)];
    ASSERT_TRUE(platform_thread_create(&thread, weapon_calls_off_thread, &probe));
    platform_thread_join(thread);
    for (u32 i = 0; i < 8; i++) {
        ASSERT_EQ(probe.errors[i], BREAK_KERNEL_REJECTED);
    }
    ASSERT_EQ(probe.spread_error, BREAK_KERNEL_REJECTED);
    ASSERT_FALSE(probe.spread_updated);
    ASSERT_TRUE(memcmp(&pending_before,
                       &kernel->actors[break_kernel_actor_slot(kernel, reload_actor)],
                       sizeof(pending_before)) == 0);
    ASSERT_TRUE(memcmp(&probe.fire, &before, sizeof(probe.fire)) == 0);
    ASSERT_EQ(probe.magazine, 99u);
    ASSERT_FLOAT_EQ(probe.max_distance, 88.0f, 0.0f);
    u32 magazine = 77u;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, equip_actor, &magazine), BREAK_KERNEL_REJECTED);
    ASSERT_EQ(magazine, 77u);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, equip_actor, WEAPON_ID), BREAK_KERNEL_OK);
    u32 reload_slot = break_kernel_actor_slot(kernel, reload_actor);
    ASSERT_NEQ(reload_slot, UINT32_MAX);
    ASSERT_EQ(kernel->actors[reload_slot].magazine, 1u);
    ASSERT_EQ(kernel->actors[reload_slot].now_tick, 6u);
    ASSERT_EQ(kernel->actors[reload_slot].reload_finish_tick, 6u);
    ASSERT_TRUE(kernel->actors[reload_slot].reloading);
    u32 reserve = 0;
    ASSERT_EQ(break_kernel_inventory_count(kernel, reload_actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 5u);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, reload_actor), BREAK_KERNEL_OK);
    ASSERT_EQ(kernel->actors[reload_slot].magazine, 2u);
    ASSERT_EQ(break_kernel_inventory_count(kernel, reload_actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 4u);
    ASSERT_EQ(break_kernel_weapon_define(kernel, &probe.desc), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 2u);
    BreakKernelFireIntent fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(fire.sequence, 2u);
    destroy_kernel(kernel, world);
}

TEST(tick_cooldown_reload_and_sequence_overflow_are_atomic) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 1);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 2u));
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    BreakKernelActor *state = &kernel->actors[slot];
    BreakKernelFireIntent fire = sentinel_intent();
    BreakKernelFireIntent before = fire;

    state->now_tick = UINT32_MAX;
    state->next_fire_tick = UINT32_MAX;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OVERLOAD);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    ASSERT_EQ(state->weapon_id, WEAPON_ID);
    ASSERT_EQ(state->now_tick, UINT32_MAX);
    ASSERT_EQ(state->next_fire_tick, UINT32_MAX);
    ASSERT_EQ(state->reload_finish_tick, 0u);
    ASSERT_FALSE(state->reloading);
    ASSERT_EQ(state->magazine, 2u);
    ASSERT_EQ(kernel->fire_sequence, 0u);

    state->now_tick = 0;
    state->next_fire_tick = 0;
    kernel->fire_sequence = UINT64_MAX;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OVERLOAD);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    ASSERT_EQ(state->weapon_id, WEAPON_ID);
    ASSERT_EQ(state->now_tick, 0u);
    ASSERT_EQ(state->next_fire_tick, 0u);
    ASSERT_EQ(state->reload_finish_tick, 0u);
    ASSERT_FALSE(state->reloading);
    ASSERT_EQ(state->magazine, 2u);
    ASSERT_EQ(kernel->fire_sequence, UINT64_MAX);

    kernel->fire_sequence = 0;
    state->now_tick = UINT32_MAX;
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OVERLOAD);
    ASSERT_EQ(state->weapon_id, WEAPON_ID);
    ASSERT_EQ(state->now_tick, UINT32_MAX);
    ASSERT_EQ(state->next_fire_tick, 0u);
    ASSERT_EQ(state->reload_finish_tick, 0u);
    ASSERT_FALSE(state->reloading);
    ASSERT_EQ(state->magazine, 2u);
    ASSERT_EQ(kernel->fire_sequence, 0u);
    state->now_tick = 0;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(fire.sequence, 1u);
    ASSERT_EQ(break_kernel_inventory_add(kernel, actor, AMMO_ID, 5u), BREAK_KERNEL_OK);
    state->now_tick = UINT32_MAX - 1u;
    state->next_fire_tick = 0;
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_OVERLOAD);
    ASSERT_EQ(state->weapon_id, WEAPON_ID);
    ASSERT_EQ(state->now_tick, UINT32_MAX - 1u);
    ASSERT_EQ(state->next_fire_tick, 0u);
    ASSERT_EQ(state->reload_finish_tick, 0u);
    ASSERT_FALSE(state->reloading);
    ASSERT_EQ(state->magazine, 1u);
    ASSERT_EQ(kernel->fire_sequence, 1u);
    u32 reserve = 0;
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 5u);
    destroy_kernel(kernel, world);
}

TEST(failed_reload_near_max_tick_rolls_back_and_can_retry) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 2);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    Entity other = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(entity_valid(other));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 3u));
    BreakKernelFireIntent fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    BreakKernelActor *state = &kernel->actors[slot];
    state->now_tick = UINT32_MAX - 3u;
    state->next_fire_tick = 0;
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(state->reload_finish_tick, UINT32_MAX);
    ASSERT_EQ(break_kernel_inventory_transfer(kernel, actor, other, AMMO_ID, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 3u), BREAK_KERNEL_OVERLOAD);
    ASSERT_EQ(state->weapon_id, WEAPON_ID);
    ASSERT_EQ(state->magazine, 1u);
    ASSERT_EQ(state->now_tick, UINT32_MAX - 3u);
    ASSERT_EQ(state->next_fire_tick, 0u);
    ASSERT_EQ(state->reload_finish_tick, UINT32_MAX);
    ASSERT_TRUE(state->reloading);
    ASSERT_EQ(kernel->fire_sequence, 1u);
    u32 reserve = 99u;
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 0u);

    ASSERT_EQ(break_kernel_inventory_add(kernel, actor, AMMO_ID, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 3u), BREAK_KERNEL_OK);
    ASSERT_EQ(state->weapon_id, WEAPON_ID);
    ASSERT_EQ(state->now_tick, UINT32_MAX);
    ASSERT_EQ(state->next_fire_tick, 0u);
    ASSERT_FALSE(state->reloading);
    ASSERT_EQ(state->reload_finish_tick, 0u);
    ASSERT_EQ(state->magazine, 2u);
    ASSERT_EQ(kernel->fire_sequence, 1u);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 0u);
    destroy_kernel(kernel, world);
}

TEST(despawn_clears_weapon_state_and_generation_reuse_starts_clean) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 1);
    ASSERT_NOT_NULL(kernel);
    Entity old = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(old));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, old, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, old, 2u));
    BreakKernelFireIntent fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, old, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(fire.sequence, 1u);
    ASSERT_EQ(break_kernel_inventory_add(kernel, old, AMMO_ID, 5u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, old), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_despawn(kernel, old), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, old, &fire), BREAK_KERNEL_STALE);

    Entity replacement = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(replacement));
    ASSERT_EQ(replacement.index, old.index);
    ASSERT_NEQ(replacement.generation, old.generation);
    u32 magazine = 99u;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, replacement, &magazine), BREAK_KERNEL_REJECTED);
    ASSERT_EQ(magazine, 99u);
    u32 reserve = 99u;
    ASSERT_EQ(break_kernel_inventory_count(kernel, replacement, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 0u);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, replacement, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, replacement, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);
    ASSERT_TRUE(load_standard_weapon(kernel, replacement, 2u));
    ASSERT_EQ(break_kernel_weapon_fire(kernel, replacement, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(fire.sequence, 2u);
    ASSERT_EQ(fire.shooter.generation, replacement.generation);
    destroy_kernel(kernel, world);
}

TEST(equip_cycles_conserve_ammo_and_start_empty) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 1);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OK);
    u32 reserve = 99u;
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 0u);

    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    u32 magazine = 99u;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);
    ASSERT_EQ(break_kernel_inventory_add(kernel, actor, AMMO_ID, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 3u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 2u);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 0u);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 2u);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 2u);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 3u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 2u);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 0u);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 2u);
    destroy_kernel(kernel, world);
}

TEST(reequip_preserves_actor_fire_cooldown) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 1);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    kernel->actors[slot].magazine = 2u;
    BreakKernelFireIntent fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(fire.sequence, 1u);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, 2u);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    kernel->actors[slot].magazine = 1u;

    fire = sentinel_intent();
    BreakKernelFireIntent before = fire;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    ASSERT_EQ(kernel->actors[slot].magazine, 1u);
    ASSERT_EQ(kernel->actors[slot].now_tick, 0u);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, 2u);
    ASSERT_EQ(kernel->fire_sequence, 1u);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_OK);
    ASSERT_EQ(fire.sequence, 2u);
    destroy_kernel(kernel, world);
}

TEST(reequip_cancels_reload_without_granting_magazine) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 1);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    kernel->actors[slot].magazine = 0u;
    ASSERT_EQ(break_kernel_inventory_add(kernel, actor, AMMO_ID, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_TRUE(kernel->actors[slot].reloading);
    ASSERT_EQ(break_kernel_weapon_unequip(kernel, actor), BREAK_KERNEL_OK);
    u32 reserve = 99u;
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 2u);

    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    u32 magazine = 99u;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 2u);
    ASSERT_FALSE(kernel->actors[slot].reloading);
    ASSERT_EQ(kernel->actors[slot].reload_finish_tick, 0u);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);
    ASSERT_EQ(break_kernel_weapon_begin_reload(kernel, actor), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 0u);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 2u);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 0u);
    destroy_kernel(kernel, world);
}

TEST(weapon_tick_reload_failure_rolls_back_all_state_and_inventory) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 1);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    ASSERT_TRUE(entity_valid(actor));
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    u32 slot = break_kernel_actor_slot(kernel, actor);
    ASSERT_NEQ(slot, UINT32_MAX);
    kernel->actors[slot].magazine = 0u;
    kernel->actors[slot].now_tick = 7u;
    kernel->actors[slot].next_fire_tick = 9u;
    kernel->actors[slot].reload_finish_tick = 10u;
    kernel->actors[slot].reloading = true;
    kernel->fire_sequence = 4u;
    ASSERT_EQ(break_kernel_inventory_add(kernel, actor, AMMO_ID, 1u), BREAK_KERNEL_OK);

    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 4u), BREAK_KERNEL_OVERLOAD);
    ASSERT_EQ(kernel->actors[slot].weapon_id, WEAPON_ID);
    ASSERT_EQ(kernel->actors[slot].magazine, 0u);
    ASSERT_EQ(kernel->actors[slot].now_tick, 7u);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, 9u);
    ASSERT_EQ(kernel->actors[slot].reload_finish_tick, 10u);
    ASSERT_TRUE(kernel->actors[slot].reloading);
    ASSERT_EQ(kernel->fire_sequence, 4u);
    u32 reserve = 0;
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 1u);

    ASSERT_EQ(break_kernel_inventory_add(kernel, actor, AMMO_ID, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 4u), BREAK_KERNEL_OK);
    ASSERT_EQ(kernel->actors[slot].magazine, 2u);
    ASSERT_EQ(kernel->actors[slot].now_tick, 11u);
    ASSERT_EQ(kernel->actors[slot].next_fire_tick, 9u);
    ASSERT_EQ(kernel->actors[slot].reload_finish_tick, 0u);
    ASSERT_FALSE(kernel->actors[slot].reloading);
    ASSERT_EQ(kernel->fire_sequence, 4u);
    ASSERT_EQ(break_kernel_inventory_count(kernel, actor, AMMO_ID, &reserve), BREAK_KERNEL_OK);
    ASSERT_EQ(reserve, 0u);
    destroy_kernel(kernel, world);
}

TEST(dead_actor_cannot_fire_or_consume_ammo) {
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 2);
    ASSERT_NOT_NULL(kernel);
    Entity actor = spawn_pawn(kernel);
    Entity other = spawn_pawn(kernel);
    ASSERT_TRUE(define_standard_weapon(kernel));
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 2u));
    BreakKernelDamage lethal = {other, actor, WEAPON_ID, 100u};
    BreakKernelDamageResult damage;
    ASSERT_EQ(break_kernel_combat_apply_damage(kernel, &lethal, &damage), BREAK_KERNEL_OK);
    BreakKernelFireIntent before = sentinel_intent();
    BreakKernelFireIntent fire = before;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &fire), BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&fire, &before, sizeof(fire)) == 0);
    u32 magazine = 0u;
    ASSERT_EQ(break_kernel_weapon_ammo(kernel, actor, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 2u);
    ASSERT_EQ(kernel->fire_sequence, 0u);
    destroy_kernel(kernel, world);
}

TEST(weapon_spread_extreme_finite_velocities_use_wide_intermediates) {
    for (u32 mode = 0u; mode < 4u; ++mode) {
        World *world = make_world();
        BreakKernel *kernel = make_kernel(world, 4u);
        ASSERT_NOT_NULL(kernel);
        BreakKernelItemDesc ammo = {AMMO_ID, 30u};
        ASSERT_EQ(break_kernel_item_define(kernel, &ammo), BREAK_KERNEL_OK);
        BreakKernelWeaponDesc weapon = full_spread_desc();
        weapon.spread_speed_m = mode == 0u ? 1e-30f : (mode == 2u ? 1e30f : 0.0f);
        weapon.spread_rotation_m = mode == 1u ? 1e-30f : (mode == 3u ? 3e22f : 0.0f);
        if (mode >= 2u) {
            weapon.spread_min = 0.0f;
            weapon.spread_max = 0.0f;
        }
        ASSERT_EQ(break_kernel_weapon_define(kernel, &weapon), BREAK_KERNEL_OK);
        Entity actor = spawn_pawn(kernel);
        ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
        BreakKernelSpreadInput input;
        memset(&input, 0, sizeof(input));
        const bool linear = (mode & 1u) == 0u;
        const f32 magnitude = mode < 2u ? 1e30f : 3e-23f;
        if (linear) input.velocity = vec3(magnitude, 0.0f, 0.0f);
        else input.angular_velocity = vec3(magnitude, 0.0f, 0.0f);
        const Vec3 velocity = linear ? input.velocity : input.angular_velocity;
        const f32 multiplier = linear ? weapon.spread_speed_m : weapon.spread_rotation_m;
        const f64 x = velocity.e[0], y = velocity.e[1], z = velocity.e[2];
        const f64 base = mode < 2u ? 1.5 : 0.0;
        const f32 expected = (f32)(base + sqrt(x * x + y * y + z * z) * (f64)multiplier);
        f32 spread = -1.0f;
        ASSERT_EQ(break_kernel_weapon_spread_full(kernel, actor, &input, &spread),
                  BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(spread, expected, 0.0f);
        destroy_kernel(kernel, world);
    }
}

TEST_MAIN_BEGIN()
    RUN_TEST(weapon_spread_extreme_finite_velocities_use_wide_intermediates);
    RUN_TEST(dead_actor_cannot_fire_or_consume_ammo);
    RUN_TEST(fire_cooldown_reload_and_intent_follow_authoritative_state);
    RUN_TEST(reload_without_reserve_rejects_and_failed_deduction_can_retry);
    RUN_TEST(fire_rejects_during_reload_with_round_and_expired_cooldown);
    RUN_TEST(fire_with_unknown_equipped_weapon_is_stale_and_atomic);
    RUN_TEST(inventory_clear_drops_reserves_and_the_equipped_weapon);
    RUN_TEST(unequip_returns_magazine_atomically_and_rolls_back_capacity_failure);
    RUN_TEST(unequip_capacity_failure_preserves_reload_and_cooldown);
    RUN_TEST(weapon_max_distance_definition_query_and_failures_are_atomic);
    RUN_TEST(definition_and_equipment_validate_descriptors_and_state);
    RUN_TEST(projectile_damage_drop_definition_validation);
    RUN_TEST(stale_handles_and_invalid_arguments_leave_weapon_state_unchanged);
    RUN_TEST(all_public_calls_reject_non_owner_without_mutating_state);
    RUN_TEST(tick_cooldown_reload_and_sequence_overflow_are_atomic);
    RUN_TEST(failed_reload_near_max_tick_rolls_back_and_can_retry);
    RUN_TEST(weapon_tick_reload_failure_rolls_back_all_state_and_inventory);
    RUN_TEST(equip_cycles_conserve_ammo_and_start_empty);
    RUN_TEST(reequip_preserves_actor_fire_cooldown);
    RUN_TEST(reequip_cancels_reload_without_granting_magazine);
    RUN_TEST(despawn_clears_weapon_state_and_generation_reuse_starts_clean);
    RUN_TEST(weapon_spread_follows_attack_decay_and_clamp);
    RUN_TEST(weapon_spread_updates_only_when_fire_mode_requires_it);
    RUN_TEST(weapon_spread_schedule_batches_and_defers_same_tick_shots);
    RUN_TEST(weapon_spread_schedule_runs_once_at_max_tick);
    RUN_TEST(weapon_spread_schedule_rejections_preserve_pending_and_history);
    RUN_TEST(weapon_spread_attack_zero_and_inverted_clamp);
    RUN_TEST(weapon_spread_in_air_scales_by_jump_multiplier);
    RUN_TEST(weapon_spread_full_matches_reference_get_spread);
    RUN_TEST(weapon_spread_nonpositive_recoil_max_resets_to_minimum);
    RUN_TEST(weapon_spread_definition_and_argument_validation);
    RUN_TEST(apply_spread_matches_reference_rotation);
TEST_MAIN_END()
