# 远端载具进入的权威视角目标门 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让远端 level user 进入现有唯一载具时真实消费同应用 tick 的权威视角，保留默认/旧录像兼容，并用 12 字段位域录像和正式 Snowflake 回路证明确定性。

**Architecture:** transport 将 `CoreAppNetClientViewSnapshot` 附到 `CoreAppLevelUserIntent` 尾部；simulation 预校验并提供纯目标函数，`app_level_users_vehicle` 仅对 enter 加严格 dot 门。录像用 f32 bit pattern 的四个尾部整数字段扩展，replay 消费记录值而非重新采样网络。

**Tech Stack:** C11、CoreAppNetTransport、level-user simulation、record/replay、Cry v3.1.2 Interactor 参考、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CTest、Clang sanitizers。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-27-remote-user-vehicle-view-design.md`。
- 工作树 `.worktrees/remote-user-vehicle-view`，分支 `remote-user-vehicle-view`。
- 只改远端唯一载具 enter；local enter、3 m xz reach、驾驶、exit、session leave 和车辆物理不变。
- 启用 client-view 后无当前有效视角 enter fail-closed；未启用和旧 7/8 字段录像走 legacy reach；exit 永不受 view 门控。
- 眼位为 character position + Y 0.25，target 为 chassis position；归一化三维 dot 严格 `>0.8f`，不做物理 LOS/AABB fallback。
- view 与输入只保证同一服务端应用 tick，不冒充客户端按键瞬间，不新增 BRPI/BRWD/BRCF revision。
- 新录像固定 12 字段，方向用 u32 十进制 f32 bits；旧 7/8 字段保持，其它字段数拒绝。
- 不改 wire/schema/message ID/Snowflake/pin；新增 CTest **1**，**733→734**；台账 **77→78 delivered、14 open、32 kept**。
- 基线：runtime **155/155**、transport **194/194**、focused **4/4**。严格 TDD、逐任务与 whole-branch 审查。

---

### Task 1: Intent 视角、transport 同 tick 取样与录像扩展

**Files:**
- Modify: `engine/apps/core_app/core_app_network.h:203-218`
- Modify: `engine/apps/core_app/core_app_net_transport.c:5594-5625`
- Modify: `engine/apps/core_app/core_app_simulation.c:273-305`
- Modify: `engine/apps/core_app/scenario.h:96-111`
- Modify: `engine/apps/core_app/scenario.c` whole-file/streaming level-user parsers
- Modify: `engine/apps/core_app/core_app.c:4176-4187`
- Test: `engine/tests/test_core_app_net_transport.c` level-user/client-view fixtures
- Test: `engine/tests/test_core_app_runtime.c` level-user/log tests
- Test: `engine/tests/test_core_app_network.cmake` world_level_users 录制格式

**Interfaces:**
- Consumes: `core_app_net_transport_client_view_snapshot`、`CoreAppNetClientViewSnapshot`。
- Produces: `CORE_APP_LEVEL_USER_VIEW_REQUIRED=1u`、`CORE_APP_LEVEL_USER_VIEW_VALID=2u`、`CoreAppLevelUserIntent.view_flags/view_direction[3]`、12 字段日志。

- [ ] **Step 1: 复跑基线并写直接 RED**

```bash
cmake --build build-remote-user-vehicle-view -j2 --target \
  test_core_app_net_transport test_core_app_runtime core_app
TMPDIR=/dev/shm ctest --test-dir build-remote-user-vehicle-view \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_net_transport|test_core_app_runtime|test_core_app_level_users_vehicle|test_core_app_network_remote_client_view)$'
```

新增并注册：

1. transport `level_user_intents_carry_current_authoritative_view`：未启用 client-view 时 flags/方向全零；启用后未 merge 为 REQUIRED/零方向；合法 merge 后与本 tick input 同 intent 返回 REQUIRED|VALID/精确方向；rejected 保留同代值，close/reconnect/rebaseline 后 REQUIRED 但无 VALID，下一次当前代 merge 才恢复。
2. runtime `level_user_view_log_roundtrip_preserves_bits_and_legacy`：whole-file 与 streaming 对 7、8、12 字段结果一致；12 字段的 flags 和三个 f32 bits（含符号、非整数和非零 bit pattern）逐项精确保留；旧 7/8 字段得到零 view。
3. runtime `level_user_view_intent_validation_rejects_malformed`：apply 接受 flags 0/1/3 和合法单位方向；拒绝 2、未知位、VALID 无 REQUIRED、无 VALID 的非零方向、NaN/Inf、非单位方向。parser 拒绝 9/11/13 字段和非法 flags，顺序/caps 不变。
4. 既有 `test_core_app_network.cmake` 的 world_level_users 模式在录制后直接逐行检查：除 header 外每行恰有 12 个非空字段，尾部 flags 为 0/1/3；旧实现每行 8 字段应真实 RED。该断言不能等 Task 3 才补。

核心断言形状：

```c
ASSERT_EQ(intent.view_flags,
          CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID);
ASSERT_EQ(intent.view_direction[0], snapshot.direction[0]);
ASSERT_EQ(parsed.intent.view_direction[1], original.intent.view_direction[1]);
```

先构建，缺字段/宏应真实编译 RED，不加 stub。预期最终实现 transport **195/195**、runtime **157/157**。

- [ ] **Step 2: 尾部扩展 intent 并在 transport 取样**

在 `CoreAppLevelUserIntent` 末尾追加：

```c
u32 view_flags;
f32 view_direction[3];
```

所有旧位置初始化保持兼容。`net_level_user_intents` 对 present intent：功能关闭保持零；功能开启先标 REQUIRED，再调用既有快照查询，OK+valid 时标 VALID 并复制三个分量。不得从 inbound 读取或发明默认视角。

- [ ] **Step 3: apply 预校验与 12 字段解析/录制**

在 apply 的逐 intent 预校验中检查：

```c
flags == 0u || flags == CORE_APP_LEVEL_USER_VIEW_REQUIRED ||
flags == (CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID)
```

VALID 必须有 REQUIRED；无 VALID 时三分量必须 `==0.0f`；有 VALID 时 `isfinite` 且 `fabsf(sqrtf(x*x+y*y+z*z)-1.0f)<=1e-4f`。非法项只增加 rejected，不进入 wanted/applied。

用局部 helper 做 `f32 <-> u32` `memcpy`，禁止指针别名强转。两套 parser 接受 7/8/12，streaming token 上限由 8 改 12；12 字段读取 flags 和三个 UINT32_MAX 范围内的十进制 bits。record 每行写：

```c
"%" PRIu64 " %u %u %" PRIu64 " %u %d %d %u %u %u %u %u\n"
```

旧 fixture 不改。`scenario.h` 注释同步 7/8/12 合同。

- [ ] **Step 4: GREEN、回归、变异与提交**

运行 transport195、runtime157、旧 vehicle replay、client-view 和既有 `test_core_app_network_world_level_users`。临时不标 REQUIRED、从 diagnostic 取样、record 只写 8 字段、parser 把 bits 当 float 数值，相关测试必须 RED；恢复后 GREEN，CTest 总数仍 733。

```bash
TMPDIR=/dev/shm ctest --test-dir build-remote-user-vehicle-view \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_net_transport|test_core_app_runtime|test_core_app_level_users_vehicle|test_core_app_network_remote_client_view|test_core_app_network_world_level_users)$'
git add engine/apps/core_app/core_app_network.h \
  engine/apps/core_app/core_app_net_transport.c \
  engine/apps/core_app/core_app_simulation.c engine/apps/core_app/scenario.h \
  engine/apps/core_app/scenario.c engine/apps/core_app/core_app.c \
  engine/tests/test_core_app_net_transport.c engine/tests/test_core_app_runtime.c \
  engine/tests/test_core_app_network.cmake
git commit -m "feat: carry authoritative view in level user intents"
```

### Task 2: 载具进入纯目标门与离线新旧录像

**Files:**
- Modify: `engine/apps/core_app/core_app_simulation.h`
- Modify: `engine/apps/core_app/core_app_simulation.c`
- Modify: `engine/apps/core_app/core_app.c:1534-1587`
- Modify: `engine/CMakeLists.txt` existing level_users_vehicle registration
- Test: `engine/tests/test_core_app_runtime.c`
- Test: `engine/tests/test_core_app_level_users_vehicle.cmake`
- Create: `engine/tests/data/core_app_level_users_vehicle_view.log`
- Create: `engine/tests/data/core_app_level_users_vehicle_view.scenario`

**Interfaces:**
- Consumes: Task 1 applied intent view fields。
- Produces: `core_app_level_user_view_target_allows`、真实 enter 视角门。

- [ ] **Step 1: 写纯函数与新录像 RED**

runtime 新增 `level_user_view_target_allows_only_valid_dot_winner`，预期 runtime **158/158**：

- NULL intent false；flags 0 legacy true；REQUIRED 无 VALID false；
- 背向 false、零长度 false、`eye=(0,0,0),target=(0.6,0,0.8),view=+Z` 的 dot=0.8 false；
- 略大于 0.8 和正对目标 true；reach 不在该函数内。

声明/实现：

```c
bool core_app_level_user_view_target_allows(
    const CoreAppLevelUserIntent *intent, Vec3 eye, Vec3 target);
```

新离线 fixture 使用独立 scenario：`core-app-scenario 1`、seed 1、fixed-dt-ns 16666667、`1 level`、`101 quit`。日志逐 tick 100 行：1–50 向左移动，51 后停止；tick60 看向 +X enter 成功；tick70 REQUIRED/no-VALID exit 成功；exit 后位于 chassis 右侧，tick80 看向 +X（背向）enter 失败；tick90 看向 −X enter 成功。每行 12 字段，+X bits=`1065353216 0 0`，−X bits=`3212836864 0 0`，无效为 flags1/零方向。按钮在每次 press 后下一 tick 松开；日志和 scenario 同长，不能复用旧 330 quit 场景。

扩展现有 CMake 脚本先以旧 SCENARIO+LOG 跑 legacy，再以 VIEW_SCENARIO+VIEW_LOG 跑视角组；旧五个事件逐字不变，新事件精确为 enter60=1、exit70=1、enter80=0、enter90=1。先在只有 Task1 的实现上运行，新背向用例应真实 RED。

- [ ] **Step 2: 实现纯函数并接入真实 enter**

函数按规格处理 legacy/VALID、有限长度 `>1e-6`、单位化和严格 `dot>0.8f`。在 `app_level_users_vehicle` 的 enter 分支按 slot 找 `events->applied` 中当前 intent，eye 为 position+0.25Y；保留原 reach 短路：

```c
ok = reach && core_app_level_user_view_target_allows(intent, eye, chassis->position) &&
     vehicle_enter(&level->vehicle);
```

找不到 intent 时 helper false，不能绕过；exit 分支和 local vehicle 路径完全不改，现有 trace 格式不改。

- [ ] **Step 3: GREEN、变异与提交**

运行 runtime158、旧/新 vehicle replay、transport、level-user network。变异只看 reach、无效也允许、`>=0.8`、replay 重算方向、exit 加门分别 RED；恢复后 GREEN。

```bash
TMPDIR=/dev/shm ctest --test-dir build-remote-user-vehicle-view \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_runtime|test_core_app_level_users_vehicle|test_core_app_net_transport|test_core_app_network_world_level_users)$'
git add engine/apps/core_app/core_app_simulation.h \
  engine/apps/core_app/core_app_simulation.c engine/apps/core_app/core_app.c \
  engine/CMakeLists.txt engine/tests/test_core_app_runtime.c \
  engine/tests/test_core_app_level_users_vehicle.cmake \
  engine/tests/data/core_app_level_users_vehicle_view.log \
  engine/tests/data/core_app_level_users_vehicle_view.scenario
git commit -m "feat: select remote vehicle entry by authoritative view"
```

### Task 3: 正式 remote 载具视角对照与录制回放

**Files:**
- Create: `engine/tests/test_core_app_remote_vehicle_view.cmake`
- Create: `engine/tests/data/core_app_remote_vehicle_view.scenario`
- Create: `engine/tests/data/core_app_remote_vehicle_view_server.scenario`
- Modify: `engine/CMakeLists.txt` network test registrations

**Interfaces:**
- Consumes: Tasks 1–2 生产行为与 12 字段 record/replay。
- Produces: CTest `test_core_app_network_remote_vehicle_view`。

- [ ] **Step 1: 添加真实回路和注册，观察 RED**

客户端 scenario 固定 seed/dt：

```text
core-app-scenario 1
seed 1
fixed-dt-ns 16666667
100 key a 1
150 key a 0
160 key e 1
161 key e 0
170 mouse-move -10.5 0
200 key e 1
201 key e 0
220 key e 1
221 key e 0
230 mouse-move 21 0
260 key e 1
261 key e 0
350 quit
```

新服务端 scenario 使用与 loopback 相同的 seed 12648430/fixed-dt-ns 16666667、`1 level`、`1 key w 1`，但以 `400 quit` 固定录制和回放边界。新 CMake 脚本以该同一服务端 scenario 跑两组真实 server+正式 remote：legacy 组 server/client 均无 world-client-view；view 组都有 `--world-client-view`。两组都有 world replication/prediction/level-users、TLS/AUTH 和固定 Snowflake。view server 写 level-users-record。

legacy 事件 ok 顺序为 enter1/exit1/enter1/exit1；view 组为 enter0/enter1/exit1/enter0，不要求网络事件固定 tick。view 组另用相同 400 tick server scenario 离线 replay 录制日志，提取 enter/exit 完整行并与网络 trace 逐字一致，证明相同 tick/结果。检查日志每个数据行 12 字段。当前 Task 2 实现应先建立 GREEN 基线；随后临时绕过 enter 的 view 门取得该新回路 RED，再恢复。此测试是已交付行为的集成覆盖补强，不伪称它在 Task 2 生产实现之前已经运行。

注册 labels `network;snowflake;core_app;prediction`，TIMEOUT180，总数 **734**。不得用 test peer 替代正式 remote。

- [ ] **Step 2: GREEN、诊断和回归**

构建 core_app，运行新 CTest及既有 client-view、vehicle replay、world-level-users。若时序不符，保留 server/client trace，区分输入未合并、真实拒绝和 fixture reach；不得放宽 ok 顺序、12 字段或 replay 逐字一致性。

```bash
cmake --build build-remote-user-vehicle-view -j2 --target core_app
TMPDIR=/dev/shm ctest --test-dir build-remote-user-vehicle-view \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_network_remote_vehicle_view|test_core_app_network_remote_client_view|test_core_app_level_users_vehicle|test_core_app_network_world_level_users)$'
ctest --test-dir build-remote-user-vehicle-view -N | tail -1
```

- [ ] **Step 3: 变异、恢复与提交**

临时 transport 不附 view、record 漏尾部字段，新 CTest分别 RED；精确恢复后 GREEN。enter 绕过 view 门的变异已在 Step 1 完成，不重复计数。

```bash
git add engine/tests/test_core_app_remote_vehicle_view.cmake \
  engine/tests/data/core_app_remote_vehicle_view.scenario \
  engine/tests/data/core_app_remote_vehicle_view_server.scenario engine/CMakeLists.txt
git commit -m "test: verify remote vehicle view interaction"
```

### Task 4: 文档台账、审查与完整门禁

**Files:**
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

**Interfaces:**
- Consumes: Task 2 真实行为最终 SHA、Tasks 1–3 RED/GREEN/变异和生产收据。
- Produces: 第 **78** 个 delivered“远端载具进入的权威视角目标门”；原“交互与视线”开放行保留。

- [ ] **Step 1: 台账 RED/GREEN 与文档**

先只改合同，实际看到缺交付行 1 finding；同步七份文档后为 **78 delivered + 14 open + 32 kept，0 findings**，Git 半 78 rows。写清 Cry 参考、dot 严格大于、3 m 兼容、fail-closed、legacy、12 bits、同应用 tick 和非目标，不写完整 Interactor/LOS/BRCF。

- [ ] **Step 2: Sanitizer、全量构建与测试**

```bash
CC=clang CXX=clang++ cmake -S engine -B build-remote-user-vehicle-view-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON
cmake --build build-remote-user-vehicle-view-asan -j2 --target \
  test_core_app_net_transport test_core_app_runtime core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ctest --test-dir build-remote-user-vehicle-view-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_net_transport|test_core_app_runtime|test_core_app_level_users_vehicle|test_core_app_network_remote_vehicle_view)$'
CC=clang CXX=clang++ cmake -S engine -B build-remote-user-vehicle-view-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_TSAN=ON
cmake --build build-remote-user-vehicle-view-tsan -j2 --target \
  test_core_app_net_transport test_core_app_runtime
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-remote-user-vehicle-view-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_core_app_net_transport|test_core_app_runtime)$'
```

预期 ASan **4/4**、TSan **2/2**；环境阻断须保留诊断，不写 PASS。默认树：

```bash
cmake --build build-remote-user-vehicle-view -j2
cmake --build build-remote-user-vehicle-view -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
TMPDIR=/dev/shm ctest --test-dir build-remote-user-vehicle-view \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-remote-user-vehicle-view \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-remote-user-vehicle-view \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **734 = 730 PASS + 4 既有 SKIP + 0 FAIL**、fuzz **37/37**、合同 **7/7**。文档补录后复跑合同。

- [ ] **Step 3: 独立审查、archive/clean 与推送**

逐任务和 whole-branch 审查：同 tick view、无效/旧代、flags/unit 校验、bits 精确、旧录像、dot 边界、reach/exit/local 不变、真实对照和 replay 一致。Critical/Important 修复并范围化复审。

最终 HEAD 无 `.git` archive core_app 构建；clean 使用 `build-rvv-clean/r`，compat/config **2/2**。主工作树普通同步/集成并 push，绝不强推。按实际 run/job/steps 记录 CI、Windows、Proton、Snowflake/QUIC；新场景未进远端选择器或步骤 skipped 均 NOT RUN。纯收据提交复验七项合同并普通推送，不循环等待其 CI，只清理本切片资源。

通用 Interactor/AABB/LOS、BRCF 视角约束、共享 live World、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
