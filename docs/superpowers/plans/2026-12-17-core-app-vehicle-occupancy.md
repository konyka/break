# Core App Vehicle Occupancy Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Supply the real chassis as an oriented occupancy neighbor and stop treating a seated User as a walking obstacle in the existing optional core_app steering path.

**Architecture:** Add three candidate helpers and a public production steering entry. `app_chaser_occupancy_steer` forwards real level state to `core_app_occupancy_steer`, which consumes the composition wrapper and the unchanged gather/steering library. Tests use real vehicle/physics objects and the real production step rather than mocks or a modified navigation grid.

**Tech Stack:** C11, core_app, Break AI occupancy, Break physics/vehicle, existing C tests, CMake/CTest, ASan+UBSan, Git.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-core-app-vehicle-occupancy-design.md`.
- Keep `ai_occupancy_steering` default-off. Do not alter Snowflake, network formats, checkpoint layout, navigation extents or the occupancy algorithm.
- Reference-local y is forward and z is up. Convert Break `(right, forward, up)` from world `(1,0,0)`, `(0,0,1)`, `(0,1,0)` through the chassis orientation; convert local half extents `(hx,hy,hz)` to min `(-hx,-hz,-hy)` and max `(hx,hz,hy)`.
- Walking User plus chassis gives two candidates in that order; seated User gives chassis only. Do not call this an RVO implementation or a full-level vehicle-chase acceptance test.
- Work on the authorized `master` checkout. Every production behavior change follows a failing test; push only after full tests, contracts and independent review.

---

### Task 1: Failing candidate tests and minimal implementation

**Files:**
- Modify: `engine/apps/core_app/core_app.h`
- Modify: `engine/apps/core_app/core_app.c:1401-1462`
- Test: `engine/tests/test_core_app_runtime.c`

**Interfaces:**
- Produces:
  - `BreakNavError core_app_occupancy_user_candidate(Vec3, Vec3, bool, BreakSteerOccupancyCandidate *, bool *)`
  - `BreakNavError core_app_vehicle_occupancy_candidate(const RigidBody *, BreakSteerOccupancyCandidate *)`
  - `BreakNavError core_app_occupancy_candidates(Vec3, Vec3, bool, const RigidBody *, BreakSteerOccupancyCandidate[2], u32 *)`
  - `CoreAppOccupancySteering { PhysicsWorld *physics; PhysicsBodyHandle chassis; BreakSteerOccupancyGather gather; BreakSteerOccupancyState state; }`
  - `BreakRuntimeError core_app_occupancy_steer(CoreAppOccupancySteering *, u32, Vec3, Vec3, bool, Vec3, Vec3, Vec3, Vec3 *)`
- Consumes: existing `break_steer_nav_interaction`, `break_steer_occupancy_gather`, `break_steer_occupancy_step`, `Vehicle` and resolved `RigidBody`.

- [ ] **Step 1: Add the failing tests**

Include `<physics/vehicle.h>` in `test_core_app_runtime.c`. Add a test-only factory:

```c
static PhysicsWorld *occupancy_chassis_fixture(Vehicle *vehicle, RigidBody **out_body) {
    PhysicsWorld *physics = physics_world_create(2u);
    if (!physics) return NULL;
    if (!vehicle_create(vehicle, physics, vec3(3.0f, 0.0f, 0.0f))) {
        physics_world_destroy(physics);
        return NULL;
    }
    *out_body = physics_body_resolve(physics, vehicle->chassis);
    if (!*out_body) {
        vehicle_destroy(vehicle, physics);
        physics_world_destroy(physics);
        return NULL;
    }
    return physics;
}

static void occupancy_chassis_fixture_destroy(PhysicsWorld *physics, Vehicle *vehicle) {
    vehicle_destroy(vehicle, physics);
    physics_world_destroy(physics);
}
```

Add `occupancy_user_candidate_ignores_linked_user`:

```c
TEST(occupancy_user_candidate_ignores_linked_user) {
    Vehicle vehicle;
    RigidBody *body = NULL;
    PhysicsWorld *physics = occupancy_chassis_fixture(&vehicle, &body);
    ASSERT_NOT_NULL(physics);
    BreakSteerOccupancyCandidate candidate;
    bool include = false;
    ASSERT_EQ(core_app_occupancy_user_candidate(vec3(1.0f, 0.5f, 2.0f),
              vec3(0.0f, 0.0f, 3.0f), false, &candidate, &include), BREAK_NAV_OK);
    ASSERT_TRUE(include);
    ASSERT_FLOAT_EQ(candidate.radius, 0.4f, 0.0f);
    ASSERT_FLOAT_EQ(candidate.bottom, 0.5f, 0.0f);
    ASSERT_FLOAT_EQ(candidate.top, 2.5f, 0.0f);
    ASSERT_FLOAT_EQ(candidate.neighbor.velocity.e[2], 3.0f, 0.0f);
    ASSERT_EQ(core_app_occupancy_user_candidate(vec3(1.0f, 0.5f, 2.0f),
              vec3(0.0f, 0.0f, 3.0f), true, &candidate, &include), BREAK_NAV_OK);
    ASSERT_FALSE(include);
    ASSERT_EQ(core_app_occupancy_user_candidate(vec3(NAN, 0.0f, 0.0f),
              vec3(0.0f, 0.0f, 0.0f), false, &candidate, &include), BREAK_NAV_INVALID);
    BreakSteerOccupancyCandidate candidates[2];
    u32 count = 0u;
    ASSERT_EQ(core_app_occupancy_candidates(vec3(1.0f, 0.5f, 2.0f),
              vec3(0.0f, 0.0f, 3.0f), false, body, candidates, &count), BREAK_NAV_OK);
    ASSERT_EQ(count, 2u);
    ASSERT_FALSE(candidates[0].neighbor.vehicle);
    ASSERT_TRUE(candidates[1].neighbor.vehicle);
    ASSERT_EQ(core_app_occupancy_candidates(vec3(1.0f, 0.5f, 2.0f),
              vec3(0.0f, 0.0f, 3.0f), true, body, candidates, &count), BREAK_NAV_OK);
    ASSERT_EQ(count, 1u);
    ASSERT_TRUE(candidates[0].neighbor.vehicle);
    occupancy_chassis_fixture_destroy(physics, &vehicle);
}
```

Add `occupancy_vehicle_candidate_uses_real_chassis_box`:

```c
TEST(occupancy_vehicle_candidate_uses_real_chassis_box) {
    Vehicle vehicle;
    RigidBody *body = NULL;
    PhysicsWorld *physics = occupancy_chassis_fixture(&vehicle, &body);
    ASSERT_NOT_NULL(physics);
    body->orientation = quat_from_axis_angle(vec3(0.0f, 1.0f, 0.0f),
                                             1.57079632679489661923f);
    BreakSteerOccupancyCandidate candidate;
    ASSERT_EQ(core_app_vehicle_occupancy_candidate(body, &candidate), BREAK_NAV_OK);
    ASSERT_TRUE(candidate.neighbor.vehicle);
    ASSERT_FLOAT_EQ(candidate.neighbor.axis_right.e[2], -1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.axis_forward.e[0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.axis_up.e[1], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_min.e[0], -0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_min.e[1], -1.8f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_min.e[2], -0.35f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_max.e[0], 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_max.e[1], 1.8f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.neighbor.local_max.e[2], 0.35f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.bottom, -0.35f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.top, 0.35f, 1e-6f);
    ASSERT_FLOAT_EQ(candidate.radius, sqrtf(0.9f * 0.9f + 0.35f * 0.35f + 1.8f * 1.8f), 1e-6f);
    BreakSteerOccupancyAgent agent;
    memset(&agent, 0, sizeof(agent));
    agent.body_dir = vec3(1.0f, 0.0f, 0.0f);
    agent.move_dir = agent.body_dir;
    agent.desired_speed = 3.0f;
    agent.path_radius = 0.4f;
    agent.avoidance_radius = 1.5f;
    BreakSteerOccupancyState state = {0.0f, 0.0f};
    BreakSteerOccupancyResult result;
    ASSERT_EQ(break_steer_occupancy_step(&state, &agent, &candidate.neighbor, 1u,
              1.0f / 60.0f, &result), BREAK_NAV_OK);
    f32 edge = atan2f(1.3f, 0.8f);
    ASSERT_TRUE(result.steering);
    ASSERT_EQ(state.bias, 1.0f);
    ASSERT_FLOAT_EQ(result.move_dir.e[0], cosf(edge), 1e-5f);
    ASSERT_FLOAT_EQ(result.move_dir.e[2], sinf(edge), 1e-5f);
    body->half_extent.e[0] = NAN;
    ASSERT_EQ(core_app_vehicle_occupancy_candidate(body, &candidate), BREAK_NAV_INVALID);
    occupancy_chassis_fixture_destroy(physics, &vehicle);
}
```

Add `occupancy_steer_gathers_real_chassis_and_filters_seated_user`, initializing a zeroed `CoreAppOccupancySteering` with the real physics/chassis and calling the production step at tick 1 with User `(1,0,0)`, agent `(0,0,0)`, path end `(10,0,0)` and desired velocity `(3,0,0)`. Require `gather.count == 2` while walking and `1` while seated, with the last candidate being the real chassis. After the yaw assertions in the vehicle test, set `position.y = 3` and roll 45 degrees about Z; require `bottom/top = 3 ∓ (0.9+0.35)*sqrt(0.5)` and `gather.count == 1` through the real gather. Register all three beside `occupancy_steering_keeps_the_chaser_off_the_user`.

- [ ] **Step 2: Verify compile-time RED**

Run `make -C build-predict -j16 test_core_app_runtime`. Expect missing declarations for all three candidate helpers and the production entry. Do not add production code before recording this failure.

- [ ] **Step 3: Implement candidates and production composition**

Include `ai/break_ai.h` in `core_app.h` and declare the three candidate helpers and the production entry with its context. In `core_app.c`:

- Clear outputs on entry. Validate User position/velocity and chassis box data as finite; require positive half extents. Normalize nonzero orientation, treating zero orientation as identity.
- User: preserve radius `0.4`, height `2.0`, body direction `(0,0,1)`, and evaluate the existing nav-interaction rule with the actual linked flag.
- Vehicle: copy the actual position/velocity; rotate the three axes; map local half extents to `(x, forward, up)` exactly as specified; compute `vertical_half = |right.y|*hx + |forward.y|*hz + |up.y|*hy`, use it for vertical bounds and the half-diagonal for gather radius.
- Wrapper: clear the two-element output and count; append walking User first when included and always append a valid chassis. Return an error with count zero on any invalid input.

Move the real computation into `core_app_occupancy_steer`, which resolves the chassis before gathering, calls `core_app_occupancy_candidates`, propagates invalid candidate/library data as `BREAK_RUNTIME_FAILED` and an unresolved handle as `BREAK_RUNTIME_STALE`, and passes the resulting array/count to the unchanged gather/step. The static `app_chaser_occupancy_steer` only reads simulation velocity and forwards the real level state, occupied flag and current physics/chassis into this production function.

- [ ] **Step 4: Run GREEN and mutation checks**

Run `make -C build-predict -j16 test_core_app_runtime` and `./build-predict/test_core_app_runtime`; expect **148/148**. Temporarily force `out_include = true` after the User interaction check: seated composition must fail. Restore it. Temporarily omit the chassis append in the wrapper: the walking count must become 1 and seated count 0, failing both assertions. Restore it and require **148/148** again. Also temporarily decrement/discard the chassis count after the combined call inside `core_app_occupancy_steer`; require the new production gather test to fail, then restore the real count and rerun GREEN.

Commit:

```bash
git add engine/apps/core_app/core_app.h engine/apps/core_app/core_app.c engine/tests/test_core_app_runtime.c
git commit -m "ai: include chassis in core app occupancy steering"
```

### Task 2: Evidence, documentation and delivery

**Files:**
- Modify: `docs/design/ai_dynamic.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1's three helper functions and unchanged gather/step implementation.
- Produces: exact verification evidence and a reviewed, pushed `master`.

- [ ] **Step 1: Run focused and sanitizer verification**

Run the original 600-tick occupancy runtime coverage and require its old bounds to remain valid. Compare the existing deterministic scenario trace before/after the change with `--ai-occupancy-steering`; the remote chassis must not change it. Do not claim that this proves a close-range vehicle chase.

Run:

```bash
cmake --build build-aoi-asan -j16 --target test_core_app_runtime core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build-aoi-asan/test_core_app_runtime
ctest --test-dir build-predict -R '^(test_core_app_runtime|test_break_steer_occupancy|test_vehicle)$' --output-on-failure
```

Expected: runtime **148/148**, occupancy library **22/22**, vehicle **11/11**, with no sanitizer/leak report. Inspect actual summaries.

- [ ] **Step 2: Update documentation**

Append a dated section explaining the linked User filter, real box conversion, candidate order, conservative gather approximation and the lack of a full-level close-range chase. Update the old boundary in `ai_dynamic.md` that says there is no vehicle neighbor. Record the two compile/behavior mutation checks, ordinary and sanitizer counts, unchanged default/remote traces, and the rejected navigation-grid expansion alternative in `cryengine_parity.md`, `core_app_integration.md` and `Implementation_Status.md`. Do not claim dynamic Cry or native platform execution.

Commit with `docs: record vehicle occupancy steering`.

- [ ] **Step 3: Complete verification and independent review**

Run:

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)$' --output-on-failure
```

Expected: **682 tests, 0 failures, 4 configuration skips**, final contracts **3/3**. Request independent read-only review of coordinate mapping, idle vehicle eligibility, error semantics, candidate ordering, test independence, default compatibility and documentation boundaries. Fix Critical/Important findings through failing tests before continuing.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`; rebase only if the remote advanced and rerun affected checks. Push `master`, require clean status, left/right count `0 0`, and remote SHA equal to local HEAD. Do not mark the overall CryENGINE parity goal complete and do not remove the workspace.
