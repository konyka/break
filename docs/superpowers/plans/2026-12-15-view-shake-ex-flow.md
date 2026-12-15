# Camera:ViewShakeEx Flow Integration Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Register the existing CryENGINE `Camera:ViewShakeEx` behavior in `break_flow`, preserve v1/v2 assets, and verify it through the real core_app view system.

**Architecture:** Extend `BreakFlowNodeDesc` with explicit Ex parameters and introduce `BREAKFG` v3. Carry the destination port through the runtime event queue so Trigger, Frequency, and Stop activations reach `movie_view_shake_node_activate` unchanged apart from the existing Break execution-output convention. Reuse the established local-entity check, host synchronization, full-view rollback, and level-destruction reset.

**Tech Stack:** C11, CMake/CTest, existing `break_flow`, `movie_view`, `core_app`, ASan+UBSan.

## Global Constraints

- Use TDD: every production behavior starts with a test that fails for the stated reason.
- `BREAKFG` v1 uses 80-byte nodes, v2 uses 104-byte nodes, and v3 uses 132-byte nodes; all three must deserialize.
- Do not modify `movie_view_shake_node.c`; its Ex behavior already has focused tests.
- Preserve the neutral-role naming contract in `apps/core_app`.
- Keep the current Break execution-output convention for action nodes; the reference node has no output ports, so do not add Frequency/Stop outputs.
- Validate new work with normal and ASan+UBSan runs, mutation checks, a read-only review, and the two core_app compatibility contracts before pushing `master` without force-push.

---

### Task 1: Ex node schema and BREAKFG v3

**Files:**
- Modify: `engine/src/kernel/break_flow.h`
- Modify: `engine/src/kernel/break_flow_graph.c`
- Modify: `engine/src/kernel/break_flow_serial.c`
- Modify: `engine/tests/test_break_flow_graph.c`
- Modify: `engine/tests/test_break_flow_serial.c`
- Modify: `engine/assets/core_app/level.fg` (regenerate with `core_app_asset_bake`)

**Interfaces:**
- Produces `BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX = 15`.
- Produces execution inputs `BREAK_FLOW_VIEW_SHAKE_FREQUENCY_IN = 5` and `BREAK_FLOW_VIEW_SHAKE_STOP_IN = 6`; Trigger remains `BREAK_FLOW_EXEC_IN = 0`, and the existing action execution output remains port 1.
- Adds `j/k/l/m/n = distance/range_min/range_max/fade_in/fade_out`; `g` is sustain, `h` frequency, and `i` randomness.
- Adds `u32 view_shake_flags` and `i32 view_shake_preset`. Flag bits 0–1 are restriction (0–2), bit 2 selects current view, bit 3 is ground-only; values outside mask `0x0f` or restriction 3 are invalid.
- v3 offsets: 100=j, 104=k, 108=l, 112=m, 116=n, 120=flags, 124=preset, 128=reserved; the v2 fields remain at their existing offsets.

- [ ] **Step 1: Write graph and serialization tests first**

Add a test that creates an Ex node with non-default values, checks Trigger/Frequency/Stop port kinds and directions, serializes it, and expects version 3 and a 132-byte record. Deserialize and compare every new field. Add independent v1 and v2 byte fixtures to prove old links still begin at the correct offsets and new fields default to zero. Include a three-node/two-link golden with total size `48 + 3 * 132 + 2 * 24 = 492` bytes and an independently computed FNV-1a value.

```c
BreakFlowNodeDesc d = {0};
d.type = BREAK_FLOW_NODE_CAMERA_VIEW_SHAKE_EX;
d.g = -1.0f; d.h = 14.0f; d.i = 1.0f;
d.j = 2.0f; d.k = 1.0f; d.l = 30.0f;
d.m = 0.4f; d.n = 1.5f;
d.view_shake_flags = 0x0cu;
d.view_shake_preset = 2;
```

- [ ] **Step 2: Run the tests and verify RED**

Run: `make -j16 test_break_flow_graph test_break_flow_serial && ./test_break_flow_graph && ./test_break_flow_serial` in `build-predict`.
Expected: compilation fails because the enum, fields, and port constants do not exist.

- [ ] **Step 3: Implement schema and versioned serialization**

Validate all `j..n` values with `isfinite`, reject flags outside `0x0f` and restriction 3, accept all signed preset values so out-of-range presets retain the reference use-ports behavior. Write v3 and select node size with `switch (version)` for 80/104/132. Read v3-only fields only when version is at least 3, and check the reserved word at `node_size - 4`.

Regenerate the formal asset:

```bash
./core_app_asset_bake --output /home/timeshift/opensource/break/engine/assets/core_app
```

- [ ] **Step 4: Run graph, serialization, and asset tests**

Run: `./test_break_flow_graph && ./test_break_flow_serial && make -j16 test_core_app_assets && ./test_core_app_assets`.
Expected: all pass, including formal-assets-vs-fresh-baker and v1/v2 compatibility. Independently verify the new golden hash rather than copying it without checking.

- [ ] **Step 5: Commit the independently testable format slice**

```bash
git add engine/src/kernel/break_flow.h engine/src/kernel/break_flow_graph.c engine/src/kernel/break_flow_serial.c engine/tests/test_break_flow_graph.c engine/tests/test_break_flow_serial.c engine/assets/core_app/level.fg docs/superpowers/plans/2026-12-15-view-shake-ex-flow.md
git commit -m "flow: add view shake ex schema"
```

### Task 2: Ex runtime activation and rollback

**Files:**
- Modify: `engine/src/kernel/break_flow_runtime.c`
- Modify: `engine/tests/test_break_flow_runtime.c`

**Interfaces:**
- `BreakFlowEvent` gains `u32 target_port`; `enqueue` records the linked destination port. `fire` supplies `link->desc.target_port`, event posts use `BREAK_FLOW_EXEC_IN`, and delay continuation preserves the context port.
- The view-shake graph predicate recognizes both node types 14 and 15.
- Ex activation calls `movie_view_shake_node_activate(..., true, trigger, frequency, stop)` with exactly one activation flag derived from `context->target_port`.

- [ ] **Step 1: Add failing runtime tests**

Use the real `MovieViewSystem` and local `Entity` from the previous slice. Cover:
1. Trigger with custom angle, shift, sustain=-1, fade values, distance falloff, ground-only, and current view.
2. Frequency activation changes only the existing shake frequency and leaves amount/shift/fade fields unchanged.
3. Stop marks the same id interrupted, with no new shake.
4. Preset 2 overrides all custom parameter values, while an out-of-range preset uses the ports.
5. A later entity-action failure restores the complete view after an Ex trigger.

The frequency assertion is:

```c
ASSERT_FLOAT_EQ(active->shakes[0].frequency, 1.0f / 18.0f, 1e-6);
ASSERT_FLOAT_EQ(active->shakes[0].amount.x, original_amount_x, 0.0);
ASSERT_FLOAT_EQ(active->shakes[0].fade_in, original_fade_in, 0.0);
ASSERT_TRUE(active->shakes[0].updating);
```

- [ ] **Step 2: Build and run to verify RED**

Run: `make -j16 test_break_flow_runtime && ./test_break_flow_runtime`.
Expected: Ex is not accepted or the activation does not occur; no existing ViewShake test regresses.

- [ ] **Step 3: Implement destination-port propagation and Ex execution**

Add `target_port` to the event structure and update every enqueue call without changing FIFO, delay, or budget behavior. Map all Ex fields to `MovieViewShakeNodeInputs`, decode flags and preset, and choose activation from the destination port. Keep the existing local-entity comparison and full-view rollback.

- [ ] **Step 4: Run normal tests and mutations**

Run `./test_break_flow_runtime`; expect all tests to pass. Separately remove Frequency's `update_only` mapping, make Stop a Trigger, and remove Ex from the graph predicate. Each mutation must make a relevant test fail before restoring it.

- [ ] **Step 5: Commit the runtime slice**

```bash
git add engine/src/kernel/break_flow_runtime.c engine/tests/test_break_flow_runtime.c
git commit -m "flow: execute view shake ex nodes"
```

### Task 3: Real core_app Ex scenario and delivery

**Files:**
- Modify: `engine/tests/test_core_app_runtime.c`
- Modify: `docs/design/movie_sequence.md`
- Modify: `docs/design/flow_graph.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Reuse `core_app_movie_user_view_id`, `break_flow_runtime_set_view_shake_host`, and the existing AreaEnter event key 1001; no new production API is required.

- [ ] **Step 1: Add a failing real-level test**

Extend the temporary asset helper to emit Event 1001 → Ex Trigger → delay 5 ticks → Ex Frequency → delay 5 ticks → Ex Stop. Use a strong visible shift, run the real `core_app_run` with Movie XML and `event=view` tracing, and compare against the no-shake graph. Assert identical pre-trigger traces, visible post-trigger displacement, and a much smaller residual after Stop plus its 0.5-second fade. Require exactly one complete view line per tick and clean all temporary files before the final assertion.

- [ ] **Step 2: Verify the integration test is RED**

Run `make -j16 test_core_app_runtime && ./test_core_app_runtime`.
Expected: the new scenario either cannot load the Ex graph or produces no Ex-driven displacement. Do not weaken the trigger or trace assertions.

- [ ] **Step 3: Make only the integration corrections exposed by the test**

The expected implementation should need no new production code beyond Tasks 1–2. If it fails, diagnose the exact host/port/timing path and add a focused regression before changing production code.

- [ ] **Step 4: Run the full verification matrix**

Run the full build and `ctest -j8 --output-on-failure` in `build-predict`. Run the focused flow/movie/core_app/assets/editor/naming set with ASan+UBSan in `build-cry-asan`. Then run:

```bash
ctest -R 'test_core_app_contract_compat|test_core_app_ctest_config_contract' -j2 --output-on-failure
```

All must pass. Record any skipped tests and do not claim GPU, Windows, or macOS hardware validation that was not run.

- [ ] **Step 5: Update documents, review, and push**

Document v3 offsets, all activation paths, preset behavior, rollback, test counts, mutations, and unrun platforms. Request a read-only review and close Critical/Important findings. Finally:

```bash
git add engine/tests/test_core_app_runtime.c docs/design/movie_sequence.md docs/design/flow_graph.md docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "movie: integrate view shake ex flow nodes"
git fetch -q && git rebase -q origin/master && git push -q origin master
```
