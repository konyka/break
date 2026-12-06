#include "asset/vfs_access_list.h"

#include <platform/platform_fs.h>

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Open addressing over twice the path capacity keeps probes short. */
#define VFS_ACCESS_LIST_TABLE_SIZE (VFS_ACCESS_LIST_MAX_PATHS * 2u)

typedef struct VFSAccessEntry {
    char path[VFS_MAX_PATH];
    u32 hash;
    u32 opens;
    usize size;
    VFSAccessSource source;
} VFSAccessEntry;

struct VFSAccessList {
    VFSAccessEntry *entries; /* VFS_ACCESS_LIST_MAX_PATHS, first-open order */
    u32 *table;              /* entry index + 1, 0 = empty */
    u32 count;
    u32 dropped;
    u64 total_opens;
};

static u32 path_hash(const char *path) {
    u32 hash = 2166136261u;
    while (*path) {
        hash ^= (u8)*path++;
        hash *= 16777619u;
    }
    return hash;
}

VFSAccessList *vfs_access_list_create(void) {
    VFSAccessList *list = (VFSAccessList *)calloc(1u, sizeof(*list));
    if (list == NULL) return NULL;
    list->entries = (VFSAccessEntry *)calloc(VFS_ACCESS_LIST_MAX_PATHS, sizeof(VFSAccessEntry));
    list->table = (u32 *)calloc(VFS_ACCESS_LIST_TABLE_SIZE, sizeof(u32));
    if (list->entries == NULL || list->table == NULL) {
        vfs_access_list_destroy(list);
        return NULL;
    }
    return list;
}

void vfs_access_list_destroy(VFSAccessList *list) {
    if (list == NULL) return;
    free(list->entries);
    free(list->table);
    free(list);
}

void vfs_access_list_record(const char *path, VFSAccessSource source, usize size, void *user) {
    VFSAccessList *list = (VFSAccessList *)user;
    if (list == NULL || path == NULL) return;
    usize length = strlen(path);
    if (length >= VFS_MAX_PATH) {
        list->dropped++;
        return;
    }
    u32 hash = path_hash(path);
    u32 slot = hash & (VFS_ACCESS_LIST_TABLE_SIZE - 1u);
    while (list->table[slot] != 0u) {
        VFSAccessEntry *entry = &list->entries[list->table[slot] - 1u];
        if (entry->hash == hash && strcmp(entry->path, path) == 0) {
            entry->opens++;
            list->total_opens++;
            return;
        }
        slot = (slot + 1u) & (VFS_ACCESS_LIST_TABLE_SIZE - 1u);
    }
    if (list->count == VFS_ACCESS_LIST_MAX_PATHS) {
        list->dropped++;
        return;
    }
    VFSAccessEntry *entry = &list->entries[list->count];
    memcpy(entry->path, path, length + 1u);
    entry->hash = hash;
    entry->opens = 1u;
    entry->size = size;
    entry->source = source;
    list->table[slot] = ++list->count;
    list->total_opens++;
}

u32 vfs_access_list_count(const VFSAccessList *list) {
    return list != NULL ? list->count : 0u;
}

const char *vfs_access_list_path(const VFSAccessList *list, u32 index) {
    if (list == NULL || index >= list->count) return NULL;
    return list->entries[index].path;
}

u32 vfs_access_list_opens(const VFSAccessList *list, u32 index) {
    if (list == NULL || index >= list->count) return 0u;
    return list->entries[index].opens;
}

u64 vfs_access_list_total_opens(const VFSAccessList *list) {
    return list != NULL ? list->total_opens : 0u;
}

u32 vfs_access_list_dropped(const VFSAccessList *list) {
    return list != NULL ? list->dropped : 0u;
}

bool vfs_access_list_write(const VFSAccessList *list, const char *path) {
    if (list == NULL || path == NULL || path[0] == '\0') return false;
    PlatformAtomicWriter *writer = platform_atomic_writer_open(path);
    if (writer == NULL) return false;
    bool ok = platform_atomic_writer_write(writer, VFS_ACCESS_LIST_HEADER "\n",
                                           sizeof(VFS_ACCESS_LIST_HEADER));
    for (u32 i = 0u; ok && i < list->count; ++i) {
        const VFSAccessEntry *entry = &list->entries[i];
        char line[VFS_MAX_PATH + 64];
        int written = snprintf(line, sizeof(line), "%u %" PRIu64 " %s %s\n", entry->opens,
                               (u64)entry->size, entry->source == VFS_ACCESS_PAK ? "pak" : "dir",
                               entry->path);
        ok = written > 0 && (usize)written < sizeof(line) &&
             platform_atomic_writer_write(writer, line, (usize)written);
    }
    if (!ok) {
        platform_atomic_writer_abort(writer);
        return false;
    }
    return platform_atomic_writer_commit(writer);
}
