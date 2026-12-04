#include "test_framework.h"

#include <platform/time.h>

#include <errno.h>
#include <time.h>

static u32 clock_gettime_calls;
static int clock_gettime_error;
static u32 sleep_calls;
static int sleep_results[3];
static clockid_t sleep_clocks[3];
static int sleep_flags[3];
static struct timespec sleep_deadlines[3];
static bool sleep_remaining_is_null[3];

static void reset_fake_clock(void)
{
    u32 i;
    clock_gettime_calls = 0u;
    clock_gettime_error = 0;
    sleep_calls = 0u;
    for (i = 0u; i < 3u; ++i) {
        sleep_results[i] = 0;
        sleep_clocks[i] = CLOCK_REALTIME;
        sleep_flags[i] = 0;
        sleep_deadlines[i].tv_sec = 0;
        sleep_deadlines[i].tv_nsec = 0;
        sleep_remaining_is_null[i] = false;
    }
}

int __wrap_clock_gettime(clockid_t clock_id, struct timespec *value)
{
    ++clock_gettime_calls;
    if (clock_id != CLOCK_MONOTONIC) {
        errno = EINVAL;
        return -1;
    }
    if (clock_gettime_error != 0) {
        errno = clock_gettime_error;
        return -1;
    }
    value->tv_sec = 123;
    value->tv_nsec = 999500000L;
    return 0;
}

int __wrap_clock_nanosleep(clockid_t clock_id, int flags,
                           const struct timespec *request,
                           struct timespec *remaining)
{
    u32 call = sleep_calls++;
    if (call < 3u) {
        sleep_clocks[call] = clock_id;
        sleep_flags[call] = flags;
        sleep_deadlines[call] = *request;
        sleep_remaining_is_null[call] = remaining == NULL;
        return sleep_results[call];
    }
    return 0;
}

TEST(qnx_sleep_retries_the_same_normalized_absolute_deadline)
{
    u32 i;
    reset_fake_clock();
    sleep_results[0] = EINTR;
    sleep_results[1] = EINTR;

    time_sleep_us(1500u);

    ASSERT_EQ(clock_gettime_calls, 1u);
    ASSERT_EQ(sleep_calls, 3u);
    for (i = 0u; i < 3u; ++i) {
        ASSERT_EQ(sleep_clocks[i], CLOCK_MONOTONIC);
        ASSERT_EQ(sleep_flags[i], TIMER_ABSTIME);
        ASSERT_EQ(sleep_deadlines[i].tv_sec, 124);
        ASSERT_EQ(sleep_deadlines[i].tv_nsec, 1000000L);
        ASSERT_TRUE(sleep_remaining_is_null[i]);
    }
}

TEST(qnx_sleep_permanent_error_does_not_busy_loop)
{
    reset_fake_clock();
    sleep_results[0] = EINVAL;

    time_sleep_us(1500u);

    ASSERT_EQ(clock_gettime_calls, 1u);
    ASSERT_EQ(sleep_calls, 1u);
}

TEST(qnx_sleep_clock_read_failure_does_not_sleep)
{
    reset_fake_clock();
    clock_gettime_error = EIO;

    time_sleep_us(1500u);

    ASSERT_EQ(clock_gettime_calls, 1u);
    ASSERT_EQ(sleep_calls, 0u);
}

TEST(qnx_sleep_rejects_seconds_beyond_simulated_time_t_range)
{
    reset_fake_clock();

    time_sleep_us(4294967296000000ULL);

    ASSERT_EQ(clock_gettime_calls, 1u);
    ASSERT_EQ(sleep_calls, 0u);
}

TEST(qnx_sleep_accepts_simulated_time_t_maximum_second)
{
    reset_fake_clock();

    time_sleep_us(4294967172000000ULL);

    ASSERT_EQ(clock_gettime_calls, 1u);
    ASSERT_EQ(sleep_calls, 1u);
    ASSERT_EQ((u64)sleep_deadlines[0].tv_sec, UINT64_C(4294967295));
    ASSERT_EQ(sleep_deadlines[0].tv_nsec, 999500000L);
}

TEST_MAIN_BEGIN()
    RUN_TEST(qnx_sleep_retries_the_same_normalized_absolute_deadline);
    RUN_TEST(qnx_sleep_permanent_error_does_not_busy_loop);
    RUN_TEST(qnx_sleep_clock_read_failure_does_not_sleep);
    RUN_TEST(qnx_sleep_rejects_seconds_beyond_simulated_time_t_range);
    RUN_TEST(qnx_sleep_accepts_simulated_time_t_maximum_second);
TEST_MAIN_END()
