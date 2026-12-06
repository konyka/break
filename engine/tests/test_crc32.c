#include "test_framework.h"

#include <core/crc32.h>

TEST(crc32_known_vectors)
{
    ASSERT_EQ(crc32_compute("", 0u), 0u);
    ASSERT_EQ(crc32_compute(NULL, 0u), 0u);
    ASSERT_EQ(crc32_compute("123456789", 9u), 0xCBF43926u);
    ASSERT_EQ(crc32_compute("a", 1u), 0xE8B7BE43u);
    ASSERT_EQ(crc32_compute("The quick brown fox jumps over the lazy dog", 43u), 0x414FA339u);
}

TEST(crc32_chunked_update_matches_one_shot)
{
    u8 data[1000];
    for (u32 i = 0; i < sizeof data; i++) data[i] = (u8)(i * 31u + 7u);
    u32 whole = crc32_compute(data, sizeof data);
    for (usize split = 0; split <= sizeof data; split += 37u) {
        u32 crc = crc32_update(0u, data, split);
        crc = crc32_update(crc, data + split, sizeof data - split);
        ASSERT_EQ(crc, whole);
    }
    u32 bytewise = 0u;
    for (usize i = 0; i < sizeof data; i++) bytewise = crc32_update(bytewise, data + i, 1u);
    ASSERT_EQ(bytewise, whole);
    ASSERT_EQ(crc32_update(whole, NULL, 0u), whole);
}

TEST_MAIN_BEGIN()
    RUN_TEST(crc32_known_vectors);
    RUN_TEST(crc32_chunked_update_matches_one_shot);
TEST_MAIN_END()
