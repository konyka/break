# Stance Spread Input Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Feed held crouch/prone actions through core_app into the existing reference spread formula while leaving default shots, character physics and all wire formats unchanged.

**Architecture:** Extend the shared ActionMap with two held actions and compute `BreakKernelStance` in `core_app_simulation_intent`. Carry the value through `CoreAppCombatBinding` into `runtime_user_spread_state`; the existing full-spread function owns all multipliers and precedence.

**Tech Stack:** C11, Break ActionMap, `break_kernel_weapon_spread_full`, core_app combat, existing Snowflake production loopback, CMake/CTest, ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-16-stance-spread-input-design.md`. This is stance input to weapon spread only, not a stance/capsule/animation/speed subsystem.
- Append `CORE_APP_ACTION_CROUCH` and `CORE_APP_ACTION_PRONE`; preserve every existing enum index. Names are `crouch`/`prone`, local defaults `c`/`z`, prone wins when both are held. Zero-initialized stance means stand.
- Do not change existing full-spread precedence, network messages, Snowflake source, weapon damage/ammo, origin or event order. No dynamic CryENGINE or native-platform claims without execution.
- Work on the authorized `master` checkout. Use `build-predict` normally and `build-aoi-asan` for Snowflake+ASan+UBSan. Push only after final review and contracts.

---

### Task 1: Actions, binding and production spread

**Files:**
- Modify: `engine/apps/core_app/core_app_actions.{h,c}`, `engine/src/input/input_bindings.c`.
- Modify: `engine/apps/core_app/core_app_simulation.{h,c}`, `engine/apps/core_app/core_app.h`, `engine/apps/core_app/core_app.c`, `engine/apps/core_app/core_app_combat.c`.
- Test: `engine/tests/test_core_app_actions.c`, `engine/tests/test_input_bindings.c`, `engine/tests/test_core_app_combat.c`.
- Create: `engine/tests/data/core_app_remote_fire_crouch_server.scenario`.
- Modify: `engine/tests/test_core_app_remote_fire_spread.py`, `engine/CMakeLists.txt`, `.github/workflows/ci.yml`, `engine/tests/test_ci_execution_semantics.cmake`.

**Interfaces:**
- Consumes: existing `CoreAppAction`, `CoreAppMoveIntent`, `CoreAppCombatBinding`, `runtime_user_spread_state`, `break_kernel_weapon_spread_full`.
- Produces: `CORE_APP_ACTION_CROUCH`, `CORE_APP_ACTION_PRONE`; `CoreAppMoveIntent.stance`; `CoreAppCombatBinding.user_stance`; runtime stance returned to `BreakCombatSession`.

- [ ] **Step 1: Add failing action and runtime tests**

Add `stance_defaults_and_named_rebind` to `test_core_app_actions.c` and register it:

```c
TEST(stance_defaults_and_named_rebind) {
    BreakKernelActionMap *map = break_kernel_action_map_create();
    ASSERT_NOT_NULL(map);
    ASSERT_EQ(core_app_actions_bind(map, NULL), BREAK_KERNEL_OK);
    InputState input;
    memset(&input, 0, sizeof(input));
    input_set_key(&input, 'c', true);
    input_set_key(&input, 'z', true);
    BreakKernelActionValue values[CORE_APP_ACTION_COUNT];
    ASSERT_EQ(break_kernel_action_map_eval(map, &input, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(values[CORE_APP_ACTION_CROUCH].down);
    ASSERT_TRUE(values[CORE_APP_ACTION_PRONE].down);
    InputBindings override;
    const char *text = "version 1\nprone key x 0 1\n";
    ASSERT_TRUE(input_bindings_parse(text, strlen(text), &override, NULL, NULL));
    ASSERT_EQ(core_app_actions_bind(map, &override), BREAK_KERNEL_OK);
    input_set_key(&input, 'z', false);
    input_set_key(&input, 'x', true);
    ASSERT_EQ(break_kernel_action_map_eval(map, &input, values, CORE_APP_ACTION_COUNT),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(values[CORE_APP_ACTION_PRONE].down);
    break_kernel_action_map_destroy(map);
}
```

Extend shipped-text tests to include `crouch`/`prone`, action count 13 and expected `c`/`z` codes. In `test_core_app_actions.c`, append `c`/`z` to `default_keys`, grow `states` to 17, move pad-button cases to 11–13 and axis cases to 14–16.

Add `runtime_spread_state_reports_crouch_and_prone` to `test_core_app_combat.c`, using the same `RuntimeFixture` as the vehicle-seat test:

```c
CoreAppCombatBinding binding = {
    .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
    .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL
};
ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
BreakCombatSpreadState state;
BreakKernelSpreadInput input;
memset(&input, 0, sizeof(input));
const struct { BreakKernelStance stance; f32 expected; } cases[] = {
    {BREAK_KERNEL_STANCE_CROUCH, 1.5f * 0.85f},
    {BREAK_KERNEL_STANCE_PRONE, 1.5f * 0.75f},
    {BREAK_KERNEL_STANCE_STAND, 1.5f}
};
for (u32 i = 0u; i < 3u; ++i) {
    binding.user_stance = cases[i].stance;
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_user_spread_state(fixture.runtime, &state));
    ASSERT_EQ(state.stance, cases[i].stance);
    input.stance = state.stance;
    f32 spread = -1.0f;
    ASSERT_EQ(break_kernel_weapon_spread_full(fixture.kernel, fixture.user, &input, &spread),
              BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread, cases[i].expected, 1e-6f);
}
runtime_fixture_destroy(&fixture);
```

Run `make -C build-predict -j16 test_core_app_actions test_core_app_combat`; expect missing action enum and `user_stance` compile errors.

Create `core_app_remote_fire_crouch_server.scenario`:

```text
core-app-scenario 1
seed 12648430
fixed-dt-ns 16666667
1 level
1 key w 1
100 key c 1
1500 quit
```

Register `test_core_app_network_remote_input_fire_crouch` beside the other remote-fire spread tests with `SERVER_SPREAD=1`, `SPREAD_CROUCH=1` and the new scenario. Pass `--crouch` to `test_core_app_remote_fire_spread.py`. In that script, reject `--crouch --in-air`, use multiplier `0.85` for crouch (instead of the normal 1.0), and print `crouch=<0|1>` in the result. Update CI registration/execution counts and semantic expectations from 59 to 60.

Run the real loopback before any production change: the computed deviation differs from the crouch expectation because runtime reports stand. Preserve this as the production RED.

- [ ] **Step 2: Implement actions and intent**

Append the two enum values and names. Add default `c`/`z` bindings and the same lines to `input_bindings_default_text()`. Keep all previous defaults and override merging.

Add `BreakKernelStance stance` to `CoreAppMoveIntent`, then compute:

```c
out->stance = values[CORE_APP_ACTION_PRONE].down ? BREAK_KERNEL_STANCE_PRONE
             : values[CORE_APP_ACTION_CROUCH].down ? BREAK_KERNEL_STANCE_CROUCH
             : BREAK_KERNEL_STANCE_STAND;
```

- [ ] **Step 3: Carry stance through combat binding**

Append `BreakKernelStance user_stance` after `vehicle_body` in `CoreAppCombatBinding` and to `CoreAppCombatRuntime`. In `app_network_publish`, evaluate `core_app_simulation_intent` with the current input frame and append `intent.stance` after `level->vehicle.chassis`. Append `runtime->user_stance` to the tick-local binding after `runtime->scene->shooter_vehicle`. Update the field during initial and same-level bind and return it from `runtime_user_spread_state` instead of the hard-coded stand.

- [ ] **Step 4: Verify and commit**

Run `test_core_app_actions`, `test_input_bindings`, `test_core_app_combat` and the existing core_app spread tests. Expect action tests 4/4 and combat 32/32 (one new test each), with default behavior unchanged. Commit with `combat: feed stance into weapon spread`.

### Task 2: Production crouch loopback, sanitizer and documentation

**Files:**
- Modify: `docs/design/items_weapons.md`, `docs/design/cryengine_parity.md`, `docs/design/core_app_integration.md`, `docs/design/input_extended.md`, `docs/Implementation_Status.md`.

**Interfaces:**
- Consumes: Task 1 stance flow and existing production spread checker.
- Produces: `test_core_app_network_remote_input_fire_crouch`; Snowflake selection count 60.

- [ ] **Step 1: Run GREEN and focused regressions**

After Task 1, run the crouch loopback and existing remote fire/spread/jump/vehicle tests. Require crouch 1/1 and existing tests 4/4, with client health 93 and server impact 1/blocked 0.

Run:

```bash
cmake --build build-aoi-asan -j16 --target test_core_app_combat core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_core_app_combat
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-aoi-asan \
  -R '^test_core_app_network_remote_input_fire_(crouch|spread|spread_jump|vehicle)$' \
  --output-on-failure
```

Expected: combat 32/32 and loopback 4/4, no sanitizer/leak report.

- [ ] **Step 3: Mutation check and documentation**

Temporarily restore `out->stance = BREAK_KERNEL_STANCE_STAND` in `runtime_user_spread_state`; require the component stance test and crouch loopback to fail. Restore the actual `runtime->user_stance` and rerun GREEN.

Document held-action semantics, prone priority, binding compatibility, exact multipliers, real production counts and scope limits in the four design/status documents. Commit with `docs: record stance spread input`.

### Task 3: Full verification, review and delivery

**Files:**
- Modify only review findings or verification records; production changes require a failing test first.

**Interfaces:**
- Consumes: committed implementation and focused evidence.
- Produces: reviewed and pushed `master`, clean worktree and matching local/remote SHA.

- [ ] **Step 1: Run complete verification**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)$' \
  --output-on-failure
```

Expected: **682 tests, 0 failures, 4 configuration skips**, final contracts 3/3. Check `git status` for generated files afterward.

- [ ] **Step 2: Independent review and fixes**

Request a read-only review of action index compatibility, prone priority, initial/same-level binding, existing spread precedence, real-loopback evidence and documentation. Critical/Important findings need a failing regression and fix before continuing. Record the verdict and remaining boundaries.

- [ ] **Step 3: Push and verify identity**

Fetch `origin`; rebase only if needed and rerun affected checks. Push `master`. Confirm empty `git status --porcelain`, `git rev-list --left-right --count origin/master...HEAD` of `0 0`, and `git ls-remote origin refs/heads/master` equal to local `HEAD`. Do not mark the overall CryENGINE goal complete.
