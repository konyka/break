#include "test_framework.h"
#include "../apps/core_app/core_app_combat.c"
#include <kernel/break_kernel_internal.h>

static BreakLagCompBox box_at_z(f32 z) {
    BreakLagCompBox box = {{-0.5f, -0.5f, z - 0.5f}, {0.5f, 0.5f, z + 0.5f}};
    return box;
}

typedef struct {
    PhysicsWorld *physics;
    CoreAppCombatScene *scene;
    PhysicsBodyHandle shooter_body;
    PhysicsBodyHandle target_body;
    Entity shooter;
    Entity target;
} SceneFixture;

static bool scene_fixture_init(SceneFixture *fixture) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->shooter.index = 1u;
    fixture->shooter.generation = 1u;
    fixture->target.index = 2u;
    fixture->target.generation = 1u;
    fixture->physics = physics_world_create(8u);
    fixture->scene = core_app_combat_scene_create(fixture->physics, 4u, 2u);
    if (!fixture->physics || !fixture->scene) return false;
    fixture->shooter_body = physics_body_create_capsule(fixture->physics, vec3(0,0,0),
                                                        0.5f, 0.5f, 1.0f, false, 0u);
    fixture->target_body = physics_body_create_capsule(fixture->physics, vec3(0,0,3),
                                                       0.5f, 0.5f, 1.0f, false, 0u);
    return physics_body_handle_is_valid(fixture->shooter_body) &&
           physics_body_handle_is_valid(fixture->target_body) &&
           core_app_combat_scene_bind(fixture->scene, 0u, fixture->shooter,
                                      fixture->shooter_body, 100u) &&
           core_app_combat_scene_bind(fixture->scene, 1u, fixture->target,
                                      fixture->target_body, 200u);
}

static void scene_fixture_destroy(SceneFixture *fixture) {
    core_app_combat_scene_destroy(fixture->scene);
    physics_world_destroy(fixture->physics);
}

TEST(current_tick_raycast_uses_real_bodies_and_ignores_the_shooter) {
    SceneFixture fixture;
    ASSERT_TRUE(scene_fixture_init(&fixture));
    BreakLagCompBox boxes[] = {box_at_z(0.0f), box_at_z(3.0f)};
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 10u, boxes, 2u));
    BreakKernelCombatHit hit;
    memset(&hit, 0, sizeof(hit));
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 10u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, fixture.target.index);
    ASSERT_EQ(hit.target.generation, fixture.target.generation);
    ASSERT_FLOAT_EQ(hit.distance, 4.5f, 0.01f);
    ASSERT_FLOAT_EQ(hit.point.e[2], 2.5f, 0.01f);
    scene_fixture_destroy(&fixture);
}

TEST(rewound_raycast_uses_the_target_box_from_the_view_tick) {
    SceneFixture fixture;
    ASSERT_TRUE(scene_fixture_init(&fixture));
    BreakLagCompBox boxes[] = {box_at_z(0.0f), box_at_z(3.0f)};
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 10u, boxes, 2u));
    fixture.physics->bodies[fixture.target_body.index].position = vec3(0,0,6);
    fixture.physics->bvh_dirty = true;
    boxes[1] = box_at_z(6.0f);
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 11u, boxes, 2u));

    BreakKernelCombatHit hit;
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 10u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, fixture.target.index);
    ASSERT_FLOAT_EQ(hit.point.e[2], 2.5f, 0.01f);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 11u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(hit.point.e[2], 5.5f, 0.01f);

    BreakKernelCombatHit before = hit;
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 12u, &hit),
              BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&hit, &before, sizeof(hit)) == 0);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 8u, &hit),
              BREAK_KERNEL_REJECTED);
    ASSERT_TRUE(memcmp(&hit, &before, sizeof(hit)) == 0);
    scene_fixture_destroy(&fixture);
}

TEST(scene_raycast_normalizes_direction_for_current_and_rewound_hits) {
    SceneFixture fixture;
    ASSERT_TRUE(scene_fixture_init(&fixture));
    BreakLagCompBox boxes[] = {box_at_z(0.0f), box_at_z(3.0f)};
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 10u, boxes, 2u));
    BreakKernelCombatHit hit;
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,2), 4.5f, 10u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, fixture.target.index);
    ASSERT_FLOAT_EQ(hit.distance, 4.5f, 0.01f);
    ASSERT_FLOAT_EQ(hit.point.e[2], 2.5f, 0.01f);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,2), 2.4f, 10u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, 0u);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,0.5f), 4.5f, 10u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, fixture.target.index);
    ASSERT_FLOAT_EQ(hit.distance, 4.5f, 0.01f);

    fixture.physics->bodies[fixture.target_body.index].position = vec3(0,0,6);
    fixture.physics->bvh_dirty = true;
    boxes[1] = box_at_z(6.0f);
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 11u, boxes, 2u));
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,2), 4.5f, 10u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, fixture.target.index);
    ASSERT_FLOAT_EQ(hit.distance, 4.5f, 0.01f);
    ASSERT_FLOAT_EQ(hit.point.e[2], 2.5f, 0.01f);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,2), 4.5f, 11u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, 0u);
    scene_fixture_destroy(&fixture);
}

TEST(scene_raycast_near_parallel_axes_match_current_and_rewound) {
    SceneFixture fixture;
    ASSERT_TRUE(scene_fixture_init(&fixture));
    fixture.physics->bodies[fixture.target_body.index].position = vec3(0.5f,0,3);
    fixture.physics->bodies[fixture.target_body.index].shape = SHAPE_BOX;
    fixture.physics->bodies[fixture.target_body.index].half_extent = vec3(0.5f,0.5f,0.5f);
    fixture.physics->bvh_dirty = true;
    BreakLagCompBox boxes[] = {
        box_at_z(0.0f), {{0.0f,-0.5f,2.5f}, {1.0f,0.5f,3.5f}}
    };
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 10u, boxes, 2u));
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 11u, boxes, 2u));
    BreakKernelCombatHit hit;
    for (u32 tick = 10u; tick <= 11u; ++tick) {
        ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                                vec3(-1e-30f,0,-2), vec3(1e-9f,0,1),
                                                10.0f, tick, &hit),
                  BREAK_KERNEL_OK);
        ASSERT_EQ(hit.target.index, fixture.target.index);
        ASSERT_FLOAT_EQ(hit.distance, 4.5f, 0.01f);
        ASSERT_FLOAT_EQ(hit.point.e[2], 2.5f, 0.01f);
    }
    scene_fixture_destroy(&fixture);
}

TEST(scene_rewound_raycast_uses_world_occluders_from_the_view_tick) {
    SceneFixture fixture;
    ASSERT_TRUE(scene_fixture_init(&fixture));
    BreakLagCompBox boxes[] = {box_at_z(0.0f), box_at_z(3.0f)};
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 10u, boxes, 2u));
    PhysicsBodyHandle wall = physics_body_create(fixture.physics, vec3(0,0,1),
                                                  vec3(1,1,0.1f), 0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(wall));
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 11u, boxes, 2u));
    BreakKernelCombatHit hit;
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 11u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, 0u);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 10u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, fixture.target.index);

    physics_body_park(fixture.physics, wall);
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 12u, boxes, 2u));
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 12u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, fixture.target.index);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 11u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, 0u);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 10u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, fixture.target.index);
    scene_fixture_destroy(&fixture);
}

TEST(scene_linked_vehicle_history_and_recycled_handles) {
    SceneFixture fixture;
    ASSERT_TRUE(scene_fixture_init(&fixture));
    PhysicsBodyHandle vehicle = physics_body_create(
        fixture.physics, vec3(0.0f, 0.0f, 1.0f), vec3(1.0f, 1.0f, 0.1f),
        0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(vehicle));
    fixture.scene->shooter_vehicle = vehicle;
    BreakLagCompBox boxes[] = {box_at_z(0.0f), box_at_z(3.0f)};
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 10u, boxes, 2u));
    BreakKernelCombatHit hit;
    memset(&hit, 0, sizeof(hit));
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 10u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, fixture.target.index);
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 11u, boxes, 2u));
    fixture.scene->shooter_vehicle = PHYSICS_BODY_HANDLE_INVALID;
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 12u, boxes, 2u));

    memset(&hit, 0, sizeof(hit));
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 10u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, fixture.target.index);
    memset(&hit, 0, sizeof(hit));
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 12u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(hit.blocked);

    fixture.scene->shooter_vehicle = vehicle;
    physics_body_park(fixture.physics, vehicle);
    PhysicsBodyHandle replacement = physics_body_create(
        fixture.physics, vec3(0.0f, 0.0f, 1.0f), vec3(1.0f, 1.0f, 0.1f),
        0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(replacement));
    ASSERT_EQ(replacement.index, vehicle.index);
    ASSERT_NEQ(replacement.generation, vehicle.generation);
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 13u, boxes, 2u));
    memset(&hit, 0, sizeof(hit));
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 13u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(hit.blocked);

    fixture.scene->shooter_vehicle = replacement;
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 14u, boxes, 2u));
    memset(&hit, 0, sizeof(hit));
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 14u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, fixture.target.index);
    scene_fixture_destroy(&fixture);
}

TEST(scene_raycast_distinguishes_miss_and_world_collision) {
    SceneFixture fixture;
    ASSERT_TRUE(scene_fixture_init(&fixture));
    BreakLagCompBox boxes[] = {box_at_z(0.0f), box_at_z(3.0f)};
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 7u, boxes, 2u));
    PhysicsBodyHandle wall = physics_body_create(fixture.physics, vec3(0,0,1),
                                                  vec3(1,1,0.1f), 0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(wall));
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 8u, boxes, 2u));
    BreakKernelCombatHit hit;
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 8u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, 0u);
    ASSERT_TRUE(hit.blocked);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,-1), 10.0f, 7u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, 0u);
    ASSERT_FALSE(hit.blocked);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,-1), 10.0f, 8u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, 0u);
    ASSERT_FALSE(hit.blocked);
    scene_fixture_destroy(&fixture);
}

TEST(scene_miss_and_invalid_calls_have_explicit_results) {
    SceneFixture fixture;
    ASSERT_TRUE(scene_fixture_init(&fixture));
    BreakLagCompBox boxes[] = {box_at_z(0.0f), box_at_z(3.0f)};
    ASSERT_TRUE(core_app_combat_scene_record(fixture.scene, 7u, boxes, 2u));
    BreakKernelCombatHit hit;
    memset(&hit, 0x5a, sizeof(hit));
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,-1), 10.0f, 7u, &hit),
              BREAK_KERNEL_OK);
    ASSERT_EQ(hit.target.index, 0u);
    ASSERT_EQ(hit.target.generation, 0u);

    BreakKernelCombatHit before = hit;
    Entity unknown = {99u, 1u};
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, unknown,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 7u, &hit),
              BREAK_KERNEL_STALE);
    ASSERT_TRUE(memcmp(&hit, &before, sizeof(hit)) == 0);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(NAN,0,0), vec3(0,0,1), 10.0f, 7u, &hit),
              BREAK_KERNEL_INVALID);
    ASSERT_TRUE(memcmp(&hit, &before, sizeof(hit)) == 0);
    ASSERT_EQ(core_app_combat_scene_raycast(fixture.scene, fixture.shooter,
                                            vec3(0,0,-2), vec3(0,0,1), 10.0f, 7u, NULL),
              BREAK_KERNEL_INVALID);
    scene_fixture_destroy(&fixture);
}

TEST(scene_binding_and_record_reject_ambiguous_or_invalid_state) {
    PhysicsWorld *physics = physics_world_create(8u);
    ASSERT_NOT_NULL(physics);
    CoreAppCombatScene *scene = core_app_combat_scene_create(physics, 4u, 2u);
    ASSERT_NOT_NULL(scene);
    PhysicsBodyHandle body = physics_body_create_capsule(physics, vec3(0,0,0),
                                                         0.5f, 0.5f, 1.0f, false, 0u);
    Entity entity = {1u, 1u};
    ASSERT_TRUE(core_app_combat_scene_bind(scene, 0u, entity, body, 100u));
    ASSERT_FALSE(core_app_combat_scene_bind(scene, 0u, entity, body, 100u));
    ASSERT_FALSE(core_app_combat_scene_bind(scene, 1u, entity, body, 100u));
    ASSERT_FALSE(core_app_combat_scene_bind(scene, 2u, entity, body, 200u));
    ASSERT_FALSE(core_app_combat_scene_bind(scene, 1u, entity, body, 0u));
    ASSERT_FALSE(core_app_combat_scene_record(scene, 1u, NULL, 1u));
    BreakLagCompBox invalid = {{0.0f, 0.0f, 0.0f}, {NAN, 0.0f, 0.0f}};
    ASSERT_FALSE(core_app_combat_scene_record(scene, 1u, &invalid, 1u));
    ASSERT_EQ(break_lag_comp_current_tick(NULL), 0u);
    core_app_combat_scene_destroy(scene);
    core_app_combat_scene_destroy(NULL);
    physics_world_destroy(physics);
    ASSERT_TRUE(core_app_combat_scene_create(NULL, 4u, 2u) == NULL);
}

#ifdef BREAK_ENABLE_SNOWFLAKE
#include <network/break_combat_session.h>
#include <network/break_online_aspect_replication.h>

#define COMBAT_CONNECTION 41u
#define COMBAT_LEVEL 3u

typedef struct {
    World *world;
    BreakKernel *kernel;
    PhysicsWorld *physics;
    BreakSessionManager *manager;
    BreakAspectStore *store;
    BreakSpatialIndex *index;
    BreakAspectReplication *aspects;
    BreakOnlineHandle objects[2];
    CoreAppCombatTransport transport;
    CoreAppCombatRuntime *runtime;
    u64 level;
    Entity user;
    Entity chaser;
} RuntimeFixture;

static Entity runtime_actor(BreakKernel *kernel, Vec3 position) {
    ComponentType component = BREAK_KERNEL_POSITION_COMPONENT;
    BreakKernelClassDesc desc = {"pawn", &component, 1u, NULL};
    u32 class_id = 0u;
    Entity entity = ENTITY_NULL;
    BreakKernelError result = break_kernel_register_class(kernel, &desc, &class_id);
    if (result == BREAK_KERNEL_REJECTED) class_id = 1u;
    else if (result != BREAK_KERNEL_OK) return ENTITY_NULL;
    BreakKernelSpawn spawn;
    memset(&spawn, 0, sizeof(spawn));
    spawn.class_id = class_id;
    spawn.position = position;
    if (break_kernel_spawn(kernel, &spawn, &entity) != BREAK_KERNEL_OK) return ENTITY_NULL;
    return entity;
}

static BreakRuntimeError ignore_fragment(void *user, u64 connection_id,
                                         const BreakReplicationFragment *fragment) {
    (void)user;
    (void)connection_id;
    (void)fragment;
    return BREAK_RUNTIME_OK;
}

static bool runtime_fixture_init_mode(RuntimeFixture *fixture, bool projectile,
                                      f32 damage_drop, f32 minimum_distance) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->world = world_create();
    if (!fixture->world) return false;
    world_register_component(fixture->world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    fixture->kernel = break_kernel_create(fixture->world, NULL);
    fixture->physics = physics_world_create(8u);
    BreakSessionConfig session_config = {0};
    fixture->manager = break_session_manager_create(&session_config);
    if (!fixture->kernel || !fixture->physics || !fixture->manager ||
        !break_session_manager_bind(fixture->manager, COMBAT_CONNECTION) ||
        !break_session_manager_begin_auth(fixture->manager, COMBAT_CONNECTION) ||
        !break_session_manager_auth_succeeded(fixture->manager, COMBAT_CONNECTION)) {
        return false;
    }
    BreakAspectStoreConfig store_config = {4u, 16u, 1024u, false};
    if (break_aspect_store_create(&store_config, &fixture->store) != BREAK_RUNTIME_OK) return false;
    for (u32 id = 1u; id <= 8u; ++id) {
        BreakAspectSchema schema = {id, 1u, id == 7u ? BREAK_ASPECT_I32 : BREAK_ASPECT_U32, 4u};
        if (id >= 3u && id <= 5u) schema.type = BREAK_ASPECT_F32;
        if (break_aspect_schema_register(fixture->store, &schema) != BREAK_RUNTIME_OK) return false;
    }
    fixture->index = break_spatial_index_create(16.0f);
    BreakAspectReplicationConfig replication_config;
    memset(&replication_config, 0, sizeof(replication_config));
    replication_config.max_connections = 2u;
    replication_config.max_objects = 4u;
    replication_config.max_packet_bytes = 1024u;
    replication_config.max_fragments = 8u;
    replication_config.send = ignore_fragment;
    if (!fixture->index || break_aspect_replication_create(&replication_config, fixture->store,
                                                           fixture->index, &fixture->aspects) !=
                               BREAK_RUNTIME_OK) return false;
    BreakOnlineHandle reserved;
    if (break_aspect_object_create(fixture->store, &reserved) != BREAK_RUNTIME_OK) return false;
    for (u32 i = 0u; i < 2u; ++i) {
        BreakReplicationObject desc;
        memset(&desc, 0, sizeof(desc));
        desc.flags = BREAK_AOI_OBJECT_ALWAYS_RELEVANT;
        desc.priority = i;
        if (break_aspect_object_register(fixture->aspects, &desc, &fixture->objects[i]) !=
            BREAK_RUNTIME_OK) return false;
    }
    fixture->user = runtime_actor(fixture->kernel, vec3(0.0f, 0.0f, 0.0f));
    fixture->chaser = runtime_actor(fixture->kernel, vec3(0.0f, 0.0f, 3.0f));
    fixture->transport.sessions = fixture->manager;
    fixture->transport.reactor = NULL;
    fixture->transport.aspects = fixture->aspects;
    fixture->transport.aspect_objects = fixture->objects;
    fixture->transport.projectile = projectile;
    fixture->transport.projectile_damage_drop_per_meter = damage_drop;
    fixture->transport.projectile_damage_drop_min_distance = minimum_distance;
    fixture->runtime = core_app_combat_create(&fixture->transport);
    fixture->level = COMBAT_LEVEL;
    return entity_valid(fixture->user) && entity_valid(fixture->chaser) && fixture->runtime;
}

static bool runtime_fixture_init(RuntimeFixture *fixture) {
    return runtime_fixture_init_mode(fixture, false, 0.0f, 0.0f);
}

static bool runtime_fixture_init_projectile(RuntimeFixture *fixture) {
    return runtime_fixture_init_mode(fixture, true, 0.0f, 0.0f);
}

static bool runtime_fixture_init_projectile_drop(RuntimeFixture *fixture, f32 damage_drop,
                                                 f32 minimum_distance) {
    return runtime_fixture_init_mode(fixture, true, damage_drop, minimum_distance);
}

static void runtime_fixture_destroy(RuntimeFixture *fixture) {
    core_app_combat_destroy(fixture->runtime);
    break_session_manager_destroy(fixture->manager);
    break_aspect_replication_destroy(fixture->aspects);
    break_spatial_index_destroy(fixture->index);
    break_aspect_store_destroy(fixture->store);
    physics_world_destroy(fixture->physics);
    break_kernel_destroy(fixture->kernel);
    world_destroy(fixture->world);
}

static bool runtime_deliver_ray(RuntimeFixture *fixture, u64 sequence, u64 view_tick,
                                u32 adapter_sequence, Vec3 origin, f32 max_distance) {
    BreakCombatFireRequest request;
    memset(&request, 0, sizeof(request));
    request.sequence = sequence;
    request.level_generation = fixture->level;
    request.view_tick = view_tick;
    request.origin = origin;
    request.direction = vec3(0.0f, 0.0f, 1.0f);
    request.max_distance = max_distance;
    u8 bytes[BREAK_COMBAT_FIRE_BYTES];
    if (break_combat_fire_encode(&request, bytes, sizeof(bytes)) != BREAK_COMBAT_WIRE_OK) {
        return false;
    }
    BreakNetEvent event;
    memset(&event, 0, sizeof(event));
    event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    event.connection_key = COMBAT_CONNECTION;
    event.message.message_id = BREAK_NET_MESSAGE_ID_COMBAT_FIRE;
    event.message.protocol_version = 1u;
    event.message.sequence = adapter_sequence;
    event.message.data = bytes;
    event.message.size = sizeof(bytes);
    return break_session_manager_apply_adapter_event(fixture->manager, &event);
}

static bool runtime_deliver(RuntimeFixture *fixture, u64 sequence, u64 view_tick,
                            u32 adapter_sequence) {
    return runtime_deliver_ray(fixture, sequence, view_tick, adapter_sequence,
                               vec3(0.0f, 0.0f, 0.0f), 100.0f);
}

static i32 runtime_health(RuntimeFixture *fixture, u32 object) {
    i32 health = -1;
    if (break_aspect_get_i32(fixture->store, fixture->objects[object], 7u, &health) !=
        BREAK_RUNTIME_OK) return -1;
    return health;
}

TEST(runtime_binds_real_actors_proxies_and_aspect_health) {
    ASSERT_FALSE(core_app_combat_open(NULL, COMBAT_CONNECTION));
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_EQ(runtime_health(&fixture, 0u), 100);
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    u32 ammo = 0u;
    ASSERT_EQ(break_kernel_weapon_ammo(fixture.kernel, fixture.user, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(ammo, 32u);
    ASSERT_EQ(break_kernel_weapon_ammo(fixture.kernel, fixture.chaser, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(ammo, 32u);
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 1u));
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.chaser, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 100);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.chaser, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 93);
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_EQ(break_kernel_weapon_ammo(fixture.kernel, fixture.user, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(ammo, 31u);
    for (u64 sequence = 2u; sequence <= 15u; ++sequence) {
        ASSERT_TRUE(runtime_deliver(&fixture, sequence, sequence, (u32)sequence));
        ASSERT_TRUE(core_app_combat_tick(fixture.runtime, (u32)sequence));
    }
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.chaser, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, -5);
    ASSERT_EQ(runtime_health(&fixture, 1u), -5);
    u32 flags = 0u;
    ASSERT_EQ(break_aspect_get_u32(fixture.store, fixture.objects[1], 8u, &flags),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(flags, 1u);
    ASSERT_FALSE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(break_session_manager_bind(fixture.manager, COMBAT_CONNECTION + 1u));
    ASSERT_TRUE(break_session_manager_begin_auth(fixture.manager, COMBAT_CONNECTION + 1u));
    ASSERT_TRUE(break_session_manager_auth_succeeded(fixture.manager, COMBAT_CONNECTION + 1u));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION + 1u));
    ASSERT_FALSE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION + 1u));
    ASSERT_TRUE(break_session_manager_bind(fixture.manager, COMBAT_CONNECTION + 2u));
    ASSERT_TRUE(break_session_manager_begin_auth(fixture.manager, COMBAT_CONNECTION + 2u));
    ASSERT_TRUE(break_session_manager_auth_succeeded(fixture.manager, COMBAT_CONNECTION + 2u));
    ASSERT_FALSE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION + 2u));
    core_app_combat_close(fixture.runtime, COMBAT_CONNECTION);
    ASSERT_FALSE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION + 1u));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    core_app_combat_close(fixture.runtime, COMBAT_CONNECTION + 1u);
    core_app_combat_close(fixture.runtime, COMBAT_CONNECTION);
    core_app_combat_unbind(fixture.runtime, COMBAT_LEVEL + 1u);
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    core_app_combat_close(fixture.runtime, COMBAT_CONNECTION);
    core_app_combat_unbind(fixture.runtime, COMBAT_LEVEL);
    ASSERT_FALSE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_level_rebinding_drops_old_requests_and_uses_new_positions) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding initial = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &initial));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 1u));
    World *new_world = world_create();
    ASSERT_NOT_NULL(new_world);
    world_register_component(new_world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    BreakKernel *new_kernel = break_kernel_create(new_world, NULL);
    PhysicsWorld *new_physics = physics_world_create(8u);
    ASSERT_NOT_NULL(new_kernel);
    ASSERT_NOT_NULL(new_physics);
    Entity new_user = runtime_actor(new_kernel, vec3(0.0f, 0.0f, 0.0f));
    Entity new_target = runtime_actor(new_kernel, vec3(0.0f, 0.0f, 6.0f));
    CoreAppCombatBinding replacement = {
        .actors = new_kernel, .physics = new_physics, .user = new_user,
        .chaser = new_target, .level_generation = 4u
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &replacement));
    i32 old_health = -1;
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.chaser, &old_health),
              BREAK_KERNEL_OK);
    ASSERT_EQ(old_health, 100);
    break_kernel_destroy(fixture.kernel);
    world_destroy(fixture.world);
    physics_world_destroy(fixture.physics);
    fixture.world = new_world;
    fixture.kernel = new_kernel;
    fixture.physics = new_physics;
    fixture.user = new_user;
    fixture.chaser = new_target;
    fixture.level = 4u;
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 2u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(new_kernel, new_target, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 93);
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    ASSERT_TRUE(runtime_deliver_ray(&fixture, 2u, 2u, 3u, vec3(0.0f, 0.0f, 7.0f), 1.0f));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 2u));
    ASSERT_EQ(break_kernel_combat_health(new_kernel, new_target, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 86);
    core_app_combat_unbind(fixture.runtime, 4u);
    ASSERT_FALSE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_binding_uses_authoritative_position_when_component_is_absent) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    world_remove_component(fixture.world, fixture.chaser, BREAK_KERNEL_POSITION_COMPONENT);
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    binding.user_position = vec3(0.0f, 0.0f, 0.0f);
    binding.chaser_position = vec3(0.0f, 0.0f, 3.0f);
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.chaser, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 93);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_hitscan_fires_from_the_authoritative_user_eye) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver_ray(&fixture, 1u, 1u, 1u, vec3(0.0f, 0.0f, 5.0f), 1.0f));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.chaser, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 93);
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    CoreAppCombatStats stats;
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.accepted, 1u);
    ASSERT_EQ(stats.session.rejected, 0u);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_hitscan_eye_height_reaches_a_target_the_feet_line_misses) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    world_remove_component(fixture.world, fixture.user, BREAK_KERNEL_POSITION_COMPONENT);
    world_remove_component(fixture.world, fixture.chaser, BREAK_KERNEL_POSITION_COMPONENT);
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    binding.user_position = vec3(3.0f, 2.0f, -4.0f);
    binding.chaser_position = vec3(3.0f, 3.15f, -2.0f);
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver_ray(&fixture, 1u, 1u, 1u, vec3(3.0f, 2.25f, 5.0f), 1.0f));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.chaser, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 93);
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    CoreAppCombatStats stats;
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.accepted, 1u);
    ASSERT_EQ(stats.session.rejected, 0u);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_shooter_origin_accepts_only_the_bound_user) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    binding.user_position = vec3(-1.5f, 2.0f, 4.0f);
    binding.chaser_position = vec3(0.0f, 0.0f, 3.0f);
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    Vec3 origin = vec3(9.0f, 9.0f, 9.0f);
    ASSERT_EQ(runtime_shooter_origin(fixture.runtime, fixture.user, &origin), BREAK_KERNEL_OK);
    ASSERT_TRUE(origin.e[0] == -1.5f && origin.e[1] == 2.25f && origin.e[2] == 4.0f);
    Entity stale = fixture.user;
    stale.generation += 1u;
    origin = vec3(9.0f, 9.0f, 9.0f);
    ASSERT_EQ(runtime_shooter_origin(fixture.runtime, fixture.chaser, &origin),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(runtime_shooter_origin(fixture.runtime, stale, &origin), BREAK_KERNEL_INVALID);
    ASSERT_EQ(runtime_shooter_origin(fixture.runtime, ENTITY_NULL, &origin),
              BREAK_KERNEL_INVALID);
    ASSERT_EQ(runtime_shooter_origin(NULL, fixture.user, &origin), BREAK_KERNEL_INVALID);
    ASSERT_EQ(runtime_shooter_origin(fixture.runtime, fixture.user, NULL), BREAK_KERNEL_INVALID);
    ASSERT_TRUE(origin.e[0] == 9.0f && origin.e[1] == 9.0f && origin.e[2] == 9.0f);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_binding_failure_parks_partial_proxies_before_retry) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    PhysicsWorld *too_small = physics_world_create(1u);
    ASSERT_NOT_NULL(too_small);
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = too_small, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_FALSE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(physics_body_is_parked(&too_small->bodies[0]));
    physics_world_destroy(too_small);
    binding.physics = fixture.physics;
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_EQ(runtime_health(&fixture, 0u), 100);
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_weapon_failure_restores_actor_state_and_allows_retry) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelItemDesc ammo = {1u, 1000u};
    BreakKernelWeaponDesc other = {2u, 1u, 1u, 1u, 0u, 1u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    ASSERT_EQ(break_kernel_item_define(fixture.kernel, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_define(fixture.kernel, &other), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_equip(fixture.kernel, fixture.user, 2u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(fixture.kernel, fixture.user, UINT32_MAX),
              BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_unequip(fixture.kernel, fixture.user), BREAK_KERNEL_OK);
    u32 slot = break_kernel_actor_slot(fixture.kernel, fixture.user);
    ASSERT_NEQ(slot, UINT32_MAX);
    BreakKernelActor before = fixture.kernel->actors[slot];
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_FALSE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(memcmp(&fixture.kernel->actors[slot], &before, sizeof(before)) == 0);
    ASSERT_EQ(fixture.kernel->inventories[(usize)slot * (BREAK_KERNEL_MAX_ITEMS + 1u) + 1u],
              0u);
    ASSERT_EQ(fixture.kernel->weapons[1].weapon_id, 0u);
    binding.user = runtime_actor(fixture.kernel, vec3(0.0f, 0.0f, 0.0f));
    ASSERT_TRUE(entity_valid(binding.user));
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    u32 magazine = 0u;
    ASSERT_EQ(break_kernel_weapon_ammo(fixture.kernel, binding.user, &magazine),
              BREAK_KERNEL_OK);
    ASSERT_EQ(magazine, 32u);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_reports_aspect_failure_without_rolling_back_damage) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_EQ(break_aspect_object_destroy(fixture.store, fixture.objects[1]), BREAK_RUNTIME_OK);
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 1u));
    ASSERT_FALSE(core_app_combat_tick(fixture.runtime, 1u));
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.chaser, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 93);
    CoreAppCombatStats stats;
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    /* SHOT and DAMAGE each attempt the same invalid target. */
    ASSERT_EQ(stats.aspect_errors, 2u);
    ASSERT_EQ(stats.session.accepted, 1u);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_weapon_registers_authoritative_max_distance) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    f32 max_distance = 0.0f;
    ASSERT_EQ(break_kernel_weapon_max_distance(fixture.kernel, fixture.user, &max_distance),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(max_distance, 2000.0f, 1e-6f);
    max_distance = 0.0f;
    ASSERT_EQ(break_kernel_weapon_max_distance(fixture.kernel, fixture.chaser, &max_distance),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(max_distance, 2000.0f, 1e-6f);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_projectile_damage_drop_configuration) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.transport.projectile_damage_drop_per_meter = 1.0f;
    ASSERT_TRUE(core_app_combat_create(&fixture.transport) == NULL);
    fixture.transport.projectile = true;
    fixture.transport.projectile_damage_drop_per_meter = NAN;
    ASSERT_TRUE(core_app_combat_create(&fixture.transport) == NULL);
    fixture.transport.projectile_damage_drop_per_meter = 0.0f;
    fixture.transport.projectile_damage_drop_min_distance = INFINITY;
    ASSERT_TRUE(core_app_combat_create(&fixture.transport) == NULL);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_projectile_delays_hit_and_preserves_pending_state) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init_projectile(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    CoreAppCombatStats stats;
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectiles_launched, 1u);
    ASSERT_EQ(stats.session.projectile_impacts, 0u);
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_EQ(stats.session.projectiles_launched, 1u);
    ASSERT_FALSE(core_app_combat_tick(fixture.runtime, UINT64_MAX));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 2u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 3u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectile_impacts, 1u);
    ASSERT_EQ(stats.session.projectile_errors, 0u);
    u32 ammo = 0u;
    ASSERT_EQ(break_kernel_weapon_ammo(fixture.kernel, fixture.user, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(ammo, 31u);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 4u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectile_impacts, 1u);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_projectile_damage_drop_clamps_real_capsule_damage) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init_projectile_drop(&fixture, 1000.0f, 0.0f)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 2u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 3u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 95);
    CoreAppCombatStats stats;
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectile_impacts, 1u);
    ASSERT_EQ(stats.session.projectile_errors, 0u);
    u32 ammo = 0u;
    ASSERT_EQ(break_kernel_weapon_ammo(fixture.kernel, fixture.user, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(ammo, 31u);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 4u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 95);
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectile_impacts, 1u);
    ASSERT_EQ(stats.session.projectile_errors, 0u);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_projectile_from_seated_user_ignores_only_linked_vehicle) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init_projectile(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    PhysicsBodyHandle chassis = physics_body_create(
        fixture.physics, vec3(0.0f, 0.25f, 0.0f), vec3(0.9f, 0.35f, 1.8f),
        800.0f, false, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(chassis));
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL,
        .user_in_vehicle = true, .vehicle_body = chassis
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 2u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 3u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    CoreAppCombatStats stats;
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectile_impacts, 1u);
    ASSERT_EQ(stats.session.projectile_blocked, 0u);

    PhysicsBodyHandle wall = physics_body_create(
        fixture.physics, vec3(0.0f, 0.0f, 1.0f), vec3(1.0f, 1.0f, 0.1f),
        0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(wall));
    ASSERT_TRUE(runtime_deliver(&fixture, 2u, 4u, 2u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 4u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 5u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectile_blocked, 1u);

    physics_body_park(fixture.physics, wall);
    binding.user_in_vehicle = false;
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(runtime_deliver(&fixture, 3u, 6u, 3u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 6u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 7u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 8u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectiles_launched, 3u);
    ASSERT_EQ(stats.session.projectile_impacts, 1u);
    ASSERT_EQ(stats.session.projectile_blocked, 2u);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_projectile_world_wall_blocks_then_reuses_capacity) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init_projectile(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    PhysicsBodyHandle wall = physics_body_create(fixture.physics, vec3(0,0,1),
                                                  vec3(1,1,0.1f), 0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(wall));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 2u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    CoreAppCombatStats stats;
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectile_blocked, 1u);
    ASSERT_EQ(stats.session.projectile_impacts, 0u);
    physics_body_park(fixture.physics, wall);
    ASSERT_TRUE(runtime_deliver(&fixture, 2u, 3u, 2u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 3u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 4u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 5u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectiles_launched, 2u);
    ASSERT_EQ(stats.session.projectile_blocked, 1u);
    ASSERT_EQ(stats.session.projectile_impacts, 1u);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_projectile_inherits_authoritative_shooter_velocity) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init_projectile(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    Vec3 *user_position = world_get_component(fixture.world, fixture.user,
                                              BREAK_KERNEL_POSITION_COMPONENT);
    ASSERT_NOT_NULL(user_position);
    user_position->e[2] = 1.0f;
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 2u, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 2u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 3u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    CoreAppCombatStats stats;
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectiles_launched, 1u);
    ASSERT_EQ(stats.session.projectile_impacts, 1u);
    runtime_fixture_destroy(&fixture);
}

/* The zero-cooldown SCAR receives one post-shot update, then stops until another shot. */
TEST(runtime_weapon_spread_updates_once_after_zero_cooldown_shot) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    core_app_combat_destroy(fixture.runtime);
    fixture.transport.weapon_spread = true;
    fixture.transport.spread_seed = 3u;
    fixture.runtime = core_app_combat_create(&fixture.transport);
    ASSERT_NOT_NULL(fixture.runtime);
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    f32 spread = -1.0f;
    ASSERT_EQ(break_kernel_weapon_spread(fixture.kernel, fixture.user, vec3(0, 0, 0), &spread),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 1.5f, 0.0f);
    ASSERT_EQ(break_kernel_weapon_spread(fixture.kernel, fixture.user, vec3(0, 0, 2.0f), &spread),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 1.5f + 3.0f, 1e-6f);
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 2u));
    ASSERT_EQ(break_kernel_weapon_spread(fixture.kernel, fixture.user, vec3(0, 0, 0), &spread),
              BREAK_KERNEL_OK);
    f32 frame = 1.0f / 60.0f;
    ASSERT_FLOAT_EQ(spread, 1.5f + 0.8f - frame * 1.5f / 1.25f, 1e-5f);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 3u));
    ASSERT_EQ(break_kernel_weapon_spread(fixture.kernel, fixture.user, vec3(0, 0, 0), &spread),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 1.5f + 0.8f - frame * 1.5f / 1.25f, 1e-5f);
    CoreAppCombatStats stats;
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.accepted, 1u);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_weapon_clock_advances_for_each_accepted_shot) {
    for (u32 projectile = 0u; projectile < 2u; ++projectile) {
        RuntimeFixture fixture;
        ASSERT_TRUE(runtime_fixture_init_mode(&fixture, projectile != 0u, 0.0f, 0.0f));
        core_app_combat_destroy(fixture.runtime);
        fixture.transport.weapon_spread = true;
        fixture.transport.spread_seed = 3u;
        fixture.runtime = core_app_combat_create(&fixture.transport);
        ASSERT_NOT_NULL(fixture.runtime);
        CoreAppCombatBinding binding = {
            .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
            .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
        };
        ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
        ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
        f32 spread = -1.0f;
        for (u64 shot = 1u; shot <= 3u; ++shot) {
            ASSERT_TRUE(runtime_deliver(&fixture, shot, shot, (u32)shot));
            ASSERT_TRUE(core_app_combat_tick(fixture.runtime, (u32)shot));
            ASSERT_EQ(break_kernel_weapon_spread(fixture.kernel, fixture.user, vec3(0, 0, 0), &spread),
                      BREAK_KERNEL_OK);
            f32 frame = 1.0f / 60.0f;
            f32 expected = shot == 1u ? 1.5f + 0.8f - frame * 1.5f / 1.25f : 3.0f;
            ASSERT_FLOAT_EQ(spread, expected, 1e-5f);
        }
        CoreAppCombatStats stats;
        ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
        ASSERT_EQ(stats.session.accepted, 3u);
        runtime_fixture_destroy(&fixture);
    }
}

/* Hitscan spread includes the User speed term: the runtime measures the
 * User velocity from consecutive combat ticks whenever spread is enabled,
 * not only for projectiles, and hands it to the Session. */
TEST(runtime_hitscan_spread_uses_measured_user_velocity) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    core_app_combat_destroy(fixture.runtime);
    fixture.transport.weapon_spread = true;
    fixture.runtime = core_app_combat_create(&fixture.transport);
    ASSERT_NOT_NULL(fixture.runtime);
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    Vec3 *user_position = world_get_component(fixture.world, fixture.user,
                                              BREAK_KERNEL_POSITION_COMPONENT);
    ASSERT_NOT_NULL(user_position);
    user_position->e[0] = 0.1f;
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 2u));
    Vec3 velocity = vec3(-1, -1, -1);
    ASSERT_TRUE(core_app_combat_user_velocity(fixture.runtime, &velocity));
    ASSERT_FLOAT_EQ(velocity.e[0], 0.1f * 60.0f, 1e-3f);
    ASSERT_EQ(velocity.e[1], 0.0f);
    ASSERT_EQ(velocity.e[2], 0.0f);
    runtime_fixture_destroy(&fixture);
}

/* The binding carries the User's in-air time; with spread enabled the
 * runtime reports it to the Session and the rifle uses the CSingle default
 * spread_jump_m 1.5 (SCAR.xml does not override it). */
TEST(runtime_spread_uses_bound_user_in_air_time) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    core_app_combat_destroy(fixture.runtime);
    fixture.transport.weapon_spread = true;
    fixture.runtime = core_app_combat_create(&fixture.transport);
    ASSERT_NOT_NULL(fixture.runtime);
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL, .user_in_air = 0.25f
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    f32 in_air = -1.0f;
    ASSERT_TRUE(core_app_combat_user_in_air(fixture.runtime, &in_air));
    ASSERT_EQ(in_air, 0.25f);
    f32 spread = -1.0f;
    ASSERT_EQ(break_kernel_weapon_spread_in_air(fixture.kernel, fixture.user, vec3(0, 0, 0),
                                                in_air, &spread), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 1.5f * 1.5f, 1e-6f);
    binding.user_in_air = 0.0f;
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_user_in_air(fixture.runtime, &in_air));
    ASSERT_EQ(in_air, 0.0f);
    runtime_fixture_destroy(&fixture);
}

/* A User seated in the vehicle is not in the air for the spread
 * (CSingle::GetSpread: inAir requires no linked vehicle). The binding
 * carries the vehicle flag and the runtime reports it to the Session. */
TEST(runtime_spread_state_reports_bound_vehicle_seat) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    core_app_combat_destroy(fixture.runtime);
    fixture.transport.weapon_spread = true;
    fixture.runtime = core_app_combat_create(&fixture.transport);
    ASSERT_NOT_NULL(fixture.runtime);
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL, .user_in_air = 0.25f,
        .user_in_vehicle = true
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    BreakCombatSpreadState state;
    memset(&state, 0, sizeof(state));
    ASSERT_TRUE(core_app_combat_user_spread_state(fixture.runtime, &state));
    ASSERT_TRUE(state.in_vehicle);
    ASSERT_EQ(state.stance, BREAK_KERNEL_STANCE_STAND);
    ASSERT_FALSE(state.zero_g);
    BreakKernelSpreadInput input;
    memset(&input, 0, sizeof(input));
    input.in_air_seconds = 0.25f;
    input.in_vehicle = state.in_vehicle;
    f32 spread = -1.0f;
    ASSERT_EQ(break_kernel_weapon_spread_full(fixture.kernel, fixture.user, &input, &spread),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 1.5f, 1e-6f);
    binding.user_in_vehicle = false;
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_user_spread_state(fixture.runtime, &state));
    ASSERT_FALSE(state.in_vehicle);
    runtime_fixture_destroy(&fixture);
}

/* InstantAction.Server:RequestRevive revives a dead actor once it has been
 * dead for more than 2.5 s. With auto_revive the runtime revives the Chaser
 * on the first combat tick more than 150 ticks (2.5 s at 60 Hz) after its
 * death, restoring full health and the Aspect; without it the Chaser stays
 * dead. */
static void revive_run(bool auto_revive, i32 *health_at_150, i32 *health_at_151,
                       u32 *out_ok) {
    RuntimeFixture fixture;
    *out_ok = 0u;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        return;
    }
    core_app_combat_destroy(fixture.runtime);
    fixture.transport.auto_revive = auto_revive;
    fixture.runtime = core_app_combat_create(&fixture.transport);
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    if (!fixture.runtime || !core_app_combat_bind(fixture.runtime, &binding) ||
        !core_app_combat_open(fixture.runtime, COMBAT_CONNECTION)) {
        runtime_fixture_destroy(&fixture);
        return;
    }
    u32 death_tick = 0u;
    for (u32 sequence = 1u; sequence <= 15u; ++sequence) {
        if (!runtime_deliver(&fixture, sequence, sequence, sequence) ||
            !core_app_combat_tick(fixture.runtime, sequence)) {
            runtime_fixture_destroy(&fixture);
            return;
        }
    }
    i32 health = 1;
    (void)break_kernel_combat_health(fixture.kernel, fixture.chaser, &health);
    if (health > 0) {
        runtime_fixture_destroy(&fixture);
        return;
    }
    death_tick = 15u;
    for (u32 tick = death_tick + 1u; tick <= death_tick + 151u; ++tick) {
        if (!core_app_combat_tick(fixture.runtime, tick)) {
            runtime_fixture_destroy(&fixture);
            return;
        }
        if (tick == death_tick + 150u)
            (void)break_kernel_combat_health(fixture.kernel, fixture.chaser, health_at_150);
    }
    (void)break_kernel_combat_health(fixture.kernel, fixture.chaser, health_at_151);
    *out_ok = runtime_health(&fixture, 1u) == *health_at_151 ? 1u : 2u;
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_spread_state_uses_linked_vehicle_angular_velocity) {
    RuntimeFixture fixture;
    ASSERT_TRUE(runtime_fixture_init_projectile(&fixture));
    core_app_combat_destroy(fixture.runtime);
    fixture.transport.weapon_spread = true;
    fixture.runtime = core_app_combat_create(&fixture.transport);
    ASSERT_NOT_NULL(fixture.runtime);
    PhysicsBodyHandle chassis = physics_body_create(
        fixture.physics, vec3(0.0f, 0.25f, 0.0f), vec3(0.9f, 0.35f, 1.8f),
        800.0f, false, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(chassis));
    RigidBody *body = physics_body_resolve(fixture.physics, chassis);
    ASSERT_NOT_NULL(body);
    const Vec3 physical = vec3(0.25f, -0.5f, 1.0f);
    body->angular_velocity = physical;
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL,
        .user_in_vehicle = true, .vehicle_body = chassis
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    BreakCombatSpreadState state;
    ASSERT_TRUE(core_app_combat_user_spread_state(fixture.runtime, &state));
    ASSERT_TRUE(state.in_vehicle);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(state.angular_velocity.e[axis], physical.e[axis], 0.0f);
    }
    BreakKernelSpreadInput input;
    memset(&input, 0, sizeof(input));
    input.in_vehicle = state.in_vehicle;
    input.angular_velocity = state.angular_velocity;
    f32 spread = -1.0f;
    ASSERT_EQ(break_kernel_weapon_spread_full(fixture.kernel, fixture.user, &input, &spread),
              BREAK_KERNEL_OK);
    f32 speed = sqrtf(0.25f * 0.25f + 0.5f * 0.5f + 1.0f);
    f32 rotation = speed * 0.35f < 3.0f ? speed * 0.35f : 3.0f;
    ASSERT_FLOAT_EQ(spread, 1.5f + rotation, 1e-6f);
    body->angular_velocity.e[0] = NAN;
    ASSERT_FALSE(core_app_combat_user_spread_state(fixture.runtime, &state));
    body->angular_velocity = physical;
    binding.user_in_vehicle = false;
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_user_spread_state(fixture.runtime, &state));
    ASSERT_FALSE(state.in_vehicle);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(state.angular_velocity.e[axis], 0.0f, 0.0f);
    }
    memset(&input, 0, sizeof(input));
    input.in_vehicle = state.in_vehicle;
    input.angular_velocity = state.angular_velocity;
    ASSERT_EQ(break_kernel_weapon_spread_full(fixture.kernel, fixture.user, &input, &spread),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, 1.5f, 0.0f);
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_spread_state_reports_crouch_and_prone) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    core_app_combat_destroy(fixture.runtime);
    fixture.transport.weapon_spread = true;
    fixture.transport.spread_seed = 3u;
    fixture.runtime = core_app_combat_create(&fixture.transport);
    ASSERT_NOT_NULL(fixture.runtime);
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL,
        .user_stance = BREAK_KERNEL_STANCE_CROUCH
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    BreakCombatSpreadState state;
    BreakKernelSpreadInput input;
    memset(&input, 0, sizeof(input));
    ASSERT_TRUE(core_app_combat_user_spread_state(fixture.runtime, &state));
    ASSERT_EQ(state.stance, BREAK_KERNEL_STANCE_CROUCH);
    input.stance = state.stance;
    f32 initial_spread = -1.0f;
    ASSERT_EQ(break_kernel_weapon_spread_full(fixture.kernel, fixture.user, &input, &initial_spread),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(initial_spread, 1.5f * 0.85f, 1e-6f);
    const struct { BreakKernelStance stance; f32 expected; } cases[] = {
        {BREAK_KERNEL_STANCE_PRONE, 1.5f * 0.75f},
        {BREAK_KERNEL_STANCE_STAND, 1.5f},
        {BREAK_KERNEL_STANCE_CROUCH, 1.5f * 0.85f}
    };
    for (u32 i = 0u; i < 3u; ++i) {
        binding.user_stance = cases[i].stance;
        ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
        ASSERT_TRUE(core_app_combat_user_spread_state(fixture.runtime, &state));
        ASSERT_EQ(state.stance, cases[i].stance);
        input.stance = state.stance;
        f32 spread = -1.0f;
        ASSERT_EQ(break_kernel_weapon_spread_full(fixture.kernel, fixture.user, &input, &spread),
                  BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(spread, cases[i].expected, 1e-6f);
    }
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_auto_revive_revives_the_chaser_after_two_and_a_half_seconds) {
    i32 before = 0;
    i32 after = 0;
    u32 ok = 0u;
    revive_run(true, &before, &after, &ok);
    ASSERT_EQ(ok, 1u);
    ASSERT_EQ(before, -5);
    ASSERT_EQ(after, BREAK_KERNEL_DEFAULT_HEALTH);
    revive_run(false, &before, &after, &ok);
    ASSERT_EQ(ok, 1u);
    ASSERT_EQ(before, -5);
    ASSERT_EQ(after, -5);
}

/* Without the option the weapon keeps zero spread, so existing loopbacks
 * stay bit-identical. */
TEST(runtime_weapon_spread_is_off_by_default) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    f32 spread = -1.0f;
    ASSERT_EQ(break_kernel_weapon_spread(fixture.kernel, fixture.user, vec3(0, 0, 5.0f), &spread),
              BREAK_KERNEL_OK);
    ASSERT_EQ(spread, 0.0f);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    runtime_fixture_destroy(&fixture);
}

TEST(runtime_projectile_level_rebind_discards_old_pending_domain) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init_projectile(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    World *new_world = world_create();
    ASSERT_NOT_NULL(new_world);
    world_register_component(new_world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    BreakKernel *new_kernel = break_kernel_create(new_world, NULL);
    PhysicsWorld *new_physics = physics_world_create(8u);
    ASSERT_NOT_NULL(new_kernel);
    ASSERT_NOT_NULL(new_physics);
    Entity new_user = runtime_actor(new_kernel, vec3(0, 0, 0));
    Entity new_target = runtime_actor(new_kernel, vec3(0, 0, 6));
    CoreAppCombatBinding replacement = {
        .actors = new_kernel, .physics = new_physics, .user = new_user,
        .chaser = new_target, .level_generation = COMBAT_LEVEL + 1u
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &replacement));
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, fixture.chaser,
                                         &(i32){0}), BREAK_KERNEL_OK);
    break_kernel_destroy(fixture.kernel);
    world_destroy(fixture.world);
    physics_world_destroy(fixture.physics);
    fixture.world = new_world;
    fixture.kernel = new_kernel;
    fixture.physics = new_physics;
    fixture.user = new_user;
    fixture.chaser = new_target;
    fixture.level = COMBAT_LEVEL + 1u;
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 2u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 2u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 3u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 100);
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 4u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    CoreAppCombatStats stats;
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.accepted, 2u);
    ASSERT_EQ(stats.session.projectiles_launched, 2u);
    ASSERT_EQ(stats.session.projectile_impacts, 1u);
    runtime_fixture_destroy(&fixture);
}
#endif

TEST_MAIN_BEGIN()
    RUN_TEST(current_tick_raycast_uses_real_bodies_and_ignores_the_shooter);
    RUN_TEST(rewound_raycast_uses_the_target_box_from_the_view_tick);
    RUN_TEST(scene_raycast_normalizes_direction_for_current_and_rewound_hits);
    RUN_TEST(scene_raycast_near_parallel_axes_match_current_and_rewound);
    RUN_TEST(scene_rewound_raycast_uses_world_occluders_from_the_view_tick);
    RUN_TEST(scene_linked_vehicle_history_and_recycled_handles);
    RUN_TEST(scene_raycast_distinguishes_miss_and_world_collision);
    RUN_TEST(scene_miss_and_invalid_calls_have_explicit_results);
    RUN_TEST(scene_binding_and_record_reject_ambiguous_or_invalid_state);
#ifdef BREAK_ENABLE_SNOWFLAKE
    RUN_TEST(runtime_binds_real_actors_proxies_and_aspect_health);
    RUN_TEST(runtime_level_rebinding_drops_old_requests_and_uses_new_positions);
    RUN_TEST(runtime_binding_uses_authoritative_position_when_component_is_absent);
    RUN_TEST(runtime_hitscan_fires_from_the_authoritative_user_eye);
    RUN_TEST(runtime_hitscan_eye_height_reaches_a_target_the_feet_line_misses);
    RUN_TEST(runtime_shooter_origin_accepts_only_the_bound_user);
    RUN_TEST(runtime_binding_failure_parks_partial_proxies_before_retry);
    RUN_TEST(runtime_weapon_failure_restores_actor_state_and_allows_retry);
    RUN_TEST(runtime_reports_aspect_failure_without_rolling_back_damage);
    RUN_TEST(runtime_weapon_registers_authoritative_max_distance);
    RUN_TEST(runtime_projectile_damage_drop_configuration);
    RUN_TEST(runtime_weapon_spread_updates_once_after_zero_cooldown_shot);
    RUN_TEST(runtime_weapon_clock_advances_for_each_accepted_shot);
    RUN_TEST(runtime_weapon_spread_is_off_by_default);
    RUN_TEST(runtime_hitscan_spread_uses_measured_user_velocity);
    RUN_TEST(runtime_spread_uses_bound_user_in_air_time);
    RUN_TEST(runtime_spread_state_reports_bound_vehicle_seat);
    RUN_TEST(runtime_spread_state_uses_linked_vehicle_angular_velocity);
    RUN_TEST(runtime_spread_state_reports_crouch_and_prone);
    RUN_TEST(runtime_auto_revive_revives_the_chaser_after_two_and_a_half_seconds);
    RUN_TEST(runtime_projectile_delays_hit_and_preserves_pending_state);
    RUN_TEST(runtime_projectile_damage_drop_clamps_real_capsule_damage);
    RUN_TEST(runtime_projectile_from_seated_user_ignores_only_linked_vehicle);
    RUN_TEST(runtime_projectile_world_wall_blocks_then_reuses_capacity);
    RUN_TEST(runtime_projectile_inherits_authoritative_shooter_velocity);
    RUN_TEST(runtime_projectile_level_rebind_discards_old_pending_domain);
#endif
TEST_MAIN_END()
