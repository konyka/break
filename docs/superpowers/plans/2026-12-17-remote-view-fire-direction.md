# Remote View Fire Direction Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace automatic Chaser targeting in production remote-input fire requests with the existing integrated local view, while retaining authoritative server combat and existing identity gates.

**Architecture:** Compute the BRCF direction from local yaw/pitch and use the reference 2000 m probable-hit range. Keep snapshot identity/position validation and the server-origin path unchanged. Teach the production scenarios to aim with real mouse input, and independently verify both the request geometry and the resulting combat.

**Tech Stack:** C11, core_app remote input, BRCF/BRCE/BRPJ, Snowflake loopback, Python trace checks, CMake/CTest, ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-remote-view-fire-direction-design.md`.
- No automatic-target fallback, new aim-assist feature, protocol change, Snowflake source change or client-side damage authority.
- Yaw zero points +Z, positive yaw turns +X, positive pitch looks up. `rotate_yaw = -mouse_dx`; tick-1 X `-5.2412289849679565` produces +45 degrees.
- Keep unique snapshot User/Chaser identity and finite-position gates. The Chaser is not an automatic direction source.
- Work on the authorized `master` checkout; TDD, documentation and independent review are required before pushing.

---

### Task 1: Failing direction tests and implementation

**Files:**
- Modify: `engine/apps/core_app/core_app_remote_input.c:289-327`
- Test: `engine/tests/test_core_app_remote_input.c`
- Modify: `engine/tests/data/core_app_remote_fire_production.scenario`
- Modify: `engine/tests/data/core_app_remote_fire_jump_server.scenario`
- Modify: `engine/tests/data/core_app_remote_fire_crouch_server.scenario`
- Modify: `engine/tests/test_core_app_remote_fire_spread.py`
- Modify: `engine/tests/test_core_app_remote_input_fire.cmake:203-209`

**Interfaces:**
- Consumes: existing `CoreAppRemoteInput.view_yaw`, `.view_pitch`, snapshot validation and `BreakCombatFireRequest`.
- Produces: view-driven `request.direction` and `request.max_distance == 2000.0f`; unchanged sequence/level/view tick/origin/prediction handle and server-authoritative outcome.

- [ ] **Step 1: Write the direct failing test**

Add `view_rotation_drives_fire_direction` to `test_core_app_remote_input.c` and register it after `view_uses_identity_finite_direction_and_presentation_gates`:

```c
TEST(view_rotation_drives_fire_direction) {
    char path[512];
    ASSERT_STR_EQ(test_tmp(path, sizeof(path), "remote_view_fire_direction.scenario"), path);
    ASSERT_TRUE(write_text(path,
                           "core-app-scenario 1\nseed 1\nfixed-dt-ns 16666667\n"
                           "1 mouse-move 1 1\n2 key mouse-left 1\n2 key mouse-left 0\n3 quit\n"));
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    BreakCombatFireRequest request;
    bool ready = false;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 2u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    const double yaw = -0.00333 * 45.0;
    const double pitch = 0.00333 * 45.0;
    ASSERT_FLOAT_EQ(request.direction.e[0], sin(yaw) * cos(pitch), 1e-6);
    ASSERT_FLOAT_EQ(request.direction.e[1], sin(pitch), 1e-6);
    ASSERT_FLOAT_EQ(request.direction.e[2], cos(yaw) * cos(pitch), 1e-6);
    ASSERT_FLOAT_EQ(request.max_distance, 2000.0f, 0.0f);
    core_app_remote_input_destroy(input);
    remove(path);
}
```

Change the existing default-view `request.max_distance` expectation from `5.0f` to `2000.0f`. Run the direct test before production changes: the new test must fail because direction is still `normalize(chaser - user_eye)`, and the old range remains 5.

- [ ] **Step 2: Add the production RED fixture and checker**

In `core_app_remote_fire_production.scenario`, insert this before the other events and move the fire press/release from tick 120 to tick 30:

```text
1 mouse-move -5.2412289849679565 0
30 key mouse-left 1
30 key mouse-left 0
```

Keep `400 quit`. In `test_core_app_remote_fire_spread.py`, after parsing `origin`, `direction`, and `max_distance`, require:

```python
expected_direction = [math.sqrt(0.5), 0.0, math.sqrt(0.5)]
if any(abs(direction[i] - expected_direction[i]) > 1e-5 for i in range(3)):
    fail("BRCF direction %r is not the integrated +45-degree view" % direction)
if max_distance != 2000.0:
    fail("BRCF max_distance %g is not WEAPON_HIT_RANGE 2000" % max_distance)
```

Run `ctest --test-dir build-predict -R '^test_core_app_network_remote_input_fire_spread$' --output-on-failure` before changing `build_request`. The old auto-aim direction must fail the new checker even if the projectile hits.

- [ ] **Step 3: Implement view direction and scenario timing**

In `build_request`, retain the unique snapshot identity/position checks and origin, but replace the target-delta direction and range with:

```c
    const f64 cos_pitch = cos(input->view_pitch);
    Vec3 direction = vec3((f32)(sin(input->view_yaw) * cos_pitch),
                          (f32)sin(input->view_pitch),
                          (f32)(cos(input->view_yaw) * cos_pitch));
    if (!finite_vec3(origin) || !finite_vec3(target) || !finite_vec3(direction)) {
        return false;
    }
    out->direction = direction;
    out->max_distance = 2000.0f;
```

Keep encoding validation and all other request fields. Do not use the target to compute direction. `target` may remain solely as the existing finite snapshot validation.

Move jump space to tick 3 and crouch to tick 1, retaining forward input. Change the production vehicle seat-at-fire assertion from tick 120 to tick 60. Do not alter its tick-40 seat entry.

- [ ] **Step 4: Run GREEN and mutation checks**

Run the direct test and all remote-input production/peer tests:

```bash
make -C build-predict -j16 test_core_app_remote_input core_app test_core_app_remote_driver test_core_app_remote_peer
./build-predict/test_core_app_remote_input
ctest --test-dir build-predict -R '^test_core_app_(remote_input|network_remote_input_fire)' --output-on-failure
```

Expected: direct **26/26**, all selected CTest entries pass, health 93/impact 1 for each real production hit. Temporarily restore target-delta direction; require the new direct test and spread direction checker to fail. Restore view direction and rerun GREEN.

Commit with `remote: use integrated view for fire direction`.

### Task 2: Sanitizer, documentation and delivery

**Files:**
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/input_extended.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1's view-driven request and real production evidence.
- Produces: documented behavior, reviewed and pushed `master`.

- [ ] **Step 1: Run Snowflake+ASan+UBSan and focused regressions**

```bash
cmake --build build-aoi-asan -j16 --target test_core_app_remote_input core_app test_core_app_remote_driver test_core_app_remote_peer
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build-aoi-asan/test_core_app_remote_input
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ctest --test-dir build-aoi-asan -R '^test_core_app_(remote_input|network_remote_input_fire)' --output-on-failure
```

Require direct **26/26**, all selected real production/peer tests pass and no sanitizer/leak diagnostics. Record the scenario ticks and the exact 45-degree/range checks; do not claim a general target-selection system.

- [ ] **Step 2: Synchronize documentation**

Document the removal of automatic Chaser targeting, the yaw/pitch formula and sign, 2000 m range, snapshot gates, unchanged server authority, new scenario timings and mutation evidence. Update `items_weapons.md`, `online_session_network.md`, `input_extended.md`, `cryengine_parity.md`, `core_app_integration.md` and `Implementation_Status.md`. Keep the no-rendered-camera, no-physical-angular-velocity and no-dynamic-Cry boundaries explicit. Commit with `docs: record view-driven remote fire`.

- [ ] **Step 3: Complete verification and independent review**

Run a complete build and unfiltered CTest, expecting **682 tests, 0 failures, 4 configuration skips**, then the three final contracts. Request independent review of the coordinate/sign convention, 2000 m range, identity gates, authoritative server geometry, scenario independence and compatibility. Fix Critical/Important findings through failing tests before pushing.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not mark the overall CryENGINE parity goal complete.
