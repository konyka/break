#include <platform/time.h>

#ifdef BREAK_PLATFORM_TIME_TESTING
static bool g_time_failure_for_test = false;
static bool g_time_overflow_for_test = false;

void time_set_failure_for_test(bool failure)
{
    g_time_failure_for_test = failure;
}

void time_set_overflow_for_test(bool overflow)
{
    g_time_overflow_for_test = overflow;
}
#endif

#ifdef ENGINE_PLATFORM_WINDOWS
#include <windows.h>

static bool time_base_ns_checked(u64 *out_ns)
{
    static LARGE_INTEGER frequency = {0};
    LARGE_INTEGER counter;
    u64 c;
    u64 f;
    u64 seconds;
    u64 remainder;
    u64 remainder_ns;
#ifdef BREAK_PLATFORM_TIME_TESTING
    if (g_time_failure_for_test) return false;
#endif
    if (frequency.QuadPart == 0 && !QueryPerformanceFrequency(&frequency)) return false;
    if (frequency.QuadPart <= 0 || !QueryPerformanceCounter(&counter)) return false;
    f = (u64)frequency.QuadPart;
#ifdef BREAK_PLATFORM_TIME_TESTING
    if (g_time_overflow_for_test) {
        counter.QuadPart = INT64_MAX;
        f = 1u;
    }
#endif
    if (counter.QuadPart < 0) return false;
    c = (u64)counter.QuadPart;
    seconds = c / f;
    remainder = c % f;
    if (remainder > UINT64_MAX / UINT64_C(1000000000)) return false;
    remainder_ns = remainder * UINT64_C(1000000000) / f;
    if (seconds > (UINT64_MAX - remainder_ns) / UINT64_C(1000000000)) return false;
    *out_ns = seconds * UINT64_C(1000000000) + remainder_ns;
    return true;
}

static u64 time_base_ns(void)
{
    u64 value = 0u;
    return time_base_ns_checked(&value) ? value : 0u;
}

void time_init(void)
{
    u64 value;
    (void)time_base_ns_checked(&value);
}

f64 time_seconds(void)
{
    return (f64)time_base_ns() / 1e9;
}

u64 time_microseconds(void)
{
    return time_base_ns() / 1000u;
}

bool time_microseconds_checked(u64 *out_us)
{
    u64 value;
    if (out_us == NULL || !time_base_ns_checked(&value)) return false;
    *out_us = value / 1000u;
    return true;
}

f64 time_delta_since(u64 last_us)
{
    u64 now = time_microseconds();
    if (now <= last_us) return 0.0;
    return (f64)(now - last_us) / 1e6;
}

void time_sleep_us(u64 microseconds)
{
    if (microseconds == 0) return;

    u64 deadline = time_base_ns() + microseconds * 1000ULL;
    if (microseconds >= 1000) {
        Sleep((DWORD)(microseconds / 1000));
    }
    while (time_base_ns() < deadline) {
        SwitchToThread();
    }
}

#else
#include <errno.h>
#include <time.h>

static bool time_base_ns_checked(u64 *out_ns)
{
    struct timespec ts;
    u64 seconds;
    u64 nanoseconds;
#ifdef BREAK_PLATFORM_TIME_TESTING
    if (g_time_failure_for_test) return false;
#endif
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return false;
#ifdef BREAK_PLATFORM_TIME_TESTING
    if (g_time_overflow_for_test) {
        ts.tv_sec = (time_t)(UINT64_MAX / UINT64_C(1000000000)) + (time_t)1;
        ts.tv_nsec = 0;
    }
#endif
    if (ts.tv_sec < 0 || ts.tv_nsec < 0 || ts.tv_nsec >= 1000000000L) return false;
    seconds = (u64)ts.tv_sec;
    nanoseconds = (u64)ts.tv_nsec;
    if (seconds > (UINT64_MAX - nanoseconds) / UINT64_C(1000000000)) return false;
    *out_ns = seconds * UINT64_C(1000000000) + nanoseconds;
    return true;
}

static u64 time_base_ns(void)
{
    u64 value = 0u;
    return time_base_ns_checked(&value) ? value : 0u;
}

void time_init(void)
{
}

f64 time_seconds(void)
{
    return (f64)time_base_ns() / 1e9;
}

u64 time_microseconds(void)
{
    return time_base_ns() / 1000u;
}

bool time_microseconds_checked(u64 *out_us)
{
    u64 value;
    if (out_us == NULL || !time_base_ns_checked(&value)) return false;
    *out_us = value / 1000u;
    return true;
}

f64 time_delta_since(u64 last_us)
{
    u64 now = time_microseconds();
    if (now <= last_us) return 0.0;
    return (f64)(now - last_us) / 1e6;
}

void time_sleep_us(u64 microseconds)
{
#if defined(__QNX__) || defined(ENGINE_PLATFORM_TIME_QNX_TEST)
    u64 now_ns;
    u64 deadline_ns;
    u64 deadline_seconds;
    struct timespec deadline;
    int rc;

    if (!time_base_ns_checked(&now_ns)) return;
    if (microseconds > (UINT64_MAX - now_ns) / UINT64_C(1000)) return;
    deadline_ns = now_ns + microseconds * UINT64_C(1000);
    deadline_seconds = deadline_ns / UINT64_C(1000000000);
#if defined(ENGINE_PLATFORM_TIME_QNX_TEST) && \
    defined(ENGINE_PLATFORM_TIME_QNX_TEST_MAX_TIME_T_SECONDS)
    if (deadline_seconds > (u64)ENGINE_PLATFORM_TIME_QNX_TEST_MAX_TIME_T_SECONDS) return;
#endif
    deadline.tv_sec = (time_t)deadline_seconds;
    if ((u64)deadline.tv_sec != deadline_seconds) return;
    deadline.tv_nsec = (long)(deadline_ns % UINT64_C(1000000000));
    do {
        rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &deadline, NULL);
    } while (rc == EINTR);
#else
    struct timespec request = {
        .tv_sec  = (time_t)(microseconds / 1000000),
        .tv_nsec = (long)((microseconds % 1000000) * 1000),
    };
    struct timespec remaining = request;
    for (;;) {
        int rc = nanosleep(&remaining, &remaining);
        if (rc == 0) break;
        if (errno != EINTR) break;
    }
#endif
}

#endif
