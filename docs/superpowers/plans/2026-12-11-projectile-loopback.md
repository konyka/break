# core_app BRPJ 生产发布与真实 Snowflake 接收回路 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在现有真实 TLS/AUTH-v2 core_app 弹丸回路中实际发送、接收并应用 BRPJ，验证字段、跨流顺序、退役和最终空镜像，同时保持既有战斗行为。

**Architecture:** core_app 只在 projectile 模式配置既有 typed producer，并使用既有显式 publisher。独立 raw-socket 客户端把真实 envelope 交给真实 Session manager/receiver/store；不实现第二套 transport、不直接写 store、不创建远端实体。

**Tech Stack:** C11、core_app、BreakCombatSession、BreakProjectileSession、Snowflake TLS/AUTH-v2、CMake/CTest、Clang ASan+UBSan/LSan、适用 GCC TSan；无新依赖。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-11-projectile-loopback-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 从 `b4054a1a886561f731bc710dcfab3ac483726140` 继续；规格提交为 `cd6d0c7904a788da6c280818fca9d467ba5b11b2`。
- 保留外部管理 `.worktrees/cryengine-projectile-remote` detached HEAD 和另一个 worktree；不 reset/rebase 已推送历史，不强推、不合入 master。
- Snowflake 固定 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改或复制源码。
- 既有 BRCE 字节、战斗/伤害/死亡、重复请求和离线 non-network trace 断言不得弱化。
- 非 projectile 的 core_app 不分配 BRPJ event id、不新增 BRPJ 流量。hitscan 和默认 off 不需要 receiver。
- 独立客户端必须先取得真实初始快照/健康/session welcome，再建立本地 manager/receiver；本地认证适配不得冒充生产客户端 transport。
- 只允许生产 core_app 服务端 + 独立测试客户端的真实 loopback 证据；不包含远端实体/表现、位置复制、预测、ACK/重试或远端 Launch。
- 先取得缺 BRPJ 的真实 RED，再写生产实现。变异实际 RED 后精确恢复并重跑。
- 文档只记录实际结果；动态 Cry、跨机、真实 GPU、实体平台和全进程 Lua/core_app TSan 保持未完成。

---

### Task 1: 独立客户端 receiver 适配与真实回路 RED

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c:1489-1900`
- Modify: `engine/tests/test_core_app_network.cmake:1221-1252`
- Modify: `engine/CMakeLists.txt:6547-6557`

**Interfaces:**
- Consumes: 既有 `BreakProjectileSession`、`BreakSessionManager`、`BreakNetEnvelope`、`BreakNetEvent` 和真实 raw socket。
- Produces: 两个现有 CTest 对真实 BRPJ 的新验收，不增加 CTest 数量。

- [x] **Step 1: 在 CombatClient 中加入真实 receiver 所有权和请求/spawn 对照状态**

追加以下字段，保持现有字段可用：

```c
    BreakSessionManager *replica_manager;
    BreakProjectileSession *replica_session;
    bool expect_replicas;
    BreakCombatFireRequest last_request;
    bool has_last_request;
    u64 last_spawn_event_id;
    u64 last_spawn_projectile_id;
    bool has_last_spawn;
    u64 expected_lethal_transaction;
    u64 allowed_post_death_transaction;
```

在 projectile 场景的任何请求前，分别用 `lethal_sequence` 和 `lethal_sequence + 1u` 设置 `expected_lethal_transaction` 与 `allowed_post_death_transaction`。在 `combat_send` 中，成功 `combat_aim` 后、第一次 `client_send` 前保存完整 request 并设置 `has_last_request=true`。重复 request 不创建第二份预期弹丸。

- [x] **Step 2: 实现真实 manager/receiver 的测试客户端初始化和销毁**

加入以下 helper；不得用固定伪 connection 或 mock 替代真实 welcome 的 session id：

```c
static bool projectile_receiver_init(CombatClient *client) {
    if (!client->has_snapshot || client->connection.session_id == 0u || client->expect_replicas) {
        return false;
    }
    BreakProjectileSessionConfig receiver_config = {
        BREAK_PROJECTILE_REPLICA_MAX_CAPACITY, client->snapshot.level_generation
    };
    client->replica_session = break_projectile_session_create(&receiver_config);
    BreakSessionConfig manager_config = {0};
    client->replica_manager = break_session_manager_create(&manager_config);
    BreakConnectionKey key = client->connection.session_id;
    bool ready = client->replica_session && client->replica_manager &&
                 break_projectile_session_attach(client->replica_session,
                                                 client->replica_manager) &&
                 break_session_manager_bind(client->replica_manager, key) &&
                 break_session_manager_begin_auth(client->replica_manager, key) &&
                 break_session_manager_auth_succeeded(client->replica_manager, key) &&
                 break_projectile_session_open(client->replica_session, key);
    if (!ready) return false;
    client->expect_replicas = true;
    return true;
}

static bool projectile_receiver_destroy(CombatClient *client) {
    break_session_manager_destroy(client->replica_manager);
    client->replica_manager = NULL;
    bool destroyed = true;
    if (client->replica_session) {
        destroyed = break_projectile_session_destroy(client->replica_session) ==
                    BREAK_PROJECTILE_REPLICA_OK;
        if (!destroyed) client->protocol_errors++;
        client->replica_session = NULL;
    }
    client->expect_replicas = false;
    return destroyed;
}
```

初始化失败由调用方用 `check(false, "projectile_receiver_init")` 记录并跳到统一清理。部分初始化由上述 destroy 完整处理，manager 始终先于 receiver 销毁。两个 projectile 场景在 raw `client_close` 后调用 `check(projectile_receiver_destroy(&client), "projectile_receiver_destroy")`，再释放 aspect peer；销毁失败必须直接影响测试结果，不能只改一个已写完的报告字段。

在两个 projectile 场景中，初始健康/session welcome/有效 snapshot 成功后、首帧等待和首发请求前调用 initializer。hitscan/default-off 不调用。

- [x] **Step 3: 将真实 socket envelope 注入真实 manager/receiver**

新增 `projectile_process`，由 `combat_process` 在 message id 为 `BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA` 时调用，然后立即返回。核心路径为：

```c
static void projectile_process(CombatClient *client, const BreakNetEnvelope *env) {
    if (!client->expect_replicas || !client->replica_manager) {
        client->protocol_errors++;
        return;
    }
    BreakProjectileReplicaEvent event;
    if (env->protocol_version != BREAK_PROJECTILE_WIRE_VERSION ||
        break_projectile_replica_decode((const u8 *)env->payload,
                                        env->payload_size, &event) != BREAK_PROJECTILE_WIRE_OK) {
        client->protocol_errors++;
        return;
    }
    BreakNetEvent inbound;
    memset(&inbound, 0, sizeof(inbound));
    inbound.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    inbound.connection_key = client->connection.session_id;
    inbound.message.message_id = env->message_id;
    inbound.message.protocol_version = env->protocol_version;
    inbound.message.sequence = env->sequence;
    inbound.message.data = (void *)env->payload;
    inbound.message.size = env->payload_size;
    if (!break_session_manager_apply_adapter_event(client->replica_manager, &inbound) ||
        break_projectile_session_last_result(client->replica_session) !=
            BREAK_PROJECTILE_REPLICA_OK) {
        client->protocol_errors++;
        return;
    }
    if (client->last_event_id != 0u && event.event_id <= client->last_event_id) {
        client->protocol_errors++;
        return;
    }
    client->last_event_id = event.event_id;
}
```

不要保留 payload 到调用之后，不调用 `break_projectile_replica_apply`，不释放借用的 payload。

SPAWN 必须检查：owner 等于 `break_aspect_aoi_id(client->peer.handles[0])`、host=0、weapon=1、level 等于 snapshot level、projectile/event 非零、position/direction 与 `last_request` 的原始 Vec3 分量一致。随后记录 `last_spawn_projectile_id/event_id` 并设置 `has_last_spawn=true`。

RETIRE 必须检查 `has_last_spawn`、匹配 projectile id，且当前两场景 retirement=IMPACT；处理后清除 `has_last_spawn`。不得补填 RETIRE 的 owner 或其它出生负载。普通弹丸在 RETIRE 前必须满足 `last_damage_transaction == last_spawn_projectile_id`；预期致死弹丸还必须满足 `death_transaction == last_spawn_projectile_id` 且 `death_level == snapshot.level_generation`。只有明确的 post-death 请求可以在没有新匹配 DAMAGE 时退役：projectile id 必须等于 `allowed_post_death_transaction`，last damage/death transaction 必须保持为 `expected_lethal_transaction`，且 `death_events == 1u`。不得加入通用无伤害例外，任何违例都增加 protocol_errors。

BRCE SHOT 在 `expect_replicas` 时必须额外满足：存在最近 SPAWN、其 projectile id 等于 SHOT transaction、其 event id 小于 SHOT event id。现有 BRCE 的严格 event 高水位检查保留，BRPJ 与 BRCE 共享该观察高水位。高水位本身不证明 RETIRE 的 DAMAGE/DEATH 前置顺序，必须保留上述 transaction/level 检查。

- [x] **Step 4: 让完成条件真正等待 BRPJ 退役**

新增：

```c
static bool projectile_replicas_done(const CombatClient *client, u32 shots) {
    if (!client->expect_replicas) return true;
    if (!client->replica_session) return false;
    BreakProjectileSessionStats stats;
    break_projectile_session_stats(client->replica_session, &stats);
    u32 active = UINT32_MAX;
    if (break_projectile_replica_active_count(
            break_projectile_session_store(client->replica_session), &active) !=
        BREAK_PROJECTILE_REPLICA_OK) return false;
    return stats.spawned == shots && stats.retired == shots &&
           stats.stale == 0u && stats.rejected == 0u && stats.overloaded == 0u &&
           active == 0u;
}
```

`combat_done` 和 `combat_expect` 的最终结果都必须附加 `projectile_replicas_done(client, shots)`；不能因为 protocol_errors 或计数超限的 early-exit 而误报通过。`combat_wait_shot` 还须要求 receiver spawned 等于目标 SHOT 数且 `has_last_spawn`，但不要求此刻已退役。

重复请求不得增加 spawned/retired；最终 RETIRE 未收到时不能提前完成。hitscan 的 `expect_replicas=false` 保持原完成条件。

- [x] **Step 5: 写入真实报告与 driver 新断言**

在两个 projectile 场景的现有报告行尾追加真实 receiver/store 值：

```text
projectile_spawned=<u64> projectile_retired=<u64> projectile_stale=<u64>
projectile_rejected=<u64> projectile_overloaded=<u64> projectile_active=<u32>
```

不得用预期值直接打印。若 stats/count 查询失败，增加 protocol_errors，不伪造零。

`test_core_app_network.cmake` 保留旧报告前缀，并新增精确匹配：

```cmake
# combat_projectile：报告另含 spawned=16、retired=16、active=0
# combat_projectile_drop：报告另含 spawned=21、retired=21、active=0
# 两者 stale/rejected/overloaded 均为 0
```

用实际完整正则在两个 MODE 分支中逐项检查这些值，不依赖客户端进程自行打印预期。原伤害、死亡、delayed_hits、quiet_frames、duplicates 和离线对比检查保留。

CMake 给现有 `test_core_app_net_client` 链接 `break_projectile_session`；不创建新测试目标、不修改 CI fuzz 列表。

- [x] **Step 6: 在未接线 core_app 上取得真实 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_net_client test_break_projectile_session
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_network_combat_projectile(_drop)?$'
```

Expected: 编译链接成功，但生产 core_app 尚未配置 `emit_projectile`；真实回路因没有 SPAWN/RETIRE、receiver 计数不足或新报告字段不满足而 RED。保存实际失败日志，不把旧 BRCE 通过当成新测试通过。

- [x] **Step 7: 自审测试适配，不提交误导性 GREEN**

检查真实 socket、真实 manager/receiver/store 都在路径上，初始化和销毁顺序正确，hitscan 没有 BRPJ 前提。此步保持 RED 现场可供 Task 2 修复，不提交或推送。

---

### Task 2: core_app producer、生产 trace 与真实回路 GREEN

**Files:**
- Modify: `engine/apps/core_app/core_app_combat.c:496-615`
- Modify: `engine/apps/core_app/core_app_net_transport.c:4328-4345`
- Modify: `engine/tests/test_core_app_net_client.c`（仅修复 Task 1 已验证的适配错误）
- Modify: `engine/tests/test_core_app_network.cmake`

**Interfaces:**
- Consumes: Task 1 的真实 RED。
- Produces: 生产 projectile 回调和 `network_combat_stats` 尾部 `projectile_events_sent/projectile_send_failed`。

- [x] **Step 1: 接入 core_app 的可选 typed producer**

在 `core_app_combat.c` 增加：

```c
static void runtime_emit_projectile(void *user, const BreakProjectileReplicaEvent *event) {
    CoreAppCombatRuntime *runtime = (CoreAppCombatRuntime *)user;
    (void)break_combat_session_publish_projectile_all(runtime->session, event);
}
```

创建 Session config 时，只有 `runtime->transport.projectile` 才设置该回调及 user；其它模式保持 NULL。既有 BRCE `runtime_emit` 不变，不在回调中修改 World 或回滚权威状态。

- [x] **Step 2: 追加真实生产统计**

在 `network_combat_stats` 的既有 `projectile_errors` 后、换行前追加：

```c
" projectile_events_sent=%" PRIu64 " projectile_send_failed=%" PRIu64 "\n"
```

参数来自 `combat.session.projectile_events_sent` 和 `projectile_send_failed`。既有字段值和顺序不变，非 projectile 的新字段为零。

driver 在两个 projectile 分支中继续匹配旧字段，并额外要求：

```text
combat_projectile：projectile_events_sent=32 projectile_send_failed=0
combat_projectile_drop：projectile_events_sent=42 projectile_send_failed=0
```

这些值不得由客户端预期或硬编码生产 trace 伪造；必须来自真实 Session 统计。

- [x] **Step 3: 重跑真实回路至 GREEN**

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_net_client test_break_combat_session test_break_projectile_session
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_network_combat_projectile(_drop)?$'
```

Expected: 两条现有真实 TLS/AUTH-v2 回路 GREEN；普通场景 accepted=16、SPAWN/RETIRE=16/16、active=0、BRPJ sent=32；drop 场景 accepted=21、SPAWN/RETIRE=21/21、active=0、BRPJ sent=42。旧战斗值和离线对比不变。

若失败，先定位是 producer、socket、manager 适配、字段/顺序还是完成条件，不用删除断言获得 GREEN。

- [x] **Step 4: 回归 hitscan、receiver 和既有 Session**

Run:

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_core_app_combat|test_core_app_net_transport|test_break_combat_session|test_break_projectile_session|test_break_projectile_replica|test_public_api_cpp20)$'
```

Expected: 9/9 PASS；hitscan/default-off 没有 BRPJ 前提，原有 receiver/Session 测试不回归。

- [x] **Step 5: 三项真实生产变异**

分别临时：

1. 不设置 core_app 的 `emit_projectile`，真实 projectile 回路必须因缺 BRPJ 而 RED。
2. 在 `runtime_emit_projectile` 中跳过 RETIRE，真实回路必须因 retired 不足或 active 非零而 RED。
3. 在 `BreakCombatSession::complete_projectile` 中把 `emit_projectile_retire` 移到 `emit_impact` 前，真实回路必须因 RETIRE 先于匹配 DAMAGE/可选 DEATH 而 RED。不得改变最终生产顺序。

每项精确恢复后重跑两条回路 GREEN。不得把旧的库级变异报告冒充这三项真实回路证据。

- [x] **Step 6: 提交生产接线**

```bash
git add engine/apps/core_app/core_app_combat.c \
  engine/apps/core_app/core_app_net_transport.c \
  engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_network.cmake engine/CMakeLists.txt
git commit -m "feat(core_app): replicate projectile events over Snowflake"
```

执行记录：Tasks 1–2 作为一个 TDD 闭环由 `a74da4b0a72ec5652987f12d3177037c1e056010` 交付，没有提交中间 RED。未接线 core_app 上两条真实回路均因缺 BRPJ 而 RED；生产接入后普通回路为 accepted=16、16 次 SPAWN/RETIRE、服务端 sent=32，drop 为 accepted=21、21/21、sent=42，两者 failed=0，stale/rejected/overloaded/active/protocol_errors 均为 0。省略回调与跳过 RETIRE 两项生产变异均 RED，hash 校验精确恢复后 GREEN。主实现复验 focused **9/9**（23.22 秒），controller 独立复验同为 **9/9**（22.89 秒）；任务级独立规格与质量评审通过，无 Critical/Important/Minor。whole-branch 最终评审、完整门禁、最终 HEAD 合同和远端交付仍由 Task 3 后续步骤完成；本切片未新增 CTest，既有 653 总数不是本切片 fresh final-gate 结果。

---

### Task 3: 文档、独立评审、完整门禁与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-11-projectile-loopback-design.md`
- Modify: `docs/superpowers/plans/2026-12-11-projectile-loopback.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Produces: `CRY-NETWORK-PROJECTILE-LOOPBACK-001`，证据为 source-derived + unit + real production-server/independent-client loopback；不声称完整生产客户端。

- [x] **Step 1: 同步事实并做 whole-branch 独立评审**

记录 core_app 的可选 producer、真实 trace 新字段、独立客户端的 manager 适配、字段/跨流高水位、最终镜像和两条实际报告。明确本地 manager 认证适配不是生产客户端 transport，receiver 换代没有在此新增场景，无远端实体或 Launch。

调用 `superpowers:requesting-code-review`，评审 `b4054a1a886561f731bc710dcfab3ac483726140..HEAD` 的完整实际差异。Critical/Important 必须先 RED 再修复并 scoped 复审；Minor 记录并由终审分诊，不静默丢弃。

执行记录：whole-branch 终审发现 RETIRE 前置顺序漏洞和 hitscan 新计数未锁定；`bd6ba271cbcf9df4e141d37c7a229be74b6eb38a` 增加匹配 DAMAGE/DEATH 与唯一 post-death 例外，并加入真实重排变异。两条回路在 RETIRE 重排时均 RED，精确恢复后 GREEN；hitscan 零计数尾部已由 driver 锁定。scoped 复审两项均 ADDRESSED，无开放发现；controller focused **9/9**（23.03 秒）。没有 deferred 缺陷。

- [x] **Step 2: focused、全部 fuzz、no-tests 与 sanitizer**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_projectile_session|test_break_combat_session|test_break_projectile_replica|test_break_net_registry|test_break_combat_wire|test_core_app_combat|test_core_app_net_transport|test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_public_api_cpp20|test_ci_execution_semantics)$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  core_app test_core_app_net_client test_break_projectile_session \
  test_break_combat_session test_break_net_registry test_break_projectile_replica \
  test_public_api_cpp20 fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_break_projectile_session|test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20|fuzz_projectile_replica_smoke)$'
cmake --build build-combat-tsan --parallel 3 --target \
  test_break_projectile_session test_break_combat_session test_break_projectile_replica
./build-combat-tsan/test_break_projectile_session
./build-combat-tsan/test_break_combat_session
./build-combat-tsan/test_break_projectile_replica
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
```

记录实际选择数量、时间和诊断。ASan 真实回路不外推为实体平台；TSan 直接库测试不外推为全进程 Lua/core_app TSan。若既有树缺 target，先普通 `cmake -S engine -B <tree>`，不新增私有脚本。

- [x] **Step 3: 完整构建、全量和仓库合同**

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

没有新增 CTest 时推导仍为 **653 = 649 PASS + 4 个既有 SKIP + 0 FAIL**，fuzz 为 36；以实际输出为准，不把 skip 计为 PASS。

执行记录：focused **12/12**（23.14 秒），全部 fuzz **36/36**（6.70 秒）；ASan+UBSan/LSan **8/8**（24.30 秒），包括两条真实 BRPJ 回路，无 sanitizer/leak 诊断。TSan 直接 receiver **10/10**、Session **35/35**、BRPJ **10/10**，无 TSan 诊断。no-tests `core_app` 在全量前后构建成功。完整普通构建及显式 fuzz target 成功；未过滤 CTest 实测 **653 项 = 649 PASS + 4 个既有条件 SKIP + 0 FAIL**（365.80 秒），门禁链退出码为 0。skip 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计执行 PASS。命名/编码/CI 执行语义 **3/3 PASS**（3.55 秒），`git diff --check` 通过；只有既有 Lua `tmpnam` 链接警告。

- [x] **Step 4: 验证提交和最终 HEAD 合同**

```bash
git add docs/superpowers/specs/2026-12-11-projectile-loopback-design.md \
  docs/superpowers/plans/2026-12-11-projectile-loopback.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record projectile loopback verification"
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

- [x] **Step 6: 最终状态文档事务**

记录首轮完整 SHA、CI/PR。最终状态提交不自引用其 SHA；对该提交重跑最终 HEAD 合同并 fast-forward 推送，最终 SHA 由 `ls-remote` 和交付回复记录。保留两个 worktree，不合入 master，长期 CryENGINE parity 继续 active。

执行记录：验证提交 `aafc1ba113495a783349663e978b49e0938c8c1e` 的最终 HEAD 合同 **3/3 PASS**（175.63 秒）。推送前远端为 `b4054a1a886561f731bc710dcfab3ac483726140`，推送后 `ls-remote` 返回验证提交；首轮 Actions 为空、PR 为 `[]`，所以 CI 为 NOT RUN，不是 PASS。最终状态提交不自引用 SHA，其完整值由最终 `ls-remote` 与交付回复提供。

## 计划自审记录

- 规格 §1–3 的真实 core_app/独立客户端方案由 Global Constraints、Task 1 和 Task 2 落实，没有第二套 transport 或直接 store 写入。
- 规格 §4 的可选 producer 和真实统计由 Task 2 落实；非 projectile 不产生 BRPJ。
- 规格 §5 的 welcome/session id、真实 socket 到 manager/receiver、字段、跨流高水位、RETIRE 前置检查和销毁顺序由 Task 1 的实际 helper 与断言落实。
- 规格 §6 的完成条件、重复请求、报告和两条精确场景由 Task 1/2 落实；hitscan 不要求 BRPJ。
- 规格 §7 的真实 RED、三项生产变异、sanitizer、全量和远端事务由 Task 1–3 覆盖。
- 类型一致：Vec3 使用 `.e[]`；Session id 转为既有 `BreakConnectionKey`；payload 仅在同步调用中借用；receiver 统计为 u64，active 为 u32。
- `test_ci_execution_semantics` 只有 CTest 注册，没有同名构建 target；不得传给 `cmake --build`。
