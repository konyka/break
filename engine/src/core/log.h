#pragma once
#include <core/types.h>
#include <core/alloc.h>

/* ---- Logging API ---- */

typedef enum {
    LOG_TRACE,
    LOG_DEBUG,
    LOG_INFO,
    LOG_WARN,
    LOG_ERROR,
    LOG_FATAL,
} LogLevel;

/* Set minimum log level (default: LOG_INFO) */
void log_set_level(LogLevel level);

/* Core log function. Prefer macros below. */
void log_write(LogLevel level, const char *file, int line,
               const char *fmt, ...);

LogLevel log_get_level(void);

#define LOG_MAX_SINKS 8u
#define LOG_MESSAGE_CAPACITY 1024u

/* One formatted log message, as delivered to a sink. The pointers are only
 * valid for the duration of the sink call. */
typedef struct LogRecord {
    LogLevel level;
    const char *file;     /* basename */
    int line;
    const char *message;  /* NUL-terminated, < LOG_MESSAGE_CAPACITY bytes, no
                           * color codes; longer messages end in "..." cut on a
                           * UTF-8 boundary */
    u64 time_us;          /* monotonic, microseconds since the first log_write */
} LogRecord;

/* Sinks run on the logging thread with the sink lock held: a LOG_* call from
 * inside a sink is dropped (see log_dropped_reentrant), and log_add_sink /
 * log_remove_sink / log_set_sink_level fail there. Every other thread that
 * logs waits for the sink to return, so a sink must be quick, must not block,
 * and must not take a lock that a thread may hold while it calls LOG_*. */
typedef void (*LogSinkFn)(const LogRecord *record, void *user);
typedef u32 LogSinkHandle; /* 0 = invalid; low 8 bits slot+1, high 24 bits generation */

/* Returns 0 for a NULL fn or a full table (LOG_MAX_SINKS). Each sink filters
 * on its own min_level, independent of log_set_level. */
LogSinkHandle log_add_sink(LogSinkFn fn, void *user, LogLevel min_level);
bool log_remove_sink(LogSinkHandle handle);
bool log_set_sink_level(LogSinkHandle handle, LogLevel min_level);

/* The colored stderr line (default on) is filtered by log_set_level. */
void log_set_stderr_enabled(bool enabled);
bool log_stderr_enabled(void);

const char *log_level_name(LogLevel level);              /* "TRACE".."FATAL" */
bool log_parse_level(const char *text, LogLevel *out);    /* case-insensitive */
u64 log_dropped_reentrant(void);

/* File sink: appends "<seconds>.<micros> [LEVEL] file:line message\n" (time
 * from LogRecord.time_us, no colors) and flushes every record; FATAL records
 * are also synced to disk. Returns NULL for a NULL/empty path, an fopen
 * failure or a full sink table. */
typedef struct LogFileSink LogFileSink;
LogFileSink *log_file_sink_open(const char *path, LogLevel min_level);
/* max_bytes > 0 caps the file size, counting bytes already in the file: the
 * sink stops writing records before the file would exceed max_bytes; one
 * "[log truncated at N bytes]" note line may follow. A file that is already
 * at or over max_bytes when opened gets nothing. */
LogFileSink *log_file_sink_open_limited(const char *path, LogLevel min_level, u64 max_bytes);
/* Unregisters the sink, then closes the file. NULL is a no-op; called from
 * inside a sink callback it does nothing (the sink stays open). */
void log_file_sink_close(LogFileSink *sink);
/* Count of failed writes/flushes; 0 for NULL. */
u64 log_file_sink_failures(const LogFileSink *sink);

/* Convenience macros — auto-fill file:line */
#define LOG_TRACE(...) log_write(LOG_TRACE, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_DEBUG(...) log_write(LOG_DEBUG, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_INFO(...)  log_write(LOG_INFO,  __FILE__, __LINE__, __VA_ARGS__)
#define LOG_WARN(...)  log_write(LOG_WARN,  __FILE__, __LINE__, __VA_ARGS__)
#define LOG_ERROR(...) log_write(LOG_ERROR, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_FATAL(...) log_write(LOG_FATAL, __FILE__, __LINE__, __VA_ARGS__)
