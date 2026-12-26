# Aspect 显式跨 Store 身份 handoff Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 交付两个独立 Aspect Store 间 owner 显式、失败原子的 persistent-id handoff，并以 AOI 和两个真实 Session/socket 证明 fresh baseline 与旧 World 包隔离。

**Architecture:** 新公共 API 完整预校验两个 Store 后，退休 source 并初始化不同 handle 的 target；不搬值、record 或 encoder 历史。现有 AOI/Session 仅负责在 handoff 后发送和应用 target 的 BRA2 epoch 1 baseline，网络包不自动触发迁移。

**Tech Stack:** C11、BRA2、Aspect AOI/BRFG/Session、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CMake/CTest、Clang sanitizers。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-26-aspect-cross-store-identity-handoff-design.md`。
- 工作树 `.worktrees/aspect-cross-store-handoff`，分支 `aspect-cross-store-handoff`。
- 不修改 Snowflake、BRA1/BRA2/BRFG、消息 ID、schema hash 或既有同 Store API 语义。
- 两个 Store 必须不同、由同一当前 owner 线程持有、启用 persistent identity 且 schema hash 相同；source/target 完整 handle 必须不同。
- 所有失败先于任一 Store 写入；成功不搬值、active/revision、record 或 automatic encoder 历史，target 从 fresh epoch 1 开始。
- 不实现自动迁移、值/状态/schema 转换、跨进程事务、core_app 自动换 World 或共享 live World。
- direct 预计 **30→35**、replication **23→25**、Session **18→19**；focused 5 项、CTest 注册 **731** 不变，状态台账 **70→71 delivered、14 open、32 kept**。
- 严格 TDD；测试在既有实现上直接 GREEN 时用临时变异验证敏感性并精确恢复，不伪造生产 RED。

---

### Task 1: 双 Store 原子 API 与失败矩阵

**Files:**
- Modify: `engine/src/network/break_online_aspect.h:53-60`
- Modify: `engine/src/network/break_online_aspect.c:332-475`
- Test: `engine/tests/test_break_online_aspect.c`
- Test: `engine/tests/test_public_api_cpp20.cpp:69-72`

**Interfaces:**
- Consumes: `find_object`、`find_live_identity`、`retire_generation`、`initialize_migrated_object`、`AspectMigrationFixture`。
- Produces:

```c
BreakRuntimeError break_aspect_object_migrate_identity_across_stores(
    BreakAspectStore *source_store, BreakOnlineHandle source,
    BreakAspectStore *target_store, BreakOnlineHandle target,
    u64 identity);
```

- [ ] **Step 1: 创建隔离树并取得未改基线**

```bash
git worktree add .worktrees/aspect-cross-store-handoff -b aspect-cross-store-handoff
cd .worktrees/aspect-cross-store-handoff
cmake -S engine -B build-aspect-cross-store \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_FUZZ_SMOKE=ON
cmake --build build-aspect-cross-store -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication \
  test_break_online_aspect_session test_break_online_aspect_session_link test_public_api_cpp20
./build-aspect-cross-store/test_break_online_aspect
./build-aspect-cross-store/test_break_online_aspect_replication
./build-aspect-cross-store/test_break_online_aspect_session
ctest --test-dir build-aspect-cross-store -N | tail -1
```

预期 direct 30、replication 23、Session 18，CTest `Total Tests: 731`。若不符，先查明基线，不修改测试适应缺失提交。

- [ ] **Step 2: 先写五组直接测试和 C++20 签名**

新增测试入口：

```c
RUN_TEST(aspect_cross_store_handoff_same_index_is_atomic_and_fresh);
RUN_TEST(aspect_cross_store_handoff_different_slot_clears_target_history);
RUN_TEST(aspect_cross_store_handoff_source_errors_are_atomic);
RUN_TEST(aspect_cross_store_handoff_target_errors_are_atomic);
RUN_TEST(aspect_cross_store_handoff_rejects_duplicate_ids_in_both_stores);
```

成功用例使用两个独立 `AspectMigrationFixture`。target fixture 的默认 id 47 对象必须先 destroy，避免合法的 target-store 冲突；target 同 index 用 generation 2，异槽用另一个 unused index/generation 1。两种路径断言：

```c
ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
              source_fixture.remote, source,
              target_fixture.remote, target, identity), BREAK_RUNTIME_OK);
ASSERT_EQ(break_aspect_object_identity(source_fixture.remote, source), 0u);
ASSERT_EQ(break_aspect_get_u32(source_fixture.remote, source, 2u, &health),
          BREAK_RUNTIME_STALE);
ASSERT_EQ(break_aspect_object_identity(target_fixture.remote, target), identity);
ASSERT_EQ(break_aspect_object_find_identity(target_fixture.remote, identity, &found),
          BREAK_RUNTIME_OK);
ASSERT_TRUE(found.index == target.index && found.generation == target.generation);
ASSERT_EQ(break_aspect_active_mask(target_fixture.remote, target), 0u);
ASSERT_EQ(break_aspect_object_revision(target_fixture.remote, target), 0u);
ASSERT_EQ(break_aspect_object_record_epoch(target_fixture.remote, target), 0u);
ASSERT_EQ(break_aspect_get_u32(target_fixture.remote, target, 2u, &health),
          BREAK_RUNTIME_FAILED);
ASSERT_EQ(break_aspect_apply(source_fixture.remote,
                             source_fixture.source.replay,
                             source_fixture.source.replay_size), BREAK_RUNTIME_STALE);
ASSERT_EQ(break_aspect_apply(target_fixture.remote,
                             source_fixture.source.replay,
                             source_fixture.source.replay_size), BREAK_RUNTIME_STALE);
```

随后 target setter + 自动编码必须直接产生 BRA2 字节 28 为 1 的 baseline，完整包与显式 epoch 1 控制一致，apply 后 record epoch 为 1。异槽用例在 destroy 前给 target 建立非零 automatic/record 历史，证明清零的是 target 槽残留；其它 live 对象的 id、health、active/revision/record 不变。

失败矩阵逐项执行后都调用双 Store 原子性 helper：身份正反映射、health、active/revision、record replay OK/conflict STALE、automatic 同 epoch 重放和严格下一 epoch、schema hash、source/target generation 与其它 live 对象保持不变。

- `source_errors`：NULL store、相同 Store、identity 0、非法/越界 source、未知/旧 generation source、未绑定/id 不符、跨 Store 完整 handle 相同、source `UINT32_MAX`；off-owner 线程调用返回 REJECTED。
- `target_errors`：非法/越界 target、used target（含空 placeholder）、target 旧 generation、persistent identity disabled、schema hash 不同；target-only nonowner 用 joined worker 创建的 Store，使当前线程仍是 source owner 但不是 target owner。
- `duplicate_ids`：用既有 `break_aspect_test_force_identity` 分别在 source Store 的另一 live 槽和 target Store 的任一 live 槽制造冲突；source/conflict 两种槽顺序都跑，返回 REJECTED 且首匹配语义和其它对象不变。

C++20 增加：

```cpp
using BreakAspectMigrateIdentityAcrossStoresFn = BreakRuntimeError (*)(
    BreakAspectStore *, BreakOnlineHandle, BreakAspectStore *, BreakOnlineHandle, u64);
static_assert(std::is_same_v<
    decltype(&break_aspect_object_migrate_identity_across_stores),
    BreakAspectMigrateIdentityAcrossStoresFn>);
```

- [ ] **Step 3: 构建取得缺 API 编译 RED**

```bash
cmake --build build-aspect-cross-store -j2 --target \
  test_break_online_aspect test_public_api_cpp20
```

预期编译失败：C 测试隐式函数声明/未定义符号，C++ `decltype` 找不到新 API。不得先加空 stub 让 RED 消失。

- [ ] **Step 4: 最小实现双 Store 预校验与无失败提交**

在既有同 Store API 后实现，保持既有函数不变：

```c
BreakRuntimeError break_aspect_object_migrate_identity_across_stores(
    BreakAspectStore *source_store, BreakOnlineHandle source,
    BreakAspectStore *target_store, BreakOnlineHandle target, u64 identity)
{
    AspectObject *source_object;
    AspectObject *target_object;
    BreakRuntimeError result;
    u32 i;
    if (!aspect_owner(source_store) || !aspect_owner(target_store) ||
        !source_store->persistent_identity || !target_store->persistent_identity) {
        return BREAK_RUNTIME_REJECTED;
    }
    if (source_store == target_store) return BREAK_RUNTIME_INVALID;
    if (!identity || !break_online_handle_valid(source) ||
        !break_online_handle_valid(target) || source.index >= source_store->max_objects ||
        target.index >= target_store->max_objects) return BREAK_RUNTIME_INVALID;
    if (source.index == target.index && source.generation == target.generation) {
        return BREAK_RUNTIME_REJECTED;
    }
    if (break_aspect_schema_hash(source_store) != break_aspect_schema_hash(target_store)) {
        return BREAK_RUNTIME_REJECTED;
    }
    result = find_object(source_store, source, &source_object);
    if (result != BREAK_RUNTIME_OK) return result;
    if (source_object->persistent_id == 0u || source_object->persistent_id != identity) {
        return BREAK_RUNTIME_REJECTED;
    }
    for (i = 0u; i < source_store->max_objects; ++i) {
        AspectObject *object = &source_store->objects[i];
        if (object != source_object && object->used && object->persistent_id == identity) {
            return BREAK_RUNTIME_REJECTED;
        }
    }
    for (i = 0u; i < target_store->max_objects; ++i) {
        AspectObject *object = &target_store->objects[i];
        if (object->used && object->persistent_id == identity) {
            return BREAK_RUNTIME_REJECTED;
        }
    }
    if (source_object->generation == UINT32_MAX) return BREAK_RUNTIME_OVERLOAD;
    target_object = &target_store->objects[target.index];
    if (target_object->used) return BREAK_RUNTIME_REJECTED;
    if (target.generation < target_object->generation) return BREAK_RUNTIME_STALE;

    source_object->used = false;
    source_object->generation = retire_generation(source_object->generation);
    source_object->active_mask = 0u;
    source_object->revision = 0u;
    initialize_migrated_object(target_store, target, identity);
    return BREAK_RUNTIME_OK;
}
```

在公开头加入精确声明。提交路径不得新增分配、I/O、回调、锁或晚期错误分支。

- [ ] **Step 5: GREEN、focused 与提交**

```bash
cmake --build build-aspect-cross-store -j2 --target \
  test_break_online_aspect test_public_api_cpp20
./build-aspect-cross-store/test_break_online_aspect
TMPDIR=/dev/shm ctest --test-dir build-aspect-cross-store \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication|test_break_online_aspect_session|test_break_online_aspect_session_link|test_public_api_cpp20)$'
git diff --check
git add engine/src/network/break_online_aspect.h engine/src/network/break_online_aspect.c \
  engine/tests/test_break_online_aspect.c engine/tests/test_public_api_cpp20.cpp
git commit -m "feat: hand off aspect identities across stores"
```

预期 direct **35/35**、focused **5/5**。

### Task 2: 两组 AOI 的显式 handoff 组合

**Files:**
- Test: `engine/tests/test_break_online_aspect_replication.c:1315-1760`
- Modify only on demonstrated failure: `engine/src/network/break_online_aspect.c`

**Interfaces:**
- Consumes: Task 1 新 API、`fixture_init_mode(true)`、`register_object`、`consume_one_packet`。
- Produces: `aspect_replication_cross_store_handoff_applies_fresh_baseline` 与 `aspect_replication_cross_store_without_handoff_is_stale`；无新公共接口。

- [ ] **Step 1: 写 no-handoff 独立负例**

建立 A/B 两个 `ReplFixture`，各自 persistent identity=true。A 注册 source、绑定固定 id、remote A adopt 并消费旧 BRA2 baseline。B 先注册未曝光临时对象并 retire（无可见 Ghost，立即完成），再注册得到同 index generation 2 replacement，绑定同 id、写 health 63。B remote 不调用 handoff；B AOI enter/sync 后 `consume_one_packet` 必须返回 STALE，replacement identity/value 不可读，A source 不变。分别 dispose 两个 fixture 和 `BreakAoIResult`。

- [ ] **Step 2: 写 handoff 主路径**

重复 A/B 准备，但 B remote 旧 generation 1 对象先按 Store destroy 规则退休。发送 B baseline 前调用：

```c
ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
              a.remote_a, source, b.remote_a, replacement, identity), BREAK_RUNTIME_OK);
```

断言 A source 退休、B target fresh；B AOI enter/sync 后只产生一个 BRA2 baseline，消费后 health=63、record epoch=1、id→replacement。保存的 A old BASELINE/DIRTY/DESTROY 分别 apply 到 A remote 和 B remote 都为 STALE，B replacement 不变。后续 B STAY sync 无新 fragment。新增两个 `RUN_TEST`，预期 replication **25/25**。

- [ ] **Step 3: 变异敏感性与 focused**

正确实现若直接 GREEN，临时让新 API 不写 `source_object->used=false`，主路径必须在 A source 仍 live/双 Store 反查断言处 RED；精确反向并确认生产文件相对 Task 1 提交无 diff。再跑：

```bash
cmake --build build-aspect-cross-store -j2 --target test_break_online_aspect_replication
./build-aspect-cross-store/test_break_online_aspect_replication
TMPDIR=/dev/shm ctest --test-dir build-aspect-cross-store --output-on-failure -j2 \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication|test_break_online_aspect_session|test_break_online_aspect_session_link|test_public_api_cpp20)$'
git add engine/tests/test_break_online_aspect_replication.c
git commit -m "test: cover cross-store aspect handoff with AOI"
```

预期 **25/25**、focused **5/5**，变异不提交。

### Task 3: 两个真实 Session/socket 的 handoff

**Files:**
- Test: `engine/tests/test_break_online_aspect_session.c:1784-2071`
- Test: `engine/tests/test_break_online_aspect_session_link.c`（运行）

**Interfaces:**
- Consumes: `test_aspect_socket_prepare_retired_bra2`、`test_aspect_socket_wait_completed`、`test_aspect_socket_drain`、`test_aspect_socket_replay_payload` 和 Task 1 新 API。
- Produces: `aspect_session_real_socket_cross_store_handoff_arrival_drain_and_stale_replay`。

- [ ] **Step 1: 写真实双 fixture 测试**

声明 `AspectSocketFixture first, second`，分别调用 `test_aspect_socket_prepare_retired_bra2`。它们拥有两个独立 acceptor/reactor、AUTH/TCP connection、authority/remote Store；不能注入 bridge completion。记录此时全局 consumer 计数作为 base。

在 second 注册 generation 2 replacement 并绑定同一 `TEST_ASPECT_IDENTITY`、写 health 63/i32 -63；second remote 的旧 `second.object` 先 destroy，使 target 槽 unused generation 2。随后且必须在 second replacement AOI enter/sync 前调用：

```c
ASSERT_EQ(break_aspect_object_migrate_identity_across_stores(
              first.remote, first.object, second.remote, replacement,
              TEST_ASPECT_IDENTITY), BREAK_RUNTIME_OK);
```

检查 first source STALE、second target id 正确且无值/epoch。second AOI/sync 产生第三个真实 BRA2 fragment，等待 completed=3 且 completion_count=1；到达未 drain 时 target 仍无值且 epoch 0。`test_aspect_socket_drain(&second, 1)` 后 health=63、signed=-63、active mask 2|3、record epoch=1、id 反查 replacement，consumer=base+1。

- [ ] **Step 2: 经 second 的真实 socket 重放 first 旧包**

```c
ASSERT_TRUE(test_aspect_socket_replay_payload(&second, first.old_baseline,
                                               first.old_baseline_size, 100u));
ASSERT_TRUE(test_aspect_socket_replay_payload(&second, first.old_destroy,
                                               first.old_destroy_size, 101u));
```

等待 second completed=5、completion_count=2；drain 前 replacement 不变，drain 2 后 rejected 增加 2、applied 不增加、`drained=applied+rejected`、consumer=base+3。first.old BASELINE/DESTROY 的 handle 是 generation 1，second replacement 是 generation 2，因此两者必须 STALE，不能修改新值/epoch/id。后续 second STAY sync 不增加 send/fragment。两个 fixture 都完整 dispose。

- [ ] **Step 3: 真实测试敏感性与提交**

构建运行 Session，预期 **19/19**。若直接 GREEN，临时把新 API 的相同-handle 防御改成允许，Task 1 的同 handle direct 用例必须 RED；恢复后确认生产源码无 diff。真实 socket 路径再临时把 Session drain 的 STALE 误计 applied，必须被 rejected/drained 计数捕获，精确恢复后 **19/19**。运行 focused 5/5，提交：

```bash
git add engine/tests/test_break_online_aspect_session.c
git commit -m "test: cover real session cross-store aspect handoff"
```

### Task 4: 文档、独立审查与完整门禁

**Files:**
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

**Interfaces:**
- Consumes: Tasks 1–3 实际提交 SHA、RED/GREEN 和变异输出。
- Produces: 第 71 个 delivered 行及收窄后的开放边界，无新运行时接口。

- [ ] **Step 1: 台账 RED/GREEN 与设计文档**

新增交付行，首字段使用 Task 1 `feat: hand off aspect identities across stores` 提交的实际 `git rev-parse HEAD` 输出，名称为 `Aspect 显式跨 Store 身份 handoff`。把开放行精确改为 `Aspect 自动/跨 World 状态迁移与共享 live World 仍开放`。先只改期望运行 `python3 engine/tests/test_status_ledger.py .`，预期 3 findings：缺新交付、缺新开放、旧开放仍存在；同步六份文档后两个台账半边 **71 rows、0 findings**。

文档明确：双 Store 同 owner/schema、不同 handle、防旧 epoch 1 重放、双 Store 全槽冲突检查、fresh baseline、先 handoff 后发送、失败原子性、真实双 socket 计数。不得写成值/状态迁移、自动、多连接协调、跨进程事务、core_app 自动换 World 或共享 live World。

- [ ] **Step 2: Sanitizer 与 focused**

使用本机 `clang`/`clang++`，完整命令为：

```bash
CC=clang CXX=clang++ cmake -S engine -B build-aspect-cross-store-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON
cmake --build build-aspect-cross-store-asan -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication \
  test_break_online_aspect_session test_break_online_aspect_session_link test_public_api_cpp20
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-aspect-cross-store-asan --output-on-failure -j2 \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication|test_break_online_aspect_session|test_break_online_aspect_session_link|test_public_api_cpp20)$'

CC=clang CXX=clang++ cmake -S engine -B build-aspect-cross-store-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=OFF \
  -DCORE_APP_ENABLE_NETWORK=OFF -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_TSAN=ON
cmake --build build-aspect-cross-store-tsan -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-aspect-cross-store-tsan \
  --output-on-failure -j2 \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication)$'
```

ASan+UBSan+LSan focused 预期 **5/5**，纯库 TSan 预期 **2/2**，均无诊断。全进程 Snowflake/core_app TSan 不声明。

- [ ] **Step 3: 默认全部目标、30 fuzz 与完整 CTest**

```bash
cmake --build build-aspect-cross-store -j2
cmake --build build-aspect-cross-store -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
TMPDIR=/dev/shm ctest --test-dir build-aspect-cross-store \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-aspect-cross-store \
  --output-on-failure --no-tests=error -j2 -L fuzz
```

预期 **731 registered = 727 PASS + 4 既有条件 SKIP + 0 FAIL**，独立 fuzz **37/37**，无意外 Not Run，新增 CTest 0。

- [ ] **Step 4: 七项合同、独立审查与 clean 验证**

运行：

```bash
TMPDIR=/dev/shm ctest --test-dir build-aspect-cross-store \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **7/7**。独立审查逐任务和 whole-branch 检查双 Store 写入前校验、相同 handle 重放防御、两个 Store 的槽顺序/id 冲突、source gen max、fresh record/encoder、旧包、真实 socket 到达/drain 顺序和文档收窄；Critical/Important 必须 RED/GREEN 修复并复审。

最终提交后执行两类不同证据。无 `.git` 导出只验证构建，不调用要求真实 Git checkout 的 compat/config：

```bash
head=$(git rev-parse HEAD)
archive=/home/timeshift/opensource/break/build-cross-store-archive
archive_build=/home/timeshift/opensource/break/build-cross-store-archive-build
rm -rf "$archive" "$archive_build"
mkdir -p "$archive"
git archive "$head" | tar -x -C "$archive"
cmake -S "$archive/engine" -B "$archive_build" \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl
cmake --build "$archive_build" -j2 --target core_app
```

再用同一 SHA 的独立 clean Git checkout 运行两项合同，构建目录必须位于 checkout 内：

```bash
checkout=/home/timeshift/opensource/break/build-cross-store-clean-checkout
receipt="$checkout/build-cross-store-clean-receipt"
rm -rf "$checkout"
git clone --no-hardlinks --no-checkout /home/timeshift/opensource/break "$checkout"
git -C "$checkout" checkout --detach "$head"
test -e "$checkout/.git"
cmake -S "$checkout/engine" -B "$receipt" \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl
cmake --build "$receipt" -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir "$receipt" --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
```

预期 archive 构建 exit 0、clean checkout compat/config **2/2**。无 `.git` 树中两项 CTest 有意不注册，直接脚本也必须 fail-closed，不写成 PASS；不得复用外层兄弟构建目录导致 Git 向上误发现 Break 仓库。

- [ ] **Step 5: 提交、普通推送和远端收据**

提交文档后回到主工作树，`git merge --ff-only aspect-cross-store-handoff`，`git push origin master`，核对本地与 `git ls-remote` 完整 SHA；若远端前进则停止并检查，不强推。收据 HEAD 重跑七项合同。

按实际 `gh run list --commit <HEAD>` 与逐项 job/steps 记录 CI、Windows D3D12、Proton、QUIC 和 Snowflake。job success 但 Snowflake 测试 steps skipped 时仍写 NOT RUN；整体 cancelled 与产品 failure 分开。纯远端收据提交复验合同并普通推送，不循环追加自身 CI。只清理本切片 worktree/build/branch。自动/跨 World 状态迁移、多连接协调、共享 live World、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
