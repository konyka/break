#include "test_framework.h"

#include "platform/platform_memory.h"

#include <stdlib.h>
#include <string.h>

#define MIB (UINT64_C(1024) * UINT64_C(1024))

TEST(query_rejects_null)
{
    ASSERT_FALSE(platform_memory_query(NULL));
}

TEST(query_reports_resident_memory)
{
    PlatformMemoryInfo info;
    bool ok;
    memset(&info, 0xa5, sizeof(info));
    ok = platform_memory_query(&info);
#if defined(__linux__) || defined(_WIN32) || defined(__APPLE__)
    ASSERT_TRUE(ok);
    ASSERT_TRUE(info.resident_bytes > 0u);
#if defined(__linux__)
    ASSERT_TRUE(info.peak_resident_bytes >= info.resident_bytes);
    ASSERT_TRUE(info.virtual_bytes >= info.resident_bytes);
#endif
#else
    if (!ok) {
        ASSERT_EQ(info.resident_bytes, 0u);
        ASSERT_EQ(info.peak_resident_bytes, 0u);
        ASSERT_EQ(info.virtual_bytes, 0u);
    }
#endif
}

#if defined(__linux__)
/* the block escapes through a volatile global, so the compiler can neither
 * drop the allocation nor the memset that commits every page */
static unsigned char *volatile g_touched_block;

TEST(touching_64_mib_raises_resident_and_free_keeps_peak)
{
    const usize size = (usize)(64u * MIB);
    PlatformMemoryInfo before;
    PlatformMemoryInfo touched;
    PlatformMemoryInfo after;
    volatile unsigned char sink = 0u;
    unsigned char *block;
    ASSERT_TRUE(platform_memory_query(&before));
    block = (unsigned char *)malloc(size);
    ASSERT_NOT_NULL(block);
    g_touched_block = block;
    memset(g_touched_block, 0x5a, size);
    for (usize i = 0u; i < size; i += 4096u) sink = (unsigned char)(sink ^ g_touched_block[i]);
    ASSERT_TRUE(platform_memory_query(&touched));
    (void)sink;
    free(g_touched_block);
    g_touched_block = NULL;
    ASSERT_TRUE(platform_memory_query(&after));
    ASSERT_TRUE(touched.resident_bytes >= before.resident_bytes + 32u * MIB);
    ASSERT_TRUE(touched.peak_resident_bytes >= touched.resident_bytes);
    /* VmHWM comes from per-CPU approximate RSS counters and can read a few
     * hundred kB lower later on, so "not decreasing" is checked as "still
     * holds the touched block" rather than as exact monotonicity. */
    ASSERT_TRUE(after.peak_resident_bytes >= before.resident_bytes + 32u * MIB);
}
#endif

TEST(parse_reads_kb_fields_as_bytes)
{
    const char *text =
        "Name:\ttest\n"
        "VmPeak:\t  300000 kB\n"
        "VmSize:\t  200000 kB\n"
        "VmHWM:\t    9000 kB\n"
        "VmRSS:\t    8000 kB\n"
        "Threads:\t1\n";
    PlatformMemoryInfo info;
    ASSERT_TRUE(platform_memory_parse_proc_status(text, &info));
    ASSERT_EQ(info.resident_bytes, UINT64_C(8000) * 1024u);
    ASSERT_EQ(info.peak_resident_bytes, UINT64_C(9000) * 1024u);
    ASSERT_EQ(info.virtual_bytes, UINT64_C(200000) * 1024u);
}

TEST(parse_missing_optional_fields_are_zero)
{
    PlatformMemoryInfo info;
    ASSERT_TRUE(platform_memory_parse_proc_status("VmRSS:\t12 kB\n", &info));
    ASSERT_EQ(info.resident_bytes, UINT64_C(12) * 1024u);
    ASSERT_EQ(info.peak_resident_bytes, 0u);
    ASSERT_EQ(info.virtual_bytes, 0u);
}

TEST(parse_without_rss_fails_and_zeroes)
{
    PlatformMemoryInfo info;
    memset(&info, 0xa5, sizeof(info));
    ASSERT_FALSE(platform_memory_parse_proc_status("VmHWM:\t9 kB\nVmSize:\t10 kB\n", &info));
    ASSERT_EQ(info.resident_bytes, 0u);
    ASSERT_EQ(info.peak_resident_bytes, 0u);
    ASSERT_EQ(info.virtual_bytes, 0u);
    ASSERT_FALSE(platform_memory_parse_proc_status("", &info));
    ASSERT_FALSE(platform_memory_parse_proc_status(NULL, &info));
    ASSERT_FALSE(platform_memory_parse_proc_status("VmRSS:\t1 kB\n", NULL));
}

TEST(parse_rejects_malformed_numbers)
{
    PlatformMemoryInfo info;
    ASSERT_FALSE(platform_memory_parse_proc_status("VmRSS:\t12x kB\n", &info));
    ASSERT_FALSE(platform_memory_parse_proc_status("VmRSS:\t kB\n", &info));
    ASSERT_FALSE(platform_memory_parse_proc_status("VmRSS:\t-5 kB\n", &info));
    ASSERT_FALSE(platform_memory_parse_proc_status("VmRSS:\t12 MB\n", &info));
    ASSERT_FALSE(platform_memory_parse_proc_status("VmRSS:\t12\n", &info));
    ASSERT_FALSE(platform_memory_parse_proc_status("XVmRSS:\t12 kB\n", &info));
    /* a malformed optional field reads as unknown, the rest still counts */
    ASSERT_TRUE(platform_memory_parse_proc_status(
        "VmHWM:\tabc kB\nVmSize:\t1x kB\nVmRSS:\t7 kB\n", &info));
    ASSERT_EQ(info.resident_bytes, UINT64_C(7) * 1024u);
    ASSERT_EQ(info.peak_resident_bytes, 0u);
    ASSERT_EQ(info.virtual_bytes, 0u);
}

TEST(parse_rejects_values_that_overflow_bytes)
{
    PlatformMemoryInfo info;
    /* 2^54 kB = 2^64 bytes: one past the u64 range */
    ASSERT_FALSE(platform_memory_parse_proc_status("VmRSS:\t18014398509481984 kB\n", &info));
    ASSERT_FALSE(platform_memory_parse_proc_status(
        "VmRSS:\t99999999999999999999999999 kB\n", &info));
    /* 2^54 - 1 kB fits */
    ASSERT_TRUE(platform_memory_parse_proc_status("VmRSS:\t18014398509481983 kB\n", &info));
    ASSERT_EQ(info.resident_bytes, (UINT64_C(18014398509481983)) * 1024u);
}

TEST(parse_accepts_a_last_line_without_newline)
{
    PlatformMemoryInfo info;
    ASSERT_TRUE(platform_memory_parse_proc_status("VmHWM:\t5 kB\nVmRSS:\t4 kB", &info));
    ASSERT_EQ(info.resident_bytes, UINT64_C(4) * 1024u);
    ASSERT_EQ(info.peak_resident_bytes, UINT64_C(5) * 1024u);
    ASSERT_TRUE(platform_memory_parse_proc_status("VmRSS:\t3 kB\r\n", &info));
    ASSERT_EQ(info.resident_bytes, UINT64_C(3) * 1024u);
}

static bool format_is(u64 bytes, const char *want)
{
    char buf[32];
    if (!platform_memory_format_bytes(bytes, buf, sizeof(buf))) return false;
    if (strcmp(buf, want) != 0) {
        printf("    %llu -> '%s', want '%s'\n", (unsigned long long)bytes, buf, want);
        return false;
    }
    return true;
}

TEST(format_uses_binary_units_with_one_decimal)
{
    ASSERT_TRUE(format_is(0u, "0 B"));
    ASSERT_TRUE(format_is(512u, "512 B"));
    ASSERT_TRUE(format_is(1023u, "1023 B"));
    ASSERT_TRUE(format_is(1024u, "1.0 KiB"));
    ASSERT_TRUE(format_is(1536u, "1.5 KiB"));
    ASSERT_TRUE(format_is(12595u, "12.3 KiB"));
    ASSERT_TRUE(format_is(MIB - 1u, "1.0 MiB"));
    ASSERT_TRUE(format_is(MIB, "1.0 MiB"));
    ASSERT_TRUE(format_is(UINT64_C(47815065), "45.6 MiB"));
    ASSERT_TRUE(format_is(1024u * MIB, "1.0 GiB"));
    ASSERT_TRUE(format_is(UINT64_C(1288490189), "1.2 GiB"));
    ASSERT_TRUE(format_is(UINT64_MAX, "16.0 EiB"));
}

TEST(format_reports_short_buffers)
{
    char buf[8];
    memset(buf, 'x', sizeof(buf));
    ASSERT_FALSE(platform_memory_format_bytes(1536u, buf, 7u));
    ASSERT_EQ(buf[6], 'x');
    ASSERT_TRUE(platform_memory_format_bytes(1536u, buf, 8u));
    ASSERT_STR_EQ(buf, "1.5 KiB");
    ASSERT_FALSE(platform_memory_format_bytes(0u, buf, 0u));
    ASSERT_FALSE(platform_memory_format_bytes(0u, NULL, 8u));
    ASSERT_FALSE(platform_memory_format_bytes(0u, buf, 3u));
    ASSERT_TRUE(platform_memory_format_bytes(0u, buf, 4u));
    ASSERT_STR_EQ(buf, "0 B");
}

TEST_MAIN_BEGIN()
    RUN_TEST(query_rejects_null);
    RUN_TEST(query_reports_resident_memory);
#if defined(__linux__)
    RUN_TEST(touching_64_mib_raises_resident_and_free_keeps_peak);
#endif
    RUN_TEST(parse_reads_kb_fields_as_bytes);
    RUN_TEST(parse_missing_optional_fields_are_zero);
    RUN_TEST(parse_without_rss_fails_and_zeroes);
    RUN_TEST(parse_rejects_malformed_numbers);
    RUN_TEST(parse_rejects_values_that_overflow_bytes);
    RUN_TEST(parse_accepts_a_last_line_without_newline);
    RUN_TEST(format_uses_binary_units_with_one_decimal);
    RUN_TEST(format_reports_short_buffers);
TEST_MAIN_END()
