# core_app 权威客户端视角只读快照 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 core_app 服务端以只读快照消费每连接 authority merge 后的组件 19/20，提供方向、session/level 元数据和严格生命周期，并用现有正式 client-view 回路验收。

**Architecture:** transport 在成功 merge 后从 authoritative World 读取量化 yaw/pitch，以 staged POD 一次性提交每连接快照。查询只返回当前 open/session/level 的有效快照；成功 merge 的诊断 trace 也通过该查询生成，不改既有 trace 或任何游戏行为。

**Tech Stack:** C11、World/authority merge、CoreAppNetTransport、BRWD、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CTest、Clang sanitizers。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-27-authoritative-client-view-design.md`。
- 工作树 `.worktrees/authoritative-client-view`，分支 `authoritative-client-view`。
- 只交付只读数据面；BRCF、开火、命中、ammo、伤害、交互、模拟和 record/replay 结果不变。
- 快照只能来自 `world_authoritative` 的成功 merge；diagnostic inbound、拒绝批次和他人 slot 不得推进快照。
- `yaw=0,pitch=0` 合法；open/close/rebaseline 和 session/level 核对防止旧代复活。
- 方向使用 `(yaw & 0xffff) * 2π / 65536` 与 `pitch * 2π / 65536`，double 中间值，f32 输出。
- 既有 `network_client_view`/`network_client_view_stats` 不改；新事件名为 `network_authoritative_view`。
- BRWD/BRCF/BRCE/BRPJ、schema、消息 ID、Snowflake 和 pin 不改。
- 新增 CTest **0**，总数保持 **733**；transport 内部基线 **191**；台账 **76→77 delivered、14 open、32 kept**。
- 严格 TDD、逐任务和 whole-branch 独立审查；QNX、`#326`、共享 live World 和完整 parity 不在本切片。

---

### Task 1: 只读快照、方向换算与代际生命周期

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.h:174-186`
- Modify: `engine/apps/core_app/core_app_net_transport.c:469-503,1435-1526`
- Test: `engine/tests/test_core_app_net_transport.c:8556-8693`

**Interfaces:**
- Produces: `CoreAppNetClientViewSnapshot`、`core_app_net_transport_client_view_snapshot`。
- Consumes: `client_view_start`、`world_fixture_open`、`world_fixture_tick(_level)`、`core_app_net_transport_world_inbound_set_for_test`、`net_client_view_open/close/rebaseline/apply`。

- [ ] **Step 1: 记录基线并写直接 RED**

已完成基线配置、transport **191/191**、transport+真实 client-view **2/2**、CTest **733**。复跑：

```bash
cmake --build build-authoritative-client-view -j2 --target test_core_app_net_transport core_app
TMPDIR=/dev/shm ctest --test-dir build-authoritative-client-view \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_net_transport|test_core_app_network_remote_client_view)$'
```

在既有 client-view 测试区新增并注册三个测试：

1. `client_view_snapshot_reads_only_current_authoritative_merge`：open 后、merge 前无效；自己 slot 接受 `yaw=0x4000,pitch=0` 后有效，slot/session/level 与 test view 一致，方向约 `(1,0,0)`，长度约 1。再接受 `yaw=0,pitch=0` 必须仍有效且方向 `(0,0,1)`。成功 merge 后用 `core_app_net_transport_world_inbound_set_for_test` 改写 inbound yaw 但暂不 tick，查询必须仍返回已提交快照，不能实时读取 diagnostic。随后拒绝 `pitch=14565`、他人 slot 和其它组件，快照保持上一次合法值。
2. `client_view_snapshot_invalidates_on_close_reconnect_and_rebaseline`：合法 merge 后 close 使 `valid=false` 且输出其余字段为零；重新 open 但未 merge 仍无效，新 merge 使用新 session。`world_fixture_tick_level(...,10,7)` 换级立即使旧 level 快照无效，只有新 merge 才以 level 10 恢复；权威 World 残留组件不能绕过该门。
3. `client_view_snapshot_rejects_invalid_arguments_and_disabled_view`：NULL transport/out、越界 slot 返回 INVALID，非空 out 先填 sentinel 后应清零；未启用 `world_client_view` 或尚未 open 返回 OK/全零。另以 wrapping `yaw=4294904776,pitch=3126` 检查方向约 `(0.272432434,0.295235022,0.915760258)`，每项误差不超过 `2e-6`。

查询测试使用期望 API：

```c
CoreAppNetClientViewSnapshot snapshot;
memset(&snapshot, 0xa5, sizeof(snapshot));
ASSERT_EQ(core_app_net_transport_client_view_snapshot(
              fixture.transport, (u32)slot_a, &snapshot),
          BREAK_RUNTIME_OK);
ASSERT_TRUE(snapshot.valid);
ASSERT_EQ(snapshot.slot, (u32)slot_a);
ASSERT_EQ(snapshot.session_id, connection.session_id);
ASSERT_EQ(snapshot.level_generation, view.level_generation);
ASSERT_TRUE(fabsf(snapshot.direction[0] - 1.0f) < 2e-6f);
```

先构建运行，缺类型/API 应真实编译 RED；不得添加 stub。

- [ ] **Step 2: 定义 POD API 与私有状态**

在头文件网络运行 API 区加入：

```c
typedef struct CoreAppNetClientViewSnapshot {
    bool valid;
    u32 slot;
    u64 session_id;
    u64 level_generation;
    u32 yaw;
    i32 pitch;
    f32 direction[3];
} CoreAppNetClientViewSnapshot;

BreakRuntimeError core_app_net_transport_client_view_snapshot(
    const CoreAppNetTransport *transport, u32 slot,
    CoreAppNetClientViewSnapshot *out);
```

transport 私有增加 `CoreAppNetClientViewSnapshot client_views[CORE_APP_NET_MAX_CONNECTIONS]`；calloc 初始全零。查询入口在非空 out 时先 `memset`；NULL/越界返回 INVALID。不可用时 OK/全零。可用时还必须满足：

```c
snapshot->valid && t->world_open[slot] &&
snapshot->session_id != 0u &&
snapshot->session_id == (u64)t->session_ids[slot] &&
snapshot->level_generation == t->world_level_generation
```

任一不满足都返回全零，不暴露旧 yaw/pitch。

- [ ] **Step 3: 在 merge 边界 staged 提交并失效旧代**

`net_client_view_open` 在 grant/map 工作前清对应快照；`net_client_view_close` 即使提前返回也不能留下有效快照；`net_client_view_rebaseline` 在重新授权前清全部快照。拒绝 merge 不清当前代旧值。

成功且 `report.written != 0` 时，从 `world_authoritative` 读取组件 19/20；缺任一组件保持无效。用局部零初始化 staged 填 slot、当前 session/level、原始值和方向，再一次赋值：

```c
const f64 scale = 6.28318530717958647692 / 65536.0;
const f64 yaw = (f64)(staged.yaw & 0xffffu) * scale;
const f64 pitch = (f64)staged.pitch * scale;
staged.direction[0] = (f32)(sin(yaw) * cos(pitch));
staged.direction[1] = (f32)sin(pitch);
staged.direction[2] = (f32)(cos(yaw) * cos(pitch));
staged.valid = true;
t->client_views[slot] = staged;
```

不得改 authority merge、World schema 或发布路径。

- [ ] **Step 4: GREEN、变异与提交**

重建并运行 transport **194/194** 和真实 client-view 回归。分别临时验证：查询实时读取尚未 tick 的 diagnostic inbound、把 0/0 当无效、close/rebaseline 不清快照、把一圈错误写成 2^32 个量化单位；每项必须由对应测试 RED，精确恢复后 GREEN。完整 u32 与低16位在 double 中间计算下可能得到相同 f32，不得把该无差异变异伪记为已捕获。

```bash
cmake --build build-authoritative-client-view -j2 --target test_core_app_net_transport core_app
TMPDIR=/dev/shm ctest --test-dir build-authoritative-client-view \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_net_transport|test_core_app_network_remote_client_view)$'
git add engine/apps/core_app/core_app_net_transport.h \
  engine/apps/core_app/core_app_net_transport.c engine/tests/test_core_app_net_transport.c
git commit -m "feat: expose authoritative client view snapshots"
```

### Task 2: 成功 merge 的生产查询诊断

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.c:1511-1526`
- Test: `engine/tests/test_core_app_remote_client_view.cmake:43-77`

**Interfaces:**
- Consumes: Task 1 `core_app_net_transport_client_view_snapshot`。
- Produces: `event=network_authoritative_view`，不改既有诊断事件。

- [ ] **Step 1: 写正式回路 RED**

保留现有 sent/merged/raw landed 断言，新增读取最后一条：

```text
event=network_authoritative_view slot=0 session=1 level=1 yaw=4294904776 pitch=3126 direction=0.272432,0.295235,0.915760
```

用 `MATCHALL` 收集新事件并要求最终一条精确等于上述文本；同时要求 `session` 非零、level=1，不能只匹配 yaw/pitch 子串。先运行现有 CTest，缺新事件应真实 RED：

```bash
TMPDIR=/dev/shm ctest --test-dir build-authoritative-client-view \
  --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_client_view$'
```

- [ ] **Step 2: 通过查询生成追加事件**

在 Task 1 成功提交快照的 merge 分支中调用查询。只有 OK 且 valid 时输出：

```c
snprintf(line, sizeof(line),
         "COREAPPTRACE version=1 event=network_authoritative_view slot=%u "
         "session=%" PRIu64 " level=%" PRIu64 " yaw=%u pitch=%d "
         "direction=%.6f,%.6f,%.6f\n",
         (unsigned)snapshot.slot, snapshot.session_id, snapshot.level_generation,
         (unsigned)snapshot.yaw, (int)snapshot.pitch,
         (double)snapshot.direction[0], (double)snapshot.direction[1],
         (double)snapshot.direction[2]);
net_trace(t, line);
```

使用独立的局部 `CoreAppNetClientViewSnapshot`，不改 staged 提交或现有 `network_client_view` 循环。失败/拒绝/旧代不得输出新事件。

- [ ] **Step 3: GREEN、回归、变异与提交**

运行真实 client-view、transport、remote input 和 remote fire，确保没有游戏行为或统计回归。临时不发送新事件、把方向分母改成 2^32、或只复制旧 `network_client_view` 文本而缺 session/level/direction，新事件断言必须分别 RED；恢复后全绿。不得使用“accepted 时直接打印相同 inbound 数值”作为无差异变异证据。CTest 仍为 **733**。

```bash
TMPDIR=/dev/shm ctest --test-dir build-authoritative-client-view \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_net_transport|test_core_app_network_remote_client_view|test_core_app_remote_input|test_core_app_network_remote_input_fire)$'
ctest --test-dir build-authoritative-client-view -N | tail -1
git add engine/apps/core_app/core_app_net_transport.c \
  engine/tests/test_core_app_remote_client_view.cmake
git commit -m "feat: trace authoritative client view snapshots"
```

### Task 3: 文档台账、独立审查与完整门禁

**Files:**
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

**Interfaces:**
- Consumes: Task 1 实际最终 SHA、Task 2 事件和全部 RED/GREEN/变异证据。
- Produces: 第 **77** 个 delivered“core_app 权威客户端视角只读快照”；开放行仍含“服务端读取合并的视角组件 19/20（交互与视线）”。

- [ ] **Step 1: 台账 RED/GREEN 与文档**

先只改合同加入 Task 1 最终短 SHA 和交付名，运行 `test_status_ledger`，预期缺交付行 **1 finding**。再同步五份文档，树半/Git半均为 **77 rows、0 findings**，开放 **14**、kept **32** 不变。

文档明确 authoritative-only、0/0 合法、session/level 生命周期、低16位 wrapping、只读诊断边界、真实生产事件；不得写成 BRCF 已使用合并视角、通用交互/LOS、共享 live World 或完整 parity 已交付。

- [ ] **Step 2: Sanitizer、默认全量与 fuzz**

```bash
CC=clang CXX=clang++ cmake -S engine -B build-authoritative-client-view-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON
cmake --build build-authoritative-client-view-asan -j2 --target \
  test_core_app_net_transport core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ctest --test-dir build-authoritative-client-view-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_net_transport|test_core_app_network_remote_client_view)$'
CC=clang CXX=clang++ cmake -S engine -B build-authoritative-client-view-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_TSAN=ON
cmake --build build-authoritative-client-view-tsan -j2 --target test_core_app_net_transport
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-authoritative-client-view-tsan \
  --output-on-failure --no-tests=error -R '^test_core_app_net_transport$'
```

预期 ASan **2/2**、TSan **1/1**，无诊断；若平台运行时阻断，保留原始诊断并区分环境阻断与代码失败，不改写为 PASS。默认树：

```bash
cmake --build build-authoritative-client-view -j2
cmake --build build-authoritative-client-view -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
TMPDIR=/dev/shm ctest --test-dir build-authoritative-client-view \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-authoritative-client-view \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-authoritative-client-view \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **733 = 729 PASS + 4 既有 SKIP + 0 FAIL**、fuzz **37/37**、合同 **7/7**。

- [ ] **Step 3: 独立审查、archive 与 clean**

逐任务和 whole-branch 审查：authoritative-only、0/0、拒绝原子性、open/close/rebaseline、session/level、wrapping、查询清零、trace 兼容和无游戏行为变化。Critical/Important 修复并范围化复审。

最终 HEAD 做无 `.git` archive 的 core_app 构建；clean checkout 使用 `build-acv-clean/r`，Snowflake/network ON/OpenGL，compat/config **2/2**。archive 未注册合同不得写 PASS。提交文档后复跑七项合同。

- [ ] **Step 4: 普通集成、推送与远端收据**

主工作树先同步远端，普通 merge/fast-forward，绝不强推。合并结果复跑 focused+七项合同后 push。用 `gh run view` 按实际 run/job/steps 记录 CI、Windows、Proton、Snowflake/QUIC；success 但测试 skipped 或本测试未在选择器中均为 NOT RUN。纯收据提交复验七项合同并普通推送，不循环等待其 CI。只清理本切片资源。

通用交互/LOS、BRCF 视角约束、共享 live World、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
