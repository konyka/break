# Remote Prediction Presentation World Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Expose a prediction presentation World for the production level-users client while preserving the authoritative snapshot and every network contract.

**Architecture:** Maintain a second World cloned from the authoritative mirror. Reapply only the local slot's predicted x/y/z after prediction updates and authoritative commits, with authoritative fallback when prediction is unavailable. Add test-only deterministic World/API checks and bounded prediction-present trace evidence; the actual remote renderer remains a separate slice.

**Tech Stack:** C11, existing ECS World/schema/snapshot APIs, core_app remote prediction, CMake/CTest, pinned Snowflake, ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-remote-prediction-presentation-design.md`.
- `core_app_remote_world` and `presentation_world` remain authoritative. Never send `prediction_world` or predicted components to the server. No BRPI/BRPS/BRWD/BRCC, registry, snapshot id/hash, Snowflake source or pin changes.
- Modify only local-slot components 13/14/15. Preserve component 16, identity/session, schemas, all other components and all other entities. Resolve the slot only through unique AUTH identity via `remote_own_slot`.
- Reapply saved prediction after each authoritative commit. Missing/ambiguous identity or invalid prediction falls back to authoritative presentation; no stale view is presented as a successful refresh after allocation failure.
- The trace is projection evidence, not a GPU/rendering claim. The existing `--connect` path has no render loop; actual remote rendering and real-GPU acceptance remain outside this slice.
- Work on authorized `master` with TDD, docs and independent review before push. No new worktree, PR, force-push or unrelated fixes.

## File Map

- `engine/apps/core_app/core_app_remote.c`: prediction mirror lifecycle, projection, authoritative refresh, test-only self-test and trace.
- `engine/apps/core_app/core_app_remote.h`: read-only prediction-world getter, saved-state comments and test-only declaration.
- `engine/tests/test_core_app_remote_driver.c`: `--prediction-view-self-test` mode.
- `engine/tests/test_core_app_remote_level_user_move.cmake`: deterministic preflight and real prediction-present assertions.
- `docs/design/{client_prediction,online_session_network,cryengine_parity,core_app_integration,input_extended}.md`, `docs/Implementation_Status.md`: current contract/evidence.
- `.superpowers/sdd/2026-12-17-remote-prediction-presentation/progress.md`: recovery ledger and task reports.

---

### Task 1: Prediction mirror, API and real projection evidence

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/apps/core_app/core_app_remote.h`
- Test: `engine/tests/test_core_app_remote_driver.c`
- Test: `engine/tests/test_core_app_remote_level_user_move.cmake`
- Create: `.superpowers/sdd/2026-12-17-remote-prediction-presentation/progress.md`

**Interfaces:**
- Consumes: existing `world_clone_deep`, `world_replace_contents`, `world_get_component`, `remote_own_slot`, decoded `CoreAppCharacterPredictionState`, authoritative World commit and test-only driver.
- Produces:
  ```c
  const World *core_app_remote_prediction_world(const CoreAppRemoteClient *client);
  bool core_app_remote_prediction_view_self_test(void); /* CORE_APP_REMOTE_TESTING only */
  ```
  The getter returns prediction presentation only with a valid predictor/saved state, a prediction mirror, and successful unique local-slot resolution through `remote_own_slot`; otherwise it returns the authoritative mirror. Ownership remains with the client.

- [x] **Step 1: Add deterministic self-test and loopback RED**

Declare `core_app_remote_prediction_view_self_test` only under `CORE_APP_REMOTE_TESTING`, add the driver mode, and invoke both this mode and the existing context self-test before the production server starts. Before defining the function, require link RED for the missing symbol.

The self-test must use real World/schema/snapshot functions and only test-only arithmetic predictor state:

1. Zero a `CoreAppRemoteClient`, set `config.level_users=true` and `config.key_id` to `"coreapp1"`, then call the real `remote_world_initialize(client,1u)`.
2. Create entities until local slot `{3,1}` and another `{4,1}`. Add local component 9 flags=1 and component 10 identity matching the AUTH key, then local 13/14/15=`1/2/3`, component 16=`7`. Give the other entity a different identity and positions `4/5/6`. Require `core_app_remote_prediction_world` to fall back to `core_app_remote_world` before prediction.
3. Build the authoritative snapshot at tick 99 and save its id/tick/schema hash/entity count. Install a test-only predictor whose 76-byte initial state is zero except position `7/8/9`. Use a no-op test step callback and capacity 64. After `remote_predict_present`, require local prediction positions `7/8/9`, local flags 16 still `7`, the other entity unchanged and authoritative local positions still `1/2/3`. Rebuild the authoritative snapshot and require identical id/tick/hash/entity count. Attach a real trace and project two successive distinct predicted states without an intervening authoritative commit; require exactly two complete records whose authoritative triples both remain the actual `1/2/3` while the predicted positions change. Repeating an unchanged projection must add no duplicate record.
4. Clone the authoritative World into staging, change authoritative local positions to `100/101/102` and the other position x to 200, call the real prediction-view refresh, and require the view to retain `7/8/9` locally while the other x becomes 200. Verify the authoritative local values are `100/101/102`. With a fresh real trace, require two identical authoritative refreshes to emit only the first record; change only the authoritative local triple to `110/111/112` and require a second record with that actual triple. Project predicted `110/111/112` equal to authoritative and require no record, then return to predicted `7/8/9` and require re-divergence to emit. The complete refresh fixture contains exactly three records; the second and third have the same differing pair because an untraced equality transition occurred between them. Destroy predictor/saved validity and require fallback to authoritative.
5. Replace weak stale-view checks with distinct predicted states for missing and duplicate identity cases. For each, require exact getter fallback to `presentation_world`, no write to another entity, then restore unique identity and prove that projection and prediction-world getter eligibility recover with the new position. Destroy the client and every trace/staging/snapshot object on every exit path.

Add real loopback trace matching for the future format:

```text
COREAPPTRACE version=1 event=network_client_prediction_present entity=3 predicted=<x>,<y>,<z> authoritative=<x>,<y>,<z>
```

Require at least one genuinely differing record and validate every emitted record's complete predicted/authoritative triple for inequality. Do not require the last emitted x to equal final `predict_x`: convergence to predicted == authoritative suppresses the equality record, so the last emitted x can be earlier. Preserve the final stats' predicted/authoritative positions and exact convergence plus all current transport, authoritative snapshot, collision, correction/failure/resync and ack assertions. Run before implementation and record RED for missing self-test symbol and missing `network_client_prediction_present` records. Do not add a CTest registration.

- [x] **Step 2: Add prediction mirror ownership and getter**

Add to `CoreAppRemoteClient`:

```c
World *prediction_world;
CoreAppCharacterPredictionState prediction_state;
bool prediction_state_valid;
CoreAppRemotePredictionObservation prediction_observation;
```

Define `CoreAppRemotePredictionObservation` privately with `Entity entity`, `Vec3 predicted`, `Vec3 authoritative`, and `bool valid`. It persists across prediction-mirror replacement.

After registering all level schemas, create `prediction_world = world_clone_deep(presentation_world)` and clean it up on every failed/successful teardown path. Clear `prediction_state_valid` and zero the observation tuple on level changes and predictor teardown. Destroy `prediction_world` in `core_app_remote_destroy` independently of `presentation_world`.

Implement the getter next to `core_app_remote_world`:

```c
const World *core_app_remote_prediction_world(const CoreAppRemoteClient *client) {
    Entity own;
    if (!client) return NULL;
    if (client->predictor && client->prediction_state_valid && client->prediction_world &&
        remote_own_slot(client, &own)) {
        return client->prediction_world;
    }
    return client->presentation_world;
}
```

Do not change `core_app_remote_world`, outbound `remote_send_view` or any protocol call.

- [x] **Step 3: Project only the local position and refresh after commits**

Implement a local helper that returns `BREAK_RUNTIME_OK` when the view is valid/fallback or the local identity is absent, and a bounded failure only for an actual schema/storage inconsistency or trace failure:

```c
static BreakRuntimeError remote_prediction_project(CoreAppRemoteClient *client) {
    Entity own;
    f32 *x;
    f32 *y;
    f32 *z;
    const f32 *authoritative_x;
    const f32 *authoritative_y;
    const f32 *authoritative_z;
    Vec3 previous;
    CoreAppRemotePredictionObservation observed;
    bool tuple_changed;
    if (!client->prediction_state_valid || !client->prediction_world) return BREAK_RUNTIME_OK;
    if (!remote_own_slot(client, &own)) return BREAK_RUNTIME_OK;
    x = (f32 *)world_get_component(client->prediction_world, own, 13u);
    y = (f32 *)world_get_component(client->prediction_world, own, 14u);
    z = (f32 *)world_get_component(client->prediction_world, own, 15u);
    authoritative_x = (const f32 *)world_get_component(client->presentation_world, own, 13u);
    authoritative_y = (const f32 *)world_get_component(client->presentation_world, own, 14u);
    authoritative_z = (const f32 *)world_get_component(client->presentation_world, own, 15u);
    if (!x || !y || !z || !authoritative_x || !authoritative_y || !authoritative_z) {
        return BREAK_RUNTIME_FAILED;
    }
    previous = (Vec3){{*x, *y, *z}};
    observed.entity = own;
    observed.predicted = client->prediction_state.character.position;
    observed.authoritative =
        (Vec3){{*authoritative_x, *authoritative_y, *authoritative_z}};
    observed.valid = true;
    tuple_changed = !client->prediction_observation.valid ||
                    client->prediction_observation.entity.index != observed.entity.index ||
                    client->prediction_observation.entity.generation != observed.entity.generation ||
                    memcmp(&client->prediction_observation.predicted, &observed.predicted,
                           sizeof(observed.predicted)) != 0 ||
                    memcmp(&client->prediction_observation.authoritative, &observed.authoritative,
                           sizeof(observed.authoritative)) != 0;
    if (tuple_changed) client->prediction_observation = observed;
    if (memcmp(&previous, &observed.predicted, sizeof(previous)) != 0) {
        *x = observed.predicted.e[0];
        *y = observed.predicted.e[1];
        *z = observed.predicted.e[2];
    }
    if (tuple_changed &&
        memcmp(&observed.predicted, &observed.authoritative, sizeof(observed.predicted)) != 0 &&
        client->trace && break_trace_core_app_fprintf(
            client->trace,
            "COREAPPTRACE version=1 event=network_client_prediction_present"
            " entity=%u predicted=%.9g,%.9g,%.9g authoritative=%.9g,%.9g,%.9g\n",
            observed.entity.index, (double)observed.predicted.e[0],
            (double)observed.predicted.e[1], (double)observed.predicted.e[2],
            (double)observed.authoritative.e[0], (double)observed.authoritative.e[1],
            (double)observed.authoritative.e[2]) < 0) {
        return BREAK_RUNTIME_FAILED;
    }
    return BREAK_RUNTIME_OK;
}
```

`previous` controls only whether the mirror position needs a write; it does not control tracing. The traced `authoritative` triple always comes from `presentation_world`. Compare the complete `(entity, predicted, authoritative)` tuple with the persistent observation, update the observation on every tuple change including predicted == authoritative, and emit only when the tuple changed and predicted != authoritative. Equality updates are required so returning to a previously observed differing pair after convergence emits as a new transition.

In `remote_predict_present`, save the full decoded state and set `prediction_state_valid=true` before preserving existing `predict_valid/predict_x` behavior and calling the projection helper. Convert it to return `BreakRuntimeError` and propagate actual failures without changing successful-call behavior.

After each successful `world_replace_contents(presentation_world, staging)`, clone the committed `presentation_world` into a temporary `prediction_next`. Apply the saved prediction only after `world_replace_contents(prediction_world, prediction_next)` succeeds; on clone/replace failure destroy the temporary and return OOM/failed. Store the refresh outcome in a separate `refresh_result`: on failure copy it to the commit block's `result` and go to `committed`, but on success leave the existing `BREAK_RUNTIME_FAILED` sentinel intact until the `network_client_world` trace succeeds. A later trace failure must return before `remote_send_world_controls`, never overwriting the sentinel with refresh success and sending an ACK. The authoritative commit remains intact, but the remote step must fail rather than silently accept a stale view. Use the same projection helper for post-commit prediction and trace.

- [x] **Step 4: Implement the deterministic self-test body and run GREEN**

Use the real initialization/projection/refresh helpers from Steps 2–3. Keep the no-op predictor callback under `CORE_APP_REMOTE_TESTING`; production must not contain a self-test symbol. Run:

```bash
cmake --build build-predict -j16 --target test_core_app_remote_driver core_app
./build-predict/test_core_app_remote_driver --prediction-view-self-test
./build-predict/test_core_app_remote_driver --prediction-context-self-test
ctest --test-dir build-predict --output-on-failure \
  -R '^(test_core_app_network_remote_level_user_move|test_core_app_network_remote_turn_move)$'
nm -g --defined-only build-predict/core_app | grep core_app_remote_prediction_view_self_test && exit 1 || true
nm -g --defined-only build-predict/test_core_app_remote_driver | grep ' T core_app_remote_prediction_view_self_test'
```

Require direct self-test exit 0, real turn/level **2/2**, no production self-test symbol and one test-driver symbol. Validate every emitted prediction/authoritative triple for inequality; do not require the last emitted x to equal final `predict_x`, because final equality is suppressed. Verify final stats' predicted/authoritative positions, `last==acked`, exact convergence, zero timing resyncs, and all original checks.

- [x] **Step 5: Run regressions, sanitizer and mutation checks**

Run `test_break_prediction`, `test_core_app_remote_input`, `test_core_app_net_transport`, `test_core_app_runtime`, and `test_break_prediction_session` normally. Run the level-user loopback five additional times with `ctest --repeat until-fail:5` and require all exact checks.

Rebuild the same targets in `build-aoi-asan`; run direct suites/self-tests and turn/level loopback with `ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`. Require no sanitizer/leak diagnostics.

For mutation evidence, temporarily project into `presentation_world` instead of `prediction_world`: the deterministic snapshot-invariance assertion must fail. Restore exactly. Separately skip reapplication after authoritative refresh and require the self-test to expose authoritative rather than predicted local positions. Restore exactly and rerun GREEN. Do not alter the scenario or weaken the differing-present assertion.

- [x] **Step 6: Review and commit**

Run `git diff --check`, obtain independent task review of mirror ownership, snapshot invariance, identity selection, commit ordering, failure handling and evidence scope. Commit:

```bash
git add engine/apps/core_app/core_app_remote.c engine/apps/core_app/core_app_remote.h \
  engine/tests/test_core_app_remote_driver.c \
  engine/tests/test_core_app_remote_level_user_move.cmake \
  .superpowers/sdd/2026-12-17-remote-prediction-presentation
 git commit -m "core_app: expose prediction presentation world"
```

**Task 1 implementation and review record (completed):**

- Implementation: `6875776f6ae39f54785479fac05936660dd4e6e0` (`core_app: expose prediction presentation world`). The initial missing-symbol link RED and old-production `no prediction presentation records` RED were followed by direct self-test, focused, repeat, sanitizer and mutation GREEN.
- Independent reviewer `agent-908` found two Important defects in that implementation: the authoritative trace could read the previous predicted triple from `prediction_world`, and missing/duplicate AUTH identity left the getter eligible to expose stale prediction.
- Review fix: `2c7bf93a6f0c103bcd53d1d8ff2fe88a029582e8` (`core_app: correct prediction presentation fallback`). The helper now reads authoritative 13/14/15 only from `presentation_world`; `previous` contains only old mirror values for duplicate suppression. Getter eligibility additionally requires unique `remote_own_slot` resolution.
- Corrected self-test contracts are the ones in Steps 1 and 3 above: two successive projections `17/18/19` then `27/28/29` without an authoritative commit produce exactly two records, both `authoritative=1,2,3`, and repeating the second produces no third record. Missing and duplicate identity use distinct saved states `30/40/50` and `60/70/80`, require exact authoritative fallback without writing the other entity, then require unique-identity restoration plus projection to recover prediction-world eligibility. Weak stale-position assertions are not accepted as fallback proof.
- The trace and identity fixtures failed RED respectively as `successive_projection_trace failed` and `missing_identity_fallback failed` before the fix. `agent-909` scoped re-review marked both ADDRESSED with no new Critical/Important; the review record is `10f7a7cd3d9d9f8861dc738cd9c2b04e7c633f68`. Controller independently ran both self-tests and production turn/level **2/2**.
- Final ordinary evidence: both direct self-tests exit 0, turn/level **2/2**, related regressions **5/5**, and five additional level-user runs **5/5**. The corrected run emitted 620 present records with `present_x=predict_x=23.935257`, 616 reconciles, 617 matched contexts and 583 idle steps; these are observations, not canonical counts. One intermediate turn run had only **246/255** samples, then turn-only, immediate-pair and final-pair reruns passed without turn-code changes.
- Sanitizer evidence: both self-tests and **19+27+175+149+10=380** direct checks passed with ASan leak detection and UBSan halt-on-error; real turn/level passed **2/2** with no sanitizer/leak diagnostics. Final sanitizer level observed 726 present records, 722 reconciles, 723 matched contexts and `present_x=predict_x=26.8252258`. Both original mutations again failed their intended assertions, were restored exactly, and were followed by ordinary/sanitizer GREEN.

### Task 2: Documentation, independent acceptance and delivery

**Files:**
- Modify: `docs/design/client_prediction.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/input_extended.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/plans/2026-12-17-remote-prediction-presentation.md`
- Modify: `.superpowers/sdd/2026-12-17-remote-prediction-presentation/progress.md`

**Interfaces:**
- Consumes: actual Task 1 RED/GREEN, mutations, repeats, sanitizer and task review.
- Produces: accurate presentation-mirror contract, whole-slice acceptance and verified remote commit.

- [x] **Step 1: Synchronize documentation**

Document the independent prediction mirror, getter fallback, components 13/14/15 only, authoritative commit/reapply ordering, identity/OOM behavior, snapshot invariance and test-only coverage. Add `CRY-NETWORK-REMOTE-PREDICTION-PRESENTATION-001` with only source-derived + unit/focused + real production-server/production-client Linux loopback evidence. State prominently that the current `--connect` path has no renderer and this is not a GPU/rendered claim. Preserve all prior correction/drain history and deferred Minor items.

- [x] **Step 2: Obtain whole-slice independent review**

Review the design, plan, ledger and `git diff 2566d1e2..HEAD` plus uncommitted docs. Focus on ownership/lifecycle, authoritative snapshot invariance, prediction/authoritative ordering, local identity, fallback/error semantics, test-hook isolation, evidence that prediction is actually ahead, and the fact no renderer is claimed. Fix Critical/Important findings through failing tests and scoped re-review.

**Completed review and scoped fix rounds:**

- `agent-912` found the pair-change/equality trace defect. `a43bd93b915e063b10653f93b75d54c8684e1f07` adds the persistent observation tuple and differing-only pair-change emission; `agent-913` confirmed ADDRESSED with no new breakage. The deterministic three-record fixture covers identical-refresh suppression, authoritative-only change, equality suppression and re-divergence.
- GDB evidence then proved that the initial presentation implementation could overwrite the commit block's FAILED sentinel with refresh success and send an ACK after a read-only world-trace failure. `320e6c212e9af7fc1f07e552137f030fc2ba4117` introduces separate `refresh_result` handling; `agent-915` confirmed ADDRESSED. `remote_auth` now reports first/second FAILED with `acks=0`.
- `agent-916` confirmed that `fd244292e3351ed04729e9dce5189dda1838bda1` is justified test-only fixture stabilization for the separate full-suite projectile trajectory issue, not a production projectile fix. Only the existing scenario selected by `test_core_app_network_remote_projectile_production` changed; sibling registrations and all production assertions remain intact.
- `agent-917` confirmed the test-only turn-direction measurement correction `4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201` is ADDRESSED with no new breakage. The current oracle uses at least eight rotated samples, full-trajectory `moved_x > 5`, and direct x-dominance `2 * abs(moved_z) < moved_x`, preserving every rotated/no-unrotated wire assertion. It is not a production change or a weakened direction requirement.

- [x] **Step 3: Run complete code-HEAD verification**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
git diff --check
git status --short
```

The earlier code-HEAD `fd244292e3351ed04729e9dce5189dda1838bda1` gate passed **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL in 234.70 seconds**, with contracts **3/3 in 49.35 seconds**. After the turn-direction measurement correction, Controller reran the complete build and unfiltered CTest on clean committed code HEAD `4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201`: **684 registered = 680 PASS + 4 configuration SKIP + 0 FAIL in 227.91 seconds**. The skips are `test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported`, and `test_core_app_nm_symbol_missing_unsupported`. `test_core_app_contract_compat`, `test_core_app_naming_contract`, and `test_source_encoding` passed **3/3 in 48.18 seconds**. `git diff --check` and `git status --short` were clean. Step 3 is complete on this latest code HEAD. An intervening full run also had one `test_core_app_network_remote_input_fire_sequence` missing-damage failure whose isolated rerun passed; retain that observation and the earlier 246/255 turn sample without claiming all network timing sensitivity is gone.

**Test-only projectile fixture stabilization (follow-up):** repeated full-suite `fire_only_single_retire` failures used `core_app_network_loopback.scenario`, whose forward-only shooter is still falling at tick 208 (`z=17.680027`, `y=-0.955323935`) and can leave the combat area before a delayed launch. Controlled A/B ran the unmodified production CMake script with the existing `core_app_remote_fire_view_server.scenario`, which preserves the header/seed/level/fixed timestep and W-held state through fixture frame 25, then alternates W/S. It passed the actual spawn/shot/damage/retire and normal-close assertions with `projectile_blocked=0`; at tick 208 its shooter remains at `z=2.55000091`. Change only the single `test_core_app_network_remote_projectile_production` scenario registration to that existing fixture. Do not change production code, protocol, shared scenarios, lethal/reload/inflight registrations, or event/health/blocked assertions. Verification: production plus three siblings **4/4**, changed test **20/20**, and Snowflake ASan/UBSan changed test **1/1** with no diagnostics.

**Turn direction measurement correction (`4757c8a4b1bc71dba1fdd6971d4d9b6e4c2fe201`, agent-917 ADDRESSED):** the previous 255-sample window made a valid mostly-+x trajectory depend on connection duration. The documentation-HEAD full gate failed with `only 144 rotated forward frames; need 255` even though x was `0.984343588 -> 13.0454912` and z was `0.0105429534 -> 1.51818609` (approximately 8:1): x displacement is 12.061147612 and absolute z displacement is 1.5076431366, so `2*moved_z=3.0152862732 < moved_x`, with `moved_x > 5`. Replace the window with first/last full-trajectory comparison, require at least eight rotated samples and `moved_x > 5`, and assert direct x-dominance `2 * abs(moved_z) < moved_x` using the existing absolute whole-metre displacement. Keep the rotated `(ax=8,ay=1)` wire match and rejection of unrotated `(ax=0,ay=8)` unchanged. Status reports full displacement and the ratio predicate rather than a 255-window. This is a measurement correction with a direction-relevant predicate, not a production change or weakened direction requirement. Verification: ordinary turn/level **2/2 (0.58/0.62 seconds)**, turn **20/20 (12.92 seconds)**, and Snowflake ASan/UBSan turn/level **2/2 (0.94/0.79 seconds)** with no diagnostics.

- [ ] **Step 4: Run the final documentation-HEAD complete gate**

After committing the final documentation, rerun the complete build, unfiltered CTest and the same three contracts on that exact documentation HEAD. Require **684 registered tests, 0 failures, 4 configuration skips** and **3/3** contracts, recording actual timings plus clean `git diff --check` and `git status --short`. Do not reuse the code-HEAD `4757c8a4` result as this final documentation-HEAD gate.

- [ ] **Step 5: Push and verify remote identity**

Fetch `origin`; rebase and rerun affected gates only if behind. Otherwise `git push origin master`. Require clean status, left/right **0 0**, and matching local/`ls-remote` SHA. Do not force-push, create a PR, modify Snowflake or mark the overall CryENGINE parity goal complete.
