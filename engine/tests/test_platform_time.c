#include "test_framework.h"

#include <platform/time.h>

#include <errno.h>
#include <time.h>

static u32 sleep_calls;
static u64 request_ns[3];
static u64 injected_ns[3];

static void inject_eintr_sequence(u64 first_ns, u64 second_ns, u64 third_ns)
{
    sleep_calls = 0u;
    request_ns[0] = request_ns[1] = request_ns[2] = 0u;
    injected_ns[0] = first_ns;
    injected_ns[1] = second_ns;
    injected_ns[2] = third_ns;
}

int __wrap_nanosleep(const struct timespec *request, struct timespec *remaining)
{
    u32 call = sleep_calls++;
    if (call < 3u) {
        request_ns[call] = (u64)request->tv_sec * UINT64_C(1000000000) +
                           (u64)request->tv_nsec;
    }
    if (call < 2u) {
        if (remaining != NULL) {
            remaining->tv_sec = (time_t)(injected_ns[call + 1u] / UINT64_C(1000000000));
            remaining->tv_nsec = (long)(injected_ns[call + 1u] % UINT64_C(1000000000));
        }
        errno = EINTR;
        return -1;
    }
    return 0;
}

TEST(future_time_delta_does_not_underflow)
{
    ASSERT_FLOAT_EQ(time_delta_since(UINT64_MAX), 0.0, 0.0);
}

TEST(posix_sleep_retries_eintr_with_remaining_time)
{
    inject_eintr_sequence(1500000u, 750000u, 250000u);
    time_sleep_us(1500u);
    ASSERT_EQ(sleep_calls, 3u);
    ASSERT_EQ(request_ns[0], 1500000u);
    ASSERT_EQ(request_ns[1], 750000u);
    ASSERT_EQ(request_ns[2], 250000u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(future_time_delta_does_not_underflow);
    RUN_TEST(posix_sleep_retries_eintr_with_remaining_time);
TEST_MAIN_END()
