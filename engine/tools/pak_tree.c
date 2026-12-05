#include "pak_tree.h"

#include <platform/platform_fs.h>
#include <stdio.h>
#include <string.h>

#define PAK_TREE_PATH_CAPACITY 1024u

static void report_error(PakTreeErrorFn on_error, PakTreeErrorKind kind,
                         const char *operation, const char *path, void *user) {
    if (on_error) on_error(kind, operation, path, user);
}

void pak_tree_walk(const char *base_dir, const char *rel_prefix,
                   PakTreeFileFn on_file, PakTreeErrorFn on_error, void *user) {
    if (!base_dir || !rel_prefix || !on_file) return;

    char directory[PAK_TREE_PATH_CAPACITY];
    int written = rel_prefix[0]
                      ? snprintf(directory, sizeof(directory), "%s/%s", base_dir, rel_prefix)
                      : snprintf(directory, sizeof(directory), "%s", base_dir);
    if (written < 0 || (usize)written >= sizeof(directory)) {
        report_error(on_error, PAK_TREE_ERROR_PATH, "directory", base_dir, user);
        return;
    }

    PlatformDirReader *reader = NULL;
    PlatformDirStatus status = platform_dir_open(directory, &reader);
    if (status == PLATFORM_DIR_STATUS_PATH_TOO_LONG) {
        report_error(on_error, PAK_TREE_ERROR_PATH, "directory", directory, user);
        return;
    }
    if (status != PLATFORM_DIR_STATUS_OK) {
        report_error(on_error, PAK_TREE_ERROR_OPEN, "open", directory, user);
        return;
    }

    char name[PAK_TREE_PATH_CAPACITY];
    while ((status = platform_dir_next(reader, name, sizeof(name))) == PLATFORM_DIR_STATUS_OK) {
        if (name[0] == '.') continue;

        char rel[PAK_TREE_PATH_CAPACITY];
        written = rel_prefix[0]
                      ? snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, name)
                      : snprintf(rel, sizeof(rel), "%s", name);
        if (written < 0 || (usize)written >= sizeof(rel)) {
            report_error(on_error, PAK_TREE_ERROR_PATH, "relative", directory, user);
            continue;
        }

        char full[PAK_TREE_PATH_CAPACITY];
        written = snprintf(full, sizeof(full), "%s/%s", base_dir, rel);
        if (written < 0 || (usize)written >= sizeof(full)) {
            report_error(on_error, PAK_TREE_ERROR_PATH, "full", rel, user);
            continue;
        }

        PlatformPathKind kind = platform_path_kind(full);
        if (kind == PLATFORM_PATH_KIND_DIRECTORY) {
            pak_tree_walk(base_dir, rel, on_file, on_error, user);
        } else if (kind == PLATFORM_PATH_KIND_REGULAR) {
            on_file(rel, full, user);
        } else if (kind == PLATFORM_PATH_KIND_ERROR) {
            report_error(on_error, PAK_TREE_ERROR_STAT, "classify", full, user);
        }
    }
    if (status == PLATFORM_DIR_STATUS_PATH_TOO_LONG) {
        report_error(on_error, PAK_TREE_ERROR_PATH, "entry", directory, user);
    } else if (status == PLATFORM_DIR_STATUS_ERROR) {
        report_error(on_error, PAK_TREE_ERROR_ENUM, "enumerate", directory, user);
    }
    platform_dir_close(reader);
}
