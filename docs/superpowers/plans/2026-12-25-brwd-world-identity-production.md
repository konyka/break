# BRWD/v2 生产身份发布实施计划

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在保持 BRWD/v1 默认行为不变的前提下，让 core_app 与 World Session 能按连接发布、接收和恢复持久身份映射，且每次 World 与映射使用同一历史基线。

**Architecture:** `BreakWorldSession` 为每个 attempt/history/confirmed 保存独立 World 与映射快照。`identity_publisher` 是调用方借出的权威源映射；attempt 创建时 clone 并按 target snapshot 过滤后编码。core_app 用独立的 id 空间提供固定对象和预测槽，不改既有 `client_view_ids`。

**Tech Stack:** C11、现有 World/ECS/BRWD/BRFG/Session、Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、CMake/CTest、Clang ASan+UBSan+LSan。

## Global Constraints

- 工作树 `.worktrees/brwd-world-identity-production`，从 `b987f6f2643d702e237bbd757422ae5bbe2ff340` 开始；规格为 `docs/superpowers/specs/2026-12-25-brwd-world-identity-production-design.md`。
- 不修改 `/home/timeshift/opensource/snowflake` 产品源码或 pin，不新增网络依赖，不读取或提交任何连接凭据。
- `--world-identity` 默认关闭；关闭时 v1 字节、CLI、快照和现有测试完全不变。
- World 与身份历史必须同项推进，禁止用“当前映射对最后 ACK”代替 history map。
- `identity_publisher` 是借出的权威源，不是直接上线的 map；attempt 必须先 clone 再按 target snapshot 实体过滤，隐藏 id 不得上线。
- TDD：每个实现步骤先得到实际 RED，再做最小 GREEN；不得放宽既有双 World、身份、恢复或 CLI 断言。
- QNX、`#326`、战斗裁决、aspect、跨代迁移和完整 CryENGINE parity 不属于本切片。

---

### Task 1: World Session 的发布身份历史与 v2 full/delta

**Files:**
- Modify: `engine/src/ecs/world_session.h:16-30`
- Modify: `engine/src/ecs/world_session.c:17-53,711-882,924-1195`
- Test: `engine/tests/test_world_session_loopback.c`

**Interfaces:**
- Consumes: 既有 `BreakWorldSessionConfig`、`BreakNetEntityMap`、`break_world_session_publish_snapshot[_filtered]` 和真实 socket/BRFG/ACK helpers。
- Produces: 新配置字段 `const BreakNetEntityMap *identity_publisher`；`NULL` 保持 v1。非 NULL 时每个 attempt/history/confirmed 都各自拥有 World 与 map 快照，delta 的身份基线与 World 基线同项。

- [ ] **Step 1: 先添加连续未 ACK 的发布 RED**

在 `test_world_session_loopback.c` 新增 `world_session_publisher_uses_matching_world_and_identity_baselines`。以 id 100→`{1,1}`、200→`{2,1}` 为初始 map，S2 把 100 重绑到空闲的 `{3,1}`，S3 再新增 300→`{1,1}` 并移除 200。发布后逐一捕获三个 attempt，要求：

```c
static bool has_bind(const BreakWorldDeltaWire *m, BreakNetEntityId id, Entity entity) {
    for (u32 i = 0u; i < m->identity_record_count; ++i) {
        const BreakWorldDeltaWireIdentityRecord *r = &m->identity_records[i];
        if (r->kind == BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND &&
            r->identity == id && r->entity.index == entity.index &&
            r->entity.generation == entity.generation) return true;
    }
    return false;
}

static bool has_unbind(const BreakWorldDeltaWire *m, BreakNetEntityId id, Entity entity) {
    for (u32 i = 0u; i < m->identity_record_count; ++i) {
        const BreakWorldDeltaWireIdentityRecord *r = &m->identity_records[i];
        if (r->kind == BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND &&
            r->identity == id && r->entity.index == entity.index &&
            r->entity.generation == entity.generation) return true;
    }
    return false;
}

BreakWorldDeltaWire m;
SocketFrame frame;
ASSERT_TRUE(read_frame(&fixture, &frame));
ASSERT_EQ(break_world_delta_wire_decode(frame.payload, frame.payload_size, &m),
          BREAK_WORLD_DELTA_WIRE_OK);
ASSERT_EQ(m.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
ASSERT_EQ(m.base_snapshot_id, break_world_snapshot_id(s2));
ASSERT_EQ(m.identity_record_count, 2u);
ASSERT_TRUE(has_bind(&m, 300u, (Entity){1u, 1u}));
ASSERT_TRUE(has_unbind(&m, 200u, (Entity){2u, 1u}));
ASSERT_EQ(m.identity_hash, break_net_entity_map_binding_hash(s3_map));
```

另断言 S1 full 含 100/200，S2 只含 100 的重绑 BIND；所有 packet 的 version=2 和 72 字节头都正确。基线未实现 `identity_publisher` 时应先编译 RED；若只绕开编译，则因 packet 仍是 v1 或缺失 identity records 而失败。

- [ ] **Step 2: 运行 RED**

Run: `cmake --build build-brwd-world-identity --target test_world_session_loopback -j2 && ctest --test-dir build-brwd-world-identity -R '^test_world_session_loopback$' --output-on-failure`
Expected: 新用例失败；既有用例不应被改写成通过。

- [ ] **Step 3: 实现最小发布历史**

在 config 尾部添加 `identity_publisher`。历史项、confirmed、attempt 增加独立 `BreakNetEntityMap *`。attempt 创建时 clone，full 编码完整 BIND；delta 按基线 B 与目标 T 生成精确 UNBIND/BIND 和最终 hash。ACK 时转移对应 map 的所有权，full/close/destroy/rebaseline 同步释放。任何 clone/编码失败在首片前返回 `OVER_LIMIT`，不留下 attempt。

- [ ] **Step 4: 运行 GREEN 与兼容回归**

Run 同 Step 2，另跑 `ctest --test-dir build-brwd-world-identity -R '^(test_world_session|test_world_session_recovery|test_world_session_loopback)$' --output-on-failure`
Expected: 新用例及既有用例全部通过；`identity_publisher == NULL` 的 v1 输出不变。

- [ ] **Step 5: 提交**

```bash
git add engine/src/ecs/world_session.h engine/src/ecs/world_session.c engine/tests/test_world_session_loopback.c
git commit -m "feat: publish BRWD identities from matching history"
```

### Task 2: target 过滤、重试和失败所有权

**Files:**
- Modify: `engine/src/ecs/world_session.c`
- Test: `engine/tests/test_world_session_loopback.c`
- Test: `engine/tests/test_net_entity_map.c`

**Interfaces:**
- Consumes: Task 1 的 `identity_publisher` 和 attempt/history map。
- Produces: 按 target snapshot 过滤后的发布 map；OVERLOAD 原字节续发；clone/编码失败不推进历史。

- [ ] **Step 1: 写过滤与失败 RED**

新增 `world_session_publisher_filters_identity_to_target_and_preserves_retry_bytes`：map 包含可见 id 100 与隐藏 id 200，发布过滤视图只允许 `{1,1}`。要求 target 不含 200，hash 只含 100；后续允许 `{2,1}` 时 200 以 BIND 恢复，隐藏阶段对应 UNBIND。让 reactor 在首片前返回一次 OVERLOAD，恢复后的 bytes 必须与首次逐字节一致。

新增 clone 失败用例：

```c
break_net_entity_map_test_set_alloc_budget(0u);
ASSERT_EQ(break_world_session_publish_snapshot(session, key, target, 7u),
          BREAK_NET_SEND_OVERLOAD);
break_net_entity_map_test_set_alloc_budget(BREAK_NET_ENTITY_MAP_TEST_ALLOC_DISABLED);
ASSERT_EQ(break_net_reactor_outbound_count(reactor), 0u);
ASSERT_EQ(break_world_session_baseline(session, key, &id, &tick), false);
```

close/rebaseline 后不得保留 confirmed/history map；ASan 用例随后运行。

- [ ] **Step 2: 运行 RED**

Run: `ctest --test-dir build-brwd-world-identity -R '^(test_world_session_loopback|test_net_entity_map)$' --output-on-failure`
Expected: 隐藏 id 上线、错误 hash、重试字节变化或 clone 失败仍建立 attempt。

- [ ] **Step 3: 实现过滤与原子失败**

clone 权威源后按 target snapshot 的实体集合过滤；hash 在过滤后计算。隐藏 id 在 delta 中生成 UNBIND，重新可见时生成 BIND。attempt 创建前完成所有可能失败的分配，续发只使用 attempt 已存 World/map/payload。

- [ ] **Step 4: 运行 GREEN 和 sanitizer**

Run 同 Step 2，并配置/运行独立 Clang ASan+UBSan 构建的 `test_world_session_loopback` 与 `test_net_entity_map`，`ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1`。
Expected: 全部通过，无泄漏或 UB 诊断。

- [ ] **Step 5: 提交**

```bash
git add engine/src/ecs/world_session.c engine/tests/test_world_session_loopback.c engine/tests/test_net_entity_map.c
git commit -m "fix: filter BRWD identity attempts and preserve ownership"
```

### Task 3: core_app 独立权威映射与 CLI opt-in

**Files:**
- Modify: `engine/apps/core_app/main.c`
- Modify: `engine/apps/core_app/core_app_net_transport.h`
- Modify: `engine/apps/core_app/core_app_net_transport.c:1242-1271,1313-1562,2123-2140`
- Modify: `engine/apps/core_app/core_app_remote.h`
- Modify: `engine/apps/core_app/core_app_remote.c:2295-2363`
- Test: `engine/tests/test_core_app_net_transport.c`
- Test: `engine/tests/test_core_app_target_contract.cmake`

**Interfaces:**
- Consumes: Task 1/2 的 `identity_publisher`、接收侧 `identity_capacity`。
- Produces: `CoreAppNetTransportConfig.world_identity` 与 `CoreAppRemoteConfig.world_identity`；`--world-identity` 要求 `--world-replication`。固定对象 id 1/2，预测槽 id 3–10，独立于 `client_view_ids`。

- [ ] **Step 1: CLI 和配置 RED**

`test_core_app_target_contract.cmake` 增加缺 `--world-replication` 拒绝、服务端/远端接受和 `--help` 列出。`test_core_app_net_transport.c` 新增 `world_identity_option_is_explicit_and_uses_a_distinct_namespace`：默认 `world_identity=false` 时 `identity_publisher == NULL`；开启后非 NULL，固定对象 id 1/2、预测槽 3–10，既有 `client_view_slot_ids` 不变。

- [ ] **Step 2: 运行 RED**

Run: `ctest --test-dir build-brwd-world-identity -R '^(test_core_app_net_transport|test_core_app_target_contract)$' --output-on-failure`
Expected: 未知选项、缺配置字段或 publisher 不存在。

- [ ] **Step 3: 实现映射生命周期与 CLI**

创建独立权威 map，绑定固定对象与已创建预测槽，在 `net_world_destroy` 中后于 Session 销毁。服务端仅在 opt-in 时设置 `identity_publisher`；远端仅在 opt-in 时启用接收 map。实现 `world_identity` 配置传递及非法组合错误。

- [ ] **Step 4: 运行 GREEN 与默认兼容**

Run 同 Step 2，并跑 `test_core_app_network_world`、`test_core_app_network_remote_world`、`test_core_app_network_world_reliable`。
Expected: opt-in 配置正确；默认路径全部原样通过。

- [ ] **Step 5: 提交**

```bash
git add engine/apps/core_app/main.c engine/apps/core_app/core_app_net_transport.h engine/apps/core_app/core_app_net_transport.c engine/apps/core_app/core_app_remote.h engine/apps/core_app/core_app_remote.c engine/tests/test_core_app_net_transport.c engine/tests/test_core_app_target_contract.cmake
git commit -m "feat: opt into BRWD identity publishing"
```

### Task 4: publication/reliable 的真实双连接身份验收

**Files:**
- Create: `engine/tests/test_core_app_network_world_identity.cmake`
- Create: `engine/tests/test_core_app_network_world_identity_reliable.cmake`
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml`

**Interfaces:**
- Consumes: Task 3 的 CLI 和 Task 1/2 的发布实现。
- Produces: 两个新 CTest：`test_core_app_network_world_identity` 与 `test_core_app_network_world_identity_reliable`；Snowflake 精确选择从 75 增至 77。

- [ ] **Step 1: 添加生产 RED**

在 `test_core_app_net_client.c` 增加 `world-identity` 场景。A/B 都经真实 TLS/AUTH-v2 与生产服务端连接，使用独立 World Session，不得直接注入 completion。场景要求：

1. full 中固定对象 id 1/2 和预测槽 3–10 正确，接收方可查询。
2. 连续 delta 中重绑、位置交换、隐藏 id 的 UNBIND 和恢复 BIND 均与对应 World 一致。
3. A 收到错误 hash 时仅 A NEED_FULL，B 正常 delta；A full 恢复后可继续。
4. 过滤 target 不包含的 id 不上线，A/B 的接收 map 不共享。

先加 publication 与 reliable 两个 CTest 和 Snowflake 精确选择 77 的语义断言，再运行：
`ctest --test-dir build-brwd-world-identity -R '^(test_core_app_network_world_identity|test_core_app_network_world_identity_reliable|test_ci_execution_semantics)$' --output-on-failure`
Expected: 新场景/注册或实现缺失导致失败。

- [ ] **Step 2: 最小生产接线与真实 GREEN**

在服务端和远端启用 `--world-identity`，A/B 独立发送和接收控制。完成 full/delta、错误 hash、恢复及 interest 过滤场景，不延长 scenario、不减少断言。CI 精确选择补两个名字。

- [ ] **Step 3: 运行双连接、相关回归和 sanitizer**

Run: 上述三个测试，以及 `test_core_app_network_world`、`test_core_app_network_world_reliable`、`test_core_app_network_world_prediction_interest`、`test_world_session_loopback`。再在 Clang ASan+UBSan+LSan 下跑两个新生产场景和 `test_world_session_loopback`。
Expected: 全部通过且无诊断。

- [ ] **Step 4: 提交**

```bash
git add engine/tests/test_core_app_net_client.c engine/tests/test_core_app_network_world_identity.cmake engine/tests/test_core_app_network_world_identity_reliable.cmake engine/CMakeLists.txt .github/workflows/ci.yml
git commit -m "test: verify BRWD identity over production connections"
```

### Task 5: 文档、独立审查与最终门禁

**Files:**
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Tasks 1–4 的实现与测试证据。
- Produces: 以 `identity_publisher` 为代码锚点的交付行和只包含剩余缺口的开放行。

- [ ] **Step 1: 同步设计与状态**

记录同一 World/map 基线、attempt clone+target 过滤、opt-in 默认关闭、id 1/2 和 3–10、重试/ACK/恢复语义。更新状态台账，先确认开放行“core_app 权威映射的 BRWD 生产自动发布”被交付，aspect、跨代迁移和共享 live World 仍开放。

- [ ] **Step 2: 独立 scoped 审查**

让独立 reviewer 检查历史所有权、clone/ACK 释放、过滤、重试、双连接和文档。Critical/Important 必须先修复并重新 RED/GREEN，最后再取得 scoped `Ready: Yes`。

- [ ] **Step 3: 完整门禁**

运行两个新场景及关联 focused、普通与 Clang ASan+UBSan+LSan、完整 CTest、29 个显式 fuzz 目标、四个 libFuzzer、七项仓库/CI 合同和树/Git 状态账本。预期总数：注册从 726 增至 **728**，要求 **724 PASS + 4 个既有条件 SKIP + 0 FAIL**；Snowflake 精确选择为 **77**，fuzz label **37**。

- [ ] **Step 4: 提交文档并普通推送**

```bash
git add docs/design/ecs_snapshot_replication_aoi.md docs/design/runtime_network.md docs/design/online_session_network.md docs/design/core_app_integration.md docs/cross_engine/cryengine_parity_status.md docs/Implementation_Status.md
git commit -m "docs: record BRWD identity production delivery"
git push origin master
```

仅普通 fast-forward；推送后核对 `ls-remote` 和新 SHA 的 CI。容量取消、缺 token、NOT RUN 分开记录，不强推，不把本切片写成完整 CryENGINE parity。
