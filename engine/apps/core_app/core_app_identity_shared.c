#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif
#include "core_app_identity_shared.h"

#include <platform/keyring_lock.h>
#include <platform/platform_fs.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(_WIN32)
#include <io.h>
#define SHARED_OPEN _open
#define SHARED_CLOSE _close
#define SHARED_READ _read
#define SHARED_DATA_OPEN_FLAGS (_O_RDONLY | _O_BINARY)
#define SHARED_LOCK_OPEN_FLAGS (_O_RDWR | _O_CREAT | _O_BINARY | _O_NOINHERIT)
#define SHARED_OPEN_MODE (_S_IREAD | _S_IWRITE)
#else
#include <unistd.h>
#define SHARED_OPEN open
#define SHARED_CLOSE close
#define SHARED_READ read
#define SHARED_DATA_OPEN_FLAGS (O_RDONLY | O_NONBLOCK | O_CLOEXEC)
#define SHARED_LOCK_OPEN_FLAGS (O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW)
#define SHARED_OPEN_MODE 0600
#endif

#define SHARED_RECORD_TEXT_SIZE 19u
#define SHARED_FAULT_SIDECAR_OPEN 0u
#define SHARED_FAULT_LOCK 1u
#define SHARED_FAULT_READ 2u
#define SHARED_FAULT_ATOMIC_OPEN 3u
#define SHARED_FAULT_ATOMIC_WRITE 4u
#define SHARED_FAULT_COMMIT_NOT_COMMITTED 5u
#define SHARED_FAULT_COMMIT_DURABILITY_UNKNOWN 6u
#define SHARED_FAULT_UNLOCK 7u
#define SHARED_FAULT_CLOSE 8u

static const char k_shared_header[] = "# core_app shared identity directory 1\n";
#define SHARED_HEADER_SIZE (sizeof(k_shared_header) - 1u)
#define SHARED_MAX_FILE_SIZE \
    (SHARED_HEADER_SIZE + CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES * SHARED_RECORD_TEXT_SIZE)

struct CoreAppIdentityShared {
    CoreAppIdentitySharedRecord records[CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES];
    CoreAppIdentitySharedRecord scratch[CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES];
    char path[PLATFORM_FS_PATH_CAPACITY];
    char lock_path[PLATFORM_FS_PATH_CAPACITY];
    u8 read_buffer[SHARED_MAX_FILE_SIZE + 1u];
    u32 count;
    u32 slot_capacity;
    bool initial_creation_permitted;
#ifdef CORE_APP_IDENTITY_SHARED_TESTING
    u32 fault_mask;
#endif
};

static CoreAppIdentitySharedOutcome shared_outcome(
    CoreAppIdentitySharedResult result, CoreAppIdentitySharedStage stage, bool changed) {
    CoreAppIdentitySharedOutcome outcome;
    outcome.result = result;
    outcome.stage = stage;
    outcome.changed = changed;
    return outcome;
}

static void shared_replace_confirmed(CoreAppIdentityShared *shared,
                                     const CoreAppIdentitySharedRecord *records, u32 count) {
    memcpy(shared->records, records, count * sizeof(shared->records[0]));
    shared->count = count;
}

static bool shared_fault(const CoreAppIdentityShared *shared, u32 bit) {
#ifdef CORE_APP_IDENTITY_SHARED_TESTING
    return (shared->fault_mask & (1u << bit)) != 0u;
#else
    (void)shared;
    (void)bit;
    return false;
#endif
}

static int shared_open_sidecar(const CoreAppIdentityShared *shared) {
#if defined(_WIN32)
    wchar_t wide_path[PLATFORM_FS_PATH_CAPACITY];
    HANDLE handle;
    FILE_ATTRIBUTE_TAG_INFO info;
    int fd;
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, shared->lock_path, -1, wide_path,
                            (int)(sizeof(wide_path) / sizeof(wide_path[0]))) <= 0) {
        return -1;
    }
    handle = CreateFileW(wide_path, GENERIC_READ | GENERIC_WRITE,
                         FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_ALWAYS,
                         FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, NULL);
    if (handle == INVALID_HANDLE_VALUE) return -1;
    memset(&info, 0, sizeof(info));
    if (GetFileType(handle) != FILE_TYPE_DISK ||
        !GetFileInformationByHandleEx(handle, FileAttributeTagInfo, &info, sizeof(info)) ||
        (info.FileAttributes &
         (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DEVICE)) != 0u) {
        (void)CloseHandle(handle);
        return -1;
    }
    fd = _open_osfhandle((intptr_t)handle, _O_RDWR | _O_BINARY | _O_NOINHERIT);
    if (fd < 0) {
        (void)CloseHandle(handle);
        return -1;
    }
    return fd;
#else
    int fd = SHARED_OPEN(shared->lock_path, SHARED_LOCK_OPEN_FLAGS, SHARED_OPEN_MODE);
    if (fd < 0) return -1;
    struct stat status;
    if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode)) {
        (void)SHARED_CLOSE(fd);
        return -1;
    }
    return fd;
#endif
}

static int shared_hex_value(u8 ch) {
    if (ch >= (u8)'0' && ch <= (u8)'9') return (int)(ch - (u8)'0');
    if (ch >= (u8)'a' && ch <= (u8)'f') return (int)(ch - (u8)'a') + 10;
    return -1;
}

static CoreAppIdentitySharedResult shared_parse(const void *data, usize size, u32 slot_capacity,
                                                CoreAppIdentitySharedRecord *records, u32 *count) {
    const u8 *bytes = (const u8 *)data;
    usize offset = SHARED_HEADER_SIZE;
    u32 parsed_count = 0u;
    if (!count) return CORE_APP_IDENTITY_SHARED_FAILED;
    *count = 0u;
    if (!records || slot_capacity == 0u ||
        slot_capacity > CORE_APP_IDENTITY_SHARED_MAX_SLOTS || (!data && size != 0u)) {
        return CORE_APP_IDENTITY_SHARED_FAILED;
    }
    if (size > SHARED_MAX_FILE_SIZE) return CORE_APP_IDENTITY_SHARED_OVERLOAD;
    if (size < SHARED_HEADER_SIZE || memcmp(bytes, k_shared_header, SHARED_HEADER_SIZE) != 0 ||
        memchr(data, 0, size) != NULL) {
        return CORE_APP_IDENTITY_SHARED_FAILED;
    }
    while (offset < size) {
        u8 key_id[8];
        bool nonzero = false;
        u32 preferred_slot;
        if (size - offset < SHARED_RECORD_TEXT_SIZE) return CORE_APP_IDENTITY_SHARED_FAILED;
        if (parsed_count >= CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES) {
            return CORE_APP_IDENTITY_SHARED_OVERLOAD;
        }
        for (u32 i = 0u; i < 8u; ++i) {
            int high = shared_hex_value(bytes[offset + i * 2u]);
            int low = shared_hex_value(bytes[offset + i * 2u + 1u]);
            if (high < 0 || low < 0) return CORE_APP_IDENTITY_SHARED_FAILED;
            key_id[i] = (u8)((high << 4) | low);
            if (key_id[i] != 0u) nonzero = true;
        }
        if (bytes[offset + 16u] != (u8)' ' ||
            bytes[offset + 17u] < (u8)'0' ||
            bytes[offset + 17u] >= (u8)('0' + slot_capacity) ||
            bytes[offset + 18u] != (u8)'\n') {
            return CORE_APP_IDENTITY_SHARED_FAILED;
        }
        preferred_slot = (u32)(bytes[offset + 17u] - (u8)'0');
        if (!nonzero) return CORE_APP_IDENTITY_SHARED_FAILED;
        if (parsed_count != 0u &&
            memcmp(records[parsed_count - 1u].key_id, key_id, sizeof(key_id)) >= 0) {
            return CORE_APP_IDENTITY_SHARED_FAILED;
        }
        memcpy(records[parsed_count].key_id, key_id, sizeof(key_id));
        records[parsed_count].preferred_slot = preferred_slot;
        ++parsed_count;
        offset += SHARED_RECORD_TEXT_SIZE;
    }
    *count = parsed_count;
    return CORE_APP_IDENTITY_SHARED_OK;
}

static bool shared_encode(const CoreAppIdentitySharedRecord *records, u32 count, char *text,
                          usize capacity, usize *size) {
    static const char hex[] = "0123456789abcdef";
    usize required = SHARED_HEADER_SIZE + (usize)count * SHARED_RECORD_TEXT_SIZE;
    usize offset = SHARED_HEADER_SIZE;
    if (!size) return false;
    *size = 0u;
    if (count > CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES || !text || capacity < required ||
        (count != 0u && !records)) {
        return false;
    }
    for (u32 i = 0u; i < count; ++i) {
        bool nonzero = false;
        for (u32 j = 0u; j < 8u; ++j) {
            if (records[i].key_id[j] != 0u) nonzero = true;
        }
        if (!nonzero || records[i].preferred_slot >= CORE_APP_IDENTITY_SHARED_MAX_SLOTS ||
            (i != 0u && memcmp(records[i - 1u].key_id, records[i].key_id, 8u) >= 0)) {
            return false;
        }
    }
    memcpy(text, k_shared_header, SHARED_HEADER_SIZE);
    for (u32 i = 0u; i < count; ++i) {
        for (u32 j = 0u; j < 8u; ++j) {
            text[offset + j * 2u] = hex[records[i].key_id[j] >> 4];
            text[offset + j * 2u + 1u] = hex[records[i].key_id[j] & 0x0fu];
        }
        text[offset + 16u] = ' ';
        text[offset + 17u] = (char)('0' + records[i].preferred_slot);
        text[offset + 18u] = '\n';
        offset += SHARED_RECORD_TEXT_SIZE;
    }
    *size = required;
    return true;
}

static CoreAppIdentitySharedOutcome shared_read_data(CoreAppIdentityShared *shared,
                                                     bool *exists, usize *size) {
    CoreAppIdentitySharedOutcome outcome =
        shared_outcome(CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE, false);
    int fd;
    *exists = false;
    *size = 0u;
    if (shared_fault(shared, SHARED_FAULT_READ)) {
        return shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_READ,
                              false);
    }
    fd = SHARED_OPEN(shared->path, SHARED_DATA_OPEN_FLAGS);
    if (fd < 0) {
        if (shared->initial_creation_permitted && errno == ENOENT) return outcome;
        return shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_READ,
                              false);
    }
    *exists = true;
    shared->initial_creation_permitted = false;
#if !defined(_WIN32)
    {
        struct stat status;
        if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode)) {
            (void)SHARED_CLOSE(fd);
            return shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                  CORE_APP_IDENTITY_SHARED_STAGE_READ, false);
        }
    }
#endif
    while (*size < sizeof(shared->read_buffer)) {
        int got = (int)SHARED_READ(fd, shared->read_buffer + *size,
                                   (unsigned int)(sizeof(shared->read_buffer) - *size));
        if (got > 0) {
            *size += (usize)got;
            continue;
        }
        if (got == 0) break;
        if (errno == EINTR) continue;
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                 CORE_APP_IDENTITY_SHARED_STAGE_READ, false);
        break;
    }
    if (SHARED_CLOSE(fd) != 0 && outcome.result == CORE_APP_IDENTITY_SHARED_OK) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                 CORE_APP_IDENTITY_SHARED_STAGE_CLOSE, false);
    }
    return outcome;
}

static CoreAppIdentitySharedOutcome shared_close_sidecar(CoreAppIdentityShared *shared,
                                                         BreakKeyringLock *lock, int fd,
                                                         CoreAppIdentitySharedOutcome outcome) {
    bool release_ok = true;
    int close_result;
    if (lock->locked) {
        release_ok = break_keyring_lock_release(lock);
        if (shared_fault(shared, SHARED_FAULT_UNLOCK)) release_ok = false;
        if (!release_ok && (outcome.result == CORE_APP_IDENTITY_SHARED_OK ||
                            outcome.result == CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN)) {
            outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                     CORE_APP_IDENTITY_SHARED_STAGE_UNLOCK, outcome.changed);
        }
    }
    close_result = SHARED_CLOSE(fd);
    if ((close_result != 0 || shared_fault(shared, SHARED_FAULT_CLOSE)) &&
        (outcome.result == CORE_APP_IDENTITY_SHARED_OK ||
         outcome.result == CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN)) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                 CORE_APP_IDENTITY_SHARED_STAGE_CLOSE, outcome.changed);
    }
    return outcome;
}

static CoreAppIdentitySharedOutcome shared_read_snapshot(CoreAppIdentityShared *shared,
                                                         CoreAppIdentitySharedRecord *records,
                                                         u32 *count) {
    CoreAppIdentitySharedOutcome outcome =
        shared_outcome(CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE, false);
    BreakKeyringLockTryResult lock_result;
    BreakKeyringLock lock;
    CoreAppIdentitySharedResult parsed;
    usize size = 0u;
    u32 parsed_count = 0u;
    bool exists = false;
    int fd;
    *count = 0u;
    memset(&lock, 0, sizeof(lock));
    if (shared_fault(shared, SHARED_FAULT_SIDECAR_OPEN)) {
        return shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_OPEN,
                              false);
    }
    fd = shared_open_sidecar(shared);
    if (fd < 0) {
        return shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_OPEN,
                              false);
    }
    if (shared_fault(shared, SHARED_FAULT_LOCK)) {
        lock_result = BREAK_KEYRING_LOCK_TRY_FAILED;
    } else {
        lock_result = break_keyring_lock_try_acquire(&lock, fd);
    }
    if (lock_result == BREAK_KEYRING_LOCK_TRY_BUSY) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_BUSY, CORE_APP_IDENTITY_SHARED_STAGE_LOCK,
                                 false);
        return shared_close_sidecar(shared, &lock, fd, outcome);
    }
    if (lock_result != BREAK_KEYRING_LOCK_TRY_OK) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                 CORE_APP_IDENTITY_SHARED_STAGE_LOCK, false);
        return shared_close_sidecar(shared, &lock, fd, outcome);
    }
    outcome = shared_read_data(shared, &exists, &size);
    if (outcome.result == CORE_APP_IDENTITY_SHARED_OK && exists) {
        parsed = shared_parse(shared->read_buffer, size, shared->slot_capacity, records,
                              &parsed_count);
        if (parsed != CORE_APP_IDENTITY_SHARED_OK) {
            outcome = shared_outcome(parsed, CORE_APP_IDENTITY_SHARED_STAGE_PARSE, false);
        }
    }
    outcome = shared_close_sidecar(shared, &lock, fd, outcome);
    if (outcome.result == CORE_APP_IDENTITY_SHARED_OK) *count = parsed_count;
    return outcome;
}

static bool shared_new_records_preserve_old(const CoreAppIdentityShared *shared, u32 new_count) {
    u32 old_index = 0u;
    u32 new_index = 0u;
    while (old_index < shared->count) {
        int comparison;
        while (new_index < new_count &&
               memcmp(shared->scratch[new_index].key_id, shared->records[old_index].key_id, 8u) <
                   0) {
            ++new_index;
        }
        if (new_index >= new_count) return false;
        comparison = memcmp(shared->scratch[new_index].key_id, shared->records[old_index].key_id,
                            8u);
        if (comparison != 0 ||
            shared->scratch[new_index].preferred_slot !=
                shared->records[old_index].preferred_slot) {
            return false;
        }
        ++old_index;
        ++new_index;
    }
    return true;
}

CoreAppIdentityShared *core_app_identity_shared_create(
    const CoreAppIdentitySharedConfig *config, CoreAppIdentitySharedOutcome *outcome) {
    CoreAppIdentityShared *shared;
    CoreAppIdentitySharedOutcome loaded;
    u32 count = 0u;
    int path_size;
    int lock_size;
    if (outcome) {
        *outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                                  false);
    }
    if (!config || !config->path || config->path[0] == '\0' || config->slot_capacity == 0u ||
        config->slot_capacity > CORE_APP_IDENTITY_SHARED_MAX_SLOTS) {
        if (outcome) {
            *outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                      CORE_APP_IDENTITY_SHARED_STAGE_OPEN, false);
        }
        return NULL;
    }
    shared = (CoreAppIdentityShared *)malloc(sizeof(*shared));
    if (!shared) {
        if (outcome) {
            *outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                      CORE_APP_IDENTITY_SHARED_STAGE_OPEN, false);
        }
        return NULL;
    }
    memset(shared, 0, sizeof(*shared));
    path_size = snprintf(shared->path, sizeof(shared->path), "%s", config->path);
    lock_size = snprintf(shared->lock_path, sizeof(shared->lock_path), "%s.lock", config->path);
    if (path_size <= 0 || (usize)path_size >= sizeof(shared->path) || lock_size <= 0 ||
        (usize)lock_size >= sizeof(shared->lock_path)) {
        free(shared);
        if (outcome) {
            *outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                      CORE_APP_IDENTITY_SHARED_STAGE_OPEN, false);
        }
        return NULL;
    }
    shared->slot_capacity = config->slot_capacity;
    shared->initial_creation_permitted = true;
    loaded = shared_read_snapshot(shared, shared->scratch, &count);
    if (loaded.result != CORE_APP_IDENTITY_SHARED_OK) {
        free(shared);
        if (outcome) *outcome = loaded;
        return NULL;
    }
    shared_replace_confirmed(shared, shared->scratch, count);
    if (outcome) *outcome = loaded;
    return shared;
}

void core_app_identity_shared_destroy(CoreAppIdentityShared *shared) {
    free(shared);
}

CoreAppIdentitySharedOutcome core_app_identity_shared_refresh(CoreAppIdentityShared *shared) {
    CoreAppIdentitySharedOutcome loaded;
    u32 new_count = 0u;
    bool changed;
    if (!shared) {
        return shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_READ,
                              false);
    }
    loaded = shared_read_snapshot(shared, shared->scratch, &new_count);
    if (loaded.result != CORE_APP_IDENTITY_SHARED_OK) return loaded;
    if (!shared_new_records_preserve_old(shared, new_count)) {
        return shared_outcome(CORE_APP_IDENTITY_SHARED_CONFLICT,
                              CORE_APP_IDENTITY_SHARED_STAGE_PARSE, false);
    }
    changed = new_count != shared->count;
    shared_replace_confirmed(shared, shared->scratch, new_count);
    return shared_outcome(CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                          changed);
}

CoreAppIdentitySharedOutcome core_app_identity_shared_resolve(
    CoreAppIdentityShared *shared, const u8 key_id[8], u32 candidate_slot, u32 *preferred_slot) {
    CoreAppIdentitySharedRecord merged[CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES];
    char text[SHARED_MAX_FILE_SIZE];
    CoreAppIdentitySharedOutcome outcome;
    BreakKeyringLockTryResult lock_result;
    BreakKeyringLock lock;
    PlatformAtomicWriter *writer = NULL;
    PlatformAtomicCommitResult committed;
    CoreAppIdentitySharedResult parsed;
    usize size = 0u;
    usize text_size = 0u;
    u32 latest_count = 0u;
    u32 merged_count = 0u;
    u32 first = 0u;
    u32 selected_slot = candidate_slot;
    bool exists = false;
    bool existing = false;
    int fd;
    if (!shared || !key_id || !preferred_slot || candidate_slot >= shared->slot_capacity) {
        return shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_WRITE,
                              false);
    }
    for (u32 i = 0u; i < 8u; ++i) {
        if (key_id[i] != 0u) break;
        if (i == 7u) {
            return shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                  CORE_APP_IDENTITY_SHARED_STAGE_WRITE, false);
        }
    }
    memset(&lock, 0, sizeof(lock));
    if (shared_fault(shared, SHARED_FAULT_SIDECAR_OPEN)) {
        return shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_OPEN,
                              false);
    }
    fd = shared_open_sidecar(shared);
    if (fd < 0) {
        return shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_OPEN,
                              false);
    }
    if (shared_fault(shared, SHARED_FAULT_LOCK)) {
        lock_result = BREAK_KEYRING_LOCK_TRY_FAILED;
    } else {
        lock_result = break_keyring_lock_try_acquire(&lock, fd);
    }
    if (lock_result == BREAK_KEYRING_LOCK_TRY_BUSY) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_BUSY, CORE_APP_IDENTITY_SHARED_STAGE_LOCK,
                                 false);
        return shared_close_sidecar(shared, &lock, fd, outcome);
    }
    if (lock_result != BREAK_KEYRING_LOCK_TRY_OK) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                 CORE_APP_IDENTITY_SHARED_STAGE_LOCK, false);
        return shared_close_sidecar(shared, &lock, fd, outcome);
    }
    outcome = shared_read_data(shared, &exists, &size);
    if (outcome.result == CORE_APP_IDENTITY_SHARED_OK && exists) {
        parsed = shared_parse(shared->read_buffer, size, shared->slot_capacity, shared->scratch,
                              &latest_count);
        if (parsed != CORE_APP_IDENTITY_SHARED_OK) {
            outcome = shared_outcome(parsed, CORE_APP_IDENTITY_SHARED_STAGE_PARSE, false);
        }
    }
    if (outcome.result == CORE_APP_IDENTITY_SHARED_OK &&
        !shared_new_records_preserve_old(shared, latest_count)) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_CONFLICT,
                                 CORE_APP_IDENTITY_SHARED_STAGE_PARSE, false);
    }
    if (outcome.result != CORE_APP_IDENTITY_SHARED_OK) goto cleanup;
    {
        u32 count = latest_count;
        while (first < count) {
            u32 middle = first + (count - first) / 2u;
            int comparison = memcmp(shared->scratch[middle].key_id, key_id, 8u);
            if (comparison < 0) {
                first = middle + 1u;
            } else {
                count = middle;
            }
        }
    }
    if (first < latest_count && memcmp(shared->scratch[first].key_id, key_id, 8u) == 0) {
        existing = true;
        selected_slot = shared->scratch[first].preferred_slot;
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                                 false);
        goto cleanup;
    }
    if (latest_count >= CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_OVERLOAD,
                                 CORE_APP_IDENTITY_SHARED_STAGE_WRITE, false);
        goto cleanup;
    }
    merged_count = latest_count + 1u;
    if (first != 0u) {
        memcpy(merged, shared->scratch, first * sizeof(merged[0]));
    }
    memcpy(merged[first].key_id, key_id, 8u);
    merged[first].preferred_slot = candidate_slot;
    if (first < latest_count) {
        memcpy(merged + first + 1u, shared->scratch + first,
               (latest_count - first) * sizeof(merged[0]));
    }
    if (!shared_encode(merged, merged_count, text, sizeof(text), &text_size)) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                 CORE_APP_IDENTITY_SHARED_STAGE_WRITE, false);
        goto cleanup;
    }
    if (!shared_fault(shared, SHARED_FAULT_ATOMIC_OPEN)) {
        writer = platform_atomic_writer_open(shared->path);
    }
    if (!writer) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_OPEN,
                                 false);
        goto cleanup;
    }
    if (shared_fault(shared, SHARED_FAULT_ATOMIC_WRITE) ||
        !platform_atomic_writer_write(writer, text, text_size)) {
        platform_atomic_writer_abort(writer);
        writer = NULL;
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                 CORE_APP_IDENTITY_SHARED_STAGE_WRITE, false);
        goto cleanup;
    }
    if (shared_fault(shared, SHARED_FAULT_COMMIT_NOT_COMMITTED)) {
        platform_atomic_writer_abort(writer);
        committed = PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED;
    } else {
        committed = platform_atomic_writer_commit_status(writer);
    }
    writer = NULL;
    if (committed == PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_FAILED,
                                 CORE_APP_IDENTITY_SHARED_STAGE_COMMIT, false);
        goto cleanup;
    }
    shared_replace_confirmed(shared, merged, merged_count);
    shared->initial_creation_permitted = false;
    if (committed == PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN ||
        shared_fault(shared, SHARED_FAULT_COMMIT_DURABILITY_UNKNOWN)) {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN,
                                 CORE_APP_IDENTITY_SHARED_STAGE_COMMIT, true);
    } else {
        outcome = shared_outcome(CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                                 true);
    }
cleanup:
    if (writer) {
        platform_atomic_writer_abort(writer);
        writer = NULL;
    }
    outcome = shared_close_sidecar(shared, &lock, fd, outcome);
    if (existing && outcome.result == CORE_APP_IDENTITY_SHARED_OK) {
        shared_replace_confirmed(shared, shared->scratch, latest_count);
    }
    if (outcome.result == CORE_APP_IDENTITY_SHARED_OK ||
        outcome.result == CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN) {
        *preferred_slot = selected_slot;
    }
    return outcome;
}

bool core_app_identity_shared_lookup(const CoreAppIdentityShared *shared, const u8 key_id[8],
                                     u32 *preferred_slot) {
    u32 first = 0u;
    u32 count;
    if (!shared || !key_id || !preferred_slot) return false;
    for (u32 i = 0u; i < 8u; ++i) {
        if (key_id[i] != 0u) break;
        if (i == 7u) return false;
    }
    count = shared->count;
    while (first < count) {
        u32 middle = first + (count - first) / 2u;
        int comparison = memcmp(shared->records[middle].key_id, key_id, 8u);
        if (comparison < 0) {
            first = middle + 1u;
        } else {
            count = middle;
        }
    }
    if (first >= shared->count || memcmp(shared->records[first].key_id, key_id, 8u) != 0) {
        return false;
    }
    *preferred_slot = shared->records[first].preferred_slot;
    return true;
}

u32 core_app_identity_shared_count(const CoreAppIdentityShared *shared) {
    return shared ? shared->count : 0u;
}

#ifdef CORE_APP_IDENTITY_SHARED_TESTING
CoreAppIdentitySharedResult core_app_identity_shared_parse_for_test(
    const void *data, usize size, u32 slot_capacity, CoreAppIdentitySharedRecord *records,
    u32 *count) {
    CoreAppIdentitySharedRecord parsed_records[CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES];
    CoreAppIdentitySharedResult result;
    u32 parsed_count = 0u;
    if (!count) return CORE_APP_IDENTITY_SHARED_FAILED;
    *count = 0u;
    if (!records) return CORE_APP_IDENTITY_SHARED_FAILED;
    result = shared_parse(data, size, slot_capacity, parsed_records, &parsed_count);
    if (result != CORE_APP_IDENTITY_SHARED_OK) return result;
    memcpy(records, parsed_records, parsed_count * sizeof(records[0]));
    *count = parsed_count;
    return CORE_APP_IDENTITY_SHARED_OK;
}

bool core_app_identity_shared_encode_for_test(const CoreAppIdentitySharedRecord *records, u32 count,
                                              char *text, usize capacity, usize *size) {
    return shared_encode(records, count, text, capacity, size);
}

void core_app_identity_shared_fault_for_test(CoreAppIdentityShared *shared, u32 fault_mask) {
    if (shared) shared->fault_mask = fault_mask;
}
#endif
