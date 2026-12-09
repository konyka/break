#pragma once

#include <physics/character.h>
#include <physics/physics_replay_context.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CORE_APP_CHARACTER_PREDICTION_STATE_BYTES 76u

typedef struct CoreAppCharacterPredictionState {
    CharacterController character;
    u64 collision_context_fingerprint;
} CoreAppCharacterPredictionState;

bool core_app_character_prediction_encode(
    const CoreAppCharacterPredictionState *state, u8 *out, usize capacity);
bool core_app_character_prediction_decode(
    const u8 *data, usize size, CoreAppCharacterPredictionState *out);

typedef struct CoreAppCharacterPredictionStepContext {
    PhysicsReplayContextHistory *history;
    PhysicsReplayContextWorld *world;
    u64 level_generation;
} CoreAppCharacterPredictionStepContext;

bool core_app_character_prediction_step_tick(void *user, u64 tick,
                                             const void *state, const void *input,
                                             void *out_state);

#ifdef __cplusplus
}
#endif
