/* ==========================================================================
 *  test_task.c — Unit tests for the task system (work-stealing thread pool).
 *
 *  NOTE: TaskSystem uses a global pointer (g_task_system), so we create
 *  ONE system at the start and reuse it for all tests.
 * ========================================================================== */

#include "test_framework.h"
#include <task/task.h>
#include <stdatomic.h>

static TaskSystem *g_ts;

/* ---- Shared test helpers ---- */

static _Atomic i32 g_counter;

static void increment_fn(void *ctx)
{
    (void)ctx;
    atomic_fetch_add(&g_counter, 1);
}

static void add_value_fn(void *ctx)
{
    i32 val = *(i32 *)ctx;
    atomic_fetch_add(&g_counter, val);
}

static void set_counter_fn(void *ctx)
{
    i32 val = *(i32 *)ctx;
    atomic_store(&g_counter, val);
}

/* ----------------------------------------------------------------------- */

TEST(single_task)
{
    atomic_store(&g_counter, 0);
    task_submit(g_ts, increment_fn, NULL);
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&g_counter), 1);
}

TEST(many_tasks)
{
    atomic_store(&g_counter, 0);
    const i32 N = 100;
    for (i32 i = 0; i < N; i++) {
        task_submit(g_ts, increment_fn, NULL);
    }
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&g_counter), N);
}

TEST(tasks_with_context)
{
    atomic_store(&g_counter, 0);
    i32 values[10];
    for (i32 i = 0; i < 10; i++) values[i] = i + 1;
    void *ctxs[10];
    for (i32 i = 0; i < 10; i++) ctxs[i] = &values[i];
    task_submit_n(g_ts, add_value_fn, ctxs, 10);
    task_wait(g_ts);
    /* sum of 1..10 = 55 */
    ASSERT_EQ(atomic_load(&g_counter), 55);
}

TEST(handle_based_submit)
{
    atomic_store(&g_counter, 0);
    TaskHandle h = task_submit_ex(g_ts, increment_fn, NULL, TASK_PRIORITY_HIGH);
    ASSERT_NEQ(h, TASK_HANDLE_INVALID);
    task_wait_handle(g_ts, h);
    ASSERT_EQ(atomic_load(&g_counter), 1);
}

TEST(priority_levels)
{
    atomic_store(&g_counter, 0);
    task_submit_ex(g_ts, increment_fn, NULL, TASK_PRIORITY_LOW);
    task_submit_ex(g_ts, increment_fn, NULL, TASK_PRIORITY_NORMAL);
    task_submit_ex(g_ts, increment_fn, NULL, TASK_PRIORITY_HIGH);
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&g_counter), 3);
}

TEST(worker_count_query)
{
    ASSERT_EQ(task_worker_count(g_ts), 2u);
}

TEST(submit_dep_waits_for_parent)
{
    i32 final_value = 100;
    atomic_store(&g_counter, 0);
    TaskHandle parent = task_submit_ex(g_ts, increment_fn, NULL, TASK_PRIORITY_NORMAL);
    TaskHandle deps[] = { parent };
    TaskHandle child = task_submit_dep(g_ts, set_counter_fn, &final_value, deps, 1);
    ASSERT_NEQ(child, TASK_HANDLE_INVALID);
    task_wait_handle(g_ts, child);
    ASSERT_EQ(atomic_load(&g_counter), 100);
}

TEST(submit_dep_runs_when_dep_already_done)
{
    i32 final_value = 200;
    atomic_store(&g_counter, 0);
    TaskHandle parent = task_submit_ex(g_ts, increment_fn, NULL, TASK_PRIORITY_NORMAL);
    task_wait_handle(g_ts, parent);
    ASSERT_EQ(atomic_load(&g_counter), 1);
    TaskHandle deps[] = { parent };
    TaskHandle child = task_submit_dep(g_ts, set_counter_fn, &final_value, deps, 1);
    ASSERT_NEQ(child, TASK_HANDLE_INVALID);
    task_wait_handle(g_ts, child);
    ASSERT_EQ(atomic_load(&g_counter), 200);
}

TEST(submit_dep_waits_for_two_parents)
{
    i32 final_value = 300;
    atomic_store(&g_counter, 0);
    TaskHandle a = task_submit_ex(g_ts, increment_fn, NULL, TASK_PRIORITY_NORMAL);
    TaskHandle b = task_submit_ex(g_ts, increment_fn, NULL, TASK_PRIORITY_NORMAL);
    TaskHandle deps[] = { a, b };
    TaskHandle child = task_submit_dep(g_ts, set_counter_fn, &final_value, deps, 2);
    ASSERT_NEQ(child, TASK_HANDLE_INVALID);
    task_wait_handle(g_ts, child);
    ASSERT_EQ(atomic_load(&g_counter), 300);
}

TEST(submit_dep_null_deps_rejected)
{
    /* R420: deps == NULL with dep_count > 0 dereferenced NULL — the
     * submission must fail with TASK_HANDLE_INVALID, not segfault. */
    atomic_store(&g_counter, 0);
    TaskHandle h = task_submit_dep(g_ts, increment_fn, NULL, NULL, 1);
    ASSERT_EQ(h, TASK_HANDLE_INVALID);
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&g_counter), 0);  /* rejected task must not run */
}

TEST(submit_n_null_ctxs_ignored)
{
    /* R420: ctxs == NULL with count > 0 dereferenced NULL — must be a no-op. */
    atomic_store(&g_counter, 0);
    task_submit_n(g_ts, increment_fn, NULL, 3);
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&g_counter), 0);
}

TEST(submit_null_fn_rejected)
{
    /* R424: a NULL fn would crash a worker in execute_task — every submit
     * path must reject it. */
    atomic_store(&g_counter, 0);
    void *ctxs[1] = { NULL };

    task_submit(g_ts, NULL, NULL);                          /* void path */
    task_submit_n(g_ts, NULL, ctxs, 1);                     /* batch path */

    TaskHandle h = task_submit_ex(g_ts, NULL, NULL, TASK_PRIORITY_NORMAL);
    ASSERT_EQ(h, TASK_HANDLE_INVALID);                      /* handle path */

    TaskHandle hd = task_submit_dep(g_ts, NULL, NULL, NULL, 0);
    ASSERT_EQ(hd, TASK_HANDLE_INVALID);                     /* dep path */

    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&g_counter), 0);  /* nothing may have run */
}

/* ----------------------------------------------------------------------- */
/* R414 regression tests.
 * NOTE: these must run LAST — pushing the shared g_ts past the 4096-entry
 * static task pool (heap fallback) is irreversible for its lifetime. */

TEST(out_of_range_priority_is_clamped)
{
    atomic_store(&g_counter, 0);
    /* R414: garbage priority must be clamped, not index queues[] OOB. */
    TaskHandle h = task_submit_ex(g_ts, increment_fn, NULL, (TaskPriority)99);
    ASSERT_NEQ(h, TASK_HANDLE_INVALID);
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&g_counter), 1);
}

TEST(beyond_pool_capacity_all_execute)
{
    atomic_store(&g_counter, 0);
    /* Push total submissions past the 4096-entry static pool so the tail
     * takes the R414 heap-fallback path. All must still execute exactly
     * once (ref_count 1 freed via task_release — no crash, no hang). */
    const i32 N = 4096 + 512;
    TaskHandle last = TASK_HANDLE_INVALID;
    for (i32 i = 0; i < N; i++) {
        last = task_submit_ex(g_ts, increment_fn, NULL, TASK_PRIORITY_NORMAL);
        ASSERT_NEQ(last, TASK_HANDLE_INVALID);
    }
    /* `last` is a heap-fallback handle (idx 0xFFFFFFFF): it cannot be
     * resolved through the pool, so task_wait_handle waits for ALL submitted
     * tasks — the wait must be REAL (a bare return would let a caller free
     * ctx under a still-running task). The counter must already be complete
     * before the separate task_wait below. */
    task_wait_handle(g_ts, last);
    ASSERT_EQ(atomic_load(&g_counter), N);
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&g_counter), N);
}

TEST(submit_dep_on_heap_handle_fails)
{
    /* Pool is exhausted by now, so this parent is a heap-fallback task. */
    TaskHandle parent = task_submit_ex(g_ts, increment_fn, NULL, TASK_PRIORITY_NORMAL);
    ASSERT_NEQ(parent, TASK_HANDLE_INVALID);
    TaskHandle deps[] = { parent };
    /* R414: depending on an unresolvable heap handle must fail loudly, not
     * silently drop the dependency. */
    TaskHandle child = task_submit_dep(g_ts, increment_fn, NULL, deps, 1);
    ASSERT_EQ(child, TASK_HANDLE_INVALID);
    task_wait(g_ts);
}

/* Repo-review wave: task_wait's "all done" condition includes the caller's
 * own running task, so a worker calling it could never observe completion —
 * self-deadlock. The entry guard logs and returns immediately instead. */
static _Atomic i32 g_worker_wait_returned;
static _Atomic i32 g_worker_wait_caller;

static void worker_wait_fn(void *ctx)
{
    (void)ctx;
    i32 id = task_worker_id(g_ts); /* -1 when the main thread drains inline */
    if (id >= 0) {
        task_wait(g_ts); /* guarded: logs and returns at once (else hang) */
    }
    atomic_store(&g_worker_wait_caller, id);
    atomic_fetch_add(&g_worker_wait_returned, 1);
}

TEST(task_wait_from_worker_returns_immediately)
{
    atomic_store(&g_worker_wait_returned, 0);
    atomic_store(&g_worker_wait_caller, -2);
    task_submit(g_ts, worker_wait_fn, NULL);
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&g_worker_wait_returned), 1);
    /* Whether the task executed on a worker (guard exercised, id >= 0) or was
     * drained inline on the main thread (id == -1, guard not reachable — a
     * nested main-thread wait would itself be a contract violation), the
     * system must stay healthy; the next task must run normally. */
    atomic_store(&g_counter, 0);
    task_submit(g_ts, increment_fn, NULL);
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&g_counter), 1);
}

/* ---- Cancellation ---- */

typedef struct {
    _Atomic i32 *ran;
    _Atomic i32 *started;
    _Atomic i32 *release;
} CancelProbe;

static void cancel_probe_fn(void *ctx)
{
    CancelProbe *p = (CancelProbe *)ctx;
    atomic_fetch_add(p->ran, 1);
}

/* A token cancelled before the task starts skips fn, but the task still
 * completes: task_wait and task_wait_handle return and the skip is counted. */
TEST(cancelled_before_start_skips_fn)
{
    TaskCancelToken token;
    task_cancel_token_init(&token);
    _Atomic i32 ran = 0;
    CancelProbe p = {&ran, NULL, NULL};
    task_cancel(&token);
    ASSERT_TRUE(task_cancel_requested(&token));
    u64 before = task_cancelled_count(g_ts);
    TaskHandle h = task_submit_cancellable(g_ts, cancel_probe_fn, &p, TASK_PRIORITY_NORMAL,
                                           &token, NULL, 0);
    ASSERT_NEQ(h, TASK_HANDLE_INVALID);
    task_wait_handle(g_ts, h);
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&ran), 0);
    ASSERT_EQ(task_cancelled_count(g_ts), before + 1u);
}

TEST(uncancelled_token_runs_fn)
{
    TaskCancelToken token;
    task_cancel_token_init(&token);
    _Atomic i32 ran = 0;
    CancelProbe p = {&ran, NULL, NULL};
    u64 before = task_cancelled_count(g_ts);
    TaskHandle h = task_submit_cancellable(g_ts, cancel_probe_fn, &p, TASK_PRIORITY_NORMAL,
                                           &token, NULL, 0);
    ASSERT_NEQ(h, TASK_HANDLE_INVALID);
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&ran), 1);
    ASSERT_EQ(task_cancelled_count(g_ts), before);
    ASSERT_FALSE(task_cancel_requested(&token));
    /* NULL token behaves like task_submit_dep */
    h = task_submit_cancellable(g_ts, cancel_probe_fn, &p, TASK_PRIORITY_NORMAL, NULL, NULL, 0);
    ASSERT_NEQ(h, TASK_HANDLE_INVALID);
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&ran), 2);
    ASSERT_FALSE(task_cancel_requested(NULL));
}

static void gate_fn(void *ctx)
{
    CancelProbe *p = (CancelProbe *)ctx;
    atomic_store(p->started, 1);
    while (!atomic_load(p->release)) platform_thread_yield();
}

/* Cancelling while the parent runs skips the waiting children, which still
 * complete in dependency order, so a grandchild on another token runs. */
TEST(cancel_skips_pending_children_and_keeps_the_graph_moving)
{
    TaskCancelToken token;
    TaskCancelToken other;
    task_cancel_token_init(&token);
    task_cancel_token_init(&other);
    _Atomic i32 ran = 0;
    _Atomic i32 started = 0;
    _Atomic i32 release = 0;
    CancelProbe gate = {&ran, &started, &release};
    CancelProbe child = {&ran, NULL, NULL};
    CancelProbe grandchild = {&ran, NULL, NULL};
    TaskHandle parent = task_submit_ex(g_ts, gate_fn, &gate, TASK_PRIORITY_NORMAL);
    ASSERT_NEQ(parent, TASK_HANDLE_INVALID);
    TaskHandle c1 = task_submit_cancellable(g_ts, cancel_probe_fn, &child, TASK_PRIORITY_NORMAL,
                                            &token, &parent, 1);
    TaskHandle c2 = task_submit_cancellable(g_ts, cancel_probe_fn, &child, TASK_PRIORITY_HIGH,
                                            &token, &parent, 1);
    ASSERT_NEQ(c1, TASK_HANDLE_INVALID);
    ASSERT_NEQ(c2, TASK_HANDLE_INVALID);
    TaskHandle both[] = {c1, c2};
    TaskHandle g = task_submit_cancellable(g_ts, cancel_probe_fn, &grandchild,
                                           TASK_PRIORITY_NORMAL, &other, both, 2);
    ASSERT_NEQ(g, TASK_HANDLE_INVALID);
    u64 before = task_cancelled_count(g_ts);
    for (i32 spin = 0; spin < 1000000 && !atomic_load(&started); spin++) platform_thread_yield();
    i32 seen_start = atomic_load(&started);
    task_cancel(&token);
    atomic_store(&release, 1);
    task_wait_handle(g_ts, g);
    task_wait(g_ts);
    ASSERT_EQ(seen_start, 1);
    ASSERT_EQ(atomic_load(&ran), 1);
    ASSERT_EQ(task_cancelled_count(g_ts), before + 2u);
}

typedef struct {
    TaskCancelToken *token;
    _Atomic i32 *started;
    _Atomic i32 *iterations;
} CooperativeProbe;

static void cooperative_fn(void *ctx)
{
    CooperativeProbe *p = (CooperativeProbe *)ctx;
    atomic_store(p->started, 1);
    do {
        atomic_fetch_add(p->iterations, 1);
        platform_thread_yield();
    } while (!task_cancel_requested(p->token));
}

/* A running task observes cancellation through the token and stops. */
TEST(running_task_observes_cancellation)
{
    TaskCancelToken token;
    task_cancel_token_init(&token);
    _Atomic i32 started = 0;
    _Atomic i32 iterations = 0;
    CooperativeProbe p = {&token, &started, &iterations};
    TaskHandle h = task_submit_cancellable(g_ts, cooperative_fn, &p, TASK_PRIORITY_NORMAL,
                                           &token, NULL, 0);
    ASSERT_NEQ(h, TASK_HANDLE_INVALID);
    for (i32 spin = 0; spin < 1000000 && !atomic_load(&started); spin++) platform_thread_yield();
    i32 seen_start = atomic_load(&started);
    /* cancel and wait before any assert, so a failure cannot leave the task
     * spinning on this frame's variables */
    task_cancel(&token);
    task_wait(g_ts);
    ASSERT_EQ(seen_start, 1);
    i32 after = atomic_load(&iterations);
    ASSERT_TRUE(after > 0);
    /* the loop has returned, so the count no longer moves */
    for (i32 i = 0; i < 1000; i++) platform_thread_yield();
    ASSERT_EQ(atomic_load(&iterations), after);
}

TEST(cancellable_rejects_bad_arguments)
{
    TaskCancelToken token;
    task_cancel_token_init(&token);
    ASSERT_EQ(task_submit_cancellable(g_ts, NULL, NULL, TASK_PRIORITY_NORMAL, &token, NULL, 0),
              TASK_HANDLE_INVALID);
    ASSERT_EQ(task_submit_cancellable(g_ts, increment_fn, NULL, TASK_PRIORITY_NORMAL, &token,
                                      NULL, 1),
              TASK_HANDLE_INVALID);
    task_cancel(NULL);
    task_cancel_token_init(NULL);
    task_wait(g_ts);
}

/* ---- Per-worker statistics ---- */

static void spin_fn(void *ctx) {
    (void)ctx;
    volatile u32 x = 0;
    for (u32 i = 0; i < 20000u; i++) x = x + i;
    (void)x;
    atomic_fetch_add(&g_counter, 1);
}

/* Worker counters account for every task that ran on a worker: executed
 * sums to the tasks run there, stolen is a subset of executed, and the
 * calling thread's inline drains are reported separately. Out-of-range ids
 * and NULL arguments are rejected. */
TEST(worker_stats_account_for_every_task) {
    TaskWorkerStats before[8];
    u32 workers = task_worker_count(g_ts);
    ASSERT_TRUE(workers >= 1u && workers <= 8u);
    for (u32 w = 0; w < workers; w++) ASSERT_TRUE(task_worker_stats(g_ts, w, &before[w]));
    u64 inline_before = task_inline_executed(g_ts);
    atomic_store(&g_counter, 0);
    for (i32 i = 0; i < 200; i++) task_submit(g_ts, spin_fn, NULL);
    /* wait on the counter instead of task_wait, which would drain the
     * global queue on this thread and leave the workers idle */
    for (i32 spin = 0; spin < 100000000 && atomic_load(&g_counter) < 200; spin++) platform_thread_yield();
    task_wait(g_ts);
    ASSERT_EQ(atomic_load(&g_counter), 200);
    u64 executed = 0, stolen = 0;
    for (u32 w = 0; w < workers; w++) {
        TaskWorkerStats now;
        ASSERT_TRUE(task_worker_stats(g_ts, w, &now));
        ASSERT_TRUE(now.executed >= before[w].executed);
        ASSERT_TRUE(now.stolen >= before[w].stolen);
        ASSERT_TRUE(now.stolen - before[w].stolen <= now.executed - before[w].executed);
        executed += now.executed - before[w].executed;
        stolen += now.stolen - before[w].stolen;
    }
    u64 inline_ran = task_inline_executed(g_ts) - inline_before;
    ASSERT_EQ(executed + inline_ran, 200u);
    /* with 200 tasks some reach a worker */
    ASSERT_TRUE(executed > 0u);
    TaskWorkerStats none;
    ASSERT_FALSE(task_worker_stats(g_ts, workers, &none));
    ASSERT_FALSE(task_worker_stats(g_ts, 0, NULL));
    ASSERT_FALSE(task_worker_stats(NULL, 0, &none));
    ASSERT_EQ(task_inline_executed(NULL), 0u);
    ASSERT_TRUE(stolen <= executed);
}

/* ----------------------------------------------------------------------- */

static _Atomic i32 g_blocked;
static _Atomic i32 g_release;
static void block_fn(void *ctx) {
    (void)ctx;
    atomic_fetch_add(&g_blocked, 1);
    while (!atomic_load(&g_release)) platform_thread_yield();
}

static void release_fn(void *ctx) {
    (void)ctx;
    atomic_store(&g_release, 1);
}

/* When every worker is busy, task_wait runs queued tasks on the calling
 * thread; those count as inline executions, not worker executions. */
TEST(inline_drains_are_counted_separately) {
    u32 workers = task_worker_count(g_ts);
    atomic_store(&g_blocked, 0);
    atomic_store(&g_release, 0);
    for (u32 w = 0; w < workers; w++) task_submit(g_ts, block_fn, NULL);
    for (i32 spin = 0; spin < 100000000 && atomic_load(&g_blocked) < (i32)workers; spin++)
        platform_thread_yield();
    i32 blocked = atomic_load(&g_blocked);
    u64 inline_before = task_inline_executed(g_ts);
    /* only this thread is free, so task_wait must run release_fn here */
    task_submit(g_ts, release_fn, NULL);
    task_wait(g_ts);
    u64 inline_ran = task_inline_executed(g_ts) - inline_before;
    atomic_store(&g_release, 1);
    task_wait(g_ts);
    ASSERT_EQ(blocked, (i32)workers);
    ASSERT_EQ(inline_ran, 1u);
}

/* ---- Wait / destroy ordering ---- */

static _Atomic i32 g_parent_started;
static _Atomic i32 g_parent_done;
static _Atomic i32 g_child_saw_parent;

static void slow_parent_fn(void *ctx) {
    (void)ctx;
    atomic_store(&g_parent_started, 1);
    for (i32 i = 0; i < 200000; i++) platform_thread_yield();
    atomic_store(&g_parent_done, 1);
}

static void reader_fn(void *ctx) {
    (void)ctx;
    atomic_store(&g_child_saw_parent, atomic_load(&g_parent_done) ? 1 : 2);
}

/* Destroying the system right after submitting a dependent must still run
 * the dependent after its parent, not release it early. Uses its own
 * system, so it runs after the shared one is destroyed. */
TEST(destroy_keeps_dependency_order) {
    TaskSystem *ts = task_system_create(2);
    ASSERT_NOT_NULL(ts);
    atomic_store(&g_parent_started, 0);
    atomic_store(&g_parent_done, 0);
    atomic_store(&g_child_saw_parent, 0);
    TaskHandle a = task_submit_ex(ts, slow_parent_fn, NULL, TASK_PRIORITY_NORMAL);
    TaskHandle b = task_submit_dep(ts, reader_fn, NULL, &a, 1);
    for (i32 spin = 0; spin < 100000000 && !atomic_load(&g_parent_started); spin++)
        platform_thread_yield();
    task_system_destroy(ts);
    ASSERT_NEQ(a, TASK_HANDLE_INVALID);
    ASSERT_NEQ(b, TASK_HANDLE_INVALID);
    ASSERT_EQ(atomic_load(&g_child_saw_parent), 1);
}

static _Atomic i32 g_chain_left;

static void chain_fn(void *ctx) {
    (void)ctx;
    if (atomic_fetch_sub(&g_chain_left, 1) > 1) task_submit(g_ts, chain_fn, NULL);
}

/* A chain where each task submits the next from inside its fn: at every
 * moment one task is pending, and each step adds a submission just before
 * it counts its own completion. task_wait must not return until the whole
 * chain has run. */
TEST(task_wait_covers_children_spawned_by_running_tasks) {
    i32 early = 0;
    for (i32 iter = 0; iter < 20; iter++) {
        atomic_store(&g_chain_left, 20000);
        task_submit(g_ts, chain_fn, NULL);
        task_wait(g_ts);
        if (atomic_load(&g_chain_left) > 0) early++;
        while (atomic_load(&g_chain_left) > 0) task_wait(g_ts);
    }
    ASSERT_EQ(early, 0);
}

TEST_MAIN_BEGIN()
    g_ts = task_system_create(2);
    if (!g_ts) {
        printf("FATAL: task_system_create failed\n");
        return 1;
    }

    RUN_TEST(single_task);
    RUN_TEST(many_tasks);
    RUN_TEST(tasks_with_context);
    RUN_TEST(handle_based_submit);
    RUN_TEST(priority_levels);
    RUN_TEST(worker_count_query);
    RUN_TEST(submit_dep_waits_for_parent);
    RUN_TEST(submit_dep_runs_when_dep_already_done);
    RUN_TEST(submit_dep_waits_for_two_parents);
    RUN_TEST(submit_dep_null_deps_rejected);
    RUN_TEST(submit_n_null_ctxs_ignored);
    RUN_TEST(submit_null_fn_rejected);
    RUN_TEST(cancelled_before_start_skips_fn);
    RUN_TEST(uncancelled_token_runs_fn);
    RUN_TEST(cancel_skips_pending_children_and_keeps_the_graph_moving);
    RUN_TEST(running_task_observes_cancellation);
    RUN_TEST(cancellable_rejects_bad_arguments);
    RUN_TEST(worker_stats_account_for_every_task);
    RUN_TEST(inline_drains_are_counted_separately);
    /* R414: these exhaust the shared task pool — keep them last. */
    RUN_TEST(out_of_range_priority_is_clamped);
    RUN_TEST(beyond_pool_capacity_all_execute);
    RUN_TEST(submit_dep_on_heap_handle_fails);
    RUN_TEST(task_wait_from_worker_returns_immediately);
    RUN_TEST(task_wait_covers_children_spawned_by_running_tasks);

    task_system_destroy(g_ts);
    g_ts = NULL;

    RUN_TEST(destroy_keeps_dependency_order);

    printf("\n=== Results: %d passed, %d failed, %d total ===\n",
           g_test_pass, g_test_fail, g_test_count);
    return g_test_fail > 0 ? 1 : 0;
}
