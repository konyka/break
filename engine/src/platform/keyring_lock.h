#pragma once

#include <core/types.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BreakKeyringLock {
    int fd;
    bool locked;
#if defined(_WIN32)
    OVERLAPPED overlapped;
#endif
} BreakKeyringLock;

typedef enum BreakKeyringLockTryResult {
    BREAK_KEYRING_LOCK_TRY_OK = 0,
    BREAK_KEYRING_LOCK_TRY_BUSY,
    BREAK_KEYRING_LOCK_TRY_FAILED
} BreakKeyringLockTryResult;

/* Acquires the process-wide keyring write lock for fd. POSIX uses flock;
 * Win32 uses LockFileEx on the CRT handle, from offset zero over MAXDWORD.
 * The same lock is used by core_app and break_keygen. */
bool break_keyring_lock_acquire(BreakKeyringLock *lock, int fd);
BreakKeyringLockTryResult break_keyring_lock_try_acquire(BreakKeyringLock *lock, int fd);
/* Releases one successful acquisition. False for an invalid/unheld lock or a
 * platform unlock failure; a failure must make the surrounding transaction
 * uncertain instead of being silently ignored. */
bool break_keyring_lock_release(BreakKeyringLock *lock);

#ifdef __cplusplus
} /* extern "C" */
#endif
