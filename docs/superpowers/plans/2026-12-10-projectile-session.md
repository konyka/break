# BRPJ 战斗 Session 生产事件与显式发布 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让 `BreakCombatSession` 在权威弹丸成功发射和正常完成时生成 BRPJ/v1，并通过现有 Snowflake reactor 显式发布，同时保持未启用路径及 BRCE 字节、编号和统计不变。

**Architecture:** 既有 Session 只增加一个 borrowed、强类型 BRPJ 回调和两个 publisher；codec/store 仍由既有 `break_projectile_replica` 负责。BRPJ/BRCE 共用 Session event 高水位，生产顺序由一条同步回调轨迹验证；本切片不增加接收 handler 或 core_app 自动发送。

**Tech Stack:** C11、现有 Break kernel/network 类型、项目 test framework、CMake/CTest、Snowflake pin、Clang ASan+UBSan/LSan、适用 GCC TSan；不新增依赖。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-10-projectile-session-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 从已交付基线 `934f6e510fdadaf82e50193e1dffd03b8a62cbe1` 继续；规格提交为 `e64042226bf878eb85e9b5b0cdd7bc2d5c3cbecd`。
- 工作区是外部管理的 `.worktrees/cryengine-projectile-remote` detached HEAD；不移动原 worktree，不 reset/rebase 已推送历史，不强推、不合入 master。
- Snowflake 保持 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；直接使用既有 adapter，不修改或复制源码。
- BRPJ 固定 magic `0x4a505242`、v1、88 字节、message id `0x4023`；BRCE 80 字节和全部既有 golden 不变。
- 未配置 `emit_projectile` 时不分配 BRPJ event id；既有 25 项 Session 测试及其 BRCE event id 不变。
- 只允许 source-derived + unit + Snowflake outbound queue 证据；queue OK 不等于 socket 已写或对端已应用。
- 不包含 core_app 自动接线、BRPJ 接收 handler、客户端 store 生命周期、远端实体/表现、位置复制、预测或远端 Launch。
- 每项新生产行为先 RED；缺 API 编译/链接 RED 后，兼容桩必须再产生行为 RED。所有变异实际 RED 后精确恢复并重跑。
- 文档只记录实际结果；动态 Cry 差分、跨机、真实 GPU、实体平台和全进程 Lua/core_app TSan 始终未完成。

---

### Task 1: 注册 AUTHENTICATED BRPJ/v1 的精确 88 字节定义

**Files:**
- Modify: `engine/src/network/break_net_message_registry.c:50-165`
- Modify: `engine/src/network/break_net_message_registry.h:88-90`
- Modify: `engine/tests/test_break_net_registry.c:304-380`
- Modify: `engine/tests/test_break_session.c:1257-1261`（默认 registry 数量 39/36 改为 40/37）
- Modify: `engine/tests/test_core_app_net_transport.c:10856-10863`（同样同步数量）

**Interfaces:**
- Consumes: `BREAK_PROJECTILE_WIRE_VERSION`、`BREAK_PROJECTILE_WIRE_BYTES` 和 `BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA`。
- Produces: 默认 registry 的 BRPJ v1 定义，limit=88、AUTHENTICATED、IDEMPOTENT。

- [x] **Step 1: 先写默认 registry/envelope RED**

在 registry 测试包含 `<network/break_projectile_replica.h>` 并加入：

```c
TEST(default_registry_bounds_projectile_replica_to_canonical_size) {
    const BreakNetMessageDefinition *definition = break_net_message_registry_lookup(
        break_net_message_registry_default(), BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA);
    ASSERT_NOT_NULL(definition);
    ASSERT_EQ(definition->minimum_version, BREAK_PROJECTILE_WIRE_VERSION);
    ASSERT_EQ(definition->maximum_version, BREAK_PROJECTILE_WIRE_VERSION);
    ASSERT_EQ(definition->payload_limit, BREAK_PROJECTILE_WIRE_BYTES);
    ASSERT_EQ(definition->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
    ASSERT_EQ(definition->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);

    uint8_t payload[BREAK_PROJECTILE_WIRE_BYTES + 1u] = {0};
    BreakNetEnvelope input = {1u, BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA, 0u,
                              BREAK_PROJECTILE_WIRE_VERSION, 0u, payload,
                              BREAK_PROJECTILE_WIRE_BYTES};
    uint8_t wire[BREAK_NET_ENVELOPE_HEADER_SIZE + sizeof(payload)];
    size_t written = 0u;
    ASSERT_EQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(written, BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_PROJECTILE_WIRE_BYTES);
    input.payload_size = BREAK_PROJECTILE_WIRE_BYTES - 1u;
    ASSERT_EQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
              BREAK_NET_ENVELOPE_OK);
    ASSERT_EQ(written, BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_PROJECTILE_WIRE_BYTES - 1u);
    input.payload_size = BREAK_PROJECTILE_WIRE_BYTES + 1u;
    ASSERT_NEQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
               BREAK_NET_ENVELOPE_OK);
    input.payload_size = BREAK_PROJECTILE_WIRE_BYTES;
    input.protocol_version = BREAK_PROJECTILE_WIRE_VERSION + 1u;
    ASSERT_NEQ(break_net_envelope_encode(&input, wire, sizeof(wire), &written),
               BREAK_NET_ENVELOPE_OK);
}
```

在 `TEST_MAIN_BEGIN` 的其它 default registry 测试后运行该测试。既有 combat/prediction 断言保持不变。

- [x] **Step 2: 构建并观察缺定义 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_break_net_registry
./build-baseline/test_break_net_registry
```

Expected: 编译成功，新增测试因默认 registry 查不到 `0x4023` 而行为 RED；既有测试保持通过。

- [x] **Step 3: 用错误 limit 桩再次取得行为 RED**

在默认 registry 的 prediction context 后临时注册 `{0x4023,1,1,BREAK_NET_MAX_PAYLOAD_SIZE,AUTHENTICATED,IDEMPOTENT}`，非 crypto/crypto count 暂改 37/40。重跑 Step 2。

Expected: lookup/version/phase 通过，但 88 limit 和 89 字节拒绝失败，证明不是链接或空调用造成的假 RED。`payload_limit` 是上限，87 字节 envelope 成功是既有分层行为；精确长度由既有 BRPJ decoder 的 0..87 全截断测试保证。

- [x] **Step 4: 使用公共 codec 常量实现 GREEN**

`break_net_message_registry.c` 包含 `network/break_projectile_replica.h`，把桩的 limit 改为 `BREAK_PROJECTILE_WIRE_BYTES`。更新 registry 头注释为“已注册、AUTHENTICATED、88 字节；本切片没有内置接收 handler”。不改其它定义。

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_net_registry test_break_projectile_replica test_break_session \
  test_core_app_net_transport
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_net_registry|test_break_projectile_replica|test_break_session|test_core_app_net_transport|test_ci_execution_semantics)$'
```

Expected: 5/5 PASS；registry 内部测试新增一项，87 字节 envelope 成功、89/version=2 拒绝，BRPJ codec 的既有全截断测试继续通过。`test_ci_execution_semantics` 只有 CTest 注册，没有同名构建 target，不得把它传给 `cmake --build`。两个既有数量断言同步为 40/37。

- [x] **Step 5: 变异并提交**

分别临时把 limit 改回全局最大值、phase 改成 ANY，新增测试必须 RED；精确恢复后重跑。提交：

```bash
git add engine/src/network/break_net_message_registry.c \
  engine/src/network/break_net_message_registry.h engine/tests/test_break_net_registry.c \
  engine/tests/test_break_session.c engine/tests/test_core_app_net_transport.c
git commit -m "feat(network): register projectile replica messages"
```

执行记录：实现提交为 `584c0b22659e7fe3f8ee37dac234cd4db3d6b675`。缺注册和错误 limit 桩均实际 RED，limit/phase 变异均 RED 后恢复；主实现从该提交复验 focused **5/5**（7.08 秒）。独立任务评审的规格与质量均通过，无 Critical/Important/Minor。首次发现的 envelope 精确长度误解已由 `403bc3914c9a8cd75a22141a5e11f7377340fcd0` 修正为分层职责，未修改全局 envelope。

---

### Task 2: 共享事件高水位的 SPAWN/RETIRE 生产回调

**Files:**
- Modify: `engine/src/network/break_combat_session.h:13-51`
- Modify: `engine/src/network/break_combat_session.c:29-49,258-313,315-394`
- Modify: `engine/tests/test_break_combat_session.c`
- Modify: `engine/CMakeLists.txt:912-915`

**Interfaces:**
- Produces:

```c
typedef void (*BreakCombatSessionProjectileEmitFn)(
    void *user, const BreakProjectileReplicaEvent *event);
```

`BreakCombatSessionConfig` 尾部追加 `emit_projectile` 与 `emit_projectile_user`。回调仅在 pump/advance 内同步执行，事件 borrowed；没有新接收 API。

- [x] **Step 1: 写跨流轨迹夹具和 SPAWN 字段/顺序 RED**

在测试中给 Fixture 命名并追加：

```c
#define TRACE_SHOT 1u
#define TRACE_DAMAGE 2u
#define TRACE_DEATH 3u
#define TRACE_PROJECTILE_SPAWN 4u
#define TRACE_PROJECTILE_RETIRE 5u

typedef struct {
    BreakProjectileReplicaEvent values[16];
    u32 count;
} EmittedProjectiles;
```

在 Fixture 前添加 `typedef struct Fixture Fixture;`，把原匿名结构开头的 `typedef struct {` 改为 `struct Fixture {`、结尾的 `} Fixture;` 改为 `};`。保留所有现有字段，并追加：

```c
    EmittedProjectiles replicas;
    u8 trace[32];
    u32 trace_count;
    bool replica_reenter;
    u32 replica_nested_processed;
    u32 replica_nested_advance_count;
    BreakKernelError replica_nested_advance[2];
```

新增统一轨迹和 typed 回调：

```c
static void trace_emit(Fixture *fixture, u8 kind) {
    if (fixture->trace_count < 32u) fixture->trace[fixture->trace_count] = kind;
    fixture->trace_count++;
}

static void record_projectile(void *user, const BreakProjectileReplicaEvent *event) {
    Fixture *fixture = (Fixture *)user;
    if (fixture->replicas.count < 16u) {
        fixture->replicas.values[fixture->replicas.count] = *event;
    }
    fixture->replicas.count++;
    trace_emit(fixture, event->kind == BREAK_PROJECTILE_REPLICA_SPAWN
                            ? TRACE_PROJECTILE_SPAWN : TRACE_PROJECTILE_RETIRE);
    if (fixture->replica_reenter) {
        fixture->replica_nested_processed += break_combat_session_pump(fixture->session, 8u);
        if (fixture->replica_nested_advance_count < 2u) {
            u32 index = fixture->replica_nested_advance_count;
            fixture->replica_nested_advance[index] = break_combat_session_advance(
                fixture->session, 0.5f, 2u, 33333334u);
        }
        fixture->replica_nested_advance_count++;
    }
}
```

把 `record_event` 的 user 改为 `Fixture *`，通过 `&fixture->emitted` 保留全部现有记录/重入逻辑，并按 SHOT/DAMAGE/DEATH 调用 `trace_emit`。把 `config.emit_user` 改为 fixture。

给 `fixture_init_with_reactor` 增加最后一个 `bool emit_replicas` 参数；现有两个直接 reactor 调用和现有 wrapper 全部传 `false`。设置：

```c
    config.emit = record_event;
    config.emit_user = fixture;
    if (emit_replicas) {
        config.emit_projectile = record_projectile;
        config.emit_projectile_user = fixture;
    }
```

新增保留原 wrapper 的 replica 初始化入口：

```c
static bool fixture_init_projectile_replica_with_damage(
    Fixture *fixture, u32 capacity, f32 speed, f32 lifetime, u32 damage) {
    BreakCombatProjectileConfig projectile;
    memset(&projectile, 0, sizeof(projectile));
    projectile.speed = speed;
    projectile.speed_scale = 1.0f;
    projectile.lifetime = lifetime;
    projectile.inherited_velocity = trusted_velocity;
    projectile.velocity_user = fixture;
    return fixture_init_with_reactor(fixture, NULL, &projectile, capacity, damage,
                                     0.0f, 0.0f, true);
}

static bool fixture_init_projectile_replica(
    Fixture *fixture, u32 capacity, f32 speed, f32 lifetime) {
    return fixture_init_projectile_replica_with_damage(
        fixture, capacity, speed, lifetime, 7u);
}
```

把既有 `deliver` 的编码部分提取为 `deliver_pose(fixture,connection,sequence,level,adapter_sequence,origin,direction)`；旧 `deliver` 固定传零 origin 和 `(0,0,1)`。新增测试实际调用：

```c
TEST(projectile_replica_spawn_precedes_shot_and_preserves_launch_fields) {
    Fixture fixture;
    if (!fixture_init_projectile_replica(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.inherited_velocity = vec3(4.0f, 5.0f, 6.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_pose(&fixture, CONNECTION, 1u, LEVEL, 1u,
                             vec3(1.0f, 2.0f, 3.0f), vec3(0.0f, 0.0f, 2.0f)));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.trace_count, 2u);
    ASSERT_EQ(fixture.trace[0], TRACE_PROJECTILE_SPAWN);
    ASSERT_EQ(fixture.trace[1], TRACE_SHOT);
    const BreakProjectileReplicaEvent *spawn = &fixture.replicas.values[0];
    ASSERT_EQ(spawn->kind, BREAK_PROJECTILE_REPLICA_SPAWN);
    ASSERT_EQ(spawn->retirement, BREAK_PROJECTILE_RETIRE_NONE);
    ASSERT_EQ(spawn->flags, 0u);
    ASSERT_EQ(spawn->event_id, 1u);
    ASSERT_EQ(spawn->projectile_id, 1u);
    ASSERT_EQ(spawn->level_generation, LEVEL);
    ASSERT_EQ(spawn->owner_id, fixture.shooter_id);
    ASSERT_EQ(spawn->host_id, 0u);
    ASSERT_EQ(spawn->weapon_id, 1u);
    ASSERT_EQ(spawn->initial_position.e[0], 1.0f);
    ASSERT_EQ(spawn->initial_position.e[1], 2.0f);
    ASSERT_EQ(spawn->initial_position.e[2], 3.0f);
    ASSERT_EQ(spawn->initial_direction.e[2], 2.0f);
    ASSERT_EQ(spawn->inherited_velocity.e[0], 4.0f);
    ASSERT_EQ(spawn->inherited_velocity.e[1], 5.0f);
    ASSERT_EQ(spawn->inherited_velocity.e[2], 6.0f);
    ASSERT_EQ(fixture.emitted.values[0].event_id, 2u);
    u8 wire[BREAK_PROJECTILE_WIRE_BYTES];
    ASSERT_EQ(break_projectile_replica_encode(spawn, wire, sizeof(wire)),
              BREAK_PROJECTILE_WIRE_OK);
    fixture_destroy(&fixture);
}
```

再加入 `projectile_replica_is_absent_for_legacy_and_failed_launches`：旧 `fixture_init_projectile` 路径断言 `replicas.count=0` 且 SHOT event=1；replica 路径依次注入可信速度失败、重复请求和满容量第二发，断言每次 `replicas.count`、`trace_count` 与 `stats.projectiles_launched` 不增加。无弹丸但 `emit_replicas=true` 的 hitscan 初始化和发射也断言没有 BRPJ。

- [x] **Step 2: 取得缺字段 RED，再取得配置兼容桩行为 RED**

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_break_combat_session
```

Expected: 先因 Session config 没有新字段而编译 RED。随后在头中加入类型和尾部字段，并在 Snowflake 分支完成既有 codec 链接，但不修改生产 `.c`：

```cmake
target_link_libraries(break_combat PUBLIC break_net break_projectile_replica)
```

重跑：

```bash
cmake --build build-baseline --parallel 3 --target test_break_combat_session
./build-baseline/test_break_combat_session
```

Expected: 编译链接成功；SPAWN count、trace、字段断言行为 RED，旧测试仍通过。

- [x] **Step 3: 实现共享编号和成功发射后的 SPAWN**

在 Session 内使用同一分配 helper，BRCE `emit_event` 也改用它，避免两个计数器：

```c
static bool allocate_event_id(BreakCombatSession *session, u64 *out) {
    if (!session || !out || session->next_event_id == UINT64_MAX) return false;
    *out = ++session->next_event_id;
    return true;
}
```

`emit_event` 删除原有手写上限检查/递增，改为在填字段前调用该 helper。新增：

```c
static void emit_projectile_spawn(
    BreakCombatSession *session, BreakNetEntityId source_id,
    const BreakCombatFireRequest *request, const BreakKernelCombatShot *shot,
    Vec3 inherited_velocity) {
    if (!session->emit_projectile || !session->projectile.system) return;
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_SPAWN;
    event.retirement = BREAK_PROJECTILE_RETIRE_NONE;
    event.weapon_id = shot->fire.weapon_id;
    event.projectile_id = shot->fire.sequence;
    event.level_generation = session->level_generation;
    event.owner_id = source_id;
    event.initial_position = request->origin;
    event.initial_direction = request->direction;
    event.inherited_velocity = inherited_velocity;
    if (!allocate_event_id(session, &event.event_id)) return;
    session->emit_projectile(session->emit_projectile_user, &event);
}
```

把本次 `inherited_velocity` 留在 pump 的弹丸路径作用域中，在 `stats.accepted++`、`processed++` 后、BRCE SHOT 前调用一次。不要从回调外重新读取 velocity，不要在 fire 成功前发事件。

保留 Step 2 已建立的 `break_projectile_replica` 链接，不修改其它 target。

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_combat_session test_break_projectile_replica test_public_api_cpp20
./build-baseline/test_break_combat_session
```

Expected: SPAWN/失败/默认兼容测试 GREEN，既有 25 项编号不变。

- [x] **Step 4: 写 RETIRE 顺序、三种原因、换代和重入 RED**

新增 lethal 测试，初始化 damage=100 的 replica fixture，执行 pump(tick=1) 和 advance(dt=.5,tick=2)，断言：

```c
    ASSERT_EQ(fixture.trace_count, 5u);
    ASSERT_EQ(fixture.trace[0], TRACE_PROJECTILE_SPAWN);
    ASSERT_EQ(fixture.trace[1], TRACE_SHOT);
    ASSERT_EQ(fixture.trace[2], TRACE_DAMAGE);
    ASSERT_EQ(fixture.trace[3], TRACE_DEATH);
    ASSERT_EQ(fixture.trace[4], TRACE_PROJECTILE_RETIRE);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[1].event_id, 5u);
    ASSERT_EQ(fixture.replicas.values[1].projectile_id, 1u);
    ASSERT_EQ(fixture.replicas.values[1].retirement, BREAK_PROJECTILE_RETIRE_IMPACT);
    ASSERT_EQ(fixture.replicas.values[1].owner_id, 0u);
    ASSERT_EQ(fixture.emitted.values[1].event_id, 3u);
    ASSERT_EQ(fixture.emitted.values[2].event_id, 4u);
```

再次 advance(tick=3)，断言 `trace_count` 和 `replicas.count` 仍为 5/2。对 retire 调用真实 encode 并验证 OK，覆盖全部零负载规则。

新增 BLOCKED 和 EXPIRED 测试，分别复用 `fixture.block_hit=true` 与 lifetime=.001；两者的轨迹均为 SPAWN/SHOT/RETIRE，retire event=3，DAMAGE/DEATH 数量为零，retirement 分别为 BLOCKED/EXPIRED，重复 advance 不再产生事件。

把当前 `projectile_replica_rebaseline_preserves_event_highwater` 的同 kernel/system 场景改为：旧代 SPAWN event=1、SHOT event=2、projectile=1；换代到 LEVEL+1 不产生旧代 RETIRE；重新 open/deliver 后新 SPAWN event=3、level=LEVEL+1、**projectile=2**，随后 SHOT event=4。`break_kernel_projectile_clear` 只清槽，`break_kernel_weapon_fire` 的既有 `kernel->fire_sequence` 不在 Session 换代时重置，不得为了测试把它清零。

另加 `projectile_replica_new_kernel_can_restart_projectile_ids`：沿用既有 `projectile_rebaseline_clears_old_domain_and_resizes_pending` 中已经验证的 new_world/new_kernel/new_projectiles 构建、两个新 Actor/武器准备、持久 identity rebind 和所有权交换清理代码。以新 kernel/system 换代到 LEVEL+1，确认旧/新 system 活跃数为零、没有旧代 RETIRE；重新 open/deliver 后新 SPAWN event=3、projectile=1、level=LEVEL+1，随后 SHOT event=4。这个场景证明允许重开 id，但不得改变同 kernel 场景的 1->2 序列。

新增 `projectile_replica_callbacks_cannot_reenter_session`：设置 `replica_reenter=true`，经历 SPAWN 和 EXPIRED；两次回调中的 nested pump 合计处理 0，`replica_nested_advance_count=2` 且 `replica_nested_advance[0]`、`[1]` 均为 `BREAK_KERNEL_REJECTED`，外层权威完成及 trace 保持正常。

把既有 `close_and_key_reuse_keep_original_projectile_context` 改用 replica fixture，增加以下断言：SPAWN `owner_id` 等于原 `shooter_id`；RETIRE `owner_id` 按 canonical 规则保持 `0`；延迟 BRCE DAMAGE 的 `source` 仍等于原 `shooter_id`。新连接不得改写 pending 中的原始伤害来源，不得把 owner 塞进 RETIRE 的非 canonical 负载。

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_break_combat_session
./build-baseline/test_break_combat_session
```

Expected: 新 RETIRE 数量/轨迹/换代/重入断言行为 RED；SPAWN 和旧测试仍 GREEN。

- [x] **Step 5: 实现完成后的单次 canonical RETIRE**

在 `complete_projectile` 中保留原 pending 查找和无效 IMPACT 错误路径。有效 IMPACT 仍先调用 `emit_impact`；之后、清 pending 之前调用：

```c
static void emit_projectile_retire(
    BreakCombatSession *session, u64 projectile_id,
    BreakKernelProjectileCompletion completion) {
    if (!session->emit_projectile) return;
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_RETIRE;
    event.projectile_id = projectile_id;
    event.level_generation = session->level_generation;
    if (completion == BREAK_KERNEL_PROJECTILE_IMPACT) {
        event.retirement = BREAK_PROJECTILE_RETIRE_IMPACT;
    } else if (completion == BREAK_KERNEL_PROJECTILE_BLOCKED) {
        event.retirement = BREAK_PROJECTILE_RETIRE_BLOCKED;
    } else if (completion == BREAK_KERNEL_PROJECTILE_EXPIRED) {
        event.retirement = BREAK_PROJECTILE_RETIRE_EXPIRED;
    } else {
        return;
    }
    if (!allocate_event_id(session, &event.event_id)) return;
    session->emit_projectile(session->emit_projectile_user, &event);
}
```

不在 close/rebaseline 中调用它，不新增自动重试或 store 副作用。

Run:

```bash
./build-baseline/test_break_combat_session
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_combat_session|test_break_projectile_replica|test_public_api_cpp20)$'
```

Expected: 全部 GREEN，CTest 3/3 PASS。

- [x] **Step 6: 生产变异和提交**

分别临时：交换 SPAWN dir/vel、把 SPAWN 移到 SHOT 后、把 RETIRE 移到 DEATH 前、对同一完成重复 RETIRE、换代清零 `next_event_id`、取消 typed 回调的 pump/advance 重入保护。每项必须由新增测试 RED，精确恢复后重跑。

提交：

```bash
git add engine/src/network/break_combat_session.h \
  engine/src/network/break_combat_session.c \
  engine/tests/test_break_combat_session.c engine/CMakeLists.txt
git commit -m "feat(network): emit projectile replica session events"
```

执行记录：实现提交为 `4eed466b4605f01f53233951e72795f57f2ed052`。缺 config 编译 RED、无生产回调行为 RED、RETIRE 前五项行为 RED 均已取得；主实现复验 Session **33/33**、focused CTest **3/3**（0.02 秒）。六种生产变异均实际 RED 后精确恢复。独立任务评审的规格与质量均通过，无 Critical/Important/Minor。RETIRE owner 和换代 id 的两个计划前提已分别由 `251220f7`、`53a6a60f` 修正，没有放宽 canonical 或重置 kernel `fire_sequence`。

---

### Task 3: 显式 Snowflake 单播/广播与独立统计

**Files:**
- Modify: `engine/src/network/break_combat_session.h:40-78`
- Modify: `engine/src/network/break_combat_session.c:421-448`
- Modify: `engine/tests/test_break_combat_session.c`

**Interfaces:**
- Consumes: Task 1 registry、Task 2 typed event、既有 `break_net_reactor_send`。
- Produces:

```c
BreakNetSendResult break_combat_session_publish_projectile(
    BreakCombatSession *session, BreakConnectionKey recipient,
    const BreakProjectileReplicaEvent *event);
u32 break_combat_session_publish_projectile_all(
    BreakCombatSession *session, const BreakProjectileReplicaEvent *event);
```

`BreakCombatSessionStats` 尾部追加 `u64 projectile_events_sent`、`u64 projectile_send_failed`。

- [x] **Step 1: 写真实 reactor canonical 单播/广播 RED**

在测试新增 `sample_projectile_event`，返回 SPAWN、event=41、projectile=2、level=LEVEL、owner=fixture.shooter_id、host=0、weapon=1、pos=(1,2,3)、dir=(0,0,1)、vel=(4,5,6)，其余为零。

新增 `projectile_publish_uses_snowflake_recipient_and_canonical_bytes`，复用既有 `transport_start`、真实 identity 和 `break_net_reactor_poll_outbound_for_test`：

```c
    ASSERT_EQ(break_combat_session_publish_projectile(
                  fixture.session, CONNECTION, &event), BREAK_NET_SEND_OK);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  transport.reactor, &recipient, &outbound), BREAK_NET_EVENT_OK);
    ASSERT_EQ(recipient, CONNECTION);
    ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA);
    ASSERT_EQ(outbound.protocol_version, BREAK_PROJECTILE_WIRE_VERSION);
    ASSERT_EQ(outbound.size, BREAK_PROJECTILE_WIRE_BYTES);
    BreakProjectileReplicaEvent decoded;
    ASSERT_EQ(break_projectile_replica_decode(
                  (const u8 *)outbound.data, outbound.size, &decoded),
              BREAK_PROJECTILE_WIRE_OK);
    ASSERT_EQ(decoded.event_id, 41u);
    ASSERT_EQ(decoded.projectile_id, 2u);
    ASSERT_EQ(decoded.owner_id, fixture.shooter_id);
    ASSERT_EQ(decoded.initial_direction.e[2], 1.0f);
    ASSERT_EQ(decoded.inherited_velocity.e[2], 6.0f);
    break_net_message_release(&outbound);
```

同一测试创建/打开第二个 recipient=12，publish_all 必须按 slot 顺序恰好发送两条到 11/12，payload 均为相同 88 字节。关闭 12 后 publish_all 返回 1；新统计 sent=4、failed=1，旧 `events_sent=0`、`send_failed=0`。

随后验证：

```c
    event.level_generation++;
    ASSERT_EQ(break_combat_session_publish_projectile(
                  fixture.session, CONNECTION, &event), BREAK_NET_SEND_INVALID);
    event.level_generation--;
    ASSERT_EQ(break_combat_session_publish_projectile(
                  fixture.session, 99u, &event), BREAK_NET_SEND_INVALID);
    event.kind = BREAK_PROJECTILE_REPLICA_RETIRE;
    event.retirement = BREAK_PROJECTILE_RETIRE_IMPACT;
    ASSERT_EQ(break_combat_session_publish_projectile(
                  fixture.session, CONNECTION, &event), BREAK_NET_SEND_INVALID);
```

这些非法输入及 NULL 参数不得增加新旧发送统计或改变队列。

- [x] **Step 2: 缺 API 链接 RED 后，用返回 OK 的空 publisher 桩取得行为 RED**

先只加测试并构建：

```bash
cmake --build build-baseline --parallel 3 --target test_break_combat_session
```

Expected: 缺 publisher 符号链接 RED。再加公共声明、统计字段和只返回 OK/0 的桩，重跑二进制。

Expected: outbound 为空、字段和统计断言行为 RED。

- [x] **Step 3: 实现 canonical 编码、真实发送与独立统计**

单播先检查 session/reactor/event/find_slot/recipient level，再编码局部 `u8 bytes[BREAK_PROJECTILE_WIRE_BYTES]`。编码失败返回 INVALID。成功编码后调用：

```c
BreakNetSendResult result = break_net_reactor_send(
    session->reactor, recipient, BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA,
    BREAK_PROJECTILE_WIRE_VERSION, bytes, sizeof(bytes));
if (result == BREAK_NET_SEND_OK) session->stats.projectile_events_sent++;
else session->stats.projectile_send_failed++;
return result;
```

广播逐 slot 调用单播，只统计 OK 数量；CLOSED/OVERLOAD 不阻断其它 slot。不要修改 BRCE publisher 或其统计。

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_break_combat_session
./build-baseline/test_break_combat_session
```

Expected: canonical 字节、接收者、关闭和统计 GREEN。

- [x] **Step 4: 写 OVERLOAD 隔离 RED/GREEN 与变异**

新增 `projectile_publish_overload_does_not_block_other_recipients`：建立 11/12 两个真实 identity 和已打开 slot；对 11 连续发布同一合法 SPAWN，前 256 次 OK，第 257 次 OVERLOAD。此时 publish_all 返回 0；从 outbound 取出并释放一条后，对 12 单播必须 OK，再关闭 12 后单播必须 CLOSED。最终断言 `projectile_events_sent=257`、`projectile_send_failed=4`，分别对应 256+1 次成功，以及第 257 次单播、满队列广播的两个接收者、关闭后的单播共四次失败；旧 BRCE 统计仍为零。

分别临时使用错误 message id、绕过真实 encoder、把 BRPJ 计入旧 `events_sent`、遇 CLOSED 后停止广播；测试必须 RED，恢复后 GREEN。

Run:

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20)$'
```

Expected: 4/4 PASS。

- [x] **Step 5: 提交 publisher**

```bash
git add engine/src/network/break_combat_session.h \
  engine/src/network/break_combat_session.c \
  engine/tests/test_break_combat_session.c
git commit -m "feat(network): publish projectile replica events"
```

执行记录：实现提交为 `4692843623258dd62c5e35a0b672e4b418c3e2c1`。缺 API 链接 RED、空 publisher 行为 RED 和四种生产变异 RED 均已取得并恢复；主实现复验 Session **35/35**、focused CTest **4/4**（0.02 秒）。独立任务评审规格与质量通过。唯一 deferred Minor：广播 OVERLOAD 提前 break 尚无独立变异覆盖，因为该场景最后一个 slot 就是 OVERLOAD；生产循环当前正确，最终 whole-branch 评审必须分诊此项，不得静默丢弃。

---

### Task 4: 文档、独立评审、完整门禁与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-10-projectile-session-design.md`
- Modify: `docs/superpowers/plans/2026-12-10-projectile-session.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1–3 的实际 RED/GREEN、测试数量、Snowflake queue 与评审证据。
- Produces: `CRY-NETWORK-PROJECTILE-SESSION-001` 的有限 source-derived + unit + Snowflake outbound queue 条目。

- [x] **Step 1: 同步实现事实和严格边界**

记录可选回调、共享编号、SPAWN/SHOT 与 DAMAGE/DEATH/RETIRE 顺序、三种 retirement、close/rebaseline 和独立统计。明确 registry 已定义但没有内置 BRPJ 接收 handler；core_app 尚未设置 `emit_projectile`，不会自动产生新流量。记录 Cry `PostRemoteSpawn()` 的实际实参顺序是后续 Launch 约束，不把字段复制称为远端 Launch。

- [x] **Step 2: 独立评审并修复阻断发现**

调用 `superpowers:requesting-code-review`，提供规格、计划与 `934f6e510fdadaf82e50193e1dffd03b8a62cbe1..HEAD` 的实际 diff。检查可选路径兼容性、跨流编号、dir/vel 来源、完成顺序、无效 IMPACT、close/key reuse、rebaseline、重入、registry 版本/limit、发送失败与文档夸大。

Critical/Important 必须先增加能捕获缺陷的 RED，再修复并由主实现重跑；Minor 记录但不扩大范围。无未解决发现才能进入完整门禁。

执行记录：whole-branch 评审范围为 `934f6e51..c0bb35f9`，无 Critical/Important 或新增缺陷。Task 3 的 OVERLOAD-only 变异缺口经终审为 **ACCEPTABLY DEFERRED**：它属于测试敏感性而非当前生产错误，生产 broadcast 循环没有结果相关退出；后续可用 fair outbound admission 构造独立补强。本切片不因此修改生产代码。

- [x] **Step 3: focused、全部 fuzz、no-tests 与 sanitizer**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_combat_session|test_break_projectile_replica|test_break_net_registry|test_break_combat_wire|test_core_app_combat|test_core_app_net_transport|test_core_app_net_client|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_public_api_cpp20|test_ci_execution_semantics)$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  test_break_combat_session test_break_net_registry test_break_projectile_replica \
  test_public_api_cpp20 fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20|fuzz_projectile_replica_smoke)$'
cmake --build build-combat-tsan --parallel 3 --target \
  test_break_combat_session test_break_projectile_replica
./build-combat-tsan/test_break_combat_session
./build-combat-tsan/test_break_projectile_replica
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
```

若 sanitizer 树缺少既有 target，先对该既有 build tree 运行普通 `cmake -S engine -B <tree>` 再构建，不新增私有脚本。记录真实数量、退出码和诊断，不外推为全进程 Lua/core_app TSan。

执行记录：focused 实际选择并通过 **10/10**（23.28 秒），全部 fuzz **36/36**（6.58 秒）；ASan+UBSan/LSan **5/5**（0.04 秒），无 sanitizer/leak 诊断。TSan 直接 Session **35/35**、BRPJ **10/10**，无 TSan 诊断；no-tests `core_app` 构建通过。两个既有 combat 网络回路也通过，但因本切片没有 BRPJ 接收 handler，不记作 BRPJ socket loopback/peer application。

- [x] **Step 4: 完整普通构建、未过滤回归与仓库合同**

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

本切片复用现有 CTest，推导注册总数仍为 652，fuzz 仍为 36；不得把内部测试数量增加冒充 CTest 增加，最终以实际输出为准，skip 不计 PASS。

执行记录：完整普通构建和全部显式 fuzz target 构建成功；未过滤回归实测 **652 项 = 648 PASS + 4 个既有条件 SKIP + 0 FAIL**，总耗时 **371.19 秒**。skip 逐项为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计执行 PASS。no-tests `core_app` 在全量后再次构建成功。命名/编码/CI 执行语义 **3/3 PASS**（3.50 秒），`git diff --check` 通过，整条门禁链退出码为 0；只有既有 Lua `tmpnam` 链接警告。

- [x] **Step 5: 提交实际验证记录并运行最终 HEAD 合同**

```bash
git add docs/superpowers/specs/2026-12-10-projectile-session-design.md \
  docs/superpowers/plans/2026-12-10-projectile-session.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record projectile session verification"
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS；之后每次文档改变 HEAD 都重跑同一命令。

- [x] **Step 6: fast-forward 推送与真实远端状态**

推送前 `git ls-remote origin refs/heads/cryengine-behavior-parity` 必须仍返回本地祖先；工作区必须干净。若远端前进，停止并调查，不强推。

```bash
git push origin HEAD:refs/heads/cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
gh pr list --repo konyka/break --head cryengine-behavior-parity --state all \
  --json number,title,state,url,headRefOid
```

空 Actions 是 NOT RUN，不是 PASS；PR 为空就如实记录，不自动创建 PR。

- [x] **Step 7: 最终状态文档事务**

首轮推送后记录首个交付 SHA、CI/PR。最终状态提交不在文件内自引用其 SHA；对该提交重跑 Step 5 合同，fast-forward 推送并用最终 `ls-remote` 核对完整 SHA。保留两个 worktree，不合入 master，长期 CryENGINE parity 继续 active。

执行记录：验证提交 `1d2bb0b9b518ca434eb3315d160ab09500f050eb` 的最终 HEAD 合同 **3/3 PASS**（188.26 秒）。推送前远端为 `934f6e510fdadaf82e50193e1dffd03b8a62cbe1`，推送后 `ls-remote` 返回验证提交；首轮 `gh run list` 为空、`gh pr list --state all` 为 `[]`，所以 CI 是 NOT RUN、PR 为无。最终状态提交只记录这些既有事实，其完整 SHA 由最终 `ls-remote` 与交付回复提供。

## 计划自审记录

- 规格 §1–3 的范围、Snowflake 复用和方案由 Global Constraints、Task 1 和 Task 3 落实，不引入第二套传输。
- 规格 §4 的回调签名、borrowed 生命周期和独立统计由 Task 2/3 公共接口及真实 queue 测试落实。
- 规格 §5 的共享编号、字段、顺序、三种退役、close/rebaseline 和重入由 Task 2 的统一 trace 与对抗变异落实。
- 规格 §6 的 registry、canonical 编码、单播/广播、失败隔离和 queue 语义由 Task 1/3 落实，不安装接收 handler。
- 规格 §7 的默认兼容、TDD RED/GREEN、真实 reactor 和变异由 Task 1–3 逐项执行。
- 规格 §8 的文档、独立评审、sanitizer、全量和远端事务由 Task 4 执行。
- 类型一致：typed 回调使用 `BreakProjectileReplicaEvent`；publisher 使用 `BreakNetSendResult`；projectile/event id 为 u64，owner/host 为 `BreakNetEntityId`；统计新增字段为 u64。
- 首次 Task 1 RED 证实计划误把 registry 的 `payload_limit` 当成精确长度。实际 `break_net_envelope.c:27-40` 只执行上限检查，因此计划已改为 envelope 接受 87、拒绝 89/错误版本，BRPJ 精确长度仍由既有 decoder 的 0..87 全截断测试负责；不扩大全局 envelope 改动。两个既有默认 registry 数量断言和 CTest-only 的 CI 语义测试也已纳入正确范围。
- Task 2 的 SPAWN 27/27 GREEN 后发现 close/key-reuse 文字误要求 RETIRE owner=shooter。`break_projectile_wire.c:64-69` 明确要求 RETIRE owner 为零；计划已修正为 SPAWN 保留原 owner、RETIRE 零负载、BRCE DAMAGE 保留原 source。测试示例的 Vec3 访问也统一为项目实际的 `.e[0..2]`，不改变任何期望值。
- Task 2 的 RETIRE 前 RED 还证实同 kernel 的 `fire_sequence` 不因 projectile clear/rebaseline 重置。计划分别验证同 kernel 的 projectile id 1->2 和替换新 kernel/system 后的 1->1；两种场景的 Session event 高水位都继续 3/4，不向 kernel 增加重置接口。


## Task 4 Step 1 文档同步记录（2026-12-10）

本追加只记录文档同步，不改变任何计划 checkbox；Task 4 的勾选状态留给 controller。

- 同步基线为 `6ee45e20ffac881276b2e0f9b138ab2824819607`，实现提交依次为 `584c0b22`、`4eed466b`、`46928436`。Tasks 1–3 的可选 typed 回调、共享 event 高水位、SPAWN/SHOT 与 DAMAGE/DEATH/RETIRE 顺序、三种 canonical RETIRE、close/rebaseline、显式 Snowflake unicast/broadcast 和独立 BRPJ 统计均已写入项目文档。
- 已保留严格边界：core_app 不配置 `emit_projectile`；`break_combat` 的生产链接不等于 core_app 自动接线；没有内置 BRPJ receive handler、客户端 store 生命周期、远端实体/表现、socket loopback、位置/物理复制、预测或远端 Launch。queue 接受不写成 peer application，`PostRemoteSpawn()` 的实际实参顺序只作为后续 Launch 约束。
- 新条目 `CRY-NETWORK-PROJECTILE-SESSION-001` 仅使用 **source-derived + unit + Snowflake outbound queue**。已有数字按任务最终报告复制：Task 1 focused **5/5（7.11 秒）**；Task 2 Session **33/33**、focused **3/3（0.02 秒）**；Task 3 Session **35/35**、focused **4/4（0.02 秒）**。本次没有重跑这些测试。
- Step 1 文档已提交为 `c0bb35f95e314e82adfd97652d846dcc06719c10`。Step 2 整分支评审已通过，无 Critical/Important；OVERLOAD-specific Minor 判定为 ACCEPTABLY DEFERRED。Steps 3–4 的本地门禁已完成。Steps 5–6 已在验证提交 `1d2bb0b9b518ca434eb3315d160ab09500f050eb` 上取得 3/3 合同和首轮 fast-forward 收据，CI=NOT RUN、PR=[]；Step 7 的最终状态提交不自引用 SHA，最终值由最终 `ls-remote` 与交付回复提供。
