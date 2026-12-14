#include "test_framework.h"

#include "core_app_character_prediction.h"

#include "core_app_network.h"
#include "core_app_simulation.h"

#include <network/break_prediction.h>

#include <math.h>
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

static void reference_vec3(u8 *out, usize offset, Vec3 value) {
    for (u32 i = 0u; i < 3u; ++i) reference_f32(out, offset + 4u * i, value.e[i]);
}

static CoreAppCharacterPredictionState distinctive_state(void) {
    CoreAppCharacterPredictionState state;
    memset(&state, 0, sizeof(state));
    state.character = character_create(vec3(1,2,3), 0.4f, 2.0f);
    state.character.velocity = vec3(4,5,6);
    state.character.slope_limit = 0.7f;
    state.character.step_height = 0.3f;
    state.character.grounded = true;
    state.character.jump_requested = true;
    state.character.ground_body = (PhysicsBodyHandle){11u, 12u};
    state.character.collision_layer = 2u;
    state.character.collision_mask = 16u;
    state.collision_context_fingerprint = UINT64_C(0x0102030405060708);
    return state;
}

TEST(character_state_matches_independent_76_byte_golden) {
    CoreAppCharacterPredictionState state = distinctive_state();
    u8 expected[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    memset(expected, 0, sizeof(expected));
    memcpy(expected, "BRLC", 4u);
    expected[4] = 1u;
    reference_vec3(expected, 8u, state.character.position);
    reference_vec3(expected, 20u, state.character.velocity);
    reference_f32(expected, 32u, state.character.radius);
    reference_f32(expected, 36u, state.character.height);
    reference_f32(expected, 40u, state.character.slope_limit);
    reference_f32(expected, 44u, state.character.step_height);
    expected[48] = 1u;
    expected[49] = 1u;
    reference_u32(expected, 52u, 11u);
    reference_u32(expected, 56u, 12u);
    reference_u32(expected, 60u, 2u);
    reference_u32(expected, 64u, 16u);
    reference_u64(expected, 68u, state.collision_context_fingerprint);
    u8 actual[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    ASSERT_TRUE(core_app_character_prediction_encode(&state, actual, sizeof(actual)));
    ASSERT_TRUE(memcmp(actual, expected, sizeof(expected)) == 0);
    CoreAppCharacterPredictionState decoded;
    ASSERT_TRUE(core_app_character_prediction_decode(actual, sizeof(actual), &decoded));
    ASSERT_EQ(decoded.collision_context_fingerprint, state.collision_context_fingerprint);
    ASSERT_EQ(decoded.character.ground_body.index, 11u);
    ASSERT_EQ(decoded.character.ground_body.generation, 12u);
    ASSERT_TRUE(decoded.character.grounded);
    ASSERT_TRUE(decoded.character.jump_requested);
    ASSERT_TRUE(memcmp(&decoded.character.position, &state.character.position, sizeof(Vec3)) == 0);
    ASSERT_TRUE(memcmp(&decoded.character.velocity, &state.character.velocity, sizeof(Vec3)) == 0);
    ASSERT_EQ(decoded.character.collision_layer, 2u);
    ASSERT_EQ(decoded.character.collision_mask, 16u);
}

static void expect_rejected_and_zeroed(const u8 *data, usize size) {
    CoreAppCharacterPredictionState out;
    CoreAppCharacterPredictionState zero;
    memset(&out, 0xa5, sizeof(out));
    memset(&zero, 0, sizeof(zero));
    ASSERT_FALSE(core_app_character_prediction_decode(data, size, &out));
    ASSERT_TRUE(memcmp(&out, &zero, sizeof(out)) == 0);
}

TEST(character_state_rejects_truncation_trailing_and_malformed_fields) {
    CoreAppCharacterPredictionState state = distinctive_state();
    u8 encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    ASSERT_TRUE(core_app_character_prediction_encode(&state, encoded, sizeof(encoded)));
    for (usize size = 0u; size < sizeof(encoded); ++size) {
        expect_rejected_and_zeroed(encoded, size);
    }
    u8 with_trailing[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES + 1u];
    memcpy(with_trailing, encoded, sizeof(encoded));
    with_trailing[sizeof(encoded)] = 0u;
    expect_rejected_and_zeroed(with_trailing, sizeof(with_trailing));
    expect_rejected_and_zeroed(NULL, sizeof(encoded));
    ASSERT_FALSE(core_app_character_prediction_decode(encoded, sizeof(encoded), NULL));

    u8 invalid[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    memcpy(invalid, encoded, sizeof(invalid));
    invalid[0] = 'X';
    expect_rejected_and_zeroed(invalid, sizeof(invalid));
    memcpy(invalid, encoded, sizeof(invalid));
    invalid[4] = 2u;
    expect_rejected_and_zeroed(invalid, sizeof(invalid));
    const usize reserved[] = {5u, 6u, 7u, 50u, 51u};
    for (u32 i = 0u; i < 5u; ++i) {
        memcpy(invalid, encoded, sizeof(invalid));
        invalid[reserved[i]] = 1u;
        expect_rejected_and_zeroed(invalid, sizeof(invalid));
    }
    const usize booleans[] = {48u, 49u};
    for (u32 i = 0u; i < 2u; ++i) {
        memcpy(invalid, encoded, sizeof(invalid));
        invalid[booleans[i]] = 2u;
        expect_rejected_and_zeroed(invalid, sizeof(invalid));
    }
    const usize floats[] = {8u, 20u, 32u, 36u, 40u, 44u};
    const u32 nonfinite[] = {UINT32_C(0x7f800000), UINT32_C(0xff800000), UINT32_C(0x7fc00000)};
    for (u32 i = 0u; i < 6u; ++i) {
        memcpy(invalid, encoded, sizeof(invalid));
        reference_u32(invalid, floats[i], nonfinite[i % 3u]);
        expect_rejected_and_zeroed(invalid, sizeof(invalid));
    }
    memcpy(invalid, encoded, sizeof(invalid));
    reference_f32(invalid, 32u, 0.0f);
    expect_rejected_and_zeroed(invalid, sizeof(invalid));
    memcpy(invalid, encoded, sizeof(invalid));
    reference_f32(invalid, 36u, -1.0f);
    expect_rejected_and_zeroed(invalid, sizeof(invalid));

    memcpy(invalid, encoded, sizeof(invalid));
    reference_u32(invalid, 56u, 0u);
    expect_rejected_and_zeroed(invalid, sizeof(invalid));
    memcpy(invalid, encoded, sizeof(invalid));
    reference_u32(invalid, 52u, UINT32_MAX);
    expect_rejected_and_zeroed(invalid, sizeof(invalid));
}

TEST(character_state_encode_failures_preserve_caller_bytes) {
    u8 output[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    u8 before[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    memset(output, 0xa5, sizeof(output));
    memcpy(before, output, sizeof(before));
    ASSERT_FALSE(core_app_character_prediction_encode(NULL, output, sizeof(output)));
    ASSERT_TRUE(memcmp(output, before, sizeof(output)) == 0);
    CoreAppCharacterPredictionState state = distinctive_state();
    ASSERT_FALSE(core_app_character_prediction_encode(&state, NULL, sizeof(output)));
    ASSERT_FALSE(core_app_character_prediction_encode(&state, output, sizeof(output) - 1u));
    ASSERT_TRUE(memcmp(output, before, sizeof(output)) == 0);
    state.character.radius = 0.0f;
    ASSERT_FALSE(core_app_character_prediction_encode(&state, output, sizeof(output)));
    ASSERT_TRUE(memcmp(output, before, sizeof(output)) == 0);
    state = distinctive_state();
    state.character.height = (f32)NAN;
    ASSERT_FALSE(core_app_character_prediction_encode(&state, output, sizeof(output)));
    ASSERT_TRUE(memcmp(output, before, sizeof(output)) == 0);
    state = distinctive_state();
    state.character.ground_body = (PhysicsBodyHandle){11u, 0u};
    ASSERT_FALSE(core_app_character_prediction_encode(&state, output, sizeof(output)));
    ASSERT_TRUE(memcmp(output, before, sizeof(output)) == 0);
    state.character.ground_body = PHYSICS_BODY_HANDLE_INVALID;
    ASSERT_TRUE(core_app_character_prediction_encode(&state, output, sizeof(output)));
    CoreAppCharacterPredictionState decoded;
    ASSERT_TRUE(core_app_character_prediction_decode(output, sizeof(output), &decoded));
    ASSERT_EQ(decoded.character.ground_body.index, UINT32_MAX);
    ASSERT_EQ(decoded.character.ground_body.generation, 0u);
}

static PhysicsReplayContextResult append_context(
    PhysicsReplayContextHistory *history, const PhysicsWorld *world,
    u64 level, u64 tick, u64 revision) {
    u8 encoded[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    usize size = physics_replay_context_encode(world, level, tick, revision,
                                               encoded, sizeof(encoded));
    if (size == 0u) return PHYSICS_REPLAY_CONTEXT_INVALID;
    return physics_replay_context_history_append(history, encoded, size);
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

TEST(character_step_uses_the_context_of_the_actual_input_tick) {
    PhysicsWorld *authoritative = physics_world_create(3u);
    PhysicsReplayContextHistory *history = physics_replay_context_history_create(4u);
    PhysicsReplayContextWorld *replay_world = physics_replay_context_world_create(3u);
    ASSERT_NOT_NULL(authoritative);
    ASSERT_NOT_NULL(history);
    ASSERT_NOT_NULL(replay_world);
    ASSERT_TRUE(physics_body_handle_is_valid(physics_body_create(
        authoritative, vec3(0,-1,0), vec3(16,1,16), 0.0f, true, 0u)));
    PhysicsBodyHandle wall = physics_body_create(
        authoritative, vec3(0,0.5f,1), vec3(1,1,0.25f), 0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(wall));
    CharacterController initial_character = character_create(vec3(0,0.5f,0), 0.4f, 2.0f);
    u64 initial_fingerprint = 0u;
    ASSERT_TRUE(physics_replay_context_fingerprint(authoritative, &initial_fingerprint));
    ASSERT_EQ(append_context(history, authoritative, 3u, 1u, 1u),
              PHYSICS_REPLAY_CONTEXT_OK);

    BreakKernelMoveInput move;
    BreakKernelMoveOutput move_output;
    memset(&move, 0, sizeof(move));
    move.forward = 1.0f;
    CharacterController directly_stepped_character = initial_character;
    ASSERT_EQ(break_kernel_move_wish(&move, &move_output), BREAK_KERNEL_OK);
    character_update(&directly_stepped_character, authoritative, CORE_APP_FIXED_DT,
                     move_output.wish, false);
    CharacterController direct_first = directly_stepped_character;

    physics_body_park(authoritative, wall);
    u64 changed_fingerprint = 0u;
    ASSERT_TRUE(physics_replay_context_fingerprint(authoritative, &changed_fingerprint));
    ASSERT_EQ(append_context(history, authoritative, 3u, 2u, 2u),
              PHYSICS_REPLAY_CONTEXT_OK);
    character_update(&directly_stepped_character, authoritative, CORE_APP_FIXED_DT,
                     move_output.wish, false);

    CoreAppCharacterPredictionStepContext context = {history, replay_world, 3u};
    CoreAppCharacterPredictionState input_state = {initial_character, initial_fingerprint};
    CoreAppCharacterPredictionState first;
    CoreAppCharacterPredictionState second;
    CoreAppCharacterPredictionState replayed_first;
    u8 initial_encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    u8 encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    u8 input[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
    input[4] = 8u;
    ASSERT_TRUE(core_app_character_prediction_encode(
        &input_state, initial_encoded, sizeof(initial_encoded)));
    ASSERT_TRUE(core_app_character_prediction_step_tick(
        &context, 1u, initial_encoded, input, encoded));
    ASSERT_TRUE(core_app_character_prediction_decode(encoded, sizeof(encoded), &first));
    ASSERT_EQ(first.collision_context_fingerprint, initial_fingerprint);
    assert_character_equal(&first.character, &direct_first);
    ASSERT_EQ(physics_replay_context_world_revision(replay_world), 1u);
    {
        CoreAppCharacterPredictionState wrong = first;
        u8 wrong_encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
        u8 preserved[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
        wrong.collision_context_fingerprint ^= 1u;
        ASSERT_TRUE(core_app_character_prediction_encode(&wrong, wrong_encoded,
                                                         sizeof(wrong_encoded)));
        memcpy(preserved, encoded, sizeof(preserved));
        ASSERT_FALSE(core_app_character_prediction_step_tick(
            &context, 2u, wrong_encoded, input, encoded));
        ASSERT_TRUE(memcmp(encoded, preserved, sizeof(encoded)) == 0);
    }
    ASSERT_TRUE(core_app_character_prediction_step_tick(
        &context, 2u, encoded, input, encoded));
    ASSERT_TRUE(core_app_character_prediction_decode(encoded, sizeof(encoded), &second));
    ASSERT_EQ(second.collision_context_fingerprint, changed_fingerprint);
    assert_character_equal(&second.character, &directly_stepped_character);
    ASSERT_EQ(physics_replay_context_world_revision(replay_world), 2u);

    ASSERT_TRUE(core_app_character_prediction_step_tick(
        &context, 1u, initial_encoded, input, encoded));
    ASSERT_TRUE(core_app_character_prediction_decode(encoded, sizeof(encoded), &replayed_first));
    ASSERT_EQ(replayed_first.collision_context_fingerprint, initial_fingerprint);
    assert_character_equal(&replayed_first.character, &direct_first);
    ASSERT_EQ(physics_replay_context_world_revision(replay_world), 1u);
    physics_replay_context_world_destroy(replay_world);
    physics_replay_context_history_destroy(history);
    physics_world_destroy(authoritative);
}

static void expect_step_failure_unchanged(CoreAppCharacterPredictionStepContext *context,
                                          u64 tick, const void *state, const void *input) {
    u8 output[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    u8 before[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    memset(output, 0xa5, sizeof(output));
    memset(before, 0xa5, sizeof(before));
    ASSERT_FALSE(core_app_character_prediction_step_tick(context, tick, state, input, output));
    ASSERT_TRUE(memcmp(output, before, sizeof(output)) == 0);
}

TEST(character_step_rejects_wrong_context_and_input_without_output) {
    PhysicsWorld *authoritative = physics_world_create(1u);
    PhysicsReplayContextHistory *history = physics_replay_context_history_create(2u);
    PhysicsReplayContextHistory *empty_history = physics_replay_context_history_create(2u);
    PhysicsReplayContextWorld *replay_world = physics_replay_context_world_create(1u);
    ASSERT_NOT_NULL(authoritative);
    ASSERT_NOT_NULL(history);
    ASSERT_NOT_NULL(empty_history);
    ASSERT_NOT_NULL(replay_world);
    ASSERT_TRUE(physics_body_handle_is_valid(physics_body_create(
        authoritative, vec3(0,-1,0), vec3(16,1,16), 0.0f, true, 0u)));
    ASSERT_EQ(append_context(history, authoritative, 3u, 1u, 1u),
              PHYSICS_REPLAY_CONTEXT_OK);
    u64 fingerprint = 0u;
    ASSERT_TRUE(physics_replay_context_fingerprint(authoritative, &fingerprint));
    CoreAppCharacterPredictionState input_state = {
        character_create(vec3(0,0.5f,0), 0.4f, 2.0f), fingerprint};
    u8 input[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
    u8 valid_state[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    ASSERT_TRUE(core_app_character_prediction_encode(&input_state, valid_state,
                                                     sizeof(valid_state)));
    CoreAppCharacterPredictionStepContext context = {history, replay_world, 3u};
    expect_step_failure_unchanged(NULL, 1u, valid_state, input);
    {
        CoreAppCharacterPredictionStepContext missing = context;
        missing.history = NULL;
        expect_step_failure_unchanged(&missing, 1u, valid_state, input);
        missing = context;
        missing.world = NULL;
        expect_step_failure_unchanged(&missing, 1u, valid_state, input);
        missing = context;
        missing.level_generation = 4u;
        expect_step_failure_unchanged(&missing, 1u, valid_state, input);
        missing = context;
        missing.history = empty_history;
        expect_step_failure_unchanged(&missing, 9u, valid_state, input);
    }
    expect_step_failure_unchanged(&context, 0u, valid_state, input);
    input_state.character.grounded = true;
    input_state.character.ground_body =
        (PhysicsBodyHandle){0u, authoritative->bodies[0].generation + 1u};
    ASSERT_TRUE(core_app_character_prediction_encode(&input_state, valid_state,
                                                     sizeof(valid_state)));
    expect_step_failure_unchanged(&context, 1u, valid_state, input);
    input_state.character = character_create(vec3(0,0.5f,0), 0.4f, 2.0f);
    ASSERT_TRUE(core_app_character_prediction_encode(&input_state, valid_state,
                                                     sizeof(valid_state)));
    input_state.collision_context_fingerprint ^= 1u;
    ASSERT_TRUE(core_app_character_prediction_encode(&input_state, valid_state,
                                                     sizeof(valid_state)));
    expect_step_failure_unchanged(&context, 1u, valid_state, input);
    input_state.collision_context_fingerprint = fingerprint;
    ASSERT_TRUE(core_app_character_prediction_encode(&input_state, valid_state,
                                                     sizeof(valid_state)));
    expect_step_failure_unchanged(&context, 1u, NULL, input);
    expect_step_failure_unchanged(&context, 1u, valid_state, NULL);
    ASSERT_FALSE(core_app_character_prediction_step_tick(
        &context, 1u, valid_state, input, NULL));
    {
        u8 malformed[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES] = {0};
        expect_step_failure_unchanged(&context, 1u, malformed, input);
    }
    for (u32 axis = 0u; axis < 3u; ++axis) {
        memset(input, 0, sizeof(input));
        reference_u32(input, 4u * axis, 9u);
        expect_step_failure_unchanged(&context, 1u, valid_state, input);
    }
    memset(input, 0, sizeof(input));
    reference_u32(input, 4u, (u32)(i32)-9);
    expect_step_failure_unchanged(&context, 1u, valid_state, input);
    physics_replay_context_world_destroy(replay_world);
    physics_replay_context_history_destroy(empty_history);
    physics_replay_context_history_destroy(history);
    physics_world_destroy(authoritative);
}

TEST(character_replay_accepts_post_step_authoritative_fingerprint) {
    PhysicsWorld *authoritative = physics_world_create(2u);
    PhysicsReplayContextHistory *history = physics_replay_context_history_create(4u);
    PhysicsReplayContextWorld *replay_world = physics_replay_context_world_create(2u);
    ASSERT_NOT_NULL(authoritative);
    ASSERT_NOT_NULL(history);
    ASSERT_NOT_NULL(replay_world);
    ASSERT_TRUE(physics_body_handle_is_valid(physics_body_create(
        authoritative, vec3(0,-1,0), vec3(16,1,16), 0.0f, true, 0u)));
    PhysicsBodyHandle wall = physics_body_create(
        authoritative, vec3(0,0.5f,1), vec3(1,1,0.25f), 0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(wall));
    u64 initial_fingerprint = 0u;
    ASSERT_TRUE(physics_replay_context_fingerprint(authoritative, &initial_fingerprint));
    ASSERT_EQ(append_context(history, authoritative, 3u, 1u, 1u),
              PHYSICS_REPLAY_CONTEXT_OK);
    CharacterController initial_character = character_create(vec3(0,0.5f,0), 0.4f, 2.0f);
    BreakKernelMoveInput move;
    BreakKernelMoveOutput move_output;
    memset(&move, 0, sizeof(move));
    move.forward = 1.0f;
    ASSERT_EQ(break_kernel_move_wish(&move, &move_output), BREAK_KERNEL_OK);
    CharacterController expected = initial_character;
    character_update(&expected, authoritative, CORE_APP_FIXED_DT, move_output.wish, false);

    CoreAppCharacterPredictionState initial = {initial_character, initial_fingerprint};
    u8 initial_encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    ASSERT_TRUE(core_app_character_prediction_encode(&initial, initial_encoded,
                                                     sizeof(initial_encoded)));
    CoreAppCharacterPredictionStepContext context = {history, replay_world, 3u};
    BreakPredictionConfig config;
    memset(&config, 0, sizeof(config));
    config.state_size = CORE_APP_CHARACTER_PREDICTION_STATE_BYTES;
    config.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    config.capacity = 8u;
    config.step_tick = core_app_character_prediction_step_tick;
    config.user = &context;
    config.initial_tick = 0u;
    config.initial_state = initial_encoded;
    BreakPrediction *prediction = NULL;
    ASSERT_EQ(break_prediction_create(&config, &prediction), BREAK_PREDICTION_OK);
    u8 input[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
    input[4] = 8u;
    ASSERT_EQ(break_prediction_apply_input(prediction, 1u, input), BREAK_PREDICTION_OK);
    CharacterController first = expected;
    physics_body_park(authoritative, wall);
    u64 changed_fingerprint = 0u;
    ASSERT_TRUE(physics_replay_context_fingerprint(authoritative, &changed_fingerprint));
    ASSERT_EQ(append_context(history, authoritative, 3u, 2u, 2u),
              PHYSICS_REPLAY_CONTEXT_OK);
    character_update(&expected, authoritative, CORE_APP_FIXED_DT, move_output.wish, false);
    ASSERT_EQ(break_prediction_apply_input(prediction, 2u, input), BREAK_PREDICTION_OK);
    CoreAppCharacterPredictionState snapshot = {first, changed_fingerprint};
    u8 snapshot_encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    ASSERT_TRUE(core_app_character_prediction_encode(&snapshot, snapshot_encoded,
                                                     sizeof(snapshot_encoded)));
    BreakPredictionReconcile report;
    ASSERT_EQ(break_prediction_reconcile(prediction, 1u, snapshot_encoded, &report),
              BREAK_PREDICTION_OK);
    ASSERT_TRUE(report.mispredicted);
    ASSERT_EQ(report.replayed, 1u);
    CoreAppCharacterPredictionState actual;
    ASSERT_TRUE(core_app_character_prediction_decode(
        break_prediction_predicted_state(prediction), CORE_APP_CHARACTER_PREDICTION_STATE_BYTES,
        &actual));
    ASSERT_EQ(actual.collision_context_fingerprint, changed_fingerprint);
    assert_character_equal(&actual.character, &expected);
    break_prediction_destroy(prediction);
    physics_replay_context_world_destroy(replay_world);
    physics_replay_context_history_destroy(history);
    physics_world_destroy(authoritative);
}

TEST_MAIN_BEGIN()
    RUN_TEST(character_state_matches_independent_76_byte_golden);
    RUN_TEST(character_state_rejects_truncation_trailing_and_malformed_fields);
    RUN_TEST(character_state_encode_failures_preserve_caller_bytes);
    RUN_TEST(character_step_uses_the_context_of_the_actual_input_tick);
    RUN_TEST(character_step_rejects_wrong_context_and_input_without_output);
    RUN_TEST(character_replay_accepts_post_step_authoritative_fingerprint);
TEST_MAIN_END()
