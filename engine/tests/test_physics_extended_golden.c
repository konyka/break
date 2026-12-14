#include "test_framework.h"
#include <physics/cloth.h>
#include <physics/rope.h>
#include <physics/soft_body.h>
#include <physics/destructible.h>
#include <physics/vehicle.h>
#include <physics/character.h>
#include <stdint.h>

/* Cross-architecture goldens for the extended physics modules. Measured
 * equal on x86-64 (GCC 16 and Clang, -O2) and arm64 (GCC 13 under QEMU,
 * -O0 and -O2) with -ffp-contract=off; a fused multiply-add or an
 * approximate reciprocal on one architecture changes them.
 * The hashes cover each body's collision layer and mask (fixed u32 fields
 * with no float arithmetic), so adding them changed the values but not the
 * cross-architecture argument. */

static const f32 k_dt = 1.0f / 60.0f;

static void ground(PhysicsWorld *pw) {
    physics_body_create(pw, vec3(0, -0.5f, 0), vec3(20, 0.5f, 20), 0, true, 0);
}

TEST(cloth_matches_the_cross_architecture_golden_hash) {
    PhysicsWorld *pw = physics_world_create(128);
    ASSERT_NOT_NULL(pw);
    ground(pw);
    Cloth cloth;
    ASSERT_TRUE(cloth_create(&cloth, pw, vec3(0, 3, 0), 0.5f, 4, 4, 0.2f));
    for (int i = 0; i < 180; i++) physics_step(pw, k_dt);
    ASSERT_EQ(physics_state_hash(pw), UINT64_C(0x3751e7fffc37b0fa));
    physics_world_destroy(pw);
}

TEST(rope_matches_the_cross_architecture_golden_hash) {
    PhysicsWorld *pw = physics_world_create(64);
    ASSERT_NOT_NULL(pw);
    ground(pw);
    Rope rope;
    ASSERT_TRUE(rope_create(&rope, pw, vec3(0, 4, 0), vec3(3, 4, 0), 8, 0.2f));
    for (int i = 0; i < 180; i++) physics_step(pw, k_dt);
    ASSERT_EQ(physics_state_hash(pw), UINT64_C(0x5cd8843052489796));
    physics_world_destroy(pw);
}

TEST(soft_body_matches_the_cross_architecture_golden_hash) {
    PhysicsWorld *pw = physics_world_create(64);
    ASSERT_NOT_NULL(pw);
    ground(pw);
    SoftBody soft;
    ASSERT_TRUE(soft_body_create_count(&soft, pw, vec3(0, 2, 0), 0.5f, 1.0f, 0.5f, 0.5f, 12u));
    for (int i = 0; i < 180; i++) {
        physics_step(pw, k_dt);
        soft_body_step(&soft, pw);
    }
    ASSERT_EQ(physics_state_hash(pw), UINT64_C(0x0be0b2c0ff410864));
    physics_world_destroy(pw);
}

TEST(destructible_matches_the_cross_architecture_golden_hash) {
    PhysicsWorld *pw = physics_world_create(128);
    ASSERT_NOT_NULL(pw);
    ground(pw);
    Destructible box;
    ASSERT_TRUE(destructible_create(&box, pw, vec3(0, 1, 0), vec3(0.5f, 0.5f, 0.5f), 4.0f, 5.0f));
    for (int i = 0; i < 180; i++) {
        if (i == 10 || i == 60) destructible_apply_impulse(&box, pw, 8.0f);
        physics_step(pw, k_dt);
    }
    ASSERT_EQ(box.fragment_count, 64u);
    ASSERT_EQ(physics_state_hash(pw), UINT64_C(0x318e2d808641c9bb));
    physics_world_destroy(pw);
}

TEST(vehicle_matches_the_cross_architecture_golden_hash) {
    PhysicsWorld *pw = physics_world_create(16);
    ASSERT_NOT_NULL(pw);
    ground(pw);
    Vehicle car;
    ASSERT_TRUE(vehicle_create(&car, pw, vec3(0, 0.9f, 0)));
    VehicleInput input = {1.0f, 0.3f, 0.0f};
    for (int i = 0; i < 180; i++) {
        vehicle_step(&car, pw, &input, k_dt);
        physics_step(pw, k_dt);
    }
    ASSERT_EQ(physics_state_hash(pw), UINT64_C(0x0dc93db7f8f2c6c1));
    physics_world_destroy(pw);
}

TEST(character_matches_the_cross_architecture_golden_position) {
    PhysicsWorld *pw = physics_world_create(16);
    ASSERT_NOT_NULL(pw);
    ground(pw);
    physics_body_create(pw, vec3(2, 0.25f, 0), vec3(1, 0.25f, 1), 0, true, 0);
    CharacterController cc = character_create(vec3(0, 1.5f, 0), 0.4f, 1.8f);
    for (int i = 0; i < 180; i++) {
        physics_step(pw, k_dt);
        character_update(&cc, pw, k_dt, vec3(1, 0, 0.2f), i == 30);
    }
    f32 expected[3] = {15.3000059f, 2.70083547e-08f, 3.05999565f};
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_EQ(memcmp(&cc.position.e[axis], &expected[axis], sizeof(f32)), 0);
    }
    physics_world_destroy(pw);
}

TEST_MAIN_BEGIN()
    RUN_TEST(cloth_matches_the_cross_architecture_golden_hash);
    RUN_TEST(rope_matches_the_cross_architecture_golden_hash);
    RUN_TEST(soft_body_matches_the_cross_architecture_golden_hash);
    RUN_TEST(destructible_matches_the_cross_architecture_golden_hash);
    RUN_TEST(vehicle_matches_the_cross_architecture_golden_hash);
    RUN_TEST(character_matches_the_cross_architecture_golden_position);
TEST_MAIN_END()
