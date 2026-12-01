#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "test_framework.h"

#include "../apps/core_app/core_app_identity_shared.h"

#include <platform/keyring_lock.h>

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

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
static const char k_valid_two[] =
    "# core_app shared identity directory 1\n"
    "6465766963653061 1\n"
    "6465766963653062 1\n";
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

static bool fixture_write(const SharedIdentityFixture *fixture, const char *text) {
    return fixture_write_bytes(fixture, text, strlen(text));
}

static bool fixture_file_equals(const SharedIdentityFixture *fixture, const char *expected) {
    char data[512];
    usize size;
    usize expected_size = strlen(expected);
    FILE *file = fopen(fixture->path, "rb");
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

TEST(shared_identity_first_open_is_empty_but_refresh_missing_fails) {
    SharedIdentityFixture fixture;
    CoreAppIdentitySharedOutcome outcome;
    CoreAppIdentityShared *shared;
    fixture_init(&fixture, "identity_shared_first_missing");
    shared = fixture_create(&fixture, &outcome);
    ASSERT_NOT_NULL(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_OK, CORE_APP_IDENTITY_SHARED_STAGE_NONE,
                   false);
    ASSERT_EQ(core_app_identity_shared_count(shared), 0u);
    outcome = core_app_identity_shared_refresh(shared);
    assert_outcome(outcome, CORE_APP_IDENTITY_SHARED_FAILED, CORE_APP_IDENTITY_SHARED_STAGE_READ,
                   false);
    ASSERT_EQ(core_app_identity_shared_count(shared), 0u);
    ASSERT_FALSE(core_app_identity_shared_lookup(shared, k_key_a, NULL));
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

TEST_MAIN_BEGIN()
    RUN_TEST(shared_identity_first_open_is_empty_but_refresh_missing_fails);
    RUN_TEST(shared_identity_loads_sorted_records_and_allows_duplicate_slots);
    RUN_TEST(shared_identity_rejects_duplicate_identity_and_noncanonical_order);
    RUN_TEST(shared_identity_rejects_zero_identity_bad_slot_and_bad_lines);
    RUN_TEST(shared_identity_refresh_adds_only_new_records);
    RUN_TEST(shared_identity_refresh_rejects_changed_or_removed_records);
    RUN_TEST(shared_identity_busy_open_returns_busy_without_snapshot);
    RUN_TEST(shared_identity_read_fault_preserves_last_good_snapshot);
    RUN_TEST(shared_identity_unlock_and_close_faults_preserve_last_good_snapshot);
    RUN_TEST(shared_identity_enforces_the_fixed_identity_capacity);
TEST_MAIN_END()
