# core_app BRPJ 生产发布与真实 Snowflake 接收回路设计

日期：2026-12-11

状态：Tasks 1–2 已由 `a74da4b0a72ec5652987f12d3177037c1e056010` 实现，任务级评审及 whole-branch 终审均完成。终审发现的 RETIRE 前置顺序与 hitscan 计数断言已由 `bd6ba271cbcf9df4e141d37c7a229be74b6eb38a` 修复并通过 scoped 复审，无开放发现。完整本地门禁已完成，首轮验证提交已 fast-forward 到指定远端分支；最终状态提交不预写自身 SHA。只针对生产 core_app 服务端与独立测试客户端，不是完整生产客户端、远端实体或完整 CryENGINE 完成声明。

## 1. 当前事实与目标

本设计起点为 `b4054a1a886561f731bc710dcfab3ac483726140`。已有：

- `BreakCombatSession` 的可选 SPAWN/RETIRE 回调和显式 BRPJ publisher。
- `BreakProjectileSession` 的单认证上游、真实 decode/store apply、统计与生命周期。
- core_app 的真实 Snowflake TLS + AUTH-v2 弹丸服务端，以及 `test_core_app_net_client` 的独立 raw-socket 客户端。
- 两条现有 CTest：`test_core_app_network_combat_projectile` 和 `..._drop`。

设计起点尚未把这些部分接起来：core_app 没有设置 `emit_projectile`，独立客户端没有 receiver，当时测试只验证 BRCE/Aspect 战斗结果。Tasks 1–2 现已完成下述接线，实际结果见 §6–7。

本切片已交付：

1. core_app 在 projectile 模式下实际产生并显式发布 BRPJ，hitscan/default-off 不新增 BRPJ。
2. 生产 trace 暴露 BRPJ 实际出站接受/失败计数。
3. 独立客户端把真实 socket envelope 注入真实 manager/receiver/store，并验证字段、跨流顺序、出生/退役与最终镜像。
4. 扩展现有两条真实回路，保持原战斗、重复请求、离线对比和统计断言。

不交付完整生产客户端、远端实体/表现、位置或物理状态复制、预测、应用层 ACK/重试、动态 Cry 差分、跨机或实体平台验收。

## 2. 参考与既有职责

Cry 参考固定为 v3.1.2 Build 1742：

- `Game/GameDll/Projectile.cpp:625-653`：`Launch` 保存初始位置、方向和继承速度。
- 同文件 `:1286-1335`：远端出生字段与 `PostRemoteSpawn()`。
- 同文件 `:242-245`：网络绑定条件。
- `Game/GameDll/WeaponSystem.cpp:346-405`：服务端/预测/远端出生职责。

本切片不执行远端 Launch。参考 `PostRemoteSpawn()` 的 `Launch(m_initial_pos, m_initial_vel, m_initial_dir)` 实参顺序仍是后续独立约束，不在此修复或推断。

Snowflake 保持 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。直接复用既有 `BreakNetReactor`、raw TLS socket 和 Session manager，不修改或复制 Snowflake 源码。

## 3. 方案比较

### 采用：现有 core_app 回调 + 独立 socket 客户端的真实 receiver 适配

core_app 只增加 typed 回调并调用既有 `break_combat_session_publish_projectile_all`。客户端在真实 TLS/AUTH-v2 初始状态完成后创建本地 manager/receiver，将后续真实 socket envelope 转为 `BreakNetEvent` 交给 manager。codec、store、replay、容量和统计均由生产库执行。

优点是最小改动即可验证真实生产服务端、真实网络字节和真实接收状态。本地 manager 只是独立测试客户端的 dispatch 适配，不是另一套网络实现，也不能冒充完整生产客户端。

### 不采用：先创建完整生产客户端 Session transport

这会同时引入 core_app_remote 客户端生命周期、资源映射、重连和表现等独立问题。范围过大，而且不是证明当前 BRPJ 写链所必需。

### 不采用：客户端直接 decode/apply 到 store

这会绕过刚交付的 receiver/Session handler，无法验证认证、绑定、统计和失败分层。本切片必须让真实 socket 数据通过真实 manager/receiver，而不是只调用 codec。

## 4. core_app 生产接线

在 `core_app_combat.c` 增加：

```c
static void runtime_emit_projectile(void *user, const BreakProjectileReplicaEvent *event) {
    CoreAppCombatRuntime *runtime = (CoreAppCombatRuntime *)user;
    (void)break_combat_session_publish_projectile_all(runtime->session, event);
}
```

创建 `BreakCombatSessionConfig` 时：

- `runtime->transport.projectile=true`：设置 `emit_projectile=runtime_emit_projectile`、`emit_projectile_user=runtime`。
- 非 projectile：`emit_projectile` 保持 NULL，不分配 BRPJ event id、不产生新流量。
- 既有 `emit=runtime_emit`、BRCE/Aspect、物理、武器配置和生命周期不变。

publisher 的 OK 仍只表示 Snowflake outbound queue 接受。网络回调不修改 World、不创建远端实体、不回滚权威弹丸；发送失败由既有独立统计可见。

在 `core_app_net_transport.c` 的既有 `network_combat_stats` 行尾追加：

```text
projectile_events_sent=<u64> projectile_send_failed=<u64>
```

数值来自 `CoreAppCombatStats.session` 的同名字段。既有字段顺序和值不变，非 projectile 模式新增字段为零。离线 non-network trace 比较不得因这些网络诊断字段改变。

## 5. 独立客户端的真实接收适配

### 初始化与所有权

`CombatClient` 增加 borrowed/owned 状态：`BreakSessionManager *replica_manager`、`BreakProjectileSession *replica_session`、是否启用预期、当前 request/最近 spawn 及对应有效标志。

receiver 初始化必须发生在真实初始快照、健康和 session welcome 已成功之后，在第一发请求之前：

1. 以当前 snapshot level 和 capacity=64 创建 receiver。
2. 以真实 welcome 的非零 `client.connection.session_id` 作为独立客户端的本地逻辑 connection key。
3. 创建真实 `BreakSessionManager`，attach receiver，绑定该 key 并完成 manager 的本地认证状态，再 open receiver。
4. 只有全部成功才设置 `expect_replicas=true`。缺失 welcome、snapshot 或任何初始化失败都使场景失败。

这里本地 manager 的认证状态是测试客户端适配，不是真实 transport auth 的替代品；真实服务端已经通过 TLS/AUTH-v2 和初始应用消息证明上游。不得把该适配器说成完整生产客户端 Session 实现。

清理时先关闭 raw socket，随后销毁本地 manager，再由 owner 销毁 receiver；aspect peer 仍按既有顺序释放。不得反向销毁 manager/receiver，也不能泄漏部分初始化对象。

### envelope 到 manager

`combat_process` 收到 `0x4023` 时创建零初始化 `BreakNetEvent`：

- `type=BREAK_NET_EVENT_MESSAGE_RECEIVED`。
- `connection_key=client->connection.session_id`。
- message id/version/sequence 来自真实 `BreakNetEnvelope`。
- data/size 借用真实 socket payload，仅在该次同步调用期间有效。

随后调用 `break_session_manager_apply_adapter_event`。返回 false、非 OK 的 receiver last_result、非预期 stale/rejected/overloaded 都计入既有 `protocol_errors`。不得直接调用 store apply，也不得复制一套镜像状态。

### 字段与跨流顺序

客户端保留每次 `combat_send` 使用的完整请求。每个 OK SPAWN 必须满足：

- owner 等于当前 user 的持久 `BreakNetEntityId`，host=0，weapon=1。
- level 等于当前 snapshot level，projectile/event id 非零。
- initial position/direction 与该次请求的原始值逐分量一致，不做归一化替换。
- 记录 projectile id 和 event id，供后续 SHOT/RETIRE 对照。

BRPJ 与 BRCE 共用一个客户端观察高水位：成功接收的 BRPJ event id 必须大于之前两类消息的最大 event id，并更新该高水位。现有 BRCE 的严格递增检查不得删除。高水位只证明已观察 id 严格递增，不能单独证明 RETIRE 排在对应 DAMAGE/可选 DEATH 后；跨类型前置关系必须由以下 transaction 状态检查保证。

对应 SHOT 的 transaction 必须等于最近 SPAWN 的 projectile id，且 SPAWN event id 更小。RETIRE 的 projectile id 必须匹配，当前两个场景的完成原因均为 IMPACT。普通弹丸在 RETIRE 前必须已有 `last_damage_transaction == last_spawn_projectile_id`；预期致死弹丸还必须有匹配的 `death_transaction`，且 `death_level` 等于当前 snapshot level。唯一无新 DAMAGE 的例外是明确的 post-death 请求：其 projectile id 必须等于 `allowed_post_death_transaction`，同时 last damage/death transaction 均保持为 `expected_lethal_transaction` 且 `death_events == 1`。不允许通用的无伤害例外；任何不匹配或前置顺序违例都计入 protocol_errors。

本切片没有新代场景；receiver 的换代仍由既有直接测试负责。没有动态 Cry 数值参考或完整远端表现断言。

## 6. 完成条件、报告与现有断言

仅在 projectile 场景启用 `expect_replicas`。hitscan `combat`、默认 off、其它 raw 客户端模式不初始化 receiver，也不要求 BRPJ。

启用后，`combat_done`/`combat_expect` 除既有健康、伤害、SHOT、DEATH 外，还要求：

- receiver spawned 等于当前预期 SHOT 数。
- receiver retired 等于当前预期 SHOT 数。
- stale/rejected/overloaded 全为零。
- store active_count 为零；最后一条 RETIRE 未处理前不能提前完成。

首 SHOT 等待还要验证对应 SPAWN 已存在且字段/transaction 匹配。重复开火请求不得增加 spawned/retired。健康/伤害/death、delayed_hits、quiet_frames 和 duplicates_sent 的现有断言不弱化。

客户端现有报告行尾追加：

```text
projectile_spawned=<u64> projectile_retired=<u64> projectile_stale=<u64>
projectile_rejected=<u64> projectile_overloaded=<u64> projectile_active=<u32>
```

所有值来自真实 receiver stats 和 store active_count。最终实测：

| 场景 | accepted | spawned | retired | stale/rejected/overloaded | active | 服务端 BRPJ sent/failed |
|---|---:|---:|---:|---:|---:|---:|
| combat-projectile | 16 | 16 | 16 | 0 | 0 | 32 / 0 |
| combat-projectile-drop | 21 | 21 | 21 | 0 | 0 | 42 / 0 |

两者 `protocol_errors=0`。原报告前缀、服务端既有统计和战斗/伤害/死亡、重复请求、离线 non-network trace 断言均保持并通过。CTest driver 同时检查客户端新字段与服务端新计数，不仅凭进程退出或旧字段判 GREEN。

## 7. TDD、故障注入与完整门禁

先修改独立客户端和两条 driver，使其在未接线的生产 core_app 上真实 RED。至少取得：没有 SPAWN 导致首 SHOT/完成条件失败，以及服务端缺少新计数。不能因为旧 BRCE 场景仍通过就误判新测试有效。

然后实现 core_app 回调和 trace 字段，重跑两条真实回路至 GREEN。保留实际日志中的战斗值和新增计数。

至少执行三项生产变异：

1. core_app 不设置 `emit_projectile`：真实回路无 BRPJ，必须 RED。
2. core_app 回调跳过 RETIRE：客户端最终 active 非零/retired 不足，必须 RED。
3. 在 `BreakCombatSession::complete_projectile` 中把 `emit_projectile_retire` 移到 `emit_impact` 前：RETIRE 先于匹配 DAMAGE/可选 DEATH，真实回路必须 RED；最终生产顺序保持不变。

每项精确恢复后重跑 GREEN。已有 codec、store、Session producer/publisher 和 receiver 变异记录不回溯冒充本真实回路变异。

Tasks 1–2 的实际证据为：

- 未接线 core_app 上两条真实回路均因缺 BRPJ 在首 SHOT 关联处 RED，2/2 FAILED（24.10 秒）；实现后两条均 GREEN（23.24 秒）。
- 主实现 focused 复验为 **9/9 PASS（23.22 秒）**；controller 独立观察同一 focused 集合为 **9/9 PASS（22.89 秒）**。hitscan/default-off 不配置 producer、不初始化 receiver、不产生 BRPJ，两个新生产计数均为零。
- 省略 core_app 回调与跳过 RETIRE 两项生产变异均使两条真实回路 RED；精确恢复后分别为 **2/2 PASS（23.23 秒）** 和 **2/2 PASS（23.08 秒）**。
- 新 parity id 为 `CRY-NETWORK-PROJECTILE-LOOPBACK-001`，证据仅为 **source-derived + unit + real production-server/independent-client loopback**。旧 SPAWN/SESSION/RECEIVE 条目的证据等级不回溯提升。

Task 3 的 whole-branch 最终评审已完成，RETIRE 前置顺序与 hitscan 计数发现由 `bd6ba271cbcf9df4e141d37c7a229be74b6eb38a` 修复并通过 scoped 复审，无开放发现。实际门禁为 focused **12/12**（23.14 秒）、全部 fuzz **36/36**（6.70 秒）、ASan+UBSan/LSan **8/8**（24.30 秒，含两条真实回路），无 sanitizer/leak 诊断；TSan receiver **10/10**、Session **35/35**、BRPJ **10/10**。完整普通构建和显式 fuzz target 成功；未过滤 CTest 实测 **653 项 = 649 PASS + 4 个既有条件 SKIP + 0 FAIL**（365.80 秒），门禁链退出码为 0。no-tests `core_app` 在全量前后构建成功，仓库合同 **3/3**（3.55 秒）。本切片没有新增 CTest；这些是本切片的实际 Linux 本机结果，不是动态 Cry、跨机或实体平台证据。首轮验证提交 `aafc1ba113495a783349663e978b49e0938c8c1e` 的三项最终 HEAD 合同实测 **3/3 PASS**（175.63 秒），远端由 `b4054a1a886561f731bc710dcfab3ac483726140` fast-forward 到该提交。首轮 Actions 为空、PR 为 `[]`，CI 为 NOT RUN。最终状态提交不自引用其 SHA，其合同与最终完整 SHA 由实际命令输出和交付回复确认。

完整验证包括：

- 新/既有 receiver、Session、registry、BRCE、core_app combat/net transport、两条真实回路、公共 C++20 和 CI 执行语义。
- 全部 fuzz、no-tests `core_app`、适用 ASan+UBSan/LSan（含这两条真实回路）及适用 TSan 直接库测试。
- 完整普通构建、显式 fuzz target、未过滤 CTest、仓库合同和 `git diff --check`。
- 不新增 CTest 时推导总数仍为 **653 = 649 PASS + 4 个既有 SKIP + 0 FAIL**，以实际输出为准；不得把旧 BRCE 回路通过冒充 BRPJ 验收。

独立 whole-branch 评审检查生产默认行为、真实 socket 证据、manager 适配是否被误称生产客户端、字段/顺序、完成条件、生命周期、测试是否假绿和文档边界。

最终 HEAD 重跑 crash/compat/CTest 配置合同；远端仍是祖先时才 fast-forward 推送，核对完整 SHA、Actions 和 PR，不强推、不合入 master。

## 8. 后续分解

1. 将 receiver/store 纳入正式生产客户端的 Session 生命周期，处理连接关闭、重连和关卡重建。
2. 只读远端实体/表现映射与资源/实体类。
3. 位置/物理状态复制、校正、预测和完整远端 Launch。
4. 完整弹药类型、动态 Cry 差分、跨机和实体平台验收。

这些后续不属于本切片完成范围，长期 CryENGINE parity 继续 active。

## 9. 自动模式决策记录

- 用户持续目标与连续继续指令授权推进真实 core_app 回路；自动模式下不暂停等待额外选项或确认。
- 选择现有真实服务端与独立客户端，是因为它们已经提供 TLS/AUTH-v2 和可复用生产路径；不新建第二套 transport。
- 无需视觉辅助；本设计没有需要浏览器展示的选择。
- 保留现有外部管理 `.worktrees/cryengine-projectile-remote` detached HEAD，不移动原 worktree、不改写已推送历史。
