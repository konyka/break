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
