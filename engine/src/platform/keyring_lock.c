#include "platform/keyring_lock.h"

#include <string.h>

#if defined(_WIN32)
#include <io.h>
#else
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
