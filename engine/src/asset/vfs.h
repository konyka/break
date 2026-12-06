#pragma once
#include <core/types.h>
#include <stdio.h>

#define VFS_MAX_MOUNTS  16
#define VFS_MAX_PATH    260
#define VFS_PAK_MAGIC   0x54415045 /* 'EPAT' little-endian = 'TAPE' */
/* v2 adds a CRC-32 per entry (PakEntryV2); v1 archives stay readable. */
#define VFS_PAK_VERSION 2
#define VFS_PAK_VERSION_V1 1
#define VFS_MAX_PAK_ENTRIES 4096u
/* R397: DIR mounts read the whole file into memory; cap before calloc like
 * SCRIPT/HOTRELOAD paths so sparse multi-GB files cannot OOM the process. */
#define VFS_MAX_FILE_BYTES (128u << 20)  /* 128 MiB — fits 4K RGBA8 mip chains */

typedef struct VFS VFS;
typedef struct VFSFile VFSFile;

/* vfs_set_access_log callback (declared below). */
typedef enum VFSAccessSource { VFS_ACCESS_DIR = 0, VFS_ACCESS_PAK } VFSAccessSource;
typedef void (*VFSAccessFn)(const char *path, VFSAccessSource source, usize size, void *user);

typedef enum {
    VFS_MOUNT_DIR,
    VFS_MOUNT_PAK,
} VFSMountType;

typedef struct {
    u32  name_hash;
    u32  name_offset;
    u32  data_offset;
    u32  size;
} PakEntry;

/* v2 entry table record: the v1 fields followed by the CRC-32 (core/crc32.h)
 * of the entry's data bytes. */
typedef struct {
    u32  name_hash;
    u32  name_offset;
    u32  data_offset;
    u32  size;
    u32  crc32;
} PakEntryV2;
BREAK_STATIC_ASSERT(sizeof(PakEntry) == 16, "v1 PAK entry is 16 bytes");
BREAK_STATIC_ASSERT(sizeof(PakEntryV2) == 20, "v2 PAK entry is 20 bytes");

typedef struct {
    u32  magic;
    u32  version;
    u32  entry_count;
    u32  name_table_size;
} PakHeader;

/* Mount handle: 0 is invalid. Ids come from a per-VFS serial and are never
 * reused while the serial runs, so an unmounted id stays dead. */
typedef u32 VFSMountId;

struct VFSFile {
    u8   *data;
    usize size;
    usize pos;
};

struct VFS {
    struct {
        VFSMountType type;
        char         path[VFS_MAX_PATH];
        FILE        *pak_fp;
        PakHeader    pak_header;
        PakEntry    *pak_entries;
        char        *pak_names;
        /* Hash table for O(1) entry lookup (open-addressing, linear probing) */
        u32         *pak_hash_table;  /* maps hash → entry index, UINT32_MAX = empty */
        u32          pak_hash_size;   /* power-of-2 table size */
        u32         *pak_crcs;        /* per-entry CRC-32, v2 only (NULL for v1) */
        u32          pak_rejected;    /* entries dropped at mount (vfs_pak_rejected_entries) */
        i32          priority;
        VFSMountId   id;
    } mounts[VFS_MAX_MOUNTS]; /* ascending (priority, mount order) */
    u32 mount_count;
    VFSMountId last_mount_id;
    u32 crc_failures;
    /* R255: PAK mounts share one FILE* whose seek cursor is process-global; the
     * async loader runs multiple IO workers that call vfs_open concurrently, so a
     * lock serializes each PAK fseek+fread. Opaque to avoid leaking threading
     * headers into vfs.h consumers (allocated/typed as AsyncMutex in vfs.c). */
    void *pak_lock;
    VFSAccessFn access_fn;
    void *access_user;
    bool access_paused;   /* vfs_open reports are skipped while set */
};

VFS    *vfs_create(void);
void    vfs_destroy(VFS *vfs);
bool    vfs_mount_dir(VFS *vfs, const char *dir_path);
bool    vfs_mount_pak(VFS *vfs, const char *pak_path);

/* Lookup order: higher priority first; equal priority, the later mount first.
 * vfs_mount_dir/vfs_mount_pak are priority-0 mounts. Returns 0 on failure
 * (same rules as vfs_mount_dir/vfs_mount_pak, including a full table). */
VFSMountId vfs_mount_dir_priority(VFS *vfs, const char *dir_path, i32 priority);
VFSMountId vfs_mount_pak_priority(VFS *vfs, const char *pak_path, i32 priority);
/* Removes the mount and releases its PAK resources; the id is then invalid.
 * false for NULL vfs, id 0 or an id that is not mounted. Same thread rules as
 * vfs_mount_*: never concurrently with vfs_open. */
bool       vfs_unmount(VFS *vfs, VFSMountId id);
u32        vfs_mount_count(const VFS *vfs);

/* Header version (VFS_PAK_VERSION_V1 or VFS_PAK_VERSION) of a mounted PAK;
 * 0 for NULL vfs or an id that is not a mounted PAK. */
u32        vfs_pak_version(const VFS *vfs, VFSMountId id);
/* Entries of a mounted PAK that vfs_mount_pak dropped as unservable (name
 * offset outside the name table or unterminated, data running past EOF, e.g.
 * a truncated archive). Such entries are lookup misses and are skipped by
 * vfs_enumerate_pak; header entry_count minus this is the number served.
 * 0 for NULL vfs or an id that is not a mounted PAK. */
u32        vfs_pak_rejected_entries(const VFS *vfs, VFSMountId id);
/* Number of v2 PAK reads whose data did not match the entry CRC-32 (each such
 * vfs_open returned NULL). CRC-32 detects corruption; it is not a security
 * check. 0 for NULL. */
u32        vfs_crc_failures(const VFS *vfs);

/* Access log (the reference engine's file-open recording): fn runs once for every
 * vfs_open that succeeds, with the caller's relative path, where it was
 * found and its size, before vfs_open returns. Failed opens are not
 * reported. Async IO workers open concurrently, so calls are serialized
 * under the VFS lock, which is not recursive: fn must not call vfs_open,
 * vfs_note_access, vfs_read_all, vfs_crc_failures, vfs_set_access_log,
 * vfs_set_access_log_paused or any other VFS entry that takes that lock.
 * NULL fn turns it off. Unlike vfs_mount_*, installing, clearing or pausing
 * the log may run concurrently with vfs_open: those three take the lock and
 * therefore wait for a report already running. */
void vfs_set_access_log(VFS *vfs, VFSAccessFn fn, void *user);
/* Pauses (on true) or resumes reporting for vfs_open only; vfs_note_access
 * keeps reporting either way, because it is a deliberate caller statement
 * about a file it read itself. Under the same lock as the callbacks, so a
 * pause waits for a report already running. */
void vfs_set_access_log_paused(VFS *vfs, bool paused);
/* Reports a file the caller read without vfs_open (e.g. straight from the
 * mounted root) to the access log, under the same lock. No-op without a
 * log or for NULL arguments. */
void vfs_note_access(VFS *vfs, const char *path, VFSAccessSource source, usize size);

VFSFile *vfs_open(VFS *vfs, const char *path);
usize    vfs_read(VFSFile *f, void *buf, usize size);
i32      vfs_getc(VFSFile *f);
bool     vfs_eof(VFSFile *f);
void     vfs_close(VFSFile *f);
usize    vfs_size(VFSFile *f);
/* Returns an owned copy for the caller to free(). Success returns non-NULL,
 * including an empty file (*out_size == 0). Failure returns NULL and sets
 * *out_size to zero when out_size is provided. */
u8      *vfs_read_all(VFS *vfs, const char *path, usize *out_size);

/* Visits every entry of every PAK mount that vfs_open can serve (entries
 * rejected at mount time are skipped), mounts in table order (ascending
 * priority, then mount order; plain mount order when every priority is 0),
 * entries in archive order. `path` is borrowed for the call only. Return false from
 * `fn` to stop. Returns the number of entries visited; 0 for NULL vfs/fn.
 * Same thread rules as vfs_mount_*: do not mount concurrently. */
typedef bool (*VFSPakEntryFn)(void *user, const char *path, u32 size);
usize vfs_enumerate_pak(VFS *vfs, VFSPakEntryFn fn, void *user);

/* One file to pack: `name` is the VFS path (non-empty, < VFS_MAX_PATH,
 * unique within the call); `data` may be NULL only when size == 0. */
typedef struct {
    const char *name;
    const void *data;
    u32         size;
} VFSPakSource;
/* Writes a version-VFS_PAK_VERSION (v2, per-entry CRC-32) archive readable by
 * vfs_mount_pak, entries in the given order. The archive is written to "<path>.tmp" and
 * renamed over `path` only after every byte is flushed, so a failure never
 * leaves a partial archive at `path`. false for NULL path, NULL sources with
 * count > 0, count > VFS_MAX_PAK_ENTRIES, invalid/duplicate names, a total
 * size that does not fit 32-bit offsets, or any I/O error. The replace is
 * rename(); on Windows that fails when `path` already exists (remove it
 * first there). */
bool vfs_pak_write(const char *path, const VFSPakSource *sources, u32 count);
