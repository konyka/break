# Per-Connection Prediction Identity Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让每个 World 连接只能在自己的预测槽中读取设备 `key_id`，同时保持默认公开与全局匿名行为不变。

**Architecture:** 在 immutable snapshot 上构造实体 + 组件联合私有视图，经 World Session 和 Runtime adapter 同时接入共享 publication 与 reliable log。core_app 只在视图层过滤组件 10；权威 World、统一 schema、BRWD/aspect 和 Snowflake 不变。

**Tech Stack:** C11、ECS snapshot/delta、World Session、Runtime World adapter、core_app、CMake/CTest、固定 Snowflake TLS/AUTH-v2、Clang ASan+UBSan。

## Global Constraints

- 设计依据：`docs/superpowers/specs/2026-12-24-prediction-identity-self-only-design.md`。
- 使用 TDD：先取得真实编译或行为 RED，再写最小实现；不得通过删除断言、提高容量或跳过失败获得 GREEN。
- Snowflake 固定为 `/home/timeshift/opensource/snowflake` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改其源码。
- 不新增或改变消息 ID、BRWD/aspect 线上布局、组件 10 类型、schema hash 规则或权威 World 内容。
- 新选项默认关闭；默认公开与 `--prediction-anonymous` 的结果不得改变。
- `world_use_legacy_publish` 是诊断回退，不是本文的 Runtime publication；新选项必须拒绝该配置，即使同时设置 reliable publish。
- adapter 可在 OVERLOAD resume 时按既有合同解析 user；Session 不得重新调用实体/组件谓词或重建 attempt 视图。
- 真实设备、跨机、公网、通用 ACL、schema negotiation、跨 World id wire 编码和完整 CryENGINE parity 不在本切片内。
- `#326` 未复现、未归因，保持开放；不在本切片顺带修复。
- 普通 fast-forward 推送，禁止强推和自引用状态提交。

## File Map

- `engine/src/ecs/world_snapshot.{h,c}`：组件谓词、联合视图、兼容实体过滤包装。
- `engine/src/ecs/world_session.{h,c}`：联合视图 publication/log 发布入口及旧 API 包装。
- `engine/src/runtime/runtime_world_session.{h,c}`：每连接组件谓词配置、校验和双路径发布。
- `engine/apps/core_app/core_app_net_transport.{h,c}`：`prediction_identity_self_only`、组件 10 规则和 transport 接线。
- `engine/apps/core_app/main.c`：CLI、help、前提和冲突校验。
- `engine/tests/test_world_snapshot_filter.c`：深拷贝、顺序、空组件实体和分配失败合同。
- `engine/tests/test_world_session_recovery.c`：full/delta、可靠 epoch 和 resume 合同。
- `engine/tests/test_runtime_world_session.c`：publication/log 每连接组件视图。
- `engine/tests/test_core_app_net_transport.c`：双身份、AOI/分组、迁槽和配置测试。
- `engine/tests/test_core_app_net_client.c`、`engine/tests/test_core_app_network.cmake`：真实双身份客户端回路。
- `engine/tests/test_core_app_target_contract.cmake`：CLI 与 remote 拒绝合同。
- `engine/CMakeLists.txt`、`.github/workflows/ci.yml`、`engine/tests/test_ci_execution_semantics.cmake`：两项真实 CTest 与 Snowflake 选择。
- `docs/design/`、`docs/cross_engine/`、`docs/Implementation_Status.md`、`engine/tests/test_status_ledger.py`：行为和证据状态。

---

### Task 1: Immutable Snapshot 联合视图

**Files:**
- Modify: `engine/src/ecs/world_snapshot.h`
- Modify: `engine/src/ecs/world_snapshot.c:196-261`
- Test: `engine/tests/test_world_snapshot_filter.c`

**Interfaces:**
- Consumes: 既有 `BreakWorldSnapshotEntityFilter`、snapshot 深拷贝和 `snapshot_seal`。
- Produces: `BreakWorldSnapshotComponentFilter`、`BreakWorldSnapshotViewFilter`、`break_world_snapshot_filter_view`。

- [x] **Step 1: 配置独立构建并写失败测试**

在隔离工作树中配置，随后确认 pin：

```bash
cmake -S engine -B build-prediction-identity -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_TESTS=ON \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
git -C /home/timeshift/opensource/snowflake rev-parse HEAD
```

预期 Snowflake HEAD 为 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。

在 `test_world_snapshot_filter.c` 增加组件 10 的测试 schema 和四个测试。核心测试使用以下谓词与断言，不改变旧六个测试：

```c
#define COMP_IDENTITY 10u

static bool keep_not_identity(void *user, const BreakWorldSnapshot *snapshot,
                              Entity entity, ComponentType component) {
    (void)user;
    (void)snapshot;
    (void)entity;
    return component != COMP_IDENTITY;
}

static bool keep_no_components(void *user, const BreakWorldSnapshot *snapshot,
                               Entity entity, ComponentType component) {
    (void)user;
    (void)snapshot;
    (void)entity;
    (void)component;
    return false;
}

TEST(view_filters_components_without_culling_entities) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    BreakComponentSchema identity = {
        .component_id = COMP_IDENTITY, .version = 1u, .size = sizeof(u64),
        .alignment = _Alignof(u64),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES};
    World *world = world_create();
    World *direct_world = world_create();
    Entity entity;
    u64 *id;
    BreakWorldSnapshot *full;
    BreakWorldSnapshot *view;
    BreakWorldSnapshot *direct;
    BreakWorldSnapshotViewFilter filter = {0};
    ASSERT_NOT_NULL(schemas);
    ASSERT_NOT_NULL(world);
    ASSERT_NOT_NULL(direct_world);
    ASSERT_EQ(break_schema_register(schemas, &identity), BREAK_SCHEMA_OK);
    world_register_component(world, COMP_POSITION, sizeof(Position));
    world_register_component(world, COMP_IDENTITY, sizeof(u64));
    world_register_component(direct_world, COMP_POSITION, sizeof(Position));
    entity = spawn(world, 3.0f);
    (void)spawn(direct_world, 3.0f);
    id = (u64 *)world_add_component(world, entity, COMP_IDENTITY);
    ASSERT_NOT_NULL(id);
    *id = UINT64_C(0x0123456789abcdef);
    full = break_world_snapshot_build(world, schemas, 9u);
    direct = break_world_snapshot_build(direct_world, schemas, 9u);
    ASSERT_NOT_NULL(full);
    ASSERT_NOT_NULL(direct);
    filter.keep_component = keep_not_identity;
    view = break_world_snapshot_filter_view(full, &filter);
    ASSERT_NOT_NULL(view);
    ASSERT_TRUE(break_world_snapshot_has_entity(view, entity));
    ASSERT_EQ(break_world_snapshot_entity_count(view), 1u);
    ASSERT_FLOAT_EQ(x_of(view, entity), 3.0f, 1e-6f);
    ASSERT_TRUE(!break_world_snapshot_component_bytes(
        view, entity, COMP_IDENTITY, &(const void *){0}, &(usize){0}));
    ASSERT_EQ(break_world_snapshot_tick(view), 9u);
    ASSERT_EQ(break_world_snapshot_schema_hash(view),
              break_world_snapshot_schema_hash(full));
    ASSERT_EQ(break_world_snapshot_id(view), break_world_snapshot_id(direct));
    break_world_snapshot_release(full);
    ASSERT_FLOAT_EQ(x_of(view, entity), 3.0f, 1e-6f);
    break_world_snapshot_release(view);
    break_world_snapshot_release(direct);
    world_destroy(direct_world);
    world_destroy(world);
    break_schema_registry_destroy(schemas);
}
```

另三个测试必须包含以下可执行断言：

1. `view_component_predicate_runs_after_entity_and_only_once`：两个实体都带 position 和 identity；entity probe 对每个实体调用一次并读取原始组件 10，只保留第一个实体；组件 probe 只对第一个实体的两个组件各调用一次。最终 `entity_calls == 2`、`component_calls == 2`、probe 已在组件调用前看到原始 identity。
2. `view_rejects_missing_predicates_and_keeps_componentless_entity`：零初始化 filter 返回 NULL；`keep_component = keep_no_components` 时实体仍存在，position 和 identity 均不可取，实体计数为 1。
3. `view_allocation_failures_are_atomic`：对 budget 0..15 逐一调用 `break_world_snapshot_test_set_alloc_budget`，每次恢复 `BREAK_WORLD_SNAPSHOT_TEST_ALLOC_DISABLED`；成功视图必须满足第一项测试全部内容断言，失败视图必须为 NULL，且至少观察到一个失败和一个成功。ASan/LSan 检查无泄漏。

把四个测试加入 `TEST_MAIN_BEGIN` 的 `RUN_TEST` 列表。

- [x] **Step 2: 运行并取得编译 RED**

```bash
cmake --build build-prediction-identity --target test_world_snapshot_filter -j16
```

预期：编译失败，错误包含 `BreakWorldSnapshotViewFilter` 未声明或 `break_world_snapshot_filter_view` 未定义；不得先加生产声明来掩盖这个 RED。

- [x] **Step 3: 实现联合视图和兼容包装**

在 `world_snapshot.h` 添加：

```c
typedef bool (*BreakWorldSnapshotComponentFilter)(
    void *user, const BreakWorldSnapshot *snapshot,
    Entity entity, ComponentType component);

typedef struct BreakWorldSnapshotViewFilter {
    BreakWorldSnapshotEntityFilter keep_entity;
    BreakWorldSnapshotComponentFilter keep_component;
    void *user;
} BreakWorldSnapshotViewFilter;

BreakWorldSnapshot *break_world_snapshot_filter_view(
    const BreakWorldSnapshot *snapshot,
    const BreakWorldSnapshotViewFilter *filter);
```

在 `world_snapshot.c` 用一次谓词求值构造视图。缓存采用扁平下标，避免第二次调用组件谓词：

```c
usize total_components = 0u;
for (usize i = 0u; i < snapshot->entity_count; ++i) {
    component_offsets[i] = total_components;
    total_components += snapshot->entities[i].component_count;
}
for (usize i = 0u; i < snapshot->entity_count; ++i) {
    const SnapshotEntity *entity = &snapshot->entities[i];
    if (filter->keep_entity &&
        !filter->keep_entity(filter->user, snapshot, entity->entity)) {
        continue;
    }
    kept_entities[i] = true;
    kept_count++;
    for (u32 j = 0u; j < entity->component_count; ++j) {
        const SnapshotComponent *component = &entity->components[j];
        const usize admission_index = component_offsets[i] + j;
        if (filter->keep_component &&
            !filter->keep_component(filter->user, snapshot, entity->entity,
                                    component->component)) {
            continue;
        }
        kept_components[admission_index] = true;
        component_counts[i]++;
        byte_count += component->size;
    }
}
```

实现要求：

- NULL snapshot/filter 或两个谓词都 NULL 时返回 NULL。
- 临时数组为 `component_offsets[entity_count]`、`kept_entities[entity_count]`、`component_counts[entity_count]` 和 `kept_components[total_components]`；零长度按现有 `count ? count : 1` 规则分配。
- 第二遍只读缓存，深拷贝保留组件。组件数为零时 `stored->components` 保持 NULL，不把零字节分配当失败。
- 所有失败路径释放四个临时数组及半成品视图；成功路径继承 tick/schema，设置精确 `entity_count/byte_count`，调用 `snapshot_seal`。
- 旧 `break_world_snapshot_filter` 构造 `.keep_entity = keep, .user = user` 并调用新入口；旧 NULL keep 仍返回 NULL。

- [x] **Step 4: 运行 GREEN 和旧回归**

```bash
cmake --build build-prediction-identity --target \
  test_world_snapshot_filter test_world_session_recovery -j16
ctest --test-dir build-prediction-identity --output-on-failure --no-tests=error \
  -R '^(test_world_snapshot_filter|test_world_session_recovery)$'
```

预期：两项 PASS；`test_world_snapshot_filter` 为 **10/10**，旧 `test_world_session_recovery` 全绿。

- [x] **Step 5: 变异验证并提交**

逐一临时变异，构建并重跑 `test_world_snapshot_filter`，要求 RED 后精确恢复：

- 组件谓词改为全部保留；
- 实体谓词改为全部保留；
- 组件数为零时删除实体；
- 第二遍重新调用组件谓词；
- 视图直接引用源 bytes；
- 不调用 `snapshot_seal`。

恢复后重跑 Step 4，并核对生产文件无 diff，再提交：

```bash
git diff --check
git add engine/src/ecs/world_snapshot.h engine/src/ecs/world_snapshot.c \
  engine/tests/test_world_snapshot_filter.c
git commit -m "ecs: filter snapshot components per view"
```

---

### Task 2: World Session 联合视图发布

**Files:**
- Modify: `engine/src/ecs/world_session.h`
- Modify: `engine/src/ecs/world_session.c:922-1056`
- Test: `engine/tests/test_world_session_recovery.c`

**Interfaces:**
- Consumes: Task 1 的 `BreakWorldSnapshotViewFilter` 和 `break_world_snapshot_filter_view`。
- Produces: `break_world_session_publish_snapshot_view_id`、`break_world_session_publish_from_log_view`。

- [x] **Step 1: 写 Session 行为 RED**

在 `test_world_session_recovery.c` 增加：

```c
static bool keep_component_by_flag(void *user, const BreakWorldSnapshot *snapshot,
                                   Entity entity, ComponentType component) {
    const bool *keep = (const bool *)user;
    (void)snapshot;
    (void)entity;
    (void)component;
    return *keep;
}
```

新增四个测试，使用现有 `Fixture`、`spawn_value`、`collect_attempt_for_connection`、`push_bytes`、`ack_attempt_for_connection` 和 `make_log`：

1. `world_session_snapshot_view_filters_components_per_connection`：同一 target 对连接 11 使用 `keep=false`，连接 22 使用 `keep=true`。两者实体都存在；连接 11 的 remote 无 `TEST_COMPONENT`，连接 22 保留正确 `Value`。ACK 后新增一个实体再发布，两边都得到 delta，连接 11 的新实体仍无组件。
2. `world_session_log_view_filters_every_epoch`：log 第一个 epoch 的 full 无组件，ACK 后新增实体并发布第二个 epoch；第二个 delta 保留新实体且无组件，epoch 顺序为 1、2，最后 IDLE。
3. `world_session_view_resume_does_not_refilter`：用计数谓词和现有小 packet/full-queue 方法制造 OVERLOAD。记录首次谓词调用数与 attempt target id；改变输入后继续调用，target id 不变且实体/组件谓词调用数不增加。
4. `world_session_invalid_view_does_not_consume_log_epoch`：零初始化 view filter 调用 `break_world_session_publish_from_log_view` 返回 `BREAK_WORLD_SESSION_LOG_INVALID`，reader backlog 仍为 1；换成 `keep=true` 后同一 epoch 成功发送。

典型发布断言：

```c
BreakWorldSnapshotViewFilter view_filter = {0};
view_filter.keep_component = keep_component_by_flag;
view_filter.user = &keep;
ASSERT_EQ(break_world_session_publish_snapshot_view_id(
              fixture.session, 11u, full, TEST_LEVEL, &view_filter, NULL, NULL),
          BREAK_NET_SEND_OK);
ASSERT_TRUE(world_entity_exists(fixture.remote, entity));
ASSERT_TRUE(world_get_component(fixture.remote, entity, TEST_COMPONENT) == NULL);
```

将四项加入测试主列表。

- [x] **Step 2: 运行并取得 RED**

```bash
cmake --build build-prediction-identity --target test_world_session_recovery -j16
```

预期：缺少 `break_world_session_publish_snapshot_view_id` 或 `break_world_session_publish_from_log_view` 的编译/链接错误。

- [x] **Step 3: 添加 Session API 与旧包装**

声明：

```c
BreakNetSendResult break_world_session_publish_snapshot_view_id(
    BreakWorldSession *session, BreakConnectionKey connection,
    BreakWorldSnapshot *target, u64 level_generation,
    const BreakWorldSnapshotViewFilter *filter,
    u64 *out_target_id, u64 *out_target_tick);

BreakWorldSessionLogResult break_world_session_publish_from_log_view(
    BreakWorldSession *session, BreakConnectionKey connection,
    BreakWorldSnapshotLog *log, BreakWorldSnapshotReaderId reader,
    u64 level_generation, const BreakWorldSnapshotViewFilter *filter,
    u64 *out_epoch);
```

把现有 `break_world_session_publish_snapshot_filtered_id` 的发布体移到新函数，唯一视图选择逻辑为：

```c
if (filter) {
    view = break_world_snapshot_filter_view(target, filter);
    if (!view) return BREAK_NET_SEND_INVALID;
} else {
    break_world_snapshot_retain(target);
    view = target;
}
```

旧函数仅构造兼容描述：

```c
BreakWorldSnapshotViewFilter filter = {0};
filter.keep_entity = keep;
filter.user = keep_user;
return break_world_session_publish_snapshot_view_id(
    session, connection, target, level_generation, keep ? &filter : NULL,
    out_target_id, out_target_tick);
```

`break_world_session_publish_from_log_view` 保留现有 LAGGED、peek、resume、lease release 和 advance 顺序，把内部发布调用改为 `break_world_session_publish_snapshot_view_id`。旧 `break_world_session_publish_from_log_filtered` 以相同兼容包装调用新入口；`break_world_session_publish_from_log` 的 NULL filter 行为不变。不得把 filter 求值移到 active-attempt resume 分支之前。

- [x] **Step 4: 运行 Session GREEN 与兼容回归**

```bash
cmake --build build-prediction-identity --target \
  test_world_session test_world_session_recovery test_world_session_loopback -j16
ctest --test-dir build-prediction-identity --output-on-failure --no-tests=error \
  -R '^(test_world_session|test_world_session_recovery|test_world_session_loopback)$'
```

预期：三项 PASS，四个新测试全部执行；旧 full/delta/recovery 结果不变。

- [x] **Step 5: 变异验证并提交**

分别验证：resume 重新过滤、失败时 advance reader、旧包装丢弃 `keep`、只对 publication 接线。每项必须使至少一个新测试 RED；恢复后重跑 Step 4。

```bash
git diff --check
git add engine/src/ecs/world_session.h engine/src/ecs/world_session.c \
  engine/tests/test_world_session_recovery.c
git commit -m "ecs: publish component-filtered world views"
```

---

### Task 3: Runtime Adapter 双路径组件视图

**Files:**
- Modify: `engine/src/runtime/runtime_world_session.h:63-103`
- Modify: `engine/src/runtime/runtime_world_session.c`
- Test: `engine/tests/test_runtime_world_session.c`

**Interfaces:**
- Consumes: Task 2 的两个 Session 联合视图入口。
- Produces: `BreakRuntimeWorldSessionConfig.publish_keep_component`，与既有 `publish_keep` 共用每连接上下文。

- [x] **Step 1: 写 Runtime 行为 RED**

复用 `ScopeCut`、`g_scope_below/g_scope_above` 和 `scope_user_for_key`，新增：

```c
static bool scope_keep_component(void *user, const BreakWorldSnapshot *snapshot,
                                 Entity entity, ComponentType component) {
    const ScopeCut *cut = (const ScopeCut *)user;
    (void)snapshot;
    (void)entity;
    (void)component;
    return cut && cut->below ? false : true;
}
```

新增 `fixture_attach_publication_component`，其配置只设置组件谓词，不设置实体谓词：

```c
config.publication = publication;
config.publish_keep_component = scope_keep_component;
config.publish_keep_user_for = scope_user_for_key;
```

新增 `fixture_init_log_component`，在现有 `fixture_init_log_keep` 的相同初始化基础上设置：

```c
config.log = fixture->log;
config.publish_connection_budget = budget;
config.publish_requires_ready = requires_ready;
config.publish_log_max_unacked = max_unacked;
config.publish_keep_component = scope_keep_component;
config.publish_keep_user_for = scope_user_for_key;
```

新增四个测试：

1. `runtime_publication_component_filter_scopes_each_connection`：A 的所有保留实体无 `TEST_COMPONENT`，B 的实体和值完整；双方均收到全部实体，证明没有隐式实体过滤。
2. `runtime_log_component_filter_scopes_every_epoch`：连续两个 epoch 都满足 A/B 各自组件规则，full 后至少一个 delta，无 NEED_FULL。
3. `runtime_component_resume_keeps_attempt_and_does_not_refilter`：复用现有 full-queue OVERLOAD 方法；adapter resolver 可以按旧合同执行，但实体/组件谓词次数在 resume 前后不变，attempt target id 不变。
4. `runtime_component_filter_requires_source_and_any_predicate`：无 publication/log 且 `publish_keep_component` 非空时 create 返回 NULL；无两个谓词但只有 resolver 时也返回 NULL；只有组件谓词且有 log 时成功。

- [x] **Step 2: 运行并取得 RED**

```bash
cmake --build build-prediction-identity --target test_runtime_world_session -j16
```

预期：`publish_keep_component` 不是 `BreakRuntimeWorldSessionConfig` 成员的编译错误。

- [x] **Step 3: 接入 Runtime 配置和两条发布路径**

在 public config 和私有 adapter 同名字段添加：

```c
BreakWorldSnapshotComponentFilter publish_keep_component;
```

创建校验改为：

```c
if (!config->publication && !config->log &&
    (config->publish_connection_budget != 0u || config->publish_requires_ready ||
     config->publish_waits_for_ack || config->publish_keep ||
     config->publish_keep_component)) {
    return NULL;
}
if (!config->publish_keep && !config->publish_keep_component &&
    config->publish_keep_user_for) {
    return NULL;
}
```

保存配置后，publication 和 log 在任一谓词存在时构造：

```c
BreakWorldSnapshotViewFilter filter = {0};
void *keep_user = adapter->publish_keep_user_for
                      ? adapter->publish_keep_user_for(adapter->publish_keep_ctx,
                                                       connection->key)
                      : adapter->publish_keep_ctx;
filter.keep_entity = adapter->publish_keep;
filter.keep_component = adapter->publish_keep_component;
filter.user = keep_user;
```

publication 调用 `break_world_session_publish_snapshot_view_id(adapter->session, connection->key, lease->snapshot, lease->level_generation, &filter, &target_id, &target_tick)`；log 调用 `break_world_session_publish_from_log_view(adapter->session, connection->key, adapter->log, connection->reader, level, &filter, NULL)`。两个谓词都为空时继续原来的 NULL-filter 调用。不得移动现有 resume、epoch 记账、ACK gate 或 continuation 代码。

- [x] **Step 4: 运行 Runtime GREEN 与 Session 回归**

```bash
cmake --build build-prediction-identity --target \
  test_runtime_world_session test_world_session_recovery test_world_session_loopback -j16
ctest --test-dir build-prediction-identity --output-on-failure --no-tests=error \
  -R '^(test_runtime_world_session|test_runtime_world_session_target_contract|test_world_session_recovery|test_world_session_loopback)$'
```

预期：四项 PASS，四个新测试执行成功。

- [x] **Step 5: 变异验证并提交**

验证只接 publication、只接 log、误用全局上下文、resume 重滤和无数据源接受组件谓词均 RED；恢复后重跑 Step 4。

```bash
git diff --check
git add engine/src/runtime/runtime_world_session.h \
  engine/src/runtime/runtime_world_session.c \
  engine/tests/test_runtime_world_session.c
git commit -m "runtime: publish per-connection component views"
```

---

### Task 4: core_app 每连接身份隐藏与直接测试

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.h`
- Modify: `engine/apps/core_app/core_app_net_transport.c`
- Modify: `engine/apps/core_app/main.c`
- Test: `engine/tests/test_core_app_net_transport.c`
- Test: `engine/tests/test_core_app_target_contract.cmake`

**Interfaces:**
- Consumes: Task 3 的 `publish_keep_component` 与每连接 interest resolver。
- Produces: `CoreAppNetTransportConfig.prediction_identity_self_only` 和 CLI `--prediction-identity-self-only`。

- [x] **Step 1: 写 transport 与 CLI RED**

在 `test_core_app_net_transport.c` 新增以下测试，复用 `RingFixture`、`ring_connect`、`ring_world_slot_with_identity`、`core_app_net_transport_world_prediction_view_for_test`：

1. `prediction_identity_self_only_scopes_each_connection`：A/B 两个不同身份连接。权威 World 的 A/B 槽仍有各自组件 10；A 私有视图只有 A 槽有组件 10，B 私有视图只有 B 槽有组件 10；未分配槽与未知 connection key 的视图均无组件 10。
2. `prediction_identity_self_only_composes_with_same_group`：A/B 同组、C 不同组。A 仍能看到 B 实体但看不到 B 的组件 10，C 实体被裁掉；自己的组件 10 保留，权威 World 不变。
3. `prediction_identity_self_only_reliable_culls_every_epoch_per_connection`：扩展现有 `world_interest_run` 以启用 self-only，分别执行 reliable 与 publication 的相同 tick 序列。reliable 每个 epoch 都只含接收方自己的组件 10，full 后逐 epoch 为 delta，无 NEED_FULL、rejected 或 eviction；publication 最终视图与 reliable 相同。
4. `prediction_identity_self_only_reliable_reconnect_uses_reclaimed_slot`：启用 reliable 与现有 identity directory fixture。重连回到原槽后，新连接视图只在迁回槽看到自己的身份，其它槽不泄露。
5. `prediction_identity_self_only_rejects_invalid_configs`：缺 world/prediction、与 `prediction_anonymous` 组合、与 `world_use_legacy_publish` 组合以及同时 reliable + legacy fallback 都返回 NULL；正常 Runtime publication 和 reliable 配置成功。

私有视图辅助断言：

```c
for (u32 i = 0u; i < view.prediction_slot_count; ++i) {
    const u64 *identity = (const u64 *)world_get_component(
        private_view, view.prediction_slots[i], 10u);
    if ((int)i == own_slot) {
        ASSERT_NOT_NULL(identity);
        ASSERT_EQ(*identity, own_id);
    } else {
        ASSERT_TRUE(identity == NULL);
    }
}
```

在 `test_core_app_target_contract.cmake` 增加：

```cmake
expect_exit(identity_self_only_without_network 2 --prediction-identity-self-only)
expect_last_error(identity_self_only_without_network "network options require --network")
expect_exit(identity_self_only_without_options 2 ${interest_network}
    --prediction-identity-self-only)
expect_last_error(identity_self_only_without_options
    "--prediction-identity-self-only requires --world-replication and --prediction")
expect_exit(identity_self_only_with_anonymous 2 ${interest_network}
    --world-replication --prediction --prediction-anonymous
    --prediction-identity-self-only)
expect_last_error(identity_self_only_with_anonymous
    "--prediction-identity-self-only conflicts with --prediction-anonymous")
expect_exit(remote_identity_self_only 2 ${remote_cli_valid}
    --prediction-identity-self-only)
expect_last_error(remote_identity_self_only
    "--connect conflicts with server-only options")
```

另断言 `help_out` 包含 `--prediction-identity-self-only`。

- [x] **Step 2: 运行并取得 RED**

```bash
cmake --build build-prediction-identity --target \
  core_app test_core_app_net_transport -j16
```

预期：缺 `prediction_identity_self_only` 配置成员；CLI 新用例同时因未知参数失败，但不得用这个次级错误替代 transport RED。

- [x] **Step 3: 实现 core_app 配置与组件规则**

在 `CoreAppNetTransportConfig` 尾部添加：

```c
bool prediction_identity_self_only;
```

在 `CoreAppNetPredictionInterest` 添加同语义 bool，并在 resolver 中从 transport 拷贝。组件谓词实现为：

```c
static bool net_world_prediction_keep_component(
    void *user, const BreakWorldSnapshot *snapshot, Entity entity,
    ComponentType component) {
    CoreAppNetPredictionInterest *interest = (CoreAppNetPredictionInterest *)user;
    u32 other_slot = 0u;
    (void)snapshot;
    if (component != 10u) return true;
    if (!interest || !interest->has_slot) return false;
    if (!net_world_prediction_slot_of(entity, &other_slot)) return false;
    return other_slot == interest->slot;
}
```

接线要求：

- 任一既有 interest 规则或 `prediction_identity_self_only` 存在时设置 `config.publish_keep`、resolver 和 ctx。
- self-only 时额外设置 `config.publish_keep_component = net_world_prediction_keep_component`。
- `core_app_net_transport_world_prediction_view_for_test` 使用同一 resolver 和 `break_world_snapshot_filter_view`，不得继续只调用实体过滤。
- create 在缺少 world/prediction、anonymous 或 `world_use_legacy_publish` 时拒绝 self-only；同时 reliable + legacy 也拒绝。
- transport 保存该配置；默认 false 不改变既有 schema 与谓词。

在 `main.c` 添加 help 和解析：

```c
} else if (strcmp(argv[i], "--prediction-identity-self-only") == 0) {
    net_config.prediction_identity_self_only = true;
    net_option_seen = true;
}
```

添加错误文本：

```c
if (net_config.prediction_identity_self_only &&
    (!net_config.world_replication || !net_config.prediction))
    return cli_error(
        "--prediction-identity-self-only requires --world-replication and --prediction");
if (net_config.prediction_identity_self_only && net_config.prediction_anonymous)
    return cli_error(
        "--prediction-identity-self-only conflicts with --prediction-anonymous");
```

把新选项加入 remote server-only 冲突列表。

- [x] **Step 4: 运行 direct 与 CLI GREEN**

```bash
cmake --build build-prediction-identity --target \
  core_app test_core_app_net_transport -j16
ctest --test-dir build-prediction-identity --output-on-failure --no-tests=error \
  -R '^(test_core_app_net_transport|test_core_app_target_contract|test_core_app_contract_compat|test_core_app_naming_contract)$'
```

预期：四项 PASS，新 transport/CLI 用例全部执行，旧匿名、interest、client-view 回归不变。

- [x] **Step 5: 变异验证并提交**

验证组件谓词全部保留、误删自己的身份、self-only 不安装 resolver、test helper 绕过组件过滤、legacy fallback 未拒绝均 RED；恢复后重跑 Step 4。

```bash
git diff --check
git add engine/apps/core_app/core_app_net_transport.h \
  engine/apps/core_app/core_app_net_transport.c engine/apps/core_app/main.c \
  engine/tests/test_core_app_net_transport.c \
  engine/tests/test_core_app_target_contract.cmake
git commit -m "core_app: scope prediction identity per connection"
```

记录该实现提交，后续状态台账使用以下命令的实际输出：

```bash
git log -1 --format=%H -- engine/apps/core_app/core_app_net_transport.c
```

---

### Task 5: 真实双身份 publication 与 reliable 回路

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: `engine/tests/test_core_app_network.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`

**Interfaces:**
- Consumes: Task 4 的生产 CLI 和组件视图。
- Produces: `test_core_app_network_world_prediction_identity_self_only` 与 `test_core_app_network_world_reliable_prediction_identity_self_only`。

- [x] **Step 1: 扩展双身份客户端检查**

将 `scenario_world_prediction_interest` 改为内部实现 `scenario_world_prediction_interest_impl(bool self_only)`，旧入口用 `false` 调用，新入口用 `true` 调用。保留旧 AOI 断言，并在 `WorldInterestView` 增加：

```c
bool b_identity_present;
u32 foreign_identity_count;
```

读取规则：

- A 自己的槽仍按 `k_key_id` 识别。
- 本固定双连接场景 B 是 slot 1；`b_present` 由 slot 1 的 position + live flags 判定，不能依赖会被隐藏的组件 10。
- `b_identity_present` 独立记录 slot 1 是否有组件 10。
- 非自己槽只要出现组件 10 就增加 `foreign_identity_count`。

普通 interest 必须继续在 B 实体存在时看到 B 身份；self-only 必须在 B 实体存在时看到 `b_identity_present == false` 且 `foreign_identity_count == 0`，同时保留原有进入/离开半径与 delta 断言。

新增对称读取助手：

```c
typedef struct WorldIdentityView {
    bool own_identity_present;
    u32 foreign_identity_count;
} WorldIdentityView;

static WorldIdentityView world_identity_view(const WorldPeer *peer,
                                             const u8 own_key_id[8]) {
    WorldIdentityView out = {0};
    i32 own_slot = -1;
    u32 own_slots = 0u;
    for (u32 i = 0u; i < NET_CLIENT_WORLD_PREDICTION_SLOTS; ++i) {
        const Entity slot = {3u + i, 1u};
        const u64 *identity = (const u64 *)world_get_component(peer->world, slot, 10u);
        if (identity && *identity == le64(own_key_id)) {
            own_slot = (i32)i;
            own_slots++;
        }
    }
    out.foreign_identity_count = own_slots > 1u ? own_slots - 1u : 0u;
    for (u32 i = 0u; i < NET_CLIENT_WORLD_PREDICTION_SLOTS; ++i) {
        const Entity slot = {3u + i, 1u};
        const u64 *identity = (const u64 *)world_get_component(peer->world, slot, 10u);
        if (!identity || (i32)i == own_slot) continue;
        out.foreign_identity_count++;
    }
    out.own_identity_present = own_slot >= 0;
    return out;
}
```

self-only 的 A 包循环结束后，为 B 创建 `WorldPeer` 并读取、ACK 最多四个新 World attempt，直到观察到一个 full 和 full 后的一个 delta。每个 attempt 都断言 B 的 `own_identity_present == true`、`foreign_identity_count == 0`。prediction pump 之前丢弃的 World 包不算证据；这里必须实际重建当前 full/delta。

- [x] **Step 2: 注册两项真实测试并先验证 harness**

在 `test_core_app_net_client.c` 增加并分发 `world-prediction-identity-self-only`，usage 与 `--trace` 分支同步更新。

在 `test_core_app_network.cmake`：

- 允许 `MODE=world_prediction_identity_self_only` 和 `MODE=world_reliable_prediction_identity_self_only`。
- 两者都设置 `client_mode world-prediction-identity-self-only`、双设备 keyring 和 `--prediction --prediction-identity-self-only`。
- publication 使用 `--world-replication --prediction-interest-radius 5`；reliable 在其后追加 `--world-reliable`。

在 `engine/CMakeLists.txt` 仿照现有 interest 注册两项，WORK_DIR 分别为 `core_app_network_world_prediction_identity_self_only` 和 `core_app_network_world_reliable_prediction_identity_self_only`，标签均为 `network;snowflake;core_app;world`，TIMEOUT 180。

将 CI Snowflake 配置/执行选择由 **71 增至 73**，更新 `test_ci_execution_semantics.cmake` 的相同计数和两项名字，不改 fuzz 数量。

先运行：

```bash
cmake -S engine -B build-prediction-identity \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-prediction-identity --target core_app test_core_app_net_client -j16
ctest --test-dir build-prediction-identity --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_world_prediction_identity_self_only|test_core_app_network_world_reliable_prediction_identity_self_only)$'
```

若实现正确，预期两项 PASS。若不是双客户端解析问题而是生产视图错误，回到 Task 4 的最小生产修复，不改测试期望。

- [x] **Step 3: 用生产变异证明两项测试有效**

分别执行：

1. 将 `net_world_prediction_keep_component` 对组件 10 改为总是保留：两项必须因 foreign identity RED。
2. 在 adapter 注册时把 `config.publish_keep_component` 留空：两项必须 RED。
3. 仅在 reliable 分支漏接组件谓词：reliable 项必须 RED，publication 项保持 GREEN。

每项精确恢复并重跑两项 GREEN。随后执行兼容选择：

```bash
ctest --test-dir build-prediction-identity --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_world_prediction_identity_self_only|test_core_app_network_world_reliable_prediction_identity_self_only|test_core_app_network_world_prediction_interest|test_core_app_network_world_reliable_prediction_interest|test_core_app_network_world_prediction_anonymous|test_core_app_network_world_prediction|test_core_app_network_world_reliable_prediction)$'
```

预期：七项 PASS；旧默认公开、匿名和 AOI 行为不变。

- [x] **Step 4: 检查实际注册并提交**

```bash
ctest --test-dir build-prediction-identity -N -L snowflake
ctest --test-dir build-prediction-identity -N -L fuzz
ctest --test-dir build-prediction-identity -N
```

预期：本地 Snowflake label **95** 个唯一测试名，fuzz label **37**，总注册 **726**；CI 的固定 Snowflake 执行选择为 **73** 项，不能把本地 label 数当成 CI 选择数。运行 CI 执行语义合同并确认 73 项均被执行，不只是配置计数：

```bash
ctest --test-dir build-prediction-identity --output-on-failure \
  -R '^test_ci_execution_semantics$'
```

提交：

```bash
git diff --check
git add engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_network.cmake engine/CMakeLists.txt \
  .github/workflows/ci.yml engine/tests/test_ci_execution_semantics.cmake
git commit -m "test: verify per-connection prediction identity"
```

---

### Task 6: 独立评审、文档与完整交付门禁

**集成更新**：验证期间 `origin/master` 由 `6947b9a9` 前进到 `8ea48ff9`（D3D12 offscreen viewport 行序），与本切片文件无重叠。先普通 merge 该远端提交到本切片，再对包含双方改动的最终 HEAD 重跑完整门禁；推送必须是对新 `origin/master` 的 fast-forward，禁止强推。主工作树已有的 CI 选择修改与本切片语义相同，合并时保留其内容，不丢弃用户工作区改动。

**Files:**
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/runtime_world_aoi_integration.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`
- Modify: `docs/superpowers/specs/2026-12-24-prediction-identity-self-only-design.md`
- Modify: `docs/superpowers/plans/2026-12-24-prediction-identity-self-only.md`

**Interfaces:**
- Consumes: Tasks 1–5 的实际提交、RED/GREEN、变异和真实双连接证据。
- Produces: 可审阅、可复验并可推送的最终文档 HEAD。

- [x] **Step 1: 请求独立评审并处理发现**

评审范围必须包含 Tasks 1–5 的全部 diff，重点检查：谓词只求值一次、深拷贝和引用计数、resume 视图固定、可靠 reader 不提前 advance、resolver 上下文、legacy fallback 拒绝、迁槽、默认兼容及 foreign identity 泄漏。

Critical/Important 必须先增加能复现的 RED，再修复并重跑受影响套件；Minor 记录并处理。不得只用实现者自评代替独立评审。

- [x] **Step 2: 运行 focused ASan+UBSan**

```bash
cmake -S engine -B build-prediction-identity-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER=clang -DENGINE_RHI_BACKEND=opengl \
  -DENGINE_BUILD_TESTS=ON -DENGINE_BUILD_FUZZ_SMOKE=ON \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-prediction-identity-asan -j16 --target \
  test_world_snapshot_filter test_world_session test_world_session_recovery \
  test_world_session_loopback test_runtime_world_session \
  core_app test_core_app_net_transport test_core_app_net_client
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
ctest --test-dir build-prediction-identity-asan --output-on-failure --no-tests=error \
  -R '^(test_world_snapshot_filter|test_world_session|test_world_session_recovery|test_world_session_loopback|test_runtime_world_session|test_core_app_net_transport|test_core_app_target_contract|test_core_app_network_world_prediction_identity_self_only|test_core_app_network_world_reliable_prediction_identity_self_only|test_core_app_network_world_prediction_interest|test_core_app_network_world_reliable_prediction_interest|test_core_app_network_world_prediction_anonymous)$'
```

预期：全部 PASS，无 sanitizer/leak 报告。所有权变异若曾在 ASan 下验证，记录实际诊断后恢复并重跑完整 focused 集。

- [x] **Step 3: 更新设计和状态文档**

文档必须准确写明：

- 联合视图的深拷贝、顺序、空组件实体、hash/id 和旧包装。
- publication/log 的 full/delta、resume 与 epoch 消费。
- self-only 的 CLI、组件 10 可见性、AOI/分组顺序、迁槽与默认兼容。
- `world_use_legacy_publish` 明确不支持并拒绝，不能写成三条发布路径都已交付。
- 真实双身份测试只覆盖 Linux loopback，不升级为跨机、公网、macOS/Windows 实体机或 Cry 动态差分证据。

`cryengine_parity_status.md` 新增交付行：能力“按连接仅公开自己的预测槽身份”，提交使用 Task 4 的实际 SHA，锚点文件 `engine/apps/core_app/core_app_net_transport.c`，锚点文本 `net_world_prediction_keep_component`，测试 `test_core_app_network_world_prediction_identity_self_only`。删除开放行“按连接选择性公开 `key_id`”，同步 `test_status_ledger.py` 的 DELIVERED/OPEN，目标 **64 delivered、14 open、32 kept**。

运行：

```bash
python3 engine/tests/test_status_ledger.py .
python3 engine/tests/verify_status_ledger.py .
```

预期：台账及 Git 半边均 0 findings。

- [x] **Step 4: 构建全部目标并运行完整 CTest**

```bash
cmake --build build-prediction-identity -j16
cmake --build build-prediction-identity -j16 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak \
  fuzz_asset_gltf fuzz_mycompose_tree fuzz_mycompose_intent \
  fuzz_core_app_checkpoint fuzz_core_app_scenario fuzz_core_app_network \
  fuzz_core_app_identity_shared fuzz_world_delta_wire \
  fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context \
  fuzz_core_app_character_prediction fuzz_break_online_voice \
  fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster fuzz_break_xml \
  fuzz_update_manifest fuzz_http_head fuzz_break_identity_directory_wire \
  fuzz_break_identity_directory_cache fuzz_editor_remote
ctest --test-dir build-prediction-identity --output-on-failure --no-tests=error -j3
```

预期：**726 = 722 PASS + 4 个既有 SKIP + 0 FAIL**。若出现失败，先按系统化调试查因；不得把 focused 重跑当作全量通过。

- [x] **Step 5: 运行七项仓库/CI 合同**

```bash
ctest --test-dir build-prediction-identity --output-on-failure --no-tests=error \
  -R '^(test_status_ledger|test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract|test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
git diff --check
```

预期：**7/7 PASS**。把真实 RED/GREEN、变异、ASan、全量和合同结果写入 `Implementation_Status.md`，将规格状态改为实现已完成，勾选本计划已执行步骤。远端结果不预写。

- [ ] **Step 6: 提交文档并在最终 HEAD 复验**

```bash
git add docs/design/ecs_snapshot_replication_aoi.md \
  docs/design/runtime_world_aoi_integration.md \
  docs/design/online_session_network.md docs/design/core_app_integration.md \
  docs/cross_engine/missing_capabilities.md \
  docs/cross_engine/cryengine_parity_status.md \
  docs/Implementation_Status.md engine/tests/test_status_ledger.py \
  docs/superpowers/specs/2026-12-24-prediction-identity-self-only-design.md \
  docs/superpowers/plans/2026-12-24-prediction-identity-self-only.md
git commit -m "docs: record per-connection prediction identity"
```

在干净最终文档 HEAD 上重跑 Step 4 和 Step 5，结果必须与记录一致；随后在主工作树 fast-forward 到该 SHA，再在主树独立构建目录重跑同一门禁。

- [ ] **Step 7: 推送、检查远端作业并清理本切片资源**

```bash
git fetch origin
git merge-base --is-ancestor origin/master HEAD
git push origin master
git ls-remote origin refs/heads/master
git rev-parse HEAD
git status --short --branch
```

要求：普通 fast-forward、local/remote SHA 一致、ahead/behind 为 `0 0`。查询本次 SHA 的主 CI、Windows D3D12、由 Windows 成功触发的 Proton 和实际 Snowflake 作业；作业级区分产品失败、零步骤 runner 取消、条件 skip、凭证缺失和安装失败。不要把总体状态或 `gh run watch` 的 API EOF 当作产品失败。

无产品失败后，只移除本切片 worktree、branch 和主树临时构建目录；保留其他长期工作树。最终回复记录 SHA、真实测试计数、远端 run id/结论，以及 Snowflake、真实硬件、Proton 和完整 parity 的未执行边界。
