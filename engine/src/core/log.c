/* clock_gettime and fsync need a feature-test macro before any system header;
 * many targets compile this TU without the engine's define. On Darwin a bare
 * _POSIX_C_SOURCE 199309L hides snprintf and fsync, so use _DARWIN_C_SOURCE. */
#if defined(__APPLE__)
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE 1
#endif
#elif !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 199309L
#endif

#include <core/log.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#else
#include <sched.h>
#include <time.h>
#include <unistd.h>
#endif

typedef struct LogSinkSlot {
    LogSinkFn fn;
    void *user;
    LogLevel min_level;
    u32 generation;
    bool active;
} LogSinkSlot;

#define LOG_HANDLE_SLOT_MASK 0xffu
#define LOG_HANDLE_GENERATION_MASK 0xffffffu
#define LOG_NO_SINK_LEVEL ((int)LOG_FATAL + 1)

static atomic_int g_min_level = LOG_INFO;
static atomic_bool g_stderr_enabled = true;
/* Lowest min_level over the active sinks (LOG_NO_SINK_LEVEL when none), so
 * log_write can reject a record without taking the lock. */
static atomic_int g_sink_floor = LOG_NO_SINK_LEVEL;
static _Atomic u64 g_dropped_reentrant;
/* Raw monotonic microseconds of the first log_write, plus one (0 = unset). */
static _Atomic u64 g_time_base_plus_one;

/* Guards g_sinks and serializes every fan-out (stderr included), so all
 * outputs see records in the same order. */
static atomic_flag g_sink_lock = ATOMIC_FLAG_INIT;
static LogSinkSlot g_sinks[LOG_MAX_SINKS];
static _Thread_local bool tls_in_sink;

static const char *level_strings[] = {
    "TRACE", "DEBUG", "INFO", "WARN", "ERROR", "FATAL",
};

static const char *level_colors[] = {
    "\033[90m", "\033[36m", "\033[32m", "\033[33m", "\033[31m", "\033[35m",
};

static LogLevel log_clamp_level(LogLevel level) {
    if (level < LOG_TRACE) return LOG_TRACE;
    if (level > LOG_FATAL) return LOG_FATAL;
    return level;
}

#define LOG_LOCK_SPINS_BEFORE_YIELD 64u

/* A holder may be blocked in fwrite to stderr or in a sink, so waiters spin
 * briefly and then give up the CPU. sched_yield is in libc and SwitchToThread
 * in kernel32: no new link dependency. */
static void log_lock(void) {
    u32 spins = 0u;
    while (atomic_flag_test_and_set_explicit(&g_sink_lock, memory_order_acquire)) {
        if (++spins < LOG_LOCK_SPINS_BEFORE_YIELD) continue;
        spins = 0u;
#if defined(_WIN32)
        (void)SwitchToThread();
#else
        (void)sched_yield();
#endif
    }
}

static void log_unlock(void) {
    atomic_flag_clear_explicit(&g_sink_lock, memory_order_release);
}

/* Caller holds the lock. */
static void log_update_sink_floor(void) {
    int floor = LOG_NO_SINK_LEVEL;
    for (u32 i = 0u; i < LOG_MAX_SINKS; ++i) {
        if (g_sinks[i].active && (int)g_sinks[i].min_level < floor)
            floor = (int)g_sinks[i].min_level;
    }
    atomic_store_explicit(&g_sink_floor, floor, memory_order_relaxed);
}

/* Caller holds the lock. */
static LogSinkSlot *log_slot_for_handle(LogSinkHandle handle) {
    u32 slot = handle & LOG_HANDLE_SLOT_MASK;
    if (slot == 0u || slot > LOG_MAX_SINKS) return NULL;
    if (!g_sinks[slot - 1u].active) return NULL;
    if (g_sinks[slot - 1u].generation != (handle >> 8)) return NULL;
    return &g_sinks[slot - 1u];
}

static u64 log_raw_time_us(void) {
#if defined(_WIN32)
    LARGE_INTEGER frequency;
    LARGE_INTEGER counter;
    u64 f;
    u64 c;
    if (!QueryPerformanceFrequency(&frequency) || frequency.QuadPart <= 0 ||
        !QueryPerformanceCounter(&counter) || counter.QuadPart < 0)
        return 0u;
    f = (u64)frequency.QuadPart;
    c = (u64)counter.QuadPart;
    return (c / f) * 1000000u + (c % f) * 1000000u / f;
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0 || ts.tv_sec < 0 || ts.tv_nsec < 0)
        return 0u;
    return (u64)ts.tv_sec * 1000000u + (u64)ts.tv_nsec / 1000u;
#endif
}

static u64 log_time_us(void) {
    u64 now = log_raw_time_us();
    u64 base = atomic_load_explicit(&g_time_base_plus_one, memory_order_acquire);
    if (base == 0u) {
        u64 desired = now + 1u;
        if (atomic_compare_exchange_strong_explicit(&g_time_base_plus_one, &base, desired,
                                                    memory_order_acq_rel,
                                                    memory_order_acquire))
            base = desired;
    }
    base -= 1u;
    return now > base ? now - base : 0u;
}

/* Largest cut <= limit that does not split a UTF-8 sequence in text. */
static usize log_utf8_cut(const char *text, usize limit) {
    usize cut = limit;
    while (cut > 0u && ((unsigned char)text[cut] & 0xc0u) == 0x80u) cut--;
    return cut;
}

/* Cut a truncated message so it ends on a UTF-8 lead byte, then mark it. */
static void log_mark_truncated(char *msg) {
    memcpy(msg + log_utf8_cut(msg, LOG_MESSAGE_CAPACITY - 4u), "...", 4u);
}

void log_set_level(LogLevel level) {
    /* R420: clamp like log_write does — an out-of-range level (e.g.
     * log_set_level((LogLevel)99)) otherwise silently disables all logging. */
    if (level < LOG_TRACE) level = LOG_TRACE;
    if (level > LOG_FATAL) level = LOG_FATAL;
    atomic_store_explicit(&g_min_level, (int)level, memory_order_relaxed);
}

LogLevel log_get_level(void) {
    return (LogLevel)atomic_load_explicit(&g_min_level, memory_order_relaxed);
}

void log_set_stderr_enabled(bool enabled) {
    atomic_store_explicit(&g_stderr_enabled, enabled, memory_order_relaxed);
}

bool log_stderr_enabled(void) {
    return atomic_load_explicit(&g_stderr_enabled, memory_order_relaxed);
}

LogSinkHandle log_add_sink(LogSinkFn fn, void *user, LogLevel min_level) {
    LogSinkHandle handle = 0u;
    if (!fn || tls_in_sink) return 0u;
    min_level = log_clamp_level(min_level);
    log_lock();
    for (u32 i = 0u; i < LOG_MAX_SINKS; ++i) {
        if (g_sinks[i].active) continue;
        g_sinks[i].fn = fn;
        g_sinks[i].user = user;
        g_sinks[i].min_level = min_level;
        g_sinks[i].active = true;
        handle = (g_sinks[i].generation << 8) | (i + 1u);
        log_update_sink_floor();
        break;
    }
    log_unlock();
    return handle;
}

bool log_remove_sink(LogSinkHandle handle) {
    LogSinkSlot *slot;
    if (tls_in_sink) return false;
    log_lock();
    slot = log_slot_for_handle(handle);
    if (slot) {
        slot->active = false;
        slot->fn = NULL;
        slot->user = NULL;
        slot->generation = (slot->generation + 1u) & LOG_HANDLE_GENERATION_MASK;
        log_update_sink_floor();
    }
    log_unlock();
    return slot != NULL;
}

bool log_set_sink_level(LogSinkHandle handle, LogLevel min_level) {
    LogSinkSlot *slot;
    if (tls_in_sink) return false;
    min_level = log_clamp_level(min_level);
    log_lock();
    slot = log_slot_for_handle(handle);
    if (slot) {
        slot->min_level = min_level;
        log_update_sink_floor();
    }
    log_unlock();
    return slot != NULL;
}

const char *log_level_name(LogLevel level) {
    return level_strings[log_clamp_level(level)];
}

bool log_parse_level(const char *text, LogLevel *out) {
    if (!text || !out) return false;
    for (int level = LOG_TRACE; level <= LOG_FATAL; ++level) {
        const char *name = level_strings[level];
        usize i = 0u;
        for (; text[i] && name[i]; ++i) {
            char c = text[i];
            if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
            if (c != name[i]) break;
        }
        if (text[i] == '\0' && name[i] == '\0') {
            *out = (LogLevel)level;
            return true;
        }
    }
    return false;
}

u64 log_dropped_reentrant(void) {
    return atomic_load_explicit(&g_dropped_reentrant, memory_order_relaxed);
}

void log_write(LogLevel level, const char *file, int line,
               const char *fmt, ...) {
    /* R419: clamp level into the valid enum range — level_colors[] and
     * level_strings[] have exactly 6 entries; an out-of-range level (e.g. from
     * a cast or corrupt value) was an out-of-bounds read. */
    if (level < LOG_TRACE) level = LOG_TRACE;
    if (level > LOG_FATAL) level = LOG_FATAL;

    bool want_stderr = atomic_load_explicit(&g_stderr_enabled, memory_order_relaxed) &&
                       (int)level >= atomic_load_explicit(&g_min_level, memory_order_relaxed);
    bool want_sinks = (int)level >= atomic_load_explicit(&g_sink_floor, memory_order_relaxed);
    if (!want_stderr && !want_sinks) return;
    if (tls_in_sink) {
        atomic_fetch_add_explicit(&g_dropped_reentrant, 1u, memory_order_relaxed);
        return;
    }

    /* strrchr is SIMD-optimized in glibc, faster than manual linear scan */
    const char *slash = strrchr(file, '/');
#if defined(ENGINE_PLATFORM_WINDOWS) || defined(_WIN32)
    const char *backslash = strrchr(file, '\\');
    if (backslash && (!slash || backslash > slash)) slash = backslash;
#endif
    const char *basename = slash ? slash + 1 : file;

    char msg[LOG_MESSAGE_CAPACITY];
    va_list ap;
    va_list stderr_ap;
    va_start(ap, fmt);
    va_copy(stderr_ap, ap);
    int written = vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);
    bool fits = written >= 0 && written < (int)sizeof(msg);
    if (written < 0) msg[0] = '\0';
    else if (!fits) log_mark_truncated(msg);

    LogRecord record;
    record.level = level;
    record.file = basename;
    record.line = line;
    record.message = msg;
    record.time_us = log_time_us();

    log_lock();
    tls_in_sink = true;
    if (want_stderr) {
        fprintf(stderr, "%s[%-5s]\033[0m \033[90m%s:%d\033[0m ",
                level_colors[level], level_strings[level], basename, line);
        /* stderr keeps the full message: only sinks see the capped copy. */
        if (fits) fwrite(msg, 1u, (usize)written, stderr);
        else vfprintf(stderr, fmt, stderr_ap);
        fputc('\n', stderr);
        fflush(stderr);
    }
    if (want_sinks) {
        for (u32 i = 0u; i < LOG_MAX_SINKS; ++i) {
            if (g_sinks[i].active && level >= g_sinks[i].min_level)
                g_sinks[i].fn(&record, g_sinks[i].user);
        }
    }
    tls_in_sink = false;
    log_unlock();
    va_end(stderr_ap);
}

struct LogFileSink {
    FILE *file;
    LogSinkHandle handle;
    u64 max_bytes;  /* 0 = unlimited */
    u64 bytes;
    bool stopped;
    _Atomic u64 failures;
};

static void log_file_sink_fail(LogFileSink *sink) {
    atomic_fetch_add_explicit(&sink->failures, 1u, memory_order_relaxed);
}

static void log_file_sink_put(LogFileSink *sink, const char *text, usize len) {
    if (fwrite(text, 1u, len, sink->file) != len) log_file_sink_fail(sink);
    sink->bytes += len;
}

/* Runs under the sink lock, so the struct needs no lock of its own. */
static void log_file_sink_write(const LogRecord *record, void *user) {
    LogFileSink *sink = (LogFileSink *)user;
    char line[LOG_MESSAGE_CAPACITY + 320u];
    int n;
    usize len;
    if (sink->stopped) return;
    n = snprintf(line, sizeof(line), "%llu.%06llu [%-5s] %s:%d %s\n",
                 (unsigned long long)(record->time_us / 1000000u),
                 (unsigned long long)(record->time_us % 1000000u),
                 level_strings[record->level], record->file, record->line,
                 record->message);
    if (n < 0) {
        log_file_sink_fail(sink);
        return;
    }
    len = (usize)n;
    if (len >= sizeof(line)) {
        len = log_utf8_cut(line, sizeof(line) - 2u);
        line[len++] = '\n';
    }
    if (sink->max_bytes > 0u && sink->bytes + len > sink->max_bytes) {
        n = snprintf(line, sizeof(line), "[log truncated at %llu bytes]\n",
                     (unsigned long long)sink->max_bytes);
        if (n > 0) log_file_sink_put(sink, line, (usize)n);
        sink->stopped = true;
    } else {
        log_file_sink_put(sink, line, len);
    }
    if (fflush(sink->file) != 0) log_file_sink_fail(sink);
    if (record->level == LOG_FATAL) {
#if defined(_WIN32)
        if (_commit(_fileno(sink->file)) != 0) log_file_sink_fail(sink);
#else
        if (fsync(fileno(sink->file)) != 0) log_file_sink_fail(sink);
#endif
    }
}

LogFileSink *log_file_sink_open_limited(const char *path, LogLevel min_level, u64 max_bytes) {
    LogFileSink *sink;
    long size;
    if (!path || !path[0]) return NULL;
    sink = (LogFileSink *)calloc(1u, sizeof(*sink));
    if (!sink) return NULL;
    sink->file = fopen(path, "ab");
    if (!sink->file) {
        free(sink);
        return NULL;
    }
    /* Append mode does not promise the initial position is the end. */
    size = fseek(sink->file, 0L, SEEK_END) == 0 ? ftell(sink->file) : -1L;
    sink->bytes = size > 0 ? (u64)size : 0u;
    sink->max_bytes = max_bytes;
    /* A file already at the limit gets nothing, not one more note per reopen. */
    sink->stopped = max_bytes > 0u && sink->bytes >= max_bytes;
    atomic_init(&sink->failures, 0u);
    sink->handle = log_add_sink(log_file_sink_write, sink, min_level);
    if (sink->handle == 0u) {
        fclose(sink->file);
        free(sink);
        return NULL;
    }
    return sink;
}

LogFileSink *log_file_sink_open(const char *path, LogLevel min_level) {
    return log_file_sink_open_limited(path, min_level, 0u);
}

void log_file_sink_close(LogFileSink *sink) {
    if (!sink) return;
    /* Refused inside a sink callback: the sink stays registered and open. */
    if (!log_remove_sink(sink->handle)) return;
    fclose(sink->file);
    free(sink);
}

u64 log_file_sink_failures(const LogFileSink *sink) {
    if (!sink) return 0u;
    return atomic_load_explicit(&((LogFileSink *)sink)->failures, memory_order_relaxed);
}
