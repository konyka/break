#include "core_app_character_prediction.h"

#include "core_app_network.h"
#include "core_app_simulation.h"

#include <math.h>
#include <string.h>

static u32 character_get_u32(const u8 *data) {
    return (u32)data[0] | ((u32)data[1] << 8u) | ((u32)data[2] << 16u) |
           ((u32)data[3] << 24u);
}

static u64 character_get_u64(const u8 *data) {
    u64 value = 0u;
    for (u32 i = 0u; i < 8u; ++i) value |= (u64)data[i] << (8u * i);
    return value;
}

static void character_put_u32(u8 *out, u32 value) {
    for (u32 i = 0u; i < 4u; ++i) out[i] = (u8)(value >> (8u * i));
}

static void character_put_u64(u8 *out, u64 value) {
    for (u32 i = 0u; i < 8u; ++i) out[i] = (u8)(value >> (8u * i));
}

static f32 character_get_f32(const u8 *data) {
    u32 bits = character_get_u32(data);
    f32 value;
    memcpy(&value, &bits, sizeof(value));
    return value;
}

static void character_put_f32(u8 *out, f32 value) {
    u32 bits;
    memcpy(&bits, &value, sizeof(bits));
    character_put_u32(out, bits);
}

static Vec3 character_get_vec3(const u8 *data) {
    Vec3 value;
    for (u32 i = 0u; i < 3u; ++i) value.e[i] = character_get_f32(data + 4u * i);
    return value;
}

static void character_put_vec3(u8 *out, Vec3 value) {
    for (u32 i = 0u; i < 3u; ++i) character_put_f32(out + 4u * i, value.e[i]);
}

static bool character_vec3_finite(Vec3 value) {
    for (u32 i = 0u; i < 3u; ++i) {
        if (!isfinite(value.e[i])) return false;
    }
    return true;
}

static bool character_support_valid(PhysicsBodyHandle support) {
    if (support.index == UINT32_MAX && support.generation == 0u) return true;
    return support.index != UINT32_MAX && support.generation != 0u;
}

static bool character_state_valid(const CoreAppCharacterPredictionState *state) {
    if (!state || !character_vec3_finite(state->character.position) ||
        !character_vec3_finite(state->character.velocity) ||
        !isfinite(state->character.radius) || !isfinite(state->character.height) ||
        !isfinite(state->character.slope_limit) || !isfinite(state->character.step_height) ||
        state->character.radius <= 0.0f || state->character.height <= 0.0f) {
        return false;
    }
    return character_support_valid(state->character.ground_body);
}

bool core_app_character_prediction_encode(
    const CoreAppCharacterPredictionState *state, u8 *out, usize capacity) {
    if (!out || capacity < CORE_APP_CHARACTER_PREDICTION_STATE_BYTES ||
        !character_state_valid(state)) {
        return false;
    }
    u8 encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    memset(encoded, 0, sizeof(encoded));
    memcpy(encoded, "BRLC", 4u);
    encoded[4] = 1u;
    character_put_vec3(encoded + 8u, state->character.position);
    character_put_vec3(encoded + 20u, state->character.velocity);
    character_put_f32(encoded + 32u, state->character.radius);
    character_put_f32(encoded + 36u, state->character.height);
    character_put_f32(encoded + 40u, state->character.slope_limit);
    character_put_f32(encoded + 44u, state->character.step_height);
    encoded[48] = state->character.grounded ? 1u : 0u;
    encoded[49] = state->character.jump_requested ? 1u : 0u;
    character_put_u32(encoded + 52u, state->character.ground_body.index);
    character_put_u32(encoded + 56u, state->character.ground_body.generation);
    character_put_u32(encoded + 60u, state->character.collision_layer);
    character_put_u32(encoded + 64u, state->character.collision_mask);
    character_put_u64(encoded + 68u, state->collision_context_fingerprint);
    memcpy(out, encoded, sizeof(encoded));
    return true;
}

bool core_app_character_prediction_decode(
    const u8 *data, usize size, CoreAppCharacterPredictionState *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!out || !data || size != CORE_APP_CHARACTER_PREDICTION_STATE_BYTES) return false;
    if (memcmp(data, "BRLC", 4u) != 0 || data[4] != 1u ||
        data[5] != 0u || data[6] != 0u || data[7] != 0u ||
        data[50] != 0u || data[51] != 0u || data[48] > 1u || data[49] > 1u) {
        return false;
    }
    CoreAppCharacterPredictionState state;
    memset(&state, 0, sizeof(state));
    state.character.position = character_get_vec3(data + 8u);
    state.character.velocity = character_get_vec3(data + 20u);
    state.character.radius = character_get_f32(data + 32u);
    state.character.height = character_get_f32(data + 36u);
    state.character.slope_limit = character_get_f32(data + 40u);
    state.character.step_height = character_get_f32(data + 44u);
    state.character.grounded = data[48] != 0u;
    state.character.jump_requested = data[49] != 0u;
    state.character.ground_body.index = character_get_u32(data + 52u);
    state.character.ground_body.generation = character_get_u32(data + 56u);
    state.character.collision_layer = character_get_u32(data + 60u);
    state.character.collision_mask = character_get_u32(data + 64u);
    state.collision_context_fingerprint = character_get_u64(data + 68u);
    if (!character_state_valid(&state)) return false;
    *out = state;
    return true;
}

bool core_app_character_prediction_step_tick(void *user, u64 tick,
                                             const void *state, const void *input,
                                             void *out_state) {
    CoreAppCharacterPredictionStepContext *context =
        (CoreAppCharacterPredictionStepContext *)user;
    CoreAppCharacterPredictionState next;
    const u8 *input_bytes = (const u8 *)input;
    PhysicsReplayContextView view;
    PhysicsWorld *world;
    u64 fingerprint;
    BreakKernelMoveInput move;
    BreakKernelMoveOutput move_output;
    u8 encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    if (!context || !context->history || !context->world || !state || !input || !out_state ||
        tick == 0u) {
        return false;
    }
    if (!core_app_character_prediction_decode(state, CORE_APP_CHARACTER_PREDICTION_STATE_BYTES,
                                              &next)) {
        return false;
    }
    const i32 ax = (i32)character_get_u32(input_bytes);
    const i32 ay = (i32)character_get_u32(input_bytes + 4u);
    const i32 az = (i32)character_get_u32(input_bytes + 8u);
    if (ax < -CORE_APP_PREDICTION_MAX_ACCEL || ax > CORE_APP_PREDICTION_MAX_ACCEL ||
        ay < -CORE_APP_PREDICTION_MAX_ACCEL || ay > CORE_APP_PREDICTION_MAX_ACCEL ||
        az < -CORE_APP_PREDICTION_MAX_ACCEL || az > CORE_APP_PREDICTION_MAX_ACCEL) {
        return false;
    }
    if (tick != 1u) {
        PhysicsReplayContextView previous;
        if (physics_replay_context_history_select(context->history, context->level_generation,
                                                  tick - 1u, &previous) !=
                PHYSICS_REPLAY_CONTEXT_OK ||
            next.collision_context_fingerprint != previous.header.content_fingerprint) {
            return false;
        }
    }
    if (physics_replay_context_history_select(context->history, context->level_generation,
                                              tick, &view) != PHYSICS_REPLAY_CONTEXT_OK ||
        (tick == 1u && next.collision_context_fingerprint != view.header.content_fingerprint)) {
        return false;
    }
    if (physics_replay_context_world_reset(context->world, context->level_generation) !=
            PHYSICS_REPLAY_CONTEXT_OK ||
        physics_replay_context_world_apply(context->world, &view) != PHYSICS_REPLAY_CONTEXT_OK) {
        return false;
    }
    world = physics_replay_context_world_active(context->world);
    if (!world || !physics_replay_context_fingerprint(world, &fingerprint) ||
        fingerprint != view.header.content_fingerprint) {
        return false;
    }
    if (next.character.ground_body.index != UINT32_MAX &&
        !physics_body_resolve(world, next.character.ground_body)) {
        return false;
    }
    memset(&move, 0, sizeof(move));
    move.strafe = (f32)ax / 8.0f;
    move.forward = (f32)ay / 8.0f;
    if (break_kernel_move_wish(&move, &move_output) != BREAK_KERNEL_OK) return false;
    character_update(&next.character, world, CORE_APP_FIXED_DT, move_output.wish, false);
    if (!physics_replay_context_fingerprint(world, &next.collision_context_fingerprint) ||
        !core_app_character_prediction_encode(&next, encoded, sizeof(encoded))) {
        return false;
    }
    memcpy(out_state, encoded, sizeof(encoded));
    return true;
}
