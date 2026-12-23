# Production Entity Scope Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make legacy publication and reliable log paths call `break_net_entity_scope_keep` for every prediction slot, rejecting unbound or wrong persistent identities without changing normal AOI behavior or wire bytes.

**Architecture:** Move the existing slot-id map creation into prediction-slot setup so it exists independently of `--world-client-view`. Add a borrowed `BreakNetEntityScope` to the existing per-connection interest context and invoke it after all current physical rules. Expose that map through the existing test-only world view and use real binding removal to prove the production filter rejects an otherwise physically visible slot.

**Tech Stack:** C11, `BreakNetEntityMap`, `BreakWorldSnapshotEntityFilter`, `CoreAppNetTransport`, CMake/CTest, Clang ASan+UBSan, existing Snowflake loopback tests.

Spec: `docs/superpowers/specs/2026-12-23-production-entity-scope-design.md`.

## Global Constraints

- Do not integrate `break_aoi_compute` or a spatial grid; preserve the intentional 8-slot/u32-ring design.
- Preserve existing fixed-object, distance, same-group, level-user, and unslotted rules and their normal wire output.
- Use the same slot-id map for client-view merge and scope; do not allocate a second identity namespace.
- No changes to Snowflake source, wire schemas, message IDs, client authority, or public network formats.
- The production change must be preceded by observed RED on the same baseline. Test-only mutation of real map bindings is allowed; do not mock the filter result.
- Legacy and reliable behavior must both be verified. Remote CI and token-gated lanes are reported only when actually executed.

---

## File Structure

- `engine/apps/core_app/core_app_net_transport.h`: add the borrowed map pointer to `CoreAppNetWorldTestView`.
- `engine/apps/core_app/core_app_net_transport.c`: own slot-id map lifecycle, per-pass scope, and final scope call.
- `engine/tests/test_core_app_net_transport.c`: map-existence contract and real unbind rejection tests.
- Documentation and status files listed in Task 3: behavior, evidence, and narrowed remaining boundaries.

### Task 1: Make persistent slot IDs independent of client-view mode

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.h:263-292`
- Modify: `engine/apps/core_app/core_app_net_transport.c:1310-1378,1408-1449,5046-5087`
- Test: `engine/tests/test_core_app_net_transport.c`

**Interfaces:**
- Consumes: existing `client_view_ids`, `client_view_slot_ids`, `world_prediction_slots`, and `world_prediction_slots_created`.
- Produces: `CoreAppNetWorldTestView.prediction_ids`, a borrowed `BreakNetEntityMap *` valid for every created prediction world, with or without `--world-client-view`.

- [x] **Step 1: Add the failing map-existence test**

Add this test near the other world-prediction tests and register it in `TEST_MAIN_BEGIN`:

```c
TEST(prediction_ids_exist_without_client_view) {
    AspectTransportFixture fixture;
    const BreakConnectionKey keys[3] = {0x7e01u, 0x7e02u, 0x7e03u};
    const i32 positions[3] = {0, 5, 100};
    int slots[3] = {-1, -1, -1};
    ASSERT_TRUE(world_interest_three_bodies(&fixture, "core_app_prediction_ids.port", false,
                                            10u, keys, positions, slots));
    CoreAppNetWorldTestView view;
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_NOT_NULL(view.prediction_ids);
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        BreakNetEntityId id = 0u;
        u32 world_key = 0u;
        Entity entity = ENTITY_NULL;
        ASSERT_EQ(break_net_entity_map_id(view.prediction_ids, 1u,
                                          view.prediction_slots[i], &id),
                  BREAK_NET_ENTITY_OK);
        ASSERT_TRUE(id != 0u);
        ASSERT_EQ(break_net_entity_map_entity(view.prediction_ids, id, &world_key, &entity),
                  BREAK_NET_ENTITY_OK);
        ASSERT_EQ(world_key, 1u);
        ASSERT_EQ(entity.index, view.prediction_slots[i].index);
        ASSERT_EQ(entity.generation, view.prediction_slots[i].generation);
    }
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}
```

The fixture does not enable `world_client_view`, so the test proves the map exists independently of merge support.

- [x] **Step 2: Run RED for the missing test view field**

Run:

```bash
cmake -S engine -B build-entity-scope -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_TESTS=ON \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-entity-scope --target test_core_app_net_transport -j16
```

Expected: compilation fails because `CoreAppNetWorldTestView` has no member `prediction_ids`. Do not proceed on an unrelated fixture error.

- [x] **Step 3: Move map creation into prediction-slot setup**

Add `#include <ecs/net_entity_map.h>` to `core_app_net_transport.h`. Add the borrowed field to `CoreAppNetWorldTestView` and assign `out->prediction_ids = transport->client_view_ids` in `core_app_net_transport_world_for_test`.

Move `BreakNetEntityMapConfig map_config = {CORE_APP_NET_MAX_CONNECTIONS, 1u}` plus `break_net_entity_map_create` and the slot-bind loop out of `net_client_view_create` and into the end of `net_world_create_prediction_slots`, immediately before `world_prediction_slots_created = true`. Bind every `world_prediction_slots[i]` into `client_view_slot_ids[i]` with `world_key=1`. `net_client_view_create` must only require that the map already exists and construct the merge; `net_client_view_destroy` retains the single destroy/reset path.

- [x] **Step 4: Run map and merge regression**

Run:

```bash
cmake --build build-entity-scope --target test_core_app_net_transport core_app test_core_app_remote_driver test_core_app_net_client -j16
./build-entity-scope/test_core_app_net_transport
ctest --test-dir build-entity-scope --output-on-failure --no-tests=error \
  -R '^(test_core_app_net_transport|test_core_app_network_remote_client_view|test_core_app_network_world_level_users)$'
```

Expected: the new map test and all existing client-view/level-user tests pass, including merge and rebaseline.

实施记录：基线为 176/176；新 map-existence 测试先因 `CoreAppNetWorldTestView` 缺少 `prediction_ids` 编译 RED。映射创建前移后，直接测试为 177/177。首次网络回归另因未构建 `test_core_app_net_client` 而缺少客户端可执行文件，不是产品失败；补建后 client-view、world-level-users 与 net transport 为 3/3。计划中的相关构建目标已包含该客户端。

- [x] **Step 5: Commit Task 1**

```bash
git add engine/apps/core_app/core_app_net_transport.h \
  engine/apps/core_app/core_app_net_transport.c \
  engine/tests/test_core_app_net_transport.c \
  docs/superpowers/plans/2026-12-23-production-entity-scope.md
git commit -m "core_app: create prediction entity ids for all modes"
```

### Task 2: Reject unbound slots through the production scope predicate

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.c:252-272,1630-1731`
- Test: `engine/tests/test_core_app_net_transport.c`

**Interfaces:**
- Consumes: Task 1 map and `core_app_net_transport_world_prediction_view_for_test`.
- Produces: `CoreAppNetPredictionInterest.scope`, used as the final `break_net_entity_scope_keep` check after all existing rules.

- [x] **Step 1: Add failing legacy and reliable unbind tests**

Add this helper and both test registrations. `slots[1]` is within the viewer's radius before and after unbinding, so only the missing persistent identity can explain its removal:

```c
static void prediction_scope_unbound_slot_culls(bool reliable) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey keys[3] = {0x7e01u, 0x7e02u, 0x7e03u};
    const i32 positions[3] = {0, 5, 100};
    int slots[3] = {-1, -1, -1};
    bool ready = world_interest_three_bodies(&fixture,
        reliable ? "core_app_scope_unbound_reliable.port" : "core_app_scope_unbound_legacy.port",
        reliable, 10u, keys, positions, slots);
    bool before_has = false, after_own = false, after_released = false, after_far = false;
    bool mapped = false, released_ok = false, destroyed;
    BreakWorldSnapshot *snapshot = NULL;
    BreakWorldSnapshot *before = NULL;
    BreakWorldSnapshot *after = NULL;
    BreakNetEntityId released = 0u;
    if (ready) {
        core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
        if (core_app_net_transport_world_for_test(fixture.transport, &view)) {
            snapshot = break_world_snapshot_build(view.authoritative, view.schemas, fixture.tick + 1u);
        }
        if (snapshot) {
            before = core_app_net_transport_world_prediction_view_for_test(
                fixture.transport, keys[1], snapshot);
            before_has = before && break_world_snapshot_has_entity(before,
                view.prediction_slots[slots[1]]);
            mapped = break_net_entity_map_id(view.prediction_ids, 1u,
                view.prediction_slots[slots[1]], &released) == BREAK_NET_ENTITY_OK;
            released_ok = mapped &&
                break_net_entity_map_release(view.prediction_ids, released) == BREAK_NET_ENTITY_OK;
            after = core_app_net_transport_world_prediction_view_for_test(
                fixture.transport, keys[1], snapshot);
            if (after) {
                after_own = break_world_snapshot_has_entity(after, view.prediction_slots[slots[0]]);
                after_released = break_world_snapshot_has_entity(after,
                    view.prediction_slots[slots[1]]);
                after_far = break_world_snapshot_has_entity(after, view.prediction_slots[slots[2]]);
            }
        }
    }
    break_world_snapshot_release(before);
    break_world_snapshot_release(after);
    break_world_snapshot_release(snapshot);
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);
    ASSERT_TRUE(ready);
    ASSERT_NOT_NULL(view.prediction_ids);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_NOT_NULL(before);
    ASSERT_TRUE(before_has);
    ASSERT_TRUE(mapped);
    ASSERT_TRUE(released_ok);
    ASSERT_NOT_NULL(after);
    ASSERT_TRUE(after_own);
    ASSERT_FALSE(after_released);
    ASSERT_FALSE(after_far);
    ASSERT_TRUE(destroyed);
}

TEST(prediction_scope_unbound_slot_is_culled) {
    prediction_scope_unbound_slot_culls(false);
}

TEST(prediction_scope_unbound_slot_is_culled_reliable) {
    prediction_scope_unbound_slot_culls(true);
}
```

- [x] **Step 2: Run both tests and verify behavioral RED**

Run:

```bash
cmake --build build-entity-scope --target test_core_app_net_transport -j16
./build-entity-scope/test_core_app_net_transport
```

Expected: both new tests fail because the just-released slot remains in `after`. This proves the missing production scope check, not a fixture problem.

- [x] **Step 3: Add the borrowed scope and final predicate**

Add `BreakNetEntityScope scope` to `CoreAppNetPredictionInterest`. In `net_world_prediction_keep_user`, after setting the other fields, set:

```c
interest->scope.map = t->client_view_ids;
interest->scope.world_key = 1u;
interest->scope.ids = t->client_view_slot_ids;
interest->scope.count = CORE_APP_NET_MAX_CONNECTIONS;
```

At the end of `net_world_prediction_keep`, after all current physical rules have passed, replace the slot's unconditional `return true` with:

```c
return break_net_entity_scope_keep(&interest->scope, snapshot, entity);
```

Do not pass fixed objects through this scope, change the other early returns, or add a fallback `return true` for missing bindings.

- [x] **Step 4: Run both GREEN tests and existing interest regressions**

Run:

```bash
cmake --build build-entity-scope --target test_core_app_net_transport core_app test_core_app_remote_driver test_core_app_net_client -j16
./build-entity-scope/test_core_app_net_transport
ctest --test-dir build-entity-scope --output-on-failure --no-tests=error \
  -R '^(test_core_app_net_transport|test_core_app_network_world_prediction_interest|test_core_app_network_world_reliable_prediction_interest|test_core_app_network_world_level_users|test_core_app_network_remote_client_view)$'
```

Expected: both new tests and all existing legacy/reliable/client-view regressions pass with no change in normal visibility or wire output.

实施记录：初版助手在清理前断言，legacy RED 后影响后续启动；改为先释放 snapshot、销毁 fixture，再统一断言。最终 RED 精确为 2 个新用例失败、其余 177 项通过。接入 scope 后直接测试 179/179，legacy/reliable/client-view 等网络回归 5/5。临时把最后一步改回 `return true` 再次得到 177 个通过、2 个预期失败，恢复后重新得到 179/179 与网络 5/5。

- [x] **Step 5: Verify the scope-specific mutation and commit**

Temporarily replace the final scope call with `return true`; both unbind tests must fail because the released slot reappears. Restore the exact scope call and rerun Step 4. Then commit:

```bash
git add engine/apps/core_app/core_app_net_transport.c \
  engine/tests/test_core_app_net_transport.c \
  docs/superpowers/plans/2026-12-23-production-entity-scope.md
git commit -m "core_app: validate prediction slots through entity scope"
```

### Task 3: Documentation, sanitizer, full gate, and delivery

**Files:**
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/runtime_world_aoi_integration.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/specs/2026-12-23-production-entity-scope-design.md`
- Modify: `docs/superpowers/plans/2026-12-23-production-entity-scope.md`
- Modify: `engine/tests/test_status_ledger.py`
- Modify: `engine/tests/test_core_app_net_client.c` (sanitizer failure-path guard)

- [x] **Step 1: Record behavior and narrow the ledger**

Document the map lifecycle, final filter order, independent client-view mode, legacy/reliable shared predicate, and real unbind test. Do not claim `break_aoi_compute`, BRWD/aspect identity encoding, or new AOI semantics.

Add a delivered row using the actual Task 2 short commit, capability `生产 prediction slot 持久身份 scope 校验`, anchor `break_net_entity_scope_keep(&interest->scope` in `engine/apps/core_app/core_app_net_transport.c`, and registered CTest `test_core_app_net_transport` (covering case `prediction_scope_unbound_slot_is_culled`). Replace the open row `AOI scope 谓词未被生产调用` with `break_aoi_compute 输出到 BreakNetEntityScope 的组装（有意不接 core_app）`; keep existing references and historical dated text unchanged. Update `DELIVERED`/`OPEN` in `test_status_ledger.py` to exactly match.

Run:

```bash
python3 engine/tests/test_status_ledger.py .
python3 engine/tests/verify_status_ledger.py .
```

Expected: 60 delivered rows, 15 open rows, 32 kept rows, zero findings.

- [x] **Step 2: Run focused ASan+UBSan**

Configure and build the sanitizer tree, then run:

```bash
cmake -S engine -B build-entity-scope-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER=clang -DENGINE_RHI_BACKEND=opengl \
  -DENGINE_BUILD_TESTS=ON -DENGINE_BUILD_FUZZ_SMOKE=ON \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-entity-scope-asan --target \
  test_core_app_net_transport core_app test_core_app_remote_driver test_core_app_net_client -j16
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
ctest --test-dir build-entity-scope-asan --output-on-failure --no-tests=error \
  -R '^(test_core_app_net_transport|test_core_app_network_world_prediction_interest|test_core_app_network_world_reliable_prediction_interest|test_core_app_network_remote_client_view)$'
```

Expected: 4/4 PASS with no sanitizer/leak diagnostic.

实施记录：首次构建在既有 `scenario_world_client_view` 失败路径发现未初始化 `attempt` 复制；`cb68247e` 在赋值前增加既有风格的 `if (!ok) break;`，随后四项 **4/4 PASS（60.33 秒）**，无 sanitizer/leak 诊断。Scoped 自查提交 `6f53af1e` 更新共享映射注释并零初始化解绑测试视图，独立 ASan+UBSan direct 复验 **179/179 PASS**。未启动子代理。

- [x] **Step 3: Build all targets and run full CTest**

Build the default target and every registered fuzz target:

```bash
cmake --build build-entity-scope -j16
cmake --build build-entity-scope -j16 --target \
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
ctest --test-dir build-entity-scope --output-on-failure --no-tests=error -j3
```

Expected: zero FAIL. Record actual registered/PASS/SKIP counts and require only documented conditional skips.

实施记录：`cb68247e` 构建的默认全部目标与 29 个显式 fuzz 目标成功；未过滤 CTest **715 registered = 711 PASS + 4 个既有条件 SKIP + 0 FAIL（435.21 秒）**，fuzz label **37 项**。四个 SKIP 为 D3D12 dependency gate 与三个 core_app NM 能力合同。随后产生的 `6f53af1e` 由 Step 5 最终 HEAD 全量复验覆盖。

- [x] **Step 4: Run repository contracts and commit documentation**

Run:

```bash
ctest --test-dir build-entity-scope --output-on-failure --no-tests=error \
  -R '^(test_status_ledger|test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract|test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
python3 engine/tests/verify_status_ledger.py .
git diff --check origin/master...HEAD
```

Expected: 7/7 PASS, Git ledger zero findings, no whitespace error. Record actual RED/GREEN and gate results in `Implementation_Status.md`, update plan checkboxes, and commit with `docs: record production entity scope`.

实施记录：七项合同 **7/7 PASS（248.19 秒）**，Git 台账 **60 rows，0 findings**，两个 whitespace 检查均通过。实际 RED/GREEN、sanitizer、完整默认门禁与剩余边界已写入 `Implementation_Status.md`。

- [x] **Step 5: Reverify final documentation HEAD**

Require a clean worktree and rerun the default/fuzz build, unfiltered CTest, and the seven contracts on the exact documentation HEAD:

```bash
cmake --build build-entity-scope -j16
cmake --build build-entity-scope -j16 --target \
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
ctest --test-dir build-entity-scope --output-on-failure --no-tests=error -j3
ctest --test-dir build-entity-scope --output-on-failure --no-tests=error \
  -R '^(test_status_ledger|test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract|test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
python3 engine/tests/verify_status_ledger.py .
git diff --check origin/master...HEAD
git status --short
```

Then merge the isolated `production-entity-scope` branch into `master` with `--ff-only`, rerun the same full build/fuzz/CTest and seven contracts on the merged SHA in the main worktree, and clean up the isolated worktree and branch. Do not force-push.

实施记录：最终隔离 HEAD `d4e05ee8` 的默认/29 fuzz 构建、完整 CTest **715 = 711 PASS + 4 SKIP + 0 FAIL（433.69 秒）**、七项合同 **7/7（232.98 秒）**、Git 台账和干净工作区检查通过。主 worktree fast-forward 后以相同 Snowflake/OpenGL 配置全新构建，完整 CTest **715 = 711 PASS + 4 SKIP + 0 FAIL（430.21 秒）**、七项合同 **7/7（236.56 秒）**；隔离 worktree 与功能分支已清理。

- [x] **Step 6: Push and record actual remote results**

Run:

```bash
git fetch origin
git merge-base --is-ancestor origin/master HEAD
git push origin master
git ls-remote origin refs/heads/master
git rev-parse HEAD
```

Require matching SHAs and a clean worktree. Query actual CI, Windows D3D12, Proton and Snowflake results. Record success, cancellation, missing token and NOT RUN boundaries honestly; keep the long-lived CryENGINE parity goal active.

实施记录：首轮推送 `1fd861b8..d4e05ee8` 后 `ls-remote` 与本地 HEAD 一致、左右计数 0 0。主 CI run `51293848902` 为 **20 success + 3 skipped + 5 cancelled，0 个产品失败作业**；五个 macOS/iOS 项均因托管 runner 未接收、零步骤取消。Windows run `51293848823` 与 Proton run `51297822076` 均 success。Snowflake job `158451565846` 同样零步骤取消，远端网络验收 **NOT RUN**；本推送未触发 QUIC。实际结果已写入 `Implementation_Status.md`，最终状态文档提交须重新完整复验后再推送，长期 parity 继续 active。
