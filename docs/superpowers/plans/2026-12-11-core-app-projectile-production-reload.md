# core_app 生产 BRPJ 组合换代 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在真实生产服务端/生产客户端的同一连接中完成 level 1 与 level 2 各一发完整弹丸，证明新代 projectile id 从 1 重启且 event 高水位连续。

**Architecture:** 复用当前双连接三进程 driver，新增 `RELOAD=1` 和 fire-only 双发 sibling 模式。首发 canonical RETIRE 仅作完成屏障；CSNP level 2 后以新代首帧重新等待 25 帧，再发第二请求。当前生产代码若无需修改即可通过，不制造生产修复。

**Tech Stack:** C11、core_app combat/net transport/remote、BreakCombatSession/ProjectileSession、Snowflake TLS/AUTH-v2、CMake/CTest、Clang ASan+UBSan/LSan、GCC TSan；无新依赖。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-11-core-app-projectile-production-reload-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 从已交付远端 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f` 继续；规格提交为 `85635964`。
- 保留当前 detached worktree 和所有 sibling worktree；不 reset/rebase、不强推、不合入 master。
- Snowflake 固定 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改或复制源码。
- 只覆盖两发完成后换级；不覆盖在飞取消、自动重连、通用多人身份、远端表现/Launch、客户端伤害/死亡或预测。
- fire-only 不创建/应用 receiver，不输出 receiver stats；生产 `core_app --connect` 是唯一被断言的接收端。
- 不改 wire/消息 id、公共 API、生产 CLI；不修改既有 scenario 或单发 CTest 的名称、WORK_DIR 和预期。
- 先取得真实单发/缺第二代 RED，再实现双发；四项变异实际 RED 后精确恢复 GREEN，不提交已知 RED。
- 不为制造 RED 破坏已正确的生产实现。若组合直接 GREEN，如实记录。
- 生产 full-process TSan 在本机 GCC/Clang 均为既有 Lua longjmp 边界，新增 reload 不得写成 TSan PASS。

---

### Task 1: reload driver、双发合同与真实 RED

**Files:**
- Modify: `engine/tests/test_core_app_remote_projectile_production.cmake`
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`
- Modify: `.github/workflows/ci.yml`

**Interfaces:**
- Consumes: 当前三进程 driver、fire-only `combat_aim()`/`combat_send()`、snapshot/READY/EOF helpers。
- Produces: `RELOAD=1`、`combat-projectile-fire-only-reload` 和 `test_core_app_network_remote_projectile_production_reload`。

- [ ] **Step 1: 给现有 driver 增加可选 reload 分支**

在共享 execute_process 前加入：

```cmake
if(NOT DEFINED RELOAD)
    set(RELOAD 0)
endif()
if(RELOAD)
    set(fire_mode combat-projectile-fire-only-reload)
else()
    set(fire_mode combat-projectile-fire-only)
endif()
```

把 fire-only 命令中的模式名改为 `"${fire_mode}"`；其它 server、生产 launcher、TLS、PSK、端口和 EOF 流程共用，不复制 driver。为最初 RED，可在新模式尚未实现时让 RELOAD 暂用现有 `combat-projectile-fire-only`，但不得保留到最终实现。

保留共享返回码、port、认证 session 和统计读取。将当前单发专属断言包在 `if(NOT RELOAD)` 中，保持其正则和值不变；reload 分支要求：

```text
event=network_client_projectile kind=spawn event_id=1 projectile=1 level=1 active=1
event=network_client_projectile kind=retire event_id=4 projectile=1 level=1 active=0
event=network_client_projectile_rebaseline level=2 active=0
event=network_client_projectile kind=spawn event_id=5 projectile=1 level=2 active=1
event=network_client_projectile kind=retire event_id=8 projectile=1 level=2 active=0
```

按文本位置严格递增。最终生产 stats 正则必须捕获 applied/acks，并要求两者相等且至少为 2：

```text
session=1 level=2 snapshot=[1-9][0-9]* tick=[1-9][0-9]*
rebased=1 need_full=0 errors=0
projectile_spawned=2 projectile_retired=2
projectile_stale=0 projectile_rejected=0 projectile_overloaded=0
projectile_active=0 projectile_level=2
projectile_initializations=1 projectile_rebaselines=1
```

reload server 仍要求两个不同 session 和 opened/closed/authenticated/session_welcomes_sent=2。精确 combat stats 为：

```text
event=network_combat_stats accepted=2 rejected=0 duplicates=0 events_sent=8 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=2 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=8 projectile_send_failed=0
```

fire report 精确为：

```text
fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1
```

并要求 fire trace 中实际 welcome session=2。reload 不得输出 receiver stats。

- [ ] **Step 2: 注册新 CTest，先让 CI 合同 RED→GREEN**

在现有 production CTest 后新增：

```cmake
add_test(NAME test_core_app_network_remote_projectile_production_reload
    COMMAND ${CMAKE_COMMAND}
        -DCORE_APP=$<TARGET_FILE:core_app>
        -DNET_CLIENT=$<TARGET_FILE:test_core_app_net_client>
        -DASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app
        -DSCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_projectile_lifecycle.scenario
        -DWORK_DIR=${CMAKE_CURRENT_BINARY_DIR}/core_app_network_remote_projectile_production_reload
        -DTLS_CERT=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_cert.pem
        -DTLS_KEY=${SNOWFLAKE_SOURCE_DIR}/tests/common/fixtures/ssl/snow_test_key.pem
        -DRELOAD=1
        -P ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_core_app_remote_projectile_production.cmake)
set_tests_properties(test_core_app_network_remote_projectile_production_reload PROPERTIES
    LABELS "network;snowflake;core_app;combat" TIMEOUT 180)
```

在原 production CTest 中不得传 RELOAD。两个 WORK_DIR 必须不同。

先把新测试加入 `test_ci_execution_semantics.cmake` 的 remote_test foreach，并把两个 34 改为 35；运行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_ci_execution_semantics$'
```

Expected: workflow 缺新测试而 RED。再把新测试加入 `.github/workflows/ci.yml` 既有 Snowflake 正则并将两个计数改为 35，重跑 GREEN。这里只证明配置覆盖。

- [ ] **Step 3: 用现有单发行为取得真实缺第二代 RED**

在双发 sibling 尚未实现时，让 RELOAD 驱动实际调用当前 `combat-projectile-fire-only`，构建并运行：

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_net_client test_core_app_remote_driver test_core_app_remote_peer
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_projectile_production_reload$'
```

Expected: 当前单发端真实完成 level 1 弹丸并经过换级，正常关闭时 fire_sent=1；server accepted/launch/impact=1，生产端缺 event 5/8，driver RED。不得用 unknown CLI、构建失败或提前退出冒充行为 RED。保存真实输出。

---

### Task 2: 双发 sibling、真实换代 GREEN 与变异

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: Task 1 driver/注册仅限已证明的夹具问题
- Modify: 生产文件仅在实际测试证明存在本切片缺陷时允许，并在报告中给出根因

**Interfaces:**
- Consumes: Task 1 的真实 RED 和现有 fire-only helper。
- Produces: 同连接双发换代验收，不增加生产 API/CLI。

- [ ] **Step 1: 增加 canonical RETIRE 完成屏障**

新增内部 `combat_fire_only_wait_retire(client, level, closed)`，使用 30 秒 deadline 和现有 `client_recv()`：

```c
static bool combat_fire_only_wait_retire(CombatClient *client, u64 level, bool *closed) {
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
            if (client->has_snapshot && client->snapshot.level_generation != level) {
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
        if (event.kind == BREAK_PROJECTILE_REPLICA_RETIRE &&
            event.projectile_id == 1u && event.level_generation == level) {
            return true;
        }
    }
    if (client->protocol_errors == 0u) client->protocol_errors++;
    return false;
}
```

其它应用消息只丢弃；CSNP 必须仍调用 `combat_fire_only_process()`。若 CSNP level 已不同于正在等待的 level，立即 protocol error 并失败，尤其禁止 level 2 先于首发 RETIRE 被当成正常换代。got<0 时遵守现有 `receive_failed` 分类：非 EOF 增加 protocol_errors，真正 EOF 设置 closed；两种都不能返回 RETIRE 成功。

这里不创建 manager/store/receiver、不调用 `projectile_process()`、不应用事件。RETIRE 只证明调度完成，最终生产 receiver/server 断言独立证明实际应用。

- [ ] **Step 2: 用 bool reload 扩展现有 fire-only，而不复制整个场景**

把现有 `scenario_combat_projectile_fire_only()` 主体收敛为：

```c
static void scenario_combat_projectile_fire_only_mode(const char *server_trace,
                                                       u64 receiver_session,
                                                       bool reload);
```

旧 `scenario_combat_projectile_fire_only()` 仅传 `false`；新 sibling 仅传 `true`。`expected_fires = reload ? 2u : 1u`。现有单发路径的顺序、检查、输出字段、关闭和 EOF 不得改变。

reload=true 时：

1. 初始 READY 后要求 `client.snapshot.level_generation == 1u`。
2. 第一次 `combat_send(&client, 1u,false)` 成功后立即令 fire_sent=1，再等待 RETIRE(level=1)；等待失败也不得抹掉已实际发送的事实。
3. 用 snapshot-only 循环等待 level=2；不得调用带完整 receiver 语义的 `combat_wait_level()`。got<0 使用现有 EOF/错误分类。
4. 到达 level=2 后再次调用既有 `combat_fire_only_ready()`，让其从该代首个 frame 建立新的 `first_frame`，等待该代 25 帧；不得在 level 间复用 first_frame。
5. 第二次 `combat_send(&client, 2u,false)` 成功后立即令 fire_sent=2，再等待 RETIRE(level=2)，保持发送计数与真实行为一致。
6. 保持原对端 EOF→server runtime_stopped→launcher EOF 顺序，只有 fire_sent==2 才允许正常关闭成功。

所有检查使用实际状态。新增 `fire_only_two_requests`、首发/第二代 RETIRE 检查，原 `fire_only_normal_close_after_fire` 改为使用 expected_fires，不改变旧输出。

在 CLI 的布尔识别、trace 下重识别、合法性判断、usage、dispatch 和文件头注释中注册 `combat-projectile-fire-only-reload`。与现有 fire-only 共用非空 SERVER_TRACE 和严格非零十进制 session 校验，错误退出 2。RELOAD driver 最终必须选择该 sibling。

- [ ] **Step 3: 运行真实换代 GREEN**

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_net_client test_core_app_remote_driver test_core_app_remote_peer
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_projectile_production(_reload)?$'
```

Expected: 原单发与 reload 均 **2/2 PASS**。reload 的事件、两代 id、World/projectile level、双份 server 计数和双发报告全部满足 Task 1。若生产组合无需修改即通过，明确记录；若出现真实生产失败，先按根因定位，不删除第二发或精确计数。

- [ ] **Step 4: 四项真实变异与精确恢复**

分别临时执行并保存原始 RED 输出：

1. 仅跳过第二次 `combat_send()`：必须报告 fire_sent=1，缺 event 5/8 且 server 计数不符。
2. 仅省略 `core_app_net_transport.c` 换级后的 combat key reset/reopen：第二请求必须被拒绝/对端失败。
3. 仅跳过 `core_app_remote.c` 的 projectile receiver rebaseline：第二代 id=1 必须 STALE/协议失败。
4. 仅在 `break_projectile_replica_rebaseline()` 中保留 `largest_projectile_id`：第二代 id=1 必须被拒绝，证明 id 重启断言有效。

每项精确恢复后重跑 reload GREEN；用 SHA-256 或等价精确校验，不留变异。不得改测试求绿。

- [ ] **Step 5: focused 回归并提交**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_core_app_network_combat_projectile_lifecycle|test_core_app_combat|test_core_app_net_transport|test_break_combat_session|test_break_projectile_session|test_break_projectile_replica|test_break_net_registry|test_break_combat_wire|test_public_api_cpp20|test_ci_execution_semantics)$'
```

Expected: **18/18 PASS**。检查 `git diff --check`，然后提交实际变更：

```bash
git add engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_remote_projectile_production.cmake \
  engine/CMakeLists.txt engine/tests/test_ci_execution_semantics.cmake \
  .github/workflows/ci.yml
git commit -m "test(core_app): cover production projectile reload"
```

如果确有生产缺陷修复，把对应实际文件和测试一并纳入报告/提交，不得夹带其它变化。Tasks 1–2 不创建已知 RED 中间提交。

---

### Task 3: 文档、独立评审、完整门禁与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-11-core-app-projectile-production-reload-design.md`
- Modify: `docs/superpowers/plans/2026-12-11-core-app-projectile-production-reload.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Produces: `CRY-NETWORK-PROJECTILE-PRODUCTION-RELOAD-001` 的真实生产换代证据，不回溯升级旧条目。

- [x] **Step 1: 同步事实并做 whole-branch 独立评审**

记录真实双发状态机、RETIRE 屏障、代内 frame 基线、双份统计、是否实际修改生产代码、四项变异和证据边界。不得把 fire-only 的 RETIRE 读取当作接收端证明，也不得把共享 User 写成通用多人身份。

调用 `superpowers:requesting-code-review`，评审 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f..HEAD` 的完整实际差异及文档。Critical/Important 必须先 RED 再修复并 scoped 复审；Minor 记录并由终审分诊。

- [x] **Step 2: focused、全部 fuzz、no-tests 与 sanitizer**

运行 Task 2 的精确 18 项 focused，再执行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_net_client test_break_projectile_session test_break_combat_session \
  test_break_net_registry test_break_projectile_replica test_public_api_cpp20 \
  fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_combat_projectile_lifecycle|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_break_projectile_session|test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20|fuzz_projectile_replica_smoke)$'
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

预期 ASan **14 项**；canonical remote TSan **1 项**，直接 TSan 单独记录。新增 production reload 的 full-process TSan 为 **NOT RUN（无通过证据）**，不为了数字再次触发已知 Lua longjmp。不得外推为全进程 Lua/core_app TSan。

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

新增一个 CTest，推导全量 **657 = 653 PASS + 4 个既有 SKIP + 0 FAIL**，fuzz 仍为 36；以实际输出为准，skip 不计 PASS。macOS Snowflake 配置为 35 项，不把配置当成远端通过。

- [x] **Step 4: 验证提交和最终 HEAD 合同**

```bash
git add docs/superpowers/specs/2026-12-11-core-app-projectile-production-reload-design.md \
  docs/superpowers/plans/2026-12-11-core-app-projectile-production-reload.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record production projectile reload verification"
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS；文档再次改变 HEAD 时重跑同一命令。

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

- [ ] **Step 6: 最终状态文档事务**

记录首轮完整 SHA、CI/PR。**当前 Step 6 正在执行最终状态事务。**最终状态提交不自引用其 SHA；对该提交重跑同一 crash-build/contract-compat/CTest-config 三项合同并 fast-forward 推送，最终 SHA 由最终 `ls-remote` 和交付回复记录。保留所有 worktree，不合入 master，长期 CryENGINE parity 继续 active。

## 计划自审记录

- 规格 §1–2 的真实生产组合、复用 driver、独立 WORK_DIR 和原单发保留由 Task 1 Steps 1–2 覆盖。
- 规格 §3 的 READY、首发 RETIRE、禁止在飞转义、level 2 新 frame 基线、第二请求与 EOF 由 Task 2 Steps 1–2 覆盖。
- 规格 §4 的 event 1/4/5/8、双代 id=1、World/projectile level 和双份统计由 Task 1 的精确 driver 覆盖。
- 规格 §5 的单发初始 RED、CI 34→35、四项变异、18 项 focused、14 项 ASan、657 项全量和远端事务均有对应命令。
- 类型一致：request sequence 是每连接去重序号，新 kernel 的 fire/projectile/BRCE transaction 每代从 1 开始；二者不得混用。
- 不预设生产缺陷；生产 TSan 保持 NOT RUN，skip 不计 PASS，canonical/独立回路不回溯升级。

## 实际执行同步（2026-12-11）

Tasks 1–2 已提交为 `75c9bb3291e17d5f9ef34c8768afd0cadae84320`，评审 BASE 为 `9c0d4124b12cdb46eac26b0e2b80d3b04ba3e0c1`。任务级状态为 **spec compliant + quality Approved，无 findings**；controller 已核对当时 HEAD、ancestry、规格和 Snowflake 状态。Task 3 文档同步本身不重跑测试；whole-branch 状态以 Step 1 的独立 **Ready=Yes** 结果为准，不由该任务级批准推导。

### 真实实现与状态机

- 实际拓扑仍是既有三进程 driver：生产 core_app 服务端、经 remote launcher 启动的正式 `core_app --connect --world-replication` 接收端，以及独立 `test_core_app_net_client combat-projectile-fire-only-reload`。新 CTest 为 `test_core_app_network_remote_projectile_production_reload`，复用同一 lifecycle scenario，使用独立 WORK_DIR；原 production 单发测试及其断言保留。两个连接继续共享同一 User，不是通用多人身份。
- 实现提交只含 `engine/tests/test_core_app_net_client.c`、`engine/tests/test_core_app_remote_projectile_production.cmake`、`engine/CMakeLists.txt`、`engine/tests/test_ci_execution_semantics.cmake` 和 `.github/workflows/ci.yml` 五个测试/配置文件；**没有生产代码变化**。wire、公共 API、生产 CLI、receiver、prediction、damage、reconnect、在飞取消和远端表现均未改。
- fire-only 先发 request sequence=1，用既有 `client_recv()` 与 snapshot processor 等待 level-1 canonical BRPJ RETIRE(projectile=1)。该 RETIRE 只是 30 秒有界的调度完成屏障；fire-only 不创建 manager/store/receiver、不调用 `projectile_process()`、不应用 replica event，也不生成 receiver stats，故它不是接收端证明。level 2 若先于该 RETIRE 到达即失败，不能转写成在飞取消。
- 首发 RETIRE 后才以 snapshot-only 循环等待 level 2，在该代首个 snapshot 建立新的 `first_frame`，再等待该代 25 个实际 fixture frames，随后发送 request sequence=2 并等待 level-2 RETIRE。每代使用自己的 frame 基线，不用 level-1 frame 减 level-2 重置后的 frame。最后才执行既有 peer EOF → server stop → launcher EOF 关闭顺序。
- 新 kernel 每代的 fire/projectile/BRCE transaction 从 1 开始，两个 projectile id 都是 1；request sequence=1→2 仅是 fire-only 连接的每连接去重序号，二者没有混用。

### 实际 GREEN、初始 RED 与变异

生产 integration 实测原单发与 reload **2/2 PASS**。reload 的生产接收端严格观察到 spawn event=1/projectile=1/level=1/active=1 → retire event=4/active=0 → rebaseline level=2/active=0 → spawn event=5/projectile=1/level=2/active=1 → retire event=8/active=0。最终生产统计为 `session=1 level=2`、实际观察到 `applied=203 acks=203`、`rebased=1 need_full=0 errors=0`、spawned/retired=2/2、stale/rejected/overloaded/active=0、projectile level=2、initializations/rebaselines=1/1。**203 只是该次观测值；断言仍捕获 applied/acks，要求相等且至少为 2，不把 203 固定成预期常量。**

服务端实际为 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2`，以及 `accepted=2 rejected=0 duplicates=0 events_sent=8 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=2 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=8 projectile_send_failed=0`。BRCE/BRPJ 的 8/8 是两代、每代两个接收者各一份的双份发送统计，不是生产端重复应用。fire trace 有真实 session-2 welcome，报告精确为 `fire_only session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`；三进程均正常返回 0。

作为证据的初始行为 RED 让 reload driver 暂时调用既有单发模式。该次单发正常完成并关闭，报告 `fire_only session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`，server/receiver/fire-only 都先返回 0；服务端 accepted/events_sent/launched/impacts=1/4/1/1，生产端只有 level-1 event 1/4，随后 rebaseline 到 level 2，没有 event 5/8，最终 spawned/retired=1/1，因此新最终生产 receiver stats 断言 RED。两个更早且 `protocol_errors=1` 的初步尝试不作为 qualifying RED。CI 执行语义另因 workflow 缺 reload 选择及两个 34 计数先 RED，加入选择并改为 35 后 GREEN；macOS 35 仅是配置，不是远端执行。

四项要求变异均实际 RED、SHA-256 精确恢复，并在下一项前重跑 reload **1/1 GREEN**：

1. 只跳过第二次 `combat_send()`：`fire_only_two_requests` 与正常关闭检查失败，`fire_sent=1`；server accepted/events/launched/impacts=1/4/1/1，生产无 event 5/8、spawned/retired=1/1。
2. 实际省略 unbind 与 generation-change bind 两处 `combat_keys` reset，阻止换级 reopen：第二请求确实发出（`fire_sent=2`）但第二 RETIRE 失败；server `accepted=1 rejected=1`，仅四事件和一次 launch/impact，生产无 event 5/8。只删 bind-time `memset` 的校准探针因 unbind 已清 key 而 GREEN，不计入这项变异。
3. 只跳过 `core_app_remote.c` 的生产 projectile receiver rebaseline：fire-only 仍完成两发与两个 RETIRE，生产端把 level-2 projectile id=1 判为 STALE，`projectile_stale=1 errors=1`、进程 REJECTED，无已应用 event 5/8，spawned/retired=1/1。
4. 只在 `break_projectile_replica_rebaseline()` 保留 `largest_projectile_id`：server 接受并完成两发（accepted=2、launches/impacts=2/2），生产端仍把第二代 id=1 判为 STALE，`projectile_stale=1 errors=1` 并 REJECTED，证明重启到 1 的断言能区分该行为。

Task 2 当时精确 focused 已实测 **18/18 PASS**；直接空 trace、零 session 和 usage 参数检查均按要求退出 2。它们不冒充 Task 3 focused rerun。

### Task 3 当前门禁状态

Steps 1–3 已标记完成。Step 1 的 final whole-branch 独立评审返回 **Ready=Yes，zero Critical/Important/Minor**。Step 2 的精确 18 项 focused 复跑为 **18/18 PASS（28.44 秒）**，见 `build-baseline/production-reload-final/01-focused.log`；fuzz-final **36/36 PASS（6.58 秒）**，见 `build-baseline/production-reload-final/02-fuzz.log`。

ASan+UBSan/LSan **14/14 PASS（25.13 秒）**，无 sanitizer/leak 诊断，见 `build-combat-asan/production-reload-final/02-asan-ubsan-lsan.log`。直接 TSan receiver/Session/replica 分别为 **10/10、36/36、10/10**，canonical remote TSan CTest **1/1 PASS（0.28 秒）**；原始日志在 `build-combat-tsan/production-reload-final/`。

默认与 Snowflake-enabled no-tests、完整普通构建和显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。Step 3 的未过滤 CTest 实测 **657 total = 653 executed PASS + 4 个既有 SKIP + 0 FAIL（371.83 秒）**，见 `build-baseline/production-reload-final/07-full-ctest.log`。四个 SKIP 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计 PASS。仓库 naming/source-encoding/CI semantics **3/3 PASS（3.58 秒）**，见 `build-baseline/production-reload-final/08-repo-contracts.log`。默认 no-tests `core_app` 在全量后复建成功，见 `build-baseline/production-reload-final/09-no-tests-after-full.log`；Snowflake-enabled no-tests 此前已通过。

Steps 4–5 已完成。首轮验证提交 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4` 的 crash-build/contract-compat/CTest-config **3/3 PASS（173.26 秒）**，原始输出为 `build-baseline/production-reload-final/10-final-head-contract-218d50f9.log`。推送前远端 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f` 是本地祖先且工作区干净；fast-forward 后远端为 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4`，无强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建 PR。

Step 6 正在执行最终状态事务：最终状态提交不自引用其 SHA；必须在该提交重跑同一三项合同后再 fast-forward，最终 SHA 由最终 `ls-remote` 和交付回复记录。macOS 35 仅为配置。新增 production reload 的 full-process TSan 保持 **NOT RUN（无通过证据）**，原因是已知 Lua `longjmp` 边界；未为制造失败而重跑，不得记为 PASS，也不得外推为全进程 Lua/core_app TSan。新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-RELOAD-001` 只承载本节所述真实生产拓扑证据，不回溯升级任何旧 parity 条目。
