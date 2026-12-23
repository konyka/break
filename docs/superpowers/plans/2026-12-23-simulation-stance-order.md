# Simulation Stance Order Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make `core_app_simulation_intent` select crouch before prone when both actions are held, matching CryENGINE `FigureOutStance` instead of the current prone-first ternary.

**Architecture:** Change only the stance selection in the existing simulation intent function and its direct unit contract. Keep the shared ActionMap, `CoreAppMoveIntent`, combat binding, remote-input pitch logic, and all network formats unchanged; document the corrected behavior beside the existing historical notes.

**Tech Stack:** C11, existing `CoreAppSimulation`, `BreakKernelActionMap`, CMake/CTest, Clang ASan+UBSan.

Reference: `Game/GameDll/PlayerInput.cpp:779-792` checks `ACTION_CROUCH` before `ACTION_PRONE`; `OnActionProne` does not clear `ACTION_CROUCH`.

## Global Constraints

- No changes to movement, touch, jump, interact, animation, capsules, or stance validity guards.
- No changes to remote-input pitch clamps, weapon spread formulas, BRPI/BRCF/BRCE, or Snowflake.
- Preserve `crouch` alone → `BREAK_KERNEL_STANCE_CROUCH`, `prone` alone → `BREAK_KERNEL_STANCE_PRONE`, neither → `BREAK_KERNEL_STANCE_STAND`.
- The production edit must be preceded by an observed failure of the corrected both-held test on the unmodified production code.

---

### Task 1: Correct the both-held stance priority with TDD

**Files:**
- Modify: `engine/apps/core_app/core_app_simulation.c:80-82`
- Test: `engine/tests/test_core_app_runtime.c:1342-1359,7211`

**Interfaces:**
- Consumes: `core_app_simulation_intent(CoreAppSimulation *, const CoreAppInputFrame *, CoreAppMoveIntent *)` and the existing `c`/`z` held actions.
- Produces: `CoreAppMoveIntent.stance == BREAK_KERNEL_STANCE_CROUCH` whenever crouch is held, including when prone is also held.

- [x] **Step 1: Configure and verify the unmodified baseline**

Run:
```bash
cmake -S engine -B build-simulation-stance-order -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_TESTS=ON \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=OFF
cmake --build build-simulation-stance-order --parallel 6 --target test_core_app_runtime
./build-simulation-stance-order/test_core_app_runtime
```
Expected: the existing suite passes, including the old prone-first case. Record its total before changing the test.

- [x] **Step 2: Change only the test to the reference contract**

Rename `simulation_intent_prioritizes_prone_over_crouch` to `simulation_intent_prioritizes_crouch_over_prone` in both the test and `RUN_TEST` entry. Keep all setup and single-action assertions unchanged, but require the both-held result to be crouch:

```c
input_set_key(&frame.state, 'c', true);
input_set_key(&frame.state, 'z', true);
ASSERT_EQ(core_app_simulation_intent(sim.simulation, &frame, &intent), BREAK_RUNTIME_OK);
ASSERT_EQ(intent.stance, BREAK_KERNEL_STANCE_CROUCH);
```

Also add the inverse release check before releasing crouch: set `c=false` while keeping `z=true` and require `BREAK_KERNEL_STANCE_PRONE`. The existing final assertion then releases `z` and requires STAND.

- [x] **Step 3: Run the corrected test and verify behavioral RED**

Run:
```bash
cmake --build build-simulation-stance-order --parallel 6 --target test_core_app_runtime
./build-simulation-stance-order/test_core_app_runtime
```
Expected: compilation succeeds and only the both-held assertion fails because production returns `BREAK_KERNEL_STANCE_PRONE` where the corrected test requires `BREAK_KERNEL_STANCE_CROUCH`. Do not proceed on a fixture or compiler error.

- [x] **Step 4: Swap only the ternary operands**

Use exactly:
```c
out->stance = values[CORE_APP_ACTION_CROUCH].down ? BREAK_KERNEL_STANCE_CROUCH
             : values[CORE_APP_ACTION_PRONE].down ? BREAK_KERNEL_STANCE_PRONE
             : BREAK_KERNEL_STANCE_STAND;
```

- [x] **Step 5: Verify GREEN and the combat-adjacent regressions**

Run:
```bash
cmake --build build-simulation-stance-order --parallel 6 --target \
  test_core_app_runtime test_break_kernel_weapons test_break_kernel_projectile test_core_app_combat
ctest --test-dir build-simulation-stance-order --output-on-failure --no-tests=error \
  -R '^(test_core_app_runtime|test_break_kernel_weapons|test_break_kernel_projectile|test_core_app_combat)$'
```
Expected: 4/4 PASS. The corrected direct case verifies both-held crouch, prone-only after releasing crouch, and stand after releasing both.

- [x] **Step 6: Commit the focused fix**

```bash
git add engine/apps/core_app/core_app_simulation.c engine/tests/test_core_app_runtime.c \
  docs/superpowers/plans/2026-12-23-simulation-stance-order.md
git commit -m "core_app: select crouch before prone for simulation stance"
```

### Task 2: Documentation and delivery verification

**Files:**
- Modify: `docs/design/input_extended.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/plans/2026-12-23-simulation-stance-order.md`

- [x] **Step 1: Append the corrected contract**

State that `core_app_simulation_intent` now uses crouch > prone > stand for weapon spread, matching `FigureOutStance`; the remote-input crouch-first pitch clamp and the old prone-first notes are historical. Do not claim stance capsules, animation, movement-speed changes, ladder/held-entity guards, or a full stance state machine. Record the actual RED/GREEN evidence in `Implementation_Status.md`; do not prewrite remote CI results.

- [x] **Step 2: Run ASan+UBSan focused verification**

Configure `build-simulation-stance-order-asan` with `CMAKE_C_COMPILER=clang`, `ENGINE_USE_ASAN=ON`, and `ENGINE_USE_UBSAN=ON`. Build the same four targets and run:
```bash
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
ctest --test-dir build-simulation-stance-order-asan --output-on-failure --no-tests=error \
  -R '^(test_core_app_runtime|test_break_kernel_weapons|test_break_kernel_projectile|test_core_app_combat)$'
```
Expected: 4/4 PASS with no sanitizer/leak diagnostic.

- [x] **Step 3: Build all registered fuzzers and run full CTest**

Use the explicit target list already recorded in `docs/superpowers/plans/2026-12-23-remote-user-area.md` (the `EXCLUDE_FROM_ALL` targets are not built by default `all`). Then run:
```bash
ctest --test-dir build-simulation-stance-order --output-on-failure --no-tests=error -j6
```
Expected: the same 619 registrations as the baseline feature set: 615 PASS, four existing conditional SKIP, zero FAIL.

- [ ] **Step 4: Commit documentation and verify final HEAD**

Run the focused runtime/weapon/combat tests plus `test_status_ledger`, `test_repo_naming_contract`, `test_source_encoding`, `test_ci_execution_semantics`, `test_core_app_naming_contract`, `test_core_app_contract_compat`, and `test_core_app_ctest_config_contract` on the documentation HEAD. Run `git diff --check master...HEAD` and require a clean worktree.

```bash
git add docs/design/input_extended.md docs/design/core_app_integration.md \
  docs/design/ecs_snapshot_replication_aoi.md docs/design/cryengine_parity.md \
  docs/Implementation_Status.md docs/superpowers/plans/2026-12-23-simulation-stance-order.md
git commit -m "docs: record simulation stance order correction"
```

- [ ] **Step 5: Fast-forward and push master**

Confirm the main worktree is clean and at the slice base, use `git merge --ff-only simulation-stance-order`, verify the focused tests on the identical merged SHA, then `git push origin master`. Verify with `git ls-remote origin refs/heads/master`; do not force-push. Query actual CI and preserve NOT RUN/cancelled results honestly.
