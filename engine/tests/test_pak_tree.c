/* Shared PAK traversal contract tests: recursion, tool-level dot filtering,
 * native link policy, special files, exact 1024-byte path capacity, and
 * PATH/OPEN/ENUM/STAT callbacks. Linux wraps readdir for one-shot fault injection;
 * all non-injected calls use the real PAL and libc implementation. */
#if !defined(_WIN32)
#define _DEFAULT_SOURCE
#endif

#include "test_framework.h"
#include "../tools/pak_tree.h"

#include <platform/platform_fs.h>

#include <errno.h>
#include <string.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#if defined(PAK_TREE_TEST_WRAP_FS)
#include <dirent.h>
static u32 g_readdir_failures;
static u32 g_readdir_injected;

struct dirent *__real_readdir(DIR *dir);

struct dirent *__wrap_readdir(DIR *dir) {
    if (g_readdir_failures > 0u) {
        --g_readdir_failures;
        ++g_readdir_injected;
        errno = EIO;
        return NULL;
    }
    return __real_readdir(dir);
}
#endif

typedef struct {
    PakTreeErrorKind kind;
    char operation[24];
    char path[2048];
} CapturedError;

typedef struct {
    char files[16][1024];
    char full[16][1024];
    u32 file_count;
    CapturedError errors[16];
    u32 error_count;
    bool overflow;
} WalkCapture;

static void capture_file(const char *rel, const char *full, void *user) {
    WalkCapture *capture = (WalkCapture *)user;
    if (capture->file_count >= 16u || strlen(rel) >= 1024u || strlen(full) >= 1024u) {
        capture->overflow = true;
        return;
    }
    strcpy(capture->files[capture->file_count], rel);
    strcpy(capture->full[capture->file_count], full);
    ++capture->file_count;
}

static void capture_error(PakTreeErrorKind kind, const char *operation,
                          const char *path, void *user) {
    WalkCapture *capture = (WalkCapture *)user;
    if (capture->error_count >= 16u || !operation || !path ||
        strlen(operation) >= sizeof(capture->errors[0].operation) ||
        strlen(path) >= sizeof(capture->errors[0].path)) {
        capture->overflow = true;
        return;
    }
    CapturedError *error = &capture->errors[capture->error_count++];
    error->kind = kind;
    strcpy(error->operation, operation);
    strcpy(error->path, path);
}

static bool capture_has_file(const WalkCapture *capture, const char *rel) {
    for (u32 i = 0; i < capture->file_count; ++i) {
        if (strcmp(capture->files[i], rel) == 0) return true;
    }
    return false;
}

static bool mk_dir(const char *path) {
    return TEST_MKDIR(path) == 0;
}

static bool put_file(const char *path, const char *data) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;
    usize len = strlen(data);
    bool ok = len == 0u || fwrite(data, 1, len, fp) == len;
    return fclose(fp) == 0 && ok;
}

static void join2(char *out, usize cap, const char *a, const char *b) {
    int written = snprintf(out, cap, "%s/%s", a, b);
    if (written < 0 || (usize)written >= cap) {
        fprintf(stderr, "fixture path too long: %s/%s\n", a, b);
        abort();
    }
}

#if defined(_WIN32)
static bool make_junction(const char *junction, const char *target) {
    char command[1400];
    int written = snprintf(command, sizeof(command),
                           "cmd.exe /d /c mklink /J \"%s\" \"%s\" >NUL",
                           junction, target);
    return written > 0 && (usize)written < sizeof(command) && system(command) == 0;
}
#endif

TEST(walk_recurses_filters_hidden_and_follows_native_links) {
    char root[512];
    test_tmp(root, sizeof(root), "pak_tree_walk");
    ASSERT_TRUE(mk_dir(root));
    char sub[600], deeper[700], hidden_dir[600];
    join2(sub, sizeof(sub), root, "sub");
    join2(deeper, sizeof(deeper), sub, "deeper");
    join2(hidden_dir, sizeof(hidden_dir), root, ".hidden-dir");
    ASSERT_TRUE(mk_dir(sub));
    ASSERT_TRUE(mk_dir(deeper));
    ASSERT_TRUE(mk_dir(hidden_dir));

    char root_file[600], b_file[600], c_file[700];
    char hidden_file[600], nested_hidden[600], hidden_secret[700];
    join2(root_file, sizeof(root_file), root, "root.txt");
    join2(b_file, sizeof(b_file), sub, "b.txt");
    join2(c_file, sizeof(c_file), deeper, "c.txt");
    join2(hidden_file, sizeof(hidden_file), root, ".hidden-file");
    join2(nested_hidden, sizeof(nested_hidden), sub, ".hidden-file");
    join2(hidden_secret, sizeof(hidden_secret), hidden_dir, "secret");
    ASSERT_TRUE(put_file(root_file, "root"));
    ASSERT_TRUE(put_file(b_file, "b"));
    ASSERT_TRUE(put_file(c_file, "c"));
    ASSERT_TRUE(put_file(hidden_file, "hidden"));
    ASSERT_TRUE(put_file(nested_hidden, "hidden"));
    ASSERT_TRUE(put_file(hidden_secret, "hidden"));

    char dir_link[600];
    join2(dir_link, sizeof(dir_link), root, "dir_link");
#if defined(_WIN32)
    ASSERT_TRUE(make_junction(dir_link, sub));
    u32 expected_count = 5u;
#else
    ASSERT_EQ(symlink("sub", dir_link), 0);
    char file_link[600], fifo[600];
    join2(file_link, sizeof(file_link), root, "file_link");
    join2(fifo, sizeof(fifo), root, "fifo");
    ASSERT_EQ(symlink("root.txt", file_link), 0);
    ASSERT_EQ(mkfifo(fifo, 0600), 0);
    u32 expected_count = 6u;
#endif

    WalkCapture capture;
    memset(&capture, 0, sizeof(capture));
    pak_tree_walk(root, "", capture_file, capture_error, &capture);
    ASSERT_FALSE(capture.overflow);
    ASSERT_EQ(capture.file_count, expected_count);
    ASSERT_EQ(capture.error_count, 0u);
    ASSERT_TRUE(capture_has_file(&capture, "root.txt"));
    ASSERT_TRUE(capture_has_file(&capture, "sub/b.txt"));
    ASSERT_TRUE(capture_has_file(&capture, "sub/deeper/c.txt"));
    ASSERT_TRUE(capture_has_file(&capture, "dir_link/b.txt"));
    ASSERT_TRUE(capture_has_file(&capture, "dir_link/deeper/c.txt"));
    ASSERT_FALSE(capture_has_file(&capture, ".hidden-file"));
    ASSERT_FALSE(capture_has_file(&capture, "sub/.hidden-file"));
    ASSERT_FALSE(capture_has_file(&capture, ".hidden-dir/secret"));
#if !defined(_WIN32)
    ASSERT_TRUE(capture_has_file(&capture, "file_link"));
    ASSERT_FALSE(capture_has_file(&capture, "fifo"));
    ASSERT_EQ(remove(file_link), 0);
    ASSERT_EQ(remove(fifo), 0);
#endif

#if defined(_WIN32)
    ASSERT_TRUE(RemoveDirectoryA(dir_link) != 0);
#else
    ASSERT_EQ(remove(dir_link), 0);
#endif
    ASSERT_EQ(remove(hidden_secret), 0);
    ASSERT_EQ(remove(nested_hidden), 0);
    ASSERT_EQ(remove(hidden_file), 0);
    ASSERT_EQ(remove(c_file), 0);
    ASSERT_EQ(remove(b_file), 0);
    ASSERT_EQ(remove(root_file), 0);
    ASSERT_TRUE(TEST_RMDIR(hidden_dir) == 0);
    ASSERT_TRUE(TEST_RMDIR(deeper) == 0);
    ASSERT_TRUE(TEST_RMDIR(sub) == 0);
    ASSERT_TRUE(TEST_RMDIR(root) == 0);
}

TEST(walk_reports_open_error_and_honors_rel_prefix) {
    char root[512];
    test_tmp(root, sizeof(root), "pak_tree_open");
    ASSERT_TRUE(mk_dir(root));
    char sub[600], file[600], missing[600];
    join2(sub, sizeof(sub), root, "sub");
    join2(file, sizeof(file), sub, "file.bin");
    join2(missing, sizeof(missing), root, "missing");
    ASSERT_TRUE(mk_dir(sub));
    ASSERT_TRUE(put_file(file, "payload"));

    WalkCapture capture;
    memset(&capture, 0, sizeof(capture));
    pak_tree_walk(missing, "", capture_file, capture_error, &capture);
    ASSERT_FALSE(capture.overflow);
    ASSERT_EQ(capture.file_count, 0u);
    ASSERT_EQ(capture.error_count, 1u);
    ASSERT_EQ(capture.errors[0].kind, PAK_TREE_ERROR_OPEN);
    ASSERT_STR_EQ(capture.errors[0].operation, "open");
    ASSERT_STR_EQ(capture.errors[0].path, missing);

    memset(&capture, 0, sizeof(capture));
    pak_tree_walk(root, "sub", capture_file, capture_error, &capture);
    ASSERT_FALSE(capture.overflow);
    ASSERT_EQ(capture.file_count, 1u);
    ASSERT_EQ(capture.error_count, 0u);
    ASSERT_STR_EQ(capture.files[0], "sub/file.bin");
    ASSERT_STR_EQ(capture.full[0], file);

    ASSERT_EQ(remove(file), 0);
    ASSERT_TRUE(TEST_RMDIR(sub) == 0);
    ASSERT_TRUE(TEST_RMDIR(root) == 0);
}

TEST(walk_path_capacity_includes_nul) {
    char path[1025];
    memset(path, 'x', sizeof(path) - 1u);
    path[1023] = '\0';
    WalkCapture capture;
    memset(&capture, 0, sizeof(capture));
    pak_tree_walk(path, "", capture_file, capture_error, &capture);
    ASSERT_EQ(capture.file_count, 0u);
    ASSERT_EQ(capture.error_count, 1u);
    ASSERT_EQ(capture.errors[0].kind, PAK_TREE_ERROR_OPEN);

    path[1023] = 'x';
    path[1024] = '\0';
    memset(&capture, 0, sizeof(capture));
    pak_tree_walk(path, "", capture_file, capture_error, &capture);
    ASSERT_EQ(capture.file_count, 0u);
    ASSERT_EQ(capture.error_count, 1u);
    ASSERT_EQ(capture.errors[0].kind, PAK_TREE_ERROR_PATH);
    ASSERT_STR_EQ(capture.errors[0].operation, "directory");
}

#if !defined(_WIN32)
static bool make_deep_directory(const char *root, usize target_length, char *out,
                                usize out_capacity) {
    usize root_length = strlen(root);
    if (root_length + 2u > target_length || target_length >= out_capacity)
        return false;
    strcpy(out, root);
    usize length = root_length;
    char component = 'a';
    while (length < target_length) {
        usize remaining = target_length - length;
        usize appended = remaining > 181u ? 181u : remaining;
        if (remaining == 182u) appended = 180u;
        if (appended < 2u) return false;
        out[length] = '/';
        memset(out + length + 1u, component, appended - 1u);
        length += appended;
        out[length] = '\0';
        if (!mk_dir(out)) return false;
        ++component;
    }
    return true;
}

/* Creates or removes `name` inside `directory` via a relative path, so the
 * kernel never sees an absolute path at or beyond MAXPATHLEN (1024 on macOS). */
static bool in_directory(const char *directory, const char *name, const char *data) {
    char saved[1100];
    if (!getcwd(saved, sizeof(saved))) return false;
    if (chdir(directory) != 0) return false;
    bool ok = data ? put_file(name, data) : remove(name) == 0;
    return chdir(saved) == 0 && ok;
}

static bool remove_deep_directories(char *directory, usize root_length) {
    while (strlen(directory) > root_length) {
        if (TEST_RMDIR(directory) != 0) return false;
        char *slash = strrchr(directory, '/');
        if (!slash) return false;
        *slash = '\0';
    }
    return true;
}

TEST(walk_accepts_1023_byte_file_path_and_rejects_1024) {
    char link_root[512];
    test_tmp(link_root, sizeof(link_root), "pak_tree_limit");
    ASSERT_TRUE(mk_dir(link_root));
    /* macOS /tmp is a symlink to /private/tmp; resolve it so the walked path
     * length is the length the kernel actually resolves. */
    char root[PATH_MAX];
    ASSERT_NOT_NULL(realpath(link_root, root));
    usize root_length = strlen(root);
    char deepest[1024];
    ASSERT_TRUE(make_deep_directory(root, 1014u, deepest, sizeof(deepest)));
    ASSERT_EQ(strlen(deepest), 1014u);
    char accepted[1024], rejected[1025];
    join2(accepted, sizeof(accepted), deepest, "file.bin");
    join2(rejected, sizeof(rejected), deepest, "file2.bin");
    ASSERT_EQ(strlen(accepted), 1023u);
    ASSERT_EQ(strlen(rejected), 1024u);
    ASSERT_TRUE(in_directory(deepest, "file.bin", "accepted"));
    ASSERT_TRUE(in_directory(deepest, "file2.bin", "rejected"));

    WalkCapture capture;
    memset(&capture, 0, sizeof(capture));
    pak_tree_walk(root, "", capture_file, capture_error, &capture);
    ASSERT_FALSE(capture.overflow);
    ASSERT_EQ(capture.file_count, 1u);
    ASSERT_STR_EQ(capture.files[0], accepted + root_length + 1u);
    ASSERT_STR_EQ(capture.full[0], accepted);
    ASSERT_EQ(capture.error_count, 1u);
    ASSERT_EQ(capture.errors[0].kind, PAK_TREE_ERROR_PATH);
    ASSERT_STR_EQ(capture.errors[0].operation, "full");

    ASSERT_TRUE(in_directory(deepest, "file2.bin", NULL));
    ASSERT_TRUE(in_directory(deepest, "file.bin", NULL));
    ASSERT_TRUE(remove_deep_directories(deepest, root_length));
    ASSERT_TRUE(TEST_RMDIR(root) == 0);
}
#endif

#if !defined(_WIN32)
TEST(walk_reports_unclassifiable_entry_and_continues) {
    char root[512];
    test_tmp(root, sizeof(root), "pak_tree_stat");
    ASSERT_TRUE(mk_dir(root));
    char file[600], dangling[600];
    join2(file, sizeof(file), root, "file.bin");
    join2(dangling, sizeof(dangling), root, "dangling");
    ASSERT_TRUE(put_file(file, "payload"));
    ASSERT_EQ(symlink("absent-target", dangling), 0);

    WalkCapture capture;
    memset(&capture, 0, sizeof(capture));
    pak_tree_walk(root, "", capture_file, capture_error, &capture);
    ASSERT_FALSE(capture.overflow);
    ASSERT_EQ(capture.file_count, 1u);
    ASSERT_STR_EQ(capture.files[0], "file.bin");
    ASSERT_EQ(capture.error_count, 1u);
    ASSERT_EQ(capture.errors[0].kind, PAK_TREE_ERROR_STAT);
    ASSERT_STR_EQ(capture.errors[0].operation, "classify");
    ASSERT_STR_EQ(capture.errors[0].path, dangling);

    ASSERT_EQ(remove(dangling), 0);
    ASSERT_EQ(remove(file), 0);
    ASSERT_TRUE(TEST_RMDIR(root) == 0);
}
#endif

#if defined(PAK_TREE_TEST_WRAP_FS)
TEST(walk_reports_enum_error_then_real_reader_still_works) {
    char root[512];
    test_tmp(root, sizeof(root), "pak_tree_enum");
    ASSERT_TRUE(mk_dir(root));
    char file[600];
    join2(file, sizeof(file), root, "file.bin");
    ASSERT_TRUE(put_file(file, "payload"));

    WalkCapture capture;
    memset(&capture, 0, sizeof(capture));
    g_readdir_failures = 1u;
    g_readdir_injected = 0u;
    pak_tree_walk(root, "", capture_file, capture_error, &capture);
    ASSERT_EQ(g_readdir_injected, 1u);
    ASSERT_FALSE(capture.overflow);
    ASSERT_EQ(capture.file_count, 0u);
    ASSERT_EQ(capture.error_count, 1u);
    ASSERT_EQ(capture.errors[0].kind, PAK_TREE_ERROR_ENUM);
    ASSERT_STR_EQ(capture.errors[0].operation, "enumerate");
    ASSERT_STR_EQ(capture.errors[0].path, root);

    memset(&capture, 0, sizeof(capture));
    pak_tree_walk(root, "", capture_file, capture_error, &capture);
    ASSERT_EQ(capture.file_count, 1u);
    ASSERT_EQ(capture.error_count, 0u);
    ASSERT_STR_EQ(capture.files[0], "file.bin");

    ASSERT_EQ(remove(file), 0);
    ASSERT_TRUE(TEST_RMDIR(root) == 0);
}
#endif

TEST_MAIN_BEGIN()
    RUN_TEST(walk_recurses_filters_hidden_and_follows_native_links);
    RUN_TEST(walk_reports_open_error_and_honors_rel_prefix);
    RUN_TEST(walk_path_capacity_includes_nul);
#if !defined(_WIN32)
    RUN_TEST(walk_accepts_1023_byte_file_path_and_rejects_1024);
    RUN_TEST(walk_reports_unclassifiable_entry_and_continues);
#endif
#if defined(PAK_TREE_TEST_WRAP_FS)
    RUN_TEST(walk_reports_enum_error_then_real_reader_still_works);
#endif
TEST_MAIN_END()
