# Core App Shake Scene Entity Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Register one real, non-rendered `Shake` scene entity and make its transform and reference `Shake.Properties` drive the existing view-shake path with reference initialization and checkpoint behavior.

**Architecture:** Add entity id 8 through the existing BSCN/actor-sidecar/class-registry path, not a proxy/extension hierarchy. The scene has one source; an explicit `CoreAppConfig.environment_shake` remains a compatibility override. `break_lua_runtime_get_module_path_value` reads the actual `Shake.Properties` table, while old explicit-source wrapper functions remain supported. A source created only by the scene creates a MovieView lazily when the client enters its radius, avoiding an unrelated default-FOV change in ordinary no-`--movie` runs.

**Tech Stack:** C11, existing BSCN/scene serializer, `break_kernel` class registry, `break_lua` protected path lookup, `movie_environment_shake`, core_app asset baker, CMake/CTest.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-16-core-app-shake-entity-design.md` and the delivered Phase 1 API. Only one scene source is in scope; do not add a generic extension framework, multi-source checkpoint, or new dependency.
- Keep the seven named materials and seven visible draws unchanged. The source uses node index 7/entity id 8, `has_mesh=false`, mesh index 0, hidden material index 6, and transform `(0,1,-32)`. `CORE_APP_WORLD_OBJECTS` must become 9 for eight scene objects plus the stream object.
- `CShake::Init` defaults are Radius 30 / Shake 0.05. A missing/non-table `Shake.Properties` rejects staging. With that table present, missing or non-numeric individual fields leave their defaults; finite numeric values outside `f32` still reject rather than overflow.
- Explicit configuration wins over the scene source and retains its existing `get_radius`/`get_shake` behavior. The formal source must also work with the unmodified reference script, which has no such wrappers.
- The formal source is enabled, but an absent view is created lazily only when the client is strictly inside `radius²`. A no-`--movie` run with the stock source at `(0,1,-32)` must not gain a MovieView or change its previous camera/FOV baseline. Existing explicit-source and checkpoint-created view behavior remains compatible.
- checkpoint stays at runtime v6, body 528/file 544. It saves the selected source state; no new origin field is serialized. Scene/configuration staging determines the origin again on load. v5 keeps its no-saved-source behavior.
- Use TDD: observe every new behavior test fail for the intended reason before implementation, use real assets/Lua/view traces, and restore all temporary mutations before committing.
- Work from `/home/timeshift/opensource/break` on the user-authorized `master` checkout. Use `build-predict` normally and `build-cry-asan` with `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1` and `UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1`.
- Avoid upstream directory names that collide with the repository's legacy domain-word ban and keep the naming contracts strict. Do not claim multi-source support, MovieView transient continuation, or unrun platform/GPU acceptance.

---

### Task 1: Bake and register the non-rendered Shake entity

**Files:**
- Modify: `engine/apps/core_app/core_app_asset_bake.c` (entity counts, node/material generation, embedded `shake.lua`).
- Modify: `engine/apps/core_app/core_app.c` (class names and object capacity only in this task).
- Modify: `engine/assets/core_app/shake.lua`.
- Modify generated assets: `engine/assets/core_app/level.bscn`, `engine/assets/core_app/actors.sidecar`.
- Test: `engine/tests/test_core_app_assets.c` near `scene_and_actor_sidecar_roundtrip_through_p1_reader`.

**Interfaces:**
- Consumes: existing `scene_save_binary`, `break_kernel_register_class`, `break_kernel_level_open`, and the seven-material scene manifest.
- Produces: entity id 8 mapped to class `Shake`, an invisible node at `(0,1,-32)`, and a bundled script exposing `Shake.Properties` plus legacy `get_radius`/`get_shake` wrappers.

- [x] **Step 1: Strengthen the real asset/class test and observe RED**

Update the existing asset test to register all eight class names and require eight native class ticks, nine world entity slots, eight scene nodes, seven materials, and eight manifest resources. Assert that node 7 has no mesh, reuses mesh 0/material 6, and has translation `(0,1,-32)`. Use independent literals, not the baker's arrays:

```c
static const char *const class_names[] = {
    "Ground", "User", "Chaser", "DynamicWall", "Vehicle",
    "VisibleColor", "HiddenColor", "Shake"
};
ASSERT_EQ(world->entity_count, 9u);
for (u32 i = 1; i <= 8u; ++i) {
    ASSERT_TRUE(world_entity_exists(world, world->entities[i]));
}
break_kernel_tick(app, 1.0f / 60.0f);
ASSERT_EQ(tick, 8u);
ASSERT_EQ(hook.scene.node_count, 8u);
ASSERT_EQ(hook.scene.material_count, 7u);
ASSERT_EQ(hook.scene.resource_count, 8u);
ASSERT_FALSE(hook.scene.nodes[7].has_mesh);
ASSERT_EQ(hook.scene.nodes[7].mesh_index, 0u);
ASSERT_EQ(hook.scene.nodes[7].material_idx, 6u);
ASSERT_FLOAT_EQ(hook.scene.nodes[7].world_transform.e[3][0], 0.0f, 0.0f);
ASSERT_FLOAT_EQ(hook.scene.nodes[7].world_transform.e[3][1], 1.0f, 0.0f);
ASSERT_FLOAT_EQ(hook.scene.nodes[7].world_transform.e[3][2], -32.0f, 0.0f);
```

Run:

```bash
make -C build-predict -j16 core_app_asset_bake test_core_app_assets
./build-predict/test_core_app_assets
```

Expected: the current seven-node/eight-class fixture fails these assertions. Keep all 24 tests; this is an updated real-asset contract, not a new binary target.

- [x] **Step 2: Implement the eighth entity and reference script**

Set `CORE_APP_LEVEL_ENTITIES` to 8, retain `CORE_APP_LEVEL_MATERIALS=7`, add `Shake` to both class-name arrays, and change `CORE_APP_WORLD_OBJECTS` to 9. Append `{0,1,-32}` and a zero-scale-irrelevant invisible node scale such as `{0.5f,0.5f,0.5f}`. During node generation, initialize materials only for `i < CORE_APP_LEVEL_MATERIALS`; use `material_idx = i < 7 ? i : 6`, `mesh_index=0`, and `has_mesh = i < 6`. Do not read `colors[7]` or add a `Shake` material target.

Use the reference script table and no-op lifecycle methods/events, then append only the legacy adapters:

```lua
Shake = {
    type = "Shake",
    Properties = {Radius = 30.0, Shake = 0.05},
    Editor = {Icon = "shake.bmp"},
}
function Shake:OnInit() self:OnReset() end
function Shake:OnPropertyChange() self:OnReset() end
function Shake:OnReset() end
function Shake:OnSave(tbl) end
function Shake:OnLoad(tbl) end
function Shake:OnShutDown() end
function Shake:Event_Enable(sender) end
function Shake:Event_Disable(sender) end
Shake.FlowEvents = {
    Inputs = {
        Disable = {Shake.Event_Disable, "bool"},
        Enable = {Shake.Event_Enable, "bool"},
    },
    Outputs = {Disable = "bool", Enable = "bool"},
}
function get_radius() return Shake.Properties.Radius end
function get_shake() return Shake.Properties.Shake end
```

Embed the same script in `bake_text_assets`. Regenerate, rather than hand-editing binary BSCN:

```bash
make -C build-predict -j16 core_app_asset_bake
./build-predict/core_app_asset_bake --output engine/assets/core_app
```

The 14-file formal asset list stays unchanged; only `level.bscn`, `actors.sidecar`, and `shake.lua` change among those files.

- [x] **Step 3: Verify assets and commit**

Run `test_core_app_assets`, `test_core_app_formal_assets`, `test_core_app_checkout_attributes`, `test_core_app_baker_diagnostics`, `test_core_app_naming_contract`, and `test_repo_naming_contract` through CTest. All must pass. Confirm `git diff --check` and inspect the generated sidecar (eight rows) and script. Commit with `core_app: register shake scene entity`.

### Task 2: Activate the scene source without changing the default camera

**Files:**
- Modify: `engine/src/movie/movie_environment_shake.h` and `.c`.
- Test: `engine/tests/test_movie_view.c` near the environment-shake tests.
- Modify: `engine/apps/core_app/core_app.c` near class indices, `CoreLevel`, `app_shake_properties`, `app_tick_level`, and the final environment update.
- Test: `engine/tests/test_core_app_runtime.c` near the existing Shake tests.

**Interfaces:**
- Consumes: the Task 1 scene/script and the delivered `break_lua_runtime_get_module_path_value` result types.
- Produces:
  ```c
  bool movie_environment_shake_in_range(
      const MovieEnvironmentShake *shake, MovieVec3 client_position);
  ```
  The existing update keeps its signature and uses the same strict `dist2 < radius * radius` predicate. `CoreLevel` also tracks `environment_shake_from_level` locally (not in checkpoint).

- [x] **Step 1: Add range and formal-runtime failing tests**

Add `environment_shake_range_query_matches_the_strict_update_boundary` to `test_movie_view`: zero distance is inside, exactly `radius` is outside, a larger distance is outside, and the existing update returns the same result. Expect 35/35 after implementation; the new declaration must initially cause a compile failure.

Add these six real core_app tests. The first is a characterization guard for existing no-movie behavior and must remain green; the other five must fail after Task 1 because the scene source is not yet selected:

1. `formal_shake_out_of_range_preserves_no_movie_baseline`: run the stock assets without `--movie` or an explicit source for 12 ticks. Require normal shutdown and no `event=view ` or `event=movie ` records. This prevents an unconditional view/FOV change.
2. `formal_shake_entity_properties_create_view_on_demand`: copy the formal assets and replace `shake.lua` with the unmodified reference `Shake` table, using `Radius=35` and `Shake=0.2`, with no wrapper functions. Run without `--movie`/explicit source. Require all 89 view frames and differences from a movie-enabled control whose `Radius=30` keeps the `(0,1,-32)` source out of range. Assert changes begin at tick 1, proving the nested property lookup and same-tick view creation.
3. `formal_shake_missing_property_fields_keep_reference_defaults`: compare `Shake={Properties={}}` against `Shake={Properties={Radius=0}}`, both with the empty movie file. Scenario:

   ```text
   core-app-scenario 1
   seed 12648430
   fixed-dt-ns 16666667
   1 level
   1 key s 1
   30 key s 0
   60 quit
   ```

   Use the existing `movie_view_trace_run` helper, which produces 89 frames through tick 89. Require no differences through tick 15 and differences after tick 30. The backward movement enters the default Radius 30 only after tick 23; missing Radius must not become zero.
4. `formal_shake_missing_properties_table_is_rejected`: replace the script with `Shake = {}` and no explicit config. Require a nonzero exit and `stage=simulation`, proving that the formal path does not silently invent defaults when `CShake::Init` would fail.
5. `formal_shake_checkpoint_restores_entity_properties`: save a formal source with `Radius=35`, `Shake=0.2`, no `--movie`, and no explicit config at tick 45. Load the same checkpoint at tick 1 into an asset root whose script has the reference defaults 30/0.05, also without `--movie` or explicit config. Compare the uninterrupted saved run's 89 view frames to the restored run. Loading must restore Radius 35 and create the view on demand; loader defaults must not win.
6. `formal_shake_rejects_a_misclassified_source_entity`: replace `8 Shake` in the sidecar with `8 Ground` and use `Radius=35`. Require a nonzero exit and `stage=simulation`, proving that a valid node index without the corresponding `Shake` actor class cannot activate the source.

- [x] **Step 2: Implement the shared range predicate and source selection**

Factor the range predicate from `movie_environment_shake_update` into the new function, retaining the strength formula and strict comparison in the update.

Add `CORE_APP_SHAKE_NODE_INDEX=7` and `CORE_APP_SHAKE_ENTITY_INDEX=8`. In `app_shake_properties`, first apply the existing explicit-config branch exactly as before. If explicit config is absent and the scene contains a live id-8 source, select its node position, set `environment_shake_from_level=true` and enabled=1, and read the actual property table. Otherwise keep the source disabled.

The formal property code follows this exact policy:

```c
static const char *properties_path[] = {"Shake", "Properties"};
static const char *radius_path[] = {"Shake", "Properties", "Radius"};
static const char *shake_path[] = {"Shake", "Properties", "Shake"};
BreakLuaPathValue table;
if (break_lua_runtime_get_module_path_value(candidate->lua, "shake",
        properties_path, 2u, &table) != BREAK_LUA_OK ||
    table.type != BREAK_LUA_PATH_TABLE) {
    return BREAK_RUNTIME_FAILED;
}
for (u32 i = 0u; i < 2u; ++i) {
    const char *const *path = i == 0u ? radius_path : shake_path;
    BreakLuaPathValue value;
    if (break_lua_runtime_get_module_path_value(candidate->lua, "shake", path, 3u,
                                                &value) != BREAK_LUA_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    if (value.type == BREAK_LUA_PATH_NUMBER) {
        if (!isfinite(value.number) || value.number > FLT_MAX || value.number < -FLT_MAX) {
            return BREAK_RUNTIME_FAILED;
        }
        if (i == 0u) candidate->environment_shake.radius = (f32)value.number;
        else candidate->environment_shake.shake = (f32)value.number;
    }
}
```

The `movie_environment_shake_init` defaults remain in effect for NIL/OTHER fields. Do not copy config Radius/Shake into the formal source.

- [x] **Step 3: Create a formal view only on entry and run focused tests**

At the start of `app_tick_level`, retain the old create-on-demand behavior only for enabled sources not marked `environment_shake_from_level`. After the final User position is known and before `movie_environment_shake_update`, add the formal branch:

```c
if (app->movie == NULL && level->environment_shake_enabled != 0u &&
    level->environment_shake_from_level &&
    movie_environment_shake_in_range(&level->environment_shake,
        (MovieVec3){position.e[0], position.e[1], position.e[2]})) {
    result = app_ensure_flow_movie(app);
    if (result == BREAK_RUNTIME_OK) result = app_start_movie(app);
    if (result != BREAK_RUNTIME_OK) return result;
}
```

The subsequent update uses the already restored `level->environment_shake_enabled` and `level->environment_shake`. A view already supplied by `--movie`, Camera flow, or an explicit source is not recreated. An out-of-range formal source with no view therefore emits no movie/view records and retains the old camera.

Run `test_movie_view` and `test_core_app_runtime` normally and with ASan+UBSan. Expected: 35/35 and 144/144. Run asset and naming contracts as well, then commit with `core_app: activate shake scene entity`.

### Task 3: Disabled checkpoint fixture maintenance

**Files:**
- Test: `engine/tests/test_core_app_runtime.c` (the runtime rewrite helper and disabled-source fixture).

**Interfaces:**
- Consumes: Task 2's formal source and the existing v6 runtime state.
- Produces: `checkpoint_rewrite_runtime` gains a final `u32 enabled_override` parameter, where `UINT32_MAX` means preserve the saved value and 0/1 explicitly replace it for a fixture.

- [x] **Step 1: Preserve disabled-source coverage with a real v6 fixture**

The stock scene now always has an enabled formal source, so the old test that saved a disabled source by passing `environment_shake=false` no longer has that fixture. Keep the behavioral assertion by generating a valid v6 checkpoint whose enabled field is explicitly changed to 0 while Radius=30 and Shake=0.05 remain nonzero. Use the existing second-generation manifest writer rather than mutating bytes without updating hashes:

```c
ASSERT_TRUE(checkpoint_rewrite_runtime(checkpoint, 6u, 528u, 544u, 0u));
```

Update the v5 and truncated calls to pass `UINT32_MAX`. In the disabled test, inspect `runtime_2.bin` and require enabled=0 with the nonzero properties, then require the disabled checkpoint to match the no-shake control even when the loader enables an explicit source. This tests disabled restore behavior, not the obsolete assumption that `environment_shake=false` disables the formal entity.

- [x] **Step 2: Verify all runtime and compatibility cases**

Run normal and sanitizer runtime tests; expect 144/144. Run the existing explicit-source checkpoint tests unchanged to prove precedence and v5 behavior, then commit with `core_app: update shake disabled checkpoint fixture`. Do not change the runtime version or body layout.

### Task 4: Documentation, full verification, review, and delivery

**Files:**
- Modify: `docs/superpowers/specs/2026-12-16-core-app-shake-entity-design.md` (mark the formal phase delivered only after tests pass).
- Modify: `docs/design/movie_sequence.md`, `docs/design/core_app_integration.md`, `docs/cross_engine/missing_capabilities.md`, and `docs/Implementation_Status.md`.

- [x] **Step 1: Record exact behavior and evidence**

Document the single invisible id-8 source, seven unchanged materials/draws, nine object slots including the stream, `(0,1,-32)`, nested property reads and defaults, explicit-source precedence, lazy view creation, and unchanged runtime v6. Record the actual `test_core_app_assets`, `test_movie_view`, `test_core_app_runtime`, focused sanitizer, naming, and mutation results. Distinguish a real formal scene source from multi-source support and from a generic Cry extension hierarchy.

- [x] **Step 2: Run the full suite on the committed implementation**

Commit all implementation changes before this step so archive-based contracts include them. Run:

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
```

Require all registered tests to pass except existing configuration-dependent skips. Investigate each failure by its actual output; do not relabel distinct failures as one known issue or modify unrelated network code.

- [x] **Step 3: Request independent read-only review and fix findings**

Review the asset/class registration, material bounds, hidden object capacity, reference defaults, explicit precedence, source origin across checkpoint load, strict range/lazy view timing, and whether disabled/v5 fixtures still test their stated behavior. Require tests for each Critical or Important finding, followed by targeted and full re-verification as appropriate. Do not infer real GPU, Windows, macOS, multi-source, or full movie continuation acceptance.

- [x] **Step 4: Record final results and push**

Append actual full-suite and review results to the status documents. Run the archive/naming/source-encoding contracts on the final HEAD, fetch/rebase if needed, rerun any verification required by changed code, then push with `git push origin master`. Confirm a clean tree and equal local/remote SHAs. Do not mark the entire CryENGINE parity goal complete.
