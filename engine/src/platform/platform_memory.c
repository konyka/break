#include <platform/platform_memory.h>

#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#ifndef PSAPI_VERSION
#define PSAPI_VERSION 2
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#elif defined(__linux__)
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#endif

#if defined(__linux__) || defined(BREAK_PLATFORM_MEMORY_TESTING)

#define MEMORY_FIELD_RSS 1u
#define MEMORY_FIELD_HWM 2u
#define MEMORY_FIELD_SIZE 4u

static bool memory_blank(char c)
{
    return c == ' ' || c == '\t';
}

/* "<blanks><decimal><blanks>kB<blanks>[\r]" covering exactly [p, end). */
static bool memory_parse_kb(const char *p, const char *end, u64 *out_bytes)
{
    u64 value = 0u;
    const char *digits;
    while (p < end && memory_blank(*p)) p++;
    digits = p;
    while (p < end && *p >= '0' && *p <= '9') {
        u64 digit = (u64)(*p - '0');
        if (value > (UINT64_MAX - digit) / 10u) return false;
        value = value * 10u + digit;
        p++;
    }
    if (p == digits || p == end || !memory_blank(*p)) return false;
    while (p < end && memory_blank(*p)) p++;
    if (end - p < 2 || p[0] != 'k' || p[1] != 'B') return false;
    p += 2;
    while (p < end && (memory_blank(*p) || *p == '\r')) p++;
    if (p != end) return false;
    if (value > UINT64_MAX / 1024u) return false;
    *out_bytes = value * 1024u;
    return true;
}

static bool memory_key(const char *line, const char *end, const char *key, const char **rest)
{
    usize length = strlen(key);
    if ((usize)(end - line) < length || memcmp(line, key, length) != 0) return false;
    *rest = line + length;
    return true;
}

/* One line without its '\n'. *seen collects the fields read well. */
static void memory_parse_line(const char *line, const char *end, PlatformMemoryInfo *info,
                              u32 *seen)
{
    const char *rest = NULL;
    u64 bytes = 0u;
    if (memory_key(line, end, "VmRSS:", &rest)) {
        if (memory_parse_kb(rest, end, &bytes)) {
            info->resident_bytes = bytes;
            *seen |= MEMORY_FIELD_RSS;
        }
    } else if (memory_key(line, end, "VmHWM:", &rest)) {
        if (memory_parse_kb(rest, end, &bytes)) {
            info->peak_resident_bytes = bytes;
            *seen |= MEMORY_FIELD_HWM;
        }
    } else if (memory_key(line, end, "VmSize:", &rest)) {
        if (memory_parse_kb(rest, end, &bytes)) {
            info->virtual_bytes = bytes;
            *seen |= MEMORY_FIELD_SIZE;
        }
    }
}

/* Lines in [text, end); a final line without '\n' counts. Returns the start
 * of an unterminated tail when keep_tail is set (streaming), else end. */
static const char *memory_parse_lines(const char *text, const char *end, bool keep_tail,
                                      PlatformMemoryInfo *info, u32 *seen)
{
    const char *p = text;
    while (p < end) {
        const char *line_end = (const char *)memchr(p, '\n', (usize)(end - p));
        if (!line_end) {
            if (keep_tail) return p;
            line_end = end;
        }
        memory_parse_line(p, line_end, info, seen);
        p = line_end < end ? line_end + 1 : end;
    }
    return end;
}

static bool memory_finish(PlatformMemoryInfo *out, const PlatformMemoryInfo *info, u32 seen)
{
    if (!(seen & MEMORY_FIELD_RSS)) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    out->resident_bytes = info->resident_bytes;
    out->peak_resident_bytes = (seen & MEMORY_FIELD_HWM) ? info->peak_resident_bytes : 0u;
    out->virtual_bytes = (seen & MEMORY_FIELD_SIZE) ? info->virtual_bytes : 0u;
    return true;
}
#endif

#ifdef BREAK_PLATFORM_MEMORY_TESTING
bool platform_memory_parse_proc_status(const char *text, PlatformMemoryInfo *out)
{
    PlatformMemoryInfo info;
    u32 seen = 0u;
    if (!out) return false;
    if (!text) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    memset(&info, 0, sizeof(info));
    (void)memory_parse_lines(text, text + strlen(text), false, &info, &seen);
    return memory_finish(out, &info, seen);
}
#endif

#if defined(_WIN32)
static bool memory_query_os(PlatformMemoryInfo *out)
{
    PROCESS_MEMORY_COUNTERS_EX counters;
    memset(&counters, 0, sizeof(counters));
    counters.cb = (DWORD)sizeof(counters);
    if (!K32GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS *)&counters,
                                 (DWORD)sizeof(counters)) ||
        counters.WorkingSetSize == 0u) {
        return false;
    }
    out->resident_bytes = (u64)counters.WorkingSetSize;
    out->peak_resident_bytes = (u64)counters.PeakWorkingSetSize;
    out->virtual_bytes = (u64)counters.PrivateUsage;
    return true;
}
#elif defined(__APPLE__)
static bool memory_query_os(PlatformMemoryInfo *out)
{
    mach_task_basic_info_data_t info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    memset(&info, 0, sizeof(info));
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &count) !=
            KERN_SUCCESS ||
        info.resident_size == 0u) {
        return false;
    }
    out->resident_bytes = (u64)info.resident_size;
    out->peak_resident_bytes = (u64)info.resident_size_max;
    out->virtual_bytes = (u64)info.virtual_size;
    return true;
}
#elif defined(__linux__)
#define MEMORY_STATUS_BUFFER_BYTES 4096u

/* Streams /proc/self/status through one fixed stack buffer: complete lines
 * are parsed as they arrive, an unterminated tail moves to the front, and a
 * line longer than the buffer (a huge Groups: list) is skipped. */
static bool memory_query_os(PlatformMemoryInfo *out)
{
    char buffer[MEMORY_STATUS_BUFFER_BYTES];
    PlatformMemoryInfo info;
    usize used = 0u;
    u32 seen = 0u;
    bool skipping = false;
    int flags = O_RDONLY;
    int fd;
#ifdef O_CLOEXEC
    flags |= O_CLOEXEC;
#endif
    memset(&info, 0, sizeof(info));
    do {
        fd = open("/proc/self/status", flags);
    } while (fd < 0 && errno == EINTR);
    if (fd < 0) return false;
    for (;;) {
        ssize_t got = read(fd, buffer + used, sizeof(buffer) - used);
        const char *tail;
        const char *start;
        const char *end;
        if (got < 0) {
            if (errno == EINTR) continue;
            (void)close(fd);
            return false;
        }
        if (got == 0) {
            if (!skipping && used > 0u)
                (void)memory_parse_lines(buffer, buffer + used, false, &info, &seen);
            break;
        }
        start = buffer;
        end = buffer + used + (usize)got;
        if (skipping) {
            const char *newline = (const char *)memchr(start, '\n', (usize)(end - start));
            if (!newline) {
                used = 0u;
                continue;
            }
            start = newline + 1;
            skipping = false;
        }
        tail = memory_parse_lines(start, end, true, &info, &seen);
        used = (usize)(end - tail);
        if (used == sizeof(buffer)) {
            used = 0u;
            skipping = true;
        } else if (used > 0u) {
            memmove(buffer, tail, used);
        }
    }
    (void)close(fd);
    return memory_finish(out, &info, seen);
}
#else
static bool memory_query_os(PlatformMemoryInfo *out)
{
    (void)out;
    return false;
}
#endif

bool platform_memory_query(PlatformMemoryInfo *out)
{
    PlatformMemoryInfo info;
    if (!out) return false;
    memset(&info, 0, sizeof(info));
    if (!memory_query_os(&info)) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    *out = info;
    return true;
}

bool platform_memory_format_bytes(u64 bytes, char *out, usize capacity)
{
    static const char *const units[] = {"B", "KiB", "MiB", "GiB", "TiB", "PiB", "EiB"};
    const u32 last = (u32)(sizeof(units) / sizeof(units[0])) - 1u;
    char text[32];
    int written;
    u32 unit = 0u;
    if (!out || capacity == 0u) return false;
    if (bytes < 1024u) {
        written = snprintf(text, sizeof(text), "%u B", (unsigned)bytes);
    } else {
        u64 tenths = 0u;
        while (unit < last && (bytes >> (10u * (unit + 1u))) != 0u) unit++;
        for (;;) {
            u32 shift = 10u * unit;
            u64 whole = bytes >> shift;
            u64 rem = bytes & ((UINT64_C(1) << shift) - 1u);
            /* rem < 2^60, so rem * 10 + 2^59 stays below 2^64 */
            tenths = whole * 10u + (rem * 10u + (UINT64_C(1) << (shift - 1u))) / (UINT64_C(1) << shift);
            if (tenths < 10240u || unit == last) break;
            unit++;
        }
        written = snprintf(text, sizeof(text), "%llu.%u %s", (unsigned long long)(tenths / 10u),
                           (unsigned)(tenths % 10u), units[unit]);
    }
    if (written < 0 || (usize)written >= capacity) return false;
    memcpy(out, text, (usize)written + 1u);
    return true;
}
