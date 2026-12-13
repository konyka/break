#include "test_framework.h"
#include "test_fork.h"
#include <runtime/runtime_thread.h>
#include <runtime/runtime_io.h>
#include <runtime/runtime_bus.h>
#include <runtime/runtime_metrics.h>
#include <runtime/runtime_test_hooks.h>
#include <core/platform_thread.h>
#include <asset/vfs.h>
#include <platform/time.h>
#include <stdatomic.h>
#include <string.h>
#include <stdio.h>
#include <time.h>

#if !defined(_WIN32)
#include <errno.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <signal.h>
#endif

/* Focused contract tests for the Runtime Core formal thread facade and the
 * formal IO/VFS facade (Task 5). Links the test-only runtime_core_test
 * variant (BREAK_RUNTIME_TESTING=1) for allocation failure injection, the
 * request double-release registry, and the deterministic IO worker gates;
 * vfs.c is compiled beside the test (the facade reads through a borrowed
 * VFS, mirroring how consumers link the VFS themselves). The compatibility
 * async loader is not exercised here and stays unchanged. */

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

static void test_sleep_ms(long ms)
{
#if defined(_WIN32)
    Sleep((unsigned long)ms);
#else
    struct timespec ts;
    ts.tv_sec = ms / 1000;
    ts.tv_nsec = (ms % 1000) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

#define IO_TEST_FILE_BYTES 4096u

static u8 g_expected_bytes[IO_TEST_FILE_BYTES];

static char g_io_dir[512];

/* Removes the fixture dir a process with this pid created (test_tmp names it
 * by pid, so the parent can also clear the dir of a child that aborted). */
static void fixture_remove_for_pid(long pid)
{
    char dir[512], file_path[640];
    snprintf(dir, sizeof(dir), "%s/break_rtio_%ld", test_tmp_root(), pid);
    snprintf(file_path, sizeof(file_path), "%s/payload.bin", dir);
    (void)remove(file_path);
    (void)TEST_RMDIR(dir);
}

/* Creates a per-process temp dir with one known-content file and a VFS with
 * that dir mounted. The fixture is shared across IO tests (each test runs
 * its own init/shutdown lifecycle on the same borrowed VFS). */
static VFS *fixture_setup(void)
{
    VFS *vfs;
    FILE *fp;
    usize i;
    char file_path[640];

    for (i = 0; i < (usize)IO_TEST_FILE_BYTES; i++) {
        g_expected_bytes[i] = (u8)((i * 31u + 7u) & 0xFFu);
    }
    test_tmp(g_io_dir, sizeof(g_io_dir), "rtio");
    TEST_MKDIR(g_io_dir);
    snprintf(file_path, sizeof(file_path), "%s/payload.bin", g_io_dir);
    fp = fopen(file_path, "wb");
    if (!fp) {
        return NULL;
    }
    if (fwrite(g_expected_bytes, 1, IO_TEST_FILE_BYTES, fp) !=
        IO_TEST_FILE_BYTES) {
        fclose(fp);
        return NULL;
    }
    fclose(fp);

    vfs = vfs_create();
    if (!vfs) {
        return NULL;
    }
    if (!vfs_mount_dir(vfs, g_io_dir)) {
        vfs_destroy(vfs);
        return NULL;
    }
    return vfs;
}

static BreakRuntimeError parse_completion(
    const BreakRuntimeOwnedMessage *msg,
    BreakRuntimeIoCompletion *out)
{
    return break_runtime_io_completion_view(msg, out);
}

/* ------------------------------------------------------------------ */
/* thread facade                                                       */
/* ------------------------------------------------------------------ */

typedef struct ThreadProbeCtx {
    BreakRuntimeThread *thread;
    _Atomic u32 ran;
    _Atomic u32 observed_stop_request;
    _Atomic u32 test_release; /* uncooperative-worker release flag */
} ThreadProbeCtx;

static void cooperative_worker(void *arg)
{
    ThreadProbeCtx *ctx = (ThreadProbeCtx *)arg;
    u32 guard = 0u;
    atomic_store_explicit(&ctx->ran, 1u, memory_order_release);
    /* Completion condition: poll the formal stop request. */
    while (guard++ < 200000u) {
        if (break_runtime_thread_stop_requested(ctx->thread)) {
            atomic_store_explicit(&ctx->observed_stop_request, 1u,
                                  memory_order_release);
            return;
        }
        platform_thread_yield();
    }
}

static void uncooperative_worker(void *arg)
{
    ThreadProbeCtx *ctx = (ThreadProbeCtx *)arg;
    u32 guard = 0u;
    atomic_store_explicit(&ctx->ran, 1u, memory_order_release);
    /* Deliberately ignores the stop request; only the test flag frees it. */
    while (guard++ < 5000u &&
           atomic_load_explicit(&ctx->test_release, memory_order_acquire) == 0u) {
        test_sleep_ms(1);
    }
}

static void quick_exit_worker(void *arg)
{
    ThreadProbeCtx *ctx = (ThreadProbeCtx *)arg;
    atomic_store_explicit(&ctx->ran, 1u, memory_order_release);
}

static void spin_until(_Atomic u32 *flag, u32 value)
{
    u32 guard = 0u;
    while (atomic_load_explicit(flag, memory_order_acquire) != value &&
           guard++ < 2000000u) {
        platform_thread_yield();
    }
}

static void spin_until_u64(_Atomic u64 *flag, u64 value)
{
    u32 guard = 0u;
    while (atomic_load_explicit(flag, memory_order_acquire) != value &&
           guard++ < 2000000u) {
        platform_thread_yield();
    }
}

TEST(thread_create_validation_and_oom)
{
    BreakRuntimeThread *thread = NULL;
    BreakRuntimeThreadConfig cfg;

    memset(&cfg, 0, sizeof(cfg));
    cfg.name = "validation";
    cfg.fn = quick_exit_worker;
    cfg.arg = NULL;

    ASSERT_EQ(break_runtime_thread_create(NULL, &thread),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(thread, NULL);
    ASSERT_EQ(break_runtime_thread_create(&cfg, NULL),
              BREAK_RUNTIME_INVALID);
    cfg.fn = NULL;
    ASSERT_EQ(break_runtime_thread_create(&cfg, &thread),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(thread, NULL);

    /* stop() from CREATED has no such transition. */
    cfg.fn = quick_exit_worker;
    ASSERT_EQ(break_runtime_thread_create(&cfg, &thread), BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(thread);
    ASSERT_EQ(break_runtime_thread_state(thread),
              BREAK_RUNTIME_THREAD_CREATED);
    ASSERT_EQ(break_runtime_thread_stop(thread, 0u), BREAK_RUNTIME_INVALID);
    break_runtime_thread_destroy(thread);
    break_runtime_thread_destroy(NULL); /* NULL destroy is a no-op */
    thread = NULL;

    /* Allocation failure injection at create. */
    break_runtime_test_set_alloc_budget(0u);
    ASSERT_EQ(break_runtime_thread_create(&cfg, &thread), BREAK_RUNTIME_OOM);
    ASSERT_EQ(thread, NULL);
    break_runtime_test_set_alloc_budget(BREAK_RUNTIME_TEST_ALLOC_DISABLED);

    ASSERT_EQ(break_runtime_thread_create(&cfg, &thread), BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(thread);
    break_runtime_thread_destroy(thread);
}

TEST(thread_start_runs_and_owner_stops)
{
    BreakRuntimeThread *thread = NULL;
    BreakRuntimeThreadConfig cfg;
    ThreadProbeCtx ctx;

    memset(&ctx, 0, sizeof(ctx));
    memset(&cfg, 0, sizeof(cfg));
    cfg.name = "cooperative";
    cfg.fn = cooperative_worker;
    cfg.arg = &ctx;

    ASSERT_EQ(break_runtime_thread_create(&cfg, &thread), BREAK_RUNTIME_OK);
    ctx.thread = thread;

    ASSERT_EQ(break_runtime_thread_start(thread), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_thread_state(thread),
              BREAK_RUNTIME_THREAD_RUNNING);
    /* Double start is rejected. */
    ASSERT_EQ(break_runtime_thread_start(thread), BREAK_RUNTIME_REJECTED);

    spin_until(&ctx.ran, 1u);
    ASSERT_EQ(atomic_load_explicit(&ctx.ran, memory_order_acquire), 1u);

    /* Owner stop: publishes the completion condition, bounded wait, joins. */
    ASSERT_EQ(break_runtime_thread_stop(thread, 5000u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_thread_state(thread),
              BREAK_RUNTIME_THREAD_STOPPED);
    /* The worker observed the formal stop request before exiting. */
    ASSERT_EQ(atomic_load_explicit(&ctx.observed_stop_request,
                                   memory_order_acquire), 1u);
    ASSERT_TRUE(break_runtime_thread_stop_requested(thread));

    /* stop() on STOPPED is an idempotent no-op. */
    ASSERT_EQ(break_runtime_thread_stop(thread, 0u), BREAK_RUNTIME_OK);

    break_runtime_thread_destroy(thread);
}

TEST(thread_self_exit_owner_completion)
{
    /* The worker exits on its own; the owner still owns the completion:
     * stop() observes the exit and joins exactly once. */
    BreakRuntimeThread *thread = NULL;
    BreakRuntimeThreadConfig cfg;
    ThreadProbeCtx ctx;

    memset(&ctx, 0, sizeof(ctx));
    memset(&cfg, 0, sizeof(cfg));
    cfg.name = "selfexit";
    cfg.fn = quick_exit_worker;
    cfg.arg = &ctx;

    ASSERT_EQ(break_runtime_thread_create(&cfg, &thread), BREAK_RUNTIME_OK);
    ctx.thread = thread;
    ASSERT_EQ(break_runtime_thread_start(thread), BREAK_RUNTIME_OK);
    spin_until(&ctx.ran, 1u);
    test_sleep_ms(30); /* give the worker the window to fully return */

    ASSERT_EQ(break_runtime_thread_stop(thread, 2000u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_thread_state(thread),
              BREAK_RUNTIME_THREAD_STOPPED);
    break_runtime_thread_destroy(thread);
}

TEST(thread_stop_timeout_retains_live_ownership)
{
    BreakRuntimeThread *thread = NULL;
    BreakRuntimeThreadConfig cfg;
    ThreadProbeCtx ctx;

    memset(&ctx, 0, sizeof(ctx));
    memset(&cfg, 0, sizeof(cfg));
    cfg.name = "uncooperative";
    cfg.fn = uncooperative_worker;
    cfg.arg = &ctx;

    ASSERT_EQ(break_runtime_thread_create(&cfg, &thread), BREAK_RUNTIME_OK);
    ctx.thread = thread;
    ASSERT_EQ(break_runtime_thread_start(thread), BREAK_RUNTIME_OK);
    spin_until(&ctx.ran, 1u);
    ASSERT_EQ(atomic_load_explicit(&ctx.ran, memory_order_acquire), 1u);

    /* Bounded wait expires: TIMEOUT, live ownership retained, nothing
     * freed, no force-kill. */
    ASSERT_EQ(break_runtime_thread_stop(thread, 30u), BREAK_RUNTIME_TIMEOUT);
    ASSERT_EQ(break_runtime_thread_state(thread),
              BREAK_RUNTIME_THREAD_STOP_REQUESTED);
    ASSERT_TRUE(break_runtime_thread_stop_requested(thread));

    /* Still uncooperative: a retry times out again (and does not corrupt). */
    ASSERT_EQ(break_runtime_thread_stop(thread, 30u), BREAK_RUNTIME_TIMEOUT);
    ASSERT_EQ(break_runtime_thread_state(thread),
              BREAK_RUNTIME_THREAD_STOP_REQUESTED);

    /* Once the worker exits, the same object completes the stop. */
    atomic_store_explicit(&ctx.test_release, 1u, memory_order_release);
    ASSERT_EQ(break_runtime_thread_stop(thread, 5000u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_thread_state(thread),
              BREAK_RUNTIME_THREAD_STOPPED);
    break_runtime_thread_destroy(thread);
}

/* ------------------------------------------------------------------ */
/* IO facade                                                           */
/* ------------------------------------------------------------------ */

TEST(io_submit_validation)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req = NULL;
    BreakRuntimeIoStats stats;
    char long_path[BREAK_RUNTIME_IO_MAX_PATH + 16u];

    ASSERT_NOT_NULL(vfs);

    /* Submit before init: admission not open. */
    ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_REJECTED);
    ASSERT_EQ(req, NULL);
    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_INVALID);

    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;

    /* Malformed configs fail closed before any lifecycle exists. */
    {
        BreakRuntimeIoConfig bad = cfg;
        bad.vfs = NULL;
        ASSERT_EQ(break_runtime_io_init(&bad), BREAK_RUNTIME_INVALID);
        bad = cfg;
        bad.worker_count = BREAK_RUNTIME_IO_MAX_WORKERS + 1u;
        ASSERT_EQ(break_runtime_io_init(&bad), BREAK_RUNTIME_INVALID);
        bad = cfg;
        bad.request_capacity = BREAK_RUNTIME_IO_MAX_REQUEST_CAPACITY + 1u;
        ASSERT_EQ(break_runtime_io_init(&bad), BREAK_RUNTIME_INVALID);
    }

    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);
    /* init while RUNNING is rejected. */
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_REJECTED);

    /* Malformed submissions. */
    ASSERT_EQ(break_runtime_io_submit(NULL, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_INVALID);
    req = NULL;
    ASSERT_EQ(break_runtime_io_submit(&req, NULL, 0u, 0u),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(req, NULL);
    ASSERT_EQ(break_runtime_io_submit(&req, "", 0u, 0u),
              BREAK_RUNTIME_INVALID);
    memset(long_path, 'a', sizeof(long_path) - 1u);
    long_path[sizeof(long_path) - 1u] = '\0';
    ASSERT_EQ(break_runtime_io_submit(&req, long_path, 0u, 0u),
              BREAK_RUNTIME_INVALID);
    /* No flags are defined yet: fail-closed. */
    ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 1u, 0u),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(req, NULL);
    ASSERT_EQ(break_runtime_io_cancel(NULL), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_runtime_io_poll_completion(NULL, NULL),
              BREAK_RUNTIME_INVALID);
    break_runtime_io_request_release(NULL); /* NULL release is a no-op */

    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.submitted, 0u);
    ASSERT_EQ(stats.active, 0u);

    ASSERT_EQ(break_runtime_io_shutdown(1000u), BREAK_RUNTIME_OK);
    /* Submit after shutdown: admission closed. */
    req = NULL;
    ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_CLOSED);
    ASSERT_EQ(req, NULL);
    /* Shutdown is idempotent once STOPPED. */
    ASSERT_EQ(break_runtime_io_shutdown(1000u), BREAK_RUNTIME_OK);
    /* Stats stay queryable after shutdown. */
    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);

    vfs_destroy(vfs);
}

TEST(io_read_completion_owned_bytes)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    BreakRuntimeIoStats stats;
    BreakRuntimeMessageView view;

    ASSERT_NOT_NULL(vfs);
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(req);

    ASSERT_EQ(break_runtime_io_wait_completion(req, 5000u, &msg),
              BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(msg);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_COMPLETED);
    ASSERT_EQ(completion.error, BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.byte_size, (u64)IO_TEST_FILE_BYTES);
    ASSERT_NOT_NULL(completion.bytes);
    ASSERT_EQ(memcmp(completion.bytes, g_expected_bytes,
                     IO_TEST_FILE_BYTES), 0);
    ASSERT_NEQ(completion.request_id, 0u);

    /* Exactly once: the consumed completion is not delivered again. */
    {
        BreakRuntimeOwnedMessage *again = NULL;
        ASSERT_EQ(break_runtime_io_poll_completion(req, &again),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(again, NULL);
    }

    /* Ownership transferred to the caller: releasing the REQUEST first must
     * not disturb the completion message. */
    break_runtime_io_request_release(req);
    ASSERT_EQ(break_runtime_message_view(msg, &view), BREAK_RUNTIME_OK);
    ASSERT_EQ(view.kind, BREAK_RUNTIME_IO_COMPLETION_KIND);
    break_runtime_message_release(msg);

    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.submitted, 1u);
    ASSERT_EQ(stats.completed, 1u);
    ASSERT_EQ(stats.bytes_published, (u64)IO_TEST_FILE_BYTES);
    ASSERT_EQ(stats.active, 0u);

    ASSERT_EQ(break_runtime_io_shutdown(2000u), BREAK_RUNTIME_OK);
    vfs_destroy(vfs);
}

TEST(io_missing_file_failed_completion)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    BreakRuntimeIoStats stats;

    ASSERT_NOT_NULL(vfs);
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    ASSERT_EQ(break_runtime_io_submit(&req, "no_such_file.bin", 0u, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_wait_completion(req, 5000u, &msg),
              BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(msg);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_FAILED);
    ASSERT_EQ(completion.error, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(completion.byte_size, 0u);
    ASSERT_EQ(completion.bytes, NULL);
    break_runtime_message_release(msg);
    break_runtime_io_request_release(req);

    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.failed, 1u);
    ASSERT_EQ(stats.completed, 0u);

    ASSERT_EQ(break_runtime_io_shutdown(2000u), BREAK_RUNTIME_OK);
    vfs_destroy(vfs);
}

TEST(io_empty_file_completion)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    BreakRuntimeIoStats stats;
    char file_path[640];

    ASSERT_NOT_NULL(vfs);
    snprintf(file_path, sizeof(file_path), "%s/empty.bin", g_io_dir);
    FILE *fp = fopen(file_path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fclose(fp), 0);
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    BreakRuntimeError init_result = break_runtime_io_init(&cfg);
    BreakRuntimeError submit_result =
        break_runtime_io_submit(&req, "empty.bin", 0u, 0u);
    BreakRuntimeError wait_result =
        break_runtime_io_wait_completion(req, 5000u, &msg);
    memset(&completion, 0, sizeof(completion));
    memset(&stats, 0, sizeof(stats));
    BreakRuntimeError parse_result = parse_completion(msg, &completion);
    break_runtime_message_release(msg);
    break_runtime_io_request_release(req);
    BreakRuntimeError stats_result = break_runtime_io_stats(&stats);
    BreakRuntimeError shutdown_result = break_runtime_io_shutdown(2000u);
    int remove_result = remove(file_path);
    vfs_destroy(vfs);

    ASSERT_EQ(init_result, BREAK_RUNTIME_OK);
    ASSERT_EQ(submit_result, BREAK_RUNTIME_OK);
    ASSERT_EQ(wait_result, BREAK_RUNTIME_OK);
    ASSERT_EQ(parse_result, BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_COMPLETED);
    ASSERT_EQ(completion.error, BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.byte_size, (u64)0);
    ASSERT_EQ(completion.bytes, NULL);
    ASSERT_EQ(stats_result, BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.completed, 1u);
    ASSERT_EQ(stats.failed, 0u);
    ASSERT_EQ(stats.bytes_published, (u64)0);
    ASSERT_EQ(shutdown_result, BREAK_RUNTIME_OK);
    ASSERT_EQ(remove_result, 0);
}

TEST(io_deadline_timeout_completion)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    BreakRuntimeIoStats stats;

    ASSERT_NOT_NULL(vfs);
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    /* deadline_ns is an absolute TIME_UTC nanosecond deadline; 1 is long
     * past, so the request finalizes TIMED_OUT without touching the VFS. */
    ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u, 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_wait_completion(req, 5000u, &msg),
              BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(msg);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_TIMED_OUT);
    ASSERT_EQ(completion.error, BREAK_RUNTIME_TIMEOUT);
    ASSERT_EQ(completion.byte_size, 0u);
    break_runtime_message_release(msg);
    break_runtime_io_request_release(req);

    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.timed_out, 1u);
    ASSERT_EQ(stats.completed, 0u);
    ASSERT_EQ(stats.bytes_published, 0u);

    ASSERT_EQ(break_runtime_io_shutdown(2000u), BREAK_RUNTIME_OK);
    vfs_destroy(vfs);
}

TEST(io_cancel_before_start)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    BreakRuntimeIoStats stats;

    ASSERT_NOT_NULL(vfs);
    /* Gate the workers BEFORE they can claim from the pending ring: the
     * request stays QUEUED and the read never starts. */
    break_runtime_test_io_set_gates(1u, 0u);

    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    {
        u64 baseline = atomic_load_explicit(&g_break_runtime_test_io_popped,
                                            memory_order_acquire);
        ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u, 0u),
                  BREAK_RUNTIME_OK);
        test_sleep_ms(30);
        /* The worker is provably parked before the claim. */
        ASSERT_EQ(atomic_load_explicit(&g_break_runtime_test_io_popped,
                                       memory_order_acquire), baseline);

        ASSERT_EQ(break_runtime_io_cancel(req), BREAK_RUNTIME_OK);
        /* cancel() published the CANCELLED completion itself. */
        ASSERT_EQ(break_runtime_io_poll_completion(req, &msg),
                  BREAK_RUNTIME_OK);
        ASSERT_NOT_NULL(msg);
        ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
        ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_CANCELLED);
        ASSERT_EQ(completion.byte_size, 0u);
        break_runtime_message_release(msg);

        /* Idempotent cancel on an already-cancelled request. */
        ASSERT_EQ(break_runtime_io_cancel(req), BREAK_RUNTIME_OK);

        break_runtime_test_io_set_gates(0u, 0u);
        ASSERT_EQ(break_runtime_io_shutdown(2000u), BREAK_RUNTIME_OK);

        ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
        ASSERT_EQ(stats.cancelled, 1u);
        ASSERT_EQ(stats.stale_drops, 0u);
        ASSERT_EQ(stats.bytes_published, 0u);
        /* The read never started: still no claim beyond the baseline. */
        ASSERT_EQ(atomic_load_explicit(&g_break_runtime_test_io_popped,
                                       memory_order_acquire), baseline);
    }

    break_runtime_io_request_release(req);
    vfs_destroy(vfs);
}

TEST(io_stale_generation_dropped)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    BreakRuntimeIoStats stats;

    ASSERT_NOT_NULL(vfs);
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    /* Gate the worker AFTER the claim (state READING) and BEFORE the read. */
    break_runtime_test_io_set_gates(0u, 1u);
    {
        u64 baseline = atomic_load_explicit(&g_break_runtime_test_io_popped,
                                            memory_order_acquire);
        ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u, 0u),
                  BREAK_RUNTIME_OK);
        spin_until_u64(&g_break_runtime_test_io_popped, baseline + 1u);
        ASSERT_EQ(atomic_load_explicit(&g_break_runtime_test_io_popped,
                                       memory_order_acquire), baseline + 1u);
    }

    /* Cancel lands while the worker is parked: generation bumps, the
     * CANCELLED completion is published by cancel itself. */
    ASSERT_EQ(break_runtime_io_cancel(req), BREAK_RUNTIME_OK);

    /* The worker now performs the read, but its late result is STALE: it
     * must release its own bytes and never publish a second completion. */
    break_runtime_test_io_set_gates(0u, 0u);

    ASSERT_EQ(break_runtime_io_wait_completion(req, 5000u, &msg),
              BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(msg);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_CANCELLED);
    break_runtime_message_release(msg);

    /* shutdown joins the worker, so the stale drop has certainly run. */
    ASSERT_EQ(break_runtime_io_shutdown(2000u), BREAK_RUNTIME_OK);

    {
        BreakRuntimeOwnedMessage *again = NULL;
        ASSERT_EQ(break_runtime_io_poll_completion(req, &again),
                  BREAK_RUNTIME_OK);
        ASSERT_EQ(again, NULL); /* exactly one completion, always */
    }

    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.cancelled, 1u);
    ASSERT_EQ(stats.stale_drops, 1u);
    ASSERT_EQ(stats.completed, 0u);
    ASSERT_EQ(stats.bytes_published, 0u);

    break_runtime_io_request_release(req);
    vfs_destroy(vfs);
}

TEST(io_queue_overload_never_waits)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *reqs[8];
    BreakRuntimeIoRequest *extra = NULL;
    BreakRuntimeIoStats stats;
    int i;

    ASSERT_NOT_NULL(vfs);
    /* Worker parked before the claim: every submit lands in the bounded
     * pending ring and stays there. */
    break_runtime_test_io_set_gates(1u, 0u);

    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 8u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    memset(reqs, 0, sizeof(reqs));
    for (i = 0; i < 8; i++) {
        ASSERT_EQ(break_runtime_io_submit(&reqs[i], "payload.bin", 0u, 0u),
                  BREAK_RUNTIME_OK);
        ASSERT_NOT_NULL(reqs[i]);
    }
    /* Capacity reached: non-blocking OVERLOAD, never a wait. */
    ASSERT_EQ(break_runtime_io_submit(&extra, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(extra, NULL);

    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.submitted, 8u);
    ASSERT_EQ(stats.overload_rejects, 1u);
    ASSERT_EQ(stats.active, 8u);
    ASSERT_EQ(stats.high_water, 8u);

    for (i = 0; i < 8; i++) {
        BreakRuntimeOwnedMessage *msg = NULL;
        BreakRuntimeIoCompletion completion;
        ASSERT_EQ(break_runtime_io_cancel(reqs[i]), BREAK_RUNTIME_OK);
        ASSERT_EQ(break_runtime_io_poll_completion(reqs[i], &msg),
                  BREAK_RUNTIME_OK);
        ASSERT_NOT_NULL(msg);
        ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
        ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_CANCELLED);
        break_runtime_message_release(msg);
    }

    break_runtime_test_io_set_gates(0u, 0u);
    ASSERT_EQ(break_runtime_io_shutdown(2000u), BREAK_RUNTIME_OK);

    for (i = 0; i < 8; i++) {
        break_runtime_io_request_release(reqs[i]);
    }
    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.cancelled, 8u);
    ASSERT_EQ(stats.active, 0u);

    vfs_destroy(vfs);
}

TEST(io_release_queued_at_full_ring_keeps_integrity)
{
    /* Regression (review Critical 1): releasing a still-QUEUED request
     * decrements the live-request count but NOT the ring occupancy — the
     * slot is reclaimed only at claim/drain. Submitting into that window
     * must be rejected by the physical ring gate (OVERLOAD); without it the
     * push slot (head + ring_count) % capacity overwrites a live entry. */
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req_a = NULL;
    BreakRuntimeIoRequest *req_b = NULL;
    BreakRuntimeIoRequest *req_c = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    BreakRuntimeIoStats stats;

    ASSERT_NOT_NULL(vfs);
    /* Worker parked before the claim: both submits occupy the ring. */
    break_runtime_test_io_set_gates(1u, 0u);

    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 2u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    ASSERT_EQ(break_runtime_io_submit(&req_a, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_submit(&req_b, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_OK);
    /* Ring full AND live count full: OVERLOAD via the live-count gate. */
    ASSERT_EQ(break_runtime_io_submit(&req_c, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(req_c, NULL);

    /* Release the still-QUEUED A: live count drops, ring slot stays. */
    break_runtime_io_request_release(req_a);
    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.active, 1u);

    /* The ring is still physically full: the ring gate must reject. */
    ASSERT_EQ(break_runtime_io_submit(&req_c, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_OVERLOAD);
    ASSERT_EQ(req_c, NULL);
    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.overload_rejects, 2u);

    /* B is cancelled while queued; A is processed normally after the gate
     * opens (its completion is abandoned with the released request). */
    ASSERT_EQ(break_runtime_io_cancel(req_b), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_poll_completion(req_b, &msg),
              BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(msg);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_CANCELLED);
    break_runtime_message_release(msg);

    /* Ungate and let the worker CLAIM A (QUEUED -> READING) before the
     * shutdown drain can cancel it: this exercises the released-but-in-
     * flight path — the read completes, publishes into the released
     * request, and the facade-reference drop frees it. The popped counter
     * makes the claim deterministic. */
    {
        u64 baseline = atomic_load_explicit(&g_break_runtime_test_io_popped,
                                            memory_order_acquire);
        break_runtime_test_io_set_gates(0u, 0u);
        spin_until_u64(&g_break_runtime_test_io_popped, baseline + 1u);
    }
    ASSERT_EQ(break_runtime_io_shutdown(2000u), BREAK_RUNTIME_OK);

    break_runtime_io_request_release(req_b);
    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.submitted, 2u);
    ASSERT_EQ(stats.overload_rejects, 2u);
    ASSERT_EQ(stats.completed, 1u); /* A's read completed before release-free */
    ASSERT_EQ(stats.cancelled, 1u);
    ASSERT_EQ(stats.stale_drops, 0u);
    ASSERT_EQ(stats.active, 0u);

    vfs_destroy(vfs);
}

TEST(io_cancel_completion_oom_keeps_completion_promise)
{
    /* Regression (review Important 2): a cancel whose completion build OOMs
     * must leave the request completely untouched (no state change, no
     * generation bump) — "exactly one completion per request, always" must
     * survive the OOM path for both QUEUED and READING requests. */
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req_q = NULL;
    BreakRuntimeIoRequest *req_r = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    BreakRuntimeIoStats stats;
    u64 baseline;

    ASSERT_NOT_NULL(vfs);
    /* Phase 1 (QUEUED): the pop gate must be armed BEFORE init so the
     * worker hits it at loop top — a worker already parked in the
     * empty-ring wait would be woken by submit's signal past the gate
     * (the gate is only checked at loop top). */
    break_runtime_test_io_set_gates(1u, 0u);

    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    /* Cancel OOM first, then a successful cancel retry. */
    ASSERT_EQ(break_runtime_io_submit(&req_q, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_OK);
    break_runtime_test_set_alloc_budget(0u);
    ASSERT_EQ(break_runtime_io_cancel(req_q), BREAK_RUNTIME_OOM);
    break_runtime_test_set_alloc_budget(BREAK_RUNTIME_TEST_ALLOC_DISABLED);
    /* Untouched: no completion was published by the failed cancel. */
    ASSERT_EQ(break_runtime_io_poll_completion(req_q, &msg),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(msg, NULL);
    /* Retry succeeds and publishes exactly one CANCELLED completion. */
    ASSERT_EQ(break_runtime_io_cancel(req_q), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_poll_completion(req_q, &msg),
              BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(msg);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_CANCELLED);
    break_runtime_message_release(msg);

    /* Phase 2 (READING): the worker claims the request and parks before the
     * read; cancel OOM must not strand it. */
    break_runtime_test_io_set_gates(0u, 1u);
    baseline = atomic_load_explicit(&g_break_runtime_test_io_popped,
                                    memory_order_acquire);
    ASSERT_EQ(break_runtime_io_submit(&req_r, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_OK);
    spin_until_u64(&g_break_runtime_test_io_popped, baseline + 1u);

    break_runtime_test_set_alloc_budget(0u);
    ASSERT_EQ(break_runtime_io_cancel(req_r), BREAK_RUNTIME_OOM);
    break_runtime_test_set_alloc_budget(BREAK_RUNTIME_TEST_ALLOC_DISABLED);

    /* Ungated without a cancel: the in-flight read is NOT stale (the OOM
     * cancel never bumped the generation), so it publishes READY. */
    break_runtime_test_io_set_gates(0u, 0u);
    ASSERT_EQ(break_runtime_io_wait_completion(req_r, 5000u, &msg),
              BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(msg);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_COMPLETED);
    ASSERT_EQ(completion.byte_size, (u64)IO_TEST_FILE_BYTES);
    ASSERT_EQ(memcmp(completion.bytes, g_expected_bytes,
                     IO_TEST_FILE_BYTES), 0);
    break_runtime_message_release(msg);

    /* Exactly one completion; cancel after completion is REJECTED. */
    ASSERT_EQ(break_runtime_io_poll_completion(req_r, &msg),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(msg, NULL);
    ASSERT_EQ(break_runtime_io_cancel(req_r), BREAK_RUNTIME_REJECTED);

    break_runtime_io_request_release(req_q);
    break_runtime_io_request_release(req_r);
    ASSERT_EQ(break_runtime_io_shutdown(2000u), BREAK_RUNTIME_OK);

    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.submitted, 2u);
    ASSERT_EQ(stats.cancelled, 1u);
    ASSERT_EQ(stats.completed, 1u);
    ASSERT_EQ(stats.stale_drops, 0u);
    ASSERT_EQ(stats.active, 0u);

    vfs_destroy(vfs);
}

/* ------------------------------------------------------------------ */
/* shutdown interruption of completion waits                           */
/* ------------------------------------------------------------------ */

typedef struct IoWaiterCtx {
    BreakRuntimeIoRequest *request;
    _Atomic u32 stage;
    BreakRuntimeError first_result;  /* short wait: expect TIMEOUT */
    BreakRuntimeError second_result; /* long wait: expect CLOSED */
    BreakRuntimeOwnedMessage *msg;
} IoWaiterCtx;

static PLATFORM_THREAD_RET io_waiter_main(PLATFORM_THREAD_ARG arg)
{
    IoWaiterCtx *w = (IoWaiterCtx *)arg;
    /* Deadline-interruptible: a short budget expires while the completion
     * is not published; the completion is NOT consumed (retry allowed). */
    atomic_store_explicit(&w->stage, 1u, memory_order_release);
    w->first_result =
        break_runtime_io_wait_completion(w->request, 30u, &w->msg);
    /* Shutdown-interruptible: the long wait is released by shutdown. */
    atomic_store_explicit(&w->stage, 2u, memory_order_release);
    w->second_result =
        break_runtime_io_wait_completion(w->request, 30000u, &w->msg);
    atomic_store_explicit(&w->stage, 3u, memory_order_release);
    return PLATFORM_THREAD_RETURN;
}

TEST(io_completion_wait_deadline_and_shutdown_interruption)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    IoWaiterCtx waiter;
    PlatformThread waiter_thread;
    BreakRuntimeIoStats stats;

    ASSERT_NOT_NULL(vfs);
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    /* The worker claims the request (READING) then parks before the read:
     * no completion will be published until the gate is released. */
    break_runtime_test_io_set_gates(0u, 1u);
    {
        u64 baseline = atomic_load_explicit(&g_break_runtime_test_io_popped,
                                            memory_order_acquire);
        ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u, 0u),
                  BREAK_RUNTIME_OK);
        spin_until_u64(&g_break_runtime_test_io_popped, baseline + 1u);
    }

    memset(&waiter, 0, sizeof(waiter));
    waiter.request = req;
    ASSERT_TRUE(platform_thread_create(&waiter_thread, io_waiter_main,
                                       &waiter));
    spin_until(&waiter.stage, 2u);
    test_sleep_ms(30); /* the waiter is inside the long wait now */

    /* Shutdown: admission closes and every blocked completion wait wakes
     * with CLOSED. The gated worker cannot exit within 50ms, so shutdown
     * itself returns TIMEOUT and RETAINS live ownership. */
    ASSERT_EQ(break_runtime_io_shutdown(50u), BREAK_RUNTIME_TIMEOUT);

    spin_until(&waiter.stage, 3u);
    platform_thread_join(waiter_thread);
    ASSERT_EQ(waiter.first_result, BREAK_RUNTIME_TIMEOUT);
    ASSERT_EQ(waiter.second_result, BREAK_RUNTIME_CLOSED);
    ASSERT_EQ(waiter.msg, NULL); /* interrupted wait consumed nothing */

    /* Submit stays CLOSED while STOPPING. */
    {
        BreakRuntimeIoRequest *late = NULL;
        ASSERT_EQ(break_runtime_io_submit(&late, "payload.bin", 0u, 0u),
                  BREAK_RUNTIME_CLOSED);
        ASSERT_EQ(late, NULL);
    }

    /* Release the gate: the worker completes the read and publishes the
     * READY completion even while the facade is STOPPING; the per-request
     * completion belongs to the request, not to the lifecycle. */
    break_runtime_test_io_set_gates(0u, 0u);

    /* Retry resumes the timed-out stop: the worker is joined now. */
    ASSERT_EQ(break_runtime_io_shutdown(5000u), BREAK_RUNTIME_OK);

    /* The completion published mid-shutdown is still pollable. */
    ASSERT_EQ(break_runtime_io_poll_completion(req, &msg), BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(msg);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_COMPLETED);
    ASSERT_EQ(completion.byte_size, (u64)IO_TEST_FILE_BYTES);
    ASSERT_EQ(memcmp(completion.bytes, g_expected_bytes,
                     IO_TEST_FILE_BYTES), 0);
    break_runtime_message_release(msg);
    break_runtime_io_request_release(req);

    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.completed, 1u);
    ASSERT_EQ(stats.active, 0u);

    vfs_destroy(vfs);
}

/* Other requests keep publishing completions (cancel() broadcasts the shared
 * completion cond) while the test waits on a request that is never claimed.
 * The wait deadline is fixed when the wait starts, so the short budget still
 * expires; recomputing it per wakeup would keep the wait alive until the
 * helper stops (>= ~1.8 s). */
typedef struct IoChurnCtx {
    _Atomic u32 stop;
    _Atomic u32 rounds;
    _Atomic u32 errors;
} IoChurnCtx;

static PLATFORM_THREAD_RET io_churn_main(PLATFORM_THREAD_ARG arg)
{
    IoChurnCtx *c = (IoChurnCtx *)arg;
    u32 i;
    for (i = 0; i < 900u &&
                atomic_load_explicit(&c->stop, memory_order_acquire) == 0u;
         i++) {
        BreakRuntimeIoRequest *r = NULL;
        BreakRuntimeOwnedMessage *m = NULL;
        if (break_runtime_io_submit(&r, "payload.bin", 0u, 0u) !=
                BREAK_RUNTIME_OK ||
            break_runtime_io_cancel(r) != BREAK_RUNTIME_OK ||
            break_runtime_io_poll_completion(r, &m) != BREAK_RUNTIME_OK ||
            m == NULL) {
            atomic_fetch_add_explicit(&c->errors, 1u, memory_order_relaxed);
        }
        break_runtime_message_release(m);
        break_runtime_io_request_release(r);
        atomic_fetch_add_explicit(&c->rounds, 1u, memory_order_release);
        test_sleep_ms(2);
    }
    return PLATFORM_THREAD_RETURN;
}

TEST(io_wait_deadline_not_extended_by_other_completions)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *held = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    IoChurnCtx churn;
    PlatformThread churn_thread;
    BreakRuntimeOwnedMessage *timed_out_msg = NULL;
    BreakRuntimeError wait_result;
    BreakRuntimeError shutdown_result;
    u64 start_us;
    u64 elapsed_us;

    ASSERT_NOT_NULL(vfs);
    /* No request is ever claimed: the held request stays QUEUED and every
     * helper request is cancelled while queued (ring slots are reclaimed by
     * the shutdown drain; capacity covers all helper rounds). */
    break_runtime_test_io_set_gates(1u, 0u);
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = BREAK_RUNTIME_IO_MAX_REQUEST_CAPACITY;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_submit(&held, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_OK);

    memset(&churn, 0, sizeof(churn));
    ASSERT_TRUE(platform_thread_create(&churn_thread, io_churn_main, &churn));
    spin_until(&churn.rounds, 1u);

    start_us = time_microseconds();
    wait_result = break_runtime_io_wait_completion(held, 50u, &msg);
    elapsed_us = time_microseconds() - start_us;
    timed_out_msg = msg;
    msg = NULL;
    atomic_store_explicit(&churn.stop, 1u, memory_order_release);
    platform_thread_join(churn_thread);

    /* Clean up before asserting so a failure cannot leak the lifecycle into
     * later tests. */
    break_runtime_test_io_set_gates(0u, 0u);
    shutdown_result = break_runtime_io_shutdown(5000u);
    (void)break_runtime_io_poll_completion(held, &msg);
    break_runtime_message_release(msg);
    break_runtime_message_release(timed_out_msg);
    break_runtime_io_request_release(held);
    vfs_destroy(vfs);

    ASSERT_EQ(wait_result, BREAK_RUNTIME_TIMEOUT);
    ASSERT_EQ(timed_out_msg, NULL);
    ASSERT_TRUE(elapsed_us < 1000000u);
    ASSERT_EQ(atomic_load(&churn.errors), 0u);
    /* Completions for other requests really did arrive during the wait. */
    ASSERT_TRUE(atomic_load(&churn.rounds) > 2u);
    ASSERT_EQ(shutdown_result, BREAK_RUNTIME_OK);
}

/* deadline_ns is a TIME_UTC value. The worker claims the request, parks on
 * the read gate past a now + 1 ms deadline, and must then finalize it
 * TIMED_OUT without reading. A facade clock that is not TIME_UTC (the old
 * Windows boot-relative counter) never reaches the deadline and reads the
 * file instead. */
TEST(io_utc_deadline_expires_on_gated_request)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    BreakRuntimeError wait_result;
    BreakRuntimeError parse_result;
    BreakRuntimeError shutdown_result;
    struct timespec now;
    u64 deadline_ns;

    ASSERT_NOT_NULL(vfs);
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    ASSERT_EQ(timespec_get(&now, TIME_UTC), TIME_UTC);
    ASSERT_TRUE(now.tv_sec > 0);
    deadline_ns = (u64)now.tv_sec * 1000000000ULL + (u64)now.tv_nsec +
                  1000000ULL;

    break_runtime_test_io_set_gates(0u, 1u);
    {
        u64 baseline = atomic_load_explicit(&g_break_runtime_test_io_popped,
                                            memory_order_acquire);
        ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u,
                                          deadline_ns),
                  BREAK_RUNTIME_OK);
        spin_until_u64(&g_break_runtime_test_io_popped, baseline + 1u);
    }
    test_sleep_ms(20); /* well past the 1 ms deadline */
    break_runtime_test_io_set_gates(0u, 0u);

    wait_result = break_runtime_io_wait_completion(req, 5000u, &msg);
    memset(&completion, 0, sizeof(completion));
    parse_result = parse_completion(msg, &completion);
    break_runtime_message_release(msg);
    break_runtime_io_request_release(req);
    shutdown_result = break_runtime_io_shutdown(2000u);
    vfs_destroy(vfs);

    ASSERT_EQ(wait_result, BREAK_RUNTIME_OK);
    ASSERT_EQ(parse_result, BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_TIMED_OUT);
    ASSERT_EQ(completion.error, BREAK_RUNTIME_TIMEOUT);
    ASSERT_EQ(completion.byte_size, 0u);
    ASSERT_EQ(shutdown_result, BREAK_RUNTIME_OK);
}

/* Writes a sparse file of `size` bytes whose last byte is 0x5A. */
static bool io_write_sized_file(const char *path, u64 size)
{
    FILE *fp = fopen(path, "wb");
    bool ok;
    if (!fp) {
        return false;
    }
    ok = fseek(fp, (long)(size - 1u), SEEK_SET) == 0 && fputc(0x5A, fp) == 0x5A;
    return fclose(fp) == 0 && ok;
}

/* The read limit includes the 32-byte completion header: a file of exactly
 * BREAK_RUNTIME_IO_MAX_READ_BYTES completes, one byte more (and a file of the
 * full 16 MiB blob budget, whose completion could not fit one message) is a
 * FAILED/OVERLOAD completion, never a misleading FAILED/OOM. */
TEST(io_read_limit_accounts_for_completion_header)
{
    static const u64 sizes[3] = {
        BREAK_RUNTIME_IO_MAX_READ_BYTES,
        BREAK_RUNTIME_IO_MAX_READ_BYTES + 1u,
        (u64)BREAK_RUNTIME_IO_MAX_FILE_BYTES,
    };
    struct {
        bool written;
        bool removed;
        bool bytes_ok;
        BreakRuntimeError wait;
        BreakRuntimeError parse;
        u32 state;
        u32 error;
        u64 byte_size;
    } results[3];
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoStats stats;
    BreakRuntimeError stats_result;
    BreakRuntimeError shutdown_result;
    u32 i;

    ASSERT_NOT_NULL(vfs);
    /* With the default budgets the header is what binds the limit. */
    ASSERT_EQ(sizes[0], (u64)BREAK_RUNTIME_MAX_MESSAGE_PAYLOAD -
                            (u64)BREAK_RUNTIME_IO_COMPLETION_HEADER_BYTES);
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    /* Every outcome is recorded first and asserted after shutdown, so a
     * failure cannot leak the lifecycle into later tests. */
    memset(results, 0, sizeof(results));
    for (i = 0; i < 3u; i++) {
        char file_path[640];
        BreakRuntimeIoRequest *req = NULL;
        BreakRuntimeOwnedMessage *msg = NULL;
        BreakRuntimeIoCompletion completion;

        results[i].wait = BREAK_RUNTIME_INVALID;
        results[i].parse = BREAK_RUNTIME_INVALID;
        snprintf(file_path, sizeof(file_path), "%s/limit.bin", g_io_dir);
        results[i].written = io_write_sized_file(file_path, sizes[i]);
        if (results[i].written &&
            break_runtime_io_submit(&req, "limit.bin", 0u, 0u) ==
                BREAK_RUNTIME_OK) {
            results[i].wait =
                break_runtime_io_wait_completion(req, 10000u, &msg);
            memset(&completion, 0, sizeof(completion));
            results[i].parse = parse_completion(msg, &completion);
            if (results[i].parse == BREAK_RUNTIME_OK) {
                const u8 *bytes = (const u8 *)completion.bytes;
                results[i].state = completion.state;
                results[i].error = completion.error;
                results[i].byte_size = completion.byte_size;
                results[i].bytes_ok =
                    completion.byte_size == sizes[i] && bytes != NULL &&
                    bytes[0] == (u8)0 && bytes[sizes[i] - 1u] == (u8)0x5A;
            }
        }
        break_runtime_message_release(msg);
        break_runtime_io_request_release(req);
        results[i].removed = remove(file_path) == 0;
    }
    stats_result = break_runtime_io_stats(&stats);
    shutdown_result = break_runtime_io_shutdown(2000u);
    vfs_destroy(vfs);

    for (i = 0; i < 3u; i++) {
        ASSERT_TRUE(results[i].written);
        ASSERT_TRUE(results[i].removed);
        ASSERT_EQ(results[i].wait, BREAK_RUNTIME_OK);
        ASSERT_EQ(results[i].parse, BREAK_RUNTIME_OK);
        if (i == 0u) {
            ASSERT_EQ(results[i].state, BREAK_RUNTIME_IO_COMPLETED);
            ASSERT_EQ(results[i].error, BREAK_RUNTIME_OK);
            ASSERT_TRUE(results[i].bytes_ok);
        } else {
            ASSERT_EQ(results[i].state, BREAK_RUNTIME_IO_FAILED);
            ASSERT_EQ(results[i].error, BREAK_RUNTIME_OVERLOAD);
            ASSERT_EQ(results[i].byte_size, 0u);
        }
    }
    ASSERT_EQ(stats_result, BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.completed, 1u);
    ASSERT_EQ(stats.failed, 2u);
    ASSERT_EQ(stats.bytes_published, BREAK_RUNTIME_IO_MAX_READ_BYTES);
    ASSERT_EQ(shutdown_result, BREAK_RUNTIME_OK);
}

TEST(io_request_double_release_aborts)
{
#if !defined(_WIN32)
    int stage_pipe[2];
    pid_t pid;
    ASSERT_EQ(pipe(stage_pipe), 0);
    pid = fork();
    if (pid == 0) {
        VFS *vfs = fixture_setup();
        BreakRuntimeIoConfig cfg;
        BreakRuntimeIoRequest *req = NULL;
        BreakRuntimeIoStats stats;
        BreakRuntimeError init_result = BREAK_RUNTIME_INVALID;
        BreakRuntimeError submit_result = BREAK_RUNTIME_INVALID;
        BreakRuntimeError cancel_result = BREAK_RUNTIME_INVALID;
        BreakRuntimeError shutdown_result = BREAK_RUNTIME_INVALID;
        BreakRuntimeError stats_result = BREAK_RUNTIME_INVALID;
        ssize_t stage_write;
        unsigned char stage = (unsigned char)'R';
        if (close(stage_pipe[0]) != 0) {
            _exit(3);
        }
        if (!vfs) {
            _exit(2); /* fixture failure: not the path under test */
        }
        memset(&cfg, 0, sizeof(cfg));
        memset(&stats, 0, sizeof(stats));
        cfg.vfs = vfs;
        cfg.worker_count = 1u;
        cfg.request_capacity = 4u;
        /* Workers start inside init; park them before they can claim. */
        break_runtime_test_io_set_gates(1u, 0u);
        init_result = break_runtime_io_init(&cfg);
        if (init_result == BREAK_RUNTIME_OK) {
            submit_result =
                break_runtime_io_submit(&req, "payload.bin", 0u, 0u);
        }
        if (submit_result == BREAK_RUNTIME_OK) {
            cancel_result = break_runtime_io_cancel(req);
            if (cancel_result == BREAK_RUNTIME_OK) {
                break_runtime_test_io_set_gates(0u, 0u);
            }
        }
        if (init_result == BREAK_RUNTIME_OK) {
            shutdown_result = break_runtime_io_shutdown(2000u);
            stats_result = break_runtime_io_stats(&stats);
        }
        fprintf(stderr,
                "    SETUP init=%d submit=%d cancel=%d shutdown=%d "
                "stats=%d completed=%llu cancelled=%llu\n",
                init_result, submit_result, cancel_result, shutdown_result,
                stats_result, (unsigned long long)stats.completed,
                (unsigned long long)stats.cancelled);
        if (init_result != BREAK_RUNTIME_OK ||
            submit_result != BREAK_RUNTIME_OK ||
            cancel_result != BREAK_RUNTIME_OK ||
            shutdown_result != BREAK_RUNTIME_OK ||
            stats_result != BREAK_RUNTIME_OK) {
            _exit(2); /* setup failed: not the path under test */
        }
        break_runtime_io_request_release(req);
        do {
            stage_write = write(stage_pipe[1], &stage, 1u);
        } while (stage_write < 0 && errno == EINTR);
        if (stage_write != (ssize_t)1) {
            close(stage_pipe[1]);
            _exit(3);
        }
        if (close(stage_pipe[1]) != 0) {
            _exit(3);
        }
        break_runtime_io_request_release(req); /* violation: must abort */
        _exit(0); /* reached only if double release was NOT rejected */
    }
    if (pid < 0) {
        close(stage_pipe[0]);
        close(stage_pipe[1]);
    }
    ASSERT_TRUE(pid > 0);
    {
        int status = 0;
        int close_write_result = close(stage_pipe[1]);
        int close_read_result;
        int wait_result;
        ssize_t stage_read;
        unsigned char stage = 0u;
        stage_read = test_read_deadline(stage_pipe[0], &stage, 1u, 30000u);
        close_read_result = close(stage_pipe[0]);
        wait_result = test_waitpid_deadline(pid, &status,
                                            stage_read == (ssize_t)-2 ? 0u
                                                                      : 30000u);
        ASSERT_EQ(close_write_result, 0);
        ASSERT_EQ(close_read_result, 0);
        ASSERT_EQ(wait_result, pid);
        fixture_remove_for_pid((long)pid);
        printf("    CHILD stage_read=%zd stage=0x%02x (expected 1/0x52)\n",
               stage_read, (unsigned int)stage);
        if (WIFSIGNALED(status)) {
            printf("    CHILD signal=%d (expected SIGABRT=%d)\n",
                   WTERMSIG(status), SIGABRT);
        }
        if (WIFEXITED(status)) {
            /* 2 = setup failed; 3 = stage channel failed; 0 = no abort. */
            printf("    FAIL-DETAIL: child exited %d (%s)\n", WEXITSTATUS(status),
                   WEXITSTATUS(status) == 0 ? "double release not rejected"
                                            : "setup/stage failed before the test path");
        }
        ASSERT_EQ(stage_read, (ssize_t)1);
        ASSERT_EQ(stage, (unsigned char)'R');
        ASSERT_TRUE(WIFSIGNALED(status));
        if (WIFSIGNALED(status)) {
            ASSERT_EQ(WTERMSIG(status), SIGABRT);
        }
    }
#endif
}

TEST(io_facade_alloc_failure_injection)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;

    ASSERT_NOT_NULL(vfs);
    /* Park the worker before it can claim: the request must stay QUEUED so the
     * cancel below cannot race a read that has already completed (cancel then
     * correctly answers REJECTED). */
    break_runtime_test_io_set_gates(1u, 0u);

    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;

    break_runtime_test_set_alloc_budget(0u);
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OOM);
    break_runtime_test_set_alloc_budget(BREAK_RUNTIME_TEST_ALLOC_DISABLED);

    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    /* Submit OOM: out_request stays NULL, nothing is retained. */
    break_runtime_test_set_alloc_budget(0u);
    ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_OOM);
    ASSERT_EQ(req, NULL);
    break_runtime_test_set_alloc_budget(BREAK_RUNTIME_TEST_ALLOC_DISABLED);

    /* The facade is fully functional after the injected failure. */
    ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(req);
    ASSERT_EQ(break_runtime_io_cancel(req), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_poll_completion(req, &msg), BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(msg);
    break_runtime_message_release(msg);
    break_runtime_io_request_release(req);

    break_runtime_test_io_set_gates(0u, 0u);
    ASSERT_EQ(break_runtime_io_shutdown(2000u), BREAK_RUNTIME_OK);
    vfs_destroy(vfs);
}

/* Every published IO completion also sends a small notice on the bus
 * (request id, state, error, byte count; no file bytes), so an owner can
 * learn of finished reads from one queue without polling each request. */
typedef struct {
    BreakRuntimeBus *bus;
    BreakRuntimeQueue *queue;
    u32 sub;
} IoBusFixture;

static bool io_bus_open(IoBusFixture *f, u32 capacity)
{
    BreakRuntimeQueueConfig qc = {capacity, 0u};
    const u16 kind = BREAK_RUNTIME_IO_NOTICE_KIND;
    memset(f, 0, sizeof(*f));
    return break_runtime_bus_create(&f->bus) == BREAK_RUNTIME_OK &&
           break_runtime_queue_create(&qc, &f->queue) == BREAK_RUNTIME_OK &&
           break_runtime_io_attach_bus(f->bus) == BREAK_RUNTIME_OK &&
           break_runtime_bus_subscribe(f->bus, "io.owner", f->queue, &kind, 1u, &f->sub) ==
               BREAK_RUNTIME_OK;
}

static void io_bus_close(IoBusFixture *f)
{
    (void)break_runtime_io_attach_bus(NULL);
    if (f->sub) (void)break_runtime_bus_unsubscribe(f->bus, f->sub);
    break_runtime_queue_destroy(f->queue);
    break_runtime_bus_destroy(f->bus);
}

static bool io_next_notice(IoBusFixture *f, BreakRuntimeIoNotice *out)
{
    BreakRuntimeOwnedMessage *m = NULL;
    bool ok;
    if (break_runtime_queue_poll(f->queue, &m) != BREAK_RUNTIME_OK || m == NULL) return false;
    ok = break_runtime_io_notice_view(m, out) == BREAK_RUNTIME_OK;
    break_runtime_message_release(m);
    return ok;
}

/* A worker wakes the waiter before it publishes the notice, so a test that
 * just returned from wait_completion may run ahead of the last notice. Waits
 * up to 5 s for published + dropped to grow by `want`. */
static bool io_wait_notices(u64 base, u64 want)
{
    for (u32 i = 0; i < 5000u; i++) {
        BreakRuntimeIoStats st;
        if (break_runtime_io_stats(&st) == BREAK_RUNTIME_OK &&
            st.notices_published + st.notices_dropped - base >= want) {
            return true;
        }
        time_sleep_us(1000u);
    }
    return false;
}

TEST(io_completions_send_notices_on_the_bus)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *ok_req = NULL, *missing = NULL, *cancelled = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    BreakRuntimeIoNotice notice;
    IoBusFixture f;
    u64 ok_id, missing_id, cancelled_id;
    u32 seen = 0u, seen_ok = 0u, seen_failed = 0u, seen_cancelled = 0u;

    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(io_bus_open(&f, 16u));
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 8u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);
    BreakRuntimeIoStats st0;
    ASSERT_EQ(break_runtime_io_stats(&st0), BREAK_RUNTIME_OK);
    const u64 base = st0.notices_published + st0.notices_dropped;

    ASSERT_EQ(break_runtime_io_submit(&ok_req, "payload.bin", 0u, 0u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_submit(&missing, "no-such-file.bin", 0u, 0u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_wait_completion(ok_req, 5000u, &msg), BREAK_RUNTIME_OK);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    ok_id = completion.request_id;
    break_runtime_message_release(msg);
    ASSERT_EQ(break_runtime_io_wait_completion(missing, 5000u, &msg), BREAK_RUNTIME_OK);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    missing_id = completion.request_id;
    break_runtime_message_release(msg);

    /* a request cancelled before a worker claims it */
    break_runtime_test_io_set_gates(1u, 0u);
    ASSERT_EQ(break_runtime_io_submit(&cancelled, "payload.bin", 0u, 0u), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_cancel(cancelled), BREAK_RUNTIME_OK);
    break_runtime_test_io_set_gates(0u, 0u);
    ASSERT_EQ(break_runtime_io_poll_completion(cancelled, &msg), BREAK_RUNTIME_OK);
    ASSERT_NOT_NULL(msg);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    cancelled_id = completion.request_id;
    break_runtime_message_release(msg);

    ASSERT_TRUE(io_wait_notices(base, 3u));
    while (io_next_notice(&f, &notice)) {
        seen++;
        if (notice.request_id == ok_id) {
            ASSERT_EQ(notice.state, (u32)BREAK_RUNTIME_IO_COMPLETED);
            ASSERT_EQ(notice.error, (u32)BREAK_RUNTIME_OK);
            ASSERT_EQ(notice.byte_size, (u64)IO_TEST_FILE_BYTES);
            seen_ok++;
        } else if (notice.request_id == missing_id) {
            ASSERT_EQ(notice.state, (u32)BREAK_RUNTIME_IO_FAILED);
            ASSERT_NEQ(notice.error, (u32)BREAK_RUNTIME_OK);
            ASSERT_EQ(notice.byte_size, 0u);
            seen_failed++;
        } else if (notice.request_id == cancelled_id) {
            ASSERT_EQ(notice.state, (u32)BREAK_RUNTIME_IO_CANCELLED);
            seen_cancelled++;
        }
    }
    ASSERT_EQ(seen, 3u);
    ASSERT_EQ(seen_ok + seen_failed + seen_cancelled, 3u);

    break_runtime_io_request_release(ok_req);
    break_runtime_io_request_release(missing);
    break_runtime_io_request_release(cancelled);
    ASSERT_EQ(break_runtime_io_shutdown(2000u), BREAK_RUNTIME_OK);
    io_bus_close(&f);
    vfs_destroy(vfs);
}

TEST(io_notices_are_dropped_not_waited_for_and_can_be_detached)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *reqs[6] = {0};
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoStats stats;
    BreakRuntimeIoNotice notice;
    IoBusFixture f;
    u32 got = 0u;

    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(io_bus_open(&f, 2u));
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 2u;
    cfg.request_capacity = 8u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);
    /* the notice counters are process-wide, like the facade itself */
    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    const u64 published0 = stats.notices_published, dropped0 = stats.notices_dropped;
    for (u32 i = 0; i < 6u; i++) {
        ASSERT_EQ(break_runtime_io_submit(&reqs[i], "payload.bin", 0u, 0u), BREAK_RUNTIME_OK);
        ASSERT_EQ(break_runtime_io_wait_completion(reqs[i], 5000u, &msg), BREAK_RUNTIME_OK);
        break_runtime_message_release(msg);
    }
    ASSERT_TRUE(io_wait_notices(published0 + dropped0, 6u));
    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.completed, 6u);
    ASSERT_EQ(stats.notices_published - published0, 2u);
    ASSERT_EQ(stats.notices_dropped - dropped0, 4u);
    while (io_next_notice(&f, &notice)) got++;
    ASSERT_EQ(got, 2u);

    /* detached: completions still arrive, no more notices */
    ASSERT_EQ(break_runtime_io_attach_bus(NULL), BREAK_RUNTIME_OK);
    {
        BreakRuntimeIoRequest *r = NULL;
        ASSERT_EQ(break_runtime_io_submit(&r, "payload.bin", 0u, 0u), BREAK_RUNTIME_OK);
        ASSERT_EQ(break_runtime_io_wait_completion(r, 5000u, &msg), BREAK_RUNTIME_OK);
        break_runtime_message_release(msg);
        break_runtime_io_request_release(r);
    }
    ASSERT_FALSE(io_next_notice(&f, &notice));
    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.notices_published + stats.notices_dropped - published0 - dropped0, 6u);

    for (u32 i = 0; i < 6u; i++) break_runtime_io_request_release(reqs[i]);
    ASSERT_EQ(break_runtime_io_shutdown(2000u), BREAK_RUNTIME_OK);
    io_bus_close(&f);
    vfs_destroy(vfs);
}

TEST(io_notice_view_is_strict)
{
    BreakRuntimeMessageView v;
    BreakRuntimeOwnedMessage *m = NULL;
    BreakRuntimeIoNotice n;
    u8 bytes[BREAK_RUNTIME_IO_NOTICE_SIZE];
    memset(bytes, 0, sizeof bytes);
    memset(&v, 0, sizeof v);
    v.kind = BREAK_RUNTIME_IO_NOTICE_KIND;
    v.version = 1u;
    v.data = bytes;
    v.size = sizeof bytes;
    ASSERT_EQ(break_runtime_message_copy(&v, &m), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_notice_view(m, &n), BREAK_RUNTIME_OK);
    break_runtime_message_release(m);
    v.size = sizeof bytes - 1u;
    ASSERT_EQ(break_runtime_message_copy(&v, &m), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_notice_view(m, &n), BREAK_RUNTIME_INVALID);
    break_runtime_message_release(m);
    v.size = sizeof bytes;
    v.kind = BREAK_RUNTIME_IO_COMPLETION_KIND;
    ASSERT_EQ(break_runtime_message_copy(&v, &m), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_notice_view(m, &n), BREAK_RUNTIME_INVALID);
    break_runtime_message_release(m);
    ASSERT_EQ(break_runtime_io_notice_view(NULL, &n), BREAK_RUNTIME_INVALID);
}

/* A request still queued when shutdown begins is finalized as CANCELLED by
 * the shutdown drain; that path sends a notice too. The pop gate stays
 * closed until the drain has run (shutdown runs on a helper thread and the
 * drain precedes the worker stop), so the worker can never claim it. */
static _Atomic u32 g_io_shutdown_result;

static PLATFORM_THREAD_RET io_shutdown_main(PLATFORM_THREAD_ARG arg)
{
    (void)arg;
    atomic_store(&g_io_shutdown_result, (u32)break_runtime_io_shutdown(5000u));
    return PLATFORM_THREAD_RETURN;
}

TEST(io_shutdown_drain_sends_cancelled_notices)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeIoRequest *req = NULL;
    BreakRuntimeOwnedMessage *msg = NULL;
    BreakRuntimeIoCompletion completion;
    BreakRuntimeIoNotice notice;
    IoBusFixture f;
    PlatformThread shutdown_thread;
    u32 got = 0u;

    ASSERT_NOT_NULL(vfs);
    ASSERT_TRUE(io_bus_open(&f, 8u));
    break_runtime_test_io_set_gates(1u, 0u); /* workers never claim */
    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u, 0u), BREAK_RUNTIME_OK);
    test_sleep_ms(20);
    ASSERT_FALSE(io_next_notice(&f, &notice));
    atomic_store(&g_io_shutdown_result, 0xffffffffu);
    ASSERT_TRUE(platform_thread_create(&shutdown_thread, io_shutdown_main, NULL));
    for (u32 i = 0; i < 5000u && msg == NULL; i++) {
        ASSERT_EQ(break_runtime_io_poll_completion(req, &msg), BREAK_RUNTIME_OK);
        if (msg == NULL) test_sleep_ms(1);
    }
    ASSERT_NOT_NULL(msg);
    break_runtime_test_io_set_gates(0u, 0u); /* let the worker exit */
    platform_thread_join(shutdown_thread);
    ASSERT_EQ(atomic_load(&g_io_shutdown_result), (u32)BREAK_RUNTIME_OK);
    ASSERT_EQ(parse_completion(msg, &completion), BREAK_RUNTIME_OK);
    ASSERT_EQ(completion.state, BREAK_RUNTIME_IO_CANCELLED);
    break_runtime_message_release(msg);
    while (io_next_notice(&f, &notice)) {
        if (notice.request_id == completion.request_id) {
            ASSERT_EQ(notice.state, (u32)BREAK_RUNTIME_IO_CANCELLED);
            got++;
        }
    }
    ASSERT_EQ(got, 1u);
    break_runtime_io_request_release(req);
    io_bus_close(&f);
    vfs_destroy(vfs);
}

static u64 io_metric_of(BreakRuntimeMetrics *m, const char *name)
{
    BreakRuntimeMetricSample out[32];
    u32 n = 0u, i;
    if (break_runtime_metrics_snapshot(m, out, 32u, &n) != BREAK_RUNTIME_OK) return UINT64_MAX;
    for (i = 0u; i < n; i++)
        if (strcmp(out[i].name, name) == 0) return out[i].value;
    return UINT64_MAX;
}

TEST(io_export_metrics_mirrors_counters_as_idempotent_gauges)
{
    VFS *vfs = fixture_setup();
    BreakRuntimeIoConfig cfg;
    BreakRuntimeMetrics *m = NULL;
    BreakRuntimeMetricSample out[32];
    BreakRuntimeIoStats stats;
    ASSERT_NOT_NULL(vfs);

    ASSERT_EQ(break_runtime_metrics_create(NULL, &m), BREAK_RUNTIME_OK);

    memset(&cfg, 0, sizeof(cfg));
    cfg.vfs = vfs;
    cfg.worker_count = 1u;
    cfg.request_capacity = 4u;
    ASSERT_EQ(break_runtime_io_init(&cfg), BREAK_RUNTIME_OK);

    /* One real completed read so submitted/completed/bytes_published are
     * nonzero and the idempotency value check can bite a counter+add mutant. */
    {
        BreakRuntimeIoRequest *req = NULL;
        BreakRuntimeOwnedMessage *msg = NULL;
        ASSERT_EQ(break_runtime_io_submit(&req, "payload.bin", 0u, 0u), BREAK_RUNTIME_OK);
        ASSERT_EQ(break_runtime_io_wait_completion(req, 5000u, &msg), BREAK_RUNTIME_OK);
        break_runtime_io_request_release(req);
        break_runtime_message_release(msg);
    }
    ASSERT_EQ(break_runtime_io_stats(&stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.submitted, 1u);
    ASSERT_EQ(stats.completed, 1u);

    ASSERT_EQ(break_runtime_io_export_metrics(NULL, "io"), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_runtime_io_export_metrics(m, NULL), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_runtime_io_export_metrics(m, ""), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(break_runtime_io_export_metrics(m, "io"), BREAK_RUNTIME_OK);
    ASSERT_EQ(io_metric_of(m, "io.submitted"), stats.submitted);
    ASSERT_EQ(io_metric_of(m, "io.completed"), stats.completed);
    ASSERT_EQ(io_metric_of(m, "io.overload_rejects"), stats.overload_rejects);
    ASSERT_EQ(io_metric_of(m, "io.bytes_published"), stats.bytes_published);
    ASSERT_EQ(io_metric_of(m, "io.active"), (u64)stats.active);
    ASSERT_EQ(io_metric_of(m, "io.high_water"), (u64)stats.high_water);
    {
        u32 n = 0u;
        ASSERT_EQ(break_runtime_metrics_snapshot(m, out, 32u, &n), BREAK_RUNTIME_OK);
        ASSERT_EQ(n, 13u);
        /* idempotent re-export */
        ASSERT_EQ(break_runtime_io_export_metrics(m, "io"), BREAK_RUNTIME_OK);
        ASSERT_EQ(break_runtime_metrics_snapshot(m, out, 32u, &n), BREAK_RUNTIME_OK);
        ASSERT_EQ(n, 13u);
        ASSERT_EQ(io_metric_of(m, "io.submitted"), stats.submitted);
    }
    {
        char longp[48];
        memset(longp, 'p', sizeof longp);
        longp[sizeof longp - 1u] = '\0';
        ASSERT_EQ(break_runtime_io_export_metrics(m, longp), BREAK_RUNTIME_INVALID);
    }

    ASSERT_EQ(break_runtime_io_shutdown(1000u), BREAK_RUNTIME_OK);
    break_runtime_metrics_destroy(m);
    vfs_destroy(vfs);
}

TEST_MAIN_BEGIN()
    RUN_TEST(thread_create_validation_and_oom);
    RUN_TEST(thread_start_runs_and_owner_stops);
    RUN_TEST(thread_self_exit_owner_completion);
    RUN_TEST(thread_stop_timeout_retains_live_ownership);
    RUN_TEST(io_submit_validation);
    RUN_TEST(io_export_metrics_mirrors_counters_as_idempotent_gauges);
    RUN_TEST(io_read_completion_owned_bytes);
    RUN_TEST(io_missing_file_failed_completion);
    RUN_TEST(io_empty_file_completion);
    RUN_TEST(io_deadline_timeout_completion);
    RUN_TEST(io_cancel_before_start);
    RUN_TEST(io_stale_generation_dropped);
    RUN_TEST(io_queue_overload_never_waits);
    RUN_TEST(io_release_queued_at_full_ring_keeps_integrity);
    RUN_TEST(io_cancel_completion_oom_keeps_completion_promise);
    RUN_TEST(io_completion_wait_deadline_and_shutdown_interruption);
    RUN_TEST(io_wait_deadline_not_extended_by_other_completions);
    RUN_TEST(io_utc_deadline_expires_on_gated_request);
    RUN_TEST(io_read_limit_accounts_for_completion_header);
    RUN_TEST(io_request_double_release_aborts);
    RUN_TEST(io_facade_alloc_failure_injection);
    RUN_TEST(io_completions_send_notices_on_the_bus);
    RUN_TEST(io_notices_are_dropped_not_waited_for_and_can_be_detached);
    RUN_TEST(io_notice_view_is_strict);
    RUN_TEST(io_shutdown_drain_sends_cancelled_notices);
    fixture_remove_for_pid((long)TEST_GETPID());
TEST_MAIN_END()
