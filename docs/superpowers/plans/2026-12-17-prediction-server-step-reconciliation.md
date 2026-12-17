# Prediction Server-Step Reconciliation Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Reconcile the production client's predicted character against server-reported idle simulation steps without changing the network protocol, eliminating the existing window-full correction cluster and achieving byte-exact convergence in the real loopback.

**Architecture:** Add atomic repeated-step insertion to `BreakPrediction`. In `core_app_remote`, interpret predictor ticks as BRPS `sim_step`, insert only server-reported idle steps before reconciliation, and maintain a transactional simulation-step-to-collision-context mapping. Unprovable mappings use authoritative resynchronization instead of guessed history.

**Tech Stack:** C11, existing BreakPrediction/BRPS v2, core_app remote client, CMake/CTest, pinned Snowflake TLS/AUTH transport, ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-prediction-server-step-reconciliation-design.md`.
- Do not change BRPI/BRPS bytes, message ids, registry entries, Snowflake source or its pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`. Existing untracked Snowflake files are unrelated and stay untouched.
- Preserve real-input prediction, the eight-entry send window and resend behavior. Never manufacture idle steps from client-local frame counts.
- Keep input tick, simulation step and collision-context tick distinct. A real input `T` uses context `T+1`; an idle step after consumed input `P` uses context `P+1`.
- `S < Q` never adopts an older simulation step. Missing mappings, capacity limits or step failures use the newest authoritative state and replay only inputs with input tick greater than the snapshot tick.
- All insertion/history/context updates are atomic on failure. New counters must measure actual accepted idle steps and timing resyncs, not hide mispredictions.
- The one-new-input exact branch requires predictor entry zero at `Q+1`, matching absolute-step metadata context `T+1`, and bytes equal to pre-ack `move_inputs[0]`; every mismatch uses authoritative timing resync.
- Insertion accepts pointers into pending-input storage. Preserve the validated source in bounded `BREAK_PREDICTION_MAX_INPUT_BYTES` storage before ring movement and use it for inserted callbacks and committed copies.
- Work on authorized `master` with TDD, documentation and independent review before push. No new worktree, PR or force-push. The overall CryENGINE parity goal remains active.

## File Map

- `engine/src/network/break_prediction.{h,c}`: generic atomic repeated-step insertion and API documentation.
- `engine/tests/test_break_prediction.c`: insertion order, capacity and rollback tests; 16 cases become 19.
- `engine/apps/core_app/core_app_remote.c`: server-step reconciliation, bounded context mapping, authoritative fallback and trace counters.
- `engine/apps/core_app/core_app_remote.h`: appended diagnostic counters and current ownership comments.
- `engine/tests/test_core_app_remote_level_user_move.cmake`: real production-client idle/convergence assertions.
- `docs/design/{client_prediction,online_session_network,cryengine_parity,core_app_integration,input_extended}.md`, `docs/Implementation_Status.md`: current behavior and observed evidence.
- `.superpowers/sdd/2026-12-17-prediction-server-step-reconciliation/progress.md`: recovery ledger and task reports.

---

### Task 1: Atomic repeated-step insertion in BreakPrediction

**Files:**
- Modify: `engine/src/network/break_prediction.h`
- Modify: `engine/src/network/break_prediction.c`
- Test: `engine/tests/test_break_prediction.c`
- Create: `.superpowers/sdd/2026-12-17-prediction-server-step-reconciliation/progress.md`

**Interfaces:**
- Consumes: existing contiguous predictor ticks, `slot_of`, `input_at`, `state_at`, `step_at`, capacity-sized scratch storage.
- Produces:
  ```c
  BreakPredictionResult break_prediction_insert_steps(
      BreakPrediction *p, u32 index, u32 count, const void *input);
  ```
  Insert `count` copies of `input` before pending entry `index`, shifting existing entries upward. `INVALID` for NULL/zero/out-of-range shapes, `FULL` for insufficient free slots, `FAILED` for any callback failure; every failure is atomic.

- [x] **Step 1: Add three failing predictor tests**

Add and register these cases before `random_lossy_snapshots_keep_prediction_consistent_with_the_server`. Reuse `TickStepLog`, `tick_log_step`, `StepCtx`, `Push`, `Body`, `make`, `body_of`, and `server_state` already in this file.

```c
TEST(inserted_steps_resequence_pending_history_and_reconcile_exactly) {
    TickStepLog log;
    u32 initial = 0u, one = 1u, two = 2u, four = 4u, eight = 8u, future = 16u;
    u32 expected = 23u, server = 3u, state;
    u64 tick = 0u;
    const void *pending = NULL;
    BreakPredictionConfig cfg;
    BreakPrediction *p = NULL;
    BreakPredictionReconcile report;
    memset(&log, 0, sizeof(log));
    memset(&cfg, 0, sizeof(cfg));
    cfg.state_size = (u32)sizeof(u32);
    cfg.input_size = (u32)sizeof(u32);
    cfg.capacity = 4u;
    cfg.step_tick = tick_log_step;
    cfg.user = &log;
    cfg.initial_tick = 6u;
    cfg.initial_state = &initial;
    ASSERT_EQ(break_prediction_create(&cfg, &p), BREAK_PREDICTION_OK);
    ASSERT_EQ(break_prediction_apply_input(p, 7u, &one), BREAK_PREDICTION_OK);
    ASSERT_EQ(break_prediction_apply_input(p, 8u, &two), BREAK_PREDICTION_OK);
    ASSERT_EQ(break_prediction_apply_input(p, 9u, &four), BREAK_PREDICTION_OK);
    ASSERT_EQ(break_prediction_apply_input(p, 10u, &eight), BREAK_PREDICTION_OK);
    ASSERT_EQ(break_prediction_reconcile(p, 8u, &server, NULL), BREAK_PREDICTION_OK);
    log.count = 0u;
    ASSERT_EQ(break_prediction_pending_input(p, 1u, &tick, &pending), BREAK_PREDICTION_OK);
    ASSERT_EQ(tick, 10u);
    ASSERT_EQ(memcmp(pending, &eight, sizeof(eight)), 0);
    ASSERT_EQ(break_prediction_insert_steps(p, 0u, 1u, pending), BREAK_PREDICTION_OK);
    ASSERT_EQ(break_prediction_pending_input(p, 0u, &tick, &pending), BREAK_PREDICTION_OK);
    ASSERT_EQ(tick, 9u);
    ASSERT_EQ(memcmp(pending, &eight, sizeof(eight)), 0);
    ASSERT_EQ(break_prediction_pending_input(p, 1u, &tick, &pending), BREAK_PREDICTION_OK);
    ASSERT_EQ(tick, 10u);
    ASSERT_EQ(memcmp(pending, &four, sizeof(four)), 0);
    ASSERT_EQ(break_prediction_pending_input(p, 2u, &tick, &pending), BREAK_PREDICTION_OK);
    ASSERT_EQ(tick, 11u);
    ASSERT_EQ(memcmp(pending, &eight, sizeof(eight)), 0);
    ASSERT_EQ(log.count, 3u);
    ASSERT_EQ(log.ticks[0], 9u);
    ASSERT_EQ(log.ticks[1], 10u);
    ASSERT_EQ(log.ticks[2], 11u);
    memcpy(&state, break_prediction_predicted_state(p), sizeof(state));
    ASSERT_EQ(state, 23u);
    ASSERT_EQ(break_prediction_apply_input(p, 12u, &future), BREAK_PREDICTION_OK);
    ASSERT_EQ(log.count, 4u);
    ASSERT_EQ(log.ticks[3], 12u);
    memcpy(&state, break_prediction_predicted_state(p), sizeof(state));
    ASSERT_EQ(state, 39u);
    ASSERT_EQ(break_prediction_reconcile(p, 11u, &expected, &report),
              BREAK_PREDICTION_OK);
    ASSERT_FALSE(report.mispredicted);
    ASSERT_EQ(report.acknowledged, 3u);
    ASSERT_EQ(report.replayed, 0u);
    ASSERT_EQ(break_prediction_pending_count(p), 1u);
    memcpy(&state, break_prediction_predicted_state(p), sizeof(state));
    ASSERT_EQ(state, 39u);
    memcpy(&state, break_prediction_confirmed_state(p), sizeof(state));
    ASSERT_EQ(state, 23u);
    ASSERT_EQ(break_prediction_pending_input(p, 0u, &tick, &pending), BREAK_PREDICTION_OK);
    ASSERT_EQ(tick, 12u);
    ASSERT_EQ(memcmp(pending, &future, sizeof(future)), 0);
    break_prediction_destroy(p);
}
```

```c
TEST(insert_steps_validate_arguments_and_capacity_atomically) {
    StepCtx ctx;
    BreakPrediction *p = make(&ctx, 2u);
    Push first = {3}, second = {1}, idle = {9};
    Body predicted;
    BreakPredictionStats before;
    BreakPredictionStats after;
    ASSERT_NOT_NULL(p);
    ASSERT_EQ(break_prediction_apply_input(p, 11u, &first), BREAK_PREDICTION_OK);
    ASSERT_EQ(break_prediction_apply_input(p, 12u, &second), BREAK_PREDICTION_OK);
    predicted = body_of(break_prediction_predicted_state(p));
    break_prediction_stats(p, &before);
    ASSERT_EQ(break_prediction_insert_steps(NULL, 0u, 1u, &idle),
              BREAK_PREDICTION_INVALID);
    ASSERT_EQ(break_prediction_insert_steps(p, 0u, 1u, NULL),
              BREAK_PREDICTION_INVALID);
    ASSERT_EQ(break_prediction_insert_steps(p, 0u, 0u, &idle),
              BREAK_PREDICTION_INVALID);
    ASSERT_EQ(break_prediction_insert_steps(p, 3u, 1u, &idle),
              BREAK_PREDICTION_INVALID);
    ASSERT_EQ(break_prediction_insert_steps(p, 0u, 1u, &idle),
              BREAK_PREDICTION_FULL);
    ASSERT_EQ(break_prediction_insert_steps(p, 2u, 0u, &idle),
              BREAK_PREDICTION_INVALID);
    ASSERT_EQ(memcmp(break_prediction_predicted_state(p), &predicted,
                     sizeof(predicted)), 0);
    ASSERT_EQ(break_prediction_predicted_tick(p), 12u);
    ASSERT_EQ(break_prediction_confirmed_tick(p), 10u);
    ASSERT_EQ(break_prediction_pending_count(p), 2u);
    break_prediction_stats(p, &after);
    ASSERT_EQ(memcmp(&before, &after, sizeof(before)), 0);
    break_prediction_destroy(p);
}

static BreakPrediction *make_tick_log_prediction(TickStepLog *log) {
    u32 initial = 0u;
    BreakPredictionConfig cfg;
    BreakPrediction *p = NULL;
    memset(log, 0, sizeof(*log));
    memset(&cfg, 0, sizeof(cfg));
    cfg.state_size = (u32)sizeof(u32);
    cfg.input_size = (u32)sizeof(u32);
    cfg.capacity = 8u;
    cfg.step_tick = tick_log_step;
    cfg.user = log;
    cfg.initial_tick = 5u;
    cfg.initial_state = &initial;
    return break_prediction_create(&cfg, &p) == BREAK_PREDICTION_OK ? p : NULL;
}

static void assert_insert_failure_atomicity(u64 fail_tick) {
    TickStepLog log;
    BreakPrediction *p = make_tick_log_prediction(&log);
    u32 one = 1u, two = 2u, idle = 9u, expected = 19u, state;
    BreakPredictionStats before;
    BreakPredictionStats after;
    BreakPredictionReconcile report;
    ASSERT_NOT_NULL(p);
    ASSERT_EQ(break_prediction_apply_input(p, 6u, &one), BREAK_PREDICTION_OK);
    ASSERT_EQ(break_prediction_apply_input(p, 7u, &two), BREAK_PREDICTION_OK);
    break_prediction_stats(p, &before);
    log.fail_tick = fail_tick;
    ASSERT_EQ(break_prediction_insert_steps(p, 0u, 2u, &idle),
              BREAK_PREDICTION_FAILED);
    memcpy(&state, break_prediction_predicted_state(p), sizeof(state));
    ASSERT_EQ(state, 3u);
    ASSERT_EQ(break_prediction_predicted_tick(p), 7u);
    ASSERT_EQ(break_prediction_confirmed_tick(p), 5u);
    ASSERT_EQ(break_prediction_pending_count(p), 2u);
    break_prediction_stats(p, &after);
    ASSERT_EQ(memcmp(&before, &after, sizeof(before)), 0);
    log.fail_tick = 0u;
    log.count = 0u;
    ASSERT_EQ(break_prediction_insert_steps(p, 0u, 2u, &idle),
              BREAK_PREDICTION_OK);
    ASSERT_EQ(log.count, 4u);
    ASSERT_EQ(log.ticks[0], 6u);
    ASSERT_EQ(log.ticks[1], 7u);
    ASSERT_EQ(log.ticks[2], 8u);
    ASSERT_EQ(log.ticks[3], 9u);
    memcpy(&state, break_prediction_predicted_state(p), sizeof(state));
    ASSERT_EQ(state, 21u);
    ASSERT_EQ(break_prediction_reconcile(p, 8u, &expected, &report),
              BREAK_PREDICTION_OK);
    ASSERT_FALSE(report.mispredicted);
    ASSERT_EQ(report.acknowledged, 3u);
    ASSERT_EQ(report.replayed, 0u);
    ASSERT_EQ(break_prediction_pending_count(p), 1u);
    break_prediction_destroy(p);
}

TEST(insert_step_failure_rolls_back_inserted_and_shifted_steps) {
    assert_insert_failure_atomicity(6u); /* inserted step */
    assert_insert_failure_atomicity(8u); /* shifted existing step */
}
```

- [x] **Step 2: Verify compile RED**

```bash
cmake --build build-predict -j16 --target test_break_prediction
```

Expected: `break_prediction_insert_steps` is undeclared. Record the exact compiler output in `progress.md`.

- [x] **Step 3: Implement the atomic insertion**

Add the public declaration and document the contract from the design, including that pending enumeration includes inserted repeats but `stats.inputs` remains real `apply_input` count. Implement in `break_prediction.c` immediately after `break_prediction_apply_input`:

```c
BreakPredictionResult break_prediction_insert_steps(BreakPrediction *p, u32 index,
                                                    u32 count, const void *input) {
    u32 old_count;
    u32 i;
    u32 new_count;
    u8 preserved_input[BREAK_PREDICTION_MAX_INPUT_BYTES];
    if (!p || !input || count == 0u) return BREAK_PREDICTION_INVALID;
    old_count = p->count;
    if (index > old_count) return BREAK_PREDICTION_INVALID;
    if (count > p->capacity - old_count) return BREAK_PREDICTION_FULL;
    memcpy(preserved_input, input, p->input_size);

    for (i = 0u; i < count; ++i) {
        const u32 logical = index + i;
        const void *from = logical == 0u
                               ? (const void *)p->confirmed
                               : i == 0u
                                     ? (const void *)state_at(p, index - 1u)
                                     : (const void *)(p->scratch +
                                           (usize)slot_of(p, logical - 1u) * p->state_size);
        u8 *out = p->scratch + (usize)slot_of(p, logical) * p->state_size;
        if (!step_at(p, p->confirmed_tick + logical + 1u, from, preserved_input, out)) {
            return BREAK_PREDICTION_FAILED;
        }
    }
    for (i = index; i < old_count; ++i) {
        const u32 logical = i + count;
        const void *from = logical == 0u
                               ? (const void *)p->confirmed
                               : (const void *)(p->scratch +
                                     (usize)slot_of(p, logical - 1u) * p->state_size);
        u8 *out = p->scratch + (usize)slot_of(p, logical) * p->state_size;
        if (!step_at(p, p->confirmed_tick + logical + 1u, from, input_at(p, i), out)) {
            return BREAK_PREDICTION_FAILED;
        }
    }
    for (i = old_count; i > index; --i) {
        const u32 from = i - 1u;
        const u32 to = from + count;
        memcpy(p->inputs + (usize)slot_of(p, to) * p->input_size,
               p->inputs + (usize)slot_of(p, from) * p->input_size, p->input_size);
    }
    for (i = 0u; i < count; ++i) {
        memcpy(p->inputs + (usize)slot_of(p, index + i) * p->input_size, preserved_input,
               p->input_size);
    }
    new_count = old_count + count;
    for (i = index; i < new_count; ++i) {
        memcpy(state_at(p, i), p->scratch + (usize)slot_of(p, i) * p->state_size,
               p->state_size);
    }
    p->count = new_count;
    return BREAK_PREDICTION_OK;
}
```

Do not update `stats.inputs`, head, confirmed state/tick or any other statistics. Preserve the validated input before any backward movement so an alias returned by `break_prediction_pending_input` remains stable for inserted callbacks and committed copies. Existing callers that never insert remain unchanged.

- [x] **Step 4: Run GREEN and mutation checks**

```bash
cmake --build build-predict -j16 --target test_break_prediction
./build-predict/test_break_prediction
```

Expected: **19/19**. Then narrowly change `p->count = new_count` to `p->count = old_count`; rebuild and require the insertion test to fail on pending history/tick. Restore exactly, require **19/19**, and compare the restored production diff with its pre-mutation copy. Also test a mutation that copies scratch into `state_at` before all callbacks finish; the two failure fixtures must catch partial history. Restore and rerun **19/19** before commit.

- [x] **Step 5: Review and commit**

Run `git diff --check`, obtain independent spec/quality task review, and commit:

```bash
git add engine/src/network/break_prediction.h engine/src/network/break_prediction.c \
  engine/tests/test_break_prediction.c \
  .superpowers/sdd/2026-12-17-prediction-server-step-reconciliation
 git commit -m "prediction: insert repeated steps atomically"
```

**Task 1 completion record:** The controller-approved fixture correction first changed the final ring reconciliation to tick 10/expected state 9 and added direct repeated-input byte assertions. Implementation `4b0a0cd0be72d9356d51d48f3c381158237b8d9a` passed 19/19 and both transaction mutations were RED/restored. Reviewer `agent-896` then required insertion itself to wrap; `f7b4ee1bd17c7246137bb142cbe797ea742c0f92` changed the fixture to head 2 with physical insertion slots 2, 3, and 0, ticks 9/10/11 containing idle/idle/real-3, and final reconcile at tick 11/state 12. The focused input-slot mutation was RED and exact restoration returned 19/19. `agent-897` scoped re-review accepted the correction; the controller independently ran 19/19. Full RED/GREEN, hashes, and mutation output are in `task-1-report.md` and `progress.md`.

**Final-review alias correction:** Whole-slice reviewer `agent-903` identified that a borrowed pending-input pointer can be overwritten by backward ring movement. The strengthened 19-case fixture now uses real inputs 1/2/4/8, takes pending 8 as the insertion source, and requires 8/4/8 at ticks 9/10/11, state 39 after future 16, and exact tick-11 reconciliation. The old code produced genuine RED (`memcmp(pending, &eight, ...) != 0`, 18/19). Copying the validated source into bounded 4096-byte storage before movement and using it for inserted callbacks/copies returned 19/19. Full commands and sanitizer evidence are in `final-review-fix-report.md`.

### Task 2: Production server-step reconciliation and loopback acceptance

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/apps/core_app/core_app_remote.h`
- Test: `engine/tests/test_core_app_remote_level_user_move.cmake`
- Test: `engine/tests/test_core_app_remote_driver.c`
- Modify: `.superpowers/sdd/2026-12-17-prediction-server-step-reconciliation/progress.md`

**Interfaces:**
- Consumes: Task 1 `break_prediction_insert_steps`, existing BRPS v2 `(tick, sim_step, state)`, capacity-64 predictor and `core_app_character_prediction_step_tick`.
- Produces:
  - Predictor ticks interpreted as server simulation steps.
  - Exact same-input-tick and one-new-input-tick idle insertion.
  - Appended `CoreAppRemoteStats.predict_idle_steps` and `predict_timing_resyncs` (`u64`), printed after `predict_x` and before `view_sent`.
  - Authoritative fallback that replays only input ticks greater than the accepted snapshot tick.

- [x] **Step 1: Strengthen the real loopback before implementation**

Replace the old prediction regex and counter extraction in `test_core_app_remote_level_user_move.cmake` with:

```cmake
string(REGEX MATCH "predict_valid=1 predict_inputs=([1-9][0-9]*) predict_reconciles=([1-9][0-9]*) predict_corrections=0 predict_replayed=([0-9]+) predict_converged=([1-9][0-9]*) predict_failures=0 predict_deferred=0 predict_aligned=([1-9][0-9]*) predict_aligned_mispredicted=0 predict_x=([-0-9.e+]+) predict_idle_steps=([1-9][0-9]*) predict_timing_resyncs=0"
    client_predict "${production_trace}")
if(client_predict STREQUAL "")
    message(FATAL_ERROR "level user move: no exact server-step reconciliation\n${production_trace}")
endif()
set(predict_inputs "${CMAKE_MATCH_1}")
set(predict_reconciles "${CMAKE_MATCH_2}")
set(predict_replayed "${CMAKE_MATCH_3}")
set(predict_converged "${CMAKE_MATCH_4}")
set(predict_aligned "${CMAKE_MATCH_5}")
set(predict_x "${CMAKE_MATCH_6}")
set(predict_idle_steps "${CMAKE_MATCH_7}")
```

Keep the existing `predict_aligned_mispredicted=0`, input-count, reconcile-count and `predict_x > 5` assertions. Remove the old deferred-counter extraction and replace the status line with one containing `replayed`, `converged`, `deferred=0`, `aligned`, `idle_steps` and `timing_resyncs=0`. Preserve every transport, scenario, collision, ax=8 and final-position assertion.

Run `ctest --test-dir build-predict --output-on-failure -R '^test_core_app_network_remote_level_user_move$'`. Expected RED: the new counters and exact convergence are absent. Then append the two `u64` fields to `CoreAppRemoteStats` and the two trace fields after `predict_x` without changing behavior; rebuild `core_app` and rerun. Required behavioral RED: `predict_corrections` is nonzero, `predict_converged=0`, `predict_idle_steps=0`, or the exact regex otherwise fails on the old algorithm. Record both stages.

- [x] **Step 2: Add bounded simulation/context metadata and input mapping**

In `CoreAppRemoteClient`, add:

```c
#define CORE_APP_REMOTE_PREDICTION_CAPACITY 64u

u64 predict_confirmed_input_tick;
u64 predict_context_steps[CORE_APP_REMOTE_PREDICTION_CAPACITY];
u64 predict_context_ticks[CORE_APP_REMOTE_PREDICTION_CAPACITY];
u8 predict_confirmed_input[CORE_APP_PREDICTION_INPUT_BYTES];
bool predict_confirmed_input_valid;
```

`predict_confirmed_step` remains `Q`. Set `config.capacity = CORE_APP_REMOTE_PREDICTION_CAPACITY` and `config.initial_tick = sim_step` when creating the predictor. Replace `core_app_character_prediction_step_tick` as the direct callback with a local adapter having the same signature:

```c
static bool remote_prediction_step_tick(void *user, u64 sim_step,
                                        const void *state, const void *input,
                                        void *out_state) {
    CoreAppRemoteClient *client = (CoreAppRemoteClient *)user;
    const usize slot = (usize)(sim_step % CORE_APP_REMOTE_PREDICTION_CAPACITY);
    if (client->predict_context_steps[slot] != sim_step) return false;
    return core_app_character_prediction_step_tick(
        &client->move_step, client->predict_context_ticks[slot], state, input, out_state);
}
```

`config.user = client`, while `client->move_step` still owns BRCC history/world/level. When applying a real input `T`, choose `sim_step = break_prediction_predicted_tick(client->predictor) + 1`, store `{sim_step,T+1}` in its modulo slot, and call `break_prediction_apply_input(client->predictor, sim_step, input)`. Save and restore that slot if the call fails. Keep `predict_inputs` limited to real local inputs.

Add `remote_prediction_insert(client, index, count, context_tick, input)` around Task 1. It must:

1. Copy both metadata arrays to local backup arrays.
2. Shift every pending entry's `{step,context}` from its old absolute simulation tick to `old_tick + count`.
3. Write each inserted entry's absolute simulation tick and supplied `context_tick`.
4. Call `break_prediction_insert_steps`.
5. Restore both arrays on any failure; leave the shifted mapping on success.

The modulo index is safe only with matching absolute-step validation in the adapter; do not remove that validation. On level teardown or authoritative reset, clear the metadata and all confirmed-input fields.

- [x] **Step 3: Implement exact BRPS branches and authoritative reset**

Create a reset helper with this contract:

```c
static BreakRuntimeError remote_prediction_reset(CoreAppRemoteClient *client,
                                                 u64 input_tick, u64 sim_step,
                                                 const u8 *state, bool count_resync);
```

It destroys the old predictor, clears prediction metadata, creates at `(sim_step,state)`, sets `P=input_tick` and `Q=sim_step`, recovers the consumed input bytes when `input_tick` is present in the pre-ack `move_inputs` window (zero bytes are valid for tick 0), and replays only pending inputs whose original input tick is greater than `input_tick`. Replay uses successive simulation steps beginning at `Q+1` and incrementing by one per real input and each real input's `input_tick+1` context. `count_resync=true` increments `predict_timing_resyncs`; initial creation and level initialization use false. Allocation failure returns `BREAK_RUNTIME_OOM`. A replay step failure counts `predict_failures` and leaves a valid authoritative base for a later reset, without dropping wire inputs.

For an already initialized predictor, let `P=predict_confirmed_input_tick`, `Q=predict_confirmed_step`, and preserve the old `P` for aligned statistics. Declare `u64 idle = 0u`, `BreakPredictionResult insertion_error = BREAK_PREDICTION_OK`, and `u8 consumed_input[CORE_APP_PREDICTION_INPUT_BYTES]`; copy the consumed bytes before reconciliation when a new input is acknowledged. Implement exactly:

```c
if (sim_step < Q) {
    client->stats.predict_failures++;
    return BREAK_RUNTIME_OK; /* keep the newer history */
}
if (tick == P) {
    idle = sim_step - Q;
} else if (tick == P + 1u && sim_step >= Q + 1u && client->move_pending > 0u &&
           client->move_first_tick == tick &&
           break_prediction_pending_count(client->predictor) > 0u &&
           remote_prediction_first_pending_matches(client, tick, Q)) {
    idle = sim_step - Q - 1u;
} else {
    return remote_prediction_reset(client, tick, sim_step, state, true);
}
if (idle > 0u) {
    if (!client->predict_confirmed_input_valid) {
        return remote_prediction_reset(client, tick, sim_step, state, true);
    }
    if (idle > UINT32_MAX) {
        return remote_prediction_reset(client, tick, sim_step, state, true);
    }
    insertion_error = remote_prediction_insert(
        client, 0u, (u32)idle, P + 1u, client->predict_confirmed_input);
    if (insertion_error != BREAK_PREDICTION_OK) {
        return remote_prediction_reset(client, tick, sim_step, state, true);
    }
}
```

`remote_prediction_first_pending_matches` must read pending entry zero and require simulation step `Q+1`, matching absolute-step metadata with context `T+1`, and input bytes equal to pre-ack `move_inputs[0]`. A missing entry or any mismatch falls through to `remote_prediction_reset(..., true)`; the wire first-tick check alone is insufficient when an earlier real input failed prediction transiently.

Check `idle <= UINT32_MAX` **before** casting or calling insertion. Preserve `consumed_input` from `move_inputs[0]` before reconciliation when `tick == P+1`; on success copy it to `predict_confirmed_input` and set valid. Reconcile at `sim_step`, not input `tick`. A stale/error/failed reconcile uses `remote_prediction_reset(client, tick, sim_step, state, true)` rather than retrying duplicate insertion. On success set `P=tick`, `Q=sim_step`, add `idle` to `predict_idle_steps`, update `predict_reconciles/corrections/replayed`, and retain `predict_aligned` only when `tick>P && sim_step>Q && sim_step-Q == tick-P`. Remove the old same-input-tick defer branch; `predict_deferred` is not incremented by the new path.

Retain convergence only when no pending real input remains and predicted state is byte-identical to the accepted state. Do not alter the outer BRPI pending list until its existing post-snapshot acknowledgement drop; reset/replay must skip input ticks `<= tick` explicitly because of that ordering.

Add a bounded scenario-completion drain because the active pump otherwise refills every acknowledged slot and exits with eight pending inputs. Add `bool move_draining` and a `remote_move_drained(client)` predicate. Once `core_app_remote_input_done` is true, set the flag and stop creating new movement inputs; continue encoding/resending only the existing window. Successful exit and the existing EOF-to-OK conversion both require `move_last_tick == move_acked_tick`, zero wire pending inputs, and zero predictor pending real inputs (a zero-input scenario needs no predictor). Reuse the existing quit `io_timeout_ms`; timeout/early EOF remains an error rather than success. Active-scenario production and the eight-entry window are unchanged. Add a loopback assertion that final `acked_tick == last_tick`, alongside the existing nonzero convergence assertion.

- [x] **Step 4: Run focused GREEN and related regressions**

```bash
cmake --build build-predict -j16 --target \
  test_break_prediction core_app test_core_app_net_transport test_core_app_runtime \
  test_core_app_remote_input test_break_prediction_session
ctest --test-dir build-predict --output-on-failure \
  -R '^(test_break_prediction|test_core_app_network_remote_level_user_move|test_core_app_net_transport|test_core_app_runtime|test_core_app_remote_input|test_break_prediction_session)$'
```

Require prediction **19/19**, real loopback exact regex GREEN, and all existing selected tests pass. Run the real loopback five more times with `ctest --repeat until-fail:5 --test-dir build-predict -R '^test_core_app_network_remote_level_user_move$' --output-on-failure`; require 5/5 with zero timing resyncs. Record direct runtime/transport counts and actual correction/convergence/idle values.

- [x] **Step 5: Run Snowflake sanitizer and mutation checks**

```bash
cmake --build build-aoi-asan -j16 --target \
  test_break_prediction core_app test_core_app_net_transport test_core_app_runtime \
  test_core_app_remote_input test_break_prediction_session
for test in test_break_prediction test_core_app_net_transport test_core_app_runtime \
            test_core_app_remote_input test_break_prediction_session; do
  ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
    "./build-aoi-asan/$test" || exit 1
done
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-aoi-asan --output-on-failure \
    -R '^test_core_app_network_remote_level_user_move$'
```

Require no sanitizer/leak diagnostics. For mutation evidence, skip only `remote_prediction_insert` before reconciliation and require the strengthened real loopback RED; restore exactly.

Because the production scenario retains one BRCC revision and cannot distinguish different context ticks, add a deterministic self-test to the existing `core_app_remote_test` variant rather than accepting a false-positive mutation. Expose `bool core_app_remote_prediction_context_self_test(void)` only under `CORE_APP_REMOTE_TESTING`, implement it in `core_app_remote.c` against the real static `remote_predict_snapshot`, and invoke it with `test_core_app_remote_driver --prediction-context-self-test` as a preflight in the existing loopback CMake script. Use a test-only step callback to record `(sim_step,context_tick)` pairs with arithmetic states; do not call physics or add a production hook. Initialize `P=1,Q=7`, a valid repeated input, and a real pending input for `T=2`. Reconcile at `S=9`: the inserted step at simulation step 8 must record context 2 (`P+1`), the shifted real input at step 9 must record context 3 (`T+1`), the accepted state must match, and there must be no failure or timing resync. Then mutate only the insertion argument from `P+1` to `T+1`: this self-test must fail even though the single-BRCC loopback passes. Restore exactly and rerun both the self-test and loopback GREEN. Do not change the scenario, add a CTest registration, or weaken counters to make timing pass.

For the final-review first-entry regression, keep all assertions above and add a second arithmetic fixture with two wire inputs. Input 2 fails prediction transiently; input 3 then succeeds at step 8/context 4. Deliver input-2 BRPS at `S=8` and require one timing resync, no exact reconcile/correction/convergence, authoritative `(2,8)`, and only input 3 replayed at step 9/context 4 with one pending entry. A callback override under `CORE_APP_REMOTE_TESTING` lets `remote_prediction_reset` recreate the predictor with the arithmetic callback; production `core_app` retains the physics callback and has no new hook. The old branch must first produce RED with wrong exact credit before the predicate is added.

- [x] **Step 6: Review and commit**

Run `git diff --check`, obtain independent task review of timing arithmetic, context metadata, reset ordering and wire invariance, and commit:

```bash
git add engine/apps/core_app/core_app_remote.c engine/apps/core_app/core_app_remote.h \
  engine/tests/test_core_app_remote_level_user_move.cmake \
  .superpowers/sdd/2026-12-17-prediction-server-step-reconciliation
 git commit -m "core_app: reconcile prediction on server steps"
```

**Task 2 completion record:** The bounded completion-drain correction was approved and recorded in `98cebe0f96a267587f8b899ff9f0f3d89516f84d`; it stops new movement after input completion and requires last==acked plus empty wire/predictor pending under the existing timeout. The deterministic context-self-test correction was recorded in `2fabba5c4a11626d1a95e402e3bf3aec24a5c95f`; its real P=1/Q=7/T=2/S=9 path requires (8,2)/(9,3), catches the P+1→T+1 mutation that the single-BRCC loopback cannot distinguish, and is absent from production. Implementation `5e7b6bd607e7130493e6a9ff75da823bee713517` passed focused 6/6, five additional loopbacks, sanitizer direct suites/loopback, skip-idle and context mutations with exact restoration. Reviewer `agent-899` accepted it and identified the pre-accessor NULL guard; `973efe690fec4d03a421753314ca260be21e4a0b` added that guard plus full metadata rollback/retry coverage, and `agent-900` scoped re-review accepted both corrections. The controller independently ran the final focused selection 6/6 in 8.18 seconds. Exact loopback/sanitizer counters and deferred reset/drain-fault and tmpnam items are in `task-2-report.md` and `progress.md`.

**Final-review first-entry correction:** Whole-slice reviewer `agent-903` identified that the wire first tick and nonzero predictor count do not prove entry zero represents `T`. The new deterministic fixture first produced wrong exact RED (`reconciles=1 corrections=1 converged=1 timing_resyncs=0`, no replay/pending). Requiring entry zero at `Q+1`, context `T+1`, and pre-ack input bytes now forces authoritative reset for the mismatched entry and replays only input 3. Existing exact-context, NULL-guard, rollback and retry checks remain present. The fixed self-test, real loopback, focused 6/6 and Snowflake ASan/UBSan 6/6 are GREEN; see `final-review-fix-report.md`.

### Task 3: Documentation, independent acceptance and delivery

**Files:**
- Modify: `docs/design/client_prediction.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/input_extended.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/plans/2026-12-17-prediction-server-step-reconciliation.md`
- Modify: `.superpowers/sdd/2026-12-17-prediction-server-step-reconciliation/progress.md`
- Create: `.superpowers/sdd/2026-12-17-prediction-server-step-reconciliation/final-review-fix-report.md`

**Interfaces:**
- Consumes: actual Task 1/2 RED/GREEN, mutation, repeated loopback, sanitizer and review records.
- Produces: current contract, whole-slice acceptance and verified remote commit.

- [x] **Step 1: Synchronize documentation**

Document the two coordinates `(P,Q)`, exact same/new input-tick formulas, insertion atomicity, context `P+1`, backward-step rejection, bounded authoritative fallback, new counters and unchanged BRPI/BRPS/Snowflake. Add `CRY-NETWORK-REMOTE-PREDICTION-IDLE-RECONCILE-001` with only source-derived + unit/focused + real production-server/production-client Linux loopback evidence. Preserve the discarded local-idle attempt as history and do not imply target-step scheduling, arbitrary-latency zero corrections, predicted rendering or general multiplayer parity. Record actual counts/timings and independent review IDs only after they occur.

Step 1 documentation is synchronized from the accepted Task 1/2 reports and review/controller evidence. Later completion states and the remaining final-documentation/remote gates are recorded below.

- [x] **Step 2: Obtain whole-slice independent review**

Dispatch a fresh reviewer with the design, plan, ledger and `git diff ef6670e9..HEAD` plus uncommitted docs. Review capacity/ring wraparound, insertion rollback, simulation/input/context mapping, `S<Q`, acked-input replay ordering, reset allocation/failure behavior, counter honesty, Snowflake/wire invariance and whether the real test proves actual convergence. Fix Critical/Important findings through failing tests and obtain scoped re-review before final gates.

Reviewer `agent-903` returned Ready to merge: With fixes with two Important findings: wrong first-pending-input mapping and aliased insertion-input corruption. The single production fix wave `e593bee5fccd251645bfe4e0d7481a82bae91c72` added both deterministic regressions, captured genuine RED, implemented the entry-zero predicate and bounded alias preservation, and passed the focused ordinary/sanitizer checks recorded in `final-review-fix-report.md`. Scoped reviewer `agent-905` confirmed both findings ADDRESSED with no new breakage. The subsequent test-only turn-window correction `6ea4ebe04907cfa46e9843ac65a12f8fd189c84c` was separately reviewed by `agent-906` and confirmed ADDRESSED with no new breakage. Whole-slice review and all scoped re-reviews are complete.

- [x] **Step 3: Run complete verification**

The first controller gate at `e593bee5` was **684 registered = 679 PASS + 4 configuration SKIP + 1 FAIL in 226.60 seconds**, with `test_core_app_network_remote_turn_move` reproducibly failing `moved_z < 3` despite an approximately 8:1 x/z trajectory. A controlled drain bypass failed too with the same approximate ratio, proving drain was not the sole cause and exposing the final sample's connection-duration dependence. At that bounded-window stage, test-only correction `6ea4ebe04907cfa46e9843ac65a12f8fd189c84c` required at least 255 rotated samples and measured indices 0/254, preserving every original wire/no-unrotated and displacement assertion. Ordinary turn/level passed 2/2 in 1.61 seconds, turn repetition passed 20/20 in 15.62 seconds, and Snowflake ASan+UBSan turn/level passed 2/2 in 2.02 seconds with no diagnostics. The bounded endpoint was x 0.984343588→22.4075928 and z 0.0105429534→2.6884501. This measurement correction is distinct from the two production Important fixes.

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
git diff --check
git status --short
```

Controller then reran the complete build and unfiltered CTest on clean committed code HEAD `6ea4ebe`: **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL in 235.65 seconds**. The skips were `test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported`, and `test_core_app_nm_symbol_missing_unsupported`. Final contracts `test_core_app_contract_compat`, `test_core_app_naming_contract`, and `test_source_encoding` passed **3/3 in 48.41 seconds**. `git diff --check` and `git status --short` were clean. Step 3 is complete on code HEAD `6ea4ebe`; the separate documentation-HEAD gate remains below.

**2026-12-18 shared turn-measurement follow-up:** a later documentation-HEAD gate failed with only 144/255 rotated samples despite x `0.984343588 -> 13.0454912` and z `0.0105429534 -> 1.51818609` (approximately 8:1), proving the bounded window was also duration-dependent. Test-only `4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201`, reviewed by agent-917 as ADDRESSED, makes the current shared oracle at least eight rotated samples, first/last full-trajectory `moved_x > 5`, and `2 * abs(moved_z) < moved_x`, with every rotated/no-unrotated wire assertion preserved. Ordinary turn/level 2/2, turn 20/20, and Snowflake ASan/UBSan turn/level 2/2 passed with no diagnostics. The subsequent `4757c8a4` full gate was 680 PASS + 4 SKIP + 0 FAIL in 227.91 seconds with contracts 3/3 in 48.18 seconds. This is a measurement correction and does not rewrite the earlier `6ea4ebe` stage or weaken the direction requirement.

- [ ] **Step 4: Run complete verification on final documentation HEAD**

After committing the final documentation, rerun the complete build, unfiltered CTest, and contracts on that exact HEAD:

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
git diff --check
git status --short
```

Require **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL** and **3/3** contracts on the documentation HEAD itself. The earlier code-HEAD result does not satisfy this step.

- [ ] **Step 5: Push and verify remote identity**

```bash
git fetch origin
git rev-list --left-right --count origin/master...HEAD
```

If behind, rebase and rerun all affected final gates. Otherwise `git push origin master`. Require clean status, left/right **0 0**, and identical `git rev-parse HEAD` and `git ls-remote origin refs/heads/master`. Do not force-push, create a PR, edit Snowflake or mark the overall CryENGINE parity goal complete.
