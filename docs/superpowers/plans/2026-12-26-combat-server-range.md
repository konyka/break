# 服务端武器射程权威 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 用服务端武器注册值约束 BRCF 的 max_distance，使客户端不能扩大 hitscan raycast 或通过瞄准点重建影响 projectile 权威方向。

**Architecture:** `BreakKernelWeaponDesc` 末尾新增兼容字段和只读查询。Session 在分支前收窄本地 request，kernel combat 在 hit provider 前再次封顶；projectile 实际寿命仍由既有服务端 speed/lifetime 决定，不新增距离积分或 wire。

**Tech Stack:** C11、BreakKernel weapons/combat/projectile、BreakCombatSession、BRCF/BRCE/BRPJ、core_app、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CTest、Clang sanitizers。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-26-combat-server-range-design.md`。
- 工作树 `.worktrees/combat-server-range`，分支 `combat-server-range`。
- 新字段精确为 `BreakKernelWeaponDesc.max_distance`，放在 `has_recoil_max` 之后；finite 且 >=0，0 保留旧无限行为，core_app 显式 **2000.0f**。既有位置聚合必须显式补尾部 0 以满足 `-Werror=missing-field-initializers`，不得关闭警告。
- 新查询精确为 `BreakKernelError break_kernel_weapon_max_distance(const BreakKernel *, Entity, f32 *)`，错误顺序与 `break_kernel_weapon_ammo` 一致，失败不改输出。
- 客户端较小值不放大；较大值封顶而非协议拒绝。ammo/SHOT/replay/damage-drop/遮挡规则不新增失败分支。
- Session 分支前收窄；有 server-origin 的 hitscan 还要封几何长度。kernel combat 在 provider 前独立封顶。
- Projectile 只验证收窄后的瞄准重建和既有服务端 lifetime；BRPJ/BRCE 没有 max_distance 字段，不虚构事件镜像断言，不把 max_distance 换算成 lifetime。
- BRCF/BRCE/BRPJ 字节、版本、消息 ID、Snowflake 不变；新增 CTest **0**，总数 **732**；台账 **73→74 delivered、14 open、32 kept**。
- 基线内部计数：kernel weapons **31**、kernel combat **11**、Session **57**、core_app combat **34**；完成后预计 **32/12/59/35**。
- 严格 TDD，变异精确恢复；QNX、`#326`、共享 live World 和完整 parity 不在本切片。

---

### Task 1: 武器描述符、只读查询与 kernel 封顶

**Files:**
- Modify: `engine/src/kernel/break_kernel.h:54-82,219-246`
- Modify: `engine/src/kernel/break_kernel_weapons.c:74-118,297-311`
- Modify: `engine/src/kernel/break_kernel_combat.c:94-125`
- Test: `engine/tests/test_break_kernel_weapons.c`
- Test: `engine/tests/test_break_kernel_combat.c`
- Test: `engine/tests/test_public_api_cpp20.cpp`
- Compatibility only: `engine/tests/test_break_combat_session.c`、`engine/tests/test_break_kernel_projectile.c`、`engine/tests/test_core_app_combat.c`、`engine/apps/core_app/core_app_combat.c`（仅既有位置聚合末尾追加 0.0f）

**Interfaces:**
- Produces: `BreakKernelWeaponDesc.max_distance` 和上述 `break_kernel_weapon_max_distance`。
- Consumes: `equipped_slot`、`weapon_error`、`CombatFixture`、`FakeHitProvider`。

- [ ] **Step 1: 隔离树基线**

```bash
cd /home/timeshift/opensource/break/.worktrees/combat-server-range
cmake -S engine -B build-combat-server-range \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_FUZZ_SMOKE=ON
cmake --build build-combat-server-range -j2 --target \
  test_break_kernel_weapons test_break_kernel_combat test_break_combat_session \
  test_core_app_combat test_public_api_cpp20
./build-combat-server-range/test_break_kernel_weapons
./build-combat-server-range/test_break_kernel_combat
./build-combat-server-range/test_break_combat_session
./build-combat-server-range/test_core_app_combat
ctest --test-dir build-combat-server-range -N | tail -1
```

预期 31、11、57、34 和 CTest 732。

- [ ] **Step 2: 写描述符/查询与 kernel combat RED**

新增 `weapon_max_distance_definition_query_and_failures_are_atomic`：

- 用合法描述符分别设 0、5，注册并装备后查询精确值；`NULL`、空输出、未装备/失效 actor 返回既有错误且输出 sentinel 不变。
- 对 negative、NaN、+Inf 各复制合法描述符，`break_kernel_weapon_define` 必须 INVALID；已注册 weapon 1 的描述和后续查询不变。
- 扩展 `ThreadProbe.errors[7]` 为 8，新增 `f32 max_distance` sentinel，第 8 个 off-owner 调用为 `break_kernel_weapon_max_distance`；循环检查 8 个 REJECTED 和输出不变。

新增 `fire_clamps_only_to_authoritative_weapon_range`：给 `FakeHitProvider` 末尾增加 `f32 last_max_distance`，`fake_raycast` 记录实际参数。三个独立 fixture 分别覆盖：

```c
/* configured, request, expected */
{5.0f, 100.0f, 5.0f},
{5.0f,   2.0f, 2.0f},
{0.0f, 100.0f, 100.0f}
```

每次 `equip_fixture_shooter` 后在测试内部设置 `fixture.kernel->weapons[1].max_distance=configured`，调用 `break_kernel_combat_fire`，断言 provider 收到 expected、fire sequence=1、magazine=31、现有 hit/damage 结果不变。

C++20 添加精确函数指针：

```cpp
using BreakKernelWeaponMaxDistanceFn = BreakKernelError (*)(
    const BreakKernel *, Entity, f32 *);
static_assert(std::is_same_v<decltype(&break_kernel_weapon_max_distance),
                             BreakKernelWeaponMaxDistanceFn>);
```

先构建三个 C/C++ 测试，确认缺字段/隐式声明和 C++ 未声明 RED；不得添加 stub。

- [ ] **Step 3: 最小实现**

在公开描述符 `has_recoil_max` 后添加字段并声明查询。`break_kernel_weapon_define` 在注册写入前加入：

```c
if (!isfinite(desc->max_distance) || desc->max_distance < 0.0f) {
    return BREAK_KERNEL_INVALID;
}
```

查询复用 `equipped_slot`，与 ammo 一样检查 kernel/out/owner，成功后：

```c
*out_max_distance = kernel->weapons[kernel->actors[slot].weapon_id].max_distance;
return BREAK_KERNEL_OK;
```

在 `break_kernel_combat_fire` 成功取得 `shot.fire`、调用 provider 前直接使用内部注册描述符，避免新增可得失败的 getter 调用：

```c
f32 configured = kernel->weapons[shot.fire.weapon_id].max_distance;
if (configured > 0.0f && max_distance > configured) max_distance = configured;
```

不得改变 weapon_fire、damage 或 provider 错误处理。

为保持每个中间提交可构建，在 Compatibility only 列出的七处既有位置聚合末尾显式追加 `0.0f`：Session 测试 4 处、kernel projectile 测试 1 处、core_app 生产/测试各 1 处。不得调整其它字段、关闭 `missing-field-initializers` 警告或在此任务提前把 core_app 改成 2000。

- [ ] **Step 4: GREEN、变异与提交**

构建运行 weapons/combat/C++20，预期 **32/32、12/12**。临时禁用 combat 封顶，新 combat 测试的大值用例必须 RED；临时去掉描述符 finite/nonnegative 校验，新 weapons 测试必须 RED。精确恢复后重跑 32/12，并重新编译运行既有 Session **57/57**、kernel projectile 和 core_app combat **34/34**，不得沿用新增字段前的旧二进制。

```bash
git add engine/src/kernel/break_kernel.h engine/src/kernel/break_kernel_weapons.c \
  engine/src/kernel/break_kernel_combat.c engine/tests/test_break_kernel_weapons.c \
  engine/tests/test_break_kernel_combat.c engine/tests/test_public_api_cpp20.cpp \
  engine/tests/test_break_combat_session.c engine/tests/test_break_kernel_projectile.c \
  engine/tests/test_core_app_combat.c engine/apps/core_app/core_app_combat.c
git commit -m "feat: configure authoritative weapon range"
```

### Task 2: Session 两条路径与 core_app 2000 配置

**Files:**
- Modify: `engine/src/network/break_combat_session.c:496-607`
- Modify: `engine/apps/core_app/core_app_combat.c:538-556`
- Test: `engine/tests/test_break_combat_session.c`
- Test: `engine/tests/test_core_app_combat.c`

**Interfaces:**
- Consumes: Task 1 查询和 `BreakKernelWeaponDesc.max_distance`。
- Preserves: `resolve_server_aim`、`BreakCombatProjectileConfig`、`deliver_ray`、`fixture_init_configured`。

- [ ] **Step 1: 扩展测试夹具并写 Session RED**

给 `fixture_init_configured` 最后增加 `f32 authoritative_max_distance`，赋给局部 `weapon.max_distance`；现有 wrapper 全部传 0，保持旧行为。新增并注册：

```c
RUN_TEST(server_weapon_range_caps_hitscan_with_and_without_origin);
RUN_TEST(server_weapon_range_caps_projectile_aim_while_lifetime_stays_authoritative);
```

第一组对 register_origin=false/true 各建 fixture，权威值 5。无 origin 时请求 100→provider 5、请求 2→2；有 origin 时客户端 origin=`(100,0,0)`、direction=`(0,0,1)`、server_origin=`(0,0,0)`，请求 1000。除 ray 长度 5 外，必须断言 ray direction 等于 `normalize(claimed-server_origin)`，其中 claimed 使用 **收窄后的 5**：

```c
Vec3 claimed = vec3_add(request_origin, vec3_scale(unit, 5.0f));
Vec3 expected = vec3_normalize(vec3_sub(claimed, server_origin));
```

这样即使 kernel 仍封顶长度，跳过 Session 收窄也会因方向错误而 RED。两发后 ammo 依次 31/30，accepted=2。

第二组用 speed=10、lifetime=0.001、emit_replicas=true、register_origin=true、权威值 5；客户端 origin=`(100,0,0)`、direction z、max=1000，服务端 origin 0。Pump 后断言 BRPJ SPAWN initial direction 等于上述 capped claimed 方向，而不是 1000 对应方向。随后按既有到期用例 advance 0.5 秒，要求 `projectiles_expired=1`、RETIRE_EXPIRED、target health=100、无 DAMAGE，证明大 max 不延长寿命。

新增 `runtime_weapon_registers_authoritative_max_distance`：runtime bind 后调用 Task 1 查询 user/chaser，均必须为 **2000.0f**，而不是旧零默认。

先构建运行 Session/core_app combat，预期新计数 59/35，但上述新用例在旧行为上 RED。

- [ ] **Step 2: 实现 Session 入口和 server-origin 二次封顶**

在 shooter/level 校验通过后、路径分支前查询一次：

```c
f32 authoritative_max = 0.0f;
result = break_kernel_weapon_max_distance(session->kernel, slot->shooter,
                                          &authoritative_max);
if (result != BREAK_KERNEL_OK) {
    session->stats.rejected++;
    continue;
}
if (authoritative_max > 0.0f && request.max_distance > authoritative_max) {
    request.max_distance = authoritative_max;
}
```

该本地 request 随后进入既有 projectile/hitscan 分支。hitscan 在 `resolve_server_aim` 成功后、spread/provider 前增加：

```c
if (authoritative_max > 0.0f && max_distance > authoritative_max) {
    max_distance = authoritative_max;
}
```

不得修改 projectile speed/lifetime、事件结构或 wire。

- [ ] **Step 3: core_app 显式配置**

在 `core_app_combat.c` 的武器聚合初始化末尾、`has_recoil_max=false` 后添加 `2000.0f`，或零初始化后明确 `weapon.max_distance = 2000.0f`。保持旧字段顺序，不能误把 2000 填进 recoil/spread 字段。

- [ ] **Step 4: GREEN、组合回归与变异**

运行 Session **59/59**、core_app combat **35/35**、kernel weapons **32/32**、kernel combat **12/12**。再跑：

```bash
TMPDIR=/dev/shm ctest --test-dir build-combat-server-range \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_break_kernel_weapons|test_break_kernel_combat|test_break_combat_session|test_core_app_combat|test_core_app_network_combat_origin_tamper|test_core_app_network_combat_projectile_origin_tamper|test_core_app_network_remote_input_fire|test_core_app_network_remote_projectile_production)$'
```

预期 **8/8**。临时跳过 Session 分支前收窄，有-origin hitscan 方向和 projectile 方向必须 RED；临时让 core_app 字段为 0，新 core_app 测试 RED。恢复后全部重跑。

```bash
git add engine/src/network/break_combat_session.c \
  engine/apps/core_app/core_app_combat.c engine/tests/test_break_combat_session.c \
  engine/tests/test_core_app_combat.c
git commit -m "fix: enforce server weapon range"
```

### Task 3: 文档、审查与完整门禁

**Files:**
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`

**Interfaces:**
- Consumes: Tasks 1–2 实际 SHA、RED/GREEN、变异和计数。
- Produces: 第 74 个 delivered 行与收窄后的射程边界。

- [ ] **Step 1: 台账 RED/GREEN 与文档**

以 Task 1 实际 SHA 新增 `服务端武器射程上限` 行；先只改合同，预期缺交付行 **1 finding**，同步文档后两个台账半边 **74 rows、0 findings**。开放行保持 14。

文档明确 0 为旧兼容、core_app 2000、较小值不放大、较大值不拒绝、Session 与 kernel 两层、server-origin 方向测试、projectile 只保留 speed/lifetime 权威；不得写成逐武器 projectile 飞行距离已交付或完整 BRCF parity 完成。

- [ ] **Step 2: Sanitizer、完整构建与测试**

使用以下完整命令运行 sanitizer：

```bash
CC=clang CXX=clang++ cmake -S engine -B build-combat-server-range-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON
cmake --build build-combat-server-range-asan -j2 --target \
  test_break_kernel_weapons test_break_kernel_combat test_break_combat_session \
  test_core_app_combat test_public_api_cpp20
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ctest --test-dir build-combat-server-range-asan --output-on-failure --no-tests=error -j2 \
  -R '^(test_break_kernel_weapons|test_break_kernel_combat|test_break_combat_session|test_core_app_combat|test_public_api_cpp20)$'
CC=clang CXX=clang++ cmake -S engine -B build-combat-server-range-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=OFF \
  -DCORE_APP_ENABLE_NETWORK=OFF -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_TSAN=ON
cmake --build build-combat-server-range-tsan -j2 --target \
  test_break_kernel_weapons test_break_kernel_combat
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-combat-server-range-tsan \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_break_kernel_weapons|test_break_kernel_combat)$'
```

ASan focused **5/5**，无 address/leak/UB 诊断；TSan **2/2**，无 race。

默认树构建全部目标和以下 30 个显式 fuzz targets：

```bash
cmake --build build-combat-server-range -j2
cmake --build build-combat-server-range -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
TMPDIR=/dev/shm ctest --test-dir build-combat-server-range \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-combat-server-range \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-combat-server-range \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **732 = 728 PASS + 4 既有 SKIP + 0 FAIL**、fuzz **37/37**、七项合同 **7/7**。

- [ ] **Step 3: 独立审查与 clean 验证**

逐任务和 whole-branch 审查：旧聚合初始化字段位置、注册/查询原子性、非 owner、0 兼容、kernel 与 Session 两层是否互相掩盖测试、小值不放大、origin 方向、projectile lifetime、core_app 2000 和文档边界。Critical/Important 修复并复审。

最终代码 HEAD 做无 `.git` archive core_app 构建；clean Git checkout 使用短路径 `build-cr-clean`，构建目录为 checkout 内 `r`，避免既有 scenario 256/VFS 260 绝对路径上限。无 Git 树未注册合同不写 PASS：

```bash
head=$(git rev-parse HEAD)
archive=$PWD/build-combat-range-archive
archive_build=$PWD/build-combat-range-archive-build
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
checkout=$PWD/build-cr-clean
receipt="$checkout/r"
rm -rf "$checkout"
git clone --no-hardlinks --no-checkout \
  /home/timeshift/opensource/break/.worktrees/combat-server-range "$checkout"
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

- [ ] **Step 4: 提交、推送与远端收据**

最终文档提交后复跑七项合同，主工作树普通集成并核对完整 SHA，绝不强推。按实际 run/job/steps 记录 CI、Windows D3D12、Proton、Snowflake/QUIC；success 但测试 steps skipped 仍写 NOT RUN，取消/skip 分开。纯收据提交复验合同并普通推送，不循环等待其 CI。只清理本切片资源。

通用 BRCF 相机/muzzle、逐武器 projectile 飞行距离、共享 live World、跨 World 持久化、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
