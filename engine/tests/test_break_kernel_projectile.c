#include "test_framework.h"

#include <kernel/break_kernel_internal.h>
#include <kernel/break_kernel_projectile.h>

#include <float.h>
#include <string.h>

typedef enum { FAKE_HIT, FAKE_MISS, FAKE_FAIL, FAKE_BLOCK } FakeHitMode;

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
    bool reenter;
    BreakKernelProjectileSystem *system;
    BreakKernelCombatHitProvider *provider;
    BreakKernelProjectileLaunch launch;
    BreakKernelProjectileTickResult nested_tick;
    BreakKernelCombatShot nested_shot;
    BreakKernelError nested_advance_result;
    BreakKernelError nested_fire_result;
    BreakKernelError nested_clear_result;
    BreakKernelError nested_destroy_result;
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

static BreakKernelError projectile_raycast(
    void *user, Entity shooter, Vec3 origin, Vec3 direction,
    f32 max_distance, u64 view_tick, BreakKernelCombatHit *out_hit);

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

static bool projectile_fixture_init_drop(ProjectileFixture *fixture, u32 capacity,
                                         u32 damage, f32 drop, f32 minimum) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->world = world_create();
    if (!fixture->world) return false;
    world_register_component(fixture->world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    fixture->kernel = break_kernel_create(fixture->world, NULL);
    if (!fixture->kernel) return false;
    fixture->shooter = spawn_actor(fixture->kernel);
    fixture->target = spawn_actor(fixture->kernel);
    BreakKernelItemDesc ammo = {1u, 1000u};
    BreakKernelWeaponDesc weapon = {1u, 1u, damage, 32u, 0u, 1u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    weapon.damage_drop_per_meter = drop;
    weapon.damage_drop_min_distance = minimum;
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
    fixture->provider_interface.raycast = projectile_raycast;
    BreakKernelProjectileConfig config = {fixture->kernel, capacity};
    return break_kernel_projectile_create(&config, &fixture->projectiles) == BREAK_KERNEL_OK;
}

static bool projectile_fixture_init(ProjectileFixture *fixture, u32 capacity) {
    return projectile_fixture_init_drop(fixture, capacity, 7u, 0.0f, 0.0f);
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

static void record_completion(void *user, u64 id,
                              BreakKernelProjectileCompletion completion,
                              const BreakKernelCombatShot *shot) {
    ProjectileCompletions *out = (ProjectileCompletions *)user;
    out->count++;
    out->last_id = id;
    out->last_kind = completion;
    if (shot) out->last_shot = *shot;
    if (out->reenter) {
        out->nested_advance_result = break_kernel_projectile_advance(
            out->system, 0.1f, 2u, 33333334u, out->provider,
            record_completion, out, &out->nested_tick);
        out->nested_fire_result = break_kernel_projectile_fire(
            out->system, &out->launch, &out->nested_shot);
        out->nested_clear_result = break_kernel_projectile_clear(out->system);
        out->nested_destroy_result = break_kernel_projectile_destroy(out->system);
    }
}

static BreakKernelError projectile_raycast(
    void *user, Entity shooter, Vec3 origin, Vec3 direction,
    f32 max_distance, u64 view_tick, BreakKernelCombatHit *out_hit) {
    ProjectileProvider *provider = (ProjectileProvider *)user;
    (void)shooter;
    provider->calls++;
    provider->last_origin = origin;
    provider->last_direction = direction;
    provider->last_distance = max_distance;
    provider->last_view_tick = view_tick;
    if (provider->mode == FAKE_FAIL) return BREAK_KERNEL_FAILED;
    memset(out_hit, 0, sizeof(*out_hit));
    if (provider->mode == FAKE_HIT && provider->hit.distance <= max_distance) {
        *out_hit = provider->hit;
    }
    if (provider->mode == FAKE_BLOCK && provider->hit.distance <= max_distance) {
        out_hit->blocked = true;
    }
    return BREAK_KERNEL_OK;
}

static BreakKernelError advance_fixture(ProjectileFixture *fixture, f32 dt,
                                        u64 tick, u64 frame_start_ns,
                                        BreakKernelProjectileTickResult *out) {
    return break_kernel_projectile_advance(
        fixture->projectiles, dt, tick, frame_start_ns, &fixture->provider_interface,
        record_completion, &fixture->completions, out);
}

static void assert_projectile_hit_damage(u32 damage, f32 drop, f32 minimum,
                                         Vec3 origin, Vec3 direction,
                                         Vec3 inherited, f32 speed, f32 dt,
                                         Vec3 hit_point, u32 expected_damage) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init_drop(&fixture, 1u, damage, drop, minimum)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    launch.origin = origin;
    launch.direction = direction;
    launch.inherited_velocity = inherited;
    launch.speed = speed;
    BreakKernelCombatShot shot;
    memset(&shot, 0, sizeof(shot));
    BreakKernelError fired = break_kernel_projectile_fire(fixture.projectiles, &launch, &shot);
    fixture.provider.mode = FAKE_HIT;
    fixture.provider.hit.target = fixture.target;
    fixture.provider.hit.point = hit_point;
    fixture.provider.hit.distance = dt * speed;
    BreakKernelProjectileTickResult tick;
    memset(&tick, 0, sizeof(tick));
    BreakKernelError advanced = advance_fixture(&fixture, dt, 1u, 16666667u, &tick);
    i32 health = target_health(&fixture);
    u32 actual_damage = fixture.completions.last_shot.fire.damage;
    i32 previous_health = fixture.completions.last_shot.damage.previous_health;
    i32 result_health = fixture.completions.last_shot.damage.health;
    u32 completions = fixture.completions.count;
    BreakKernelProjectileCompletion kind = fixture.completions.last_kind;
    projectile_fixture_destroy(&fixture);
    ASSERT_EQ(fired, BREAK_KERNEL_OK);
    ASSERT_EQ(advanced, BREAK_KERNEL_OK);
    ASSERT_EQ(health, 100 - (i32)expected_damage);
    ASSERT_EQ(actual_damage, expected_damage);
    ASSERT_EQ(previous_health, 100);
    ASSERT_EQ(result_health, 100 - (i32)expected_damage);
    ASSERT_EQ(completions, 1u);
    ASSERT_EQ(kind, BREAK_KERNEL_PROJECTILE_IMPACT);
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
    ASSERT_EQ(break_kernel_projectile_destroy(system), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_projectile_destroy(NULL), BREAK_KERNEL_OK);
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
    BreakKernelProjectileTickResult tick;
    const BreakKernelCombatHitProvider *provider;
    u32 active;
    BreakKernelError create_result;
    BreakKernelError fire_result;
    BreakKernelError get_result;
    BreakKernelError count_result;
    BreakKernelError advance_result;
    BreakKernelError clear_result;
    BreakKernelError destroy_result;
    u32 capacity_result;
    BreakKernel *kernel_result;
} OffThreadProjectileProbe;

static PLATFORM_THREAD_RET call_projectile_off_thread(PLATFORM_THREAD_ARG argument) {
    OffThreadProjectileProbe *probe = (OffThreadProjectileProbe *)argument;
    probe->create_result = break_kernel_projectile_create(&probe->config, &probe->created);
    probe->fire_result = break_kernel_projectile_fire(probe->system, &probe->launch, &probe->shot);
    probe->get_result = break_kernel_projectile_get(probe->system, 1u, &probe->view);
    probe->count_result = break_kernel_projectile_active_count(probe->system, &probe->active);
    probe->advance_result = break_kernel_projectile_advance(
        probe->system, 1.0f, 1u, 0u, probe->provider, NULL, NULL, &probe->tick);
    probe->clear_result = break_kernel_projectile_clear(probe->system);
    probe->capacity_result = break_kernel_projectile_capacity(probe->system);
    probe->kernel_result = break_kernel_projectile_kernel(probe->system);
    probe->destroy_result = break_kernel_projectile_destroy(probe->system);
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
    probe.provider = &fixture.provider_interface;
    memset(&probe.shot, 0xa5, sizeof(probe.shot));
    memset(&probe.view, 0xa5, sizeof(probe.view));
    memset(&probe.tick, 0xa5, sizeof(probe.tick));
    BreakKernelCombatShot shot_before = probe.shot;
    BreakKernelProjectileView view_before = probe.view;
    BreakKernelProjectileTickResult tick_before = probe.tick;
    probe.active = 77u;
    PlatformThread thread;
    ASSERT_TRUE(platform_thread_create(&thread, call_projectile_off_thread, &probe));
    platform_thread_join(thread);
    ASSERT_EQ(probe.create_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.fire_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.get_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.count_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.advance_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.clear_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.destroy_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(probe.capacity_result, 0u);
    ASSERT_TRUE(probe.kernel_result == NULL);
    u32 active_after_reject = 99u;
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active_after_reject),
              BREAK_KERNEL_OK);
    ASSERT_EQ(active_after_reject, 0u);
    ASSERT_TRUE(memcmp(&probe.tick, &tick_before, sizeof(probe.tick)) == 0);
    ASSERT_TRUE(probe.created == (BreakKernelProjectileSystem *)(uintptr_t)1u);
    ASSERT_EQ(probe.active, 77u);
    ASSERT_TRUE(memcmp(&probe.shot, &shot_before, sizeof(probe.shot)) == 0);
    ASSERT_TRUE(memcmp(&probe.view, &view_before, sizeof(probe.view)) == 0);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    ASSERT_EQ(fixture.kernel->fire_sequence, 0u);
    projectile_fixture_destroy(&fixture);
}

TEST(advance_moves_and_sweeps_the_whole_segment) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 2u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    fixture.provider.mode = FAKE_MISS;
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.advanced, 1u);
    ASSERT_EQ(tick.first_error, BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.provider.calls, 1u);
    ASSERT_FLOAT_EQ(fixture.provider.last_origin.e[2], 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(fixture.provider.last_direction.e[2], 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(fixture.provider.last_distance, 5.0f, 1e-6f);
    ASSERT_EQ(fixture.provider.last_view_tick, 1u);
    BreakKernelProjectileView view;
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(view.position.e[2], 5.0f, 1e-6f);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(fixture.completions.count, 0u);
    projectile_fixture_destroy(&fixture);
}

TEST(actor_impact_damages_once_and_releases_the_slot) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.provider.mode = FAKE_HIT;
    fixture.provider.hit.distance = 2.5f;
    fixture.provider.hit.point = vec3(0, 0, 2.5f);
    fixture.provider.hit.target = fixture.target;
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.impacts, 1u);
    ASSERT_EQ(target_health(&fixture), 93);
    ASSERT_EQ(fixture.completions.count, 1u);
    ASSERT_EQ(fixture.completions.last_id, 1u);
    ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_IMPACT);
    ASSERT_EQ(fixture.completions.last_shot.damage.health, 93);
    ASSERT_EQ(fixture.completions.last_shot.damage.previous_health, 100);
    ASSERT_FLOAT_EQ(fixture.completions.last_shot.hit.distance, 2.5f, 0.0f);
    BreakKernelProjectileView view;
    memset(&view, 0xa5, sizeof(view));
    BreakKernelProjectileView before = view;
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_STALE);
    ASSERT_TRUE(memcmp(&view, &before, sizeof(view)) == 0);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.kernel->fire_sequence, 1u);
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 2u, 33333334u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.impacts, 0u);
    ASSERT_EQ(target_health(&fixture), 93);
    ASSERT_EQ(fixture.completions.count, 1u);
    projectile_fixture_destroy(&fixture);
}

TEST(projectile_damage_drop_threshold_equality_keeps_base_damage) {
    assert_projectile_hit_damage(20u, 0.5f, 4.0f, vec3(0, 0, 0), vec3(0, 0, 1),
                                 vec3(0, 0, 0), 10.0f, 0.5f, vec3(0, 0, 4), 20u);
}

TEST(projectile_damage_drop_uses_distance_beyond_drop_origin) {
    assert_projectile_hit_damage(20u, 0.5f, 4.0f, vec3(0, 0, 0), vec3(0, 0, 1),
                                 vec3(0, 0, 0), 10.0f, 0.5f, vec3(0, 0, 10), 17u);
}

TEST(projectile_damage_drop_preserves_original_direction_with_inherited_velocity) {
    assert_projectile_hit_damage(20u, 2.0f, 2.0f, vec3(1, 2, 3), vec3(0, 0, 2),
                                 vec3(4, 0, 0), 20.0f, 0.25f, vec3(2, 2, 8), 18u);
}

TEST(projectile_damage_drop_floors_fractional_damage) {
    assert_projectile_hit_damage(20u, 0.75f, 1.0f, vec3(0, 0, 0), vec3(0, 0, 1),
                                 vec3(0, 0, 0), 10.0f, 0.5f, vec3(0, 0, 4), 18u);
}

TEST(projectile_damage_drop_has_five_damage_minimum) {
    assert_projectile_hit_damage(7u, 100.0f, 0.0f, vec3(0, 0, 0), vec3(0, 0, 1),
                                 vec3(0, 0, 0), 10.0f, 0.5f, vec3(0, 0, 5), 5u);
}

TEST(projectile_damage_drop_clamps_small_positive_remaining_damage) {
    assert_projectile_hit_damage(20u, 1.0f, 0.0f, vec3(0, 0, 0), vec3(0, 0, 1),
                                 vec3(0, 0, 0), 10.0f, 0.5f, vec3(0, 0, 17), 5u);
}

TEST(projectile_damage_drop_small_base_damage_stays_unchanged_at_threshold) {
    assert_projectile_hit_damage(1u, 1.0f, 4.0f, vec3(0, 0, 0), vec3(0, 0, 1),
                                 vec3(0, 0, 0), 10.0f, 0.5f, vec3(0, 0, 4), 1u);
}

TEST(projectile_damage_drop_small_base_damage_still_has_five_damage_minimum) {
    assert_projectile_hit_damage(1u, 1.0f, 4.0f, vec3(0, 0, 0), vec3(0, 0, 1),
                                 vec3(0, 0, 0), 10.0f, 0.5f, vec3(0, 0, 5), 5u);
}

TEST(projectile_damage_drop_threshold_short_circuits_nonunit_direction) {
    assert_projectile_hit_damage(20u, 0.5f, 4.0f, vec3(0, 0, 0), vec3(0, 0, 2),
                                 vec3(0, 0, 0), 10.0f, 0.5f, vec3(0, 0, 4), 20u);
}

TEST(projectile_damage_drop_threshold_rate_disables_drop) {
    assert_projectile_hit_damage(7u, 0.0001f, 0.0f, vec3(0, 0, 0), vec3(0, 0, 1),
                                 vec3(0, 0, 0), 10.0f, 0.5f, vec3(0, 0, 100), 7u);
}

TEST(projectile_damage_drop_negative_rate_disables_drop) {
    assert_projectile_hit_damage(7u, -1.0f, 0.0f, vec3(0, 0, 0), vec3(0, 0, 1),
                                 vec3(0, 0, 0), 10.0f, 0.5f, vec3(0, 0, 100), 7u);
}

TEST(projectile_damage_drop_zero_rate_disables_drop) {
    assert_projectile_hit_damage(7u, 0.0f, 0.0f, vec3(0, 0, 0), vec3(0, 0, 1),
                                 vec3(0, 0, 0), 10.0f, 0.5f, vec3(0, 0, 100), 7u);
}

TEST(projectile_damage_drop_rejects_every_nonfinite_hit_component_atomically) {
    for (u32 axis = 0u; axis < 3u; ++axis) {
        for (u32 kind = 0u; kind < 2u; ++kind) {
            ProjectileFixture fixture;
            if (!projectile_fixture_init_drop(&fixture, 1u, 20u, 0.5f, 1.0f)) {
                projectile_fixture_destroy(&fixture);
                ASSERT_TRUE(false);
            }
            BreakKernelProjectileLaunch launch = valid_launch(&fixture);
            BreakKernelCombatShot shot;
            memset(&shot, 0, sizeof(shot));
            BreakKernelError fired = break_kernel_projectile_fire(
                fixture.projectiles, &launch, &shot);
            fixture.provider.mode = FAKE_HIT;
            fixture.provider.hit.target = fixture.target;
            fixture.provider.hit.point = vec3(0, 0, 5);
            fixture.provider.hit.point.e[axis] = kind == 0u ? NAN : INFINITY;
            fixture.provider.hit.distance = 5.0f;
            BreakKernelProjectileTickResult tick;
            memset(&tick, 0, sizeof(tick));
            BreakKernelError advanced = advance_fixture(
                &fixture, 0.5f, 1u, 16666667u, &tick);
            i32 health = target_health(&fixture);
            u32 active = 0u;
            BreakKernelError counted = break_kernel_projectile_active_count(
                fixture.projectiles, &active);
            BreakKernelProjectileView view;
            memset(&view, 0, sizeof(view));
            BreakKernelError fetched = break_kernel_projectile_get(
                fixture.projectiles, 1u, &view);
            u32 completions = fixture.completions.count;
            projectile_fixture_destroy(&fixture);
            ASSERT_EQ(fired, BREAK_KERNEL_OK);
            ASSERT_EQ(advanced, BREAK_KERNEL_OK);
            ASSERT_EQ(tick.errors, 1u);
            ASSERT_EQ(tick.first_error, BREAK_KERNEL_INVALID);
            ASSERT_EQ(tick.impacts, 0u);
            ASSERT_EQ(health, 100);
            ASSERT_EQ(counted, BREAK_KERNEL_OK);
            ASSERT_EQ(active, 1u);
            ASSERT_EQ(fetched, BREAK_KERNEL_OK);
            ASSERT_FLOAT_EQ(view.position.e[2], 0.0f, 0.0f);
            ASSERT_EQ(completions, 0u);
        }
    }
}

TEST(projectile_damage_drop_miss_advances_without_damage_or_completion) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init_drop(&fixture, 1u, 20u, 0.5f, 1.0f)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OK);
    fixture.provider.mode = FAKE_MISS;
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.advanced, 1u);
    ASSERT_EQ(tick.errors, 0u);
    ASSERT_EQ(tick.impacts, 0u);
    ASSERT_EQ(tick.blocked, 0u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(fixture.completions.count, 0u);
    u32 active = 0u;
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
              BREAK_KERNEL_OK);
    ASSERT_EQ(active, 1u);
    projectile_fixture_destroy(&fixture);
}

TEST(projectile_damage_drop_block_only_emits_blocked) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init_drop(&fixture, 1u, 20u, 0.5f, 1.0f)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OK);
    fixture.provider.mode = FAKE_BLOCK;
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.blocked, 1u);
    ASSERT_EQ(tick.errors, 0u);
    ASSERT_EQ(tick.impacts, 0u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(fixture.completions.count, 1u);
    ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_BLOCKED);
    u32 active = 0u;
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
              BREAK_KERNEL_OK);
    ASSERT_EQ(active, 0u);
    projectile_fixture_destroy(&fixture);
}

TEST(lifetime_expires_at_frame_start_before_another_segment) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    launch.lifetime = 0.25f;
    launch.frame_start_ns = 1000000u;
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 1.0f, 1u, 250999999u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.advanced, 1u);
    ASSERT_EQ(tick.expired, 0u);
    ASSERT_EQ(fixture.provider.calls, 1u);
    ASSERT_EQ(advance_fixture(&fixture, 1.0f, 2u, 251000000u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.advanced, 0u);
    ASSERT_EQ(tick.expired, 1u);
    ASSERT_EQ(fixture.provider.calls, 1u);
    ASSERT_EQ(fixture.completions.count, 1u);
    ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_EXPIRED);
    ASSERT_EQ(fixture.completions.last_id, 1u);
    ASSERT_EQ(target_health(&fixture), 100);
    projectile_fixture_destroy(&fixture);
}

TEST(expiry_wins_over_a_collision_at_the_deadline) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.provider.mode = FAKE_HIT;
    fixture.provider.hit.target = fixture.target;
    fixture.provider.hit.distance = 1.0f;
    fixture.provider.hit.point = vec3(0, 0, 1);
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    launch.lifetime = 0.25f;
    launch.frame_start_ns = 1000000u;
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 1.0f, 1u, 251000000u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.expired, 1u);
    ASSERT_EQ(tick.impacts, 0u);
    ASSERT_EQ(fixture.provider.calls, 0u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_EXPIRED);
    projectile_fixture_destroy(&fixture);
}

TEST(world_collision_blocks_without_actor_damage) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.provider.mode = FAKE_BLOCK;
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.blocked, 1u);
    ASSERT_EQ(tick.impacts, 0u);
    ASSERT_EQ(fixture.completions.count, 1u);
    ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_BLOCKED);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u,
                                          &(BreakKernelProjectileView){0}), BREAK_KERNEL_STALE);
    projectile_fixture_destroy(&fixture);
}

TEST(provider_failure_can_retry_without_another_ammo_commit) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.provider.mode = FAKE_FAIL;
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.errors, 1u);
    ASSERT_EQ(tick.first_error, BREAK_KERNEL_FAILED);
    ASSERT_EQ(fixture.completions.count, 0u);
    BreakKernelProjectileView view;
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(view.position.e[2], 0.0f, 0.0f);
    fixture.provider.mode = FAKE_HIT;
    fixture.provider.hit.target = fixture.target;
    fixture.provider.hit.distance = 1.0f;
    fixture.provider.hit.point = vec3(0, 0, 1);
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.errors, 0u);
    ASSERT_EQ(tick.first_error, BREAK_KERNEL_OK);
    ASSERT_EQ(tick.impacts, 1u);
    ASSERT_EQ(target_health(&fixture), 93);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.kernel->fire_sequence, 1u);
    projectile_fixture_destroy(&fixture);
}

TEST(nonfinite_movement_keeps_the_projectile_and_reports_an_error) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    launch.speed = FLT_MAX / 2.0f;
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 2.0f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.errors, 1u);
    ASSERT_EQ(tick.first_error, BREAK_KERNEL_INVALID);
    ASSERT_EQ(tick.advanced, 0u);
    ASSERT_EQ(fixture.provider.calls, 0u);
    BreakKernelProjectileView view;
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(view.position.e[2], 0.0f, 0.0f);
    projectile_fixture_destroy(&fixture);
}

TEST(dead_shooter_damage_failure_does_not_move_or_rekill) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    BreakKernelDamage fatal = {fixture.shooter, fixture.shooter, 1u, 100u};
    BreakKernelDamageResult fatal_result;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &fatal, &fatal_result),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(fatal_result.died);
    fixture.provider.mode = FAKE_HIT;
    fixture.provider.hit.target = fixture.target;
    fixture.provider.hit.distance = 1.0f;
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.first_error, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(tick.errors, 1u);
    ASSERT_EQ(tick.impacts, 0u);
    ASSERT_EQ(target_health(&fixture), 100);
    BreakKernelProjectileView view;
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(view.position.e[2], 0.0f, 0.0f);
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 2u, 2000000000u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.expired, 1u);
    ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_EXPIRED);
    projectile_fixture_destroy(&fixture);
}

TEST(dead_target_impact_does_not_generate_a_second_death) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelDamage fatal = {fixture.shooter, fixture.target, 1u, 100u};
    BreakKernelDamageResult fatal_result;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &fatal, &fatal_result),
              BREAK_KERNEL_OK);
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    fixture.provider.mode = FAKE_HIT;
    fixture.provider.hit.target = fixture.target;
    fixture.provider.hit.distance = 1.0f;
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.impacts, 1u);
    ASSERT_EQ(fixture.completions.last_shot.damage.previous_health, 0);
    ASSERT_EQ(fixture.completions.last_shot.damage.health, 0);
    ASSERT_FALSE(fixture.completions.last_shot.damage.died);
    projectile_fixture_destroy(&fixture);
}

TEST(completion_cannot_reenter_advance_fire_or_clear) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.provider.mode = FAKE_HIT;
    fixture.provider.hit.target = fixture.target;
    fixture.provider.hit.distance = 1.0f;
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    fixture.completions.reenter = true;
    fixture.completions.system = fixture.projectiles;
    fixture.completions.provider = &fixture.provider_interface;
    fixture.completions.launch = launch;
    memset(&fixture.completions.nested_tick, 0xa5, sizeof(fixture.completions.nested_tick));
    memset(&fixture.completions.nested_shot, 0xa5, sizeof(fixture.completions.nested_shot));
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 0.5f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.impacts, 1u);
    ASSERT_EQ(fixture.completions.count, 1u);
    ASSERT_EQ(fixture.completions.nested_advance_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(fixture.completions.nested_fire_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(fixture.completions.nested_clear_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(fixture.completions.nested_destroy_result, BREAK_KERNEL_REJECTED);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.kernel->fire_sequence, 1u);
    projectile_fixture_destroy(&fixture);
}

TEST(invalid_advance_arguments_leave_state_and_output_unchanged) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot), BREAK_KERNEL_OK);
    BreakKernelProjectileTickResult tick;
    memset(&tick, 0xa5, sizeof(tick));
    BreakKernelProjectileTickResult before = tick;
    ASSERT_EQ(break_kernel_projectile_advance(
                  NULL, 1.0f, 1u, 0u, &fixture.provider_interface, NULL, NULL, &tick),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_advance(
                  fixture.projectiles, 1.0f, 1u, 0u, NULL, NULL, NULL, &tick),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_advance(
                  fixture.projectiles, 0.0f, 1u, 0u, &fixture.provider_interface,
                  NULL, NULL, &tick), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_advance(
                  fixture.projectiles, NAN, 1u, 0u, &fixture.provider_interface,
                  NULL, NULL, &tick), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_advance(
                  fixture.projectiles, INFINITY, 1u, 0u, &fixture.provider_interface,
                  NULL, NULL, &tick), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_advance(
                  fixture.projectiles, 1.0f, 0u, 0u, &fixture.provider_interface,
                  NULL, NULL, &tick), BREAK_KERNEL_INVALID);
    ASSERT_EQ(break_kernel_projectile_advance(
                  fixture.projectiles, 1.0f, 1u, 0u, &fixture.provider_interface,
                  NULL, NULL, NULL), BREAK_KERNEL_INVALID);
    ASSERT_TRUE(memcmp(&tick, &before, sizeof(tick)) == 0);
    ASSERT_EQ(fixture.provider.calls, 0u);
    BreakKernelProjectileView view;
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(view.position.e[2], 0.0f, 0.0f);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.kernel->fire_sequence, 1u);
    ASSERT_EQ(break_kernel_projectile_advance(
                  fixture.projectiles, 1.0f, 1u, 0u, &fixture.provider_interface,
                  NULL, NULL, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.advanced, 1u);
    ASSERT_EQ(tick.first_error, BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.completions.count, 0u);
    projectile_fixture_destroy(&fixture);
}

TEST(weapon_range_clamps_large_steps_and_accumulates_across_ticks) {
    {
        ProjectileFixture fixture;
        if (!projectile_fixture_init(&fixture, 1u)) {
            projectile_fixture_destroy(&fixture);
            ASSERT_TRUE(false);
        }
        fixture.kernel->weapons[1u].max_distance = 5.0f;
        BreakKernelProjectileLaunch launch = valid_launch(&fixture);
        BreakKernelCombatShot shot;
        ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
                  BREAK_KERNEL_OK);
        BreakKernelProjectileTickResult tick;
        ASSERT_EQ(advance_fixture(&fixture, 1.0f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(fixture.provider.last_distance, 5.0f, 1e-6f);
        ASSERT_EQ(tick.expired, 1u);
        ASSERT_EQ(tick.advanced, 0u);
        ASSERT_EQ(tick.impacts, 0u);
        ASSERT_EQ(tick.blocked, 0u);
        ASSERT_EQ(tick.errors, 0u);
        ASSERT_EQ(fixture.completions.count, 1u);
        ASSERT_EQ(fixture.completions.last_id, 1u);
        ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_EXPIRED);
        u32 active = 99u;
        ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
                  BREAK_KERNEL_OK);
        ASSERT_EQ(active, 0u);
        ASSERT_EQ(target_health(&fixture), 100);
        ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u,
                                              &(BreakKernelProjectileView){0}),
                  BREAK_KERNEL_STALE);
        projectile_fixture_destroy(&fixture);
    }
    {
        ProjectileFixture fixture;
        if (!projectile_fixture_init(&fixture, 1u)) {
            projectile_fixture_destroy(&fixture);
            ASSERT_TRUE(false);
        }
        fixture.kernel->weapons[1u].max_distance = 2.5f;
        BreakKernelProjectileLaunch launch = valid_launch(&fixture);
        launch.speed = 1.0f;
        BreakKernelCombatShot shot;
        ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
                  BREAK_KERNEL_OK);
        BreakKernelProjectileTickResult tick;
        BreakKernelProjectileView view;

        ASSERT_EQ(advance_fixture(&fixture, 1.0f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(fixture.provider.last_distance, 1.0f, 1e-6f);
        ASSERT_EQ(tick.advanced, 1u);
        ASSERT_EQ(tick.expired, 0u);
        ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view),
                  BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(view.position.e[2], 1.0f, 1e-6f);
        ASSERT_EQ(fixture.completions.count, 0u);

        ASSERT_EQ(advance_fixture(&fixture, 1.0f, 2u, 33333334u, &tick), BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(fixture.provider.last_distance, 1.0f, 1e-6f);
        ASSERT_EQ(tick.advanced, 1u);
        ASSERT_EQ(tick.expired, 0u);
        ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view),
                  BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(view.position.e[2], 2.0f, 1e-6f);
        ASSERT_EQ(fixture.completions.count, 0u);

        ASSERT_EQ(advance_fixture(&fixture, 1.0f, 3u, 50000001u, &tick), BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(fixture.provider.last_distance, 0.5f, 1e-6f);
        ASSERT_EQ(tick.advanced, 0u);
        ASSERT_EQ(tick.expired, 1u);
        ASSERT_EQ(tick.impacts, 0u);
        ASSERT_EQ(tick.blocked, 0u);
        ASSERT_EQ(fixture.completions.count, 1u);
        ASSERT_EQ(fixture.completions.last_id, 1u);
        ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_EXPIRED);
        u32 active = 99u;
        ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
                  BREAK_KERNEL_OK);
        ASSERT_EQ(active, 0u);
        ASSERT_EQ(target_health(&fixture), 100);
        projectile_fixture_destroy(&fixture);
    }
}

TEST(weapon_range_preserves_boundary_hit_and_block_priority) {
    const struct {
        FakeHitMode mode;
        f32 hit_distance;
        u32 impacts;
        u32 blocked;
        u32 expired;
        i32 health;
        BreakKernelProjectileCompletion completion;
    } cases[] = {
        {FAKE_HIT, 5.0f, 1u, 0u, 0u, 93, BREAK_KERNEL_PROJECTILE_IMPACT},
        {FAKE_HIT, 6.0f, 0u, 0u, 1u, 100, BREAK_KERNEL_PROJECTILE_EXPIRED},
        {FAKE_BLOCK, 5.0f, 0u, 1u, 0u, 100, BREAK_KERNEL_PROJECTILE_BLOCKED}
    };
    for (u32 case_index = 0u; case_index < sizeof(cases) / sizeof(cases[0]); ++case_index) {
        ProjectileFixture fixture;
        if (!projectile_fixture_init(&fixture, 1u)) {
            projectile_fixture_destroy(&fixture);
            ASSERT_TRUE(false);
        }
        fixture.kernel->weapons[1u].max_distance = 5.0f;
        fixture.provider.mode = cases[case_index].mode;
        fixture.provider.hit.distance = cases[case_index].hit_distance;
        fixture.provider.hit.point = vec3(0, 0, cases[case_index].hit_distance);
        if (cases[case_index].mode == FAKE_HIT) {
            fixture.provider.hit.target = fixture.target;
        }
        BreakKernelProjectileLaunch launch = valid_launch(&fixture);
        BreakKernelCombatShot shot;
        ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
                  BREAK_KERNEL_OK);
        BreakKernelProjectileTickResult tick;
        ASSERT_EQ(advance_fixture(&fixture, 1.0f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(fixture.provider.last_distance, 5.0f, 1e-6f);
        ASSERT_EQ(tick.impacts, cases[case_index].impacts);
        ASSERT_EQ(tick.blocked, cases[case_index].blocked);
        ASSERT_EQ(tick.expired, cases[case_index].expired);
        ASSERT_EQ(tick.advanced, 0u);
        ASSERT_EQ(tick.errors, 0u);
        ASSERT_EQ(target_health(&fixture), cases[case_index].health);
        ASSERT_EQ(fixture.completions.count, 1u);
        ASSERT_EQ(fixture.completions.last_id, 1u);
        ASSERT_EQ(fixture.completions.last_kind, cases[case_index].completion);
        u32 active = 99u;
        ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
                  BREAK_KERNEL_OK);
        ASSERT_EQ(active, 0u);
        projectile_fixture_destroy(&fixture);
    }
}

TEST(zero_weapon_range_preserves_legacy_and_inherited_velocity_is_capped) {
    {
        ProjectileFixture fixture;
        if (!projectile_fixture_init(&fixture, 1u)) {
            projectile_fixture_destroy(&fixture);
            ASSERT_TRUE(false);
        }
        fixture.kernel->weapons[1u].max_distance = 0.0f;
        BreakKernelProjectileLaunch launch = valid_launch(&fixture);
        launch.speed = 1.0f;
        launch.inherited_velocity = vec3(0, 0, 1);
        BreakKernelCombatShot shot;
        ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
                  BREAK_KERNEL_OK);
        BreakKernelProjectileTickResult tick;
        ASSERT_EQ(advance_fixture(&fixture, 1.0f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(fixture.provider.last_distance, 2.0f, 1e-6f);
        ASSERT_EQ(tick.advanced, 1u);
        ASSERT_EQ(tick.expired, 0u);
        ASSERT_EQ(tick.impacts, 0u);
        ASSERT_EQ(tick.blocked, 0u);
        ASSERT_EQ(tick.errors, 0u);
        BreakKernelProjectileView view;
        ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view),
                  BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(view.position.e[2], 2.0f, 1e-6f);
        ASSERT_EQ(fixture.completions.count, 0u);
        ASSERT_EQ(target_health(&fixture), 100);
        projectile_fixture_destroy(&fixture);
    }
    {
        ProjectileFixture fixture;
        if (!projectile_fixture_init(&fixture, 1u)) {
            projectile_fixture_destroy(&fixture);
            ASSERT_TRUE(false);
        }
        fixture.kernel->weapons[1u].max_distance = 1.5f;
        fixture.provider.mode = FAKE_HIT;
        fixture.provider.hit.target = fixture.target;
        fixture.provider.hit.distance = 2.0f;
        fixture.provider.hit.point = vec3(0, 0, 2);
        BreakKernelProjectileLaunch launch = valid_launch(&fixture);
        launch.speed = 1.0f;
        launch.inherited_velocity = vec3(0, 0, 1);
        BreakKernelCombatShot shot;
        ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
                  BREAK_KERNEL_OK);
        BreakKernelProjectileTickResult tick;
        ASSERT_EQ(advance_fixture(&fixture, 1.0f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(fixture.provider.last_distance, 1.5f, 1e-6f);
        ASSERT_EQ(tick.advanced, 0u);
        ASSERT_EQ(tick.expired, 1u);
        ASSERT_EQ(tick.impacts, 0u);
        ASSERT_EQ(tick.blocked, 0u);
        ASSERT_EQ(tick.errors, 0u);
        ASSERT_EQ(target_health(&fixture), 100);
        ASSERT_EQ(fixture.completions.count, 1u);
        ASSERT_EQ(fixture.completions.last_id, 1u);
        ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_EXPIRED);
        u32 active = 99u;
        ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
                  BREAK_KERNEL_OK);
        ASSERT_EQ(active, 0u);
        ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u,
                                              &(BreakKernelProjectileView){0}),
                  BREAK_KERNEL_STALE);
        projectile_fixture_destroy(&fixture);
    }
}

TEST(weapon_range_accumulation_does_not_stall_at_float_precision) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.kernel->weapons[1u].max_distance = 16777218.0f;
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    launch.origin = vec3(-11863284.0f, -11863284.0f, 0.0f);
    launch.direction = vec3(1.0f, 1.0f, 0.0f);
    launch.speed = 16777218.0f;
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OK);
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 1.0f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.advanced, 1u);
    ASSERT_EQ(tick.expired, 0u);
    ASSERT_EQ(tick.errors, 0u);
    ASSERT_FLOAT_EQ(fixture.provider.last_distance, 16777216.0f, 0.0f);
    ASSERT_EQ(fixture.completions.count, 0u);

    ASSERT_EQ(advance_fixture(&fixture, 0x1p-24f, 2u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.advanced, 1u);
    ASSERT_EQ(tick.expired, 0u);
    ASSERT_FLOAT_EQ(fixture.provider.last_distance, 1.0f, 0.0f);
    ASSERT_EQ(fixture.completions.count, 0u);

    ASSERT_EQ(advance_fixture(&fixture, 0x1p-24f, 3u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(tick.advanced, 0u);
    ASSERT_EQ(tick.expired, 1u);
    ASSERT_EQ(tick.errors, 0u);
    ASSERT_EQ(fixture.provider.calls, 3u);
    ASSERT_FLOAT_EQ(fixture.provider.last_distance, 1.0f, 0.0f);
    ASSERT_EQ(fixture.completions.count, 1u);
    ASSERT_EQ(fixture.completions.last_id, 1u);
    ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_EXPIRED);
    u32 active = 99u;
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
              BREAK_KERNEL_OK);
    ASSERT_EQ(active, 0u);
    ASSERT_EQ(advance_fixture(&fixture, 0x1p-24f, 4u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.provider.calls, 3u);
    ASSERT_EQ(fixture.completions.count, 1u);
    projectile_fixture_destroy(&fixture);
}

TEST(weapon_range_clamps_before_overflowing_segment_length) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.kernel->weapons[1u].max_distance = 5.0f;
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    launch.speed = 1e20f;
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OK);
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 1.0f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.provider.calls, 1u);
    ASSERT_FLOAT_EQ(fixture.provider.last_distance, 5.0f, 0.0f);
    ASSERT_EQ(tick.expired, 1u);
    ASSERT_EQ(tick.advanced, 0u);
    ASSERT_EQ(tick.errors, 0u);
    ASSERT_EQ(tick.first_error, BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.completions.count, 1u);
    ASSERT_EQ(fixture.completions.last_kind, BREAK_KERNEL_PROJECTILE_EXPIRED);
    ASSERT_EQ(target_health(&fixture), 100);
    u32 active = 99u;
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
              BREAK_KERNEL_OK);
    ASSERT_EQ(active, 0u);
    projectile_fixture_destroy(&fixture);
}

TEST(nonzero_segment_with_underflowed_squared_length_still_advances) {
    ProjectileFixture fixture;
    if (!projectile_fixture_init(&fixture, 1u)) {
        projectile_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.kernel->weapons[1u].max_distance = 5.0f;
    BreakKernelProjectileLaunch launch = valid_launch(&fixture);
    launch.speed = 1e-30f;
    BreakKernelCombatShot shot;
    ASSERT_EQ(break_kernel_projectile_fire(fixture.projectiles, &launch, &shot),
              BREAK_KERNEL_OK);
    BreakKernelProjectileTickResult tick;
    ASSERT_EQ(advance_fixture(&fixture, 1.0f, 1u, 16666667u, &tick), BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.provider.calls, 1u);
    ASSERT_TRUE(fixture.provider.last_distance > 0.0f);
    ASSERT_FLOAT_EQ(fixture.provider.last_distance, 1e-30f, 1e-45f);
    ASSERT_FLOAT_EQ(fixture.provider.last_direction.e[2], 1.0f, 0.0f);
    ASSERT_EQ(tick.advanced, 1u);
    ASSERT_EQ(tick.expired, 0u);
    ASSERT_EQ(tick.errors, 0u);
    ASSERT_EQ(fixture.completions.count, 0u);
    BreakKernelProjectileView view;
    ASSERT_EQ(break_kernel_projectile_get(fixture.projectiles, 1u, &view), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(view.position.e[2], 1e-30f, 0.0f);
    ASSERT_EQ(target_health(&fixture), 100);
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
RUN_TEST(advance_moves_and_sweeps_the_whole_segment);
RUN_TEST(actor_impact_damages_once_and_releases_the_slot);
RUN_TEST(projectile_damage_drop_threshold_equality_keeps_base_damage);
RUN_TEST(projectile_damage_drop_uses_distance_beyond_drop_origin);
RUN_TEST(projectile_damage_drop_preserves_original_direction_with_inherited_velocity);
RUN_TEST(projectile_damage_drop_floors_fractional_damage);
RUN_TEST(projectile_damage_drop_has_five_damage_minimum);
RUN_TEST(projectile_damage_drop_clamps_small_positive_remaining_damage);
RUN_TEST(projectile_damage_drop_small_base_damage_stays_unchanged_at_threshold);
RUN_TEST(projectile_damage_drop_small_base_damage_still_has_five_damage_minimum);
RUN_TEST(projectile_damage_drop_threshold_short_circuits_nonunit_direction);
RUN_TEST(projectile_damage_drop_threshold_rate_disables_drop);
RUN_TEST(projectile_damage_drop_negative_rate_disables_drop);
RUN_TEST(projectile_damage_drop_zero_rate_disables_drop);
RUN_TEST(projectile_damage_drop_rejects_every_nonfinite_hit_component_atomically);
RUN_TEST(projectile_damage_drop_miss_advances_without_damage_or_completion);
RUN_TEST(projectile_damage_drop_block_only_emits_blocked);
RUN_TEST(lifetime_expires_at_frame_start_before_another_segment);
RUN_TEST(expiry_wins_over_a_collision_at_the_deadline);
RUN_TEST(world_collision_blocks_without_actor_damage);
RUN_TEST(provider_failure_can_retry_without_another_ammo_commit);
RUN_TEST(nonfinite_movement_keeps_the_projectile_and_reports_an_error);
RUN_TEST(dead_shooter_damage_failure_does_not_move_or_rekill);
RUN_TEST(dead_target_impact_does_not_generate_a_second_death);
RUN_TEST(completion_cannot_reenter_advance_fire_or_clear);
RUN_TEST(invalid_advance_arguments_leave_state_and_output_unchanged);
RUN_TEST(weapon_range_clamps_large_steps_and_accumulates_across_ticks);
RUN_TEST(weapon_range_preserves_boundary_hit_and_block_priority);
RUN_TEST(zero_weapon_range_preserves_legacy_and_inherited_velocity_is_capped);
RUN_TEST(weapon_range_accumulation_does_not_stall_at_float_precision);
RUN_TEST(weapon_range_clamps_before_overflowing_segment_length);
RUN_TEST(nonzero_segment_with_underflowed_squared_length_still_advances);
TEST_MAIN_END()
