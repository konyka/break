# BRWD/v2 Persistent Identity Receive Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 在保持 BRWD/v1 兼容的前提下，交付映射事务、BRWD/v2 身份编解码和 World Session 每连接接收映射，并用真实双 Snowflake socket/Session 回路验收。

**Architecture:** `BreakNetEntityMap` 提供 clone/reset/commit 与规范 hash；BRWD/v2 在 72 字节头后承载既有 World records 和独立身份 records；World Session 只在 owner drain 中先准备 World/映射候选，再无失败提交并推进 baseline/ACK。旧入口仍只处理 v1，默认配置不分配接收映射。

**Tech Stack:** C11、ECS immutable snapshot/delta、CMake/CTest、固定 Snowflake acceptor/reactor/Session/BRFG、Clang ASan+UBSan+LSan、既有 mutation fuzzer。

## Global Constraints

- 规格：`docs/superpowers/specs/2026-12-24-brwd-persistent-identity-design.md`；实现前先读该文件。
- 工作树固定为 `/home/timeshift/opensource/break/.worktrees/brwd-persistent-identity`，不得误删其它工作树。
- Snowflake 固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；不修改 Snowflake 产品源码，不新增消息 ID，不改变 BRFG/envelope/Session 格式。
- v1 的 60 字节头、17 字节 World record header、旧 golden bytes 和旧 API 默认行为不变；v2 为 72 字节头，identity record 固定 17 字节，最多 65,536 条。
- core_app、Runtime adapter、aspect、自动权威映射发布、TLS/AUTH-v2 新协议和跨机验收不在本切片。
- 所有行为先 RED 后最小 GREEN；不得删除断言、放大容量或改写预期来隐藏失败。测试 failpoint 不得进入正式库符号。
- 真实双连接仅指仓库已有 Snowflake TCP socket/Session 回路；不得写成 TLS、core_app、跨机或完整 CryENGINE parity 验收。
- 每个 Task 完成后提交；最终文档 HEAD 复验通过后才普通 fast-forward 推送，禁止强推。

## File Structure

- `engine/src/ecs/net_entity_map.{h,c}`：映射深拷贝、重置、无失败提交、规范 hash 和测试分配预算。
- `engine/src/ecs/world_delta_wire.{h,c}`：v1/v2 编解码、身份记录校验、v2 World+map 联合事务；保留既有 World 重建实现。
- `engine/src/ecs/world_session.{h,c}`：每连接 map 生命周期、v2 drain 和只读查询。
- `engine/tests/test_net_entity_map.c`：Task 1 单元测试。
- `engine/tests/test_world_delta_wire.c`：Task 2/3 golden、拒绝和联合原子性测试。
- `engine/tests/fuzz_world_delta_wire.c`：v1/v2 种子和身份结构参考检查。
- `engine/tests/test_world_session.c`：Task 4 库级 Session 状态机测试。
- `engine/tests/test_world_session_loopback.c`：Task 5 真实双连接数据面测试。
- `engine/CMakeLists.txt`、`engine/tests/test_replication_target_contract.cmake`：测试库链接及测试符号门禁。
- `docs/design/{ecs_snapshot_replication_aoi,online_session_network,runtime_network}.md`、`docs/cross_engine/{missing_capabilities,cryengine_parity_status}.md`、`docs/Implementation_Status.md`、`engine/tests/test_status_ledger.py`：最终真实边界和证据。

---

### Task 1: 映射事务与规范 hash

**Files:**
- Modify: `engine/src/ecs/net_entity_map.h`
- Modify: `engine/src/ecs/net_entity_map.c`
- Modify: `engine/tests/test_net_entity_map.c`
- Modify: `engine/CMakeLists.txt:8094-8111,8174-8179`
- Modify: `engine/tests/test_replication_target_contract.cmake:50-74`

**Interfaces:**
- Produces:
  - `BreakNetEntityMap *break_net_entity_map_clone(const BreakNetEntityMap *source);`
  - `bool break_net_entity_map_reset_bindings(BreakNetEntityMap *map);`
  - `bool break_net_entity_map_commit(BreakNetEntityMap *live, BreakNetEntityMap **candidate);`
  - `u64 break_net_entity_map_binding_hash(const BreakNetEntityMap *map);`
  - 测试宏 `BREAK_NET_ENTITY_MAP_TEST_ALLOC_DISABLED` 与 `break_net_entity_map_test_set_alloc_budget(u64 budget)`。

- [x] **Step 1: 写 clone/reset/commit/hash 的编译 RED**

在 `test_net_entity_map.c` 加入以下测试骨架和断言，并在 `TEST_MAIN_BEGIN` 注册：

```c
TEST(clone_candidate_is_independent_and_commit_is_final) {
    World *w = world_create();
    BreakNetEntityMap *live = make_map(4u);
    BreakNetEntityMap *candidate;
    BreakNetEntityMapStats after;
    BreakNetEntityId id = 0u, observed = 0u;
    Entity a = world_create_entity(w), b = world_create_entity(w);
    ASSERT_EQ(break_net_entity_map_bind_new(live, 7u, a, &id), BREAK_NET_ENTITY_OK);
    candidate = break_net_entity_map_clone(live);
    ASSERT_NOT_NULL(candidate);
    ASSERT_EQ(break_net_entity_map_rebind(candidate, id, 7u, b), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_id(live, 7u, a, &observed), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(observed, id);
    ASSERT_EQ(break_net_entity_map_commit(live, &candidate), true);
    ASSERT_TRUE(candidate == NULL);
    ASSERT_EQ(break_net_entity_map_id(live, 7u, b, &observed), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_id(live, 7u, a, &observed), BREAK_NET_ENTITY_NOT_FOUND);
    ASSERT_EQ(break_net_entity_map_stats(live, &after), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(after.next_id, 2u);
    break_net_entity_map_destroy(live);
    world_destroy(w);
}

TEST(reset_preserves_allocator_and_hash_is_canonical) {
    World *w = world_create();
    BreakNetEntityMap *a = make_map(4u), *b = make_map(4u);
    BreakNetEntityId id = 0u;
    Entity e1 = world_create_entity(w), e2 = world_create_entity(w);
    ASSERT_EQ(break_net_entity_map_adopt(a, 900u, 1u, e1), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(a, 100u, 1u, e2), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(b, 100u, 1u, e2), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(b, 900u, 1u, e1), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_binding_hash(a), break_net_entity_map_binding_hash(b));
    ASSERT_TRUE(break_net_entity_map_reset_bindings(a));
    ASSERT_EQ(break_net_entity_map_bind_new(a, 1u, e1, &id), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(id, 901u);
    ASSERT_EQ(break_net_entity_map_commit(a, &a), false);
    break_net_entity_map_destroy(a);
    break_net_entity_map_destroy(b);
    world_destroy(w);
}
```

补充 hash 对 `(id,index,generation)` 各翻转一个 bit 后结果不同、空映射非零、NULL 返回 0；对 budget `0..2` 逐一执行 create/clone/hash，并在每次后恢复 `BREAK_NET_ENTITY_MAP_TEST_ALLOC_DISABLED`。预算测试必须分别观察到 create/clone 失败与 hash 返回 0，恢复后同一输入得到正常结果。

- [x] **Step 2: 编译并确认 RED**

Run:

```bash
cmake --build /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --target test_net_entity_map -j16
```

Expected: FAIL，缺少 `break_net_entity_map_clone/reset_bindings/commit/binding_hash` 声明；不得先改实现来消除 RED。

- [x] **Step 3: 实现最小映射事务**

在公开头声明上述 API，并在 `#ifdef BREAK_WORLD_DELTA_TESTING` 下声明分配预算。实现采用：

```c
bool break_net_entity_map_commit(BreakNetEntityMap *live, BreakNetEntityMap **candidate) {
    BreakNetEntityMap previous;
    if (!live || !candidate || !*candidate || *candidate == live) return false;
    previous = *live;
    *live = **candidate;
    **candidate = previous;
    free((*candidate)->slots);
    free(*candidate);
    *candidate = NULL;
    return true;
}
```

clone 复制完整 struct 后单独分配 slots；reset 仅 `memset(slots, 0, count * sizeof(*slots))` 并令 count=0。hash 使用 FNV-1a 64，从域 `BRWI2` 与 LE64(count) 开始，对 id 升序的每个 binding 依次混合 LE64(id)、LE32(index)、LE32(generation)；排序用临时数组，world_key 不进入 hash，计算结果 0 规范化为 1，NULL/分配失败返回 0。

所有 map 自有 calloc/malloc 经测试包装；生产宏直接展开为标准分配。`break_ecs_replication_test` 已有 `BREAK_WORLD_DELTA_TESTING=1`，将 `test_net_entity_map` 改为链接它并给测试目标同一宏；正式 `break_ecs_replication` 不加宏。符号合同增加：

```cmake
if(sym MATCHES "break_net_entity_map_test_")
    message(FATAL_ERROR "${ECS_ARCHIVE} defines test hook ${sym}")
endif()
```

- [x] **Step 4: 运行 GREEN 与变异**

Run:

```bash
cmake --build /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --target test_net_entity_map break_ecs_replication -j16
ctest --test-dir /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --output-on-failure --no-tests=error \
  -R '^(test_net_entity_map|test_replication_hook_symbol_contract|test_replication_target_contract)$'
```

Expected: 3/3 PASS。逐一临时恢复“clone 共享 slots”“reset 同时 next_id=first_id”“hash 不排序”“commit 不交换”之一，确认相应测试 RED；精确恢复后再次 GREEN。

- [x] **Step 5: 提交 Task 1**

```bash
git add engine/src/ecs/net_entity_map.h engine/src/ecs/net_entity_map.c \
  engine/tests/test_net_entity_map.c engine/CMakeLists.txt \
  engine/tests/test_replication_target_contract.cmake
git commit -m "feat: add transactional network entity maps"
```

---

### Task 2: BRWD/v2 严格编解码与 fuzz

**Files:**
- Modify: `engine/src/ecs/world_delta_wire.h`
- Modify: `engine/src/ecs/world_delta_wire.c`
- Modify: `engine/tests/test_world_delta_wire.c`
- Modify: `engine/tests/fuzz_world_delta_wire.c`

**Interfaces:**
- Consumes: Task 1 的 map hash 仅用于测试构造；Task 2 的 codec 不依赖 World/map。
- Produces:
  - `BREAK_WORLD_DELTA_WIRE_VERSION_V2=2`、`BREAK_WORLD_DELTA_WIRE_HEADER_SIZE_V2=72`、`BREAK_WORLD_DELTA_WIRE_IDENTITY_RECORD_SIZE=17`、`BREAK_WORLD_DELTA_WIRE_MAX_IDENTITY_RECORD_COUNT=65536`。
  - `BreakWorldDeltaWireIdentityKind`：`BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND=1`、`BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND=2`；`BreakWorldDeltaWireIdentityRecord { BreakWorldDeltaWireIdentityKind kind; u64 identity; Entity entity; }`。
  - `BreakWorldDeltaWire` 尾部字段 `u16 version; u64 identity_hash; u32 identity_record_count; BreakWorldDeltaWireIdentityRecord *identity_records;`。
  - decode/clear 同时处理两个版本；version 0/1 编码为 v1，version 2 编码为 v2。

- [x] **Step 1: 写 v2 golden 与 v1 兼容 RED**

新增一个只有 CREATE 的 full：version=2、target_tick=2、一个 BIND，identity_hash=`0x8877665544332211`。先加入小端读取辅助函数：

```c
static u32 get32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8u) |
           ((u32)p[2] << 16u) | ((u32)p[3] << 24u);
}

static u64 get64(const u8 *p) {
    return (u64)get32(p) | ((u64)get32(p + 4u) << 32u);
}
```

核心断言：

```c
ASSERT_EQ(break_world_delta_wire_encode(&message, out, sizeof(out), &size),
          BREAK_WORLD_DELTA_WIRE_OK);
ASSERT_EQ(size, 106u); /* 72 + 17 CREATE + 17 BIND */
ASSERT_EQ(out[4], 2u);
ASSERT_EQ(get64(out + 60), UINT64_C(0x8877665544332211));
ASSERT_EQ(get32(out + 68), 1u);
ASSERT_EQ(out[89], BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND);
ASSERT_EQ(get64(out + 90), UINT64_C(0x0102030405060708));
ASSERT_EQ(get32(out + 98), 0x11223344u);
ASSERT_EQ(get32(out + 102), 0x55667788u);
ASSERT_EQ(break_world_delta_wire_decode(out, size, &decoded),
          BREAK_WORLD_DELTA_WIRE_OK);
ASSERT_EQ(decoded.version, 2u);
ASSERT_EQ(decoded.identity_record_count, 1u);
ASSERT_EQ(decoded.identity_records[0].identity, UINT64_C(0x0102030405060708));
```

再覆盖 delta UNBIND、非对齐输入、全部截断、尾随字节、非法 kind、零 id/Entity、重复 id、BIND 争用同一 Entity、full UNBIND、delta 同 id 多操作和 count 65537。decode 失败时完整输出为零。旧 `golden_wire` 测试必须原样通过；v1 message 只要 identity_hash/count/records 任一非零就拒绝。clear 后 records 与 identity_records 都为 NULL。

- [x] **Step 2: 编译运行并确认 RED**

Run:

```bash
cmake --build /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --target test_world_delta_wire -j16
```

Expected: FAIL，缺少 v2 常量、类型或字段。

- [x] **Step 3: 实现版本化 size/encode/decode/clear**

用一个版本辅助函数统一验证：0 视为调用方未初始化的 v1，1 为 v1，2 为 v2。v1 要求 identity_hash=0、count=0、identity_records=NULL；v2 要求 hash 非零、count 不超过 65,536，且 count 与 records NULL 形态一致。identity 校验用 O(count²) 的有界唯一性检查，避免解码阶段额外哈希表：

```c
static BreakWorldDeltaWireResult validate_identity(
    const BreakWorldDeltaWire *message, u32 index) {
    const BreakWorldDeltaWireIdentityRecord *current = &message->identity_records[index];
    if ((current->kind != BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND &&
         current->kind != BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND) ||
        current->identity == 0u || !entity_valid(current->entity)) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    if (message->kind == BREAK_WORLD_DELTA_WIRE_FULL &&
        current->kind != BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    for (u32 earlier = 0u; earlier < index; ++earlier) {
        const BreakWorldDeltaWireIdentityRecord *other =
            &message->identity_records[earlier];
        if (other->identity == current->identity ||
            (current->kind == BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND &&
             other->kind == BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND &&
             other->entity.index == current->entity.index &&
             other->entity.generation == current->entity.generation)) {
            return BREAK_WORLD_DELTA_WIRE_INVALID;
        }
    }
    return BREAK_WORLD_DELTA_WIRE_OK;
}
```

encode/decode 按版本选择 60/72 头起点，v2 在 60/68 写 hash/count，在 World records 之后写 identity records；size 溢出统一 OVER_LIMIT。decode 任一步失败释放两类数组并完整清零输出。

- [x] **Step 4: 扩展 fuzz 并运行 GREEN**

`build_seed` 增加 v2 full/delta 两种种子，delta 使用 UNBIND；main 在四类 seed 中等概率选择，并对未变异 v2 full/delta 明确断言 decode outcome=OK，防止“v2 全拒”被 rejected 计数掩盖。mutate 根据 version 得到 header size，identity count 在 offset 68，第二 World record size offset 也随 header 平移。接受包除 canonical re-encode 外，还用独立双重循环参考检查唯一 id、BIND Entity 和 full 不允许 UNBIND；任何参考检查不一致都 abort。

Run:

```bash
cmake --build /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --target test_world_delta_wire fuzz_world_delta_wire -j16
ctest --test-dir /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --output-on-failure --no-tests=error -R '^(test_world_delta_wire|fuzz_world_delta_wire_smoke)$'
```

Expected: 2/2 PASS；fuzz 输出包含 2000 iterations，accepted/rejected/over_limit 计数可复现。临时将 v2 header size 改回 60、跳过 duplicate id 或不 free identity_records，分别确认 RED/ASan 诊断，恢复后 GREEN。

- [x] **Step 5: 提交 Task 2**

```bash
git add engine/src/ecs/world_delta_wire.h engine/src/ecs/world_delta_wire.c \
  engine/tests/test_world_delta_wire.c engine/tests/fuzz_world_delta_wire.c
git commit -m "feat: add BRWD v2 identity codec"
```

---

### Task 3: World 与映射联合事务

**Files:**
- Modify: `engine/src/ecs/world_delta_wire.h`
- Modify: `engine/src/ecs/world_delta_wire.c`
- Modify: `engine/tests/test_world_delta_wire.c`
- Modify: `engine/CMakeLists.txt`（启用既有 World mutation failpoint）

**Interfaces:**
- Consumes: Task 1 全部 map 事务 API；Task 2 的 v2 message 和 records。
- Produces: `world_delta_wire.h` 包含 `<ecs/net_entity_map.h>`，并声明：

```c
BreakWorldDeltaWireResult break_world_delta_wire_apply_identity(
    const BreakWorldDeltaWire *message, World *world, const BreakWorldSnapshot *base,
    const BreakComponentSchemaRegistry *schemas, u64 level_generation,
    BreakNetEntityMap *identity_map, u32 identity_world_key,
    BreakWorldSnapshot **out_target);
```

- [x] **Step 1: 写 full/delta 联合提交和回滚 RED**

用现有 `Fixture` 创建 live map：旧 id 100 绑定 base Entity，再准备 expected map。full 的 BIND id 900 指向 target 中实际 Entity，identity_hash 取 expected hash。测试前置声明与绑定构造如下：

```c
BreakNetEntityMapConfig map_config = {4u, 1u};
BreakNetEntityMap *live = NULL, *expected = NULL;
BreakWorldDeltaWireIdentityRecord binds[1];
Entity target_entity = break_world_snapshot_entity_at(fixture.target, 0u);
memset(binds, 0, sizeof(binds));
ASSERT_TRUE(break_net_entity_map_create(&map_config, &live));
ASSERT_TRUE(break_net_entity_map_create(&map_config, &expected));
ASSERT_EQ(break_net_entity_map_adopt(
              live, 100u, 7u,
              break_world_snapshot_entity_at(fixture.base, 0u)),
          BREAK_NET_ENTITY_OK);
ASSERT_EQ(break_net_entity_map_adopt(expected, 900u, 7u, target_entity),
          BREAK_NET_ENTITY_OK);
binds[0].kind = BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND;
binds[0].identity = 900u;
binds[0].entity = target_entity;
```

核心断言：

```c
message = fixture.full_message;
message.version = BREAK_WORLD_DELTA_WIRE_VERSION_V2;
message.identity_records = binds;
message.identity_record_count = 1u;
message.identity_hash = break_net_entity_map_binding_hash(expected);
ASSERT_EQ(break_world_delta_wire_apply_identity(
              &message, fixture.base_world, NULL, fixture.schemas, TEST_LEVEL,
              live, 7u, &target), BREAK_WORLD_DELTA_WIRE_OK);
ASSERT_EQ(break_world_snapshot_id(target), break_world_snapshot_id(fixture.target));
ASSERT_EQ(break_net_entity_map_entity(live, 900u, &world_key, &bound),
          BREAK_NET_ENTITY_OK);
ASSERT_EQ(world_key, 7u);
ASSERT_TRUE(break_world_snapshot_has_entity(target, bound));
ASSERT_EQ(break_net_entity_map_entity(live, 100u, &world_key, &bound),
          BREAK_NET_ENTITY_NOT_FOUND);
break_world_snapshot_release(target);
break_net_entity_map_destroy(expected);
break_net_entity_map_destroy(live);
fixture_destroy(&fixture);
```

将 `identity_hash ^= 1` 后重跑，预期 APPLY_FAILED、out_target=NULL、caller World snapshot id 和 live map 全部绑定/next_id 不变。再覆盖：delta BIND 新 id、精确 UNBIND、id 重绑、两个 id 交换 Entity、无身份变更 hash、UNBIND 错误旧 Entity、BIND 不存在 Entity、DESTROY 后仍绑定、容量冲突。旧 `break_world_delta_wire_rebuild/apply_full` 遇到任何 v2 必须 INVALID。

- [x] **Step 2: 编译并确认 RED**

Run:

```bash
cmake --build /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --target test_world_delta_wire -j16
```

Expected: FAIL，缺少联合 apply 声明。

- [x] **Step 3: 实现候选构造与复用 World 提交**

保留公开 v1 rebuild/apply 的版本拒绝。联合函数构造 `world_records_only` 浅视图，仅剥离 version/identity 扩展字段并复用既有 World rebuild/full apply，旧公开入口本身仍不会接受 v2。先由该视图重建并验证 target，再构造映射候选：

```c
candidate = break_net_entity_map_clone(identity_map);
if (!candidate) { result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED; goto done; }
if (message->kind == BREAK_WORLD_DELTA_WIRE_FULL &&
    !break_net_entity_map_reset_bindings(candidate)) {
    result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED; goto done;
}
/* 1. 所有 UNBIND：lookup 必须精确匹配 id/world_key/Entity，再 release。
 * 2. 所有 BIND：若 id 已存在，先 release 旧位置。
 * 3. 所有 BIND：adopt 到 identity_world_key/Entity。 */
```

之后遍历 candidate 的公开查询结果：message 中每个 BIND 必须能在 target 找到对应 Entity；对 delta 未变更的每个 live binding 也必须逐一在 candidate/target 中验证。为此可在 map 增加有界只读迭代 API：

```c
BreakNetEntityResult break_net_entity_map_binding_at(
    const BreakNetEntityMap *map, u32 index, BreakNetEntityId *out_id,
    u32 *out_world_key, Entity *out_entity);
```

该 API 只暴露内部数组当前顺序，调用方不得将其当规范顺序或修改 map。比较 candidate hash 与 message hash；校验通过后 full 调内部 full apply，delta 用既有 `break_world_delta_diff(base,target)` 和 `break_world_delta_apply`。World 成功后 `break_net_entity_map_commit(identity_map,&candidate)`，再返回 target；所有失败出口释放 candidate/target。

- [x] **Step 4: 运行 GREEN 与生产变异**

Run:

```bash
cmake --build /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --target test_world_delta_wire test_net_entity_map -j16
ctest --test-dir /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --output-on-failure --no-tests=error -R '^(test_world_delta_wire|test_net_entity_map)$'
```

Expected: 2/2 PASS。分别验证“忽略 identity_hash”“delta 按线上顺序直接 rebind”“full 不 reset”“World apply 前 commit map”判红；恢复后 GREEN。

- [x] **Step 5: 提交 Task 3**

```bash
git add engine/src/ecs/net_entity_map.h engine/src/ecs/net_entity_map.c \
  engine/src/ecs/world_delta_wire.h engine/src/ecs/world_delta_wire.c \
  engine/tests/test_world_delta_wire.c engine/tests/test_net_entity_map.c
git commit -m "feat: commit BRWD identity with world snapshots"
```

---

### Task 4: World Session 每连接接收映射

**Files:**
- Modify: `engine/src/ecs/world_session.h`
- Modify: `engine/src/ecs/world_session.c`
- Modify: `engine/tests/test_world_session.c`

**Interfaces:**
- Consumes: Task 3 的 `break_world_delta_wire_apply_identity`。
- Produces:
  - config 尾部 `u32 identity_capacity; u64 identity_first_id; u32 identity_world_key;`。
  - `bool break_world_session_identity_entity(const BreakWorldSession *, BreakConnectionKey, BreakNetEntityId, Entity *);`
  - `bool break_world_session_identity_id(const BreakWorldSession *, BreakConnectionKey, Entity, BreakNetEntityId *);`

- [x] **Step 1: 写 Session 生命周期与 drain RED**

测试 config 使用 `identity_capacity=8`、first_id=1、world_key=7。增加 helper 将 v2 full/delta 编为 wire，再用现有 `push_bytes` 走 BRFG bridge。核心断言：

```c
ASSERT_TRUE(break_world_session_open(fixture.session, 11u));
ASSERT_TRUE(break_world_session_open(fixture.session, 22u));
ASSERT_EQ(break_world_session_drain(fixture.session, 11u, fixture.remote, 1u), 1u);
ASSERT_TRUE(break_world_session_identity_entity(fixture.session, 11u, 900u, &bound));
ASSERT_FALSE(break_world_session_identity_entity(fixture.session, 22u, 900u, &other));
ASSERT_EQ(break_world_session_identity_id(fixture.session, 11u, bound, &id), true);
ASSERT_EQ(id, 900u);
```

继续验证：drain 前查询 false；A/B 不同 full 不串映射；错误 B delta 保留 B World/map/baseline 且无 ACK；A 正常 delta 不受影响；close/reopen 后旧 id 不存在；rebaseline 请求后、full 成功前保留最后确认 map；identity_capacity=0 时 v1 原测试不变、v2 rejected/need_full 增加且无 ACK；capacity>65536 create 返回 NULL；identity map 分配预算使 open false 时 bridge 不留下可接收连接。

- [x] **Step 2: 编译并确认 RED**

Run:

```bash
cmake --build /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --target test_world_session -j16
```

Expected: FAIL，缺少配置字段和身份查询 API。

- [x] **Step 3: 实现每连接 map 生命周期与 v2 分支**

`BreakWorldSessionConnection` 增加 `BreakNetEntityMap *identity_map`，Session 保存配置。create 校验容量；open 先分配 history/map，再 open bridge，失败逆序清理；close/destroy 释放 map；rebaseline 不提前释放最后确认 map。

`world_session_apply_completion` decode 后按 version 分支：v1 保持当前代码；v2 且无 map 时 reject+NEED_FULL；有 map 时调用 Task 3 API。只有返回 OK 才执行现有 baseline=target、ack_pending=true 和 applied++。查询先解析 connection slot，再调用 map query，失败输出清零。

- [x] **Step 4: 运行 Session 与既有网络回归**

Run:

```bash
cmake --build /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --target test_world_session test_world_session_recovery test_world_session_loopback -j16
ctest --test-dir /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --output-on-failure --no-tests=error \
  -R '^(test_world_session|test_world_session_recovery|test_world_session_loopback)$'
```

Expected: 3/3 PASS。变异“open 失败后 bridge 残留”“close 不释放 map”“v2 apply 失败仍 ACK”“A/B 共享 map”均须 RED，恢复后 GREEN。默认禁用 v2 由独立负例覆盖；旧 v1 apply 自身也拒绝 v2，不把重复的版本分支变异当成额外证据。

- [x] **Step 5: 提交 Task 4**

```bash
git add engine/src/ecs/world_session.h engine/src/ecs/world_session.c \
  engine/tests/test_world_session.c
git commit -m "feat: isolate BRWD identity per world connection"
```

---

### Task 5: 真实双连接、文档与交付门禁

**Files:**
- Modify: `engine/tests/test_world_session_loopback.c`
- Modify: `engine/tests/test_replication_target_contract.cmake`（仅当符号门禁仍需补齐）
- Modify: `docs/design/ecs_snapshot_replication_aoi.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/runtime_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `engine/tests/test_status_ledger.py`
- Modify: `docs/superpowers/specs/2026-12-24-brwd-persistent-identity-design.md`
- Modify: `docs/superpowers/plans/2026-12-24-brwd-persistent-identity.md`

**Interfaces:**
- Consumes: Tasks 1–4 的公开 codec/joint apply/Session 查询。
- Produces: 真实双 socket 证据、最终文档 HEAD 和可审阅推送提交。

- [x] **Step 1: 写真实双连接 RED**

在 loopback fixture 创建 Session 时启用 identity_capacity=8、world_key=7。新增 `world_session_two_sockets_apply_independent_brwd_v2_identity`，使用两个真实 socket A/B 和各自 remote World：A full 绑定 100→Entity1、200→Entity2；B full 绑定 300→Entity1。反序且重复分片到达后先断言未 drain 不变，再 drain 并查询。

A delta 将 100 重绑到 Entity2、UNBIND 200；B delta 将 300 重绑到 Entity2。给 B 再注入 identity_hash 翻转的 delta，断言 B World/map/baseline 不变、need_full 增加且无该包 ACK，同时 A 的正常 ACK 和 map 不受影响。B 合法 full 恢复后再应用一个 delta，close/reopen 后 300 查询 false。用现有 `wait_completed`、`poll_control`、`remote_matches` 和 socket peer 切换，不直接调用 Session bridge 注入 completion。

- [x] **Step 2: 运行真实回路并确认 RED**

Run:

```bash
cmake --build /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --target test_world_session_loopback -j16
```

Expected: 本例作为 Task 1–4 的集成验收可以直接 PASS；若失败，先查测试夹具和实际原因，不得为得到 RED 故意破坏生产代码。另行用生产变异证明该真实回路能抓住回归。

- [x] **Step 3: 最小修正并跑 focused/ASan/LSan**

若 RED 揭示真实缺陷，只做对应最小实现修正。然后运行：

```bash
ctest --test-dir /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --output-on-failure --no-tests=error \
  -R '^(test_net_entity_map|test_world_delta_wire|fuzz_world_delta_wire_smoke|test_world_session|test_world_session_recovery|test_world_session_loopback)$'
cmake -S engine -B /home/timeshift/opensource/break/build-brwd-identity-asan \
  -DCMAKE_BUILD_TYPE=Debug -DCMAKE_C_COMPILER=clang -DENGINE_RHI_BACKEND=opengl \
  -DENGINE_BUILD_TESTS=ON -DENGINE_BUILD_FUZZ_SMOKE=ON \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build /home/timeshift/opensource/break/build-brwd-identity-asan -j16 --target \
  test_net_entity_map test_world_delta_wire fuzz_world_delta_wire \
  test_world_session test_world_session_recovery test_world_session_loopback
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
ctest --test-dir /home/timeshift/opensource/break/build-brwd-identity-asan \
  --output-on-failure --no-tests=error \
  -R '^(test_net_entity_map|test_world_delta_wire|fuzz_world_delta_wire_smoke|test_world_session|test_world_session_recovery|test_world_session_loopback)$'
```

Expected: 普通 6/6、ASan 6/6，无 sanitizer/leak 诊断。变异“共享 A/B map”“失败仍 ACK”“full 不替换 map”必须在真实回路判红。

- [ ] **Step 4: 更新文档与状态台账**

文档写明 v1 兼容、72/17 字节布局、BIND/UNBIND、目标 hash、clone/swap、per-connection 生命周期和真实双 socket 范围。台账新增交付行“BRWD/v2 每连接持久身份接收”，锚点 `world_session_apply_completion` 或最终实际函数名；删除对应 BRWD 接收开放行，但保留 core_app/aspect/自动发布和完整 parity。以 `python3 engine/tests/test_status_ledger.py .` 和 `python3 engine/tests/verify_status_ledger.py .` 的实际输出更新预期，不预写数字。

- [ ] **Step 5: 全量构建、CTest 与仓库合同**

```bash
cmake --build /home/timeshift/opensource/break/build-brwd-identity-session-v2 -j16
cmake --build /home/timeshift/opensource/break/build-brwd-identity-session-v2 -j16 --target \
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
ctest --test-dir /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --output-on-failure --no-tests=error -j3
ctest --test-dir /home/timeshift/opensource/break/build-brwd-identity-session-v2 \
  --output-on-failure --no-tests=error \
  -R '^(test_status_ledger|test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract|test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
git diff --check
```

Expected: 默认构建和 29 个显式 fuzz 目标成功；未过滤 CTest 0 FAIL，既有条件 SKIP 单列；七项合同 7/7。任何失败先查因，不用 focused 结果冒充全量通过。

- [ ] **Step 6: 提交并在最终 HEAD 复验**

先提交 Task 5 测试/实现，再提交文档：

```bash
git add engine/tests/test_world_session_loopback.c
git commit -m "test: verify dual-session BRWD identity receive"
git add docs engine/tests/test_status_ledger.py
git commit -m "docs: record BRWD v2 identity receive"
```

在最终干净 HEAD 重跑 Step 3 普通 focused 与 Step 5 全部门禁；规格状态改为“实现已完成”，计划只勾选实际执行步骤，文档记录真实 SHA 和结果。

- [ ] **Step 7: 推送、远端核对和清理**

```bash
git fetch origin
git log --oneline --left-right origin/master...HEAD
```

若远端前进，普通 merge `origin/master` 后重跑全量门禁；禁止强推。确认主工作树干净后，将 master fast-forward 到最终 SHA，在主树独立构建目录复验，再 `git push origin master`。核对本地和 `origin/master` SHA 相同，并用 `gh run list --limit 10` 找到该 SHA 的主 CI、Windows/Proton 实际运行；runner 容量取消、未配置 lane 或 NOT RUN 不写成产品 PASS。最后仅清理本切片 worktree/临时构建，保留其它工作树、`#326` 和 QNX 暂停状态。
