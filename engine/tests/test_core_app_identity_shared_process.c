#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "../apps/core_app/core_app_identity_shared.h"

#include <platform/keyring_lock.h>
#include <platform/platform_fs.h>

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static long long process_monotonic_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000LL + now.tv_nsec / 1000000LL;
}

static void process_sleep_ms(long milliseconds) {
    struct timespec delay;
    delay.tv_sec = milliseconds / 1000;
    delay.tv_nsec = (milliseconds % 1000) * 1000000L;
    while (nanosleep(&delay, &delay) != 0 && errno == EINTR) {
    }
}

static const char *process_result_name(CoreAppIdentitySharedResult result) {
    switch (result) {
        case CORE_APP_IDENTITY_SHARED_OK: return "ok";
        case CORE_APP_IDENTITY_SHARED_BUSY: return "busy";
        case CORE_APP_IDENTITY_SHARED_FAILED: return "failed";
        case CORE_APP_IDENTITY_SHARED_CONFLICT: return "conflict";
        case CORE_APP_IDENTITY_SHARED_OVERLOAD: return "overload";
        case CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN: return "durability_unknown";
    }
    return "failed";
}

static const char *process_stage_name(CoreAppIdentitySharedStage stage) {
    switch (stage) {
        case CORE_APP_IDENTITY_SHARED_STAGE_NONE: return "none";
        case CORE_APP_IDENTITY_SHARED_STAGE_OPEN: return "open";
        case CORE_APP_IDENTITY_SHARED_STAGE_LOCK: return "lock";
        case CORE_APP_IDENTITY_SHARED_STAGE_READ: return "read";
        case CORE_APP_IDENTITY_SHARED_STAGE_PARSE: return "parse";
        case CORE_APP_IDENTITY_SHARED_STAGE_WRITE: return "write";
        case CORE_APP_IDENTITY_SHARED_STAGE_COMMIT: return "commit";
        case CORE_APP_IDENTITY_SHARED_STAGE_UNLOCK: return "unlock";
        case CORE_APP_IDENTITY_SHARED_STAGE_CLOSE: return "close";
    }
    return "failed";
}

static int process_print_outcome(CoreAppIdentitySharedOutcome outcome, u32 preferred_slot) {
    bool success = outcome.result == CORE_APP_IDENTITY_SHARED_OK ||
                   outcome.result == CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN;
    printf("result=%s stage=%s changed=%u preferred=", process_result_name(outcome.result),
           process_stage_name(outcome.stage), outcome.changed ? 1u : 0u);
    if (success) {
        printf("%u\n", preferred_slot);
    } else {
        printf("invalid\n");
    }
    return success ? 0 : 1;
}

static int process_hex_value(char ch) {
    if (ch >= '0' && ch <= '9') return ch - '0';
    if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F') return ch - 'A' + 10;
    return -1;
}

static bool process_parse_key(const char *text, u8 key_id[8]) {
    if (strlen(text) != 16u) return false;
    for (u32 i = 0u; i < 8u; ++i) {
        int high = process_hex_value(text[i * 2u]);
        int low = process_hex_value(text[i * 2u + 1u]);
        if (high < 0 || low < 0) return false;
        key_id[i] = (u8)((high << 4) | low);
    }
    return true;
}

static int process_register(const char *path, const char *key_text, const char *slot_text) {
    CoreAppIdentitySharedConfig config;
    CoreAppIdentitySharedOutcome outcome;
    u8 key_id[8];
    u32 candidate_slot;
    u32 preferred_slot = 0u;
    long long deadline;
    if (!process_parse_key(key_text, key_id) || slot_text[0] < '0' || slot_text[0] > '7' ||
        slot_text[1] != '\0') {
        outcome.result = CORE_APP_IDENTITY_SHARED_FAILED;
        outcome.stage = CORE_APP_IDENTITY_SHARED_STAGE_WRITE;
        outcome.changed = false;
        return process_print_outcome(outcome, preferred_slot);
    }
    candidate_slot = (u32)(slot_text[0] - '0');
    config.path = path;
    config.slot_capacity = CORE_APP_IDENTITY_SHARED_MAX_SLOTS;
    deadline = process_monotonic_ms() + 1000LL;
    for (;;) {
        CoreAppIdentityShared *shared = core_app_identity_shared_create(&config, &outcome);
        if (shared) {
            outcome = core_app_identity_shared_resolve(shared, key_id, candidate_slot,
                                                       &preferred_slot);
            core_app_identity_shared_destroy(shared);
        }
        if (outcome.result != CORE_APP_IDENTITY_SHARED_BUSY || process_monotonic_ms() >= deadline) {
            break;
        }
        process_sleep_ms(1);
    }
    return process_print_outcome(outcome, preferred_slot);
}

static int process_hold(const char *data_path, const char *ready_path, const char *release_path) {
    static const char ready_text[] = "READY\n";
    char lock_path[PLATFORM_FS_PATH_CAPACITY];
    BreakKeyringLock lock;
    PlatformAtomicWriter *writer = NULL;
    int fd = -1;
    int length;
    bool ok = false;
    memset(&lock, 0, sizeof(lock));
    length = snprintf(lock_path, sizeof(lock_path), "%s.lock", data_path);
    if (length <= 0 || (usize)length >= sizeof(lock_path)) return 1;
    fd = open(lock_path, O_RDWR | O_CREAT, 0600);
    if (fd < 0 || !break_keyring_lock_acquire(&lock, fd)) goto cleanup;
    writer = platform_atomic_writer_open(ready_path);
    if (!writer) goto cleanup;
    if (!platform_atomic_writer_write(writer, ready_text, sizeof(ready_text) - 1u)) {
        platform_atomic_writer_abort(writer);
        writer = NULL;
        goto cleanup;
    }
    if (platform_atomic_writer_commit_status(writer) ==
        PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED) {
        writer = NULL;
        goto cleanup;
    }
    writer = NULL;
    {
        long long deadline = process_monotonic_ms() + 15000LL;
        for (;;) {
            struct stat release_stat;
            if (stat(release_path, &release_stat) == 0) break;
            if (errno != ENOENT || process_monotonic_ms() >= deadline) goto cleanup;
            process_sleep_ms(10);
        }
    }
    ok = true;
cleanup:
    if (writer) platform_atomic_writer_abort(writer);
    if (lock.locked && !break_keyring_lock_release(&lock)) ok = false;
    if (fd >= 0 && close(fd) != 0) ok = false;
    return ok ? 0 : 1;
}

static int process_usage(void) {
    fprintf(stderr,
            "usage: test_core_app_identity_shared_process hold DATA_FILE READY_FILE RELEASE_FILE\n"
            "       test_core_app_identity_shared_process register DATA_FILE KEY_ID_HEX "
            "CANDIDATE_SLOT\n");
    return 2;
}

int main(int argc, char **argv) {
    if (argc == 5 && strcmp(argv[1], "hold") == 0) {
        return process_hold(argv[2], argv[3], argv[4]);
    }
    if (argc == 5 && strcmp(argv[1], "register") == 0) {
        return process_register(argv[2], argv[3], argv[4]);
    }
    return process_usage();
}
