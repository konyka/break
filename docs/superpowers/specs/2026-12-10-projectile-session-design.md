# BRPJ 战斗 Session 生产事件与显式发布设计

日期：2026-12-10

状态：Tasks 1–3 实现、整分支独立评审及 Task 4 完整本地门禁均已完成；一个 OVERLOAD-only 测试敏感性 Minor 被明确判为可延后。首轮验证提交已 fast-forward 到指定远端分支；最终状态提交不预写其自身 SHA。当前只允许 source-derived、unit 与 Snowflake outbound queue 证据，不是客户端、远端 Launch 或完整 CryENGINE 完成声明。

## 1. 当前事实与目标

当前基线为 `934f6e510fdadaf82e50193e1dffd03b8a62cbe1`。已有：

- BRPJ/v1 固定 88 字节 canonical codec 与 focused/test-only 的 `break_projectile_replica` 存储。
- `BreakCombatSession` 的权威弹丸发射、首次碰撞、伤害/死亡和 IMPACT/BLOCKED/EXPIRED 完成原因。
- BRCE 的 SHOT/DAMAGE/DEATH 事件、单 Session 递增 `next_event_id`、core_app 回调及 `break_combat_session_publish[_all]`。
- 经 `break_net_reactor_send` 使用 Snowflake 的 outbound FIFO；`SnowConnectionSend`/`SnowNetThreadSend` 属于固定 pin 的既有适配器路径。

缺口是权威弹丸已存在，但 Session 不产生 BRPJ，默认 registry 也没有该消息定义。仅创建镜像库不会让远端收到任何弹丸出生/退役记录。

本切片交付：

1. `BreakCombatSession` 的可选、强类型 BRPJ 生产回调。
2. 成功弹丸发射与正常完成的字段映射、事件编号和回调顺序。
3. 单接收者/全部已打开接收者的显式 BRPJ 发布入口，复用现有 Snowflake reactor。
4. 默认 registry 的 AUTHENTICATED BRPJ/v1 定义，以及直接测试、既有 C++20 公共头合同和完整回归。

本切片不交付：core_app 自动接线、BRPJ 接收 handler、客户端 store 生命周期、远端实体/表现、位置或物理状态复制、客户端预测、远端 Launch、跨机或实体平台验收。

## 2. 固定参考与事实边界

参考根目录：

```text
/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code
```

- `Game/GameDll/Projectile.cpp:625-653`：`Launch(pos, dir, velocity, speedScale)` 保存初始位置、原始方向和继承速度。
- 同文件 `:1292-1335`：spawn info 保存 hostId、ownerId、weaponId、pos、dir、vel。
- 同文件 `:1286-1289`：`PostRemoteSpawn()` 的源码文本实际调用 `Launch(m_initial_pos, m_initial_vel, m_initial_dir)`；第二、第三实参的顺序不能按字段名自行改写。本切片不执行远端 Launch，只记录这个后续 parity 约束。
- 同文件 `:694-725`：`Destroy()` 幂等并执行资源清理/实体移除；它没有提供 Break 的 event id 或 BRPJ 字节协议。
- `Game/GameDll/WeaponSystem.cpp:346-405`：服务端、预测与远端出生有不同职责。

BRPJ 的 event id、level generation、退役枚举和显式 publisher 是 Break 的传输设计，不冒充 Cry 原始协议字段。Cry 完整网络对象创建、aspect 序列化和 Launch 行为仍需后续独立验收。

Snowflake 保持 `/home/timeshift/opensource/snowflake` pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，直接使用既有 adapter 调用，不修改或复制其源码，不另写 UDP/TCP 重传或连接队列。

## 3. 方案比较

### 采用：独立回调与显式 publisher

在 `BreakCombatSessionConfig` 增加独立 BRPJ 回调；在 `BreakCombatSession` 增加 `publish_projectile` 与 `publish_projectile_all`。未配置回调时完全不产生 BRPJ，也不推进额外 event id。core_app 可在后续接收路径就绪后复用同一发布边界。

优点：BRCE 字节和默认行为不变；发送目标、背压和接收生命周期不被隐藏；可用真实 reactor 的 test-only outbound 观察口验证 canonical 字节和失败结果。代价：本切片仍不是端到端远端实体回路。

### 不采用：Session 隐式自动广播

虽然接线少，但会绕过 core_app 现有 `runtime_emit` 发布边界；当前独立客户端没有 BRPJ handler，自动发送会把不支持的消息变成 Session handler failure/关闭风险。不能把队列接受当作客户端已应用。

### 不采用：扩展 BRCE 事件携带弹丸

BRCE/v1 固定 80 字节及既有 golden 不变。DAMAGE transaction 与 projectile id 虽可能数值相同，但语义不同，不能复用无关字段或改变 SHOT 的布局。

## 4. 公共接口与所有权

`break_combat_session.h` 包含既有 `break_projectile_replica.h`，新增：

```c
typedef void (*BreakCombatSessionProjectileEmitFn)(
    void *user, const BreakProjectileReplicaEvent *event);

typedef struct BreakCombatSessionConfig {
    /* 既有字段保持原位。 */
    BreakCombatSessionProjectileEmitFn emit_projectile;
    void *emit_projectile_user;
} BreakCombatSessionConfig;

BreakNetSendResult break_combat_session_publish_projectile(
    BreakCombatSession *session, BreakConnectionKey recipient,
    const BreakProjectileReplicaEvent *event);
u32 break_combat_session_publish_projectile_all(
    BreakCombatSession *session, const BreakProjectileReplicaEvent *event);
```

实际字段追加到现有 config 尾部，不重排既有字段。回调和 user 指针均为 borrowed，回调只在 Session 的 logic-thread pump/advance 内同步执行；事件指针只在回调期间有效，需要保留时必须复制。回调没有返回值，与既有 BRCE emit 一致；发送结果由 publisher 和统计反映。

`BreakCombatSessionStats` 尾部增加独立的 `projectile_events_sent` 与 `projectile_send_failed`。既有 `events_sent`/`send_failed` 继续只统计 BRCE，避免改变既有遥测含义。publisher 每次成功排队增加前者，每次 reactor 拒绝增加后者；参数、canonical、代或接收者校验失败不进入发送统计。

`break_combat` 在 `BREAK_ENABLE_SNOWFLAKE` 时链接既有 `break_projectile_replica`。不新增依赖，不改变非 Snowflake 的 BRCE wire-only 构建范围。既有公共 C++20 测试继续直接包含 Session 与 projectile 头。

## 5. 事件生成、编号与顺序

### 5.1 编号

BRPJ 与 BRCE 共用 `BreakCombatSession::next_event_id`。每次准备发出一个已启用类型的事件时，沿用既有“检查 `UINT64_MAX`，随后递增”的规则，不回绕、不在换代时重置。BRPJ 接收 store 只要求严格递增，因此 BRCE 消耗编号造成的间隔是合法的。

未配置 `emit_projectile` 时不为 BRPJ 分配编号，既有 BRCE 的 event id 逐项保持不变。配置后，BRPJ 的插入会改变同一 Session 后续 BRCE 的编号，这是统一的跨流顺序，不是两个独立计数器。

本切片沿用现有计数上限行为，不新增续档、计数注入或回绕恢复。达到上限时不能生成 event id=0 或重复事件；既有权威弹丸处理不因通知计数耗尽而回滚。

### 5.2 SPAWN

只有请求通过既有校验、容量检查、可信继承速度回调和 `break_kernel_projectile_fire` 成功，并完成 pending/accepted 提交后，才发出 SPAWN。非法请求、重复/乱序请求、容量满、速度失败或发射失败均不产生 BRPJ。

字段严格来自同一次已接受发射：

- `kind=SPAWN`、`retirement=NONE`、`flags=0`。
- `event_id` 来自共享计数器；`projectile_id=shot.fire.sequence`。
- `level_generation=session->level_generation`。
- `owner_id=slot->shooter_id`，即打开连接时绑定的持久射手身份。
- `host_id=0`，因为当前配置没有宿主身份，不能伪造。
- `weapon_id=shot.fire.weapon_id`。
- `initial_position=request.origin`、`initial_direction=request.direction`，方向不做归一化替换。
- `inherited_velocity` 是本次实际传入 projectile domain 的可信向量，不重新读取可能变化的宿主状态。

回调顺序为 `BRPJ SPAWN -> BRCE SHOT`。无弹丸的 hitscan 路径不产生 BRPJ。

### 5.3 RETIRE

正常完成回调将 IMPACT、BLOCKED、EXPIRED 分别映射为同名 BRPJ retirement。RETIRE 只含 event id、projectile id、level generation、kind 和 retirement，其余字段全部为零，沿用 canonical 约束。

IMPACT 的既有有效命中先产生 DAMAGE，若死亡再产生 DEATH，最后产生 RETIRE：

```text
BRPJ SPAWN -> BRCE SHOT -> BRCE DAMAGE -> [BRCE DEATH] -> BRPJ RETIRE
```

BLOCKED/EXPIRED 不伪造伤害，RETIRE 是该次完成新增的最后一个事件。无效 IMPACT 数据继续走既有 `projectile_errors` 路径，不伪造一个看似正常的 RETIRE，也不顺手改变既有 pending 错误语义。

回调保持 pump/advance 的重入拒绝。连接 close 不会取消权威弹丸或其原始 owner 上下文；publish_all 只发送给当时仍打开的 slot。rebaseline 清除旧代 pending/domain，但不制造一批 RETIRE，共享 event 高水位保留。Session 的 projectile id 仍来自 `shot.fire.sequence`：同一 kernel 换代继续递增，只有实际替换新 kernel/system 时才可从 1 开始，不得清零既有 `fire_sequence`。接收 store 的显式 rebaseline 允许新代 id 从 1 开始；接收方换代需要后续显式接线。

## 6. Registry 与 Snowflake 发布

默认 registry 追加：

```text
message id        = 0x4023
minimum/maximum   = 1/1
payload limit     = BREAK_PROJECTILE_WIRE_BYTES (88)
phase             = AUTHENTICATED
duplicate policy  = IDEMPOTENT
```

registry 实现直接使用 projectile 公共头的字节常量，避免第二份漂移的数值。定义计数在非 crypto/crypto 构建分别由 36/39 增至 37/40，并同步既有 `test_break_session` 与 `test_core_app_net_transport` 数量断言。既有 AUTH、BRCE 和其它消息定义不变。

`payload_limit` 是 envelope 的**上限**，不是精确长度或最小长度。既有 envelope 对 87 字节的接受不代表接受一个有效 BRPJ；`break_projectile_replica_decode` 仍对固定 golden 的每个 0..87 截断和 89 字节尾随返回失败。不得为了 registry 测试给全局 envelope 增加 BRPJ 特例或改变其它消息的上限语义。

registry 的 IDEMPOTENT 只保留 Session 既有的 transport replay 策略；真正的 BRPJ 事件去重仍由后续接收方 store 的 event/projectile 高水位负责。本切片不在 `BreakCombatSession` 安装 BRPJ 接收 handler；已认证但无 handler 的入站消息仍服从现有 Session 失败语义。

publisher 先用真实 BRPJ encoder 编码局部 88 字节缓冲，再调用：

```c
break_net_reactor_send(reactor, recipient,
    BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA,
    BREAK_PROJECTILE_WIRE_VERSION, bytes, sizeof(bytes));
```

NULL、未知/未打开 recipient、错误 level、非法或非 canonical 事件均返回 `BREAK_NET_SEND_INVALID`，不得入队。publish_all 遍历当前已打开 slot；单连接 OVERLOAD/CLOSED 不阻断其它接收者。

`BREAK_NET_SEND_OK` 仅表示既有 Snowflake outbound queue 接受并拥有消息副本，不表示 socket 已写、对端已确认或远端 store 已应用。本切片不新增应用层 ACK、重试队列或跨连接共享 store，也不能声称 Cry 的可靠 aspect 语义已复刻。

## 7. TDD 与对抗验证

所有新生产行为先取得真实 RED；缺 API 编译/链接 RED 后，最小兼容桩必须再产生行为 RED。不得只修改旧断言来制造通过。

直接测试至少覆盖：

1. 未配置回调时所有既有 Session/BRCE 测试、golden、编号和计数保持原结果。
2. SPAWN 的每个字段、原始方向、实际继承速度、owner/host/weapon/level 与共享 event id；SPAWN 严格先于 SHOT。
3. IMPACT 的 DAMAGE/DEATH/RETIRE 顺序，BLOCKED/EXPIRED 的零负载 canonical RETIRE；同一完成不重复发出。
4. 非法、重复、满容量、速度失败及无弹丸路径不产生 BRPJ；连接关闭/重用不改变原弹丸 owner。
5. rebaseline 清旧 pending、保留共享 event 高水位并允许新代 projectile id；不伪造旧代 RETIRE。
6. BRPJ emit 回调中的 pump/advance 重入被拒绝。
7. 默认 registry 的 id、v1、88 字节上限、AUTHENTICATED、IDEMPOTENT；envelope 只负责版本和上限，既有 BRPJ codec 继续拒绝全部 0..87 截断、89 尾随及错误内部版本，既有 BRCE golden 不变。
8. 真实 `BreakNetReactor` 的 outbound queue 中，单播/广播的接收者、message id、version、88 字节 canonical payload 和 decode 后逐字段一致。
9. 未知接收者、错误代、非法事件、CLOSED 和 OVERLOAD；新发送/失败统计与既有 BRCE 统计互不混算。

临时变异至少包括：交换 SPAWN 的 dir/vel、把 SPAWN 放到 SHOT 后、在 DEATH 前 RETIRE、重复 RETIRE、换代重置 event 高水位、publisher 接受尾随/非 canonical 输入、错误 receiver 或错误统计。每项必须实际 RED，精确恢复后 GREEN。

既有 `test_break_projectile_replica` 与全部 fuzz 保持通过；本切片复用现有 Session、registry、C++20 和 core_app 合同测试目标，不新增不受 CI 管理的可执行文件。若只修改现有测试目标，CTest 注册总数应保持 652，但最终以实际输出为准。

## 8. 完整门禁、文档和交付

- 构建并运行 Session、BRPJ、registry、BRCE、core_app combat/net transport/net client、公共 C++20 和 CI 执行语义 focused 集合。
- 运行全部 fuzz、no-tests `core_app`、适用 ASan+UBSan/LSan 与 TSan 直接库测试；不能把直接库 TSan 外推为全进程 Lua/core_app TSan。
- 完整普通构建、显式 fuzz target 构建、未过滤 CTest、`git diff --check`，记录实际 PASS/SKIP/FAIL 和诊断。
- 独立评审关注编号跨流顺序、失败原子性、原始字段、pending/close/rebaseline、重入、registry/backpressure、是否把 queue 误写成远端应用。
- 更新 `items_weapons.md`、`online_session_network.md`、`core_app_integration.md`、`cryengine_parity.md`、`missing_capabilities.md`、`Implementation_Status.md` 以及本规格/计划。
- 新 parity id 为 `CRY-NETWORK-PROJECTILE-SESSION-001`，只允许 source-derived + unit + Snowflake outbound queue。没有 socket loopback、客户端应用或动态 Cry 参考证据就不得添加相应标签。
- 对最终 HEAD 运行 crash build、contract compat、CTest config 合同；远端仍是祖先时才 fast-forward 推送并核对完整 SHA、Actions 和 PR。不强推、不合入 master。

## 9. 后续分解

1. 单连接 BRPJ 接收 handler、store 所有权、代切换与恶意/乱序/重复事件处理。
2. core_app 服务端 producer 回调与独立/生产客户端接收接线，以及真实 Snowflake socket loopback。
3. 只读远端实体/表现映射、资源/实体类、位置/物理复制和远端 Launch；届时必须单独决定并验证参考 `PostRemoteSpawn()` 的实际实参顺序。
4. 客户端预测、完整弹药类型、跨机与实体平台验收。

这些后续不属于本切片完成范围，长期 CryENGINE parity 继续 active。

## 10. 自动模式决策记录

- 用户持续目标与连续继续指令授权在最大缺口上推进；自动模式下不暂停等待额外选项或确认。
- 选择独立回调/显式 publisher，是因为它能先取得真实 Session 与 Snowflake 队列证据，同时不让现有无 BRPJ handler 的客户端受到隐式流量影响。
- 无需视觉辅助；本设计是协议、状态与测试约束，没有需要浏览器展示的选择。
- 继续在现有外部管理 `.worktrees/cryengine-projectile-remote` detached HEAD 上提交小步 TDD 记录，不移动原 worktree 或改写已推送历史。


## 11. Tasks 1–3 实现同步（2026-12-10）

实现已经由 `584c0b22659e7fe3f8ee37dac234cd4db3d6b675`、`4eed466b4605f01f53233951e72795f57f2ed052`、`4692843623258dd62c5e35a0b672e4b418c3e2c1` 落地；本节把 §4–6 从待实现设计更新为当前行为记录，不扩大交付范围。

- 可选 typed 回调及 borrowed 生命周期、共享 event 高水位、成功发射后的 SPAWN→SHOT、有效 IMPACT 的 DAMAGE→可选 DEATH→RETIRE、BLOCKED/EXPIRED 的无伤害 RETIRE、零扩展负载和单次完成均已由统一轨迹覆盖。未配置回调时不消耗 BRPJ event id，既有 BRCE 编号/统计保持兼容；typed 回调中的 nested pump/advance 被拒绝。
- close/key reuse 保留 SPAWN 原 owner 与延迟 BRCE DAMAGE 原 source，不产生额外 RETIRE。rebaseline 清旧 pending/domain、保留 Session event 高水位且不补发旧代 RETIRE。同 kernel 的 projectile id 继续 1→2；替换新 kernel/system 可从 1 重启，两种场景的后续 SPAWN/SHOT event id 均为 3/4。
- 默认 registry 已有 0x4023/v1、88 字节上限、AUTHENTICATED、IDEMPOTENT 定义，crypto 开/关数量为 40/37；没有内置 BRPJ receive handler。显式 publisher 使用真实 canonical encoder 和既有 Snowflake reactor，广播只遍历当前已打开 slot，并隔离 CLOSED/OVERLOAD。独立 `projectile_events_sent/projectile_send_failed` 不与 BRCE 统计混算，queue OK 不代表 peer application。
- `break_combat` 在 Snowflake 构建中已链接 `break_projectile_replica`，但 core_app 尚未设置 `emit_projectile`，不会自动产生新流量。这一生产链接不等于 core_app 自动接线，也不交付接收、store 生命周期、远端实体/表现、位置/物理复制、预测或远端 Launch。

任务报告中的最终 focused 结果为：Task 1 CTest **5/5（7.11 秒）**；Task 2 Session **33/33**、CTest **3/3（0.02 秒）**；Task 3 Session **35/35**、CTest **4/4（0.02 秒）**。这些不是 Task 4 全量结果。`CRY-NETWORK-PROJECTILE-SESSION-001` 只具有 **source-derived + unit + Snowflake outbound queue** 证据；没有 socket loopback、动态 Cry、跨机、实体平台或 native/CI 通过结论。

Task 4 的整分支独立评审已通过，无 Critical/Important；唯一 OVERLOAD-only 测试敏感性 Minor 被明确判为可延后。第一阶段实测为 focused **10/10**（23.28 秒）、全部 fuzz **36/36**（6.58 秒）、ASan+UBSan/LSan **5/5**（0.04 秒）、TSan Session **35/35** 与 BRPJ **10/10**，no-tests `core_app` 构建成功且无 sanitizer 诊断。完整普通构建和未过滤回归已实测 **652 项 = 648 PASS + 4 个既有条件 SKIP + 0 FAIL**（371.19 秒）；no-tests 在全量后再次构建成功，仓库合同 **3/3**。首轮验证提交 `1d2bb0b9b518ca434eb3315d160ab09500f050eb` 的三项最终 HEAD 合同实测 **3/3 PASS**（188.26 秒），远端由 `934f6e510fdadaf82e50193e1dffd03b8a62cbe1` fast-forward 到该提交。首轮 Actions 查询为空、PR 为 `[]`，CI 为 **NOT RUN** 而非 PASS。最终状态提交不自引用其 SHA；其合同、fast-forward 和最终完整 SHA 由实际命令输出及交付回复确认。Cry `PostRemoteSpawn()` 仍按源码实际顺序 `Launch(m_initial_pos, m_initial_vel, m_initial_dir)` 记录；该观察是未来远端 Launch 的约束，不是字段复制已经等于 Launch 的证据。
