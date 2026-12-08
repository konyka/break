#include "test_framework.h"
#include "core_app_combat.h"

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

TEST_MAIN_BEGIN()
    RUN_TEST(current_tick_raycast_uses_real_bodies_and_ignores_the_shooter);
    RUN_TEST(rewound_raycast_uses_the_target_box_from_the_view_tick);
    RUN_TEST(scene_miss_and_invalid_calls_have_explicit_results);
    RUN_TEST(scene_binding_and_record_reject_ambiguous_or_invalid_state);
TEST_MAIN_END()
