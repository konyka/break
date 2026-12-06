/* verify_pak.c — Verify packer output is VFS-compatible
 *
 * verify_pak <file.pak> <source_dir>
 *   Mounts a .pak file via VFS, reads each entry, and compares
 *   against the original file on disk. Then walks the pak's entries
 *   (vfs_enumerate_pak) and fails on any entry with no regular file at
 *   <source_dir>/<entry>, so a stale or extra entry is caught too.
 *
 * verify_pak --self <file.pak>
 *   Needs no source tree: reads every entry back through vfs_open, which
 *   checks a v2 entry's CRC-32. Exit 0 when all match, 1 when any entry
 *   fails (each is named), the mount dropped entries it cannot serve
 *   ("N entries rejected at mount", e.g. a truncated archive) or the pak
 *   cannot be mounted, 2 for a v1 pak ("no checksums (v1)"). CRC-32
 *   detects corruption; it is not a security check. */
#include <asset/vfs.h>
#include <core/log.h>
#include <platform/platform_fs.h>
#include "pak_tree.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define VERIFY_CHUNK_BYTES (64u * 1024u)

static int verify_file(VFS *vfs, const char *pak_name,
                       const char *disk_path) {
    VFSFile *f = vfs_open(vfs, pak_name);
    if (!f) {
        fprintf(stderr, "FAIL: cannot open '%s' from pak\n", pak_name);
        return 0;
    }

    usize pak_size = vfs_size(f);

    /* Read from disk for comparison */
    FILE *fp = fopen(disk_path, "rb");
    if (!fp) {
        fprintf(stderr, "FAIL: cannot open '%s' on disk\n", disk_path);
        vfs_close(f);
        return 0;
    }
    u64 disk_size;
    if (!platform_file_size(disk_path, &disk_size)) {
        fprintf(stderr, "FAIL: cannot query file size for '%s'\n", disk_path);
        fclose(fp);
        vfs_close(f);
        return 0;
    }

    if ((u64)pak_size != disk_size) {
        fprintf(stderr, "FAIL: size mismatch for '%s' (pak=%zu, disk=%llu)\n",
                pak_name, pak_size, (unsigned long long)disk_size);
        fclose(fp);
        vfs_close(f);
        return 0;
    }

    u8 *disk_buf = malloc(VERIFY_CHUNK_BYTES);
    u8 *pak_buf = malloc(VERIFY_CHUNK_BYTES);
    if (!disk_buf || !pak_buf) {
        fprintf(stderr, "FAIL: chunk buffer malloc failed for '%s'\n", pak_name);
        free(disk_buf);
        free(pak_buf);
        fclose(fp);
        vfs_close(f);
        return 0;
    }

    int match = 1;
    usize remaining = pak_size;
    while (remaining > 0) {
        usize chunk = remaining < VERIFY_CHUNK_BYTES ? remaining : VERIFY_CHUNK_BYTES;
        if (fread(disk_buf, 1, chunk, fp) != chunk) {
            fprintf(stderr, "FAIL: short read on disk for '%s'\n", disk_path);
            match = 0;
            break;
        }
        usize nread = vfs_read(f, pak_buf, chunk);
        if (nread != chunk) {
            fprintf(stderr, "FAIL: short read for '%s' (%zu/%zu)\n",
                    pak_name, nread, chunk);
            match = 0;
            break;
        }
        if (memcmp(disk_buf, pak_buf, chunk) != 0) {
            fprintf(stderr, "FAIL: content mismatch for '%s'\n", pak_name);
            match = 0;
            break;
        }
        remaining -= chunk;
    }

    if (match) printf("OK: '%s' (%zu bytes) matches\n", pak_name, pak_size);

    free(disk_buf);
    free(pak_buf);
    fclose(fp);
    vfs_close(f);
    return match;
}

typedef struct {
    VFS *vfs;
    int all_ok;
} VerifyWalk;

static void verify_walk_file(const char *rel, const char *full, void *user) {
    VerifyWalk *walk = (VerifyWalk *)user;
    if (!verify_file(walk->vfs, rel, full)) walk->all_ok = 0;
}

static void verify_walk_error(PakTreeErrorKind kind, const char *operation,
                              const char *path, void *user) {
    VerifyWalk *walk = (VerifyWalk *)user;
    (void)operation;
    switch (kind) {
    case PAK_TREE_ERROR_OPEN:
        fprintf(stderr, "FAIL: cannot scan '%s'\n", path);
        break;
    case PAK_TREE_ERROR_PATH:
        fprintf(stderr, "FAIL: path too long under '%s'\n", path);
        break;
    case PAK_TREE_ERROR_ENUM:
        fprintf(stderr, "FAIL: cannot enumerate '%s'\n", path);
        break;
    case PAK_TREE_ERROR_STAT:
        fprintf(stderr, "FAIL: cannot classify '%s'\n", path);
        break;
    }
    walk->all_ok = 0;
}

/* Every traversal failure (OPEN, PATH, ENUM, STAT) and every file compare
 * failure makes verification fail. */
static int verify_dir(VFS *vfs, const char *base_dir, const char *rel_prefix) {
    VerifyWalk walk = { vfs, 1 };
    pak_tree_walk(base_dir, rel_prefix, verify_walk_file, verify_walk_error, &walk);
    return walk.all_ok;
}

typedef struct {
    const char *src_dir;
    unsigned    entries;
    int         all_ok;
} OrphanScan;

static bool check_entry_has_source(void *user, const char *path, u32 size) {
    OrphanScan *scan = (OrphanScan *)user;
    char full[1024];
    int ret = snprintf(full, sizeof(full), "%s/%s", scan->src_dir, path);
    (void)size;
    scan->entries++;
    if (ret < 0 || (size_t)ret >= sizeof(full)) {
        fprintf(stderr, "FAIL: path too long for pak entry '%s'\n", path);
        scan->all_ok = 0;
        return true;
    }
    u64 source_size;
    bool is_file = platform_file_size(full, &source_size);
    if (!is_file) {
        fprintf(stderr, "FAIL: pak entry '%s' has no source file\n", path);
        scan->all_ok = 0;
    }
    return true;
}

typedef struct {
    VFS     *vfs;
    unsigned entries;
    unsigned unreadable;
    unsigned checksum_failures;
} SelfCheck;

static bool self_check_entry(void *user, const char *path, u32 size) {
    SelfCheck *check = (SelfCheck *)user;
    u32 crc_before = vfs_crc_failures(check->vfs);
    VFSFile *f = vfs_open(check->vfs, path);
    check->entries++;
    if (f) {
        printf("OK: '%s' (%u bytes)\n", path, (unsigned)size);
        vfs_close(f);
    } else {
        if (vfs_crc_failures(check->vfs) != crc_before) {
            fprintf(stderr, "FAIL: checksum mismatch for '%s'\n", path);
            check->checksum_failures++;
        } else {
            fprintf(stderr, "FAIL: cannot read '%s' from pak\n", path);
            check->unreadable++;
        }
    }
    return true;
}

static int verify_self(const char *pak_path) {
    VFS *vfs = vfs_create();
    VFSMountId id = vfs ? vfs_mount_pak_priority(vfs, pak_path, 0) : 0u;
    if (!id) {
        fprintf(stderr, "FAIL: cannot mount pak '%s'\n", pak_path);
        vfs_destroy(vfs);
        return 1;
    }
    if (vfs_pak_version(vfs, id) < VFS_PAK_VERSION) {
        printf("'%s': no checksums (v1)\n", pak_path);
        vfs_destroy(vfs);
        return 2;
    }
    SelfCheck check = { vfs, 0u, 0u, 0u };
    (void)vfs_enumerate_pak(vfs, self_check_entry, &check);
    u32 rejected = vfs_pak_rejected_entries(vfs, id);
    printf("%u entries, %u checksum failures\n", check.entries, check.checksum_failures);
    if (rejected) printf("%u entries rejected at mount\n", (unsigned)rejected);
    vfs_destroy(vfs);
    if (check.checksum_failures || check.unreadable || rejected) {
        printf("\nVerification FAILED!\n");
        return 1;
    }
    printf("\nAll entries verified successfully!\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 3 && strcmp(argv[1], "--self") == 0) return verify_self(argv[2]);
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <file.pak> <source_dir>\n"
                        "       %s --self <file.pak>\n", argv[0], argv[0]);
        return 1;
    }

    const char *pak_path  = argv[1];
    const char *src_dir   = argv[2];

    VFS *vfs = vfs_create();
    if (!vfs_mount_pak(vfs, pak_path)) {
        fprintf(stderr, "FAIL: cannot mount pak '%s'\n", pak_path);
        vfs_destroy(vfs);
        return 1;
    }

    int all_ok = verify_dir(vfs, src_dir, "");
    OrphanScan scan = { src_dir, 0u, 1 };
    (void)vfs_enumerate_pak(vfs, check_entry_has_source, &scan);
    if (!scan.all_ok) all_ok = 0;
    printf("%u pak entries\n", scan.entries);

    vfs_destroy(vfs);

    if (all_ok) {
        printf("\nAll files verified successfully!\n");
        return 0;
    } else {
        printf("\nVerification FAILED!\n");
        return 1;
    }
}
