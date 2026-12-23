# Remote Level User Area Item Flow Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Let remote level users receive item 1 in their own authoritative kernel inventory through the existing trigger Area → Flow event 1001 → 30-tick DELAY → Entity:AddItem chain, without changing local-user effects or any network format.

**Architecture:** Extend the shared Flow runtime with an opt-in targeted scalar post and exact-generation queue cancellation. Keep one graph/runtime, then wire remote Area callbacks, actor/session lifetime, and per-slot inventory observation in `core_app`. Verify deterministic record/replay and a real production Snowflake server/client loopback separately.

**Tech Stack:** C11, existing `BreakFlowRuntime`, `BreakKernel`, `CoreAppLevelUsers`, CMake/CTest, Clang ASan+UBSan, Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`.

Spec: `docs/superpowers/specs/2026-12-23-remote-user-area-item-flow-design.md`.

## Global Constraints

- Only the built-in remote Area → Flow → inventory slice is delivered; full item entities, pickup presentation/RMI, generic trigger Flow mapping, chaser interaction, rendering, and saves remain open.
- Reuse `/home/timeshift/opensource/snowflake` at the pinned commit; do not edit Snowflake or add wire fields, message IDs, or client inventory authority.
- Ordinary `break_flow_runtime_post`, `post_vector`, fixed node targets, `ENTITY_SET_POSITION`, camera, and shake behavior remain unchanged.
- Remote events must not produce local `event=item`, local Flow post, local pickup/chaser sound, haptics, or `target_in_sight` changes.
- The existing eight-event `test_core_app_level_users_area` contract and its local-isolation assertions must remain green.
- Every production behavior must be preceded by an observed RED on the same baseline; fixture/compiler errors are qualifying RED only when they are solely the newly required API.
- Do not prewrite test totals, commit hashes, pushes, or remote CI results. Preserve historical dated entries and use the current status ledger for current state.

---

## File Structure

- `engine/src/kernel/break_flow.h`: public targeted-post and cancellation declarations.
- `engine/src/kernel/break_flow_runtime.c`: event-target flag propagation, AddItem target selection, stable queue cancellation.
- `engine/tests/test_break_flow_runtime.c`: direct runtime RED/GREEN and mutation coverage.
- `engine/apps/core_app/core_app.c`: remote Area post, actor-sync cancellation, inventory observation, and traces.
- `engine/CMakeLists.txt`: register the replay and Snowflake contracts.
- `engine/tests/test_core_app_level_users_item.cmake`: deterministic production replay and `NO_TRIGGERS` checks.
- `engine/tests/data/core_app_level_users_item.scenario`: offline scenario without local movement.
- `engine/tests/test_core_app_remote_level_user_item.cmake`: real production server/client contract.
- `engine/tests/data/core_app_remote_level_user_item.scenario`: client forward movement.
- `engine/tests/data/core_app_remote_level_user_item_server.scenario`: idle local server user.
- `.github/workflows/ci.yml` and `engine/tests/test_ci_execution_semantics.cmake`: include the new Snowflake test in the existing 62-test lane, making it 63.
- Documentation and status files listed in Task 4: current behavior, evidence, and remaining boundaries.

### Task 1: Targeted Flow post with delay-safe entity propagation

**Files:**
- Modify: `engine/src/kernel/break_flow.h:175-179`
- Modify: `engine/src/kernel/break_flow_runtime.c:9-21,137-155,508-527,670-691`
- Test: `engine/tests/test_break_flow_runtime.c`

**Interfaces:**
- Consumes: existing `BreakFlowRuntime`, `BreakFlowEvent`, `Entity`, `break_flow_runtime_post`, and `break_kernel_inventory_count`.
- Produces:
  ```c
  BreakFlowError break_flow_runtime_post_targeted(
      BreakFlowRuntime *runtime, u32 event_key, Entity entity, f32 value);
  ```
  Only `ENTITY_ADD_ITEM` consumes the new target-override flag.

- [x] **Step 1: Extend the fixture and write the failing targeted-post test**

Store the registered class in `Fixture` so the new test can spawn two more actors:

```c
typedef struct {
    World *world;
    BreakKernel *kernel;
    BreakFlowGraph *graph;
    u32 class_id;
    Entity actor;
} Fixture;
```

In `fixture_make`, replace the local `class_id` with `f->class_id`, pass `&f->class_id` to `break_kernel_register_class`, and assign `spawn.class_id = f->class_id`. Add:

```c
static Entity fixture_spawn(Fixture *f) {
    BreakKernelSpawn spawn;
    spawn.class_id = f->class_id;
    spawn.position = vec3(1.0f, 2.0f, 3.0f);
    Entity entity = ENTITY_NULL;
    if (break_kernel_spawn(f->kernel, &spawn, &entity) != BREAK_KERNEL_OK) {
        return ENTITY_NULL;
    }
    return entity;
}

static u32 fixture_item_count(Fixture *f, Entity entity) {
    u32 count = UINT32_MAX;
    if (break_kernel_inventory_count(f->kernel, entity, 3u, &count) != BREAK_KERNEL_OK) {
        return UINT32_MAX;
    }
    return count;
}
```

Add this complete test and its `RUN_TEST` entry:

```c
TEST(targeted_post_preserves_default_and_targets_each_event_entity) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    Entity other = fixture_spawn(&f);
    ASSERT_TRUE(entity_valid(other));

    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_EVENT);
    u32 event = add(&f, d);
    u32 delay = add(&f, node(BREAK_FLOW_NODE_DELAY));
    d = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
    d.entity = f.actor;
    d.item_id = 3u;
    d.a = 1.0f;
    u32 add_item = add(&f, d);
    ASSERT_TRUE(event && delay && add_item);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     delay, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, delay, BREAK_FLOW_DELAY_EXEC_OUT,
                     add_item, BREAK_FLOW_EXEC_IN));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);

    ASSERT_EQ(break_flow_runtime_post(runtime, 5u, other, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 0u);
    ASSERT_EQ(fixture_item_count(&f, other), 0u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 1u);
    ASSERT_EQ(fixture_item_count(&f, other), 0u);

    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, other, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 1u);
    ASSERT_EQ(fixture_item_count(&f, other), 0u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 2u);
    ASSERT_EQ(fixture_item_count(&f, other), 1u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);

    u64 sequence = break_flow_runtime_next_sequence(runtime);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, ENTITY_NULL, 1.0f),
              BREAK_FLOW_INVALID);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), sequence);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}
```

- [x] **Step 2: Run RED before adding the API**

Run:

```bash
cmake --build build-remote-item --target test_break_flow_runtime -j16
```

Expected: compilation fails only because `break_flow_runtime_post_targeted` is undeclared. Do not add a stub merely to bypass this evidence.

- [x] **Step 3: Implement the minimal targeted-post path**

Declare the API in `break_flow.h`. Add `bool entity_targeted` to `BreakFlowEvent` and copy it in `enqueue`:

```c
event->entity_targeted = context ? context->entity_targeted : false;
```

Use a shared scalar-post helper with a `bool targeted` parameter. The existing public post passes `false`; the new API passes `true` and rejects an invalid or zero-index target before enqueueing:

```c
if (!entity_valid(entity) || entity.index == 0u) return BREAK_FLOW_INVALID;
context.entity_targeted = targeted;
```

Keep all existing owner, graph-revision, event lookup, finite-value, capacity, and sequence checks. Change only AddItem target selection:

```c
action.entity = context && context->entity_targeted ? context->entity : node->entity;
```

Do not apply the flag to `ENTITY_SET_POSITION`, vector post, camera, or shake.

- [x] **Step 4: Run GREEN and existing Flow regression**

Run:

```bash
cmake --build build-remote-item --target test_break_flow_runtime -j16
./build-remote-item/test_break_flow_runtime
ctest --test-dir build-remote-item --output-on-failure --no-tests=error \
  -R '^(test_break_flow_runtime|test_break_flow_serial|test_core_app_lifecycle_script_flow)$'
```

Expected: direct suite and all three CTest entries pass; local post 30 → item 61 remains in the lifecycle contract.

- [x] **Step 5: Prove the test catches the two target mutations**

Temporarily make AddItem ignore `entity_targeted`; the new test must fail because `other` stays at zero and the fixed actor receives both targeted items. Restore exactly. Temporarily make ordinary post set `entity_targeted=true`; the first half must fail because the fixed actor does not receive the ordinary event. Restore exactly and rerun Step 4.

实施记录：基线为 36/36。原计划的第三个 Actor 超出既有 fixture 的 `max_actors=2`，实际永久测试改用固定 Actor 与 `other` 作为两个 targeted 目标，未提高容量。2 tick DELAY 在第三次 runtime tick 才执行，因此测试同时断言前两次 tick 不入库、第三次入库。最终直接测试为 37/37，相关 CTest 为 3/3；两个目标选择变异均为 36 个通过、1 个预期失败，恢复后再次通过。

- [x] **Step 6: Commit Task 1**

```bash
git add engine/src/kernel/break_flow.h engine/src/kernel/break_flow_runtime.c \
  engine/tests/test_break_flow_runtime.c \
  docs/superpowers/plans/2026-12-23-remote-user-area-item-flow.md
git commit -m "flow: add targeted scalar event posts"
```

### Task 2: Exact-generation Flow queue cancellation

**Files:**
- Modify: `engine/src/kernel/break_flow.h:175-183`
- Modify: `engine/src/kernel/break_flow_runtime.c`
- Test: `engine/tests/test_break_flow_runtime.c`

**Interfaces:**
- Consumes: Task 1 targeted post and event context.
- Produces:
  ```c
  BreakFlowError break_flow_runtime_discard_entity(
      BreakFlowRuntime *runtime, Entity entity, u32 *out_discarded);
  ```

- [x] **Step 1: Write failing cancellation tests**

Build the same event → two-tick delay → AddItem graph as Task 1. Add:

```c
TEST(discard_entity_cancels_delay_without_touching_other_events) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    Entity other = fixture_spawn(&f);
    ASSERT_TRUE(entity_valid(other));
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_EVENT);
    u32 event = add(&f, d);
    u32 delay = add(&f, node(BREAK_FLOW_NODE_DELAY));
    d = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
    d.entity = f.actor;
    d.item_id = 3u;
    d.a = 1.0f;
    u32 add_item = add(&f, d);
    ASSERT_TRUE(event && delay && add_item);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     delay, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, delay, BREAK_FLOW_DELAY_EXEC_OUT,
                     add_item, BREAK_FLOW_EXEC_IN));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, other, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, other, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 3u);

    u64 now = break_flow_runtime_now_tick(runtime);
    u64 sequence = break_flow_runtime_next_sequence(runtime);
    u32 discarded = 0u;
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, other, &discarded), BREAK_FLOW_OK);
    ASSERT_EQ(discarded, 2u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_now_tick(runtime), now);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), sequence);
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, other, &discarded), BREAK_FLOW_OK);
    ASSERT_EQ(discarded, 0u);

    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 0u);
    ASSERT_EQ(fixture_item_count(&f, other), 0u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 1u);
    ASSERT_EQ(fixture_item_count(&f, other), 0u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}
```

Add a second test that posts one targeted event, edits the graph by adding a math node, and still requires cancellation to succeed:

```c
TEST(discard_entity_is_allowed_after_graph_revision_changes) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    u32 event = add(&f, node(BREAK_FLOW_NODE_EVENT));
    ASSERT_TRUE(event != 0u);
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, f.actor, 1.0f), BREAK_FLOW_OK);
    ASSERT_TRUE(add(&f, node(BREAK_FLOW_NODE_MATH_ADD)) != 0u);
    u32 discarded = 99u;
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, f.actor, &discarded), BREAK_FLOW_OK);
    ASSERT_EQ(discarded, 1u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 0u);
    ASSERT_EQ(break_flow_runtime_next_sequence(runtime), 2u);
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, ENTITY_NULL, &discarded),
              BREAK_FLOW_INVALID);
    ASSERT_EQ(discarded, 0u);
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, f.actor, NULL), BREAK_FLOW_INVALID);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}
```

Add a permanent same-index/different-generation test. The older generation is deliberately not live; cancellation before the first tick must remove only its event, proving both the generation comparison and that no stale retry can occur:

```c
TEST(discard_entity_does_not_match_a_new_generation) {
    Fixture f;
    ASSERT_TRUE(fixture_make(&f));
    Entity current = fixture_spawn(&f);
    ASSERT_TRUE(entity_valid(current));
    Entity old_generation = current;
    old_generation.generation++;
    BreakFlowNodeDesc d = node(BREAK_FLOW_NODE_EVENT);
    u32 event = add(&f, d);
    u32 delay = add(&f, node(BREAK_FLOW_NODE_DELAY));
    d = node(BREAK_FLOW_NODE_ENTITY_ADD_ITEM);
    d.entity = f.actor;
    d.item_id = 3u;
    d.a = 1.0f;
    u32 add_item = add(&f, d);
    ASSERT_TRUE(event && delay && add_item);
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, event, BREAK_FLOW_EVENT_EXEC_OUT,
                     delay, BREAK_FLOW_EXEC_IN));
    ASSERT_TRUE(edge(&f, BREAK_FLOW_PORT_EXEC, delay, BREAK_FLOW_DELAY_EXEC_OUT,
                     add_item, BREAK_FLOW_EXEC_IN));
    BreakFlowRuntime *runtime = break_flow_runtime_create(f.graph, f.kernel, NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, old_generation, 1.0f),
              BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_post_targeted(runtime, 5u, current, 1.0f), BREAK_FLOW_OK);
    u32 discarded = 0u;
    ASSERT_EQ(break_flow_runtime_discard_entity(runtime, old_generation, &discarded),
              BREAK_FLOW_OK);
    ASSERT_EQ(discarded, 1u);
    ASSERT_EQ(break_flow_runtime_pending_count(runtime), 1u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 0u);
    ASSERT_EQ(fixture_item_count(&f, current), 0u);
    ASSERT_EQ(break_flow_runtime_tick(runtime), BREAK_FLOW_OK);
    ASSERT_EQ(fixture_item_count(&f, f.actor), 0u);
    ASSERT_EQ(fixture_item_count(&f, current), 1u);
    break_flow_runtime_destroy(runtime);
    fixture_destroy(&f);
}
```

Extend `ThreadProbe` with `BreakFlowError targeted; BreakFlowError discard; u32 discarded;`. In `call_off_thread`, call both new APIs and require `BREAK_FLOW_REJECTED` in `non_owner_thread_cannot_mutate_runtime`:

```c
probe->targeted = break_flow_runtime_post_targeted(probe->runtime, 5u, probe->actor, 1.0f);
probe->discard = break_flow_runtime_discard_entity(probe->runtime, probe->actor,
                                                   &probe->discarded);
```

- [x] **Step 2: Run RED before adding cancellation**

Run:

```bash
cmake --build build-remote-item --target test_break_flow_runtime -j16
```

Expected: compilation fails only because `break_flow_runtime_discard_entity` is undeclared.

- [x] **Step 3: Implement stable exact-generation cancellation**

Declare the API and implement this complete behavior without a graph-revision check:

```c
BreakFlowError break_flow_runtime_discard_entity(
    BreakFlowRuntime *runtime, Entity entity, u32 *out_discarded) {
    if (!out_discarded) return BREAK_FLOW_INVALID;
    *out_discarded = 0u;
    BreakFlowError owner = break_flow_runtime_check_owner(runtime);
    if (owner != BREAK_FLOW_OK) return owner;
    if (!entity_valid(entity) || entity.index == 0u) return BREAK_FLOW_INVALID;
    u32 kept = 0u;
    for (u32 i = 0u; i < runtime->event_count; ++i) {
        const BreakFlowEvent event = runtime->events[i];
        if (event.entity.index == entity.index &&
            event.entity.generation == entity.generation) {
            (*out_discarded)++;
            continue;
        }
        runtime->events[kept++] = event;
    }
    runtime->event_count = kept;
    return BREAK_FLOW_OK;
}
```

Do not change `now_tick`, `next_sequence`, graph revision, actions, inputs, camera, or shake state.

- [x] **Step 4: Run GREEN and direct regression**

Run:

```bash
cmake --build build-remote-item --target test_break_flow_runtime -j16
./build-remote-item/test_break_flow_runtime
ctest --test-dir build-remote-item --output-on-failure --no-tests=error \
  -R '^(test_break_flow_runtime|test_break_flow_serial|test_core_app_lifecycle_script_flow)$'
```

Expected: all pass, including non-owner rejection and revision-independent cleanup.

- [x] **Step 5: Verify cancellation mutations and commit**

Temporarily stop after the first matching event; the permanent two-events-for-A test must fail with `discarded == 2` and A must retain a pending event. Restore. Temporarily match only `index`; the permanent same-index/new-generation test must fail because the current generation is discarded too. Restore. Temporarily reset `next_sequence=1`; the sequence assertion must fail. Restore and rerun Step 4.

实施记录：取消测试沿用两 Actor 容量，A 使用 `other`、B 使用固定 Actor，未引入第三个 Actor；delay 同样在第三次 tick 到期。最终直接测试为 40/40，相关 CTest 为 3/3。只取消一项得到 38 个通过、2 个预期失败；只比较 index 得到 39 个通过、1 个预期失败；重置 sequence 得到 38 个通过、2 个预期失败。恢复后再次全部通过。

```bash
git add engine/src/kernel/break_flow.h engine/src/kernel/break_flow_runtime.c \
  engine/tests/test_break_flow_runtime.c \
  docs/superpowers/plans/2026-12-23-remote-user-area-item-flow.md
git commit -m "flow: discard pending events by entity"
```

### Task 3: Production remote inventory, deterministic replay, and Snowflake loopback

**Files:**
- Modify: `engine/apps/core_app/core_app.c`
- Modify: `engine/CMakeLists.txt:6359-6368,6967-6979`
- Create: `engine/tests/test_core_app_level_users_item.cmake`
- Create: `engine/tests/data/core_app_level_users_item.scenario`
- Create: `engine/tests/test_core_app_remote_level_user_item.cmake`
- Create: `engine/tests/data/core_app_remote_level_user_item.scenario`
- Create: `engine/tests/data/core_app_remote_level_user_item_server.scenario`
- Modify: `.github/workflows/ci.yml:1514-1525`
- Modify: `engine/tests/test_ci_execution_semantics.cmake:448-452`

**Interfaces:**
- Consumes: Tasks 1–2, `CoreAppLevelUserActors`, `app_area_event`, `core_app_level_user_actors_sync`, and `break_kernel_inventory_count`.
- Produces:
  ```text
  event=level_user_flow kind=post|post_failed tick=N generation=G slot=S key=1001 status=E
  event=level_user_flow kind=discarded tick=N generation=G slot=S old_session=O entity=E entity_generation=H pending=D
  event=level_user_item tick=N generation=G slot=S entity=E entity_generation=H item=1 count=C
  ```

- [x] **Step 1: Add the deterministic replay fixture before production wiring**

Create `core_app_level_users_item.scenario`:

```text
core-app-scenario 1
seed 12648430
fixed-dt-ns 16666667
1 level
141 quit
```

The CMake test writes a generation-1 replay log for ticks 1..140, three present records per tick in ascending slot order:

```cmake
foreach(tick RANGE 1 140)
    set(ay0 0)
    set(ax1 0)
    set(ay1 0)
    set(ax2 0)
    set(ay2 0)
    if(tick LESS_EQUAL 35)
        set(ay0 8)
    endif()
    if(tick LESS_EQUAL 10)
        set(ax1 -8)
    endif()
    if(tick GREATER_EQUAL 11 AND tick LESS_EQUAL 60)
        set(ay1 8)
    endif()
    if(tick LESS_EQUAL 30)
        set(ax2 -8)
    endif()
    if(tick GREATER_EQUAL 31 AND tick LESS_EQUAL 65)
        set(ay2 8)
    endif()
    set(session2 11)
    if(tick GREATER_EQUAL 80)
        set(session2 12)
    endif()
    file(APPEND "${log}" "1 ${tick} 0 7 1 0 ${ay0} 0\n")
    file(APPEND "${log}" "1 ${tick} 1 9 1 ${ax1} ${ay1} 0\n")
    file(APPEND "${log}" "1 ${tick} 2 ${session2} 1 ${ax2} ${ay2} 0\n")
endforeach()
```

Before checking any new behavior, require a `level_user_area area=trigger kind=enter` line for each of slots 0, 1, and 2 so the RED cannot come from a fixture that never enters. Slot 0 enters at tick 34 and must receive exactly one item at tick 65, matching the local post 30 → item 61 baseline. Slot 1 also enters; parse its successful remote post tick and require its item at `post_tick + 31`. Slot 2 enters later and changes session at tick 80 before its delay expires: require one `kind=discarded` record for its old Entity, zero `level_user_item` lines for slot 2, and zero `flow kind=tick_failed` lines.

Run the app with `--render=record --audio=record --fixed-step --level-users-replay`. Require three successful remote posts (the third is subsequently cancelled), one item for slot 0 and one for slot 1, and no local `event=item`, `event=flow kind=post key=1001`, `event=haptic area=`, or item/chaser `play_3d` caused by these remote users.

Write `<Sequence Flags="4104" StartTime="0" EndTime="3"><Nodes/></Sequence>` into the work directory and repeat with `--movie`. Require remote Area traces to remain while all remote `kind=post` and `level_user_item` lines are absent. Register `test_core_app_level_users_item` beside the Area test with labels `headless;core_app` and timeout 120.

- [x] **Step 2: Add the real production Snowflake contract before production wiring**

Create `core_app_remote_level_user_item.scenario`:

```text
core-app-scenario 1
seed 1
fixed-dt-ns 16666667
150 key w 1
400 key w 0
500 quit
```

Create `core_app_remote_level_user_item_server.scenario` so the local server user never moves:

```text
core-app-scenario 1
seed 12648430
fixed-dt-ns 16666667
1 level
1500 quit
```

In `test_core_app_remote_level_user_item.cmake`, launch the real server and production client with the same `test_core_app_remote_launch.cmake` used by the movement test:

```cmake
set(ENV{CORE_APP_TEST_PSK} "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
execute_process(
    COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${SERVER_SCENARIO}"
        --trace "${WORK_DIR}/server.trace"
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/server.port"
        --net-poll-ms 1 --world-replication --prediction --level-users
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
        -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
        -DCLIENT_SCENARIO=${SCENARIO} -DCLIENT_LEVEL_USERS=1
        -P ${CMAKE_CURRENT_LIST_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
unset(ENV{CORE_APP_TEST_PSK})
```

Require both exit codes to be zero. Require exactly one server line matching `event=level_user_item tick=[0-9]+ generation=1 slot=0 entity=[0-9]+ entity_generation=[0-9]+ item=1 count=1`, at least one `event=level_user_flow kind=post` line, and zero local `event=item` lines. Require client `errors=0`, nonzero produced/acknowledged movement inputs with `move_acked_tick == move_last_tick`, and server `apply_failed=0`. Do not assert an exact network item tick.

Register `test_core_app_network_remote_level_user_item` beside the movement test with labels `network;snowflake;core_app;prediction` and timeout 180.

- [x] **Step 3: Run both new behavior contracts RED**

Run:

```bash
cmake --build build-remote-item --target core_app test_core_app_remote_driver -j16
ctest --test-dir build-remote-item --output-on-failure --no-tests=error \
  -R '^(test_core_app_level_users_item|test_core_app_network_remote_level_user_item)$'
```

Expected: both real runs exit their processes normally but fail their assertions because no remote `level_user_item` is produced. Do not proceed if the failure is missing assets, a build error, or a test-driver error.

- [x] **Step 4: Add the CI selection assertion RED**

Add to `test_ci_execution_semantics.cmake`:

```cmake
string(FIND "${snowflake_step}" "|test_core_app_network_remote_level_user_item|"
    snowflake_remote_level_user_item)
if(snowflake_remote_level_user_item EQUAL -1)
    fail("snowflake-replication-macos must execute the production level-user item scenario")
endif()
```

Run `ctest --test-dir build-remote-item --output-on-failure -R '^test_ci_execution_semantics$'`. Expected: RED because the workflow has no such selection. Then add the test to the Snowflake regex in `.github/workflows/ci.yml` and change both exact counts from 62 to 63. Do not weaken the token gate or claim the remote lane ran without credentials.

- [x] **Step 5: Preserve each remote Area event’s exact Entity**

Add `Entity entity` to `CoreAppPendingLevelUserArea` and assign `pending->entity = entity` in `app_area_event`. Keep the bounded queue and exact eight Area traces unchanged.

Add per-slot observation state to `CoreLevel`:

```c
u32 level_user_items[CORE_APP_LEVEL_USERS_MAX];
bool level_user_item_valid[CORE_APP_LEVEL_USERS_MAX];
```

Zero initialization means no observed inventory and no valid remote Actor.

- [x] **Step 6: Wrap Actor synchronization with old-Entity cancellation**

Implement `app_sync_level_user_actors(CoreApp *app, u32 tick)` and use it at both existing production sync call sites. The helper must:

1. Copy the old `entities` and `sessions` arrays.
2. Call `core_app_level_user_actors_sync` with the same World/kernel/class/users arguments as before.
3. For each old Entity replaced by `ENTITY_NULL` or a different `{index,generation}`, call `break_flow_runtime_discard_entity` before clearing observation state. On success, trace nonzero discard counts with tick, level generation, slot, old session, old Entity, and count.
4. Mark a removed Actor invalid. Initialize a newly created Actor’s observed item count to zero and mark it valid. Preserve counts for an unchanged Entity/session.
5. Return synchronization, cancellation, inventory, or trace failures instead of silently continuing.

Use exact identity comparisons:

```c
bool replaced = entity_valid(previous[i]) &&
    (previous[i].index != current.index ||
     previous[i].generation != current.generation);
bool created = entity_valid(current) &&
    (!entity_valid(previous[i]) ||
     previous[i].index != current.index ||
     previous[i].generation != current.generation);
```

Level destruction continues to use `core_app_level_user_actors_clear`; whole Flow runtime destruction already cancels the level queue.

- [x] **Step 7: Post remote trigger enters through the targeted API**

After writing each existing `level_user_area` trace, require trigger + enter + `!level->triggers_disabled` and an exact current Actor match with the pending Entity. Then call:

```c
BreakFlowError flow = break_flow_runtime_post_targeted(
    level->flow, CORE_APP_AREA_FLOW_EVENT, pending->entity, 1.0f);
```

Use `BREAK_FLOW_STALE` without calling the API if the current Actor no longer matches. Write `event=level_user_flow kind=post` only for `BREAK_FLOW_OK`; otherwise write `kind=post_failed` with the numeric status. Sight, leave, and disabled-trigger events never post. Do not enter the local pending-enter/sound/haptic path.

- [x] **Step 8: Observe authoritative remote inventory after Flow tick**

Implement `app_trace_level_user_items(CoreApp *app, u32 tick)` immediately after the existing local item observation and before remote intents are applied. For every valid slot, resolve its current Actor, query item 1 with `break_kernel_inventory_count`, and trace changes:

```c
"COREAPPTRACE version=1 event=level_user_item tick=%u generation=%" PRIu64
" slot=%u entity=%u entity_generation=%u item=%u count=%u\n"
```

Commit the saved count only after a successful trace. A newly valid Actor starts at zero, so creation alone emits nothing. Keep local `event=item`, `user_items`, pickup audio, and checkpoint formats unchanged.

- [x] **Step 9: Run focused GREEN and CI semantics**

Run:

```bash
cmake --build build-remote-item --target core_app test_core_app_remote_driver -j16
ctest --test-dir build-remote-item --output-on-failure --no-tests=error \
  -R '^(test_core_app_level_users_item|test_core_app_level_users_area|test_core_app_level_users_vehicle|test_core_app_runtime|test_core_app_lifecycle_script_flow|test_core_app_network_remote_level_user_item|test_core_app_network_remote_level_user_move|test_ci_execution_semantics)$'
```

Expected: all pass. The replay must show slot 0 item 65, slot 1 item `post+31`, slot 2 cancellation without stale retry, and no local effects. The real network test must show one authoritative remote item with no client inventory request.

- [x] **Step 10: Verify production mutations and commit**

Apply each temporary mutation independently and require the named test to fail: use ordinary post instead of targeted (replay item missing); ignore `NO_TRIGGERS` (movie replay posts three events); skip old-Entity discard (slot 2 cancellation missing); route into the local pending-enter path (local-isolation assertions fail). Restore exactly after each and rerun Step 9. The same-index/different-generation mutation is covered permanently in Task 2 rather than repeated with an unproven core_app trigger path.

实施记录：初次 replay 夹具暴露 slot 1 未进入 Area，改为 tick 1..10 横移、11..60 前进后，三个 slot 都有 trigger enter；RED 为三个远端 post 均为 0。真实 Snowflake RED 为远端物品 0，CI 选择 RED 为缺少新场景。实现后 replay 为 slot 0 `34→65`、slot 1 `47→78`、slot 2 `60→80 discard`，NO_TRIGGERS 保留 Area trace 但没有 post/item；一次真实网络观测为 `357→388`，该 tick 不作为固定合同。最终 focused 为 8/8。普通 post 使 slot 0 入库断言失败；忽略 NO_TRIGGERS 产生三条 post；跳过取消使 slot 2 discard 缺失；误入本地 pending-enter 产生三个本地 item，均被捕获。一次 `if(false)` 变异只产生 unused-variable 编译错误，未计作行为证据，改为 `replaced && false` 后取得上述行为 RED。恢复后 focused 再次 8/8。

```bash
git add engine/apps/core_app/core_app.c engine/CMakeLists.txt \
  engine/tests/test_core_app_level_users_item.cmake \
  engine/tests/data/core_app_level_users_item.scenario \
  engine/tests/test_core_app_remote_level_user_item.cmake \
  engine/tests/data/core_app_remote_level_user_item.scenario \
  engine/tests/data/core_app_remote_level_user_item_server.scenario \
  .github/workflows/ci.yml engine/tests/test_ci_execution_semantics.cmake \
  docs/superpowers/plans/2026-12-23-remote-user-area-item-flow.md
git commit -m "core_app: give remote area users flow items"
```

### Task 4: Documentation, ledger, full verification, and delivery

**Files:**
- Modify: `docs/superpowers/specs/2026-12-23-remote-user-area-item-flow-design.md`
- Modify: `docs/superpowers/plans/2026-12-23-remote-user-area-item-flow.md`
- Modify: `docs/design/flow_graph.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py` only if its exact delivered/open-row tuple counts require the established update

- [x] **Step 1: Record the implemented behavior without widening the claim**

Document both new APIs, the fact that only AddItem consumes target override, exact-generation cancellation, remote post/item/discard traces, `NO_TRIGGERS`, and Flow-before-session-change ordering. State that full item `PickUp`, item presentation/RMI, generic trigger mapping, client inventory replication/rendering/saves, and complete CryENGINE parity remain open.

Add a delivered ledger row using the actual Task 3 short commit, anchor `event=level_user_item` in `engine/apps/core_app/core_app.c`, and `test_core_app_level_users_item`. Narrow the existing open row to full item entities/presentation and the other still-open interactions; keep the existing historical line references and one-line-per-reference format. Run:

```bash
python3 engine/tests/test_status_ledger.py .
python3 engine/tests/verify_status_ledger.py .
```

Expected: the delivered count increases by one and both reports have zero findings.

- [x] **Step 2: Run focused ASan+UBSan verification**

Run:

```bash
cmake --build build-remote-item-asan --target \
  test_break_flow_runtime core_app test_core_app_remote_driver -j6
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
ctest --test-dir build-remote-item-asan --output-on-failure --no-tests=error \
  -R '^(test_break_flow_runtime|test_core_app_level_users_item|test_core_app_level_users_area|test_core_app_network_remote_level_user_item)$'
```

Expected: 4/4 PASS with no AddressSanitizer, LeakSanitizer, UBSan, or runtime-error diagnostic.

- [x] **Step 3: Build all default and registered fuzz targets, then run full CTest**

Run:

```bash
cmake --build build-remote-item -j16
cmake --build build-remote-item -j16 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak \
  fuzz_asset_gltf fuzz_mycompose_tree fuzz_mycompose_intent \
  fuzz_core_app_checkpoint fuzz_core_app_scenario fuzz_core_app_network \
  fuzz_core_app_identity_shared fuzz_world_delta_wire \
  fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context \
  fuzz_core_app_character_prediction fuzz_break_online_voice \
  fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster fuzz_break_xml \
  fuzz_update_manifest fuzz_http_head fuzz_break_identity_directory_wire \
  fuzz_break_identity_directory_cache fuzz_editor_remote
ctest --test-dir build-remote-item --output-on-failure --no-tests=error -j3
```

Expected: zero FAIL. Record the actual registered/pass/SKIP counts; the registration count must be baseline + the two new tests, and only documented conditional SKIP entries are allowed.

- [x] **Step 4: Run all repository and CI contracts**

Run:

```bash
ctest --test-dir build-remote-item --output-on-failure --no-tests=error \
  -R '^(test_status_ledger|test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract|test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
python3 engine/tests/verify_status_ledger.py .
git diff --check origin/master...HEAD
```

Expected: 7/7 PASS, Git ledger zero findings, and no whitespace error. Remove only temporary artifacts created by this slice; do not delete pre-existing files.

- [x] **Step 5: Commit documentation and inspect the exact delivery**

Update plan checkboxes to match completed work and record actual evidence in `Implementation_Status.md`, including RED/GREEN, mutation, sanitizer, full-suite, and contract results. Then run:

```bash
git status --short
git diff --stat origin/master...HEAD
git log --oneline origin/master..HEAD
git add docs engine/tests/test_status_ledger.py \
  docs/superpowers/plans/2026-12-23-remote-user-area-item-flow.md
git commit -m "docs: record remote level user item flow"
```

If `test_status_ledger.py` did not change, stage it only if present in `git diff --name-only`; do not create a fake metadata edit. After commit, require `git status --short` to be clean and rerun the full build/fuzz/CTest gate from Step 3 and all repository/CI contracts from Step 4 on the final documentation HEAD.

- [ ] **Step 6: Push without rewriting history and record remote boundaries**

Fetch and require the remote to be an ancestor, then use a normal fast-forward push:

```bash
git fetch origin
git merge-base --is-ancestor origin/master HEAD
git push origin master
git ls-remote origin refs/heads/master
git rev-parse HEAD
```

The two printed SHAs must match and `git status --short --branch` must be clean. Query the actual `CI`, `windows-d3d12`, `proton-d3d12`, and Snowflake lane results. Record success, cancellation, queueing, missing token, and NOT RUN boundaries honestly; do not mark the long-lived CryENGINE parity goal complete.

### Task 5: Clean-room CMP0054 compatibility hotfix

**Files:**
- Modify: `engine/tests/test_core_app_level_users_item.cmake`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/plans/2026-12-23-remote-user-area-item-flow.md`

- [x] **Step 1: Reproduce the remote policy failure locally**

Use CMake 3.31 with `cmake_policy(SET CMP0054 OLD)` in a temporary copy of the replay driver. The unquoted `if(suffix STREQUAL "movie")` condition skips `--movie` and produces the same three remote posts as the remote Clean-room failure.

- [x] **Step 2: Apply and verify the minimal fix**

Change only the condition to `if("${suffix}" STREQUAL "movie")` and commit as `d4f222c7`. The same OLD-policy reproduction and the default-policy replay both pass.

- [x] **Step 3: Verify the standard clean-room path**

Run `clean_room_build.sh` with `GIT_CEILING_DIRECTORIES` set to the worktree so Git metadata discovery matches the CI export boundary. Result: 579 total = 572 PASS + 7 SKIP + 0 FAIL (253.95 seconds), ending with `CLEAN-ROOM OK (backend=vulkan)`. Record local overlay/pkg-config and parent-repository metadata issues as environment evidence, not product failures.

- [ ] **Step 4: Deliver the hotfix and confirm the remote matrix**

Fast-forward the hotfix and documentation to `master`, push normally, and record the actual remote Clean-room, CI, Windows, Proton, and Snowflake outcomes without claiming them in advance.
