#include "platform/keyring_lock.h"

#include <string.h>

#if defined(_WIN32)
#include <io.h>
#else
#include <errno.h>
#include <sys/file.h>
#endif

bool break_keyring_lock_acquire(BreakKeyringLock *lock, int fd) {
    if (!lock || fd < 0) return false;
    memset(lock, 0, sizeof(*lock));
    lock->fd = fd;
#if defined(_WIN32)
    HANDLE handle = (HANDLE)_get_osfhandle(fd);
    if (handle == INVALID_HANDLE_VALUE) return false;
    if (!LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK, 0u, MAXDWORD, MAXDWORD,
                    &lock->overlapped)) {
        return false;
    }
#else
    if (flock(fd, LOCK_EX) != 0) return false;
#endif
    lock->locked = true;
    return true;
}

BreakKeyringLockTryResult break_keyring_lock_try_acquire(BreakKeyringLock *lock, int fd) {
    if (!lock || fd < 0) return BREAK_KEYRING_LOCK_TRY_FAILED;
    memset(lock, 0, sizeof(*lock));
    lock->fd = fd;
#if defined(_WIN32)
    HANDLE handle = (HANDLE)_get_osfhandle(fd);
    if (handle == INVALID_HANDLE_VALUE) return BREAK_KEYRING_LOCK_TRY_FAILED;
    if (GetFileType(handle) != FILE_TYPE_DISK) return BREAK_KEYRING_LOCK_TRY_FAILED;
    if (!LockFileEx(handle, LOCKFILE_EXCLUSIVE_LOCK | LOCKFILE_FAIL_IMMEDIATELY,
                    0u, MAXDWORD, MAXDWORD, &lock->overlapped)) {
        return GetLastError() == ERROR_LOCK_VIOLATION ? BREAK_KEYRING_LOCK_TRY_BUSY
                                                      : BREAK_KEYRING_LOCK_TRY_FAILED;
    }
#else
    while (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        if (errno == EINTR) continue;
        return errno == EWOULDBLOCK ? BREAK_KEYRING_LOCK_TRY_BUSY
                                    : BREAK_KEYRING_LOCK_TRY_FAILED;
    }
#endif
    lock->locked = true;
    return BREAK_KEYRING_LOCK_TRY_OK;
}

bool break_keyring_lock_release(BreakKeyringLock *lock) {
    if (!lock || !lock->locked) return false;
#if defined(_WIN32)
    HANDLE handle = (HANDLE)_get_osfhandle(lock->fd);
    if (handle == INVALID_HANDLE_VALUE ||
        !UnlockFileEx(handle, 0u, MAXDWORD, MAXDWORD, &lock->overlapped)) {
        return false;
    }
#else
    if (flock(lock->fd, LOCK_UN) != 0) return false;
#endif
    lock->locked = false;
    lock->fd = -1;
    return true;
}
