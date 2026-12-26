#include "test_framework.h"
#include <kernel/break_kernel_internal.h>
#include <kernel/break_kernel_combat.h>

typedef struct {
    World *world;
    BreakKernel *kernel;
    Entity shooter;
    Entity target;
} CombatFixture;

static Entity spawn_actor(BreakKernel *kernel) {
    ComponentType component = BREAK_KERNEL_POSITION_COMPONENT;
    BreakKernelClassDesc desc = {"pawn", &component, 1u, NULL};
    u32 class_id = 0u;
    Entity entity = ENTITY_NULL;
    BreakKernelError registered = break_kernel_register_class(kernel, &desc, &class_id);
    if (registered == BREAK_KERNEL_REJECTED) {
        class_id = 1u;
    } else if (registered != BREAK_KERNEL_OK) {
        return ENTITY_NULL;
    }
    BreakKernelSpawn spawn;
    memset(&spawn, 0, sizeof(spawn));
    spawn.class_id = class_id;
    if (break_kernel_spawn(kernel, &spawn, &entity) != BREAK_KERNEL_OK) {
        return ENTITY_NULL;
    }
    return entity;
}

static bool fixture_init(CombatFixture *fixture) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->world = world_create();
    if (!fixture->world) return false;
    world_register_component(fixture->world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    fixture->kernel = break_kernel_create(fixture->world, NULL);
    if (!fixture->kernel) return false;
    fixture->shooter = spawn_actor(fixture->kernel);
    fixture->target = spawn_actor(fixture->kernel);
    return entity_valid(fixture->shooter) && entity_valid(fixture->target);
}

static void fixture_destroy(CombatFixture *fixture) {
    break_kernel_destroy(fixture->kernel);
    world_destroy(fixture->world);
}

static bool equip_fixture_shooter(CombatFixture *fixture) {
    BreakKernelItemDesc ammo = {1u, 1000u};
    BreakKernelWeaponDesc weapon = {1u, 1u, 7u, 32u, 0u, 1u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    return break_kernel_item_define(fixture->kernel, &ammo) == BREAK_KERNEL_OK &&
           break_kernel_weapon_define(fixture->kernel, &weapon) == BREAK_KERNEL_OK &&
           break_kernel_weapon_equip(fixture->kernel, fixture->shooter, 1u) == BREAK_KERNEL_OK &&
           break_kernel_inventory_add(fixture->kernel, fixture->shooter, 1u, 32u) == BREAK_KERNEL_OK &&
           break_kernel_weapon_begin_reload(fixture->kernel, fixture->shooter) == BREAK_KERNEL_OK &&
           break_kernel_weapon_tick(fixture->kernel, fixture->shooter, 1u) == BREAK_KERNEL_OK;
}

typedef enum {
    FAKE_HIT,
    FAKE_MISS,
    FAKE_FAIL
} FakeHitMode;

typedef struct {
    FakeHitMode mode;
    Entity target;
    u32 calls;
    u64 last_view_tick;
    f32 last_max_distance;
} FakeHitProvider;

static BreakKernelError fake_raycast(void *user, Entity shooter, Vec3 origin,
                                     Vec3 direction, f32 max_distance, u64 view_tick,
                                     BreakKernelCombatHit *out_hit) {
    FakeHitProvider *provider = (FakeHitProvider *)user;
    (void)shooter;
    (void)origin;
    (void)direction;
    provider->calls++;
    provider->last_view_tick = view_tick;
    provider->last_max_distance = max_distance;
    if (provider->mode == FAKE_FAIL) return BREAK_KERNEL_FAILED;
    memset(out_hit, 0, sizeof(*out_hit));
    if (provider->mode == FAKE_HIT) {
        out_hit->target = provider->target;
        out_hit->point = vec3(1.0f, 2.0f, 3.0f);
        out_hit->distance = 4.0f;
    }
    return BREAK_KERNEL_OK;
}

TEST(actor_starts_at_the_reference_health_and_damage_is_transactional) {
    CombatFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    i32 health = -1;
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.target, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, BREAK_KERNEL_DEFAULT_HEALTH);

    BreakKernelDamage hit = {fixture.shooter, fixture.target, 1u, 7u};
    BreakKernelDamageResult result;
    memset(&result, 0, sizeof(result));
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &hit, &result), BREAK_KERNEL_OK);
    ASSERT_EQ(result.previous_health, 100);
    ASSERT_EQ(result.health, 93);
    ASSERT_EQ(result.target.index, fixture.target.index);
    ASSERT_EQ(result.target.generation, fixture.target.generation);
    ASSERT_EQ(result.weapon_id, 1u);
    ASSERT_EQ(result.transaction, 1u);
    ASSERT_FALSE(result.died);
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.target, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 93);
    fixture_destroy(&fixture);
}

TEST(lethal_damage_stops_the_target_and_repeated_damage_does_not_rekill) {
    CombatFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    BreakKernelDamage hit = {fixture.shooter, fixture.target, 1u, 100u};
    BreakKernelDamageResult result;
    memset(&result, 0, sizeof(result));
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &hit, &result), BREAK_KERNEL_OK);
    ASSERT_EQ(result.previous_health, 100);
    ASSERT_EQ(result.health, 0);
    ASSERT_TRUE(result.died);
    u64 transaction = result.transaction;

    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &hit, &result), BREAK_KERNEL_OK);
    ASSERT_EQ(result.previous_health, 0);
    ASSERT_EQ(result.health, 0);
    ASSERT_FALSE(result.died);
    ASSERT_EQ(result.transaction, transaction);
    fixture_destroy(&fixture);
}

TEST(fire_hit_consumes_ammo_and_applies_damage_once) {
    CombatFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(equip_fixture_shooter(&fixture));
    FakeHitProvider fake = {FAKE_HIT, fixture.target, 0u, 0u, 0.0f};
    BreakKernelCombatHitProvider provider = {&fake, fake_raycast};
    BreakKernelCombatShot shot;
    memset(&shot, 0, sizeof(shot));
    ASSERT_EQ(break_kernel_combat_fire(fixture.kernel, fixture.shooter,
                                       vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f),
                                       100.0f, 9u, &provider, &shot), BREAK_KERNEL_OK);
    ASSERT_TRUE(shot.has_hit);
    ASSERT_EQ(shot.hit_error, BREAK_KERNEL_OK);
    ASSERT_EQ(shot.hit.target.index, fixture.target.index);
    ASSERT_EQ(shot.fire.sequence, 1u);
    ASSERT_EQ(shot.damage.health, 93);
    ASSERT_EQ(shot.damage.transaction, 1u);
    ASSERT_EQ(fake.calls, 1u);
    ASSERT_EQ(fake.last_view_tick, 9u);
    u32 magazine = 0u;
    ASSERT_EQ(break_kernel_weapon_ammo(fixture.kernel, fixture.shooter, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 31u);
    fixture_destroy(&fixture);
}

TEST(fire_clamps_only_to_authoritative_weapon_range) {
    const struct {
        f32 configured;
        f32 request;
        f32 expected;
    } cases[3] = {
        {5.0f, 100.0f, 5.0f},
        {5.0f, 2.0f, 2.0f},
        {0.0f, 100.0f, 100.0f}
    };
    for (u32 i = 0u; i < 3u; ++i) {
        CombatFixture fixture;
        ASSERT_TRUE(fixture_init(&fixture));
        ASSERT_TRUE(equip_fixture_shooter(&fixture));
        fixture.kernel->weapons[1].max_distance = cases[i].configured;
        FakeHitProvider fake = {FAKE_HIT, fixture.target, 0u, 0u, -1.0f};
        BreakKernelCombatHitProvider provider = {&fake, fake_raycast};
        BreakKernelCombatShot shot;
        memset(&shot, 0, sizeof(shot));
        ASSERT_EQ(break_kernel_combat_fire(fixture.kernel, fixture.shooter,
                                           vec3(0.0f, 0.0f, 0.0f),
                                           vec3(0.0f, 0.0f, 1.0f), cases[i].request,
                                           9u, &provider, &shot), BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(fake.last_max_distance, cases[i].expected, 0.0f);
        ASSERT_TRUE(shot.has_hit);
        ASSERT_EQ(shot.hit_error, BREAK_KERNEL_OK);
        ASSERT_EQ(shot.hit.target.index, fixture.target.index);
        ASSERT_EQ(shot.fire.sequence, 1u);
        ASSERT_EQ(shot.damage.health, 93);
        ASSERT_EQ(shot.damage.transaction, 1u);
        ASSERT_EQ(fake.calls, 1u);
        ASSERT_EQ(fake.last_view_tick, 9u);
        u32 magazine = 0u;
        ASSERT_EQ(break_kernel_weapon_ammo(fixture.kernel, fixture.shooter, &magazine),
                  BREAK_KERNEL_OK);
        ASSERT_EQ(magazine, 31u);
        fixture_destroy(&fixture);
    }
}

TEST(fire_miss_consumes_ammo_without_changing_health) {
    CombatFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(equip_fixture_shooter(&fixture));
    FakeHitProvider fake = {FAKE_MISS, fixture.target, 0u, 0u, 0.0f};
    BreakKernelCombatHitProvider provider = {&fake, fake_raycast};
    BreakKernelCombatShot shot;
    memset(&shot, 0, sizeof(shot));
    ASSERT_EQ(break_kernel_combat_fire(fixture.kernel, fixture.shooter,
                                       vec3(0.0f, 0.0f, 0.0f), vec3(1.0f, 0.0f, 0.0f),
                                       100.0f, 3u, &provider, &shot), BREAK_KERNEL_OK);
    ASSERT_FALSE(shot.has_hit);
    ASSERT_EQ(shot.hit_error, BREAK_KERNEL_OK);
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.target, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 100);
    u32 magazine = 0u;
    ASSERT_EQ(break_kernel_weapon_ammo(fixture.kernel, fixture.shooter, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 31u);
    fixture_destroy(&fixture);
}

TEST(provider_failure_keeps_the_accepted_fire_visible) {
    CombatFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(equip_fixture_shooter(&fixture));
    FakeHitProvider fake = {FAKE_FAIL, fixture.target, 0u, 0u, 0.0f};
    BreakKernelCombatHitProvider provider = {&fake, fake_raycast};
    BreakKernelCombatShot shot;
    memset(&shot, 0, sizeof(shot));
    ASSERT_EQ(break_kernel_combat_fire(fixture.kernel, fixture.shooter,
                                       vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 1.0f, 0.0f),
                                       100.0f, 4u, &provider, &shot), BREAK_KERNEL_OK);
    ASSERT_EQ(shot.hit_error, BREAK_KERNEL_FAILED);
    ASSERT_FALSE(shot.has_hit);
    ASSERT_EQ(shot.fire.sequence, 1u);
    u32 magazine = 0u;
    ASSERT_EQ(break_kernel_weapon_ammo(fixture.kernel, fixture.shooter, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 31u);
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.target, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 100);
    fixture_destroy(&fixture);
}

TEST(invalid_fire_arguments_do_not_consume_ammo_or_change_output) {
    CombatFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_TRUE(equip_fixture_shooter(&fixture));
    FakeHitProvider fake = {FAKE_HIT, fixture.target, 0u, 0u, 0.0f};
    BreakKernelCombatHitProvider provider = {&fake, fake_raycast};
    BreakKernelCombatShot shot;
    memset(&shot, 0x5a, sizeof(shot));
    BreakKernelCombatShot before = shot;
    ASSERT_EQ(break_kernel_combat_fire(fixture.kernel, fixture.shooter,
                                       vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 0.0f),
                                       100.0f, 0u, &provider, &shot), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_combat_fire(fixture.kernel, fixture.shooter,
                                       vec3(NAN, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f),
                                       100.0f, 0u, &provider, &shot), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_combat_fire(fixture.kernel, fixture.shooter,
                                       vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f),
                                       -1.0f, 0u, &provider, &shot), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_combat_fire(fixture.kernel, fixture.shooter,
                                       vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f),
                                       100.0f, 0u, NULL, &shot), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_combat_fire(fixture.kernel, fixture.shooter,
                                       vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f),
                                       100.0f, 0u, &provider, NULL), BREAK_KERNEL_INVALID);
    ASSERT_TRUE(memcmp(&shot, &before, sizeof(shot)) == 0);
    ASSERT_EQ(fake.calls, 0u);
    ASSERT_EQ(fixture.kernel->fire_sequence, 0u);
    u32 magazine = 0u;
    ASSERT_EQ(break_kernel_weapon_ammo(fixture.kernel, fixture.shooter, &magazine), BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 32u);
    fixture_destroy(&fixture);
}

static BreakKernelDamageResult sentinel_result(void) {
    BreakKernelDamageResult result;
    memset(&result, 0x5a, sizeof(result));
    return result;
}

TEST(invalid_stale_and_dead_shooters_do_not_change_damage_output) {
    CombatFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    BreakKernelDamage hit = {fixture.shooter, fixture.target, 1u, 7u};
    BreakKernelDamageResult result = sentinel_result();
    BreakKernelDamageResult before = result;
    ASSERT_EQ(break_kernel_combat_apply_damage(NULL, &hit, &result), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, NULL, &result), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &hit, NULL), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.target, NULL), BREAK_KERNEL_INVALID);
    ASSERT_TRUE(memcmp(&result, &before, sizeof(result)) == 0);

    hit.damage = 10001u;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &hit, &result), BREAK_KERNEL_INVALID);
    ASSERT_TRUE(memcmp(&result, &before, sizeof(result)) == 0);
    hit.damage = 7u;
    hit.weapon_id = 0u;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &hit, &result), BREAK_KERNEL_INVALID);
    hit.weapon_id = 1u;

    Entity stale = fixture.shooter;
    stale.generation++;
    hit.shooter = stale;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &hit, &result), BREAK_KERNEL_STALE);
    ASSERT_TRUE(memcmp(&result, &before, sizeof(result)) == 0);
    hit.shooter = fixture.shooter;
    stale = fixture.target;
    stale.generation++;
    hit.target = stale;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &hit, &result), BREAK_KERNEL_STALE);
    ASSERT_TRUE(memcmp(&result, &before, sizeof(result)) == 0);
    hit.target = fixture.target;

    BreakKernelDamage lethal = {fixture.target, fixture.shooter, 1u, 100u};
    BreakKernelDamageResult lethal_result;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &lethal, &lethal_result),
              BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &hit, &result), BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&result, &before, sizeof(result)) == 0);
    fixture_destroy(&fixture);
}

TEST(transaction_overflow_is_atomic) {
    CombatFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    fixture.kernel->combat_transaction = UINT64_MAX;
    BreakKernelDamage hit = {fixture.shooter, fixture.target, 1u, 7u};
    BreakKernelDamageResult result = sentinel_result();
    BreakKernelDamageResult before = result;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &hit, &result), BREAK_KERNEL_OVERLOAD);
    ASSERT_TRUE(memcmp(&result, &before, sizeof(result)) == 0);
    ASSERT_EQ(fixture.kernel->combat_transaction, UINT64_MAX);
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.target, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 100);
    fixture_destroy(&fixture);
}

TEST(revive_restores_health_and_advances_only_combat_generation) {
    CombatFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    BreakKernelDamage lethal = {fixture.shooter, fixture.target, 1u, 100u};
    BreakKernelDamageResult result;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &lethal, &result), BREAK_KERNEL_OK);
    u32 slot = break_kernel_actor_slot(fixture.kernel, fixture.target);
    ASSERT_NEQ(slot, UINT32_MAX);
    ASSERT_EQ(fixture.kernel->actors[slot].combat_generation, 1u);
    u64 transaction = result.transaction;
    u32 entity_generation = fixture.target.generation;

    ASSERT_EQ(break_kernel_combat_revive(fixture.kernel, fixture.target, &result), BREAK_KERNEL_OK);
    ASSERT_EQ(result.previous_health, 0);
    ASSERT_EQ(result.health, 100);
    ASSERT_EQ(result.transaction, transaction + 1u);
    ASSERT_FALSE(result.died);
    ASSERT_EQ(fixture.target.generation, entity_generation);
    ASSERT_EQ(fixture.kernel->actors[slot].combat_generation, 2u);

    result = sentinel_result();
    BreakKernelDamageResult before = result;
    ASSERT_EQ(break_kernel_combat_revive(fixture.kernel, fixture.target, &result),
              BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&result, &before, sizeof(result)) == 0);
    fixture_destroy(&fixture);
}

TEST(despawn_and_generation_reuse_reset_combat_state) {
    CombatFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    BreakKernelDamage lethal = {fixture.shooter, fixture.target, 1u, 100u};
    BreakKernelDamageResult result;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &lethal, &result), BREAK_KERNEL_OK);
    Entity old = fixture.target;
    u32 old_slot = break_kernel_actor_slot(fixture.kernel, old);
    ASSERT_NEQ(old_slot, UINT32_MAX);
    ASSERT_EQ(break_kernel_despawn(fixture.kernel, old), BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.kernel->actors[old_slot].health, 0);
    ASSERT_EQ(fixture.kernel->actors[old_slot].max_health, 0);
    ASSERT_EQ(fixture.kernel->actors[old_slot].combat_generation, 0u);
    Entity replacement = spawn_actor(fixture.kernel);
    ASSERT_TRUE(entity_valid(replacement));
    ASSERT_EQ(replacement.index, old.index);
    ASSERT_NEQ(replacement.generation, old.generation);
    u32 slot = break_kernel_actor_slot(fixture.kernel, replacement);
    ASSERT_NEQ(slot, UINT32_MAX);
    ASSERT_EQ(fixture.kernel->actors[slot].health, 100);
    ASSERT_EQ(fixture.kernel->actors[slot].max_health, 100);
    ASSERT_EQ(fixture.kernel->actors[slot].combat_generation, 1u);

    BreakKernelDamage stale_hit = {fixture.shooter, old, 1u, 7u};
    result = sentinel_result();
    BreakKernelDamageResult before = result;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &stale_hit, &result),
              BREAK_KERNEL_STALE);
    ASSERT_TRUE(memcmp(&result, &before, sizeof(result)) == 0);
    fixture_destroy(&fixture);
}

typedef struct {
    BreakKernel *kernel;
    Entity shooter;
    Entity target;
    BreakKernelDamage hit;
    BreakKernelDamageResult damage;
    BreakKernelError damage_result;
    BreakKernelError health_result;
    BreakKernelError revive_result;
    BreakKernelError fire_result;
    BreakKernelCombatHitProvider provider;
    BreakKernelCombatShot shot;
    i32 health;
} OffThreadProbe;

static PLATFORM_THREAD_RET call_combat_off_thread(PLATFORM_THREAD_ARG argument) {
    OffThreadProbe *probe = (OffThreadProbe *)argument;
    probe->damage_result = break_kernel_combat_apply_damage(probe->kernel, &probe->hit,
                                                             &probe->damage);
    probe->health_result = break_kernel_combat_health(probe->kernel, probe->target,
                                                       &probe->health);
    probe->revive_result = break_kernel_combat_revive(probe->kernel, probe->target,
                                                       &probe->damage);
    probe->fire_result = break_kernel_combat_fire(
        probe->kernel, probe->shooter, vec3(0.0f, 0.0f, 0.0f),
        vec3(0.0f, 0.0f, 1.0f), 100.0f, 0u, &probe->provider, &probe->shot);
    return PLATFORM_THREAD_RETURN;
}

TEST(all_combat_entry_points_reject_non_owner_threads) {
    CombatFixture fixture;
    ASSERT_TRUE(fixture_init(&fixture));
    OffThreadProbe probe;
    memset(&probe, 0, sizeof(probe));
    probe.kernel = fixture.kernel;
    probe.shooter = fixture.shooter;
    probe.target = fixture.target;
    probe.hit.shooter = fixture.shooter;
    probe.hit.target = fixture.target;
    probe.hit.weapon_id = 1u;
    probe.hit.damage = 7u;
    probe.damage = sentinel_result();
    FakeHitProvider fake = {FAKE_MISS, fixture.target, 0u, 0u, 0.0f};
    probe.provider.user = &fake;
    probe.provider.raycast = fake_raycast;
    memset(&probe.shot, 0x5a, sizeof(probe.shot));
    BreakKernelCombatShot shot_before = probe.shot;
    BreakKernelDamageResult before = probe.damage;
    probe.health = 77;
    PlatformThread thread;
    ASSERT_TRUE(platform_thread_create(&thread, call_combat_off_thread, &probe));
    platform_thread_join(thread);
    ASSERT_EQ(probe.damage_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.health_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.revive_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.fire_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.health, 77);
    ASSERT_TRUE(memcmp(&probe.damage, &before, sizeof(before)) == 0);
    ASSERT_TRUE(memcmp(&probe.shot, &shot_before, sizeof(shot_before)) == 0);
    fixture_destroy(&fixture);
}

TEST_MAIN_BEGIN()
    RUN_TEST(actor_starts_at_the_reference_health_and_damage_is_transactional);
    RUN_TEST(lethal_damage_stops_the_target_and_repeated_damage_does_not_rekill);
    RUN_TEST(fire_hit_consumes_ammo_and_applies_damage_once);
    RUN_TEST(fire_clamps_only_to_authoritative_weapon_range);
    RUN_TEST(fire_miss_consumes_ammo_without_changing_health);
    RUN_TEST(provider_failure_keeps_the_accepted_fire_visible);
    RUN_TEST(invalid_fire_arguments_do_not_consume_ammo_or_change_output);
    RUN_TEST(invalid_stale_and_dead_shooters_do_not_change_damage_output);
    RUN_TEST(transaction_overflow_is_atomic);
    RUN_TEST(revive_restores_health_and_advances_only_combat_generation);
    RUN_TEST(despawn_and_generation_reuse_reset_combat_state);
    RUN_TEST(all_combat_entry_points_reject_non_owner_threads);
TEST_MAIN_END()
