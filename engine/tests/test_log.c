#include "test_framework.h"

#include <core/log.h>

#include <stdio.h>
#include <string.h>

#if defined(LOG_TEST_THREADS)
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#endif

typedef struct Capture {
    u32 count;
    LogLevel levels[64];
    char messages[64][LOG_MESSAGE_CAPACITY];
    char files[64][64];
    int lines[64];
    u64 times[64];
} Capture;

static void capture_sink(const LogRecord *r, void *user) {
    Capture *c = (Capture *)user;
    if (c->count < 64u) {
        c->levels[c->count] = r->level;
        snprintf(c->messages[c->count], LOG_MESSAGE_CAPACITY, "%s", r->message);
        snprintf(c->files[c->count], 64, "%s", r->file);
        c->lines[c->count] = r->line;
        c->times[c->count] = r->time_us;
    }
    c->count++;
}

static void reentrant_sink(const LogRecord *r, void *user) {
    (void)r;
    (*(u32 *)user)++;
    LOG_ERROR("inside sink");
}

static void reset_logging(void) {
    log_set_level(LOG_INFO);
    log_set_stderr_enabled(false);
}

TEST(sink_receives_plain_record_with_basename_and_increasing_time) {
    Capture c;
    LogSinkHandle h;
    memset(&c, 0, sizeof(c));
    reset_logging();
    h = log_add_sink(capture_sink, &c, LOG_TRACE);
    ASSERT_TRUE(h != 0u);
    LOG_INFO("hello %d", 42);
    LOG_DEBUG("below global still reaches a trace sink");
    ASSERT_EQ(c.count, 2u);
    ASSERT_STR_EQ(c.messages[0], "hello 42");
    ASSERT_STR_EQ(c.files[0], "test_log.c");
    ASSERT_EQ(c.levels[1], LOG_DEBUG);
    ASSERT_TRUE(c.times[1] >= c.times[0]);
    ASSERT_TRUE(log_remove_sink(h));
    ASSERT_FALSE(log_remove_sink(h));
}

TEST(per_sink_levels_are_independent_of_global_level) {
    Capture warn, all;
    LogSinkHandle hw, ha;
    memset(&warn, 0, sizeof(warn));
    memset(&all, 0, sizeof(all));
    reset_logging();
    log_set_level(LOG_FATAL);
    hw = log_add_sink(capture_sink, &warn, LOG_WARN);
    ha = log_add_sink(capture_sink, &all, LOG_TRACE);
    LOG_INFO("info");
    LOG_WARN("warn");
    ASSERT_EQ(warn.count, 1u);
    ASSERT_EQ(all.count, 2u);
    ASSERT_TRUE(log_set_sink_level(hw, LOG_INFO));
    LOG_INFO("info2");
    ASSERT_EQ(warn.count, 2u);
    ASSERT_TRUE(log_remove_sink(hw));
    ASSERT_TRUE(log_remove_sink(ha));
    ASSERT_FALSE(log_set_sink_level(hw, LOG_INFO));
    ASSERT_EQ(log_get_level(), LOG_FATAL);
}

TEST(lowering_a_sink_level_lowers_the_fast_path_floor) {
    Capture c;
    LogSinkHandle h;
    memset(&c, 0, sizeof(c));
    reset_logging();
    h = log_add_sink(capture_sink, &c, LOG_WARN);
    ASSERT_TRUE(h != 0u);
    LOG_DEBUG("filtered");
    ASSERT_EQ(c.count, 0u);
    ASSERT_TRUE(log_set_sink_level(h, LOG_TRACE));
    LOG_DEBUG("now delivered");
    ASSERT_EQ(c.count, 1u);
    ASSERT_STR_EQ(c.messages[0], "now delivered");
    ASSERT_TRUE(log_remove_sink(h));
}

TEST(sink_table_is_bounded_and_handles_are_generational) {
    Capture c;
    LogSinkHandle hs[LOG_MAX_SINKS];
    LogSinkHandle old;
    memset(&c, 0, sizeof(c));
    reset_logging();
    ASSERT_EQ(log_add_sink(NULL, &c, LOG_INFO), 0u);
    for (u32 i = 0u; i < LOG_MAX_SINKS; ++i) {
        hs[i] = log_add_sink(capture_sink, &c, LOG_INFO);
        ASSERT_TRUE(hs[i] != 0u);
    }
    ASSERT_EQ(log_add_sink(capture_sink, &c, LOG_INFO), 0u);
    old = hs[3];
    ASSERT_TRUE(log_remove_sink(old));
    hs[3] = log_add_sink(capture_sink, &c, LOG_INFO);
    ASSERT_TRUE(hs[3] != 0u && hs[3] != old);
    ASSERT_FALSE(log_remove_sink(old));
    for (u32 i = 0u; i < LOG_MAX_SINKS; ++i) ASSERT_TRUE(log_remove_sink(hs[i]));
}

TEST(long_messages_truncate_on_utf8_boundary) {
    Capture c;
    char text[1400];
    LogSinkHandle h;
    memset(&c, 0, sizeof(c));
    reset_logging();
    text[0] = 'a';
    for (u32 i = 0u; i < 450u; ++i) memcpy(text + 1u + i * 3u, "\xe4\xb8\xad", 3u);
    text[1u + 450u * 3u] = '\0';
    h = log_add_sink(capture_sink, &c, LOG_INFO);
    LOG_INFO("%s", text);
    ASSERT_EQ(c.count, 1u);
    {
        usize len = strlen(c.messages[0]);
        ASSERT_TRUE(len < LOG_MESSAGE_CAPACITY);
        ASSERT_STR_EQ(c.messages[0] + len - 3u, "...");
        ASSERT_EQ((len - 3u - 1u) % 3u, 0u);
    }
    ASSERT_TRUE(log_remove_sink(h));
}

TEST(logging_inside_a_sink_is_dropped_and_counted) {
    u32 calls = 0u;
    Capture c;
    u64 before = log_dropped_reentrant();
    LogSinkHandle h1, h2;
    memset(&c, 0, sizeof(c));
    reset_logging();
    h1 = log_add_sink(reentrant_sink, &calls, LOG_INFO);
    h2 = log_add_sink(capture_sink, &c, LOG_INFO);
    LOG_WARN("outer");
    ASSERT_EQ(calls, 1u);
    ASSERT_EQ(c.count, 1u);
    ASSERT_STR_EQ(c.messages[0], "outer");
    ASSERT_EQ(log_dropped_reentrant(), before + 1u);
    ASSERT_TRUE(log_remove_sink(h1));
    ASSERT_TRUE(log_remove_sink(h2));
}

TEST(level_names_parse_case_insensitively) {
    LogLevel l;
    ASSERT_STR_EQ(log_level_name(LOG_WARN), "WARN");
    ASSERT_STR_EQ(log_level_name((LogLevel)99), "FATAL");
    ASSERT_TRUE(log_parse_level("trace", &l) && l == LOG_TRACE);
    ASSERT_TRUE(log_parse_level("Error", &l) && l == LOG_ERROR);
    ASSERT_TRUE(log_parse_level("FATAL", &l) && l == LOG_FATAL);
    ASSERT_FALSE(log_parse_level("verbose", &l));
    ASSERT_FALSE(log_parse_level("", &l));
    ASSERT_FALSE(log_parse_level(NULL, &l));
}

/* stderr stays a text-mode stream, so Windows writes each "\n" as "\r\n".
 * Normalise before comparing; the bytes log.c hands to the stream are what
 * the assertions pin. */
static void strip_cr(char *text) {
    char *out = text;
    for (const char *in = text; *in; ++in) {
        if (in[0] == '\r' && in[1] == '\n') continue;
        *out++ = *in;
    }
    *out = '\0';
}

TEST(stderr_format_is_unchanged_without_sinks) {
    char path[512];
    char text[256] = {0};
    FILE *saved;
    FILE *f;
    test_tmp(path, sizeof(path), "log_stderr.txt");
    log_set_level(LOG_INFO);
    log_set_stderr_enabled(true);
    fflush(stderr);
    saved = stderr;
    f = freopen(path, "w", stderr);
    ASSERT_NOT_NULL(f);
    LOG_WARN("fmt %s", "ok");
    fflush(stderr);
    (void)saved;
    f = fopen(path, "rb");
    ASSERT_NOT_NULL(f);
    (void)fread(text, 1u, sizeof(text) - 1u, f);
    fclose(f);
    remove(path);
    strip_cr(text);
    ASSERT_TRUE(strstr(text, "\033[33m[WARN ]\033[0m \033[90mtest_log.c:") == text);
    ASSERT_TRUE(strstr(text, "\033[0m fmt ok\n") != NULL);
    log_set_stderr_enabled(false);
    ASSERT_FALSE(log_stderr_enabled());
}

TEST(stderr_keeps_a_long_message_whole) {
    char path[512];
    static char message[3001];
    static char text[4096];
    FILE *f;
    usize n;
    for (u32 i = 0u; i < 3000u; ++i) message[i] = (char)('a' + i % 26u);
    message[2999] = 'Z';
    message[3000] = '\0';
    test_tmp(path, sizeof(path), "log_stderr_long.txt");
    log_set_level(LOG_INFO);
    log_set_stderr_enabled(true);
    fflush(stderr);
    f = freopen(path, "w", stderr);
    ASSERT_NOT_NULL(f);
    LOG_WARN("%s", message);
    fflush(stderr);
    log_set_stderr_enabled(false);
    f = fopen(path, "rb");
    ASSERT_NOT_NULL(f);
    n = fread(text, 1u, sizeof(text) - 1u, f);
    text[n] = '\0';
    fclose(f);
    remove(path);
    strip_cr(text);
    ASSERT_TRUE(strstr(text, message) != NULL);
    ASSERT_TRUE(strstr(text, "Z\n") != NULL);
}

static usize read_all(const char *path, char *out, usize cap) {
    FILE *f = fopen(path, "rb");
    usize n = 0u;
    if (!f) return 0u;
    n = fread(out, 1u, cap - 1u, f);
    fclose(f);
    out[n] = '\0';
    return n;
}

TEST(file_sink_appends_plain_lines_and_respects_level) {
    char path[512];
    char text[2048];
    LogFileSink *s;
    reset_logging();
    test_tmp(path, sizeof(path), "log_file.txt");
    remove(path);
    s = log_file_sink_open(path, LOG_WARN);
    ASSERT_NOT_NULL(s);
    LOG_INFO("not written");
    LOG_ERROR("written %d", 1);
    log_file_sink_close(s);
    s = log_file_sink_open(path, LOG_INFO);
    LOG_INFO("appended");
    log_file_sink_close(s);
    LOG_ERROR("after close");
    read_all(path, text, sizeof(text));
    ASSERT_TRUE(strstr(text, "not written") == NULL);
    ASSERT_TRUE(strstr(text, " [ERROR] test_log.c:") != NULL);
    ASSERT_TRUE(strstr(text, "written 1\n") != NULL);
    ASSERT_TRUE(strstr(text, "] test_log.c:") != NULL);
    ASSERT_TRUE(strstr(text, "appended\n") != NULL);
    ASSERT_TRUE(strstr(text, "after close") == NULL);
    ASSERT_TRUE(strchr(text, '\033') == NULL);
    ASSERT_TRUE(text[0] >= '0' && text[0] <= '9');
    ASSERT_TRUE(strstr(text, ".") != NULL);
    remove(path);
}

TEST(file_sink_limit_writes_one_truncation_line) {
    char path[512];
    char text[4096];
    LogFileSink *s;
    reset_logging();
    test_tmp(path, sizeof(path), "log_limited.txt");
    remove(path);
    s = log_file_sink_open_limited(path, LOG_INFO, 200u);
    ASSERT_NOT_NULL(s);
    for (u32 i = 0u; i < 20u; ++i) LOG_INFO("line %u with some padding text", i);
    log_file_sink_close(s);
    read_all(path, text, sizeof(text));
    ASSERT_TRUE(strstr(text, "[log truncated at 200 bytes]\n") != NULL);
    ASSERT_TRUE(strstr(text, "line 19") == NULL);
    ASSERT_TRUE(strlen(text) <= 200u + 40u);
    remove(path);
}

static u32 count_substr(const char *text, const char *needle) {
    u32 n = 0u;
    for (const char *p = strstr(text, needle); p; p = strstr(p + 1, needle)) n++;
    return n;
}

static bool write_padding(const char *path, usize bytes) {
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    for (usize i = 0u; i + 1u < bytes; ++i) fputc('p', f);
    fputc('\n', f);
    return fclose(f) == 0;
}

TEST(file_sink_limit_counts_bytes_already_in_the_file) {
    char path[512];
    char text[4096];
    LogFileSink *s;
    reset_logging();
    test_tmp(path, sizeof(path), "log_limited_existing.txt");
    ASSERT_TRUE(write_padding(path, 150u));
    s = log_file_sink_open_limited(path, LOG_INFO, 160u);
    ASSERT_NOT_NULL(s);
    LOG_INFO("a record that does not fit");
    log_file_sink_close(s);
    read_all(path, text, sizeof(text));
    remove(path);
    ASSERT_TRUE(strstr(text, "[log truncated at 160 bytes]\n") != NULL);
    ASSERT_TRUE(strstr(text, "does not fit") == NULL);
    ASSERT_TRUE(strstr(text, "[INFO ]") == NULL);
}

TEST(file_sink_reopened_over_limit_writes_nothing) {
    char path[512];
    char text[4096];
    LogFileSink *s;
    reset_logging();
    test_tmp(path, sizeof(path), "log_limited_reopen.txt");
    ASSERT_TRUE(write_padding(path, 150u));
    for (u32 round = 0u; round < 3u; ++round) {
        s = log_file_sink_open_limited(path, LOG_INFO, 160u);
        ASSERT_NOT_NULL(s);
        LOG_INFO("round %u", round);
        log_file_sink_close(s);
    }
    read_all(path, text, sizeof(text));
    remove(path);
    ASSERT_EQ(count_substr(text, "[log truncated at 160 bytes]"), 1u);
    ASSERT_TRUE(strstr(text, "round") == NULL);
}

static bool utf8_valid(const unsigned char *p, usize len) {
    usize i = 0u;
    while (i < len) {
        unsigned char c = p[i];
        usize n = c < 0x80u ? 1u : (c & 0xe0u) == 0xc0u ? 2u : (c & 0xf0u) == 0xe0u ? 3u
                : (c & 0xf8u) == 0xf0u ? 4u : 0u;
        if (n == 0u || i + n > len) return false;
        for (usize k = 1u; k < n; ++k)
            if ((p[i + k] & 0xc0u) != 0x80u) return false;
        i += n;
    }
    return true;
}

TEST(file_sink_cuts_an_over_long_line_on_a_utf8_boundary) {
    char path[512];
    static char text[8192];
    static char message[1400];
    char file[400];
    LogFileSink *s;
    usize len;
    u32 lines = 0u;
    reset_logging();
    test_tmp(path, sizeof(path), "log_long_line.txt");
    remove(path);
    for (u32 i = 0u; i < 460u; ++i) memcpy(message + i * 3u, "\xe4\xb8\xad", 3u);
    message[460u * 3u] = '\0';
    s = log_file_sink_open(path, LOG_INFO);
    ASSERT_NOT_NULL(s);
    for (u32 extra = 0u; extra < 3u; ++extra) {
        memset(file, 'f', sizeof(file));
        file[340u + extra] = '\0';
        log_write(LOG_INFO, file, 1, "%s", message);
    }
    log_file_sink_close(s);
    len = read_all(path, text, sizeof(text));
    remove(path);
    ASSERT_TRUE(len > 0u && text[len - 1u] == '\n');
    for (char *line = text; *line; ) {
        char *end = strchr(line, '\n');
        ASSERT_NOT_NULL(end);
        ASSERT_TRUE(utf8_valid((const unsigned char *)line, (usize)(end - line)));
        ASSERT_TRUE((usize)(end - line) < LOG_MESSAGE_CAPACITY + 320u);
        lines++;
        line = end + 1;
    }
    ASSERT_EQ(lines, 3u);
}

static void closing_sink(const LogRecord *r, void *user) {
    (void)r;
    log_file_sink_close(*(LogFileSink **)user);
}

TEST(file_sink_close_inside_a_sink_is_refused) {
    char path[512];
    char text[2048];
    LogFileSink *s;
    LogSinkHandle h;
    reset_logging();
    test_tmp(path, sizeof(path), "log_close_inside.txt");
    remove(path);
    s = log_file_sink_open(path, LOG_INFO);
    ASSERT_NOT_NULL(s);
    h = log_add_sink(closing_sink, &s, LOG_INFO);
    ASSERT_TRUE(h != 0u);
    LOG_INFO("first");
    ASSERT_TRUE(log_remove_sink(h));
    LOG_INFO("still open");
    log_file_sink_close(s);
    read_all(path, text, sizeof(text));
    ASSERT_TRUE(strstr(text, "first\n") != NULL);
    ASSERT_TRUE(strstr(text, "still open\n") != NULL);
    remove(path);
}

TEST(file_sink_open_failure_returns_null) {
    ASSERT_TRUE(log_file_sink_open("/nonexistent-dir/x/y.log", LOG_INFO) == NULL);
    ASSERT_TRUE(log_file_sink_open("", LOG_INFO) == NULL);
    ASSERT_TRUE(log_file_sink_open(NULL, LOG_INFO) == NULL);
    log_file_sink_close(NULL);
    ASSERT_EQ(log_file_sink_failures(NULL), 0u);
}

#if defined(LOG_TEST_THREADS)
#define LOG_TEST_THREAD_COUNT 4u
#define LOG_TEST_THREAD_RECORDS 100000u
typedef struct ThreadCount {
    u32 per_thread[LOG_TEST_THREAD_COUNT];
    u32 last[LOG_TEST_THREAD_COUNT];
    u32 total;               /* plain: only the sink lock keeps it exact */
    atomic_uint active;      /* sink calls in progress */
    atomic_uint overlaps;    /* calls that found another one in progress */
    bool order_ok;
} ThreadCount;
static atomic_uint g_thread_gate;
static void thread_sink(const LogRecord *r, void *user) {
    ThreadCount *t = (ThreadCount *)user;
    unsigned id = 0u, seq = 0u;
    if (atomic_fetch_add_explicit(&t->active, 1u, memory_order_relaxed) != 0u)
        atomic_fetch_add_explicit(&t->overlaps, 1u, memory_order_relaxed);
    if (sscanf(r->message, "t%u %u", &id, &seq) == 2 && id < LOG_TEST_THREAD_COUNT) {
        if (t->per_thread[id] != 0u && seq != t->last[id] + 1u) t->order_ok = false;
        t->last[id] = seq;
        t->per_thread[id]++;
    }
    t->total++;
    atomic_fetch_sub_explicit(&t->active, 1u, memory_order_relaxed);
}
static void *thread_main(void *arg) {
    unsigned id = (unsigned)(uintptr_t)arg;
    atomic_fetch_add_explicit(&g_thread_gate, 1u, memory_order_acq_rel);
    while (atomic_load_explicit(&g_thread_gate, memory_order_acquire) < LOG_TEST_THREAD_COUNT) {}
    for (unsigned i = 0u; i < LOG_TEST_THREAD_RECORDS; ++i) LOG_INFO("t%u %u", id, i);
    return NULL;
}
TEST(four_threads_deliver_every_record_in_per_thread_order) {
    ThreadCount t;
    pthread_t th[LOG_TEST_THREAD_COUNT];
    LogSinkHandle h;
    memset(&t, 0, sizeof(t));
    atomic_init(&t.active, 0u);
    atomic_init(&t.overlaps, 0u);
    t.order_ok = true;
    atomic_store(&g_thread_gate, 0u);
    reset_logging();
    h = log_add_sink(thread_sink, &t, LOG_INFO);
    for (uintptr_t i = 0u; i < LOG_TEST_THREAD_COUNT; ++i)
        ASSERT_EQ(pthread_create(&th[i], NULL, thread_main, (void *)i), 0);
    for (u32 i = 0u; i < LOG_TEST_THREAD_COUNT; ++i) pthread_join(th[i], NULL);
    for (u32 i = 0u; i < LOG_TEST_THREAD_COUNT; ++i) {
        if (t.per_thread[i] != LOG_TEST_THREAD_RECORDS)
            printf("\n  thread %u delivered %u of %u records\n", i, t.per_thread[i],
                   LOG_TEST_THREAD_RECORDS);
        ASSERT_EQ(t.per_thread[i], LOG_TEST_THREAD_RECORDS);
    }
    if (t.total != LOG_TEST_THREAD_COUNT * LOG_TEST_THREAD_RECORDS ||
        atomic_load(&t.overlaps) != 0u)
        printf("\n  total %u of %u records, %u overlapping sink calls\n", t.total,
               LOG_TEST_THREAD_COUNT * LOG_TEST_THREAD_RECORDS, atomic_load(&t.overlaps));
    ASSERT_EQ(atomic_load(&t.overlaps), 0u);
    ASSERT_EQ(t.total, LOG_TEST_THREAD_COUNT * LOG_TEST_THREAD_RECORDS);
    ASSERT_TRUE(t.order_ok);
    ASSERT_TRUE(log_remove_sink(h));
}
#endif

TEST_MAIN_BEGIN()
    RUN_TEST(sink_receives_plain_record_with_basename_and_increasing_time);
    RUN_TEST(per_sink_levels_are_independent_of_global_level);
    RUN_TEST(lowering_a_sink_level_lowers_the_fast_path_floor);
    RUN_TEST(sink_table_is_bounded_and_handles_are_generational);
    RUN_TEST(long_messages_truncate_on_utf8_boundary);
    RUN_TEST(logging_inside_a_sink_is_dropped_and_counted);
    RUN_TEST(level_names_parse_case_insensitively);
#if defined(LOG_TEST_THREADS)
    RUN_TEST(four_threads_deliver_every_record_in_per_thread_order);
#endif
    RUN_TEST(file_sink_appends_plain_lines_and_respects_level);
    RUN_TEST(file_sink_limit_writes_one_truncation_line);
    RUN_TEST(file_sink_limit_counts_bytes_already_in_the_file);
    RUN_TEST(file_sink_reopened_over_limit_writes_nothing);
    RUN_TEST(file_sink_cuts_an_over_long_line_on_a_utf8_boundary);
    RUN_TEST(file_sink_open_failure_returns_null);
    RUN_TEST(file_sink_close_inside_a_sink_is_refused);
    RUN_TEST(stderr_format_is_unchanged_without_sinks);
    RUN_TEST(stderr_keeps_a_long_message_whole);
TEST_MAIN_END()
