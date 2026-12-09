#include <physics/physics_replay_context.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REPLAY_FUZZ_CAPACITY (PHYSICS_REPLAY_CONTEXT_MAX_BYTES + 1u)

static u64 rng_state = UINT64_C(0x9e3779b97f4a7c15);
static u64 accepted_inputs;
static u64 rejected_inputs;
static u8 seed_bytes[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
static usize seed_size;

static u32 next_random(void) {
    rng_state = rng_state * UINT64_C(6364136223846793005) +
                UINT64_C(1442695040888963407);
    return (u32)(rng_state >> 32u);
}

static void put32(u8 *out, u32 value) {
    for (u32 i = 0u; i < 4u; ++i) out[i] = (u8)(value >> (8u * i));
}

static PhysicsWorld *make_seed_world(void) {
    PhysicsWorld *world = physics_world_create(5u);
    if (!world) return NULL;
    PhysicsBodyHandle bodies[5];
    bodies[0] = physics_body_create(world, vec3(0,-1,0), vec3(16,1,16), 0.0f, true, 0u);
    bodies[1] = physics_body_create(world, vec3(2.5f,1,1.5f), vec3(1.5f,1,0.5f),
                                    0.0f, true, 0u);
    bodies[2] = physics_body_create_sphere(world, vec3(-2,2,1), 0.5f, 2.0f, false, 7u);
    bodies[3] = physics_body_create_capsule(world, vec3(1,3,-1), 0.4f, 0.8f,
                                            3.0f, false, 8u);
    bodies[4] = physics_body_create(world, vec3(8,0,8), vec3(1,1,1), 0.0f, true, 9u);
    for (u32 i = 0u; i < 5u; ++i) {
        if (!physics_body_handle_is_valid(bodies[i])) {
            physics_world_destroy(world);
            return NULL;
        }
    }
    physics_body_set_collision_filter(world, bodies[2], 2u, 4u);
    physics_body_set_collision_filter(world, bodies[3], 8u, 16u);
    physics_body_park(world, bodies[1]);
    return world;
}

#define FUZZ_REQUIRE(condition, message) \
    do { \
        if (!(condition)) { \
            fprintf(stderr, "fuzz_physics_replay_context: %s at line %d\n", message, __LINE__); \
            goto done; \
        } \
    } while (0)

static int check_input(const u8 *data, usize size) {
    PhysicsReplayContextFrame decoded;
    PhysicsReplayContextFrame zero;
    PhysicsReplayContextHistory *history = NULL;
    PhysicsReplayContextWorld *context = NULL;
    PhysicsReplayContextView before;
    PhysicsReplayContextView after;
    PhysicsReplayContextView future;
    u8 before_bytes[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    u8 encoded[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    int failed = 1;
    memset(&decoded, 0xa5, sizeof(decoded));
    memset(&zero, 0, sizeof(zero));
    bool accepted = physics_replay_context_decode(data, size, &decoded);

    history = physics_replay_context_history_create(2u);
    FUZZ_REQUIRE(history != NULL, "history allocation failed");
    FUZZ_REQUIRE(physics_replay_context_history_append(history, seed_bytes, seed_size) ==
                     PHYSICS_REPLAY_CONTEXT_OK,
                 "canonical seed was not accepted by history");
    FUZZ_REQUIRE(physics_replay_context_history_select(history, 3u, UINT64_MAX, &before) ==
                     PHYSICS_REPLAY_CONTEXT_OK && before.encoded_size <= sizeof(before_bytes),
                 "cannot read history before mutation");
    memcpy(before_bytes, before.encoded, before.encoded_size);
    PhysicsReplayContextResult history_result =
        physics_replay_context_history_append(history, data, size);
    if (history_result != PHYSICS_REPLAY_CONTEXT_OK) {
        FUZZ_REQUIRE(physics_replay_context_history_count(history) == 1u &&
                         physics_replay_context_history_select(history, 3u, UINT64_MAX, &after) ==
                             PHYSICS_REPLAY_CONTEXT_OK &&
                         after.encoded_size == before.encoded_size &&
                         memcmp(after.encoded, before_bytes, before.encoded_size) == 0,
                     "rejected history input changed the retained predecessor");
    } else {
        FUZZ_REQUIRE(accepted, "history accepted bytes rejected by the strict decoder");
    }
    FUZZ_REQUIRE(physics_replay_context_history_select(history, 3u, 3u, &future) ==
                     PHYSICS_REPLAY_CONTEXT_STALE && future.encoded == NULL,
                 "history selected a future input tick");
    if (!accepted) {
        rejected_inputs++;
        FUZZ_REQUIRE(memcmp(&decoded, &zero, sizeof(zero)) == 0,
                     "rejected input left decoded output");
        failed = 0;
        goto done;
    }

    context = physics_replay_context_world_create(PHYSICS_REPLAY_CONTEXT_MAX_BODIES);
    FUZZ_REQUIRE(context != NULL, "context allocation failed");
    FUZZ_REQUIRE(physics_replay_context_world_reset(context, decoded.header.level_generation) ==
                     PHYSICS_REPLAY_CONTEXT_OK,
                 "cannot reset the canonicalization world");
    PhysicsReplayContextView view;
    view.header = decoded.header;
    view.encoded = data;
    view.encoded_size = size;
    FUZZ_REQUIRE(physics_replay_context_world_apply(context, &view) == PHYSICS_REPLAY_CONTEXT_OK,
                 "accepted input could not be applied");
    usize encoded_size = physics_replay_context_encode(
        physics_replay_context_world_active(context), decoded.header.level_generation,
        decoded.header.effective_input_tick, decoded.header.revision, encoded, sizeof(encoded));
    FUZZ_REQUIRE(encoded_size == size && memcmp(encoded, data, size) == 0,
                 "accepted input is not canonical");
    accepted_inputs++;
    failed = 0;

done:
    physics_replay_context_world_destroy(context);
    physics_replay_context_history_destroy(history);
    return failed;
}

static int check_full_preserves_predecessor(const u8 *changed, usize changed_size) {
    PhysicsReplayContextHistory *history = physics_replay_context_history_create(1u);
    if (!history) return 1;
    int failed = 1;
    FUZZ_REQUIRE(physics_replay_context_history_append(history, seed_bytes, seed_size) ==
                     PHYSICS_REPLAY_CONTEXT_OK,
                 "full fixture has no initial context");
    PhysicsReplayContextView before;
    FUZZ_REQUIRE(physics_replay_context_history_select(history, 3u, UINT64_MAX, &before) ==
                     PHYSICS_REPLAY_CONTEXT_OK,
                 "full fixture has no predecessor");
    u8 original[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    memcpy(original, before.encoded, before.encoded_size);
    FUZZ_REQUIRE(physics_replay_context_history_append(history, changed, changed_size) ==
                     PHYSICS_REPLAY_CONTEXT_FULL,
                 "full history accepted a new tick");
    PhysicsReplayContextView after;
    FUZZ_REQUIRE(physics_replay_context_history_count(history) == 1u &&
                     physics_replay_context_history_select(history, 3u, UINT64_MAX, &after) ==
                         PHYSICS_REPLAY_CONTEXT_OK &&
                     after.encoded_size == before.encoded_size &&
                     memcmp(after.encoded, original, before.encoded_size) == 0,
                 "FULL overwrote the unconfirmed predecessor");
    failed = 0;
done:
    physics_replay_context_history_destroy(history);
    return failed;
}

static usize mutate(u8 *data, usize size) {
    u32 operations = next_random() % 3u + 1u;
    for (u32 i = 0u; i < operations; ++i) {
        u32 choice = next_random() % 12u;
        if (choice == 0u && size != 0u) {
            data[next_random() % size] ^= (u8)(1u << (next_random() % 8u));
        } else if (choice == 1u && size < REPLAY_FUZZ_CAPACITY) {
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
        } else if (choice == 4u && size >= 8u) {
            data[5u + next_random() % 3u] = (u8)next_random();
        } else if (choice == 5u && size >= 36u) {
            put32(data + 32u, next_random());
        } else if (choice == 6u && size >= 40u) {
            put32(data + 36u, next_random());
        } else if (choice == 7u && size >= 32u) {
            put32(data + 24u, next_random());
            put32(data + 28u, next_random());
        } else if (choice == 8u && size >= 24u) {
            put32(data + 16u, next_random());
            put32(data + 20u, next_random());
        } else if (choice == 9u && size >= 48u) {
            data[40u + next_random() % 8u] ^= (u8)(1u << (next_random() % 8u));
        } else if (size >= PHYSICS_REPLAY_CONTEXT_HEADER_BYTES +
                               PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES) {
            static const u32 float_offsets[] = {
                0u, 12u, 24u, 36u, 48u, 52u, 56u, 88u, 100u, 104u,
                109u, 125u, 137u, 149u, 169u
            };
            static const u32 nonfinite[] = {
                UINT32_C(0x7f800000), UINT32_C(0xff800000), UINT32_C(0x7fc00000)
            };
            usize records = (size - PHYSICS_REPLAY_CONTEXT_HEADER_BYTES) /
                            PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES;
            usize record = next_random() % records;
            usize offset = PHYSICS_REPLAY_CONTEXT_HEADER_BYTES +
                           record * PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES;
            if (choice == 10u) {
                put32(data + offset + float_offsets[next_random() % 15u],
                      nonfinite[next_random() % 3u]);
            } else if (next_random() & 1u) {
                put32(data + offset + 96u, 99u);
            } else {
                data[offset + (next_random() & 1u ? 60u : 69u)] = 2u;
            }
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
            fprintf(stderr, "usage: fuzz_physics_replay_context [--seed N] [--iterations N]\n");
            return 2;
        }
    }
    if (iterations == 0u) iterations = 2000u;
    PhysicsWorld *world = make_seed_world();
    if (!world) return 2;
    seed_size = physics_replay_context_encode(world, 3u, 4u, 2u, seed_bytes,
                                              sizeof(seed_bytes));
    if (seed_size != PHYSICS_REPLAY_CONTEXT_HEADER_BYTES +
                         5u * PHYSICS_REPLAY_CONTEXT_BODY_RECORD_BYTES) {
        physics_world_destroy(world);
        return 2;
    }
    if (check_input(seed_bytes, seed_size) != 0) {
        physics_world_destroy(world);
        return 1;
    }
    u8 trailing[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
    memcpy(trailing, seed_bytes, seed_size);
    trailing[seed_size] = 0u;
    if (check_input(trailing, seed_size + 1u) != 0) {
        physics_world_destroy(world);
        return 1;
    }
    for (usize size = 0u; size < seed_size; ++size) {
        if (check_input(seed_bytes, size) != 0) {
            fprintf(stderr, "fuzz_physics_replay_context: truncation=%lu\n",
                    (unsigned long)size);
            physics_world_destroy(world);
            return 1;
        }
    }
    world->bodies[2].position.e[0] += 3.0f;
    usize changed_size = physics_replay_context_encode(world, 3u, 5u, 3u, trailing,
                                                       sizeof(trailing));
    if (changed_size == 0u || check_input(trailing, changed_size) != 0 ||
        check_full_preserves_predecessor(trailing, changed_size) != 0) {
        physics_world_destroy(world);
        return 1;
    }
    physics_world_destroy(world);

    u8 input[REPLAY_FUZZ_CAPACITY];
    for (u64 i = 0u; i < iterations; ++i) {
        memcpy(input, seed_bytes, seed_size);
        usize size = mutate(input, seed_size);
        if (check_input(input, size) != 0) {
            fprintf(stderr, "fuzz_physics_replay_context: iteration=%llu size=%lu\n",
                    (unsigned long long)i, (unsigned long)size);
            return 1;
        }
    }
    printf("fuzz_physics_replay_context: iterations=%llu accepted=%llu rejected=%llu\n",
           (unsigned long long)iterations, (unsigned long long)accepted_inputs,
           (unsigned long long)rejected_inputs);
    return 0;
}
