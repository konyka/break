# 生产 core_app BRCE 权威战斗镜像 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让正式 `core_app --connect` 严格接收并应用 canonical BRCE，到只读健康/死亡镜像，在真实生产回路中验证 SHOT/DAMAGE，并以独立 canonical 回路验证 DEATH/REVIVE、重放和换代。

**Architecture:** 新增无 socket、无 World/kernel 所有权的固定容量值对象 `CoreAppRemoteCombatMirror`，由 `CoreAppRemoteClient` 以值拥有。镜像复用 `break_combat_wire` 做 canonical 校验/重放比较；remote 宿主负责 Snowflake envelope、CSNP 换代、错误传播、trace 和只读公开查询。canonical peer 与真实生产服务端/生产客户端/fire-only 三进程回路分别验收，互不冒充。

**Tech Stack:** C11、现有 `break_combat`/`break_online`/`core_app_remote`、Snowflake TLS/AUTH-v2、CMake/CTest、Clang ASan+UBSan/LSan、GCC TSan；无新第三方依赖。

## Global Constraints

- 唯一设计规格：`docs/superpowers/specs/2026-12-11-core-app-remote-combat-design.md`；Cry 参考固定 **v3.1.2 Build 1742**。
- 代码基线 `43de64387f87d25472bc015b1fc468e9df2ad92d`；规格提交 `2409c2f0055563e1df6fc2b0c205f8e9cf0190b6`。保留 detached worktree 和全部 sibling worktree；不 reset/rebase 已推送历史，不强推、不合入 master。
- Snowflake 固定 `/home/timeshift/opensource/snowflake` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改、不复制其实现，不清理其已有未跟踪内容。
- 不改 BRCF/BRCE/BRPJ 字节、消息 id、registry phase 或 Snowflake pin。网络 I/O 继续使用正式 remote 的 Snowflake socket/poller/TLS/buffer。
- 客户端不调用权威伤害/复活命令，不创建可变 World/kernel，不根据报文自行计算伤害；只消费权威结果。
- 当前身份仅覆盖既有 core_app User/Chaser；不声称通用多人、NPC、远端实体/表现或跨 World 路由。
- `test_core_app_net_client` 只作 fire-only 触发端；正式 `core_app --connect` 才是本切片生产接收端。canonical peer 不是生产服务端。
- 不在这个计划接入生产 BRCF 开火或战斗 Aspect；不声称 BRCE/Aspect 跨通道收敛、late-join、自动重连或完整 Cry parity。
- 每项行为先 RED 后 GREEN；编译/链接失败不冒充生产行为 RED。不提交仍处于已知 RED 的实现；临时变异必须精确恢复并重跑 GREEN。
- 文档只写实际执行结果。前序 658 项、CI、sanitizer 或远端 SHA 不转记为本切片结果；生产 full-process Lua/core_app TSan 继续 NOT RUN。

## 文件职责

- Create `engine/apps/core_app/core_app_remote_combat.h`：应用私有镜像存储和窄接口；不暴露 socket。
- Create `engine/apps/core_app/core_app_remote_combat.c`：事件准入、最新事件幂等、健康/死亡/复活镜像、换代和统计投影。
- Modify `engine/apps/core_app/core_app_remote.h`：尾部追加战斗 stats，声明只读 `CoreAppRemoteCombatState` 查询。
- Modify `engine/apps/core_app/core_app_remote.c`：以值拥有镜像，绑定固定身份，dispatch BRCE，接入 CSNP 换代和 trace。
- Create `engine/tests/test_core_app_remote_combat.c`：无网络的镜像 TDD。
- Modify `engine/tests/test_core_app_remote_driver.c`：初始查询和 post-commit trace-failure 组件合同。
- Modify `engine/tests/test_core_app_remote_peer.c`：canonical BRCE 正常、早期、冲突重放和 trace-failure 对端。
- Create `engine/tests/test_core_app_remote_combat.cmake`：真实生产 CLI 与组件用例驱动及精确断言。
- Modify `engine/tests/test_core_app_remote_projectile_production.cmake`：保留全部旧断言并增加真实生产 BRCE 断言。
- Modify `engine/CMakeLists.txt`：镜像库、直接测试、链接和唯一新网络 CTest。
- Modify `engine/tests/test_ci_execution_semantics.cmake` 与 `.github/workflows/ci.yml`：macOS Snowflake 选择从实际 36 增到 37；只证明配置。

---

### Task 1: 无网络权威战斗镜像与只读 API

**Files:**
- Create: `engine/apps/core_app/core_app_remote_combat.h`
- Create: `engine/apps/core_app/core_app_remote_combat.c`
- Modify: `engine/apps/core_app/core_app_remote.h`
- Modify: `engine/apps/core_app/core_app_remote.c`
- Create: `engine/tests/test_core_app_remote_combat.c`
- Modify: `engine/tests/test_core_app_remote_driver.c:87-203`
- Modify: `engine/CMakeLists.txt:901-905,2060-2065,5842-5847,6558-6564`

**Interfaces:**
- Consumes: `BreakCombatEvent`、`break_combat_event_encode()`、`BreakRuntimeError`、既有 `CoreAppRemoteClient` 创建/销毁和 `break_aspect_aoi_id()`。
- Produces: Task 2 使用的 `CoreAppRemoteCombatMirror` 值字段、`*_accept_level`、`*_apply`、`*_write_stats` 和公开 `core_app_remote_combat_state()`。

- [x] **Step 1: 定义精确类型、最小桩和失败测试**

`core_app_remote.h` 增加 `ecs/net_entity_map.h` 包含、下列公开值类型和函数；在 `CoreAppRemoteStats` 尾部逐字追加规格中的十一个字段：

```c
typedef struct CoreAppRemoteCombatState {
    u64 target;
    u64 level;
    u64 transaction;
    i32 health;
    u32 dead;
    u32 valid;
} CoreAppRemoteCombatState;

bool core_app_remote_combat_state(const CoreAppRemoteClient *client,
                                  BreakNetEntityId target,
                                  CoreAppRemoteCombatState *out);
```

私有头定义完整镜像，不用不透明堆分配：

```c
typedef enum CoreAppRemoteCombatHealthOrigin {
    CORE_APP_REMOTE_COMBAT_HEALTH_NONE = 0,
    CORE_APP_REMOTE_COMBAT_HEALTH_DAMAGE,
    CORE_APP_REMOTE_COMBAT_HEALTH_DEATH,
    CORE_APP_REMOTE_COMBAT_HEALTH_REVIVE
} CoreAppRemoteCombatHealthOrigin;

typedef struct CoreAppRemoteCombatMirror {
    BreakNetEntityId source_id;
    CoreAppRemoteCombatState target;
    CoreAppRemoteCombatHealthOrigin health_origin;
    u64 accepted_level;
    u64 event_highwater;
    BreakCombatEvent last_event;
    u64 shots;
    u64 damage_events;
    u64 death_events;
    u64 revive_events;
    u64 duplicates;
} CoreAppRemoteCombatMirror;

bool core_app_remote_combat_mirror_init(CoreAppRemoteCombatMirror *mirror,
                                        BreakNetEntityId source,
                                        BreakNetEntityId target);
BreakRuntimeError core_app_remote_combat_mirror_accept_level(
    CoreAppRemoteCombatMirror *mirror, u64 level);
BreakRuntimeError core_app_remote_combat_mirror_apply(
    CoreAppRemoteCombatMirror *mirror, const BreakCombatEvent *event);
bool core_app_remote_combat_mirror_state(
    const CoreAppRemoteCombatMirror *mirror, BreakNetEntityId target,
    CoreAppRemoteCombatState *out);
void core_app_remote_combat_mirror_write_stats(
    const CoreAppRemoteCombatMirror *mirror, CoreAppRemoteStats *stats);
```

`CoreAppRemoteClient` 增加 `CoreAppRemoteCombatMirror combat;`。创建时以 handle `{1,1}`/`{2,1}` 的 `break_aspect_aoi_id` 初始化 source/target；失败走现有 destroy/NULL。公开查询转发 `core_app_remote_combat_mirror_state()`，NULL client/out 或未知 id 返回 false 并清零非 NULL out；已知 target 在未接收健康前返回 true、`valid=0`。

`test_core_app_remote_combat.c` 使用现有 `TEST/RUN_TEST` 框架。固定直接测试 source=100、target=200，合法事件经 canonical encode→decode 后才进入 apply；非法 kind/flag/浮点作为独立的直接 apply 负输入，不要求合法事件 helper 接受它们。首个 RED 必须是实际状态断言，不是缺符号：

```c
static BreakCombatEvent canonical_event(BreakCombatEventKind kind, u64 id,
                                        u64 transaction, i32 health) {
    BreakCombatEvent input;
    BreakCombatEvent decoded;
    u8 bytes[BREAK_COMBAT_EVENT_BYTES];
    memset(&input, 0, sizeof(input));
    input.kind = kind;
    input.level_generation = 1u;
    input.event_id = id;
    input.transaction = transaction;
    input.source = 100u;
    input.target = kind == BREAK_COMBAT_EVENT_SHOT ? 0u : 200u;
    input.weapon_id = kind == BREAK_COMBAT_EVENT_REVIVE ? 0u : 1u;
    input.health = health;
    input.hit_distance = 1.0f;
    if (break_combat_event_encode(&input, bytes, sizeof(bytes)) != BREAK_COMBAT_WIRE_OK ||
        break_combat_event_decode(bytes, sizeof(bytes), &decoded) != BREAK_COMBAT_WIRE_OK) {
        abort();
    }
    return decoded;
}

TEST(damage_applies_authoritative_health) {
    CoreAppRemoteCombatMirror mirror;
    ASSERT_TRUE(core_app_remote_combat_mirror_init(&mirror, 100u, 200u));
    ASSERT_EQ(core_app_remote_combat_mirror_accept_level(&mirror, 1u), BREAK_RUNTIME_OK);
    BreakCombatEvent event = canonical_event(BREAK_COMBAT_EVENT_DAMAGE, 7u, 4u, 93);
    ASSERT_EQ(core_app_remote_combat_mirror_apply(&mirror, &event), BREAK_RUNTIME_OK);
    CoreAppRemoteCombatState state;
    ASSERT_TRUE(core_app_remote_combat_mirror_state(&mirror, 200u, &state));
    ASSERT_EQ(state.valid, 1u);
    ASSERT_EQ(state.health, 93);
    ASSERT_EQ(state.transaction, 4u);
    ASSERT_EQ(mirror.event_highwater, 7u);
    ASSERT_EQ(mirror.damage_events, 1u);
}
```

在实现前让 apply 桩返回 `BREAK_RUNTIME_REJECTED`，其它查询/初始化保持最小真实行为。直接测试还必须覆盖：

- SHOT 增加 shots，不写健康或健康 transaction；DAMAGE 跳号允许，首次 health=100 拒绝，已有健康时只能严格下降且 transaction 严格增加；另以新 event id + 相同 transaction + 更低健康固定 transaction 拒绝，供 Task 2 的 `<=`→`<` 变异使用。
- 最新相同 DAMAGE 重放返回 OK、duplicates=1、damage 计数不变；同号 health 改变和较低 id 均 REJECTED。
- 致死 DAMAGE 只改健康；DEATH 设置 dead 且只计一次；新 id 的第二次 DEATH、死亡后 DAMAGE、同 transaction 但健康不匹配均拒绝。
- 独立权威 DEATH 可在没有伤害前驱时建立 dead 镜像，但不能增加 damage 计数；REVIVE 要求已死亡、weapon=0、正健康和更大 transaction，重复 REVIVE 或 weapon=1 拒绝。
- 同 level `accept_level` 清不了状态，level=0 为 INVALID，较低 level 为 STALE；更高 level 清 valid/health/dead/transaction，保留事件高水位和累计计数，新代 transaction=1 可接受，旧代事件为 STALE。
- 错误 source/target、零 transaction、错误 weapon、非法 kind/flag/浮点均在提交前失败。失败前后对初始化后的完整 mirror 做 `memcmp`，包括高水位、last_event、origin、计数和 target 均不变。
- 已知 id 的无效状态查询与未知 id 失败不同；stats 在无有效健康时全部新增字段为零，有效后投影真实 target/level/health/dead/valid。

`test_core_app_remote_driver --self-test` 继续逐字节要求初始 stats 全零，并增加 NULL/未知 target 查询失败及已知固定 target 的 `valid=0` 检查。

CMake 新增 `core_app_remote_combat` 静态库，链接 `break_combat`；直接测试链接该库并包含 `apps/core_app`。正常和测试 `core_app_remote` 都显式链接 `core_app_remote_combat break_online`，不依赖 `break_net` 的传递链接碰巧满足符号。

- [x] **Step 2: 构建桩并取得行为 RED**

```bash
cmake --build build-baseline --parallel 3 --target \
  test_core_app_remote_combat test_core_app_remote_driver
./build-baseline/test_core_app_remote_combat
./build-baseline/test_core_app_remote_driver --self-test \
  build-baseline/remote-combat-task1-self-test.report
```

Expected: 构建成功；直接测试因 apply 桩没有提交 health=93 而 RED。初始查询/全零 stats 应通过。保存实际输出；不把编译错误当作该 RED。

- [x] **Step 3: 实现原子镜像状态机**

初始化将完整 mirror 清零，验证 source/target 非零且不同，再保存 `target.target=target`。`accept_level` 必须精确实现：

```c
BreakRuntimeError core_app_remote_combat_mirror_accept_level(
    CoreAppRemoteCombatMirror *mirror, u64 level) {
    if (!mirror || level == 0u) return BREAK_RUNTIME_INVALID;
    if (level < mirror->accepted_level) return BREAK_RUNTIME_STALE;
    if (level == mirror->accepted_level) return BREAK_RUNTIME_OK;
    mirror->accepted_level = level;
    mirror->target.level = 0u;
    mirror->target.transaction = 0u;
    mirror->target.health = 0;
    mirror->target.dead = 0u;
    mirror->target.valid = 0u;
    mirror->health_origin = CORE_APP_REMOTE_COMBAT_HEALTH_NONE;
    return BREAK_RUNTIME_OK;
}
```

apply 先用 canonical encoder 验证直接输入并生成固定 80 字节；最新事件比较也编码 `last_event` 后 `memcmp` 这 80 字节，因此比较所有线字段而不比较结构体 padding。核心提交结构如下，switch 的每个分支必须逐项实现 Step 1 的完整条件：

```c
static void commit_new(CoreAppRemoteCombatMirror *mirror,
                       const BreakCombatEvent *event,
                       const CoreAppRemoteCombatState *next_target,
                       CoreAppRemoteCombatHealthOrigin next_origin) {
    if (next_target) {
        mirror->target = *next_target;
        mirror->health_origin = next_origin;
    }
    mirror->last_event = *event;
    mirror->event_highwater = event->event_id;
}
```

实际 apply 顺序固定为：NULL/level 门槛；canonical encode；source/target/transaction/kind-specific weapon 校验；`event_id < highwater` 或同号异内容拒绝；最新完全相同事件只增加 duplicates 并返回 OK；kind-specific 预检；对局部 `next = mirror->target` 做健康修改；最后调用 `commit_new` 并只增加对应 kind 计数。任何 return 错误都不得先写 mirror。

DAMAGE/DEATH/REVIVE 的局部状态统一设置 `next.valid=1`、`next.level=event->level_generation`、`next.health=event->health`、`next.transaction=event->transaction`。DAMAGE 设置 origin=DAMAGE 而保留 `next.dead=0`；DEATH 设置 origin=DEATH、`next.dead=1`；REVIVE 设置 origin=REVIVE、`next.dead=0`。SHOT 不传 next_target，不写 target。DEATH 在 `next.valid && event->transaction == next.transaction` 时要求 origin=DAMAGE 且健康相同；更小 transaction 拒绝，更大 transaction 可作为无历史独立死亡。REVIVE 必须已有 `valid && dead` 且 transaction 更大。

`mirror_state` 对已知 target 返回值拷贝，包括 invalid 时的固定 target；未知目标清零 out 并返回 false。`write_stats` 只写新增字段，绝不清除旧 stats；无有效健康时显式清零 target/level/health/dead/valid，有效时复制当前 target。所有计数和高水位直接来自 mirror。

- [x] **Step 4: 重跑直接测试与初始宿主合同**

重跑 Step 2 两条命令，再运行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^(test_core_app_remote_combat|test_break_combat_wire)$'
```

Expected: 全部 PASS；没有 sanitizer 输出或初始 stats 非零。若测试没有杀死某个事务/重放分支，先补具体断言再进入 Task 2。

- [x] **Step 5: 提交 Task 1 的 GREEN 切片**

```bash
git add engine/apps/core_app/core_app_remote_combat.h \
  engine/apps/core_app/core_app_remote_combat.c \
  engine/apps/core_app/core_app_remote.h \
  engine/apps/core_app/core_app_remote.c \
  engine/tests/test_core_app_remote_combat.c \
  engine/tests/test_core_app_remote_driver.c engine/CMakeLists.txt
git commit -m "feat(core_app): add authoritative combat event mirror"
```

---

### Task 2: 真实 BRCE 生产接收、协议对抗和生产组合

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/tests/test_core_app_remote_peer.c`
- Modify: `engine/tests/test_core_app_remote_driver.c`
- Create: `engine/tests/test_core_app_remote_combat.cmake`
- Modify: `engine/tests/test_core_app_remote_projectile_production.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/tests/test_ci_execution_semantics.cmake:373-413`
- Modify: `.github/workflows/ci.yml:1512-1523`

**Interfaces:**
- Consumes: Task 1 全部 mirror 接口、现有 `peer_send_full()`、`peer_send_snapshot()`、`peer_send()`、`peer_next()` 和 `test_core_app_remote_launch.cmake` 的 `EXPECTED_RC`。
- Produces: `test_core_app_network_remote_combat`、peer `combat*` 模式、生产 remote BRCE dispatch/换代/trace，以及既有三个生产 projectile 回路的新 BRCE 证据。

- [x] **Step 1: 写 canonical BRCE peer 和真实生产断言**

peer 新增 `break_combat_wire.h`/`break_online_aspect.h` 包含和 `break_online` 显式链接。helper 不手工拼 payload：

```c
static BreakNetEntityId peer_actor_id(u32 index) {
    BreakOnlineHandle handle = {index, 1u};
    return break_aspect_aoi_id(handle);
}

static bool peer_send_combat(RemoteTestPeer *peer, BreakCombatEventKind kind,
                             u64 id, u64 level, u64 transaction, i32 health) {
    BreakCombatEvent event;
    u8 payload[BREAK_COMBAT_EVENT_BYTES];
    memset(&event, 0, sizeof(event));
    event.kind = kind;
    event.flags = kind == BREAK_COMBAT_EVENT_SHOT ? 0u : BREAK_COMBAT_EVENT_FLAG_HIT;
    event.level_generation = level;
    event.event_id = id;
    event.transaction = transaction;
    event.source = peer_actor_id(1u);
    event.target = kind == BREAK_COMBAT_EVENT_SHOT ? 0u : peer_actor_id(2u);
    event.weapon_id = kind == BREAK_COMBAT_EVENT_REVIVE ? 0u : 1u;
    event.health = health;
    event.hit_distance = 1.0f;
    return break_combat_event_encode(&event, payload, sizeof(payload)) == BREAK_COMBAT_WIRE_OK &&
           peer_send(peer, BREAK_NET_MESSAGE_ID_COMBAT_EVENT,
                     BREAK_COMBAT_WIRE_VERSION, payload, sizeof(payload));
}
```

正常 `combat` 顺序严格为：

```c
bool ok = peer_send_snapshot(&peer, 1u, 1u) && peer_send_full(&peer);
BreakNetEnvelope ack;
if (ok) {
    ok = peer_next(&peer, &ack) &&
         ack.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
}
ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_SHOT,   1u, 1u, 1u, 0);
ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 2u, 1u, 1u, 93);
ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 2u, 1u, 1u, 93); /* 新 envelope sequence */
ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 3u, 1u, 2u, 0);
ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DEATH,  4u, 1u, 2u, 0);
ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_REVIVE, 5u, 1u, 3u, 100);
ok = ok && peer_send_snapshot(&peer, 2u, 2u); /* 不发不存在的 level-2 World full */
ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 6u, 2u, 1u, 93);
```

最后以同样的 `ok = ok && ...` 链发送既有 clock request，等 kind=REPLY 且相同 t0 的真实响应后关闭；任何发送、ACK 或 barrier 失败都使 peer 非零退出。其它模式：

- `combat_before_snapshot`：welcome 后直接 `DAMAGE(id=1,level=1,transaction=1,health=93)`。
- `combat_conflicting_replay`：CSNP 1 + full + ACK，`DAMAGE(id=1,health=93)`，再以新 envelope sequence 发 `DAMAGE(id=1,health=92)`。
- `combat_trace_failure`：CSNP 1 后只发 `DAMAGE(id=1,health=93)`，不发 World full；flush 后关闭。组件 driver 用只读 `FILE *bad_trace=fopen(ca_file,"rb")` 驱动实际 remote。

在 peer mode 识别、usage 和分发中注册四个完整字符串，不改变既有模式。

- [x] **Step 2: 写生产 CLI/组件 driver 和精确结果**

创建 `test_core_app_remote_combat.cmake`，复用 launcher 的 `CORE_APP/PORT_FILE/CA_FILE/TRACE_FILE/EXPECTED_RC` 参数协议。正常用例 peer/client 都必须 0；早期和冲突用例 launcher `EXPECTED_RC=2` 且 peer=0；所有 port 文件必须清理。

正常 trace 的业务行严格按以下顺序，重复 DAMAGE 不得产生第四条业务 damage 行：

```text
kind=shot event_id=1 level=1 transaction=1 source=4294967297 target=0 weapon=1 health=0 dead=0 valid=0
kind=damage event_id=2 level=1 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1
kind=damage event_id=3 level=1 transaction=2 source=4294967297 target=4294967298 weapon=1 health=0 dead=0 valid=1
kind=death event_id=4 level=1 transaction=2 source=4294967297 target=4294967298 weapon=1 health=0 dead=1 valid=1
kind=revive event_id=5 level=1 transaction=3 source=4294967297 target=4294967298 weapon=0 health=100 dead=0 valid=1
event=network_client_combat_rebaseline level=2 health_valid=0
kind=damage event_id=6 level=2 transaction=1 source=4294967297 target=4294967298 weapon=1 health=93 dead=0 valid=1
```

正常最终统计必须包含：

```text
applied=1 rebased=1 acks=1 need_full=0 errors=0
combat_shots=1 combat_damage_events=3 combat_death_events=1 combat_revive_events=1
combat_duplicates=1 combat_event_highwater=6 combat_target=4294967298
combat_health_level=2 combat_health=93 combat_dead=0 combat_health_valid=1
```

该 canonical 正常用例没有 BRPJ，还须精确要求全部 `projectile_*` 统计为零，证明 BRCE 不会误初始化或推进 projectile receiver。

早期用例要求 `applied=0 errors=1` 且全部战斗计数、高水位、target、health level/health/dead/valid 为零。冲突用例要求 `applied=1 errors=1 combat_damage_events=1 combat_duplicates=0 combat_event_highwater=1 combat_health=93 combat_health_valid=1`，且没有 health=92 的已提交业务行。

在 `test_core_app_remote_driver.c` 新增 `combat_trace_failure` 模式。它复用 `wait_port()`/`valid_config()`，连接后第一次 `core_app_remote_run(client,0,bad_trace)` 必须 FAILED，第二次 run 必须仍是 FAILED；随后同时检查 stats 和公开查询：

```c
BreakOnlineHandle target_handle = {2u, 1u};
BreakNetEntityId target = break_aspect_aoi_id(target_handle);
CoreAppRemoteCombatState state;
bool state_ok = core_app_remote_combat_state(client, target, &state);
bool ok = first == BREAK_RUNTIME_FAILED && second == BREAK_RUNTIME_FAILED &&
          stats.applied_packets == 0u && stats.protocol_errors == 0u &&
          stats.combat_damage_events == 1u && stats.combat_event_highwater == 1u &&
          stats.combat_target == target && stats.combat_health == 93 &&
          stats.combat_health_valid == 1u && state_ok && state.valid == 1u &&
          state.level == 1u && state.transaction == 1u && state.health == 93 &&
          state.dead == 0u;
```

报告至少包含 `first/second/applied/errors/damage/highwater/health/valid/state_ok`。这证明 trace 失败是 post-commit fatal，不增加协议错误、不清空已提交健康。将该模式加入 main 和 usage；它是组件合同，不代替正式 CLI 正常/负例。

- [x] **Step 3: 注册唯一新 CTest，并做 CI 配置 RED→GREEN**

在 remote projectile 测试附近注册 `test_core_app_network_remote_combat`，传入 `CORE_APP REMOTE_PEER REMOTE_CLIENT WORK_DIR TLS_CERT TLS_KEY`，调用新 driver，标签 `network;snowflake;core_app;combat`，TIMEOUT 180。

先只在 `test_ci_execution_semantics.cmake` 的 remote foreach 中加入该测试，并把 36 的两个预期改为 37。运行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_ci_execution_semantics$'
```

Expected: 因 workflow 尚无新测试而 RED。随后把新测试加入 `.github/workflows/ci.yml` 的同一 Snowflake 正则，并把注册/执行的 36 都改成 37，重跑 GREEN。此结果只证明 macOS 选择配置，不是远端执行。

- [x] **Step 4: 在尚未接线的生产宿主上取得真实 RED**

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver test_core_app_net_client
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_combat$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_projectile_production$'
```

Expected: 夹具构建成功。旧生产 remote 可完成 welcome/CSNP/World，但 BRCE 被忽略；新 canonical 正常用例因战斗事件/统计为零而 RED，早期用例也没有要求的 protocol error。既有生产 projectile 回路在加入 BRCE 断言后因 shots/damage=0 而 RED。仅编译失败不算该证据，此 RED 不单独提交。

- [x] **Step 5: 最小接入 remote decode、apply、换代和诊断**

新增 `remote_combat_envelope()`：首个非零 CSNP 前直接 REJECTED；outer version/decode 失败 INVALID；随后调用 Task 1 apply。写 stats 后，非 OK 增加一次 `protocol_errors` 并返回原错误；最新完全相同重放通过 duplicates 差值识别并直接 OK，不写业务 trace。新事件 trace 用现有 `break_trace_core_app_fprintf` 输出 Step 2 的精确字段，写失败返回 FAILED 而不增加协议错误。

```c
static BreakRuntimeError remote_combat_envelope(CoreAppRemoteClient *client,
                                                const BreakNetEnvelope *envelope) {
    BreakCombatEvent event;
    BreakRuntimeError result;
    u64 duplicates;
    if (client->accepted_level == 0u) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_REJECTED;
    }
    if (envelope->protocol_version != BREAK_COMBAT_WIRE_VERSION ||
        break_combat_event_decode((const u8 *)envelope->payload,
                                  envelope->payload_size, &event) != BREAK_COMBAT_WIRE_OK) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_INVALID;
    }
    duplicates = client->combat.duplicates;
    result = core_app_remote_combat_mirror_apply(&client->combat, &event);
    core_app_remote_combat_mirror_write_stats(&client->combat, &client->stats);
    if (result != BREAK_RUNTIME_OK) {
        client->stats.protocol_errors++;
        return result;
    }
    if (client->combat.duplicates != duplicates) return BREAK_RUNTIME_OK;
    if (client->trace) {
        const CoreAppRemoteCombatState *state = &client->combat.target;
        const char *kind = event.kind == BREAK_COMBAT_EVENT_SHOT ? "shot" :
                           event.kind == BREAK_COMBAT_EVENT_DAMAGE ? "damage" :
                           event.kind == BREAK_COMBAT_EVENT_DEATH ? "death" : "revive";
        if (break_trace_core_app_fprintf(
                client->trace,
                "COREAPPTRACE version=1 event=network_client_combat kind=%s"
                " event_id=%llu level=%llu transaction=%llu source=%llu target=%llu"
                " weapon=%u health=%d dead=%u valid=%u\n",
                kind, (unsigned long long)event.event_id,
                (unsigned long long)event.level_generation,
                (unsigned long long)event.transaction,
                (unsigned long long)event.source, (unsigned long long)event.target,
                (unsigned int)event.weapon_id, (int)state->health,
                (unsigned int)state->dead, (unsigned int)state->valid) < 0) {
            return BREAK_RUNTIME_FAILED;
        }
    }
    return BREAK_RUNTIME_OK;
}
```

在 `remote_dispatch()` 增加 `BREAK_NET_MESSAGE_ID_COMBAT_EVENT` 分支。首个 CSNP 的 World 初始化成功后调用 `accept_level(level=1)`；更高 CSNP 在 World/projectile rebaseline 成功后、更新 `accepted_level` 和 pending replay 前调用 `accept_level(new_level)`。每次调用后写 stats；更高代写 `network_client_combat_rebaseline level=N health_valid=0`，失败为 post-commit fatal。相同 level 不重复清状态，旧 CSNP 保持既有 STALE。

最终 `network_client_stats` 在原 `projectile_rebaselines` 后依次追加：

```text
combat_shots=%llu combat_damage_events=%llu combat_death_events=%llu combat_revive_events=%llu combat_duplicates=%llu combat_event_highwater=%llu combat_target=%llu combat_health_level=%llu combat_health=%d combat_dead=%u combat_health_valid=%u
```

所有参数按 `CoreAppRemoteStats` 同名字段顺序传递，整数显式 cast 到对应 printf 类型。既有字段、格式和参数不删改；无战斗流量时新增字段全零。target-limited run 不 reset；destroy 对值镜像无需额外释放。

- [x] **Step 6: 加强三个真实生产组合并运行 GREEN**

`test_core_app_remote_projectile_production.cmake` 保留全部旧 stats/event/fire/EOF 断言，并把以下战斗行插入实际事件顺序：

- 单发：SPAWN 1 → SHOT 2 → DAMAGE 3（health=93）→ RETIRE 4；最终 shots/damage/death/revive/duplicates=`1/1/0/0/0`，highwater=3，health level=1、health=93、dead=0、valid=1。
- reload：SPAWN 1 → SHOT 2 → DAMAGE 3 → RETIRE 4 → projectile/combat rebaseline level 2 → SPAWN 5 → SHOT 6 → DAMAGE 7 → RETIRE 8；最终 shots/damage=`2/2`，highwater=7，新代 health=93。
- inflight：SPAWN 1 → SHOT 2 → projectile/combat rebaseline level 2（无旧 DAMAGE/RETIRE）→ SPAWN 3 → SHOT 4 → DAMAGE 5 → RETIRE 6；最终 shots/damage=`2/1`，highwater=5，新代 health=93。

三种模式 target 都是 4294967298，death/revive/duplicates=0，health_valid=1；原有 World applied==acks 和非固定调度计数不变。服务端/fire-only 参数和精确统计不变，不将 fire-only 变成接收端。

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_net_client test_core_app_remote_combat
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_remote_combat|test_core_app_network_remote_combat|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production_inflight|test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_break_combat_wire|test_ci_execution_semantics)$'
```

Expected: 全 PASS；正常/负例/组件 driver 的所有精确断言和旧 World/BRPJ/EOF 断言同时成立。canonical DEATH/REVIVE 与真实生产 SHOT/DAMAGE 分开记录。

- [x] **Step 7: 做定向生产变异、精确恢复并提交**

每次只改一个条件，保存修改前后 SHA-256；运行能观察该行为的真实测试，Expected RED 后用精确原内容恢复并重跑 GREEN：

1. 把 BRCE dispatch 改为不落 mirror：canonical 正常和真实单发均因 shots/damage 缺失 RED。
2. 让 `accept_level` 在更高代保留 `target.valid`：canonical 的 `health_valid=0` rebaseline 行/状态断言 RED。
3. 删除最新事件 canonical 相等分支而直接再次应用：canonical 的 damage 行数和 `duplicates=1`/damage=3 断言 RED。
4. 删除 DEATH 的 `target.dead` 拒绝：新增直接用例中第二个新 id DEATH 被接受，death 计数从 1 变 2，直接测试 RED。
5. 把 DAMAGE transaction 比较从 `<=` 改为 `<`：同代相同 transaction 的新 id DAMAGE 被接受，直接失败原子性/计数断言 RED。

禁止用 `git checkout/reset` 扫掉同文件其它未提交修改；用精确反向 Edit 并核对哈希。全部 GREEN 后提交：

```bash
git add engine/apps/core_app/core_app_remote.c \
  engine/tests/test_core_app_remote_peer.c \
  engine/tests/test_core_app_remote_driver.c \
  engine/tests/test_core_app_remote_combat.cmake \
  engine/tests/test_core_app_remote_projectile_production.cmake \
  engine/CMakeLists.txt engine/tests/test_ci_execution_semantics.cmake \
  .github/workflows/ci.yml
git commit -m "feat(core_app): receive authoritative combat events"
```

### Tasks 1–2 实际完成记录（2026-12-11）

- 实际提交：Task 1 `22131d34289b30d6014192ca03441c33416de4c0`（`feat(core_app): add authoritative combat event mirror`）；Task 2 `723444ce1497fd3fa152c9ae75bd7f183cb35d10`（`feat(core_app): receive authoritative combat events`）；Task 2 评审修复 `64ff9290f68243310d740c35061bb6fa8f3a34b1`（`fix(core_app): cast combat stats trace arguments`）。Task 3 文档同步 BASE 为最后一个 SHA。Snowflake 仍固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，未修改。
- Task 1 的 apply 桩先取得行为 RED：**1 passed / 9 failed / 10 total**；实现后直接测试 **10/10 PASS**，初始 stats/查询 self-test `failures=0`，指定 CTest **2/2 PASS**，加入既有 remote projectile 的回归 **3/3 PASS**。证据在 `build-baseline/remote-combat-task1-red-test.log`、`remote-combat-task1-green-test.log`、`remote-combat-task1-self-test.report`、`remote-combat-task1-green-ctest.log`、`remote-combat-task1-regression-ctest.log`。缺 target 配置和测试标识符编译错误不计为行为 RED。
- Task 2 CI 选择先因 workflow 缺新测试和 37 计数 RED，修改后 GREEN；旧生产 canonical combat 与真实 production 单发分别因 BRCE trace/stats 缺失 RED。证据在 `build-baseline/task-2-evidence/ci-contract-{red,green}.log`、`old-production-combat-red.log`、`old-production-projectile-red.log`。
- 五项变异恢复后的 Task 2 精确 focused 实测 **10/10 PASS、0 FAIL（5.67 秒）**，见 `build-baseline/task-2-evidence/final-green.log`；这是 Task 2 结果，不是 Task 3 复跑。评审修复后 `core_app` 构建通过，canonical combat + remote auth 另行 **2/2 PASS（5.73 秒）**，见 `fix-round1-build.log`、`fix-round1-tests.log`。
- 夹具修正与生产行为 RED 分开：第一次 combined 为 **8/10 PASS**，只有 reload/inflight 因 oracle 错设新代 transaction=2 而失败；真实 trace 为 transaction=1。只修正 `test_core_app_remote_projectile_production.cmake` 中 reload/inflight SHOT/DAMAGE 共四处字符串，定向 **2/2 PASS（0.29 秒）**，随后 10/10。见 `green-combined-initial.log`、`fixture-transaction-correction-green.log`、`green-combined.log`。
- 五项实际变异均被杀死并精确恢复：①BRCE dispatch 不 apply，canonical+真实单发 2/2 RED→2/2 GREEN；②换代保留 `target.valid`，直接+canonical 2/2 RED→2/2 GREEN；③删除最新 canonical replay 分支，直接+canonical 2/2 RED→2/2 GREEN；④DEATH 不拒绝 already-dead，直接 1/1 RED→1/1 GREEN；⑤DAMAGE transaction `<=`→`<`，直接 1/1 RED→1/1 GREEN。每项的 before/mutated SHA-256、build/RED/recovery/GREEN 均保存在 `build-baseline/task-2-evidence/mutation1-*` 至 `mutation5-*`；恢复后 `final-build.log` 和 `final-green.log` 通过，无最终代码残留。
- 证据拓扑严格分开：canonical test peer→正式生产 CLI 覆盖 SHOT/DAMAGE/DEATH/REVIVE、最新完全相同重放、早期/同号冲突拒绝、post-commit trace failure 与换代；真实 core_app 生产服务端→正式生产客户端的三种三进程组合只证明 SHOT/DAMAGE，单发/reload/inflight 的 shots/damage/highwater 分别为 `1/1/3`、`2/2/7`、`2/1/5`。canonical DEATH/REVIVE 不是生产服务端 DEATH/REVIVE 证据。
- 完整事实和路径另见 `.superpowers/sdd/2026-12-11-core-app-remote-combat/task-1-report.md`、`task-2-report.md` 与规格 §10。本次文档同步没有重跑上述测试。

---

### Task 3: 文档、独立评审、完整门禁与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-11-core-app-remote-combat-design.md`
- Modify: `docs/superpowers/plans/2026-12-11-core-app-remote-combat.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Tasks 1–2 的提交、原始 RED/GREEN/变异日志和真实 trace。
- Produces: 独立 parity 合同 `CRY-NETWORK-REMOTE-COMBAT-001`、实际验证记录、最终 HEAD 合同和普通 fast-forward 远端收据。

- [x] **Step 1: 同步文档并做 whole-branch 独立评审**

记录真实 API、身份、幂等、状态迁移、错误矩阵、三进程与 canonical 拓扑、精确计数及全部 NOT RUN。只关闭正式生产客户端 BRCE 接收这一缺口；BRCF、Aspect、实际远端画面和通用身份继续开放。新 parity 条目证据分开写 `source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback` 与 `real core_app production-server/production-client Linux loopback`，不回溯升级旧条目。

调用 `superpowers:requesting-code-review`，以规格提交 `2409c2f0055563e1df6fc2b0c205f8e9cf0190b6` 为明确 BASE 审查到当前 HEAD 的计划、实现、测试和文档，并提供真实测试输出。Critical/Important 必须先有具体 RED 再修复并 scoped 复审；Minor 逐项分诊。最终需 Ready=Yes，零未关闭 Critical/Important/Minor，否则不得推送。

文档事实同步、whole-branch 独立评审和一轮修复均已完成。agent-787 首轮为零 Critical/Important、三个 delivery-blocking Minor；修复提交 `750b1d321b810f8b89e9162b847fc1eb33055986` 后，同一 reviewer 的 scoped 复审确认三项全部 **ADDRESSED**、无新破坏，原 deferred Minor（wrong-outer-version/malformed production CLI branches and absence of early rejected business trace）已通过真实生产 CLI+组件负例、显式无业务 trace 断言及 decode-guard RED/恢复 GREEN 解决，零未关闭 Critical/Important/Minor。BRCF、生产战斗 Aspect、通用身份、真实远端 Actor 表现与动态 Cry 保持开放；macOS Snowflake **37** 仅为选择配置。首轮 Step 5 已完成：远端由 `43de64387f87d25472bc015b1fc468e9df2ad92d` 普通 fast-forward 到 `201271a53977d30eab8b2783689c8d4ec8f166d8`，post-push `ls-remote` 一致；CI NOT RUN（无 Actions 行，不是 PASS），PR=`[]` 且未创建。Step 6 的最终状态 HEAD 仍须重新通过三项合同，再由 controller 普通 fast-forward 并核对最终 SHA；该后续交付 PENDING。

- [x] **Step 2: focused、全部 fuzz、no-tests 和 sanitizer**

重跑 Task 2 Step 6 的精确 focused 集合，再执行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_net_client test_core_app_remote_combat \
  test_break_projectile_session test_break_combat_session \
  test_break_net_registry test_break_projectile_replica test_public_api_cpp20 \
  fuzz_break_combat_wire fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_core_app_remote_combat|test_core_app_network_remote_combat|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production_inflight|test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_core_app_network_combat_projectile_lifecycle|test_break_projectile_session|test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20|fuzz_break_combat_wire_smoke|fuzz_projectile_replica_smoke)$'
cmake --build build-combat-tsan --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_remote_combat test_break_projectile_session \
  test_break_combat_session test_break_projectile_replica
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_core_app_remote_combat
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_projectile_session
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_combat_session
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_projectile_replica
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-combat-tsan \
  --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_combat$'
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
cmake --build build-baseline/remote-projectile-no-tests --parallel 3 --target core_app
```

Expected: 所有实际选择的测试 PASS，无 sanitizer/leak 诊断。记录各自真实数量和时间，不把不同 lane 合并冒充一次运行。生产三进程 full-process TSan 因既有 Lua `longjmp` 边界保持 NOT RUN，不为制造失败而运行。

- [x] **Step 3: 完整构建、未过滤全量和仓库合同**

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

Expected: 完整构建和未过滤全量成功；记录新的实际 total/PASS/SKIP/FAIL，SKIP 不计 PASS。若出现失败，按 systematic-debugging 定位并保留 RED，不用过滤、重试或删除断言掩盖。清理本任务创建且不需要的临时日志/变异备份，保留文档引用的实际验证日志于未提交 build 目录，不把 build 产物加入 git。

- [x] **Step 4: 提交验证文档并验证该 HEAD**

首轮验证文档提交 `ef33b9bbc2badaf498c3b7ac296966d919cbd7cc` 上，crash-build/contract-compat/CTest-config 实测 **3/3 PASS、0 FAIL（185.74 秒）**，原始日志为 `build-baseline/task3-final-20261211-163524/13-final-head-contract-ef33b9bbc2badaf498c3b7ac296966d919cbd7cc.log`。勾选本步和记录该结果会再次改变文档 HEAD，因此后续文档提交必须重跑同一选择；最新完整 SHA 与其实际结果由 Task 3 report 记录，不预写。

```bash
git add docs/superpowers/specs/2026-12-11-core-app-remote-combat-design.md \
  docs/superpowers/plans/2026-12-11-core-app-remote-combat.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record remote combat verification"
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS。文档再次改变 HEAD 时必须重跑；不把旧 SHA 的合同结果转移给新 HEAD。

- [x] **Step 5: 普通 fast-forward 推送和远端核对**

首轮实际收据：推送前远端为 `43de64387f87d25472bc015b1fc468e9df2ad92d`，普通 fast-forward 后 `origin/cryengine-behavior-parity` 为 `201271a53977d30eab8b2783689c8d4ec8f166d8`；post-push `ls-remote` 精确匹配该 SHA。没有强推或 master 合并。`gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20` 无返回行，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建 PR。这只关闭首轮推送，不代表后续最终状态 HEAD 已交付。

推送前远端必须仍是本地祖先且工作树干净；远端前进则停止并重新核实，不强推。

```bash
git ls-remote origin refs/heads/cryengine-behavior-parity
git push origin HEAD:refs/heads/cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
gh pr list --repo konyka/break --head cryengine-behavior-parity --state all \
  --json number,title,state,url,headRefOid
```

Actions 为空记 CI NOT RUN，不是 PASS；不自动创建 PR。记录完整远端 SHA，不合入 master。

- [ ] **Step 6: 最终状态文档事务**

记录首轮验证提交 SHA、实际 CI/PR 和剩余边界。本轮只完成本地最终状态文档、正常提交及该新 HEAD 上的三项合同；复选框保持未勾选，直到 controller 完成后续普通 fast-forward 和 `ls-remote` 核对。最终状态提交不得预写自身 SHA，也不得声称该提交已推送。最终完整 SHA 只由实际提交/远端输出写入交付回复。长期 CryENGINE parity 继续 active，不调用长期目标完成。

## 计划自审记录

- 规格 §1–3 的基线、Snowflake、职责划分和窄模块由 Global Constraints、文件职责及 Task 1 覆盖。
- 规格 §4 的固定身份、十一个 stats、只读查询、初始全零和 trace 由 Task 1 API/自测及 Task 2 Step 5 覆盖。
- 规格 §5 的 CSNP 门槛、错误分类、BRCE 跳号、最新重放、全部 kind、失败原子性和换代由 Task 1 直接测试与 Task 2 canonical/生产回路覆盖。
- 规格 §6 的 post-commit trace 失败由 Task 2 的 `combat_trace_failure` 同时检查缓存 stats 与公开查询；早期和冲突重放由实际 CLI 非零退出覆盖。
- 规格 §7 的 RED→GREEN、真实单发/reload/inflight 计数和五项变异由 Task 2 Steps 4–7 覆盖；canonical DEATH/REVIVE 没有写成真实生产服务端证据。
- 规格 §8 的文档、独立评审、focused/fuzz/sanitizer/no-tests/全量、最终 HEAD 合同和普通 fast-forward 均由 Task 3 覆盖。
- 类型一致：公开 DTO 使用 u64/i32/u32；镜像以值嵌入；`BreakCombatEvent` 只在同步调用内借用；canonical 比较使用 80 字节编码而不是 padding；trace 的 signed/unsigned 格式与字段类型一致。
- 新网络 CTest 恰好一个，macOS Snowflake 36→37 仅为选择配置；新直接测试独立计数。没有新 wire、Aspect receiver、BRCF 客户端或 Snowflake 修改。


## Task 3 final-code 实际门禁记录（2026-12-11）

执行时代码 HEAD 为 `750b1d321b810f8b89e9162b847fc1eb33055986`，工作树初始干净。新原始日志根为 `build-baseline/task3-final-20261211-163524/`、`build-combat-asan/task3-final-20261211-163524/`、`build-combat-tsan/task3-final-20261211-163524/`；每条命令、退出码和时间由 Task 3 report 逐项保存。

- [x] Step 2 精确 focused **10/10 PASS（5.60 秒）**，`01-focused.log`；全部 fuzz **36/36 PASS（6.64 秒）**，`02-fuzz.log`。
- [x] ASan+UBSan/LSan **19/19 PASS（26.75 秒）**，显式 leak 检测且无诊断，`04-asan-ubsan-lsan.log`。初次构建的旧 Makefile 缺 direct target 而 exit 2；自动 regeneration 后单项 probe 和原完整目标构建通过，证据为 `01-build.log`、`02-target-probe.log`、`03-build-green.log`，没有源码修复或行为 RED。
- [x] TSan 直接 mirror/projectile Session/combat Session/replica 分别为 **10/10、10/10、36/36、10/10**（0.009/0.015/0.110/0.009 秒），canonical remote-combat **1/1 PASS（1.06 秒）**；无诊断。TSan 陈旧规则的初次 exit 2、probe 与恢复构建同样分别留档。生产三进程 full-process Lua/core_app TSan 保持 NOT RUN。
- [x] 默认和 Snowflake-enabled no-tests `core_app` 均通过，缓存分别确认 tests/network/Snowflake 的 OFF/OFF/OFF 与 OFF/ON/ON 组合；日志为 `03-no-tests-default.log`、`04-no-tests-snowflake.log`。
- [x] 完整普通构建和全部显式 fuzz targets 通过，分别见 `05-full-build.log`、`06-fuzz-targets-build.log`。
- [x] 首轮未过滤 **660** 项实际 **655 PASS + 4 SKIP + 1 FAIL（377.74 秒）**，唯一失败为规格中性命名合同（`07-full-ctest.log`）。仅将原规格“受限角色称谓”改为“角色生命”，覆盖合同 1/1 GREEN（3.48 秒）；随后完整重跑为 **660 total = 656 执行 PASS + 4 个既有 SKIP + 0 FAIL（378.59 秒）**（`08-full-ctest-after-naming-fix.log`）。SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计 PASS；两次运行不合并。
- [x] 全量后默认 no-tests 复建通过（`09-no-tests-after-full.log`），naming/source-encoding/CI semantics **3/3 PASS（3.54 秒）**（`10-repo-contracts.log`）；`git diff --check` 通过（`11-diff-and-status.log`）。

Step 4 已按上方事务执行，两个实际验证 HEAD 及各自合同输出均写入 excluded Task 3 report。首轮 Step 5 的远端 SHA、CI NOT RUN 和 PR=[] 见上文；Step 6 的最终状态提交只记录这些既有首轮收据，不预写自身 SHA 或声称自身已推送。最终状态 HEAD 须重跑三项合同，再由 controller 完成普通 fast-forward 和 `ls-remote`；此前不得标记 Step 6 或最终交付完成。
