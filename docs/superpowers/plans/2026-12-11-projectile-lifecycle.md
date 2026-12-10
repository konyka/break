# BRPJ 真实换代与重连生命周期 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在真实 core_app TLS/AUTH-v2 弹丸回路中验证 receiver 的显式换代、重连时的新 manager/receiver 和跨重连统计，不混入旧代或旧连接状态。

**Architecture:** 新增一条专用 CTest 和 scenario；公共 snapshot 处理在覆盖 level 前调用既有 receiver rebaseline。重连通过真实 socket 关闭/重开和实际销毁/新建对象完成，统计 base 只在断开时累计一次。core_app 生产协议和原普通/drop 场景不变。

**Tech Stack:** C11、现有 `test_core_app_net_client`、BreakProjectileSession、BreakSessionManager、Snowflake TLS/AUTH-v2、CMake/CTest、Clang ASan+UBSan/LSan、适用 GCC TSan；无新依赖。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-11-projectile-lifecycle-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 从 `8e46db1165c85f7505e0124ccbf1513258e4268b` 继续；规格提交为 `5ef65032d67e5ce88681f6004f5188caef50c5d9`。
- 保留外部管理 `.worktrees/cryengine-projectile-remote` detached HEAD 和另一个 worktree；不 reset/rebase 已推送历史，不强推、不合入 master。
- Snowflake 固定 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改或复制源码。
- 原普通/drop 的 16/21 战斗计数、BRCE/BRPJ 字节、伤害、死亡、重复请求和离线断言不变。
- 新场景在已完成后换级，不声称在飞取消、跨连接旧包重放、完整生产客户端、远端实体或远端 Launch。
- 一个对象仍只允许一次认证 open；重连必须销毁旧 manager/receiver 并使用新 welcome 的实际 session id。
- 先取得真实新代 STALE/生命周期 RED，再实现修复。变异实际 RED 后精确恢复并重跑。
- 文档只记录实际结果；动态 Cry、跨机、真实 GPU、实体平台和全进程 Lua/core_app TSan 保持未完成。

---

### Task 1: 专用生命周期场景、真实计数与 RED

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c`（现有 CombatClient、projectile 场景和 CLI）
- Modify: `engine/tests/test_core_app_network.cmake`（MODE 映射与精确断言）
- Modify: `engine/CMakeLists.txt`（新增 CTest）
- Create: `engine/tests/data/core_app_projectile_lifecycle.scenario`
- Modify: `.github/workflows/ci.yml`（Snowflake macOS 选择式）
- Modify: `engine/tests/test_ci_execution_semantics.cmake:373-406`

**Interfaces:**
- Consumes: 现有 receiver、manager、raw socket 和 core_app projectile 回路。
- Produces: `test_core_app_network_combat_projectile_lifecycle`、客户端 `combat-projectile-lifecycle` 模式和真实换代/重连验收。

- [x] **Step 1: 加入跨重连统计与真实生命周期计数**

给 `CombatClient` 追加：

```c
    u64 replica_spawned_base;
    u64 replica_retired_base;
    u64 replica_rebaselines;
    u64 replica_initializations;
```

把 `projectile_replicas_done` 和 `combat_wait_shot` 中的当前 spawned 值比较改为 `replica_spawned_base + stats.spawned`；完成条件为：

```c
    u64 total_spawned = client->replica_spawned_base + stats.spawned;
    u64 total_retired = client->replica_retired_base + stats.retired;
    return total_spawned == shots && total_retired == shots &&
           stats.stale == 0u && stats.rejected == 0u && stats.overloaded == 0u &&
           active == 0u;
```

`combat_wait_shot` 仍额外要求 `client->has_last_spawn`，不能只凭累计数把旧 SPAWN 当成当前请求。`projectile_report_stats` 输出时也把 spawned/retired 分别加上 base；普通/drop 的 base 恒为零。

初始化 base 为零；普通换关卡不得修改 base。只有实际断开旧 receiver 时才累计一次。初始化计数只在完整成功 open 后递增，rebaseline 计数只在真实换代成功后递增。

仅 `lifecycle=true` 时在现有报告末尾追加：

```text
projectile_rebaselines=<u64> projectile_initializations=<u64>
```

这两个值来自实际状态计数，不能用常量伪造。已有 receiver stats/active 字段保持真实查询；`lifecycle=false` 的普通/drop 报告格式和值逐字不变。

- [x] **Step 2: 加入专用 scenario、client mode 和 CTest**

创建精确场景：

```text
core-app-scenario 1
seed 12648430
fixed-dt-ns 16666667
1 level
1 key w 1
500 level
1500 quit
```

给 `scenario_combat_projectile_mode` 增加 `bool lifecycle` 参数，原普通/drop wrapper 传 false。新增：

```c
static void scenario_combat_projectile_lifecycle(void) {
    scenario_combat_projectile_mode(7u, 15u, "combat-projectile-lifecycle", true);
}
```

在客户端 CLI 的布尔识别、usage 和 dispatch 中注册 `combat-projectile-lifecycle`，不改变现有模式字符串。既有模式传 false 时不得改变行为。

在 CMake 新增 `test_core_app_network_combat_projectile_lifecycle`，使用 `MODE=combat_projectile_lifecycle`、真实 core_app projectile 参数、上述 scenario、TLS fixture 和既有 `test_core_app_net_client`。标签沿用 `network;snowflake;core_app;combat`，不新增生产 CLI 选项。

driver 注册 `combat_projectile_lifecycle`，映射到上述 client mode 和 projectile 服务端参数，并使用专用 scenario。原普通/drop 分支不改期望。

- [x] **Step 3: 先让 CI 注册合同 RED，再补选择式**

在 `test_ci_execution_semantics.cmake` 对 Snowflake 真实 socket step 增加 `test_core_app_network_combat_projectile_lifecycle` 的存在检查，并把注册/执行总数从 31 改为 32。先运行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_ci_execution_semantics$'
```

Expected: 因 workflow 尚无新生命周期测试而 RED。随后把新 CTest 名加入 `.github/workflows/ci.yml` 的既有 Snowflake 正则，并把两个 31 计数改为 32，再重跑 GREEN。CI 配置只证明注册覆盖，不写远端通过。

- [x] **Step 4: 写入真实 driver 的新生命周期断言**

新 MODE 分支要求客户端实际报告：

```text
accepted=18 duplicates=1 damage_events=17 death_events=1 health=86 dead=0
delayed_hits=17 quiet_frames=1 protocol_errors=0
projectile_spawned=18 projectile_retired=18 projectile_stale=0
projectile_rejected=0 projectile_overloaded=0 projectile_active=0
projectile_rebaselines=1 projectile_initializations=2
```

服务端实际 `network_combat_stats` 必须包含：

```text
accepted=18 rejected=0 duplicates=1 events_sent=36 send_failed=0
aspect_errors=0 bind_errors=0 tick_errors=0
projectiles_launched=18 projectile_impacts=18 projectile_blocked=0
projectile_expired=0 projectile_errors=0
projectile_events_sent=36 projectile_send_failed=0
```

保留双进程退出、TLS/AUTH-v2 和离线 non-network trace 比较。新 MODE 分支还必须断言 `peer_welcome_count == 2`、`server_auth_count == 2`，并沿用公共的不同非零 session 校验；不得强制重用 id。原普通/drop 仍只应有一个 welcome。

- [x] **Step 5: 取得真实换代 RED**

此时尚未修改 snapshot 的 receiver rebaseline。构建并运行：

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_net_client test_break_projectile_session
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_combat_projectile_lifecycle$'
```

Expected: 新场景完成原弹丸序列并到达 level=2；由于没有 receiver rebaseline，新代 SPAWN 在实际 store 中返回 STALE，客户端 protocol_errors 非零或生命周期完成条件失败，CTest 行为 RED。若 scenario 的换级 tick 早于首序列完成，使用真实 trace 调整 tick 到已完成且无 active 的位置，并明确这不是在飞取消测试；不得删除新代断言。

若失败只是未知 CLI/构建问题，先修正测试注册，再取得上述行为 RED。此 RED 不在单独提交中冒充完成。

---

### Task 2: 快照 rebaseline、真实重连与 GREEN

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: `engine/tests/test_core_app_network.cmake`（只修正已证明的驱动问题）
- Modify: `engine/CMakeLists.txt` 和 `.github/workflows/ci.yml`（只在 Task 1 注册确需修正时）
- Modify: `engine/tests/test_ci_execution_semantics.cmake`（同样限注册修正）

**Interfaces:**
- Consumes: Task 1 的真实新代 STALE RED。
- Produces: 公共 snapshot rebaseline 和真实重连生命周期；不改 core_app 生产协议。

- [x] **Step 1: 在覆盖新 snapshot 前执行真实 rebaseline**

在 `combat_process` 的 snapshot decode/shape 成功后、写入 `client->snapshot=next` 前加入：

```c
    if (client->expect_replicas && client->replica_session &&
        next.level_generation != client->snapshot.level_generation) {
        if (!break_projectile_session_rebaseline(
                client->replica_session, next.level_generation)) {
            client->protocol_errors++;
            return;
        }
        client->replica_rebaselines++;
        client->has_last_spawn = false;
        client->has_last_request = false;
    }
```

不重置 `last_event_id`、战斗累计或统计 base。同 level 不调用。失败不得把 next 写成当前有效 snapshot。

新增 `combat_wait_level(client,target_level)`，用真实 `client_recv`/`combat_process` 等待目标 level，设置有限 deadline；超时、断线或 protocol_errors 返回 false，不用 sleep 或固定次数猜测：

```c
static bool combat_wait_level(CombatClient *client, u64 target_level) {
    u64 deadline = now_ms() + 30000u;
    while ((!client->has_snapshot || client->snapshot.level_generation != target_level) &&
           client->protocol_errors == 0u && now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) return false;
        if (got == 1) combat_process(client, &env);
    }
    return client->has_snapshot && client->snapshot.level_generation == target_level &&
           client->protocol_errors == 0u;
}
```

保留 `SHOT.transaction == last_spawn_projectile_id` 及 RETIRE 前置 transaction 检查。生产 `BRCE.transaction` 来自 `shot.fire.sequence`，与新 kernel 的 projectile id 同步从 1 开始；它不是 `BreakCombatFireRequest.sequence`。后者只用于请求去重，不得为了换代把两种序号错误地改成相等。

- [x] **Step 2: 实现断开时统计累计和对象销毁**

新增：

```c
static bool projectile_receiver_disconnect(CombatClient *client) {
    if (!client->replica_session) return true;
    BreakProjectileSessionStats stats;
    break_projectile_session_stats(client->replica_session, &stats);
    client->replica_spawned_base += stats.spawned;
    client->replica_retired_base += stats.retired;
    client->has_last_spawn = false;
    client->has_last_request = false;
    return projectile_receiver_destroy(client);
}
```

只在实际重连断开时调用一次；最终清理仍使用既有 destroy，不再重复累计。调用前用当前真实完成条件确认 active=0。raw socket close 后，manager 仍先于 receiver 销毁；destroy 结果通过 `check` 影响测试退出。

`projectile_receiver_init` 在新 welcome 后使用新实际 session id 和当前 snapshot level 创建新 manager/receiver。只有 attach、bind、AUTHENTICATED 和一次性 open 全部成功后才设置 `expect_replicas=true` 并递增 `replica_initializations`；清 request/spawn 有效标志，但不重置 `last_event_id` 或统计 base。初次初始化也由同一真实成功路径计数，最终应为 2。

- [x] **Step 3: 加入真实换代和重连阶段**

在原 projectile 序列完成后、lifecycle=true 时：

1. 等 level=2，确认 `replica_rebaselines=1` 且 active=0。
2. 发送下一个全局唯一 request sequence，等待新代第一发完成；验证 `last_spawn_projectile_id=1`、健康 100→93、无新增死亡，累计 spawn/retire=17/17。
3. 保存旧 session id，关闭 raw socket，调用一次 `projectile_receiver_disconnect`。将 `has_snapshot=false`、`health_valid=false`，避免旧快照/旧健康让等待提前成功；随后真实 `client_open`/`client_auth`，用 `combat_expect` 收到新连接的初始快照和当前健康，再 `check_welcome`。
4. 确认新 session id 非零且不同于旧 id，用它初始化新 receiver；确认新 store active=0 且 `replica_initializations=2`。不得把旧 `has_snapshot` 或活跃镜像带入新对象。
5. 再发送下一个唯一 sequence，验证健康 93→86、无新增死亡，累计 spawn/retire=18/18，active=0。

生命周期使用 `lethal_sequence + 2u` 作为原 post-death 后的下一个全局唯一请求 sequence，重连后再递增。新代 `BRCE.transaction`/projectile id 则从 1 开始，与请求去重 sequence 无关。hitscan 和原普通/drop 不进入这些额外阶段。

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_net_client test_break_projectile_session
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_combat_projectile_lifecycle$'
```

Expected: 新回路 GREEN，实际报告和 server stats 满足 Task 1 的精确断言。若 timing/驱动暴露问题，先定位再修，不删除换代或重连断言。

- [x] **Step 4: 两项真实生命周期变异与原回路回归**

分别临时：

1. 跳过 snapshot 中的 receiver rebaseline：新代事件必须 STALE/失败，CTest RED。
2. 重连时复用旧 receiver/manager、跳过销毁并沿用旧 key：一次性 open/连接绑定必须使 CTest RED，不能产生泄漏。

每项精确恢复后重跑 GREEN。然后运行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_core_app_network_combat_projectile_lifecycle|test_core_app_combat|test_core_app_net_transport|test_break_combat_session|test_break_projectile_session|test_break_projectile_replica|test_public_api_cpp20|test_ci_execution_semantics)$'
```

Expected: 11/11 PASS；原普通/drop/hitscan 不回归，CI 注册合同为 32 项配置证据。

- [x] **Step 5: 自审并提交**

确认换关卡在覆盖 snapshot 前 rebaseline、event 高水位不重置、统计 base 只累计一次、重连使用新 welcome id 和新对象，且报告不是硬编码。检查 `git diff --check`，不得留下临时变异或日志到 git。

```bash
git add engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_network.cmake engine/CMakeLists.txt \
  engine/tests/data/core_app_projectile_lifecycle.scenario \
  engine/tests/test_ci_execution_semantics.cmake .github/workflows/ci.yml
git commit -m "test(core_app): cover projectile receiver lifecycle"
```

Tasks 1–2 共用这个 TDD 闭环，不创建已知 RED 的中间提交。

---

### Task 3: 文档、独立评审、完整门禁与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-11-projectile-lifecycle-design.md`
- Modify: `docs/superpowers/plans/2026-12-11-projectile-lifecycle.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Produces: `CRY-NETWORK-PROJECTILE-LIFECYCLE-001` 的真实换代/重连 loopback 证据；不升级为完整生产客户端。

**Implementation/review note（2026-12-11，非最终门禁收据）：**
- 计划提交 `44de7936`；Tasks 1–2 的实现提交为 `949f408f3870cfefa07ecad950f3bb9a846e5077` 和 `07057c8ae93d0c2247280784d46aaa2db5b50567`。实际顺序为 raw socket close → 单次 base 累计并清 request/spawn 有效性 → manager/receiver 销毁；重连要求 fresh snapshot/health 和不同非零 welcome session。成功报告使用 base+current，统计失败诊断不再包装。
- implementer 最初观察到真实新代 STALE RED，但原始 STALE 行未保留。parent 后来在 `build-baseline/projectile-lifecycle-tdd/` 保存 CI selection、no-rebaseline、retained-old-receiver 的受控 RED 及精确恢复 GREEN 原始日志；它们是本地构建产物，不是提交内测试。
- 真实 Linux loopback 为 accepted=18、duplicates=1、damage/death=17/1、health=86、dead=0、delayed/quiet=17/1、spawned/retired=18/18、active/stale/rejected/overloaded/protocol_errors=0、rebaselines/initializations=1/2；服务端 accepted/launched/impacted=18/18/18、BRCE/BRPJ sent=36/36，指定失败计数均为 0，并有两个不同非零 welcome session。
- 任务阶段 focused 证据为 implementer 报告的计划精确 regex **11/11 PASS**、parent 生命周期 **1/1 PASS** 与受控恢复；最终 parent focused 为 **13/13 PASS（24.00 秒）**。规格评审和质量评审在 Minor 修正后分别为 **SPEC PASS**、**QUALITY PASS**。
- macOS Snowflake workflow 选择式配置为 **32** 项，仅证明注册覆盖，远端 macOS 未运行。Task 3 Step 1 的 whole-branch 独立评审为 **WHOLE-BRANCH PASS**，无 Critical/Important；唯一 Minor 已修正为“新 store 自身 event 高水位为 0，客户端全局高水位保留”。Steps 2–5 已按下方实测与远端收据完成，Step 6 执行最终状态事务。验证提交 `7193ac3d60c4010b819ccca791da3de99ce40f65` 的最终 HEAD **3/3** 合同通过并已 fast-forward；最终状态提交不自引用自身 SHA，须对该提交重跑同一合同后再 fast-forward，最终 SHA 由最终远端输出和交付回复记录。

- [x] **Step 1: 同步事实并做 whole-branch 独立评审**

记录真实 snapshot rebaseline、event 高水位、一次性 open、重连新对象、统计 base、两个 welcome、实际报告与服务端计数、CI 32 项配置覆盖。明确在飞取消、跨连接反重放、完整生产客户端、远端实体和 Launch 仍未覆盖。

调用 `superpowers:requesting-code-review`，评审 `8e46db1165c85f7505e0124ccbf1513258e4268b..HEAD` 的完整实际差异。Critical/Important 必须先 RED 再修复并 scoped 复审；Minor 记录并由终审分诊，不静默丢弃。

- [x] **Step 2: focused、全部 fuzz、no-tests 与 sanitizer**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_core_app_network_combat_projectile_lifecycle|test_core_app_combat|test_core_app_net_transport|test_break_combat_session|test_break_projectile_session|test_break_projectile_replica|test_break_net_registry|test_break_combat_wire|test_public_api_cpp20|test_ci_execution_semantics)$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  core_app test_core_app_net_client test_break_projectile_session \
  test_break_combat_session test_break_net_registry test_break_projectile_replica \
  test_public_api_cpp20 fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_combat_projectile_lifecycle|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_break_projectile_session|test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20|fuzz_projectile_replica_smoke)$'
cmake --build build-combat-tsan --parallel 3 --target \
  test_break_projectile_session test_break_combat_session test_break_projectile_replica
./build-combat-tsan/test_break_projectile_session
./build-combat-tsan/test_break_combat_session
./build-combat-tsan/test_break_projectile_replica
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
```

记录实际选择数量、时间和诊断。若既有树缺 target，先普通 `cmake -S engine -B <tree>`，不新增私有脚本。ASan 不外推为实体平台，直接 TSan 不外推为全进程 Lua/core_app。

实际结果（2026-12-11）：focused **13/13 PASS（24.00 秒）**，全部 fuzz **36/36 PASS（6.61 秒）**；ASan+UBSan/LSan **9/9 PASS（23.78 秒）**，含新真实回路且无 sanitizer/leak 诊断；TSan 直接 receiver **10/10**、Session **35/35**、replica **10/10**，无 TSan 诊断。no-tests `core_app` 构建通过。上述日志分别在本机 `build-baseline/projectile-lifecycle-final/`、`build-combat-asan/projectile-lifecycle-final/` 和 `build-combat-tsan/projectile-lifecycle-final/`；不把直接 TSan 外推为全进程结果。

- [x] **Step 3: 完整构建、全量与仓库合同**

```bash
cmake --build build-baseline --parallel 3
cmake --build build-baseline --parallel 3 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak \
  fuzz_asset_gltf fuzz_mycompose_tree fuzz_mycompose_intent \
  fuzz_core_app_checkpoint fuzz_core_app_scenario fuzz_core_app_network \
  fuzz_core_app_identity_shared fuzz_world_delta_wire \
  fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_physics_replay_context fuzz_core_app_character_prediction \
  fuzz_break_identity_directory_wire fuzz_break_identity_directory_cache \
  fuzz_break_online_voice fuzz_crash_symbols fuzz_crash_record \
  fuzz_crash_cluster fuzz_update_manifest fuzz_http_head fuzz_editor_remote \
  fuzz_projectile_replica
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics)$'
git diff --check
git status --short --branch
```

实际未过滤 CTest 为 **654 项 = 650 PASS + 4 个既有 SKIP + 0 FAIL（375.29 秒）**，fuzz 已独立实测 **36/36 PASS（6.61 秒）**；四个 skip 为 D3D12 dependency gate 与三个 core_app NM 能力合同，不计 PASS。完整普通构建、显式 fuzz targets、全量前后的 no-tests `core_app` 构建均成功；命名、源码编码、CI 执行语义合同 **3/3 PASS（3.51 秒）**，`git diff --check` 通过。macOS Snowflake 注册/执行配置为 32 项，不把配置当成远端通过。

- [x] **Step 4: 验证提交和最终 HEAD 合同**

```bash
git add docs/superpowers/specs/2026-12-11-projectile-lifecycle-design.md \
  docs/superpowers/plans/2026-12-11-projectile-lifecycle.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record projectile lifecycle verification"
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS；文档再次改变 HEAD 时重跑同一命令。

实际：验证提交 `7193ac3d60c4010b819ccca791da3de99ce40f65` 的三项最终 HEAD 合同 **3/3 PASS（176.39 秒）**。

- [x] **Step 5: fast-forward 推送和远端核对**

推送前远端必须仍是本地祖先、工作区干净；若远端前进则停止，不强推。

```bash
git ls-remote origin refs/heads/cryengine-behavior-parity
git push origin HEAD:refs/heads/cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
gh pr list --repo konyka/break --head cryengine-behavior-parity --state all \
  --json number,title,state,url,headRefOid
```

空 Actions 为 NOT RUN，不是 PASS；不自动创建 PR。

实际：推送前远端为 `8e46db1165c85f7505e0124ccbf1513258e4268b`，仍是本地祖先且工作区干净；fast-forward 后远端为 `7193ac3d60c4010b819ccca791da3de99ce40f65`。Actions 列表为空，CI **NOT RUN**；PR 查询为 `[]`。没有强推、master 合并或自动建 PR。

- [x] **Step 6: 最终状态文档事务**

记录首轮完整 SHA、CI/PR。最终状态提交不自引用其 SHA；对该提交重跑最终 HEAD 合同并 fast-forward 推送，最终 SHA 由 `ls-remote` 和交付回复记录。保留两个 worktree，不合入 master，长期 CryENGINE parity 继续 active。

## 计划自审记录

- 规格 §1–3 的新专用 CTest、原报告不变和真实 loopback 由 Task 1 的 scenario/driver/CI 注册落实。
- 规格 §4 的快照前 rebaseline、event 高水位、新代 id=1 由 Task 2 的实际处理和新代发射断言落实。
- 规格 §5 的统计 base、manager 先销毁、新 welcome id 和新 receiver 由 Task 2 的断开/重连阶段落实。
- 规格 §6 的精确 18/18、active=0、服务端 36/0、两个初始化/一次换代由真实报告和 driver 双重验证。
- 规格 §7 的真实新代 RED、两项生命周期变异、CI 32 项配置、sanitizer、654 项全量和远端事务均有对应步骤。
- 类型一致：base/计数为 u64，active 为 u32；请求去重 `BreakCombatFireRequest.sequence` 不与代内 projectile id 混用，`BRCE.transaction` 继续对应同一 `shot.fire.sequence`；不增加新的生产 API。
- 修正了初稿两处遗漏：普通/drop 报告不追加新字段；`combat_wait_shot` 和最终报告也使用跨重连统计 base。重连前清 `has_snapshot/health_valid`，避免旧状态被误认作新连接初始状态。
- `test_ci_execution_semantics` 只有 CTest 注册，没有同名构建 target；不得传给 `cmake --build`。
