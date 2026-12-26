/* ==========================================================================
 *  test_profiler.c — Unit tests for the core profiler module.
 * ========================================================================== */

#include "test_framework.h"
#include <core/profiler.h>
#include <core/trace_schema.h>
#include <platform/time.h>
#include <stdio.h>
#include <string.h>

/* R434: thread-track tests spawn real threads; the CMake target only wires up
 * pthread/platform macros for linux (see R433), so guard them accordingly. */
#ifdef ENGINE_PLATFORM_LINUX
#include <pthread.h>
#include <stdatomic.h>
#endif

/* Helper: reset the global profiler to a clean state */
static void profiler_reset(void) {
    memset(&g_profiler, 0, sizeof(g_profiler));
}

/* ----------------------------------------------------------------------- */
/*  Basic lifecycle                                                         */
/* ----------------------------------------------------------------------- */

TEST(profiler_initial_state)
{
    profiler_reset();
    ASSERT_EQ(g_profiler.frame_index, 0u);
    ASSERT_EQ(g_profiler.frame_count, 0u);
    ASSERT_FALSE(g_profiler.enabled);
}

TEST(profiler_enable_disable)
{
    profiler_reset();
    profiler_set_enabled(true);
    ASSERT_TRUE(g_profiler.enabled);
    profiler_set_enabled(false);
    ASSERT_FALSE(g_profiler.enabled);
}

TEST(profiler_last_frame_null_when_empty)
{
    profiler_reset();
    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_TRUE(f == NULL);
}

/* ----------------------------------------------------------------------- */
/*  Frame begin/end                                                         */
/* ----------------------------------------------------------------------- */

TEST(profiler_single_frame)
{
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    profiler_end_frame();

    ASSERT_EQ(g_profiler.frame_count, 1u);
    ASSERT_EQ(g_profiler.frame_index, 1u);

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_TRUE(f->frame_end_us >= f->frame_start_us);
}

TEST(profiler_multiple_frames)
{
    profiler_reset();
    profiler_set_enabled(true);

    for (int i = 0; i < 10; i++) {
        profiler_begin_frame();
        profiler_end_frame();
    }

    ASSERT_EQ(g_profiler.frame_count, 10u);
    ASSERT_EQ(g_profiler.frame_index, 10u);
}

TEST(profiler_ring_buffer_wrap)
{
    profiler_reset();
    profiler_set_enabled(true);

    /* Run more frames than PROFILER_MAX_FRAMES (120) */
    for (u32 i = 0; i < PROFILER_MAX_FRAMES + 5; i++) {
        profiler_begin_frame();
        profiler_end_frame();
    }

    /* frame_count should be capped at PROFILER_MAX_FRAMES */
    ASSERT_EQ(g_profiler.frame_count, (u32)PROFILER_MAX_FRAMES);
    /* frame_index should have wrapped */
    ASSERT_EQ(g_profiler.frame_index, 5u);

    /* last_frame should still return valid data */
    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
}

TEST(profiler_ring_buffer_last_frame_after_wrap)
{
    profiler_reset();
    profiler_set_enabled(true);

    /* Exactly PROFILER_MAX_FRAMES frames: index wraps to 0 */
    for (u32 i = 0; i < PROFILER_MAX_FRAMES; i++) {
        profiler_begin_frame();
        profiler_end_frame();
    }

    ASSERT_EQ(g_profiler.frame_index, 0u);

    /* last frame should be at index PROFILER_MAX_FRAMES - 1 */
    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    /* Verify it's the same pointer as frames[PROFILER_MAX_FRAMES - 1] */
    ASSERT_TRUE(f == &g_profiler.frames[PROFILER_MAX_FRAMES - 1]);
}

/* ----------------------------------------------------------------------- */
/*  Region push/pop                                                         */
/* ----------------------------------------------------------------------- */

TEST(profiler_push_pop_region)
{
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    profiler_push("test_region");
    profiler_pop();
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, 1u);
    ASSERT_STR_EQ(f->regions[0].name, "test_region");
    /* elapsed should be non-negative (u64, always true) */
    (void)f->regions[0].elapsed_us;
}

TEST(profiler_multiple_regions)
{
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    profiler_push("A");
    profiler_pop();
    profiler_push("B");
    profiler_pop();
    profiler_push("C");
    profiler_pop();
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, 3u);
    ASSERT_STR_EQ(f->regions[0].name, "A");
    ASSERT_STR_EQ(f->regions[1].name, "B");
    ASSERT_STR_EQ(f->regions[2].name, "C");
}

TEST(profiler_region_overflow_clamped)
{
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();

    /* Push more than PROFILER_MAX_REGIONS (64) */
    for (int i = 0; i < PROFILER_MAX_REGIONS + 10; i++) {
        profiler_push("overflow");
    }

    /* region_count should be clamped at PROFILER_MAX_REGIONS */
    ProfilerFrame *f = &g_profiler.frames[g_profiler.frame_index];
    ASSERT_EQ(f->region_count, (u32)PROFILER_MAX_REGIONS);

    /* Pop all (extra pops should be safe) */
    for (int i = 0; i < PROFILER_MAX_REGIONS + 10; i++) {
        profiler_pop();
    }

    profiler_end_frame();
}

TEST(profiler_pop_empty_is_safe)
{
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    /* Pop with no push — should not crash */
    profiler_pop();
    profiler_pop();
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, 0u);
}

TEST(profiler_nesting_correct_beyond_max_regions)
{
    /* R419: pushes past PROFILER_MAX_REGIONS are dropped, but their matching
     * pops must stay balanced — pre-fix each such pop finalized an outer
     * region with the dropped region's timestamp, corrupting nesting. */
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    profiler_push("outer");                         /* regions[0] */
    for (int i = 1; i < PROFILER_MAX_REGIONS; i++)
        profiler_push("fill");                      /* regions[1..63] */
    for (int i = 0; i < 10; i++)
        profiler_push("dropped");                   /* beyond capacity */
    for (int i = 0; i < 10; i++)
        profiler_pop();                             /* pops the dropped pushes */
    for (int i = 1; i < PROFILER_MAX_REGIONS; i++)
        profiler_pop();                             /* pops the fills */
    time_sleep_us(500);
    profiler_pop();                                 /* must finalize outer HERE */
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, (u32)PROFILER_MAX_REGIONS);
    ASSERT_STR_EQ(f->regions[0].name, "outer");
    /* Pre-fix the outer region was finalized early by one of the fill pops
     * above (before the sleep), so its elapsed stayed below 500us. */
    ASSERT_TRUE(f->regions[0].elapsed_us >= 100u);
    ASSERT_EQ(g_profiler.open_count, 0u);
}

/* ----------------------------------------------------------------------- */
/*  Disabled profiler is no-op                                              */
/* ----------------------------------------------------------------------- */

TEST(profiler_disabled_is_noop)
{
    profiler_reset();
    /* profiler is disabled by default */
    ASSERT_FALSE(g_profiler.enabled);

    profiler_begin_frame();
    profiler_push("should_be_ignored");
    profiler_pop();
    profiler_end_frame();

    /* frame_count should still be 0 because disabled */
    ASSERT_EQ(g_profiler.frame_count, 0u);

    /* last_frame should return NULL */
    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_TRUE(f == NULL);
}

/* ----------------------------------------------------------------------- */
/*  Timing sanity                                                           */
/* ----------------------------------------------------------------------- */

TEST(profiler_region_timing_nonzero)
{
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    profiler_push("sleep_test");
    /* Sleep for ~1ms to ensure measurable elapsed time */
    time_sleep_us(1000);
    profiler_pop();
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, 1u);
    /* Should have measured at least 500us (half of 1ms, generous tolerance) */
    ASSERT_TRUE(f->regions[0].elapsed_us >= 500);
}

/* ----------------------------------------------------------------------- */
/*  Edge Cases                                                              */
/* ----------------------------------------------------------------------- */

TEST(profiler_empty_frame)
{
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    /* No regions pushed */
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, 0u);
}

TEST(profiler_nested_regions)
{
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    profiler_push("outer");
    profiler_push("inner");
    profiler_pop();
    profiler_pop();
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    /* Both regions should be recorded */
    ASSERT_EQ(f->region_count, 2u);
}

TEST(profiler_nested_timing_outer_finalized)
{
    /* R304: under nesting, pop must finalize the innermost OPEN region (LIFO),
     * not the last APPENDED one. The old impl finalized regions[region_count-1]
     * without decrementing region_count, so the outer pop re-finalized the inner
     * region and the OUTER region's elapsed_us stayed 0 forever (this is exactly
     * how main.c nests render > {particles+csm, scene, postfx}). */
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    profiler_push("outer");           /* regions[0] */
    time_sleep_us(500);
    profiler_push("inner");           /* regions[1] */
    time_sleep_us(1500);
    profiler_pop();                   /* finalizes inner */
    profiler_pop();                   /* must finalize OUTER, not inner again */
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, 2u);
    ASSERT_STR_EQ(f->regions[0].name, "outer");
    ASSERT_STR_EQ(f->regions[1].name, "inner");
    /* Outer wraps inner: its elapsed must be non-zero and >= inner's. Pre-fix the
     * outer stayed 0, so this both catches the stuck-zero and the ordering. */
    ASSERT_TRUE(f->regions[1].elapsed_us >= 1000u);      /* inner ~1500us */
    ASSERT_TRUE(f->regions[0].elapsed_us >= f->regions[1].elapsed_us); /* outer wraps inner */
}

TEST(profiler_sequential_then_nested_indices)
{
    /* R304: a flat region followed by a nested pair must each finalize the right
     * slot. Mirrors main.c: ecs_query (flat) then render(outer) > scene(inner). */
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    profiler_push("flat");   /* [0] */
    time_sleep_us(400);
    profiler_pop();          /* finalizes [0] */
    profiler_push("outer");  /* [1] */
    time_sleep_us(300);
    profiler_push("inner");  /* [2] */
    time_sleep_us(700);
    profiler_pop();          /* finalizes [2] */
    profiler_pop();          /* finalizes [1] */
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, 3u);
    ASSERT_TRUE(f->regions[0].elapsed_us >= 100u);  /* flat measured */
    ASSERT_TRUE(f->regions[2].elapsed_us >= 100u);  /* inner measured */
    ASSERT_TRUE(f->regions[1].elapsed_us >= f->regions[2].elapsed_us); /* outer wraps inner */
}

TEST(profiler_begin_without_end)
{
    profiler_reset();
    profiler_set_enabled(true);

    /* Two consecutive begin_frame without end_frame - should not crash */
    profiler_begin_frame();
    profiler_begin_frame();
    profiler_end_frame();

    /* Should have recorded at least one frame */
    ASSERT_TRUE(g_profiler.frame_count >= 1u);
}

TEST(profiler_push_null_name)
{
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    profiler_push(NULL);  /* Should not crash */
    profiler_pop();
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
}

TEST(profiler_export_chrome_trace)
{
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    profiler_push("export_region");
    profiler_pop();
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);

    ProfilerGpuRegion gpu[1] = { { "gpu_test", 1.25 } };
    char path[512]; test_tmp(path, sizeof path, "profiler_test_trace.json"); /* R444: per-pid path — same-tree parallel ctest shared the cwd-relative file */
    ASSERT_TRUE(profiler_export_chrome_trace(path, f, gpu, 1, NULL, 0));

    FILE *fp = fopen(path, "rb");
    ASSERT_NOT_NULL(fp);
    char buf[512] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1u, fp);
    fclose(fp);
    remove(path);
    ASSERT_TRUE(n > 0u);
    ASSERT_NOT_NULL(strstr(buf, "\"traceEvents\""));
    ASSERT_NOT_NULL(strstr(buf, "export_region"));
    ASSERT_NOT_NULL(strstr(buf, "gpu_test"));
}

static usize read_trace_file(const char *path, char *buf, usize capacity) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0u;
    usize n = fread(buf, 1, capacity - 1u, fp);
    fclose(fp);
    buf[n] = '\0';
    return n;
}

static usize count_substr(const char *haystack, const char *needle) {
    usize count = 0u;
    usize len = strlen(needle);
    for (const char *p = strstr(haystack, needle); p; p = strstr(p + len, needle)) count++;
    return count;
}

/* Every "cat" value must be one of the schema categories. */
static bool trace_categories_known(const char *buf) {
    static const char *const known[] = {
        BREAK_TRACE_CAT_CPU, BREAK_TRACE_CAT_FRAME, BREAK_TRACE_CAT_GPU,
        BREAK_TRACE_CAT_META, BREAK_TRACE_CAT_RUNTIME, BREAK_TRACE_CAT_RUNTIME_FLOW};
    const char *key = "\"cat\":\"";
    for (const char *p = strstr(buf, key); p; p = strstr(p + 1, key)) {
        const char *value = p + strlen(key);
        const char *end = strchr(value, '"');
        if (!end) return false;
        bool found = false;
        for (usize i = 0u; i < sizeof(known) / sizeof(known[0]); ++i) {
            if (strlen(known[i]) == (usize)(end - value) &&
                strncmp(known[i], value, (usize)(end - value)) == 0) {
                found = true;
            }
        }
        if (!found) return false;
    }
    return true;
}

/* The exporters write in text mode, so Windows ends the file with "\r\n". */
static bool trace_schema_ok(const char *buf, usize n) {
    if (n >= 1u && buf[n - 1u] == '\n') n--;
    if (n >= 1u && buf[n - 1u] == '\r') n--;
    return count_substr(buf, BREAK_TRACE_OTHER_DATA) == 1u &&
           n >= 2u && strncmp(buf + n - 2u, "}}", 2u) == 0 && trace_categories_known(buf);
}

TEST(profiler_export_marks_trace_schema)
{
    profiler_reset();
    profiler_set_enabled(true);
    profiler_begin_frame();
    profiler_push("schema_region");
    profiler_pop();
    profiler_end_frame();
    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);

    ProfilerGpuRegion gpu[1] = { { "schema_gpu", 0.5 } };
    ProfilerMetaInstant meta[1] = { { "schema_meta", "v" } };
    static char buf[16384];
    char path[512];
    test_tmp(path, sizeof path, "profiler_schema_trace.json");

    ASSERT_STR_EQ(BREAK_TRACE_SCHEMA_NAME, "break.trace");
    ASSERT_EQ(BREAK_TRACE_SCHEMA_VERSION, 1);
    ASSERT_STR_EQ(BREAK_TRACE_OTHER_DATA,
                  "\"otherData\":{\"schema\":\"break.trace\",\"schema_version\":1}");
    ASSERT_STR_EQ(BREAK_TRACE_CAT_CPU, "cpu");
    ASSERT_STR_EQ(BREAK_TRACE_CAT_FRAME, "frame");
    ASSERT_STR_EQ(BREAK_TRACE_CAT_GPU, "gpu");
    ASSERT_STR_EQ(BREAK_TRACE_CAT_META, "meta");
    ASSERT_STR_EQ(BREAK_TRACE_CAT_RUNTIME, "runtime");
    ASSERT_STR_EQ(BREAK_TRACE_CAT_RUNTIME_FLOW, "runtime.flow");

    ASSERT_TRUE(profiler_export_chrome_trace(path, f, gpu, 1, meta, 1));
    usize n = read_trace_file(path, buf, sizeof buf);
    remove(path);
    ASSERT_TRUE(n > 0u && n < sizeof buf - 1u);
    ASSERT_TRUE(trace_schema_ok(buf, n));
    ASSERT_NOT_NULL(strstr(buf, "\"cat\":\"" BREAK_TRACE_CAT_GPU "\""));
    ASSERT_NOT_NULL(strstr(buf, "\"cat\":\"" BREAK_TRACE_CAT_META "\""));

    ASSERT_TRUE(profiler_export_chrome_trace_ring(path, gpu, 1, meta, 1));
    n = read_trace_file(path, buf, sizeof buf);
    remove(path);
    ASSERT_TRUE(n > 0u && n < sizeof buf - 1u);
    ASSERT_TRUE(trace_schema_ok(buf, n));
    ASSERT_NOT_NULL(strstr(buf, "\"cat\":\"" BREAK_TRACE_CAT_FRAME "\""));
}

TEST(profiler_export_provenance_sidecar)
{
    ProfilerProvenance provenance = {
        "Linux", "Wayland", "Vulkan", "OpenGL", "GPU \"A\"", "Debug",
        "validation\nready", "1920x1080", 42
    };
    char path[512]; test_tmp(path, sizeof path, "profiler_test_provenance.json");
    ASSERT_TRUE(profiler_export_provenance_sidecar(path, &provenance));

    FILE *fp = fopen(path, "rb");
    ASSERT_NOT_NULL(fp);
    char buf[1024] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1u, fp);
    fclose(fp);
    remove(path);
    ASSERT_TRUE(n > 0u);
    ASSERT_NOT_NULL(strstr(buf, "\"platform\":\"Linux\""));
    ASSERT_NOT_NULL(strstr(buf, "\"window_system\":\"Wayland\""));
    ASSERT_NOT_NULL(strstr(buf, "\"native_baseline\":\"OpenGL\""));
    ASSERT_NOT_NULL(strstr(buf, "\"gpu\":\"GPU \\\"A\\\"\""));
    ASSERT_NOT_NULL(strstr(buf, "\"validation\":\"validation\\nready\""));
    ASSERT_NOT_NULL(strstr(buf, "\"frame_count\":42"));
    ASSERT_TRUE(strstr(buf, "traceEvents") == NULL);
}

TEST(profiler_export_chrome_meta)
{
    profiler_reset();
    profiler_set_enabled(true);
    profiler_begin_frame();
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);

    ProfilerMetaInstant meta[2] = {
        { "draw_bench_mega", "12" },
        { "draw_bench_legacy", "240" },
    };
    char path[512]; test_tmp(path, sizeof path, "profiler_test_meta.json"); /* R444: per-pid path — same-tree parallel ctest shared the cwd-relative file */
    ASSERT_TRUE(profiler_export_chrome_trace(path, f, NULL, 0, meta, 2));

    FILE *fp = fopen(path, "rb");
    ASSERT_NOT_NULL(fp);
    char buf[512] = {0};
    size_t n = fread(buf, 1, sizeof(buf) - 1u, fp);
    fclose(fp);
    remove(path);
    ASSERT_TRUE(n > 0u);
    ASSERT_NOT_NULL(strstr(buf, "draw_bench_mega"));
    ASSERT_NOT_NULL(strstr(buf, "\"ph\":\"i\""));
}

TEST(profiler_export_clamps_non_finite_gpu_durations)
{
    /* Caller-supplied elapsed_ms went straight into (u64)(ms * 1000.0),
     * undefined for NaN, negative and out-of-range values. */
    profiler_reset();
    profiler_set_enabled(true);
    profiler_begin_frame();
    profiler_end_frame();
    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);

    ProfilerGpuRegion gpu[4] = {
        { "gpu_nan", NAN }, { "gpu_neg", -5.0 },
        { "gpu_inf", INFINITY }, { "gpu_huge", 1e300 },
    };
    static char buf[16384];
    char path[512];
    test_tmp(path, sizeof path, "profiler_nan_gpu_trace.json");
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 0) ASSERT_TRUE(profiler_export_chrome_trace(path, f, gpu, 4, NULL, 0));
        else ASSERT_TRUE(profiler_export_chrome_trace_ring(path, gpu, 4, NULL, 0));
        usize n = read_trace_file(path, buf, sizeof buf);
        remove(path);
        ASSERT_TRUE(n > 0u && n < sizeof buf - 1u);
        ASSERT_NOT_NULL(strstr(buf, "\"name\":\"gpu_nan\",\"cat\":\"gpu\",\"ph\":\"X\",\"ts\":0,\"dur\":0,"));
        ASSERT_NOT_NULL(strstr(buf, "\"name\":\"gpu_neg\",\"cat\":\"gpu\",\"ph\":\"X\",\"ts\":0,\"dur\":0,"));
        ASSERT_NOT_NULL(strstr(buf, "\"name\":\"gpu_inf\",\"cat\":\"gpu\",\"ph\":\"X\",\"ts\":0,\"dur\":9007199254740992,"));
        ASSERT_NOT_NULL(strstr(buf, "\"name\":\"gpu_huge\",\"cat\":\"gpu\",\"ph\":\"X\",\"ts\":0,\"dur\":9007199254740992,"));
    }
}

/* R483: buffered trace writes may fail only when the stream is closed. */
TEST(profiler_export_reports_close_failure)
{
#if defined(ENGINE_PLATFORM_WINDOWS)
    /* /dev/full is a POSIX error-injection facility. */
#else
    profiler_reset();
    profiler_set_enabled(true);
    profiler_begin_frame();
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_FALSE(profiler_export_chrome_trace("/dev/full", f, NULL, 0, NULL, 0));
#endif
}

/* ----------------------------------------------------------------------- */
/*  R434: per-thread sampling (Chrome trace thread tracks)                  */
/* ----------------------------------------------------------------------- */

#ifdef ENGINE_PLATFORM_LINUX

/* Helper: read a whole (small) text file, NUL-terminate, return length. */
static size_t read_text_file(const char *path, char *buf, size_t cap) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;
    size_t n = fread(buf, 1, cap - 1u, fp);
    buf[n] = '\0';
    fclose(fp);
    return n;
}

typedef struct {
    const char *name;
    u32         tid;
} ThreadRecordArg;

static void *thread_register_and_record(void *p) {
    ThreadRecordArg *a = (ThreadRecordArg *)p;
    a->tid = profiler_register_thread(a->name);
    profiler_push(a->name);
    time_sleep_us(50);
    profiler_pop();
    return NULL;
}

TEST(profiler_threads_distinct_tids_and_names)
{
    /* R434: two worker threads register explicitly and record zones; the
     * exported Chrome trace must put their events on two distinct tids and
     * carry thread_name metadata for both. */
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    profiler_push("main_zone");
    profiler_pop();

    ThreadRecordArg a = { "worker_a", 0 };
    ThreadRecordArg b = { "worker_b", 0 };
    pthread_t ta, tb;
    ASSERT_EQ(pthread_create(&ta, NULL, thread_register_and_record, &a), 0);
    ASSERT_EQ(pthread_create(&tb, NULL, thread_register_and_record, &b), 0);
    pthread_join(ta, NULL);
    pthread_join(tb, NULL);
    profiler_end_frame();

    ASSERT_TRUE(a.tid != 0u);
    ASSERT_TRUE(b.tid != 0u);
    ASSERT_NEQ(a.tid, b.tid);

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, 3u);
    /* The main-thread zone keeps the main track. */
    ASSERT_EQ(f->regions[0].tid, profiler_current_tid());

    char path[512]; test_tmp(path, sizeof path, "profiler_test_threads.json"); /* R444: per-pid path — same-tree parallel ctest shared the cwd-relative file */
    ASSERT_TRUE(profiler_export_chrome_trace(path, f, NULL, 0, NULL, 0));

    static char buf[16384];
    size_t n = read_text_file(path, buf, sizeof(buf));
    remove(path);
    ASSERT_TRUE(n > 0u);
    ASSERT_NOT_NULL(strstr(buf, "\"thread_name\""));
    ASSERT_NOT_NULL(strstr(buf, "worker_a"));
    ASSERT_NOT_NULL(strstr(buf, "worker_b"));

    char needle[32];
    snprintf(needle, sizeof(needle), "\"tid\":%u", a.tid);
    ASSERT_NOT_NULL(strstr(buf, needle));
    snprintf(needle, sizeof(needle), "\"tid\":%u", b.tid);
    ASSERT_NOT_NULL(strstr(buf, needle));
}

static void *thread_lazy_record(void *p) {
    ThreadRecordArg *a = (ThreadRecordArg *)p;
    profiler_push("lazy_zone");
    a->tid = profiler_current_tid();
    profiler_pop();
    return NULL;
}

TEST(profiler_thread_lazy_auto_assign)
{
    /* R434: an unregistered thread must be assigned a tid automatically on
     * first use, and its zones must be tagged with that tid. */
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    ThreadRecordArg a = { NULL, 0 };
    pthread_t t;
    ASSERT_EQ(pthread_create(&t, NULL, thread_lazy_record, &a), 0);
    pthread_join(t, NULL);
    profiler_end_frame();

    ASSERT_TRUE(a.tid != 0u);
    ASSERT_NEQ(a.tid, 1u); /* not folded onto the main track */

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, 1u);
    ASSERT_STR_EQ(f->regions[0].name, "lazy_zone");
    ASSERT_EQ(f->regions[0].tid, a.tid);
}

#define CONC_THREADS 4
#define CONC_ZONES   8

static void *thread_record_many(void *p) {
    (void)p;
    for (int i = 0; i < CONC_ZONES; i++) {
        profiler_push("conc");
        profiler_pop();
    }
    return NULL;
}

TEST(profiler_threads_concurrent_record)
{
    /* R434: concurrent recording from several threads must not crash or lose
     * zones — every recorded region carries a valid thread id. */
    profiler_reset();
    profiler_set_enabled(true);

    profiler_begin_frame();
    pthread_t th[CONC_THREADS];
    for (int i = 0; i < CONC_THREADS; i++)
        ASSERT_EQ(pthread_create(&th[i], NULL, thread_record_many, NULL), 0);
    for (int i = 0; i < CONC_THREADS; i++)
        pthread_join(th[i], NULL);
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, (u32)(CONC_THREADS * CONC_ZONES));
    for (u32 i = 0; i < f->region_count; i++)
        ASSERT_TRUE(f->regions[i].tid != 0u);
}

static void wait_stage(atomic_int *stage, int value) {
    while (atomic_load(stage) != value) time_sleep_us(10);
}

#define LEAK_FRAMES 70

typedef struct {
    atomic_int go;
    atomic_int done;
} LeakSync;

static void *thread_push_without_pop(void *p) {
    LeakSync *s = (LeakSync *)p;
    for (int i = 1; i <= LEAK_FRAMES; i++) {
        wait_stage(&s->go, i);
        profiler_push("leaked");
        atomic_store(&s->done, i);
    }
    wait_stage(&s->go, LEAK_FRAMES + 1);
    profiler_push("probe");
    time_sleep_us(200);
    profiler_pop();
    atomic_store(&s->done, LEAK_FRAMES + 1);
    return NULL;
}

TEST(profiler_worker_open_zones_across_frames_stay_bounded)
{
    /* A worker never calls profiler_begin_frame, so pre-fix its TLS open
     * stack was never reset: one unpopped push per frame overran
     * tls_open_stack[PROFILER_MAX_REGIONS] after 64 frames. */
    profiler_reset();
    profiler_set_enabled(true);

    LeakSync s;
    atomic_init(&s.go, 0);
    atomic_init(&s.done, 0);
    pthread_t t;
    ASSERT_EQ(pthread_create(&t, NULL, thread_push_without_pop, &s), 0);
    for (int i = 1; i <= LEAK_FRAMES + 1; i++) {
        profiler_begin_frame();
        atomic_store(&s.go, i);
        wait_stage(&s.done, i);
        profiler_end_frame();
    }
    pthread_join(t, NULL);

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_EQ(f->region_count, 1u);
    ASSERT_STR_EQ(f->regions[0].name, "probe");
    ASSERT_TRUE(f->regions[0].elapsed_us >= 100u);
}

static void *thread_zone_across_boundary(void *p) {
    atomic_int *stage = (atomic_int *)p;
    profiler_push("worker_span");
    atomic_store(stage, 1);
    wait_stage(stage, 2);
    time_sleep_us(1000);
    profiler_pop(); /* the frame it was pushed in has ended */
    return NULL;
}

TEST(profiler_worker_pop_after_boundary_keeps_next_frame_regions)
{
    /* Pre-fix the late worker pop finalized regions[0] of the CURRENT frame,
     * i.e. the main thread's still-open "main_next" zone. */
    profiler_reset();
    profiler_set_enabled(true);

    atomic_int stage;
    atomic_init(&stage, 0);
    profiler_begin_frame();
    pthread_t t;
    ASSERT_EQ(pthread_create(&t, NULL, thread_zone_across_boundary, &stage), 0);
    wait_stage(&stage, 1);
    profiler_end_frame();

    profiler_begin_frame();
    profiler_push("main_next");
    const ProfilerFrame *cur = &g_profiler.frames[g_profiler.frame_index];
    atomic_store(&stage, 2);
    pthread_join(t, NULL);
    ASSERT_EQ(cur->region_count, 1u);
    ASSERT_STR_EQ(cur->regions[0].name, "main_next");
    ASSERT_EQ(cur->regions[0].elapsed_us, (u64)0);
    ASSERT_NEQ(cur->regions[0].tid, (u32)0);
    ASSERT_EQ(cur->regions[0].tid, profiler_current_tid());
    profiler_pop();
    profiler_end_frame();

    const ProfilerFrame *f = profiler_last_frame();
    ASSERT_NOT_NULL(f);
    ASSERT_TRUE(f == cur);
    ASSERT_EQ(f->region_count, 1u);
}

#endif /* ENGINE_PLATFORM_LINUX */

/* ----------------------------------------------------------------------- */
/*  Main                                                                    */
/* ----------------------------------------------------------------------- */

TEST_MAIN_BEGIN()
    RUN_TEST(profiler_initial_state);
    RUN_TEST(profiler_enable_disable);
    RUN_TEST(profiler_last_frame_null_when_empty);
    RUN_TEST(profiler_single_frame);
    RUN_TEST(profiler_multiple_frames);
    RUN_TEST(profiler_ring_buffer_wrap);
    RUN_TEST(profiler_ring_buffer_last_frame_after_wrap);
    RUN_TEST(profiler_push_pop_region);
    RUN_TEST(profiler_multiple_regions);
    RUN_TEST(profiler_region_overflow_clamped);
    RUN_TEST(profiler_pop_empty_is_safe);
    RUN_TEST(profiler_nesting_correct_beyond_max_regions);
    RUN_TEST(profiler_disabled_is_noop);
    RUN_TEST(profiler_region_timing_nonzero);
    /* Edge cases */
    RUN_TEST(profiler_empty_frame);
    RUN_TEST(profiler_nested_regions);
    RUN_TEST(profiler_nested_timing_outer_finalized);
    RUN_TEST(profiler_sequential_then_nested_indices);
    RUN_TEST(profiler_begin_without_end);
    RUN_TEST(profiler_push_null_name);
    RUN_TEST(profiler_export_chrome_trace);
    RUN_TEST(profiler_export_provenance_sidecar);
    RUN_TEST(profiler_export_chrome_meta);
    RUN_TEST(profiler_export_marks_trace_schema);
    RUN_TEST(profiler_export_reports_close_failure);
    RUN_TEST(profiler_export_clamps_non_finite_gpu_durations);
    /* R434: per-thread sampling */
#ifdef ENGINE_PLATFORM_LINUX
    RUN_TEST(profiler_threads_distinct_tids_and_names);
    RUN_TEST(profiler_thread_lazy_auto_assign);
    RUN_TEST(profiler_threads_concurrent_record);
    RUN_TEST(profiler_worker_open_zones_across_frames_stay_bounded);
    RUN_TEST(profiler_worker_pop_after_boundary_keeps_next_frame_regions);
#endif
TEST_MAIN_END()
