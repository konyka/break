# 生产 core_app 战斗 Aspect 与 BRCE 收敛 Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** 让正式 `core_app --connect` 接收当前 combat 8-schema 的 BRFG/BRA1，维护独立只读健康/flags 投影，并用目标 record epoch 与真实 envelope sequence 证明它和既有 BRCE 健康/死亡镜像最终收敛。

**Architecture:** 新增惰性 `CoreAppRemoteAspectReceiver`，拥有独立 manager、receive-only `BreakAspectSession` 和固定 handle 的 `BreakAspectStore`。既有 BRCE mirror 不被 Aspect 覆盖；新增 record-epoch getter 区分目标记录是否前进，宿主以严格的完成顺序、health 和 dead bit 计算收敛。canonical peer 和真实三进程生产组合分别验收。

**Tech Stack:** C11、现有 `break_online`/`break_net`/Aspect Session/BRCE mirror、Snowflake TLS/AUTH-v2、CMake/CTest、Clang ASan+UBSan/LSan、GCC TSan；无新第三方依赖。

**实际状态（2026-12-11 最终验证）：** Tasks 1–2 的复选框按实际提交和 focused 证据标记完成；Task 3 的复选框按最终评审、fresh 门禁和实际验证 HEAD 分别标记。最终评审及 Steps 2–3 已完成；Step 4 的首轮和后续文档 HEAD 合同均须实际运行，完整 SHA/输出记入 Task 3 report。Step 5 首轮推送和远端核对已完成；Step 6 仅完成本地状态文档事务，其精确 HEAD 须重跑合同并由 controller 最终推送，最终状态交付保持未完成。实现证据详见规格 §10–11 与实际报告。

## Global Constraints

- 唯一规格：`docs/superpowers/specs/2026-12-11-core-app-remote-combat-aspect-design.md`；Cry 参考固定 **v3.1.2 Build 1742**。
- 代码/远端基线 `9cf0398b407e5418d73554e0d36a35edfffa915f`；规格提交 `dc3bdf1cf63332f5e8cfbdc6facb77348b175a81`。保留现有 detached worktree 和所有 sibling worktree；不 reset/rebase 已推送历史，不强推、不合入 master。
- Snowflake 固定 `/home/timeshift/opensource/snowflake` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改、复制或清理其内容。
- 不改 BRFG/BRA1/BRCE/BRPJ 字节、消息 id、registry phase、生产 CLI 选项或 pin。当前只接受 combat 8-schema；其它 schema 明确拒绝，World-only 不分配 receiver。
- Aspect 不覆盖 BRCE；客户端不执行伤害/死亡/复活命令，不创建可变权威 World/kernel。独立 Aspect manager 的认证推进只是已认证 TLS/AUTH-v2 的 dispatch 适配。
- 正式 `core_app --connect` 是唯一生产接收端；`test_core_app_net_client` 仅作 fire-only 触发和有界 trace 屏障。canonical peer 不是生产服务端，组件 driver 不是生产 CLI。
- 只在目标 record epoch 前进时更新 Aspect 投影；仅当 Aspect 完成 sequence 严格大于最新 BRCE 健康 sequence、health 相同、flags 只有 bit0 且 dead 相同才收敛。暂时不匹配不是协议错误。
- 更高 CSNP 清当前 Aspect 健康/flags 有效位、BRCE 健康 sequence 和 converged，但保留 bridge/store 高水位及累计诊断；同代不清，旧代不重新允许。
- 不在本切片实现生产 BRCF、通用 Aspect/多人身份、远端 Actor 表现、自动重连或动态 Cry。canonical DEATH/REVIVE 不是生产服务端证据。
- 每项先取得真实 RED 再最小实现；编译/配置失败不冒充行为 RED，不提交已知 RED。变异必须实际 RED、精确恢复并重跑 GREEN。
- 文档只记录本次实际结果。上一切片 660 项、CI、sanitizer 或远端 SHA 不转记为本切片证据；生产 full-process Lua/core_app TSan 继续 NOT RUN。

## 文件职责

- Modify `engine/src/network/break_online_aspect.h/.c`：新增只读 `break_aspect_object_record_epoch()`，不改状态语义。
- Create `engine/apps/core_app/core_app_remote_aspect.h/.c`：独立 receiver 的 schema/store/manager/session、单条 drain、目标投影和销毁。
- Modify `engine/apps/core_app/core_app_remote_combat.h/.c`：新增纯只读收敛 predicate，不修改既有事件状态机。
- Modify `engine/apps/core_app/core_app_remote.h/.c`：公开 DTO/stats/query，惰性 dispatch、BRCE 健康 sequence、换代失效、trace 和 destroy。
- Modify `engine/tests/test_break_online_aspect.c`：真实 BRA1 的 record-epoch 直接合同。
- Create `engine/tests/test_core_app_remote_aspect.c`：真实 receiver/manager/session 的无 socket TDD 和收敛边界。
- Modify `engine/tests/test_core_app_remote_peer.c`：canonical Aspect source/encoder/fragmenter 和正常、早期、schema、trace-failure 模式。
- Create `engine/tests/test_core_app_remote_combat_aspect.cmake`：正式生产 CLI 与组件结果/查询的精确验收。
- Modify `engine/tests/test_core_app_remote_driver.c`：Aspect early/schema 错误和 post-commit trace-failure 组件合同。
- Modify `engine/tests/test_core_app_net_client.c` 与 `test_core_app_remote_projectile_production.cmake`：有界生产收敛屏障及单发/reload/inflight 断言。
- Modify `engine/CMakeLists.txt`、`.github/workflows/ci.yml`、`engine/tests/test_ci_execution_semantics.cmake`：两个新 CTest 的构建、注册与选择。

---

### Task 1: record epoch、Aspect receiver 和无 socket 收敛基础

**Files:**
- Modify: `engine/src/network/break_online_aspect.h`
- Modify: `engine/src/network/break_online_aspect.c:381-399`
- Create: `engine/apps/core_app/core_app_remote_aspect.h`
- Create: `engine/apps/core_app/core_app_remote_aspect.c`
- Modify: `engine/apps/core_app/core_app_remote_combat.h`
- Modify: `engine/apps/core_app/core_app_remote_combat.c`
- Modify: `engine/apps/core_app/core_app_remote.h`
- Modify: `engine/tests/test_break_online_aspect.c`
- Create: `engine/tests/test_core_app_remote_aspect.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: 既有 `BreakAspectStore`、`BreakAspectSession`、`BreakSessionManager`、`BreakNetEnvelope`、`CoreAppRemoteCombatMirror` 和 canonical encoder/fragmenter。
- Produces: Task 2 使用的 receiver open/accept/invalidate/state/write_stats/destroy 和纯收敛 predicate。

- [x] **Step 1: 写 record-epoch 和 receiver 的 RED 测试**

在 `break_online_aspect.h` 声明并在实现中只读返回既有 `record_epoch`：

```c
u64 break_aspect_object_record_epoch(const BreakAspectStore *store,
                                     BreakOnlineHandle object);
```

NULL、非 owner、未知/退休身份返回 0；不得返回 `object->revision`。在 `test_break_online_aspect.c` 新增 `aspect_record_epoch_tracks_remote_records_not_local_revision`：用现有 `AspectPair` 依次应用 epoch 1 baseline、同 epoch 相同包、epoch 2 dirty、旧/conflict 包、epoch 3 dormant，分别断言 getter 为 1/1/2/2/3，本地 `break_aspect_object_revision()` 不被误用；NULL/未知 handle 为 0。epoch 1 非零应用后，用 `core/platform_thread.h` 的 `PlatformThread` 在真实非 owner 线程调用 `break_aspect_object_record_epoch()`，断言观察到 0；join 后 owner 再查仍为 1，并核对 revision 与对象值不变。该新覆盖针对已有 owner guard，直接 PASS，不伪造 bug-fix RED。先让 getter 桩返回 0，确认 baseline 后预期 1 的行为 RED。

公开 `core_app_remote.h` 增加值 DTO、查询以及追加 stats；字段顺序固定如下：

```c
typedef struct CoreAppRemoteAspectState {
    u64 target;
    u64 record_epoch;
    u64 observed_sequence;
    i32 health;
    u32 flags;
    u32 valid;
} CoreAppRemoteAspectState;

bool core_app_remote_aspect_state(const CoreAppRemoteClient *client,
                                  BreakNetEntityId target,
                                  CoreAppRemoteAspectState *out);
```

`CoreAppRemoteStats` 尾部依次追加：

```c
u64 aspect_initializations;
u64 aspect_applied_packets;
u64 aspect_rejected_packets;
u64 aspect_drained_packets;
u64 aspect_duplicate_fragments;
u64 aspect_pending_bytes;
u64 aspect_pending_completions;
u64 aspect_target;
u64 aspect_record_epoch;
u64 aspect_observed_sequence;
i32 aspect_health;
u32 aspect_flags;
u32 aspect_health_valid;
u64 combat_health_sequence;
u64 combat_aspect_converged;
u64 combat_aspect_convergences;
```

私有 receiver API 固定为：

```c
typedef struct CoreAppRemoteAspectReceiver CoreAppRemoteAspectReceiver;

BreakRuntimeError core_app_remote_aspect_open(
    CoreAppRemoteAspectReceiver **out, BreakConnectionKey connection,
    BreakNetEntityId source, BreakNetEntityId target,
    const BreakNetEnvelope *first);
BreakRuntimeError core_app_remote_aspect_accept(
    CoreAppRemoteAspectReceiver *receiver, const BreakNetEnvelope *envelope);
void core_app_remote_aspect_invalidate(CoreAppRemoteAspectReceiver *receiver);
bool core_app_remote_aspect_receiver_state(const CoreAppRemoteAspectReceiver *receiver,
                                           CoreAppRemoteAspectState *out);
void core_app_remote_aspect_write_stats(
    const CoreAppRemoteAspectReceiver *receiver, CoreAppRemoteStats *stats);
void core_app_remote_aspect_destroy(CoreAppRemoteAspectReceiver *receiver);
```

`open` 先清零 `*out`，创建固定 8-schema store、adopt source/target，检查首片 base 等于 schema hash，再创建 receive-only session/manager 并完成本地认证适配/open。任何失败都 reverse-destroy 并保持 `*out=NULL`。首片及后续真实 envelope 均通过 manager adapter；不直接 apply store。正常 open 的 initialization=1，schema/首片错误不得留下半初始化对象。

`core_app_remote_combat` 新增纯 predicate：

```c
bool core_app_remote_combat_aspect_converged(
    const CoreAppRemoteCombatMirror *mirror,
    const CoreAppRemoteAspectState *aspect,
    u64 combat_health_sequence);
```

只有 mirror target 有效、Aspect 有效、两者 target/health 相同、Aspect flags 无 bit0 以外位、dead 与 bit0 相同、两个 sequence 非零且 `aspect->observed_sequence > combat_health_sequence` 才返回 true。它不修改任何输入。

`test_core_app_remote_aspect.c` 使用真实 source store、canonical encoder、BRFG wire 和实际 receiver，至少覆盖：

1. open 首片 baseline health=93/flags=0 后 state valid=1、record_epoch=1、observed_sequence 等于输入 envelope sequence，applied/drained=1。
2. User 记录使 session applied 增加而 Chaser epoch/sequence/state 不变；相同 fragment 重放只增加 duplicate 诊断。
3. Chaser dirty epoch 2 才更新投影；缺 Aspect 8 时为 invalid，后续 dirty 8 可建立有效状态；DORMANT/DESTROY 使健康失效但保留 record-epoch 诊断。
4. 错误 base、错误 outer version、截断、尾随、BRA1 stale/conflict/非法字段分别得到 INVALID/REJECTED，公开状态保持最后正确值，无部分更新。
5. `invalidate` 清 health/flags/valid，保留 record epoch/observed sequence 和接收统计；新记录可在同一对象上重新建立有效投影，不重建 bridge。
6. predicate 覆盖相等 sequence、倒退、health 不等、target 不等、未知 flags、dead bit 不匹配、无有效健康，以及完全匹配；mirror 换代后即使 Aspect 数值碰巧相同也 false。
7. NULL/未知身份的 state 查询清零失败；已知 invalid target 返回 true 且 target 保留。无 receiver 的 write_stats 只清新增字段，不改旧 stats。

测试 helper 必须用 `break_aspect_encode_with_epoch()` 和 `break_replication_fragment_payload()` 生成记录与片段，不手写 BRA1 业务字节。RED 使用能编译的最小 receiver/predicate 桩，首个合法 baseline 或合法收敛必须实际失败；缺符号/构建错误不算 qualifying RED。

- [x] **Step 2: 构建并运行 RED**

```bash
cmake --build build-baseline --parallel 3 --target \
  test_break_online_aspect test_core_app_remote_aspect
./build-baseline/test_break_online_aspect
./build-baseline/test_core_app_remote_aspect
```

Expected: 构建成功；record-epoch 桩在合法 baseline 后仍为 0，receiver/predicate 桩无法产生合法状态/收敛，测试 RED。保存实际输出，随后才实现。

- [x] **Step 3: 最小实现 receiver、投影和 predicate**

receiver 固定配置：store **3 slots**（既有生产布局保留 index 0，再容纳 User index 1 和 Chaser index 2；逻辑复制对象仍为 2）、16-byte values、2048-byte packets；bridge 1 connection、8 streams、每连接/总 pending 8192、metadata 8192、fragment 1024、64 fragments、16 completions、单包 2048、queue 32768、receive-only reactor=NULL、clock 使用宿主单调毫秒。receiver 库和直接测试与 `core_app_remote_test` 一样只在 `_core_app_net_transport AND NOT WIN32` 下构建；record-epoch getter 和无网络 Aspect 既有测试不受该 gate 影响。不得修改 Snowflake 或全局默认配置。

`accept` 的顺序是：构造同步 borrowed `BreakNetEvent` → manager adapter → 每次 `break_aspect_session_drain(session,1)` 并检查 applied/rejected/目标 record epoch 的差值 → 当前输入产生的 completion 排空后才返回。adapter 前后同时读取 `stats.bridge.rejected_fragments`；该计数增长或 adapter 返回 false 都为 INVALID，防止 manager 包装 handler false 后漏错。`rejected_packets` 增长返回 REJECTED。只有目标 record epoch 前进才读取 Aspect 7/8、更新 health/flags/valid/record_epoch/observed_sequence；User 或相同旧记录只更新通用统计。缺 7/8 或 DORMANT/DESTROY 令 valid=0，不保留旧 health/flags。

销毁顺序固定 manager→session→store。`invalidate` 只清当前 health/flags/valid，保留目标 id、record epoch、observed sequence 和接收统计。`write_stats` 有效时投影 target/health/flags/valid，无效时这些字段为零，但 record epoch、observed sequence 和累计统计保持真实；NULL receiver 将新增 Aspect 字段清零且不动旧字段。

predicate 用显式条件返回 false，不能只做 health 相等：

```c
return mirror && aspect && mirror->target.valid && aspect->valid &&
       mirror->target.target == aspect->target &&
       mirror->target.health == aspect->health &&
       (aspect->flags & ~1u) == 0u &&
       mirror->target.dead == (aspect->flags & 1u) &&
       combat_health_sequence != 0u && aspect->observed_sequence != 0u &&
       aspect->observed_sequence > combat_health_sequence;
```

- [x] **Step 4: 重跑 GREEN 和既有回归**

```bash
./build-baseline/test_break_online_aspect
./build-baseline/test_core_app_remote_aspect
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^(test_break_online_aspect|test_core_app_remote_aspect|test_break_online_aspect_session|test_core_app_remote_combat|test_break_combat_wire|test_public_api_cpp20)$'
```

Expected: 全 PASS；原 Aspect/BRCE 语义不变，C++20 公共头可用。记录实际测试数，不把新内部 case 数当 CTest 数。

- [x] **Step 5: 提交 Task 1**

```bash
git add engine/src/network/break_online_aspect.h \
  engine/src/network/break_online_aspect.c \
  engine/apps/core_app/core_app_remote_aspect.h \
  engine/apps/core_app/core_app_remote_aspect.c \
  engine/apps/core_app/core_app_remote_combat.h \
  engine/apps/core_app/core_app_remote_combat.c \
  engine/apps/core_app/core_app_remote.h \
  engine/tests/test_break_online_aspect.c \
  engine/tests/test_core_app_remote_aspect.c engine/CMakeLists.txt
git commit -m "feat(core_app): add remote combat aspect receiver"
```

**Task 1 实际完成记录：**

- 实现提交 `48ab8edd3238e59a2e372012d25f7c250ee88d02`。随后 `8108073ec288a4415a1c780f3818253a5d020123` 把计划从两槽校正为实际 **3 slots / 2 logical objects**：保留 index 0，adopt User index 1 和 Chaser index 2。
- 可编译桩的 record-epoch RED 为 **12 passed / 1 failed / 13 total**；receiver/predicate RED 为 **0 passed / 12 failed assertions / 8 cases**。最终直接 GREEN 为 **13/13、8/8**，focused CTest **6/6（0.02 秒）**，原 focused 基线 **3/3（0.38 秒）**。
- 夹具修正均保留历史：两槽 source store 改三槽；补直接头、修指针调用和未使用变量；不复用 wrong-base buffer；stats 比较改用正确 DTO；让 `encoded_packet` 覆盖 borrowed fragment descriptors 的完整生命周期。构建/夹具错误未算作 qualifying RED。
- 实际 receiver 使用独立 manager/session/store、固定 combat 8-schema、逐条 drain 和 manager→session→store 销毁；record epoch 与本地 revision 分离。完整门禁和 Task 2 socket 证据不在 Task 1 中预写。

---

### Task 2: 生产 BRFG/BRA1 接线、canonical 与真实生产收敛

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/tests/test_core_app_remote_peer.c`
- Modify: `engine/tests/test_core_app_remote_driver.c`
- Create: `engine/tests/test_core_app_remote_combat_aspect.cmake`
- Modify: `engine/tests/test_core_app_net_client.c`
- Modify: `engine/tests/test_core_app_remote_projectile_production.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`
- Modify: `.github/workflows/ci.yml`

**Interfaces:**
- Consumes: Task 1 的 receiver API、`core_app_remote_combat_aspect_converged()`、既有 canonical combat helper、fragmenter 和 remote launcher。
- Produces: `test_core_app_remote_aspect` 的生产链接、`test_core_app_network_remote_combat_aspect`、三项生产组合的真实 BRCE/Aspect 收敛证据。

- [x] **Step 1: 写 canonical Aspect source 和生产序列**

peer 新增真实 source store，注册与服务端完全相同的 8 个 schema，adopt User `{1,1}` 和 Chaser `{2,1}`。每个 Aspect 值用 `break_aspect_set_i32(...,7,health)` 和 `break_aspect_set_u32(...,8,flags)` 写入 source，再以显式递增 record epoch 和 delta id 调用：

```c
break_aspect_encode_with_epoch(source, chaser,
    break_aspect_active_mask(source, chaser), kind, record_epoch,
    packet, sizeof(packet), &packet_size);
break_replication_fragment_payload(delta_id,
    break_aspect_schema_hash(source), packet, packet_size, 17u,
    &fragments, &fragment_count);
```

每个 fragment 用 `break_replication_wire_encode()` 和现有 `peer_send()` 发送。首包至少三片时按“最后一片→第 0 片→重复第 0 片→其余片”发送；两片时先第 1 片、重复第 1 片，再第 0 片。重复必须在 incomplete 阶段，不得在完成之后用 CONFLICT 冒充 duplicate。所有 fragment 在发送后释放。

新 peer 模式：

- `combat_aspect`：CSNP 1 + World full/ACK；BRCE SHOT event 1；DAMAGE event 2/health 93；Aspect epoch 1 health 93/flags 0；Aspect epoch 2 health 92；Aspect epoch 3 health 93；致死 DAMAGE event 3/health 0 + DEATH event 4；Aspect epoch 4 health 0/flags 1；REVIVE event 5/health 100；Aspect epoch 5 health 100/flags 0；CSNP 2；DAMAGE event 6/level 2/transaction 1/health 93；Aspect epoch 6 health 93/flags 0；最后真实 clock reply barrier。
- `combat_aspect_before_snapshot`：welcome 后直接发送合法首片，不能创建业务状态。
- `combat_aspect_schema_mismatch`：CSNP 1 后将首片 `base_id` 与 1 异或再 canonical encode，不能打开 receiver。
- `combat_aspect_trace_failure`：CSNP 1 后只发送合法 health=93/flags=0 的 Aspect 首记录，不发送 World full 或 BRCE。组件以只读 trace FILE 驱动，证明 Aspect 投影在 trace FAILED 后保留且 converged=0。

所有发送、ACK、fragment 和 barrier 返回值必须进入 `ok = ok && ...` 链；任何失败 peer 非零退出。

- [x] **Step 2: 写 CLI/组件精确断言**

新增 `test_core_app_remote_combat_aspect.cmake`，使用既有 launcher；正常 peer/client 都为 0，early/schema 的 CLI `EXPECTED_RC=2`，port 文件全部清理。正常用例至少断言：

- Aspect epoch 1 后 converged=1；epoch 2 health 92 时 converged=0；epoch 3 health 93 再次 converged=1；
- DEATH 前健康变化后未收敛，epoch 4 health 0/flags 1 后 converged=1；REVIVE/epoch 5 同理；
- CSNP 2 有 `network_client_combat_aspect_rebaseline level=2 ... converged=0`；新代 DAMAGE 单独不能借旧 Aspect 收敛，epoch 6 后才 converged=1；
- 最终 BRCE shots/damage/death/revive=`1/3/1/1`，highwater=6；Aspect applied/rejected/drained=`6/0/6`，duplicate fragments=1，pending=0，record epoch=6，health=93/flags=0/valid=1，converged=1，convergences=5；
- 所有 Aspect observed sequence 都严格大于其对应最新 BRCE 健康 sequence；重复片不新增 applied 或收敛边沿。

early 组件 first=REJECTED、schema 组件 first=INVALID；两者 rerun=FAILED、protocol errors=1、Aspect 业务字段/initializations/convergence 全零且无业务 trace。实际 CLI 必须退出 2。组件 driver 增加 `aspect_early`/`aspect_schema` 两个显式模式来区分结果，不用一个只接受任意失败的断言。另以 `CORE_APP_REMOTE_TESTING` 的 Aspect-open 一次性本地结果拦截分别运行 `aspect_open_oom`/`aspect_open_failed`：真实 TLS/AUTH-v2 和合法首记录到达边界，first 分别为 OOM/FAILED、rerun sticky FAILED、protocol errors=0、业务投影/convergence 为零且无业务 trace。这是本地结果注入，不是实际 allocator exhaustion，也不是生产 CLI fault injection。

`aspect_trace_failure` 组件 first/rerun 都 FAILED，errors=0，Aspect applied=1、health=93/flags=0/valid=1、converged=0；`core_app_remote_aspect_state()` 返回同一已提交值。它是组件证据，不是生产 CLI trace-failure 证据。

- [x] **Step 3: 注册两个新 CTest 并做 CI 配置 RED→GREEN**

`test_core_app_remote_aspect` 是直接 receiver 测试；`test_core_app_network_remote_combat_aspect` 是唯一新 socket CTest，传 `CORE_APP REMOTE_PEER REMOTE_CLIENT WORK_DIR TLS_CERT TLS_KEY`，标签 `network;snowflake;core_app;combat;aspect`，TIMEOUT 180。

先把二者加入 `test_ci_execution_semantics.cmake` 的 Snowflake 检查，并把当前 37 的注册/执行计数改为 39；运行 `ctest --test-dir build-baseline -R '^test_ci_execution_semantics$' --output-on-failure --no-tests=error`，必须因 workflow 缺项 RED。随后将两个测试加入 workflow 的 target 列表和同一正则，两个 37 改 39，重跑 GREEN。该结果不是远端 macOS 运行。

- [x] **Step 4: 在尚未接线的生产宿主上取得 RED**

构建 peer、driver、生产 core_app 和 net client，运行新 canonical CTest 与现有生产单发：

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver test_core_app_net_client
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_combat_aspect$'
ctest --test-dir build-baseline --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_projectile_production$'
```

Expected: 真实 TLS/AUTH-v2、CSNP、World/BRCE 旧路径成功，但旧宿主忽略 BRFG；新用例因没有 Aspect state/convergence 而 RED，生产单发新增 Aspect 断言也 RED。构建/注册问题先修夹具，不能作为行为 RED；此 RED 不单独提交。

- [x] **Step 5: 接入 remote dispatch、顺序和换代**

`CoreAppRemoteClient` 增加 `CoreAppRemoteAspectReceiver *aspect` 和 `u64 combat_health_sequence`。在 `remote_dispatch()` 增加 `BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT`：

```c
if (client->accepted_level == 0u) {
    client->stats.protocol_errors++;
    return BREAK_RUNTIME_REJECTED;
}
if (!client->aspect) {
    result = core_app_remote_aspect_open(&client->aspect,
        client->stats.session_id, client->combat.source_id,
        client->combat.target.target, envelope);
} else {
    result = core_app_remote_aspect_accept(client->aspect, envelope);
}
core_app_remote_aspect_write_stats(client->aspect, &client->stats);
```

每次 accept 后读取前后 Aspect state；只有目标 record epoch/valid 实际变化才写 `network_client_aspect`，字段含 target/epoch/sequence/health/flags/valid/converged。非 OK 中仅 peer 输入导致的 INVALID/REJECTED 增加一次协议错误；store/receiver/session/manager 的本地 OOM/FAILED 原样返回并终止，协议错误保持 0；trace 失败返回 FAILED 而不增加协议错误。

宿主收敛 helper 调用 Task 1 predicate，并只在 false→true 时增加 `combat_aspect_convergences`。每次实际 BRCE DAMAGE/DEATH/REVIVE 新提交后把 `combat_health_sequence=envelope->sequence`；SHOT/相同重放不推进。状态变化时写 `network_client_combat_convergence`，包含当前 level、converged、BRCE/Aspect health 和 sequence。helper 的 trace 错误向调用者返回 FAILED。

首个 CSNP 接受 combat level 后健康 sequence 为 0。更高 CSNP 在既有 World/projectile/combat 成功后调用 `core_app_remote_aspect_invalidate()`，清健康 sequence/converged，写 stats 和 `network_client_combat_aspect_rebaseline level=N valid=0 converged=0`，然后才更新 accepted level/pending replay。不得调用 Aspect bridge rebaseline。相同 level 不失效，旧 level 保持 STALE。

最终 `network_client_stats` 按 Task 1 十六字段顺序追加文本；所有 i32/u32/bool 对 `%d/%u` 显式转 int/unsigned int，u64/usize 按既有格式转换。无 receiver/BRCE-only 的新字段全零。公开 `core_app_remote_aspect_state(client,target,out)` 调用私有 `core_app_remote_aspect_receiver_state(client->aspect,out)`，两者不得共用同名实现；NULL/未知目标清零失败。destroy 在任何 TLS/socket/World 清理前调用 receiver destroy，无 receiver 为 no-op。

- [x] **Step 6: 加强三项真实生产组合并取得 GREEN**

生产 driver 继续以 `--world-replication --aspect-replication --combat --combat-projectile` 启动真实服务端，不改权威行为。三种模式最终均要求：

```text
aspect_initializations=1 aspect_rejected_packets=0 aspect_pending_bytes=0 aspect_pending_completions=0
aspect_target=4294967298 aspect_health=93 aspect_flags=0 aspect_health_valid=1
combat_aspect_converged=1
```

同时保留全部旧 BRCE/BRPJ/World/server/fire/EOF 断言。applied/drained 和 record epoch/sequence 取实际 canonical 记录，不固定调度次数；只要求 applied==drained、至少一次目标更新且无 rejected。单发最终 level 1 收敛；reload/inflight 必须依次观察 level 2 的 `health_valid=0/converged=0`、新代 BRCE 和随后 `converged=1`，不能只用最终同值通过。

为 fire-only 增加有界 `wait_remote_aspect_converged(path,expected_level)`，读取完整新增行，精确寻找当前最终 level 的 `event=network_client_combat_convergence ... converged=1\n`。在最终 RETIRE 后、关闭/退出前调用；30 秒超时为失败。生产 driver 通过 `CORE_APP_TEST_REMOTE_COMBAT_TRACE=${WORK_DIR}/production.trace` 传路径，缺失/空路径为测试错误。该观察只作调度屏障，不改变 fire-only 不接收/不应用的角色，不新增 fire receiver stats。

运行：

```bash
cmake --build build-baseline --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_net_client test_core_app_remote_aspect
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_online_aspect|test_core_app_remote_aspect|test_core_app_network_remote_combat_aspect|test_core_app_network_remote_combat|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production_inflight|test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_break_combat_wire|test_ci_execution_semantics)$'
```

Expected: 全 PASS；原 BRCE-only 回路新 Aspect 字段为零，真实生产服务端只证明 SHOT/DAMAGE，canonical DEATH/REVIVE 单独记录。

- [x] **Step 7: 定向变异、精确恢复和提交**

每项只改一处，保存哈希，实际 RED 后反向 Edit 恢复并重跑 GREEN：

1. 跳过 Aspect dispatch：canonical 和真实单发无 Aspect state/converged，RED。
2. 不检查目标 record epoch 就更新投影：User-only 记录错误推进 observed sequence/收敛，直接测试 RED。
3. 把 sequence `>` 改为 `<=` 或删除该门槛：相等/旧 sequence 被误判收敛，直接和 canonical 断言 RED。
4. `invalidate` 保留 valid/converged：level 2 的失效和再次收敛断言 RED。
5. 忽略 Aspect apply rejected 差值：非法 BRA1 不再 REJECTED，直接负例 RED。

不得用 git checkout/reset 恢复；全部恢复后核对哈希、无变异残留，再提交：

```bash
git add engine/apps/core_app/core_app_remote.c \
  engine/tests/test_core_app_remote_peer.c \
  engine/tests/test_core_app_remote_driver.c \
  engine/tests/test_core_app_remote_combat_aspect.cmake \
  engine/tests/test_core_app_net_client.c \
  engine/tests/test_core_app_remote_projectile_production.cmake \
  engine/CMakeLists.txt engine/tests/test_ci_execution_semantics.cmake \
  .github/workflows/ci.yml
git commit -m "feat(core_app): converge combat aspect replication"
```

**Task 2 实际完成记录：**

- 实现提交 `796b1ece81a9766d018857b5e706c43281c88059`。除计划文件外，实际还修改 `core_app_net_transport.c` 处理真实服务端 pre-CSNP BRFG；该额外范围未被隐藏，后续评审修复见下。
- CI 选择先因 workflow 缺两个新测试和计数非 39 而 RED，修正后 **1/1 GREEN（0.02 秒）**。旧生产 canonical 因 `expected six target projections, got 0` RED，真实单发因缺新 Aspect stats RED；公共 query 的 link RED 另记，不混作行为 RED。
- 夹具修正：故意的 epoch-2 health=92 mismatch 改用独立 Aspect/BRCE 精确列表；rebaseline trace 改读实际 valid；真实生产 pre-CSNP 问题先由 one-pump skip 收窄，未削弱旧 Aspect 两初始记录和 combat reload 断言。三项生产组合均 GREEN，fire-only 使用有界 30 秒 trace 屏障且不成为 receiver。
- 五项独立变异均 RED、SHA-256 精确恢复并 GREEN：跳过 Aspect dispatch（0/2→2/2）；epoch `>`→`>=`（直接 RED→1/1）；sequence `>`→`<=`（0/2→2/2）；invalidate 保留有效状态（0/3→3/3）；忽略 BRA1 rejected delta（直接 RED→1/1）。
- Task 2 实现后的精确 focused 为 **12/12 PASS（5.61 秒）**。canonical DEATH/REVIVE 与真实生产服务端 SHOT/DAMAGE 分开；直接/canonical/production 的精确统计见规格 §10.4。
- Task 2 评审对 `796b1ece` 发现初始 CSNP encode/send 失败后仍可发 BRFG，以及第二 session welcome 抑制既有 peer 两项回归。三个新 transport 用例在旧实现上取得 **167 passed / 3 failed / 170 total**：真实 send OVERLOAD、真实 snapshot encode failure、two-session isolation。修复提交 `b0db0936b4d6aad5eb7cd7d9643bedcd66f418ce` 改为 per-slot `aspect_initial_csnp_sent[]`，只在实际 CSNP encode+send OK 后置位，并覆盖 release/add/move。transport **1/1 GREEN（7.22 秒）**，最终 15 项 **15/15 PASS（24.56 秒）**。先前 one-pump/global-skip concern 由此取代，不保留为第二个开放 concern。

---

### Task 3: 文档、独立评审、完整门禁与远端交付

**Files:**
- Modify: `docs/superpowers/specs/2026-12-11-core-app-remote-combat-aspect-design.md`
- Modify: `docs/superpowers/plans/2026-12-11-core-app-remote-combat-aspect.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Tasks 1–2 的提交、真实 RED/GREEN/变异日志和 trace。
- Produces: `CRY-NETWORK-REMOTE-COMBAT-ASPECT-001`、实际验证记录、最终 HEAD 合同和普通 fast-forward 收据。

- [x] **Step 1: 同步事实并做 whole-branch 独立评审**

记录真实所有权、8-schema 限制、record epoch 与本地 revision 的区别、逐条 drain、sequence 严格大于、健康/flags 收敛、未知 flags、换代高水位保留和销毁顺序。只关闭正式生产客户端当前 combat Aspect 接收/收敛缺口，BRCF、通用身份、远端表现继续开放。

调用 `superpowers:requesting-code-review`，完整评审代码基线 `9cf0398b407e5418d73554e0d36a35edfffa915f` 到当前 HEAD 的规格、计划、实现、测试和文档，提供实际日志。任务级规格/质量评审和 whole-branch 均须无开放 findings；Critical/Important 先 RED 再修复并 scoped 复审，Minor 不静默丢弃。canonical DEATH/REVIVE 与生产服务端 SHOT/DAMAGE 分开。

**最终评审实际结果：** agent-793 首轮为零 Critical、一个本地 OOM/FAILED 误分类 Important 和一个非 owner 覆盖 delivery-blocking Minor。`b7fe43812181f6bca0ae60ad797724b4335a5222` 先以本地 OOM/FAILED 行为 RED 证明误计数，再限制为仅 peer INVALID/REJECTED 增加协议错误；真实 `PlatformThread` 非 owner 查询作为既有 guard 的新增 PASS 覆盖，不伪造 RED。scoped 复审将两项均标为 **ADDRESSED**，无新破坏，deferred Minor 已关闭，无开放 findings。两个 host fault 用例是真实 TLS 组件 driver 中的一次性**本地结果注入**，不是实际 allocator exhaustion，也不是生产 CLI fault injection。新 `CRY-NETWORK-REMOTE-COMBAT-ASPECT-001` 不回溯升级旧条目。

- [x] **Step 2: focused、全部 fuzz、no-tests 和 sanitizer**

重跑 Task 2 Step 6 的精确 focused 集合，再执行：

```bash
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 -L fuzz
cmake --build build-combat-asan --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_net_client test_core_app_remote_aspect test_break_online_aspect \
  test_break_online_aspect_session test_break_projectile_session test_break_combat_session \
  test_break_net_registry test_break_projectile_replica test_public_api_cpp20 \
  fuzz_break_combat_wire fuzz_projectile_replica
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1 \
  ctest --test-dir build-combat-asan --output-on-failure --no-tests=error -j3 \
  -R '^(test_break_online_aspect|test_break_online_aspect_session|test_core_app_remote_aspect|test_core_app_network_remote_combat_aspect|test_core_app_network_remote_combat|test_core_app_network_remote_projectile_production|test_core_app_network_remote_projectile_production_reload|test_core_app_network_remote_projectile_production_inflight|test_core_app_network_remote_projectile|test_core_app_network_remote_auth|test_core_app_network_remote_world|test_core_app_network_combat|test_core_app_network_combat_projectile|test_core_app_network_combat_projectile_drop|test_core_app_network_combat_projectile_lifecycle|test_break_projectile_session|test_break_combat_session|test_break_net_registry|test_break_projectile_replica|test_public_api_cpp20|fuzz_break_combat_wire_smoke|fuzz_projectile_replica_smoke)$'
cmake --build build-combat-tsan --parallel 3 --target \
  core_app test_core_app_remote_peer test_core_app_remote_driver \
  test_core_app_remote_aspect test_break_online_aspect test_break_online_aspect_session \
  test_break_projectile_session test_break_combat_session test_break_projectile_replica
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_core_app_remote_aspect
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_online_aspect
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_online_aspect_session
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_projectile_session
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_combat_session
TSAN_OPTIONS=halt_on_error=1 ./build-combat-tsan/test_break_projectile_replica
TSAN_OPTIONS=halt_on_error=1 ctest --test-dir build-combat-tsan \
  --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_combat_aspect$'
cmake --build build-baseline/task3-no-tests --parallel 3 --target core_app
cmake --build build-baseline/remote-projectile-no-tests --parallel 3 --target core_app
```

Expected: 实际选择全部 PASS，无 sanitizer/leak 诊断；分别记录数量和时间。生产三进程 full-process TSan 继续 NOT RUN，不为制造失败而运行。若新生成 Makefile 尚无新 target，先让标准 CMake 重配置成功再执行原命令，不把配置问题写成行为 RED。

实际结果（最终代码 `b7fe43812181f6bca0ae60ad797724b4335a5222`）：精确 focused **15/15 PASS（24.58 秒）**；全部 fuzz-label **36/36 PASS（6.55 秒）**；默认与 Snowflake-enabled no-tests `core_app` 均构建通过。ASan+UBSan/LSan **22/22 PASS（26.49 秒）**，无诊断。TSan 直接 receiver/online Aspect/Aspect Session/projectile Session/combat Session/replica 分别为 **8/8、13/13、12/12、10/10、36/36、10/10**，canonical remote-combat-Aspect **1/1 PASS（0.54 秒）**，无诊断。两个 sanitizer 初次构建均因自动 regeneration 前的旧 Makefile 缺新 direct target 而 exit 2；标准 `cmake -S engine -B ...` 重配置后，未改目标列表的构建通过，原始失败与恢复日志均保留，未作为行为 RED。完整命令和日志见 Task 3 report。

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

Expected: 全量实际 total/PASS/SKIP/FAIL 均成功或明确诊断，SKIP 不计 PASS。不得过滤意外失败、删除断言或转记上一 660 结果。构建/测试日志保留在未提交 build 目录，不加入 git。

实际结果：完整普通构建和全部 **29 个显式 fuzz targets** 构建通过。首轮未过滤 **662 = 657 PASS + 4 SKIP + 1 FAIL（373.20 秒）**，唯一失败为 `test_repo_naming_contract` 对规格中外部枚举字面量的中性命名检查；保留 `10-full-ctest.log`。仅把该引用改写为“服务端静态 Aspect 类型”，不改生产/测试/断言，覆盖合同 **1/1 GREEN（3.56 秒）** 后，未过滤复跑为 **662 total = 658 执行 PASS + 4 个既有 SKIP + 0 FAIL（370.31 秒）**，见 `12-full-ctest-after-naming-fix.log`。SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计 PASS。全量后默认 no-tests 复建通过；naming/source-encoding/CI semantics **3/3 PASS（3.56 秒）**；`git diff --check` 通过。证据根为 `build-baseline/task3-final-b7fe438-20261211-202816/`。

- [x] **Step 4: 提交验证文档并验证该 HEAD**

首轮验证文档提交 `92c55f69f07a1421f336178c9cf1501e54210678` 上，crash-build/contract-compat/CTest-config 实测 **3/3 PASS、0 FAIL（172.05 秒）**，原始日志为 `build-baseline/task3-final-b7fe438-20261211-202816/18-final-head-contract-92c55f69f07a1421f336178c9cf1501e54210678.log`。勾选本步和记录该结果会再次改变文档 HEAD，因此后续文档提交必须重跑同一选择；最新完整 SHA 与其实际结果由 Task 3 report 记录，不预写。

```bash
git add docs/superpowers/specs/2026-12-11-core-app-remote-combat-aspect-design.md \
  docs/superpowers/plans/2026-12-11-core-app-remote-combat-aspect.md \
  docs/design/items_weapons.md docs/design/online_session_network.md \
  docs/design/core_app_integration.md docs/design/cryengine_parity.md \
  docs/cross_engine/missing_capabilities.md docs/Implementation_Status.md
git commit -m "docs(network): record remote combat aspect verification"
ctest --test-dir build-baseline --output-on-failure --no-tests=error -j3 \
  -R '^test_core_app_(crash_build_contract|contract_compat|ctest_config_contract)$'
```

Expected: 3/3 PASS。HEAD 再变时重跑，不转移旧 SHA 结果。

- [x] **Step 5: 普通 fast-forward 推送和远端核对**

```bash
git ls-remote origin refs/heads/cryengine-behavior-parity
git push origin HEAD:refs/heads/cryengine-behavior-parity
git ls-remote origin refs/heads/cryengine-behavior-parity
gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20
gh pr list --repo konyka/break --head cryengine-behavior-parity --state all \
  --json number,title,state,url,headRefOid
```

推送前远端必须为本地祖先且工作树干净；不强推、不合入 master、不自动建 PR。空 Actions 是 CI NOT RUN，不是 PASS。记录完整远端 SHA。

**首轮实际收据：** `origin/cryengine-behavior-parity` 从 `9cf0398b407e5418d73554e0d36a35edfffa915f` 普通 fast-forward 到 `00ec0ebfcde816ac0d4825e2215abbb95d17f969`，post-push `ls-remote` 精确一致。`gh run list --repo konyka/break --branch cryengine-behavior-parity --limit 20` 无行，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建 PR。没有强推或 master 合并。Step 5 因此完成，但不升级任何功能证据等级。

- [ ] **Step 6: 最终状态文档事务**

记录首轮验证/推送 SHA 和实际 CI/PR，不预写最终状态提交自身 SHA。本地最终状态提交只记录已完成的首轮 fast-forward，不声称自身已推送；对其精确 HEAD 重跑 Step 4 三项合同后，再由 controller 普通 fast-forward 并以 `ls-remote` 确认最终 SHA。Step 6 复选框在 controller 最终推送前保持未勾选，避免把本地文件提交递归写成已交付。长期 CryENGINE parity 继续 active，不调用长期目标完成。

## 计划自审记录

- 规格 §1–4 的基线、Snowflake、独立 receiver、8-schema、惰性初始化、manager→session→store 和 run/destroy 边界由 Task 1 接口/实现及 Task 2 宿主接线覆盖。
- 规格 §5 的 record epoch 不是本地 revision、目标投影、单 completion 和公开 DTO/stats 由 Task 1 真实 store/session 测试覆盖。
- 规格 §6 的不互相覆盖、严格 sequence、health/dead/flags、false→true 边沿和换代高水位由 Task 1 predicate、Task 2 canonical/三生产组合覆盖。
- 规格 §7 的 early/schema/bridge/apply 错误、暂时不匹配、post-commit trace 失败和零业务状态由 Task 1 负例及 Task 2 CLI/组件用例覆盖。
- 规格 §8 的 RED/GREEN、canonical 分片/重复/死亡/复活/换代、生产单发/reload/inflight、有界 fire-only 屏障和五项变异由 Task 2 全覆盖。
- 规格 §9 的非目标没有暗含完成；新 parity id 不回溯升级 BRCE。Task 3 才允许完整门禁、最终 HEAD 合同和 fast-forward。
- 类型一致：DTO 使用 u64/i32/u32；sequence 为同一连接的 envelope sequence；predicate 不修改输入；新增 stats 字段和 trace 参数顺序一致，printf 使用显式类型转换。
- 两个新 CTest 均进入 macOS Snowflake 选择，实际配置从 37 到 39；配置不是远端执行。完整总数以实际 `ctest -N`/运行结果为准。


## Task 3 实际最终评审与门禁索引（2026-12-11）

- 最终评审由 agent-793 完成；`b7fe43812181f6bca0ae60ad797724b4335a5222` 的本地结果分类与非 owner 覆盖修复在 scoped 复审中均 **ADDRESSED**，无新破坏，deferred Minor 关闭。host OOM/FAILED 是组件本地结果注入，不是实际 allocator exhaustion 或 CLI 注入。
- fresh focused **15/15（24.58 秒）**、fuzz **36/36（6.55 秒）**、两种 no-tests 构建、ASan+UBSan/LSan **22/22（26.49 秒）**、六项直接 TSan **8/8 + 13/13 + 12/12 + 10/10 + 36/36 + 10/10** 和 canonical TSan **1/1（0.54 秒）**均实际通过，无 sanitizer 诊断。
- 完整普通构建和全部 29 个显式 fuzz targets 通过。首轮全量 **662 = 657 PASS + 4 SKIP + 1 FAIL（373.20 秒）** 的命名合同 RED 经单行文档修正、覆盖 **1/1（3.56 秒）** 后，复跑 **662 = 658 PASS + 4 SKIP + 0 FAIL（370.31 秒）**。全量后 no-tests 与仓库合同 **3/3（3.56 秒）**通过。所有原始日志保留在 `task3-final-b7fe438-20261211-202816/` 三个既有构建树中。
- Step 4 的首轮验证提交合同及记录该结果后新 HEAD 的必要复跑均按实际执行写入 excluded Task 3 report；不预写自身 SHA。Step 5 已从 `9cf0398b407e5418d73554e0d36a35edfffa915f` 普通 fast-forward 到 `00ec0ebfcde816ac0d4825e2215abbb95d17f969` 并经 `ls-remote` 确认；CI NOT RUN（Actions 无行），PR=`[]`。Step 6 的本地状态提交不包含自身 SHA、不声称自身已推送，须在精确 HEAD 重跑合同后由 controller 最终 fast-forward；此前 Step 6 和最终交付 PENDING。macOS 39 仅配置；生产 full-process Lua/core_app TSan NOT RUN；长期非目标不变。
