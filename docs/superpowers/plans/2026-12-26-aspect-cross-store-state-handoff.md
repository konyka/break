# Aspect 显式跨 Store 状态 handoff Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在两个独立 Aspect Store 间原子接续 persistent id、active 值、active mask 和 dormant，同时保持本地 revision 与 record/encoder fresh，并用真实双 socket 验证 baseline/drain 语义。

**Architecture:** 将既有跨 Store 身份 API 的完整校验与无失败提交提取为 `copy_state` 私有 helper。状态路径在 target 初始化后按 source active mask 固定复制最多 64 个 Aspect，不分配、不改 wire、不同步 authority。

**Tech Stack:** C11、BRA2、Aspect AOI/BRFG/Session、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CTest、Clang sanitizers。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-26-aspect-cross-store-state-handoff-design.md`。
- 工作树 `.worktrees/aspect-state-handoff`，分支 `aspect-state-handoff`。
- 既有身份 handoff 的 35 项 direct 和真实 Session 用例不得改变语义；不修改 Snowflake、BRA1/BRA2/BRFG、消息 ID 或 schema hash。
- 只复制 active Aspect 的原始值/长度、active mask 和 dormant；未激活历史字节保持清零。
- target value revision、record epoch/hash、automatic encoder epoch/hash 全为 0；第一次自动 baseline 仍为 epoch 1。
- 不实现版本化 blob、跨进程持久化、schema 转换、authority 自动同步、自动/多连接协调或共享 live World。
- direct 预计 **35→39**、Session **19→20**、replication **25** 不变；CTest 注册 **731**、focused 5 项不变；台账 **71→72 delivered、14 open、32 kept**。
- 严格 TDD，变异只用于敏感性并精确恢复，不提交变异。

---

### Task 1: 状态 API、共享提交 helper 与直接测试

**Files:**
- Modify: `engine/src/network/break_online_aspect.h:53-68`
- Modify: `engine/src/network/break_online_aspect.c:477-527`
- Test: `engine/tests/test_break_online_aspect.c`
- Test: `engine/tests/test_public_api_cpp20.cpp:69-80`

**Interfaces:**
- Consumes: `AspectCrossStoreProbe`、`assert_cross_store_source_and_unused_target`、`break_aspect_test_slot_state`。
- Produces:

```c
BreakRuntimeError break_aspect_object_migrate_state_across_stores(
    BreakAspectStore *source_store, BreakOnlineHandle source,
    BreakAspectStore *target_store, BreakOnlineHandle target,
    u64 identity);
```

- [ ] **Step 1: 隔离工作树与基线**

```bash
git worktree add .worktrees/aspect-state-handoff -b aspect-state-handoff
cd .worktrees/aspect-state-handoff
cmake -S engine -B build-aspect-state \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_FUZZ_SMOKE=ON
cmake --build build-aspect-state -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication \
  test_break_online_aspect_session test_break_online_aspect_session_link test_public_api_cpp20
./build-aspect-state/test_break_online_aspect
./build-aspect-state/test_break_online_aspect_replication
./build-aspect-state/test_break_online_aspect_session
ctest --test-dir build-aspect-state -N | tail -1
```

预期 direct 35、replication 25、Session 19、CTest 731。

- [ ] **Step 2: 写四组 direct 测试与 C++20 签名**

注册：

```c
RUN_TEST(aspect_cross_store_state_handoff_copies_active_values_with_fresh_epochs);
RUN_TEST(aspect_cross_store_state_handoff_zero_length_and_dormant);
RUN_TEST(aspect_cross_store_state_handoff_supports_different_value_strides);
RUN_TEST(aspect_cross_store_state_handoff_rejection_is_atomic);
```

第一组使用 `make_cross_store_probe`，source 已有非零 automatic/record 历史，再设置 health=7、F32 aspect 1=1.5、BYTES aspect 3="abc"、I32 aspect 4=-9；target 用退休 generation 2 槽，另建 id 60 bystander。调用状态 API 后断言：

```c
ASSERT_EQ(break_aspect_object_identity(source_store, source), 0u);
ASSERT_EQ(break_aspect_object_find_identity(source_store, identity, &found),
          BREAK_RUNTIME_STALE);
ASSERT_EQ(break_aspect_object_identity(target_store, target), identity);
ASSERT_EQ(break_aspect_get_u32(target_store, target, 2u, &health), BREAK_RUNTIME_OK);
ASSERT_EQ(health, 7u);
ASSERT_EQ(break_aspect_get_f32(target_store, target, 1u, &position), BREAK_RUNTIME_OK);
ASSERT_FLOAT_EQ(position, 1.5f, 0.0001f);
ASSERT_EQ(break_aspect_get_bytes(target_store, target, 3u, bytes, sizeof(bytes), &size),
          BREAK_RUNTIME_OK);
ASSERT_EQ(size, 3u);
ASSERT_TRUE(memcmp(bytes, "abc", 3u) == 0);
ASSERT_EQ(break_aspect_get_i32(target_store, target, 4u, &signed_value), BREAK_RUNTIME_OK);
ASSERT_EQ(signed_value, -9);
ASSERT_EQ(break_aspect_active_mask(target_store, target),
          (UINT64_C(1) << 0u) | (UINT64_C(1) << 1u) |
          (UINT64_C(1) << 2u) | (UINT64_C(1) << 3u));
ASSERT_EQ(break_aspect_object_revision(target_store, target), 0u);
ASSERT_EQ(break_aspect_object_record_epoch(target_store, target), 0u);
```

用 `break_aspect_test_slot_state` 断言 record/encoder epoch+hash 为 0。自动编码完整 active baseline 必须 BRA2 字节 28=1、与显式 epoch 1 控制一致；apply 后 record=1 且 revision 仍 0。随后 health 改 8，revision=1。旧 source 包在两端 STALE，bystander 身份/值/active/revision/record 不变。

第二组先覆盖 active 零长度 BYTES：`break_aspect_set_bytes(..., 3u, NULL, 0u)` 后状态 handoff，target `get_bytes` 返回 OK、size=0，active mask 包含 aspect 3，revision/record/encoder fresh。再用独立 probe 在 source 上显式编码并 apply epoch 3 DORMANT，使 active=0/dormant=true；状态 handoff 后快照确认 target dormant=true、active=0、record/encoder=0，旧 DORMANT 包在 target STALE。第一次自动空 baseline 为 epoch 1，apply 后 record=1，dormant 按既有 baseline 规则变为 false。

第三组用独立 Store 配置验证不同 stride：source `{3u,16u,256u,true}`、target `{3u,32u,256u,true}`，两边 `register_defaults`；source create/bind id、写 health=7 和 BYTES "abc"，target adopt generation 1 后 destroy 得到 generation 2 空槽。状态 handoff 到 generation 2 后，target health/BYTES 完整可读、active mask 正确、revision/record fresh；ASan 下不得越界。两个 Store 都由主线程创建和销毁。

第四组调用相同完整 handle 的状态 API，必须 REJECTED；随后执行现有 `assert_cross_store_source_and_unused_target`，验证 source 值、active/revision、record replay/conflict、automatic 下一包和退休 target 完整内部快照均未变化。

C++20 增加：

```cpp
using BreakAspectMigrateStateAcrossStoresFn = BreakRuntimeError (*)(
    BreakAspectStore *, BreakOnlineHandle, BreakAspectStore *, BreakOnlineHandle, u64);
static_assert(std::is_same_v<
    decltype(&break_aspect_object_migrate_state_across_stores),
    BreakAspectMigrateStateAcrossStoresFn>);
```

- [ ] **Step 3: 缺 API 编译 RED**

```bash
cmake --build build-aspect-state -j2 --target test_break_online_aspect
cmake --build build-aspect-state -j2 --target test_public_api_cpp20
```

两条分别验证 C 新函数未声明、C++ `decltype` 未声明；不得添加 stub。

- [ ] **Step 4: 提取共享 helper 并实现状态复制**

把当前 `break_aspect_object_migrate_identity_across_stores` 的函数体原样移入：

```c
static BreakRuntimeError migrate_across_stores_impl(
    BreakAspectStore *source_store, BreakOnlineHandle source,
    BreakAspectStore *target_store, BreakOnlineHandle target,
    u64 identity, bool copy_state)
```

在既有局部变量中增加 `u64 active_mask`、`bool dormant`、`u32 aspect_id`。所有校验和返回顺序保持不变。首次写入前保存：

```c
active_mask = source_object->active_mask;
dormant = source_object->dormant;
```

既有 source 退休和 `initialize_migrated_object` 后追加：

```c
if (copy_state) {
    for (aspect_id = 1u; aspect_id <= BREAK_ASPECT_MAX_SCHEMAS; ++aspect_id) {
        u32 size;
        if ((active_mask & aspect_bit(aspect_id)) == 0u) continue;
        size = source_store->sizes[value_index(source.index, aspect_id)];
        if (size) {
            memcpy(value_at(target_store, target.index, aspect_id),
                   value_at_const(source_store, source.index, aspect_id), size);
        }
        target_store->sizes[value_index(target.index, aspect_id)] = (u16)size;
    }
    target_object->active_mask = active_mask;
    target_object->dormant = dormant;
}
```

公开身份函数改为 `return migrate_across_stores_impl(source_store, source, target_store, target, identity, false);`；新状态函数使用相同完整参数和 `true`。公开头增加精确声明。不得复制 revision、record 或 encoder，不得新增失败分支或分配。

- [ ] **Step 5: GREEN、变异与提交**

```bash
cmake --build build-aspect-state -j2 --target \
  test_break_online_aspect test_public_api_cpp20
./build-aspect-state/test_break_online_aspect
```

预期 **39/39**。临时跳过值 `memcpy`，第一组必须在值断言 RED；恢复后临时把 source record/encoder 写入 target，fresh 快照必须 RED。精确恢复并确认只剩预期 diff，再跑 focused 5/5。提交：

```bash
git add engine/src/network/break_online_aspect.h engine/src/network/break_online_aspect.c \
  engine/tests/test_break_online_aspect.c engine/tests/test_public_api_cpp20.cpp
git commit -m "feat: hand off aspect state across stores"
```

### Task 2: 真实双 socket 状态接续

**Files:**
- Test: `engine/tests/test_break_online_aspect_session.c`
- Test: `engine/tests/test_break_online_aspect_session_link.c`（运行）

**Interfaces:**
- Consumes: Task 1 状态 API 和现有两个真实 socket 的跨 Store 测试。
- Produces: `aspect_session_real_socket_cross_store_state_handoff_preserves_values_through_baseline`。

- [ ] **Step 1: 参数化现有真实测试而不复制 fixture**

把现有 `aspect_session_real_socket_cross_store_handoff_arrival_drain_and_stale_replay` 的函数体改为：

```c
static void test_aspect_socket_cross_store_handoff(bool copy_state)
```

保留全部 fixture、socket、计数和重放断言。准备 replacement 前，若 `copy_state` 为真，在 first remote source 上设置 health=63、signed=-63；second authority replacement 始终设置相同值。根据 bool 调身份或状态 API。

在 handoff 后和 baseline 到达但未 drain 两处，统一断言：

```c
ASSERT_EQ(break_aspect_object_record_epoch(second.remote, replacement), 0u);
ASSERT_EQ(break_aspect_object_revision(second.remote, replacement), 0u);
ASSERT_EQ(break_aspect_get_u32(second.remote, replacement, 2u, &health),
          copy_state ? BREAK_RUNTIME_OK : BREAK_RUNTIME_FAILED);
ASSERT_EQ(break_aspect_get_i32(second.remote, replacement, 3u, &signed_value),
          copy_state ? BREAK_RUNTIME_OK : BREAK_RUNTIME_FAILED);
ASSERT_EQ(break_aspect_active_mask(second.remote, replacement),
          copy_state ? ((UINT64_C(1) << 1u) | (UINT64_C(1) << 2u)) : 0u);
if (copy_state) {
    ASSERT_EQ(health, 63u);
    ASSERT_EQ(signed_value, -63);
}
```

drain 后两条路径都 health=63、signed=-63、record=1、revision=0。旧包 applied/rejected/drained 计数、后续 STAY 和 dispose 完全复用。

增加两个 wrapper，原测试名调用 `false`，新状态测试调用 `true`，并注册新入口。构建运行 Session，预期 **20/20**、focused **5/5**。

- [ ] **Step 2: 变异与提交**

临时让状态 helper 不复制 active mask，只有新状态测试必须在 baseline 前 active/值断言 RED，原身份测试保持通过；精确恢复后 **20/20**。提交：

```bash
git add engine/tests/test_break_online_aspect_session.c
git commit -m "test: cover real session cross-store state handoff"
```

### Task 3: 文档、审查与完整门禁

**Files:**
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

**Interfaces:**
- Consumes: Tasks 1–2 实际提交、RED/GREEN、变异和计数。
- Produces: 第 72 个 delivered 行与收窄后的持久化边界。

- [ ] **Step 1: 台账 RED/GREEN 与文档**

新增以 Task 1 实际 API 提交 SHA 为锚点的 `Aspect 显式跨 Store 状态接续` 行；开放行改为 `Aspect 自动/跨 World 持久化与共享 live World 仍开放`。先只改合同，预期 3 findings；同步文档后两个台账半边 **72 rows、0 findings**。

文档明确 active 值/长度/mask/dormant 复制，未激活历史不复制，revision/record/encoder fresh，零长度 BYTES、authority 可覆盖 baseline、到达/drain 区别，以及同进程状态接续不等于持久化或共享 live World。

- [ ] **Step 2: Sanitizer、完整构建与测试**

使用本机 Clang，完整 sanitizer 命令为：

```bash
CC=clang CXX=clang++ cmake -S engine -B build-aspect-state-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON
cmake --build build-aspect-state-asan -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication \
  test_break_online_aspect_session test_break_online_aspect_session_link test_public_api_cpp20
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-aspect-state-asan --output-on-failure -j2 \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication|test_break_online_aspect_session|test_break_online_aspect_session_link|test_public_api_cpp20)$'
CC=clang CXX=clang++ cmake -S engine -B build-aspect-state-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=OFF \
  -DCORE_APP_ENABLE_NETWORK=OFF -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_TSAN=ON
cmake --build build-aspect-state-tsan -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-aspect-state-tsan \
  --output-on-failure -j2 \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication)$'
```

两项均须无诊断。默认构建使用 Task 1 的完整 CMake 开关，并构建默认全部目标与 30 个显式 fuzz targets：

```bash
cmake --build build-aspect-state -j2
cmake --build build-aspect-state -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
TMPDIR=/dev/shm ctest --test-dir build-aspect-state \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-aspect-state \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-aspect-state \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **731 = 727 PASS + 4 既有 SKIP + 0 FAIL**、fuzz **37/37**、七项合同 **7/7**，新增 CTest 0。

- [ ] **Step 3: 独立审查与 clean 验证**

逐任务和 whole-branch 审查共享 helper 是否改变身份 API、复制是否仅限 active 状态、零长度与不同 stride、revision/record/encoder fresh、source 退休后读取是否单线程安全、真实测试是否同时保留身份对照，以及文档是否超范围。Critical/Important 必须修复并复审。

最终 HEAD 做无 `.git` archive 的 `core_app` configure/build；compat/config 在该树不注册，不写成 PASS：

```bash
head=$(git rev-parse HEAD)
archive=/home/timeshift/opensource/break/build-aspect-state-archive
archive_build=/home/timeshift/opensource/break/build-aspect-state-archive-build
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

再本地 clone 同 SHA clean Git checkout，构建目录放在 checkout 内，运行原生 compat/config **2/2**：

```bash
checkout=/home/timeshift/opensource/break/build-aspect-state-clean-checkout
receipt="$checkout/build-aspect-state-clean-receipt"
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

- [ ] **Step 4: 提交、推送和远端收据**

最终文档提交后复跑七项合同，回主工作树 `git merge --ff-only aspect-state-handoff`，普通 `git push origin master` 并核对完整 SHA；不强推。按实际 run/job/steps 记录 CI、Windows D3D12、Proton、QUIC/Snowflake，取消、skip、NOT RUN 分开。远端收据提交复验合同并普通推送，不循环等待纯收据 CI。只清理本切片资源。自动/跨 World 持久化、多连接协调、共享 live World、QNX、`#326` 和完整 parity 保持开放，长期 goal 不 complete。
