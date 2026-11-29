#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "test_framework.h"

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
#include <pthread.h>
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
} KeyringLockThreadArgs;

#if defined(_WIN32)
static unsigned __stdcall keyring_lock_thread_main(void *user) {
#else
static void *keyring_lock_thread_main(void *user) {
#endif
    KeyringLockThreadArgs *args = (KeyringLockThreadArgs *)user;
    BreakKeyringLock lock;
    int fd;
    memset(&lock, 0, sizeof(lock));
    fd = TEST_OPEN(args->path, TEST_OPEN_FLAGS & ~O_CREAT, TEST_OPEN_MODE);
    args->result = fd >= 0;
    if (args->result) {
        test_atomic_store(&args->started, 1);
        args->result = break_keyring_lock_acquire(&lock, fd) ? 1 : 0;
        test_atomic_store(&args->acquired, args->result);
        if (args->result) args->result = break_keyring_lock_release(&lock) ? 1 : 0;
    }
    if (fd >= 0) TEST_CLOSE(fd);
#if defined(_WIN32)
    return 0u;
#else
    return NULL;
#endif
}

TEST(keyring_lock_rejects_invalid_calls) {
    BreakKeyringLock lock;
    memset(&lock, 0, sizeof(lock));
    ASSERT_FALSE(break_keyring_lock_acquire(NULL, 0));
    ASSERT_FALSE(break_keyring_lock_acquire(&lock, -1));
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
#if defined(_WIN32)
    HANDLE thread = CreateThread(NULL, 0, keyring_lock_thread_main, &args, 0, NULL);
    ASSERT_NOT_NULL(thread);
#else
    pthread_t thread;
    ASSERT_EQ(pthread_create(&thread, NULL, keyring_lock_thread_main, &args), 0);
#endif
    while (!test_atomic_load(&args.started)) test_sleep_ms(1u);
    test_sleep_ms(20u);
    ASSERT_EQ(test_atomic_load(&args.acquired), 0);
    ASSERT_TRUE(break_keyring_lock_release(&first));
#if defined(_WIN32)
    ASSERT_EQ(WaitForSingleObject(thread, INFINITE), WAIT_OBJECT_0);
    ASSERT_EQ(CloseHandle(thread), TRUE);
#else
    ASSERT_EQ(pthread_join(thread, NULL), 0);
#endif
    ASSERT_EQ(args.result, 1);
    ASSERT_EQ(test_atomic_load(&args.acquired), 1);
    ASSERT_EQ(TEST_CLOSE(fd), 0);
    ASSERT_EQ(remove(path), 0);
}

TEST_MAIN_BEGIN()
    RUN_TEST(keyring_lock_rejects_invalid_calls);
    RUN_TEST(keyring_lock_is_exclusive_until_release);
TEST_MAIN_END()
