#include "test_framework.h"

#include <kernel/break_kernel_internal.h>
#include <kernel/break_kernel_projectile.h>

#include <float.h>
#include <string.h>

typedef enum { FAKE_HIT, FAKE_MISS, FAKE_FAIL } FakeHitMode;

typedef struct {
    FakeHitMode mode;
    Entity target;
    u32 calls;
    u64 last_view_tick;
    Vec3 last_origin;
    Vec3 last_direction;
    f32 last_distance;
    BreakKernelCombatHit hit;
} ProjectileProvider;

typedef struct {
    u32 count;
    u64 last_id;
    BreakKernelProjectileCompletion last_kind;
    BreakKernelCombatShot last_shot;
} ProjectileCompletions;

typedef struct {
    World *world;
    BreakKernel *kernel;
    Entity shooter;
    Entity target;
    BreakKernelProjectileSystem *projectiles;
    ProjectileProvider provider;
    BreakKernelCombatHitProvider provider_interface;
    ProjectileCompletions completions;
} ProjectileFixture;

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
    if (break_kernel_spawn(kernel, &spawn, &entity) != BREAK_KERNEL_OK) return ENTITY_NULL;
    return entity;
}

static bool projectile_fixture_init(ProjectileFixture *fixture, u32 capacity) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->world = world_create();
    if (!fixture->world) return false;
    world_register_component(fixture->world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    fixture->kernel = break_kernel_create(fixture->world, NULL);
    if (!fixture->kernel) return false;
    fixture->shooter = spawn_actor(fixture->kernel);
    fixture->target = spawn_actor(fixture->kernel);
    BreakKernelItemDesc ammo = {1u, 1000u};
    BreakKernelWeaponDesc weapon = {1u, 1u, 7u, 32u, 0u, 1u};
    if (!entity_valid(fixture->shooter) || !entity_valid(fixture->target) ||
        break_kernel_item_define(fixture->kernel, &ammo) != BREAK_KERNEL_OK ||
        break_kernel_weapon_define(fixture->kernel, &weapon) != BREAK_KERNEL_OK ||
        break_kernel_weapon_equip(fixture->kernel, fixture->shooter, 1u) != BREAK_KERNEL_OK ||
        break_kernel_inventory_add(fixture->kernel, fixture->shooter, 1u, 32u) != BREAK_KERNEL_OK ||
        break_kernel_weapon_begin_reload(fixture->kernel, fixture->shooter) != BREAK_KERNEL_OK ||
        break_kernel_weapon_tick(fixture->kernel, fixture->shooter, 1u) != BREAK_KERNEL_OK) {
        return false;
    }
    fixture->provider.mode = FAKE_MISS;
    fixture->provider.target = fixture->target;
    fixture->provider_interface.user = &fixture->provider;
    BreakKernelProjectileConfig config = {fixture->kernel, capacity};
    return break_kernel_projectile_create(&config, &fixture->projectiles) == BREAK_KERNEL_OK;
}

static void projectile_fixture_destroy(ProjectileFixture *fixture) {
    break_kernel_projectile_destroy(fixture->projectiles);
    break_kernel_destroy(fixture->kernel);
    world_destroy(fixture->world);
    memset(fixture, 0, sizeof(*fixture));
}

static BreakKernelProjectileLaunch valid_launch(ProjectileFixture *fixture) {
    BreakKernelProjectileLaunch launch = {
        fixture->shooter, vec3(0, 0, 0), vec3(0, 0, 1), vec3(0, 0, 0),
        10.0f, 1.0f, 1.0f, 0u
    };
    return launch;
}

static i32 target_health(const ProjectileFixture *fixture) {
    i32 health = -1;
    return break_kernel_combat_health(fixture->kernel, fixture->target, &health) ==
           BREAK_KERNEL_OK ? health : -1;
}

static u32 shooter_ammo(const ProjectileFixture *fixture) {
    u32 ammo = 0u;
    return break_kernel_weapon_ammo(fixture->kernel, fixture->shooter, &ammo) ==
           BREAK_KERNEL_OK ? ammo : 0u;
}

TEST(launch_uses_reference_velocity_without_immediate_damage) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = {
        fixture.shooter, vec3(1, 2, 3), vec3(0, 0, 2), vec3(4, 0, 0),
        10.0f, 2.0f, 0.25f, 1000000u
    };
    BreakKernelCombatShot shot;
    memset(&shot, 0xa5, sizeof(shot));
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OK);
    ASSERT_EQ(shot.fire.damage, 7u);
    ASSERT_EQ(shot.fire.sequence, 1u);
    ASSERT_FALSE(shot.has_hit);
    ASSERT_EQ(fixture.provider.calls, 0u);
    ASSERT_EQ(target_health(&fixture), 100);
    BreakKernelProjectileView view;
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(view.position.e[2], 3.0f, 0.0f);
    ASSERT_FLOAT_EQ(view.velocity.e[0], 4.0f, 1e-6f);
    ASSERT_FLOAT_EQ(view.velocity.e[2], 20.0f, 1e-6f);
    ASSERT_EQ(view.deadline_ns, 251000000u);
    u32 active = 0u;
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
              BREAK_KERNEL_OK);
    ASSERT_EQ(active, 1u);
    projectile_fixture_destroy(&fixture);
}

TEST(capacity_and_invalid_launch_leave_weapon_and_output_unchanged) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    memset(&shot, 0xa5, sizeof(shot));
    BreakKernelCombatShot before = shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OK);
    before = shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OVERLOAD);
    ASSERT_TRUE(memcmp(&shot, &before, sizeof(shot)) == 0);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.kernel->fire_sequence, 1u);
    launch.direction = vec3(0, 0, 0);
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_INVALID);
    ASSERT_TRUE(memcmp(&shot, &before, sizeof(shot)) == 0);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.kernel->fire_sequence, 1u);
    projectile_fixture_destroy(&fixture);
}

TEST(create_rejects_invalid_capacity_and_kernel) {
    World *world = world_create();
    ASSERT_TRUE(world != NULL);
    BreakKernel *kernel = break_kernel_create(world, NULL);
    ASSERT_TRUE(kernel != NULL);
    BreakKernelProjectileSystem *system = (BreakKernelProjectileSystem *)(uintptr_t)1u;
    BreakKernelProjectileConfig config = {kernel, 0u};
    ASSERT_EQ(break_kernel_projectile_create(NULL, &system), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_create(&config, NULL), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_create(&config, &system), BREAK_KERNEL_INVALID);
    ASSERT_TRUE(system == (BreakKernelProjectileSystem *)(uintptr_t)1u);
    config.capacity = BREAK_KERNEL_PROJECTILE_MAX_CAPACITY + 1u;
    ASSERT_EQ(break_kernel_projectile_create(&config, &system), BREAK_KERNEL_INVALID);
    config.capacity = 1u;
    config.kernel = NULL;
    ASSERT_EQ(break_kernel_projectile_create(&config, &system), BREAK_KERNEL_INVALID);
    config.kernel = kernel;
    ASSERT_EQ(break_kernel_projectile_create(&config, &system), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_projectile_capacity(system), 1u);
    ASSERT_TRUE(break_kernel_projectile_kernel(system) == kernel);
    break_kernel_projectile_destroy(system);
    break_kernel_projectile_destroy(NULL);
    break_kernel_destroy(kernel);
    world_destroy(world);
}

typedef enum {
    INVALID_ZERO_DIRECTION,
    INVALID_NAN_ORIGIN,
    INVALID_INFINITE_DIRECTION,
    INVALID_ZERO_SPEED,
    INVALID_NEGATIVE_SCALE,
    INVALID_NAN_INHERITED,
    INVALID_ZERO_LIFETIME,
    INVALID_SUB_MILLISECOND_LIFETIME,
    INVALID_DEADLINE_OVERFLOW,
    INVALID_ZERO_RESULT_VELOCITY,
    INVALID_INFINITE_RESULT_VELOCITY,
    INVALID_HUGE_DIRECTION
} InvalidLaunchKind;

TEST(invalid_launches_are_atomic) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    for (u32 kind = 0u; kind <= (u32)INVALID_HUGE_DIRECTION; ++kind) {
        BreakKernelProjectileLaunch launch = valid_launch(&fixture);
        switch (kind) {
            case INVALID_ZERO_DIRECTION: launch.direction = vec3(0, 0, 0); break;
            case INVALID_NAN_ORIGIN: launch.origin.e[0] = NAN; break;
            case INVALID_INFINITE_DIRECTION: launch.direction.e[2] = INFINITY; break;
            case INVALID_ZERO_SPEED: launch.speed = 0.0f; break;
            case INVALID_NEGATIVE_SCALE: launch.speed_scale = -1.0f; break;
            case INVALID_NAN_INHERITED: launch.inherited_velocity.e[1] = NAN; break;
            case INVALID_ZERO_LIFETIME: launch.lifetime = 0.0f; break;
            case INVALID_SUB_MILLISECOND_LIFETIME: launch.lifetime = 0.0009f; break;
            case INVALID_DEADLINE_OVERFLOW: launch.frame_start_ns = UINT64_MAX; break;
            case INVALID_ZERO_RESULT_VELOCITY:
                launch.inherited_velocity = vec3(0, 0, -10.0f);
                break;
            case INVALID_INFINITE_RESULT_VELOCITY:
                launch.speed = FLT_MAX;
                launch.speed_scale = FLT_MAX;
                break;
            case INVALID_HUGE_DIRECTION: launch.direction = vec3(FLT_MAX, 0, 0); break;
        }
        BreakKernelCombatShot shot;
        memset(&shot, 0xa5, sizeof(shot));
        BreakKernelCombatShot before = shot;
        ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
                  BREAK_KERNEL_INVALID);
        ASSERT_TRUE(memcmp(&shot, &before, sizeof(shot)) == 0);
        ASSERT_EQ(shooter_ammo(&fixture), 32u);
        ASSERT_EQ(fixture.kernel->fire_sequence, 0u);
        u32 active = 99u;
        ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
                  BREAK_KERNEL_OK);
        ASSERT_EQ(active, 0u);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(NULL, &launch, &shot), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, NULL, &shot),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, NULL),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, NULL),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_active_count(NULL, &(u32){0u}), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_clear(NULL), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_get(NULL, 1u, &(BreakKernelProjectileView){0}),
              BREAK_KERNEL_INVALID);
    projectile_fixture_destroy(&fixture);
}

TEST(clear_retires_ids_without_reusing_fire_sequences) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_projectile_clear(fixture.projectiles), BREAK_KERNEL_OK);
    u32 active = 99u;
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
              BREAK_KERNEL_OK);
    ASSERT_EQ(active, 0u);
    BreakKernelProjectileView view;
    memset(&view, 0xa5, sizeof(view));
    BreakKernelProjectileView before = view;
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_STALE);
    ASSERT_TRUE(memcmp(&view, &before, sizeof(view)) == 0);
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OK);
    ASSERT_EQ(shot.fire.sequence, 2u);
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 2u, &view), BREAK_KERNEL_OK);
    ASSERT_EQ(view.projectile_id, 2u);
    projectile_fixture_destroy(&fixture);
}

TEST(stale_shooter_does_not_create_a_projectile) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    memset(&shot, 0xa5, sizeof(shot));
    BreakKernelCombatShot before = shot;
    ASSERT_EQ(break_kernel_despawn(fixture.kernel, fixture.shooter), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_STALE);
    ASSERT_TRUE(memcmp(&shot, &before, sizeof(shot)) == 0);
    ASSERT_EQ(fixture.kernel->fire_sequence, 0u);
    projectile_fixture_destroy(&fixture);
}

typedef struct {
    BreakKernelProjectileSystem *system;
    BreakKernelProjectileConfig config;
    BreakKernelProjectileLaunch launch;
    BreakKernelProjectileSystem *created;
    BreakKernelCombatShot shot;
    BreakKernelProjectileView view;
    u32 active;
    BreakKernelError create_result;
    BreakKernelError fire_result;
    BreakKernelError get_result;
    BreakKernelError count_result;
    BreakKernelError clear_result;
} OffThreadProjectileProbe;

static PLATFORM_THREAD_RET call_projectile_off_thread(PLATFORM_THREAD_ARG argument) {
    OffThreadProjectileProbe *probe = (OffThreadProjectileProbe *)argument;
    probe->create_result = break_kernel_projectile_create(&probe->config, &probe->created);
    probe->fire_result = break_kernel_projectile_fire(probe->system, &probe->launch, &probe->shot);
    probe->get_result = break_kernel_projectile_get(probe->system, 1u, &probe->view);
    probe->count_result = break_kernel_projectile_active_count(probe->system, &probe->active);
    probe->clear_result = break_kernel_projectile_clear(probe->system);
    return PLATFORM_THREAD_RETURN;
}

TEST(all_projectile_mutations_reject_non_owner_threads) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    OffThreadProjectileProbe probe;
    memset(&probe, 0, sizeof(probe));
    probe.system = fixture.projectiles;
    probe.config.kernel = fixture.kernel;
    probe.config.capacity = 1u;
    probe.launch = valid_launch(&fixture);
    probe.created = (BreakKernelProjectileSystem *)(uintptr_t)1u;
    memset(&probe.shot, 0xa5, sizeof(probe.shot));
    memset(&probe.view, 0xa5, sizeof(probe.view));
    BreakKernelCombatShot shot_before = probe.shot;
    BreakKernelProjectileView view_before = probe.view;
    probe.active = 77u;
    PlatformThread thread;
    ASSERT_TRUE(platform_thread_create(&thread, call_projectile_off_thread, &probe));
    platform_thread_join(thread);
    ASSERT_EQ(probe.create_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.fire_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.get_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.count_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.clear_result, BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(probe.created == (BreakKernelProjectileSystem *)(uintptr_t)1u);
    ASSERT_EQ(probe.active, 77u);
    ASSERT_TRUE(memcmp(&probe.shot, &shot_before, sizeof(probe.shot)) == 0);
    ASSERT_TRUE(memcmp(&probe.view, &view_before, sizeof(probe.view)) == 0);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    ASSERT_EQ(fixture.kernel->fire_sequence, 0u);
    projectile_fixture_destroy(&fixture);
}

TEST_MAIN_BEGIN()
RUN_TEST(launch_uses_reference_velocity_without_immediate_damage);
RUN_TEST(capacity_and_invalid_launch_leave_weapon_and_output_unchanged);
RUN_TEST(create_rejects_invalid_capacity_and_kernel);
RUN_TEST(invalid_launches_are_atomic);
RUN_TEST(clear_retires_ids_without_reusing_fire_sequences);
RUN_TEST(stale_shooter_does_not_create_a_projectile);
RUN_TEST(all_projectile_mutations_reject_non_owner_threads);
TEST_MAIN_END()
