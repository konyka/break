# 生产 core_app --connect 的 BRPJ 接收生命周期设计

日期：2026-12-11

状态：Tasks 1–2 已实现并取得真实生产 CLI 的 focused/TDD 证据；Task 3 的 whole-branch 评审及 focused/fuzz/sanitizer/no-tests 门禁已完成。范围是真实生产 `core_app --connect` 接收并应用 canonical BRPJ，不是生产服务端到生产客户端的完整组合，也不是远端实体、表现或 Launch。完整全量已完成；首轮验证提交的最终 HEAD 合同和 fast-forward 交付均已有实际收据。最终状态事务须对最终状态提交重跑合同后再推送，不在文档内自引用其 SHA。

## 1. 当前事实与目标

设计时基线为 `4637da7f27e953f15216ad0b133229d70daf494c`。已有独立 `test_core_app_net_client` 的真实 core_app 服务端回路、换代和重连证据，但当时正式生产远程客户端仍没有 `BreakProjectileSession` 字段、链接或消息分支。实现后的当前事实和证据见 §8。

设计时事实：

- `core_app --connect` 由 `engine/apps/core_app/main.c` 创建并运行 `CoreAppRemoteClient`，不创建本地权威 `CoreApp`、物理或 combat runtime。
- `CoreAppRemoteClient` 已完成真实 socket、TLS、CHALLENGE/AUTH-v2 和唯一 SESW welcome；`stats.session_id` 来自 welcome。
- 设计时 `remote_dispatch()` 没有 `BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA` 分支。合法 BRPJ 能通过 envelope registry 校验，却被静默忽略；这一缺口已由 §8 记录的实现关闭。
- 首个合法 CSNP 初始化 World；更高 level 经既有严格递增分支 rebaseline。welcome 本身没有 level，receiver 创建需要非零 level。
- `BreakProjectileSession` 已提供 canonical decode/apply、单上游一次性 open、统计和显式 rebaseline，不需要新 codec、store 或 Snowflake 传输实现。

目标：让实际生产 `core_app --connect` 进程拥有并正确使用 receiver，能在同连接换代后继续应用新代 BRPJ，并以只读统计和 trace 证明真实结果。原 remote auth/world 和独立客户端回路不得回归。

## 2. 方案比较与自动模式决策

### 采用：CoreAppRemoteClient 拥有单上游 manager/receiver

在 `CoreAppRemoteClient` 内新增 `BreakSessionManager *projectile_manager` 和 `BreakProjectileSession *projectile_receiver`。首个 BRPJ 到达时，如果已经完成 welcome 且至少接受了一个非零 CSNP level，则按当前 `accepted_level` 惰性创建 manager/receiver。实际 socket envelope 经既有 `break_session_manager_apply_adapter_event()` 进入 receiver，不直接调用 store apply。

welcome session id 只作为本地 manager 的 opaque logical connection key。本地 bind/begin_auth/auth_succeeded 是真实 TLS/AUTH-v2 完成后的 dispatch 适配，不声称本地 manager 对服务端做了另一次密码学认证。

优点是复用既有 registry、manager 相位/idempotence、receiver handler、store 和 owner 检查；对 World-only 客户端不分配 projectile receiver。代价是生产宿主需要明确管理本地适配状态和销毁顺序。

### 不采用：直接 decode/apply 或新增 external-auth 公共 API

直接写 store 会绕过既有 receiver/manager 语义。新增 manager-independent API 会扩大刚稳定的公共生命周期合同，并容易复制 registry/idempotence 逻辑。本切片不需要这类 API 变化。

### 不采用：本切片同时改成完整生产服务端组合

当前 core_app combat 的 `max_connections=1`，开火端必须占用唯一 slot；被动生产接收端和独立开火端无法同时接入。完整组合要求先设计并实现双 combat 连接、身份分配和独立开火端，不应藏进 receiver 切片。

本次先用现有 `test_core_app_remote_peer` 的扩展模式作为 canonical 测试对端，驱动实际 `core_app --connect`。证据名称必须明确为 **real production-client / canonical test-peer loopback**，不能写成 real production-server/production-client。真实 core_app producer 已由前序独立客户端切片覆盖，但不能把两次不同拓扑的证据拼成一次完整组合。

自动模式下不暂停提问；持续目标与连续继续指令授权推进这个已收敛切片。无需视觉辅助，本设计是状态、所有权和协议顺序约束。

## 3. 初始化、dispatch 与换代

### 惰性初始化

新增内部 `remote_projectile_initialize()`：

1. 要求当前没有 receiver/manager、`stats.session_id != 0`、`accepted_level != 0`。
2. 创建容量 64、level=`accepted_level` 的 receiver，再创建 manager。
3. 依次 attach、以 welcome session id bind、begin_auth、auth_succeeded、一次性 open。
4. 任一步失败都按 manager→receiver 清理已创建对象，指针恢复 NULL，不设置半初始化状态，不增加初始化计数。
5. 只有完整成功才设置 `projectile_level=accepted_level` 并增加 `projectile_initializations`。

BRPJ 早于首个合法 CSNP 时不得猜测 level；增加 `protocol_errors` 并返回 REJECTED。初始化 OOM/本地生命周期失败返回对应错误，不伪装成对端协议错误。

### 真实 envelope 应用

`remote_dispatch()` 增加 `BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA` 分支。每次输入构造 borrowed-payload `BreakNetEvent`：

- type=`BREAK_NET_EVENT_MESSAGE_RECEIVED`；
- connection key=`stats.session_id`；
- message id、protocol version、sequence、payload 和 size 全部来自实际解码 envelope；
- payload 只在同步调用期间借用，不进入额外 inbound 队列。

调用 manager 后同时检查返回 bool 和 `break_projectile_session_last_result()`。只有 `BREAK_PROJECTILE_REPLICA_OK` 才是成功。STALE 虽由 receiver handler 幂等返回 true，在生产客户端仍计 `protocol_errors` 并返回 REJECTED；OVERLOAD、INVALID、其它 false 同样进入既有 failed 生命周期。

成功后用既有 canonical decoder 读取本次事件仅用于诊断，不再次 apply。记录实际 kind、event id、projectile id、level 和应用后的 active/counts。trace 写失败或 active 查询失败返回错误，不能继续打印伪成功状态。

### 同连接换代

在 `remote_core_snapshot()` 已验证的严格更高 level 分支中：

1. 先完成既有 World rebaseline。
2. 如果 projectile receiver 已存在，调用 `break_projectile_session_rebaseline(receiver, snapshot->level_generation)`；同 level 不进入此分支，receiver 不存在时不预创建。
3. 成功后才更新 `accepted_level`，增加 `projectile_rebaselines` 并设置 `projectile_level` 为新代；再执行既有 pending World replay。
4. 记录专用 `network_client_projectile_rebaseline` trace 和应用后的 active=0。

receiver store 清活跃槽、重置代内 projectile 高水位并保留该 store 的 event 高水位。新代允许 projectile id 再从 1 开始，event id 仍必须递增。

World 与 projectile rebaseline 不是一个跨资源事务。若第二个调用失败，客户端进入 terminal failed，销毁时按所有权清理；不回滚 World 或假装原子成功。现有 World 可见代可以停留在上一个已提交 full，不能与 receiver 的 `projectile_level` 混写。

`core_app_remote_run(target>0)` 的返回边界不 close/reset receiver；现有 component driver 可以继续用同一对象。当前生产 `CoreAppRemoteClient` 没有 reconnect API，本切片不新增自动重连。

## 4. 所有权与只读诊断

`CoreAppRemoteStats` 追加真实只读字段：

```c
u64 projectile_spawned;
u64 projectile_retired;
u64 projectile_stale;
u64 projectile_rejected;
u64 projectile_overloaded;
u64 projectile_active;
u64 projectile_level;
u64 projectile_initializations;
u64 projectile_rebaselines;
```

五个 Session 计数来自 `break_projectile_session_stats()`，active 来自既有 `active_count()`，level/init/rebaseline 来自宿主真实状态。不得由测试预期值硬编码，不暴露可变 store 指针。没有 receiver 时这些值全为零；`CoreAppRemoteStats` 初始全零自测继续覆盖新增字段。

内部 refresh 在每次 dispatch/rebaseline 后（包括失败结果）以及 run 收尾时执行，把真实 receiver 计数写入宿主 stats。公开 `core_app_remote_stats()` 只复制最近一次已验证状态，不在 void getter 中隐藏查询失败。run 收尾的 active/统计查询失败必须使该次运行返回错误并标记 failed，不能返回旧值冒充成功。最终 `network_client_stats` 在原字段后追加：

```text
projectile_spawned=<u64> projectile_retired=<u64> projectile_stale=<u64> projectile_rejected=<u64> projectile_overloaded=<u64> projectile_active=<u64> projectile_level=<u64> projectile_initializations=<u64> projectile_rebaselines=<u64>
```

原字段顺序和值不变，已有 remote auth/world 的正则保持有效。

`core_app_remote_destroy()` 在任何 TLS/socket 释放前按 manager→receiver 销毁；随后才是既有 World、buffer 和配置清理。receiver 仍由创建线程销毁，不新增 detach 后门。

生产 `core_app_remote` 和测试用 `core_app_remote_test` 都链接既有 `break_projectile_session`。测试 peer 链接既有 `break_projectile_replica` 以使用 canonical encoder；不复制 codec，不修改 Snowflake。

## 5. 专用真实生产 CLI 验收

新增 `test_core_app_network_remote_projectile` 和专用 `test_core_app_remote_projectile.cmake`。测试并发现：

1. `test_core_app_remote_peer ... projectile` 作为真实 TLS/AUTH-v2 服务端测试对端；
2. 既有 `test_core_app_remote_launch.cmake` 启动实际生产 `core_app --connect --world-replication`，不传新生产 CLI 后门；
3. 不使用 `test_core_app_net_client` 作为接收端，也不把 component driver 当作 CLI 证据。

对端在 welcome 后执行固定 canonical 序列：

| 顺序 | 实际消息 | 关键值 |
|---|---|---|
| 1 | CSNP | level=1、正确 snapshot schema |
| 2 | 既有 World full | 真实 `BreakWorldSession` 发布；客户端 applied=1 |
| 3 | 等 World ACK | 证明首包已提交并满足 run(0) 的正常关闭条件 |
| 4 | BRPJ SPAWN | event_id=1、projectile_id=1、level=1、owner=1、weapon=1、有限位置、非零方向 |
| 5 | BRPJ RETIRE | event_id=2、projectile_id=1、level=1、IMPACT、其余 canonical 空字段 |
| 6 | CSNP | level=2；不发新的 World full |
| 7 | BRPJ SPAWN | event_id=3、projectile_id=1、level=2 |
| 8 | BRPJ RETIRE | event_id=4、projectile_id=1、level=2、IMPACT |
| 9 | CLOCK_PROBE request | 等真实 reply 作为有序 TLS/TCP 处理屏障，然后正常关闭 |

clock reply 屏障只证明此前字节已被生产客户端处理，不是 BRPJ 应用层 ACK、可靠重传或跨机证据。

driver 必须验证：

- peer 和实际生产 CLI 都退出 0，port 文件被清理；
- trace 依次出现 level 1 SPAWN active=1、RETIRE active=0、projectile rebaseline level=2 active=0、level 2 SPAWN id=1 active=1、RETIRE active=0；
- 最终 `applied=1 rebased=1 errors=0`；World 可见 `level=1`，而 `projectile_level=2`，证明没有提前提交不存在的 level 2 World full；
- spawned/retired=2/2，active/stale/rejected/overloaded=0，initializations=1、rebaselines=1；
- 第一与第二代 SPAWN 都是 id=1，但 event id 为 1 和 3，RETIRE 为 2 和 4。

新增 parity id `CRY-NETWORK-REMOTE-PROJECTILE-001`，只含 **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback**。不回溯升级旧条目。

## 6. TDD 与变异

1. 先添加 peer `projectile` 模式、专用 CTest 和上述断言；生产代码仍无 BRPJ 分支时，真实 CLI 可以处理 barrier，但最终 projectile 字段/事件缺失，必须取得行为 RED，不把编译或 unknown CLI 当成产品 RED。
2. CI 执行语义先因 macOS Snowflake 选择缺少新测试而 RED，再加入新 CTest，注册/执行配置从 32 改为 33。该结果只是配置覆盖，不是远端执行。
3. 实现生产 receiver 初始化、dispatch、换代、统计和销毁，专用 CTest 转 GREEN。
4. 至少两项生产路径变异：
   - 移除 BRPJ dispatch/apply：实际生产客户端必须因缺少 SPAWN/RETIRE 与统计而 RED；
   - 跳过 projectile rebaseline：第二代 id=1 必须在真实 store 中 STALE，生产客户端非零退出或 driver RED。
   每项精确恢复并重跑 GREEN，不留变异或日志到 git。
5. 回归 remote auth、remote world、现有普通/drop/lifecycle 独立回路、receiver/Session/replica、公共 C++20、CI 执行语义、全部 fuzz、no-tests 和适用 sanitizer。

新增一个 CTest 后实测 **655 项 = 651 PASS + 4 个既有 SKIP + 0 FAIL（372.49 秒）**；fuzz 为 **36/36 PASS（6.70 秒）**，macOS Snowflake 选择配置为 33。四个 skip 不计 PASS；命名、源码编码、CI 执行语义合同 **3/3 PASS（3.62 秒）**。远端 macOS 执行仍为 PENDING。

独立 whole-branch 评审已检查真实 CLI 拓扑、初始化/一次性 open、换代顺序、失败与销毁、统计真实性、World/projectile level 区分和证据边界；无 Critical/Important，唯一 launcher Minor 已由 `ffe48ee984f54689f1ff86f1543d50a974be5404` 修复并经 scoped 复审 ADDRESSED。最终 HEAD 重跑 crash/compat/CTest 配置合同；远端仍为祖先时才 fast-forward，核对完整 SHA、Actions 和 PR。首轮验证提交 `230d0461eed48135204e4f3c2388c2991f061a2b` 的最终 HEAD 合同 **3/3 PASS（166.62 秒）**，已 fast-forward；Actions 为空、CI **NOT RUN**，PR 为 `[]`。最终状态提交须重跑同一合同后再推送。

## 7. 明确剩余边界

本切片不交付：

- 真实 core_app 服务端与生产客户端同时接入的组合回路；其前置双 combat 连接和独立开火端另行设计；
- 远端实体/资源/表现、Cry `PostRemoteSpawn()` 或远端 Launch；
- 生产客户端 BRCF 开火、BRCE/Aspect 健康接入、伤害或死亡裁决；
- 位置/物理状态复制、预测/回滚、共享可变权威 World；
- 在飞弹丸换级取消、跨连接旧包注入、应用层 BRPJ ACK/重试或 late-join 历史；
- 自动重连、多服务器、动态 Cry 差分、跨机、实体平台/GPU、全进程 Lua/core_app TSan。

长期 CryENGINE v3.1.2 Build 1742 精确行为 parity 继续 active。

## 8. Tasks 1–2 实现与实测记录（2026-12-11）

实现提交为 `f69bbbfa820c97c108abdbe3fbb451a3e7038658`。实际接收宿主是生产 `core_app --connect --world-replication`，由 `test_core_app_remote_peer projectile|projectile_before_snapshot` 提供 canonical TLS/AUTH-v2 测试对端；没有新增生产 CLI 后门、公共 receiver API、wire 格式或 Snowflake 修改。证据拓扑严格为 **real production-client/canonical-test-peer Linux loopback**，不是 real production-server/production-client。真实生产服务端组合仍受唯一 combat slot 必须留给开火端的前置约束。

`CoreAppRemoteClient` 现拥有本地单上游 manager/receiver。首个 BRPJ 只有在 welcome session 非零且已接受非零 CSNP level 后才按 `accepted_level` 惰性创建，依次 attach、bind、本地 begin_auth/auth_succeeded 适配并完成终身一次 open；本地认证推进不是对服务端的第二次密码学认证。BRPJ 早于首个 CSNP 时增加 `protocol_errors` 并返回 REJECTED。实际 envelope 以同步 borrowed payload 经 manager adapter 进入真实 receiver/store；只有 adapter 成功且 `last_result=OK` 才接受，canonical decoder 的重读只用于 trace，不做第二次 apply。

严格更高 CSNP 在既有 World rebaseline 成功后、更新 `accepted_level` 和 pending replay 前对既有 projectile receiver 执行 rebaseline，不重开一次性对象。它清活跃槽和代内 projectile 高水位、保留 event 高水位及 Session 统计，并要求刷新后的 active=0；World/projectile 没有跨资源回滚。九个 `u64` 字段按 §4 顺序追加到原 stats 尾部，五个 Session 计数和 active 来自真实查询，level/init/rebaseline 由宿主维护；dispatch/rebaseline（含失败）及 run 收尾刷新，void getter 不隐藏查询失败。target-limited World run 不 close/reset receiver；destroy 在 World/TLS/socket 清理前按 manager→receiver 顺序执行，早期用例覆盖没有 receiver 的销毁路径。

专用 `test_core_app_network_remote_projectile` 实测 **1/1 PASS**，内部包含正常和早期拒绝两个真实 CLI 用例。正常用例的 peer/client 均退出 0，严格事件顺序为 spawn(event=1,id=1,level=1,active=1) → retire(event=2,id=1,level=1,active=0) → rebaseline(level=2,active=0) → spawn(event=3,id=1,level=2,active=1) → retire(event=4,id=1,level=2,active=0)。最终原字段精确为 `session=1 level=1 tick=1 applied=1 rebased=1 acks=1 need_full=0 errors=0 entities=1`，projectile 字段精确为：

```text
projectile_spawned=2 projectile_retired=2 projectile_stale=0 projectile_rejected=0 projectile_overloaded=0 projectile_active=0 projectile_level=2 projectile_initializations=1 projectile_rebaselines=1
```

早期用例的实际生产 CLI 退出 2、peer 退出 0，最终 `applied=0 errors=1`，九个 projectile 字段全为 0；两个用例的 port 文件均删除。clock reply 只是有序 TLS/TCP 处理屏障，不是 BRPJ ACK。World 可见 level=1 与 projectile level=2 保持分离。

夹具修正有明确事实边界：既有 `peer_send_full()` 的 World snapshot ID 是内容 hash，本次正常 trace 的实际值为 `snapshot=9089082597983675954`，不是字面量 1。因此只把该无关 matcher 从 `snapshot=1` 改为 `snapshot=[1-9][0-9]*`；所有 BRPJ 事件、全部 projectile 统计和其它原 stats 断言继续保持精确，没有修改生产 snapshot 语义或删除断言。

TDD 原始证据包括：CI 注册在 workflow 修正前 **0/1 PASS**、修正后 **1/1 PASS**；生产初始行为因 BRPJ 被忽略而 **0/1 PASS**，不是构建失败冒充 RED。省略 BRPJ dispatch 的变异因缺 spawn/统计而 RED，跳过 projectile rebaseline 的变异使第二代 id=1 STALE、生产 CLI 退出 2；两项均按 SHA-256 精确恢复并重跑 **1/1 PASS**。Tasks 1–2 的 16 项 focused 实测 **16/16 PASS（28.27 秒）**，包含新生产回路、既有 remote auth/world、combat/projectile、receiver/wire/registry、公共 C++20 和 CI 执行语义。macOS Snowflake 的 **33** 项仅为注册/执行配置合同，不是远端运行。

新增 `CRY-NETWORK-REMOTE-PROJECTILE-001` 的证据仅为 **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback**，不回溯升级 SPAWN、SESSION、RECEIVE、LOOPBACK 或 LIFECYCLE。Tasks 1–2 的规格/质量评审已通过；Task 3 whole-branch 无 Critical/Important，唯一 launcher Minor 已由 `ffe48ee984f54689f1ff86f1543d50a974be5404` 改为中性退出码诊断并经 scoped 复审 ADDRESSED。parent 实测 focused **16/16（28.31 秒）**、fuzz **36/36（6.70 秒）**、ASan+UBSan/LSan **12/12（24.28 秒）**、直接 TSan **10/10 + 35/35 + 10/10** 和真实 remote projectile TSan **1/1（0.28 秒）**，两种 no-tests 构建及完整普通/显式 fuzz 构建通过。未过滤全量实测 **655 项 = 651 PASS + 4 SKIP + 0 FAIL（372.49 秒）**，全量后 no-tests 复建及仓库合同 **3/3（3.62 秒）** 通过；首轮验证提交 `230d0461eed48135204e4f3c2388c2991f061a2b` 的最终 HEAD **3/3** 合同实测通过（166.62 秒）并已 fast-forward；CI **NOT RUN**、PR 为 `[]`。最终状态提交不预写自身 SHA，其合同与最终推送由事务末尾实际输出确认；不得把前序切片的 654/653 项或远端收据转记为本切片结果。
