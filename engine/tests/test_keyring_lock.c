#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "test_framework.h"

#include <core/platform_thread.h>
#include <platform/keyring_lock.h>

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32)
#include <io.h>
#define TEST_OPEN _open
#define TEST_CLOSE _close
#define TEST_OPEN_FLAGS (_O_RDWR | _O_APPEND | _O_CREAT | _O_BINARY)
#define TEST_OPEN_MODE (_S_IREAD | _S_IWRITE)
typedef volatile LONG TestAtomicInt;
static void test_atomic_store(TestAtomicInt *value, int desired) {
    InterlockedExchange(value, (LONG)desired);
}
static int test_atomic_load(const TestAtomicInt *value) {
    return (int)InterlockedCompareExchange((LONG *)value, 0, 0);
}
static void test_sleep_ms(unsigned milliseconds) {
    Sleep((DWORD)milliseconds);
}
#else
#include <stdatomic.h>
#include <time.h>
#include <unistd.h>
#define TEST_OPEN open
#define TEST_CLOSE close
#define TEST_OPEN_FLAGS (O_RDWR | O_APPEND | O_CREAT)
#define TEST_OPEN_MODE 0600
typedef atomic_int TestAtomicInt;
static void test_atomic_store(TestAtomicInt *value, int desired) {
    atomic_store_explicit(value, desired, memory_order_release);
}
static int test_atomic_load(const TestAtomicInt *value) {
    return atomic_load_explicit(value, memory_order_acquire);
}
static void test_sleep_ms(unsigned milliseconds) {
    struct timespec duration = {0, (long)milliseconds * 1000000L};
    (void)nanosleep(&duration, NULL);
}
#endif

typedef struct KeyringLockThreadArgs {
    const char *path;
    TestAtomicInt started;
    TestAtomicInt acquired;
    int result;
    bool locked;
} KeyringLockThreadArgs;

static PLATFORM_THREAD_RET keyring_lock_thread_main(PLATFORM_THREAD_ARG user) {
    KeyringLockThreadArgs *args = (KeyringLockThreadArgs *)user;
    BreakKeyringLock lock;
    int fd;
    memset(&lock, 0, sizeof(lock));
    fd = TEST_OPEN(args->path, TEST_OPEN_FLAGS & ~O_CREAT, TEST_OPEN_MODE);
    args->result = fd >= 0;
    /* set on every path so the main thread never waits on a failed open;
     * result is checked after the join */
    test_atomic_store(&args->started, 1);
    if (args->result) {
        args->result = break_keyring_lock_acquire(&lock, fd) ? 1 : 0;
        test_atomic_store(&args->acquired, args->result);
        if (args->result) args->result = break_keyring_lock_release(&lock) ? 1 : 0;
    }
    if (fd >= 0) TEST_CLOSE(fd);
    return PLATFORM_THREAD_RETURN;
}

static PLATFORM_THREAD_RET keyring_lock_try_thread_main(PLATFORM_THREAD_ARG user) {
    KeyringLockThreadArgs *args = (KeyringLockThreadArgs *)user;
    BreakKeyringLock lock;
    int fd;
    memset(&lock, 0, sizeof(lock));
    fd = TEST_OPEN(args->path, TEST_OPEN_FLAGS & ~O_CREAT, TEST_OPEN_MODE);
    test_atomic_store(&args->started, 1);
    args->result = fd >= 0 ? (int)break_keyring_lock_try_acquire(&lock, fd)
                           : (int)BREAK_KEYRING_LOCK_TRY_FAILED;
    args->locked = lock.locked;
    if (fd >= 0) TEST_CLOSE(fd);
    return PLATFORM_THREAD_RETURN;
}

TEST(keyring_lock_rejects_invalid_calls) {
    BreakKeyringLock lock;
    memset(&lock, 0, sizeof(lock));
    ASSERT_FALSE(break_keyring_lock_acquire(NULL, 0));
    ASSERT_FALSE(break_keyring_lock_acquire(&lock, -1));
    ASSERT_EQ(break_keyring_lock_try_acquire(NULL, 0), BREAK_KEYRING_LOCK_TRY_FAILED);
    ASSERT_EQ(break_keyring_lock_try_acquire(&lock, -1), BREAK_KEYRING_LOCK_TRY_FAILED);
    ASSERT_FALSE(break_keyring_lock_release(NULL));
    ASSERT_FALSE(break_keyring_lock_release(&lock));
}

TEST(keyring_lock_is_exclusive_until_release) {
    char path[256];
    BreakKeyringLock first;
    KeyringLockThreadArgs args;
    int fd;
    test_tmp(path, sizeof(path), "keyring_lock");
    fd = TEST_OPEN(path, TEST_OPEN_FLAGS, TEST_OPEN_MODE);
    ASSERT_TRUE(fd >= 0);
    memset(&first, 0, sizeof(first));
    memset(&args, 0, sizeof(args));
    args.path = path;
    ASSERT_TRUE(break_keyring_lock_acquire(&first, fd));
    PlatformThread thread;
    ASSERT_TRUE(platform_thread_create(&thread, keyring_lock_thread_main, &args));
    while (!test_atomic_load(&args.started)) test_sleep_ms(1u);
    test_sleep_ms(20u);
    ASSERT_EQ(test_atomic_load(&args.acquired), 0);
    ASSERT_TRUE(break_keyring_lock_release(&first));
    platform_thread_join(thread);
    ASSERT_EQ(args.result, 1);
    ASSERT_EQ(test_atomic_load(&args.acquired), 1);
    ASSERT_EQ(TEST_CLOSE(fd), 0);
    ASSERT_EQ(remove(path), 0);
}

TEST(keyring_lock_try_acquire_reports_busy_when_another_fd_holds_the_lock) {
    char path[256];
    BreakKeyringLock first;
    KeyringLockThreadArgs args;
    PlatformThread thread;
    int fd;
    test_tmp(path, sizeof(path), "keyring_try_lock");
    fd = TEST_OPEN(path, TEST_OPEN_FLAGS, TEST_OPEN_MODE);
    ASSERT_TRUE(fd >= 0);
    memset(&first, 0, sizeof(first));
    memset(&args, 0, sizeof(args));
    args.path = path;
    ASSERT_TRUE(break_keyring_lock_acquire(&first, fd));
    ASSERT_TRUE(platform_thread_create(&thread, keyring_lock_try_thread_main, &args));
    while (!test_atomic_load(&args.started)) test_sleep_ms(1u);
    platform_thread_join(thread);
    ASSERT_EQ(args.result, BREAK_KEYRING_LOCK_TRY_BUSY);
    ASSERT_TRUE(break_keyring_lock_release(&first));
    ASSERT_EQ(TEST_CLOSE(fd), 0);
    ASSERT_EQ(remove(path), 0);
    ASSERT_FALSE(args.locked);
}

TEST(keyring_lock_try_acquire_invalid_handle_fails_without_locked_state) {
    BreakKeyringLock lock;
    int fd;
#if defined(_WIN32)
    fd = TEST_OPEN("NUL", _O_RDWR | _O_BINARY, TEST_OPEN_MODE);
#else
    char path[256];
    test_tmp(path, sizeof(path), "keyring_try_closed_fd");
    fd = TEST_OPEN(path, TEST_OPEN_FLAGS, TEST_OPEN_MODE);
#endif
    ASSERT_TRUE(fd >= 0);
#if !defined(_WIN32)
    ASSERT_EQ(TEST_CLOSE(fd), 0);
#endif
    memset(&lock, 0, sizeof(lock));
    ASSERT_EQ(break_keyring_lock_try_acquire(&lock, fd), BREAK_KEYRING_LOCK_TRY_FAILED);
    ASSERT_FALSE(lock.locked);
#if defined(_WIN32)
    ASSERT_EQ(TEST_CLOSE(fd), 0);
#else
    ASSERT_EQ(remove(path), 0);
#endif
}

TEST(keyring_lock_try_acquire_succeeds_without_contention) {
    char path[256];
    BreakKeyringLock second = {0};
    int fd;
    test_tmp(path, sizeof(path), "keyring_try_unlocked");
    fd = TEST_OPEN(path, TEST_OPEN_FLAGS, TEST_OPEN_MODE);
    ASSERT_TRUE(fd >= 0);
    ASSERT_EQ(break_keyring_lock_try_acquire(&second, fd), BREAK_KEYRING_LOCK_TRY_OK);
    ASSERT_TRUE(break_keyring_lock_release(&second));
    ASSERT_EQ(TEST_CLOSE(fd), 0);
    ASSERT_EQ(remove(path), 0);
}

TEST_MAIN_BEGIN()
    RUN_TEST(keyring_lock_rejects_invalid_calls);
    RUN_TEST(keyring_lock_is_exclusive_until_release);
    RUN_TEST(keyring_lock_try_acquire_reports_busy_when_another_fd_holds_the_lock);
    RUN_TEST(keyring_lock_try_acquire_invalid_handle_fails_without_locked_state);
    RUN_TEST(keyring_lock_try_acquire_succeeds_without_contention);
TEST_MAIN_END()
