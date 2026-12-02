#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif

#include "core_app_identity_directory_store.h"

#include <crypto/break_crypto.h>
#include <platform/keyring_lock.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define STORE_MAX_FILE_SIZE 32768u
#define STORE_SIDECAR_CAPACITY 128u

static const char k_store_header[] = "# core_app remote identity directory 1\n";

typedef struct StoreVisible {
    BreakIdentityDirectorySnapshot snapshot;
    char text[STORE_MAX_FILE_SIZE + 1u];
    usize text_size;
} StoreVisible;

struct CoreAppIdentityDirectoryStore {
    char path[PLATFORM_FS_PATH_CAPACITY];
    char lock_path[PLATFORM_FS_PATH_CAPACITY];
    int lock_fd;
    BreakKeyringLock lock;
    BreakIdentityDirectoryEpoch epoch;
    BreakIdentityDirectorySnapshot last_confirmed;
    BreakIdentityDirectorySnapshot pending_commit;
    bool has_pending;
    char confirmed_text[STORE_MAX_FILE_SIZE];
    char pending_text[STORE_MAX_FILE_SIZE];
    usize confirmed_text_size;
    usize pending_text_size;
    StoreVisible visible;
#ifdef CORE_APP_IDENTITY_DIRECTORY_STORE_TESTING
    bool inject_commit;
    PlatformAtomicCommitResult injected_commit;
#endif
};

static CoreAppIdentityDirectoryStoreOutcome store_outcome(
    CoreAppIdentityDirectoryStoreResult result, CoreAppIdentityDirectoryStoreStage stage,
    bool changed) {
    CoreAppIdentityDirectoryStoreOutcome outcome;
    outcome.result = result;
    outcome.stage = stage;
    outcome.changed = changed;
    return outcome;
}

static bool store_bytes_nonzero(const u8 *bytes, usize size) {
    for (usize i = 0u; i < size; ++i) {
        if (bytes[i] != 0u) return true;
    }
    return false;
}

static int store_hex_value(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    return -1;
}

static bool store_decode_hex(const char *text, u8 *out, usize size) {
    for (usize i = 0u; i < size; ++i) {
        int high = store_hex_value(text[i * 2u]);
        int low = store_hex_value(text[i * 2u + 1u]);
        if (high < 0 || low < 0) return false;
        out[i] = (u8)((high << 4) | low);
    }
    return true;
}

static void store_encode_hex(const u8 *bytes, usize size, char *out) {
    static const char hex[] = "0123456789abcdef";
    for (usize i = 0u; i < size; ++i) {
        out[i * 2u] = hex[bytes[i] >> 4];
        out[i * 2u + 1u] = hex[bytes[i] & 0x0fu];
    }
}

static bool store_snapshot_valid(const BreakIdentityDirectorySnapshot *snapshot) {
    BreakIdentityDirectoryHash expected_hash;
    if (!snapshot || !store_bytes_nonzero(snapshot->epoch.bytes, 16u) ||
        snapshot->count > BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES ||
        snapshot->revision != snapshot->count) {
        return false;
    }
    for (u32 i = 0u; i < snapshot->count; ++i) {
        const BreakIdentityDirectoryRecord *record = &snapshot->records[i];
        if (!store_bytes_nonzero(record->key_id, 8u) || record->preferred_slot >= 8u ||
            (i != 0u && memcmp(snapshot->records[i - 1u].key_id, record->key_id, 8u) >= 0)) {
            return false;
        }
    }
    return break_identity_directory_compute_hash(
               &snapshot->epoch, snapshot->revision, snapshot->records, snapshot->count,
               &expected_hash) &&
           memcmp(expected_hash.bytes, snapshot->hash.bytes, 32u) == 0;
}

static bool store_encode(const BreakIdentityDirectorySnapshot *snapshot, char *text,
                         usize capacity, usize *text_size) {
    char epoch[33];
    char hash[65];
    usize offset;
    int written;
    if (!text_size) return false;
    *text_size = 0u;
    if (!text || !store_snapshot_valid(snapshot)) return false;
    store_encode_hex(snapshot->epoch.bytes, 16u, epoch);
    store_encode_hex(snapshot->hash.bytes, 32u, hash);
    written = snprintf(text, capacity, "%sepoch %.32s\nrevision %llu\nsha256 %.64s\n",
                       k_store_header, epoch, (unsigned long long)snapshot->revision, hash);
    if (written <= 0 || (usize)written >= capacity) return false;
    offset = (usize)written;
    for (u32 i = 0u; i < snapshot->count; ++i) {
        char key[17];
        store_encode_hex(snapshot->records[i].key_id, 8u, key);
        written = snprintf(text + offset, capacity - offset, "%.16s %u\n", key,
                           snapshot->records[i].preferred_slot);
        if (written <= 0 || (usize)written >= capacity - offset) return false;
        offset += (usize)written;
    }
    *text_size = offset;
    return true;
}

static bool store_take(const char *text, usize size, usize *offset, const char *literal,
                       usize literal_size) {
    if (*offset > size || literal_size > size - *offset ||
        memcmp(text + *offset, literal, literal_size) != 0) {
        return false;
    }
    *offset += literal_size;
    return true;
}

static bool store_parse_revision(const char *text, usize size, usize *offset, u64 *revision) {
    u64 value = 0u;
    usize digits = 0u;
    bool leading_zero = false;
    while (*offset < size && text[*offset] >= '0' && text[*offset] <= '9') {
        u32 digit = (u32)(text[*offset] - '0');
        if (digits == 0u && digit == 0u) leading_zero = true;
        if (value > (UINT64_MAX - digit) / 10u) return false;
        value = value * 10u + digit;
        ++*offset;
        ++digits;
    }
    if (digits == 0u || (digits > 1u && leading_zero) || *offset >= size ||
        text[*offset] != '\n') {
        return false;
    }
    ++*offset;
    *revision = value;
    return true;
}

static bool store_parse(const char *text, usize size, BreakIdentityDirectorySnapshot *snapshot) {
    BreakIdentityDirectorySnapshot parsed;
    char canonical[STORE_MAX_FILE_SIZE];
    usize canonical_size = 0u;
    usize offset = 0u;
    memset(&parsed, 0, sizeof(parsed));
    if (!text || !snapshot || size > STORE_MAX_FILE_SIZE || memchr(text, 0, size) != NULL ||
        !store_take(text, size, &offset, k_store_header, sizeof(k_store_header) - 1u) ||
        !store_take(text, size, &offset, "epoch ", 6u) || size - offset < 33u ||
        !store_decode_hex(text + offset, parsed.epoch.bytes, 16u)) {
        return false;
    }
    offset += 32u;
    if (text[offset++] != '\n' || !store_take(text, size, &offset, "revision ", 9u) ||
        !store_parse_revision(text, size, &offset, &parsed.revision) ||
        !store_take(text, size, &offset, "sha256 ", 7u) || size - offset < 65u ||
        !store_decode_hex(text + offset, parsed.hash.bytes, 32u)) {
        return false;
    }
    offset += 64u;
    if (text[offset++] != '\n') return false;
    while (offset < size) {
        BreakIdentityDirectoryRecord *record;
        if (parsed.count >= BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES || size - offset < 19u) {
            return false;
        }
        record = &parsed.records[parsed.count];
        if (!store_decode_hex(text + offset, record->key_id, 8u) || text[offset + 16u] != ' ' ||
            text[offset + 17u] < '0' || text[offset + 17u] > '7' ||
            text[offset + 18u] != '\n') {
            return false;
        }
        record->preferred_slot = (u32)(text[offset + 17u] - '0');
        ++parsed.count;
        offset += 19u;
    }
    if (!store_encode(&parsed, canonical, sizeof(canonical), &canonical_size) ||
        canonical_size != size || memcmp(canonical, text, size) != 0) {
        return false;
    }
    *snapshot = parsed;
    return true;
}

static bool store_parent_path(const char *path, char *parent, usize capacity) {
    const char *slash = strrchr(path, '/');
    usize size;
    if (!slash) return snprintf(parent, capacity, ".") > 0;
    if (slash == path) return snprintf(parent, capacity, "/") > 0;
    size = (usize)(slash - path);
    if (size >= capacity) return false;
    memcpy(parent, path, size);
    parent[size] = '\0';
    return true;
}

static bool store_fsync_parent(const char *path) {
    char parent[PLATFORM_FS_PATH_CAPACITY];
    struct stat status;
    int fd;
    int result;
    int close_result;
    if (!store_parent_path(path, parent, sizeof(parent))) return false;
    fd = open(parent, O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;
    if (fstat(fd, &status) != 0 || !S_ISDIR(status.st_mode)) {
        (void)close(fd);
        return false;
    }
    result = fsync(fd);
    close_result = close(fd);
    return result == 0 && close_result == 0;
}

static bool store_write_all(int fd, const void *data, usize size) {
    const u8 *bytes = (const u8 *)data;
    usize offset = 0u;
    while (offset < size) {
        ssize_t written = write(fd, bytes + offset, size - offset);
        if (written > 0) {
            offset += (usize)written;
        } else if (written < 0 && errno == EINTR) {
            continue;
        } else {
            return false;
        }
    }
    return true;
}

static bool store_sidecar_identity(const CoreAppIdentityDirectoryStore *store) {
    struct stat fd_status;
    struct stat path_status;
    if (store->lock_fd < 0 || fstat(store->lock_fd, &fd_status) != 0 ||
        lstat(store->lock_path, &path_status) != 0 ||
        !S_ISREG(fd_status.st_mode) || !S_ISREG(path_status.st_mode) ||
        (fd_status.st_mode & 0777u) != 0600u || (path_status.st_mode & 0777u) != 0600u) {
        return false;
    }
    return fd_status.st_dev == path_status.st_dev && fd_status.st_ino == path_status.st_ino;
}

static bool store_read_sidecar(const CoreAppIdentityDirectoryStore *store, char *text,
                               usize capacity, usize *text_size) {
    usize offset = 0u;
    if (!store_sidecar_identity(store)) return false;
    while (offset < capacity) {
        ssize_t got = pread(store->lock_fd, text + offset, capacity - offset, (off_t)offset);
        if (got > 0) {
            offset += (usize)got;
        } else if (got == 0) {
            break;
        } else if (errno != EINTR) {
            return false;
        }
    }
    if (!store_sidecar_identity(store)) return false;
    *text_size = offset;
    return true;
}

static bool store_read_sidecar_epoch(const CoreAppIdentityDirectoryStore *store,
                                     BreakIdentityDirectoryEpoch *epoch) {
    char text[STORE_SIDECAR_CAPACITY];
    char expected[STORE_SIDECAR_CAPACITY];
    char encoded_epoch[33];
    usize text_size = 0u;
    BreakIdentityDirectoryEpoch parsed;
    int written;
    if (!store_read_sidecar(store, text, sizeof(text), &text_size) ||
        text_size != sizeof(k_store_header) - 1u + 39u ||
        memcmp(text, k_store_header, sizeof(k_store_header) - 1u) != 0 ||
        memcmp(text + sizeof(k_store_header) - 1u, "epoch ", 6u) != 0 ||
        text[text_size - 1u] != '\n' ||
        !store_decode_hex(text + sizeof(k_store_header) - 1u + 6u, parsed.bytes, 16u) ||
        !store_bytes_nonzero(parsed.bytes, 16u)) {
        return false;
    }
    store_encode_hex(parsed.bytes, 16u, encoded_epoch);
    written = snprintf(expected, sizeof(expected), "%sepoch %.32s\n", k_store_header,
                       encoded_epoch);
    if (written <= 0 || (usize)written != text_size || memcmp(expected, text, text_size) != 0) {
        return false;
    }
    *epoch = parsed;
    return true;
}

static bool store_validate_sidecar(const CoreAppIdentityDirectoryStore *store) {
    BreakIdentityDirectoryEpoch epoch;
    return store_read_sidecar_epoch(store, &epoch) &&
           memcmp(epoch.bytes, store->epoch.bytes, 16u) == 0;
}

static int store_open_sidecar(CoreAppIdentityDirectoryStore *store, bool initialize) {
    int flags = O_RDWR | O_NOFOLLOW | O_CLOEXEC;
    int fd;
    if (initialize) flags |= O_CREAT | O_EXCL;
    fd = open(store->lock_path, flags, 0600);
    if (fd < 0) return -1;
    store->lock_fd = fd;
    if (!store_sidecar_identity(store)) {
        (void)close(fd);
        store->lock_fd = -1;
        return -1;
    }
    return fd;
}

static bool store_path_absent(const char *path) {
    struct stat status;
    if (lstat(path, &status) == 0) return false;
    return errno == ENOENT;
}

static CoreAppIdentityDirectoryStoreOutcome store_read_visible(
    CoreAppIdentityDirectoryStore *store) {
    struct stat status;
    usize offset = 0u;
    int fd = open(store->path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd < 0) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_READ, false);
    }
    if (fstat(fd, &status) != 0 || !S_ISREG(status.st_mode) ||
        (status.st_mode & 0777u) != 0600u) {
        (void)close(fd);
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_READ, false);
    }
    if (status.st_size < 0 || (u64)status.st_size > STORE_MAX_FILE_SIZE) {
        (void)close(fd);
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE, false);
    }
    while (offset < sizeof(store->visible.text)) {
        ssize_t got = read(fd, store->visible.text + offset,
                           sizeof(store->visible.text) - offset);
        if (got > 0) {
            offset += (usize)got;
        } else if (got == 0) {
            break;
        } else if (errno == EINTR) {
            continue;
        } else {
            (void)close(fd);
            return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                                 CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_READ, false);
        }
    }
    if (close(fd) != 0) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_CLOSE, false);
    }
    store->visible.text_size = offset;
    if (!store_parse(store->visible.text, offset, &store->visible.snapshot)) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE, false);
    }
    return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_OK,
                         CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE, false);
}

static CoreAppIdentityDirectoryStoreOutcome store_prepare_visible(
    CoreAppIdentityDirectoryStore *store, const char *expected, usize expected_size,
    bool recovery) {
    CoreAppIdentityDirectoryStoreOutcome outcome;
    if (!store_validate_sidecar(store)) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT,
                             recovery ? CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER
                                      : CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_LOCK,
                             false);
    }
    outcome = store_read_visible(store);
    if (outcome.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK) {
        if (recovery) {
            return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT,
                                 CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER, false);
        }
        return outcome;
    }
    if (store->visible.text_size != expected_size ||
        memcmp(store->visible.text, expected, expected_size) != 0) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT,
                             recovery ? CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER
                                      : CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_READ,
                             false);
    }
    return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_OK,
                         CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE, false);
}

static PlatformAtomicCommitResult store_finish_commit(CoreAppIdentityDirectoryStore *store,
                                                       PlatformAtomicWriter *writer) {
    PlatformAtomicCommitResult committed;
#ifdef CORE_APP_IDENTITY_DIRECTORY_STORE_TESTING
    bool inject = store->inject_commit;
    PlatformAtomicCommitResult injected = store->injected_commit;
    store->inject_commit = false;
    if (inject && injected == PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED) {
        platform_atomic_writer_abort(writer);
        return injected;
    }
#else
    (void)store;
#endif
    committed = platform_atomic_writer_commit_status(writer);
#ifdef CORE_APP_IDENTITY_DIRECTORY_STORE_TESTING
    if (inject && committed == PLATFORM_ATOMIC_SUCCESS_DURABLE) return injected;
#endif
    return committed;
}

static CoreAppIdentityDirectoryStoreOutcome store_atomic_replace(
    CoreAppIdentityDirectoryStore *store, const char *text, usize text_size,
    CoreAppIdentityDirectoryStoreStage stage, PlatformAtomicCommitResult *out_committed) {
    PlatformAtomicWriter *writer;
    PlatformAtomicCommitResult committed = PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED;
    if (out_committed) *out_committed = committed;
    if (!store_validate_sidecar(store)) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT,
                             stage == CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER
                                 ? CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER
                                 : CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_LOCK,
                             false);
    }
    writer = platform_atomic_writer_open(store->path);
    if (!writer) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER,
                             stage == CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER
                                 ? CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER
                                 : CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE,
                             false);
    }
    if (!platform_atomic_writer_write(writer, text, text_size)) {
        platform_atomic_writer_abort(writer);
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER,
                             stage == CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER
                                 ? CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER
                                 : CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE,
                             false);
    }
    committed = store_finish_commit(store, writer);
    if (out_committed) *out_committed = committed;
    if (committed != PLATFORM_ATOMIC_SUCCESS_DURABLE) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER, stage, false);
    }
    return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_OK,
                         CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE, false);
}

static bool store_write_sidecar(CoreAppIdentityDirectoryStore *store) {
    char text[STORE_SIDECAR_CAPACITY];
    char epoch[33];
    int written;
    store_encode_hex(store->epoch.bytes, 16u, epoch);
    written = snprintf(text, sizeof(text), "%sepoch %.32s\n", k_store_header, epoch);
    if (written <= 0 || (usize)written >= sizeof(text) ||
        !store_write_all(store->lock_fd, text, (usize)written) || fsync(store->lock_fd) != 0) {
        return false;
    }
    return store_fsync_parent(store->lock_path);
}

static const BreakIdentityDirectoryRecord *store_find(
    const BreakIdentityDirectorySnapshot *snapshot, const u8 key_id[8]) {
    u32 first = 0u;
    u32 count = snapshot->count;
    while (first < count) {
        u32 middle = first + (count - first) / 2u;
        int comparison = memcmp(snapshot->records[middle].key_id, key_id, 8u);
        if (comparison < 0) {
            first = middle + 1u;
        } else {
            count = middle;
        }
    }
    if (first < snapshot->count &&
        memcmp(snapshot->records[first].key_id, key_id, 8u) == 0) {
        return &snapshot->records[first];
    }
    return NULL;
}

static u32 store_insertion_index(const BreakIdentityDirectorySnapshot *snapshot,
                                 const u8 key_id[8]) {
    u32 first = 0u;
    u32 count = snapshot->count;
    while (first < count) {
        u32 middle = first + (count - first) / 2u;
        if (memcmp(snapshot->records[middle].key_id, key_id, 8u) < 0) {
            first = middle + 1u;
        } else {
            count = middle;
        }
    }
    return first;
}

static void store_close_failed_create(CoreAppIdentityDirectoryStore *store) {
    if (store->lock.locked) (void)break_keyring_lock_release(&store->lock);
    if (store->lock_fd >= 0) (void)close(store->lock_fd);
    store->lock_fd = -1;
    free(store);
}

CoreAppIdentityDirectoryStore *core_app_identity_directory_store_create(
    const CoreAppIdentityDirectoryStoreConfig *config,
    CoreAppIdentityDirectoryStoreOutcome *outcome) {
    CoreAppIdentityDirectoryStore *store;
    CoreAppIdentityDirectoryStoreOutcome loaded = store_outcome(
        CORE_APP_IDENTITY_DIRECTORY_STORE_OK, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE,
        false);
    BreakKeyringLockTryResult lock_result;
    BreakIdentityDirectoryEpoch sidecar_epoch;
    PlatformAtomicCommitResult committed = PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED;
    int path_size;
    int lock_size;
    if (outcome) {
        *outcome = store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                                 CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_OPEN, false);
    }
    if (!config || !config->path || config->path[0] == '\0') return NULL;
    store = (CoreAppIdentityDirectoryStore *)malloc(sizeof(*store));
    if (!store) return NULL;
    memset(store, 0, sizeof(*store));
    store->lock_fd = -1;
    path_size = snprintf(store->path, sizeof(store->path), "%s", config->path);
    lock_size = snprintf(store->lock_path, sizeof(store->lock_path), "%s.lock", config->path);
    if (path_size <= 0 || (usize)path_size >= sizeof(store->path) || lock_size <= 0 ||
        (usize)lock_size >= sizeof(store->lock_path)) {
        free(store);
        return NULL;
    }
    if (config->initialize &&
        (!store_path_absent(store->path) || !store_path_absent(store->lock_path))) {
        free(store);
        return NULL;
    }
    if (store_open_sidecar(store, config->initialize) < 0) {
        free(store);
        return NULL;
    }
    lock_result = break_keyring_lock_try_acquire(&store->lock, store->lock_fd);
    if (lock_result != BREAK_KEYRING_LOCK_TRY_OK) {
        loaded = store_outcome(lock_result == BREAK_KEYRING_LOCK_TRY_BUSY
                                   ? CORE_APP_IDENTITY_DIRECTORY_STORE_BUSY
                                   : CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                               CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_LOCK, false);
        goto fail;
    }
    if (config->initialize) {
        bool random_ok = config->random
            ? config->random(config->random_user, store->epoch.bytes, 16u)
            : break_crypto_random(store->epoch.bytes, 16u);
        if (!random_ok || !store_bytes_nonzero(store->epoch.bytes, 16u)) {
            loaded = store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RANDOM, false);
            goto fail;
        }
        if (!store_write_sidecar(store)) {
            loaded = store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER,
                                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE, false);
            goto fail;
        }
        memset(&store->pending_commit, 0, sizeof(store->pending_commit));
        store->pending_commit.epoch = store->epoch;
        if (!break_identity_directory_compute_hash(
                &store->pending_commit.epoch, 0u, NULL, 0u, &store->pending_commit.hash) ||
            !store_encode(&store->pending_commit, store->pending_text,
                          sizeof(store->pending_text), &store->pending_text_size)) {
            loaded = store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE, false);
            goto fail;
        }
        if (!store_path_absent(store->path)) {
            loaded = store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT,
                                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_OPEN, false);
            goto fail;
        }
        loaded = store_atomic_replace(store, store->pending_text, store->pending_text_size,
                                      CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_COMMIT, &committed);
        if (loaded.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK) goto fail;
        loaded = store_prepare_visible(store, store->pending_text, store->pending_text_size, false);
        if (loaded.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK) goto fail;
    } else {
        if (!store_read_sidecar_epoch(store, &sidecar_epoch)) {
            loaded = store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE, false);
            goto fail;
        }
        store->epoch = sidecar_epoch;
        loaded = store_read_visible(store);
        if (loaded.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK) goto fail;
        if (memcmp(store->visible.snapshot.epoch.bytes, store->epoch.bytes, 16u) != 0) {
            loaded = store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT,
                                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE, false);
            goto fail;
        }
        if (!store_encode(&store->visible.snapshot, store->confirmed_text,
                          sizeof(store->confirmed_text), &store->confirmed_text_size)) {
            loaded = store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE, false);
            goto fail;
        }
        loaded = store_atomic_replace(store, store->confirmed_text, store->confirmed_text_size,
                                      CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_COMMIT, &committed);
        if (loaded.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK) goto fail;
    }
    store->last_confirmed = store->visible.snapshot;
    store->has_pending = false;
    if (outcome) {
        *outcome = store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_OK,
                                 CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE,
                                 config->initialize);
    }
    return store;

fail:
    store_close_failed_create(store);
    if (outcome) *outcome = loaded;
    return NULL;
}

CoreAppIdentityDirectoryStoreOutcome core_app_identity_directory_store_resolve(
    CoreAppIdentityDirectoryStore *store, const u8 key_id[8],
    u32 candidate_slot, BreakIdentityDirectoryRecord *out_record) {
    const BreakIdentityDirectoryRecord *existing;
    BreakIdentityDirectorySnapshot candidate;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    PlatformAtomicCommitResult committed = PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED;
    u32 insertion;
    if (!store || !key_id || !out_record || candidate_slot >= 8u ||
        !store_bytes_nonzero(key_id, 8u)) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE, false);
    }
    existing = store_find(&store->last_confirmed, key_id);
    if (existing) {
        if (store->has_pending) {
            if (!store_encode(&store->pending_commit, store->pending_text,
                              sizeof(store->pending_text), &store->pending_text_size)) {
                return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT,
                                     CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER, false);
            }
            outcome = store_prepare_visible(store, store->pending_text,
                                            store->pending_text_size, false);
        } else {
            if (!store_encode(&store->last_confirmed, store->confirmed_text,
                              sizeof(store->confirmed_text), &store->confirmed_text_size)) {
                return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                                     CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE, false);
            }
            outcome = store_prepare_visible(store, store->confirmed_text,
                                            store->confirmed_text_size, false);
        }
        if (outcome.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK) return outcome;
        *out_record = *existing;
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_OK,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE, false);
    }
    if (store->has_pending) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER, false);
    }
    if (store->last_confirmed.count >= BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_CAPACITY_FULL,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE, false);
    }
    if (!store_encode(&store->last_confirmed, store->confirmed_text,
                      sizeof(store->confirmed_text), &store->confirmed_text_size)) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE, false);
    }
    outcome = store_prepare_visible(store, store->confirmed_text, store->confirmed_text_size, false);
    if (outcome.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK) return outcome;

    candidate = store->last_confirmed;
    insertion = store_insertion_index(&candidate, key_id);
    for (u32 i = candidate.count; i > insertion; --i) {
        candidate.records[i] = candidate.records[i - 1u];
    }
    memcpy(candidate.records[insertion].key_id, key_id, 8u);
    candidate.records[insertion].preferred_slot = candidate_slot;
    ++candidate.count;
    candidate.revision = candidate.count;
    if (!break_identity_directory_compute_hash(
            &candidate.epoch, candidate.revision, candidate.records, candidate.count,
            &candidate.hash) ||
        !store_encode(&candidate, store->pending_text, sizeof(store->pending_text),
                      &store->pending_text_size)) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE, false);
    }
    outcome = store_atomic_replace(store, store->pending_text, store->pending_text_size,
                                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_COMMIT, &committed);
    if (outcome.result == CORE_APP_IDENTITY_DIRECTORY_STORE_OK) {
        store->last_confirmed = candidate;
        store->has_pending = false;
        *out_record = candidate.records[insertion];
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_OK,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE, true);
    }
    if (committed == PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN) {
        store->pending_commit = candidate;
        store->has_pending = true;
    }
    return outcome;
}

const BreakIdentityDirectorySnapshot *core_app_identity_directory_store_snapshot(
    const CoreAppIdentityDirectoryStore *store) {
    return store ? &store->last_confirmed : NULL;
}

CoreAppIdentityDirectoryStoreOutcome core_app_identity_directory_store_recover(
    CoreAppIdentityDirectoryStore *store) {
    CoreAppIdentityDirectoryStoreOutcome outcome;
    PlatformAtomicCommitResult committed = PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED;
    if (!store) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER, false);
    }
    if (!store->has_pending) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER, false);
    }
    if (!store_encode(&store->pending_commit, store->pending_text,
                      sizeof(store->pending_text), &store->pending_text_size)) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER, false);
    }
    outcome = store_prepare_visible(store, store->pending_text, store->pending_text_size, true);
    if (outcome.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK) return outcome;
    outcome = store_atomic_replace(store, store->pending_text, store->pending_text_size,
                                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER, &committed);
    if (outcome.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK) {
        return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER,
                             CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER, false);
    }
    store->last_confirmed = store->pending_commit;
    store->has_pending = false;
    memset(&store->pending_commit, 0, sizeof(store->pending_commit));
    return store_outcome(CORE_APP_IDENTITY_DIRECTORY_STORE_OK,
                         CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER, false);
}

bool core_app_identity_directory_store_needs_recovery(
    const CoreAppIdentityDirectoryStore *store) {
    return store && store->has_pending;
}

bool core_app_identity_directory_store_destroy(CoreAppIdentityDirectoryStore *store) {
    bool ok = true;
    if (!store) return false;
    if (store->lock.locked && !break_keyring_lock_release(&store->lock)) ok = false;
    if (store->lock_fd >= 0 && close(store->lock_fd) != 0) ok = false;
    store->lock_fd = -1;
    free(store);
    return ok;
}

#ifdef CORE_APP_IDENTITY_DIRECTORY_STORE_TESTING
void core_app_identity_directory_store_inject_commit_for_test(
    CoreAppIdentityDirectoryStore *store, PlatformAtomicCommitResult result) {
    if (!store) return;
    store->inject_commit = true;
    store->injected_commit = result;
}
#endif
