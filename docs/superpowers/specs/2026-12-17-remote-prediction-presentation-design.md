# Remote Prediction Presentation World Design

**Date:** 2026-12-17
**Status:** Selected under auto-continuation for a bounded TDD slice of the active CryENGINE parity goal

## Current gap and scope decision

The production level-users client now predicts and reconciles its local character against BRPS simulation steps, including exact convergence and bounded completion drain. However, `remote_predict_present` only decodes the predicted state into diagnostic `predict_valid/predict_x` fields. The existing `presentation_world` remains an authoritative snapshot mirror; predicted positions do not enter any presentation-facing structure.

The current `--connect` path in `main.c` only opens/runs/destroys the remote client and writes a trace. It does not run a renderer or call `core_app_remote_world`. Therefore this slice cannot honestly claim completed remote GPU rendering. It delivers the missing **prediction presentation mirror and its read-only API**, with direct proof that it is distinct when prediction is ahead and that the authoritative mirror is unchanged. A later slice can connect that API to the actual remote render loop.

This is a decomposition, not a redefinition of “rendered”: the final render-loop and real-GPU acceptance remain open and are explicitly not claimed here.

## Approaches

### A. Independent prediction presentation mirror (selected)

Add a private `World *prediction_world` beside the existing authoritative `presentation_world`, plus `core_app_remote_prediction_world(client)`. Refresh it from authoritative commits and then reapply the current predicted state only to the local connection's slot. Return the authoritative mirror when prediction is unavailable.

This preserves the canonical baseline and outbound behavior while providing a real presentation-facing state for the later renderer. Existing World/schema ownership and deep-clone/replace primitives are reused.

### B. Overwrite `presentation_world` with predicted state

This would change the World used for authoritative snapshot IDs, hashes, baseline checks and `remote_send_view` cloning. It conflates predicted presentation with protocol truth and risks exposing local prediction as outbound state. Rejected.

### C. Implement the complete remote renderer now

The main remote path would need a new render loop, asset/entity presentation mapping and headless/GPU verification strategy. That is a separate larger feature. Deferring it avoids using a nominal trace or unused World write as a false rendering claim.

## Architecture and ownership

- Keep `core_app_remote_world` unchanged: it always returns the authoritative mirror used by existing snapshot and protocol tests.
- Add `World *prediction_world` to `CoreAppRemoteClient`, created from `world_clone_deep(presentation_world)` after the level's schemas/components are registered. It is destroyed before/with the authoritative mirror on teardown and replaced on level initialization.
- Add `const World *core_app_remote_prediction_world(const CoreAppRemoteClient *client)`. If a valid predictor and prediction mirror exist, return the prediction mirror; otherwise return the authoritative mirror. It never returns the outbound World and never grants ownership to the caller.
- Store the complete decoded `CoreAppCharacterPredictionState` and a validity flag privately whenever `remote_predict_present` succeeds. Existing public `predict_valid/predict_x` semantics remain unchanged.
- Resolve the local entity only through the existing `remote_own_slot`: exactly one live slot whose component 10 equals this client's AUTH key id. Missing or ambiguous identity leaves the view at authoritative state rather than selecting another player.

## Projection rules

1. Only components **13, 14 and 15** (position x/y/z) of the local slot are overwritten with `predicted.character.position`. Component 16 flags, identity, session, schemas, all other components and every other entity remain the authoritative values.
2. When prediction is applied or reconciled, decode the 76-byte state once, update diagnostics and project the position into `prediction_world`. Do not mutate `presentation_world`.
3. After each successful authoritative World commit, deep-clone the committed staging World into `prediction_world`, replace the old view atomically, then reapply the saved predicted state if valid. This refreshes other entities/components while keeping local prediction ahead where appropriate.
4. On level initialization/rebaseline, replace the prediction mirror from the new authoritative mirror and clear saved prediction state until a new predictor produces a state. On predictor absence or invalid saved state, the API falls back to authoritative presentation.
5. `remote_send_view` and all network encoding continue to use the authoritative `presentation_world`, never `prediction_world`. Prediction is not written back to the server, BRPI/BRPS/BRWD/BRCC, snapshot id/hash, registry or Snowflake.
6. Clone/allocation failures return the existing bounded `BREAK_RUNTIME_OOM`/failure result and destroy the temporary clone. No half-created prediction mirror is exposed. An authoritative commit that has already succeeded remains authoritative; a view-refresh failure fails the remote step instead of silently presenting a stale view as successful.

## Observable diagnostics

Emit a bounded `network_client_prediction_present` trace record when the projected local position differs from the authoritative local position. Include the entity index plus predicted and authoritative x/y/z. Emit only when the projected position or authoritative position changes; do not print a duplicate record every frame or expose a pointer.

The trace is evidence of actual projection, not a rendering assertion. Existing authoritative World/combat/prediction traces and counters remain unchanged. No new network statistics or protocol field is required for this slice.

## TDD and verification

### Deterministic test-only world/API coverage

Add a self-test in the existing `core_app_remote_test` variant and invoke it from the existing level-user loopback preflight without adding a CTest registration:

1. Initialize real remote World/schema state with a local slot and one other entity. Use a predicted state with different position bytes. Require the new API to project only local components 13/14/15 and preserve local flags, other components and the other entity.
2. Build authoritative snapshots before and after projection with the existing schema registry; require identical snapshot id/tick/hash/entity count. Verify `core_app_remote_world` still returns the original authoritative values.
3. Simulate an authoritative commit with another position; require the prediction view to refresh other data and reapply prediction. Clear prediction and require fallback to the authoritative mirror.
4. Use test-only arithmetic predictor state, not a production constructor or network injection. Production must export no self-test symbol.

### Real production loopback

Strengthen `test_core_app_network_remote_level_user_move` without changing scenario geometry or transport:

- Require at least one `network_client_prediction_present` record where predicted and authoritative positions differ, proving the existing window-full flow actually presents prediction ahead of the authoritative mirror.
- Require the final prediction-present x value to equal `predict_x` and final drain/convergence checks to remain exact.
- Preserve every authoritative snapshot, collision, correction/failure/resync, ack and position assertion.

Run the strengthened test before implementation and capture RED caused by the missing view/trace. Require ordinary and Snowflake+ASan+UBSan GREEN, with no sanitizer/leak diagnostics, plus repeated ordinary runs for timing sensitivity. Run related remote/prediction suites, independent review and the complete 684-test/3-contract gates.

## Documentation and limits

Update `client_prediction.md`, `online_session_network.md`, `cryengine_parity.md`, `core_app_integration.md`, `input_extended.md` and `Implementation_Status.md`, as well as affected source comments. Preserve the prior prediction-correction evidence and clearly separate this presentation-mirror milestone from the future remote render loop.

This slice does not deliver actual rendering, a real-GPU screenshot, a full remote presentation/entity mapping, predicted animation or weapons, target-step scheduling, arbitrary-latency guarantees, general multiplayer, dynamic Cry, native platforms or full-process Lua/core_app TSan. The long-term CryENGINE parity goal remains active.
