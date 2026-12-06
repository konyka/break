#include "test_framework.h"

#include <core/log.h>

#include <stdio.h>
#include <string.h>

#if defined(LOG_TEST_THREADS)
#include <pthread.h>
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
    ASSERT_TRUE(strstr(text, "\033[33m[WARN ]\033[0m \033[90mtest_log.c:") == text);
    ASSERT_TRUE(strstr(text, "\033[0m fmt ok\n") != NULL);
    log_set_stderr_enabled(false);
    ASSERT_FALSE(log_stderr_enabled());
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
typedef struct ThreadCount { u32 per_thread[4]; u32 last[4]; bool order_ok; } ThreadCount;
static void thread_sink(const LogRecord *r, void *user) {
    ThreadCount *t = (ThreadCount *)user;
    unsigned id = 0u, seq = 0u;
    if (sscanf(r->message, "t%u %u", &id, &seq) == 2 && id < 4u) {
        if (t->per_thread[id] != 0u && seq != t->last[id] + 1u) t->order_ok = false;
        t->last[id] = seq;
        t->per_thread[id]++;
    }
}
static void *thread_main(void *arg) {
    unsigned id = (unsigned)(uintptr_t)arg;
    for (unsigned i = 0u; i < 10000u; ++i) LOG_INFO("t%u %u", id, i);
    return NULL;
}
TEST(four_threads_deliver_every_record_in_per_thread_order) {
    ThreadCount t;
    pthread_t th[4];
    LogSinkHandle h;
    memset(&t, 0, sizeof(t));
    t.order_ok = true;
    reset_logging();
    h = log_add_sink(thread_sink, &t, LOG_INFO);
    for (uintptr_t i = 0u; i < 4u; ++i) ASSERT_EQ(pthread_create(&th[i], NULL, thread_main, (void *)i), 0);
    for (u32 i = 0u; i < 4u; ++i) pthread_join(th[i], NULL);
    for (u32 i = 0u; i < 4u; ++i) ASSERT_EQ(t.per_thread[i], 10000u);
    ASSERT_TRUE(t.order_ok);
    ASSERT_TRUE(log_remove_sink(h));
}
#endif

TEST_MAIN_BEGIN()
    RUN_TEST(sink_receives_plain_record_with_basename_and_increasing_time);
    RUN_TEST(per_sink_levels_are_independent_of_global_level);
    RUN_TEST(sink_table_is_bounded_and_handles_are_generational);
    RUN_TEST(long_messages_truncate_on_utf8_boundary);
    RUN_TEST(logging_inside_a_sink_is_dropped_and_counted);
    RUN_TEST(level_names_parse_case_insensitively);
#if defined(LOG_TEST_THREADS)
    RUN_TEST(four_threads_deliver_every_record_in_per_thread_order);
#endif
    RUN_TEST(file_sink_appends_plain_lines_and_respects_level);
    RUN_TEST(file_sink_limit_writes_one_truncation_line);
    RUN_TEST(file_sink_open_failure_returns_null);
    RUN_TEST(file_sink_close_inside_a_sink_is_refused);
    RUN_TEST(stderr_format_is_unchanged_without_sinks);
TEST_MAIN_END()
