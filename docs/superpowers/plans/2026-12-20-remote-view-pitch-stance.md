# Remote View Pitch Stance Limits Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Clamp the remote client's local view pitch to the CryENGINE stand/crouch (−80°..80°) or prone (−35°..45°) limits instead of a fixed ±80°.

**Architecture:** Evaluate the held `crouch`/`prone` actions at the existing integration point in `core_app_remote_input.c` and clamp the stored pitch to the stance's reference range. Public input API, pitch units, BRCF layout, the server merge gate and network code stay unchanged.

**Tech Stack:** C11, core_app remote input, BreakKernel action map, CMake/CTest, Snowflake+ASan+UBSan.

## Global Constraints

- Implement `docs/superpowers/specs/2026-12-20-remote-view-pitch-stance-design.md`; evidence is source-derived plus executed tests, not dynamic Cry parity.
- Work from `/home/timeshift/opensource/break` on authorized `master`; no new worktree, PR, force-push or dependency.
- Reference constants: stand/crouch −80°..80°, prone −35°..45° (`Game/GameDll/PlayerRotation.cpp:146-173`). Stance order is the reference `FigureOutStance` order (`Game/GameDll/PlayerInput.cpp:779-792`): crouch first, then prone, else stand. `OnActionProne` (`:1229-1262`) does not clear `ACTION_CROUCH`, so crouch and prone held together keep the crouch range. `core_app_simulation_intent` still gives prone precedence for weapon spread; that path is outside this slice and is recorded as an open item.
- Positive pitch looks up; `rotate_pitch = -mouse_dy`; the 0.00333 × 45 radian scale and `cl_invertMouse` are unchanged.
- Do not change the server merge limit (`CORE_APP_NET_VIEW_PITCH_LIMIT`), component 19/20 encoding, BRCF wire, public `core_app_remote_input_view_pitch` signature, Snowflake or network code.
- Do not implement ladder, heavy-entity or prone-cylinder limits; Break has no such remote state. Keep that boundary in the documentation.
- Obtain behavioral RED before the production change; do not weaken existing tests or change CTest registration count.

## File structure

- `engine/tests/data/core_app_remote_view_pitch_stance.scenario`: new real scenario fixture for the stance limits.
- `engine/tests/test_core_app_remote_input.c`: one new real test beside the existing pitch tests.
- `engine/apps/core_app/core_app_remote_input.c`: stance-derived clamp in `remote_input_integrate_yaw`.
- Existing design/status documents and this plan: current behavior, executed evidence and remaining boundaries.

---

### Task 1: Stance-derived pitch limits

**Files:**
- Create: `engine/tests/data/core_app_remote_view_pitch_stance.scenario`
- Modify: `engine/tests/test_core_app_remote_input.c`
- Modify: `engine/apps/core_app/core_app_remote_input.c:38-64`

**Interfaces:**
- Consumes: `BreakKernelActionValue values[CORE_APP_ACTION_COUNT]`, `CORE_APP_ACTION_CROUCH`, `CORE_APP_ACTION_PRONE`, `core_app_remote_input_accept_snapshot`, `core_app_remote_input_view_pitch`, `snapshot_two_actors`.
- Produces: a stored pitch always inside the stance's reference range; no new public function, field or wire change.

- [x] **Step 1: Add the scenario fixture**

Create `engine/tests/data/core_app_remote_view_pitch_stance.scenario` with exactly this content:

```text
core-app-scenario 1
seed 1
fixed-dt-ns 16666667
1 key c 1
2 mouse-move 0 -100
3 key z 1
4 mouse-move 0 300
5 key z 0
6 key c 0
7 mouse-move 0 300
8 key z 1
9 key z 0
20 quit
```

- [x] **Step 2: Add the failing test**

Add this test after `view_pitch_integrates_and_clamps_to_the_standing_limits` and register it immediately after that test:

```c
/* The reference clamps the pitch by stance (GetStanceAngleLimits): crouch
 * keeps the standing -80..80, prone narrows it to -35..45 and takes
 * precedence. The clamp applies to the stored pitch plus this tick's delta,
 * so narrowing a stance pulls the pitch back, while releasing a stance
 * leaves an in-range pitch where it is. */
TEST(view_pitch_clamps_to_the_prone_limits_and_reclamps_on_stance_change) {
    const char *path = CORE_APP_TEST_DATA_DIR "/core_app_remote_view_pitch_stance.scenario";
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    CoreAppSnapshot snapshot;
    const double stand = 80.0 * 3.14159265358979323846 / 180.0;
    const double prone_up = 45.0 * 3.14159265358979323846 / 180.0;
    const double prone_down = -35.0 * 3.14159265358979323846 / 180.0;
    f64 pitch = 0.0;
    ASSERT_NOT_NULL(input);
    snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - stand) < 1e-9);
    snapshot = snapshot_two_actors(1u, 3u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_up) < 1e-9);
    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    /* Releasing prone and crouch moves nothing: -35 is inside the wider range. */
    snapshot = snapshot_two_actors(1u, 5u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    snapshot = snapshot_two_actors(1u, 6u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    /* Standing, the wider limit applies again to further downward movement. */
    snapshot = snapshot_two_actors(1u, 7u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch + stand) < 1e-9);
    /* Prone narrows it back without any mouse input, and releasing leaves it. */
    snapshot = snapshot_two_actors(1u, 8u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    snapshot = snapshot_two_actors(1u, 9u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    core_app_remote_input_destroy(input);
}
```

- [x] **Step 3: Verify behavioral RED**

```bash
cmake --build build-predict -j16 --target test_core_app_remote_input && \
  ./build-predict/test_core_app_remote_input
```

Expected: compile and link succeed; the new case fails at the first prone expectation (the old code leaves the pitch at +80°) while the existing 27 cases pass: **27 passed / 1 failed**. If a tick boundary or fixture line makes a different assertion fail first, report the actual output rather than adjusting the expected values. When the production change is already present in the working tree, re-establish RED by temporarily restoring the fixed ±80° clamp with an exact Edit, running the test, and then restoring the stance clamp; never use a destructive checkout.

- [x] **Step 4: Implement the stance-derived clamp**

In `core_app_remote_input.c`, replace the fixed-limit macro and clamp block inside `remote_input_integrate_yaw`:

```c
/* The reference stance angle limits in radians (PlayerRotation.cpp:146-173):
 * stand and crouch -80..80 degrees, prone -35..45 degrees. */
#define CORE_APP_REMOTE_VIEW_PITCH_STAND_LIMIT (80.0 * 3.14159265358979323846 / 180.0)
#define CORE_APP_REMOTE_VIEW_PITCH_PRONE_UP_LIMIT (45.0 * 3.14159265358979323846 / 180.0)
#define CORE_APP_REMOTE_VIEW_PITCH_PRONE_DOWN_LIMIT (-35.0 * 3.14159265358979323846 / 180.0)
```

```c
    {
        const bool prone = values[CORE_APP_ACTION_PRONE].down;
        const f64 upper = prone ? CORE_APP_REMOTE_VIEW_PITCH_PRONE_UP_LIMIT
                                : CORE_APP_REMOTE_VIEW_PITCH_STAND_LIMIT;
        const f64 lower = prone ? CORE_APP_REMOTE_VIEW_PITCH_PRONE_DOWN_LIMIT
                                : -CORE_APP_REMOTE_VIEW_PITCH_STAND_LIMIT;
        if (input->view_pitch > upper) {
            input->view_pitch = upper;
        } else if (input->view_pitch < lower) {
            input->view_pitch = lower;
        }
    }
    return BREAK_RUNTIME_OK;
```

Remove the old `CORE_APP_REMOTE_VIEW_PITCH_LIMIT` macro and its two-branch clamp. Do not touch the yaw integration, the scale constants or any other function.

- [x] **Step 5: Run GREEN and related regressions**

```bash
cmake --build build-predict -j16 --target test_core_app_remote_input test_core_app_actions
./build-predict/test_core_app_remote_input
./build-predict/test_core_app_actions
ctest --test-dir build-predict --output-on-failure \
  -R '^(test_core_app_remote_input|test_core_app_actions|test_core_app_network_remote_client_view|test_core_app_network_remote_input.*)$'
```

Expected: `test_core_app_remote_input` **28/28**, `test_core_app_actions` **4/4**, and the CTest selection green with no registration change. Verify the actual counts rather than assuming them.

- [x] **Step 6: Commit the tested change**

```bash
git add engine/apps/core_app/core_app_remote_input.c engine/tests/test_core_app_remote_input.c \
  engine/tests/data/core_app_remote_view_pitch_stance.scenario
git commit -m "core_app: clamp remote view pitch by stance"
```

### Task 2: Sanitizer, review, documentation and delivery

**Files:**
- Modify: `docs/design/input_extended.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/plans/2026-12-20-remote-view-pitch-stance.md`

**Interfaces:**
- Consumes: the Task 1 commit and its executed RED/GREEN output.
- Produces: sanitizer evidence, independent review, current documentation, final full gate and verified remote `master`.

- [x] **Step 1: Run Snowflake+ASan+UBSan focused verification**

```bash
cmake --build build-aoi-asan -j16 --target test_core_app_remote_input test_core_app_actions
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_core_app_remote_input
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_core_app_actions
```

Require **28/28** and **4/4** with no sanitizer or leak diagnostics.

- [x] **Step 2: Synchronize documentation with executed evidence**

Append a dated section to each listed document: the stance limits now applied, the unchanged server gate, the exact constants, actual RED/GREEN and sanitizer counts, and the remaining ladder/heavy-entity/prone-cylinder boundary. Correct the statements that prone and ladder pitch limits are not done so they name only ladder, heavy-entity and prone-cylinder as remaining. Commit with `docs: record remote view pitch stance limits`.

- [x] **Step 3: Request independent review and resolve findings**

A fresh whole-slice reviewer (`agent-930`) reviewed `4f34e36c..24f0f58f` and returned **Ready to merge: Yes** with no Critical/Important and three Minors: crouch is not distinguished from stand by the test, two comments outside the changed file still describe the fixed clamp, and the reference stance precedence is a state machine. The controller then verified the third Minor against the CryENGINE source and found it is a real behavioral divergence, not wording: `FigureOutStance` checks `ACTION_CROUCH` before `ACTION_PRONE` and `OnActionProne` leaves `ACTION_CROUCH` set, so crouch and prone held together keep the crouch range in the reference, while the delivered clamp applied the prone range and the committed test asserted that. Task 3 below corrects it with a failing test before delivery; the stale comments are corrected in the same wave.

- [x] **Step 4: Run the final full gate on the exact final HEAD**

```bash
git status --short
git diff --check
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j3
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Capture complete output and exit codes. The current expectation is **684 registered, 0 failures, 4 configuration skips**, then **3/3** contracts; report the actual result, including any timing-sensitive failure, rather than forcing the expected count. After committing the gate record, repeat the gate on that final documentation HEAD.

Actual result: the first run on `a44bcd8d` failed (4 of 684; contracts 2 of 3) for the naming-contract reason recorded in Task 5; the rerun on `d660def8` passed 684/684 with 4 configuration skips and 3/3 contracts. See the gate record at the end of this plan.

- [ ] **Step 5: Push and verify remote identity** — executes only after a green complete gate on the final documentation HEAD; this commit does not claim its own push

```bash
git fetch origin
git status --short
git rev-list --left-right --count HEAD...origin/master
git push origin master
git fetch origin
git status --short
git rev-parse HEAD
git rev-parse origin/master
git rev-list --left-right --count HEAD...origin/master
```

Require a clean tree, identical local/remote SHA and left/right **0 0**. Do not mark the overall CryENGINE parity goal complete.

### Task 3: Crouch-first stance order and stale comment sweep

**Files:**
- Modify: `engine/tests/data/core_app_remote_view_pitch_stance.scenario`
- Modify: `engine/tests/test_core_app_remote_input.c`
- Modify: `engine/apps/core_app/core_app_remote_input.c`
- Modify: `engine/apps/core_app/core_app_remote_input.h`
- Modify: `engine/apps/core_app/core_app_remote.c`

**Interfaces:**
- Consumes: `values[CORE_APP_ACTION_CROUCH].down`, `values[CORE_APP_ACTION_PRONE].down`, the existing clamp macros and the existing test registration.
- Produces: a pitch clamp that follows the reference crouch-first stance order; comments that describe the stance limits; no new public function, field, wire or registration change.

- [x] **Step 1: Correct the fixture and the test expectations**

Replace `engine/tests/data/core_app_remote_view_pitch_stance.scenario` with exactly:

```text
core-app-scenario 1
seed 1
fixed-dt-ns 16666667
1 key c 1
2 mouse-move 0 -100
3 key z 1
4 key c 0
5 mouse-move 0 300
6 key z 0
7 mouse-move 0 300
8 key z 1
9 key z 0
20 quit
```

Replace the body and comment of `view_pitch_clamps_to_the_prone_limits_and_reclamps_on_stance_change` with exactly:

```c
/* The reference clamps the pitch by stance (GetStanceAngleLimits): stand and
 * crouch keep -80..80, prone narrows it to -35..45. FigureOutStance tests
 * crouch before prone, so crouch and prone held together keep the crouch
 * range. The clamp applies to the stored pitch plus this tick's delta, so
 * narrowing a stance pulls the pitch back, while releasing a stance leaves
 * an in-range pitch where it is. */
TEST(view_pitch_clamps_to_the_prone_limits_and_reclamps_on_stance_change) {
    const char *path = CORE_APP_TEST_DATA_DIR "/core_app_remote_view_pitch_stance.scenario";
    CoreAppRemoteInput *input = core_app_remote_input_create(path, NULL);
    CoreAppSnapshot snapshot;
    const double stand = 80.0 * 3.14159265358979323846 / 180.0;
    const double prone_up = 45.0 * 3.14159265358979323846 / 180.0;
    const double prone_down = -35.0 * 3.14159265358979323846 / 180.0;
    f64 pitch = 0.0;
    ASSERT_NOT_NULL(input);
    snapshot = snapshot_two_actors(1u, 1u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 2u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - stand) < 1e-9);
    /* Crouch and prone both held: the reference stance is crouch. */
    snapshot = snapshot_two_actors(1u, 3u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - stand) < 1e-9);
    /* Prone alone narrows the stored +80 without any mouse input. */
    snapshot = snapshot_two_actors(1u, 4u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_up) < 1e-9);
    snapshot = snapshot_two_actors(1u, 5u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    /* Releasing prone moves nothing: -35 is inside the wider range. */
    snapshot = snapshot_two_actors(1u, 6u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    /* Standing, the wider limit applies again to further downward movement. */
    snapshot = snapshot_two_actors(1u, 7u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch + stand) < 1e-9);
    /* Prone narrows it back without any mouse input, and releasing leaves it. */
    snapshot = snapshot_two_actors(1u, 8u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    snapshot = snapshot_two_actors(1u, 9u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_remote_input_view_pitch(input, &pitch), BREAK_RUNTIME_OK);
    ASSERT_TRUE(fabs(pitch - prone_down) < 1e-9);
    core_app_remote_input_destroy(input);
}
```

Keep the test name and its `RUN_TEST` line. Do not change any other test.

- [x] **Step 2: Verify behavioral RED against the prone-first clamp**

```bash
cmake --build build-predict -j16 --target test_core_app_remote_input && \
  ./build-predict/test_core_app_remote_input
```

Expected: compile and link succeed; the corrected case fails at the both-held expectation (the prone-first clamp yields +45° where the reference keeps +80°) while the other 27 cases pass: **27 passed / 1 failed**. If a different assertion fails first, report the actual output rather than changing expected values.

- [x] **Step 3: Implement the crouch-first order and fix the stale comments**

In `remote_input_integrate_yaw`, replace the `prone` computation with:

```c
        /* The reference resolves the stance crouch first (FigureOutStance,
         * PlayerInput.cpp:779-792), so crouch and prone held together keep
         * the crouch range. */
        const bool prone = !values[CORE_APP_ACTION_CROUCH].down &&
                           values[CORE_APP_ACTION_PRONE].down;
```

Leave the limit macros and the clamp itself unchanged. Update the two comments that still describe a fixed clamp, comment text only:

```c
/* The local view pitch in radians: rotate_pitch integrated like the yaw and
 * clamped to the reference stance limits (stand and crouch +-80 degrees,
 * prone -35..45 degrees; the reference stance angle limits). Positive looks
 * up. INVALID on NULL. */
```

```c
    /* Radians to 1/65536 turns; the stance clamp (at most +-80 degrees) keeps it in range. */
```

Do not change any declaration, signature, type or statement in those two files.

- [x] **Step 4: Run GREEN and related regressions**

```bash
cmake --build build-predict -j16 --target test_core_app_remote_input test_core_app_actions
./build-predict/test_core_app_remote_input
./build-predict/test_core_app_actions
ctest --test-dir build-predict --output-on-failure \
  -R '^(test_core_app_remote_input|test_core_app_actions|test_core_app_network_remote_client_view|test_core_app_network_remote_input.*)$'
ctest --test-dir build-predict -N | tail -1
```

Expected: `test_core_app_remote_input` **28/28**, `test_core_app_actions` **4/4**, the CTest selection green, and `Total Tests: 684`.

- [x] **Step 5: Commit the tested correction**

```bash
git add engine/apps/core_app/core_app_remote_input.c engine/apps/core_app/core_app_remote_input.h \
  engine/apps/core_app/core_app_remote.c engine/tests/test_core_app_remote_input.c \
  engine/tests/data/core_app_remote_view_pitch_stance.scenario
git commit -m "core_app: resolve remote pitch stance crouch first"
```

### Task 4: Re-verification, documentation correction, rereview and delivery

**Files:**
- Modify: `docs/design/input_extended.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/plans/2026-12-20-remote-view-pitch-stance.md`

**Interfaces:**
- Consumes: the Task 3 commit and its executed RED/GREEN output.
- Produces: sanitizer evidence for the corrected code, documentation that states the crouch-first order, a scoped rereview, the final full gate and verified remote `master`.

- [x] **Step 1: Run Snowflake+ASan+UBSan focused verification on the corrected code**

```bash
cmake --build build-aoi-asan -j16 --target test_core_app_remote_input test_core_app_actions
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_core_app_remote_input
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_core_app_actions
```

Require **28/28** and **4/4** with no sanitizer or leak diagnostics.

- [x] **Step 2: Correct the documentation**

In each listed document, replace the statement that prone takes precedence over crouch with the reference crouch-first order (`FigureOutStance`, `PlayerInput.cpp:779-792`; `OnActionProne` does not clear `ACTION_CROUCH`), state that crouch and prone held together keep the crouch range, and record `core_app_simulation_intent`'s prone-first order for weapon spread as an open item outside this slice. Update the executed RED/GREEN and sanitizer counts to the Task 3 and Task 4 Step 1 runs. Keep the ladder, heavy-entity, prone-cylinder and stance-state-machine boundaries. Mark only completed steps in this plan. Commit with `docs: correct remote view pitch stance order`.

- [x] **Step 3: Obtain a scoped rereview of the correction**

Dispatch a fresh `coder` reviewer with the Task 3 diff from `24f0f58f` to HEAD, the design and this plan. Ask it to verify the crouch-first order against the CryENGINE source, the RED/GREEN evidence, the comment-only changes in the header and `core_app_remote.c`, the unchanged server gate and wire, and the documentation wording. Resolve any Critical/Important with a failing test before continuing.

Actual result: a fresh independent reviewer (`agent-934`) confirmed the crouch-first order against the CryENGINE source, verified all five items (reference fidelity, RED/GREEN evidence, comment-only changes, unchanged surfaces, documentation wording) and found no new breakage; it judged the correction ready for the complete gate.

- [x] **Step 4: Run the final full gate on the exact final HEAD**

```bash
git status --short
git diff --check
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j3
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Capture complete output and exit codes. The current expectation is **684 registered, 0 failures, 4 configuration skips**, then **3/3** contracts; report the actual result, including any timing-sensitive failure, rather than forcing the expected count. After committing the gate record, repeat the gate on that final documentation HEAD.

Actual result: the first run on `a44bcd8d` failed (4 of 684; contracts 2 of 3) for the naming-contract reason recorded in Task 5; the rerun on `d660def8` passed 684/684 with 4 configuration skips and 3/3 contracts. See the gate record at the end of this plan.

- [ ] **Step 5: Push and verify remote identity** — executes only after a green complete gate on the final documentation HEAD; this commit does not claim its own push

```bash
git fetch origin
git status --short
git rev-list --left-right --count HEAD...origin/master
git push origin master
git fetch origin
git status --short
git rev-parse HEAD
git rev-parse origin/master
git rev-list --left-right --count HEAD...origin/master
```

Require a clean tree, identical local/remote SHA and left/right **0 0**. Do not mark the overall CryENGINE parity goal complete.

### Task 5: Naming-contract fix found by the full gate

**Files:**
- Modify: `engine/apps/core_app/core_app_remote_input.c`
- Modify: `docs/superpowers/plans/2026-12-20-remote-view-pitch-stance.md`

**Interfaces:**
- Consumes: the `core_app` neutral-role naming contract (`engine/tests/test_core_app_naming_contract.cmake:140-141,215-219`), which scans every `engine/apps/core_app/*.c|*.h` and `engine/tests/test_core_app_*.c` file and forbids the legacy role words for the controlled unit and the pursuing unit in lower, capitalized and upper case, plus their CJK spellings. Those CJK spellings are not quoted here, because `test_repo_naming_contract` scans this plan as well.
- Produces: two source comments that keep the reference function names `GetStanceAngleLimits` and `FigureOutStance` without the forbidden reference file names; no code, declaration, test, fixture or wire change.

- [x] **Step 1: Record the gate failure**

The complete gate on `a44bcd8d` failed: unfiltered CTest reported 99% tests passed, 4 tests failed out of 684 (452.05 seconds); the three contracts reported 2 failed out of 3 (55.27 seconds). The failed entries were `test_core_app_checkout_attributes_dangling`, `test_core_app_naming_contract`, `test_core_app_contract_compat` and `test_core_app_ctest_config_contract`; `test_source_encoding` passed. The gate log shows the single cause: comments added by this slice in `engine/apps/core_app/core_app_remote_input.c` named the reference files `PlayerRotation.cpp` and `PlayerInput.cpp`, which the neutral-role naming contract forbids in `core_app` sources. The two added lines were the only forbidden tokens in the scanned files. This was not a timing failure and not a pre-existing defect.

- [x] **Step 2: Remove the forbidden file names from the two comments**

Both comments were reworded to cite the reference function names (`GetStanceAngleLimits`, `FigureOutStance`) instead of the reference file names. The contract, its tests and every other file under `engine/` were left untouched.

- [x] **Step 3: Verify the previously failing contracts**

`test_core_app_remote_input` passed 28/28, and `test_core_app_naming_contract`, `test_core_app_contract_compat`, `test_core_app_ctest_config_contract` and `test_core_app_checkout_attributes_dangling` passed 4/4. The grep for the forbidden tokens over `engine/apps/core_app/*.c|*.h` and `engine/tests/test_core_app_*.c` printed nothing.

- [x] **Step 4: Rerun the complete gate on the resulting HEAD** — rerun on `d660def8`: 684/684, 4 configuration skips, contracts 3/3; see the gate record at the end of this plan.

### Gate record: failure on `a44bcd8d`, fix and passing rerun on `d660def8` (2026-12-20)

Commands, with complete output captured to files and exit codes checked:

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j3
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

First run on clean committed `a44bcd8d`: build exit 0; unfiltered CTest **99% tests passed, 4 tests failed out of 684 (452.05 seconds)**; contracts **2 failed out of 3 (55.27 seconds)**. The four failed entries were `test_core_app_checkout_attributes_dangling`, `test_core_app_naming_contract`, `test_core_app_contract_compat` and `test_core_app_ctest_config_contract`; `test_source_encoding` passed. The gate log shows one cause: the comments this slice added in `engine/apps/core_app/core_app_remote_input.c` named the reference source files, which the neutral-role naming contract forbids in `core_app` sources. This was not a timing failure and not a pre-existing defect.

Fix: `8e552312` reworded the two comments to cite the reference function names `GetStanceAngleLimits` and `FigureOutStance`; the contract and its tests were not edited. `d660def8` reworded one line of the Task 5 section above, which had quoted the forbidden CJK role spellings and made `test_repo_naming_contract` fail. A fresh independent reviewer (`agent-936`) verified the fix wave: comment-only production change with identical comment-stripped object code, no forbidden token in the scanned sources, contracts passing, no new breakage.

Rerun on clean committed `d660def8`: build exit 0; unfiltered CTest **100% tests passed, 0 tests failed out of 684 (570.04 seconds)**, with the four configuration skips `test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported` and `test_core_app_nm_symbol_missing_unsupported`; contracts **3/3 PASS (54.30 seconds)** — `test_core_app_naming_contract` 0.85 s, `test_core_app_contract_compat` 52.90 s, `test_source_encoding` 0.54 s; all exit codes 0; HEAD unchanged after the gate.

This record changes the documentation HEAD. The complete gate was repeated on the resulting commit `f601fbe5`; the next section records that repeated gate, whose two runs were not green, so no push followed it.

### Gate record: two failing runs on `f601fbe5` (2026-12-20)

The repeated gate on the documentation HEAD `f601fbe5` did not pass, so the slice was not pushed at that point. Both runs are reported as observed; neither an isolated retry of the failed entry nor a single green rerun was treated as a passing complete gate.

Run 1 on clean committed `f601fbe5`: build exit 0; unfiltered CTest **99% tests passed, 1 test failed out of 684 (556.27 seconds)**; the failed entry was `test_core_app_network_remote_input_fire_sequence`; the four configuration skips were unchanged; contracts **3/3 PASS (55.46 seconds)** — `test_core_app_naming_contract` 0.84 s, `test_core_app_contract_compat` 54.07 s, `test_source_encoding` 0.54 s; exit 0.

Run 2 on the same HEAD: build exit 0; unfiltered CTest **99% tests passed, 1 test failed out of 684 (537.22 seconds)**; the failed entry was `test_core_app_network_identity_directory_concurrent`, with `RuntimeError: concurrent_a_identity exited 1, expected 0`; `test_core_app_network_remote_input_fire_sequence` passed in this run; the four configuration skips were unchanged; contracts **3/3 PASS (54.22 seconds)** — `test_core_app_naming_contract` 0.81 s, `test_core_app_contract_compat` 52.87 s, `test_source_encoding` 0.53 s; HEAD unchanged. The two runs each failed exactly one different network entry.

`test_core_app_network_remote_input_fire_sequence`: an A/B run reproduced the failure with the three pre-slice production files from `4f34e36c` swapped into the working tree and rebuilt (`--repeat until-fail:30` failed on the 6th run with the identical event order), after which the files were restored and verified by checksum. It was therefore a pre-existing timing-sensitive failure, not introduced by this slice. The cause was in that test's own client fixture, not in production behaviour and not in checker strictness; the design `docs/superpowers/specs/2026-12-20-remote-fire-sequence-fixture-design.md` records the root cause and the plan `docs/superpowers/plans/2026-12-20-remote-fire-sequence-fixture.md` records the two-line fixture change that followed.

`test_core_app_network_identity_directory_concurrent`: this slice changed no identity-directory file, the failure did not reproduce in 20 isolated runs, and the single full-run failure captured no child stderr. Its cause is **not established**; no A/B was run for it, and it is not attributed. It remains an open item.

The complete gate later passed on `6864fd19`, which contains this slice and the fixture slice; the fixture plan records that run. This section changes the documentation HEAD as well; the complete gate is repeated on the resulting commit before the push, and that repeated result is recorded outside the repository.
