#include "test_framework.h"

#include "core_app_character_prediction.h"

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
    state.character.height = 0.0f / 0.0f;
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

TEST_MAIN_BEGIN()
    RUN_TEST(character_state_matches_independent_76_byte_golden);
    RUN_TEST(character_state_rejects_truncation_trailing_and_malformed_fields);
    RUN_TEST(character_state_encode_failures_preserve_caller_bytes);
TEST_MAIN_END()
