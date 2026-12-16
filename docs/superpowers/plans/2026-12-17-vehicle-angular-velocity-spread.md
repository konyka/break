# Vehicle Angular Velocity Spread Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Feed the linked vehicle's real physical angular velocity into the existing spread callback, without inventing character-body rotation.

**Architecture:** `runtime_user_spread_state` reads the currently linked `scene->shooter_vehicle` only when it resolves. All other cases remain zero; non-finite components fail the callback.

**Tech Stack:** C11, core_app combat, RigidBody physics, BreakKernel spread, CMake/CTest, ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-vehicle-angular-velocity-spread-design.md`.
- Use only the real linked body's `angular_velocity`; never derive it from view input or quaternion deltas.
- Invalid/no linked handle gives zero. Any non-finite component returns `BREAK_KERNEL_INVALID`.
- Do not alter vehicle firing/self-occlusion, recoil scheduling, stance, wire formats or Snowflake. Work on authorized `master` with TDD, documentation and independent review before pushing.

---

### Task 1: Linked-body angular velocity

**Files:**
- Modify: `engine/apps/core_app/core_app_combat.c`
- Test: `engine/tests/test_core_app_combat.c`

**Interfaces:**
- Consumes: existing `scene->shooter_vehicle`, `physics_body_resolve`, `RigidBody.angular_velocity` and `break_kernel_weapon_spread_full`.
- Produces: physical `BreakCombatSpreadState.angular_velocity` for the existing Session callback.

- [ ] **Step 1: Add the failing runtime test**

Register `runtime_spread_state_uses_linked_vehicle_angular_velocity` after `runtime_spread_state_reports_bound_vehicle_seat`. Use `runtime_fixture_init_projectile`, then recreate runtime with `transport.weapon_spread=true` and create a chassis via `physics_body_create`. Set `physics_body_resolve(fixture.physics, chassis)->angular_velocity = vec3(0.25f, -0.5f, 1.0f)`. Bind with `.user_in_vehicle=true` and `.vehicle_body=chassis`.

Require the state to contain the same vector. Independently require:

```c
BreakKernelSpreadInput input;
memset(&input, 0, sizeof(input));
input.in_vehicle = state.in_vehicle;
input.angular_velocity = state.angular_velocity;
f32 spread = -1.0f;
ASSERT_EQ(break_kernel_weapon_spread_full(fixture.kernel, fixture.user, &input, &spread),
          BREAK_KERNEL_OK);
f32 speed = sqrtf(0.25f * 0.25f + 0.5f * 0.5f + 1.0f);
f32 rotation = speed * 0.35f < 3.0f ? speed * 0.35f : 3.0f;
ASSERT_FLOAT_EQ(spread, 1.5f + rotation, 1e-6f);
```

Set one component to NaN and require `core_app_combat_user_spread_state` to return false. Restore the vector, rebind with `user_in_vehicle=false`, and require all components and the resulting base spread 1.5 to ignore the still-rotating chassis.

- [ ] **Step 2: Verify RED before implementation**

```bash
cmake --build build-predict -j16 --target test_core_app_combat
./build-predict/test_core_app_combat
```

Expected: **33 passed, 1 failed, 34 total** because the current callback returns zero angular velocity.

- [ ] **Step 3: Implement the narrow physical read**

After `memset(out, 0, sizeof(*out))`, preserve stance/seat assignment and add:

```c
if (runtime->scene && physics_body_handle_is_valid(runtime->scene->shooter_vehicle)) {
    const RigidBody *body = physics_body_resolve(runtime->physics,
                                                 runtime->scene->shooter_vehicle);
    if (body) {
        if (!isfinite(body->angular_velocity.e[0]) ||
            !isfinite(body->angular_velocity.e[1]) ||
            !isfinite(body->angular_velocity.e[2])) {
            return BREAK_KERNEL_INVALID;
        }
        out->angular_velocity = body->angular_velocity;
    }
}
```

Update the old comment to say independent character orientation is unavailable, but linked chassis angular velocity comes from the real RigidBody. Do not add binding fields or state history.

- [ ] **Step 4: Run GREEN and regressions**

```bash
./build-predict/test_core_app_combat
./build-predict/test_break_combat_session
ctest --test-dir build-predict -R '^test_core_app_(remote_input|network_remote_input_(fire|revive))' --output-on-failure
```

Expected: combat **34/34**, Session **57/57**, remote-input/revive **15/15**, with unchanged vehicle firing. Commit with `physics: use linked vehicle angular velocity`.

### Task 2: Sanitizers, documentation and delivery

**Files:**
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: physical callback implementation and direct evidence.
- Produces: documented provenance, independent review and pushed `master`.

- [ ] **Step 1: Run Snowflake+ASan+UBSan focused verification**

```bash
cmake --build build-aoi-asan -j16 --target \
  test_core_app_combat test_break_combat_session \
  test_core_app_remote_input test_core_app_remote_peer core_app test_core_app_remote_driver
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_core_app_combat
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_combat_session
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-aoi-asan -R '^test_core_app_(remote_input|network_remote_input_(fire|revive))' --output-on-failure
```

Require combat **34/34**, Session **57/57**, remote-input/revive **15/15**, with no sanitizer/leak diagnostics.

- [ ] **Step 2: Synchronize documentation**

Record the real `RigidBody.angular_velocity` provenance, valid-handle fallback, non-finite rejection, 0.35 coefficient and no-seat reset. Keep independent character orientation and dynamic-Cry/native-platform boundaries explicit. Update all five documents. Commit with `docs: record vehicle angular velocity spread`.

- [ ] **Step 3: Complete full verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require **684 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of physical provenance, handle lifecycle, invalid values, coordinate/magnitude semantics and scope. Fix Critical/Important findings through failing tests before pushing.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.


## Final verification (2026-12-17)

agent-855 found no Critical or Important issue and confirmed physical provenance, seat lifecycle, spread magnitude semantics and bounded scope. Full ordinary CTest passed 684 tests with four configuration skips in 201.38 seconds; the final three contracts passed. Optional per-axis invalid-handle and fired-geometry coverage suggestions are non-blocking test enhancements, not production defects. `physics.h` now documents angular velocity as world-space axis-angle rate in radians per second.
