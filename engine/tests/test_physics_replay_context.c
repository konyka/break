#include "test_framework.h"

#include <physics/physics_replay_context.h>
#include <physics/character.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef REPLAY_CONTEXT_WRAP_ALLOC
static i32 allocation_budget = -1;

static bool fail_wrapped_allocation(void) {
    if (allocation_budget < 0) return false;
    if (allocation_budget == 0) return true;
    allocation_budget--;
    return false;
}

void *__real_malloc(size_t size);
void *__real_calloc(size_t count, size_t size);
void *__real_realloc(void *ptr, size_t size);

void *__wrap_malloc(size_t size) {
    return fail_wrapped_allocation() ? NULL : __real_malloc(size);
}

void *__wrap_calloc(size_t count, size_t size) {
    return fail_wrapped_allocation() ? NULL : __real_calloc(count, size);
}

void *__wrap_realloc(void *ptr, size_t size) {
    return fail_wrapped_allocation() ? NULL : __real_realloc(ptr, size);
}
#endif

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
    world->bodies[0].position.e[1] = (f32)NAN;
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

static PhysicsWorld *floor_world(u32 capacity) {
    PhysicsWorld *world = physics_world_create(capacity);
    if (!world) return NULL;
    PhysicsBodyHandle ground = physics_body_create(world, vec3(0,-1,0), vec3(16,1,16),
                                                    0.0f, true, 0u);
    if (!physics_body_handle_is_valid(ground)) {
        physics_world_destroy(world);
        return NULL;
    }
    return world;
}

static usize context_bytes(PhysicsWorld *world, u64 level, u64 tick, u64 revision, u8 *out) {
    return physics_replay_context_encode(world, level, tick, revision, out,
                                         PHYSICS_REPLAY_CONTEXT_MAX_BYTES);
}

static PhysicsReplayContextResult history_add(PhysicsReplayContextHistory *history,
                                               PhysicsWorld *world, u64 level, u64 tick,
                                               u64 revision) {
    u8 bytes[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    usize size = context_bytes(world, level, tick, revision, bytes);
    if (size == 0u) return PHYSICS_REPLAY_CONTEXT_INVALID;
    return physics_replay_context_history_append(history, bytes, size);
}

TEST(history_selects_the_context_for_each_input_tick) {
    PhysicsReplayContextHistory *history = physics_replay_context_history_create(4u);
    ASSERT_NOT_NULL(history);
    PhysicsWorld *world = floor_world(2u);
    ASSERT_NOT_NULL(world);
    ASSERT_EQ(history_add(history, world, 1u, 1u, 1u), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create(world, vec3(2.5f,1,1.5f), vec3(1.5f,1,0.5f), 0.0f, true, 0u)));
    ASSERT_EQ(history_add(history, world, 1u, 2u, 2u), PHYSICS_REPLAY_CONTEXT_OK);
    PhysicsReplayContextView view;
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 1u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(view.header.revision, 1u);
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 2u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(view.header.revision, 2u);
    ASSERT_EQ(physics_replay_context_history_select(history, 2u, 2u, &view),
              PHYSICS_REPLAY_CONTEXT_STALE);
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 0u, &view),
              PHYSICS_REPLAY_CONTEXT_STALE);
    physics_replay_context_history_destroy(history);
    physics_world_destroy(world);
}

TEST(history_revision_duplicates_capacity_reset_and_safe_pruning) {
    PhysicsReplayContextHistory *history = physics_replay_context_history_create(2u);
    PhysicsWorld *world = floor_world(2u);
    ASSERT_NOT_NULL(history);
    ASSERT_NOT_NULL(world);
    ASSERT_EQ(history_add(history, world, 1u, 1u, 1u), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(history_add(history, world, 1u, 1u, 1u), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_history_count(history), 1u);
    world->bodies[0].position.e[0] = 1.0f;
    ASSERT_EQ(history_add(history, world, 1u, 1u, 1u), PHYSICS_REPLAY_CONTEXT_INVALID);
    ASSERT_EQ(physics_replay_context_history_count(history), 1u);
    ASSERT_EQ(history_add(history, world, 1u, 2u, 2u), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_history_count(history), 2u);
    ASSERT_EQ(history_add(history, world, 1u, 1u, 3u), PHYSICS_REPLAY_CONTEXT_STALE);
    ASSERT_EQ(history_add(history, world, 1u, 3u, 2u), PHYSICS_REPLAY_CONTEXT_INVALID);
    world->bodies[0].position.e[1] += 1.0f;
    ASSERT_EQ(history_add(history, world, 1u, 4u, 3u), PHYSICS_REPLAY_CONTEXT_FULL);
    ASSERT_EQ(physics_replay_context_history_count(history), 2u);
    ASSERT_EQ(physics_replay_context_history_discard_before(history, 1u, 2u),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_history_count(history), 1u);
    PhysicsReplayContextView view;
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 2u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(view.header.revision, 2u);
    ASSERT_EQ(history_add(history, world, 1u, 4u, 3u), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_history_count(history), 2u);
    physics_replay_context_history_reset(history, 2u);
    ASSERT_EQ(physics_replay_context_history_count(history), 0u);
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 4u, &view),
              PHYSICS_REPLAY_CONTEXT_STALE);
    ASSERT_EQ(history_add(history, world, 2u, 1u, 1u), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_history_select(history, 2u, 1u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    physics_replay_context_history_destroy(history);
    physics_world_destroy(world);
    ASSERT_TRUE(physics_replay_context_history_create(0u) == NULL);
    physics_replay_context_history_destroy(NULL);
}

static void assert_character_equal(const CharacterController *actual,
                                   const CharacterController *expected) {
    ASSERT_TRUE(memcmp(&actual->position, &expected->position, sizeof(Vec3)) == 0);
    ASSERT_TRUE(memcmp(&actual->velocity, &expected->velocity, sizeof(Vec3)) == 0);
    ASSERT_FLOAT_EQ(actual->radius, expected->radius, 0.0f);
    ASSERT_FLOAT_EQ(actual->height, expected->height, 0.0f);
    ASSERT_FLOAT_EQ(actual->slope_limit, expected->slope_limit, 0.0f);
    ASSERT_FLOAT_EQ(actual->step_height, expected->step_height, 0.0f);
    ASSERT_EQ(actual->grounded, expected->grounded);
    ASSERT_EQ(actual->jump_requested, expected->jump_requested);
    ASSERT_EQ(actual->ground_body.index, expected->ground_body.index);
    ASSERT_EQ(actual->ground_body.generation, expected->ground_body.generation);
    ASSERT_EQ(actual->collision_layer, expected->collision_layer);
    ASSERT_EQ(actual->collision_mask, expected->collision_mask);
}

TEST(world_applies_selected_history_to_real_character_steps) {
    PhysicsWorld *authoritative = floor_world(2u);
    PhysicsReplayContextHistory *history = physics_replay_context_history_create(4u);
    PhysicsReplayContextWorld *context = physics_replay_context_world_create(2u);
    ASSERT_NOT_NULL(authoritative);
    ASSERT_NOT_NULL(history);
    ASSERT_NOT_NULL(context);
    ASSERT_EQ(history_add(history, authoritative, 1u, 1u, 1u), PHYSICS_REPLAY_CONTEXT_OK);
    PhysicsReplayContextView view;
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 1u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_revision(context), 1u);
    ASSERT_EQ(physics_replay_context_world_active(context)->count, 1u);

    CharacterController expected = character_create(vec3(0,0.5f,0), 0.4f, 2.0f);
    CharacterController actual = character_create(vec3(0,0.5f,0), 0.4f, 2.0f);
    character_update(&expected, authoritative, 1.0f / 60.0f, vec3(0,0,1), false);
    character_update(&actual, physics_replay_context_world_active(context),
                     1.0f / 60.0f, vec3(0,0,1), false);
    assert_character_equal(&actual, &expected);

    PhysicsBodyHandle wall = physics_body_create(authoritative, vec3(0,0.5f,1),
                                                  vec3(1,1,0.25f), 0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(wall));
    ASSERT_EQ(history_add(history, authoritative, 1u, 2u, 2u), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_revision(context), 1u);
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 2u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_revision(context), 2u);
    expected = character_create(vec3(0,0.5f,0), 0.4f, 2.0f);
    actual = character_create(vec3(0,0.5f,0), 0.4f, 2.0f);
    character_update(&expected, authoritative, 1.0f / 60.0f, vec3(0,0,1), false);
    character_update(&actual, physics_replay_context_world_active(context),
                     1.0f / 60.0f, vec3(0,0,1), false);
    assert_character_equal(&actual, &expected);

    physics_body_park(authoritative, wall);
    ASSERT_EQ(history_add(history, authoritative, 1u, 3u, 3u), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 3u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_OK);
    expected = character_create(vec3(0,0.5f,0), 0.4f, 2.0f);
    actual = character_create(vec3(0,0.5f,0), 0.4f, 2.0f);
    character_update(&expected, authoritative, 1.0f / 60.0f, vec3(0,0,1), false);
    character_update(&actual, physics_replay_context_world_active(context),
                     1.0f / 60.0f, vec3(0,0,1), false);
    assert_character_equal(&actual, &expected);
    physics_replay_context_world_destroy(context);
    physics_replay_context_history_destroy(history);
    physics_world_destroy(authoritative);
    physics_replay_context_world_destroy(NULL);
    ASSERT_TRUE(physics_replay_context_world_active(NULL) == NULL);
}

TEST(world_preserves_a_parked_slot_before_later_bodies) {
    PhysicsWorld *authoritative = physics_world_create(3u);
    ASSERT_NOT_NULL(authoritative);
    PhysicsBodyHandle ground = physics_body_create(authoritative, vec3(0,-1,0),
                                                   vec3(16,1,16), 0.0f, true, 0u);
    PhysicsBodyHandle parked = physics_body_create(authoritative, vec3(2,1,2),
                                                   vec3(1,2,1), 0.0f, true, 0u);
    PhysicsBodyHandle later = physics_body_create(authoritative, vec3(-3,2,-4),
                                                  vec3(0.5f,1,1.5f), 0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(ground));
    ASSERT_TRUE(physics_body_handle_is_valid(parked));
    ASSERT_TRUE(physics_body_handle_is_valid(later));
    physics_body_park(authoritative, parked);
    u8 encoded[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    usize size = physics_replay_context_encode(authoritative, 4u, 2u, 7u,
                                               encoded, sizeof(encoded));
    ASSERT_TRUE(size != 0u);
    PhysicsReplayContextFrame frame;
    ASSERT_TRUE(physics_replay_context_decode(encoded, size, &frame));
    PhysicsReplayContextView view = {frame.header, encoded, size};
    PhysicsReplayContextWorld *context = physics_replay_context_world_create(3u);
    ASSERT_NOT_NULL(context);
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_OK);
    PhysicsWorld *active = physics_replay_context_world_active(context);
    ASSERT_EQ(active->count, 3u);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_TRUE(memcmp(&active->bodies[i], &frame.bodies[i], sizeof(RigidBody)) == 0);
    }
    u8 roundtrip[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    ASSERT_EQ(physics_replay_context_encode(active, 4u, 2u, 7u, roundtrip, sizeof(roundtrip)),
              size);
    ASSERT_TRUE(memcmp(roundtrip, encoded, size) == 0);
    physics_replay_context_world_destroy(context);
    physics_world_destroy(authoritative);
}

TEST(world_over_capacity_update_preserves_the_empty_active_context) {
    PhysicsWorld *authoritative = floor_world(2u);
    ASSERT_NOT_NULL(authoritative);
    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create(authoritative, vec3(3,1,0), vec3(1,1,1), 0.0f, true, 0u)));
    u8 encoded[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    usize size = physics_replay_context_encode(authoritative, 1u, 1u, 1u,
                                               encoded, sizeof(encoded));
    ASSERT_TRUE(size != 0u);
    PhysicsReplayContextFrame frame;
    ASSERT_TRUE(physics_replay_context_decode(encoded, size, &frame));
    PhysicsReplayContextView view = {frame.header, encoded, size};
    PhysicsReplayContextWorld *context = physics_replay_context_world_create(1u);
    ASSERT_NOT_NULL(context);
    PhysicsWorld *before = physics_replay_context_world_active(context);
    u64 before_hash = 0u;
    ASSERT_TRUE(physics_replay_context_fingerprint(before, &before_hash));
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_FULL);
    ASSERT_TRUE(physics_replay_context_world_active(context) == before);
    ASSERT_EQ(physics_replay_context_world_revision(context), 0u);
    ASSERT_EQ(before->count, 0u);
    u64 after_hash = 0u;
    ASSERT_TRUE(physics_replay_context_fingerprint(before, &after_hash));
    ASSERT_EQ(after_hash, before_hash);
    physics_replay_context_world_destroy(context);
    physics_world_destroy(authoritative);
}

#ifdef REPLAY_CONTEXT_WRAP_ALLOC
TEST(world_bvh_allocation_failure_is_atomic) {
    for (i32 budget = 0; budget <= 2; ++budget) {
        PhysicsWorld *authoritative = floor_world(3u);
        PhysicsReplayContextWorld *context = physics_replay_context_world_create(3u);
        ASSERT_NOT_NULL(authoritative);
        ASSERT_NOT_NULL(context);
        u8 initial[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
        usize initial_size = physics_replay_context_encode(authoritative, 1u, 1u, 1u,
                                                           initial, sizeof(initial));
        ASSERT_TRUE(initial_size != 0u);
        PhysicsReplayContextFrame initial_frame;
        ASSERT_TRUE(physics_replay_context_decode(initial, initial_size, &initial_frame));
        PhysicsReplayContextView initial_view = {initial_frame.header, initial, initial_size};
        ASSERT_EQ(physics_replay_context_world_apply(context, &initial_view),
                  PHYSICS_REPLAY_CONTEXT_OK);
        ASSERT_TRUE(physics_body_handle_is_valid(
            physics_body_create(authoritative, vec3(3,1,0), vec3(1,1,1), 0.0f, true, 0u)));
        ASSERT_TRUE(physics_body_handle_is_valid(
            physics_body_create(authoritative, vec3(-3,2,0), vec3(1,2,1), 0.0f, true, 0u)));
        u8 changed[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
        usize changed_size = physics_replay_context_encode(authoritative, 1u, 2u, 2u,
                                                           changed, sizeof(changed));
        ASSERT_TRUE(changed_size != 0u);
        PhysicsReplayContextFrame changed_frame;
        ASSERT_TRUE(physics_replay_context_decode(changed, changed_size, &changed_frame));
        PhysicsReplayContextView changed_view = {changed_frame.header, changed, changed_size};
        PhysicsWorld *before = physics_replay_context_world_active(context);
        u64 before_hash = 0u;
        ASSERT_TRUE(physics_replay_context_fingerprint(before, &before_hash));
        allocation_budget = budget;
        PhysicsReplayContextResult result =
            physics_replay_context_world_apply(context, &changed_view);
        allocation_budget = -1;
        if (budget < 2) {
            ASSERT_EQ(result, PHYSICS_REPLAY_CONTEXT_OOM);
            ASSERT_TRUE(physics_replay_context_world_active(context) == before);
            ASSERT_EQ(physics_replay_context_world_revision(context), 1u);
            u64 after_hash = 0u;
            ASSERT_TRUE(physics_replay_context_fingerprint(before, &after_hash));
            ASSERT_EQ(after_hash, before_hash);
        } else {
            ASSERT_EQ(result, PHYSICS_REPLAY_CONTEXT_OK);
            ASSERT_EQ(physics_replay_context_world_revision(context), 2u);
            ASSERT_EQ(physics_replay_context_world_active(context)->count, 3u);
        }
        physics_replay_context_world_destroy(context);
        physics_world_destroy(authoritative);
    }
}
#endif

TEST(world_invalid_updates_preserve_the_active_context) {
    PhysicsWorld *authoritative = floor_world(2u);
    PhysicsReplayContextHistory *history = physics_replay_context_history_create(4u);
    PhysicsReplayContextWorld *context = physics_replay_context_world_create(2u);
    ASSERT_NOT_NULL(authoritative);
    ASSERT_NOT_NULL(history);
    ASSERT_NOT_NULL(context);
    ASSERT_EQ(history_add(history, authoritative, 1u, 1u, 1u), PHYSICS_REPLAY_CONTEXT_OK);
    PhysicsReplayContextView view;
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 1u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_OK);
    u8 initial_bytes[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    memcpy(initial_bytes, view.encoded, view.encoded_size);
    usize initial_size = view.encoded_size;
    PhysicsReplayContextHeader initial_header = view.header;
    PhysicsBodyHandle wall = physics_body_create(authoritative, vec3(0,0.5f,1),
                                                  vec3(1,1,0.25f), 0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(wall));
    ASSERT_EQ(history_add(history, authoritative, 1u, 2u, 2u), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_history_select(history, 1u, 2u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_OK);
    PhysicsWorld *before = physics_replay_context_world_active(context);
    u64 fingerprint = 0u;
    ASSERT_TRUE(physics_replay_context_fingerprint(before, &fingerprint));
    view.header = initial_header;
    view.encoded = initial_bytes;
    view.encoded_size = initial_size;
    ASSERT_EQ(physics_replay_context_history_append(history, view.encoded, view.encoded_size),
              PHYSICS_REPLAY_CONTEXT_STALE);
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_STALE);
    ASSERT_TRUE(physics_replay_context_world_active(context) == before);
    u64 after = 0u;
    ASSERT_TRUE(physics_replay_context_fingerprint(before, &after));
    ASSERT_EQ(after, fingerprint);

    u8 invalid[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    memcpy(invalid, view.encoded, view.encoded_size);
    invalid[0] = 0u;
    view.encoded = invalid;
    view.header.revision = 2u;
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_INVALID);
    ASSERT_TRUE(physics_replay_context_world_active(context) == before);
    ASSERT_EQ(physics_replay_context_world_revision(context), 2u);
    ASSERT_EQ(physics_replay_context_world_reset(context, 0u), PHYSICS_REPLAY_CONTEXT_INVALID);
    ASSERT_EQ(physics_replay_context_world_reset(context, 2u), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_revision(context), 0u);
    ASSERT_EQ(physics_replay_context_world_active(context)->count, 0u);
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_STALE);
    physics_replay_context_history_reset(history, 2u);
    ASSERT_EQ(history_add(history, authoritative, 2u, 1u, 1u), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_history_select(history, 2u, 1u, &view),
              PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_apply(context, &view), PHYSICS_REPLAY_CONTEXT_OK);
    ASSERT_EQ(physics_replay_context_world_revision(context), 1u);
    ASSERT_EQ(physics_replay_context_world_active(context)->count, 2u);
    physics_replay_context_world_destroy(context);
    physics_replay_context_history_destroy(history);
    physics_world_destroy(authoritative);
    ASSERT_TRUE(physics_replay_context_world_create(0u) == NULL);
}

TEST_MAIN_BEGIN()
    RUN_TEST(canonical_golden_matches_independent_layout);
    RUN_TEST(real_shapes_generation_and_parked_state_roundtrip);
    RUN_TEST(decode_rejects_every_truncation_trailing_and_malformed_field);
    RUN_TEST(encode_failures_preserve_the_caller_buffer);
    RUN_TEST(empty_context_is_canonical_and_null_output_is_rejected);
    RUN_TEST(history_selects_the_context_for_each_input_tick);
    RUN_TEST(history_revision_duplicates_capacity_reset_and_safe_pruning);
    RUN_TEST(world_applies_selected_history_to_real_character_steps);
    RUN_TEST(world_preserves_a_parked_slot_before_later_bodies);
    RUN_TEST(world_over_capacity_update_preserves_the_empty_active_context);
#ifdef REPLAY_CONTEXT_WRAP_ALLOC
    RUN_TEST(world_bvh_allocation_failure_is_atomic);
#endif
    RUN_TEST(world_invalid_updates_preserve_the_active_context);
TEST_MAIN_END()
