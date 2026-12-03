#include "fuzz_core_app_checkpoint_mutator.h"

#include <string.h>

static uint32_t next_random(uint32_t *state) {
    *state = *state * 1664525u + 1013904223u;
    return *state;
}

static size_t random_below(uint32_t *state, size_t bound) {
    if (bound <= 1u) return 0u;
#if SIZE_MAX > UINT32_MAX
    if (bound > UINT32_MAX) {
        uint64_t value = ((uint64_t)next_random(state) << 32) |
                         (uint64_t)next_random(state);
        return (size_t)(value % (uint64_t)bound);
    }
#endif
    return (size_t)(next_random(state) % (uint32_t)bound);
}

static size_t flip_bit(uint8_t *data, size_t size, uint32_t *state) {
    size_t at = random_below(state, size);
    data[at] ^= (uint8_t)(1u << (next_random(state) & 7u));
    return size;
}

size_t core_app_checkpoint_mutate(uint8_t *data, size_t size,
                                  size_t max_size, unsigned int seed) {
    static const uint8_t prefix[] = {'C', 'O', 'R', 'E', 'C', 'K', 'P', 'T'};
    uint32_t state = (uint32_t)seed;

    if (!data || max_size == 0u || size > max_size) return 0u;
    if (size == 0u) {
        size_t prefix_size = max_size < sizeof(prefix) ? max_size : sizeof(prefix);
        memcpy(data, prefix, prefix_size);
        return prefix_size;
    }

    switch (next_random(&state) % 7u) {
        case 0u: {
            return flip_bit(data, size, &state);
        }
        case 1u: {
            if (size < 4u) return flip_bit(data, size, &state);
            size_t at = random_below(&state, size - 3u);
            data[at] = 0xFFu;
            data[at + 1u] = 0xFFu;
            data[at + 2u] = 0xFFu;
            data[at + 3u] = 0xFFu;
            return size;
        }
        case 2u: {
            size_t at = random_below(&state, size);
            size_t run = (size_t)(next_random(&state) % 32u) + 1u;
            if (run > size - at) run = size - at;
            memset(data + at, 0, run);
            return size;
        }
        case 3u: {
            return random_below(&state, size);
        }
        case 4u: {
            if (size < max_size) {
                size_t at = random_below(&state, size + 1u);
                memmove(data + at + 1u, data + at, size - at);
                data[at] = (uint8_t)next_random(&state);
                return size + 1u;
            }
            return flip_bit(data, size, &state);
        }
        case 5u: {
            size_t at = random_below(&state, size);
            memmove(data + at, data + at + 1u, size - at - 1u);
            return size - 1u;
        }
        case 6u: {
            size_t at = random_below(&state, size);
            size_t run = (size_t)(next_random(&state) % 32u) + 1u;
            if (run > size - at) run = size - at;
            if (size < max_size && run <= max_size - size) {
                memmove(data + at + run + run, data + at + run, size - at - run);
                memmove(data + at + run, data + at, run);
                return size + run;
            }
            return flip_bit(data, size, &state);
        }
        default: {
            return flip_bit(data, size, &state);
        }
    }
}
