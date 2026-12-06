#include <asset/vfs.h>
#include <core/crc32.h>
#include <core/log.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif
#include "async_loader_private.h" /* R255: AsyncMutex for concurrent PAK reads */

static u32 fnv1a(const char *str) {
    u32 hash = 2166136261u;
    while (*str) {
        hash ^= (u8)*str++;
        hash *= 16777619u;
    }
    return hash;
}

/* Next power of 2 >= n */
static u32 next_pow2(u32 n) {
    n--; n |= n >> 1; n |= n >> 2; n |= n >> 4; n |= n >> 8; n |= n >> 16; n++;
    return n < 4 ? 4 : n;
}

VFS *vfs_create(void) {
    VFS *vfs = calloc(1, sizeof(VFS));
    if (!vfs) return NULL;
    /* R255: serialize concurrent PAK fseek+fread (see struct comment). */
    AsyncMutex *lock = (AsyncMutex *)malloc(sizeof(AsyncMutex));
    if (lock) { async_mutex_init(lock); vfs->pak_lock = lock; }
    return vfs;
}

static void vfs_release_mount(VFS *vfs, u32 index) {
    if (vfs->mounts[index].type == VFS_MOUNT_PAK) {
        if (vfs->mounts[index].pak_fp) fclose(vfs->mounts[index].pak_fp);
        free(vfs->mounts[index].pak_entries);
        free(vfs->mounts[index].pak_names);
        free(vfs->mounts[index].pak_hash_table);
        free(vfs->mounts[index].pak_crcs);
    }
}

void vfs_destroy(VFS *vfs) {
    if (!vfs) return;
    for (u32 i = 0; i < vfs->mount_count; i++) vfs_release_mount(vfs, i);
    if (vfs->pak_lock) {
        async_mutex_destroy((AsyncMutex *)vfs->pak_lock);
        free(vfs->pak_lock);
    }
    free(vfs);
}

static bool vfs_mount_id_in_use(const VFS *vfs, VFSMountId id) {
    for (u32 i = 0; i < vfs->mount_count; i++) {
        if (vfs->mounts[i].id == id) return true;
    }
    return false;
}

/* Next id from the per-VFS serial, skipping 0 and ids still mounted (only
 * reachable after the serial wraps). The table holds at most VFS_MAX_MOUNTS
 * ids, so VFS_MAX_MOUNTS + 1 candidates always contain a free one. */
static VFSMountId vfs_next_mount_id(VFS *vfs) {
    VFSMountId id = vfs->last_mount_id;
    do {
        id++;
    } while (id == 0u || vfs_mount_id_in_use(vfs, id));
    vfs->last_mount_id = id;
    return id;
}

/* Opens a zeroed slot that keeps the table in ascending (priority, mount
 * order): after every mount of lower or equal priority. vfs_open scans from
 * the end, so the newest mount of the highest priority is tried first.
 * Caller has checked mount_count < VFS_MAX_MOUNTS. */
static u32 vfs_insert_mount(VFS *vfs, i32 priority) {
    u32 idx = vfs->mount_count;
    while (idx > 0u && vfs->mounts[idx - 1u].priority > priority) idx--;
    memmove(&vfs->mounts[idx + 1u], &vfs->mounts[idx],
            (vfs->mount_count - idx) * sizeof(vfs->mounts[0]));
    memset(&vfs->mounts[idx], 0, sizeof(vfs->mounts[0]));
    vfs->mount_count++;
    vfs->mounts[idx].priority = priority;
    vfs->mounts[idx].id = vfs_next_mount_id(vfs);
    return idx;
}

VFSMountId vfs_mount_dir_priority(VFS *vfs, const char *dir_path, i32 priority) {
    /* R105-1: NULL check prevents strncpy UB and LOG_INFO %s NULL crash */
    if (!vfs || !dir_path || vfs->mount_count >= VFS_MAX_MOUNTS) return 0u;
    if (strlen(dir_path) >= VFS_MAX_PATH) return 0u;
    u32 idx = vfs_insert_mount(vfs, priority);
    vfs->mounts[idx].type = VFS_MOUNT_DIR;
    strncpy(vfs->mounts[idx].path, dir_path, VFS_MAX_PATH - 1);
    vfs->mounts[idx].path[VFS_MAX_PATH - 1] = '\0';
    LOG_INFO("VFS: mounted directory '%s'", dir_path);
    return vfs->mounts[idx].id;
}

bool vfs_mount_dir(VFS *vfs, const char *dir_path) {
    return vfs_mount_dir_priority(vfs, dir_path, 0) != 0u;
}

VFSMountId vfs_mount_pak_priority(VFS *vfs, const char *pak_path, i32 priority) {
    /* R105-1: NULL check prevents fopen UB and LOG_ERROR %s NULL crash */
    if (!vfs || !pak_path || vfs->mount_count >= VFS_MAX_MOUNTS) return 0u;
    /* The source path is retained in the fixed-size mount record; reject it
     * before opening so a successful mount never stores a truncated identity. */
    if (strlen(pak_path) >= VFS_MAX_PATH) return 0u;

    FILE *fp = fopen(pak_path, "rb");
    if (!fp) {
        LOG_ERROR("VFS: failed to open pak '%s'", pak_path);
        return 0u;
    }

    /* R388: measure the file up front so the header's self-declared region sizes
     * can be validated against reality before any of them drives an allocation. */
    if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return 0u; }
    long file_size = ftell(fp);
    if (file_size < 0 || fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return 0u; }

    PakHeader hdr;
    if (fread(&hdr, sizeof(hdr), 1, fp) != 1 || hdr.magic != VFS_PAK_MAGIC ||
        (hdr.version != VFS_PAK_VERSION_V1 && hdr.version != VFS_PAK_VERSION)) {
        LOG_ERROR("VFS: invalid pak format '%s'", pak_path);
        fclose(fp);
        return 0u;
    }

    /* R388: entry_count and name_table_size are attacker-controlled. The entry
     * table and name table must both fit in the bytes that actually follow the
     * header, which caps each allocation below at the file size.
     *
     * Without this bound, name_table_size == UINT32_MAX made the
     * `name_table_size + 1` below wrap to 0 in u32 arithmetic; calloc then
     * returned a minimal block and the fread overflowed it with up to 4 GiB of
     * attacker-supplied file bytes.
     *
     * R412: accepted PAKs are produced by tools/packer.c, whose MAX_ENTRIES is
     * 4096. Reject larger headers before calloc(entry_count) and hash-table
     * construction so sparse or very large archives cannot force huge metadata
     * allocations just to mount. */
    if ((u64)file_size < (u64)sizeof(PakHeader) || hdr.entry_count > VFS_MAX_PAK_ENTRIES) {
        LOG_ERROR("VFS: pak header out of bounds '%s'", pak_path);
        fclose(fp);
        return 0u;
    }
    /* The entry record size depends on the version: v2 appends a CRC-32. */
    bool has_crcs = hdr.version == VFS_PAK_VERSION;
    u64 entry_bytes = has_crcs ? (u64)sizeof(PakEntryV2) : (u64)sizeof(PakEntry);
    u64 after_header = (u64)file_size - (u64)sizeof(PakHeader);
    u64 table_bytes = (u64)hdr.entry_count * entry_bytes;
    if (table_bytes > after_header ||
        (u64)hdr.name_table_size > after_header - table_bytes) {
        LOG_ERROR("VFS: pak header out of bounds '%s'", pak_path);
        fclose(fp);
        return 0u;
    }

    PakEntry *entries = calloc(hdr.entry_count, sizeof(PakEntry));
    if (!entries) { fclose(fp); return 0u; }
    u32 *crcs = NULL;
    if (has_crcs) {
        /* Bounded by the table_bytes check above like the v1 table. */
        PakEntryV2 *raw = calloc(hdr.entry_count ? hdr.entry_count : 1u, sizeof(PakEntryV2));
        crcs = calloc(hdr.entry_count ? hdr.entry_count : 1u, sizeof(u32));
        bool read_ok = raw && crcs &&
                       fread(raw, sizeof(PakEntryV2), hdr.entry_count, fp) == hdr.entry_count;
        if (read_ok) {
            for (u32 e = 0; e < hdr.entry_count; e++) {
                entries[e].name_hash = raw[e].name_hash;
                entries[e].name_offset = raw[e].name_offset;
                entries[e].data_offset = raw[e].data_offset;
                entries[e].size = raw[e].size;
                crcs[e] = raw[e].crc32;
            }
        }
        free(raw);
        if (!read_ok) { free(crcs); free(entries); fclose(fp); return 0u; }
    } else if (fread(entries, sizeof(PakEntry), hdr.entry_count, fp) != hdr.entry_count) {
        free(entries); fclose(fp); return 0u;
    }

    /* R160-A: Allocate name_table_size + 1 to guarantee a null terminator at the
     * end of the buffer.  Without this, a PAK whose name table lacks a trailing
     * '\0' would cause strcmp in vfs_open to read one byte past the allocation.
     * R388: widened to size_t so the +1 cannot wrap. */
    char *names = calloc((size_t)hdr.name_table_size + 1u, 1);
    if (!names) { free(crcs); free(entries); fclose(fp); return 0u; }
    if (fseek(fp, (long)((u64)sizeof(PakHeader) + table_bytes), SEEK_SET) != 0) {
        free(names); free(crcs); free(entries); fclose(fp); return 0u;
    }
    if (fread(names, 1, hdr.name_table_size, fp) != hdr.name_table_size) {
        /* R143: Check fread return — truncated PAK name table */
        free(names); free(crcs); free(entries); fclose(fp); return 0u;
    }

    /* Build hash table for O(1) lookup: open-addressing with linear probing.
     * R121: Moved BEFORE mount registration so failure doesn't require rollback. */
    u32 table_size = next_pow2(hdr.entry_count * 2);
    u32 *table = (u32 *)malloc(table_size * sizeof(u32));
    if (!table) { free(names); free(crcs); free(entries); fclose(fp); return 0u; }
    memset(table, 0xFF, table_size * sizeof(u32)); /* UINT32_MAX = empty */

    /* R499: one forward scan finds the final in-table terminator. Every offset
     * at or before it is terminated; later offsets could only reach calloc's
     * sentinel and must not become valid names. */
    u32 last_name_nul = 0;
    bool has_name_nul = false;
    for (u32 n = 0; n < hdr.name_table_size; n++) {
        if (names[n] == '\0') {
            last_name_nul = n;
            has_name_nul = true;
        }
    }

    u32 mask = table_size - 1;
    u32 rejected = 0;
    for (u32 e = 0; e < hdr.entry_count; e++) {
        /* R160-A: Validate name_offset before inserting into hash table.
         * A malicious PAK could set name_offset >= name_table_size, causing an
         * out-of-bounds read in vfs_open when computing the name pointer.
         * R388: an entry's data range must lie inside the file. vfs_open sizes
         * its allocation from entry->size, so an entry claiming ~4 GiB would
         * make every open of that name attempt a 4 GiB calloc before the read
         * failed. Skipping the entry here makes the lie a lookup miss instead. */
        bool valid = entries[e].name_offset < hdr.name_table_size &&
                     has_name_nul && entries[e].name_offset <= last_name_nul &&
                     (u64)entries[e].data_offset + (u64)entries[e].size <= (u64)file_size;
        if (!valid) {
            /* Never reachable through the hash table; the sentinel lets
             * vfs_enumerate_pak skip it too. */
            entries[e].name_offset = UINT32_MAX;
            rejected++;
            continue;
        }
        u32 slot = entries[e].name_hash & mask;
        while (table[slot] != UINT32_MAX) {
            slot = (slot + 1) & mask;
        }
        table[slot] = e;
    }

    u32 idx = vfs_insert_mount(vfs, priority);
    vfs->mounts[idx].type = VFS_MOUNT_PAK;
    strncpy(vfs->mounts[idx].path, pak_path, VFS_MAX_PATH - 1);
    vfs->mounts[idx].path[VFS_MAX_PATH - 1] = '\0';
    vfs->mounts[idx].pak_fp = fp;
    vfs->mounts[idx].pak_header = hdr;
    vfs->mounts[idx].pak_entries = entries;
    vfs->mounts[idx].pak_names = names;
    vfs->mounts[idx].pak_hash_table = table;
    vfs->mounts[idx].pak_hash_size = table_size;
    vfs->mounts[idx].pak_crcs = crcs;
    vfs->mounts[idx].pak_rejected = rejected;

    LOG_INFO("VFS: mounted pak '%s' (v%u, %u files)", pak_path, hdr.version,
             hdr.entry_count);
    return vfs->mounts[idx].id;
}

bool vfs_mount_pak(VFS *vfs, const char *pak_path) {
    return vfs_mount_pak_priority(vfs, pak_path, 0) != 0u;
}

static bool vfs_find_mount(const VFS *vfs, VFSMountId id, u32 *out_index) {
    if (!vfs || id == 0u) return false;
    for (u32 i = 0; i < vfs->mount_count; i++) {
        if (vfs->mounts[i].id == id) {
            *out_index = i;
            return true;
        }
    }
    return false;
}

bool vfs_unmount(VFS *vfs, VFSMountId id) {
    u32 idx;
    if (!vfs_find_mount(vfs, id, &idx)) return false;
    vfs_release_mount(vfs, idx);
    memmove(&vfs->mounts[idx], &vfs->mounts[idx + 1u],
            (vfs->mount_count - idx - 1u) * sizeof(vfs->mounts[0]));
    vfs->mount_count--;
    memset(&vfs->mounts[vfs->mount_count], 0, sizeof(vfs->mounts[0]));
    return true;
}

u32 vfs_mount_count(const VFS *vfs) {
    return vfs ? vfs->mount_count : 0u;
}

u32 vfs_pak_version(const VFS *vfs, VFSMountId id) {
    u32 idx;
    if (!vfs_find_mount(vfs, id, &idx) || vfs->mounts[idx].type != VFS_MOUNT_PAK) return 0u;
    return vfs->mounts[idx].pak_header.version;
}

u32 vfs_pak_rejected_entries(const VFS *vfs, VFSMountId id) {
    u32 idx;
    if (!vfs_find_mount(vfs, id, &idx) || vfs->mounts[idx].type != VFS_MOUNT_PAK) return 0u;
    return vfs->mounts[idx].pak_rejected;
}

u32 vfs_crc_failures(const VFS *vfs) {
    if (!vfs) return 0u;
    AsyncMutex *lk = (AsyncMutex *)vfs->pak_lock;
    if (lk) async_mutex_lock(lk);
    u32 failures = vfs->crc_failures;
    if (lk) async_mutex_unlock(lk);
    return failures;
}

/* R353: DIR mounts join mount_path/path and fopen — reject absolute paths and
 * ".." segments so a glTF uri / asset path cannot escape the mount root. */
static bool vfs_rel_path_safe(const char *path) {
    if (!path || !*path) return false;
    /* R431: on Windows '\\' is a path separator too, so a leading backslash
     * is absolute and "..\\foo" escapes the mount root via fopen. Match '\\'
     * everywhere '/' is matched (mirrors gltf_uri_safe in asset.c). */
    if (path[0] == '/' || path[0] == '\\') return false;
    /* packer --list reads these paths back out of a pak, so the VFS accepts
     * exactly what a pak name may hold: no backslash, no drive letter, and no
     * empty, "." or ".." component. Anything else would be a path the packer
     * refuses to pack after the run. */
    if (strchr(path, '\\') || strchr(path, ':')) return false;
    /* Control bytes (a newline above all) cannot survive the access list's
     * one-line-per-file format, so a path that carries one is not a name the
     * VFS serves. */
    for (const unsigned char *c = (const unsigned char *)path; *c; c++)
        if (*c < 0x20u || *c == 0x7fu) return false;
    const char *p = path;
    for (;;) {
        const char *slash = strchr(p, '/');
        usize len = slash ? (usize)(slash - p) : strlen(p);
        if (len == 0u || (len == 1u && p[0] == '.') ||
            (len == 2u && p[0] == '.' && p[1] == '.'))
            return false;
        if (!slash) break;
        p = slash + 1;
    }
    return true;
}

void vfs_set_access_log(VFS *vfs, VFSAccessFn fn, void *user) {
    if (!vfs) return;
    /* Under the same lock the callbacks take: taking it waits for a callback
     * already running, so a report can never observe a half-installed pair or
     * call through a pointer that was cleared mid-call. */
    AsyncMutex *lk = (AsyncMutex *)vfs->pak_lock;
    if (lk) async_mutex_lock(lk);
    vfs->access_fn = fn;
    vfs->access_user = fn ? user : NULL;
    if (lk) async_mutex_unlock(lk);
}

void vfs_set_access_log_paused(VFS *vfs, bool paused) {
    if (!vfs) return;
    AsyncMutex *lk = (AsyncMutex *)vfs->pak_lock;
    if (lk) async_mutex_lock(lk);
    vfs->access_paused = paused;
    if (lk) async_mutex_unlock(lk);
}

void vfs_note_access(VFS *vfs, const char *path, VFSAccessSource source, usize size) {
    if (!vfs || !path) return;
    AsyncMutex *lk = (AsyncMutex *)vfs->pak_lock;
    if (lk) async_mutex_lock(lk);
    VFSAccessFn fn = vfs->access_fn;
    if (fn) fn(path, source, size, vfs->access_user);
    if (lk) async_mutex_unlock(lk);
}

/* Successful opens only; serialized because async IO workers open at once.
 * fn and user are read under the lock, so a concurrent vfs_set_access_log
 * waits for this call (and this call never sees a cleared pointer). */
static VFSFile *vfs_report_open(VFS *vfs, const char *path, VFSAccessSource source,
                                VFSFile *f) {
    AsyncMutex *lk = (AsyncMutex *)vfs->pak_lock;
    if (lk) async_mutex_lock(lk);
    VFSAccessFn fn = vfs->access_paused ? NULL : vfs->access_fn;
    if (fn) fn(path, source, f->size, vfs->access_user);
    if (lk) async_mutex_unlock(lk);
    return f;
}

VFSFile *vfs_open(VFS *vfs, const char *path) {
    if (!vfs || !path) return NULL;
    if (!vfs_rel_path_safe(path)) return NULL;

    u32 hash = fnv1a(path);

    for (u32 i = vfs->mount_count; i > 0; i--) {
        u32 mi = i - 1;

        if (vfs->mounts[mi].type == VFS_MOUNT_PAK) {
            /* O(1) hash table lookup with linear probing */
            u32 *table = vfs->mounts[mi].pak_hash_table;
            u32 table_size = vfs->mounts[mi].pak_hash_size;
            if (table && table_size > 0) {
                u32 mask = table_size - 1;
                u32 slot = hash & mask;
                while (table[slot] != UINT32_MAX) {
                    u32 e = table[slot];
                    if (vfs->mounts[mi].pak_entries[e].name_hash == hash) {
                        const char *name = vfs->mounts[mi].pak_names + vfs->mounts[mi].pak_entries[e].name_offset;
                        if (strcmp(name, path) == 0) {
                            PakEntry *pe = &vfs->mounts[mi].pak_entries[e];
                            /* R397: pe->size is file-controlled; reject before the
                             * single-block calloc even when R388 kept it in-range. */
                            if ((u64)pe->size > (u64)VFS_MAX_FILE_BYTES) {
                                LOG_WARN("VFS: pak entry too large (%u bytes): %s",
                                         pe->size, path);
                                return NULL;
                            }
                            /* Single alloc: VFSFile + data */
                            u8 *vfs_block = (u8 *)calloc(1, sizeof(VFSFile) + pe->size);
                            if (!vfs_block) return NULL;
                            VFSFile *f = (VFSFile *)vfs_block;
                            f->data = vfs_block + sizeof(VFSFile);
                            f->size = pe->size;
                            /* R255: the shared pak_fp cursor is mutated by
                             * fseek+fread; async IO workers call this concurrently,
                             * so hold the lock across both to keep each read atomic.
                             * Without it two workers interleave seeks and one reads
                             * another entry's bytes — still passing the size check. */
                            AsyncMutex *lk = (AsyncMutex *)vfs->pak_lock;
                            if (lk) async_mutex_lock(lk);
                            bool pak_ok =
                                fseek(vfs->mounts[mi].pak_fp, pe->data_offset, SEEK_SET) == 0 &&
                                fread(f->data, 1, pe->size, vfs->mounts[mi].pak_fp) == pe->size;
                            if (lk) async_mutex_unlock(lk);
                            if (!pak_ok) {
                                /* R143: bad seek or truncated PAK entry data */
                                free(vfs_block); return NULL;
                            }
                            const u32 *crcs = vfs->mounts[mi].pak_crcs;
                            if (crcs && crc32_compute(f->data, pe->size) != crcs[e]) {
                                /* v2: corrupted entry data is a failed open,
                                 * counted under the same lock as the reads. */
                                if (lk) async_mutex_lock(lk);
                                vfs->crc_failures++;
                                if (lk) async_mutex_unlock(lk);
                                LOG_WARN("VFS: pak entry checksum mismatch: %s", path);
                                free(vfs_block);
                                return NULL;
                            }
                            f->pos = 0;
                            return vfs_report_open(vfs, path, VFS_ACCESS_PAK, f);
                        }
                    }
                    slot = (slot + 1) & mask;
                }
            }
        } else {
            char full[512];
            usize root_len = strlen(vfs->mounts[mi].path);
            usize path_len = strlen(path);
            if (root_len >= sizeof(full) || path_len >= sizeof(full) - root_len - 1u)
                continue;
            memcpy(full, vfs->mounts[mi].path, root_len);
            full[root_len] = '/';
            memcpy(full + root_len + 1u, path, path_len + 1u);
            FILE *fp = fopen(full, "rb");
            if (fp) {
                if (fseek(fp, 0, SEEK_END) != 0) { fclose(fp); return NULL; }
                long fsz = ftell(fp);
                if (fsz < 0) { fclose(fp); return NULL; }
                if ((u64)fsz > (u64)VFS_MAX_FILE_BYTES) {
                    LOG_WARN("VFS: file too large (%ld bytes): %s", fsz, path);
                    fclose(fp);
                    return NULL;
                }
                usize sz = (usize)fsz;
                if (fseek(fp, 0, SEEK_SET) != 0) { fclose(fp); return NULL; }
                /* Single alloc: VFSFile + data */
                u8 *vfs_block = (u8 *)calloc(1, sizeof(VFSFile) + sz);
                if (!vfs_block) { fclose(fp); return NULL; }
                VFSFile *f = (VFSFile *)vfs_block;
                f->data = vfs_block + sizeof(VFSFile);
                f->size = sz;
                if (fread(f->data, 1, sz, fp) != sz) {
                    /* R143: Check fread return — truncated file data */
                    free(vfs_block); fclose(fp); return NULL;
                }
                fclose(fp);
                f->pos = 0;
                return vfs_report_open(vfs, path, VFS_ACCESS_DIR, f);
            }
        }
    }
    return NULL;
}

usize vfs_read(VFSFile *f, void *buf, usize size) {
    if (!f || !f->data) return 0;
    usize avail = f->size - f->pos;
    usize to_read = size < avail ? size : avail;
    memcpy(buf, f->data + f->pos, to_read);
    f->pos += to_read;
    return to_read;
}

i32 vfs_getc(VFSFile *f) {
    if (!f || f->pos >= f->size) return -1;
    return f->data[f->pos++];
}

bool vfs_eof(VFSFile *f) {
    return !f || f->pos >= f->size;
}

void vfs_close(VFSFile *f) {
    if (!f) return;
    free(f); /* single free: VFSFile + data (allocated as one block) */
}

usize vfs_size(VFSFile *f) {
    return f ? f->size : 0;
}

u8 *vfs_read_all(VFS *vfs, const char *path, usize *out_size) {
    VFSFile *f = vfs_open(vfs, path);
    if (!f) {
        if (out_size) *out_size = 0;
        return NULL;
    }
    /* Copy data out: in single-alloc layout, data is freed with vfs_close */
    u8 *data = (u8 *)malloc(f->size != 0u ? f->size : 1u);
    if (data) {
        if (f->size != 0u) memcpy(data, f->data, f->size);
        if (out_size) *out_size = f->size;
    } else {
        /* R353: malloc fail must not leave a stale non-zero *out_size. */
        if (out_size) *out_size = 0;
    }
    vfs_close(f);
    return data;
}

usize vfs_enumerate_pak(VFS *vfs, VFSPakEntryFn fn, void *user) {
    usize visited = 0;
    if (!vfs || !fn) return 0;
    for (u32 mi = 0; mi < vfs->mount_count; mi++) {
        if (vfs->mounts[mi].type != VFS_MOUNT_PAK) continue;
        for (u32 e = 0; e < vfs->mounts[mi].pak_header.entry_count; e++) {
            const PakEntry *pe = &vfs->mounts[mi].pak_entries[e];
            if (pe->name_offset == UINT32_MAX) continue;
            visited++;
            if (!fn(user, vfs->mounts[mi].pak_names + pe->name_offset, pe->size)) {
                return visited;
            }
        }
    }
    return visited;
}

bool vfs_pak_write(const char *path, const VFSPakSource *sources, u32 count) {
    if (!path || (count > 0 && !sources) || count > VFS_MAX_PAK_ENTRIES) return false;
    u64 names_size = 0;
    u64 data_size = 0;
    for (u32 i = 0; i < count; i++) {
        const VFSPakSource *src = &sources[i];
        if (!src->name || src->name[0] == '\0' || (!src->data && src->size > 0)) return false;
        usize len = strlen(src->name);
        if (len >= VFS_MAX_PATH) return false;
        for (u32 j = 0; j < i; j++) {
            if (strcmp(sources[j].name, src->name) == 0) return false;
        }
        names_size += (u64)len + 1u;
        data_size += src->size;
    }
    u64 data_start = (u64)sizeof(PakHeader) + (u64)count * sizeof(PakEntryV2) + names_size;
    if (data_start + data_size > UINT32_MAX) return false;

    char tmp[VFS_MAX_PATH + 8];
    int n = snprintf(tmp, sizeof tmp, "%s.tmp", path);
    if (n < 0 || (usize)n >= sizeof tmp) return false;
    FILE *fp = fopen(tmp, "wb");
    if (!fp) return false;

    PakHeader hdr = { VFS_PAK_MAGIC, VFS_PAK_VERSION, count, (u32)names_size };
    bool ok = fwrite(&hdr, sizeof hdr, 1, fp) == 1;
    u32 name_off = 0;
    u32 data_off = (u32)data_start;
    for (u32 i = 0; ok && i < count; i++) {
        PakEntryV2 e = { fnv1a(sources[i].name), name_off, data_off, sources[i].size,
                         crc32_compute(sources[i].data, sources[i].size) };
        ok = fwrite(&e, sizeof e, 1, fp) == 1;
        name_off += (u32)strlen(sources[i].name) + 1u;
        data_off += sources[i].size;
    }
    for (u32 i = 0; ok && i < count; i++) {
        usize len = strlen(sources[i].name) + 1u;
        ok = fwrite(sources[i].name, 1, len, fp) == len;
    }
    for (u32 i = 0; ok && i < count; i++) {
        if (sources[i].size > 0) {
            ok = fwrite(sources[i].data, 1, sources[i].size, fp) == sources[i].size;
        }
    }
    if (fflush(fp) != 0) ok = false;
    if (fclose(fp) != 0) ok = false;
    /* ISO rename() fails on Windows when the target exists; replace it
     * explicitly there (the packer's MoveFileEx idiom). */
#ifdef _WIN32
    if (ok && !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING)) ok = false;
#else
    if (ok && rename(tmp, path) != 0) ok = false;
#endif
    if (!ok) remove(tmp);
    return ok;
}
