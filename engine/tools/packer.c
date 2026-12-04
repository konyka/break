#include <core/types.h>
#include <platform/platform_fs.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
    #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
    #endif
    #ifndef NOMINMAX
    #define NOMINMAX
    #endif
    #include <windows.h>
#else
    #include <dirent.h>
    #include <sys/stat.h>
#endif

#define MAX_ENTRIES   4096  /* Keep in sync with VFS_MAX_PAK_ENTRIES. */
#define MAX_PATH_LEN  260
#define PAK_MAGIC     0x54415045

static u32 fnv1a(const char *str) {
    u32 hash = 2166136261u;
    while (*str) {
        hash ^= (u8)*str++;
        hash *= 16777619u;
    }
    return hash;
}

typedef struct {
    u32 name_hash;
    u32 name_offset;
    u32 data_offset;
    u32 size;
} PakEntry;

static char    g_names[MAX_ENTRIES * MAX_PATH_LEN];
static u32     g_name_size;
static PakEntry g_entries[MAX_ENTRIES];
static u32     g_entry_count;
static char    g_paths[MAX_ENTRIES][MAX_PATH_LEN];
static int     g_path_error; /* R428: set on any path truncation; main aborts. */

/* R428: pattern/rel/full were fixed 1024-byte buffers — deep trees silently
 * truncated, skipping files or packing them under truncated names. Check
 * every snprintf return and fail loudly instead. Returns 0 on truncation. */
static int check_path_len(int ret, size_t bufsize, const char *what) {
    if (ret < 0 || (size_t)ret >= bufsize) {
        fprintf(stderr, "ERROR: %s path exceeds %zu bytes (truncation would corrupt the pak)\n",
                what, bufsize - 1);
        g_path_error = 1;
        return 0;
    }
    return 1;
}

/* Check whether a path is a directory. */
static int is_directory(const char *path) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES &&
           (attr & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

/* Check whether a path is a regular file. */
static int is_regular_file(const char *path) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    return attr != INVALID_FILE_ATTRIBUTES &&
           !(attr & FILE_ATTRIBUTE_DIRECTORY);
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
#endif
}

static void add_file(const char *rel_path, const char *abs_path) {
    /* More inputs than a pak can index, or two inputs mapping to the same pak
     * name (vfs_open would only ever serve one of them), make the archive
     * wrong; both abort the run instead of being dropped silently. */
    if (g_entry_count >= MAX_ENTRIES) {
        if (!g_path_error)
            fprintf(stderr, "ERROR: more than %d files to pack\n", MAX_ENTRIES);
        g_path_error = 1;
        return;
    }
    u32 hash = fnv1a(rel_path);
    for (u32 i = 0; i < g_entry_count; i++) {
        if (g_entries[i].name_hash == hash &&
            strcmp(g_names + g_entries[i].name_offset, rel_path) == 0) {
            fprintf(stderr, "ERROR: duplicate pak name '%s' (%s and %s)\n",
                    rel_path, g_paths[i], abs_path);
            g_path_error = 1;
            return;
        }
    }

    /* R428: g_paths is MAX_PATH_LEN (260) — a longer abs path was silently
     * truncated by strncpy, so the packed entry later read the wrong file.
     * Fail loudly instead. */
    size_t abs_len = strlen(abs_path);
    if (abs_len >= MAX_PATH_LEN) {
        fprintf(stderr, "ERROR: absolute path exceeds %d bytes: '%s'\n",
                MAX_PATH_LEN, abs_path);
        g_path_error = 1;
        return;
    }

    u64 sz;
    if (!platform_file_size(abs_path, &sz)) return;

    if (sz > 0xFFFFFFFFull) {
        fprintf(stderr, "WARN: '%s' exceeds 4 GB limit, skipping\n", abs_path);
        return;
    }

    u32 name_len = (u32)strlen(rel_path) + 1;
    /* R105-2: Bounds-check g_names to prevent buffer overflow when
     * relative paths exceed MAX_PATH_LEN or total name data exceeds buffer. */
    if (g_name_size + name_len > MAX_ENTRIES * MAX_PATH_LEN) {
        fprintf(stderr, "WARN: name buffer full, skipping '%s'\n", rel_path);
        return;
    }

    u32 idx = g_entry_count++;
    memcpy(g_paths[idx], abs_path, abs_len + 1);

    u32 name_off = g_name_size;
    memcpy(g_names + g_name_size, rel_path, name_len);
    g_name_size += name_len;

    g_entries[idx].name_hash = hash;
    g_entries[idx].name_offset = name_off;
    g_entries[idx].size = (u32)sz;
    g_entries[idx].data_offset = 0;
}

static void scan_dir(const char *base_dir, const char *rel_prefix) {
#ifdef _WIN32
    char pattern[1024];
    int ret;
    if (rel_prefix[0])
        ret = snprintf(pattern, sizeof(pattern), "%s/%s/*", base_dir, rel_prefix);
    else
        ret = snprintf(pattern, sizeof(pattern), "%s/*", base_dir);
    if (!check_path_len(ret, sizeof(pattern), "search pattern")) return;

    WIN32_FIND_DATAA fd;
    HANDLE hFind = FindFirstFileA(pattern, &fd);
    if (hFind == INVALID_HANDLE_VALUE) return;

    do {
        if (fd.cFileName[0] == '.') continue;

        char rel[1024];
        if (rel_prefix[0])
            ret = snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, fd.cFileName);
        else
            ret = snprintf(rel, sizeof(rel), "%s", fd.cFileName);
        if (!check_path_len(ret, sizeof(rel), "relative")) continue;

        char full[1024];
        ret = snprintf(full, sizeof(full), "%s/%s", base_dir, rel);
        if (!check_path_len(ret, sizeof(full), "full")) continue;

        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            scan_dir(base_dir, rel);
        } else {
            add_file(rel, full);
        }
    } while (FindNextFileA(hFind, &fd));

    FindClose(hFind);
#else
    char path[1024];
    int ret = snprintf(path, sizeof(path), "%s/%s", base_dir, rel_prefix);
    if (!check_path_len(ret, sizeof(path), "directory")) return;

    DIR *d = opendir(path);
    if (!d) return;

    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;

        char rel[1024];
        if (rel_prefix[0])
            ret = snprintf(rel, sizeof(rel), "%s/%s", rel_prefix, ent->d_name);
        else
            ret = snprintf(rel, sizeof(rel), "%s", ent->d_name);
        if (!check_path_len(ret, sizeof(rel), "relative")) continue;

        char full[1024];
        ret = snprintf(full, sizeof(full), "%s/%s", base_dir, rel);
        if (!check_path_len(ret, sizeof(full), "full")) continue;

        struct stat st;
        if (stat(full, &st) == 0) {
            if (S_ISDIR(st.st_mode)) {
                scan_dir(base_dir, rel);
            } else if (S_ISREG(st.st_mode)) {
                add_file(rel, full);
            }
        }
    }
    closedir(d);
#endif
}

/* Write a single file's data through the atomic output writer.
 * On Windows, uses memory-mapped I/O for zero-copy. */
static int write_file_data(const char *path, u32 size, PlatformAtomicWriter *out) {
    if (size == 0) return 1; /* nothing to write for empty files */

#ifdef _WIN32
    HANDLE hFile = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "ERROR: cannot open '%s' (err %lu)\n", path,
                GetLastError());
        return 0;
    }

    HANDLE hMap = CreateFileMappingA(hFile, NULL, PAGE_READONLY, 0, 0, NULL);
    if (!hMap) {
        fprintf(stderr, "ERROR: cannot create file mapping for '%s' (err %lu)\n",
                path, GetLastError());
        CloseHandle(hFile);
        return 0;
    }

    const void *data = MapViewOfFile(hMap, FILE_MAP_READ, 0, 0, 0);
    if (!data) {
        fprintf(stderr, "ERROR: cannot map view for '%s' (err %lu)\n",
                path, GetLastError());
        CloseHandle(hMap);
        CloseHandle(hFile);
        return 0;
    }

    if (!platform_atomic_writer_write(out, data, size)) {
        fprintf(stderr, "ERROR: failed to write data for '%s' (disk full?)\n", path);
        UnmapViewOfFile(data);
        CloseHandle(hMap);
        CloseHandle(hFile);
        return 0;
    }

    UnmapViewOfFile(data);
    CloseHandle(hMap);
    CloseHandle(hFile);
    return 1;
#else
    FILE *fp = fopen(path, "rb");
    if (!fp) {
        fprintf(stderr, "ERROR: cannot read '%s'\n", path);
        return 0;
    }
    u8 buf[65536];
    u32 remaining = size;
    while (remaining > 0) {
        u32 chunk = remaining > sizeof(buf) ? (u32)sizeof(buf) : remaining;
        size_t nread = fread(buf, 1, chunk, fp);
        if (nread < chunk) {
            fprintf(stderr, "ERROR: short read on '%s'\n", path);
            fclose(fp);
            return 0;
        }
        if (!platform_atomic_writer_write(out, buf, chunk)) {
            fprintf(stderr, "ERROR: failed to write data for '%s' (disk full?)\n", path);
            fclose(fp);
            return 0;
        }
        remaining -= chunk;
    }
    fclose(fp);
    return 1;
#endif
}

/* Extract the filename component from a path, handling both '/' and '\'. */
static const char *basename_of(const char *path) {
    const char *slash  = strrchr(path, '/');
    const char *bslash = strrchr(path, '\\');
    const char *name   = slash;
    if (bslash && (!name || bslash > name))
        name = bslash;
    return name ? name + 1 : path;
}

static void report_atomic_diagnostic(const PlatformAtomicWriterDiagnostic *diagnostic) {
    if (!diagnostic->step) return;
    fprintf(stderr,
            "ERROR: atomic output step '%s' failed (temporary='%s', target='%s', "
            "raw=%lld, os_error=%llu, errno=%d, got=%llu, expected=%llu)\n",
            diagnostic->step, diagnostic->temporary_path, diagnostic->target_path,
            (long long)diagnostic->raw_result,
            (unsigned long long)diagnostic->os_error, diagnostic->crt_error,
            (unsigned long long)diagnostic->got,
            (unsigned long long)diagnostic->expected);
}

int main(int argc, char **argv) {
    if (argc < 3) {
        fprintf(stderr, "Usage: %s <output.pak> <input_dir_or_file> [...]\n", argv[0]);
        return 1;
    }

    const char *output = argv[1];

    for (int i = 2; i < argc; i++) {
        if (is_directory(argv[i])) {
            scan_dir(argv[i], "");
        } else if (is_regular_file(argv[i])) {
            const char *name = basename_of(argv[i]);
            add_file(name, argv[i]);
        } else {
            fprintf(stderr, "WARN: skipping '%s' (not found)\n", argv[i]);
        }
    }

    /* R428: any path truncation, duplicate name or entry overflow during
     * scanning means the pak would be incomplete or corrupt — abort instead
     * of writing it. */
    if (g_path_error) {
        fprintf(stderr, "ERROR: aborting due to path truncation errors above\n");
        return 1;
    }

    if (g_entry_count == 0) {
        fprintf(stderr, "ERROR: no files to pack\n");
        return 1;
    }

    u32 header_size = 16;
    u32 entry_table_size = g_entry_count * (u32)sizeof(PakEntry);
    u32 data_start = header_size + entry_table_size + g_name_size;

    /* R164: Use u64 accumulator to detect u32 overflow in total data offset.
     * PAK format uses u32 data_offset fields; if total packed data exceeds 4 GB,
     * the u32 offset would silently wrap, producing a corrupt PAK file. */
    u64 total_offset = (u64)data_start;
    for (u32 i = 0; i < g_entry_count; i++) {
        if (total_offset > 0xFFFFFFFFull) {
            fprintf(stderr, "ERROR: total data size exceeds 4 GB limit "
                    "(PAK format uses u32 offsets)\n");
            return 1;
        }
        g_entries[i].data_offset = (u32)total_offset;
        total_offset += g_entries[i].size;
    }

    /* Keep the historical 268-byte temporary-path capacity even though the PAL
     * accepts longer paths. The PAL creates the actual unique .tmpXXXXXX name. */
    char tmp_path[MAX_PATH_LEN + 8];
    if (!check_path_len(snprintf(tmp_path, sizeof(tmp_path), "%s.tmpXXXXXX", output),
                        sizeof(tmp_path), "output"))
        return 1;

    PlatformAtomicWriterDiagnostic diagnostic;
    PlatformAtomicWriter *out = platform_atomic_writer_open_diagnostic(output, &diagnostic);
    if (!out) {
        fprintf(stderr, "ERROR: cannot create temporary output for '%s'; "
                "previous target unchanged\n", output);
        report_atomic_diagnostic(&diagnostic);
        return 1;
    }

    u32 magic = PAK_MAGIC;
    u32 version = 1;
    if (!platform_atomic_writer_write(out, &magic, 4) ||
        !platform_atomic_writer_write(out, &version, 4) ||
        !platform_atomic_writer_write(out, &g_entry_count, 4) ||
        !platform_atomic_writer_write(out, &g_name_size, 4) ||
        !platform_atomic_writer_write(out, g_entries,
                                      (usize)sizeof(PakEntry) * g_entry_count) ||
        !platform_atomic_writer_write(out, g_names, g_name_size)) {
        fprintf(stderr, "ERROR: failed to write PAK header (disk full?)\n");
        platform_atomic_writer_abort(out);
        report_atomic_diagnostic(&diagnostic);
        return 1;
    }

    for (u32 i = 0; i < g_entry_count; i++) {
        if (!write_file_data(g_paths[i], g_entries[i].size, out)) {
            platform_atomic_writer_abort(out);
            report_atomic_diagnostic(&diagnostic);
            return 1;
        }
    }

    PlatformAtomicCommitResult committed = platform_atomic_writer_commit_status(out);
    if (committed != PLATFORM_ATOMIC_SUCCESS_DURABLE) {
        if (committed == PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED) {
            fprintf(stderr, "ERROR: could not commit '%s'; previous target unchanged\n",
                    output);
        } else if (committed == PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN) {
            fprintf(stderr, "ERROR: replaced '%s', but directory durability is unknown\n",
                    output);
        } else {
            fprintf(stderr, "ERROR: could not commit '%s'; target state unknown\n", output);
        }
        report_atomic_diagnostic(&diagnostic);
        return 1;
    }
    printf("Packed %u files into '%s' (%llu bytes)\n",
           g_entry_count, output, (unsigned long long)total_offset);
    return 0;
}
