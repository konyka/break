/* test_vfs.c — VFS virtual file system unit tests
 *
 * Tests cover:
 *   - vfs_create / vfs_destroy lifecycle
 *   - Directory mount + file read
 *   - vfs_read / vfs_getc / vfs_eof / vfs_size / vfs_read_all
 *   - PAK binary format: write a synthetic PAK, mount and read files
 *   - Mount priority (later mount overrides earlier; explicit priorities)
 *   - Mount handles: vfs_unmount, stale ids, table compaction
 *   - PAK v2 per-entry CRC-32 (tamper detection) and v1 compatibility
 *   - Null / edge-case argument handling
 *   - Mount limit (VFS_MAX_MOUNTS)
 */

#include "test_framework.h"
#include <asset/vfs.h>
#include <core/crc32.h>
#include <errno.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(_WIN32)
#include <direct.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

/* R444: per-pid /tmp paths — parallel ctest trees raced on the fixed names.
 * Function-backed so the macros below keep working at every use site;
 * static buffers, single-threaded tests only. */
static const char *vfs_tmp_dir(void)
{
    static char b[128];
    return test_tmp(b, sizeof b, "test_vfs_dir");
}
static const char *vfs_tmp_file(void)
{
    static char b[160];
    snprintf(b, sizeof b, "%s/hello.txt", vfs_tmp_dir());
    return b;
}
static const char *vfs_tmp_pak(void)
{
    static char b[128];
    return test_tmp(b, sizeof b, "test_vfs.pak");
}

#define TMP_DIR  vfs_tmp_dir()
#define TMP_FILE vfs_tmp_file()
#define TMP_PAK  vfs_tmp_pak()

static void make_tmp_file(const char *path, const char *content)
{
    FILE *fp = fopen(path, "wb");
    if (fp) {
        fwrite(content, 1, strlen(content), fp);
        fclose(fp);
    }
}

static void ensure_dir(const char *path)
{
    TEST_MKDIR(path);
}

#if !defined(_WIN32)
static bool make_deep_dir(char *dir, usize cap, char *base, usize base_cap,
                          usize target_len) {
    test_tmp(base, base_cap, "r476_vfs_root");
    for (char *c = base; *c; c++) if (*c == '\\') *c = '/';
    if (TEST_MKDIR(base) != 0) return false;
    int n = snprintf(dir, cap, "%s", base);
    if (n < 0 || (usize)n >= cap || (usize)n > target_len) return false;
    usize win_cap = 230u;
    while ((usize)n < target_len && (usize)n < win_cap) {
        usize remaining = target_len - (usize)n;
        if (remaining < 2) return false;
        usize part_len = remaining - 1;
        if (part_len > 80) part_len = 80;
        dir[n++] = '/';
        memset(dir + n, 'a', part_len);
        n += (int)part_len;
        dir[n] = '\0';
        if (TEST_MKDIR(dir) != 0) return false;
    }
    return true;
}

static void remove_deep_dir(char *dir, const char *base) {
    for (;;) {
        TEST_RMDIR(dir);
        if (strcmp(dir, base) == 0) break;
        char *slash = strrchr(dir, '/');
        if (!slash) break;
        *slash = '\0';
    }
}

static bool make_truncation_prefix(char *rel, usize rel_len,
                                   const char *root, char *absolute, usize absolute_cap) {
    usize pos = 0;
    const usize root_len = strlen(root);
    if (root_len >= absolute_cap) return false;
    while (rel_len - pos > 1) {
        usize part_len = rel_len - pos - 2;
        if (part_len > 80) part_len = 80;
        if (part_len == 0) return false;
        memset(rel + pos, 'b', part_len);
        pos += part_len;
        rel[pos++] = '/';
        int n = snprintf(absolute, absolute_cap, "%s/%.*s", root, (int)(pos - 1), rel);
        if (n < 0 || (usize)n >= absolute_cap) return false;
        if (TEST_MKDIR(absolute) != 0) {
            /* _mkdir fails with ENOENT when the parent was too long for the
             * Win32 260-char path limit; there is no parent, so return false
             * (the test expects the join to be rejected at the same point). */
            if (errno == ENOENT) return false;
        }
    }
    rel[pos++] = 'x';
    rel[pos] = '\0';
    int n = snprintf(absolute, absolute_cap, "%s/%s", root, rel);
    return n >= 0 && (usize)n < absolute_cap;
}
#endif

/* Replicate fnv1a from vfs.c for PAK hash test */
static u32 test_fnv1a(const char *str)
{
    u32 hash = 2166136261u;
    while (*str) {
        hash ^= (u8)*str++;
        hash *= 16777619u;
    }
    return hash;
}

/* ------------------------------------------------------------------ */
/* tests                                                               */
/* ------------------------------------------------------------------ */

TEST(vfs_create_destroy)
{
    VFS *vfs = vfs_create();
    ASSERT_TRUE(vfs != NULL);
    vfs_destroy(vfs);  /* should not crash */
}

TEST(vfs_destroy_null)
{
    vfs_destroy(NULL);  /* must be safe */
}

TEST(vfs_mount_dir_basic)
{
    ensure_dir(TMP_DIR);
    make_tmp_file(TMP_FILE, "hello vfs");

    VFS *vfs = vfs_create();
    bool ok = vfs_mount_dir(vfs, TMP_DIR);
    ASSERT_TRUE(ok);
    vfs_destroy(vfs);
}

TEST(vfs_mount_dir_null_vfs)
{
    /* NOTE: vfs_mount_dir does not check dir_path==NULL (engine bug),
     * so we only test vfs==NULL here. */
    ASSERT_TRUE(!vfs_mount_dir(NULL, "/tmp"));
}

/* R475: the mount root is persisted in VFS_MAX_PATH bytes; accepting a
 * longer value would redirect every later relative lookup to its prefix. */
TEST(vfs_mount_dir_rejects_path_truncation)
{
    char path[VFS_MAX_PATH + 1u];
    memset(path, 'x', sizeof(path) - 1u);
    path[sizeof(path) - 1u] = '\0';

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_FALSE(vfs_mount_dir(vfs, path));
    ASSERT_EQ(vfs->mount_count, 0u);
    vfs_destroy(vfs);
}

TEST(vfs_open_read_dir)
{
    ensure_dir(TMP_DIR);
    make_tmp_file(TMP_FILE, "hello vfs");

    VFS *vfs = vfs_create();
    vfs_mount_dir(vfs, TMP_DIR);

    VFSFile *f = vfs_open(vfs, "hello.txt");
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(vfs_size(f), (usize)9);

    char buf[32] = {0};
    usize n = vfs_read(f, buf, sizeof(buf));
    ASSERT_EQ(n, (usize)9);
    ASSERT_TRUE(memcmp(buf, "hello vfs", 9) == 0);

    vfs_close(f);
    vfs_destroy(vfs);
}

/* R476: vfs_open combines a persisted mount root and caller path in full[512].
 * A join that truncates must not open an existing file named by that prefix. */
TEST(vfs_open_rejects_join_path_truncation)
{
#if defined(_WIN32)
    return;
#else
    char base[128], root[512];
    ASSERT_TRUE(make_deep_dir(root, sizeof(root), base, sizeof(base), 230));
    usize prefix_len = 510u - strlen(root);
    char rel[512], prefix_file[1024], requested[512];
    ASSERT_TRUE(make_truncation_prefix(rel, prefix_len, root, prefix_file, sizeof(prefix_file)));
    make_tmp_file(prefix_file, "wrong file");
    memcpy(requested, rel, prefix_len);
    memcpy(requested + prefix_len, "_real", sizeof("_real"));

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_dir(vfs, root));
    ASSERT_TRUE(vfs_open(vfs, requested) == NULL);
    vfs_destroy(vfs);

    remove(prefix_file);
    remove_deep_dir(prefix_file, root);
    remove_deep_dir(root, base);
#endif
}

TEST(vfs_open_nonexistent)
{
    ensure_dir(TMP_DIR);
    VFS *vfs = vfs_create();
    vfs_mount_dir(vfs, TMP_DIR);

    VFSFile *f = vfs_open(vfs, "no_such_file.txt");
    ASSERT_TRUE(f == NULL);

    vfs_destroy(vfs);
}

TEST(vfs_open_null_vfs)
{
    VFSFile *f = vfs_open(NULL, "foo.txt");
    ASSERT_TRUE(f == NULL);
}

TEST(vfs_getc_eof)
{
    ensure_dir(TMP_DIR);
    make_tmp_file(TMP_FILE, "AB");

    VFS *vfs = vfs_create();
    vfs_mount_dir(vfs, TMP_DIR);

    VFSFile *f = vfs_open(vfs, "hello.txt");
    ASSERT_TRUE(f != NULL);
    ASSERT_TRUE(!vfs_eof(f));

    i32 c1 = vfs_getc(f);
    ASSERT_EQ(c1, (i32)'A');
    i32 c2 = vfs_getc(f);
    ASSERT_EQ(c2, (i32)'B');
    ASSERT_TRUE(vfs_eof(f));
    ASSERT_EQ(vfs_getc(f), -1);  /* past end */

    vfs_close(f);
    vfs_destroy(vfs);
}

TEST(vfs_read_all_helper)
{
    ensure_dir(TMP_DIR);
    make_tmp_file(TMP_FILE, "all data");

    VFS *vfs = vfs_create();
    vfs_mount_dir(vfs, TMP_DIR);

    usize sz = 0;
    u8 *data = vfs_read_all(vfs, "hello.txt", &sz);
    ASSERT_TRUE(data != NULL);
    ASSERT_EQ(sz, (usize)8);
    ASSERT_TRUE(memcmp(data, "all data", 8) == 0);
    free(data);

    vfs_destroy(vfs);
}

TEST(vfs_read_all_empty_file)
{
    ensure_dir(TMP_DIR);
    char empty_path[160];
    snprintf(empty_path, sizeof(empty_path), "%s/empty.bin", TMP_DIR);
    FILE *fp = fopen(empty_path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fclose(fp), 0);

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_dir(vfs, TMP_DIR));
    usize size = 99;
    u8 *data = vfs_read_all(vfs, "empty.bin", &size);
    bool dir_ok = data != NULL && size == 0u;
    free(data);
    vfs_destroy(vfs);

    char pak_path[160];
    test_tmp(pak_path, sizeof(pak_path), "test_vfs_empty.pak");
    const VFSPakSource source = {"empty.bin", NULL, 0};
    ASSERT_TRUE(vfs_pak_write(pak_path, &source, 1));
    vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_pak(vfs, pak_path));
    size = 99;
    data = vfs_read_all(vfs, "empty.bin", &size);
    bool pak_ok = data != NULL && size == 0u;
    free(data);
    vfs_destroy(vfs);

    ASSERT_EQ(remove(empty_path), 0);
    ASSERT_EQ(remove(pak_path), 0);
    ASSERT_TRUE(dir_ok);
    ASSERT_TRUE(pak_ok);
}

TEST(vfs_read_all_nonexistent)
{
    ensure_dir(TMP_DIR);
    VFS *vfs = vfs_create();
    vfs_mount_dir(vfs, TMP_DIR);

    usize sz = 99;
    u8 *data = vfs_read_all(vfs, "missing.txt", &sz);
    ASSERT_TRUE(data == NULL);

    vfs_destroy(vfs);
}

TEST(vfs_read_null_file)
{
    char buf[8];
    ASSERT_EQ(vfs_read(NULL, buf, sizeof(buf)), (usize)0);
    ASSERT_EQ(vfs_size(NULL), (usize)0);
    ASSERT_TRUE(vfs_eof(NULL));  /* null => treated as EOF */
}

TEST(vfs_mount_priority)
{
    /* Two directories: second mount overrides first for same filename */
    char dir_a[128], dir_b[128]; /* R444: per-pid paths */
    char file_a[160], file_b[160];
    test_tmp(dir_a, sizeof dir_a, "test_vfs_a");
    test_tmp(dir_b, sizeof dir_b, "test_vfs_b");
    snprintf(file_a, sizeof file_a, "%s/data.txt", dir_a);
    snprintf(file_b, sizeof file_b, "%s/data.txt", dir_b);
    const char *DIR_A = dir_a;
    const char *DIR_B = dir_b;
    ensure_dir(DIR_A);
    ensure_dir(DIR_B);

    make_tmp_file(file_a, "from_A");
    make_tmp_file(file_b, "from_B");

    VFS *vfs = vfs_create();
    vfs_mount_dir(vfs, DIR_A);
    vfs_mount_dir(vfs, DIR_B);

    VFSFile *f = vfs_open(vfs, "data.txt");
    ASSERT_TRUE(f != NULL);

    char buf[16] = {0};
    vfs_read(f, buf, sizeof(buf));
    /* Later mount (DIR_B) should win */
    ASSERT_TRUE(memcmp(buf, "from_B", 6) == 0);

    vfs_close(f);
    vfs_destroy(vfs);
    remove(file_a);
    remove(file_b);
    TEST_RMDIR(dir_a);
    TEST_RMDIR(dir_b);
}

/* R397: DIR mount had no max file size — ftell → calloc entire file. */
TEST(vfs_dir_rejects_oversized_file)
{
    ensure_dir(TMP_DIR);
    char big_path[160]; /* R444: per-pid path */
    snprintf(big_path, sizeof big_path, "%s/huge.bin", TMP_DIR);
    FILE *f = fopen(big_path, "wb");
    ASSERT_NOT_NULL(f);
#if defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 200112L
    ASSERT_TRUE(ftruncate(fileno(f), (off_t)VFS_MAX_FILE_BYTES + 1) == 0);
#else
    if (fseek(f, (long)VFS_MAX_FILE_BYTES, SEEK_SET) == 0) fputc('x', f);
#endif
    fclose(f);

    /* QNX qnx6 ftruncate "succeeds" but provisions only what the filesystem
     * has free, so on a small /tmp the file can land at or below
     * VFS_MAX_FILE_BYTES — the vfs would then correctly accept it. Only
     * assert the rejection when the >MAX precondition actually holds. */
    {
        struct stat st;
        if (stat(big_path, &st) != 0 || st.st_size <= (off_t)VFS_MAX_FILE_BYTES) {
            remove(big_path);
            vfs_destroy(vfs_create());
            return;
        }
    }

    VFS *vfs = vfs_create();
    ASSERT_TRUE(vfs_mount_dir(vfs, TMP_DIR));
    ASSERT_TRUE(vfs_open(vfs, "huge.bin") == NULL);

    usize sz = 99;
    u8 *data = vfs_read_all(vfs, "huge.bin", &sz);
    ASSERT_TRUE(data == NULL);
    ASSERT_EQ(sz, (usize)0);

    vfs_destroy(vfs);
    remove(big_path);
}

TEST(vfs_pak_format)
{
    /* Build a minimal PAK file in memory and write to disk:
     *   PakHeader { magic, version, entry_count=1, name_table_size }
     *   PakEntry[1]
     *   name_table: "greet.txt\0"
     *   data: "PAK DATA!"
     */
    const char *fname   = "greet.txt";
    const char *content = "PAK DATA!";
    u32 fname_len       = (u32)strlen(fname) + 1;   /* include NUL */
    u32 content_len     = (u32)strlen(content);

    PakHeader hdr;
    hdr.magic          = VFS_PAK_MAGIC;
    hdr.version        = VFS_PAK_VERSION_V1;
    hdr.entry_count    = 1;
    hdr.name_table_size = fname_len;

    u32 name_table_off = (u32)(sizeof(PakHeader) + sizeof(PakEntry));
    u32 data_off       = name_table_off + fname_len;

    PakEntry entry;
    entry.name_hash   = test_fnv1a(fname);
    entry.name_offset = 0;
    entry.data_offset = data_off;
    entry.size        = content_len;

    FILE *fp = fopen(TMP_PAK, "wb");
    ASSERT_TRUE(fp != NULL);
    fwrite(&hdr,   sizeof(hdr),   1, fp);
    fwrite(&entry, sizeof(entry), 1, fp);
    fwrite(fname,  1, fname_len,     fp);
    fwrite(content, 1, content_len,  fp);
    fclose(fp);

    /* Mount and read */
    VFS *vfs = vfs_create();
    bool ok = vfs_mount_pak(vfs, TMP_PAK);
    ASSERT_TRUE(ok);

    VFSFile *f = vfs_open(vfs, "greet.txt");
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(vfs_size(f), (usize)content_len);

    char buf[32] = {0};
    vfs_read(f, buf, sizeof(buf));
    ASSERT_TRUE(memcmp(buf, content, content_len) == 0);

    vfs_close(f);
    vfs_destroy(vfs);
}

/* The allocation sentinel must prevent an overread, not turn a truncated name
 * table entry into a valid path.  Malformed entries remain lookup misses. */
TEST(vfs_pak_unterminated_name_is_miss)
{
    const char *fname = "greet.txt";
    const char *content = "PAK DATA!";
    u32 fname_len = (u32)strlen(fname);  /* deliberately excludes NUL */
    u32 content_len = (u32)strlen(content);
    u32 data_off = (u32)(sizeof(PakHeader) + sizeof(PakEntry)) + fname_len;

    PakHeader hdr = { .magic = VFS_PAK_MAGIC, .version = VFS_PAK_VERSION_V1,
                      .entry_count = 1, .name_table_size = fname_len };
    PakEntry entry = { .name_hash = test_fnv1a(fname), .name_offset = 0,
                       .data_offset = data_off, .size = content_len };

    FILE *fp = fopen(TMP_PAK, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&hdr, sizeof(hdr), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&entry, sizeof(entry), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(fname, 1, fname_len, fp), (usize)fname_len);
    ASSERT_EQ(fwrite(content, 1, content_len, fp), (usize)content_len);
    ASSERT_EQ(fclose(fp), 0);

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_pak(vfs, TMP_PAK));
    ASSERT_TRUE(vfs_open(vfs, fname) == NULL);
    vfs_destroy(vfs);
}

/* R388: writes a one-entry PAK whose header/entry fields can be overridden, so
 * the bounds checks in vfs_mount_pak can be driven directly. Layout matches
 * vfs_pak_format above. */
static void write_pak_with(u32 entry_count, u32 name_table_size,
                           u32 entry_data_offset, u32 entry_size)
{
    const char *fname   = "greet.txt";
    const char *content = "PAK DATA!";
    u32 fname_len       = (u32)strlen(fname) + 1;
    u32 content_len     = (u32)strlen(content);

    PakHeader hdr = { .magic = VFS_PAK_MAGIC, .version = VFS_PAK_VERSION_V1,
                      .entry_count = entry_count, .name_table_size = name_table_size };
    PakEntry entry = { .name_hash = test_fnv1a(fname), .name_offset = 0,
                       .data_offset = entry_data_offset, .size = entry_size };

    FILE *fp = fopen(TMP_PAK, "wb");
    if (!fp) return;
    fwrite(&hdr,    sizeof(hdr),   1, fp);
    fwrite(&entry,  sizeof(entry), 1, fp);
    fwrite(fname,   1, fname_len,    fp);
    fwrite(content, 1, content_len,  fp);
    fclose(fp);
}

/* R388: name_table_size == UINT32_MAX made `name_table_size + 1` wrap to 0 in
 * u32, so calloc handed back a minimal block and the following fread wrote the
 * rest of the file into it — a heap buffer overflow with attacker-controlled
 * bytes. Found by fuzz_vfs_pak. */
TEST(vfs_pak_name_table_size_overflow_rejected)
{
    write_pak_with(1, UINT32_MAX, (u32)(sizeof(PakHeader) + sizeof(PakEntry)) + 10u, 9);

    VFS *vfs = vfs_create();
    ASSERT_TRUE(!vfs_mount_pak(vfs, TMP_PAK));
    vfs_destroy(vfs);
}

/* R388: the entry table must fit in the bytes following the header. Pre-fix this
 * was also rejected, but only after a multi-gigabyte calloc that entry_count
 * alone sized; this pins the cheap rejection so the bound cannot be dropped. */
TEST(vfs_pak_entry_count_bounded_by_file_size)
{
    write_pak_with(VFS_MAX_PAK_ENTRIES + 1u, 10,
                   (u32)(sizeof(PakHeader) + sizeof(PakEntry)) + 10u, 9);

    VFS *vfs = vfs_create();
    ASSERT_TRUE(!vfs_mount_pak(vfs, TMP_PAK));
    vfs_destroy(vfs);
}

/* R412: PAKs are generated by tools/packer.c, which caps files at 4096 entries.
 * Mounting larger external archives used to size metadata allocations directly
 * from the header before any application path opened a file. */
TEST(vfs_pak_entry_count_above_tool_cap_rejected)
{
    u32 name_len = (u32)strlen("greet.txt") + 1u;
    write_pak_with(VFS_MAX_PAK_ENTRIES + 1u, name_len,
                   (u32)(sizeof(PakHeader) + sizeof(PakEntry)) + name_len, 9u);

    VFS *vfs = vfs_create();
    ASSERT_TRUE(!vfs_mount_pak(vfs, TMP_PAK));
    vfs_destroy(vfs);
}

/* R388: an entry claiming data past EOF must not be openable. As above the
 * pre-fix result was also NULL, but only after vfs_open sized a ~4 GiB calloc
 * from entry->size; this pins the miss so the range check cannot be dropped. */
TEST(vfs_pak_entry_data_past_eof_is_miss)
{
    u32 name_len = (u32)strlen("greet.txt") + 1u;
    write_pak_with(1, name_len, (u32)(sizeof(PakHeader) + sizeof(PakEntry)) + name_len,
                   0xFFFFFF00u);

    VFS *vfs = vfs_create();
    /* The header itself is consistent, so the mount succeeds; the lying entry is
     * simply not reachable. */
    ASSERT_TRUE(vfs_mount_pak(vfs, TMP_PAK));
    ASSERT_TRUE(vfs_open(vfs, "greet.txt") == NULL);
    vfs_destroy(vfs);
}

typedef struct {
    char names[4][32];
    u32  sizes[4];
    int  count;
    int  stop_after;
} PakEnumSeen;

static bool pak_enum_collect(void *user, const char *path, u32 size)
{
    PakEnumSeen *seen = (PakEnumSeen *)user;
    if (seen->count < 4) {
        snprintf(seen->names[seen->count], sizeof seen->names[0], "%s", path);
        seen->sizes[seen->count] = size;
    }
    seen->count++;
    return seen->stop_after == 0 || seen->count < seen->stop_after;
}

static bool pak_enum_collect_count(void *user, const char *path, u32 size)
{
    (void)user;
    (void)path;
    (void)size;
    return true;
}

/* Two entries: "a.txt" valid, "bad.txt" claiming data past EOF. Enumeration
 * lists only what vfs_open can actually serve, in entry order. */
TEST(vfs_enumerate_pak_lists_valid_entries_only)
{
    const char names[] = "a.txt\0bad.txt\0";
    u32 names_len = (u32)sizeof(names) - 1u;
    const char *content = "AAAA";
    u32 data_off = (u32)(sizeof(PakHeader) + 2u * sizeof(PakEntry)) + names_len;
    PakHeader hdr = { .magic = VFS_PAK_MAGIC, .version = VFS_PAK_VERSION_V1,
                      .entry_count = 2, .name_table_size = names_len };
    PakEntry e[2] = {
        { .name_hash = test_fnv1a("a.txt"), .name_offset = 0,
          .data_offset = data_off, .size = 4 },
        { .name_hash = test_fnv1a("bad.txt"), .name_offset = 6,
          .data_offset = data_off, .size = 4096 },
    };
    FILE *fp = fopen(TMP_PAK, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&hdr, sizeof hdr, 1, fp), (usize)1);
    ASSERT_EQ(fwrite(e, sizeof e[0], 2, fp), (usize)2);
    ASSERT_EQ(fwrite(names, 1, names_len, fp), (usize)names_len);
    ASSERT_EQ(fwrite(content, 1, 4, fp), (usize)4);
    ASSERT_EQ(fclose(fp), 0);

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_dir(vfs, TMP_DIR));
    ASSERT_TRUE(vfs_mount_pak(vfs, TMP_PAK));

    PakEnumSeen seen;
    memset(&seen, 0, sizeof seen);
    ASSERT_EQ(vfs_enumerate_pak(vfs, pak_enum_collect, &seen), (usize)1);
    ASSERT_EQ(seen.count, 1);
    ASSERT_STR_EQ(seen.names[0], "a.txt");
    ASSERT_EQ(seen.sizes[0], 4u);
    ASSERT_TRUE(vfs_open(vfs, "bad.txt") == NULL);

    /* a second mount of the same pak: entries are visited per mount */
    ASSERT_TRUE(vfs_mount_pak(vfs, TMP_PAK));
    memset(&seen, 0, sizeof seen);
    ASSERT_EQ(vfs_enumerate_pak(vfs, pak_enum_collect, &seen), (usize)2);
    memset(&seen, 0, sizeof seen);
    seen.stop_after = 1;
    ASSERT_EQ(vfs_enumerate_pak(vfs, pak_enum_collect, &seen), (usize)1);

    ASSERT_EQ(vfs_enumerate_pak(NULL, pak_enum_collect, &seen), (usize)0);
    ASSERT_EQ(vfs_enumerate_pak(vfs, NULL, &seen), (usize)0);
    vfs_destroy(vfs);
}

typedef struct AccessRecord {
    char paths[8][64];
    VFSAccessSource sources[8];
    usize sizes[8];
    u32 count;
} AccessRecord;

static void record_access(const char *path, VFSAccessSource source, usize size, void *user)
{
    AccessRecord *r = (AccessRecord *)user;
    if (r->count < 8u) {
        snprintf(r->paths[r->count], sizeof(r->paths[0]), "%s", path);
        r->sources[r->count] = source;
        r->sizes[r->count] = size;
    }
    r->count++;
}

/* The access hook sees every successful open (dir and pak mounts, and
 * vfs_read_all), never a failed one, and stops after being cleared. */
TEST(vfs_access_hook_reports_successful_opens_only)
{
    const VFSPakSource src[] = {
        { "lua/init.lua", "return 1", 8 },
    };
    AccessRecord rec;
    memset(&rec, 0, sizeof(rec));
    ASSERT_TRUE(vfs_pak_write(TMP_PAK, src, 1));
    TEST_MKDIR(TMP_DIR);
    make_tmp_file(TMP_FILE, "Hello");
    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_dir(vfs, TMP_DIR));
    ASSERT_TRUE(vfs_mount_pak(vfs, TMP_PAK));
    vfs_set_access_log(vfs, record_access, &rec);
    VFSFile *f = vfs_open(vfs, "hello.txt");
    ASSERT_NOT_NULL(f);
    vfs_close(f);
    usize n = 0;
    u8 *data = vfs_read_all(vfs, "lua/init.lua", &n);
    ASSERT_NOT_NULL(data);
    free(data);
    ASSERT_TRUE(vfs_open(vfs, "missing.txt") == NULL);
    ASSERT_TRUE(vfs_open(vfs, "../escape.txt") == NULL);
    ASSERT_EQ(rec.count, 2u);
    ASSERT_STR_EQ(rec.paths[0], "hello.txt");
    ASSERT_EQ(rec.sources[0], VFS_ACCESS_DIR);
    ASSERT_EQ(rec.sizes[0], (usize)5);
    ASSERT_STR_EQ(rec.paths[1], "lua/init.lua");
    ASSERT_EQ(rec.sources[1], VFS_ACCESS_PAK);
    ASSERT_EQ(rec.sizes[1], (usize)8);
    vfs_note_access(vfs, "direct.bin", VFS_ACCESS_DIR, 3u);
    ASSERT_EQ(rec.count, 3u);
    ASSERT_STR_EQ(rec.paths[2], "direct.bin");
    ASSERT_EQ(rec.sizes[2], (usize)3);
    rec.count = 2u;
    vfs_set_access_log(vfs, NULL, &rec);
    vfs_note_access(vfs, "direct.bin", VFS_ACCESS_DIR, 3u);
    vfs_note_access(NULL, "direct.bin", VFS_ACCESS_DIR, 3u);
    f = vfs_open(vfs, "hello.txt");
    ASSERT_NOT_NULL(f);
    vfs_close(f);
    ASSERT_EQ(rec.count, 2u);
    vfs_set_access_log(NULL, record_access, &rec);
    vfs_destroy(vfs);
    remove(TMP_FILE);
    TEST_RMDIR(TMP_DIR);
    remove(TMP_PAK);
}

TEST(vfs_pak_write_round_trips_through_mount)
{
    const VFSPakSource src[] = {
        { "scenes/main.bscn", "SCENE", 5 },
        { "empty.txt", NULL, 0 },
        { "lua/init.lua", "return 1", 8 },
    };
    ASSERT_TRUE(vfs_pak_write(TMP_PAK, src, 3));

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_pak(vfs, TMP_PAK));
    usize n = 0;
    u8 *data = vfs_read_all(vfs, "lua/init.lua", &n);
    ASSERT_NOT_NULL(data);
    ASSERT_EQ(n, (usize)8);
    ASSERT_TRUE(memcmp(data, "return 1", 8) == 0);
    free(data);
    VFSFile *f = vfs_open(vfs, "empty.txt");
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(vfs_size(f), (usize)0);
    vfs_close(f);

    PakEnumSeen seen;
    memset(&seen, 0, sizeof seen);
    ASSERT_EQ(vfs_enumerate_pak(vfs, pak_enum_collect, &seen), (usize)3);
    ASSERT_STR_EQ(seen.names[0], "scenes/main.bscn");
    ASSERT_STR_EQ(seen.names[2], "lua/init.lua");
    ASSERT_EQ(seen.sizes[0], 5u);
    vfs_destroy(vfs);
}

TEST(vfs_pak_write_rejects_bad_input_without_leaving_a_file)
{
    char path[512];
    test_tmp(path, sizeof path, "vfs_pak_write_bad.pak");
    remove(path);
    const VFSPakSource dup[] = { { "a", "x", 1 }, { "a", "y", 1 } };
    ASSERT_FALSE(vfs_pak_write(path, dup, 2));
    const VFSPakSource empty_name[] = { { "", "x", 1 } };
    ASSERT_FALSE(vfs_pak_write(path, empty_name, 1));
    const VFSPakSource null_name[] = { { NULL, "x", 1 } };
    ASSERT_FALSE(vfs_pak_write(path, null_name, 1));
    const VFSPakSource null_data[] = { { "a", NULL, 3 } };
    ASSERT_FALSE(vfs_pak_write(path, null_data, 1));
    ASSERT_FALSE(vfs_pak_write(path, dup, VFS_MAX_PAK_ENTRIES + 1u));
    ASSERT_FALSE(vfs_pak_write(NULL, dup, 1));
    FILE *fp = fopen(path, "rb");
    ASSERT_TRUE(fp == NULL);
    /* zero entries is a valid, empty archive */
    ASSERT_TRUE(vfs_pak_write(path, NULL, 0));
    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_pak(vfs, path));
    vfs_destroy(vfs);
    remove(path);
}

TEST(vfs_pak_bad_magic)
{
    PakHeader hdr = { .magic = 0xDEADBEEF, .version = 1, .entry_count = 0, .name_table_size = 0 };
    FILE *fp = fopen(TMP_PAK, "wb");
    fwrite(&hdr, sizeof(hdr), 1, fp);
    fclose(fp);

    VFS *vfs = vfs_create();
    bool ok = vfs_mount_pak(vfs, TMP_PAK);
    ASSERT_TRUE(!ok);  /* should reject bad magic */
    vfs_destroy(vfs);
}

/* A PAK version selects its on-disk layout. Do not parse a future or stale
 * version as the current PakEntry format merely because its magic matches. */
TEST(vfs_pak_version_mismatch_rejected)
{
    PakHeader hdr = { .magic = VFS_PAK_MAGIC, .version = VFS_PAK_VERSION + 1u,
                      .entry_count = 0, .name_table_size = 0 };
    FILE *fp = fopen(TMP_PAK, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(&hdr, sizeof(hdr), 1, fp) == 1);
    ASSERT_TRUE(fclose(fp) == 0);

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_FALSE(vfs_mount_pak(vfs, TMP_PAK));
    ASSERT_EQ(vfs->mount_count, 0u);
    vfs_destroy(vfs);
}

TEST(vfs_pak_nonexistent)
{
    char path[128];
    test_tmp(path, sizeof(path), "vfs_no_such_pak.pak");
    remove(path);

    VFS *vfs = vfs_create();
    bool ok = vfs_mount_pak(vfs, path);
    ASSERT_TRUE(!ok);
    vfs_destroy(vfs);
}

/* The mounted PAK path is retained in VFS_MAX_PATH bytes just like a
 * directory mount. Reject a longer source path instead of silently storing a
 * different truncated identity. */
TEST(vfs_mount_pak_rejects_path_truncation)
{
#if defined(_WIN32)
    return;
#else
    char base[128], dir[512], path[1024];
    test_tmp(base, sizeof(base), "r549_vfs_root");
    for (char *c = base; *c; c++) if (*c == '\\') *c = '/';
    ASSERT_EQ(TEST_MKDIR(base), 0);
    int dn = snprintf(dir, sizeof(dir), "%s", base);
    ASSERT_TRUE(dn >= 0 && (usize)dn < sizeof(dir));
    const usize target_dir_len = VFS_MAX_PATH;
    while ((usize)dn < target_dir_len) {
        usize part = 70u;
        if ((usize)dn + 1u + part > target_dir_len) {
            part = target_dir_len - (usize)dn - 1u;
        }
        ASSERT_TRUE(part > 0u);
        dir[dn++] = '/';
        memset(dir + dn, 'q', part);
        dn += (int)part;
        dir[dn] = '\0';
        ASSERT_EQ(TEST_MKDIR(dir), 0);
    }
    ASSERT_TRUE(strlen(dir) >= VFS_MAX_PATH);
    int n = snprintf(path, sizeof(path), "%s/archive.pak", dir);
    ASSERT_TRUE(n >= 0 && (usize)n < sizeof(path));
    PakHeader hdr = { .magic = VFS_PAK_MAGIC, .version = VFS_PAK_VERSION_V1,
                      .entry_count = 0u, .name_table_size = 0u };
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&hdr, sizeof(hdr), 1u, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_FALSE(vfs_mount_pak(vfs, path));
    ASSERT_EQ(vfs->mount_count, 0u);
    vfs_destroy(vfs);
    remove(path);
    remove_deep_dir(dir, base);
#endif
}

TEST(vfs_mount_limit)
{
    VFS *vfs = vfs_create();
    ensure_dir(TMP_DIR);
    for (u32 i = 0; i < VFS_MAX_MOUNTS; i++) {
        ASSERT_TRUE(vfs_mount_dir(vfs, TMP_DIR));
    }
    /* Next mount should fail */
    ASSERT_TRUE(!vfs_mount_dir(vfs, TMP_DIR));
    vfs_destroy(vfs);
}

TEST(vfs_pak_header_constants)
{
    /* Verify PAK magic value is 'EPAT' LE = 'TAPE' */
    u32 magic = VFS_PAK_MAGIC;
    u8 *b = (u8 *)&magic;
    ASSERT_EQ(b[0], (u8)'E');
    ASSERT_EQ(b[1], (u8)'P');
    ASSERT_EQ(b[2], (u8)'A');
    ASSERT_EQ(b[3], (u8)'T');
    ASSERT_EQ(VFS_PAK_VERSION_V1, 1u);
    ASSERT_EQ(VFS_PAK_VERSION, 2u);
    ASSERT_EQ(sizeof(PakEntry), (usize)16);
    ASSERT_EQ(sizeof(PakEntryV2), (usize)20);
}

TEST(vfs_read_partial)
{
    ensure_dir(TMP_DIR);
    make_tmp_file(TMP_FILE, "0123456789");

    VFS *vfs = vfs_create();
    vfs_mount_dir(vfs, TMP_DIR);

    VFSFile *f = vfs_open(vfs, "hello.txt");
    ASSERT_TRUE(f != NULL);
    ASSERT_EQ(vfs_size(f), (usize)10);

    char buf[4] = {0};
    usize n = vfs_read(f, buf, 4);
    ASSERT_EQ(n, (usize)4);
    ASSERT_TRUE(memcmp(buf, "0123", 4) == 0);
    ASSERT_TRUE(!vfs_eof(f));

    n = vfs_read(f, buf, 4);
    ASSERT_EQ(n, (usize)4);
    ASSERT_TRUE(memcmp(buf, "4567", 4) == 0);

    /* Only 2 bytes left */
    n = vfs_read(f, buf, 4);
    ASSERT_EQ(n, (usize)2);
    ASSERT_TRUE(vfs_eof(f));

    vfs_close(f);
    vfs_destroy(vfs);
}

/* ------------------------------------------------------------------ */
/*  Mount handles and priorities                                        */
/* ------------------------------------------------------------------ */

static bool read_text(VFS *vfs, const char *path, char *out, usize cap)
{
    usize n = 0;
    u8 *data = vfs_read_all(vfs, path, &n);
    if (!data || n >= cap) { free(data); return false; }
    memcpy(out, data, n);
    out[n] = '\0';
    free(data);
    return true;
}

TEST(vfs_priority_orders_lookup)
{
    char dir_lo[128], dir_hi[128], dir_same[128], f[160];
    char buf[32];
    test_tmp(dir_lo, sizeof dir_lo, "test_vfs_prio_lo");
    test_tmp(dir_hi, sizeof dir_hi, "test_vfs_prio_hi");
    test_tmp(dir_same, sizeof dir_same, "test_vfs_prio_same");
    ensure_dir(dir_lo);
    ensure_dir(dir_hi);
    ensure_dir(dir_same);
    snprintf(f, sizeof f, "%s/data.txt", dir_lo);
    make_tmp_file(f, "low");
    snprintf(f, sizeof f, "%s/data.txt", dir_hi);
    make_tmp_file(f, "high");
    snprintf(f, sizeof f, "%s/data.txt", dir_same);
    make_tmp_file(f, "same");

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    /* the high-priority mount comes first; the later low mount must not win */
    VFSMountId hi = vfs_mount_dir_priority(vfs, dir_hi, 10);
    ASSERT_TRUE(hi != 0u);
    ASSERT_TRUE(vfs_mount_dir(vfs, dir_lo));
    ASSERT_EQ(vfs_mount_count(vfs), 2u);
    ASSERT_TRUE(read_text(vfs, "data.txt", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "high");

    /* equal priority: the later mount wins */
    VFSMountId same = vfs_mount_dir_priority(vfs, dir_same, 10);
    ASSERT_TRUE(same != 0u && same != hi);
    ASSERT_TRUE(read_text(vfs, "data.txt", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "same");

    /* unmounting the high layers falls back to the low one */
    ASSERT_TRUE(vfs_unmount(vfs, same));
    ASSERT_TRUE(read_text(vfs, "data.txt", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "high");
    ASSERT_TRUE(vfs_unmount(vfs, hi));
    ASSERT_EQ(vfs_mount_count(vfs), 1u);
    ASSERT_TRUE(read_text(vfs, "data.txt", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "low");

    /* a negative priority sits below the default 0 even when mounted later */
    ASSERT_TRUE(vfs_mount_dir_priority(vfs, dir_hi, -1) != 0u);
    ASSERT_TRUE(read_text(vfs, "data.txt", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "low");

    /* a PAK layer obeys the same order as directories */
    char pak[128];
    test_tmp(pak, sizeof pak, "test_vfs_prio.pak");
    const VFSPakSource src[] = { { "data.txt", "pak", 3 } };
    ASSERT_TRUE(vfs_pak_write(pak, src, 1));
    VFSMountId pk = vfs_mount_pak_priority(vfs, pak, 5);
    ASSERT_TRUE(pk != 0u);
    ASSERT_TRUE(vfs_mount_dir(vfs, dir_lo));
    ASSERT_TRUE(read_text(vfs, "data.txt", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "pak");
    ASSERT_TRUE(vfs_unmount(vfs, pk));
    ASSERT_TRUE(read_text(vfs, "data.txt", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "low");

    vfs_destroy(vfs);
    remove(pak);
    snprintf(f, sizeof f, "%s/data.txt", dir_lo);
    remove(f);
    snprintf(f, sizeof f, "%s/data.txt", dir_hi);
    remove(f);
    snprintf(f, sizeof f, "%s/data.txt", dir_same);
    remove(f);
    TEST_RMDIR(dir_lo);
    TEST_RMDIR(dir_hi);
    TEST_RMDIR(dir_same);
}

TEST(vfs_unmount_invalidates_id)
{
    ensure_dir(TMP_DIR);
    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    VFSMountId a = vfs_mount_dir_priority(vfs, TMP_DIR, 0);
    ASSERT_TRUE(a != 0u);
    ASSERT_TRUE(vfs_unmount(vfs, a));
    ASSERT_EQ(vfs_mount_count(vfs), 0u);
    ASSERT_FALSE(vfs_unmount(vfs, a));      /* double unmount */
    ASSERT_FALSE(vfs_unmount(vfs, 0u));     /* invalid id */
    ASSERT_FALSE(vfs_unmount(NULL, a));
    ASSERT_EQ(vfs_mount_count(NULL), 0u);

    /* the slot is reused by the next mount, but the old id stays dead */
    VFSMountId b = vfs_mount_dir_priority(vfs, TMP_DIR, 0);
    ASSERT_TRUE(b != 0u && b != a);
    ASSERT_FALSE(vfs_unmount(vfs, a));
    ASSERT_EQ(vfs_mount_count(vfs), 1u);
    ASSERT_TRUE(vfs_unmount(vfs, b));

    /* ids never wrap to 0 and skip ids still mounted */
    VFSMountId c = vfs_mount_dir_priority(vfs, TMP_DIR, 0);
    ASSERT_TRUE(c != 0u);
    vfs->last_mount_id = UINT32_MAX;
    VFSMountId d = vfs_mount_dir_priority(vfs, TMP_DIR, 0);
    ASSERT_TRUE(d != 0u && d != c);
    vfs->last_mount_id = c - 1u;
    VFSMountId e = vfs_mount_dir_priority(vfs, TMP_DIR, 0);
    ASSERT_TRUE(e != 0u && e != c && e != d);
    ASSERT_TRUE(vfs_unmount(vfs, c));
    ASSERT_TRUE(vfs_unmount(vfs, d));
    ASSERT_TRUE(vfs_unmount(vfs, e));
    ASSERT_EQ(vfs_mount_count(vfs), 0u);

    /* failed mounts return 0 and change nothing */
    ASSERT_EQ(vfs_mount_dir_priority(NULL, TMP_DIR, 0), 0u);
    ASSERT_EQ(vfs_mount_dir_priority(vfs, NULL, 0), 0u);
    char missing[200];
    snprintf(missing, sizeof missing, "%s/missing.pak", TMP_DIR);
    ASSERT_EQ(vfs_mount_pak_priority(vfs, missing, 0), 0u);
    ASSERT_EQ(vfs_mount_count(vfs), 0u);
    vfs_destroy(vfs);
}

TEST(vfs_unmount_pak_releases_entries)
{
    const VFSPakSource src[] = { { "a.txt", "AAAA", 4 }, { "b.txt", "BB", 2 } };
    ASSERT_TRUE(vfs_pak_write(TMP_PAK, src, 2));
    ensure_dir(TMP_DIR);
    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    VFSMountId dir = vfs_mount_dir_priority(vfs, TMP_DIR, 0);
    VFSMountId pak = vfs_mount_pak_priority(vfs, TMP_PAK, 0);
    ASSERT_TRUE(dir != 0u && pak != 0u);
    VFSFile *f = vfs_open(vfs, "a.txt");
    ASSERT_NOT_NULL(f);
    vfs_close(f);
    ASSERT_EQ(vfs_enumerate_pak(vfs, pak_enum_collect_count, NULL), (usize)2);

    ASSERT_TRUE(vfs_unmount(vfs, pak));
    ASSERT_TRUE(vfs_open(vfs, "a.txt") == NULL);
    ASSERT_EQ(vfs_enumerate_pak(vfs, pak_enum_collect_count, NULL), (usize)0);
    ASSERT_EQ(vfs_pak_version(vfs, pak), 0u);
    /* the remaining directory mount still serves its files */
    make_tmp_file(TMP_FILE, "still here");
    f = vfs_open(vfs, "hello.txt");
    ASSERT_NOT_NULL(f);
    vfs_close(f);
    ASSERT_TRUE(vfs_unmount(vfs, dir));
    vfs_destroy(vfs);
}

TEST(vfs_unmount_frees_a_slot_in_a_full_table)
{
    ensure_dir(TMP_DIR);
    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    VFSMountId ids[VFS_MAX_MOUNTS];
    for (u32 i = 0; i < VFS_MAX_MOUNTS; i++) {
        ids[i] = vfs_mount_dir_priority(vfs, TMP_DIR, (i32)(i % 3u));
        ASSERT_TRUE(ids[i] != 0u);
    }
    ASSERT_EQ(vfs_mount_dir_priority(vfs, TMP_DIR, 0), 0u);
    ASSERT_FALSE(vfs_mount_dir(vfs, TMP_DIR));
    ASSERT_TRUE(vfs_unmount(vfs, ids[7]));
    VFSMountId again = vfs_mount_dir_priority(vfs, TMP_DIR, 1);
    ASSERT_TRUE(again != 0u);
    ASSERT_EQ(vfs_mount_count(vfs), VFS_MAX_MOUNTS);
    /* every other id survived the compaction */
    for (u32 i = 0; i < VFS_MAX_MOUNTS; i++) {
        if (i == 7u) continue;
        ASSERT_TRUE(vfs_unmount(vfs, ids[i]));
    }
    ASSERT_TRUE(vfs_unmount(vfs, again));
    ASSERT_EQ(vfs_mount_count(vfs), 0u);
    vfs_destroy(vfs);
}

/* ------------------------------------------------------------------ */
/*  PAK v2: per-entry CRC-32                                            */
/* ------------------------------------------------------------------ */

static bool read_file_bytes(const char *path, u8 *buf, usize cap, usize *out_len)
{
    FILE *fp = fopen(path, "rb");
    if (!fp) return false;
    *out_len = fread(buf, 1, cap, fp);
    bool ok = feof(fp) != 0;
    fclose(fp);
    return ok;
}

static bool write_file_bytes(const char *path, const u8 *buf, usize len)
{
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;
    bool ok = fwrite(buf, 1, len, fp) == len;
    return fclose(fp) == 0 && ok;
}

TEST(vfs_pak_v2_written_with_entry_checksums)
{
    const VFSPakSource src[] = {
        { "scenes/main.bscn", "SCENE", 5 },
        { "empty.txt", NULL, 0 },
    };
    ASSERT_TRUE(vfs_pak_write(TMP_PAK, src, 2));

    u8 bytes[256];
    usize len = 0;
    ASSERT_TRUE(read_file_bytes(TMP_PAK, bytes, sizeof bytes, &len));
    PakHeader hdr;
    ASSERT_TRUE(len >= sizeof hdr + 2u * sizeof(PakEntryV2));
    memcpy(&hdr, bytes, sizeof hdr);
    ASSERT_EQ(hdr.version, 2u);
    PakEntryV2 e[2];
    memcpy(e, bytes + sizeof hdr, sizeof e);
    ASSERT_EQ(e[0].crc32, crc32_compute("SCENE", 5));
    ASSERT_EQ(e[1].crc32, 0u);
    ASSERT_EQ(e[0].data_offset,
              (u32)(sizeof hdr + 2u * sizeof(PakEntryV2) + hdr.name_table_size));
    ASSERT_EQ(len, (usize)e[0].data_offset + 5u);

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    VFSMountId id = vfs_mount_pak_priority(vfs, TMP_PAK, 0);
    ASSERT_TRUE(id != 0u);
    ASSERT_EQ(vfs_pak_version(vfs, id), 2u);
    char buf[16];
    ASSERT_TRUE(read_text(vfs, "scenes/main.bscn", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "SCENE");
    VFSFile *f = vfs_open(vfs, "empty.txt");
    ASSERT_NOT_NULL(f);
    vfs_close(f);
    ASSERT_EQ(vfs_crc_failures(vfs), 0u);
    ASSERT_EQ(vfs_crc_failures(NULL), 0u);
    ASSERT_EQ(vfs_pak_version(NULL, id), 0u);
    ASSERT_EQ(vfs_pak_version(vfs, 0u), 0u);
    vfs_destroy(vfs);
}

TEST(vfs_pak_v2_tampered_data_fails_checksum)
{
    const VFSPakSource src[] = { { "a.txt", "alpha", 5 }, { "b.txt", "beta", 4 } };
    ASSERT_TRUE(vfs_pak_write(TMP_PAK, src, 2));
    u8 bytes[256];
    usize len = 0;
    ASSERT_TRUE(read_file_bytes(TMP_PAK, bytes, sizeof bytes, &len));
    bytes[len - 1u] ^= 0x01u;            /* last byte of b.txt */
    ASSERT_TRUE(write_file_bytes(TMP_PAK, bytes, len));

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_pak(vfs, TMP_PAK));
    ASSERT_TRUE(vfs_open(vfs, "b.txt") == NULL);
    ASSERT_EQ(vfs_crc_failures(vfs), 1u);
    usize n = 99;
    ASSERT_TRUE(vfs_read_all(vfs, "b.txt", &n) == NULL);
    ASSERT_EQ(n, (usize)0);
    ASSERT_EQ(vfs_crc_failures(vfs), 2u);
    /* the intact entry is unaffected and a miss is not a checksum failure */
    char buf[16];
    ASSERT_TRUE(read_text(vfs, "a.txt", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "alpha");
    ASSERT_TRUE(vfs_open(vfs, "nope.txt") == NULL);
    ASSERT_EQ(vfs_crc_failures(vfs), 2u);
    vfs_destroy(vfs);
}

/* v1 archives carry no checksum: they still mount, report version 1, and a
 * changed data byte is served as-is (nothing to compare against). */
TEST(vfs_pak_v1_still_mounts_without_checksums)
{
    write_pak_with(1, (u32)strlen("greet.txt") + 1u,
                   (u32)(sizeof(PakHeader) + sizeof(PakEntry)) + 10u, 9u);
    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    VFSMountId id = vfs_mount_pak_priority(vfs, TMP_PAK, 0);
    ASSERT_TRUE(id != 0u);
    ASSERT_EQ(vfs_pak_version(vfs, id), 1u);
    char buf[16];
    ASSERT_TRUE(read_text(vfs, "greet.txt", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "PAK DATA!");
    vfs_destroy(vfs);

    u8 bytes[128];
    usize len = 0;
    ASSERT_TRUE(read_file_bytes(TMP_PAK, bytes, sizeof bytes, &len));
    bytes[len - 1u] = (u8)'?';
    ASSERT_TRUE(write_file_bytes(TMP_PAK, bytes, len));
    vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(vfs_mount_pak(vfs, TMP_PAK));
    ASSERT_TRUE(read_text(vfs, "greet.txt", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "PAK DATA?");
    ASSERT_EQ(vfs_crc_failures(vfs), 0u);
    vfs_destroy(vfs);
}

/* Header + entry_count v2 entries. The file is sized to hold the same count
 * of 16-byte v1 entries plus the name table, so a v2 mount that sized the
 * table as v1 would accept it. */
TEST(vfs_pak_v2_truncated_entry_table_rejected)
{
    u8 bytes[sizeof(PakHeader) + 2u * sizeof(PakEntry) + 8u];
    memset(bytes, 0, sizeof bytes);
    PakHeader hdr = { .magic = VFS_PAK_MAGIC, .version = VFS_PAK_VERSION,
                      .entry_count = 2, .name_table_size = 8 };
    memcpy(bytes, &hdr, sizeof hdr);
    memcpy(bytes + sizeof bytes - 8u, "a\0b\0c\0d", 8u);
    ASSERT_TRUE(write_file_bytes(TMP_PAK, bytes, sizeof bytes));
    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    ASSERT_FALSE(vfs_mount_pak(vfs, TMP_PAK));
    ASSERT_EQ(vfs_mount_count(vfs), 0u);

    /* the file ends inside the second v2 entry */
    ASSERT_TRUE(write_file_bytes(TMP_PAK, bytes, sizeof(PakHeader) + 30u));
    ASSERT_FALSE(vfs_mount_pak(vfs, TMP_PAK));
    ASSERT_EQ(vfs_mount_count(vfs), 0u);

    /* the same bytes as v1 are a consistent header (entries then fail
     * validation individually) */
    hdr.version = VFS_PAK_VERSION_V1;
    memcpy(bytes, &hdr, sizeof hdr);
    ASSERT_TRUE(write_file_bytes(TMP_PAK, bytes, sizeof bytes));
    ASSERT_TRUE(vfs_mount_pak(vfs, TMP_PAK));
    vfs_destroy(vfs);
}

/* v2 keeps the v1 mount hardening: R388 name-table overflow and R388
 * data-past-EOF entries, R499 unterminated names. */
TEST(vfs_pak_v2_keeps_mount_hardening)
{
    const VFSPakSource src[] = { { "greet.txt", "PAK DATA!", 9 } };
    ASSERT_TRUE(vfs_pak_write(TMP_PAK, src, 1));
    u8 good[128];
    usize len = 0;
    ASSERT_TRUE(read_file_bytes(TMP_PAK, good, sizeof good, &len));
    u8 bytes[128];
    PakHeader hdr;
    PakEntryV2 e;
    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);

    memcpy(bytes, good, len);
    memcpy(&hdr, bytes, sizeof hdr);
    hdr.name_table_size = UINT32_MAX;
    memcpy(bytes, &hdr, sizeof hdr);
    ASSERT_TRUE(write_file_bytes(TMP_PAK, bytes, len));
    ASSERT_FALSE(vfs_mount_pak(vfs, TMP_PAK));

    memcpy(bytes, good, len);
    memcpy(&hdr, bytes, sizeof hdr);
    hdr.entry_count = VFS_MAX_PAK_ENTRIES + 1u;
    memcpy(bytes, &hdr, sizeof hdr);
    ASSERT_TRUE(write_file_bytes(TMP_PAK, bytes, len));
    ASSERT_FALSE(vfs_mount_pak(vfs, TMP_PAK));

    memcpy(bytes, good, len);
    memcpy(&e, bytes + sizeof hdr, sizeof e);
    e.size = 0xFFFFFF00u;
    memcpy(bytes + sizeof hdr, &e, sizeof e);
    ASSERT_TRUE(write_file_bytes(TMP_PAK, bytes, len));
    ASSERT_TRUE(vfs_mount_pak(vfs, TMP_PAK));
    ASSERT_TRUE(vfs_open(vfs, "greet.txt") == NULL);
    ASSERT_EQ(vfs_enumerate_pak(vfs, pak_enum_collect_count, NULL), (usize)0);

    memcpy(bytes, good, len);
    memcpy(&hdr, bytes, sizeof hdr);
    hdr.name_table_size -= 1u;           /* drops the name's NUL */
    memcpy(bytes, &hdr, sizeof hdr);
    ASSERT_TRUE(write_file_bytes(TMP_PAK, bytes, len));
    ASSERT_TRUE(vfs_mount_pak(vfs, TMP_PAK));
    ASSERT_TRUE(vfs_open(vfs, "greet.txt") == NULL);
    ASSERT_EQ(vfs_crc_failures(vfs), 0u);
    vfs_destroy(vfs);
}

/* A v2 pak cut short by one byte still mounts, but the last entry's data now
 * runs past EOF: it is dropped and counted, so a self-check can fail on it. */
TEST(vfs_pak_rejected_entries_counts_truncated_data)
{
    const VFSPakSource src[] = { { "a.txt", "alpha", 5 }, { "b.txt", "beta", 4 } };
    ASSERT_TRUE(vfs_pak_write(TMP_PAK, src, 2));
    u8 bytes[256];
    usize len = 0;
    ASSERT_TRUE(read_file_bytes(TMP_PAK, bytes, sizeof bytes, &len));

    VFS *vfs = vfs_create();
    ASSERT_NOT_NULL(vfs);
    VFSMountId whole = vfs_mount_pak_priority(vfs, TMP_PAK, 0);
    ASSERT_TRUE(whole != 0u);
    ASSERT_EQ(vfs_pak_rejected_entries(vfs, whole), 0u);
    ASSERT_TRUE(vfs_unmount(vfs, whole));

    ASSERT_TRUE(write_file_bytes(TMP_PAK, bytes, len - 1u));
    VFSMountId cut = vfs_mount_pak_priority(vfs, TMP_PAK, 0);
    ASSERT_TRUE(cut != 0u);
    ASSERT_EQ(vfs_pak_rejected_entries(vfs, cut), 1u);
    ASSERT_EQ(vfs_enumerate_pak(vfs, pak_enum_collect_count, NULL), (usize)1);
    char buf[16];
    ASSERT_TRUE(read_text(vfs, "a.txt", buf, sizeof buf));
    ASSERT_STR_EQ(buf, "alpha");
    ASSERT_TRUE(vfs_open(vfs, "b.txt") == NULL);
    ASSERT_EQ(vfs_crc_failures(vfs), 0u);

    /* unterminated names are rejections too */
    PakHeader hdr;
    memcpy(&hdr, bytes, sizeof hdr);
    hdr.name_table_size -= 1u;           /* drops b.txt's NUL */
    memcpy(bytes, &hdr, sizeof hdr);
    ASSERT_TRUE(write_file_bytes(TMP_PAK, bytes, len));
    VFSMountId unterminated = vfs_mount_pak_priority(vfs, TMP_PAK, 0);
    ASSERT_TRUE(unterminated != 0u);
    ASSERT_EQ(vfs_pak_rejected_entries(vfs, unterminated), 1u);
    ASSERT_EQ(vfs_pak_rejected_entries(vfs, cut), 1u);

    VFSMountId dir = vfs_mount_dir_priority(vfs, TMP_DIR, 0);
    ASSERT_TRUE(dir != 0u);
    ASSERT_EQ(vfs_pak_rejected_entries(vfs, dir), 0u);
    ASSERT_EQ(vfs_pak_rejected_entries(vfs, 0u), 0u);
    ASSERT_EQ(vfs_pak_rejected_entries(vfs, whole), 0u);
    ASSERT_EQ(vfs_pak_rejected_entries(NULL, cut), 0u);
    vfs_destroy(vfs);
}

/* ------------------------------------------------------------------ */
/*  Edge Cases                                                          */
/* ------------------------------------------------------------------ */

TEST(vfs_close_null)
{
    vfs_close(NULL);  /* Must not crash */
}

TEST(vfs_getc_null)
{
    i32 c = vfs_getc(NULL);
    ASSERT_EQ(c, -1);  /* NULL file returns EOF */
}

TEST(vfs_read_all_null_vfs)
{
    usize sz = 99;
    u8 *data = vfs_read_all(NULL, "test.txt", &sz);
    ASSERT_TRUE(data == NULL);
}

TEST(vfs_open_empty_path)
{
    ensure_dir(TMP_DIR);
    VFS *vfs = vfs_create();
    vfs_mount_dir(vfs, TMP_DIR);

    /* R353: empty path is rejected (not a safe relative path). */
    VFSFile *f = vfs_open(vfs, "");
    ASSERT_TRUE(f == NULL);

    vfs_destroy(vfs);
}

TEST(vfs_rejects_path_traversal)
{
    /* R353: DIR mount must not fopen outside mount via ".." or absolute paths. */
    ensure_dir(TMP_DIR);
    make_tmp_file(TMP_FILE, "hello vfs");

    VFS *vfs = vfs_create();
    ASSERT_TRUE(vfs_mount_dir(vfs, TMP_DIR));

    ASSERT_TRUE(vfs_open(vfs, NULL) == NULL);
    ASSERT_TRUE(vfs_open(vfs, "/etc/passwd") == NULL);
    ASSERT_TRUE(vfs_open(vfs, "../test_vfs_dir/hello.txt") == NULL);
    ASSERT_TRUE(vfs_open(vfs, "foo/../../etc/passwd") == NULL);
    /* The VFS accepts exactly the names a pak may hold, so a path the engine
     * can open is a path packer --list can pack back. */
    ASSERT_TRUE(vfs_open(vfs, "foo//bar.txt") == NULL);
    ASSERT_TRUE(vfs_open(vfs, "foo/./bar.txt") == NULL);
    ASSERT_TRUE(vfs_open(vfs, "./hello.txt") == NULL);
    ASSERT_TRUE(vfs_open(vfs, "foo\\bar.txt") == NULL);
    ASSERT_TRUE(vfs_open(vfs, "C:hello.txt") == NULL);
    ASSERT_TRUE(vfs_open(vfs, "he\nllo.txt") == NULL);

    VFSFile *ok = vfs_open(vfs, "hello.txt");
    ASSERT_TRUE(ok != NULL);
    vfs_close(ok);

    vfs_destroy(vfs);
}

/* ------------------------------------------------------------------ */
/* main                                                                */
/* ------------------------------------------------------------------ */

TEST_MAIN_BEGIN()
    ensure_dir(TMP_DIR);

    RUN_TEST(vfs_create_destroy);
    RUN_TEST(vfs_destroy_null);
    RUN_TEST(vfs_mount_dir_basic);
    RUN_TEST(vfs_mount_dir_null_vfs);
    RUN_TEST(vfs_mount_dir_rejects_path_truncation);
    RUN_TEST(vfs_open_read_dir);
    RUN_TEST(vfs_open_rejects_join_path_truncation);
    RUN_TEST(vfs_open_nonexistent);
    RUN_TEST(vfs_open_null_vfs);
    RUN_TEST(vfs_getc_eof);
    RUN_TEST(vfs_read_all_helper);
    RUN_TEST(vfs_read_all_empty_file);
    RUN_TEST(vfs_read_all_nonexistent);
    RUN_TEST(vfs_read_null_file);
    RUN_TEST(vfs_mount_priority);
    RUN_TEST(vfs_dir_rejects_oversized_file);
    RUN_TEST(vfs_pak_format);
    RUN_TEST(vfs_enumerate_pak_lists_valid_entries_only);
    RUN_TEST(vfs_access_hook_reports_successful_opens_only);
    RUN_TEST(vfs_pak_write_round_trips_through_mount);
    RUN_TEST(vfs_pak_write_rejects_bad_input_without_leaving_a_file);
    RUN_TEST(vfs_pak_unterminated_name_is_miss);
    RUN_TEST(vfs_pak_name_table_size_overflow_rejected);
    RUN_TEST(vfs_pak_entry_count_bounded_by_file_size);
    RUN_TEST(vfs_pak_entry_data_past_eof_is_miss);
    RUN_TEST(vfs_pak_entry_count_above_tool_cap_rejected);
    RUN_TEST(vfs_pak_bad_magic);
    RUN_TEST(vfs_pak_version_mismatch_rejected);
    RUN_TEST(vfs_pak_nonexistent);
    RUN_TEST(vfs_mount_pak_rejects_path_truncation);
    RUN_TEST(vfs_mount_limit);
    RUN_TEST(vfs_pak_header_constants);
    RUN_TEST(vfs_read_partial);
    RUN_TEST(vfs_priority_orders_lookup);
    RUN_TEST(vfs_unmount_invalidates_id);
    RUN_TEST(vfs_unmount_pak_releases_entries);
    RUN_TEST(vfs_unmount_frees_a_slot_in_a_full_table);
    RUN_TEST(vfs_pak_v2_written_with_entry_checksums);
    RUN_TEST(vfs_pak_v2_tampered_data_fails_checksum);
    RUN_TEST(vfs_pak_v1_still_mounts_without_checksums);
    RUN_TEST(vfs_pak_v2_truncated_entry_table_rejected);
    RUN_TEST(vfs_pak_v2_keeps_mount_hardening);
    RUN_TEST(vfs_pak_rejected_entries_counts_truncated_data);
    /* Edge cases */
    RUN_TEST(vfs_close_null);
    RUN_TEST(vfs_getc_null);
    RUN_TEST(vfs_read_all_null_vfs);
    RUN_TEST(vfs_open_empty_path);
    RUN_TEST(vfs_rejects_path_traversal);

    remove(TMP_FILE);
    TEST_RMDIR(TMP_DIR);
    remove(TMP_PAK);
TEST_MAIN_END()
