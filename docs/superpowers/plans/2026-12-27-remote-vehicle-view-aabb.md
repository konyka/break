# 远端载具视线段/AABB fallback Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 为远端唯一载具 enter 补 Cry 默认 Interactor 在无 dot winner 时的世界 AABB 线段 fallback，保持旋转正确、边界精确和全部旧回放兼容。

**Architecture:** vehicle 从 chassis 盒的旋转局部轴计算世界 AABB；core_app simulation 用参考六轴 SAT 判断 `eye→eye+dir*reach` 线段。生产 enter 保持 reach/dot 优先，仅当前有效视角且 dot 失败时尝试 box fallback。

**Tech Stack:** C11、RigidBody/Quat/AABB、CoreApp level-user replay、Cry v3.1.2 SAT 参考、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CTest、Clang sanitizers。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-27-remote-vehicle-view-aabb-design.md`。
- 工作树 `.worktrees/remote-vehicle-view-aabb`，分支 `remote-vehicle-view-aabb`。
- 世界 AABB 必须包含 orientation；不得复用忽略旋转的 `aabb_from_body`，不改 BVH/broadphase。
- reach 第一短路、dot 严格 `>0.8` 且优先；仅 REQUIRED|VALID 且无 dot winner 才做 segment/AABB fallback。
- SAT 无除法/epsilon，面/边/角接触与内部起点算相交；精确 `min==max` 空盒拒绝，NaN/Inf中间值失败。
- legacy、REQUIRED/no-VALID、缺 intent、旧代视角不得借 fallback 绕过；local enter/exit/驾驶/session leave/物理不变。
- 不改 12 字段录像、wire/schema/Snowflake/pin；新增 CTest **0**，总数 **734**；台账 **78→79 delivered、14 open、32 kept**。
- 基线：vehicle **11/11**、runtime **158/158**、transport **195/195**、focused **5/5**。严格 TDD 和逐任务/whole-branch审查。

---

### Task 1: 旋转世界 AABB 与参考 SAT 纯几何

**Files:**
- Modify: `engine/src/physics/vehicle.h`
- Modify: `engine/src/physics/vehicle.c:11-30`
- Modify: `engine/apps/core_app/core_app_simulation.h`
- Modify: `engine/apps/core_app/core_app_simulation.c`
- Test: `engine/tests/test_vehicle.c`
- Test: `engine/tests/test_core_app_runtime.c`

**Interfaces:**
- Produces: `vehicle_chassis_world_aabb`、`core_app_level_user_view_segment_aabb_allows`。
- Consumes: `RigidBody`、`chassis_quat`、`quat_rotate_vec3`、`CoreAppLevelUserIntent.view_direction`。

- [ ] **Step 1: 复跑基线并写缺 API RED**

```bash
cmake --build build-remote-vehicle-view-aabb -j2 --target \
  test_vehicle test_core_app_runtime test_core_app_net_transport core_app
TMPDIR=/dev/shm ctest --test-dir build-remote-vehicle-view-aabb \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_vehicle|test_core_app_runtime|test_core_app_net_transport|test_core_app_level_users_vehicle|test_core_app_network_remote_vehicle_view)$'
```

新增并注册：

1. vehicle `chassis_world_aabb_includes_rotation`：identity+平移、零四元数、Y90 `(1.8,0.35,0.9)`、任意单位四元数与八角 min/max 参考（容差1e-5）。
2. vehicle `chassis_world_aabb_rejects_invalid_input_atomically`：NULL/非BOX/负或NaN half extent、非有限position/orientation、溢出均false且out全零。两个独立 TEST 使最终 vehicle **13/13**。
3. runtime `level_user_view_segment_aabb_matches_reference_sat`：单位盒 `min=(-0.9,-0.35,-1.8),max=(0.9,0.35,1.8)`、reach3；`eye=(1.5,0,-1.5),dir=-X` 旧 dot helper false而segment true，`eye=(1.5,0,-2.0)` false；面/边/角接触、内部起点、平行轴true，分离false；NULL/legacy/invalid、精确空盒、反向bounds、NaN/Inf、零/负reach、零方向和非有限中间值false，平面退化盒可按SAT命中。预期 runtime **159/159**。

声明两个期望 API 后先构建，缺实现产生真实编译/链接 RED，不加 stub。

- [ ] **Step 2: 实现旋转世界 AABB**

```c
bool vehicle_chassis_world_aabb(const RigidBody *chassis, AABB *out);
```

非空out先清零；验证BOX、position/half/orientation有限及half非负。复用 `chassis_quat` 的零四元数identity和单位化，旋转X/Y/Z基向量，逐轴：

```c
world_half.e[i] = fabsf(rx.e[i])*chassis->half_extent.e[0] +
                  fabsf(ry.e[i])*chassis->half_extent.e[1] +
                  fabsf(rz.e[i])*chassis->half_extent.e[2];
```

min/max及所有中间值必须有限，每轴min<=max；不得改 `aabb_from_body`。

- [ ] **Step 3: 实现无除法 SAT**

```c
bool core_app_level_user_view_segment_aabb_allows(
    const CoreAppLevelUserIntent *intent, Vec3 eye,
    f32 reach, AABB bounds);
```

仅 flags==REQUIRED|VALID；检查eye/reach/bounds有限、reach>0、min<=max、非精确`min==max`，view有限长度>1e-6。构造end后按参考六式：

```c
h = (bounds.max - bounds.min) * 0.5f;
t = (eye + end) * 0.5f - (bounds.max + bounds.min) * 0.5f;
ld = (end - eye) * 0.5f;
```

三个盒轴和 `t×ld` 三轴均用严格`>`拒绝；h/t/ld及end非有限则false。不得引入epsilon、除法或raycast。

- [ ] **Step 4: GREEN、变异与提交**

运行vehicle13、runtime159和五项focused。临时忽略orientation、用包围球、删除叉积轴、把分离比较改成`>=`，对应测试必须RED；精确恢复后GREEN。

```bash
TMPDIR=/dev/shm ctest --test-dir build-remote-vehicle-view-aabb \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_vehicle|test_core_app_runtime|test_core_app_net_transport|test_core_app_level_users_vehicle|test_core_app_network_remote_vehicle_view)$'
git add engine/src/physics/vehicle.h engine/src/physics/vehicle.c \
  engine/apps/core_app/core_app_simulation.h \
  engine/apps/core_app/core_app_simulation.c \
  engine/tests/test_vehicle.c engine/tests/test_core_app_runtime.c
git commit -m "feat: add vehicle world bounds and segment overlap"
```

### Task 2: 真实 enter box fallback 与既有录像鉴别

**Files:**
- Modify: `engine/apps/core_app/core_app.c:1570-1595`
- Test: `engine/tests/test_core_app_runtime.c`
- Test: `engine/tests/data/core_app_level_users_vehicle_view.log`
- Test: `engine/tests/test_core_app_level_users_vehicle.cmake`

**Interfaces:**
- Consumes: Task 1两个纯函数、既有 `core_app_level_user_view_target_allows`。
- Produces: 无 dot winner 时的真实 box fallback；无新CTest。

- [ ] **Step 1: 写可证明非 dot winner 的 replay RED**

将现有view log tick60–69 的方向bits改为：

```text
3210656048 1050693244 1052966569
```

对应方向约 `(-0.870013237,0.313098788,0.380849153)`。固定参考几何为eye `(-3.35,0.25,0)`、chassis `(-4.14908266,0.825474977,2.2)`、half `(0.9,0.35,1.8)`；目标是盒内非中心点 `C+(-0.8,0,-1.5)`，距离约1.837998，中心dot约0.710799，旧dot helper必须false、新segment helper必须true。

新增runtime `level_user_view_vehicle_fixture_uses_box_fallback_not_dot`，逐一断言上述bits、旧helper false、新helper true；预期runtime **160/160**。CTest期望完全不变：超距tick1=0、enter60=1、exit70=1、enter80=0、enter90=1、100行、101quit；legacy五事件不变。先在只有Task1生产helper、尚未接enter时运行，enter60应变0并产生真实RED。

- [ ] **Step 2: 接入 reach→dot→box 顺序**

在remote enter分支保留reach第一短路。reach内先调用旧dot helper，成功直接允许；只有失败且intent精确REQUIRED|VALID时：

```c
AABB bounds;
allowed = vehicle_chassis_world_aabb(chassis, &bounds) &&
          core_app_level_user_view_segment_aabb_allows(
              intent, eye, CORE_APP_VEHICLE_REACH, bounds);
```

最后才调用 `vehicle_enter`。dot成功不得因AABB失败被否决；legacy/no-VALID不得进入box；local/exit/驾驶/session leave/trace保持原样。

- [ ] **Step 3: GREEN、变异与提交**

运行runtime160、legacy+view replay、vehicle、transport及正式remote vehicle-view，CTest总数734。变异不接fallback使enter60=0；fallback允许invalid、dot失败后直接允许、未旋转AABB、删除reach条件分别由直接测试或tick1/tick80捕获RED；恢复后全绿。

```bash
TMPDIR=/dev/shm ctest --test-dir build-remote-vehicle-view-aabb \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_vehicle|test_core_app_runtime|test_core_app_net_transport|test_core_app_level_users_vehicle|test_core_app_network_remote_vehicle_view)$'
ctest --test-dir build-remote-vehicle-view-aabb -N | tail -1
git add engine/apps/core_app/core_app.c engine/tests/test_core_app_runtime.c \
  engine/tests/data/core_app_level_users_vehicle_view.log \
  engine/tests/test_core_app_level_users_vehicle.cmake
git commit -m "feat: add remote vehicle interaction box fallback"
```

### Task 3: 文档台账、独立审查与完整门禁

**Files:**
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

**Interfaces:**
- Consumes: Task 2真实生产SHA、Tasks1–2 RED/GREEN/变异和几何收据。
- Produces: 第 **79** 个 delivered“远端载具视线段/AABB fallback”；原“交互与视线”开放行保留。

- [ ] **Step 1: 合同RED/GREEN与文档**

先只改合同，实际1 finding；同步六份文档后树半 **79 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半79 rows。写清旋转世界AABB、六轴SAT、边界/内部/空盒、dot优先、legacy和单候选边界；不写完整Interactor、多候选、物理LOS或OBB。

- [ ] **Step 2: Sanitizer、全量构建与测试**

```bash
CC=clang CXX=clang++ cmake -S engine -B build-remote-vehicle-view-aabb-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON
cmake --build build-remote-vehicle-view-aabb-asan -j2 --target \
  test_vehicle test_core_app_runtime test_core_app_net_transport core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ctest --test-dir build-remote-vehicle-view-aabb-asan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_vehicle|test_core_app_runtime|test_core_app_net_transport|test_core_app_level_users_vehicle|test_core_app_network_remote_vehicle_view)$'
CC=clang CXX=clang++ cmake -S engine -B build-remote-vehicle-view-aabb-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_TSAN=ON
cmake --build build-remote-vehicle-view-aabb-tsan -j2 --target \
  test_vehicle test_core_app_runtime test_core_app_net_transport
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-remote-vehicle-view-aabb-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_vehicle|test_core_app_runtime|test_core_app_net_transport)$'
```

ASan预期 **5/5**。TSan若runtime仍在既有Lua longjmp CHECK阻断，保留实际2PASS+1工具FAIL或相应原始结果，不写3/3或race-free。默认树构建全部目标和30个显式fuzz targets：

```bash
cmake --build build-remote-vehicle-view-aabb -j2
cmake --build build-remote-vehicle-view-aabb -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
TMPDIR=/dev/shm ctest --test-dir build-remote-vehicle-view-aabb \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-remote-vehicle-view-aabb \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-remote-vehicle-view-aabb \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **734 = 730 PASS + 4 既有 SKIP + 0 FAIL**、fuzz **37/37**、合同 **7/7**。文档补录后复跑合同。

- [ ] **Step 3: 审查、archive/clean与推送**

逐任务和whole-branch审查：旋转AABB、SAT边界/NaN、dot优先、fail-closed、fixture确实非dot、旧事件/reach/local/exit不变。Critical/Important修复并范围化复审。

最终HEAD无`.git` archive core_app构建；clean使用`build-rva-clean/r`，compat/config **2/2**。主工作树普通同步/集成并push，绝不强推；按实际run/job/steps记录CI、Windows、Proton、Snowflake/QUIC，skipped/未选择为NOT RUN。纯收据提交复验七项合同并普通推送，不循环等待其CI，只清理本切片资源。

通用多候选Interactor、物理LOS、OBB/render bounds、BRCF、共享live World、QNX、`#326`和完整CryENGINE parity保持开放，长期goal不complete。
