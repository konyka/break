# Final whole-slice review fix report — server-step prediction

## Scope and result

Base/HEAD at dispatch: `b1f4763a1a3b6cdc561f0c6c5c03151a59291dbe` on authorized `master`. The pre-existing uncommitted Task 3 documentation-acceptance lines in `progress.md` were preserved.

Both Important findings from whole-slice reviewer `agent-903` were reproduced against the old implementation with focused regressions before either production fix. Both fixes are implemented and the requested ordinary and Snowflake ASan/UBSan checks are GREEN. The prediction executable remains at 19 cases and no CTest registration was added.

No worktree, PR, push, full-suite run, BRPI/BRPS change, Snowflake change, scenario change, or scenario-geometry change was made. Complete CTest/final contracts, scoped re-review, and remote delivery remain separate Task 3 gates and are not claimed here.

## Finding 1: exact reconciliation used the wrong pending input

### Verified root cause

`remote_predict_snapshot` previously accepted the one-new-input exact branch using only the wire-side `move_first_tick == T` and a nonzero predictor pending count. It did not establish that predictor entry zero represented `T`.

If prediction of real input `T` failed transiently and `T+1` subsequently succeeded, entry zero represented `T+1`. Reconciling `T` could then acknowledge/drop that entry and increment exact-reconcile, correction, and convergence counters for the wrong history.

The production fix is `remote_prediction_first_pending_matches` at `engine/apps/core_app/core_app_remote.c:828`, called from the exact branch at line 873. In addition to all prior conditions it requires:

- pending entry zero exists at simulation step `Q+1`;
- the metadata slot for that absolute step still names that step and has context `T+1`;
- entry-zero input bytes equal pre-ack `move_inputs[0]` for `T`.

A missing entry or any mismatch falls through to `remote_prediction_reset(client, T, S, state, true)`.

### Regression fixture

Added `remote_prediction_first_pending_self_test` inside the existing `CORE_APP_REMOTE_TESTING` section at `engine/apps/core_app/core_app_remote.c:946`. The existing public self-test hook invokes it after the original fixture; the original `(8,2)/(9,3)`, NULL-guard, rollback, and retry assertions remain present.

The arithmetic fixture initializes `P=1,Q=7`, confirmed input byte 1, and wire inputs 2/3 at ticks 2/3. It forces input 2's apply to fail, then applies input 3 successfully at step 8/context 4. Delivering input-2 BRPS at `S=8` must produce:

- one timing resync and no new exact reconcile, correction, replay-counter, idle, failure, or convergence credit;
- authoritative confirmed input/simulation coordinates `(2,8)` and the accepted state;
- only input 3 replayed at step 9/context 4;
- predicted state byte 43 from accepted byte 40 plus input 3;
- one pending real input at tick 9 with byte 3, while input 2 is retained as the confirmed-input bytes.

`remote_prediction_reset` recreates the predictor, so a callback override compiled only under `CORE_APP_REMOTE_TESTING` preserves the arithmetic callback across that real reset path. Production `core_app` does not compile the override and continues to install `remote_prediction_step_tick`.

### Genuine RED before the predicate

Build:

```bash
cmake --build build-predict -j16 --target test_break_prediction test_core_app_remote_driver core_app
```

Result: exit 0. The only link diagnostic was the pre-existing vendored Lua `tmpnam` warning.

Ordinary prediction binary:

```bash
./build-predict/test_break_prediction
```

Result: exit 0, `=== Results: 19 passed, 0 failed, 19 total ===`.

Deterministic self-test:

```bash
./build-predict/test_core_app_remote_driver --prediction-context-self-test
```

Result: exit 1. The regression observed the old wrong exact behavior directly:

```text
first-pending self-test: result=0 calls=0 step=0 context=0 input=0 pending=0 pending_result=1 pending_tick=0 predicted_tick=8 confirmed=(2,8) reconciles=1 corrections=1 converged=1 timing_resyncs=0
prediction context self-test failed: expected (8,2) and (9,3), exact accepted state, and no failure/timing resync
```

Thus the old code awarded `predict_reconciles=1`, `predict_corrections=1`, and `predict_converged=1`, performed no reset replay, and left zero predictor inputs pending.

Real-loopback command:

```bash
ctest --test-dir build-predict --output-on-failure -R '^test_core_app_network_remote_level_user_move$'
```

Result: exit 8, 0/1. The existing deterministic preflight failed with the same counters and stopped the script before network launch:

```text
0% tests passed, 1 tests failed out of 1
312 - test_core_app_network_remote_level_user_move (Failed)
```

The unmodified baseline before adding this regression had passed the same real loopback 1/1 in 0.78 seconds, the prediction binary 19/19, and the direct self-test with exit 0.

### GREEN after the predicate

Rebuilt with the same target command, then reran all three checks:

```text
./build-predict/test_break_prediction
  === Results: 19 passed, 0 failed, 19 total ===

./build-predict/test_core_app_remote_driver --prediction-context-self-test
  exit 0, no diagnostics

ctest --test-dir build-predict --output-on-failure -R '^test_core_app_network_remote_level_user_move$'
  100% tests passed, 0 tests failed out of 1
  Total Test time (real) = 0.85 sec
```

## Finding 2: insertion could overwrite an aliased input source

### Verified root cause

`break_prediction_insert_steps` used the caller's `input` pointer for inserted-step callbacks and again for repeated-input commits after moving existing inputs backward through the ring. The public API permits `input` to point into pending storage returned by `break_prediction_pending_input`.

In the ring fixture, pending 8 occupies physical slot 3. Backward movement first copies 8 to wrapped slot 0, then copies 4 into slot 3. That second copy changes the aliased source from 8 to 4 before the repeated input is committed. States were computed from 8 before movement, so the old code could store input 4 beside a state computed with input 8.

The production fix at `engine/src/network/break_prediction.c:115-153` declares bounded `u8 preserved_input[BREAK_PREDICTION_MAX_INPUT_BYTES]`, copies `input_size` bytes only after NULL/shape/index/capacity validation, and uses `preserved_input` for both inserted callbacks and committed repeated-input copies. It performs no allocation and leaves shifted-input handling, scratch-state transactionality, counters, and failure behavior unchanged. The public contract in `break_prediction.h` now explicitly permits pending-storage aliases.

### Regression fixture

Strengthened `inserted_steps_resequence_pending_history_and_reconcile_exactly` at `engine/tests/test_break_prediction.c:579` without adding a case or CTest registration:

1. Initial state 0/tick 6, capacity 4; apply real inputs 1/2/4/8 at ticks 7/8/9/10.
2. Reconcile tick 8 with server state 3, leaving head 2 and pending 4/8.
3. Obtain the insertion source directly from pending entry 1 (input 8) and insert it once at index 0 through that borrowed pointer.
4. Require repeated/shifted bytes 8/4/8 at ticks 9/10/11, callback ticks 9/10/11, and state 23.
5. Append future 16 at tick 12; require callback ticks 9–12 and predicted state 39.
6. Reconcile tick 11/state 23; require acknowledgement 3, no misprediction, replay count 0, confirmed state 23, predicted state 39, and only future 16 pending at tick 12.

### Genuine RED before alias preservation

Build:

```bash
cmake --build build-predict -j16 --target test_break_prediction
```

Result: exit 0. Running the old implementation against the new fixture:

```bash
./build-predict/test_break_prediction
```

Result: exit 1:

```text
[16] inserted_steps_resequence_pending_history_and_reconcile_exactly ...   FAIL: /home/timeshift/opensource/break/engine/tests/test_break_prediction.c:610: memcmp(pending, &eight, sizeof(eight)) != 0
=== Results: 18 passed, 1 failed, 19 total ===
```

The failing assertion is the inserted tick-9 byte: old code committed 4 instead of 8. During this RED stage the already-fixed deterministic self-test exited 0 and the full real loopback passed 1/1 in 0.80 seconds.

### GREEN after alias preservation

Rebuilt `test_break_prediction test_core_app_remote_driver core_app`, then reran all three checks:

```text
./build-predict/test_break_prediction
  === Results: 19 passed, 0 failed, 19 total ===

./build-predict/test_core_app_remote_driver --prediction-context-self-test
  exit 0, no diagnostics

ctest --test-dir build-predict --output-on-failure -R '^test_core_app_network_remote_level_user_move$'
  100% tests passed, 0 tests failed out of 1
  Total Test time (real) = 0.82 sec
```

## Final ordinary verification

Built the complete focused selection, including the test-only driver:

```bash
cmake --build build-predict -j16 --target \
  test_break_prediction test_core_app_remote_driver core_app \
  test_core_app_net_transport test_core_app_runtime \
  test_core_app_remote_input test_break_prediction_session
```

Result: exit 0. The only linker diagnostic was the pre-existing vendored Lua `tmpnam` warning.

Direct results:

```text
./build-predict/test_break_prediction                 19 passed, 0 failed, 19 total
./build-predict/test_core_app_remote_driver --prediction-context-self-test
                                                       exit 0
./build-predict/test_core_app_net_transport         175 passed, 0 failed, 175 total
./build-predict/test_core_app_remote_input           27 passed, 0 failed, 27 total
./build-predict/test_break_prediction_session        10 passed, 0 failed, 10 total
```

Focused CTest command:

```bash
ctest --test-dir build-predict --output-on-failure \
  -R '^(test_break_prediction|test_core_app_network_remote_level_user_move|test_core_app_net_transport|test_core_app_runtime|test_core_app_remote_input|test_break_prediction_session)$'
```

Result: exit 0, **6/6 PASS** in 8.13 seconds:

```text
test_core_app_remote_input                    Passed
test_core_app_runtime                         Passed
test_core_app_network_remote_level_user_move  Passed
test_core_app_net_transport                   Passed
test_break_prediction_session                 Passed
test_break_prediction                         Passed
100% tests passed, 0 tests failed out of 6
```

The final ordinary real loopback acknowledged all 33 produced inputs and retained exact convergence:

```text
move_last_tick=33 move_acked_tick=33 move_context_mismatched=0
predict_inputs=33 predict_reconciles=586 predict_corrections=0 predict_replayed=0
predict_converged=1 predict_failures=0 predict_deferred=0 predict_aligned=33
predict_aligned_mispredicted=0 predict_idle_steps=553 predict_timing_resyncs=0
```

## Snowflake ASan/UBSan verification

`build-aoi-asan/CMakeCache.txt` confirms `BREAK_ENABLE_SNOWFLAKE=ON`, `CMAKE_BUILD_TYPE=Debug`, and `CMAKE_C_FLAGS=-fsanitize=address,undefined -fno-omit-frame-pointer`.

Built the same focused targets:

```bash
cmake --build build-aoi-asan -j16 --target \
  test_break_prediction test_core_app_remote_driver core_app \
  test_core_app_net_transport test_core_app_runtime \
  test_core_app_remote_input test_break_prediction_session
```

Result: exit 0.

Direct checks with the required environment:

```bash
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_prediction
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_core_app_remote_driver --prediction-context-self-test
```

Results: prediction **19/19**, self-test exit 0, no sanitizer or leak diagnostics.

The real loopback and the same focused selection were then run together:

```bash
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-aoi-asan --output-on-failure \
    -R '^(test_break_prediction|test_core_app_network_remote_level_user_move|test_core_app_net_transport|test_core_app_runtime|test_core_app_remote_input|test_break_prediction_session)$'
```

Result: exit 0, **6/6 PASS** in 11.18 seconds, including `test_core_app_network_remote_level_user_move`. No AddressSanitizer, UndefinedBehaviorSanitizer, or leak diagnostic was emitted.

Final sanitizer loopback counters:

```text
move_last_tick=33 move_acked_tick=33 move_context_mismatched=0
predict_inputs=33 predict_reconciles=780 predict_corrections=0 predict_replayed=0
predict_converged=1 predict_failures=0 predict_deferred=0 predict_aligned=33
predict_aligned_mispredicted=0 predict_idle_steps=747 predict_timing_resyncs=0
```

### Additional fresh-run timing observation

A post-documentation verification launched the ordinary and sanitizer CTest selections concurrently. The ordinary selection passed 6/6 in 8.13 seconds. That concurrent sanitizer invocation passed 5/6 but failed the real loopback's authoritative-position threshold with `client_x=1.58000028`. Its trace had `move_last_tick=move_acked_tick=25`, `predict_corrections=0`, `predict_converged=1`, `predict_failures=0`, and `predict_timing_resyncs=0`; the smaller input stream did not satisfy the pre-existing `client_x > 5` assertion.

The identical sanitizer loopback immediately passed 1/1 in 0.85 seconds when rerun in isolation. The full sanitizer selection then passed 6/6 sequentially in 11.18 seconds, producing the final counters above. This records an unresolved timing-sensitive loopback observation associated with the nonstandard concurrent-lane run; no prediction defect was visible in that trace and no scenario, geometry, assertion, or unrelated scheduling code was changed.

## Self-review and mutation sensitivity

- Removing the new first-entry call restores the observed wrong exact RED. The valid original exact fixture still requires `(8,2)/(9,3)` and exact acceptance, while the wrong-entry fixture rejects mismatched context and bytes and verifies reset/replay. The helper also validates the absolute metadata step, preventing a modulo-slot alias from supplying a stale context.
- Removing the bounded source copy or using the original pointer for repeated commits restores the tick-9 `memcmp` RED. Both inserted callbacks and repeated commits use the same preserved bytes. Copying occurs only after all validation, so INVALID/FULL calls do not read the source and callback FAILED still returns before any ring/state commit.
- `BREAK_PREDICTION_MAX_INPUT_BYTES` is the existing creation-time upper bound, so the 4096-byte local buffer covers every valid predictor input without allocation. Non-aliased callers supply the same bytes and retain their prior behavior.
- Existing test hooks and counters were preserved. The only callback override is inside `CORE_APP_REMOTE_TESTING`; it exists to exercise the real reset path with arithmetic states and does not add a production API or production callback mode.
- The original NULL-client/NULL-predictor checks, insertion rollback byte comparisons, successful retry at `(10,2)`, and all prior 19 test registrations remain in place. No test assertion was weakened to obtain GREEN.
- Final loopbacks retain `predict_corrections=0`, `predict_converged=1`, `predict_failures=0`, `predict_deferred=0`, `predict_aligned_mispredicted=0`, and `predict_timing_resyncs=0`; the new fallback counter is exercised only by its deliberate deterministic mismatch fixture.
- `git diff --check` completed with no output. The scoped file list contains only the two production implementations/API contract, their existing test files/driver diagnostic, the design/plan, and this slice's report/ledger. No generated test logs or build outputs are staged for delivery.

## Remaining gates and unrelated known items

- Scoped re-review of these two fixes, complete build/CTest, final contracts, and remote delivery remain pending under Task 3; this dispatch intentionally ran only the requested focused checks.
- The optional move-drain early-EOF/timeout fixture was not added because the brief classifies it as optional Minor.
- The concurrent-lane loopback position-threshold failure described above remains an observed timing-sensitive test concern; the required isolated loopback and sequential focused selections pass.
- The vendored Lua `tmpnam` linker warning remains pre-existing and unrelated to these changes.


## Turn-move full-gate investigation after `e593bee5`

### Controlled drain comparison

The checkout began clean at `e593bee5fccd251645bfe4e0d7481a82bae91c72`. Saved `core_app_remote.c`, the remote driver, turn-move CMake test, and scenario under `build-predict/final-review-turn-drain-investigation/`. The pre-mutation `core_app_remote.c` SHA-256 was `297fabbe41b3bff63e9464b3499e93997a7769194663ddfe441135dce4f7f792`; the driver/test/scenario also had matching saved-copy hashes and no Git diff.

Current source was rebuilt and run with:

```bash
ctest --test-dir build-predict --output-on-failure -R '^test_core_app_network_remote_turn_move$'
```

The only temporary mutation replaced the body of `remote_move_drained` with `(void)client; return true;`. `core_app` and the turn-move test/assertions/scenario were otherwise unchanged. After rebuilding and running the same test, the saved original source was copied back immediately and the normal `core_app` target was rebuilt.

Both runs reached the endpoint assertion at `test_core_app_remote_turn_move.cmake:72`, which proves `server_rc=0` and `client_rc=0`; a nonzero result would have failed the earlier line-35 return-code gate. Both server traces also had `applied=33`, `accepted=33`, `apply_failed=0`, and `rejected=0`.

Current, unmodified behavior:

```text
CTest result: FAIL, z moved 5 m (0.0105429534 -> 5.88293982)
rotated samples: 558, first tick 367, last tick 924
first: x=0.984343588 z=0.0105429534
last:  x=47.9635086 z=5.88293982
actual moved_x=46.979165012 moved_z=5.872396867; x/z=7.999998311
integer assertion values: moved_x=47 moved_z=5
client: move_last_tick=33 move_acked_tick=33 move_character_x=20.8050766
prediction: reconciles=562 corrections=0 replayed=0 converged=1 failures=0
            deferred=0 aligned=33 aligned_mispredicted=0 idle_steps=529 timing_resyncs=0
```

Drain-bypass behavior:

```text
CTest result: FAIL, z moved 4 m (0.0105429534 -> 4.7443099)
rotated samples: 450, first tick 369, last tick 818
first: x=0.984343588 z=0.0105429534
last:  x=38.8544693 z=4.7443099
actual moved_x=37.870125712 moved_z=4.733766947; x/z=7.999997917
integer assertion values: moved_x=38 moved_z=4
client: move_last_tick=33 move_acked_tick=25 move_character_x=12.0333643
prediction: reconciles=451 corrections=0 replayed=0 converged=0 failures=0
            deferred=0 aligned=25 aligned_mispredicted=0 idle_steps=426 timing_resyncs=0
```

The bypass therefore shortened this sampled trajectory by 108 rotated samples and moved the last sample from tick 924 to 818, but did not change the test result: both runs failed `moved_z < 3`. The additional current-versus-bypass displacement was `x=9.109039300`, `z=1.138629920`, again with ratio `7.999999947`. Bypassing also intentionally lost drained convergence (`25/33`, `converged=0`) while retaining zero corrections, failures, and timing resyncs.

### Finding and fix location

The test's original commit `3bbddc0a9c4aae0660f2c8c47c92cb3572535ade` describes the contract as rotated input producing motion mostly along `+x`, with a representative 255-frame run ending at `x=22.41,z=2.69`. The test file has no later edits. Its regex selects every server `slot=0 ax=8 ay=1` frame and measures to the last one, so it includes repeated idle-input frames as well as the 33 real wire inputs; the fixed `moved_z < 3` value consequently measures connection/trajectory duration as well as direction.

The drain hypothesis is only partially supported: bypassing the gate shortened the sampled path, but the same assertion still failed. Movement remained x-dominant with the expected approximately 8:1 x/z ratio in both runs and across the drain-added suffix. Prediction remained exact, and there is no controlled evidence of a production direction or reconciliation defect.

The immediate failure mechanism is confirmed to be the test's variable last-idle endpoint combined with a fixed whole-metre z limit. The correct follow-up belongs in test measurement: use a semantically bounded active-input/fixed-sample window and directly check the intended x-dominant direction while retaining the rotated-wire and sufficient-x-displacement checks. Raising the z cap or changing production drain/reconciliation behavior would not address that measurement mismatch. This comparison does not establish which historical/scheduling difference makes even the bypass run longer than the original representative 255-frame run; no broader production mutation or bisection was performed.

### Restoration

`core_app_remote.c` matches its saved original byte-for-byte (`cmp` exit 0) with the original SHA-256 above, and the normal target rebuilt successfully. Driver/test/scenario files remained unchanged. Saved current/bypass traces are in the investigation directory under `build-predict`; no generated file or mutation is staged. No assertion or production behavior was permanently changed, and no commit or push was created for this investigation.


## Turn-move bounded-window correction and verification

Implemented the test-only correction established by the preceding controlled comparison. `test_core_app_remote_turn_move.cmake` now requires at least 255 rotated samples and selects sample indices 0 and 254 instead of the final sample in the connection. Its status line explicitly says `255-sample window=0..254` and still reports the total rotated-sample count. The comment records that later repeated idle frames must not make direction depend on connection/drain duration.

All rotated-wire and no-unrotated-input checks remain present. The original integer `moved_x > 5` and `moved_z < 3` assertions are unchanged, as are production logic, BRPI/BRPS, Snowflake, scenarios, and the exact level-user prediction/convergence/drain assertions. The existing full/isolated failures documented above are the RED evidence.

### Ordinary GREEN

Rebuilt `core_app` and `test_core_app_remote_driver`, then ran:

```bash
ctest --test-dir build-predict --output-on-failure -V \
  -R '^(test_core_app_network_remote_turn_move|test_core_app_network_remote_level_user_move)$'
```

Result: **2/2 PASS**, 0 failures, 1.61 seconds. Actual status output:

```text
production turned movement: 255-sample window=0..254 rotated_frames=552 x 0.984343588 -> 22.4075928 z 0.0105429534 -> 2.6884501
production level-user movement: strafes=621 applied=33 acked=33 x 0.899999976 -> 53.6849365 client_x=21.980278 contexts_matched=571 predicted=33 reconciles=570 replayed=0 converged=1 deferred=0 aligned=33 idle_steps=537 timing_resyncs=0 predict_x=21.980278
```

The turn window restores the original representative displacement while 552 total samples remain visible in the status. Level-user still drains all 33 inputs and converges exactly with zero timing resyncs.

Twenty-repetition command:

```bash
ctest --test-dir build-predict --repeat until-fail:20 --output-on-failure \
  -R '^test_core_app_network_remote_turn_move$'
```

Result: **20/20 PASS**, no failures, 15.62 seconds. CTest printed 19 repeated `Test #310 ... Passed` lines followed by the final `1/1 Test #310 ... Passed` line.

### Snowflake ASan/UBSan GREEN

Rebuilt `core_app` and `test_core_app_remote_driver` in `build-aoi-asan`, then ran:

```bash
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-aoi-asan --output-on-failure -V \
    -R '^(test_core_app_network_remote_turn_move|test_core_app_network_remote_level_user_move)$'
```

Result: **2/2 PASS**, 0 failures, 2.02 seconds, with no AddressSanitizer, UndefinedBehaviorSanitizer, or leak diagnostics. Actual status output:

```text
production turned movement: 255-sample window=0..254 rotated_frames=360 x 0.984343588 -> 22.4075928 z 0.0105429534 -> 2.6884501
production level-user movement: strafes=303 applied=33 acked=33 x 0.899999976 -> 26.6552277 client_x=26.6552277 contexts_matched=732 predicted=33 reconciles=731 replayed=0 converged=1 deferred=0 aligned=33 idle_steps=698 timing_resyncs=0 predict_x=26.6552277
```

The sanitizer turn run produced the same bounded endpoints from 360 total samples, directly demonstrating independence from later connection-duration variation. Level-user again retained exact convergence and drain behavior.

The design/plan notes record only the full-gate measurement issue and bounded-window correction. This was a focused test/docs correction; no complete CTest or remote-delivery claim is added.


## Scoped acceptance and controller full-gate closure

Whole-slice reviewer `agent-903` identified the two Important production defects. The single production fix wave is `e593bee5fccd251645bfe4e0d7481a82bae91c72`; scoped reviewer `agent-905` confirmed both wrong-pending-input reconciliation and aliased-input corruption **ADDRESSED**, with no new breakage. These are distinct from the later test-only turn-window correction.

Controller's first complete gate at `e593bee5` did not pass: **684 registered = 679 PASS + 4 configuration SKIP + 1 FAIL in 226.60 seconds**. The failure was `test_core_app_network_remote_turn_move`, reproducible in isolation with `moved_z > 3` despite an approximately 8:1 x/z trajectory. The controlled normal/drain-bypass comparison above showed the same failure and ratio in both modes, so drain was not the sole cause and the final-sample measurement depended on variable connection duration.

Test-only correction `6ea4ebe04907cfa46e9843ac65a12f8fd189c84c` requires at least 255 rotated samples and measures indices 0/254 while preserving the original `moved_x > 5`, `moved_z < 3`, and every rotated/no-unrotated-wire assertion. Scoped reviewer `agent-906` confirmed it **ADDRESSED** with no new breakage. Ordinary turn/level passed **2/2 in 1.61 seconds**, turn repetition passed **20/20 in 15.62 seconds**, and Snowflake ASan+UBSan turn/level passed **2/2 in 2.02 seconds** with no sanitizer/leak diagnostics. The bounded endpoint was `x=0.984343588 -> 22.4075928`, `z=0.0105429534 -> 2.6884501`.

Controller then reran the complete build and unfiltered CTest on clean committed code HEAD `6ea4ebe`: **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL in 235.65 seconds**. Skips were `test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported`, and `test_core_app_nm_symbol_missing_unsupported`. Final contracts `test_core_app_contract_compat`, `test_core_app_naming_contract`, and `test_source_encoding` passed **3/3 in 48.41 seconds**. `git diff --check` and `git status --short` were clean.

Task 3 Step 2 (whole-slice review and scoped re-reviews) and Step 3 (complete verification on code HEAD) are complete. Step 4 (the same complete gates on the final documentation HEAD) and Step 5 (push/remote identity) remain pending. No remote push or CI result is claimed. The separate concurrent-lane 25-input `client_x=1.58000028` observation remains documented above; all network timing sensitivity is not declared gone. Optional move-drain EOF/timeout fixtures remain deferred Minor, and the vendored-Lua `tmpnam` warning remains pre-existing.
