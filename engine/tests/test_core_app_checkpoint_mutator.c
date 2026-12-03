#include "test_framework.h"

#include "fuzz_core_app_checkpoint_mutator.h"

#include <stdint.h>
#include <string.h>

TEST(mutator_rejects_invalid_buffers_without_writing) {
    uint8_t bytes[8];
    uint8_t before[8];
    memset(bytes, 0xA5, sizeof(bytes));
    memcpy(before, bytes, sizeof(bytes));

    ASSERT_EQ(core_app_checkpoint_mutate(NULL, 0u, 8u, 0u), 0u);
    ASSERT_EQ(core_app_checkpoint_mutate(NULL, 1u, 8u, 0u), 0u);
    ASSERT_EQ(core_app_checkpoint_mutate(bytes, 1u, 0u, 0u), 0u);
    ASSERT_EQ(core_app_checkpoint_mutate(bytes, 2u, 1u, 0u), 0u);
    ASSERT_EQ(memcmp(bytes, before, sizeof(bytes)), 0);
}

TEST(mutator_empty_input_writes_a_bounded_coreckpt_prefix) {
    static const char prefix[] = "CORECKPT";
    for (size_t capacity = 1u; capacity <= 80u; ++capacity) {
        uint8_t bytes[112];
        memset(bytes, 0xA5, sizeof(bytes));
        size_t expected = capacity < 8u ? capacity : 8u;
        size_t result = core_app_checkpoint_mutate(bytes, 0u, capacity, 41u);
        ASSERT_EQ(result, expected);
        ASSERT_EQ(memcmp(bytes, prefix, expected), 0);
        for (size_t i = expected; i < sizeof(bytes); ++i) ASSERT_EQ(bytes[i], 0xA5u);
    }
}

TEST(mutator_fixed_payload_is_deterministic_across_256_seeds) {
    unsigned char left[112];
    unsigned char right[112];
    memset(left, 0xA5, sizeof(left));
    memset(right, 0xA5, sizeof(right));
    for (unsigned int seed = 0u; seed < 256u; ++seed) {
        memcpy(left + 16, "CORECKPT deterministic payload", 30);
        memcpy(right + 16, "CORECKPT deterministic payload", 30);
        size_t left_size = core_app_checkpoint_mutate(left + 16, 30, 80, seed);
        size_t right_size = core_app_checkpoint_mutate(right + 16, 30, 80, seed);
        ASSERT_EQ(left_size, right_size);
        ASSERT_TRUE(left_size <= 80u);
        ASSERT_EQ(memcmp(left, right, sizeof(left)), 0);
        for (size_t i = 0u; i < 16u; ++i) ASSERT_EQ(left[i], 0xA5u);
        for (size_t i = 96u; i < sizeof(left); ++i) ASSERT_EQ(left[i], 0xA5u);
    }
}

TEST(mutator_every_small_size_and_capacity_preserves_canaries) {
    for (size_t capacity = 1u; capacity <= 80u; ++capacity) {
        for (size_t size = 0u; size <= capacity; ++size) {
            for (unsigned int seed = 0u; seed < 256u; ++seed) {
                unsigned char left[112];
                unsigned char right[112];
                memset(left, 0xA5, sizeof(left));
                for (size_t i = 0u; i < size; ++i) {
                    left[16u + i] = (unsigned char)(i * 37u + size);
                }
                memcpy(right, left, sizeof(left));
                size_t left_size = core_app_checkpoint_mutate(left + 16u, size, capacity, seed);
                size_t right_size = core_app_checkpoint_mutate(right + 16u, size, capacity, seed);
                ASSERT_EQ(left_size, right_size);
                ASSERT_TRUE(left_size <= capacity);
                ASSERT_EQ(memcmp(left, right, sizeof(left)), 0);
                for (size_t i = 0u; i < 16u; ++i) ASSERT_EQ(left[i], 0xA5u);
                for (size_t i = 16u + capacity; i < sizeof(left); ++i) {
                    ASSERT_EQ(left[i], 0xA5u);
                }
            }
        }
    }
}

TEST(mutator_different_seeds_change_at_least_one_output) {
    unsigned char baseline[112];
    unsigned char candidate[112];
    memset(baseline, 0xA5, sizeof(baseline));
    memcpy(baseline + 16u, "CORECKPT deterministic payload", 30u);
    size_t baseline_size = core_app_checkpoint_mutate(baseline + 16u, 30u, 80u, 0u);
    int different = 0;

    for (unsigned int seed = 1u; seed < 256u; ++seed) {
        memset(candidate, 0xA5, sizeof(candidate));
        memcpy(candidate + 16u, "CORECKPT deterministic payload", 30u);
        size_t candidate_size = core_app_checkpoint_mutate(candidate + 16u, 30u, 80u, seed);
        if (candidate_size != baseline_size || memcmp(candidate, baseline, sizeof(candidate)) != 0) {
            different = 1;
            break;
        }
    }
    ASSERT_TRUE(different);
}

TEST_MAIN_BEGIN()
    RUN_TEST(mutator_rejects_invalid_buffers_without_writing);
    RUN_TEST(mutator_empty_input_writes_a_bounded_coreckpt_prefix);
    RUN_TEST(mutator_fixed_payload_is_deterministic_across_256_seeds);
    RUN_TEST(mutator_every_small_size_and_capacity_preserves_canaries);
    RUN_TEST(mutator_different_seeds_change_at_least_one_output);
TEST_MAIN_END()
