#include "../apps/core_app/core_app_identity_shared.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define SHARED_FUZZ_HEADER_SIZE 39u
#define SHARED_FUZZ_RECORD_SIZE 19u
#define SHARED_FUZZ_MAX_SIZE \
    (SHARED_FUZZ_HEADER_SIZE + CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES * SHARED_FUZZ_RECORD_SIZE)
#define SHARED_FUZZ_CAPACITY (SHARED_FUZZ_MAX_SIZE + 64u)

static const unsigned char k_seed[] =
    "# core_app shared identity directory 1\n"
    "6465766963653061 1\n"
    "6465766963653062 1\n";

static unsigned long long rng_state = 0x9E3779B97F4A7C15ULL;

static unsigned rnd(void) {
    rng_state = rng_state * 6364136223846793005ULL + 1442695040888963407ULL;
    return (unsigned)(rng_state >> 33);
}

static size_t mutate(unsigned char *buf, size_t size, size_t capacity) {
    unsigned ops = rnd() % 4u + 1u;
    for (unsigned i = 0u; i < ops; ++i) {
        unsigned choice = rnd() % 8u;
        if (choice == 0u && size != 0u) {
            buf[rnd() % size] = (unsigned char)rnd();
        } else if (choice == 1u && size < capacity) {
            size_t at = rnd() % (size + 1u);
            memmove(buf + at + 1u, buf + at, size - at);
            buf[at] = (unsigned char)rnd();
            ++size;
        } else if (choice == 2u && size != 0u) {
            size_t at = rnd() % size;
            memmove(buf + at, buf + at + 1u, size - at - 1u);
            --size;
        } else if (choice == 3u && size >= SHARED_FUZZ_HEADER_SIZE + 2u * SHARED_FUZZ_RECORD_SIZE) {
            static const unsigned char slots[] = {'0', '1', '7', '8', '9', ' ', '/'};
            size_t record = rnd() % 2u;
            size_t at = SHARED_FUZZ_HEADER_SIZE + record * SHARED_FUZZ_RECORD_SIZE + 17u;
            buf[at] = slots[rnd() % (sizeof slots / sizeof slots[0])];
        } else if (choice == 4u && size >= SHARED_FUZZ_HEADER_SIZE + 2u * SHARED_FUZZ_RECORD_SIZE) {
            static const unsigned char hex[] = {'0', 'a', 'f', 'A', 'F', 'g', 0u};
            size_t record = rnd() % 2u;
            size_t at = SHARED_FUZZ_HEADER_SIZE + record * SHARED_FUZZ_RECORD_SIZE + rnd() % 16u;
            buf[at] = hex[rnd() % (sizeof hex / sizeof hex[0])];
        } else if (choice == 5u && size >= SHARED_FUZZ_HEADER_SIZE + 2u * SHARED_FUZZ_RECORD_SIZE) {
            unsigned char copy[SHARED_FUZZ_RECORD_SIZE];
            size_t second = SHARED_FUZZ_HEADER_SIZE + SHARED_FUZZ_RECORD_SIZE;
            memcpy(copy, buf + SHARED_FUZZ_HEADER_SIZE, SHARED_FUZZ_RECORD_SIZE);
            memmove(buf + SHARED_FUZZ_HEADER_SIZE, buf + second, SHARED_FUZZ_RECORD_SIZE);
            memcpy(buf + second, copy, SHARED_FUZZ_RECORD_SIZE);
        } else if (choice == 6u && size != 0u) {
            buf[rnd() % size] ^= (unsigned char)(1u << (rnd() % 8u));
        } else if (size > 0u) {
            size = rnd() % size;
        }
    }
    return size;
}

static int check_document(const void *mutated, size_t mutated_size) {
    CoreAppIdentitySharedRecord records[CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES];
    char encoded[SHARED_FUZZ_MAX_SIZE];
    usize encoded_size = 0u;
    u32 count = 0u;
    CoreAppIdentitySharedResult result = core_app_identity_shared_parse_for_test(
        mutated, mutated_size, 8u, records, &count);
    if (result != CORE_APP_IDENTITY_SHARED_OK) {
        if (count != 0u) return 1;
        return 0;
    }
    if (!core_app_identity_shared_encode_for_test(records, count, encoded,
                                                   sizeof(encoded), &encoded_size)) {
        return 1;
    }
    return encoded_size == mutated_size && memcmp(encoded, mutated, mutated_size) == 0 ? 0 : 1;
}

#ifdef CORE_APP_IDENTITY_SHARED_LIBFUZZER
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);
int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (check_document(data, size) != 0) abort();
    return 0;
}
#else
int main(int argc, char **argv) {
    unsigned char mutated[SHARED_FUZZ_CAPACITY];
    long iterations = argc > 1 ? strtol(argv[1], NULL, 10) : 2000L;
    unsigned accepted = 0u;
    if (argc > 2) rng_state = (unsigned long long)strtoull(argv[2], NULL, 10) + 1u;
    if (iterations <= 0L) iterations = 2000L;
    {
        CoreAppIdentitySharedRecord records[CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES];
        u32 count = 0u;
        if (core_app_identity_shared_parse_for_test(k_seed, sizeof(k_seed) - 1u, 8u, records,
                                                    &count) != CORE_APP_IDENTITY_SHARED_OK ||
            count != 2u || check_document(k_seed, sizeof(k_seed) - 1u) != 0) {
            fprintf(stderr, "fuzz_core_app_identity_shared: seed document was not accepted\n");
            return 1;
        }
    }
    for (long it = 0; it < iterations; ++it) {
        size_t mutated_size;
        memcpy(mutated, k_seed, sizeof(k_seed) - 1u);
        mutated_size = mutate(mutated, sizeof(k_seed) - 1u, sizeof(mutated));
        if (check_document(mutated, mutated_size) != 0) {
            fprintf(stderr, "fuzz_core_app_identity_shared: failed at iteration %ld, size %lu\n",
                    it, (unsigned long)mutated_size);
            return 1;
        }
        {
            CoreAppIdentitySharedRecord records[CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES];
            u32 count = 0u;
            if (core_app_identity_shared_parse_for_test(mutated, mutated_size, 8u, records,
                                                        &count) == CORE_APP_IDENTITY_SHARED_OK) {
                ++accepted;
            }
        }
    }
    printf("fuzz_core_app_identity_shared: iterations=%ld accepted=%u\n", iterations, accepted);
    if (accepted == 0u) {
        fprintf(stderr, "fuzz_core_app_identity_shared: no mutated document was accepted\n");
        return 1;
    }
    return 0;
}
#endif
