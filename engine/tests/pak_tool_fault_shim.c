/* Link-time fault injection for the packer/verify_pak test builds. Linked
 * with -Wl,--wrap=readdir,--wrap=stat into dedicated copies of the tools;
 * the production executables never contain it. Faults are armed through the
 * environment and each injection prints a marker so a test can prove that
 * the fault actually happened:
 *   PAK_TOOL_FAULT_READDIR=1          first readdir fails with EIO.
 *   PAK_TOOL_FAULT_STAT_PATH=<path>   stat on <path> fails with EIO on call
 *   PAK_TOOL_FAULT_STAT_CALL=<n>      number n (1-based, default 1). */
#define _DEFAULT_SOURCE

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

struct dirent *__real_readdir(DIR *dir);
int __real_stat(const char *path, struct stat *st);

static int g_readdir_pending = -1;
static int g_stat_matches;

struct dirent *__wrap_readdir(DIR *dir) {
    if (g_readdir_pending < 0) g_readdir_pending = getenv("PAK_TOOL_FAULT_READDIR") != NULL;
    if (g_readdir_pending) {
        g_readdir_pending = 0;
        fputs("PAK_TOOL_FAULT_INJECTED readdir\n", stderr);
        errno = EIO;
        return NULL;
    }
    return __real_readdir(dir);
}

int __wrap_stat(const char *path, struct stat *st) {
    const char *target = getenv("PAK_TOOL_FAULT_STAT_PATH");
    if (target && path && strcmp(path, target) == 0) {
        const char *call = getenv("PAK_TOOL_FAULT_STAT_CALL");
        int wanted = call ? atoi(call) : 1;
        if (++g_stat_matches == wanted) {
            fprintf(stderr, "PAK_TOOL_FAULT_INJECTED stat %d\n", wanted);
            errno = EIO;
            return -1;
        }
    }
    return __real_stat(path, st);
}
