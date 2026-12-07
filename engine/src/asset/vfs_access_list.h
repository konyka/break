#pragma once

#include <asset/vfs.h>
#include <core/types.h>

/* Deduplicated record of the paths a VFS opened (design:
 * docs/superpowers/specs/2026-12-06-vfs-access-log-design.md). Install with
 * vfs_set_access_log(vfs, vfs_access_list_record, list); the VFS serializes
 * the calls, so the list itself takes no lock. */

#define VFS_ACCESS_LIST_MAX_PATHS VFS_MAX_PAK_ENTRIES
#define VFS_ACCESS_LIST_HEADER "break-vfs-access 1"

typedef struct VFSAccessList VFSAccessList;

VFSAccessList *vfs_access_list_create(void);
void vfs_access_list_destroy(VFSAccessList *list);

/* A VFSAccessFn; user is the list. Opens of paths of VFS_MAX_PATH bytes or
 * more, and of new paths past VFS_ACCESS_LIST_MAX_PATHS, are counted as
 * dropped: the count is of opens, so one dropped path opened 10 times adds 10. */
void vfs_access_list_record(const char *path, VFSAccessSource source, usize size, void *user);

/* Distinct paths, in first-open order. */
u32 vfs_access_list_count(const VFSAccessList *list);
const char *vfs_access_list_path(const VFSAccessList *list, u32 index); /* NULL past the end */
u32 vfs_access_list_opens(const VFSAccessList *list, u32 index);        /* 0 past the end */
u64 vfs_access_list_total_opens(const VFSAccessList *list);
u32 vfs_access_list_dropped(const VFSAccessList *list);

/* Writes the header line, then "<opens> <size> <dir|pak> <path>" per path in
 * first-open order (size and source from the first open). Atomic: on false
 * an existing file at `path` is left as it was. */
bool vfs_access_list_write(const VFSAccessList *list, const char *path);
