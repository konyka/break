# Remote Level User Area Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make every remote level user a kernel actor with a World `Position`, so the existing Area system emits enter/leave for remote users without changing local-user Flow, sound, haptics, or the network schema.

**Architecture:** Keep `CoreAppLevelUsers` as the deterministic physics table. Add a small `CoreAppLevelUserActors` projection in `core_app_simulation.{h,c}` that reconciles World entities and kernel actors by slot and session. `core_app.c` owns the projection, translates only remote actor Area callbacks into a bounded trace queue, and flushes that queue after the existing `break_kernel_area_tick`.

**Tech Stack:** C11, existing ECS `World`, `break_kernel`, core_app record/replay, CMake/CTest. No new network transport and no Snowflake changes.

Spec: `docs/superpowers/specs/2026-12-23-remote-user-area-design.md`.

## Global Constraints

- Without level users, runtime behavior and trace remain byte-identical.
- Reuse `break_kernel_area_tick` and `break_kernel_despawn`; do not duplicate area containment or hysteresis.
- Remote Area events do not change `target_in_sight`, `pending_area_enters`, local Flow posts, area sounds, or haptics.
- Do not change World replication schemas, wire messages, or Snowflake code.
- Do not add a `.c` file to the pinned `core_app_runtime` source list.
- Local user's existing enter-only Area behavior remains unchanged.
- Every new production behavior is preceded by an observed failing test on the same source baseline.

---

### Task 1: Slot/session-owned kernel actor projection

**Files:**
- Modify: `engine/apps/core_app/core_app_simulation.h`
- Modify: `engine/apps/core_app/core_app_simulation.c`
- Test: `engine/tests/test_core_app_runtime.c`

**Interfaces:**
- Consumes: existing `CoreAppLevelUsers`, `CoreAppLevelUserSlot.character.position`, `World`, `BreakKernel`, and `break_kernel_spawn` / `break_kernel_despawn`.
- Produces:
  ```c
  typedef struct CoreAppLevelUserActors {
      Entity entities[CORE_APP_LEVEL_USERS_MAX];
      u64 sessions[CORE_APP_LEVEL_USERS_MAX];
  } CoreAppLevelUserActors;

  BreakRuntimeError core_app_level_user_actors_sync(
      CoreAppLevelUserActors *actors, World *world, BreakKernel *kernel,
      u32 class_id, const CoreAppLevelUsers *users);
  BreakRuntimeError core_app_level_user_actors_clear(
      CoreAppLevelUserActors *actors, BreakKernel *kernel);
  ```

- [x] **Step 1: Write the failing lifecycle test**

Add a test beside the existing level-user tests. Register one component-free class, join slot 0, and assert the projection creates a live World entity adopted by the kernel with the character's exact position. Move the character, sync again, and assert the same entity's `Position` follows it. Change the session and assert the old entity is destroyed and a different live entity is adopted. Remove the intent, sync, and assert the new entity is destroyed. Repeat join/clear on a fresh fixture to cover level reload ownership.

Core assertions:

```c
CoreAppLevelUserActors actors;
memset(&actors, 0, sizeof(actors));
ASSERT_EQ(core_app_level_user_actors_sync(&actors, fixture.world,
                                         fixture.actor_runtime, class_id, &users),
          BREAK_RUNTIME_OK);
Entity first = actors.entities[0];
ASSERT_TRUE(world_entity_exists(fixture.world, first));
ASSERT_NE(break_kernel_actor_slot(fixture.actor_runtime, first), UINT32_MAX);
Vec3 *position = (Vec3 *)world_get_component(
    fixture.world, first, BREAK_KERNEL_POSITION_COMPONENT);
ASSERT_NOT_NULL(position);
ASSERT_FLOAT_EQ(position->e[2], users.slots[0].character.position.e[2], 0.0f);
```

For session swap, save `first`, apply the same slot with a new non-zero session, sync, and require `!world_entity_exists(fixture.world, first)` plus a different valid `actors.entities[0]`. For leave, apply with `count == 0`, sync, and require the replacement entity to be stale and `actors.entities[0]` to equal `ENTITY_NULL`.

- [x] **Step 2: Run the test and verify RED**

Run:
```bash
cmake --build build-remote-user-area --parallel 6 --target test_core_app_runtime
./build-remote-user-area/test_core_app_runtime
```
Expected: compilation fails because `CoreAppLevelUserActors` and its two functions do not exist. Do not treat an unrelated fixture error as the qualifying RED.

- [x] **Step 3: Implement the minimal projection**

`sync` validates all pointers before changing state. For each slot in ascending order:

1. If an entity is recorded but the slot is absent or its session differs, call `break_kernel_despawn`; only after success clear the recorded entity/session.
2. If the slot is live and has no entity, call `break_kernel_spawn` with `class_id` and the character position, add `BREAK_KERNEL_POSITION_COMPONENT`, and copy the position. On component failure despawn the new actor and do not publish a partial mapping.
3. Resolve the live entity's `Position` and copy the current character position every call.
4. Map kernel overload/stale errors to the corresponding runtime error; map other creation/adoption failures to `BREAK_RUNTIME_FAILED`.

`clear` despawns every recorded entity in ascending slot order and clears each mapping only after successful despawn. Zero initialization is the empty state; no reset API is needed.

- [x] **Step 4: Run the direct test and existing level-user tests**

Run:
```bash
cmake --build build-remote-user-area --parallel 6 --target test_core_app_runtime core_app
ctest --test-dir build-remote-user-area --output-on-failure --no-tests=error \
  -R '^(test_core_app_runtime|test_core_app_level_users_vehicle)$'
```
Expected: 2/2 PASS. The production app is not wired yet, so the existing replay remains unchanged.

- [x] **Step 5: Commit Task 1**

```bash
git add engine/apps/core_app/core_app_simulation.h \
  engine/apps/core_app/core_app_simulation.c engine/tests/test_core_app_runtime.c \
  docs/superpowers/plans/2026-12-23-remote-user-area.md
git commit -m "core_app: project level users to kernel actors"
```

### Task 2: Production Area callbacks, trace, reload replay

**Files:**
- Modify: `engine/apps/core_app/core_app.c`
- Modify: `engine/CMakeLists.txt`
- Create: `engine/tests/test_core_app_level_users_area.cmake`
- Create: `engine/tests/data/core_app_level_users_area.scenario`

**Interfaces:**
- Consumes: Task 1 `core_app_level_user_actors_sync` / `clear`, existing `app_area_event`, `break_kernel_area_tick`, and level-user replay CLI.
- Produces: `CoreLevel.level_user_actors` and trace:
  ```text
  COREAPPTRACE version=1 event=level_user_area tick=N generation=G slot=S area=trigger|sight kind=enter|leave
  ```

- [x] **Step 1: Add the failing offline replay contract**

The scenario loads generation 1 at tick 1, reloads at tick 90, and quits at tick 170. The CMake test generates a replay log in its build work directory:

- generation 1, session 7: forward on ticks 1..35, idle 36..45, backward 46..60, idle 61..79;
- generation 1 tick 80: same slot with session 8, then idle through 89;
- generation 2, session 8: join at tick 90, forward 91..125, idle 126..135, backward 136..150, idle 151..169.

Each present record writes boolean `has_input=1` in the replay file (the runtime derives `PRESENT|HAS_INPUT`). Generation-1 records use generation 1 and their own tick; generation-2 records use generation 2 and ticks 90..169. Run the real `core_app --render=record --audio=record --fixed-step --level-users-replay` and require exit 0.

Extract every `level_user_area` line for slot 0 and require the observed eight-event sequence:

```text
tick=1 generation=1 area=sight kind=enter
tick=34 generation=1 area=trigger kind=enter
tick=50 generation=1 area=trigger kind=leave
tick=80 generation=1 area=sight kind=leave
tick=80 generation=1 area=sight kind=enter
tick=90 generation=2 area=sight kind=enter
tick=124 generation=2 area=trigger kind=enter
tick=140 generation=2 area=trigger kind=leave
```

Also require zero local `event=flow kind=post key=1001`, zero local area `event=haptic area=`, and zero `event=audio kind=play_3d ... sound=chaser`. These prove that a remote trigger does not execute local-only effects. Register `test_core_app_level_users_area` beside `test_core_app_level_users_vehicle` with labels `headless;core_app` and timeout 120.

- [x] **Step 2: Run the new replay and verify behavioral RED**

Run:
```bash
cmake -S engine -B build-remote-user-area -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_TESTS=ON \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=OFF
cmake --build build-remote-user-area --parallel 6 --target core_app
ctest --test-dir build-remote-user-area --output-on-failure \
  -R '^test_core_app_level_users_area$'
```
Expected: the real replay exits 0, then the contract fails because there are no `level_user_area` lines (zero matches instead of the required eight).

- [x] **Step 3: Wire actor lifetime and position synchronization**

Add `CoreAppLevelUserActors level_user_actors` to `CoreLevel`; zero initialization is the empty projection. Register a component-free `RemoteUser` class with no `lua_module` and use its returned class id, so remote actors never enter the local User Lua tick. After `core_app_level_users_apply` and `app_level_users_vehicle`, call `core_app_level_user_actors_sync` with the level World/kernel/users. Sync again after the post-physics remote-driver placement and before `break_kernel_area_tick`, so a seated user's actor follows the chassis too.

During `core_app_level_destroy`, call `core_app_level_user_actors_clear` before `break_kernel_level_close`, while the callback's `CoreLevel` is still valid. Destruction remains best-effort and void, matching the existing level close. A reloaded level therefore cannot retain an old World entity, actor slot, or session.

- [x] **Step 4: Translate remote callbacks into a bounded trace queue**

Keep the existing local-user branch exactly enter-only and preserve its sight/trigger effects. For a non-local entity, find an exact `{index,generation}` match in `level_user_actors.entities`; ignore unknown entities. Accept both ENTER and LEAVE only for `trigger_area` and `sight_area`, and append `{slot,area_id,kind}` to a fixed queue with capacity `CORE_APP_LEVEL_USERS_MAX * 4` (one leave plus one enter in both areas per slot in a tick). Do not modify local sight, pending enters, sound, Flow, or haptic state.

After `break_kernel_area_tick`, flush queued events in callback order with `app_trace`, using the current tick/generation and `trigger|sight` / `enter|leave` names. Reset the count only after successful writes. If the fixed capacity is ever exceeded, return `BREAK_RUNTIME_OVERLOAD` rather than silently dropping an event. Despawn-triggered leaves stay queued until this flush.

- [x] **Step 5: Run the replay and regression set**

Run:
```bash
cmake --build build-remote-user-area --parallel 6 --target core_app test_core_app_runtime
ctest --test-dir build-remote-user-area --output-on-failure --no-tests=error \
  -R '^(test_core_app_level_users_area|test_core_app_level_users_vehicle|test_core_app_runtime|test_core_app_lifecycle_load_unload)$'
```
Expected: 4/4 PASS. Inspect the replay trace and pin the observed enter/leave ticks in the CMake contract if they are stable; retain the exact eight-event sequence either way.

- [x] **Step 6: Commit Task 2**

```bash
git add engine/apps/core_app/core_app.c engine/CMakeLists.txt \
  engine/tests/test_core_app_level_users_area.cmake \
  engine/tests/data/core_app_level_users_area.scenario
git commit -m "core_app: trace remote level user area events"
```

### Task 3: Documentation and delivery gates

**Files:**
- Modify: `docs/superpowers/specs/2026-12-23-remote-user-area-design.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/plans/2026-12-23-remote-user-area.md` (check off completed steps and record actual evidence)
- Modify: `engine/tests/test_status_ledger.py`

- [x] **Step 1: Record the implemented contract and remaining limits**

Document that remote users now use kernel actors and the existing Area hysteresis/despawn behavior; local Flow/sound/haptics remain local-only; trigger and sight have remote traces; join/leave/session swap/reload have direct and replay coverage. State explicitly that generic remote-user Flow semantics, item pickup, chaser targeting, user-user collision, rendering, saves, other platforms, and full CryENGINE parity remain open. Do not claim a network or Snowflake test that was not run.

- [x] **Step 2: Build everything and run the configured full suite**

Run:
```bash
cmake --build build-remote-user-area --parallel 6
cmake --build build-remote-user-area --parallel 6 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak \
  fuzz_asset_gltf fuzz_mycompose_tree fuzz_mycompose_intent \
  fuzz_core_app_checkpoint fuzz_core_app_scenario fuzz_core_app_network \
  fuzz_core_app_identity_shared fuzz_world_delta_wire \
  fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context \
  fuzz_core_app_character_prediction fuzz_break_online_voice \
  fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster fuzz_break_xml \
  fuzz_update_manifest fuzz_http_head
ctest --test-dir build-remote-user-area --output-on-failure --no-tests=error -j6
```
Expected: all executed tests PASS; only already documented conditional SKIP entries are allowed. Record total/pass/skip/fail counts from actual output. The default `all` target does not build these `EXCLUDE_FROM_ALL` fuzzers; a run without the explicit target list is not a valid full gate.

- [x] **Step 3: Run ASan+UBSan and Snowflake focused verification**

Configure a separate `build-remote-user-area-asan` with the same source/options plus `ENGINE_USE_ASAN=ON`, `ENGINE_USE_UBSAN=ON`, and `CMAKE_C_COMPILER=clang`. Build `core_app` and `test_core_app_runtime`, then run:

```bash
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
ctest --test-dir build-remote-user-area-asan --output-on-failure --no-tests=error \
  -R '^(test_core_app_level_users_area|test_core_app_level_users_vehicle|test_core_app_runtime)$'
```
Expected: 3/3 PASS with no sanitizer or leak report. If Clang is unavailable, report the focused sanitizer lane as NOT RUN instead of claiming it passed.

Use the pinned Snowflake checkout at `/home/timeshift/opensource/snowflake` (`c72c6285fac34bd0e0f5c5086a1eb0468156d53d`) and run the real level-user paths:

```bash
cmake -S engine -B build-remote-user-area-snowflake -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_TESTS=ON \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-remote-user-area-snowflake --parallel 6 --target \
  core_app test_core_app_net_client test_core_app_remote_driver
ctest --test-dir build-remote-user-area-snowflake --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_world_level_users|test_core_app_network_character_prediction|test_core_app_network_remote_level_user_move)$'
```
Expected: 3/3 PASS. This is local Snowflake evidence, not remote CI.

- [x] **Step 4: Check the exact delivery diff and workspace**

Run:
```bash
git diff --check master...HEAD
git status --short --branch
```
Expected: no whitespace errors and no untracked test logs/build outputs in the source worktree. Remove only artifacts created by this task that are not ignored.

- [x] **Step 5: Commit documentation and re-run final HEAD contracts**

```bash
git add docs/superpowers/specs/2026-12-23-remote-user-area-design.md \
  docs/design/core_app_integration.md docs/cross_engine/cryengine_parity_status.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md \
  docs/superpowers/plans/2026-12-23-remote-user-area.md \
  engine/tests/test_status_ledger.py
git commit -m "docs: record remote level user area verification"
```

On the exact final HEAD, re-run the focused normal replay/runtime set and repository contract tests (`test_repo_naming_contract`, `test_core_app_naming_contract`, `test_core_app_ctest_config_contract` when registered). Do not copy earlier results to a different SHA.

- [x] **Step 6: Fast-forward master and push normally**

Confirm the main worktree is clean and still at the slice base, fast-forward it with `git merge --ff-only remote-user-area`, then run `git push origin master`. Verify `git ls-remote origin refs/heads/master` equals local `master`. Do not force-push or rewrite history. Query actual CI receipts with `gh`; absent credentials or unavailable Snowflake lanes are NOT RUN/UNAVAILABLE, never PASS.
