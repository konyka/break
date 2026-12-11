# core_app 生产 BRPJ 组合回路 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在受控双连接场景中，让真实 core_app 服务端经独立 fire-only 端发射一发弹丸，并由实际生产 `core_app --connect` 接收 SPAWN/RETIRE，同时验证双接收者发布计数。

**Architecture:** core_app combat 容量从 1 改为 2，删除重复的 scalar 单连接守卫，既有 BreakCombatSession 保持每连接授权/replay/FIFO/close 和 fan-out。新增 fire-only 测试客户端以服务端 clock-offset 样本作为接收端进度条件；专用 CTest 并发真实服务端、生产接收端和开火端。

**Tech Stack:** C11、core_app combat/net transport/remote、BreakCombatSession、BreakProjectileSession、Snowflake TLS/AUTH-v2、CMake/CTest、Clang ASan+UBSan/LSan、GCC TSan；无新依赖。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-11-core-app-projectile-production-loopback-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 从已交付远端 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a` 继续；规格提交为 `45f4a9e2`。
- 保留当前 detached worktree 与所有 sibling worktree；不 reset/rebase、不强推、不合入 master。
- Snowflake 固定 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改或复制源码。
- 两连接在本切片中共享本地 User；不实现通用多人身份、不同 Actor 分配、客户端伤害/死亡、远端表现/Launch、预测、在飞取消或自动重连。
- 实际接收端必须是生产 `core_app --connect`；fire-only `test_core_app_net_client` 不得初始化自己的 receiver 或冒充接收证据。
- 不改 BRPJ/BRCE 字节、消息 id、生产协议、公共 API 或生产 CLI；READY 只使用既有服务端已 flush 的 clock-offset trace。
- 原普通/drop/lifecycle、remote auth/world/projectile 的精确行为和报告不回归；只有明确列出的第二连接旧合同可修改。
- 先取得真实第二连接拒绝/无弹丸 RED，再实现；三项生产变异实际 RED 后精确恢复并重跑 GREEN，不提交已知 RED。
- 文档只记录实际结果；动态 Cry、跨机、真实 GPU、实体平台、远端 CI 和全进程 Lua/core_app TSan 不外推。

---

### Task 1: 双连接表征、fire-only 客户端、三进程合同与 RED

**Files:**
- Modify: `engine/tests/test_break_combat_session.c`
- Modify: `engine/tests/test_core_app_combat.c`
- Modify: `engine/tests/test_core_app_net_transport.c`
- Modify: `engine/tests/test_core_app_net_client.c`
- Create: `engine/tests/test_core_app_remote_projectile_production.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`
- Modify: `.github/workflows/ci.yml`

**Interfaces:**
- Consumes: 既有 Session `deliver()`/fixture、core_app combat/transport 测试、net client `combat_aim()`/`combat_send()`、remote launcher。
- Produces: `combat-projectile-fire-only`、`test_core_app_network_remote_projectile_production` 和真实旧实现 RED。

- [x] **Step 1: 加强既有 Session 的双连接表征**

在 `test_break_combat_session.c` 新增一个 TEST，使用既有 `fixture_init_projectile_replica()`、`authenticate_connection()`、`deliver()` 和 `break_combat_session_pump_at()`：

```c
TEST(two_connections_have_independent_replay_and_projectile_identity) {
    Fixture fixture;
    if (!fixture_init_projectile_replica(&fixture, 4u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(authenticate_connection(fixture.manager, 12u));
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(break_combat_session_open(fixture.session, 12u, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_TRUE(deliver(&fixture, 12u, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(&fixture, 8u, 1u, 16666667u), 2u);
    ASSERT_EQ(target_health(&fixture), 86);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[0].projectile_id, 1u);
    ASSERT_EQ(fixture.replicas.values[1].projectile_id, 2u);
    ASSERT_EQ(fixture.replicas.values[0].owner_id, fixture.shooter_id);
    ASSERT_EQ(fixture.replicas.values[1].owner_id, fixture.shooter_id);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 2u);
    ASSERT_EQ(stats.projectiles_launched, 2u);
    ASSERT_TRUE(break_combat_session_close(fixture.session, CONNECTION));
    ASSERT_TRUE(deliver(&fixture, 12u, 2u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump_at(&fixture, 8u, 2u, 33333334u), 1u);
    ASSERT_EQ(fixture.replicas.count, 3u);
    ASSERT_EQ(fixture.replicas.values[2].projectile_id, 3u);
    fixture_destroy(&fixture);
}
```

该测试在当前库上应通过，是组合行为表征，不为制造 RED 而改生产库。运行 `./build-baseline/test_break_combat_session`，记录实际分项数从 35 变为 36。

- [x] **Step 2: 有意更新两个旧单连接合同并取得 focused RED**

在 `test_core_app_combat.c` 的既有第二连接块：

1. 第二连接 open 改为 `ASSERT_TRUE`；重复 open 保持 `ASSERT_FALSE`。
2. 对第三 key 执行既有 manager bind/begin_auth/auth_succeeded，并要求第三 open 失败。
3. close 第一连接后，第二连接重复 open 仍失败，证明没有清掉第二槽；随后重开第一连接成功，关闭第二连接，再保留原后续 unbind/open 流程。

在 `test_core_app_net_transport.c:738-743`，把第二连接的 `BREAK_SESSION_CLOSING` 改为 `BREAK_SESSION_AUTHENTICATED`；健康、既有 accepted/events_sent 和其它断言不变。

在生产改动前运行：

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_combat_session test_core_app_combat test_core_app_net_transport
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^(test_break_combat_session|test_core_app_combat|test_core_app_net_transport)$'
```

Expected: Session 表征通过；两个旧生产合同因第二连接仍被拒绝而 RED。记录真实断言，不在此状态提交。

- [x] **Step 3: 实现 fire-only 的 READY、snapshot、单次发射与正常关闭**

在 `test_core_app_net_client.c` 增加严格非零十进制解析：

```c
static bool parse_nonzero_u64(const char *text, u64 *out) {
    if (!text || !*text || !out) return false;
    u64 value = 0u;
    for (const unsigned char *p = (const unsigned char *)text; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        u32 digit = (u32)(*p - '0');
        if (value > (UINT64_MAX - digit) / 10u) return false;
        value = value * 10u + digit;
    }
    if (value == 0u) return false;
    *out = value;
    return true;
}
```

新增 `wait_receiver_clock_offset(path, session)`：用 1 KiB 行缓冲追加读取文件，查找由 `snprintf()` 形成的精确 `event=network_clock_offset session=<id> ` 和 `samples=4`。条件未出现时做短暂 `nanosleep()` 后重读，但总 deadline 为 30 秒；条件驱动不是固定 sleep 猜测。不得修改或截断服务端 trace。

新增 fire-only snapshot helper：只解码/校验 CSNP 并更新 `CombatClient.snapshot/has_snapshot`，不调用 `combat_process()`，不访问 AspectPeer。等待首个 snapshot 后再等待实际 frame_id 增加 25；所有接收用 `client_recv()`，错误和超时计入 protocol_errors，BRPJ/BRCE/Aspect 仅丢弃。

`scenario_combat_projectile_fire_only(server_trace, receiver_session)`：

1. 先等接收端 clock-offset，再 `client_open()/client_auth()`。
2. 等首个 CSNP 与 25 个实际 fixture frames，调用 `check_welcome()`。
3. 用既有 `combat_send(&client, 1u, false)` 发一次，记录真实 fire_sent。
4. 发射后继续 `client_recv()`，让公共路径响应 clock probe；直到正常关闭或 deadline。只有 fire_sent=1 时才接受关闭，记录 closed。
5. 输出 `fire_only session=<u64> fire_sent=<u32> closed=<u32> protocol_errors=<u32>`，不得输出 receiver 统计。

CLI 形式固定为：

```text
test_core_app_net_client PORT_FILE REPORT_FILE combat-projectile-fire-only SERVER_TRACE RECEIVER_SESSION [--trace PATH]
```

更新布尔识别、trace 下重识别、参数合法性、usage、dispatch 和文件头注释；不改变现有模式。无效参数退出 2。

- [x] **Step 4: 添加三进程专用 CTest 与 CI 合同**

新 driver 要求 `CORE_APP NET_CLIENT ASSET_DIR SCENARIO WORK_DIR TLS_CERT TLS_KEY`，并发现：

```cmake
set(REMOTE_TEST_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}")
set(ENV{CORE_APP_TEST_PSK} "${good_psk}")
execute_process(
    COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
        --assets "${ASSET_DIR}" --scenario "${SCENARIO}"
        --trace "${WORK_DIR}/server.trace"
        --network --bind 127.0.0.1:0 --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
        --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/server.port"
        --net-poll-ms 1 --world-replication --aspect-replication --combat --combat-projectile
    COMMAND "${CMAKE_COMMAND}"
        -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
        -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/production.trace
        -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    COMMAND "${CMAKE_COMMAND}" -E env "CORE_APP_TEST_PSK=${good_psk}"
        "${NET_CLIENT}" "${WORK_DIR}/server.port" "${WORK_DIR}/fire.report"
        combat-projectile-fire-only "${WORK_DIR}/server.trace" 1
        --trace "${WORK_DIR}/fire.trace"
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 180)
unset(ENV{CORE_APP_TEST_PSK})
```

`good_psk` 使用现有测试值且不写入文档/报告。新 driver 必须验证：

- server、remote launcher、fire-only 都返回 0；port 文件清理；
- 生产 stats `session=1`、errors=0、applied=acks 且大于 0、spawned/retired=1/1、active/stale/rejected/overloaded=0、level=1、initializations=1、rebaselines=0；
- 生产事件按位置依次为 SPAWN event=1/id=1/level=1/active=1 与 RETIRE event=4/active=0；
- fire report `session=2 fire_sent=1 closed=1 protocol_errors=0`；
- server 有两个不同非零 authenticated/welcome session，`opened=2 closed=2 authenticated=2`、`session_welcomes_sent=2`；
- `network_combat_stats accepted=1 rejected=0 duplicates=0 events_sent=4 send_failed=0`，`projectiles_launched=1 projectile_impacts=1`，`projectile_events_sent=4 projectile_send_failed=0`，其余既有错误/blocked/expired 为零。

在 `engine/CMakeLists.txt` 的 remote projectile 后注册唯一新 CTest，传入上述参数和既有 `core_app_network_loopback.scenario`，标签 `network;snowflake;core_app;combat`，TIMEOUT 180。

先把新测试加入 `test_ci_execution_semantics.cmake` 的 remote_test foreach，并把 33 两个计数改为 34；运行 `test_ci_execution_semantics` 取得缺失 workflow 项 RED。然后更新 `.github/workflows/ci.yml` 的正则与两个计数为 34，再跑 GREEN。

- [x] **Step 5: 取得真实生产组合 RED**

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_net_client test_core_app_remote_driver test_core_app_remote_peer
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_projectile_production$'
```

Expected: 真实服务端和生产接收端正常完成，接收端已经产生 clock-offset；旧生产单连接守卫关闭第二开火端，fire_sent=0 或开火端失败，服务端无 launched/impact，生产端无 BRPJ，CTest RED。不得把构建/未知 CLI 当成行为 RED。若 READY 在 1500 quit 前不可达，先依据实际 trace 定位并修正 driver/夹具，不删除 READY 或最终断言。

---

### Task 2: 生产双连接实现、变异与 GREEN

**Files:**
- Modify: `engine/apps/core_app/core_app_combat.c`
- Modify: Task 1 的测试/驱动文件仅限已证明的夹具问题

**Interfaces:**
- Consumes: Task 1 的真实 RED 和既有 Session 双连接能力。
- Produces: 受控双连接生产服务端与真实组合 GREEN；无公共签名或协议变化。

- [x] **Step 1: 移除两个独立单连接限制**

在 `core_app_combat.c`：

```c
config.max_connections = 2u;
```

删除 `runtime->connection` 字段。`core_app_combat_open()` 不再执行第二连接 scalar guard或保存 key，直接返回：

```c
return break_combat_session_open(runtime->session, connection, runtime->user);
```

`core_app_combat_close()` 直接调用 `break_combat_session_close()`；`core_app_combat_unbind()` 不再清 scalar。不得改变两个连接共享 `runtime->user` 的事实，也不得在 transport 中添加第二套连接表。

- [x] **Step 2: 跑直接合同和真实组合 GREEN**

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_net_client test_core_app_combat test_core_app_net_transport \
  test_break_combat_session test_core_app_remote_driver test_core_app_remote_peer
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile_production|test_break_combat_session|test_core_app_combat|test_core_app_net_transport)$'
```

Expected: **4/4 PASS**；新组合满足全部精确计数，Session 为 36 个直接分项，两个旧合同使用新双连接预期。

- [x] **Step 3: 三项生产变异与精确恢复**

分别临时执行并保存原始日志：

1. 仅把 `config.max_connections` 改回 1：组合和直接合同必须 RED。
2. 仅恢复 scalar `runtime->connection` 字段及旧第二连接 open guard/赋值/close 清理：同一行为必须 RED。
3. 仅在既有 `break_combat_session_publish_projectile_all()` 的首次成功发送后提前 break：生产接收事件和/或 server `projectile_events_sent=4` 必须 RED；不得改 driver 求绿。

每项精确恢复后重跑组合 GREEN。恢复可用保存的 SHA-256 校验；最终 `git diff` 不得含变异。

- [x] **Step 4: focused 回归并提交**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_core_app_network_combat_projectile_lifecycle|test_core_app_combat|test_core_app_net_transport|test_break_combat_session|test_break_projectile_session|test_break_projectile_replica|test_break_net_registry|test_break_combat_wire|test_public_api_cpp20|test_ci_execution_semantics)$'
```

Expected: **17/17 PASS**。检查 `git diff --check`，然后提交：

```bash
git add engine/apps/core_app/core_app_combat.c \
  engine/tests/test_break_combat_session.c engine/tests/test_core_app_combat.c \
  engine/tests/test_core_app_net_transport.c engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_remote_projectile_production.cmake \
  engine/CMakeLists.txt engine/tests/test_ci_execution_semantics.cmake \
  .github/workflows/ci.yml
git commit -m "feat(core_app): prove production projectile loopback"
```

Tasks 1–2 共用一个 TDD 闭环，不创建已知 RED 的中间提交。

---

### Task 3: 文档、独立评审、完整门禁与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-11-core-app-projectile-production-loopback-design.md`
- Modify: `docs/superpowers/plans/2026-12-11-core-app-projectile-production-loopback.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Produces: `CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001` 的真实生产服务端/生产客户端证据，不回溯升级旧条目。

- [x] **Step 1: 同步事实并做 whole-branch 独立评审**

记录双连接共享 User 的边界、删除双守卫、Session 表征、READY 条件、三进程拓扑、精确双份统计、旧合同变更和三项变异。不得把 fire-only 当作接收端或把共享 User 写成通用多人身份。

调用 `superpowers:requesting-code-review`，评审 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a..HEAD` 的完整实际差异及文档。Critical/Important 必须先 RED 再修复并 scoped 复审；Minor 记录并由终审分诊。

八份文档已同步。最终 whole-branch 评审无 Critical/Important；null-open、非 EOF 分类和 peer-close 措辞三项 Minor 由 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 修复，scoped reviewer 全部标记 ADDRESSED，无残余发现，因此 Step 1 已勾选。

- [x] **Step 2: focused、全部 fuzz、no-tests 与 sanitizer**

运行 Task 2 的精确 17 项 focused，再执行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_net_client test_break_projectile_session test_break_combat_session \
  test_break_net_registry test_break_projectile_replica test_public_api_cpp20 \
  fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_combat_projectile_lifecycle|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_break_projectile_session|test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20|fuzz_projectile_replica_smoke)$'
cmake --build build-combat-tsan --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_net_client test_break_projectile_session test_break_combat_session \
  test_break_projectile_replica
./build-combat-tsan/test_break_projectile_session
./build-combat-tsan/test_break_combat_session
./build-combat-tsan/test_break_projectile_replica
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-combat-tsan \
  --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile)$'
```

预期 ASan **13 项**，TSan 两条真实 remote 回路 **2 项**；以实际输出为准。再执行：

```bash
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
cmake --build build-baseline/remote-projectile-no-tests --parallel 3 --target core_app
```

第二棵既有 Snowflake-enabled no-tests 树缺 target/配置时，先普通 `cmake -S engine -B build-baseline/remote-projectile-no-tests -DENGINE_BUILD_TESTS=OFF -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake`，不新增脚本。

Step 2 的勾选表示上述门禁已执行并有实际记录，不表示所有 TSan 进程通过：focused **17/17（29.57 秒）**、fuzz **36/36（6.71 秒）**、ASan+UBSan/LSan **13/13（23.95 秒）**、两种 no-tests 均通过；直接 TSan 和 canonical remote TSan 通过，但真实 production-server/production-client TSan 因 server Lua longjmp/exit 66 在 READY 前中止，明确为 **NOT RUN（无通过证据）**，不是 BRPJ 断言失败或 SKIP/PASS。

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

新增一个 CTest 后，未过滤 CTest 实测 **656 = 652 个执行 PASS + 4 个既有 SKIP + 0 FAIL（372.63 秒）**，skip 不计 PASS。四个 SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同。36 个 fuzz 已在 Step 2 实测 **36/36 PASS（6.71 秒）**；仓库命名/源码编码/CI 执行语义 **3/3 PASS（3.60 秒）**。macOS Snowflake 配置为 34 项，不把配置当成远端通过。

- [x] **Step 4: 验证提交和最终 HEAD 合同**

```bash
git add docs/superpowers/specs/2026-12-11-core-app-projectile-production-loopback-design.md \
  docs/superpowers/plans/2026-12-11-core-app-projectile-production-loopback.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record production projectile loopback verification"
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS；文档再次改变 HEAD 时重跑同一命令。

实际首轮验证提交为 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b`，crash-build/contract-compat/CTest-config **3/3 PASS（166.44 秒）**，见 `build-baseline/production-loopback-final/14-final-head-contract-11883279.log`。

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

实际推送前远端为 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a`，仍是本地祖先且工作区干净；fast-forward 后 `origin/cryengine-behavior-parity` 为 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b`，没有强推或 master 合并。Actions 列表为空，CI **NOT RUN**；PR 查询为 `[]`，没有创建 PR。macOS Snowflake 34 项仅为配置。

- [ ] **Step 6: 最终状态文档事务（执行中）**

已记录首轮完整 SHA `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b`、3/3（166.44 秒）合同、fast-forward 远端收据以及 CI NOT RUN/PR `[]`。当前八份文档正在执行最终状态事务；最终状态提交不自引用其 SHA，必须对该提交重跑同一 crash-build/contract-compat/CTest-config 三项合同后再 fast-forward 推送，最终完整 SHA 由最终 `ls-remote` 和交付回复记录。保留所有 worktree，不合入 master，长期 CryENGINE parity 继续 active。

## 计划自审记录

- 规格 §1–3 的双守卫、共享 User、既有 Session fan-out 和旧合同变更由 Task 1 Steps 1–2 与 Task 2 Step 1 覆盖。
- 规格 §4 的 fire-only、clock-offset READY、snapshot-only 25 帧、单次 BRCF 和关闭语义由 Task 1 Step 3 的实际 helper/CLI 落实。
- 规格 §5 的三进程、两个会话、event 1→4、双份 4/4 和最终统计由 Task 1 Step 4 的专用 driver 覆盖。
- 规格 §6 的真实 RED、CI 33→34、三项生产变异、17 项 focused、sanitizer/no-tests、656 项全量和远端事务均有对应步骤。
- 类型一致：request sequence 每连接独立，projectile/fire id 来自共享 kernel；receiver 只应用 BRPJ，不把 BRCE/Aspect 当作已集成。
- 只有明确两个旧断言可改；库表征在当前实现应通过，生产双连接与组合 RED 不得由编译/注册问题冒充。


## Tasks 1–2 实际完成记录（2026-12-11）

Tasks 1–2 已作为一个 TDD 闭环完成，实现提交为 `7b7661900861912e6099ef26fb64a12f3f33c34a`，评审修复提交为 `d18439fa52e8a43a67706595632912c1940c7867`。任务级规格/质量评审及修复后的 scoped 复审已通过；Task 3 最终 whole-branch 与 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 修复复审结果另记于下文。完整原始证据归属 `.superpowers/sdd/2026-12-11-core-app-projectile-production-loopback/task-2-report.md` 和 `production-loopback-final/` 日志，本次文档同步未重跑。

- **实际生产修改**：`config.max_connections=2`，删除 scalar `runtime->connection` 及 open/close/unbind 的单连接状态；两个连接受控共享 `runtime->user`，request sequence/replay、FIFO 和 close 各自独立，projectile/fire id 则来自共享 kernel，且表征中的两次发射取得不同 id。它不是通用多人身份。基础 null/zero close guard 因真实非 combat transport 路径保留，未恢复 scalar 行为；`break_combat_session.c` 无最终差异。
- **表征与计划示例修正**：Session 双连接表征证明同序号请求不会跨连接误判、两个 projectile/fire id 不同、单连接 close 不影响另一连接，直接结果 **36/36 PASS**。计划片段实际调用需传 `fixture.session` 而非 `&fixture`；`pump_at()` launch 时 health=100，damage 在后续 `advance()` 才发生，因此测试采用 100，而不是为不一致的 86 示例修改库。
- **旧合同变化**：`test_core_app_combat` 的第二 open 改为成功，保留重复/第三连接拒绝与独立 close/reopen；`test_core_app_net_transport` 第二 session 改为 AUTHENTICATED。除此之外的普通/drop/lifecycle、remote 早期拒绝及单连接计数未改。
- **fire-only 实际行为**：等待接收端精确 clock-offset `samples=4` 后才建立第二 TLS/AUTH-v2 连接；只接收/校验 CSNP，等待首帧后的 25 个实际 fixture frames，以既有 `combat_aim()`/`combat_send()` 发一次 BRCF。它不调用 `combat_process()`，不初始化 AspectPeer/projectile receiver，也不应用 BRPJ/BRCE/Aspect/World，不能充当接收端。
- **评审后的输入与关闭**：25 帧差值先拒绝 frame 回退，实际检查 `100→99` 拒绝和 `100→125` 接受；空 `SERVER_TRACE`、零/负数/非数字/溢出 session 均退出 2。观察到 fire socket 对端关闭/EOF并等待 server `runtime_stopped` 后，再以有界 `poll()`/`read()` 直接 drain launcher stdin 至真实 EOF，成功报告必须有 `launcher_eof=1`。

### 实际 RED/GREEN 与变异

1. 旧生产合同的 deliberate focused RED 为 **1/3 PASS**：Session 通过，combat 第二 open=false，transport 第二 session=CLOSING。断言提前返回造成的后续清理级联不是额外生产失败。
2. CI 注册先因缺 production test 和 34 计数 RED，配置补齐后 1/1 GREEN。macOS Snowflake **34** 仅为配置。
3. 有效旧生产三角色 RED 中 server/receiver=0/0、fire-only=1，第二连接无 welcome，`fire_only session=0 fire_sent=0 closed=1 protocol_errors=1`；server welcomes=1，combat/projectile 接受、事件和发射/命中均为 0，生产 receiver 无 BRPJ。更早一次尝试的 receiver SIGPIPE 是测试关闭竞态，只修测试等待，没有放宽断言。
4. GREEN 调试保留 event 4 和全部精确统计：只把 fire-only trace poll 从 20 ms 调为 1 ms，以在实际移动离开有效区域前开火；基础 null/zero guard 修复真实非 combat close 崩溃；最终直接 EOF 同步消除 launcher 最终状态写入与 fire-only 退出之间的竞态。
5. 仅把 max connections 改为 1 的变异使直接/transport/production 三组 RED、Session 保持 GREEN，整体 **3/4 FAILED**，恢复后 **4/4 PASS**。仅恢复 scalar guard 的变异同样 **3/4 FAILED** 且 `fire_sent=0`，精确恢复后 **4/4 PASS**。仅让 BRPJ 广播在首个成功接收者后 break 的变异使 production 以 `projectile_events_sent=2` 而非 4 RED，恢复后 production+Session **2/2 PASS**。每项均有 SHA-256 恢复校验，无变异提交。

### 精确最终观测

三个测试角色是生产 core_app 服务端、经既有 launcher 启动的正式生产 `core_app --connect` 接收端和独立 fire-only。生产 session=1、fire-only session=2，两个不同 session 均 authenticated/welcomed。生产接收端顺序为 BRPJ SPAWN event=1/projectile=1/level=1/active=1，随后 RETIRE event=4/active=0；中间 BRCE SHOT/DAMAGE 为 event 2/3。

服务端精确为 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=1 rejected=0 duplicates=0 events_sent=4 send_failed=0 projectiles_launched=1 projectile_impacts=1 projectile_events_sent=4 projectile_send_failed=0`，aspect/bind/tick、blocked/expired/projectile errors 均为 0。生产接收端 `errors=0`、World `applied=acks>0`，`spawned=1 retired=1 active=0 stale=0 rejected=0 overloaded=0 level=1 initializations=1 rebaselines=0`。fire-only 最终为 `session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`。BRCE/BRPJ 的 4/4 分别是两个接收者的双份发送计数。

初始精确 17 项 focused 在评审修复前为 **17/17 PASS、0 FAIL（29.28 秒）**。后续评审确认并修复 launcher EOF Important 与 frame 下溢、空路径两个 Minor：新检查先 RED，实现后 production **1/1 PASS**；skip-EOF 变异以 `launcher_eof=0` RED，恢复后 1/1 GREEN；错误 PSK 拒绝路径也达到 `launcher_eof=1`。覆盖修复的后续集合为 **8/8 PASS、0 FAIL（22.75 秒）**。两个集合并列保留，不能把 8/8 写成初次 17/17 或本次 Task 3 的复跑。

新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001`，证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不回溯升级任何旧 parity 条目，也不把共享 User 或 fire-only 扩大成通用多人/完整客户端能力。

## Task 3 当前执行状态（2026-12-11）

- **Step 1 已完成**：八份文档同步；最终 whole-branch 无 Critical/Important，null-open、非 EOF 分类和 peer-close 措辞三个 Minor 由 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 修复，scoped reviewer 全部 ADDRESSED，无残余发现。
- **最终代码 focused**：direct/production/remote **6/6 PASS（7.17 秒）**，精确 17 项复跑 **17/17 PASS、0 FAIL（29.57 秒）**。此前 17/17（29.28 秒）和 fix-only 8/8（22.75 秒）保留为不同历史运行。
- **Step 2 已执行**：fuzz-final **36/36 PASS（6.71 秒）**；ASan+UBSan/LSan **13/13 PASS（23.95 秒）**，无 sanitizer/leak 诊断；两种 no-tests 构建通过。
- **TSan 边界**：直接 receiver/Session/replica 为 **10/10、36/36、10/10**，canonical production-client/canonical-peer CTest 为 **1/1 PASS（0.27 秒）**。真实 production-server/production-client TSan 为 **NOT RUN（无通过证据）**：GCC 16 与新 Clang 23.1.6 树均在 server Lua `longjmp` 以 `can't find longjmp buf`、exit 66 中止于 receiver READY 前；不是 BRPJ 断言失败、SKIP 或 PASS，不宣称所有本地 sanitizer/全进程 Lua/core_app 通过。
- **Step 3 已完成**：完整普通构建和显式 fuzz targets 通过，仅有既有 Lua `tmpnam` 警告；未过滤 CTest **656 = 652 个执行 PASS + 4 个既有 SKIP + 0 FAIL（372.63 秒）**，四个 SKIP 为 D3D12 dependency gate 与三个 core_app NM 能力合同，skip 不计 PASS。仓库命名/源码编码/CI 语义 **3/3 PASS（3.60 秒）**，默认 no-tests `core_app` 在全量后复建成功，Snowflake-enabled no-tests 已通过，`git diff --check` 通过，因此 Step 3 已勾选。
- **Steps 4–5 已完成，Step 6 执行中**：首轮验证提交 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b` 的三项合同 **3/3 PASS（166.44 秒）**；远端由祖先 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a` fast-forward 到该 SHA，推送前工作区干净，无强推/master 合并。Actions 为空、CI NOT RUN，PR=`[]`。当前最终状态文档提交不预写自身 SHA，须在其自身 HEAD 重跑同三项合同后再 fast-forward；最终 SHA 仅由最终 `ls-remote` 和交付回复记录。macOS Snowflake 34 项仅为选择配置。
