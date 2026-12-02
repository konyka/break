#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "test_framework.h"

#include "../apps/core_app/core_app_identity_shared.h"

#include <platform/keyring_lock.h>
#if defined(SHARED_TEST_HAVE_CRYPTO)
#include <crypto/break_crypto.h>
#endif

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#if !defined(_WIN32)
#include <glob.h>
#include <poll.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include "test_fork.h"
#endif

#if defined(_WIN32)
#include <io.h>
#define SHARED_TEST_OPEN _open
#define SHARED_TEST_CLOSE _close
#define SHARED_TEST_OPEN_FLAGS (_O_RDWR | _O_CREAT | _O_BINARY)
#define SHARED_TEST_OPEN_MODE (_S_IREAD | _S_IWRITE)
#else
#include <unistd.h>
#define SHARED_TEST_OPEN open
#define SHARED_TEST_CLOSE close
#define SHARED_TEST_OPEN_FLAGS (O_RDWR | O_CREAT)
#define SHARED_TEST_OPEN_MODE 0600
#endif

static const char k_header[] = "# core_app shared identity directory 1\n";
static const char k_valid_one[] =
    "# core_app shared identity directory 1\n"
    "6465766963653061 1\n";
static const char k_valid_two[] =
    "# core_app shared identity directory 1\n"
    "6465766963653061 1\n"
    "6465766963653062 1\n";
#if !defined(_WIN32)
static const char k_valid_union[] =
    "# core_app shared identity directory 1\n"
    "6465766963653061 0\n"
    "6465766963653062 1\n";
#endif
static const char k_valid_three[] =
    "# core_app shared identity directory 1\n"
    "6465766963653061 1\n"
    "6465766963653062 1\n"
    "6465766963653063 2\n";
static const char k_removed[] =
    "# core_app shared identity directory 1\n"
    "6465766963653061 1\n";
static const char k_changed[] =
    "# core_app shared identity directory 1\n"
    "6465766963653061 2\n"
    "6465766963653062 1\n";

static const u8 k_key_a[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', 'a'};
static const u8 k_key_b[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', 'b'};
static const u8 k_key_c[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', 'c'};
static const u8 k_zero_key[8] = {0};

typedef struct SharedIdentityFixture {
    char path[256];
    char lock_path[300];
} SharedIdentityFixture;

static void fixture_init(SharedIdentityFixture *fixture, const char *name) {
    test_tmp(fixture->path, sizeof(fixture->path), name);
    ASSERT_TRUE(snprintf(fixture->lock_path, sizeof(fixture->lock_path), "%s.lock",
                         fixture->path) > 0);
    (void)remove(fixture->path);
    (void)remove(fixture->lock_path);
}

static void fixture_cleanup(SharedIdentityFixture *fixture, CoreAppIdentityShared *shared) {
    core_app_identity_shared_destroy(shared);
    (void)remove(fixture->path);
    (void)remove(fixture->lock_path);
#if !defined(_WIN32)
    {
        char pattern[300];
        glob_t matches;
        int glob_result;
        memset(&matches, 0, sizeof(matches));
        (void)snprintf(pattern, sizeof(pattern), "%s.tmp*", fixture->path);
        glob_result = glob(pattern, 0, NULL, &matches);
        if (glob_result == 0) {
            for (usize i = 0u; i < matches.gl_pathc; ++i) (void)remove(matches.gl_pathv[i]);
            globfree(&matches);
        }
    }
#endif
}

static bool fixture_read_bytes(const SharedIdentityFixture *fixture, void *data, usize capacity,
                               usize *size) {
    FILE *file = fopen(fixture->path, "rb");
    bool ok;
    if (!file || !size || (!data && capacity != 0u)) {
        if (file) (void)fclose(file);
        return false;
    }
    *size = fread(data, 1u, capacity, file);
    ok = !ferror(file) && (*size < capacity || fgetc(file) == EOF) && !ferror(file);
    if (fclose(file) != 0) ok = false;
    return ok;
}

static bool fixture_write_bytes(const SharedIdentityFixture *fixture, const void *data,
                                usize size) {
    FILE *file = fopen(fixture->path, "wb");
    bool ok;
    if (!file) return false;
    ok = fwrite(data, 1u, size, file) == size;
    if (fclose(file) != 0) ok = false;
    return ok;
}

static bool shared_path_write(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    usize size = strlen(text);
    bool ok;
    if (!file) return false;
    ok = fwrite(text, 1u, size, file) == size;
    if (fclose(file) != 0) ok = false;
    return ok;
}

static bool shared_path_equals(const char *path, const char *expected) {
    char data[512];
    usize size;
    usize expected_size = strlen(expected);
    FILE *file = fopen(path, "rb");
    bool ok;
    if (!file || expected_size > sizeof(data)) {
        if (file) (void)fclose(file);
        return false;
    }
    size = fread(data, 1u, sizeof(data), file);
    ok = size == expected_size && !ferror(file) && feof(file) &&
         memcmp(data, expected, expected_size) == 0;
    if (fclose(file) != 0) ok = false;
    return ok;
}

static bool fixture_write(const SharedIdentityFixture *fixture, const char *text) {
    return shared_path_write(fixture->path, text);
}

static bool fixture_file_equals(const SharedIdentityFixture *fixture, const char *expected) {
    return shared_path_equals(fixture->path, expected);
}

static bool fixture_file_missing(const SharedIdentityFixture *fixture) {
    FILE *file = fopen(fixture->path, "rb");
    if (file) {
        (void)fclose(file);
        return false;
    }
    return errno == ENOENT;
}

static CoreAppIdentityShared *fixture_create(const SharedIdentityFixture *fixture,
                                             CoreAppIdentitySharedOutcome *outcome) {
    CoreAppIdentitySharedConfig config;
    config.path = fixture->path;
    config.slot_capacity = 8u;
    return core_app_identity_shared_create(&config, outcome);
}

static void assert_outcome(CoreAppIdentitySharedOutcome outcome,
                           CoreAppIdentitySharedResult result,
                           CoreAppIdentitySharedStage stage, bool changed) {
    ASSERT_EQ(outcome.result, result);
    ASSERT_EQ(outcome.stage, stage);
    ASSERT_EQ(outcome.changed, changed);
}

static void assert_lookup(CoreAppIdentityShared *shared, const u8 key[8], u32 slot) {
    u32 preferred = 99u;
    ASSERT_TRUE(core_app_identity_shared_lookup(shared, key, &preferred));
    ASSERT_EQ(preferred, slot);
}

static void assert_two_records(CoreAppIdentityShared *shared) {
    ASSERT_EQ(core_app_identity_shared_count(shared), 2u);
    assert_lookup(shared, k_key_a, 1u);
    assert_lookup(shared, k_key_b, 1u);
}

static void assert_parse_rejected(const void *data, usize size) {
    CoreAppIdentitySharedRecord records[4];
    CoreAppIdentitySharedResult result;
    u32 count = 99u;
    memset(records, 0xa5, sizeof(records));
    result = core_app_identity_shared_parse_for_test(data, size, 8u, records, &count);
    ASSERT_NEQ(result, CORE_APP_IDENTITY_SHARED_OK);
    ASSERT_EQ(count, 0u);
}

static void assert_create_parse_failure(const SharedIdentityFixture *fixture,
                                        CoreAppIdentitySharedResult result) {
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared = fixture_create(fixture, &outcome);
    ASSERT_TRUE(shared == NULL);
    assert_outcome(outcome, result, CORE_APP_IDENTITY_SHARED_STAGE_PARSE, false);
}

#if !defined(_WIN32)
static long long shared_monotonic_ms(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (long long)now.tv_sec * 1000LL + now.tv_nsec / 1000000LL;
}

static bool shared_write_deadline(int fd, const void *data, usize size, unsigned timeout_ms) {
    const u8 *bytes = (const u8 *)data;
    usize offset = 0u;
    long long deadline = shared_monotonic_ms() + timeout_ms;
    while (offset < size) {
        struct pollfd pfd;
        long long remaining = deadline - shared_monotonic_ms();
        int ready;
        ssize_t written;
        if (remaining <= 0) return false;
        pfd.fd = fd;
        pfd.events = POLLOUT;
        pfd.revents = 0;
        ready = poll(&pfd, 1, (int)remaining);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0) return false;
        written = write(fd, bytes + offset, size - offset);
        if (written < 0 && errno == EINTR) continue;
        if (written <= 0) return false;
        offset += (usize)written;
    }
    return true;
}

#define SHARED_FORK_CHECK(condition)                 \
    do {                                             \
        if (!(condition)) {                          \
            printf("  FORK FAIL: %s:%d: %s\n",       \
                   __FILE__, __LINE__, #condition);  \
            goto cleanup;                            \
        }                                            \
    } while (0)

static bool shared_fork_resolve_scenario(bool same_identity) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *parent = NULL;
    CoreAppIdentityShared *child = NULL;
    int child_to_parent[2] = {-1, -1};
    int parent_to_child[2] = {-1, -1};
    pid_t pid = -1;
    int status = 0;
    bool waited = false;
    bool ok = false;
    const u8 *child_key = same_identity ? k_key_a : k_key_b;
    fixture_init(&fixture, same_identity ? "identity_shared_fork_first" : "identity_shared_fork_union");
    parent = fixture_create(&fixture, &outcome);
    SHARED_FORK_CHECK(parent != NULL);
    SHARED_FORK_CHECK(outcome.result == CORE_APP_IDENTITY_SHARED_OK);
    child = fixture_create(&fixture, &outcome);
    SHARED_FORK_CHECK(child != NULL);
    SHARED_FORK_CHECK(outcome.result == CORE_APP_IDENTITY_SHARED_OK);
    SHARED_FORK_CHECK(pipe(child_to_parent) == 0);
    SHARED_FORK_CHECK(pipe(parent_to_child) == 0);
    pid = fork();
    if (pid == 0) {
        u32 preferred = 99u;
        int ready;
        int proceed = 0;
        int child_ok;
        (void)close(child_to_parent[0]);
        (void)close(parent_to_child[1]);
        outcome = core_app_identity_shared_resolve(child, child_key, 1u, &preferred);
        ready = outcome.result == CORE_APP_IDENTITY_SHARED_OK && outcome.changed && preferred == 1u;
        if (!shared_write_deadline(child_to_parent[1], &ready, sizeof(ready), 5000u)) _exit(2);
        if (test_read_deadline(parent_to_child[0], &proceed, sizeof(proceed), 5000u) !=
            (ssize_t)sizeof(proceed)) {
            _exit(3);
        }
        if (!proceed) _exit(4);
        outcome = core_app_identity_shared_refresh(child);
        child_ok = outcome.result == CORE_APP_IDENTITY_SHARED_OK &&
                   outcome.changed == (same_identity ? false : true);
        if (same_identity) {
            u32 actual = 99u;
            child_ok = child_ok && core_app_identity_shared_count(child) == 1u &&
                       core_app_identity_shared_lookup(child, k_key_a, &actual) && actual == 1u;
        } else {
            u32 actual_a = 99u;
            u32 actual_b = 99u;
            child_ok = child_ok && core_app_identity_shared_count(child) == 2u &&
                       core_app_identity_shared_lookup(child, k_key_a, &actual_a) && actual_a == 0u &&
                       core_app_identity_shared_lookup(child, k_key_b, &actual_b) && actual_b == 1u;
        }
        _exit(child_ok ? 0 : 5);
    }
    SHARED_FORK_CHECK(pid > 0);
    (void)close(child_to_parent[1]);
    child_to_parent[1] = -1;
    (void)close(parent_to_child[0]);
    parent_to_child[0] = -1;
    {
        int child_ready = 0;
        int parent_ok;
        u32 preferred = 99u;
        pid_t wait_result;
        SHARED_FORK_CHECK(test_read_deadline(child_to_parent[0], &child_ready,
                                             sizeof(child_ready), 5000u) ==
                          (ssize_t)sizeof(child_ready));
        SHARED_FORK_CHECK(child_ready == 1);
        outcome = core_app_identity_shared_resolve(parent, k_key_a, 0u, &preferred);
        parent_ok = outcome.result == CORE_APP_IDENTITY_SHARED_OK &&
                    outcome.changed == (same_identity ? false : true) &&
                    preferred == (same_identity ? 1u : 0u);
        SHARED_FORK_CHECK(shared_write_deadline(parent_to_child[1], &parent_ok,
                                                sizeof(parent_ok), 5000u));
        wait_result = test_waitpid_deadline(pid, &status, 5000u);
        waited = true;
        SHARED_FORK_CHECK(wait_result == pid);
        SHARED_FORK_CHECK(WIFEXITED(status));
        SHARED_FORK_CHECK(WEXITSTATUS(status) == 0);
        SHARED_FORK_CHECK(parent_ok);
        if (same_identity) {
            SHARED_FORK_CHECK(core_app_identity_shared_count(parent) == 1u);
            SHARED_FORK_CHECK(fixture_file_equals(&fixture, k_valid_one));
        } else {
            u32 actual_a = 99u;
            u32 actual_b = 99u;
            SHARED_FORK_CHECK(core_app_identity_shared_count(parent) == 2u);
            SHARED_FORK_CHECK(core_app_identity_shared_lookup(parent, k_key_a, &actual_a));
            SHARED_FORK_CHECK(actual_a == 0u);
            SHARED_FORK_CHECK(core_app_identity_shared_lookup(parent, k_key_b, &actual_b));
            SHARED_FORK_CHECK(actual_b == 1u);
            SHARED_FORK_CHECK(fixture_file_equals(&fixture, k_valid_union));
        }
    }
    ok = true;
cleanup:
    for (usize i = 0u; i < 2u; ++i) {
        if (child_to_parent[i] >= 0) (void)close(child_to_parent[i]);
        if (parent_to_child[i] >= 0) (void)close(parent_to_child[i]);
    }
    if (pid > 0 && !waited) (void)test_waitpid_deadline(pid, &status, 0u);
    core_app_identity_shared_destroy(child);
    fixture_cleanup(&fixture, parent);
    return ok;
}
#endif

TEST(shared_identity_first_open_remains_creatable_until_first_commit) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    u32 preferred = 99u;
    fixture_init(&fixture, "identity_shared_first_missing");
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                   false);
    ASSERT_EQ(core_app_identity_shared_count(shared), 0u);
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                   false);
    ASSERT_EQ(core_app_identity_shared_count(shared), 0u);
    ASSERT_FALSE(core_app_identity_shared_lookup(shared, k_key_a, NULL));
    outcome = core_app_identity_shared_resolve(shared, k_key_a, 1u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE, true);
    ASSERT_EQ(preferred, 1u);
    assert_lookup(shared, k_key_a, 1u);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_one));
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_loads_sorted_records_and_allows_duplicate_slots) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    u32 preferred = 99u;
    fixture_init(&fixture, "identity_shared_sorted_duplicate_slots");
    ASSERT_TRUE(fixture_write(&fixture, k_valid_two));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                   false);
    assert_two_records(shared);
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                   false);
    assert_two_records(shared);
    ASSERT_FALSE(core_app_identity_shared_lookup(shared, k_zero_key, &preferred));
    ASSERT_EQ(preferred, 99u);
    ASSERT_FALSE(core_app_identity_shared_lookup(shared, NULL, &preferred));
    ASSERT_FALSE(core_app_identity_shared_lookup(shared, k_key_a, NULL));
    ASSERT_FALSE(core_app_identity_shared_lookup(NULL, k_key_a, &preferred));
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_rejects_duplicate_identity_and_noncanonical_order) {
    static const char duplicate[] =
        "# core_app shared identity directory 1\n"
        "6465766963653061 1\n"
        "6465766963653061 1\n";
    static const char reversed[] =
        "# core_app shared identity directory 1\n"
        "6465766963653062 1\n"
        "6465766963653061 1\n";
    SharedIdentityFixture fixture;
    fixture_init(&fixture, "identity_shared_duplicate_and_order");
    ASSERT_TRUE(fixture_write(&fixture, duplicate));
    assert_parse_rejected(duplicate, sizeof(duplicate) - 1u);
    assert_create_parse_failure(&fixture, CORE_APP_IDENTITY_SHARED_FAILED);
    ASSERT_TRUE(fixture_write(&fixture, reversed));
    assert_parse_rejected(reversed, sizeof(reversed) - 1u);
    assert_create_parse_failure(&fixture, CORE_APP_IDENTITY_SHARED_FAILED);
    fixture_cleanup(&fixture, NULL);
}

TEST(shared_identity_rejects_zero_identity_bad_slot_and_bad_lines) {
    static const char *bad_documents[] = {
        "# core_app shared identity directory 1\n"
        "0000000000000000 1\n",
        "# core_app shared identity directory 1\n"
        "6465766963653061 8\n",
        "# core_app shared identity directory 1\n"
        "6465766963653061 1\n"
        "6465766963653062 1",
        "# core_app shared identity directory 1\n"
        "6465766963653061 1\n"
        "6465766963653062  1\n",
        "# core_app shared identity directory 1\n"
        "6465766963653061 1\n"
        "646576696365306B 1\n",
        "# core_app shared identity directory 1\n"
        "6465766963653061 1\n"
        "6465766963653062 1 extra\n",
        "# core_app shared identity directory 1\n"
        "6465766963653061 1\n"
        "6465766963653062 1xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx\n"
    };
    SharedIdentityFixture fixture;
    char embedded_nul[sizeof(k_valid_two)];
    fixture_init(&fixture, "identity_shared_bad_lines");
    for (usize i = 0u; i < sizeof(bad_documents) / sizeof(bad_documents[0]); ++i) {
        const char *document = bad_documents[i];
        ASSERT_TRUE(fixture_write(&fixture, document));
        assert_parse_rejected(document, strlen(document));
        assert_create_parse_failure(&fixture, CORE_APP_IDENTITY_SHARED_FAILED);
    }
    memcpy(embedded_nul, k_valid_two, sizeof(k_valid_two));
    embedded_nul[sizeof(k_header) - 1u + 3u] = '\0';
    ASSERT_TRUE(fixture_write_bytes(&fixture, embedded_nul, sizeof(k_valid_two) - 1u));
    assert_parse_rejected(embedded_nul, sizeof(k_valid_two) - 1u);
    assert_create_parse_failure(&fixture, CORE_APP_IDENTITY_SHARED_FAILED);
    fixture_cleanup(&fixture, NULL);
}

TEST(shared_identity_refresh_adds_only_new_records) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    fixture_init(&fixture, "identity_shared_refresh_adds");
    ASSERT_TRUE(fixture_write(&fixture, k_valid_two));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    assert_two_records(shared);
    ASSERT_TRUE(fixture_write(&fixture, k_valid_three));
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                   true);
    ASSERT_EQ(core_app_identity_shared_count(shared), 3u);
    assert_lookup(shared, k_key_a, 1u);
    assert_lookup(shared, k_key_b, 1u);
    assert_lookup(shared, k_key_c, 2u);
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_refresh_rejects_changed_or_removed_records) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    fixture_init(&fixture, "identity_shared_refresh_conflicts");
    ASSERT_TRUE(fixture_write(&fixture, k_valid_two));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    assert_two_records(shared);
    ASSERT_TRUE(fixture_write(&fixture, k_removed));
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_CONFLICT,
                   CORE_APP_IDENTITY_SHARED_STAGE_PARSE, false);
    assert_two_records(shared);
    ASSERT_TRUE(fixture_write(&fixture, k_changed));
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_CONFLICT,
                   CORE_APP_IDENTITY_SHARED_STAGE_PARSE, false);
    assert_two_records(shared);
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_refresh_valid_prefix_malformed_tail_preserves_snapshot) {
    static const char malformed[] =
        "# core_app shared identity directory 1\n"
        "6465766963653061 1\n"
        "6465766963653062 1\n"
        "malformed trailing text\n";
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    fixture_init(&fixture, "identity_shared_valid_prefix_bad_tail");
    ASSERT_TRUE(fixture_write(&fixture, k_valid_two));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    assert_two_records(shared);
    ASSERT_TRUE(fixture_write(&fixture, malformed));
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_PARSE,
                   false);
    assert_two_records(shared);
    ASSERT_TRUE(fixture_file_equals(&fixture, malformed));
    fixture_cleanup(&fixture, shared);
}

static void shared_confirmed_file_deletion_scenario(bool nonempty) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    u32 preferred = 99u;
    fixture_init(&fixture, nonempty ? "identity_shared_deleted_nonempty"
                                   : "identity_shared_deleted_empty");
    ASSERT_TRUE(fixture_write(&fixture, nonempty ? k_valid_two : k_header));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    ASSERT_EQ(core_app_identity_shared_count(shared), nonempty ? 2u : 0u);
    ASSERT_EQ(remove(fixture.path), 0);
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED,
                   CORE_APP_IDENTITY_SHARED_STAGE_READ, false);
    ASSERT_EQ(core_app_identity_shared_count(shared), nonempty ? 2u : 0u);
    if (nonempty) assert_two_records(shared);
    outcome = core_app_identity_shared_resolve(shared, k_key_c, 2u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED,
                   CORE_APP_IDENTITY_SHARED_STAGE_READ, false);
    ASSERT_EQ(preferred, 99u);
    ASSERT_EQ(core_app_identity_shared_count(shared), nonempty ? 2u : 0u);
    if (nonempty) assert_two_records(shared);
    ASSERT_TRUE(fixture_file_missing(&fixture));
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_header_only_deletion_fails_without_recreation) {
    shared_confirmed_file_deletion_scenario(false);
}

TEST(shared_identity_nonempty_deletion_fails_without_recreation) {
    shared_confirmed_file_deletion_scenario(true);
}

TEST(shared_identity_busy_open_returns_busy_without_snapshot) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    BreakKeyringLock external;
    int fd;
    fixture_init(&fixture, "identity_shared_busy");
    ASSERT_TRUE(fixture_write(&fixture, k_valid_two));
    fd = SHARED_TEST_OPEN(fixture.lock_path, SHARED_TEST_OPEN_FLAGS, SHARED_TEST_OPEN_MODE);
    ASSERT_TRUE(fd >= 0);
    memset(&external, 0, sizeof(external));
    ASSERT_TRUE(break_keyring_lock_acquire(&external, fd));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_TRUE(shared == NULL);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_BUSY, CORE_APP_IDENTITY_SHARED_STAGE_LOCK,
                   false);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_two));
    ASSERT_TRUE(break_keyring_lock_release(&external));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    assert_two_records(shared);
    ASSERT_TRUE(fixture_write(&fixture, k_valid_three));
    ASSERT_TRUE(break_keyring_lock_acquire(&external, fd));
    core_app_identity_shared_fault_for_test(shared, 1u << 2);
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_BUSY, CORE_APP_IDENTITY_SHARED_STAGE_LOCK,
                   false);
    assert_two_records(shared);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_three));
    core_app_identity_shared_fault_for_test(shared, 0u);
    ASSERT_TRUE(break_keyring_lock_release(&external));
    ASSERT_EQ(SHARED_TEST_CLOSE(fd), 0);
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_read_fault_preserves_last_good_snapshot) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    fixture_init(&fixture, "identity_shared_read_fault");
    ASSERT_TRUE(fixture_write(&fixture, k_valid_two));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    assert_two_records(shared);
    ASSERT_TRUE(fixture_write(&fixture, k_valid_three));
    core_app_identity_shared_fault_for_test(shared, 1u << 2);
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_READ,
                   false);
    assert_two_records(shared);
    core_app_identity_shared_fault_for_test(shared, 0u);
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                   true);
    ASSERT_EQ(core_app_identity_shared_count(shared), 3u);
    assert_lookup(shared, k_key_c, 2u);
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_unlock_and_close_faults_preserve_last_good_snapshot) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    fixture_init(&fixture, "identity_shared_cleanup_faults");
    ASSERT_TRUE(fixture_write(&fixture, k_valid_two));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    assert_two_records(shared);
    ASSERT_TRUE(fixture_write(&fixture, k_valid_three));
    core_app_identity_shared_fault_for_test(shared, 1u << 7);
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED,
                   CORE_APP_IDENTITY_SHARED_STAGE_UNLOCK, false);
    assert_two_records(shared);
    core_app_identity_shared_fault_for_test(shared, 1u << 8);
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_CLOSE,
                   false);
    assert_two_records(shared);
    core_app_identity_shared_fault_for_test(shared, 0u);
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                   true);
    ASSERT_EQ(core_app_identity_shared_count(shared), 3u);
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_enforces_the_fixed_identity_capacity) {
    enum { k_capacity_document_size = 39u + 1025u * 19u + 1u };
    char document[k_capacity_document_size];
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    usize size = 0u;
    int written = snprintf(document, sizeof(document), "%s", k_header);
    ASSERT_EQ(written, 39);
    size = (usize)written;
    for (u32 i = 1u; i <= 1025u; ++i) {
        written = snprintf(document + size, sizeof(document) - size, "%016llx 1\n",
                           (unsigned long long)i);
        ASSERT_EQ(written, 19);
        size += (usize)written;
        if (i == 1024u) {
            fixture_init(&fixture, "identity_shared_capacity");
            ASSERT_TRUE(fixture_write_bytes(&fixture, document, size));
            shared = fixture_create(&fixture, &outcome);
            ASSERT_NOT_NULL(shared);
            assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK,
                           CORE_APP_IDENTITY_SHARED_STAGE_NONE, false);
            ASSERT_EQ(core_app_identity_shared_count(shared), 1024u);
            fixture_cleanup(&fixture, shared);
        }
    }
    ASSERT_TRUE(fixture_write_bytes(&fixture, document, size));
    assert_parse_rejected(document, size);
    assert_create_parse_failure(&fixture, CORE_APP_IDENTITY_SHARED_OVERLOAD);
    fixture_cleanup(&fixture, NULL);
}

TEST(shared_identity_resolve_persists_new_identity) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    u32 preferred = 99u;
    fixture_init(&fixture, "identity_shared_resolve_persist");
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    outcome = core_app_identity_shared_resolve(shared, k_key_a, 1u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE, true);
    ASSERT_EQ(preferred, 1u);
    ASSERT_EQ(core_app_identity_shared_count(shared), 1u);
    assert_lookup(shared, k_key_a, 1u);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_one));
    core_app_identity_shared_destroy(shared);
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    ASSERT_EQ(core_app_identity_shared_count(shared), 1u);
    assert_lookup(shared, k_key_a, 1u);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_one));
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_resolve_adopts_first_committed_preference) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *first;
    CoreAppIdentityShared *second;
    u32 preferred = 99u;
    fixture_init(&fixture, "identity_shared_resolve_first_preference");
    first = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(first);
    second = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(second);
    outcome = core_app_identity_shared_resolve(first, k_key_a, 1u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE, true);
    ASSERT_EQ(preferred, 1u);
    preferred = 99u;
    outcome = core_app_identity_shared_resolve(second, k_key_a, 0u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE, false);
    ASSERT_EQ(preferred, 1u);
    ASSERT_EQ(core_app_identity_shared_count(second), 1u);
    assert_lookup(second, k_key_a, 1u);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_one));
    core_app_identity_shared_destroy(first);
    fixture_cleanup(&fixture, second);
}

TEST(shared_identity_resolve_allows_same_slot_for_different_identities) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    u32 preferred = 99u;
    fixture_init(&fixture, "identity_shared_resolve_shared_slot");
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    outcome = core_app_identity_shared_resolve(shared, k_key_a, 1u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE, true);
    ASSERT_EQ(preferred, 1u);
    preferred = 99u;
    outcome = core_app_identity_shared_resolve(shared, k_key_b, 1u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE, true);
    ASSERT_EQ(preferred, 1u);
    assert_two_records(shared);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_two));
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_resolve_rejects_zero_identity_and_bad_candidate) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    u32 preferred = 99u;
    fixture_init(&fixture, "identity_shared_resolve_invalid");
    ASSERT_TRUE(fixture_write(&fixture, k_valid_one));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    outcome = core_app_identity_shared_resolve(shared, k_zero_key, 0u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_WRITE,
                   false);
    ASSERT_EQ(preferred, 99u);
    outcome = core_app_identity_shared_resolve(shared, k_key_b, 8u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_WRITE,
                   false);
    ASSERT_EQ(preferred, 99u);
    ASSERT_EQ(core_app_identity_shared_count(shared), 1u);
    assert_lookup(shared, k_key_a, 1u);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_one));
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_resolve_full_returns_overload_without_writing) {
    enum { k_full_document_size = 39u + 1024u * 19u, k_full_document_capacity = k_full_document_size + 1u };
    char document[k_full_document_capacity];
    char actual[k_full_document_capacity];
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    usize size = 0u;
    usize actual_size = 0u;
    u32 preferred = 99u;
    int written = snprintf(document, sizeof(document), "%s", k_header);
    ASSERT_EQ(written, 39);
    size = (usize)written;
    for (u32 i = 1u; i <= 1024u; ++i) {
        written = snprintf(document + size, sizeof(document) - size, "%016llx 1\n",
                           (unsigned long long)i);
        ASSERT_EQ(written, 19);
        size += (usize)written;
    }
    ASSERT_EQ(size, (usize)k_full_document_size);
    fixture_init(&fixture, "identity_shared_resolve_full");
    ASSERT_TRUE(fixture_write_bytes(&fixture, document, size));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    ASSERT_EQ(core_app_identity_shared_count(shared), 1024u);
#if defined(SHARED_TEST_HAVE_CRYPTO)
    u8 before_hash[BREAK_CRYPTO_SHA256_SIZE];
    u8 after_hash[BREAK_CRYPTO_SHA256_SIZE];
    ASSERT_TRUE(break_crypto_sha256(document, size, before_hash));
#endif
    outcome = core_app_identity_shared_resolve(shared, k_key_c, 2u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OVERLOAD, CORE_APP_IDENTITY_SHARED_STAGE_WRITE,
                   false);
    ASSERT_EQ(preferred, 99u);
    ASSERT_EQ(core_app_identity_shared_count(shared), 1024u);
    ASSERT_TRUE(fixture_read_bytes(&fixture, actual, sizeof(actual), &actual_size));
    ASSERT_EQ(actual_size, size);
    ASSERT_TRUE(memcmp(actual, document, size) == 0);
#if defined(SHARED_TEST_HAVE_CRYPTO)
    ASSERT_TRUE(break_crypto_sha256(actual, actual_size, after_hash));
    ASSERT_TRUE(memcmp(before_hash, after_hash, sizeof(before_hash)) == 0);
#endif
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_resolve_precommit_faults_keep_target_and_snapshot) {
    static const u32 faults[] = {1u << 3, 1u << 4, 1u << 5};
    static const CoreAppIdentitySharedStage stages[] = {
        CORE_APP_IDENTITY_SHARED_STAGE_OPEN,
        CORE_APP_IDENTITY_SHARED_STAGE_WRITE,
        CORE_APP_IDENTITY_SHARED_STAGE_COMMIT
    };
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    fixture_init(&fixture, "identity_shared_resolve_precommit_faults");
    ASSERT_TRUE(fixture_write(&fixture, k_valid_two));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    for (usize i = 0u; i < sizeof(faults) / sizeof(faults[0]); ++i) {
        u32 preferred = 99u;
        u32 missing = 77u;
        core_app_identity_shared_fault_for_test(shared, faults[i]);
        outcome = core_app_identity_shared_resolve(shared, k_key_c, 2u, &preferred);
        assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED, stages[i], false);
        ASSERT_EQ(preferred, 99u);
        assert_two_records(shared);
        ASSERT_FALSE(core_app_identity_shared_lookup(shared, k_key_c, &missing));
        ASSERT_EQ(missing, 77u);
        ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_two));
        core_app_identity_shared_fault_for_test(shared, 0u);
    }
    {
        u32 preferred = 99u;
        outcome = core_app_identity_shared_resolve(shared, k_key_c, 2u, &preferred);
        assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                       true);
        ASSERT_EQ(preferred, 2u);
        ASSERT_EQ(core_app_identity_shared_count(shared), 3u);
        ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_three));
    }
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_resolve_durability_unknown_exposes_value_and_changed) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    u32 preferred = 99u;
    fixture_init(&fixture, "identity_shared_resolve_durability_unknown");
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    core_app_identity_shared_fault_for_test(shared, 1u << 6);
    outcome = core_app_identity_shared_resolve(shared, k_key_a, 1u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN,
                   CORE_APP_IDENTITY_SHARED_STAGE_COMMIT, true);
    ASSERT_EQ(preferred, 1u);
    ASSERT_EQ(core_app_identity_shared_count(shared), 1u);
    assert_lookup(shared, k_key_a, 1u);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_one));
    core_app_identity_shared_fault_for_test(shared, 0u);
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_resolve_unlock_failure_requires_refresh) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    u32 preferred = 99u;
    fixture_init(&fixture, "identity_shared_resolve_unlock_fault");
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    core_app_identity_shared_fault_for_test(shared, 1u << 7);
    outcome = core_app_identity_shared_resolve(shared, k_key_a, 1u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED,
                   CORE_APP_IDENTITY_SHARED_STAGE_UNLOCK, true);
    ASSERT_EQ(preferred, 99u);
    ASSERT_EQ(core_app_identity_shared_count(shared), 1u);
    assert_lookup(shared, k_key_a, 1u);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_one));
    core_app_identity_shared_fault_for_test(shared, 0u);
    ASSERT_TRUE(fixture_write(&fixture, k_valid_two));
    preferred = 99u;
    outcome = core_app_identity_shared_resolve(shared, k_key_c, 2u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE, true);
    ASSERT_EQ(preferred, 2u);
    ASSERT_EQ(core_app_identity_shared_count(shared), 3u);
    assert_lookup(shared, k_key_a, 1u);
    assert_lookup(shared, k_key_b, 1u);
    assert_lookup(shared, k_key_c, 2u);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_three));
    fixture_cleanup(&fixture, shared);
}

TEST(shared_identity_resolve_close_failure_requires_refresh) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    u32 preferred = 99u;
    fixture_init(&fixture, "identity_shared_resolve_close_fault");
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    core_app_identity_shared_fault_for_test(shared, 1u << 8);
    outcome = core_app_identity_shared_resolve(shared, k_key_a, 1u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_CLOSE,
                   true);
    ASSERT_EQ(preferred, 99u);
    ASSERT_EQ(core_app_identity_shared_count(shared), 1u);
    assert_lookup(shared, k_key_a, 1u);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_one));
    core_app_identity_shared_fault_for_test(shared, 0u);
    preferred = 99u;
    outcome = core_app_identity_shared_resolve(shared, k_key_a, 0u, &preferred);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE, false);
    ASSERT_EQ(preferred, 1u);
    ASSERT_TRUE(fixture_file_equals(&fixture, k_valid_one));
    fixture_cleanup(&fixture, shared);
}

#if !defined(_WIN32)
static void shared_nonregular_sidecar_rejection_scenario(bool use_symlink) {
    static const char target_text[] = "stable sidecar target\n";
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome create_outcome;
    CoreAppIdentitySharedOutcome refresh_outcome;
    CoreAppIdentitySharedOutcome resolve_outcome;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    char target[320];
    u32 preferred = 99u;
    u32 actual_a = 99u;
    u32 actual_b = 99u;
    bool create_accepted;
    bool create_data_unchanged;
    bool create_target_unchanged;
    bool operation_data_unchanged;
    bool operation_target_unchanged;
    bool state_preserved;

    fixture_init(&fixture, use_symlink ? "identity_shared_symlink_lock_create"
                                      : "identity_shared_directory_lock_create");
    ASSERT_TRUE(fixture_write(&fixture, k_valid_two));
    (void)snprintf(target, sizeof(target), "%s.target", fixture.path);
    (void)remove(target);
    if (use_symlink) {
        ASSERT_TRUE(shared_path_write(target, target_text));
        ASSERT_EQ(symlink(target, fixture.lock_path), 0);
    } else {
        ASSERT_EQ(mkdir(fixture.lock_path, 0700), 0);
    }
    shared = fixture_create(&fixture, &outcome);
    create_outcome = outcome;
    create_accepted = shared != NULL;
    create_data_unchanged = fixture_file_equals(&fixture, k_valid_two);
    create_target_unchanged = !use_symlink || shared_path_equals(target, target_text);
    fixture_cleanup(&fixture, shared);
    if (use_symlink) ASSERT_EQ(remove(target), 0);

    fixture_init(&fixture, use_symlink ? "identity_shared_symlink_lock_operations"
                                      : "identity_shared_directory_lock_operations");
    ASSERT_TRUE(fixture_write(&fixture, k_valid_two));
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    ASSERT_EQ(remove(fixture.lock_path), 0);
    (void)snprintf(target, sizeof(target), "%s.target", fixture.path);
    (void)remove(target);
    if (use_symlink) {
        ASSERT_TRUE(shared_path_write(target, target_text));
        ASSERT_EQ(symlink(target, fixture.lock_path), 0);
    } else {
        ASSERT_EQ(mkdir(fixture.lock_path, 0700), 0);
    }
    refresh_outcome = core_app_identity_shared_refresh(shared);
    resolve_outcome = core_app_identity_shared_resolve(shared, k_key_c, 2u, &preferred);
    operation_data_unchanged = fixture_file_equals(&fixture, k_valid_two);
    operation_target_unchanged = !use_symlink || shared_path_equals(target, target_text);
    state_preserved = core_app_identity_shared_count(shared) == 2u &&
                      core_app_identity_shared_lookup(shared, k_key_a, &actual_a) &&
                      core_app_identity_shared_lookup(shared, k_key_b, &actual_b) &&
                      actual_a == 1u && actual_b == 1u;
    fixture_cleanup(&fixture, shared);
    if (use_symlink) ASSERT_EQ(remove(target), 0);

    ASSERT_FALSE(create_accepted);
    assert_outcome(create_outcome, CORE_APP_IDENTITY_SHARED_FAILED,
                   CORE_APP_IDENTITY_SHARED_STAGE_OPEN, false);
    ASSERT_TRUE(create_data_unchanged);
    ASSERT_TRUE(create_target_unchanged);
    assert_outcome(refresh_outcome, CORE_APP_IDENTITY_SHARED_FAILED,
                   CORE_APP_IDENTITY_SHARED_STAGE_OPEN, false);
    assert_outcome(resolve_outcome, CORE_APP_IDENTITY_SHARED_FAILED,
                   CORE_APP_IDENTITY_SHARED_STAGE_OPEN, false);
    ASSERT_EQ(preferred, 99u);
    ASSERT_TRUE(operation_data_unchanged);
    ASSERT_TRUE(operation_target_unchanged);
    ASSERT_TRUE(state_preserved);
}

TEST(shared_identity_symlink_sidecar_fails_open_before_data_access) {
    shared_nonregular_sidecar_rejection_scenario(true);
}

TEST(shared_identity_directory_sidecar_fails_open_before_data_access) {
    shared_nonregular_sidecar_rejection_scenario(false);
}

static bool shared_fifo_data_scenario(void) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared = NULL;
    pid_t pid = -1;
    pid_t wait_result;
    int status = 0;
    bool waited = false;
    bool ok = false;
    fixture_init(&fixture, "identity_shared_fifo_data");
    SHARED_FORK_CHECK(fixture_write(&fixture, k_valid_two));
    shared = fixture_create(&fixture, &outcome);
    SHARED_FORK_CHECK(shared != NULL);
    SHARED_FORK_CHECK(remove(fixture.path) == 0);
    SHARED_FORK_CHECK(mkfifo(fixture.path, 0600) == 0);
    pid = fork();
    if (pid == 0) {
        u32 preferred = 99u;
        u32 actual = 99u;
        CoreAppIdentitySharedOutcome refresh_outcome = core_app_identity_shared_refresh(shared);
        CoreAppIdentitySharedOutcome resolve_outcome =
            core_app_identity_shared_resolve(shared, k_key_c, 2u, &preferred);
        bool child_ok = refresh_outcome.result == CORE_APP_IDENTITY_SHARED_FAILED &&
                        refresh_outcome.stage == CORE_APP_IDENTITY_SHARED_STAGE_READ &&
                        !refresh_outcome.changed &&
                        resolve_outcome.result == CORE_APP_IDENTITY_SHARED_FAILED &&
                        resolve_outcome.stage == CORE_APP_IDENTITY_SHARED_STAGE_READ &&
                        !resolve_outcome.changed && preferred == 99u &&
                        core_app_identity_shared_count(shared) == 2u &&
                        core_app_identity_shared_lookup(shared, k_key_a, &actual) && actual == 1u;
        _exit(child_ok ? 0 : 5);
    }
    SHARED_FORK_CHECK(pid > 0);
    wait_result = test_waitpid_deadline(pid, &status, 3000u);
    waited = true;
    SHARED_FORK_CHECK(wait_result == pid);
    SHARED_FORK_CHECK(WIFEXITED(status));
    SHARED_FORK_CHECK(WEXITSTATUS(status) == 0);
    ok = true;
cleanup:
    if (pid > 0 && !waited) (void)test_waitpid_deadline(pid, &status, 0u);
    fixture_cleanup(&fixture, shared);
    return ok;
}

TEST(shared_identity_fifo_data_path_fails_without_blocking) {
    ASSERT_TRUE(shared_fifo_data_scenario());
}

TEST(shared_identity_resolve_fork_merges_stale_snapshots) {
    ASSERT_TRUE(shared_fork_resolve_scenario(false));
}

TEST(shared_identity_resolve_fork_adopts_first_commit) {
    ASSERT_TRUE(shared_fork_resolve_scenario(true));
}
#endif

TEST_MAIN_BEGIN()
    RUN_TEST(shared_identity_first_open_remains_creatable_until_first_commit);
    RUN_TEST(shared_identity_loads_sorted_records_and_allows_duplicate_slots);
    RUN_TEST(shared_identity_rejects_duplicate_identity_and_noncanonical_order);
    RUN_TEST(shared_identity_rejects_zero_identity_bad_slot_and_bad_lines);
    RUN_TEST(shared_identity_refresh_adds_only_new_records);
    RUN_TEST(shared_identity_refresh_rejects_changed_or_removed_records);
    RUN_TEST(shared_identity_refresh_valid_prefix_malformed_tail_preserves_snapshot);
    RUN_TEST(shared_identity_header_only_deletion_fails_without_recreation);
    RUN_TEST(shared_identity_nonempty_deletion_fails_without_recreation);
    RUN_TEST(shared_identity_busy_open_returns_busy_without_snapshot);
    RUN_TEST(shared_identity_read_fault_preserves_last_good_snapshot);
    RUN_TEST(shared_identity_unlock_and_close_faults_preserve_last_good_snapshot);
    RUN_TEST(shared_identity_enforces_the_fixed_identity_capacity);
    RUN_TEST(shared_identity_resolve_persists_new_identity);
    RUN_TEST(shared_identity_resolve_adopts_first_committed_preference);
    RUN_TEST(shared_identity_resolve_allows_same_slot_for_different_identities);
    RUN_TEST(shared_identity_resolve_rejects_zero_identity_and_bad_candidate);
    RUN_TEST(shared_identity_resolve_full_returns_overload_without_writing);
    RUN_TEST(shared_identity_resolve_precommit_faults_keep_target_and_snapshot);
    RUN_TEST(shared_identity_resolve_durability_unknown_exposes_value_and_changed);
    RUN_TEST(shared_identity_resolve_unlock_failure_requires_refresh);
    RUN_TEST(shared_identity_resolve_close_failure_requires_refresh);
#if !defined(_WIN32)
    RUN_TEST(shared_identity_symlink_sidecar_fails_open_before_data_access);
    RUN_TEST(shared_identity_directory_sidecar_fails_open_before_data_access);
    RUN_TEST(shared_identity_resolve_fork_merges_stale_snapshots);
    RUN_TEST(shared_identity_resolve_fork_adopts_first_commit);
    RUN_TEST(shared_identity_fifo_data_path_fails_without_blocking);
#endif
TEST_MAIN_END()
