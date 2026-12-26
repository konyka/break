# Aspect 换级每连接 baseline Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 core_app 在更高 level_generation 后通过既有 Aspect AOI/BRFG/Session 为每个已打开连接重发完整 active baseline，使不变的 health/flags 也能重新收敛。

**Architecture:** 复制器新增每连接 `force_baseline`，仅重置 ghost 的 `baseline_sent`。core_app 保存全局最高 level 与每 slot `aspect_synced_level` 水位，在正常 sync 前按需 force；发送失败继续由既有 ghost 状态重试，不增加发送队列或新 wire。

**Tech Stack:** C11、BRA1/BRA2、Aspect AOI/BRFG/Session、core_app TLS/AUTH、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CTest、Clang sanitizers。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-26-aspect-level-baseline-design.md`。
- 工作树 `.worktrees/aspect-level-baseline`，分支 `aspect-level-baseline`。
- 不重建 Aspect Store；persistent id、完整 handle、authority 值 revision、schema hash、BRA1/BRA2/BRFG、消息 ID 和 Snowflake 均不变。
- `force_baseline` 只清指定连接的 `baseline_sent`，不得清 `baseline_attempted`、dirty、pending leave 或其它连接状态；不立即发送、不分配。
- core_app 初次 sync 使用既有首次 baseline；只有非零水位低于全局最高 level 时才 force。force 成功后推进水位并递增 `level_baselines` 请求计数，实际发送失败由 `baseline_sent=false` 重试，不重复 force。
- close 清对应水位；旧/相等 level 不触发。接线由 transport tick 的 level 驱动，不能依赖 World adapter。
- 既有 direct **41**、Session **20** 不变；replication 预计 **26→28**。新增真实 CTest **1**，总数预计 **731→732**；台账 **72→73 delivered、14 open、32 kept**。
- 严格 TDD。变异只用于敏感性并精确恢复，不提交变异；QNX、`#326`、共享 live World 和自动跨 Store 不在本切片。

---

### Task 1: 每连接 force-baseline API 与直接测试

**Files:**
- Modify: `engine/src/network/break_online_aspect_replication.h:36-64`
- Modify: `engine/src/network/break_online_aspect_replication.c:515-614`
- Test: `engine/tests/test_break_online_aspect_replication.c`
- Test: `engine/tests/test_public_api_cpp20.cpp`

**Interfaces:**
- Consumes: `ReplFixture`、`register_object`、`adopt_remote`、`consume_one_packet`、`prepare_pending_leave`、`SendSink.fail_after_record_call`。
- Produces:

```c
BreakRuntimeError break_aspect_replication_force_baseline(
    BreakAspectReplication *replication, u64 connection_id);
```

- [ ] **Step 1: 建立隔离树基线**

```bash
cd /home/timeshift/opensource/break/.worktrees/aspect-level-baseline
cmake -S engine -B build-aspect-level-baseline \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_FUZZ_SMOKE=ON
cmake --build build-aspect-level-baseline -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication \
  test_break_online_aspect_session test_break_online_aspect_session_link \
  test_core_app_net_transport test_public_api_cpp20
./build-aspect-level-baseline/test_break_online_aspect
./build-aspect-level-baseline/test_break_online_aspect_replication
./build-aspect-level-baseline/test_break_online_aspect_session
ctest --test-dir build-aspect-level-baseline -N | tail -1
```

预期 direct 41、replication 26、Session 20、CTest 731。

- [ ] **Step 2: 写两组 direct 与 C++20 签名**

注册：

```c
RUN_TEST(aspect_replication_force_baseline_is_per_connection_and_preserves_state);
RUN_TEST(aspect_replication_force_baseline_retries_and_preserves_pending_leave);
```

第一组用 `fixture_init_mode(&fixture, true)`，为对象绑定非零 identity，A/B 都 adopt 并完成初始 baseline；随后建立 STAY AOI。保存 authority revision、A/B record epoch 和值，执行：

```c
ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u), BREAK_RUNTIME_OK);
ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 2u, &aoi, 1024u), BREAK_RUNTIME_OK);
ASSERT_EQ(fixture.sink.count, 0u);
ASSERT_EQ(break_aspect_replication_force_baseline(NULL, 1u), BREAK_RUNTIME_REJECTED);
ASSERT_EQ(break_aspect_replication_force_baseline(fixture.replication, 0u), BREAK_RUNTIME_INVALID);
ASSERT_EQ(break_aspect_replication_force_baseline(fixture.replication, 3u), BREAK_RUNTIME_STALE);
ASSERT_EQ(fixture.sink.count, 0u);
ASSERT_EQ(break_aspect_replication_force_baseline(fixture.replication, 1u), BREAK_RUNTIME_OK);
ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u), BREAK_RUNTIME_OK);
ASSERT_EQ(fixture.sink.count, 1u);
ASSERT_EQ(fixture.sink.records[0].connection, 1u);
```

用 `consume_one_packet` 断言 kind=`BREAK_ASPECT_BASELINE`、health 和 identity 不变。对象级 `AspectReal.record_epoch` 跨连接共享，因此同一对象依次向 A/B 初始发送后是 A=1、B=2；force A 后是 A=3、B=2，force B 后是 A=3、B=4。测试保存初始值并验证这一精确序列；拒绝后的 A/B sync 与 force A 后的 B sync 均无新包，authority revision 不变。

第二组先完成初始 baseline 并建立 STAY。force 后设置绝对调用号：

```c
fixture.sink.fail_after_record_call = fixture.sink.calls + 1u;
ASSERT_EQ(break_aspect_replication_sync(fixture.replication, 1u, &aoi, 1024u),
          BREAK_RUNTIME_OVERLOAD);
ASSERT_EQ(fixture.sink.count, 1u);
```

该已记录 baseline 可在 remote apply；清故障并 `sink_reset` 后再次 sync 必须发送另一新 epoch 的 BASELINE，而不是静默无包。随后用 dormant + 空 scope 制造 LEAVE，先以 `fail_connection=1` 让发送失败以建立 pending leave，再调用 force；重试必须仍发送 DORMANT、清 active mask，不得变 BASELINE 或吞 leave。拒绝与退休既有 26 项保持通过。

C++20 增加：

```cpp
using BreakAspectReplicationForceBaselineFn = BreakRuntimeError (*)(
    BreakAspectReplication *, u64);
static_assert(std::is_same_v<
    decltype(&break_aspect_replication_force_baseline),
    BreakAspectReplicationForceBaselineFn>);
```

- [ ] **Step 3: 缺 API 编译 RED**

```bash
cmake --build build-aspect-level-baseline -j2 --target test_break_online_aspect_replication
cmake --build build-aspect-level-baseline -j2 --target test_public_api_cpp20
```

分别确认 C 隐式声明/链接失败和 C++ `decltype` 未声明；不得添加 stub。

- [ ] **Step 4: 最小实现**

在公开头声明精确签名，在 `break_aspect_replication_sync` 前实现：

```c
BreakRuntimeError break_aspect_replication_force_baseline(
    BreakAspectReplication *replication, u64 connection_id)
{
    u32 connection_index;
    BreakRuntimeError result;
    u32 i;
    if (!replication_owner(replication)) return BREAK_RUNTIME_REJECTED;
    result = find_connection(replication, connection_id, &connection_index, NULL);
    if (result != BREAK_RUNTIME_OK) return result;
    for (i = 0u; i < replication->max_objects; ++i) {
        ghost_at(replication, connection_index, i)->baseline_sent = false;
    }
    return BREAK_RUNTIME_OK;
}
```

不得改变 `publish`、`sync_record` 或现有 sync 分支。

- [ ] **Step 5: GREEN、变异与提交**

```bash
cmake --build build-aspect-level-baseline -j2 --target \
  test_break_online_aspect_replication test_public_api_cpp20
./build-aspect-level-baseline/test_break_online_aspect_replication
./build-aspect-level-baseline/test_break_online_aspect
./build-aspect-level-baseline/test_break_online_aspect_session
```

预期 replication **28/28**、direct **41/41**、Session **20/20**。临时让 force 不清 `baseline_sent`，第一组必须 RED；临时让它 `memset` ghost，第二组 pending-leave/历史断言必须 RED。精确恢复并重跑 28/28。

```bash
git add engine/src/network/break_online_aspect_replication.h \
  engine/src/network/break_online_aspect_replication.c \
  engine/tests/test_break_online_aspect_replication.c \
  engine/tests/test_public_api_cpp20.cpp
git commit -m "feat: allow per-connection aspect baselines"
```

### Task 2: core_app 水位接线与真实换级回路

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.c:451-500,1162-1190,3534-3556,4350-4368`
- Test: `engine/tests/test_core_app_net_transport.c`
- Create: `engine/tests/test_core_app_remote_aspect_level.cmake`
- Create: `engine/tests/data/core_app_aspect_level.scenario`
- Modify: `engine/CMakeLists.txt`（在 remote combat Aspect 测试后注册）
- Reuse: `engine/tests/test_core_app_remote_server_launch.cmake`
- Reuse: `engine/tests/test_core_app_remote_launch.cmake`

**Interfaces:**
- Consumes: Task 1 `break_aspect_replication_force_baseline`、`aspect_fixture_tick_at_generation`、`core_app_net_transport_aspect_sync_for_test`。
- Produces: `CoreAppNetTransport.aspect_level_generation`、`aspect_synced_level[CORE_APP_NET_MAX_CONNECTIONS]`（均为私有）。

- [ ] **Step 1: 写服务端单元 RED**

新增 `aspect_transport_level_advance_rebaselines_unchanged_values` 并注册。用 level 9 启动并打开 `0x7409u`，初次 sync 收两个 BRA1 包；保存两个 authority revision。相同 level sync 必须 EMPTY。然后：

```c
aspect_fixture_tick_at_generation(&fixture, 10u);
ASSERT_EQ(core_app_net_transport_aspect_sync_for_test(fixture.transport, 0x7409u),
          BREAK_RUNTIME_OK);
```

修复后应再收恰好两个 BRA1 包，`view.sent_fragments` 从 2 到 4，active mask/identity/revision 不变。随后 level 10 和 level 9 sync 均 EMPTY。先运行该测试，旧实现必须在 level 10 仍无包而 RED。

- [ ] **Step 2: 写真实生产服务端→正式客户端 RED**

先创建无键盘输入的 `engine/tests/data/core_app_aspect_level.scenario`。不能假设 chaser 因此静止：既有 AI 仍可能产生合法位置 dirty，区分性断言使用服务端 `level_baselines` 请求计数，而不是排除自然投影。原 `core_app_combat_reload.scenario` 的 `1 key a 1` 还会引入额外用户移动，不复用它：

```text
core-app-scenario 1
seed 12648430
fixed-dt-ns 16666667
1 level
500 level
620 quit
```

新建 `test_core_app_remote_aspect_level.cmake`，首行设置 `set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")`，验证 `CORE_APP ASSET_DIR WORK_DIR TLS_CERT TLS_KEY`，清理并创建 WORK_DIR，预写空操作 readiness：

```cmake
file(WRITE "${WORK_DIR}/fire.report" "ready\n")
set(ENV{CORE_APP_TEST_PSK}
    "0f1e2d3c4b5a69788796a5b4c3d2e1f00112233445566778899aabbccddeeff0")
execute_process(
  COMMAND "${CMAKE_COMMAND}"
    -DCORE_APP=${CORE_APP} -DASSET_DIR=${ASSET_DIR}
    -DSCENARIO=${REMOTE_TEST_SOURCE_DIR}/data/core_app_aspect_level.scenario
    -DTRACE_FILE=${WORK_DIR}/server.trace -DPORT_FILE=${WORK_DIR}/server.port
    -DTLS_CERT=${TLS_CERT} -DTLS_KEY=${TLS_KEY}
    -DFIRE_REPORT=${WORK_DIR}/fire.report
    -DPRODUCTION_READY=${WORK_DIR}/production.ready -DASPECT_IDENTITY=1
    -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_server_launch.cmake
  COMMAND "${CMAKE_COMMAND}"
    -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
    -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
    -DSERVER_READY_FILE=${WORK_DIR}/production.ready -DCLIENT_ASPECT_IDENTITY=ON
    -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
  RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
```

检查两个 result 都为 0、port file 已删除。读取正式客户端 trace，必须包含：

```text
event=network_client_combat_aspect_rebaseline level=2 valid=0 converged=0
event=network_client_rebaseline accepted=2
```

将客户端 trace 从 Aspect rebaseline marker 后截成 tail。tail 至少有一个 `event=network_client_aspect target=4294967298`，最后一个投影的 health=100、flags=0、valid=1，最终 epoch 大于 marker 前；自然位置 dirty 可以产生多个投影，不得要求恰好一个。tail 不得有 DAMAGE/SHOT。服务端 `server.trace` 的最后一条 `event=network_aspect_stats` 必须以 `level_baselines=1` 结束，这是旧/新实现的区分性断言。最终客户端 stats 必须满足：

```text
level=2 ... rebased=1 ... combat_shots=0 combat_damage_events=0
aspect_health=100 aspect_flags=0 aspect_health_valid=1
aspect_source_identity=1 aspect_target_identity=2
```

同时捕获 `aspect_applied_packets`/`aspect_drained_packets` 并要求相等、`aspect_record_epoch` 大于换级前。先运行脚本，旧实现没有 `level_baselines=1`，测试必须 RED；不得为取得 RED 添加伤害，也不得假设自然 dirty 消失或旧实现最终一定 `valid=0`。

在 CMake 注册 `test_core_app_network_remote_aspect_level`，WORK_DIR=`core_app_network_remote_aspect_level`，LABELS=`network;snowflake;core_app;combat;aspect`，TIMEOUT=180。CTest 总数应为 732。

- [ ] **Step 3: 实现全局 level 与每 slot 水位**

在 Aspect 字段旁增加以下私有状态，并在 `CoreAppNetAspectStats` 增加 `u64 level_baselines`：

```c
u64 aspect_level_generation;
u64 aspect_synced_level[CORE_APP_NET_MAX_CONNECTIONS];
```

新增私有跟踪 helper，并在 transport tick 收到非零更高 generation 时更新全局值；相等/较低不变：

```c
static void net_aspect_track_level(CoreAppNetTransport *t, u64 level_generation) {
    if (t->aspect_replication_state && level_generation > t->aspect_level_generation) {
        t->aspect_level_generation = level_generation;
    }
}
```

在 transport tick 的 World level 判断之前调用：

```c
net_aspect_track_level(t, level_generation);
```

在 `net_aspect_sync_slot` 的 AOI compute 成功后、replication sync 前执行：

```c
if (t->aspect_synced_level[slot] == 0u) {
    t->aspect_synced_level[slot] = t->aspect_level_generation;
} else if (t->aspect_level_generation > t->aspect_synced_level[slot]) {
    result = break_aspect_replication_force_baseline(
        t->aspect_replication_state, t->keys[slot]);
    if (result != BREAK_RUNTIME_OK) return result;
    t->aspect_stats.level_baselines++;
    t->aspect_synced_level[slot] = t->aspect_level_generation;
}
```

随后保持原有 `break_aspect_replication_sync_default` 和 scope 更新。在既有 `network_aspect_stats` trace 末尾追加 `level_baselines=%" PRIu64 "`（保持既有字段顺序，新增字段放最后），值为 `t->aspect_stats.level_baselines`。`net_aspect_close` 将 slot 水位清零；destroy 清整个数组。不要在 tick 中直接编码或发送。

- [ ] **Step 4: GREEN、组合回归与变异**

```bash
cmake --build build-aspect-level-baseline -j2 --target \
  core_app test_core_app_net_transport test_core_app_remote_peer test_core_app_remote_driver
TMPDIR=/dev/shm ctest --test-dir build-aspect-level-baseline \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_net_transport|test_core_app_network_remote_aspect_level|test_core_app_network_remote_combat_aspect|test_core_app_network_remote_combat_aspect_identity|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production_aspect_identity)$'
```

预期 **6/6**。临时跳过水位 force，单元和新 E2E 都必须 RED；恢复后 6/6。再跑 Task 1 的 direct/replication/Session/C++20 四项，保持 41、28、20 和签名通过。

```bash
git add engine/apps/core_app/core_app_net_transport.c \
  engine/tests/test_core_app_net_transport.c \
  engine/tests/test_core_app_remote_aspect_level.cmake \
  engine/tests/data/core_app_aspect_level.scenario engine/CMakeLists.txt
git commit -m "fix: rebaseline aspect state after level changes"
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
- Produces: 第 73 个 delivered 行，以及普通换级与真正跨 Store handoff 的明确边界。

- [ ] **Step 1: 台账 RED/GREEN 与文档**

以 Task 1 实际 API 提交 SHA 新增 `Aspect 换级每连接 baseline` 行；开放行改为 `Aspect 自动跨 Store/跨 World 持久化与共享 live World 仍开放`。先只改合同，预期 3 findings；同步文档后两个台账半边 **73 rows、0 findings**。

文档必须写明：force 只清 baseline_sent，水位只在非零旧水位落后时推进，首次/迟到连接走原 baseline，发送失败不重复 force，普通换级不重建 Store，远端 drain 后才推进 record。

- [ ] **Step 2: Sanitizer、完整构建与测试**

```bash
CC=clang CXX=clang++ cmake -S engine -B build-aspect-level-baseline-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON
cmake --build build-aspect-level-baseline-asan -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication \
  test_break_online_aspect_session test_break_online_aspect_session_link \
  test_core_app_net_transport test_public_api_cpp20
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ctest --test-dir build-aspect-level-baseline-asan --output-on-failure --no-tests=error -j2 \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication|test_break_online_aspect_session|test_break_online_aspect_session_link|test_core_app_net_transport|test_public_api_cpp20)$'
CC=clang CXX=clang++ cmake -S engine -B build-aspect-level-baseline-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=OFF \
  -DCORE_APP_ENABLE_NETWORK=OFF -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_TSAN=ON
cmake --build build-aspect-level-baseline-tsan -j2 --target \
  test_break_online_aspect test_break_online_aspect_replication
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-aspect-level-baseline-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_break_online_aspect|test_break_online_aspect_replication)$'
```

ASan focused 预计 **6/6**，TSan **2/2**，均无诊断。默认树构建全部目标和既有 30 个显式 fuzz targets：

```bash
cmake --build build-aspect-level-baseline -j2
cmake --build build-aspect-level-baseline -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
```

再运行：

```bash
TMPDIR=/dev/shm ctest --test-dir build-aspect-level-baseline \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-aspect-level-baseline \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-aspect-level-baseline \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **732 = 728 PASS + 4 个既有 SKIP + 0 FAIL**、fuzz **37/37**、七项合同 **7/7**。新增 CTest 仅 1。

- [ ] **Step 3: 独立审查与 clean 验证**

逐任务和 whole-branch 审查：force 是否只改指定 ghost 的 baseline_sent；post-delivery/retire/pending-leave 是否不变；水位是否避免重复 force 并支持发送重试/迟到连接；E2E 是否确为真实 core_app 服务端与正式 remote client、无伤害/dirty 驱动。Critical/Important 必须修复并复审。

最终代码 HEAD 做无 `.git` archive 的 core_app configure/build；再本地 clone 同 SHA clean Git checkout，构建目录位于 checkout 内，构建 core_app 并运行原生 compat/config **2/2**。无 Git 树不注册的合同不得写成 PASS。checkout/build 目录使用下面的短名称，避免 nested 合同中的绝对 scenario 路径超过既有 `CORE_APP_SCENARIO_PATH_CAPACITY=256`、checkpoint 路径超过 `VFS_MAX_PATH=260`；不得修改这些上限或跳过断言：

```bash
head=$(git rev-parse HEAD)
archive=$PWD/build-aspect-level-archive
archive_build=$PWD/build-aspect-level-archive-build
rm -rf "$archive" "$archive_build"
mkdir -p "$archive"
git archive "$head" | tar -x -C "$archive"
test ! -e "$archive/.git"
cmake -S "$archive/engine" -B "$archive_build" \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl
cmake --build "$archive_build" -j2 --target core_app

checkout=$PWD/build-al-clean
receipt="$checkout/r"
rm -rf "$checkout"
git clone --no-hardlinks --no-checkout \
  /home/timeshift/opensource/break/.worktrees/aspect-level-baseline "$checkout"
git -C "$checkout" checkout --detach "$head"
test -e "$checkout/.git"
test "$(git -C "$checkout" rev-parse HEAD)" = "$head"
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

最终文档提交后复跑七项合同，回主工作树普通集成，绝不强推。按实际 run/job/steps 记录 CI、Windows D3D12、Proton、QUIC/Snowflake，取消、skip、NOT RUN 分开。远端收据提交复验合同并普通推送，不循环等待纯收据 CI。只清理本切片资源。

自动跨 Store/跨 World 持久化、多连接协调、共享 live World、QNX、QNX 日志 Minor、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
