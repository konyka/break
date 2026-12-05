/* Win32-only fault injection for the directory PAL. MSVC has no link-time
 * wrapping, so this TU includes platform_fs.c after redirecting
 * FindNextFileA to a counting fake; the fake forwards to the real API until
 * armed and then fails once with a chosen error. Covers the non-END
 * FindNextFileA branches of platform_dir_next, platform_list_dir and the
 * resource-tool walker (PAK_TREE_ERROR_ENUM). */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

static int g_find_next_fail_after = -1;
static DWORD g_find_next_error;
static int g_find_next_injected;

static BOOL WINAPI fault_find_next_file_a(HANDLE handle, LPWIN32_FIND_DATAA data) {
    if (g_find_next_fail_after == 0) {
        g_find_next_fail_after = -1;
        ++g_find_next_injected;
        SetLastError(g_find_next_error);
        return FALSE;
    }
    if (g_find_next_fail_after > 0) --g_find_next_fail_after;
    return FindNextFileA(handle, data);
}

#define FindNextFileA fault_find_next_file_a
#include "../src/platform/platform_fs.c"
#undef FindNextFileA

#include "test_framework.h"
#include "../tools/pak_tree.h"

static void arm_find_next(int successful_calls, DWORD error) {
    g_find_next_fail_after = successful_calls;
    g_find_next_error = error;
    g_find_next_injected = 0;
}

static bool put_file(const char *path) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;
    bool ok = fputs("x", fp) >= 0;
    return fclose(fp) == 0 && ok;
}

typedef struct {
    int files;
    int enum_errors;
    int other_errors;
} WalkCounts;

static void count_file(const char *rel, const char *full, void *user) {
    (void)rel;
    (void)full;
    ++((WalkCounts *)user)->files;
}

static void count_error(PakTreeErrorKind kind, const char *operation, const char *path,
                        void *user) {
    (void)operation;
    (void)path;
    WalkCounts *counts = (WalkCounts *)user;
    if (kind == PAK_TREE_ERROR_ENUM) {
        ++counts->enum_errors;
    } else {
        ++counts->other_errors;
    }
}

static char g_root[512];
static char g_file_a[600];
static char g_file_b[600];

static bool make_fixture(void) {
    test_tmp(g_root, sizeof(g_root), "pal_win32_faults");
    snprintf(g_file_a, sizeof(g_file_a), "%s/a.bin", g_root);
    snprintf(g_file_b, sizeof(g_file_b), "%s/b.bin", g_root);
    return TEST_MKDIR(g_root) == 0 && put_file(g_file_a) && put_file(g_file_b);
}

static void remove_fixture(void) {
    remove(g_file_a);
    remove(g_file_b);
    TEST_RMDIR(g_root);
}

TEST(dir_next_reports_find_next_error_not_end) {
    PlatformDirReader *reader = NULL;
    ASSERT_EQ(platform_dir_open(g_root, &reader), PLATFORM_DIR_STATUS_OK);
    char name[PLATFORM_FS_NAME_CAPACITY];
    arm_find_next(0, ERROR_ACCESS_DENIED);
    PlatformDirStatus status = platform_dir_next(reader, name, sizeof(name));
    DWORD error = GetLastError();
    platform_dir_close(reader);
    ASSERT_EQ(g_find_next_injected, 1);
    ASSERT_EQ(status, PLATFORM_DIR_STATUS_ERROR);
    ASSERT_EQ(error, (DWORD)ERROR_ACCESS_DENIED);
}

TEST(dir_next_reports_no_more_files_as_end) {
    PlatformDirReader *reader = NULL;
    ASSERT_EQ(platform_dir_open(g_root, &reader), PLATFORM_DIR_STATUS_OK);
    char name[PLATFORM_FS_NAME_CAPACITY];
    arm_find_next(0, ERROR_NO_MORE_FILES);
    PlatformDirStatus status = platform_dir_next(reader, name, sizeof(name));
    platform_dir_close(reader);
    ASSERT_EQ(g_find_next_injected, 1);
    ASSERT_EQ(status, PLATFORM_DIR_STATUS_END);
}

TEST(dir_reader_without_fault_yields_both_files) {
    PlatformDirReader *reader = NULL;
    ASSERT_EQ(platform_dir_open(g_root, &reader), PLATFORM_DIR_STATUS_OK);
    char name[PLATFORM_FS_NAME_CAPACITY];
    int files = 0;
    PlatformDirStatus status;
    while ((status = platform_dir_next(reader, name, sizeof(name))) ==
           PLATFORM_DIR_STATUS_OK) {
        ++files;
    }
    platform_dir_close(reader);
    ASSERT_EQ(status, PLATFORM_DIR_STATUS_END);
    ASSERT_EQ(files, 2);
}

TEST(list_dir_fails_on_find_next_error) {
    PlatformDirEntry entries[8];
    u32 count = 99u;
    arm_find_next(1, ERROR_ACCESS_DENIED);
    bool ok = platform_list_dir(g_root, entries, 8u, &count);
    ASSERT_EQ(g_find_next_injected, 1);
    ASSERT_FALSE(ok);
    ASSERT_EQ(count, 0u);

    arm_find_next(-1, 0);
    ASSERT_TRUE(platform_list_dir(g_root, entries, 8u, &count));
    ASSERT_EQ(count, 2u);
}

TEST(walker_reports_enum_on_find_next_error) {
    WalkCounts counts = {0, 0, 0};
    arm_find_next(1, ERROR_ACCESS_DENIED);
    pak_tree_walk(g_root, "", count_file, count_error, &counts);
    ASSERT_EQ(g_find_next_injected, 1);
    ASSERT_EQ(counts.enum_errors, 1);
    ASSERT_EQ(counts.other_errors, 0);
    ASSERT_TRUE(counts.files < 2);
}

int main(void) {
    printf("=== Running Tests ===\n");
    if (!make_fixture()) {
        printf("  FAIL: could not create fixture under %s\n", g_root);
        remove_fixture();
        return 1;
    }
    RUN_TEST(dir_next_reports_find_next_error_not_end);
    RUN_TEST(dir_next_reports_no_more_files_as_end);
    RUN_TEST(dir_reader_without_fault_yields_both_files);
    RUN_TEST(list_dir_fails_on_find_next_error);
    RUN_TEST(walker_reports_enum_on_find_next_error);
    remove_fixture();
    printf("\n=== Results: %d passed, %d failed, %d total ===\n", g_test_pass, g_test_fail,
           g_test_count);
    return g_test_fail > 0 ? 1 : 0;
}
