#include "test_framework.h"
#include <platform/platform_cpu.h>
#include <stdio.h>
#include <string.h>

#define MIB (1024ull * 1024ull)

TEST(thread_count_is_at_least_one)
{
    ASSERT_TRUE(platform_cpu_thread_count() >= 1u);
}

TEST(thread_count_is_stable)
{
    ASSERT_EQ(platform_cpu_thread_count(), platform_cpu_thread_count());
}

#if defined(__linux__)
static u64 read_self_rss_bytes(void)
{
    FILE *f = fopen("/proc/self/status", "r");
    char line[256];
    unsigned long long kib = 0ull;
    if (!f) return 0ull;
    while (fgets(line, sizeof(line), f)) {
        if (strncmp(line, "VmRSS:", 6) == 0) {
            if (sscanf(line + 6, "%llu", &kib) != 1) kib = 0ull;
            break;
        }
    }
    fclose(f);
    return (u64)kib * 1024ull;
}

TEST(linux_memory_is_plausible)
{
    u64 total = platform_system_memory_bytes();
    u64 rss = read_self_rss_bytes();
    printf("(total=%llu rss=%llu) ", (unsigned long long)total, (unsigned long long)rss);
    ASSERT_TRUE(total > 256ull * MIB);
    ASSERT_TRUE(rss > 0ull);
    ASSERT_TRUE(total >= rss);
}
#endif

TEST(memory_is_stable)
{
    ASSERT_EQ(platform_system_memory_bytes(), platform_system_memory_bytes());
}

TEST_MAIN_BEGIN()
    RUN_TEST(thread_count_is_at_least_one);
    RUN_TEST(thread_count_is_stable);
#if defined(__linux__)
    RUN_TEST(linux_memory_is_plausible);
#endif
    RUN_TEST(memory_is_stable);
TEST_MAIN_END()
