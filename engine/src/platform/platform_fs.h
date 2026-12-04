#pragma once
/* Stage 4 scene editor Phase 3 Task 1: bounded one-level directory listing
 * — the plan's ONE additive PAL function (Global Constraints), filling the
 * repo's missing directory-enumeration primitive. POSIX: opendir/readdir
 * with lstat (no symlink following). Win32: FindFirstFileA under _WIN32.
 *
 * Byte caps below INCLUDE the NUL terminator (the
 * BREAK_EDITOR_NAME_CAPACITY convention): a path of PLATFORM_FS_PATH_CAPACITY
 * bytes or more is rejected, an entry name of PLATFORM_FS_NAME_CAPACITY
 * bytes or more cannot be represented and is skipped (see below).
 *
 * Names are handled byte-wise with '/' as the separator on every platform
 * (Windows APIs accept '/'); no encoding re-normalization is performed. */

#include <core/types.h>

#define PLATFORM_FS_PATH_CAPACITY 1024u
#define PLATFORM_FS_NAME_CAPACITY 256u

typedef struct PlatformDirEntry { char name[256]; bool is_dir; } PlatformDirEntry;

/* Lists one directory level, bounded. Returns false on OS error/overflow of path.
 * entries written until capacity; out_count = TOTAL entries found (may exceed capacity
 * => truncation is detectable). Not recursive. Does not follow symlinks (POSIX: lstat).
 *
 * Precise contract:
 * - "." and ".." are never reported.
 * - Entry order is the OS enumeration order — NOT sorted (sorting is the
 *   caller's job; break_editor_assets sorts dirs-first byte-wise).
 * - is_dir is the lstat classification on POSIX: a symlink (even to a
 *   directory) reports is_dir == false — symlinks are never followed.
 *   Entries whose lstat fails mid-listing (e.g. deleted concurrently) are
 *   skipped and not counted.
 * - An entry whose name does not fit PLATFORM_FS_NAME_CAPACITY, or whose
 *   joined stat path would reach PLATFORM_FS_PATH_CAPACITY, is skipped
 *   entirely: it is neither written nor counted in *out_count.
 * - entries may be NULL when capacity == 0 (a pure counting probe);
 *   entries == NULL with capacity > 0 is a contract violation → false.
 * - On a false return *out_count is 0 and the entries content is
 *   unspecified. */
bool platform_list_dir(const char *path, PlatformDirEntry *entries, u32 capacity, u32 *out_count);

/* Streaming tool-side traversal PAL. This is separate from platform_list_dir;
 * the bounded, no-follow listing contract above is unchanged.
 *
 * platform_path_kind follows POSIX links with stat; POSIX dangling links are
 * ERROR. On Win32 GetFileAttributesA classifies the link itself: every existing
 * non-directory is REGULAR, while directories and junctions are DIRECTORY;
 * whether a link target exists is determined by a later open. Inaccessible or
 * missing paths and invalid arguments are ERROR. POSIX non-regular,
 * non-directory objects are OTHER. This is a best-effort classification for
 * trusted tool inputs, not a security check for untrusted paths: classification
 * and later use are separate OS operations and can race.
 * Recursive callers must enforce their own 1024-byte path limit. */
typedef enum PlatformPathKind {
    PLATFORM_PATH_KIND_ERROR = 0,
    PLATFORM_PATH_KIND_REGULAR,
    PLATFORM_PATH_KIND_DIRECTORY,
    PLATFORM_PATH_KIND_OTHER
} PlatformPathKind;
PlatformPathKind platform_path_kind(const char *path);

/* A reader yields entry names in native OS order, without sorting, recursion
 * or type classification. Only exact "." and ".." are excluded. open rejects
 * NULL/empty paths and non-directories, sets *out_reader to NULL on failure,
 * and returns PATH_TOO_LONG when path does not fit PLATFORM_FS_PATH_CAPACITY.
 * The native empty-directory distinction is intentional: POSIX open succeeds
 * and next returns END; Win32 FindFirstFileA reports ERROR_FILE_NOT_FOUND, so
 * open returns ERROR. This preserves existing packer/verify empty-tree behavior.
 *
 * next returns PATH_TOO_LONG when out_capacity cannot hold the current name
 * plus NUL; that entry is consumed and the next call advances. Invalid next
 * arguments return ERROR without consuming an entry. readdir/FindNextFile
 * errors are ERROR and distinct from END. close consumes the reader on every
 * path; close(NULL) is a no-op. */
typedef struct PlatformDirReader PlatformDirReader;
typedef enum PlatformDirStatus {
    PLATFORM_DIR_STATUS_OK = 0,
    PLATFORM_DIR_STATUS_END,
    PLATFORM_DIR_STATUS_ERROR,
    PLATFORM_DIR_STATUS_PATH_TOO_LONG
} PlatformDirStatus;
PlatformDirStatus platform_dir_open(const char *path, PlatformDirReader **out_reader);
PlatformDirStatus platform_dir_next(PlatformDirReader *reader, char *out_name, usize out_capacity);
void platform_dir_close(PlatformDirReader *reader);

/* ---------------------------------------------------------------- */
/* Stage 5 Phase A Task 3: write-side PAL. The POSIX and Win32       */
/* implementations share the durability contract below.              */
/*                                                                   */
/* Crash-safety ordering of a commit (the durability contract):      */
/*   1. fsync the tmp file (payload bytes durable)                   */
/*   2. close the tmp file                                           */
/*   3. rename the tmp over the target (atomic same-filesystem       */
/*      replacement — the tmp lives in the target's directory)       */
/*   4. fsync the containing directory (the rename itself durable)   */
/* Any failed step → commit returns false. A failure before step 3   */
/* leaves the target untouched. The tmp is unlinked on every failure */
/* whose containing directory still permits it — a write-denied      */
/* (e.g. 0444) directory denies the cleanup unlink too (POSIX        */
/* reality): there the fail-closed guarantees are false returned,    */
/* target untouched, handle consumed, and the write path already     */
/* fails at open (mkstemp EACCES) so no tmp ever exists.             */
/*                                                                   */
/* Handle discipline: commit and abort CONSUME the writer (it is     */
/* freed) on every outcome — a consumed handle must not be used      */
/* again; callers set it to NULL. abort(NULL) is a safe no-op and    */
/* commit(NULL) returns false, so the consume-then-NULL idiom is     */
/* idempotent in the free(NULL) sense. A failed write latches the    */
/* writer into a sticky failure state: later writes return false     */
/* and commit degenerates to abort (false, no rename).               */
/*                                                                   */
/* POSIX: the committed file carries mkstemp's 0600 mode; callers    */
/* needing other modes chmod after commit. platform_file_size and    */
/* platform_file_mtime follow symlinks (stat(2)); file size requires */
/* a regular file, while mtime accepts files and directories.        */
/* platform_mkdir uses mode 0755. Paths are bounded by                 */
/* PLATFORM_FS_PATH_CAPACITY; only the atomic writer needs room for    */
/* its ".tmpXXXXXX" suffix.                                            */
/* ---------------------------------------------------------------- */

/* platform_fs.h write-side PAL additions. The optional diagnostic open
 * reports the first failed atomic API with saved OS/CRT errors. */

/* Opens "<path>.tmpXXXXXX" in the SAME directory as path (rename atomicity requires
 * same filesystem). Only ONE writer per instance; not thread-safe. */
/* commit_status consumes the writer like commit. SUCCESS_DURABLE means all
 * platform durability steps completed. NOT_COMMITTED_TARGET_UNCHANGED covers
 * failures before rename. RENAMED_DURABILITY_UNKNOWN means rename succeeded
 * but a later directory durability step failed. The legacy bool commit maps
 * only SUCCESS_DURABLE to true, preserving its previous false for both other
 * outcomes. Win32 uses MoveFileEx(WRITE_THROUGH) instead of directory fsync. */
typedef enum PlatformAtomicCommitResult {
    PLATFORM_ATOMIC_SUCCESS_DURABLE = 0,
    PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED,
    PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN
} PlatformAtomicCommitResult;

typedef struct PlatformAtomicWriter PlatformAtomicWriter;
typedef struct PlatformAtomicWriterDiagnostic {
    const char *step;
    i64 raw_result;
    u64 os_error;
    int crt_error;
    u64 got;
    u64 expected;
    char temporary_path[PLATFORM_FS_PATH_CAPACITY];
    char target_path[PLATFORM_FS_PATH_CAPACITY];
} PlatformAtomicWriterDiagnostic;
PlatformAtomicWriter *platform_atomic_writer_open(const char *path);     /* NULL on error */
/* Same open contract, with optional caller-owned first-failure diagnostics.
 * The diagnostic must outlive the writer; step points to static storage. */
PlatformAtomicWriter *platform_atomic_writer_open_diagnostic(
    const char *path, PlatformAtomicWriterDiagnostic *diagnostic);
bool platform_atomic_writer_write(PlatformAtomicWriter *w, const void *data, usize len); /* false → abort state */
bool platform_atomic_writer_commit(PlatformAtomicWriter *w);  /* fsync file, close, rename over path,
                                                                 fsync directory, free writer */
PlatformAtomicCommitResult platform_atomic_writer_commit_status(PlatformAtomicWriter *w);
void platform_atomic_writer_abort(PlatformAtomicWriter *w);   /* close + unlink tmp + free; idempotent */

bool platform_mkdir(const char *path);                        /* single level; true if exists-as-dir */
bool platform_file_size(const char *path, u64 *out_size);     /* false if missing/not-regular */
/* Unix seconds; 0 means invalid, missing, failed or outside the u32 range.
 * Files and directories are accepted; links are followed. */
u32 platform_file_mtime(const char *path);
