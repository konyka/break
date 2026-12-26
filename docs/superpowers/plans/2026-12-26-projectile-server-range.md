# Projectile 服务端实际射程 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 用既有 BreakKernelWeaponDesc.max_distance 限制 projectile 的实际飞行段长和累计位移，边界内命中/阻挡优先，无命中到达边界时 EXPIRED。

**Architecture:** `break_kernel_projectile_fire` 从实际 shot.fire.weapon_id 复制注册射程到私有 slot。advance 在既有 deadline 后将本 tick raycast/candidate 收窄到剩余射程，成功 provider 后才提交位置/累计；不修改公共 launch/view、Session API 或 wire。

**Tech Stack:** C11、BreakKernel projectile/combat/weapons、BreakCombatSession、BRPJ/BRCE、core_app、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CTest、Clang sanitizers。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-26-projectile-server-range-design.md`。
- 工作树 `.worktrees/projectile-server-range`，分支 `projectile-server-range`。
- 私有 `ProjectileSlot` 只增加 `f32 max_distance`、`f32 distance_traveled`；发射时从实际 `shot.fire.weapon_id` 描述符复制，0 保留旧无限。
- 不修改 `BreakKernelProjectileLaunch`、`BreakKernelProjectileView`、公开函数签名、既有聚合、BRCF/BRCE/BRPJ、消息 ID 或 Snowflake。
- deadline 优先；实际 delta（含继承速度）归一化方向。raw length>=remaining 时收窄 raycast length 和 candidate，不只改方向。
- provider 失败/伤害失败不得提交位置或累计；边界内 IMPACT/BLOCKED 优先。无命中到边界记 expired、不记 advanced，slot/回调只完成一次。
- 未达边界才提交 candidate 并累计实际使用段长；damage drop、speed/lifetime、capacity/reentry 和确定性顺序不变。
- 基线 kernel projectile **33**、Session **59**；预计 **36**、**60**。新增 CTest **0**，总数 **732**；台账 **74→75 delivered、14 open、32 kept**。
- 严格 TDD，变异精确恢复；QNX、`#326`、共享 live World 和完整 parity 不在本切片。

---

### Task 1: 私有射程状态与 advance 段长事务

**Files:**
- Modify: `engine/src/kernel/break_kernel_projectile.c:8-20,149-187,222-320`
- Test: `engine/tests/test_break_kernel_projectile.c`

**Interfaces:**
- Consumes: `BreakKernelWeaponDesc.max_distance`、`ProjectileProvider`、`valid_launch`、`advance_fixture`。
- Produces: 私有 `ProjectileSlot.max_distance/distance_traveled`，无公共 API。

- [ ] **Step 1: 基线与距离敏感 provider**

```bash
cd /home/timeshift/opensource/break/.worktrees/projectile-server-range
cmake -S engine -B build-projectile-server-range \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_FUZZ_SMOKE=ON
cmake --build build-projectile-server-range -j2 --target \
  test_break_kernel_projectile test_break_combat_session test_core_app_combat
./build-projectile-server-range/test_break_kernel_projectile
./build-projectile-server-range/test_break_combat_session
./build-projectile-server-range/test_core_app_combat
ctest --test-dir build-projectile-server-range -N | tail -1
```

预期 33、59、35、CTest 732。修改 `projectile_raycast`：FAKE_HIT 或 FAKE_BLOCK 只有在 `provider->hit.distance <= max_distance` 时才返回对应 hit/block，否则保持 MISS；FAKE_FAIL 不变。先运行既有 33 项，确保夹具修正没有制造无关失败。

- [ ] **Step 2: 写三组 kernel RED**

新增并注册：

```c
RUN_TEST(weapon_range_clamps_large_steps_and_accumulates_across_ticks);
RUN_TEST(weapon_range_preserves_boundary_hit_and_block_priority);
RUN_TEST(zero_weapon_range_preserves_legacy_and_inherited_velocity_is_capped);
```

第一组：

- max=5、speed=10、dt=1、MISS：旧 raw length=10，新 provider `last_distance=5`；结果 expired=1、advanced=0、completion=EXPIRED、active=0、health=100。
- 独立 fixture max=2.5、speed=1、三次 dt=1：前两次 advanced 且 position 1/2；第三次 provider 只看到 0.5，expired=1、advanced=0，证明不是每 tick 重置累计。

第二组均 max=5、raw step=10：

- HIT distance=5、point 在边界：IMPACT、health=93、provider length=5。
- HIT distance>5：EXPIRED、无伤害，不得让 fake 越界命中。
- BLOCK distance=5：BLOCKED，不是 EXPIRED。

第三组 speed=1、inherited z=1、dt=1：max=0 时 provider length=2、advanced=1、view z=2、无 completion；max=1.5 时 provider length=1.5、EXPIRED、无伤害，证明继承速度不绕过。

先运行，旧实现应因 provider length/完成结果不符而 RED。

- [ ] **Step 3: 最小生产实现**

在私有 slot 添加两个字段，发射取得 weapon 后设置：

```c
available->max_distance = weapon->max_distance;
available->distance_traveled = 0.0f;
```

在 advance 计算 raw direction/length 后、provider 前计算：

```c
bool reaches_range = false;
if (slot->max_distance > 0.0f) {
    f32 remaining = slot->max_distance - slot->distance_traveled;
    if (!isfinite(remaining)) {
        projectile_tick_error(&result, BREAK_KERNEL_INVALID);
        continue;
    }
    if (remaining <= 0.0f) {
        memset(slot, 0, sizeof(*slot));
        result.expired++;
        if (completion) completion(completion_user, projectile_id,
                                   BREAK_KERNEL_PROJECTILE_EXPIRED, NULL);
        continue;
    }
    if (length >= remaining) {
        reaches_range = true;
        length = remaining;
        delta = vec3(direction.e[0] * length, direction.e[1] * length,
                     direction.e[2] * length);
        candidate = vec3(slot->view.position.e[0] + delta.e[0],
                         slot->view.position.e[1] + delta.e[1],
                         slot->view.position.e[2] + delta.e[2]);
    }
}
```

保留现有 provider、hit、blocked 和错误分支。仅在 MISS 后、原 `slot->view.position=candidate` 处提交：

```c
slot->view.position = candidate;
if (slot->max_distance > 0.0f) slot->distance_traveled += length;
if (reaches_range) {
    memset(slot, 0, sizeof(*slot));
    result.expired++;
    if (completion) completion(completion_user, projectile_id,
                               BREAK_KERNEL_PROJECTILE_EXPIRED, NULL);
    continue;
}
result.advanced++;
```

不得在 provider 前修改 slot，不得在射程到期路径再执行 `result.advanced++`。

- [ ] **Step 4: GREEN、变异与提交**

运行 kernel projectile **36/36**、Session **59/59**、core_app combat **35/35**。分别临时验证：不收窄 length/candidate、每 tick 将 distance_traveled 清零、在 raycast 前先 expire；对应大段/累计/边界命中测试必须 RED。精确恢复后重跑 36 和既有回归。

```bash
git add engine/src/kernel/break_kernel_projectile.c \
  engine/tests/test_break_kernel_projectile.c
git commit -m "feat: enforce projectile weapon range"
```

### Task 2: 真实 Session 射程到期对照

**Files:**
- Test: `engine/tests/test_break_combat_session.c`
- No production files.

**Interfaces:**
- Consumes: Task 1 居中实现、`fixture_init_configured` 的 authoritative_max_distance、`projectile_scene_raycast`。

- [ ] **Step 1: 写 Session RED**

给测试 `Fixture` 增加 `bool range_sensitive_hit`，只在 `projectile_scene_raycast` 中当该标志为 true 且 `max_distance < 5.0f` 时返回 MISS；默认 false，旧用例不变。

新增并注册 `server_weapon_range_limits_projectile_flight_before_lifetime`：

- `fixture_init_configured` 使用 speed=10、lifetime=100、emit_replicas=true、authoritative_max=0.05。
- 设置 `range_sensitive_hit=true`，客户端 max_distance=1000，正常 open/pump SPAWN。
- advance dt=0.5，raw length=5 远大于 0.05，但 deadline 很远。
- 断言 provider 实际看到 0.05、`projectiles_expired=1`、RETIRE_EXPIRED、target health=100、仅 SHOT，无 DAMAGE；active 不残留。

先运行，旧实现会以未收窄段长命中/不按要求到期而 RED。

- [ ] **Step 2: GREEN 与组合回归**

Task 1 生产实现已提供行为，本任务不得为了测试再改 Session。运行 Session **60/60**、kernel projectile **36/36**、core_app combat **35/35**，并执行：

```bash
TMPDIR=/dev/shm ctest --test-dir build-projectile-server-range \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_break_kernel_projectile|test_break_combat_session|test_core_app_combat|test_core_app_network_combat_projectile_origin_tamper|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_input_fire)$'
```

预期 **7/7**。临时禁用 Task 1 段长收窄，新 Session 用例必须 RED；精确恢复后 60 和 7/7。

```bash
git add engine/tests/test_break_combat_session.c
git commit -m "test: cover projectile range through real session"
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
- Consumes: Tasks 1–2 实际 SHA、RED/GREEN、变异与计数。
- Produces: 第 75 个 delivered 行和 projectile 实际射程边界。

- [ ] **Step 1: 台账 RED/GREEN 与文档**

以 Task 1 实际 SHA 新增 `Projectile 服务端实际射程` 行；先只改合同，预期缺交付行 **1 finding**，同步文档后两个台账半边 **75 rows、0 findings**，开放行 14 不变。

文档明确无公共 API/wire、私有累计、provider 前不修改 slot、deadline/命中/阻挡/到期顺序、0 兼容、继承速度、Session 长 lifetime 对照；不得写成新增弹道模型或完整 BRCF parity。

- [ ] **Step 2: Sanitizer、完整构建与测试**

```bash
CC=clang CXX=clang++ cmake -S engine -B build-projectile-server-range-asan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake-pin \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON
cmake --build build-projectile-server-range-asan -j2 --target \
  test_break_kernel_projectile test_break_combat_session test_core_app_combat
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 TMPDIR=/dev/shm \
  ctest --test-dir build-projectile-server-range-asan --output-on-failure --no-tests=error -j2 \
  -R '^(test_break_kernel_projectile|test_break_combat_session|test_core_app_combat)$'
CC=clang CXX=clang++ cmake -S engine -B build-projectile-server-range-tsan \
  -DCMAKE_BUILD_TYPE=Debug -DBREAK_ENABLE_SNOWFLAKE=OFF \
  -DCORE_APP_ENABLE_NETWORK=OFF -DENGINE_RHI_BACKEND=opengl -DENGINE_USE_TSAN=ON
cmake --build build-projectile-server-range-tsan -j2 --target test_break_kernel_projectile
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-projectile-server-range-tsan \
  --output-on-failure --no-tests=error -R '^test_break_kernel_projectile$'
```

ASan **3/3**、TSan **1/1**，无诊断。默认树构建全部目标和 30 个显式 fuzz targets，再运行完整 CTest、独立 fuzz 和七项合同：

```bash
cmake --build build-projectile-server-range -j2
cmake --build build-projectile-server-range -j2 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak fuzz_asset_gltf \
  fuzz_mycompose_tree fuzz_mycompose_intent fuzz_core_app_checkpoint \
  fuzz_core_app_scenario fuzz_core_app_network fuzz_core_app_identity_shared \
  fuzz_world_delta_wire fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster \
  fuzz_break_xml fuzz_update_manifest fuzz_http_head fuzz_editor_remote
TMPDIR=/dev/shm ctest --test-dir build-projectile-server-range \
  --output-on-failure --no-tests=error -j2
TMPDIR=/dev/shm ctest --test-dir build-projectile-server-range \
  --output-on-failure --no-tests=error -j2 -L fuzz
TMPDIR=/dev/shm ctest --test-dir build-projectile-server-range \
  --output-on-failure --no-tests=error -j2 \
  -R '^(test_status_ledger|test_source_encoding|test_repo_naming_contract|test_core_app_naming_contract|test_core_app_contract_compat|test_ci_execution_semantics|test_core_app_ctest_config_contract)$'
```

预期 **732 = 728 PASS + 4 既有 SKIP + 0 FAIL**、fuzz **37/37**、七项 **7/7**。

- [ ] **Step 3: 独立审查与 clean 验证**

逐任务和 whole-branch 审查：实际武器来源、0 兼容、raw/remaining 浮点边界、provider/伤害失败原子性、累计与候选提交、命中/阻挡/到期计数、继承速度、Session 长 lifetime 对照、文档边界。Critical/Important 修复并复审。

最终代码 HEAD 做无 `.git` archive core_app 构建；clean Git checkout 使用 `build-pr-clean`、构建目录 checkout 内 `r`，避免既有 256/260 绝对路径上限。两树均 Snowflake/core_app network ON/OpenGL，clean 构建 core_app 后运行 compat/config **2/2**；archive 未注册合同不写 PASS：

```bash
head=$(git rev-parse HEAD)
archive=$PWD/build-projectile-range-archive
archive_build=$PWD/build-projectile-range-archive-build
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
checkout=$PWD/build-pr-clean
receipt="$checkout/r"
rm -rf "$checkout"
git clone --no-hardlinks --no-checkout \
  /home/timeshift/opensource/break/.worktrees/projectile-server-range "$checkout"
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

最终文档提交后复跑七项合同，主工作树普通集成并核对完整 SHA，绝不强推。按实际 run/job/steps 记录 CI、Windows、Proton、Snowflake/QUIC，success 但测试 steps skipped 仍为 NOT RUN。纯收据提交复验合同并普通推送，不循环等待其 CI。只清理本切片资源。

通用弹道模型、共享 live World、跨 World 持久化、QNX、`#326` 和完整 CryENGINE parity 保持开放，长期 goal 不 complete。
