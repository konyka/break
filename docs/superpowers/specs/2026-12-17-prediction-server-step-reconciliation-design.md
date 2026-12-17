# Prediction Server-Step Reconciliation Design

**Date:** 2026-12-17
**Status:** Selected under auto-continuation for a bounded TDD slice of the active CryENGINE parity goal

## Current gap

The production `--prediction --level-users` path already repeats the last consumed input on server idle frames and publishes BRPS v2 `(input_tick, sim_step, state)`. The production client predicts only newly produced inputs and interprets predictor ticks as input ticks. When its eight-input send window is full, the server continues stepping while the client adds no corresponding history entries.

The current client therefore reports correction clusters after idle frames and `predict_converged=0` in the real loopback. The earlier discarded attempt inserted idle steps according to client-local frames; it reduced some corrections but caused missing-context failures and still did not converge because client and server frame counts are not a shared clock. These facts are recorded in `client_prediction.md` §13 and `2026-12-14-character-prediction-idle-steps-design.md` §9.1.

The server behavior is source-derived from Cry `CNetPlayerInput`: each pre-physics update uses the current input, repeating the most recent input until an optional timeout (disabled by default). This slice addresses Break's client reconciliation of that behavior; it does not introduce a new wire protocol or claim dynamic Cry execution.

## Approaches

### A. Retroactive insertion of server-reported idle steps (selected)

Keep BRPI/BRPS and Snowflake unchanged. Interpret predictor ticks as server `sim_step` values. Continue predicting real local inputs immediately, but do not speculate about idle frames. When a BRPS arrives, use its input tick and simulation step to insert exactly the already-reported repeated-input steps into the pending history, then reconcile at `sim_step`.

This uses information the server already provides, preserves responsive prediction of real inputs, and handles both new-input acknowledgements and repeated snapshots for the same input tick. Missing mappings fall back to authoritative resynchronization rather than guessed correction.

### B. Target-step input scheduling

Version the input protocol so every input names a future simulation step, add server scheduling/late-input policy, and synchronize client/server clocks. This can coordinate future prediction precisely but changes wire behavior, queueing and responsiveness. It is a separate, larger design and is not required to correct already-reported history.

### C. Continue client-local idle prediction

This was already tried and rejected: local frame counts do not identify server idle counts, and idle contexts may not exist yet. It produces approximate behavior and avoidable failures, not parity.

## Existing interfaces and constraints

- `BreakPrediction` already stores a contiguous sequence of step states, supports tick-aware stepping, resynchronizes when the server is ahead, and performs transactional replay. Its tick need not be an input tick; the remote client can interpret it as `sim_step`.
- `core_app_remote.c` currently creates the predictor with capacity 64, calls `core_app_character_prediction_step_tick`, and maintains BRCC history separately. BRPS fingerprint matching already uses `input_tick + 1` as the state's collision-context tick, including idle states after that input.
- Networking continues through the existing TLS/AUTH/session/reactor and the pinned Snowflake source at `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`. No Snowflake source edit, socket replacement, message id, payload layout or registry change is allowed in this slice.
- Existing untracked files in the Snowflake checkout are unrelated and must remain untouched.

## Atomic repeated-step insertion

Add one generic operation to `BreakPrediction`:

```c
BreakPredictionResult break_prediction_insert_steps(
    BreakPrediction *p, u32 index, u32 count, const void *input);
```

Its contract is:

1. `index` is in `[0, pending_count]`; `count > 0`; `input` is non-NULL. Invalid shapes return `INVALID` without changing state.
2. `count > capacity - pending_count` returns `FULL` without changing state.
3. Insert `count` copies of `input` immediately before pending entry `index`. The first inserted tick is `confirmed_tick + index + 1`; all subsequent existing entries shift upward by `count` ticks.
4. The public API accepts an `input` pointer returned by `break_prediction_pending_input`. After shape/capacity validation, preserve `input_size` bytes in bounded `BREAK_PREDICTION_MAX_INPUT_BYTES` storage before any ring movement. Use those preserved bytes for inserted-step callbacks and committed repeated-input copies so backward movement cannot overwrite an aliased source. This adds no allocation.
5. Recompute the affected suffix using the existing tick-aware callback. The callback receives the inserted/shifted simulation ticks. No allocation occurs after predictor creation.
6. Build the new suffix in the existing scratch storage and commit inputs, states, count and statistics only after every step succeeds. A callback failure returns `FAILED` and leaves the complete prior history and statistics untouched.
7. Existing APIs keep their behavior for callers that never insert steps. `stats.inputs` continues to count `break_prediction_apply_input` calls, not synthetic repeated steps. Pending-input enumeration now documents that inserted repeated steps are included; the remote client's separate BRPI resend list remains the only source of wire inputs.

## Remote state model

The remote client tracks two distinct coordinates:

- `P`: last confirmed **input tick**;
- `Q`: last confirmed **simulation step**, also stored as the predictor's confirmed tick.

For every predicted step it also stores the collision-context tick and the absolute simulation step in bounded capacity-64 metadata. Context mapping is updated transactionally with insertion/reconcile; a failed operation cannot leave shifted metadata behind. A real input produced at input tick `T` uses context tick `T + 1`. A repeated step after last consumed input `P` uses context `P + 1`.

On producing a real local input, the client applies it at `break_prediction_predicted_tick() + 1`, not at its input tick. The separate input-tick list and eight-entry send window remain unchanged. If prediction is unavailable or stepping fails, networking continues and a later authoritative resynchronization rebuilds the prediction history; no input is dropped from the wire path.

## BRPS reconciliation rules

Only fingerprint-matched BRPS states enter this state machine. Let the new snapshot be `(T, S, state)` after the previous confirmed `(P, Q, _)`.

### Same input tick: `T == P`

Require `S >= Q`. Insert `S - Q` repeated copies of the last confirmed input before the first pending entry, with context `P + 1`, then reconcile at `S`. Zero inserted steps is a no-op. This replaces the old same-input-tick defer path: only actual reported server steps run, not a replay of every pending input on every repeated snapshot.

### One newly acknowledged input: `T == P + 1`

Require `S >= Q + 1` and a matching real pending input `T` at the start of the predictor's pending real-input sequence. Before choosing this exact branch, predictor pending entry zero must exist at simulation step `Q + 1`, its absolute-step metadata must have context tick `T + 1`, and its input bytes must equal the first pre-acknowledgement `move_inputs[0]` for `T`. If any part of this predicate fails, use `remote_prediction_reset(..., true)` instead of inserting or reconciling exactly. This prevents a later input from being consumed as `T` after `T` failed prediction transiently.

For a valid first entry, insert `S - Q - 1` copies of the input for `P` **before that real input**, with context `P + 1`, then reconcile at `S`. The inserted steps plus the real input for `T` are acknowledged; later unacknowledged inputs remain pending with shifted simulation ticks and their proper contexts.

### Missing or unprovable mapping

If simulation steps move backward (`S < Q`), ignore the prediction update and count `predict_failures`, preserving the current `(P, Q)` and complete prediction history; never rebuild from an older simulation step. For the other unprovable cases—input ticks skipping (`T > P + 1`), an expected real input being absent, last-confirmed input bytes being unavailable, required context missing, insertion exceeding capacity, or any step failing—do not claim an exact correction. Rebuild from the newest authoritative `(T, S, state)` and replay only locally pending inputs with input tick greater than `T`, in their original order, at successive later simulation ticks. Count a bounded timing resync; preserve wire delivery and stack/state validity. A later complete mapping can reconcile exactly again. A repeated/stale snapshot already rejected by the outer input-tick checks stays unchanged.

On initial creation and on resync, do not replay already acknowledged inputs: only pending inputs with input tick greater than the snapshot's `T` are applied. If the bytes of the last confirmed input are needed for future repeated steps but cannot be recovered, retain authoritative resync behavior until a new consumed input establishes them.

### Completion and counters

After every successful reconcile, update `P=T` and `Q=S`, retain the actual consumed input bytes for future repeats, and refresh predicted presentation state. `predict_converged` retains its existing meaning: no pending real inputs and byte-identical predicted/server state.

Append two diagnostic counters without changing existing counter meanings: `predict_idle_steps` counts actual server-reported repeated steps inserted, and `predict_timing_resyncs` counts fallbacks caused by unprovable timing/history. Existing `predict_inputs` counts real local inputs only; `predict_deferred` remains for compatibility but the same-input-tick defer path is removed. `predict_aligned` and `predict_aligned_mispredicted` retain the existing no-idle formula.

## Scenario-completion drain

A matched reconciliation can only report convergence when no real input is pending. The existing scenario run fills that window again whenever an acknowledgement frees a slot, then exits as soon as the input script is done; without a completion phase, the required zero-pending state is unreachable even when every reconciliation is exact.

After the existing input script (including fire acknowledgements) is done, the level-users client enters a bounded drain state. It stops creating new movement inputs, keeps resending only the existing unacknowledged window, and exits successfully only after `move_last_tick == move_acked_tick`, the wire pending list is empty, and the predictor has no pending real input. Active-scenario production and the eight-entry window are unchanged. The existing quit `io_timeout_ms` bounds this wait; timeout and early EOF cannot be converted into successful completion. This is acknowledgement draining, not a general rejected-input retry or a change to convergence semantics.

## TDD and acceptance

### Generic predictor tests

Extend the existing `test_break_prediction` executable from 16 to 19 cases:

1. Insert repeated steps before pending real inputs; verify tick-aware callback ticks, exact states, acknowledgement/replay and pending order after reconciliation. Obtain the inserted value directly from `break_prediction_pending_input` so the backward shift overwrites the aliased source across a ring boundary; require preserved repeated and shifted bytes as well as states.
2. Reject NULL, zero count, out-of-range index and capacity overflow with byte-identical history/statistics.
3. Force failure in both an inserted step and a shifted existing step; require complete rollback, no context/counter change, then a successful insertion and reconcile.

The aliased ring fixture starts at state 0/tick 6 with real inputs 1/2/4/8 at ticks 7/8/9/10 and capacity 4. Reconciling tick 8/state 3 leaves head 2 and pending 4/8. Insert pending 8 once at index 0 through its borrowed pointer: ticks 9/10/11 must contain 8/4/8, future 16 at tick 12 produces callback ticks 9–12 and state 39, and reconcile tick 11/state 23 acknowledges 3 with no misprediction/replay and only 16 pending. The unguarded implementation instead commits 4 for the inserted tick-9 input.

Remove only the insertion operation, its alias preservation, or its scratch-transaction commit discipline for narrow mutation RED, restore exactly, and rerun GREEN.

### Production loopback RED/GREEN

Strengthen `test_core_app_network_remote_level_user_move` without changing its scenario or transport:

- Require `predict_idle_steps > 0`, proving the existing window-full scenario actually exercised repeated server steps.
- Require `predict_timing_resyncs = 0`, `predict_failures = 0`, `predict_deferred = 0`, `predict_aligned >= 1`, and `predict_aligned_mispredicted = 0`.
- Require `predict_corrections = 0` for the complete, matched loopback stream and `predict_converged >= 1`. Do not merely decrement a counter: retain exact predicted/server state comparisons and collision-fingerprint checks.
- Preserve `apply_failed=0`, `send_failed=0`, `move_context_mismatched=0`, continuous server `ax=8` idle-run behavior, input acknowledgement and final authoritative/predicted position checks.

Add a deterministic context-mapping self-test to the existing `core_app_remote_test` variant, invoked by the same loopback CMake script without adding a CTest registration. It drives the real `remote_predict_snapshot` with `P=1, Q=7, T=2, S=9`: the inserted idle step at simulation step 8 must use context 2 (`P+1`), and the shifted real input at step 9 must use context 3 (`T+1`). A test-only callback records the actual `(sim_step,context_tick)` pairs instead of comparing identical BRCC bytes. This directly detects the `P+1`→`T+1` mutation and does not add a production hook or require a second network scenario.

Extend the same self-test with `P=1, Q=7`, confirmed input 1, and distinct wire inputs 2/3 at ticks 2/3. Fail input 2 transiently, then apply input 3 at simulation step 8/context 4. A BRPS for input 2 at `S=8` must take one timing resync, award no exact reconcile/correction/convergence credit, establish authoritative `(2,8)`, and replay only input 3 at step 9/context 4 with one real input pending. The reset path uses the arithmetic callback through an override compiled only into `core_app_remote_test`; the original `(8,2)/(9,3)`, NULL-guard, rollback and retry assertions remain intact.

Run the strengthened loopback before implementation and record the actual RED caused by missing idle reconciliation/counters. After implementation require ordinary and Snowflake+ASan+UBSan loopback GREEN with no sanitizer/leak diagnostics. Run repeated ordinary loopback iterations to detect timing-sensitive regressions; a single successful run is not proof of scheduling independence.

Run related prediction, core_app remote/transport/runtime and remote-input regressions, then independent review and full build/CTest. The current full registration is 684 tests; this slice adds cases inside existing executables and should preserve that count, which must be verified rather than assumed.

### Full-gate turn-movement measurement correction

The full gate exposed that `test_core_app_network_remote_turn_move` measured direction through a connection-duration-dependent final idle sample. At the bounded-window stage, the test required at least 255 rotated samples and measured sample 0 through sample 254 while retaining every wire assertion and the original `moved_x > 5` and `moved_z < 3` checks; production logic and scenarios were unchanged. A later 144/255 full-gate counterexample proved that this window was also duration-dependent. The current shared test contract, corrected by test-only `4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201` and reviewed by agent-917, instead requires at least eight rotated samples, first/last full-trajectory `moved_x > 5`, and direct x-dominance `2 * abs(moved_z) < moved_x`, preserving every rotated/no-unrotated wire assertion. This is a measurement correction, not a production change or weakened direction requirement.

## Documentation and scope

Update `break_prediction.h`, affected source comments, `client_prediction.md`, `online_session_network.md`, `cryengine_parity.md`, `core_app_integration.md`, `input_extended.md` where it describes remote movement, and `Implementation_Status.md`. Preserve earlier failed-attempt history, but mark the current behavior and evidence separately.

This closes the observed acknowledged-history idle-step mismatch for the existing production scenario. It does not schedule inputs against a future shared clock, guarantee zero corrections under snapshot loss or arbitrary latency, implement `sv_input_timeout`, draw predicted positions, or deliver generic multiplayer, dynamic Cry, cross-machine/native-platform or full-process Lua/core_app TSan acceptance. The overall CryENGINE parity goal remains active.
