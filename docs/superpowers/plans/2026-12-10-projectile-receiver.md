# BRPJ 单上游 Session 接收与镜像应用 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 新增一个拥有真实 BRPJ store 的单上游 Session 接收对象，使认证连接的 canonical SPAWN/RETIRE 能安全应用到只读镜像，并具有明确生命周期、统计和换代语义。

**Architecture:** 新 `break_projectile_session` 库只负责 Session handler、连接绑定和 store 所有权；既有 codec/store 不复制或重写。handler 在 logic 线程同步 decode/apply，调用方通过 const borrowed store 查询；不增加队列、远端实体或 core_app 自动接线。

**Tech Stack:** C11、既有 Break Session/codec/store、项目 test framework、PlatformThread、CMake/CTest、Clang ASan+UBSan/LSan、适用 GCC TSan；Snowflake 只经既有 break_net 路径。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-10-projectile-receiver-design.md`；Cry 参考固定 v3.1.2 Build 1742。
- 从 `bb63ac25a10ffe705687b7cc02d8c372173497aa` 继续；规格提交为 `a71e79ce202b82caeb9b66a91951dd2f4e1638ff`。
- 保留外部管理的 `.worktrees/cryengine-projectile-remote` detached HEAD 和另一个 worktree；不 reset/rebase 已推送历史，不强推、不合入 master。
- Snowflake 保持 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改或复制源码。
- BRPJ 固定 88 字节、v1、id `0x4023`；既有 codec、store、BRCE、Session producer/publisher 和 core_app 默认行为不变。
- 一个接收对象拥有 store，终身只允许一次认证 open；close 不清状态、不允许重开。manager 先销毁，接收对象后销毁。
- 非法/错误连接返回 false；STALE 幂等返回 true 且不产生新状态；OVERLOAD 返回 false 且不覆盖旧槽。
- 不包含 core_app 接线、socket loopback、ACK/重试、远端实体/表现、位置复制、预测或远端 Launch。
- 每项生产行为先真实 RED；缺 API 编译/链接 RED 后，兼容桩必须再产生行为 RED。变异实际 RED 后精确恢复并重跑。
- 文档只记录实际结果；动态 Cry、跨机、真实 GPU、实体平台和全进程 Lua/core_app TSan 保持未完成。

---

### Task 1: 公共接收对象、单上游生命周期与构建合同

**Files:**
- Create: `engine/src/network/break_projectile_session.h`
- Create: `engine/src/network/break_projectile_session.c`
- Create: `engine/tests/test_break_projectile_session.c`
- Modify: `engine/CMakeLists.txt`（Snowflake 的 `break_combat` 附近及对应 Session 测试区）
- Modify: `engine/tests/test_public_api_cpp20.cpp:27-50`

**Interfaces:**

```c
typedef struct BreakProjectileSession BreakProjectileSession;
typedef struct {
    u32 capacity;
    u64 level_generation;
} BreakProjectileSessionConfig;
typedef struct {
    u64 spawned;
    u64 retired;
    u64 stale;
    u64 rejected;
    u64 overloaded;
} BreakProjectileSessionStats;

BreakProjectileSession *break_projectile_session_create(
    const BreakProjectileSessionConfig *config);
BreakProjectileReplicaResult break_projectile_session_destroy(
    BreakProjectileSession *session);
bool break_projectile_session_attach(
    BreakProjectileSession *session, BreakSessionManager *manager);
bool break_projectile_session_open(
    BreakProjectileSession *session, BreakConnectionKey connection);
bool break_projectile_session_close(
    BreakProjectileSession *session, BreakConnectionKey connection);
bool break_projectile_session_rebaseline(
    BreakProjectileSession *session, u64 new_level_generation);
const BreakProjectileReplicaStore *break_projectile_session_store(
    const BreakProjectileSession *session);
BreakProjectileReplicaResult break_projectile_session_last_result(
    const BreakProjectileSession *session);
void break_projectile_session_stats(
    const BreakProjectileSession *session, BreakProjectileSessionStats *out);
```

- [x] **Step 1: 先写真实 manager/store 生命周期测试与缺头 RED**

测试包含 `<network/break_projectile_session.h>`、`core/platform_thread.h` 和 `network/break_net_message.h`。建立以下实际夹具，不 mock codec/store/manager：

```c
typedef struct {
    BreakSessionManager *manager;
    BreakProjectileSession *session;
} Fixture;

static bool fixture_init(Fixture *fixture, u32 capacity, u64 level) {
    memset(fixture, 0, sizeof(*fixture));
    BreakSessionConfig manager_config = {0};
    fixture->manager = break_session_manager_create(&manager_config);
    BreakProjectileSessionConfig config = {capacity, level};
    fixture->session = break_projectile_session_create(&config);
    return fixture->manager && fixture->session &&
           break_projectile_session_attach(fixture->session, fixture->manager);
}

static bool authenticate(Fixture *fixture, BreakConnectionKey connection) {
    return break_session_manager_bind(fixture->manager, connection) &&
           break_session_manager_begin_auth(fixture->manager, connection) &&
           break_session_manager_auth_succeeded(fixture->manager, connection);
}

static bool open_authenticated(Fixture *fixture, BreakConnectionKey connection) {
    return authenticate(fixture, connection) &&
           break_projectile_session_open(fixture->session, connection);
}

static void fixture_destroy(Fixture *fixture) {
    break_session_manager_destroy(fixture->manager);
    ASSERT_EQ(break_projectile_session_destroy(fixture->session),
              BREAK_PROJECTILE_REPLICA_OK);
}
```

新增四个测试：

```c
TEST(create_validates_arguments_and_exposes_empty_store) {
    ASSERT_TRUE(break_projectile_session_create(NULL) == NULL);
    BreakProjectileSessionConfig config = {0u, 7u};
    ASSERT_TRUE(break_projectile_session_create(&config) == NULL);
    config.capacity = 65u;
    ASSERT_TRUE(break_projectile_session_create(&config) == NULL);
    config.capacity = 1u;
    config.level_generation = 0u;
    ASSERT_TRUE(break_projectile_session_create(&config) == NULL);
    config.level_generation = 7u;
    BreakProjectileSession *session = break_projectile_session_create(&config);
    ASSERT_NOT_NULL(session);
    ASSERT_EQ(break_projectile_session_last_result(session), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(break_projectile_session_last_result(NULL), BREAK_PROJECTILE_REPLICA_INVALID);
    u32 count = 99u;
    ASSERT_EQ(break_projectile_replica_active_count(
                  break_projectile_session_store(session), &count),
              BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(count, 0u);
    BreakProjectileSessionStats stats;
    break_projectile_session_stats(session, &stats);
    ASSERT_EQ(stats.spawned + stats.retired + stats.stale +
              stats.rejected + stats.overloaded, 0u);
    memset(&stats, 0xa5, sizeof(stats));
    break_projectile_session_stats(NULL, &stats);
    ASSERT_EQ(stats.spawned, 0u);
    ASSERT_EQ(stats.retired, 0u);
    ASSERT_EQ(stats.stale, 0u);
    ASSERT_EQ(stats.rejected, 0u);
    ASSERT_EQ(stats.overloaded, 0u);
    break_projectile_session_stats(session, NULL);
    ASSERT_EQ(break_projectile_session_destroy(session), BREAK_PROJECTILE_REPLICA_OK);
    ASSERT_EQ(break_projectile_session_destroy(NULL), BREAK_PROJECTILE_REPLICA_OK);
}

TEST(attach_open_close_require_single_authenticated_upstream) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init(&fixture, 1u, 7u));
    ASSERT_FALSE(break_projectile_session_attach(fixture.session, fixture.manager));
    ASSERT_FALSE(break_projectile_session_attach(fixture.session, NULL));
    ASSERT_FALSE(break_projectile_session_open(fixture.session, 0u));
    ASSERT_FALSE(break_projectile_session_open(fixture.session, 11u));
    ASSERT_TRUE(open_authenticated(&fixture, 11u));
    ASSERT_FALSE(break_projectile_session_open(fixture.session, 11u));
    ASSERT_FALSE(break_projectile_session_close(fixture.session, 12u));
    ASSERT_TRUE(break_projectile_session_close(fixture.session, 11u));
    ASSERT_FALSE(break_projectile_session_close(fixture.session, 11u));
    ASSERT_FALSE(break_projectile_session_open(fixture.session, 11u));
    fixture_destroy(&fixture);
}

TEST(rebaseline_forwards_to_real_store_without_touching_connection_stats) {
    Fixture fixture;
    ASSERT_TRUE(fixture_init(&fixture, 1u, 7u));
    ASSERT_TRUE(open_authenticated(&fixture, 11u));
    ASSERT_FALSE(break_projectile_session_rebaseline(fixture.session, 7u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_REJECTED);
    ASSERT_FALSE(break_projectile_session_rebaseline(fixture.session, 0u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_INVALID);
    ASSERT_TRUE(break_projectile_session_rebaseline(fixture.session, 8u));
    ASSERT_EQ(break_projectile_session_last_result(fixture.session),
              BREAK_PROJECTILE_REPLICA_OK);
    BreakProjectileSessionStats stats;
    break_projectile_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.spawned + stats.retired + stats.stale +
              stats.rejected + stats.overloaded, 0u);
    fixture_destroy(&fixture);
}
```

非 owner 测试使用项目现有宏：

```c
typedef struct {
    BreakProjectileSession *session;
    BreakProjectileReplicaResult result;
} DestroyProbe;

static PLATFORM_THREAD_RET destroy_off_thread(PLATFORM_THREAD_ARG arg) {
    DestroyProbe *probe = (DestroyProbe *)arg;
    probe->result = break_projectile_session_destroy(probe->session);
    return PLATFORM_THREAD_RETURN;
}
```

测试中的 `DestroyProbe` 同时保存 session 和 result，创建真实 PlatformThread、join 并断言 REJECTED；随后主线程的 active_count 仍为 0 且 destroy 成功。probe 必须比 join 操作活得更久，不在生产对象中使用测试专用字段。

先只添加测试文件和 `test_break_projectile_session` CTest，临时链接现有 `break_projectile_replica break_net`，不创建生产实现。构建：

```bash
cmake --build build-baseline --parallel 3 --target test_break_projectile_session
```

Expected: 因公共头不存在而编译 RED，不是测试逻辑错误。

- [x] **Step 2: 加公共头和兼容桩，取得行为 RED**

创建规格中的公共头；`break_projectile_session.c` 桩只提供符号：create 返回 NULL、destroy 返回 OK、attach/open/close/rebaseline 返回 false、store 返回 NULL、last_result 返回 INVALID、stats 输出零。创建 Snowflake 条件的 `break_projectile_session` 静态库，链接 `break_projectile_replica break_net`，把测试改为链接新库，并在 C++20 公共头测试中加入新头。

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_projectile_session test_public_api_cpp20
./build-baseline/test_break_projectile_session
```

Expected: 编译链接成功；create/open/store/生命周期断言因桩行为 RED。

- [x] **Step 3: 实现真实所有权和单上游状态**

对象只包含以下自有状态，不增加锁或队列：

```c
struct BreakProjectileSession {
    BreakProjectileReplicaStore *store;
    BreakSessionManager *manager;
    BreakConnectionKey connection;
    BreakProjectileSessionStats stats;
    BreakProjectileReplicaResult last_result;
    bool open;
    bool ever_open;
};
```

create 分配对象并用 config 创建真实 store，失败时完整清理，初始 last_result=OK。destroy 先调用 store destroy，非 OK 时不得 free 对象，OK 后才 free。store getter 返回 const borrowed 指针；last_result(NULL)=INVALID；stats 按规格处理 NULL。

attach 用 `break_session_manager_set_message_handler` 注册 BRPJ 的静态 handler，并只在成功后保存 manager。Task 1 的 handler 是明确的接收兼容桩：last_result=REJECTED、rejected++、返回 false；Task 2 会先用合法事件证明它行为 RED。

open 必须检查 manager、非零 key、从未 open、当前未 open 以及 manager 中 AUTHENTICATED；成功才写 connection/open/ever_open。close 只接受当前匹配 open key，设置 open=false，但保留 ever_open/connection/store。rebaseline 调用真实 store，保存 last_result 并只在 OK 返回 true，不修改连接或统计。

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_projectile_session test_public_api_cpp20
./build-baseline/test_break_projectile_session
```

Expected: 四项生命周期测试 GREEN；合法 BRPJ 尚未声明完成。

- [x] **Step 4: 检查生命周期变异并提交**

分别临时允许 close 后重开、忽略 store destroy 的 REJECTED 并释放对象、在同代 rebaseline 返回 true。每项必须被对应测试 RED，恢复后 GREEN。非 owner 释放变异一旦返回错误结果就停止该测试路径，不继续访问已释放对象。

Run:

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_projectile_session|test_break_projectile_replica|test_public_api_cpp20)$'
git diff --check
```

Expected: 3/3 PASS。提交：

```bash
git add engine/src/network/break_projectile_session.h \
  engine/src/network/break_projectile_session.c \
  engine/tests/test_break_projectile_session.c engine/CMakeLists.txt \
  engine/tests/test_public_api_cpp20.cpp
git commit -m "feat(network): add projectile receiver lifecycle"
```

执行记录：实现提交为 `67b2586b`。缺公共头编译 RED 和四项兼容桩行为 RED 已取得；三种生命周期变异均实际 RED 后恢复。主实现复验 receiver **4/4**、focused CTest **3/3**（0.01 秒）。独立任务评审规格与质量通过，无 Critical/Important/Minor；manager handler 的 unchanged-code 警告已按规格的 manager 先销毁、receiver 后销毁约束解决。合法 BRPJ decode/apply 仍由 Task 2 实现，不在本步声称完成。

---

### Task 2: 真实 decode/apply、错误分层、回放、容量与换代

**Files:**
- Modify: `engine/src/network/break_projectile_session.c`
- Modify: `engine/tests/test_break_projectile_session.c`

**Interfaces:**
- Consumes: Task 1 的公共 API、真实 manager/store 和静态 BRPJ handler。
- Produces: 规格 §6 的完整接收结果与统计，不改变公共签名。

- [x] **Step 1: 加入固定事件与真实 adapter-event 注入 helper**

使用 Vec3 的实际 `.e[]` 表示。固定 SPAWN 使用 owner=1、host=2、weapon=1、pos=(1,2,3)、dir=(0,0,2)、vel=(4,5,6)，参数分别指定 event/projectile/level：

```c
static BreakProjectileReplicaEvent spawn_event(u64 event_id, u64 projectile_id, u64 level) {
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_SPAWN;
    event.event_id = event_id;
    event.projectile_id = projectile_id;
    event.level_generation = level;
    event.owner_id = 1u;
    event.host_id = 2u;
    event.weapon_id = 1u;
    event.initial_position = vec3(1.0f, 2.0f, 3.0f);
    event.initial_direction = vec3(0.0f, 0.0f, 2.0f);
    event.inherited_velocity = vec3(4.0f, 5.0f, 6.0f);
    return event;
}

static BreakProjectileReplicaEvent retire_event(u64 event_id, u64 projectile_id, u64 level) {
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_RETIRE;
    event.retirement = BREAK_PROJECTILE_RETIRE_IMPACT;
    event.event_id = event_id;
    event.projectile_id = projectile_id;
    event.level_generation = level;
    return event;
}

static bool deliver_wire(Fixture *fixture, BreakConnectionKey connection,
                         const u8 *bytes, usize size, u16 version, u32 sequence) {
    BreakNetEvent event;
    memset(&event, 0, sizeof(event));
    event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    event.connection_key = connection;
    event.message.message_id = BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA;
    event.message.protocol_version = version;
    event.message.sequence = sequence;
    event.message.data = (void *)bytes;
    event.message.size = size;
    return break_session_manager_apply_adapter_event(fixture->manager, &event);
}

static bool deliver_event(Fixture *fixture, BreakConnectionKey connection,
                          const BreakProjectileReplicaEvent *event, u32 sequence) {
    u8 bytes[BREAK_PROJECTILE_WIRE_BYTES];
    if (break_projectile_replica_encode(event, bytes, sizeof(bytes)) !=
        BREAK_PROJECTILE_WIRE_OK) return false;
    return deliver_wire(fixture, connection, bytes, sizeof(bytes),
                        BREAK_PROJECTILE_WIRE_VERSION, sequence);
}
```

- [x] **Step 2: 写合法出生/退役与失败原子性 RED**

新增 `canonical_spawn_and_retire_reach_owned_store`：capacity=2、level=7，认证打开 11；SPAWN event=41、projectile=2 经 transport sequence=1 后返回 true，last_result=OK、spawned=1、count=1，get 与固定事件逐字段/struct 一致。RETIRE event=42、projectile=2 经 sequence=2 后 retired=1、count=0；get 返回 STALE 且调用前输出不变。

新增 `wrong_connection_and_closed_upstream_cannot_mutate_store`：打开 11，另认证 12；从 12 发送合法 SPAWN 必须 false、last_result=REJECTED、rejected=1、count=0，manager 对 12 仍保持 AUTHENTICATED。从 11 正常 SPAWN 后 close，镜像 count 保持 1；close 后再发为 rejected，且同 key open 仍失败。

Run:

```bash
cmake --build build-baseline --parallel 3 --target test_break_projectile_session
./build-baseline/test_break_projectile_session
```

Expected: Task 1 的 handler 兼容桩使合法 SPAWN/RETIRE 断言行为 RED；不能修改测试来接受空镜像。

- [x] **Step 3: 实现严格 decode/apply 和结果映射**

把 handler 兼容桩替换为规格中的真实流程：open/key/message/id/envelope version 校验，真实 decoder，真实 store apply，last_result 始终记录本次接收结果。

OK 按 kind 增加 spawned/retired 并返回 true；STALE 增加 stale 并返回 true；OVERLOAD 增加 overloaded 并返回 false；INVALID/REJECTED 或其它失败增加 rejected 并返回 false。本地校验失败分别写 INVALID 或 REJECTED，不调用 store。任何失败不得修改镜像或 spawned/retired。

Run:

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_projectile_session test_break_projectile_replica
./build-baseline/test_break_projectile_session
```

Expected: 合法事件和错误连接测试 GREEN，既有生命周期测试不回归。

- [x] **Step 4: 写 replay、全截断、非 canonical 和 registry 分层测试**

新增 `duplicate_and_stale_events_are_idempotent_without_new_state`：

1. SPAWN event=1/projectile=1 sequence=1 为 OK。
2. 完全相同的 adapter sequence=1 重发由 manager 幂等吞掉，receiver stale=0。
3. 同一事件改用新 sequence=2，manager 调用 handler，store 返回 STALE、receiver stale=1，状态不增加。
4. event=1/projectile=2、未知 id 的 RETIRE、重复退役和退役后同 id SPAWN 分别用新 transport sequence，全部 STALE 且不改变镜像。
5. 合法 RETIRE 只产生一次 retired；get 输出原子性保持。

新增 `malformed_payloads_fail_at_codec_without_mutating_store`：从一个真实编码 SPAWN 保存 88 字节 golden；在相同已认证连接上逐个发送 0..87 的所有长度，以及尾字节不变的内部 magic/version/kind/flags、position NaN、零 direction 和带非零 owner 的 RETIRE 变异。每个 handler 输入使用新的 transport sequence，预期 false、last_result=INVALID、rejected 精确增加、count=0，manager 不关闭非 AUTH handler 失败连接。

新增 `over_limit_and_wrong_envelope_version_stop_before_receiver`：分别在 fresh fixture 中发送 89 字节尾随与 envelope version=2，manager 返回 false、last apply result=INVALID、连接进入 CLOSING，receiver 统计仍全零。不要用这两个用例冒充 handler 的 codec rejected 计数。

Run 同一测试二进制。Expected: 当前真实实现已通过合法路径；若这些新测试因实现遗漏而 RED，先记录再修复，不能跳过全截断或内部版本断言。

- [x] **Step 5: 写容量释放和显式换代测试**

新增 `overload_rebaseline_and_generation_replay_preserve_store`：

1. capacity=1 接受 event=1/projectile=1；event=2/projectile=2 必须 OVERLOAD、overloaded=1、last_result=OVERLOAD，旧记录逐字段不变且新 id get=STALE。
2. RETIRE event=3/projectile=1 后释放槽；event=4/projectile=3 可接受。
3. 同代/零代 rebaseline 分别 REJECTED/INVALID，原记录不变。
4. rebaseline 到 8 后 count=0。新代 event=1/projectile=1 仍必须 STALE，因为 event 高水位保留；随后新代 event=5/projectile=1 才 OK。旧 level=7 的更高 event=6 也必须 STALE。
5. stats 的 spawned/retired/stale/overloaded 与每一步精确一致；rejected 不被 STALE/OVERLOAD 混算。

Run:

```bash
./build-baseline/test_break_projectile_session
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_projectile_session|test_break_projectile_replica|test_break_combat_session|test_break_net_registry|test_public_api_cpp20)$'
```

Expected: 直接全 GREEN，CTest 5/5 PASS。

- [x] **Step 6: 变异并提交真实接收**

分别临时：接受错误 connection；把 STALE 当成新 SPAWN 计数；满容量覆盖 slot 0；store rebaseline 清零 `last_event_id`；非 owner destroy 仍释放；在 RETIRE decode 后补填 owner。每项必须由本测试二进制实际 RED，精确恢复并重跑。store 临时变异只能用于验证后精确恢复，不纳入提交。

提交：

```bash
git add engine/src/network/break_projectile_session.c \
  engine/tests/test_break_projectile_session.c
git commit -m "feat(network): apply projectile replica session events"
```

执行记录：实现提交为 `636fad7125f59f0c0207d5a5241196f826bcfdfa`。合法 SPAWN/RETIRE 在 Task 1 拒绝桩上取得行为 RED；真实实现后，回放、错误分层、容量和换代均通过。六种生产/既有 store 变异均实际 RED，hash 确认精确恢复。主实现复验 receiver **10/10**、focused CTest **5/5**（0.02 秒）。独立任务评审规格与质量通过，无 Critical/Important/Minor。

---

### Task 3: 文档、独立评审、完整门禁与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-10-projectile-receiver-design.md`
- Modify: `docs/superpowers/plans/2026-12-10-projectile-receiver.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Produces: `CRY-NETWORK-PROJECTILE-RECEIVE-001` 的 source-derived + unit + real Session/store handler 证据，不产生 core_app/远端实体声明。

- [x] **Step 1: 同步事实并做 whole-branch 独立评审**

记录单上游一次性 open、manager 先销毁、STALE/OVERLOAD 分层、失败原子性、容量与换代，以及实际内部测试数量。明确 core_app 仍未接线，没有 socket loopback、实体或远端 Launch。

调用 `superpowers:requesting-code-review`，评审 `bb63ac25a10ffe705687b7cc02d8c372173497aa..HEAD` 的实际完整差异，覆盖规格、计划、实现和文档。Critical/Important 必须先 RED 再修复并 scoped 复审；Minor 记录且由终审分诊，不静默丢弃。

文档部分执行记录：已依据 Tasks 1–2 报告同步八个指定文档，记录实现提交 `67b2586b90d438d757f8967466671f73052062b2`、`636fad7125f59f0c0207d5a5241196f826bcfdfa`，receiver **10/10**、focused CTest **5/5** 及六项实际行为变异 RED/精确恢复证据。新 parity id 为 `CRY-NETWORK-PROJECTILE-RECEIVE-001`，证据仅含 source-derived、unit 和真实 Session/store handler。后续 whole-branch 评审、`c57ed542` 的 NULL stats 修复复审和完整本地门禁均已完成，无开放发现；验证提交 `ec8b0b650ab91fbea260fdf99e14e30d74463522` 的三项最终 HEAD 合同通过并已首轮 fast-forward 推送，CI=NOT RUN、PR=[]。最终状态提交不自引用 SHA。checkbox 由 controller 按实际进度维护。

执行记录：whole-branch 评审覆盖 `bb63ac25..33f61c01`，发现 NULL session stats 未清零及测试未断言。`c57ed5428604d2bdd311601547d5794c46da0d71` 先污染输出取得 RED，再最小修复并逐项断言；scoped 复审为 ADDRESSED，无新破坏或开放发现。主实现复验 receiver **10/10**、focused **5/5**（0.02 秒）。populated-store malformed-input 仅作为非阻断后续测试建议，不留 deferred 缺陷。

- [x] **Step 2: focused、全部 fuzz、no-tests 与 sanitizer**

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_projectile_session|test_break_combat_session|test_break_projectile_replica|test_break_net_registry|test_break_combat_wire|test_core_app_combat|test_core_app_net_transport|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_public_api_cpp20|test_ci_execution_semantics)$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  test_break_projectile_session test_break_combat_session test_break_net_registry \
  test_break_projectile_replica test_public_api_cpp20 fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_projectile_session|test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20|fuzz_projectile_replica_smoke)$'
cmake --build build-combat-tsan --parallel 3 --target \
  test_break_projectile_session test_break_combat_session test_break_projectile_replica
./build-combat-tsan/test_break_projectile_session
./build-combat-tsan/test_break_combat_session
./build-combat-tsan/test_break_projectile_replica
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
```

记录实际选择数量、退出码和诊断。若既有 sanitizer 树缺 target，先普通 `cmake -S engine -B <tree>` 再生效，不增加私有脚本。不外推为全进程 Lua/core_app TSan。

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

本切片新增一个 CTest，推导总数 **653 = 649 PASS + 4 个既有 SKIP + 0 FAIL**，fuzz 仍为 36；以实际输出为准，不把 skip 计为 PASS。

执行记录：focused **11/11**（23.25 秒）、全部 fuzz **36/36**（6.65 秒）；ASan+UBSan/LSan **6/6**（0.04 秒），无诊断；TSan 直接 receiver **10/10**、Session **35/35**、BRPJ **10/10**，无 TSan 诊断。no-tests `core_app` 在全量前后构建成功。完整普通构建和显式 fuzz target 成功；未过滤 CTest 实测 **653 项 = 649 PASS + 4 个既有条件 SKIP + 0 FAIL**（372.79 秒），门禁链退出码为 0。skip 为 D3D12 dependency gate 与三个 core_app NM 能力合同，不计执行 PASS。命名/编码/CI 执行语义 **3/3 PASS**（3.56 秒），`git diff --check` 通过；只有既有 Lua `tmpnam` 链接警告。

- [x] **Step 4: 验证提交与最终 HEAD 合同**

```bash
git add docs/superpowers/specs/2026-12-10-projectile-receiver-design.md \
  docs/superpowers/plans/2026-12-10-projectile-receiver.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record projectile receiver verification"
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS；文档再次改变 HEAD 时重跑同一命令。

- [x] **Step 5: fast-forward 推送和远端核对**

推送前远端必须仍是本地祖先，工作区干净；若远端前进则停止，不强推。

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

执行记录：验证提交 `ec8b0b650ab91fbea260fdf99e14e30d74463522` 的最终 HEAD 合同 **3/3 PASS**（176.77 秒）。推送前远端为 `bb63ac25a10ffe705687b7cc02d8c372173497aa`，推送后 `ls-remote` 返回验证提交；首轮 Actions 为空、PR 为 `[]`，所以 CI 为 NOT RUN，不是 PASS。最终状态提交不自引用 SHA，其完整值由最终 `ls-remote` 与交付回复提供。

## 计划自审记录

- 规格 §1–3 的独立单上游方案由 Global Constraints 和 Task 1 落实；没有多连接共享 store 或额外 inbound 队列。
- 规格 §4 的公共类型、所有 API、const store 查询、C++20 和 CMake 由 Task 1 落实。
- 规格 §5 的认证 open、终身一次绑定、close 不重置、显式换代、非 owner destroy 和 manager 顺序由 Task 1 的真实测试覆盖。
- 规格 §6 的 decode/apply、错误分层、STALE/OVERLOAD、统计与失败原子性由 Task 2 的真实 manager/store 测试覆盖。
- 规格 §7 的缺 API/桩 RED、回放、全截断、容量、换代和六项变异由 Task 1/2 落实。
- 规格 §8 的文档、独立评审、sanitizer、完整门禁和远端事务由 Task 3 落实。
- 类型一致：Vec3 只用 `.e[]`；event/projectile/level 为 u64；destroy/last_result 使用 `BreakProjectileReplicaResult`；open/close/attach/rebaseline 返回 bool；统计字段为 u64。
- `test_ci_execution_semantics` 只有 CTest 注册，没有同名构建 target；不得传给 `cmake --build`。
