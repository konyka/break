#include <network/break_combat_wire.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COMBAT_FUZZ_CAPACITY (BREAK_COMBAT_EVENT_BYTES + 1u)

static u64 rng_state = UINT64_C(0x9e3779b97f4a7c15);
static u64 accepted_fire;
static u64 accepted_event;

static u32 next_random(void) {
    rng_state = rng_state * UINT64_C(6364136223846793005) +
                UINT64_C(1442695040888963407);
    return (u32)(rng_state >> 32u);
}

static void put32(u8 *out, u32 value) {
    for (u32 i = 0u; i < 4u; ++i) out[i] = (u8)(value >> (8u * i));
}

static BreakCombatFireRequest fire_seed(void) {
    BreakCombatFireRequest request;
    memset(&request, 0, sizeof(request));
    request.sequence = 1u;
    request.level_generation = 2u;
    request.view_tick = 3u;
    request.origin = vec3(1.0f, -2.0f, 3.5f);
    request.direction = vec3(0.0f, 0.0f, 1.0f);
    request.max_distance = 100.0f;
    request.prediction_handle = 7u;
    return request;
}

static BreakCombatEvent event_seed(void) {
    BreakCombatEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_COMBAT_EVENT_DAMAGE;
    event.flags = BREAK_COMBAT_EVENT_FLAG_HIT;
    event.level_generation = 2u;
    event.event_id = 1u;
    event.transaction = 3u;
    event.source = 100u;
    event.target = 200u;
    event.weapon_id = 1u;
    event.health = 93;
    event.hit_distance = 4.5f;
    event.hit_point = vec3(1.0f, -2.0f, 3.5f);
    return event;
}

static int check_fire(const u8 *data, usize size) {
    BreakCombatFireRequest decoded;
    memset(&decoded, 0xa5, sizeof(decoded));
    BreakCombatWireResult result = break_combat_fire_decode(data, size, &decoded);
    if (result == BREAK_COMBAT_WIRE_OK) {
        u8 encoded[BREAK_COMBAT_FIRE_BYTES];
        BreakCombatWireResult encoded_result =
            break_combat_fire_encode(&decoded, encoded, sizeof(encoded));
        if (size != BREAK_COMBAT_FIRE_BYTES || encoded_result != BREAK_COMBAT_WIRE_OK ||
            memcmp(encoded, data, sizeof(encoded)) != 0) {
            fprintf(stderr,
                    "fuzz_break_combat_wire: accepted fire is not canonical: size=%lu encode=%d"
                    " seq=%llu level=%llu view=%llu distance=%g direction=%g,%g,%g\n",
                    (unsigned long)size, encoded_result,
                    (unsigned long long)decoded.sequence,
                    (unsigned long long)decoded.level_generation,
                    (unsigned long long)decoded.view_tick, decoded.max_distance,
                    decoded.direction.e[0], decoded.direction.e[1], decoded.direction.e[2]);
            if (size == BREAK_COMBAT_FIRE_BYTES && encoded_result == BREAK_COMBAT_WIRE_OK) {
                for (usize i = 0u; i < BREAK_COMBAT_FIRE_BYTES; ++i) {
                    if (encoded[i] != data[i]) {
                        fprintf(stderr, "first difference: offset=%lu encoded=%u input=%u\n",
                                (unsigned long)i, encoded[i], data[i]);
                        break;
                    }
                }
            }
            return 1;
        }
        accepted_fire++;
        return 0;
    }
    BreakCombatFireRequest zero;
    memset(&zero, 0, sizeof(zero));
    if (memcmp(&decoded, &zero, sizeof(zero)) != 0) {
        fprintf(stderr, "fuzz_break_combat_wire: rejected fire left output\n");
        return 1;
    }
    return 0;
}

static int check_event(const u8 *data, usize size) {
    BreakCombatEvent decoded;
    memset(&decoded, 0xa5, sizeof(decoded));
    BreakCombatWireResult result = break_combat_event_decode(data, size, &decoded);
    if (result == BREAK_COMBAT_WIRE_OK) {
        u8 encoded[BREAK_COMBAT_EVENT_BYTES];
        if (size != BREAK_COMBAT_EVENT_BYTES ||
            break_combat_event_encode(&decoded, encoded, sizeof(encoded)) != BREAK_COMBAT_WIRE_OK ||
            memcmp(encoded, data, sizeof(encoded)) != 0) {
            fprintf(stderr, "fuzz_break_combat_wire: accepted event is not canonical\n");
            return 1;
        }
        accepted_event++;
        return 0;
    }
    BreakCombatEvent zero;
    memset(&zero, 0, sizeof(zero));
    if (memcmp(&decoded, &zero, sizeof(zero)) != 0) {
        fprintf(stderr, "fuzz_break_combat_wire: rejected event left output\n");
        return 1;
    }
    return 0;
}

static int check_both(const u8 *data, usize size) {
    return check_fire(data, size) || check_event(data, size);
}

static usize mutate(u8 *data, usize size) {
    u32 operations = next_random() % 4u + 1u;
    for (u32 i = 0u; i < operations; ++i) {
        u32 choice = next_random() % 9u;
        if (choice == 0u && size != 0u) {
            data[next_random() % size] ^= (u8)(1u << (next_random() % 8u));
        } else if (choice == 1u && size < COMBAT_FUZZ_CAPACITY) {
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
        } else if (choice == 5u && size >= BREAK_COMBAT_EVENT_BYTES) {
            data[76u + next_random() % 4u] = (u8)next_random();
            data[5] = (u8)next_random();
            data[6u + next_random() % 2u] = (u8)next_random();
        } else if (choice == 6u && size >= BREAK_COMBAT_FIRE_BYTES) {
            static const u32 nonfinite[] = {
                UINT32_C(0x7f800000), UINT32_C(0xff800000), UINT32_C(0x7fc00000)
            };
            u32 offset = 32u + next_random() % 7u * 4u;
            if (offset == 60u) offset = 56u;
            put32(data + offset, nonfinite[next_random() % 3u]);
        } else if (choice == 7u && size >= BREAK_COMBAT_EVENT_BYTES) {
            u32 offset = 60u + next_random() % 4u * 4u;
            put32(data + offset, next_random() & 1u ? UINT32_C(0x7fc00000) :
                                                       UINT32_C(0x7f800000));
        } else if (size >= 16u) {
            memset(data + 8u, 0, 8u);
        }
    }
    return size;
}

#ifdef COMBAT_WIRE_LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (check_both(data, size) != 0) abort();
    return 0;
}
#else
int main(int argc, char **argv) {
    u64 iterations = 2000u;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            rng_state = strtoull(argv[++i], NULL, 10) + 1u;
        } else if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc) {
            iterations = strtoull(argv[++i], NULL, 10);
        } else {
            fprintf(stderr, "usage: fuzz_break_combat_wire [--seed N] [--iterations N]\n");
            return 2;
        }
    }
    if (iterations == 0u) iterations = 2000u;
    BreakCombatFireRequest fire = fire_seed();
    BreakCombatEvent event = event_seed();
    u8 seeds[2][BREAK_COMBAT_EVENT_BYTES];
    if (break_combat_fire_encode(&fire, seeds[0], BREAK_COMBAT_FIRE_BYTES) !=
            BREAK_COMBAT_WIRE_OK ||
        break_combat_event_encode(&event, seeds[1], BREAK_COMBAT_EVENT_BYTES) !=
            BREAK_COMBAT_WIRE_OK) return 2;
    if (check_both(seeds[0], BREAK_COMBAT_FIRE_BYTES) != 0 ||
        check_both(seeds[1], BREAK_COMBAT_EVENT_BYTES) != 0) return 1;
    u8 fire_with_trailing[BREAK_COMBAT_FIRE_BYTES + 1u];
    u8 event_with_trailing[BREAK_COMBAT_EVENT_BYTES + 1u];
    memcpy(fire_with_trailing, seeds[0], BREAK_COMBAT_FIRE_BYTES);
    memcpy(event_with_trailing, seeds[1], BREAK_COMBAT_EVENT_BYTES);
    fire_with_trailing[BREAK_COMBAT_FIRE_BYTES] = 0u;
    event_with_trailing[BREAK_COMBAT_EVENT_BYTES] = 0u;
    if (check_both(fire_with_trailing, sizeof(fire_with_trailing)) != 0 ||
        check_both(event_with_trailing, sizeof(event_with_trailing)) != 0) {
        return 1;
    }
    u8 input[COMBAT_FUZZ_CAPACITY];
    for (u64 i = 0u; i < iterations; ++i) {
        usize which = next_random() % 2u;
        usize size = which == 0u ? BREAK_COMBAT_FIRE_BYTES : BREAK_COMBAT_EVENT_BYTES;
        memcpy(input, seeds[which], size);
        size = mutate(input, size);
        if (check_both(input, size) != 0) {
            fprintf(stderr, "fuzz_break_combat_wire: iteration=%llu size=%lu\n",
                    (unsigned long long)i, (unsigned long)size);
            return 1;
        }
    }
    printf("fuzz_break_combat_wire: iterations=%llu accepted_fire=%llu accepted_event=%llu\n",
           (unsigned long long)iterations, (unsigned long long)accepted_fire,
           (unsigned long long)accepted_event);
    return 0;
}
#endif
