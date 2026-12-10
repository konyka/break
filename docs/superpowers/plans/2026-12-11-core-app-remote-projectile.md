# 生产 core_app BRPJ receiver Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让真实生产 `core_app --connect` 经既有 BreakProjectileSession 接收并应用两代 canonical BRPJ，且拒绝 CSNP 前输入，同时明确 canonical 测试对端不是完整生产服务端组合。

**Architecture:** `CoreAppRemoteClient` 拥有一个本地单上游 BreakSessionManager 和 BreakProjectileSession，首个 BRPJ 在已接受 CSNP 后惰性初始化，实际 envelope 经 manager adapter 同步进入真实 receiver/store。严格更高 CSNP 只 rebaseline，不重开一次性对象；测试 peer 驱动实际生产 CLI，并用 clock-probe reply 做有序处理屏障。

**Tech Stack:** C11、现有 core_app_remote、BreakProjectileSession/Replica、BreakSessionManager、Snowflake TLS/AUTH-v2、CMake/CTest、Clang ASan+UBSan/LSan、GCC TSan；无新依赖。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-11-core-app-remote-projectile-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 从已交付远端 `4637da7f27e953f15216ad0b133229d70daf494c` 继续；规格提交为 `9159dd92`。
- 保留 `.worktrees/cryengine-projectile-remote` detached HEAD 与另一个 worktree；不 reset/rebase 已推送历史，不强推、不合入 master。
- Snowflake 固定 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改或复制源码。
- 实际接收宿主必须是生产 `core_app --connect`；`test_core_app_net_client` 不得冒充生产接收端。测试拓扑只能写成 real production-client/canonical-test-peer loopback。
- 不修改 BRPJ/BRCE 字节、消息 id、生产协议或公共 receiver API；本地 manager 的认证推进只是 dispatch 适配。
- World-only 客户端不分配 projectile receiver；原 remote auth/world 的字段、计数与断言不变。
- 不在本切片实现双 combat 连接、真实生产服务端组合、远端实体/Launch、客户端伤害、预测、在飞取消、自动重连或跨连接反重放。
- 先取得真实生产 CLI 行为 RED，再实现。两项生产变异实际 RED 后精确恢复并重跑 GREEN，不提交已知 RED 中间状态。
- 文档只记录实际结果；动态 Cry、跨机、真实 GPU、实体平台、远端 CI 和全进程 Lua/core_app TSan 不外推。

---

### Task 1: canonical 测试对端、真实生产 CLI 合同与 RED

**Files:**
- Modify: `engine/tests/test_core_app_remote_peer.c`
- Create: `engine/tests/test_core_app_remote_projectile.cmake`
- Modify: `engine/tests/test_core_app_remote_launch.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/tests/test_ci_execution_semantics.cmake:373-413`
- Modify: `.github/workflows/ci.yml`（既有 Snowflake macOS 选择式）

**Interfaces:**
- Consumes: 现有 `peer_handshake_and_auth()`、`peer_send_full()`、`peer_send()`、canonical `break_projectile_replica_encode()` 和生产 remote launcher。
- Produces: peer `projectile`/`projectile_before_snapshot` 模式、`test_core_app_network_remote_projectile` 和可供 Task 2 变绿的真实生产 CLI 验收。

- [x] **Step 1: 给测试 peer 加 canonical BRPJ 与 snapshot/barrier helper**

新增内部 helper，所有事件用真实 encoder，不手工拼 88 字节：

```c
static bool peer_send_snapshot(RemoteTestPeer *peer, u64 level, u64 frame) {
    CoreAppSnapshot snapshot;
    u8 payload[CORE_APP_SNAPSHOT_HEADER_BYTES];
    usize payload_size = 0u;
    memset(&snapshot, 0, sizeof(snapshot));
    snapshot.schema_hash = core_app_snapshot_schema_hash();
    snapshot.level_generation = level;
    snapshot.frame_id = frame;
    return core_app_snapshot_encode(&snapshot, payload, sizeof(payload), &payload_size) ==
               CORE_APP_SNAPSHOT_OK &&
           peer_send(peer, CORE_APP_SNAPSHOT_MESSAGE_ID,
                     CORE_APP_SNAPSHOT_PROTOCOL_VERSION, payload, payload_size);
}

static bool peer_send_projectile(RemoteTestPeer *peer, u8 kind, u64 event_id,
                                 u64 projectile_id, u64 level) {
    BreakProjectileReplicaEvent event;
    u8 payload[BREAK_PROJECTILE_WIRE_BYTES];
    memset(&event, 0, sizeof(event));
    event.kind = kind;
    event.event_id = event_id;
    event.projectile_id = projectile_id;
    event.level_generation = level;
    if (kind == BREAK_PROJECTILE_REPLICA_SPAWN) {
        event.owner_id = 1u;
        event.weapon_id = 1u;
        event.initial_position.e[0] = 1.0f;
        event.initial_position.e[1] = 2.0f;
        event.initial_position.e[2] = 3.0f;
        event.initial_direction.e[0] = 1.0f;
    } else {
        event.retirement = BREAK_PROJECTILE_RETIRE_IMPACT;
    }
    return break_projectile_replica_encode(&event, payload, sizeof(payload)) ==
               BREAK_PROJECTILE_WIRE_OK &&
           peer_send(peer, BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA,
                     BREAK_PROJECTILE_WIRE_VERSION, payload, sizeof(payload));
}
```

`projectile_before_snapshot` 在 welcome 后直接发送 SPAWN(event=1,id=1,level=1)，成功 flush 后正常关闭。`projectile` 执行以下真实顺序：

```c
bool ok = peer_send_snapshot(&peer, 1u, 1u) && peer_send_full(&peer);
BreakNetEnvelope ack;
if (ok) {
    ok = peer_next(&peer, &ack) &&
         ack.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
}
ok = ok && peer_send_projectile(&peer, BREAK_PROJECTILE_REPLICA_SPAWN, 1u, 1u, 1u);
ok = ok && peer_send_projectile(&peer, BREAK_PROJECTILE_REPLICA_RETIRE, 2u, 1u, 1u);
ok = ok && peer_send_snapshot(&peer, 2u, 2u);
ok = ok && peer_send_projectile(&peer, BREAK_PROJECTILE_REPLICA_SPAWN, 3u, 1u, 2u);
ok = ok && peer_send_projectile(&peer, BREAK_PROJECTILE_REPLICA_RETIRE, 4u, 1u, 2u);
```

随后发送 `CoreAppClockProbe {CORE_APP_CLOCK_PROBE_REQUEST, SnowNowMonotonicUs(), 0u, 0u}`，用 `core_app_clock_probe_encode()` 编码，等真实 reply，校验 message id、version 1、kind=REPLY 和相同 t0。只有 reply 到达才正常关闭；该 barrier 不是 BRPJ ACK。

在两个新模式的 CLI 布尔识别、合法性、usage 和 dispatch 中注册，不改变既有八个 peer mode。`test_core_app_remote_peer` 追加链接 `break_projectile_replica`。

- [x] **Step 2: 写专用双用例 CMake driver**

`test_core_app_remote_projectile.cmake` 要求 `CORE_APP REMOTE_PEER WORK_DIR TLS_CERT TLS_KEY`。复用既有 launcher，并发现 peer 与实际生产 CLI：

```cmake
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/projectile.port"
            "${TLS_CERT}" "${TLS_KEY}" projectile
    COMMAND "${CMAKE_COMMAND}"
            -DCORE_APP=${CORE_APP}
            -DPORT_FILE=${WORK_DIR}/projectile.port
            -DCA_FILE=${TLS_CERT}
            -DTRACE_FILE=${WORK_DIR}/production-projectile.trace
            -P ${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_launch.cmake
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
```

launcher 增加可选 `EXPECTED_RC`，未定义时为 0，保持现有调用不变：

```cmake
if(NOT DEFINED EXPECTED_RC)
    set(EXPECTED_RC 0)
endif()
# execute_process 后把原来的非零判断改为：
if(NOT client_rc EQUAL EXPECTED_RC)
    message(FATAL_ERROR
        "production remote core_app: rc=${client_rc} expected=${EXPECTED_RC}\n${client_out}\n${client_err}")
endif()
```

正常用例要求 peer/client 均 0，读取 `production-projectile.trace`，按文本位置严格排序并断言：

```text
event=network_client_projectile kind=spawn event_id=1 projectile=1 level=1 active=1
event=network_client_projectile kind=retire event_id=2 projectile=1 level=1 active=0
event=network_client_projectile_rebaseline level=2 active=0
event=network_client_projectile kind=spawn event_id=3 projectile=1 level=2 active=1
event=network_client_projectile kind=retire event_id=4 projectile=1 level=2 active=0
```

最终 stats 必须精确包含：

```text
event=network_client_stats session=1 level=1 snapshot=[1-9][0-9]* tick=1 applied=1 rebased=1 acks=1 need_full=0 errors=0 entities=1 projectile_spawned=2 projectile_retired=2 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=2 projectile_initializations=1 projectile_rebaselines=1
```

实测夹具修正：既有 `peer_send_full()` 的 World snapshot ID 是非零内容 hash，本次实际为 `9089082597983675954`。因此只把该无关字段改为上面的非零 matcher；所有 BRPJ 事件、九项 projectile 统计及其它原 stats 值仍逐字精确匹配，不修改生产 snapshot 语义。

另跑 `projectile_before_snapshot`，向 launcher 传 `EXPECTED_RC=2`（`run_remote_client()` 对运行失败的实际退出码）。要求 peer=0、生产 CLI=2，最终 stats 必须包含 `applied=0`、`errors=1`，且所有 projectile 计数、active、level、initializations、rebaselines 为 0；不得把当前旧实现的 CLOSED 当作正确错误。两个用例的 port 文件均须清理。

- [x] **Step 3: 注册 CTest，并先让 CI 注册合同 RED**

在 `engine/CMakeLists.txt` 的 remote auth/world 附近新增唯一 `test_core_app_network_remote_projectile`，传入新 driver 需要的参数，标签为 `network;snowflake;core_app;combat`，TIMEOUT 180。

先在 `test_ci_execution_semantics.cmake` 的 remote_test foreach 加入该测试，并把 `Total Tests: 32` 和 `0 tests failed out of 32` 改为 33。运行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_ci_execution_semantics$'
```

Expected: 因 workflow 尚无 remote projectile 而 RED。随后把它加入 `.github/workflows/ci.yml` 既有 Snowflake 正则，并将两个 32 计数改为 33，重跑 GREEN。这里只证明 CI 注册覆盖。

- [x] **Step 4: 构建测试夹具并取得真实生产行为 RED**

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_projectile$'
```

Expected: 夹具构建成功、真实 TLS/AUTH-v2 和 World full 正常完成；当前生产 `remote_dispatch()` 忽略 BRPJ，正常用例因缺少 projectile 事件/统计而 RED。早期用例在当前实现下必须是 `errors=0`，因此也不能满足预期 `errors=1`。若只是构建或注册错误，先修夹具，不能冒充行为 RED。此 RED 不单独提交。

---

### Task 2: 生产 receiver 初始化、应用、换代与 GREEN

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.h`
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/CMakeLists.txt`
- Modify: Task 1 的测试文件仅限已证明的夹具问题

**Interfaces:**
- Consumes: Task 1 的真实 RED、既有 receiver/manager API 和 canonical 测试序列。
- Produces: 生产 receiver 所有权、dispatch/rebaseline、只读 stats/trace 和正确销毁；不增加生产 CLI 选项或公共 receiver API。

- [x] **Step 1: 加入生产状态与内部统计刷新**

在 `CoreAppRemoteStats` 尾部追加九个 `u64` 字段，顺序为 spawned、retired、stale、rejected、overloaded、active、level、initializations、rebaselines。在 `CoreAppRemoteClient` 追加：

```c
    BreakSessionManager *projectile_manager;
    BreakProjectileSession *projectile_receiver;
```

新增内部 `remote_projectile_refresh(CoreAppRemoteClient *client)`：没有 receiver 时清五个 Session 计数和 active；有 receiver 时调用 `break_projectile_session_stats()` 与既有 `active_count()`，把结果复制到 `client->stats.projectile_*`。active 的 u32 查询结果转换到 u64；查询失败返回 `BREAK_RUNTIME_FAILED`。宿主自己维护 level/init/rebaseline，不能从常量生成。

每次 dispatch/rebaseline 后（包括失败结果）以及 run 收尾都刷新；公开 `core_app_remote_stats()` 仍只复制 stats 和既有 buffer 长度，不在 void getter 隐藏查询失败。

- [x] **Step 2: 实现惰性单上游初始化与真实 dispatch**

新增 `remote_projectile_initialize()`，完整路径为：

```c
    BreakProjectileSessionConfig receiver_config = {
        BREAK_PROJECTILE_REPLICA_MAX_CAPACITY, client->accepted_level
    };
    BreakSessionConfig manager_config = {0};
    client->projectile_receiver = break_projectile_session_create(&receiver_config);
    client->projectile_manager = break_session_manager_create(&manager_config);
    BreakConnectionKey key = client->stats.session_id;
    bool ready = client->projectile_receiver && client->projectile_manager &&
            break_projectile_session_attach(client->projectile_receiver,
                                            client->projectile_manager) &&
            break_session_manager_bind(client->projectile_manager, key) &&
            break_session_manager_begin_auth(client->projectile_manager, key) &&
            break_session_manager_auth_succeeded(client->projectile_manager, key) &&
            break_projectile_session_open(client->projectile_receiver, key);
```

要求没有既有 manager/receiver、welcome session 非零、accepted level 非零。创建失败返回 OOM，其它阶段失败返回 FAILED；失败按 manager→receiver 清理并恢复 NULL，init 计数不增加。完整成功后设置 `stats.projectile_level=accepted_level` 并递增 `projectile_initializations`。

新增 `remote_projectile_envelope()`：BRPJ 早于 CSNP 时 `protocol_errors++` 并返回 REJECTED；否则必要时初始化。构造真实 borrowed event：

```c
    BreakNetEvent inbound;
    memset(&inbound, 0, sizeof(inbound));
    inbound.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    inbound.connection_key = client->stats.session_id;
    inbound.message.message_id = envelope->message_id;
    inbound.message.protocol_version = envelope->protocol_version;
    inbound.message.sequence = envelope->sequence;
    inbound.message.data = (void *)envelope->payload;
    inbound.message.size = envelope->payload_size;
    bool applied = break_session_manager_apply_adapter_event(
        client->projectile_manager, &inbound);
```

同时检查 applied 和 `break_projectile_session_last_result()==BREAK_PROJECTILE_REPLICA_OK`。STALE/OVERLOAD/INVALID/false 都刷新真实统计、增加 protocol_errors 并返回 REJECTED。成功后仅以 canonical decoder 重读事件用于 trace，不再次 apply；写：

```text
COREAPPTRACE version=1 event=network_client_projectile kind=spawn|retire event_id=<u64> projectile=<u64> level=<u64> active=<u64>
```

decode、active 查询或 trace 写失败返回对应错误。最后把该分支接入 `remote_dispatch()`，不能改变其它消息 fallthrough。

- [x] **Step 3: 接入严格更高 CSNP 的 rebaseline 与销毁**

在 `remote_core_snapshot()` 的既有 `snapshot->level_generation > accepted_level` 分支中，World rebaseline 成功后、更新 `accepted_level` 和 pending replay 前：

```c
    if (client->projectile_receiver) {
        if (!break_projectile_session_rebaseline(
                client->projectile_receiver, snapshot->level_generation)) {
            return BREAK_RUNTIME_FAILED;
        }
        client->stats.projectile_rebaselines++;
        client->stats.projectile_level = snapshot->level_generation;
        if (remote_projectile_refresh(client) != BREAK_RUNTIME_OK ||
            client->stats.projectile_active != 0u) {
            return BREAK_RUNTIME_FAILED;
        }
        if (client->trace &&
            break_trace_core_app_fprintf(
                client->trace,
                "COREAPPTRACE version=1 event=network_client_projectile_rebaseline"
                " level=%llu active=%llu\n",
                (unsigned long long)snapshot->level_generation,
                (unsigned long long)client->stats.projectile_active) < 0) {
            return BREAK_RUNTIME_FAILED;
        }
    }
```

写 `COREAPPTRACE version=1 event=network_client_projectile_rebaseline level=<u64> active=<u64>`。trace/refresh/active 非零均失败；不重置 init 或 Session 统计。World/projectile 不假装拥有跨资源回滚，第二调用失败进入 terminal failed。

在 `core_app_remote_run()` 的最终 stats trace 前刷新，并把规格中的九个字段按顺序追加到原 `entities` 后；原字段不动。trace 或刷新失败保持既有错误传播。

在 `core_app_remote_destroy()` 的 World/TLS/socket 清理前先销毁 manager，再销毁 receiver，并清指针。销毁失败标记 failed，不使用已释放对象。target-limited run 返回不得 close/reset receiver。

生产 `core_app_remote` 和 `core_app_remote_test` 都链接 `break_projectile_session`；test peer 链接 `break_projectile_replica`。

- [x] **Step 4: 跑真实 GREEN 与两项生产变异**

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_projectile$'
```

Expected: 正常与早期负向用例均满足 Task 1，CTest 1/1 PASS。

分别临时：

1. 跳过 `remote_dispatch()` 的 BRPJ 分支：正常用例必须因缺事件/统计 RED，恢复后 GREEN。
2. 跳过 CSNP 中的 projectile rebaseline：第二代 id=1 在真实 store 中 STALE，生产 CLI 非零或 driver RED，恢复后 GREEN。

每项保存原始 RED 输出，精确恢复并重跑，不删除断言，不留下变异或日志到 git。

- [x] **Step 5: focused 回归并提交**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_core_app_network_combat_projectile_lifecycle|test_core_app_combat|test_core_app_net_transport|test_break_combat_session|test_break_projectile_session|test_break_projectile_replica|test_break_net_registry|test_break_combat_wire|test_public_api_cpp20|test_ci_execution_semantics)$'
```

Expected: **16/16 PASS**。确认真实生产 CLI、早期错误、事件顺序、两代 id/event、level 分离、统计和销毁均由实际证据覆盖。检查 `git diff --check` 后提交：

```bash
git add engine/apps/core_app/core_app_remote.h \
  engine/apps/core_app/core_app_remote.c \
  engine/tests/test_core_app_remote_peer.c \
  engine/tests/test_core_app_remote_launch.cmake \
  engine/tests/test_core_app_remote_projectile.cmake \
  engine/CMakeLists.txt engine/tests/test_ci_execution_semantics.cmake \
  .github/workflows/ci.yml
git commit -m "feat(core_app): receive projectile replicas in production client"
```

Tasks 1–2 共用一个 TDD 闭环，不创建已知 RED 的中间提交。

**Tasks 1–2 实际完成记录（2026-12-11）：** 实现提交为 `f69bbbfa820c97c108abdbe3fbb451a3e7038658`。真实生产 `core_app --connect --world-replication` 由 canonical `test_core_app_remote_peer` 驱动，拓扑只记为 real production-client/canonical-test-peer Linux loopback；不是生产服务端/生产客户端组合。receiver 在 welcome+非零 CSNP 后惰性初始化，本地 manager 仅作单上游 dispatch 适配，一次性 open 不在换代时重用。严格更高 CSNP 在 World rebaseline 后、accepted level/pending replay 更新前 rebaseline projectile；target-limited run 不 close/reset，destroy 在 World/TLS/socket 前按 manager→receiver 清理。九个统计字段来自真实 Session/active 查询和宿主 level/init/rebaseline 状态，dispatch/rebaseline 失败与 run 收尾均刷新。

实际验收为专用 CTest **1/1 PASS**，含正常与 CSNP 前早期拒绝两个用例。正常顺序精确为 spawn 1/1/1/active=1、retire 2/1/1/active=0、rebaseline level=2/active=0、spawn 3/1/2/active=1、retire 4/1/2/active=0；最终 spawned/retired=2/2，stale/rejected/overloaded/active=0，projectile_level=2，initializations/rebaselines=1/1，而 World `level=1 applied=1 rebased=1 acks=1 errors=0 entities=1`。早期用例 CLI=2、peer=0、`applied=0 errors=1` 且九个 projectile 字段全零；两个 port 文件均清理。clock reply 只是有序处理屏障，不是 BRPJ ACK。

实际 TDD 为 CI selection 0/1→1/1、生产初始缺 BRPJ 行为 0/1→实现后 1/1；两项生产变异分别删除 dispatch 和 rebaseline，都取得真实 RED，SHA-256 精确恢复后均 1/1 GREEN。16 项 focused 实测 **16/16 PASS（28.27 秒）**。macOS Snowflake 选择式为 **33** 项注册配置，没有远端 macOS 运行证据。新增 parity id 为 `CRY-NETWORK-REMOTE-PROJECTILE-001`，证据只为 **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback**，不回溯升级旧条目。

Tasks 1–2 规格/质量评审已通过。Task 3 whole-branch 独立评审已返回：无 Critical/Important，唯一原 **Deferred Minor** 已由修复提交 `ffe48ee984f54689f1ff86f1543d50a974be5404` 关闭；`test_core_app_remote_launch.cmake` 的无条件 `World run passed` 已改为中性 `production core_app remote exited with expected rc=${client_rc}`，不改变 EXPECTED_RC 行为或任何测试断言。修复波复跑真实 `test_core_app_network_remote_projectile` 与既有 `test_core_app_network_remote_world`，各 **1/1 PASS**；随后 parent 已完成 Task 3 Steps 1–2。Steps 1–5 已完成：验证提交 `230d0461eed48135204e4f3c2388c2991f061a2b` 的最终 HEAD **3/3** 合同通过（166.62 秒）并已 fast-forward；CI **NOT RUN**、PR 为 `[]`。Step 6 执行最终状态事务；最终状态提交不自引用自身 SHA，须重跑同一合同后再 fast-forward，最终 SHA 由最终远端输出和交付回复记录。

---

### Task 3: 文档、独立评审、完整门禁与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-11-core-app-remote-projectile-design.md`
- Modify: `docs/superpowers/plans/2026-12-11-core-app-remote-projectile.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Produces: `CRY-NETWORK-REMOTE-PROJECTILE-001` 的生产客户端/canonical 对端证据，不回溯升级旧条目。

- [x] **Step 1: 同步事实并做 whole-branch 独立评审**

记录真实生产 CLI、惰性初始化、本地 manager 适配、一次性 open、严格更高 CSNP rebaseline、诊断刷新、销毁、双用例和精确计数。明确真实生产服务端组合仍受单 combat slot 前置约束，不能把 canonical peer 写成它。

调用 `superpowers:requesting-code-review`，评审 `4637da7f27e953f15216ad0b133229d70daf494c..HEAD` 的完整实际差异及文档。Critical/Important 必须先 RED 再修复并 scoped 复审；Minor 记录并由终审分诊，不静默丢弃。

- [x] **Step 2: focused、全部 fuzz、no-tests 与 sanitizer**

运行 Task 2 的精确 16 项 focused，再执行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_net_client test_break_projectile_session test_break_combat_session \
  test_break_net_registry test_break_projectile_replica test_public_api_cpp20 \
  fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_combat_projectile_lifecycle|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_break_projectile_session|test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20|fuzz_projectile_replica_smoke)$'
cmake --build build-combat-tsan --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_break_projectile_session test_break_combat_session test_break_projectile_replica
./build-combat-tsan/test_break_projectile_session
./build-combat-tsan/test_break_combat_session
./build-combat-tsan/test_break_projectile_replica
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-combat-tsan \
  --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_projectile$'
```

实际结果为 focused **16/16 PASS（28.31 秒）**、全部 fuzz **36/36 PASS（6.70 秒）**、ASan+UBSan/LSan **12/12 PASS（24.28 秒）**；TSan 直接 receiver/Session/replica **10/10、35/35、10/10**，真实生产 remote projectile TSan **1/1 PASS（0.28 秒）**，均无诊断。默认与 Snowflake-enabled no-tests `core_app` 构建均通过。原始日志在本机 `build-baseline/remote-projectile-final/`、`build-combat-asan/remote-projectile-final/` 和 `build-combat-tsan/remote-projectile-final/`。再构建默认 no-tests 和带真实 remote 的 no-tests：

```bash
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
cmake -S engine -B build-baseline/remote-projectile-no-tests \
  -DENGINE_BUILD_TESTS=OFF -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-baseline/remote-projectile-no-tests --parallel 3 --target core_app
```

不新增私有脚本。ASan/TSan 的特定 remote 回路不得外推为全进程 Lua/core_app、实体平台或所有配置通过。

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

实际未过滤 CTest 为 **655 项 = 651 PASS + 4 个既有 SKIP + 0 FAIL（372.49 秒）**，fuzz 已独立实测 **36/36 PASS（6.70 秒）**。四个 skip 为 D3D12 dependency gate 与三个 core_app NM 能力合同，不计 PASS。完整普通构建、显式 fuzz targets 和全量后 no-tests 复建均成功；命名、源码编码、CI 执行语义合同 **3/3 PASS（3.62 秒）**，`git diff --check` 通过。macOS Snowflake 配置为 33 项，不把配置当成远端通过，远端执行仍是 PENDING。

- [x] **Step 4: 验证提交和最终 HEAD 合同**

提交八份文档：

```bash
git add docs/superpowers/specs/2026-12-11-core-app-remote-projectile-design.md \
  docs/superpowers/plans/2026-12-11-core-app-remote-projectile.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record production projectile receiver verification"
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS；文档再次改变 HEAD 时重跑同一命令。

实际：验证提交 `230d0461eed48135204e4f3c2388c2991f061a2b` 的最终 HEAD 合同 **3/3 PASS（166.62 秒）**。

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

实际：推送前远端为 `4637da7f27e953f15216ad0b133229d70daf494c`，仍是本地祖先且工作区干净；fast-forward 后远端为 `230d0461eed48135204e4f3c2388c2991f061a2b`。Actions 为空，CI **NOT RUN**；PR 为 `[]`。没有强推、master 合并或自动建 PR。

- [x] **Step 6: 最终状态文档事务**

记录首轮完整 SHA、CI/PR。最终状态提交不自引用其 SHA；对该提交重跑最终 HEAD 合同并 fast-forward 推送，最终 SHA 由 `ls-remote` 和交付回复记录。保留两个 worktree，不合入 master，长期 CryENGINE parity 继续 active。

## 计划自审记录

- 规格 §1–2 的生产宿主、单上游适配、非生产服务端组合边界由 Task 1 的真实 CLI 拓扑和 Task 2 的宿主实现落实。
- 规格 §3 的惰性初始化、早期拒绝、真实 dispatch、严格更高 rebaseline、run 边界由 Task 2 Steps 1–3 与双用例覆盖。
- 规格 §4 的九个只读字段、trace、失败传播和 manager→receiver 销毁由 Task 2 的明确状态与调用点覆盖。
- 规格 §5 的两代 id/event、World 可见 level 与 projectile level 分离、clock barrier、双进程退出由 Task 1 的精确 driver 覆盖。
- 规格 §6 的真实行为 RED、CI 32→33、两项生产变异、655 项全量、sanitizer/no-tests 和远端事务均有对应命令与预期。
- 类型一致：Session 五计数与公开新增字段为 u64，active API 查询为 u32 后转 u64；`BreakNetEvent.message.data` 是同步借用；init/rebaseline/level 由宿主计数，不伪造成 Session 新 API。
- 当前全量基线 654 和前序独立客户端结果只用于推导/回归基线，不能冒充本切片已执行结果。
