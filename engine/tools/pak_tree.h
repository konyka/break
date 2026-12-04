#pragma once

/* Shared, synchronous recursive traversal for resource tools. Paths and
 * relative names are limited to 1023 bytes plus NUL. Enumeration order is the
 * native OS order. Entries whose names begin with '.' are skipped, native
 * directory links follow platform_path_kind, and POSIX non-regular special
 * files are ignored. Path classification failures remain silent. */

typedef enum PakTreeErrorKind {
    PAK_TREE_ERROR_PATH,
    PAK_TREE_ERROR_OPEN,
    PAK_TREE_ERROR_ENUM
} PakTreeErrorKind;
typedef void (*PakTreeFileFn)(const char *rel, const char *full, void *user);
typedef void (*PakTreeErrorFn)(PakTreeErrorKind kind, const char *operation,
                               const char *path, void *user);
void pak_tree_walk(const char *base_dir, const char *rel_prefix,
                   PakTreeFileFn on_file, PakTreeErrorFn on_error, void *user);
