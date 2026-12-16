# Vehicle Occupant Combat Fire Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Let a seated User fire the existing authoritative projectile through the linked chassis without disabling any other occlusion, and prove it in a real production server/client loopback.

**Architecture:** Pass the server-owned chassis handle through `CoreAppCombatBinding` into `CoreAppCombatScene`. A pair-ignore physics raycast excludes the shooter and the linked chassis only while occupied; occluder history applies the same rule. Existing single-ignore physics and all wire/Session APIs remain compatible wrappers.

**Tech Stack:** C11, Break kernel combat/projectile, Break physics/BVH, core_app combat binding, existing Snowflake TLS/AUTH-v2 production loopback, CMake/CTest, ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-16-vehicle-combat-fire-design.md`. Ignore only the currently linked chassis while `user_in_vehicle` is true and its handle resolves; never change collision layers/masks or ignore unrelated vehicles.
- Existing zero-initialized `CoreAppCombatBinding` values must not ignore a vehicle. Handle comparison must include index and generation.
- Preserve BRPJ/BRCE formats, message IDs, ammo, health/death transactions, event order, Snowflake sources and third-party dependencies. No client-supplied vehicle handle is accepted.
- Work directly on the user-authorized `master` checkout. Use `build-predict` for normal tests and `build-cry-asan` for ASan+UBSan. Do not push before the final independent review and repository contracts pass.
- This slice does not implement a weapon helper, vehicle-mounted weapons, a general linked-entity hierarchy, multiple occupants or dynamic CryENGINE comparison. Do not claim those capabilities or unrun platform/device validation.

---

### Task 1: Reproduce and fix linked-chassis self-occlusion

**Files:**
- Modify: `engine/src/physics/physics.h` (pair-ignore query declaration), `engine/src/physics/physics.c` (filter and wrapper).
- Modify: `engine/apps/core_app/core_app.h` (binding tail field), `engine/apps/core_app/core_app.c` (production chassis binding), `engine/apps/core_app/core_app_combat.c` (scene state/current raycast/history/rebind).
- Test: `engine/tests/test_core_app_combat.c`.
- Create: `engine/tests/data/core_app_remote_fire_vehicle_server.scenario`.
- Modify: `engine/tests/test_core_app_remote_input_fire.cmake`, `engine/CMakeLists.txt`, `.github/workflows/ci.yml`, `engine/tests/test_ci_execution_semantics.cmake`.

**Interfaces:**
- Consumes: existing `CoreAppCombatBinding`, `PhysicsBodyHandle`, `physics_raycast_filtered_ignore`, `CoreAppCombatScene`, production `level->vehicle.chassis` and `level->vehicle.occupied`.
- Produces:
  ```c
  bool physics_raycast_filtered_ignore_pair(
      const PhysicsWorld *pw, Vec3 origin, Vec3 dir, f32 max_dist, u32 mask,
      PhysicsBodyHandle first_ignore, PhysicsBodyHandle second_ignore,
      PhysicsBodyHandle *out_body, f32 *out_t);
  ```
  `CoreAppCombatBinding` ends with `PhysicsBodyHandle vehicle_body`; the existing single-ignore API remains as a wrapper with `PHYSICS_BODY_HANDLE_INVALID` as second ignore.

- [ ] **Step 1: Add the component regression and real-loopback test before production changes**

Add this test near the other runtime projectile tests and register it with `RUN_TEST` before `runtime_projectile_world_wall_blocks_then_reuses_capacity`:

```c
TEST(runtime_projectile_from_seated_user_ignores_only_linked_vehicle) {
    RuntimeFixture fixture;
    if (!runtime_fixture_init_projectile(&fixture)) {
        runtime_fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    PhysicsBodyHandle chassis = physics_body_create(
        fixture.physics, vec3(0.0f, 0.25f, 0.0f), vec3(0.9f, 0.35f, 1.8f),
        800.0f, false, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(chassis));
    CoreAppCombatBinding binding = {
        .actors = fixture.kernel, .physics = fixture.physics, .user = fixture.user,
        .chaser = fixture.chaser, .level_generation = COMBAT_LEVEL,
        .user_in_vehicle = true, .vehicle_body = chassis
    };
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(core_app_combat_open(fixture.runtime, COMBAT_CONNECTION));
    ASSERT_TRUE(runtime_deliver(&fixture, 1u, 1u, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 1u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 2u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 3u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    CoreAppCombatStats stats;
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectile_impacts, 1u);
    ASSERT_EQ(stats.session.projectile_blocked, 0u);

    PhysicsBodyHandle wall = physics_body_create(
        fixture.physics, vec3(0.0f, 0.0f, 1.0f), vec3(1.0f, 1.0f, 0.1f),
        0.0f, true, 0u);
    ASSERT_TRUE(physics_body_handle_is_valid(wall));
    ASSERT_TRUE(runtime_deliver(&fixture, 2u, 4u, 2u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 4u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 5u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectile_blocked, 1u);

    binding.user_in_vehicle = false;
    ASSERT_TRUE(core_app_combat_bind(fixture.runtime, &binding));
    ASSERT_TRUE(runtime_deliver(&fixture, 3u, 6u, 3u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 6u));
    ASSERT_TRUE(core_app_combat_tick(fixture.runtime, 7u));
    ASSERT_EQ(runtime_health(&fixture, 1u), 93);
    ASSERT_TRUE(core_app_combat_stats(fixture.runtime, &stats));
    ASSERT_EQ(stats.session.projectiles_launched, 3u);
    ASSERT_EQ(stats.session.projectile_impacts, 1u);
    ASSERT_EQ(stats.session.projectile_blocked, 2u);
    runtime_fixture_destroy(&fixture);
}
```

Create `core_app_remote_fire_vehicle_server.scenario`:

```text
core-app-scenario 1
seed 12648430
fixed-dt-ns 16666667
1 level
3 key a 1
33 key a 0
40 key e 1
42 key e 0
1500 quit
```

Register `test_core_app_network_remote_input_fire_vehicle` next to the other remote fire tests, reusing `test_core_app_remote_input_fire.cmake`, the production client scenario/bindings, TLS fixtures and `EXPECT_VEHICLE=1`. Add this branch before `if(SERVER_SPREAD)` in that script:

```cmake
if(EXPECT_VEHICLE)
    if(NOT server_trace MATCHES "event=vehicle_enter tick=40 generation=1 ok=1\n")
        message(FATAL_ERROR "remote input fire: User did not enter the vehicle\n${server_trace}")
    endif()
    if(NOT server_trace MATCHES "event=vehicle tick=120 generation=1 occupied=1 ")
        message(FATAL_ERROR "remote input fire: User was not seated at fire tick\n${server_trace}")
    endif()
endif()
```

Use this registration shape (with the same TLS fixture paths as the adjacent tests):

```cmake
add_test(NAME test_core_app_network_remote_input_fire_vehicle
    COMMAND ${CMAKE_COMMAND}
        -DCORE_APP=$<TARGET_FILE:core_app>
        -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
        -DSERVER_SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_vehicle_server.scenario
        -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire_production.scenario
        -DBINDINGS=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_remote_fire.bindings
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_input_fire_vehicle
        -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
        -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
        -DEXPECT_VEHICLE=1
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_input_fire.cmake)
set_tests_properties(test_core_app_network_remote_input_fire_vehicle PROPERTIES
    LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
```

Append the new test to the Snowflake regex in `.github/workflows/ci.yml`, change registration/execution counts from 58 to 59, and update `test_ci_execution_semantics.cmake` to require `|test_core_app_network_remote_input_fire_vehicle|` and the same 59 counts.

- [ ] **Step 2: Observe both RED modes**

Run:

```bash
make -C build-predict -j16 test_core_app_combat
```

Expected: compilation fails because `CoreAppCombatBinding` has no `vehicle_body` member.

Run the newly registered real-loopback CTest before changing production code. It must also be RED with `projectile_blocked=1`, zero damage and no matching client stats, confirming the exploratory result through the permanent test. Do not modify test expectations to obtain either failure.

- [ ] **Step 3: Implement the pair query and linked-scene filtering**

Extend `PhysicsRayFilter` with `second_ignore` and reject either live handle in `physics_ray_accept`:

```c
if ((object_index == f->ignore.index && body->generation == f->ignore.generation) ||
    (object_index == f->second_ignore.index &&
     body->generation == f->second_ignore.generation)) {
    return false;
}
```

Implement `physics_raycast_filtered_ignore_pair` with the old validation/BVH flow, then make `physics_raycast_filtered_ignore` call it with an invalid second handle.

Add `PhysicsBodyHandle vehicle_body` at the end of `CoreAppCombatBinding` and `PhysicsBodyHandle shooter_vehicle` to `CoreAppCombatScene`. Initialize new scenes to `PHYSICS_BODY_HANDLE_INVALID`. Resolve the scene handle only when the binding says occupied and the handle is valid and resolves; otherwise use the invalid handle:

```c
scene->shooter_vehicle =
    binding->user_in_vehicle &&
    physics_body_handle_is_valid(binding->vehicle_body) &&
    physics_body_resolve(binding->physics, binding->vehicle_body)
        ? binding->vehicle_body : PHYSICS_BODY_HANDLE_INVALID;
```

Update it during same-level rebind and initial bind. Production appends `level->vehicle.chassis` to its binding initializer.

Use `physics_raycast_filtered_ignore_pair(..., shooter_binding->body, scene->shooter_vehicle, ...)` for current hits. In `scene_occluder_box`, return false when the slot and current body generation match `scene->shooter_vehicle`. Do not alter any other binding or occluder.

- [ ] **Step 4: Run focused GREEN tests and commit**

Run:

```bash
make -C build-predict -j16 test_core_app_combat core_app
./build-predict/test_core_app_combat
ctest --test-dir build-predict -R '^test_core_app_network_remote_input_fire_vehicle$' --output-on-failure
ctest --test-dir build-predict -R '^test_ci_execution_semantics$' --output-on-failure
```

Expected: component **30/30**; real loopback passes with occupied tick 120, SHOT→DAMAGE health 93→RETIRE, `projectile_impacts=1`, `projectile_blocked=0`; CI semantics passes with 59 selected tests.

Commit with `combat: allow occupant projectile fire`.

### Task 2: Sanitizer evidence and documentation

**Files:**
- Modify: `docs/design/items_weapons.md`, `docs/design/cryengine_parity.md`, `docs/design/online_session_network.md`, `docs/Implementation_Status.md`.
- Modify: `docs/superpowers/specs/2026-12-16-vehicle-combat-fire-design.md` only if an implementation detail changed from the approved design.

**Interfaces:**
- Consumes: Task 1 production behavior and focused GREEN results.
- Produces: traceable component/real-loopback evidence and explicit remaining boundaries; no new runtime API.

- [ ] **Step 1: Run focused normal and ASan+UBSan verification**

Run:

```bash
cmake --build build-cry-asan -j16 --target test_core_app_combat core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-cry-asan/test_core_app_combat
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-cry-asan -R '^test_core_app_network_remote_input_fire_vehicle$' --output-on-failure
```

Expected: **30/30** and 1/1 with no sanitizer/leak report. Repeat the ordinary real loopback if any source changes after Task 1.

- [ ] **Step 2: Apply a targeted mutation check**

Temporarily remove only the `scene->shooter_vehicle` argument from the current pair-ignore call (pass `PHYSICS_BODY_HANDLE_INVALID`). Rebuild and require the new component test to fail at the first impact and the real loopback to return to `projectile_blocked=1`. Restore the exact call and rerun both GREEN. Do not retain mutation code or logs in the repository.

- [ ] **Step 3: Document actual behavior and results**

Append a 2026-12-16 entry to `items_weapons.md` and `cryengine_parity.md` describing pair-ignore semantics, the server-owned handle, history behavior and the three-shot component contract. Add the production loopback topology and actual counts to `online_session_network.md`. Record normal/ASan numbers, mutation evidence and remaining limits in `Implementation_Status.md`: no general muzzle/vehicle weapon, no dynamic Cry comparison, no unrun native platform claims. Commit with `docs: record occupant combat fire`.

### Task 3: Full verification, independent review and remote delivery

**Files:**
- Modify only findings or verification records in `docs/Implementation_Status.md` and this plan/spec; any production regression requires a new failing test first.

**Interfaces:**
- Consumes: committed Task 1 implementation and Task 2 documentation.
- Produces: reviewed `master` with matching local/remote SHA and a clean worktree.

- [ ] **Step 1: Run complete verification on the committed deliverable**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)$' \
  --output-on-failure
```

Expected: **681 tests, 0 failures, 4 configuration skips**; final contracts **3/3**. Investigate every actual failure rather than treating an older full-suite result as current evidence. Check `git status` afterward and remove only generated artifacts created by these runs that are not needed.

- [ ] **Step 2: Request independent review and resolve findings**

Ask a read-only reviewer to inspect pair-ignore generation checks, occupied-only filtering, same-level rebind, historical occluders, test independence, CI count 59 and documentation boundaries. Critical/Important findings require a failing regression and fix before proceeding. Record the final verdict and non-blocking limits accurately.

- [ ] **Step 3: Push and verify identity**

Run `git fetch origin`. Rebase only if `origin/master` advanced, then rerun affected verification and final contracts. Push with `git push origin master`. Confirm `git status --porcelain` is empty, `git rev-list --left-right --count origin/master...HEAD` is `0 0`, and `git ls-remote origin refs/heads/master` equals local `HEAD`. Do not mark the overall CryENGINE parity goal complete.
