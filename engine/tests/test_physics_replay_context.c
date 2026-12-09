#include "test_framework.h"

#include <physics/physics_replay_context.h>

#include <stdlib.h>
#include <string.h>

static void reference_u32(u8 *out, usize offset, u32 value) {
    for (u32 i = 0u; i < 4u; ++i) out[offset + i] = (u8)(value >> (8u * i));
}

static void reference_u64(u8 *out, usize offset, u64 value) {
    for (u32 i = 0u; i < 8u; ++i) out[offset + i] = (u8)(value >> (8u * i));
}

static void reference_f32(u8 *out, usize offset, f32 value) {
    u32 bits;
    memcpy(&bits, &value, sizeof(bits));
    reference_u32(out, offset, bits);
}

static u64 reference_fingerprint(const u8 *data, usize size) {
    u64 hash = 14695981039346656037ull;
    for (usize i = 0u; i < size; ++i) {
        hash ^= data[i];
        hash *= 1099511628211ull;
    }
    return hash;
}

static RigidBody distinctive_body(void) {
    RigidBody body;
    memset(&body, 0, sizeof(body));
    body.position = vec3(1,2,3);
    body.velocity = vec3(4,5,6);
    body.acceleration = vec3(7,8,9);
    body.half_extent = vec3(10,11,12);
    body.mass = 13.0f;
    body.inv_mass = 14.0f;
    body.restitution = 15.0f;
    body.is_static = true;
    body.spawn_frame = 16u;
    body.generation = 17u;
    body.retired = false;
    body.spawn_pos = vec3(39,40,41);
    body.rest_frames = 18u;
    body.sleeping = true;
    body.contact_active = true;
    body.contact_normal = vec3(19,20,21);
    body.contact_speed2 = 22.0f;
    body.collision_count = 23u;
    body.shape = SHAPE_CAPSULE;
    body.radius = 24.0f;
    body.half_height = 25.0f;
    body.ccd = true;
    body.orientation = (Quat){{26.0f, 27.0f, 28.0f, 29.0f}};
    body.angular_velocity = vec3(30,31,32);
    body.inertia_diag = vec3(33,34,35);
    body.step_start_position = vec3(36,37,38);
    body.collision_layer = 39u;
    body.collision_mask = 40u;
    return body;
}

static PhysicsWorld *distinctive_world(void) {
    PhysicsWorld *world = physics_world_create(1u);
    if (!world) return NULL;
    PhysicsBodyHandle body = physics_body_create(world, vec3(0,0,0), vec3(1,1,1),
                                                  1.0f, false, 0u);
    if (!physics_body_handle_is_valid(body)) {
        physics_world_destroy(world);
        return NULL;
    }
    world->bodies[0] = distinctive_body();
    return world;
}

static usize encode_fixture(u8 *out, usize capacity) {
    PhysicsWorld *world = distinctive_world();
    if (!world) return 0u;
    usize size = physics_replay_context_encode(world, 3u, 4u, 7u, out, capacity);
    physics_world_destroy(world);
    return size;
}

static void reference_record(u8 out[PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES]) {
    static const struct {
        u16 offset;
        f32 value;
    } floats[] = {
        {0u,1.0f}, {4u,2.0f}, {8u,3.0f}, {12u,4.0f}, {16u,5.0f}, {20u,6.0f},
        {24u,7.0f}, {28u,8.0f}, {32u,9.0f}, {36u,10.0f}, {40u,11.0f}, {44u,12.0f},
        {48u,13.0f}, {52u,14.0f}, {56u,15.0f}, {76u,19.0f}, {80u,20.0f},
        {84u,21.0f}, {88u,22.0f}, {100u,24.0f}, {104u,25.0f}, {109u,26.0f},
        {113u,27.0f}, {117u,28.0f}, {121u,29.0f}, {125u,30.0f}, {129u,31.0f},
        {133u,32.0f}, {137u,33.0f}, {141u,34.0f}, {145u,35.0f}, {149u,36.0f},
        {153u,37.0f}, {157u,38.0f}, {169u,39.0f}, {173u,40.0f}, {177u,41.0f}
    };
    memset(out, 0, PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES);
    for (usize i = 0u; i < sizeof(floats) / sizeof(floats[0]); ++i) {
        reference_f32(out, floats[i].offset, floats[i].value);
    }
    out[60] = 1u;
    reference_u32(out, 61u, 16u);
    reference_u32(out, 65u, 17u);
    reference_u32(out, 70u, 18u);
    out[74] = 1u;
    out[75] = 1u;
    reference_u32(out, 92u, 23u);
    reference_u32(out, 96u, SHAPE_CAPSULE);
    out[108] = 1u;
    reference_u32(out, 161u, 39u);
    reference_u32(out, 165u, 40u);
}

TEST(canonical_golden_matches_independent_layout) {
    u8 actual[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    u8 expected[PHYSICS_REPLAY_CONTEXT_HEADER_BYTES + PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES];
    u8 record[PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES];
    memset(expected, 0, sizeof(expected));
    memcpy(expected, "BRCC", 4u);
    expected[4] = PHYSICS_REPLAY_CONTEXT_VERSION;
    reference_u64(expected, 8u, 3u);
    reference_u64(expected, 16u, 4u);
    reference_u64(expected, 24u, 7u);
    reference_u32(expected, 32u, 1u);
    reference_u32(expected, 36u, PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES);
    reference_record(record);
    memcpy(expected + PHYSICS_REPLAY_CONTEXT_HEADER_BYTES, record, sizeof(record));
    reference_u64(expected, 40u, reference_fingerprint(record, sizeof(record)));
    ASSERT_EQ(encode_fixture(actual, sizeof(actual)), sizeof(expected));
    ASSERT_TRUE(memcmp(actual, expected, sizeof(expected)) == 0);

    PhysicsReplayContextFrame decoded;
    ASSERT_TRUE(physics_replay_context_decode(actual, sizeof(expected), &decoded));
    ASSERT_EQ(decoded.header.level_generation, 3u);
    ASSERT_EQ(decoded.header.effective_input_tick, 4u);
    ASSERT_EQ(decoded.header.revision, 7u);
    ASSERT_EQ(decoded.header.body_count, 1u);
    RigidBody expected_body = distinctive_body();
    ASSERT_TRUE(memcmp(&decoded.bodies[0], &expected_body, sizeof(expected_body)) == 0);
}

TEST(real_shapes_generation_and_parked_state_roundtrip) {
    PhysicsWorld *world = physics_world_create(4u);
    ASSERT_NOT_NULL(world);
    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create(world, vec3(0,-1,0), vec3(16,1,16), 0.0f, true, 0u)));
    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create_sphere(world, vec3(1,2,3), 0.75f, 1.0f, false, 0u)));
    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create_capsule(world, vec3(4,5,6), 0.5f, 1.0f, 1.0f, false, 0u)));
    PhysicsBodyHandle wall = physics_body_create(world, vec3(2.5f,1,1.5f),
                                                  vec3(1.5f,1,0.5f), 0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(wall));
    physics_body_park(world, wall);
    u8 encoded[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    usize size = physics_replay_context_encode(world, 2u, 9u, 11u, encoded, sizeof(encoded));
    ASSERT_EQ(size, PHYSICS_REPLAY_CONTEXT_HEADER_BYTES + 4u *
                    PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES);
    PhysicsReplayContextFrame decoded;
    ASSERT_TRUE(physics_replay_context_decode(encoded, size, &decoded));
    ASSERT_EQ(decoded.header.body_count, 4u);
    ASSERT_EQ(decoded.bodies[0].shape, SHAPE_BOX);
    ASSERT_EQ(decoded.bodies[1].shape, SHAPE_SPHERE);
    ASSERT_EQ(decoded.bodies[2].shape, SHAPE_CAPSULE);
    ASSERT_EQ(decoded.bodies[3].generation, world->bodies[3].generation);
    ASSERT_TRUE(physics_body_is_parked(&decoded.bodies[3]));
    for (u32 i = 0u; i < 4u; ++i) {
        ASSERT_TRUE(memcmp(&decoded.bodies[i], &world->bodies[i], sizeof(RigidBody)) == 0);
    }
    physics_world_destroy(world);
}

static void expect_decode_rejected(const u8 *data, usize size) {
    PhysicsReplayContextFrame out;
    memset(&out, 0x5a, sizeof(out));
    ASSERT_FALSE(physics_replay_context_decode(data, size, &out));
    for (usize i = 0u; i < sizeof(out); ++i) ASSERT_EQ(((const u8 *)&out)[i], 0u);
}

static void expect_mutated_rejection(const u8 *valid, usize size, usize offset, u8 value) {
    u8 bad[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    memcpy(bad, valid, size);
    bad[offset] = value;
    expect_decode_rejected(bad, size);
}

TEST(decode_rejects_every_truncation_trailing_and_malformed_field) {
    u8 valid[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    usize size = encode_fixture(valid, sizeof(valid));
    ASSERT_EQ(size, 229u);
    for (usize short_size = 0u; short_size < size; ++short_size) {
        u8 *exact = (u8 *)malloc(short_size == 0u ? 1u : short_size);
        ASSERT_NOT_NULL(exact);
        if (short_size != 0u) memcpy(exact, valid, short_size);
        expect_decode_rejected(exact, short_size);
        free(exact);
    }
    u8 trailing[230];
    memcpy(trailing, valid, size);
    trailing[size] = 0u;
    expect_decode_rejected(trailing, sizeof(trailing));
    expect_mutated_rejection(valid, size, 0u, 0u);
    expect_mutated_rejection(valid, size, 4u, 2u);
    expect_mutated_rejection(valid, size, 5u, 1u);
    expect_mutated_rejection(valid, size, 32u, 33u);
    expect_mutated_rejection(valid, size, 36u, 168u);
    expect_mutated_rejection(valid, size, 40u, valid[40] ^ 1u);
    const usize bool_offsets[] = {60u, 69u, 74u, 75u, 108u};
    for (usize i = 0u; i < sizeof(bool_offsets) / sizeof(bool_offsets[0]); ++i) {
        expect_mutated_rejection(valid, size, PHYSICS_REPLAY_CONTEXT_HEADER_BYTES +
                                              bool_offsets[i], 2u);
    }
    expect_mutated_rejection(valid, size, PHYSICS_REPLAY_CONTEXT_HEADER_BYTES + 96u, 99u);
    u8 bad[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    memcpy(bad, valid, size);
    reference_u32(bad, PHYSICS_REPLAY_CONTEXT_HEADER_BYTES + 48u, 0x7fc00000u);
    expect_decode_rejected(bad, size);
    memcpy(bad, valid, size);
    reference_u32(bad, PHYSICS_REPLAY_CONTEXT_HEADER_BYTES + 169u, 0x7fc00000u);
    expect_decode_rejected(bad, size);
    memcpy(bad, valid, size);
    reference_f32(bad, PHYSICS_REPLAY_CONTEXT_HEADER_BYTES + 36u, -1.0f);
    expect_decode_rejected(bad, size);
    memcpy(bad, valid, size);
    memset(bad + 8u, 0, 8u);
    expect_decode_rejected(bad, size);
    memcpy(bad, valid, size);
    memset(bad + 16u, 0, 8u);
    expect_decode_rejected(bad, size);
    memcpy(bad, valid, size);
    memset(bad + 24u, 0, 8u);
    expect_decode_rejected(bad, size);
}

TEST(encode_failures_preserve_the_caller_buffer) {
    u8 out[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    u8 before[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    memset(out, 0x5a, sizeof(out));
    memcpy(before, out, sizeof(out));
    PhysicsWorld *world = distinctive_world();
    ASSERT_NOT_NULL(world);
    ASSERT_EQ(physics_replay_context_encode(NULL, 3u, 4u, 7u, out, sizeof(out)), 0u);
    ASSERT_EQ(physics_replay_context_encode(world, 0u, 4u, 7u, out, sizeof(out)), 0u);
    ASSERT_EQ(physics_replay_context_encode(world, 3u, 0u, 7u, out, sizeof(out)), 0u);
    ASSERT_EQ(physics_replay_context_encode(world, 3u, 4u, 0u, out, sizeof(out)), 0u);
    ASSERT_EQ(physics_replay_context_encode(world, 3u, 4u, 7u, NULL, sizeof(out)), 0u);
    ASSERT_EQ(physics_replay_context_encode(world, 3u, 4u, 7u, out, 32u), 0u);
    world->bodies[0].shape = (ShapeType)99;
    ASSERT_EQ(physics_replay_context_encode(world, 3u, 4u, 7u, out, sizeof(out)), 0u);
    world->bodies[0] = distinctive_body();
    world->bodies[0].half_extent.e[0] = -1.0f;
    ASSERT_EQ(physics_replay_context_encode(world, 3u, 4u, 7u, out, sizeof(out)), 0u);
    world->bodies[0] = distinctive_body();
    world->bodies[0].position.e[1] = 0.0f / 0.0f;
    ASSERT_EQ(physics_replay_context_encode(world, 3u, 4u, 7u, out, sizeof(out)), 0u);
    ASSERT_TRUE(memcmp(out, before, sizeof(out)) == 0);
    u64 fingerprint = 77u;
    ASSERT_FALSE(physics_replay_context_fingerprint(NULL, &fingerprint));
    ASSERT_FALSE(physics_replay_context_fingerprint(world, NULL));
    ASSERT_EQ(fingerprint, 77u);
    physics_world_destroy(world);
    expect_decode_rejected(NULL, 0u);
}

TEST(empty_context_is_canonical_and_null_output_is_rejected) {
    PhysicsWorld *world = physics_world_create(1u);
    ASSERT_NOT_NULL(world);
    u8 encoded[PHYSICS_REPLAY_CONTEXT_HEADER_BYTES];
    ASSERT_EQ(physics_replay_context_encode(world, 1u, 1u, 1u, encoded, sizeof(encoded)),
              sizeof(encoded));
    PhysicsReplayContextFrame frame;
    ASSERT_TRUE(physics_replay_context_decode(encoded, sizeof(encoded), &frame));
    ASSERT_EQ(frame.header.body_count, 0u);
    ASSERT_EQ(frame.header.content_fingerprint, 14695981039346656037ull);
    ASSERT_FALSE(physics_replay_context_decode(encoded, sizeof(encoded), NULL));
    physics_world_destroy(world);
}

TEST_MAIN_BEGIN()
    RUN_TEST(canonical_golden_matches_independent_layout);
    RUN_TEST(real_shapes_generation_and_parked_state_roundtrip);
    RUN_TEST(decode_rejects_every_truncation_trailing_and_malformed_field);
    RUN_TEST(encode_failures_preserve_the_caller_buffer);
    RUN_TEST(empty_context_is_canonical_and_null_output_is_rejected);
TEST_MAIN_END()
