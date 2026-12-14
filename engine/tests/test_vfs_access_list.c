#if !defined(_WIN32)
#define _DEFAULT_SOURCE
#endif

#include "test_framework.h"

#include <asset/vfs.h>
#include <asset/vfs_access_list.h>
#include <core/platform_thread.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

static char *read_text(const char *path) {
    FILE *f = fopen(path, "rb");
    char *text;
    long size;
    if (f == NULL) return NULL;
    if (fseek(f, 0, SEEK_END) != 0 || (size = ftell(f)) < 0 || fseek(f, 0, SEEK_SET) != 0) {
        fclose(f);
        return NULL;
    }
    text = (char *)calloc(1u, (usize)size + 1u);
    if (text != NULL && fread(text, 1u, (usize)size, f) != (usize)size) {
        free(text);
        text = NULL;
    }
    fclose(f);
    return text;
}

TEST(records_distinct_paths_in_first_open_order) {
    VFSAccessList *list = vfs_access_list_create();
    ASSERT_TRUE(list != NULL);
    vfs_access_list_record("level.bscn", VFS_ACCESS_DIR, 120u, list);
    vfs_access_list_record("lua/init.lua", VFS_ACCESS_PAK, 8u, list);
    vfs_access_list_record("level.bscn", VFS_ACCESS_DIR, 120u, list);
    vfs_access_list_record("level.bscn", VFS_ACCESS_DIR, 120u, list);
    ASSERT_EQ(vfs_access_list_count(list), 2u);
    ASSERT_STR_EQ(vfs_access_list_path(list, 0u), "level.bscn");
    ASSERT_EQ(vfs_access_list_opens(list, 0u), 3u);
    ASSERT_STR_EQ(vfs_access_list_path(list, 1u), "lua/init.lua");
    ASSERT_EQ(vfs_access_list_opens(list, 1u), 1u);
    ASSERT_EQ(vfs_access_list_total_opens(list), 4u);
    ASSERT_TRUE(vfs_access_list_path(list, 2u) == NULL);
    ASSERT_EQ(vfs_access_list_opens(list, 2u), 0u);
    ASSERT_EQ(vfs_access_list_dropped(list), 0u);
    ASSERT_EQ(vfs_access_list_count(NULL), 0u);
    vfs_access_list_record("x", VFS_ACCESS_DIR, 1u, NULL);
    vfs_access_list_record(NULL, VFS_ACCESS_DIR, 1u, list);
    ASSERT_EQ(vfs_access_list_count(list), 2u);
    vfs_access_list_destroy(list);
    vfs_access_list_destroy(NULL);
}

TEST(capacity_and_long_paths_count_as_dropped) {
    VFSAccessList *list = vfs_access_list_create();
    char path[VFS_MAX_PATH + 8];
    ASSERT_TRUE(list != NULL);
    for (u32 i = 0u; i < VFS_ACCESS_LIST_MAX_PATHS + 3u; ++i) {
        (void)snprintf(path, sizeof(path), "f/%u.bin", i);
        vfs_access_list_record(path, VFS_ACCESS_DIR, i, list);
    }
    ASSERT_EQ(vfs_access_list_count(list), VFS_ACCESS_LIST_MAX_PATHS);
    ASSERT_EQ(vfs_access_list_dropped(list), 3u);
    /* a path already recorded still counts its opens when the list is full */
    vfs_access_list_record("f/0.bin", VFS_ACCESS_DIR, 0u, list);
    ASSERT_EQ(vfs_access_list_opens(list, 0u), 2u);
    ASSERT_EQ(vfs_access_list_dropped(list), 3u);
    vfs_access_list_destroy(list);
    list = vfs_access_list_create();
    memset(path, 'a', VFS_MAX_PATH);
    path[VFS_MAX_PATH] = '\0';
    vfs_access_list_record(path, VFS_ACCESS_DIR, 1u, list);
    ASSERT_EQ(vfs_access_list_count(list), 0u);
    ASSERT_EQ(vfs_access_list_dropped(list), 1u);
    path[VFS_MAX_PATH - 1u] = '\0';
    vfs_access_list_record(path, VFS_ACCESS_DIR, 1u, list);
    ASSERT_EQ(vfs_access_list_count(list), 1u);
    vfs_access_list_destroy(list);
}

TEST(write_produces_the_manifest_and_is_atomic) {
    char path[256];
    char bad[300];
    char *text;
    VFSAccessList *list = vfs_access_list_create();
    test_tmp(path, sizeof(path), "vfs_access.txt");
    vfs_access_list_record("level.bscn", VFS_ACCESS_DIR, 120u, list);
    vfs_access_list_record("lua/init.lua", VFS_ACCESS_PAK, 8u, list);
    vfs_access_list_record("level.bscn", VFS_ACCESS_DIR, 120u, list);
    ASSERT_TRUE(vfs_access_list_write(list, path));
    text = read_text(path);
    ASSERT_TRUE(text != NULL);
    ASSERT_STR_EQ(text, "break-vfs-access 1\n2 120 dir level.bscn\n1 8 pak lua/init.lua\n");
    free(text);
    (void)snprintf(bad, sizeof(bad), "%s.missing/dir/out.txt", path);
    ASSERT_TRUE(!vfs_access_list_write(list, bad));
    ASSERT_TRUE(!vfs_access_list_write(NULL, path));
    ASSERT_TRUE(!vfs_access_list_write(list, NULL));
    text = read_text(path);
    ASSERT_TRUE(text != NULL && strncmp(text, VFS_ACCESS_LIST_HEADER "\n", 19u) == 0);
    free(text);
    remove(path);
    vfs_access_list_destroy(list);
}

#if !defined(_WIN32)
/* A failed rewrite of the same path leaves the previous manifest intact:
 * the directory turns read-only so the atomic writer cannot create its tmp. */
TEST(failed_rewrite_keeps_the_previous_manifest) {
    char dir[256];
    char path[300];
    char *text;
    int written;
    VFSAccessList *list;
    if (geteuid() == 0) return;
    list = vfs_access_list_create();
    ASSERT_TRUE(list != NULL);
    test_tmp(dir, sizeof(dir), "vfs_access_ro");
    (void)TEST_MKDIR(dir);
    (void)snprintf(path, sizeof(path), "%s/out.txt", dir);
    vfs_access_list_record("level.bscn", VFS_ACCESS_DIR, 120u, list);
    ASSERT_TRUE(vfs_access_list_write(list, path));
    vfs_access_list_record("lua/init.lua", VFS_ACCESS_PAK, 8u, list);
    ASSERT_EQ(chmod(dir, 0555), 0);
    written = vfs_access_list_write(list, path);
    (void)chmod(dir, 0755);
    ASSERT_TRUE(!written);
    text = read_text(path);
    ASSERT_TRUE(text != NULL);
    ASSERT_STR_EQ(text, "break-vfs-access 1\n1 120 dir level.bscn\n");
    free(text);
    remove(path);
    (void)TEST_RMDIR(dir);
    vfs_access_list_destroy(list);
}
#endif

typedef struct OpenWorker {
    VFS *vfs;
    u32 opens;
} OpenWorker;

static PLATFORM_THREAD_RET open_worker(PLATFORM_THREAD_ARG user) {
    OpenWorker *w = (OpenWorker *)user;
    for (u32 i = 0u; i < w->opens; ++i) {
        VFSFile *f = vfs_open(w->vfs, (i & 1u) ? "a.txt" : "b.txt");
        if (f != NULL) vfs_close(f);
    }
    return PLATFORM_THREAD_RETURN;
}

/* Async IO workers open concurrently; the VFS serializes the hook. */
TEST(concurrent_opens_through_a_vfs_are_all_counted) {
    char dir[256];
    char file[300];
    FILE *f;
    VFS *vfs = vfs_create();
    VFSAccessList *list = vfs_access_list_create();
    PlatformThread threads[4];
    OpenWorker workers[4];
    test_tmp(dir, sizeof(dir), "vfs_access_dir");
    (void)TEST_MKDIR(dir);
    (void)snprintf(file, sizeof(file), "%s/a.txt", dir);
    f = fopen(file, "wb");
    ASSERT_TRUE(f != NULL);
    fputs("A", f);
    fclose(f);
    (void)snprintf(file, sizeof(file), "%s/b.txt", dir);
    f = fopen(file, "wb");
    ASSERT_TRUE(f != NULL);
    fputs("BB", f);
    fclose(f);
    ASSERT_TRUE(vfs_mount_dir(vfs, dir));
    vfs_set_access_log(vfs, vfs_access_list_record, list);
    for (u32 i = 0u; i < 4u; ++i) {
        workers[i].vfs = vfs;
        workers[i].opens = 1000u;
        ASSERT_TRUE(platform_thread_create(&threads[i], open_worker, &workers[i]));
    }
    for (u32 i = 0u; i < 4u; ++i) platform_thread_join(threads[i]);
    ASSERT_EQ(vfs_access_list_count(list), 2u);
    ASSERT_EQ(vfs_access_list_total_opens(list), 4000u);
    ASSERT_EQ(vfs_access_list_opens(list, 0u) + vfs_access_list_opens(list, 1u), 4000u);
    vfs_destroy(vfs);
    vfs_access_list_destroy(list);
    remove(file);
    (void)snprintf(file, sizeof(file), "%s/a.txt", dir);
    remove(file);
    (void)TEST_RMDIR(dir);
}

TEST_MAIN_BEGIN()
    RUN_TEST(records_distinct_paths_in_first_open_order);
    RUN_TEST(capacity_and_long_paths_count_as_dropped);
    RUN_TEST(write_produces_the_manifest_and_is_atomic);
#if !defined(_WIN32)
    RUN_TEST(failed_rewrite_keeps_the_previous_manifest);
#endif
    RUN_TEST(concurrent_opens_through_a_vfs_are_all_counted);
TEST_MAIN_END()
