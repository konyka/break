# Task 1 progress

Base: `458db4f8d1ab8c9d658b6f19b2dbafe40880aef2` on `master`.
Initial `git status --short --branch` showed no working-tree changes.

## Step 1: tests

Added and registered the three tests from the task brief verbatim, immediately before `random_lossy_snapshots_keep_prediction_consistent_with_the_server`.

The tests protect these production behaviors:
- `inserted_steps_resequence_pending_history_and_reconcile_exactly`: incorrect ring resequencing, tick assignment, state recomputation, or pending-input copying fails.
- `insert_steps_validate_arguments_and_capacity_atomically`: missing validation/capacity checks or failure-side mutations fail.
- `insert_step_failure_rolls_back_inserted_and_shifted_steps`: publishing scratch states before every callback succeeds, or otherwise failing to roll back inserted/shifted work, fails.

## Step 2: compile RED

Command:

```bash
cmake --build build-predict -j16 --target test_break_prediction
```

Exit code: 2. Exact output:

```text
Building C object CMakeFiles/test_break_prediction.dir/tests/test_break_prediction.c.o
In file included from /home/timeshift/opensource/break/engine/tests/test_break_prediction.c:4:
/home/timeshift/opensource/break/engine/tests/test_break_prediction.c: 在函数‘test_inserted_steps_resequence_pending_history_and_reconcile_exactly’中:
/home/timeshift/opensource/break/engine/tests/test_break_prediction.c:600:15: error: implicit declaration of function ‘break_prediction_insert_steps’; did you mean ‘break_prediction_input_size’? [-Wimplicit-function-declaration]
  600 |     ASSERT_EQ(break_prediction_insert_steps(p, 0u, 2u, &idle), BREAK_PREDICTION_OK);
      |               ^~~~~~~~~~~~~~~~~~~~~~~~~~~~~
/home/timeshift/opensource/break/engine/tests/test_framework.h:127:10: note: in definition of macro ‘ASSERT_EQ’
  127 |     if ((a) != (b)) { \
      |          ^
gmake[3]: *** [CMakeFiles/test_break_prediction.dir/build.make:79：CMakeFiles/test_break_prediction.dir/tests/test_break_prediction.c.o] 错误 1
gmake[2]: *** [CMakeFiles/Makefile2:24268：CMakeFiles/test_break_prediction.dir/all] 错误 2
gmake[1]: *** [CMakeFiles/Makefile2:24275：CMakeFiles/test_break_prediction.dir/rule] 错误 2
gmake: *** [Makefile:8630：test_break_prediction] 错误 2
```

The RED is the expected missing public API, before any production edit.

## Step 3: implementation

Added the public declaration/contract and used the brief's implementation verbatim immediately after `break_prediction_apply_input`.

## Step 4: first GREEN attempt

Build command:

```bash
cmake --build build-predict -j16 --target test_break_prediction
```

Exit code: 0. Output:

```text
Building C object CMakeFiles/test_break_prediction.dir/src/network/break_prediction.c.o
Building C object CMakeFiles/test_break_prediction.dir/tests/test_break_prediction.c.o
Linking C executable test_break_prediction
Built target test_break_prediction
```

Test command:

```bash
./build-predict/test_break_prediction
```

Exit code: 1. Output:

```text
=== Running Tests ===
  [1] tick_aware_step_receives_apply_and_replay_ticks ... OK
  [2] a_failing_tick_aware_replay_leaves_the_predictor_unchanged ... OK
  [3] inputs_run_at_once_on_the_predicted_state ... OK
  [4] a_matching_snapshot_drops_covered_inputs_without_replaying ... OK
  [5] a_mismatch_rolls_back_and_replays_unacknowledged_inputs ... OK
  [6] a_snapshot_for_the_latest_tick_replays_nothing_and_adopts_the_server ... OK
  [7] a_snapshot_past_the_prediction_resyncs ... OK
  [8] a_snapshot_one_tick_past_the_prediction_resyncs ... OK
  [9] a_difference_in_the_last_state_byte_is_a_misprediction ... OK
  [10] old_and_repeated_snapshots_are_stale_and_change_nothing ... OK
  [11] a_repeat_of_the_confirmed_tick_is_accepted_as_a_correction ... OK
  [12] inputs_must_be_for_the_next_tick_and_respect_capacity ... OK
  [13] pending_inputs_are_listed_oldest_first_across_the_ring ... OK
  [14] a_failing_step_leaves_the_predictor_unchanged ... OK
  [15] create_and_reconcile_validate_their_arguments ... OK
  [16] inserted_steps_resequence_pending_history_and_reconcile_exactly ...   FAIL: /home/timeshift/opensource/break/engine/tests/test_break_prediction.c:612: report.acknowledged != 3u
  [17] insert_steps_validate_arguments_and_capacity_atomically ... OK
  [18] insert_step_failure_rolls_back_inserted_and_shifted_steps ... OK
  [19] random_lossy_snapshots_keep_prediction_consistent_with_the_server ... OK

=== Results: 18 passed, 1 failed, 19 total ===
```

Root cause: the exact fixture first reconciles at tick 7, establishing `confirmed_tick == 7`. At its later tick-9 reconciliation, existing code computes `covered = (u32)(tick - p->confirmed_tick)`, so `acknowledged == 2`, and two entries (ticks 10 and 11) remain pending. The fixture instead requires 3 and 1. Satisfying those values would violate the brief's contiguous tick and existing reconciliation constraints. Keeping the final single pending future input requires tick 10 and expected state 9; keeping tick 9 and expected state 7 requires acknowledgement 2 and pending count 2.

Self-review also found that the verbatim implementation has no write of `input` to the inserted input slots. It shifts existing inputs and commits states/count only. This conflicts with the contract that pending enumeration includes the inserted repeats with copies of `input`.

Mutation checks and commit are blocked pending resolution of these exact-brief contradictions. `git diff --check` completed successfully with no output.

## Resolution and completion

The caller corrected the ring fixture to tick 10/expected state 9, required repeated-input slot copies, and required direct pending-input assertions. The new assertions first failed at `test_break_prediction.c:607` on the missing repeated bytes, then passed after the input-copy loop was added.

Both required mutations were run separately and restored exactly. Count suppression failed pending entry 1; eager scratch/count publication produced separate `state != 3u` failures for inserted and shifted callback failures. Each restoration passed 19/19 and matched the saved production source/diff byte-for-byte.

Final pre-commit and post-commit verification: `test_break_prediction` 19/19, `git diff --check` clean. Commit: `4b0a0cd0be72d9356d51d48f3c381158237b8d9a`. Full commands, outputs, and self-review are appended to `task-1-report.md`.

## Reviewer follow-up: insertion itself wraps

Reviewer `agent-896` approved the implementation and identified that the previous fixture only wrapped during the later `apply_input`. Updated only `inserted_steps_resequence_pending_history_and_reconcile_exactly` and its corresponding plan fixture:

- Real inputs 1/2/3 at ticks 7/8/9; reconcile tick 8 with state 3, producing head 2 and one pending input.
- Insert two idle-3 repeats at index 0. New count 3 makes `head + new_count = 5 > capacity 4`, so insertion itself writes physical slot 0.
- Pending assertions check idle/idle/real-3 at ticks 9/10/11. Future input 4 applies at tick 12; callback ticks are 9/10/11/12 and predicted state is 16.
- Reconcile tick 11 with expected state 12; require exact acknowledgement of 3, no replay, and only future input at tick 12.
- Test and plan fixture blocks were compared programmatically and match exactly. The two other new tests and production algorithms are unchanged.

GREEN command:

```bash
cmake --build build-predict -j16 --target test_break_prediction && ./build-predict/test_break_prediction
```

Result: exit 0, `=== Results: 19 passed, 0 failed, 19 total ===`.

Focused mutation: changed the repeated-input destination from `slot_of(p, index + i)` to `slot_of(p, index + i - 1u)`, shifting those writes one logical slot backward. Rebuilt and ran the same test binary. Result: exit 1, with the new pending assertions catching the defect:

```text
  [16] inserted_steps_resequence_pending_history_and_reconcile_exactly ...   FAIL: /home/timeshift/opensource/break/engine/tests/test_break_prediction.c:612: memcmp(pending, &idle, sizeof(idle)) != 0
=== Results: 18 passed, 1 failed, 19 total ===
```

Restored the exact destination and verified:

```bash
cmp -s engine/src/network/break_prediction.c build-predict/task-1-wrap-break_prediction.pre-mutation.c
cmake --build build-predict -j16 --target test_break_prediction && ./build-predict/test_break_prediction
git diff --exit-code -- engine/src/network/break_prediction.c engine/src/network/break_prediction.h
```

The source comparison and production diff checks exited 0; the rebuilt suite returned 19/19. `git diff --check` is clean. Self-review confirmed only the named test fixture and matching plan block changed, and insertion now covers scratch/state/input physical slots 2, 3, and 0 before the future apply.

### Task 1 independent acceptance

`agent-896` returned Spec compliant / Task quality Approved with no Critical/Important; its ring-wrap coverage Minor was fixed in `f7b4ee1bd17c7246137bb142cbe797ea742c0f92`. `agent-897` scoped re-review confirmed insertion-specific wrap ADDRESSED with no new breakage. The controller independently rebuilt and ran `test_break_prediction` after the correction: **19/19 PASS**, closing the runtime-evidence ⚠️. The earlier fixture corrections are committed in `39066a56` and implementation in `4b0a0cd0`.

Task 1: complete (commits 458db4f..f7b4ee1, independent review and scoped re-review clean)
Task 2 base: f7b4ee1bd17c7246137bb142cbe797ea742c0f92

# Task 2 progress

Both required RED stages were captured before implementation. The server-step/metadata/reset implementation builds and produces exact production reconciliation (`predict_corrections=0`, `predict_replayed=0`, `predict_failures=0`, `predict_deferred=0`, `predict_timing_resyncs=0`, nonzero idle steps), and all five related binaries pass (19/19, 175/175, 149/149, 27/27, 10/10).

Task 2 is blocked pending requirement clarification: the strengthened real loopback additionally requires nonzero `predict_converged`, but the specified reset replays real input 1 into the initial predictor and the preserved pump/window behavior never reaches zero pending real inputs before the scenario exits. Trace-only diagnostics confirmed pending counts 1, 2, 3, then a persistent full window of 8; they were removed. The final focused run has 33 produced and 25 acknowledged inputs, leaving 8 pending, with `predict_converged=0` as the only failed assertion.

No scenario, assertion, pump, send-window, or convergence semantics were changed to force GREEN. Sanitizer/mutation acceptance and commit are not claimed while the unmutated loopback remains RED. Full commands, counters, reachability analysis, and self-review are in `task-2-report.md`. HEAD remains `f7b4ee1bd17c7246137bb142cbe797ea742c0f92`.

## Task 2 drain resolution and remaining mutation blocker

Commit `98cebe0f96a267587f8b899ff9f0f3d89516f84d` resolved the convergence blocker with a bounded level-users completion drain. The existing implementation now stops movement production after input completion, resends the remaining window, and requires final ack equality plus empty wire/predictor queues for normal exit and EOF-to-OK conversion. The strengthened test also requires `acked_tick == last_tick`.

Focused CTest is 6/6 GREEN, five additional loopbacks are 5/5 GREEN, and the Snowflake ASan/UBSan direct suites plus real loopback pass with no sanitizer/leak diagnostics. Restored production counters consistently include `predict_corrections=0`, `predict_converged=1`, `predict_aligned_mispredicted=0`, and `predict_timing_resyncs=0`.

Skipping idle insertion produced the required mutation RED (14 corrections, seven aligned mispredictions, 21 timing resyncs); exact restoration returned GREEN. The separate `tick + 1` idle-context mutation unexpectedly passed because this scenario retains only one BRCC at revision 2, so P+1 and T+1 select identical context bytes. Source was restored exactly and returned GREEN. Commit remains blocked pending a mutation-2 fixture/requirement resolution that makes the wrong context observable without weakening the scenario or assertions. Full evidence is appended to `task-2-report.md`.

## Task 2 deterministic self-test completion

Commit `2fabba5c4a11626d1a95e402e3bf3aec24a5c95f` resolved the mutation fixture issue. Added the test-only `core_app_remote_prediction_context_self_test` and existing-driver mode, plus the existing-loopback preflight and its `REMOTE_CLIENT` registration argument. The real P=1/Q=7/T=2/S=9 reconciliation records idle `(8,2)` and shifted real `(9,3)` with exact arithmetic state and no failure/timing resync. Missing-function link RED preceded implementation.

Changing only `confirmed + 1u` to `tick + 1u` failed the direct self-test and CTest preflight, while the unchanged single-BRCC network script still passed with the mutant production binary and preserved correct preflight driver. Exact source restoration returned both to GREEN. Final focused selection is 6/6 GREEN, sanitizer self-test/loopback pass with no diagnostics, and nm finds the self-test symbol only in the test driver, not production `core_app`.

Self-review covered metadata rollback, ring/range arithmetic, reset acknowledgement filtering, allocation cleanup, drain exit/EOF/deadline behavior, test-only visibility, and wire invariance. `git diff --check` is clean. Task 2 is ready to commit; full commands, output, counters, and mutation evidence are appended to `task-2-report.md`.

## Task 2 reviewer null-guard follow-up

Task 2 implementation commit: `5e7b6bd607e7130493e6a9ff75da823bee713517`. Reviewer `agent-899` approved the implementation and identified that `remote_prediction_insert` accessed `client->predictor` before its NULL guard. The correction now validates client, predictor, input, and count before all predictor accessors.

The existing deterministic self-test additionally requires NULL-client/NULL-predictor INVALID results, callback-failure insertion FAILED with byte-identical metadata arrays and unchanged generic pending/state, then a successful retry recording `(10,2)`. Original `(8,2)/(9,3)` checks and mutation sensitivity remain unchanged.

Ordinary direct self-test and real loopback pass 1/1; Snowflake ASan/UBSan self-test and loopback pass 1/1 with no diagnostics. The only ordinary linker warning is the pre-existing vendored Lua `tmpnam` warning. No new target, production hook, drain EOF fixture, or Lua change was made. `git diff --check` is clean; exact commands/output and self-review are appended to `task-2-report.md`.

### Task 2 independent acceptance

`agent-899` returned Spec compliant / Task quality Approved with no Critical/Important. Its null-guard Minor was fixed in `973efe690fec4d03a421753314ca260be21e4a0b`, adding direct NULL and failed-insertion metadata rollback/retry coverage. `agent-900` scoped re-review confirmed both ADDRESSED with no new breakage. Controller independently rebuilt selected targets and ran the focused selection after that fix: **6/6 PASS in 8.18 seconds**, closing the runtime-evidence ⚠️.

Task 2: minor (deferred): additional reset-filter and drain early-EOF/timeout regression cases could broaden coverage; these paths have code review but no new dedicated network fault fixture in this slice. Final whole-slice review should triage.
Task 2: minor (deferred): pre-existing vendored-Lua `tmpnam` linker warning; no vendored/build change in this slice.
Task 2: complete (commits f7b4ee1..973efe6, independent review and scoped re-review clean)
Task 3 base: 973efe690fec4d03a421753314ca260be21e4a0b

# Task 3 progress

## Step 1: documentation synchronization

Base/HEAD was `973efe690fec4d03a421753314ca260be21e4a0b` on authorized `master`. The pre-existing uncommitted Task 2 independent-acceptance ledger above was preserved. No worktree, production/test edit, push, full CTest, final contract run, or whole-slice review was performed in this Step 1 dispatch.

Updated the seven design/status/plan files plus this ledger:

- `docs/design/client_prediction.md`: current 19-case generic insertion contract, real input vs simulation/context ticks, exact BRPS branches, backward-step rejection, authoritative reset, bounded drain, counters, implementation/review evidence. Earlier local-idle and staged zero-convergence records remain dated history; the old same-tick paragraph is explicitly labeled as a historical strategy.
- `docs/design/online_session_network.md`: the 2026-12-14 prediction-gap summary now records its dated boundary and the 2026-12-17 current behavior without rewriting older entries.
- `docs/design/cryengine_parity.md`: added `CRY-NETWORK-REMOTE-PREDICTION-IDLE-RECONCILE-001` with only source-derived + unit/focused + real production-server/production-client Linux loopback evidence.
- `docs/design/core_app_integration.md` and `docs/design/input_extended.md`: added the real-input/sim_step/context-tick distinction and completion behavior where remote movement is described.
- `docs/Implementation_Status.md`: appended implementation, TDD, task-scoped review, focused/repeat/mutation/sanitizer evidence and remaining gates.
- `docs/superpowers/plans/2026-12-17-prediction-server-step-reconciliation.md`: marked Task 1/2 steps and Task 3 Step 1 complete; recorded the controller-approved tick-10 fixture correction, true insertion wrap, bounded drain, deterministic self-test, and NULL-guard/rollback follow-up. Task 3 Steps 2–4 remain unchecked.

Current contract decisions copied from the accepted implementation and reports: insertion includes repeated input bytes and is atomic across ring wrap; `(P,Q)` tracks confirmed input/simulation coordinates; same input inserts `S-Q`, one new input inserts `S-Q-1`; real `T` uses context `T+1` while idle `P` uses `P+1`; `S<Q` preserves newer history; reset replays only original input ticks strictly greater than the snapshot tick; completion requires last==acked and empty wire/predictor pending; counters measure actual successful work/fallbacks; the self-test is test-only; BRPI/BRPS/Snowflake/pin are unchanged.

Evidence was transcribed by run rather than normalized to a single idle count. The ordinary observations include 8.22-second focused 6/6 with idle 507/reconciles 540, the fifth additional repeat with idle 509/reconciles 542, and final 8.09-second focused 6/6 with idle 566/reconciles 599. Controller acceptance remains Task 1 19/19 and final focused 6/6 in 8.18 seconds. The final sanitizer observation has last=acked=27 and idle 781; the later ordinary/sanitizer guard-follow-up loopbacks passed in 0.79/0.86 seconds. Exact mutation counters, sanitizer direct counts, review IDs agent-896/897 and agent-899/900, and restoration hashes are now in `Implementation_Status.md` and the design records.

Pre-ledger `git diff --check` exited 0. Searches found only explicitly dated/staged zero-convergence history in the named documents. They also found `engine/apps/core_app/core_app_remote.h:129` still saying `same-tick snapshots skipped while inputs pend`; this is a stale current source comment, left unchanged because production edits are prohibited in this dispatch. It is recorded in `Implementation_Status.md` for an authorized follow-up and final-review triage.

Task 3 remaining gates: fresh whole-slice review, complete build/CTest (684 registered target), 3/3 final contracts, and remote delivery. Deferred Minor items remain the optional reset-filter/drain fault fixtures and pre-existing vendored-Lua `tmpnam` warning. No target-step scheduling, arbitrary-latency zero corrections, predicted rendering, general multiplayer, dynamic Cry, native-platform, cross-machine, or full-process Lua/core_app TSan claim was added. Documentation commit SHA and final command results are recorded in `task-3-report.md`.

## Documentation concern closure

Authorized follow-up changed comments only in `engine/apps/core_app/core_app_remote.h`. The current comment now states that predictor ticks are server simulation steps, repeated same-input snapshots insert server-reported idle steps instead of being deferred, and `predict_deferred` remains only for existing ABI/trace compatibility. Added field comments also state that `predict_idle_steps` counts successfully inserted/reconciled server-reported idle repetitions and `predict_timing_resyncs` counts authoritative resets for unprovable timing/history, excluding initial creation. No declaration, struct layout, counter behavior, or executable logic changed.

Pre-ledger `git diff --check` exited 0. Searching engine C/header comments for `same-tick snapshots skipped while inputs pend`, `snapshots skipped while inputs pend`, and `same-input-tick snapshots skipped` returned no matches. The header diff contains only the old comment removal and new comment lines. Commit SHA and post-commit verification are appended to `task-3-report.md`.

Task 3 documentation review: `agent-902` returned Spec compliant / Task quality Approved with no Critical/Important/Minor findings. The stale source comment was closed in `b1f4763a`. Runtime evidence remains supported by the linked task reports and controller focused runs; whole-slice review, complete CTest/final contracts and remote identity remain pending.
Task 3 documentation: complete (commits 973efe6..b1f4763, task review clean)


# Final whole-slice review fix wave

Base/HEAD: `b1f4763a1a3b6cdc561f0c6c5c03151a59291dbe` on authorized `master`. The pre-existing uncommitted Task 3 documentation acceptance above was preserved. Reviewer `agent-903` returned Ready to merge: With fixes with two Important findings. Both were verified against source and reproduced with test-first regressions before production edits. Full evidence is in `final-review-fix-report.md`.

Baseline commands `cmake --build build-predict -j16 --target test_break_prediction test_core_app_remote_driver core_app`, `./build-predict/test_break_prediction`, `./build-predict/test_core_app_remote_driver --prediction-context-self-test`, and `ctest --test-dir build-predict --output-on-failure -R '^test_core_app_network_remote_level_user_move$'` passed: 19/19, self-test exit 0, and real loopback 1/1 in 0.78 seconds.

## Important 1: actual first pending entry

Root cause: the one-new-input branch checked only wire `move_first_tick == T` and nonzero predictor pending count. After transient failure of `T` and successful prediction of `T+1`, it could acknowledge the `T+1` predictor entry as `T` and award exact/correction/convergence credit incorrectly.

Added the arithmetic fixture to the existing `core_app_remote_prediction_context_self_test`, retaining `(8,2)/(9,3)`, NULL guard, rollback and retry assertions. With `P=1,Q=7`, wire inputs 2/3, transient input-2 failure, and input 3 at step 8/context 4, input-2 BRPS at `S=8` must reset to authoritative `(2,8)`, count one timing resync and no exact credit, and replay only input 3 at step 9/context 4 with one pending input. A `CORE_APP_REMOTE_TESTING`-only callback override lets the real reset recreate the arithmetic predictor; production retains the physics callback.

RED build used the baseline target command and exited 0. Generic prediction stayed 19/19. Direct self-test exited 1 with the observed old behavior:

```text
first-pending self-test: result=0 calls=0 step=0 context=0 input=0 pending=0 pending_result=1 pending_tick=0 predicted_tick=8 confirmed=(2,8) reconciles=1 corrections=1 converged=1 timing_resyncs=0
```

The real-loopback CTest command exited 8, 0/1 at the existing self-test preflight before network launch, with those same counters. This is the required wrong exact behavior: one exact reconcile/correction/convergence, no timing resync/replay, and zero pending.

Fix: `remote_prediction_first_pending_matches` requires entry zero at `Q+1`, matching absolute-step metadata context `T+1`, and bytes equal to pre-ack `move_inputs[0]`; failure uses `remote_prediction_reset(...,true)`. Rebuilding with the baseline target command returned GREEN: generic 19/19, direct self-test exit 0, real loopback 1/1 in 0.85 seconds.

## Important 2: aliased insertion input

Root cause: backward input movement could overwrite a source pointer returned by `break_prediction_pending_input` before repeated-input commitment, storing bytes inconsistent with states computed earlier.

Strengthened the existing ring test without changing the 19-case registration: initial state 0/tick 6, real 1/2/4/8 at ticks 7–10, capacity 4, reconcile tick 8/state 3, then insert a borrowed pending-8 pointer once at index 0. Require bytes 8/4/8 at ticks 9/10/11, callback ticks 9–12 after future 16, state 39, and tick-11/state-23 reconcile with acknowledgement 3, no misprediction/replay, and only future 16 pending.

RED:

```bash
cmake --build build-predict -j16 --target test_break_prediction
./build-predict/test_break_prediction
```

Build exited 0; test exited 1:

```text
[16] inserted_steps_resequence_pending_history_and_reconcile_exactly ... FAIL: test_break_prediction.c:610: memcmp(pending, &eight, sizeof(eight)) != 0
=== Results: 18 passed, 1 failed, 19 total ===
```

The deterministic self-test simultaneously passed and real loopback passed 1/1 in 0.80 seconds.

Fix: after shape/index/capacity validation, copy `input_size` bytes into `u8 preserved_input[BREAK_PREDICTION_MAX_INPUT_BYTES]`; use preserved bytes for inserted callbacks and committed copies. No allocation or non-alias behavior change. Rebuilding `test_break_prediction test_core_app_remote_driver core_app` returned GREEN: generic 19/19, self-test exit 0, real loopback 1/1 in 0.82 seconds.

## Final focused and sanitizer evidence

Ordinary build:

```bash
cmake --build build-predict -j16 --target \
  test_break_prediction test_core_app_remote_driver core_app \
  test_core_app_net_transport test_core_app_runtime \
  test_core_app_remote_input test_break_prediction_session
```

Exit 0; only the pre-existing vendored Lua `tmpnam` link warning appeared. Direct outputs were prediction 19/19, self-test exit 0, transport 175/175, remote input 27/27, and prediction session 10/10.

Focused command:

```bash
ctest --test-dir build-predict --output-on-failure \
  -R '^(test_break_prediction|test_core_app_network_remote_level_user_move|test_core_app_net_transport|test_core_app_runtime|test_core_app_remote_input|test_break_prediction_session)$'
```

Result: **6/6 PASS**, 0 failures, 8.13 seconds. Final real-loopback counters: last=acked=33, reconciles=586, corrections=0, replayed=0, converged=1, failures=0, deferred=0, aligned=33, aligned_mispredicted=0, idle=553, timing_resyncs=0.

`build-aoi-asan` has Snowflake enabled and `-fsanitize=address,undefined -fno-omit-frame-pointer`. Built the same targets successfully. With `ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`, direct prediction was 19/19 and the deterministic self-test exited 0 without diagnostics. The same focused CTest selection under that environment was **6/6 PASS**, 0 failures, 11.18 seconds, including the real loopback and with no sanitizer/leak diagnostics. Sanitizer loopback counters: last=acked=33, reconciles=780, corrections=0, replayed=0, converged=1, failures=0, deferred=0, aligned=33, aligned_mispredicted=0, idle=747, timing_resyncs=0.

A post-documentation run that launched ordinary and sanitizer CTest lanes concurrently produced ordinary 6/6 GREEN but sanitizer 5/6: the loopback's pre-existing `client_x > 5` assertion saw 1.58 after only 25 produced/acknowledged inputs, with corrections=0, converged=1, failures=0 and timing_resyncs=0. Immediate isolated loopback rerun passed 1/1 in 0.85 seconds; the sequential sanitizer selection then passed 6/6 in 11.18 seconds with the final counters above. This concurrent-lane timing sensitivity remains an observed test concern; no scenario, assertion or unrelated scheduling code was changed.

## Self-review and remaining gates

- The first-entry helper checks existence, absolute step, absolute metadata slot/context and bytes before any idle insertion/reconcile; the original valid exact path and all rollback/retry assertions remain GREEN.
- The alias buffer uses the existing 4096-byte creation bound, is copied only after validation, and serves both callbacks and commits. INVALID/FULL do not read the source and FAILED still returns before ring/state commit.
- Existing hooks/counters/window/wire behavior remain intact. No production self-test hook was added. No BRPI/BRPS, Snowflake, scenario or geometry file changed.
- Removing the predicate restores the wrong exact RED; removing preserved-input commits restores the aliased-byte RED. No assertions were weakened.
- `git diff --check` is clean. Design and plan now specify both predicates/fixtures and retain Task 3 Step 2 unchecked pending scoped re-review.
- Optional Minor move-drain early-EOF/timeout coverage was not added. The concurrent-lane loopback position-threshold failure remains an observed timing-sensitive test concern despite isolated/sequential GREEN. The vendored Lua `tmpnam` warning remains unrelated. Complete build/CTest, final contracts and remote delivery are not claimed in this dispatch.

Final review fix wave: implementation and requested focused verification complete; scoped re-review and Task 3 final gates remain pending.


## Turn-move full-gate measurement correction

The controlled drain comparison recorded in `final-review-fix-report.md` showed that normal and drain-bypass runs both retained approximately 8:1 x/z movement, while their final-sample duration differed and both failed the old z cap. The correction is test-only: `test_core_app_remote_turn_move.cmake` requires at least 255 rotated samples, compares indices 0 and 254 instead of the connection's final sample, reports `255-sample window=0..254`, and documents why later idle frames are excluded from this direction measurement. Every rotated/no-unrotated-wire assertion and the original `moved_x > 5`, `moved_z < 3` checks remain unchanged. No production, BRPI/BRPS, Snowflake, scenario, or level-user convergence/drain assertion changed.

Ordinary `ctest --test-dir build-predict --output-on-failure -V -R '^(test_core_app_network_remote_turn_move|test_core_app_network_remote_level_user_move)$'` passed **2/2** in 1.61 seconds. Turn status: 552 total samples, window `x=0.984343588 -> 22.4075928`, `z=0.0105429534 -> 2.6884501`. Level-user status: applied=acked=33, reconciles=570, replayed=0, converged=1, deferred=0, aligned=33, idle=537, timing_resyncs=0.

`ctest --test-dir build-predict --repeat until-fail:20 --output-on-failure -R '^test_core_app_network_remote_turn_move$'` passed **20/20** in 15.62 seconds.

Snowflake ASan/UBSan with `ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1` passed the same two tests **2/2** in 2.02 seconds with no sanitizer/leak diagnostics. Turn status: 360 total samples and the same bounded endpoints `x=22.4075928`, `z=2.6884501`. Level-user status: applied=acked=33, reconciles=731, replayed=0, converged=1, deferred=0, aligned=33, idle=698, timing_resyncs=0.

Design/plan contain a short full-gate measurement correction note and retain complete verification as a separate pending gate. Full commands and actual outputs are appended to `final-review-fix-report.md`.


## Task 3 Steps 2–3 acceptance and final documentation synchronization

Whole-slice reviewer `agent-903` found two Important production defects. The single production fix wave `e593bee5fccd251645bfe4e0d7481a82bae91c72` added the first-pending identity predicate and bounded aliased-input preservation after genuine focused RED. Scoped reviewer `agent-905` confirmed both ADDRESSED with no new breakage. The exact branch now requires predictor entry zero at `Q+1`, absolute metadata/context `T+1`, and bytes equal to pre-ack `move_inputs[0]`; mismatch resets at `(T,S)`, replays only inputs `>T`, and awards no exact/convergence credit. Generic insertion preserves validated source bytes in bounded `BREAK_PREDICTION_MAX_INPUT_BYTES` storage for callbacks and repeated commits.

Final ordinary focused selection passed **6/6 in 8.13 seconds**, with loopback `last=acked=33 reconciles=586 corrections=0 replayed=0 converged=1 failures=0 deferred=0 aligned=33 aligned_mispredicted=0 idle=553 timing_resyncs=0`. Snowflake ASan+UBSan focused selection passed **6/6 in 11.18 seconds**, including real loopback/self-tests and no sanitizer/leak diagnostics, with `reconciles=780 idle=747` and the same other counters. These run-specific observations do not replace earlier idle counts.

The separate concurrent-lane observation remains: sanitizer once reached only 25 inputs and failed the pre-existing `client_x>5` threshold at `client_x=1.58000028`, with zero corrections/failures/timing resyncs and converged=1; isolated and sequential runs passed. Network timing sensitivity is not declared gone.

Controller's first full gate at `e593bee5` was **684 registered = 679 PASS + 4 configuration SKIP + 1 FAIL in 226.60 seconds**, failing `test_core_app_network_remote_turn_move`. The failure was reproducible isolated with `moved_z>3` and an approximately 8:1 x/z path. Controlled drain bypass failed too with the same approximate ratio, proving drain was not the sole cause and the final-sample measurement depended on variable connection duration.

Test-only correction `6ea4ebe04907cfa46e9843ac65a12f8fd189c84c` requires at least 255 rotated samples and measures indices 0/254 while preserving all wire and displacement assertions. Reviewer `agent-906` confirmed ADDRESSED with no new breakage. Ordinary turn/level passed **2/2 in 1.61 seconds**, turn **20/20 in 15.62 seconds**, and Snowflake ASan+UBSan turn/level **2/2 in 2.02 seconds** with no diagnostics. Bounded endpoints were `x=0.984343588 -> 22.4075928`, `z=0.0105429534 -> 2.6884501`. This measurement correction is explicitly separate from the two production Important fixes.

Controller then reran the full build and unfiltered CTest on clean committed code HEAD `6ea4ebe`: **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL in 235.65 seconds**. Skips were `test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported`, and `test_core_app_nm_symbol_missing_unsupported`. Final contracts passed **3/3 in 48.41 seconds**: `test_core_app_contract_compat`, `test_core_app_naming_contract`, `test_source_encoding`. `git diff --check` and `git status --short` were clean.

Updated `client_prediction.md`, `online_session_network.md`, `cryengine_parity.md`, `core_app_integration.md`, `input_extended.md`, `Implementation_Status.md`, the implementation plan, `final-review-fix-report.md`, and this ledger with the strengthened current contract, review distinction, exact observations, initial failure, test-only correction, and code-HEAD result. Plan Steps 2 and 3 are now checked. Step 4 (complete gates on the final documentation HEAD) and Step 5 (push/remote identity) remain unchecked. No production/test/Snowflake edits were made by this documentation dispatch, no tests were rerun, and no push or CI result is claimed. Optional move-drain EOF/timeout fixtures remain deferred Minor; tmpnam remains pre-existing. Full CryENGINE parity, arbitrary-latency correctness, dynamic Cry, native platforms, and cross-machine acceptance remain unclaimed.
