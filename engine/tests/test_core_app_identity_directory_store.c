#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1
#endif

#include "test_framework.h"

#include "../apps/core_app/core_app_identity_directory_store.h"

#include <network/break_identity_directory_wire.h>
#include <platform/platform_fs.h>

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define STORE_TEST_MAX_TEXT 32768u

static const char k_store_header[] = "# core_app remote identity directory 1\n";
static const u8 k_key_a[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', 'a'};
static const u8 k_key_b[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', 'b'};

#if defined(CORE_APP_IDENTITY_DIRECTORY_STORE_TEST_WRAP_FS)
static u32 g_file_fsync_failures;
static u32 g_dir_fsync_failures;
static u32 g_rename_failures;
static u32 g_file_fsync_injected;
static u32 g_dir_fsync_injected;
static u32 g_rename_injected;
static u32 g_rename_calls;

int __real_fsync(int fd);
int __real_rename(const char *old_path, const char *new_path);

int __wrap_fsync(int fd) {
    struct stat status;
    if (fstat(fd, &status) != 0) return __real_fsync(fd);
    if (S_ISREG(status.st_mode) && g_file_fsync_failures > 0u) {
        --g_file_fsync_failures;
        ++g_file_fsync_injected;
        errno = EIO;
        return -1;
    }
    if (S_ISDIR(status.st_mode) && g_dir_fsync_failures > 0u) {
        --g_dir_fsync_failures;
        ++g_dir_fsync_injected;
        errno = EIO;
        return -1;
    }
    return __real_fsync(fd);
}

int __wrap_rename(const char *old_path, const char *new_path) {
    ++g_rename_calls;
    if (g_rename_failures > 0u) {
        --g_rename_failures;
        ++g_rename_injected;
        errno = EIO;
        return -1;
    }
    return __real_rename(old_path, new_path);
}

static void reset_store_pal_faults(void) {
    g_file_fsync_failures = 0u;
    g_dir_fsync_failures = 0u;
    g_rename_failures = 0u;
    g_file_fsync_injected = 0u;
    g_dir_fsync_injected = 0u;
    g_rename_injected = 0u;
    g_rename_calls = 0u;
}
#endif

typedef struct StoreFixture {
    char path[256];
    char lock_path[300];
} StoreFixture;

static void store_fixture_init(StoreFixture *fixture, const char *name) {
    (void)test_tmp(fixture->path, sizeof(fixture->path), name);
    int written = snprintf(fixture->lock_path, sizeof(fixture->lock_path),
                           "%s.lock", fixture->path);
    if (written <= 0 || (usize)written >= sizeof(fixture->lock_path)) abort();
    (void)remove(fixture->path);
    (void)remove(fixture->lock_path);
}

static bool store_fixture_no_temporary(const StoreFixture *fixture) {
    char pattern[320];
    glob_t matches;
    int result;
    memset(&matches, 0, sizeof(matches));
    int written = snprintf(pattern, sizeof(pattern), "%s.tmp*", fixture->path);
    if (written <= 0 || (usize)written >= sizeof(pattern)) return false;
    result = glob(pattern, 0, NULL, &matches);
    if (result == GLOB_NOMATCH) return true;
    if (result != 0) return false;
    for (usize i = 0u; i < matches.gl_pathc; ++i) {
        fprintf(stderr, "unexpected temporary file: %s\n", matches.gl_pathv[i]);
    }
    globfree(&matches);
    return false;
}

static void store_fixture_cleanup(StoreFixture *fixture) {
    ASSERT_TRUE(store_fixture_no_temporary(fixture));
    (void)remove(fixture->path);
    (void)remove(fixture->lock_path);
}

static bool store_test_random(void *user, u8 *out, usize size) {
    (void)user;
    for (usize i = 0; i < size; ++i) out[i] = (u8)(i + 1u);
    return true;
}

static bool store_test_random_failure(void *user, u8 *out, usize size) {
    (void)user;
    (void)out;
    (void)size;
    return false;
}

static bool store_test_zero_random(void *user, u8 *out, usize size) {
    (void)user;
    memset(out, 0, size);
    return true;
}

static CoreAppIdentityDirectoryStore *create_store(
    StoreFixture *fixture, bool initialize,
    CoreAppIdentityDirectoryStoreOutcome *outcome) {
    CoreAppIdentityDirectoryStoreConfig config = {0};
    config.path = fixture->path;
    config.initialize = initialize;
    config.random = store_test_random;
    return core_app_identity_directory_store_create(&config, outcome);
}

static CoreAppIdentityDirectoryStore *create_initialized_store(
    StoreFixture *fixture, CoreAppIdentityDirectoryStoreOutcome *outcome) {
    return create_store(fixture, true, outcome);
}

static CoreAppIdentityDirectoryStore *create_existing_store(
    StoreFixture *fixture, CoreAppIdentityDirectoryStoreOutcome *outcome) {
    return create_store(fixture, false, outcome);
}

static bool store_write_bytes(const char *path, const void *data, usize size) {
    const u8 *bytes = (const u8 *)data;
    usize offset = 0u;
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    while (offset < size) {
        ssize_t written = write(fd, bytes + offset, size - offset);
        if (written > 0) {
            offset += (usize)written;
        } else if (written < 0 && errno == EINTR) {
            continue;
        } else {
            (void)close(fd);
            return false;
        }
    }
    if (fchmod(fd, 0600) != 0) {
        (void)close(fd);
        return false;
    }
    return close(fd) == 0;
}

static bool store_write_text(const char *path, const char *text) {
    return store_write_bytes(path, text, strlen(text));
}

static bool store_read_bytes(const char *path, void *data, usize capacity, usize *size) {
    u8 *bytes = (u8 *)data;
    usize offset = 0u;
    int fd;
    if (!size || capacity == 0u) return false;
    *size = 0u;
    fd = open(path, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0) return false;
    while (offset < capacity) {
        ssize_t got = read(fd, bytes + offset, capacity - offset);
        if (got > 0) {
            offset += (usize)got;
        } else if (got == 0) {
            break;
        } else if (errno != EINTR) {
            (void)close(fd);
            return false;
        }
    }
    if (close(fd) != 0) return false;
    *size = offset;
    return true;
}

static bool store_path_exists(const char *path) {
    struct stat status;
    return lstat(path, &status) == 0;
}

static bool store_path_is_owner_only_regular(const char *path) {
    struct stat status;
    return lstat(path, &status) == 0 && S_ISREG(status.st_mode) &&
           (status.st_mode & 0777u) == 0600u;
}

static bool store_text_equals(const char *path, const char *expected, usize expected_size) {
    static char actual[STORE_TEST_MAX_TEXT + 1u];
    usize actual_size = 0u;
    return store_read_bytes(path, actual, sizeof(actual), &actual_size) &&
           actual_size == expected_size && memcmp(actual, expected, expected_size) == 0;
}

static void store_encode_hex(const u8 *bytes, usize size, char *out) {
    static const char hex[] = "0123456789abcdef";
    for (usize i = 0u; i < size; ++i) {
        out[i * 2u] = hex[bytes[i] >> 4];
        out[i * 2u + 1u] = hex[bytes[i] & 0x0fu];
    }
    out[size * 2u] = '\0';
}

static bool store_encode_fixture(const BreakIdentityDirectorySnapshot *snapshot,
                                 char *text, usize capacity, usize *text_size) {
    char epoch[33];
    char hash[65];
    usize offset = 0u;
    int written;
    if (!snapshot || snapshot->count > BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES) return false;
    store_encode_hex(snapshot->epoch.bytes, 16u, epoch);
    store_encode_hex(snapshot->hash.bytes, 32u, hash);
    written = snprintf(text, capacity, "%sepoch %s\nrevision %llu\nsha256 %s\n",
                       k_store_header, epoch, (unsigned long long)snapshot->revision, hash);
    if (written <= 0 || (usize)written >= capacity) return false;
    offset = (usize)written;
    for (u32 i = 0u; i < snapshot->count; ++i) {
        char key[17];
        store_encode_hex(snapshot->records[i].key_id, 8u, key);
        written = snprintf(text + offset, capacity - offset, "%s %u\n", key,
                           snapshot->records[i].preferred_slot);
        if (written <= 0 || (usize)written >= capacity - offset) return false;
        offset += (usize)written;
    }
    *text_size = offset;
    return true;
}

static bool store_write_snapshot_fixture(const StoreFixture *fixture,
                                         BreakIdentityDirectorySnapshot *snapshot,
                                         char *text, usize *text_size) {
    char epoch[33];
    char sidecar[256];
    int written;
    if (!break_identity_directory_compute_hash(
            &snapshot->epoch, snapshot->revision, snapshot->records, snapshot->count,
            &snapshot->hash)) {
        return false;
    }
    if (!store_encode_fixture(snapshot, text, STORE_TEST_MAX_TEXT + 1u, text_size)) return false;
    store_encode_hex(snapshot->epoch.bytes, 16u, epoch);
    written = snprintf(sidecar, sizeof(sidecar), "%sepoch %s\n", k_store_header, epoch);
    if (written <= 0 || (usize)written >= sizeof(sidecar)) return false;
    return store_write_bytes(fixture->path, text, *text_size) &&
           store_write_text(fixture->lock_path, sidecar);
}

static void store_init_snapshot(BreakIdentityDirectorySnapshot *snapshot) {
    memset(snapshot, 0, sizeof(*snapshot));
    for (u32 i = 0u; i < 16u; ++i) snapshot->epoch.bytes[i] = (u8)(i + 1u);
}

static void store_set_index_key(BreakIdentityDirectoryRecord *record, u32 index, u32 slot) {
    memset(record, 0, sizeof(*record));
    record->key_id[4] = (u8)(index >> 24);
    record->key_id[5] = (u8)(index >> 16);
    record->key_id[6] = (u8)(index >> 8);
    record->key_id[7] = (u8)index;
    record->preferred_slot = slot;
}

static void assert_outcome(CoreAppIdentityDirectoryStoreOutcome outcome,
                           CoreAppIdentityDirectoryStoreResult result,
                           CoreAppIdentityDirectoryStoreStage stage,
                           bool changed) {
    ASSERT_EQ(outcome.result, result);
    ASSERT_EQ(outcome.stage, stage);
    ASSERT_EQ(outcome.changed, changed);
}

TEST(initialization_is_explicit_and_owner_only) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    store_fixture_init(&fixture, "directory_initialize");

    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    assert_outcome(outcome, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_OPEN, false);
    ASSERT_FALSE(store_path_exists(fixture.path));
    ASSERT_FALSE(store_path_exists(fixture.lock_path));

    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    assert_outcome(outcome, CORE_APP_IDENTITY_DIRECTORY_STORE_OK,
                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE, true);
    ASSERT_TRUE(store_path_is_owner_only_regular(fixture.path));
    ASSERT_TRUE(store_path_is_owner_only_regular(fixture.lock_path));
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->count, 0u);
    for (u32 i = 0u; i < 16u; ++i) {
        ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->epoch.bytes[i], i + 1u);
    }
    ASSERT_FALSE(core_app_identity_directory_store_needs_recovery(store));
    {
        CoreAppIdentityDirectoryStore *duplicate = create_initialized_store(&fixture, &outcome);
        ASSERT_TRUE(duplicate == NULL);
        ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
        ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    }
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));

    store = create_existing_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    assert_outcome(outcome, CORE_APP_IDENTITY_DIRECTORY_STORE_OK,
                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE, false);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(partial_initialization_is_not_automatically_repaired) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    static const char partial[] = "partial-state-must-survive\n";
    store_fixture_init(&fixture, "directory_partial_data");

    ASSERT_TRUE(store_write_text(fixture.path, partial));
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    ASSERT_FALSE(store_path_exists(fixture.lock_path));
    ASSERT_TRUE(store_text_equals(fixture.path, partial, sizeof(partial) - 1u));
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_FALSE(store_path_exists(fixture.lock_path));
    ASSERT_TRUE(store_text_equals(fixture.path, partial, sizeof(partial) - 1u));
    store_fixture_cleanup(&fixture);

    store_fixture_init(&fixture, "directory_partial_lock");
    ASSERT_TRUE(store_write_text(fixture.lock_path, partial));
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    ASSERT_FALSE(store_path_exists(fixture.path));
    ASSERT_TRUE(store_text_equals(fixture.lock_path, partial, sizeof(partial) - 1u));
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_FALSE(store_path_exists(fixture.path));
    ASSERT_TRUE(store_text_equals(fixture.lock_path, partial, sizeof(partial) - 1u));
    store_fixture_cleanup(&fixture);
}

TEST(random_failure_and_zero_epoch_fail_closed) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreConfig config = {0};
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    store_fixture_init(&fixture, "directory_random_failure");
    config.path = fixture.path;
    config.initialize = true;
    config.random = store_test_random_failure;
    store = core_app_identity_directory_store_create(&config, &outcome);
    ASSERT_TRUE(store == NULL);
    assert_outcome(outcome, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RANDOM, false);
    ASSERT_FALSE(store_path_exists(fixture.path));
    ASSERT_TRUE(store_path_exists(fixture.lock_path));
    store_fixture_cleanup(&fixture);

    store_fixture_init(&fixture, "directory_zero_epoch");
    config.random = store_test_zero_random;
    store = core_app_identity_directory_store_create(&config, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RANDOM);
    ASSERT_FALSE(store_path_exists(fixture.path));
    store_fixture_cleanup(&fixture);
}

TEST(default_random_source_creates_nonzero_epoch) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreConfig config = {0};
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    bool nonzero = false;
    store_fixture_init(&fixture, "directory_default_random");
    config.path = fixture.path;
    config.initialize = true;
    store = core_app_identity_directory_store_create(&config, &outcome);
    ASSERT_NOT_NULL(store);
    for (u32 i = 0u; i < 16u; ++i) {
        if (core_app_identity_directory_store_snapshot(store)->epoch.bytes[i] != 0u) {
            nonzero = true;
        }
    }
    ASSERT_TRUE(nonzero);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(second_writer_is_busy) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *first;
    CoreAppIdentityDirectoryStore *second;
    store_fixture_init(&fixture, "directory_second_writer");
    first = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(first);
    second = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(second == NULL);
    assert_outcome(outcome, CORE_APP_IDENTITY_DIRECTORY_STORE_BUSY,
                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_LOCK, false);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(first));
    second = create_existing_store(&fixture, &outcome);
    ASSERT_NOT_NULL(second);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(second));
    store_fixture_cleanup(&fixture);
}

TEST(resolve_is_first_commit_wins_and_persistent) {
    StoreFixture fixture;
    store_fixture_init(&fixture, "directory_first_commit");
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    BreakIdentityDirectoryRecord record;
    const u8 *key = (const u8 *)"device0a";
    outcome = core_app_identity_directory_store_resolve(store, key, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(record.preferred_slot, 3u);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    outcome = core_app_identity_directory_store_resolve(store, key, 7u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(record.preferred_slot, 3u);
    ASSERT_EQ(outcome.changed, false);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store = create_existing_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    outcome = core_app_identity_directory_store_resolve(store, key, 6u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(record.preferred_slot, 3u);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(resolve_rejects_invalid_request_without_writing) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    static const u8 zero_key[8] = {0};
    static char before[STORE_TEST_MAX_TEXT + 1u];
    usize before_size = 0u;
    store_fixture_init(&fixture, "directory_invalid_request");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(store_read_bytes(fixture.path, before, sizeof(before), &before_size));
    outcome = core_app_identity_directory_store_resolve(store, zero_key, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 8u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 3u, NULL);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    ASSERT_TRUE(store_text_equals(fixture.path, before, before_size));
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(strict_data_format_rejects_noncanonical_and_invalid_snapshots) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectorySnapshot snapshot;
    static char text[STORE_TEST_MAX_TEXT + 1u];
    usize text_size = 0u;
    store_init_snapshot(&snapshot);
    snapshot.count = 2u;
    snapshot.revision = 2u;
    memcpy(snapshot.records[0].key_id, k_key_b, 8u);
    snapshot.records[0].preferred_slot = 2u;
    memcpy(snapshot.records[1].key_id, k_key_a, 8u);
    snapshot.records[1].preferred_slot = 3u;

    store_fixture_init(&fixture, "directory_unsorted");
    ASSERT_TRUE(store_write_snapshot_fixture(&fixture, &snapshot, text, &text_size));
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    assert_outcome(outcome, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
                   CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE, false);
    ASSERT_TRUE(store_text_equals(fixture.path, text, text_size));
    store_fixture_cleanup(&fixture);

    memcpy(snapshot.records[1].key_id, k_key_b, 8u);
    store_fixture_init(&fixture, "directory_duplicate");
    ASSERT_TRUE(store_write_snapshot_fixture(&fixture, &snapshot, text, &text_size));
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE);
    store_fixture_cleanup(&fixture);

    store_init_snapshot(&snapshot);
    snapshot.count = 1u;
    snapshot.revision = 2u;
    memcpy(snapshot.records[0].key_id, k_key_a, 8u);
    snapshot.records[0].preferred_slot = 3u;
    store_fixture_init(&fixture, "directory_bad_revision");
    ASSERT_TRUE(store_write_snapshot_fixture(&fixture, &snapshot, text, &text_size));
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE);
    store_fixture_cleanup(&fixture);

    snapshot.revision = 1u;
    store_fixture_init(&fixture, "directory_bad_hash");
    ASSERT_TRUE(store_write_snapshot_fixture(&fixture, &snapshot, text, &text_size));
    {
        char *hash = strstr(text, "sha256 ");
        ASSERT_NOT_NULL(hash);
        hash[7] = hash[7] == '0' ? '1' : '0';
        ASSERT_TRUE(store_write_bytes(fixture.path, text, text_size));
    }
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE);
    store_fixture_cleanup(&fixture);

    store_fixture_init(&fixture, "directory_noncanonical_revision");
    ASSERT_TRUE(store_write_snapshot_fixture(&fixture, &snapshot, text, &text_size));
    {
        char *revision = strstr(text, "revision 1\n");
        ASSERT_NOT_NULL(revision);
        memmove(revision + 11, revision + 10,
                text_size - (usize)(revision - text) - 9u);
        revision[9] = '0';
        revision[10] = '1';
        ASSERT_TRUE(store_write_bytes(fixture.path, text, text_size + 1u));
    }
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE);
    store_fixture_cleanup(&fixture);
}

TEST(uppercase_trailing_bytes_and_oversize_data_are_rejected) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectorySnapshot snapshot;
    static char text[STORE_TEST_MAX_TEXT + 2u];
    usize text_size = 0u;
    store_init_snapshot(&snapshot);
    store_fixture_init(&fixture, "directory_uppercase");
    ASSERT_TRUE(store_write_snapshot_fixture(&fixture, &snapshot, text, &text_size));
    {
        char *epoch = strstr(text, "epoch ");
        bool changed = false;
        ASSERT_NOT_NULL(epoch);
        for (u32 i = 0u; i < 32u; ++i) {
            if (epoch[6u + i] >= 'a' && epoch[6u + i] <= 'f') {
                epoch[6u + i] = (char)(epoch[6u + i] - 'a' + 'A');
                changed = true;
                break;
            }
        }
        ASSERT_TRUE(changed);
    }
    ASSERT_TRUE(store_write_bytes(fixture.path, text, text_size));
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE);
    store_fixture_cleanup(&fixture);

    store_fixture_init(&fixture, "directory_trailing");
    ASSERT_TRUE(store_write_snapshot_fixture(&fixture, &snapshot, text, &text_size));
    text[text_size] = '\n';
    ASSERT_TRUE(store_write_bytes(fixture.path, text, text_size + 1u));
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE);
    store_fixture_cleanup(&fixture);

    store_fixture_init(&fixture, "directory_oversize");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    memset(text, 'x', sizeof(text));
    ASSERT_TRUE(store_write_bytes(fixture.path, text, STORE_TEST_MAX_TEXT + 1u));
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE);
    ASSERT_EQ(store_path_exists(fixture.path), true);
    store_fixture_cleanup(&fixture);
}

TEST(missing_corrupt_or_deleted_data_is_not_recreated) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    static char corrupt[] = "# core_app remote identity directory 1\ncorrupt\n";
    store_fixture_init(&fixture, "directory_missing_data");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    ASSERT_EQ(remove(fixture.path), 0);
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    ASSERT_FALSE(store_path_exists(fixture.path));
    store_fixture_cleanup(&fixture);

    store_fixture_init(&fixture, "directory_corrupt_data");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    ASSERT_TRUE(store_write_text(fixture.path, corrupt));
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE);
    ASSERT_TRUE(store_text_equals(fixture.path, corrupt, sizeof(corrupt) - 1u));
    store_fixture_cleanup(&fixture);

    store_fixture_init(&fixture, "directory_live_deleted_data");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_EQ(remove(fixture.path), 0);
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    ASSERT_FALSE(store_path_exists(fixture.path));
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(existing_resolve_rejects_live_data_deletion) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    BreakIdentityDirectorySnapshot confirmed;
    store_fixture_init(&fixture, "directory_existing_deleted_data");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    confirmed = *core_app_identity_directory_store_snapshot(store);
    ASSERT_EQ(remove(fixture.path), 0);

    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 7u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_READ);
    ASSERT_EQ(outcome.changed, false);
    ASSERT_TRUE(memcmp(core_app_identity_directory_store_snapshot(store), &confirmed,
                       sizeof(confirmed)) == 0);
    ASSERT_FALSE(core_app_identity_directory_store_needs_recovery(store));
    ASSERT_FALSE(store_path_exists(fixture.path));
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(existing_resolve_rejects_replaced_sidecar) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    BreakIdentityDirectorySnapshot confirmed;
    static char before[STORE_TEST_MAX_TEXT + 1u];
    usize before_size = 0u;
    char replacement[320];
    store_fixture_init(&fixture, "directory_existing_replaced_sidecar");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    confirmed = *core_app_identity_directory_store_snapshot(store);
    ASSERT_TRUE(store_read_bytes(fixture.path, before, sizeof(before), &before_size));
    ASSERT_EQ(snprintf(replacement, sizeof(replacement), "%s.replace", fixture.lock_path) > 0, 1);
    (void)remove(replacement);
    ASSERT_TRUE(store_write_text(replacement,
                                 "# core_app remote identity directory 1\n"
                                 "epoch ffffffffffffffffffffffffffffffff\n"));
    ASSERT_EQ(rename(replacement, fixture.lock_path), 0);

    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 7u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_LOCK);
    ASSERT_EQ(outcome.changed, false);
    ASSERT_TRUE(memcmp(core_app_identity_directory_store_snapshot(store), &confirmed,
                       sizeof(confirmed)) == 0);
    ASSERT_FALSE(core_app_identity_directory_store_needs_recovery(store));
    ASSERT_TRUE(store_text_equals(fixture.path, before, before_size));
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(missing_replaced_and_symlinked_sidecar_are_rejected) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    static char before[STORE_TEST_MAX_TEXT + 1u];
    usize before_size = 0u;
    char replacement[320];

    store_fixture_init(&fixture, "directory_missing_sidecar");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    ASSERT_EQ(remove(fixture.lock_path), 0);
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    ASSERT_FALSE(store_path_exists(fixture.lock_path));
    store_fixture_cleanup(&fixture);

    store_fixture_init(&fixture, "directory_replaced_sidecar");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(store_read_bytes(fixture.path, before, sizeof(before), &before_size));
    ASSERT_EQ(snprintf(replacement, sizeof(replacement), "%s.replace", fixture.lock_path) > 0, 1);
    (void)remove(replacement);
    ASSERT_TRUE(store_write_text(replacement,
                                 "# core_app remote identity directory 1\n"
                                 "epoch ffffffffffffffffffffffffffffffff\n"));
    ASSERT_EQ(rename(replacement, fixture.lock_path), 0);
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    ASSERT_TRUE(store_text_equals(fixture.path, before, before_size));
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);

    store_fixture_init(&fixture, "directory_symlink_sidecar");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    ASSERT_EQ(snprintf(replacement, sizeof(replacement), "%s.real", fixture.lock_path) > 0, 1);
    (void)remove(replacement);
    ASSERT_EQ(rename(fixture.lock_path, replacement), 0);
    ASSERT_EQ(symlink(replacement, fixture.lock_path), 0);
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    ASSERT_EQ(remove(fixture.lock_path), 0);
    ASSERT_EQ(rename(replacement, fixture.lock_path), 0);
    store_fixture_cleanup(&fixture);
}

TEST(owner_only_modes_are_enforced_on_reopen) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    store_fixture_init(&fixture, "directory_sidecar_mode");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    ASSERT_EQ(chmod(fixture.lock_path, 0644), 0);
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    store_fixture_cleanup(&fixture);

    store_fixture_init(&fixture, "directory_data_mode");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    ASSERT_EQ(chmod(fixture.path, 0644), 0);
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED);
    ASSERT_EQ(chmod(fixture.path, 0600), 0);
    store_fixture_cleanup(&fixture);
}

TEST(capacity_1024_and_existing_identity_at_capacity) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    static BreakIdentityDirectorySnapshot snapshot;
    static char text[STORE_TEST_MAX_TEXT + 1u];
    static u8 new_key[8];
    usize text_size = 0u;
    store_init_snapshot(&snapshot);
    snapshot.count = BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES;
    snapshot.revision = BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES;
    for (u32 i = 0u; i < snapshot.count; ++i) {
        store_set_index_key(&snapshot.records[i], i + 1u, i % 8u);
    }
    memset(new_key, 0xff, sizeof(new_key));
    store_fixture_init(&fixture, "directory_capacity");
    ASSERT_TRUE(store_write_snapshot_fixture(&fixture, &snapshot, text, &text_size));
    ASSERT_TRUE(text_size <= STORE_TEST_MAX_TEXT);
    store = create_existing_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1024u);

    outcome = core_app_identity_directory_store_resolve(
        store, snapshot.records[0].key_id, 7u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(outcome.changed, false);
    ASSERT_EQ(record.preferred_slot, 0u);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1024u);

    outcome = core_app_identity_directory_store_resolve(store, new_key, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_CAPACITY_FULL);
    ASSERT_EQ(outcome.changed, false);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1024u);
    ASSERT_TRUE(store_text_equals(fixture.path, text, text_size));
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(rename_unknown_requires_identical_recommit) {
    StoreFixture fixture;
    store_fixture_init(&fixture, "directory_unknown");
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
#if defined(CORE_APP_IDENTITY_DIRECTORY_STORE_TEST_WRAP_FS)
    reset_store_pal_faults();
#endif
    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN);
    BreakIdentityDirectoryRecord record;
    outcome = core_app_identity_directory_store_resolve(
        store, (const u8 *)"device0a", 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
#if defined(CORE_APP_IDENTITY_DIRECTORY_STORE_TEST_WRAP_FS)
    ASSERT_EQ(g_rename_calls, 1u);
#endif
    outcome = core_app_identity_directory_store_recover(store);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    ASSERT_EQ(outcome.changed, false);
    ASSERT_FALSE(core_app_identity_directory_store_needs_recovery(store));
#if defined(CORE_APP_IDENTITY_DIRECTORY_STORE_TEST_WRAP_FS)
    ASSERT_EQ(g_rename_calls, 2u);
#endif
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(pending_snapshot_is_not_published_when_identical_recommit_fails) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    store_fixture_init(&fixture, "directory_pending_snapshot");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN);
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED);
    outcome = core_app_identity_directory_store_recover(store);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->count, 0u);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
    outcome = core_app_identity_directory_store_recover(store);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(pending_record_is_not_resolvable_and_confirmed_reads_remain_available) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    BreakIdentityDirectorySnapshot confirmed;
    store_fixture_init(&fixture, "directory_confirmed_pending");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 2u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN);
    outcome = core_app_identity_directory_store_resolve(store, k_key_b, 5u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    confirmed = *core_app_identity_directory_store_snapshot(store);
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 7u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(record.preferred_slot, 2u);
    ASSERT_TRUE(memcmp(core_app_identity_directory_store_snapshot(store), &confirmed,
                       sizeof(confirmed)) == 0);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
    outcome = core_app_identity_directory_store_resolve(store, k_key_b, 7u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->count, 1u);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
    outcome = core_app_identity_directory_store_recover(store);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    outcome = core_app_identity_directory_store_resolve(store, k_key_b, 7u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(record.preferred_slot, 5u);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(failed_confirmed_read_during_pending_preserves_both_states) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    BreakIdentityDirectorySnapshot confirmed;
    static char pending_text[STORE_TEST_MAX_TEXT + 1u];
    usize pending_text_size = 0u;
    char replacement[320];
    store_fixture_init(&fixture, "directory_pending_failed_confirmed_read");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 2u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN);
    outcome = core_app_identity_directory_store_resolve(store, k_key_b, 5u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    confirmed = *core_app_identity_directory_store_snapshot(store);
    ASSERT_TRUE(store_read_bytes(fixture.path, pending_text, sizeof(pending_text),
                                 &pending_text_size));
    ASSERT_EQ(snprintf(replacement, sizeof(replacement), "%s.replace", fixture.lock_path) > 0, 1);
    (void)remove(replacement);
    ASSERT_TRUE(store_write_text(replacement,
                                 "# core_app remote identity directory 1\n"
                                 "epoch ffffffffffffffffffffffffffffffff\n"));
    ASSERT_EQ(rename(replacement, fixture.lock_path), 0);

    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 7u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT);
    ASSERT_EQ(outcome.changed, false);
    ASSERT_TRUE(memcmp(core_app_identity_directory_store_snapshot(store), &confirmed,
                       sizeof(confirmed)) == 0);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
    ASSERT_TRUE(store_text_equals(fixture.path, pending_text, pending_text_size));
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(recovery_rejects_old_visible_content_without_overwriting) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    static char confirmed[STORE_TEST_MAX_TEXT + 1u];
    usize confirmed_size = 0u;
    store_fixture_init(&fixture, "directory_recovery_old_visible");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(store_read_bytes(fixture.path, confirmed, sizeof(confirmed), &confirmed_size));
    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN);
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    ASSERT_TRUE(store_write_bytes(fixture.path, confirmed, confirmed_size));
    outcome = core_app_identity_directory_store_recover(store);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
    ASSERT_TRUE(store_text_equals(fixture.path, confirmed, confirmed_size));
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

TEST(recover_without_pending_is_a_conflict) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    store_fixture_init(&fixture, "directory_no_pending");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    outcome = core_app_identity_directory_store_recover(store);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
}

#if defined(CORE_APP_IDENTITY_DIRECTORY_STORE_TEST_WRAP_FS)
TEST(normal_start_recommits_identical_data_before_open) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    static char before[STORE_TEST_MAX_TEXT + 1u];
    usize before_size = 0u;
    store_fixture_init(&fixture, "directory_startup_recommit");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(store_read_bytes(fixture.path, before, sizeof(before), &before_size));
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));

    reset_store_pal_faults();
    store = create_existing_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_EQ(g_rename_calls, 1u);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_TRUE(store_text_equals(fixture.path, before, before_size));
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));

    reset_store_pal_faults();
    g_dir_fsync_failures = 1u;
    store = create_existing_store(&fixture, &outcome);
    ASSERT_TRUE(store == NULL);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    ASSERT_EQ(outcome.stage, CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_COMMIT);
    ASSERT_EQ(g_dir_fsync_injected, 1u);
    ASSERT_EQ(g_rename_calls, 1u);
    ASSERT_TRUE(store_text_equals(fixture.path, before, before_size));

    reset_store_pal_faults();
    store = create_existing_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_EQ(g_rename_calls, 1u);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
    printf("    PAL startup fault evidence: dir_fsync=1, successful_recommits=2\n");
}

TEST(real_pal_rename_before_and_after_faults_are_distinct) {
    StoreFixture fixture;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryRecord record;
    static char confirmed[STORE_TEST_MAX_TEXT + 1u];
    usize confirmed_size = 0u;
    store_fixture_init(&fixture, "directory_real_pal_faults");
    store = create_initialized_store(&fixture, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(store_read_bytes(fixture.path, confirmed, sizeof(confirmed), &confirmed_size));

    reset_store_pal_faults();
    g_file_fsync_failures = 1u;
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    ASSERT_EQ(g_file_fsync_injected, 1u);
    ASSERT_EQ(g_rename_calls, 0u);
    ASSERT_FALSE(core_app_identity_directory_store_needs_recovery(store));
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    ASSERT_TRUE(store_text_equals(fixture.path, confirmed, confirmed_size));

    reset_store_pal_faults();
    g_rename_failures = 1u;
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    ASSERT_EQ(g_rename_injected, 1u);
    ASSERT_EQ(g_rename_calls, 1u);
    ASSERT_FALSE(core_app_identity_directory_store_needs_recovery(store));
    ASSERT_TRUE(store_text_equals(fixture.path, confirmed, confirmed_size));

    reset_store_pal_faults();
    g_dir_fsync_failures = 1u;
    outcome = core_app_identity_directory_store_resolve(store, k_key_a, 3u, &record);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER);
    ASSERT_EQ(g_dir_fsync_injected, 1u);
    ASSERT_EQ(g_rename_calls, 1u);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 0u);
    ASSERT_FALSE(store_text_equals(fixture.path, confirmed, confirmed_size));

    reset_store_pal_faults();
    outcome = core_app_identity_directory_store_recover(store);
    ASSERT_EQ(outcome.result, CORE_APP_IDENTITY_DIRECTORY_STORE_OK);
    ASSERT_EQ(g_rename_calls, 1u);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    store_fixture_cleanup(&fixture);
    printf("    PAL resolve fault evidence: file_fsync=1, rename=1, dir_fsync=1, "
           "recovery_renames=1\n");
}
#endif

TEST_MAIN_BEGIN()
    RUN_TEST(initialization_is_explicit_and_owner_only);
    RUN_TEST(partial_initialization_is_not_automatically_repaired);
    RUN_TEST(random_failure_and_zero_epoch_fail_closed);
    RUN_TEST(default_random_source_creates_nonzero_epoch);
    RUN_TEST(second_writer_is_busy);
    RUN_TEST(resolve_is_first_commit_wins_and_persistent);
    RUN_TEST(resolve_rejects_invalid_request_without_writing);
    RUN_TEST(strict_data_format_rejects_noncanonical_and_invalid_snapshots);
    RUN_TEST(uppercase_trailing_bytes_and_oversize_data_are_rejected);
    RUN_TEST(missing_corrupt_or_deleted_data_is_not_recreated);
    RUN_TEST(existing_resolve_rejects_live_data_deletion);
    RUN_TEST(existing_resolve_rejects_replaced_sidecar);
    RUN_TEST(missing_replaced_and_symlinked_sidecar_are_rejected);
    RUN_TEST(owner_only_modes_are_enforced_on_reopen);
    RUN_TEST(capacity_1024_and_existing_identity_at_capacity);
    RUN_TEST(rename_unknown_requires_identical_recommit);
    RUN_TEST(pending_snapshot_is_not_published_when_identical_recommit_fails);
    RUN_TEST(pending_record_is_not_resolvable_and_confirmed_reads_remain_available);
    RUN_TEST(failed_confirmed_read_during_pending_preserves_both_states);
    RUN_TEST(recovery_rejects_old_visible_content_without_overwriting);
    RUN_TEST(recover_without_pending_is_a_conflict);
#if defined(CORE_APP_IDENTITY_DIRECTORY_STORE_TEST_WRAP_FS)
    RUN_TEST(normal_start_recommits_identical_data_before_open);
    RUN_TEST(real_pal_rename_before_and_after_faults_are_distinct);
#endif
TEST_MAIN_END()
