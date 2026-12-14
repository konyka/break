#pragma once
/* break_crash internals shared with tests/test_break_crash.c only (not part
 * of the public API; static inline, so the break_crash archive exports no
 * extra symbols). */

#include <core/types.h>

#include <stdlib.h>
#include <string.h>

/* One /proc/<pid>/maps line: "start-end perms offset dev inode [path]". */
typedef struct BcMapsLine {
    u64 start;
    u64 end;
    u64 offset;
    const char *path;  /* points into the line; NOT NUL-terminated */
    usize path_len;    /* EOL, trailing spaces and a " (deleted)" marker dropped */
    bool is_stack;     /* the pathname is exactly "[stack]" (the main thread's stack) */
} BcMapsLine;

/* False when the address range or the offset does not parse, or end <= start. */
static inline bool bc_maps_parse_line(const char *line, BcMapsLine *out) {
    static const char deleted[] = " (deleted)";
    const usize deleted_len = sizeof(deleted) - 1u;
    const char *p = line;
    char *endp = NULL;
    u64 start, end, off;
    usize plen;
    int f;
    start = strtoull(p, &endp, 16);
    if (endp == p || *endp != '-') return false;
    end = strtoull(endp + 1, &endp, 16);
    if (end <= start) return false;
    p = endp;
    /* skip the perms field, then parse the file offset */
    while (*p == ' ') p++;
    while (*p && *p != ' ') p++;
    while (*p == ' ') p++;
    off = strtoull(p, &endp, 16);
    if (endp == p) return false;
    p = endp;
    /* skip the dev and inode fields */
    for (f = 0; f < 2; f++) {
        while (*p == ' ') p++;
        while (*p && *p != ' ') p++;
    }
    while (*p == ' ') p++;
    /* path runs to EOL and may contain spaces */
    plen = strcspn(p, "\r\n");
    while (plen > 0 && p[plen - 1] == ' ') plen--;
    if (plen >= deleted_len && memcmp(p + plen - deleted_len, deleted, deleted_len) == 0) {
        plen -= deleted_len;
    }
    out->start = start;
    out->end = end;
    out->offset = off;
    out->path = p;
    out->path_len = plen;
    out->is_stack = plen == 7u && memcmp(p, "[stack]", 7u) == 0;
    return true;
}
