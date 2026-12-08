#include <core/types.h>
#include <core/crc32.h>
#include <platform/platform_fs.h>
#include "pak_tree.h"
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
#endif

#define MAX_ENTRIES   4096  /* Keep in sync with VFS_MAX_PAK_ENTRIES. */
#define MAX_PATH_LEN  260
#define PAK_MAGIC     0x54415045
#define PAK_VERSION   2     /* Keep in sync with VFS_PAK_VERSION. */

static u32 fnv1a(const char *str) {
    u32 hash = 2166136261u;
    while (*str) {
        hash ^= (u8)*str++;
        hash *= 16777619u;
    }
    return hash;
}

/* v2 entry record (VFS PakEntryV2): crc32 covers the entry's data bytes. */
typedef struct {
    u32 name_hash;
    u32 name_offset;
    u32 data_offset;
    u32 size;
    u32 crc32;
} PakEntry;
BREAK_STATIC_ASSERT(sizeof(PakEntry) == 20, "v2 PAK entry is 20 bytes");

static char    g_names[MAX_ENTRIES * MAX_PATH_LEN];
static u32     g_name_size;
static PakEntry g_entries[MAX_ENTRIES];
static u32     g_entry_count;
static char    g_paths[MAX_ENTRIES][MAX_PATH_LEN];
static int     g_path_error; /* Set on any input, traversal, size or path error; main aborts. */

/* --list: the pak names to keep, in list order (vfs_access_list format). */
#define LIST_HEADER "break-vfs-access 1"
#define LIST_MAX_BYTES (4u * 1024u * 1024u)
static char   *g_list_names[MAX_ENTRIES];
static u32     g_list_count;
static char   *g_list_text;
static int     g_list_active;

/* R428: recursive scan joins are checked by pak_tree. This helper retains the
 * output-path check and aborts before a truncated path can corrupt the pak. */
static int check_path_len(int ret, size_t bufsize, const char *what) {
    if (ret < 0 || (size_t)ret >= bufsize) {
        fprintf(stderr, "ERROR: %s path exceeds %zu bytes (truncation would corrupt the pak)\n",
                what, bufsize - 1);
        g_path_error = 1;
        return 0;
    }
    return 1;
}

static int list_decimal(const char *text) {
    if (!*text) return 0;
    for (const char *c = text; *c; c++)
        if (*c < '0' || *c > '9') return 0;
    return 1;
}

/* "<opens> <size>" are decimal counts and the source is dir or pak; a line
 * that says anything else is malformed even if a path follows it. */
static int list_column_valid(const char *opens, const char *size, const char *source) {
    static const char *const k_sources[] = {"dir", "pak"};
    if (!opens || !size || !source) return 0;
    if (!list_decimal(opens) || !list_decimal(size)) return 0;
    for (u32 i = 0; i < 2u; i++)
        if (strcmp(source, k_sources[i]) == 0) return 1;
    return 0;
}

static int list_index(const char *rel_path) {
    for (u32 i = 0; i < g_list_count; i++) {
        if (strcmp(g_list_names[i], rel_path) == 0) return (int)i;
    }
    return -1;
}

/* Same rule as the VFS: relative, '/'-separated, no empty, "." or ".."
 * component, no backslash or drive letter. */
static int list_name_safe(const char *name) {
    if (!name[0] || name[0] == '/' || strchr(name, '\\') || strchr(name, ':')) return 0;
    const char *p = name;
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t len = slash ? (size_t)(slash - p) : strlen(p);
        if (len == 0 || (len == 1 && p[0] == '.') || (len == 2 && p[0] == '.' && p[1] == '.'))
            return 0;
        if (!slash) break;
        p = slash + 1;
    }
    return 1;
}

/* Parses the list file into g_list_names (pointers into g_list_text). */
static int load_list(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "ERROR: --list: cannot read '%s'\n", path);
        return 0;
    }
    g_list_text = (char *)malloc(LIST_MAX_BYTES + 1u);
    if (!g_list_text) {
        fclose(f);
        fprintf(stderr, "ERROR: --list: out of memory\n");
        return 0;
    }
    size_t size = fread(g_list_text, 1, LIST_MAX_BYTES + 1u, f);
    int failed = ferror(f);
    fclose(f);
    if (failed || size > LIST_MAX_BYTES) {
        fprintf(stderr, "ERROR: --list: cannot read '%s' (or it exceeds %u bytes)\n", path,
                LIST_MAX_BYTES);
        return 0;
    }
    g_list_text[size] = '\0';
    if (memchr(g_list_text, '\0', size)) {
        fprintf(stderr, "ERROR: --list: '%s' contains a NUL byte\n", path);
        return 0;
    }
    char *line = g_list_text;
    u32 line_number = 0;
    int saw_header = 0;
    while (line && *line) {
        char *next = strchr(line, '\n');
        if (next) *next++ = '\0';
        size_t len = strlen(line);
        if (len && line[len - 1] == '\r') line[--len] = '\0';
        line_number++;
        if (!saw_header) {
            if (strcmp(line, LIST_HEADER) != 0) {
                fprintf(stderr, "ERROR: --list: line 1: missing '%s' header\n", LIST_HEADER);
                return 0;
            }
            saw_header = 1;
        } else if (len && line[0] != '#') {
            /* "<opens> <size> <dir|pak> <path>": the path is the 4th field and
             * may itself contain spaces. */
            char *field = line;
            char *columns[3];
            for (int k = 0; k < 3; k++) {
                columns[k] = field;
                field = field ? strchr(field, ' ') : NULL;
                if (field) {
                    *field++ = '\0';
                }
            }
            if (!field || !*field || !list_column_valid(columns[0], columns[1], columns[2])) {
                fprintf(stderr, "ERROR: --list: line %u: expected '<opens> <size> <dir|pak> <path>'\n",
                        line_number);
                return 0;
            }
            if (strlen(field) >= MAX_PATH_LEN || !list_name_safe(field)) {
                fprintf(stderr, "ERROR: --list: line %u: unsafe pak name '%s'\n", line_number,
                        field);
                return 0;
            }
            if (list_index(field) >= 0) {
                fprintf(stderr, "ERROR: --list: line %u: duplicate pak name '%s'\n",
                        line_number, field);
                return 0;
            }
            if (g_list_count == MAX_ENTRIES) {
                fprintf(stderr, "ERROR: --list: more than %d names\n", MAX_ENTRIES);
                return 0;
            }
            g_list_names[g_list_count++] = field;
        }
        line = next;
    }
    if (!saw_header) {
        fprintf(stderr, "ERROR: --list: line 1: missing '%s' header\n", LIST_HEADER);
        return 0;
    }
    g_list_active = 1;
    return 1;
}

static void add_file(const char *rel_path, const char *abs_path) {
    /* --list: inputs that are not listed are simply not packed. */
    if (g_list_active && list_index(rel_path) < 0) return;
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
    if (!platform_file_size(abs_path, &sz)) {
        fprintf(stderr, "ERROR: cannot query file size for '%s'\n", abs_path);
        g_path_error = 1;
        return;
    }

    if (sz > 0xFFFFFFFFull) {
        fprintf(stderr, "ERROR: '%s' exceeds 4 GB limit (PAK format uses u32 sizes)\n",
                abs_path);
        g_path_error = 1;
        return;
    }

    u32 name_len = (u32)strlen(rel_path) + 1;
    /* R105-2: Bounds-check g_names to prevent buffer overflow when
     * relative paths exceed MAX_PATH_LEN or total name data exceeds buffer. */
    if (g_name_size + name_len > MAX_ENTRIES * MAX_PATH_LEN) {
        fprintf(stderr, "ERROR: name buffer full at '%s'\n", rel_path);
        g_path_error = 1;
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

static void scan_file(const char *rel_path, const char *abs_path, void *user) {
    (void)user;
    add_file(rel_path, abs_path);
}

/* Every traversal failure aborts the run: a pak built from a partial or
 * misclassified tree would silently miss content. */
static void scan_error(PakTreeErrorKind kind, const char *operation,
                       const char *path, void *user) {
    (void)user;
    switch (kind) {
    case PAK_TREE_ERROR_PATH:
        fprintf(stderr, "ERROR: %s path exceeds 1023 bytes (truncation would corrupt the pak)\n",
                operation);
        break;
    case PAK_TREE_ERROR_OPEN:
        fprintf(stderr, "ERROR: cannot open directory '%s'\n", path);
        break;
    case PAK_TREE_ERROR_ENUM:
        fprintf(stderr, "ERROR: cannot enumerate directory '%s'\n", path);
        break;
    case PAK_TREE_ERROR_STAT:
        fprintf(stderr, "ERROR: cannot classify '%s'\n", path);
        break;
    }
    g_path_error = 1;
}

static void scan_dir(const char *base_dir, const char *rel_prefix) {
    pak_tree_walk(base_dir, rel_prefix, scan_file, scan_error, NULL);
}

/* Streams a file's bytes into the atomic output writer (out != NULL) and/or
 * through the CRC-32 (crc != NULL). The header and entry table precede the
 * data, so main runs a checksum pass over every input before the output is
 * opened; a read failure there leaves an existing pak untouched. The write
 * pass recomputes the CRC so main can refuse an input that changed in
 * between. Exactly `size` bytes are consumed, as recorded when the file was
 * scanned; a file that is now longer is refused instead of being packed as a
 * truncated prefix. On Windows, uses memory-mapped I/O for zero-copy. */
static int stream_file_data(const char *path, u32 size, PlatformAtomicWriter *out,
                            u32 *crc) {
#ifdef _WIN32
    HANDLE hFile = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL,
                                OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (hFile == INVALID_HANDLE_VALUE) {
        fprintf(stderr, "ERROR: cannot open '%s' (err %lu)\n", path,
                GetLastError());
        return 0;
    }

    /* The view covers the file as it is now; mapping a file that shrank since
     * it was scanned and reading `size` bytes would fault past its end. */
    LARGE_INTEGER current;
    if (!GetFileSizeEx(hFile, &current) || current.QuadPart < (LONGLONG)size) {
        fprintf(stderr, "ERROR: '%s' is smaller than when it was scanned\n", path);
        CloseHandle(hFile);
        return 0;
    }
    if (current.QuadPart > (LONGLONG)size) {
        fprintf(stderr, "ERROR: '%s' grew since it was scanned\n", path);
        CloseHandle(hFile);
        return 0;
    }
    if (size == 0) { /* nothing to map or write for an empty file */
        CloseHandle(hFile);
        return 1;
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

    if (crc) *crc = crc32_update(*crc, data, size);
    if (out && !platform_atomic_writer_write(out, data, size)) {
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
        if (crc) *crc = crc32_update(*crc, buf, chunk);
        if (out && !platform_atomic_writer_write(out, buf, chunk)) {
            fprintf(stderr, "ERROR: failed to write data for '%s' (disk full?)\n", path);
            fclose(fp);
            return 0;
        }
        remaining -= chunk;
    }
    if (fread(buf, 1, 1, fp) != 0) {
        fprintf(stderr, "ERROR: '%s' grew since it was scanned\n", path);
        fclose(fp);
        return 0;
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

/* Rebuilds the entry arrays in list order; a listed name with no input is
 * an error (the pak would silently miss a file the run needed). */
static int order_by_list(void) {
    static PakEntry entries[MAX_ENTRIES];
    static char paths[MAX_ENTRIES][MAX_PATH_LEN];
    static char names[MAX_ENTRIES * MAX_PATH_LEN];
    u32 name_size = 0;
    int ok = 1;
    for (u32 l = 0; l < g_list_count; l++) {
        u32 found = g_entry_count;
        for (u32 i = 0; i < g_entry_count; i++) {
            if (strcmp(g_names + g_entries[i].name_offset, g_list_names[l]) == 0) {
                found = i;
                break;
            }
        }
        if (found == g_entry_count) {
            fprintf(stderr, "ERROR: --list: '%s' is listed but not among the inputs\n",
                    g_list_names[l]);
            ok = 0;
            continue;
        }
        u32 len = (u32)strlen(g_list_names[l]) + 1u;
        entries[l] = g_entries[found];
        entries[l].name_offset = name_size;
        memcpy(names + name_size, g_list_names[l], len);
        name_size += len;
        memcpy(paths[l], g_paths[found], sizeof(paths[l]));
    }
    if (!ok) return 0;
    memcpy(g_entries, entries, sizeof(PakEntry) * g_list_count);
    memcpy(g_paths, paths, sizeof(paths[0]) * g_list_count);
    memcpy(g_names, names, name_size);
    g_name_size = name_size;
    g_entry_count = g_list_count;
    return 1;
}

int main(int argc, char **argv) {
    int first = 1;
    if (argc >= 2 && strcmp(argv[1], "--list") == 0) {
        if (argc < 3) {
            fprintf(stderr, "ERROR: --list requires a file\n");
            return 1;
        }
        if (!load_list(argv[2])) return 1;
        first = 3;
    }
    if (argc - first < 2) {
        fprintf(stderr, "Usage: %s [--list FILE] <output.pak> <input_dir_or_file> [...]\n",
                argv[0]);
        return 1;
    }

    const char *output = argv[first];

    for (int i = first + 1; i < argc; i++) {
        PlatformPathKind input_kind = platform_path_kind(argv[i]);
        if (input_kind == PLATFORM_PATH_KIND_DIRECTORY) {
            scan_dir(argv[i], "");
        } else if (input_kind == PLATFORM_PATH_KIND_REGULAR) {
            const char *name = basename_of(argv[i]);
            add_file(name, argv[i]);
        } else if (input_kind == PLATFORM_PATH_KIND_ERROR) {
            fprintf(stderr, "ERROR: input '%s' not found or not accessible\n", argv[i]);
            g_path_error = 1;
        } else {
            fprintf(stderr, "ERROR: input '%s' is not a regular file or directory\n",
                    argv[i]);
            g_path_error = 1;
        }
    }

    /* R428: any input, traversal, size, path, duplicate-name or overflow
     * error during scanning means the pak would be incomplete or corrupt —
     * abort instead of writing it. */
    if (g_path_error) {
        fprintf(stderr, "ERROR: aborting due to input errors above\n");
        return 1;
    }

    if (g_list_active && !order_by_list()) {
        fprintf(stderr, "ERROR: aborting due to --list errors above\n");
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

    /* Checksum pass: read each input once in 64 KiB chunks (mapped on
     * Windows) after the 4 GB guards and before the output is opened. */
    for (u32 i = 0; i < g_entry_count; i++) {
        u32 crc = 0u;
        if (!stream_file_data(g_paths[i], g_entries[i].size, NULL, &crc)) {
            fprintf(stderr, "ERROR: aborting; previous target unchanged\n");
            return 1;
        }
        g_entries[i].crc32 = crc;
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
    u32 version = PAK_VERSION;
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
        u32 crc = 0u;
        if (!stream_file_data(g_paths[i], g_entries[i].size, out, &crc)) {
            platform_atomic_writer_abort(out);
            report_atomic_diagnostic(&diagnostic);
            return 1;
        }
        /* The entry table already holds the checksum-pass CRC; bytes that
         * differ now would make a pak that fails its own check. */
        if (crc != g_entries[i].crc32) {
            fprintf(stderr, "ERROR: input changed during packing: %s\n", g_paths[i]);
            fprintf(stderr, "ERROR: aborting; previous target unchanged\n");
            platform_atomic_writer_abort(out);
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
