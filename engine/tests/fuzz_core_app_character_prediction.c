#include "core_app_character_prediction.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHARACTER_FUZZ_CAPACITY (CORE_APP_CHARACTER_PREDICTION_STATE_BYTES + 1u)

static u64 rng_state = UINT64_C(0x9e3779b97f4a7c15);
static u64 accepted_inputs;
static u64 rejected_inputs;

static u32 next_random(void) {
    rng_state = rng_state * UINT64_C(6364136223846793005) +
                UINT64_C(1442695040888963407);
    return (u32)(rng_state >> 32u);
}

static void put32(u8 *out, u32 value) {
    for (u32 i = 0u; i < 4u; ++i) out[i] = (u8)(value >> (8u * i));
}

static int check_input(const u8 *data, usize size) {
    CoreAppCharacterPredictionState decoded;
    CoreAppCharacterPredictionState zero;
    memset(&decoded, 0xa5, sizeof(decoded));
    memset(&zero, 0, sizeof(zero));
    if (!core_app_character_prediction_decode(data, size, &decoded)) {
        rejected_inputs++;
        if (memcmp(&decoded, &zero, sizeof(zero)) != 0) {
            fprintf(stderr, "fuzz_core_app_character_prediction: rejection left output\n");
            return 1;
        }
        return 0;
    }
    u8 encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    if (size != CORE_APP_CHARACTER_PREDICTION_STATE_BYTES ||
        !core_app_character_prediction_encode(&decoded, encoded, sizeof(encoded)) ||
        memcmp(encoded, data, sizeof(encoded)) != 0) {
        fprintf(stderr, "fuzz_core_app_character_prediction: accepted input is not canonical\n");
        return 1;
    }
    accepted_inputs++;
    return 0;
}

static usize mutate(u8 *data, usize size) {
    u32 operations = next_random() % 3u + 1u;
    static const usize reserved[] = {5u, 6u, 7u, 50u, 51u};
    static const usize floats[] = {8u, 12u, 16u, 20u, 24u, 28u, 32u, 36u, 40u, 44u};
    static const u32 nonfinite[] = {
        UINT32_C(0x7f800000), UINT32_C(0xff800000), UINT32_C(0x7fc00000)
    };
    for (u32 i = 0u; i < operations; ++i) {
        u32 choice = next_random() % 14u;
        if (choice == 0u && size != 0u) {
            data[next_random() % size] ^= (u8)(1u << (next_random() % 8u));
        } else if (choice == 1u && size < CHARACTER_FUZZ_CAPACITY) {
            usize at = next_random() % (size + 1u);
            memmove(data + at + 1u, data + at, size - at);
            data[at] = (u8)next_random();
            size++;
        } else if (choice == 2u && size != 0u) {
            usize at = next_random() % size;
            memmove(data + at, data + at + 1u, size - at - 1u);
            size--;
        } else if (choice == 3u && size != 0u) {
            size = next_random() % size;
        } else if (choice == 4u && size >= 4u) {
            data[next_random() % 4u] = (u8)next_random();
        } else if (choice == 5u && size >= 5u) {
            data[4] = (u8)next_random();
        } else if (choice == 6u && size >= 50u) {
            data[48u + next_random() % 2u] = (u8)next_random();
        } else if (choice == 7u && size >= 52u) {
            data[reserved[next_random() % 5u]] = (u8)next_random();
        } else if (choice == 8u && size >= 60u) {
            put32(data + (next_random() & 1u ? 52u : 56u), next_random());
        } else if (choice == 9u && size >= 68u) {
            put32(data + (next_random() & 1u ? 60u : 64u), next_random());
        } else if (choice == 10u && size >= 76u) {
            data[68u + next_random() % 8u] ^= (u8)(1u << (next_random() % 8u));
        } else if (choice == 11u && size >= 48u) {
            put32(data + floats[next_random() % 10u], nonfinite[next_random() % 3u]);
        } else if (choice == 12u && size >= 40u) {
            put32(data + (next_random() & 1u ? 32u : 36u),
                  next_random() & 1u ? 0u : UINT32_C(0xbf800000));
        } else if (size != 0u) {
            data[next_random() % size] ^= 1u;
        }
    }
    return size;
}

int main(int argc, char **argv) {
    u64 iterations = 2000u;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            rng_state = strtoull(argv[++i], NULL, 10) + 1u;
        } else if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc) {
            iterations = strtoull(argv[++i], NULL, 10);
        } else {
            fprintf(stderr, "usage: fuzz_core_app_character_prediction [--seed N] [--iterations N]\n");
            return 2;
        }
    }
    if (iterations == 0u) iterations = 2000u;
    CoreAppCharacterPredictionState state;
    memset(&state, 0, sizeof(state));
    state.character = character_create(vec3(1.0f, 2.0f, 3.0f), 0.4f, 2.0f);
    state.character.velocity = vec3(4.0f, 5.0f, 6.0f);
    state.character.slope_limit = 0.7f;
    state.character.step_height = 0.3f;
    state.character.grounded = true;
    state.character.jump_requested = true;
    state.character.ground_body = (PhysicsBodyHandle){0u, 1u};
    state.character.collision_layer = 2u;
    state.character.collision_mask = 16u;
    state.collision_context_fingerprint = UINT64_C(0x0102030405060708);
    u8 seed[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    if (!core_app_character_prediction_encode(&state, seed, sizeof(seed)) ||
        check_input(seed, sizeof(seed)) != 0) {
        return 1;
    }
    u8 input[CHARACTER_FUZZ_CAPACITY];
    memcpy(input, seed, sizeof(seed));
    input[sizeof(seed)] = 0u;
    if (check_input(input, sizeof(input)) != 0) return 1;
    for (usize size = 0u; size < sizeof(seed); ++size) {
        if (check_input(seed, size) != 0) {
            fprintf(stderr, "fuzz_core_app_character_prediction: truncation=%lu\n",
                    (unsigned long)size);
            return 1;
        }
    }
    for (u64 i = 0u; i < iterations; ++i) {
        memcpy(input, seed, sizeof(seed));
        usize size = mutate(input, sizeof(seed));
        if (check_input(input, size) != 0) {
            fprintf(stderr, "fuzz_core_app_character_prediction: iteration=%llu size=%lu\n",
                    (unsigned long long)i, (unsigned long)size);
            return 1;
        }
    }
    printf("fuzz_core_app_character_prediction: iterations=%llu accepted=%llu rejected=%llu\n",
           (unsigned long long)iterations, (unsigned long long)accepted_inputs,
           (unsigned long long)rejected_inputs);
    return 0;
}
