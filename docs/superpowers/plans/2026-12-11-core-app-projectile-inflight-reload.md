# core_app 生产在飞弹丸换级 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在真实生产组合中证明首发弹丸仍在飞行时换级会清活跃镜像且不伪造旧代完成，随后新代可正常命中/退役，代内 projectile id 再从 1 开始。

**Architecture:** 复用三进程生产 driver，增加互斥 INFLIGHT=1 和 fire-only sibling。首发由 level-1 CSNP frame≥450 定时，真实 SPAWN 是存在性屏障；换级前任何 RETIRE 都失败。现有 domain/Session/receiver 清理若正确则不改生产代码。

**Tech Stack:** C11、core_app combat/net transport/remote、BreakCombatSession/ProjectileSession、Snowflake TLS/AUTH-v2、CMake/CTest、Clang ASan+UBSan/LSan、GCC TSan；无新依赖。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-11-core-app-projectile-inflight-reload-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 从已交付远端 `7377329062f4b47af18e6cd9d6392d0065a64e50` 继续；规格提交为 `211b2bae`。
- 保留 detached worktree 和所有 sibling worktree；不 reset/rebase、不强推、不合入 master。
- Snowflake 固定 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改或复制源码。
- 只覆盖一个在飞弹丸换级；不实现显式取消协议、自动重连、旧包注入、通用多人身份、客户端伤害/死亡、远端表现/Launch 或预测。
- fire-only 只 decode SPAWN/RETIRE 作调度，不创建/应用 receiver，不输出 receiver stats；生产 `core_app --connect` 是唯一接收证据。
- 不改 wire/消息 id、公共 API、生产 CLI、弹速/寿命或共享 scenario；READY 不用固定 sleep 或生产后门。
- 原单发与 RELOAD 的名称、参数、WORK_DIR、事件和统计断言不变；INFLIGHT 与 RELOAD 不得同时开启。
- 先取得真实旧行为 RED，再实现；四项生产变异实际 RED 后精确恢复并重跑 GREEN，不提交已知 RED。
- 不为制造 RED 破坏正确生产实现。生产 full-process TSan 继续 NOT RUN，不能写成 PASS。

---

### Task 1: INFLIGHT driver、在飞合同与真实 RED

**Files:**
- Modify: `engine/tests/test_core_app_remote_projectile_production.cmake`
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: `engine/tests/test_break_combat_session.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`
- Modify: `.github/workflows/ci.yml`

**Interfaces:**
- Consumes: 当前生产 driver、fire-only 模式、snapshot/READY/RETIRE/EOF helpers 和直接 Session 测试。
- Produces: `INFLIGHT=1`、`combat-projectile-fire-only-inflight` 和 `test_core_app_network_remote_projectile_production_inflight`。

- [x] **Step 1: 添加互斥 INFLIGHT 驱动模式**

在现有 `RELOAD` 默认值之后：

```cmake
if(NOT DEFINED INFLIGHT)
    set(INFLIGHT 0)
endif()
if(RELOAD AND INFLIGHT)
    message(FATAL_ERROR "RELOAD and INFLIGHT are mutually exclusive")
endif()
if(INFLIGHT)
    set(fire_mode combat-projectile-fire-only-inflight)
elseif(RELOAD)
    set(fire_mode combat-projectile-fire-only-reload)
else()
    set(fire_mode combat-projectile-fire-only)
endif()
```

共享 execute_process、三进程结果、port、认证 session、network stats 和 EOF 检查不分叉。现有 NOT RELOAD 单发断言需同时要求 `NOT INFLIGHT`；RELOAD 与 INFLIGHT 分别拥有自己的 stats/event/fire 断言，不能互相覆盖。

INFLIGHT 的生产事件按文本位置严格排序：

```text
event=network_client_projectile kind=spawn event_id=1 projectile=1 level=1 active=1
event=network_client_projectile_rebaseline level=2 active=0
event=network_client_projectile kind=spawn event_id=3 projectile=1 level=2 active=1
event=network_client_projectile kind=retire event_id=6 projectile=1 level=2 active=0
```

最终生产 stats 必须包含：

```text
session=1 level=2 snapshot=[1-9][0-9]* tick=[1-9][0-9]*
rebased=1 need_full=0 errors=0
projectile_spawned=2 projectile_retired=1
projectile_stale=0 projectile_rejected=0 projectile_overloaded=0
projectile_active=0 projectile_level=2
projectile_initializations=1 projectile_rebaselines=1
```

捕获 applied/acks 并要求相等且至少为 2，不固定其时间相关值。服务端仍有两个不同 session 和 opened/closed/authenticated/session_welcomes_sent=2。精确 combat 行为：

```text
event=network_combat_stats accepted=2 rejected=0 duplicates=0 events_sent=6 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=1 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=6 projectile_send_failed=0
```

fire report 精确为：

```text
fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1
```

fire trace 必须有真实 session=2 welcome，不得有 receiver stats。

- [x] **Step 2: 注册独立 CTest 并做 CI 合同 RED→GREEN**

在现有 production/reload CTest 后新增 `test_core_app_network_remote_projectile_production_inflight`，使用：

```cmake
-DRELOAD=0
-DINFLIGHT=1
-DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_projectile_lifecycle.scenario
-DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_projectile_production_inflight
```

其它 CORE_APP/NET_CLIENT/ASSET_DIR/TLS 参数、标签 `network;snowflake;core_app;combat` 和 TIMEOUT 180 与现有 production 相同。原两个测试不传 INFLIGHT，三个 WORK_DIR 均不同。

先把新测试加入 `test_ci_execution_semantics.cmake` 的 remote_test foreach，并把两个 35 改为 36；运行 `test_ci_execution_semantics`，因 workflow 缺项取得 RED。随后更新 `.github/workflows/ci.yml` 的正则和两个计数为 36，重跑 GREEN。这里只证明配置覆盖。

- [x] **Step 3: 用现有 RELOAD 行为取得真实在飞 RED**

在 INFLIGHT sibling 尚未实现时，让 INFLIGHT driver 暂用当前 `combat-projectile-fire-only-reload`；构建并运行：

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_net_client test_core_app_remote_driver test_core_app_remote_peer
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_projectile_production_inflight$'
```

Expected: 现有 reload 正常完成两发并正常关闭，但实际存在旧 RETIRE event=4、新 event 5/8、retired=2、impacts=2、events_sent/BRPJ=8/8，与 INFLIGHT 精确预期不符，取得真实行为 RED。不得用 unknown CLI、构建失败或提前退出作为 RED。保存原始日志与三端 trace。

---

### Task 2: 在飞 sibling、真实清理 GREEN 与变异

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: `engine/tests/test_break_combat_session.c`
- Modify: Task 1 driver/注册仅限已证明的夹具问题
- Modify: 生产文件仅在真实测试证明本切片缺陷时允许，并记录根因

**Interfaces:**
- Consumes: Task 1 的真实 RED、当前 fire-only mode 和 canonical decoder。
- Produces: 在飞取消/换代证据与 pending 同容量直接证明；不增加生产 API/CLI。

- [x] **Step 1: 用明确枚举扩展 fire-only 状态机**

把当前 bool reload 改为内部枚举，避免多个布尔冲突：

```c
typedef enum CombatFireOnlyMode {
    COMBAT_FIRE_ONLY_ONCE,
    COMBAT_FIRE_ONLY_RELOAD,
    COMBAT_FIRE_ONLY_INFLIGHT
} CombatFireOnlyMode;
```

现有函数主体改为 `scenario_combat_projectile_fire_only_mode(const char *server_trace, u64 receiver_session, CombatFireOnlyMode mode)`。旧 wrapper 传 ONCE，reload wrapper 传 RELOAD，新 sibling 传 INFLIGHT。`expected_fires = mode == COMBAT_FIRE_ONLY_ONCE ? 1u : 2u`；原单发顺序、检查、输出和关闭不变。

新增 `combat_fire_only_wait_frame(client, level, target_frame, closed)`：

```c
static bool combat_fire_only_wait_frame(CombatClient *client, u64 level,
                                        u64 target_frame, bool *closed) {
    u64 deadline = now_ms() + 30000u;
    while (client->protocol_errors == 0u && now_ms() < deadline) {
        if (client->has_snapshot && client->snapshot.level_generation == level &&
            client->snapshot.frame_id >= target_frame) {
            return true;
        }
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) {
            if (client->connection.receive_failed) client->protocol_errors++;
            else *closed = true;
            return false;
        }
        if (got == 1) combat_fire_only_process(client, &env);
        if (client->has_snapshot && client->snapshot.level_generation != level) {
            client->protocol_errors++;
            return false;
        }
    }
    if (client->protocol_errors == 0u) client->protocol_errors++;
    return false;
}
```

新增 `combat_fire_only_wait_first_spawn()`，以同样的 30 秒有界循环：

- canonical decode 每个 BRPJ；格式错误计 protocol_errors；
- 仅接受精确的 SPAWN event_id=1、projectile=1、level=1；
- level 1 的任何 RETIRE 或 CSNP 在 SPAWN 前到 level 2 都失败；
- CSNP 继续走 `combat_fire_only_process()`，其它消息只丢弃；
- got<0 仍区分 receive_failed 与 EOF，不能返回成功。

实现为完整有界函数：

```c
static bool combat_fire_only_wait_first_spawn(CombatClient *client, bool *closed) {
    u64 deadline = now_ms() + 30000u;
    while (client->protocol_errors == 0u && now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = client_recv(&client->connection, &env, 50u);
        if (got < 0) {
            if (client->connection.receive_failed) client->protocol_errors++;
            else *closed = true;
            return false;
        }
        if (got == 0) continue;
        if (env.message_id == CORE_APP_SNAPSHOT_MESSAGE_ID) {
            combat_fire_only_process(client, &env);
            if (client->has_snapshot && client->snapshot.level_generation != 1u) {
                client->protocol_errors++;
                return false;
            }
            continue;
        }
        if (env.message_id != BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA) continue;
        BreakProjectileReplicaEvent event;
        if (break_projectile_replica_decode((const u8 *)env.payload,
                                            env.payload_size, &event) != BREAK_PROJECTILE_WIRE_OK) {
            client->protocol_errors++;
            return false;
        }
        if (event.kind == BREAK_PROJECTILE_REPLICA_RETIRE) {
            client->protocol_errors++;
            return false;
        }
        if (event.kind == BREAK_PROJECTILE_REPLICA_SPAWN && event.event_id == 1u &&
            event.projectile_id == 1u && event.level_generation == 1u) {
            return true;
        }
    }
    if (client->protocol_errors == 0u) client->protocol_errors++;
    return false;
}
```

这些 helper 不创建/应用 receiver，不调用 `projectile_process()`，不输出 receiver stats。

- [x] **Step 2: 实现 INFLIGHT 的确切顺序**

在公共初始 READY、TLS/AUTH、初始 25 帧后，INFLIGHT 执行：

1. `combat_fire_only_wait_frame(&client, 1u, 450u, &closed)`，确保实际 level-1 CSNP frame≥450；
2. 第一次 `combat_send(&client,1u,false)` 成功后立即 fire_sent=1；
3. `combat_fire_only_wait_first_spawn()`，证明真实弹丸存在；
4. snapshot-only 等待 level=2，期间任何 level-1 RETIRE 均失败；level 2 不得先于首发 SPAWN；
5. 再调用 `combat_fire_only_ready()`，由该次调用的局部 first_frame 从新代建立 25 帧基线；
6. 第二次 `combat_send(&client,2u,false)` 成功后立即 fire_sent=2，等待现有 RETIRE helper 的 level=2/id=1；
7. 保持既有 peer EOF→server runtime_stopped→launcher EOF，仅 expected_fires=2 时正常关闭成功。

如果首发提前 IMPACT/BLOCKED/EXPIRED，测试失败，绝不重分类为取消。不得修改 120 弹速、1 秒寿命、500 level 或 1500 quit。若实际轨迹不再满足在飞窗口，先根据 trace 修调度夹具，不删断言。

在 CLI 的布尔识别、trace 下重识别、合法性、usage、dispatch 和文件头注释中注册 `combat-projectile-fire-only-inflight`，与既有模式共享非空 SERVER_TRACE 和严格非零十进制 session 校验，错误退出 2。INFLIGHT driver 最终必须选择该 sibling，而不是留在 RELOAD。

- [x] **Step 3: 收紧直接 pending 释放证明**

在 `test_break_combat_session.c` 的 `projectile_replica_new_kernel_can_restart_projectile_ids` 中，将替换 kernel 的新 projectile domain 容量从 2 收紧为 1。第二发必须仍能 launch，证明旧 pending 槽已释放。若当前测试布局不同，新增等价的同容量 replacement 分支，但不得删除已有 owner/event/highwater 断言。

先运行当前测试确认该表征预期；若同容量路径失败，按实际 pending 所有权修复并记录根因，不把生产 64→0→64 当作同容量证据。

- [x] **Step 4: 运行真实在飞 GREEN**

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_net_client test_core_app_remote_driver test_core_app_remote_peer \
  test_break_combat_session
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile_production_inflight|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production|test_break_combat_session)$'
```

Expected: **4/4 PASS**。INFLIGHT 满足首发存在、无早退、active 清理、第二发命中和全部精确统计。若现有生产代码直接通过，明确记录无生产修复；若暴露缺陷，先定位再最小修复。

- [x] **Step 5: 四项生产变异与精确恢复**

分别临时执行并保存原始日志：

1. 在 `break_projectile_replica_rebaseline()` 中不清活跃槽：直接 active 测试和生产 active=0 检查必须 RED。
2. 在旧代 unbind/clear 路径额外发布一个 canonical 旧代 RETIRE 或 DAMAGE：无早退、事件编号、receiver/server 统计必须 RED；不得把该事件写入测试预期。
3. 跳过生产 remote projectile rebaseline，或保留代内 projectile 高水位：新代 id=1 必须 STALE/协议失败。
4. 省略 transport 换级后的 combat key reset/reopen：第二请求必须被拒绝或收不到 RETIRE。

每项精确恢复后重跑 INFLIGHT GREEN；用 SHA-256 或等价精确校验，不留变异。不得修改断言求绿。

- [x] **Step 6: focused 回归并提交**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile_production_inflight|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_core_app_network_combat_projectile_lifecycle|test_core_app_combat|test_core_app_net_transport|test_break_combat_session|test_break_projectile_session|test_break_projectile_replica|test_break_net_registry|test_break_combat_wire|test_public_api_cpp20|test_ci_execution_semantics)$'
```

Expected: **19/19 PASS**。检查 `git diff --check`，然后提交实际变更：

```bash
git add engine/tests/test_core_app_net_client.c \
  engine/tests/test_break_combat_session.c \
  engine/tests/test_core_app_remote_projectile_production.cmake \
  engine/CMakeLists.txt engine/tests/test_ci_execution_semantics.cmake \
  .github/workflows/ci.yml
git commit -m "test(core_app): cover in-flight projectile reload"
```

若确有生产缺陷修复，将对应实际文件和测试纳入报告/提交，不得夹带其它变化。Tasks 1–2 不创建已知 RED 中间提交。

---

### Task 3: 文档、独立评审、完整门禁与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-11-core-app-projectile-inflight-reload-design.md`
- Modify: `docs/superpowers/plans/2026-12-11-core-app-projectile-inflight-reload.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Produces: `CRY-NETWORK-PROJECTILE-INFLIGHT-RELOAD-001` 的真实在飞换代证据，不回溯升级旧条目。

- [x] **Step 1: 同步事实并做 whole-branch 独立评审**

记录首发 frame 450、真实 SPAWN、无早退、镜像/pending 清理、第二代事件与统计、EOF 和变异。明确 fire-only 不是接收证据、共享 User 不是通用多人身份、没有生产修复时必须如实写。

调用 `superpowers:requesting-code-review`，评审 `7377329062f4b47af18e6cd9d6392d0065a64e50..HEAD` 的完整实际差异及文档。Critical/Important 必须先 RED 再修复并 scoped 复审；Minor 记录并由终审分诊。

- [x] **Step 2: focused、全部 fuzz、no-tests 与 sanitizer**

运行 Task 2 的精确 19 项 focused，再执行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_net_client test_break_projectile_session test_break_combat_session \
  test_break_net_registry test_break_projectile_replica test_public_api_cpp20 \
  fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile_production_inflight|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_combat_projectile_lifecycle|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_break_projectile_session|test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20|fuzz_projectile_replica_smoke)$'
cmake --build build-combat-tsan --parallel 3 --target \
  test_break_projectile_session test_break_combat_session test_break_projectile_replica \
  core_app test_core_app_remote_peer test_core_app_remote_driver
./build-combat-tsan/test_break_projectile_session
./build-combat-tsan/test_break_combat_session
./build-combat-tsan/test_break_projectile_replica
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-combat-tsan \
  --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_projectile$'
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
cmake --build build-baseline/remote-projectile-no-tests --parallel 3 --target core_app
```

预期 ASan **15 项**；canonical remote TSan **1 项**，直接 TSan 单独记录。新增生产 INFLIGHT 的 full-process TSan 为 **NOT RUN（无通过证据）**，不为了数字再次触发已知 Lua longjmp，不外推为全进程 Lua/core_app TSan。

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

新增一个 CTest，推导全量 **658 = 654 PASS + 4 个既有 SKIP + 0 FAIL**，fuzz 仍为 36；以实际输出为准，skip 不计 PASS。macOS Snowflake 配置为 36 项，不把配置当成远端通过。

- [x] **Step 4: 验证提交和最终 HEAD 合同**

实际文档提交 `1523f33649054c2918113fad1d56277909e44304` 上，crash-build/contract-compat/CTest-config **3/3 PASS（185.70 秒）**，日志为 `build-baseline/inflight-final/21-final-head-contract-1523f336.log`。

```bash
git add docs/superpowers/specs/2026-12-11-core-app-projectile-inflight-reload-design.md \
  docs/superpowers/plans/2026-12-11-core-app-projectile-inflight-reload.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record in-flight projectile reload verification"
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS；文档再次改变 HEAD 时重跑同一命令。

- [x] **Step 5: fast-forward 推送和远端核对**

实际推送前远端 `7377329062f4b47af18e6cd9d6392d0065a64e50` 是本地祖先且工作区干净；普通 fast-forward 后 `ls-remote` 为 `1523f33649054c2918113fad1d56277909e44304`。Actions 为空，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建 PR。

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

- [ ] **Step 6: 最终状态文档事务**

记录首轮完整 SHA、CI/PR。最终状态提交不自引用其 SHA；对该提交重跑最终 HEAD 合同并 fast-forward 推送，最终 SHA 由 `ls-remote` 和交付回复记录。保留所有 worktree，不合入 master，长期 CryENGINE parity 继续 active。

## 计划自审记录

- 规格 §1–2 的真实生产在飞范围、复用 driver、互斥模式和原单发/RELOAD 保留由 Task 1 覆盖。
- 规格 §3 的 frame 450、真实 SPAWN、无早退、新代 frame 基线、第二请求和 EOF 由 Task 2 Steps 1–2 的完整 helper/状态机覆盖。
- 规格 §4 的 event 1/3/6、spawned=2/retired=1、双份 6/6 和 server impact=1 由 Task 1 的精确断言覆盖。
- 规格 §5 的旧行为 RED、CI 35→36、四项变异、同容量 pending、19 项 focused、15 项 ASan、658 项全量与远端事务均有对应步骤。
- 类型一致：请求 sequence 1/2 与新 kernel transaction=1 不混用；fire-only 只调度 decode，不成为 receiver。
- 不预设生产缺陷；生产 TSan 保持 NOT RUN，skip 不计 PASS，现有单发/静止换代不回退。

## Tasks 1–2 实际执行同步（2026-12-11）

- **实现与评审**：提交 `49c106b17e1ede1f2ee319d0c8bca79a13585ae1` 的 parent 恰为评审 BASE `eb9119b201d092b772cf93d26eb59d0037fe15bb`。只提交六个测试/CMake/CI 文件，没有生产源码变化；现有生产行为直接在新增调度 sibling 下通过。任务级评审 **spec compliant + quality Approved，无 findings**，不外推为 Task 3 whole-branch 结果。
- **拓扑和时序**：实际运行为生产 core_app 服务端、正式 `core_app --connect --world-replication` 生产接收端、独立 `combat-projectile-fire-only-inflight`，共享 User 但不是通用多人身份。初始 READY/25 帧后等待 level-1 CSNP `frame_id>=450`，发 sequence=1，必须收到 canonical SPAWN(event=1,projectile=1,level=1) 才能接受 level 2；level 2 先到或任何 level-1 RETIRE 先到均失败。level 2 重新建立 25 帧基线后发 sequence=2、等第二 RETIRE。fire-only 只 decode 调度，不创建/应用 receiver、不调用 `projectile_process()`、不输出 receiver stats；生产 receiver 是唯一接收证据。
- **生产实测**：生产事件为 spawn event=1/level=1/active=1 → rebaseline level=2/active=0、无旧代 RETIRE → spawn event=3/level=2/active=1 → retire event=6/active=0；BRCE SHOT/DAMAGE 为 event=2/4/5。旧 domain/pending 与 receiver active 槽被清理，代内 projectile 高水位重置、event 高水位保留。最终 spawned/retired=2/1、active/stale/rejected/overloaded=0、level=2、init/rebaseline=1/1，该次 observed `applied=219 acks=219`，但合同仍为 applied==acks>=2，不固定 219。
- **双份计数与 EOF**：server accepted/events/launched/impacts/BRCE sent/BRPJ sent=2/6/2/1/6/6，rejected/send_failed/projectile_send_failed=0；6/6 来自三条对应事件各发两个连接。fire-only 精确为 `session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`，有真实 session-2 welcome；三进程均 0，保持 peer EOF → server `runtime_stopped` → launcher EOF 和 port 清理。新 kernel 的 projectile/transaction=1 与 request sequence=1→2 不混用。
- **同容量 pending 证明**：`projectile_replica_new_kernel_can_restart_projectile_ids` 的 replacement domain 容量从 2 收紧为 1，第二发仍作为 projectile 1 成功，直接证明旧 pending 槽在同容量下释放；加强前直接基线也通过，没有生产修复。
- **有效旧 RELOAD RED**：暂让 INFLIGHT 使用既有 `combat-projectile-fire-only-reload`，三进程先正常返回 0，旧事件为 1/4→rebaseline→5/8、spawned/retired=2/2，server accepted/events/launched/impacts/BRPJ=2/8/2/2/8，由新 receiver stats 断言 RED。证据为 `build-baseline/inflight-evidence/initial-behavioral-red-attempt2.log` 和 `behavioral-red/`。更早 receive-failure attempt 当时根因未确立（后续定位见文末追加修正），未用作 qualifying RED、未改代码掩盖、未声称修复。CI 缺测试/35 计数也先 RED，更新 35→36 后 GREEN；macOS 36 仅配置。
- **四项生产变异**：删除 receiver 清 active 槽使直接/生产 active=0 RED；额外旧代 RETIRE 成为 event=3 并在第二发前 RED；保留 projectile 高水位使新代 id=1 STALE；删除两处 combat key reset 使第二请求 rejected、第二 RETIRE RED。每项均 SHA-256 精确恢复并分别 GREEN，最终生产 diff 为空。Tasks 1–2 integration/direct **4/4 PASS**、最终精确 focused **19/19 PASS**，见 `initial-green.log`、`focused-final.log`；该 19/19 不是 Task 3 复跑。
- **新增 parity**：`CRY-NETWORK-PROJECTILE-INFLIGHT-RELOAD-001` 仅有 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback** 证据，不回溯升级旧条目。

## Task 3 final-code 门禁状态（2026-12-11）

本次文档更新只转录 controller 提供的实际 final-code 结果，未另行运行测试/构建、提交或推送。Task 3 Steps 1–2 已完成，Steps 3–6 保持未完成。

- **Step 1 whole-branch**：final 独立评审 **Ready=Yes，zero Critical/Important/Minor**。这与 Tasks 1–2 的任务级批准分别记录，没有开放评审发现。
- **Step 2 focused/fuzz**：精确 19 项 focused 复跑 **19/19 PASS、0 FAIL（28.61 秒）**，原始日志为 `build-baseline/inflight-final/01-focused.log`；fuzz-final **36/36 PASS、0 FAIL（6.60 秒）**，原始日志为 `build-baseline/inflight-final/02-fuzz.log`。Task 2 的 19/19 历史记录不覆盖此次复跑。
- **Step 2 ASan/TSan**：ASan+UBSan/LSan **15/15 PASS、0 FAIL（24.71 秒）**，无 sanitizer/leak 诊断，见 `build-combat-asan/inflight-final/02-asan-ubsan-lsan.log`。直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical remote TSan **1/1 PASS（0.28 秒）**；原始日志在 `build-combat-tsan/inflight-final/`。
- **Step 2/3 构建**：默认和 Snowflake-enabled no-tests、完整普通构建及显式 fuzz targets 均通过，只有既有 Lua `tmpnam` 警告。
- **Step 3 首轮失败**：完整 **658** 项实际 **3 FAIL**；追加 TDD 修正和复跑见文末。该式仅为首轮计划预期；最终实测 **658 = 654 PASS + 4 个既有 SKIP + 0 FAIL（377.02 秒）**，见 `20-full-final-code.log`。SKIP 不计 PASS；naming/source-encoding/CI semantics 均已实际通过。
- **首轮 Steps 4–5 已完成**：文档提交与最终 HEAD 三项合同 **3/3 PASS（185.70 秒）**，远端 fast-forward 为 `1523f33649054c2918113fad1d56277909e44304`，Actions **NOT RUN**、PR=`[]`。Step 6 的最终状态提交仍须在其自身 HEAD 重跑合同，最终 SHA 不预写。不得把计划预期或前序 reload 的数字混为实际结果。macOS Snowflake **36** 项仅为配置，不是远端执行。

生产 INFLIGHT full-process TSan 因已知 Lua `longjmp` 边界保持 **NOT RUN（无通过证据）**，未为制造失败而重跑，永不写成 PASS，也不外推为全进程 Lua/core_app TSan。长期精确 CryENGINE parity 继续 active。

## 首轮全量失败后的追加 TDD 修正（2026-12-11）

首轮未过滤全量实际为 **658 项中 3 FAIL**，日志为 `build-baseline/inflight-final/00-full-before-close-fix.log`；不是计划中的全绿。定位、RED、修正及证据详见对应 spec 的“首轮全量失败与有界测试修正”和 `docs/design/client_prediction.md` §12。

- [x] 串行复现后不归咎于负载/flaky；以独立 WORK_DIR 保存真实三端失败，分别确认最终 `ECONNRESET` 与旧 `90 quit` 重连边界。
- [x] 用真实 TCP 未读输入+abortive close 写出 RST/EBADF 的 RED（`reset-classification-red.log`），用旧短场景写出重连边界 RED（`prediction-boundary-red.log`）。
- [x] 保存 `receive_errno`，仅在所有预期业务完成后的最终关闭、且已观察到 `runtime_stopped` 时接受 `ECONNRESET`；其它阶段、TLS/帧错误和 `EBADF` 不放松。接受的运行输出专门 reset 标记。
- [x] 预测在首连接关闭前实际等待 frame 90，场景 quit 延至 1500、poll=1；输入/载具/revision/session 断言不变，driver 清除专用环境变量。
- [x] 移除临时诊断；取得串行 3/3、并行 60 轮、修正后 focused 19/19、fuzz 36/36、ASan+UBSan/LSan 16/16、直接/canonical TSan 与构建证据。
- [x] 后续 `protocol_errors=1` 已定向复现并完成同 tick 指纹等待的 RED→GREEN；旧 tick 应用同时要求实际保留的前驱、fresh World 和旧 revision 原子拒绝。错误容量修正及弱化夹具均已撤回。
- [x] 最终 scoped 独立评审 **Ready=Yes，零 Critical/Important/Minor**；最终 60 轮并行压力 **60/60 PASS（114.52 秒）**；完整构建及未过滤 **658 项全量为 654 PASS + 4 个既有 SKIP + 0 FAIL（377.02 秒）**，见 `20-full-final-code.log`。修正代码提交为 `d6f96c74eceff505a466939f5fb1e6e3637578fa`。文档提交、最终 HEAD 合同和远端收据仍以实际执行结果为准。

追加修正仍不改生产源码、wire、公共 API 或 Snowflake，CTest 总数不增加。完成后的未过滤全量、合同、提交与远端状态将按实际输出补记；生产 INFLIGHT full-process TSan 继续 NOT RUN。
