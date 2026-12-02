#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "test_framework.h"

#include "../apps/core_app/core_app_identity_directory_store.h"

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

static char *g_process_executable;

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

static bool process_random(void *user, u8 *out, usize size) {
    (void)user;
    for (usize i = 0u; i < size; ++i) out[i] = (u8)(0x80u + i);
    return true;
}

static const char *process_result_name(CoreAppIdentityDirectoryStoreResult result) {
    switch (result) {
        case CORE_APP_IDENTITY_DIRECTORY_STORE_OK: return "ok";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_BUSY: return "busy";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED: return "failed";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT: return "conflict";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_CAPACITY_FULL: return "capacity_full";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER: return "retry_later";
    }
    return "failed";
}

static const char *process_stage_name(CoreAppIdentityDirectoryStoreStage stage) {
    switch (stage) {
        case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE: return "none";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_OPEN: return "open";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_LOCK: return "lock";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_READ: return "read";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE: return "parse";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RANDOM: return "random";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE: return "write";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_COMMIT: return "commit";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER: return "recover";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_UNLOCK: return "unlock";
        case CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_CLOSE: return "close";
    }
    return "failed";
}

static CoreAppIdentityDirectoryStore *process_open(const char *path, bool initialize,
                                                    CoreAppIdentityDirectoryStoreOutcome *outcome) {
    CoreAppIdentityDirectoryStoreConfig config = {0};
    config.path = path;
    config.initialize = initialize;
    config.random = process_random;
    return core_app_identity_directory_store_create(&config, outcome);
}

static int process_print_create(CoreAppIdentityDirectoryStore *store,
                                CoreAppIdentityDirectoryStoreOutcome outcome) {
    u64 revision = store ? core_app_identity_directory_store_snapshot(store)->revision : 0u;
    printf("result=%s stage=%s changed=%u revision=%llu\n",
           process_result_name(outcome.result), process_stage_name(outcome.stage),
           outcome.changed ? 1u : 0u, (unsigned long long)revision);
    fflush(stdout);
    if (store) return 0;
    return outcome.result == CORE_APP_IDENTITY_DIRECTORY_STORE_BUSY ? 3 : 1;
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

static bool process_parse_revision(const char *text, u64 *revision) {
    u64 value = 0u;
    if (!text[0]) return false;
    for (usize i = 0u; text[i]; ++i) {
        u32 digit;
        if (text[i] < '0' || text[i] > '9') return false;
        digit = (u32)(text[i] - '0');
        if (value > (UINT64_MAX - digit) / 10u) return false;
        value = value * 10u + digit;
    }
    *revision = value;
    return true;
}

static bool process_write_marker(const char *path) {
    int fd = open(path, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    return close(fd) == 0;
}

static bool process_wait_for_marker(const char *path, long long timeout_ms) {
    long long deadline = process_monotonic_ms() + timeout_ms;
    for (;;) {
        struct stat status;
        if (stat(path, &status) == 0) return true;
        if (errno != ENOENT || process_monotonic_ms() >= deadline) return false;
        process_sleep_ms(10);
    }
}

static int process_init(const char *path) {
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store = process_open(path, true, &outcome);
    int status = process_print_create(store, outcome);
    if (store && !core_app_identity_directory_store_destroy(store)) status = 1;
    return status;
}

static int process_resolve(const char *path, const char *key_text, const char *slot_text) {
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    u8 key_id[8];
    u32 slot;
    int status = 0;
    if (!process_parse_key(key_text, key_id) || slot_text[0] < '0' || slot_text[0] > '7' ||
        slot_text[1] != '\0') {
        return 2;
    }
    slot = (u32)(slot_text[0] - '0');
    store = process_open(path, false, &outcome);
    if (!store) return process_print_create(NULL, outcome);
    outcome = core_app_identity_directory_store_resolve(store, key_id, slot, &record);
    printf("result=%s stage=%s changed=%u preferred=%u revision=%llu\n",
           process_result_name(outcome.result), process_stage_name(outcome.stage),
           outcome.changed ? 1u : 0u,
           outcome.result == CORE_APP_IDENTITY_DIRECTORY_STORE_OK ? record.preferred_slot : 0u,
           (unsigned long long)core_app_identity_directory_store_snapshot(store)->revision);
    fflush(stdout);
    if (outcome.result != CORE_APP_IDENTITY_DIRECTORY_STORE_OK) status = 1;
    if (!core_app_identity_directory_store_destroy(store)) status = 1;
    return status;
}

static int process_reopen(const char *path, const char *ready_path, const char *release_path) {
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store = process_open(path, false, &outcome);
    int status = process_print_create(store, outcome);
    if (!store) return status;
    if (ready_path && !process_write_marker(ready_path)) status = 1;
    if (status == 0 && release_path && !process_wait_for_marker(release_path, 15000LL)) status = 1;
    if (!core_app_identity_directory_store_destroy(store)) status = 1;
    return status;
}

static int process_verify(const char *path, const char *key_text, const char *slot_text,
                          const char *revision_text) {
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    const BreakIdentityDirectorySnapshot *snapshot;
    u8 key_id[8];
    u64 expected_revision;
    u32 expected_slot;
    u32 first = 0u;
    u32 count;
    bool found = false;
    int status = 0;
    if (!process_parse_key(key_text, key_id) || slot_text[0] < '0' || slot_text[0] > '7' ||
        slot_text[1] != '\0' || !process_parse_revision(revision_text, &expected_revision)) {
        return 2;
    }
    expected_slot = (u32)(slot_text[0] - '0');
    store = process_open(path, false, &outcome);
    if (!store) return process_print_create(NULL, outcome);
    snapshot = core_app_identity_directory_store_snapshot(store);
    count = snapshot->count;
    while (first < count) {
        u32 middle = first + (count - first) / 2u;
        int comparison = memcmp(snapshot->records[middle].key_id, key_id, 8u);
        if (comparison < 0) {
            first = middle + 1u;
        } else {
            count = middle;
        }
    }
    if (first < snapshot->count && memcmp(snapshot->records[first].key_id, key_id, 8u) == 0 &&
        snapshot->records[first].preferred_slot == expected_slot &&
        snapshot->revision == expected_revision) {
        found = true;
    }
    printf("result=%s stage=none changed=0 preferred=%u revision=%llu\n",
           found ? "ok" : "failed", found ? expected_slot : 0u,
           (unsigned long long)snapshot->revision);
    fflush(stdout);
    if (!found) status = 1;
    if (!core_app_identity_directory_store_destroy(store)) status = 1;
    return status;
}

static int process_usage(void) {
    fprintf(stderr,
            "usage: %s init PATH\n"
            "       %s resolve PATH KEY_ID_HEX CANDIDATE_SLOT\n"
            "       %s reopen PATH [READY_FILE RELEASE_FILE]\n"
            "       %s verify PATH KEY_ID_HEX EXPECTED_SLOT EXPECTED_REVISION\n",
            g_process_executable, g_process_executable, g_process_executable,
            g_process_executable);
    return 2;
}

static int process_run_capture(char *const child_argv[], char *output, usize capacity) {
    int pipefd[2];
    pid_t pid;
    usize offset = 0u;
    int status = 0;
    if (capacity == 0u || pipe(pipefd) != 0) return -1;
    pid = fork();
    if (pid < 0) {
        (void)close(pipefd[0]);
        (void)close(pipefd[1]);
        return -1;
    }
    if (pid == 0) {
        (void)close(pipefd[0]);
        if (dup2(pipefd[1], STDOUT_FILENO) < 0 || dup2(pipefd[1], STDERR_FILENO) < 0) _exit(127);
        (void)close(pipefd[1]);
        execv(g_process_executable, child_argv);
        _exit(127);
    }
    (void)close(pipefd[1]);
    while (offset + 1u < capacity) {
        ssize_t got = read(pipefd[0], output + offset, capacity - offset - 1u);
        if (got > 0) {
            offset += (usize)got;
        } else if (got == 0) {
            break;
        } else if (errno != EINTR) {
            break;
        }
    }
    output[offset] = '\0';
    (void)close(pipefd[0]);
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return -1;
    }
    if (!WIFEXITED(status)) return -1;
    return WEXITSTATUS(status);
}

static pid_t process_start_hold(const char *path, const char *ready, const char *release) {
    pid_t pid = fork();
    if (pid != 0) return pid;
    {
        char *const args[] = {g_process_executable, "reopen", (char *)path, (char *)ready,
                              (char *)release, NULL};
        execv(g_process_executable, args);
        _exit(127);
    }
}

static bool process_wait_exit(pid_t pid, int expected_status) {
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == expected_status;
}

static bool process_no_temporary(const char *path) {
    char pattern[320];
    glob_t matches;
    int written = snprintf(pattern, sizeof(pattern), "%s.tmp*", path);
    int result;
    if (written <= 0 || (usize)written >= sizeof(pattern)) return false;
    memset(&matches, 0, sizeof(matches));
    result = glob(pattern, 0, NULL, &matches);
    if (result == GLOB_NOMATCH) return true;
    if (result != 0) return false;
    globfree(&matches);
    return false;
}

TEST(independent_process_disk_round_trip_and_lock) {
    char path[256];
    char lock_path[300];
    char ready[300];
    char release[300];
    char output[1024];
    pid_t holder = -1;
    int status;
    const char *key = "6465766963653061";
    (void)test_tmp(path, sizeof(path), "directory_process");
    ASSERT_EQ(snprintf(lock_path, sizeof(lock_path), "%s.lock", path) > 0, 1);
    ASSERT_EQ(snprintf(ready, sizeof(ready), "%s.ready", path) > 0, 1);
    ASSERT_EQ(snprintf(release, sizeof(release), "%s.release", path) > 0, 1);
    (void)remove(path);
    (void)remove(lock_path);
    (void)remove(ready);
    (void)remove(release);

    {
        char *const args[] = {g_process_executable, "init", path, NULL};
        status = process_run_capture(args, output, sizeof(output));
    }
    printf("    init: %s", output);
    ASSERT_EQ(status, 0);
    ASSERT_NOT_NULL(strstr(output, "result=ok"));
    ASSERT_NOT_NULL(strstr(output, "revision=0"));

    {
        char *const args[] = {g_process_executable, "resolve", path, (char *)key, "3", NULL};
        status = process_run_capture(args, output, sizeof(output));
    }
    printf("    resolve: %s", output);
    ASSERT_EQ(status, 0);
    ASSERT_NOT_NULL(strstr(output, "preferred=3"));
    ASSERT_NOT_NULL(strstr(output, "revision=1"));

    {
        char *const args[] = {g_process_executable, "resolve", path, (char *)key, "7", NULL};
        status = process_run_capture(args, output, sizeof(output));
    }
    printf("    recommit/retry: %s", output);
    ASSERT_EQ(status, 0);
    ASSERT_NOT_NULL(strstr(output, "preferred=3"));
    ASSERT_NOT_NULL(strstr(output, "changed=0"));
    ASSERT_NOT_NULL(strstr(output, "revision=1"));

    {
        char *const args[] = {g_process_executable, "verify", path, (char *)key, "3", "1", NULL};
        status = process_run_capture(args, output, sizeof(output));
    }
    printf("    verify: %s", output);
    ASSERT_EQ(status, 0);
    ASSERT_NOT_NULL(strstr(output, "result=ok"));

    holder = process_start_hold(path, ready, release);
    ASSERT_TRUE(holder > 0);
    ASSERT_TRUE(process_wait_for_marker(ready, 5000LL));
    {
        char *const args[] = {g_process_executable, "resolve", path, (char *)key, "7", NULL};
        status = process_run_capture(args, output, sizeof(output));
    }
    printf("    independent second writer: %s", output);
    ASSERT_EQ(status, 3);
    ASSERT_NOT_NULL(strstr(output, "result=busy"));
    ASSERT_NOT_NULL(strstr(output, "stage=lock"));
    ASSERT_TRUE(process_write_marker(release));
    ASSERT_TRUE(process_wait_exit(holder, 0));
    holder = -1;

    {
        char *const args[] = {g_process_executable, "reopen", path, NULL};
        status = process_run_capture(args, output, sizeof(output));
    }
    printf("    reopen: %s", output);
    ASSERT_EQ(status, 0);
    ASSERT_NOT_NULL(strstr(output, "revision=1"));
    ASSERT_TRUE(process_no_temporary(path));

    ASSERT_EQ(remove(path), 0);
    ASSERT_EQ(remove(lock_path), 0);
    ASSERT_EQ(remove(ready), 0);
    ASSERT_EQ(remove(release), 0);
}

int main(int argc, char **argv) {
    g_process_executable = argv[0];
    if (argc == 3 && strcmp(argv[1], "init") == 0) return process_init(argv[2]);
    if (argc == 5 && strcmp(argv[1], "resolve") == 0) {
        return process_resolve(argv[2], argv[3], argv[4]);
    }
    if ((argc == 3 || argc == 5) && strcmp(argv[1], "reopen") == 0) {
        return process_reopen(argv[2], argc == 5 ? argv[3] : NULL,
                              argc == 5 ? argv[4] : NULL);
    }
    if (argc == 6 && strcmp(argv[1], "verify") == 0) {
        return process_verify(argv[2], argv[3], argv[4], argv[5]);
    }
    if (argc != 1) return process_usage();

    printf("=== Running Tests ===\n");
    RUN_TEST(independent_process_disk_round_trip_and_lock);
    printf("\n=== Results: %d passed, %d failed, %d total ===\n",
           g_test_pass, g_test_fail, g_test_count);
    return g_test_fail > 0 ? 1 : 0;
}
