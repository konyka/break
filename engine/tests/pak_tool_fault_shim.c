/* Link-time fault injection for the packer/verify_pak test builds. Linked
 * with -Wl,--wrap= for readdir, readdir64, stat, stat64, fopen, fopen64 and
 * fread into dedicated copies of the tools (the 64 names are used under
 * _FILE_OFFSET_BITS=64; the copies are built without _FORTIFY_SOURCE so
 * fread is not redirected to __fread_chk); the production executables never
 * contain it. Faults are armed through the environment and each injection
 * prints a marker so a test can prove that the fault actually happened:
 *   PAK_TOOL_FAULT_READDIR=1          first readdir fails with EIO.
 *   PAK_TOOL_FAULT_STAT_PATH=<path>   stat on <path> fails with EIO on call
 *   PAK_TOOL_FAULT_STAT_CALL=<n>      number n (1-based, default 1).
 *   PAK_TOOL_FAULT_CHANGE_PATH=<path> the first fread from the second fopen
 *                                     of <path> returns its first byte XOR
 *                                     0x01, as if the file changed between
 *                                     the packer's checksum and write passes.
 *   PAK_TOOL_FAULT_GROW_PATH=<path>   the first fopen of <path> appends one
 *                                     byte to it first, as if the file grew
 *                                     after the packer scanned its size. */
#define _DEFAULT_SOURCE
#define _LARGEFILE64_SOURCE

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct dirent *__real_readdir(DIR *dir);
struct dirent64 *__real_readdir64(DIR *dir);
int __real_stat(const char *path, struct stat *st);
int __real_stat64(const char *path, struct stat64 *st);
FILE *__real_fopen(const char *path, const char *mode);
FILE *__real_fopen64(const char *path, const char *mode);
size_t __real_fread(void *buf, size_t size, size_t n, FILE *fp);

static int g_readdir_pending = -1;
static int g_stat_matches;
static int g_change_opens;
static FILE *g_change_fp;
static int g_grow_done;

static void grow_before_open(const char *path) {
    const char *target = getenv("PAK_TOOL_FAULT_GROW_PATH");
    if (g_grow_done || !target || !path || strcmp(path, target) != 0) return;
    g_grow_done = 1;
    FILE *fp = __real_fopen(path, "ab");
    if (!fp) return;
    if (fputc('+', fp) != EOF) fputs("PAK_TOOL_FAULT_INJECTED grow\n", stderr);
    fclose(fp);
}

static int inject_readdir_fault(void) {
    if (g_readdir_pending < 0) g_readdir_pending = getenv("PAK_TOOL_FAULT_READDIR") != NULL;
    if (!g_readdir_pending) return 0;
    g_readdir_pending = 0;
    fputs("PAK_TOOL_FAULT_INJECTED readdir\n", stderr);
    errno = EIO;
    return 1;
}

static int inject_stat_fault(const char *path) {
    const char *target = getenv("PAK_TOOL_FAULT_STAT_PATH");
    if (!target || !path || strcmp(path, target) != 0) return 0;
    const char *call = getenv("PAK_TOOL_FAULT_STAT_CALL");
    int wanted = call ? atoi(call) : 1;
    if (++g_stat_matches != wanted) return 0;
    fprintf(stderr, "PAK_TOOL_FAULT_INJECTED stat %d\n", wanted);
    errno = EIO;
    return 1;
}

struct dirent *__wrap_readdir(DIR *dir) {
    return inject_readdir_fault() ? NULL : __real_readdir(dir);
}

struct dirent64 *__wrap_readdir64(DIR *dir) {
    return inject_readdir_fault() ? NULL : __real_readdir64(dir);
}

int __wrap_stat(const char *path, struct stat *st) {
    return inject_stat_fault(path) ? -1 : __real_stat(path, st);
}

int __wrap_stat64(const char *path, struct stat64 *st) {
    return inject_stat_fault(path) ? -1 : __real_stat64(path, st);
}

static FILE *track_change_open(const char *path, FILE *fp) {
    const char *target = getenv("PAK_TOOL_FAULT_CHANGE_PATH");
    if (fp && target && path && strcmp(path, target) == 0 && ++g_change_opens == 2)
        g_change_fp = fp;
    return fp;
}

FILE *__wrap_fopen(const char *path, const char *mode) {
    grow_before_open(path);
    return track_change_open(path, __real_fopen(path, mode));
}

FILE *__wrap_fopen64(const char *path, const char *mode) {
    grow_before_open(path);
    return track_change_open(path, __real_fopen64(path, mode));
}

size_t __wrap_fread(void *buf, size_t size, size_t n, FILE *fp) {
    size_t got = __real_fread(buf, size, n, fp);
    if (fp && fp == g_change_fp && got > 0 && size > 0) {
        g_change_fp = NULL;
        ((unsigned char *)buf)[0] ^= 0x01u;
        fputs("PAK_TOOL_FAULT_INJECTED change\n", stderr);
    }
    return got;
}
