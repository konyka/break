# 生产 core_app --connect 的 BRCE 权威战斗镜像设计

日期：2026-12-11

状态：Tasks 1–2、最终评审修复和 Task 3 本地 final-code 门禁已有实际记录，见 §10–11；验证提交后的最终 HEAD 合同、完整 SHA 和实际输出由 Task 3 report 在该 HEAD 上记录，不在文档提交中预写自身结果。本文件只覆盖正式生产客户端对 canonical BRCE 的接收、幂等、只读战斗镜像和换代。生产客户端 BRCF 开火、战斗 Aspect 接收、远端 Actor 画面及完整 CryENGINE parity 不在本切片内。首轮 Step 5 已完成：远端从 `43de64387f87d25472bc015b1fc468e9df2ad92d` 普通 fast-forward 到 `201271a53977d30eab8b2783689c8d4ec8f166d8`，post-push `ls-remote` 一致；CI NOT RUN（无 Actions 行）、PR=`[]`，无强推或 master 合并。Step 6 的最终状态提交不预写自身 SHA，须在其实际 HEAD 重跑三项合同后再由 controller fast-forward；该后续交付 PENDING，本文件不是最终远端交付声明。

## 1. 目标、基线与证据边界

长期目标仍是逐项接近 **CryENGINE v3.1.2 Build 1742** 的可观察行为。该目标必须分解成有独立参考、TDD、验证和交付证据的切片；本切片通过不等于整个目标完成。

设计时 Break 基线和 `origin/cryengine-behavior-parity` 均为 `43de64387f87d25472bc015b1fc468e9df2ad92d`。工作树是 `/home/timeshift/opensource/break/.worktrees/cryengine-projectile-remote`。Snowflake 直接使用 `/home/timeshift/opensource/snowflake`，固定 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`；不复制、重写或修改其网络实现，也不改变 pin 校验。Snowflake 工作树已有的未跟踪内容不属于本切片，不得清理。

本切片目标是：

1. 正式 `core_app --connect` 不再静默丢弃合法 BRCE。
2. 客户端以严格、原子、可查询的只读镜像消费服务端权威 SHOT、DAMAGE、DEATH、REVIVE，不自行裁决命中或伤害。
3. 同连接换代不保留旧代健康/死亡有效性，跨代事件高水位不复用。
4. 直接测试、canonical 测试对端到生产 CLI、既有真实生产服务端到生产客户端回路分别提供不混淆的证据。

本设计阶段的源码和文档检查是只读调查，没有把前序测试结果转记为本切片结果。

## 2. 已核实的现状与 Cry 参考

### 2.1 Break 现状

- `break_combat_wire.{h,c}` 已提供 80 字节 BRCE/v1 严格 canonical 编解码。kind 为 SHOT/DAMAGE/DEATH/REVIVE；level、event id、source 必须非零，非 SHOT 的 target 必须非零。
- `BreakCombatSession` 在服务端生成事件。即时命中在权威伤害后产生 SHOT，生命实际变化时产生 DAMAGE，跨越死亡阈值时再产生 DEATH；点弹丸首发先产生 SHOT，后续命中才产生 DAMAGE/DEATH。BRCE 与 BRPJ 共用单调 event id。
- `core_app_combat.c::runtime_write_aspect` 另把权威健康和 dead bit 写入 Aspect；`runtime_emit` 发布 BRCE。Aspect 写回与 BRCE 通知不是同一 wire。
- 设计调查时 `core_app_remote.c::remote_dispatch` 只有 welcome 拒绝、CSNP、BRPJ、BRWD 和 clock 分支，没有 BRCE 或战斗 Aspect 接收，`CoreAppRemoteStats` 也没有战斗事件、健康或死亡字段。这是本切片实施前的历史基线；当前 BRCE 接收与统计见 §10，战斗 Aspect 接收仍未交付。
- 正式 remote 客户端不创建本地权威 `CoreApp`、物理 World、Actor 或 combat kernel。当前生产 core_app  combat 回路使用两个既有 Actor；两个连接共享 User 的既有拓扑不是通用多人身份模型。
- `test_core_app_net_client.c::combat_process` 已在独立测试客户端中处理 BRCE/Aspect，但其手写状态和高水位不是正式生产客户端能力，也不是本切片可直接冒充的生产证据。
- 既有三进程 projectile 回路已经同时运行生产 core_app 服务端、正式 `core_app --connect` 接收端和独立 fire-only 触发端。设计时生产接收端只应用 BRPJ、忽略 BRCE；该历史缺口现已由 Tasks 1–2 收窄。当前拓扑已证明真实生产服务端产生的 SHOT/DAMAGE 到达正式客户端，但未证明生产服务端 DEATH/REVIVE。
- `BreakProjectileSession` 的 receiver 语义、World 呈现和 Snowflake TLS/AUTH-v2 已存在；本切片不重写它们。

### 2.2 参考源码职责

参考树根为 `/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code`。

- `Game/GameDll/WeaponClientServer.cpp:134-164,499-504`：本地客户端向服务端请求射击；远端客户端的 `ClShoot` 调用 `NetShoot` 消费射击表现，而不是由远端客户端授予伤害。
- `Game/GameDll/Actor.cpp:3416-3430,3474-3480`：`NetKill`/`NetSimpleKill` 在客户端驱动死亡状态与相关表现；参考 `ClKill`/`ClSimpleKill` 是 reliable-ordered 客户端 RMI。
- `Game/GameDll/Player.cpp:3411-3513,3853-3864`：`SetHealth` 后标记 `ASPECT_HEALTH`；`CPlayer::NetSerialize` 在该 aspect 中序列化生命。
- `Game/GameDll/Actor.cpp:1554-1560` 的通用 `FullSerialize` 明确排除网络 target，不能误引为角色生命的网络序列化实现。

这些源码只支持权威职责、事件用途及状态复制的方向。BRCE 字段、固定两 Actor 绑定、事件高水位、本地只读 DTO、trace 和测试拓扑都是 Break 的设计，不是 Cry 原始协议或动态 differential 证据。参考引擎动态运行仍为 NOT RUN。

## 3. 方案比较与决策

### 采用：窄边界 BRCE 镜像 + remote 宿主接线

新增应用内部 `core_app_remote_combat` 小组件。它只依赖既有 combat 类型和 runtime 类型，不创建 socket、不拥有 World/kernel、不调用伤害或复活命令。组件负责新事件准入、最新事件幂等、事件/生命/死亡状态和显式换代；`CoreAppRemoteClient` 负责真实 envelope、canonical decode、CSNP 时序、trace 和公开只读查询。

优点是可以不经过网络直接验证状态机和失败原子性，同时由实际 CLI 验证生产接线；协议、镜像和 Snowflake 生命周期保持分离。代价是增加一个小模块和公开只读 DTO，而不是继续把所有分支塞入已经较大的 `core_app_remote.c`。

### 不采用：全部逻辑直接塞入 remote_dispatch

该方案文件较少，但 wire 校验、身份准入、重放比较、生命状态、死亡边沿和换代会纠缠在同一个宿主函数中，无法独立取得细粒度 TDD 证据，也更容易在失败路径留下部分提交。

### 不采用：本切片同时接入 BRCF、BRCE 和 Aspect

这会同时引入客户端开火入口、请求序号/预测句柄、Aspect schema/store/bridge、BRCE 与 Aspect 的不同到达时序以及远端表现生命周期。它不能作为单一可审查切片。本切片也不选择“只记录 BRCE、完全依赖 Aspect 改健康”，因为正式客户端当前连 Aspect 接收也没有，且那样仍不消费 DAMAGE/DEATH 事件。

自动模式下不调用提问工具；连续继续指令用于推进已经展示的推荐方向。书面规格仍需复核后才能进入实施计划，不把该推进记录描述为逐行规格评审。

## 4. 组件与身份边界

### 4.1 BRCE 镜像

`CoreAppRemoteClient` 以值拥有固定容量的 combat 镜像，不为热路径事件分配内存。私有头可以暴露具体存储给宿主和直接测试；对外只暴露不可变查询结果，不暴露内部存储或写入口。

当前身份合同明确限于既有 core_app combat 夹具：

- source 是既有 User 对应的持久网络 id；
- target 是既有 Chaser 对应的持久网络 id；
- 两个 id 从现有固定 Aspect handle 1/2 经 `break_aspect_aoi_id` 语义取得，不把 ECS 局部 Entity index 当作持久网络 id；
- SHOT 必须来自 source，target 只能是 0 或该夹具 target；DAMAGE/DEATH/REVIVE 必须来自 source 并指向 target；
- 其它身份在本切片中拒绝，不声称通用多人、NPC 或跨 World 身份路由已经交付。

镜像只保存观察结果。没有有效当前代健康时，查询必须返回 `valid=false`，而不是默认构造 100 或沿用旧代数值。

### 4.2 公开只读观察面

`CoreAppRemoteStats` 只在尾部追加字段，不改变既有字段的顺序和含义：

```c
u64 combat_shots;
u64 combat_damage_events;
u64 combat_death_events;
u64 combat_revive_events;
u64 combat_duplicates;
u64 combat_event_highwater;
u64 combat_target;
u64 combat_health_level;
i32 combat_health;
u32 combat_dead;
u32 combat_health_valid;
```

前六项是连接生命周期内的真实诊断计数/高水位。只有当前代健康有效时，`combat_target` 才是该健康所属的固定 target id；没有当前代有效健康时，`combat_target=0`、`combat_health_level=0`、`combat_health=0`、`combat_dead=0`、`combat_health_valid=0`。有有效健康时，target/level/health/dead 都来自最近一次已提交权威结果，valid=1。计数不是从预期值硬编码。

另提供按持久 target id 查询当前镜像的只读 API，返回包含 `valid`、level、health、dead 和 transaction 的值拷贝。未知 id 或不存在的客户端返回失败；`valid=false` 与“未知身份”必须可区分。既有“初始 stats 全零”自测自然覆盖新增字段，不为初始 stats 编造目标或生命。固定 target id 是私有身份配置，可通过直接测试的合法事件证明，不要求初始公开统计非零。

最终 `network_client_stats` 在原字段后按上述顺序追加对应文本字段。已有只匹配旧前缀的断言应保持有效，并追加精确的新战斗断言；不能靠删除旧断言使新行为通过。

每个新接受事件写一条 `network_client_combat` trace，至少包含 kind、event id、level、transaction、source、target、weapon、应用后的健康和 dead/valid。相同最新事件的幂等重放只增加 duplicate 诊断，不重复发放业务事件 trace。trace 写失败沿用既有 post-commit fatal 语义，不回滚已经提交的镜像，也不计作协议错误。

## 5. 事件准入、幂等与状态迁移

### 5.1 通用顺序

remote 宿主收到 `BREAK_NET_MESSAGE_ID_COMBAT_EVENT` 后：

1. 必须已有非零 welcome session 和已接受的非零 CSNP level；否则增加一次 `protocol_errors` 并 REJECTED。
2. 要求 outer protocol version 等于 `BREAK_COMBAT_WIRE_VERSION`，调用既有 `break_combat_event_decode`；版本或 canonical decode 失败增加一次 `protocol_errors` 并返回 INVALID。
3. 要求事件 level 等于当前 `accepted_level`。旧 level 返回 STALE，未来或其它不匹配 level 返回 REJECTED；均增加一次 `protocol_errors`，不提交镜像。
4. 对 event id 和语义做完整预检。只有全部通过才一次性更新事件高水位、最近事件和对应业务状态。
5. 任一 dispatch 非 OK 继续沿用 `core_app_remote_step` 的 terminal failed 行为。协议错误只能在实际处理该错误的一层计一次，不能由镜像和宿主重复累计。

trace/公开 stats 错误不是对端协议错误，不增加 `protocol_errors`。target-limited run 返回不会 close 或 reset 镜像；destroy 只需清理值对象，不改变 TLS/socket/World/projectile 的既有销毁顺序。

### 5.2 event id 与重放

BRCE 与 BRPJ 共享编号，因此本接收器不能要求 BRCE 自身 event id 连续。

- 新事件必须 `event_id > combat_event_highwater`；只推进高水位，不根据差值补造事件。
- 若 `event_id == combat_event_highwater` 且全部 canonical 业务字段与最近接受事件相同，则幂等成功，`combat_duplicates++`，不改变健康、死亡、事件种类计数或最近业务状态。
- 相同 event id 但任一业务字段不同，以及任何低于高水位的重放，均拒绝；只有最新事件的完全相同重放获得上述有界幂等，不声称实现了完整历史去重缓存。
- 重放比较逐字段进行，不比较结构体 padding。换代后旧 level 即使等于最新 event id 也先按旧代拒绝，不能利用幂等绕过 level 门槛。

### 5.3 各 kind 的镜像语义

所有 kind 都要求非零 transaction。SHOT/DAMAGE/DEATH 的 weapon id 必须等于当前 core_app 武器 id 1；REVIVE 沿用权威领域结果的 `weapon_id=0`，不能被普通武器规则误拒绝。具体断言至少覆盖以下规则：

- **SHOT**：transaction 是开火请求序号，不是健康 transaction。只累计射击通知并保存诊断所需字段，不写 target 健康或最近健康 transaction，不把 SHOT 携带的 target 或 health 当作一次伤害提交。`prediction_handle` 仅观察，不确认预测或回滚。
- **DAMAGE**：目标当前代不能已经死亡；同代 transaction 必须高于该目标最近健康 transaction。首个观察到的伤害可建立健康基线，但结果必须低于当前 core_app 默认最大生命 100；已有同代健康时，新健康必须严格低于旧健康。健康可以非正，客户端原样采用服务端结果，不重新计算伤害量。DAMAGE 只提交健康，不自行把 dead 置位或增加死亡计数；死亡边沿仍由后续权威 DEATH 提供。
- **DEATH**：目标当前代不能已经死亡，事件健康必须非正，transaction 不得小于最近健康 transaction。若 transaction 等于最近健康 transaction，则最近健康来源必须是同代同 target 的 DAMAGE，且 DEATH 健康必须与其一致；更大 transaction 允许表示本切片尚未覆盖历史的独立权威死亡，但不增加 DAMAGE 计数。DEATH 采用事件健康、设置 dead，并只增加一次死亡事件计数。
- **REVIVE**：仅对当前代已死亡目标有效，transaction 必须严格高于最近健康 transaction，健康必须为正。采用该权威健康、清除 dead；不自行调用 `break_kernel_combat_revive`，也不修改 ECS Entity generation。
- 未列身份、非法 kind/flag、非有限命中字段、上述健康/事务规则失败均在提交前拒绝。wire 层已经拒绝的非法值不依赖镜像再次“修复”。

DAMAGE/DEATH 对同一 transaction 的关联检查只约束已观察的匹配前驱，不宣称本切片已交付 late-join 死亡历史、全部游戏规则或 Cry 的全部复活路径。当前生产 core_app 没有实际 REVIVE 发布回路；REVIVE 证据只来自直接测试和 canonical 测试对端，必须单独标注。

### 5.4 同连接换代

严格更高 CSNP 沿用现有顺序：先完成 World rebaseline 和既有 projectile receiver rebaseline，再执行 combat 镜像换代，成功后才提交新的 `accepted_level` 并 replay pending World。这里没有跨资源回滚；任一步失败都进入 terminal failed，不声称 World、BRPJ 和 BRCE 是一个事务。

成功的 combat 换代：

- 清当前代 target 健康有效位、health、dead 和最近健康 transaction；
- 保留固定身份、累计 kind/duplicate 计数、event 高水位和用于最新完全相同重放判断的最近事件；
- 使旧代事件在通用 level 门槛处失败；新代 transaction 可以从 1 重新开始，但新 event id 仍必须大于跨代高水位；
- 同代 CSNP 不重复清镜像；旧 CSNP 继续走既有 STALE 路径。

换代 trace 必须显示新 level 和 `health_valid=0`，不能把清状态写成权威 REVIVE，也不增加 revive 计数。

## 6. 错误矩阵与原子性

| 情况 | 结果 | 业务镜像 |
|---|---|---|
| welcome/首个非零 CSNP 前 BRCE | REJECTED，protocol error 恰好一次，最终 CLI 失败 | 不变，健康无效 |
| 错误 outer version、截断、尾随、非法 canonical 字段 | INVALID，protocol error 恰好一次 | 不变 |
| 旧 level 事件 | STALE，protocol error 恰好一次 | 不变 |
| 未来/其它不匹配 level、身份、事务或状态转换 | REJECTED，protocol error 恰好一次 | 不变 |
| 低于高水位或同号异内容 | REJECTED，protocol error 恰好一次 | 不变 |
| 最新事件完全相同重放 | OK，duplicate 恰好一次 | 不重复应用 |
| 合法新事件 | OK，提交一次并写诊断 | 原子更新 |
| 提交后的 trace 写失败 | FAILED，不增加协议错误 | 保留已提交状态 |

直接测试在失败前后逐字段比较完整镜像，证明高水位、最近事件、健康、dead、transaction 和业务计数均未部分改变。诊断 `protocol_errors` 属于宿主，不混入“业务镜像不变”的定义。

## 7. TDD 实施分解

每个行为遵循 RED → GREEN → REFACTOR。编译失败可说明开发进度，但不能代替生产行为 RED。每步保留实际命令、退出码和原始输出，测试不得放宽既有断言。

### Task 1：无网络镜像状态机

1. 添加 `test_core_app_remote_combat` 和最小可编译 API；旧/桩行为必须因合法 DAMAGE 等断言失败而 RED。
2. 覆盖 SHOT、首次和连续 DAMAGE、唯一 DEATH、匹配/不匹配前驱、死亡后 DAMAGE、REVIVE、非法身份/事务/健康。
3. 覆盖最新完全相同重放、同号异内容、低 id、BRCE 跳号、失败原子性、只读查询、同代保持和换代失效/新代事务重启。
4. 用既有 canonical encoder/decoder 生成输入，不复制 wire codec，不通过直接改内部存储制造成功。

### Task 2：canonical 测试对端到正式生产 CLI

1. 扩展 `test_core_app_remote_peer`，新增独立 combat 正常、首个 CSNP 前和同号异内容模式；使用真实 canonical encoder、TLS/AUTH-v2、CSNP、真实 World full/ACK 和 clock reply 屏障。
2. 新增 `test_core_app_network_remote_combat`，驱动实际 `core_app --connect --world-replication`，不新增生产测试后门，也不把 component driver 当作 CLI 证据。
3. 正常序列至少包括 level 1 SHOT、DAMAGE health=93、最新 DAMAGE 完全相同重放、致死 DAMAGE、唯一 DEATH、REVIVE、level 2 换代及新代 DAMAGE。精确检查顺序、计数、高水位、duplicate、健康和 dead/valid。
4. 早期与冲突重放用例必须由 launcher 观察生产 CLI 的预期非零退出，peer 正常结束、port 文件清理，且战斗业务状态保持最后正确值或全零。
5. 在生产仍忽略 BRCE 时，正常回路可以完成旧 World/clock 行为，但最终战斗事件/统计断言必须 RED；这是 qualifying production behavior RED。

### Task 3：生产宿主与真实生产服务端回路

1. 最小实现 remote canonical decode、镜像应用、换代、公开 stats/查询、trace 和 destroy 边界，使直接及 canonical CLI 测试转 GREEN。
2. 保留并加强既有三进程 projectile production、quiescent reload、inflight 测试。生产服务端和 fire-only 触发逻辑不变，正式生产客户端是唯一生产接收证据。
3. 单发模式要求正式客户端实际观察 BRCE SHOT event=2、DAMAGE event=3、health=93，最终 shots/damage/death/revive=1/1/0/0，高水位=3；BRPJ SPAWN/RETIRE 仍是 1/4。
4. reload 要求两代 SHOT/DAMAGE 都被应用，最终 shots/damage=2/2，高水位=7，新代健康=93；inflight 不允许旧代 DAMAGE，最终 shots/damage=2/1，高水位=5。观测到的 World applied/acks 仍不固定为某次调度数字。
5. 这些断言证明真实生产服务端到正式生产客户端的 SHOT/DAMAGE，不把 canonical-peer 的 DEATH/REVIVE 改写为真实生产服务端 DEATH/REVIVE 证据。

### Task 4：对抗、变异与独立评审

至少实际执行并精确恢复以下生产变异：

- 移除 BRCE dispatch/apply，真实 canonical 和生产服务端回路必须 RED；
- 接受旧代事件或换代时保留健康有效位，换代断言必须 RED；
- 不做最新完全相同事件比较而重复应用，duplicate 后伤害/死亡计数必须 RED；
- 允许新死亡绕过已死亡状态检查，重复新 id 的 DEATH 必须 RED；
- 若实际实现引入 transaction 检查，删除该检查的直接测试必须 RED。

每项用恢复前后哈希证明无残留，并在恢复后重跑对应 GREEN。等价变异必须说明，不把编译失败或未运行记为变异杀伤。按仓库既有流程进行任务级规格/质量评审和最终 whole-branch 独立评审；所有 Critical/Important/Minor 必须关闭或明确记录，不能用自审代替独立评审。

## 8. 验证、文档和远端交付

### 8.1 本机门禁

最终交付前在最终源码上实际执行：

- 新镜像直接测试、新 canonical 生产 CLI 测试、三项既有真实生产组合及全部相关 combat/network/World/projectile/Session/aspect 回归；
- 相关公共 API C++20、registry、wire、receiver、CI 执行语义和命名/源码编码合同；
- 显式构建并运行全部既有 fuzz；新状态机如新增 fuzz 目标必须实际运行，不能只注册；
- 普通 Debug、适用 ASan+UBSan（显式 leak 检测）和 TSan；真实 canonical remote 可纳入 TSan，生产 core_app 全进程 Lua 路径受既有 `longjmp` 边界时继续 NOT RUN，不写成通过；
- 默认和 Snowflake-enabled no-tests 构建、完整未过滤 CTest、`git diff --check` 及工作树检查；
- 首轮验证提交上的 crash-build/contract-compat/CTest-config 三项合同；最终状态提交不得预写自身 SHA，并须再次在该最终 HEAD 上运行相同合同。

记录真实 total/PASS/SKIP/FAIL 和时间，SKIP 不计 PASS。不得复用上一切片 658 项或任何 sanitizer 结果作为本切片新证据。没有执行的 macOS、Windows、真实 GPU、跨机和动态 Cry 均明确 NOT RUN。

### 8.2 文档

实施和验证时同步维护：

- `docs/design/items_weapons.md`：BRCE 权威镜像、真实事件顺序和剩余战斗边界；
- `docs/design/online_session_network.md`：协议复用、Snowflake 拓扑和证据等级；
- `docs/design/core_app_integration.md`：remote 生命周期、身份和换代顺序；
- `docs/design/cryengine_parity.md`：新增独立契约条目，不回溯升级旧条目；
- `docs/Implementation_Status.md` 与 `docs/cross_engine/missing_capabilities.md`：只关闭被实际证据覆盖的缺口；
- 本规格及对应 `docs/superpowers/plans/2026-12-11-core-app-remote-combat.md`：记录真实 RED/GREEN、评审、验证与交付状态。

旧历史记录保留，当前事实区必须消除“正式客户端仍完全不接收 BRCE”这类已被新实现关闭的旧描述；不能通过追加互相矛盾的完成语句掩盖现状。

### 8.3 提交与推送

设计规格和计划分别独立提交。实现、评审修复、验证文档和最终状态按既有事务提交，工作树只能包含本切片变更。用户已授权在无问题后提交远程；只允许普通 fast-forward 到 `origin/cryengine-behavior-parity`，不强推、不合入 master、不改写已推送历史、不清理其它 worktree。

推送前确认远端仍为本地祖先、工作区干净；推送后用完整 SHA 核对 `ls-remote`，查询实际 Actions 和 PR。Actions 为空时 CI 为 NOT RUN，不是 PASS；未创建 PR 就如实记录 `[]`。最终完整 SHA 只由实际提交和远端收据确定。

## 9. 明确不关闭的缺口

本切片即使全部通过，也不交付或证明：

- 正式生产客户端 BRCF 开火、输入到开火的完整交互、客户端预测确认/回滚；
- 正式生产客户端战斗 Aspect schema/bridge/store、BRCE 与 Aspect 的跨通道收敛；
- 远端 Actor 实体/资源/动画/布娃娃/音频或真实死亡画面，Cry `PostRemoteSpawn()`/远端 Launch；
- 通用多人身份、NPC、多 World、自动重连、完整历史重放缓存、late-join 历史、UDP reliable-unordered 或公网验收；
- 真实生产服务端到生产客户端的 DEATH/REVIVE 回路，除非后续实际增加并通过该回路；本切片规划的是 canonical-peer DEATH/REVIVE 和真实生产服务端 SHOT/DAMAGE；
- 动态 Cry 差分、实体 Windows/macOS、跨机、真实 GPU 或全进程 Lua/core_app TSan。

长期精确 CryENGINE v3.1.2 Build 1742 行为 parity 继续保持 active，不能因本切片完成而调用长期目标完成。


## 10. Tasks 1–2 实际实现与证据（2026-12-11）

本节转录 `.superpowers/sdd/2026-12-11-core-app-remote-combat/task-1-report.md`、`task-2-report.md` 及其仍保留的原始日志；本次 Task 3 文档同步没有重跑这些测试。实际提交为 Task 1 `22131d34289b30d6014192ca03441c33416de4c0`、Task 2 实现 `723444ce1497fd3fa152c9ae75bd7f183cb35d10`、Task 2 评审修复 `64ff9290f68243310d740c35061bb6fa8f3a34b1`。本次文档同步 BASE 为最后一个提交；文档提交自身 SHA 不预写。

实际结构是宿主私有值嵌入的 `CoreAppRemoteCombatMirror`；公开面是只读 `core_app_remote_combat_state()`、`CoreAppRemoteCombatState`，以及 `CoreAppRemoteStats` 尾部的十一个战斗字段。固定 source/target 分别由既有 Aspect handle `{1,1}`/`{2,1}` 经 `break_aspect_aoi_id` 得到；未知 target 查询失败，已知 target 可无有效健康。remote 宿主在 welcome session 和非零 CSNP 后才接收 BRCE，检查 outer version 并调用 canonical decoder。低于高水位或同号异内容拒绝，只有最新事件的完全相同 canonical 重放增加 duplicate 而不重复业务 trace。SHOT 不写健康；DAMAGE、DEATH、REVIVE 按 §5.3 原子提交观察状态。trace 写失败是 post-commit FAILED，保留镜像且不增加协议错误。

更高 CSNP 的实际顺序仍是 World rebaseline、projectile receiver rebaseline、combat `accept_level`、刷新 stats/写 `network_client_combat_rebaseline level=N health_valid=0`，最后才更新 remote accepted level 并 replay pending World。combat 换代清当前健康/dead/transaction/valid/origin，保留固定身份、累计计数、高水位和最近事件；同代 CSNP 不重复清状态，旧代事件先在 level 门槛失败。没有跨 World/BRPJ/BRCE 回滚声明。

### 10.1 RED/GREEN 与 focused 实测

- Task 1 的 apply 桩在成功构建后得到 qualifying RED：**1 passed / 9 failed / 10 total**，首个失败是合法 DAMAGE 没有提交 health=93；实现后同一直接套件 **10/10 PASS**。初始 stats/查询 self-test 为 `failures=0`，指定 CTest **2/2 PASS**，加入既有 remote projectile 的回归为 **3/3 PASS**。原始文件为 `build-baseline/remote-combat-task1-red-test.log`、`remote-combat-task1-green-test.log`、`remote-combat-task1-self-test.report`、`remote-combat-task1-green-ctest.log` 和 `remote-combat-task1-regression-ctest.log`。较早缺 target 配置和测试标识符编译错误仅作开发记录，没有冒充行为 RED。
- Task 2 的 CI 执行语义先因 macOS workflow 缺 `test_core_app_network_remote_combat` 且计数不是 37 而 RED，更新后 **1/1 GREEN**；这只证明选择配置。旧生产宿主上的 canonical `test_core_app_network_remote_combat` 与真实 `test_core_app_network_remote_projectile_production` 均完成各自进程流程后因 BRCE 业务行/统计缺失而 RED。原始文件为 `build-baseline/task-2-evidence/ci-contract-red.log`、`ci-contract-green.log`、`old-production-combat-red.log` 和 `old-production-projectile-red.log`。
- 五项变异全部恢复后，Task 2 Step 6 精确 focused 集合实测 **10/10 PASS、0 FAIL（5.67 秒）**，原始日志为 `build-baseline/task-2-evidence/final-green.log`。它不是 Task 3 的 focused 复跑。评审修复只给 `network_client_stats` 的 health/dead/valid 参数补显式 varargs cast；其 `core_app` 构建通过，canonical combat + remote auth 另实测 **2/2 PASS（5.73 秒）**，见同目录 `fix-round1-build.log`、`fix-round1-tests.log`。

canonical 正常 CLI 用例实际覆盖 level 1 SHOT event=1、DAMAGE event=2 health=93、同事件完全相同重放、致死 DAMAGE event=3、DEATH event=4、REVIVE event=5，随后 level 2 换代与 DAMAGE event=6 health=93。最终 shots/damage/death/revive/duplicates/highwater=`1/3/1/1/1/6`，target=4294967298、health level=2、health=93、dead=0、valid=1；重复 DAMAGE 不增加业务 trace，projectile 统计全零。早期与同号冲突用例分别由真实生产 CLI 非零退出覆盖，post-commit trace-failure 组件用例保留 health=93、`errors=0` 且公开 state 一致。

真实三进程回路分别证明生产服务端到正式生产客户端的 SHOT/DAMAGE：单发 shots/damage=`1/1`、highwater=3、level=1 health=93；quiescent reload 为 `2/2`、highwater=7、level=2 health=93；首发在飞换级为 `2/1`、highwater=5、level=2 health=93。三者 death/revive/duplicates 都为 0，target 都是 4294967298，health_valid=1。canonical-peer 的 DEATH/REVIVE 证据不回溯写成 real production-server DEATH/REVIVE 证据。

### 10.2 夹具修正与五项定向变异

第一次 combined GREEN 尝试实际为 **8/10 PASS**，只有 production reload/inflight 失败。真实 trace 显示新代 SHOT/DAMAGE 的 transaction=1，而新增 oracle 错写为 2；只把 `test_core_app_remote_projectile_production.cmake` 中 reload/inflight 的 SHOT/DAMAGE 共四处 `level=2 transaction=2` 改为 `level=2 transaction=1`，没有改变生产行为。定向复跑 **2/2 PASS（0.29 秒）** 后再取得上述 10/10；证据为 `green-combined-initial.log`、`fixture-transaction-correction-green.log`、`green-combined.log`。

1. 把 BRCE dispatch 的 mirror apply 替换为直接 OK：canonical + 真实单发 **2/2 RED**，恢复后 **2/2 GREEN**。
2. 在更高代保留 `target.valid`：直接 + canonical **2/2 RED**，恢复后 **2/2 GREEN**。
3. 删除最新事件 canonical 相等/duplicate 分支：直接 + canonical **2/2 RED**，恢复后 **2/2 GREEN**。
4. 删除 DEATH 的 already-dead 拒绝：直接套件 **1/1 RED**，恢复后 **1/1 GREEN**。
5. 把 DAMAGE transaction 比较从 `<=` 改为 `<`：直接套件 **1/1 RED**，恢复后 **1/1 GREEN**。

每项均先成功构建、取得行为 RED，再以精确反向修改和 SHA-256 核对恢复并重跑 GREEN；最终无变异残留。对应 `build-baseline/task-2-evidence/mutation1-*` 至 `mutation5-*` 的 `before/mutated.sha256`、`build-red/red`、`recovery`、`build-green/green` 日志均保留，最终恢复后的构建另见 `final-build.log`。

### 10.3 当前开放项

- 原 deferred Minor（wrong-outer-version/malformed production CLI branches and absence of early rejected business trace lack focused coverage）已由 `750b1d321b810f8b89e9162b847fc1eb33055986` 的 focused 覆盖和受控 decode-guard RED/恢复 GREEN 关闭；四类无效输入均经过真实生产 CLI 与组件 driver，早期/无效用例显式断言无业务 trace。agent-787 的 scoped 复审确认三项发现全部 ADDRESSED、无新破坏，deferred Minor 已解决。
- BRCF 生产客户端开火、生产战斗 Aspect、通用多人/NPC/跨 World 身份、真实远端 Actor 实体/资源/动画/布娃娃/音频/死亡画面、Cry `PostRemoteSpawn()`/远端 Launch 与动态 Cry 差分继续开放。
- macOS Snowflake 仅配置为 **37** 项，远端 macOS NOT RUN。Task 3 whole-branch 评审和 final-code focused/fuzz/no-tests/适用 sanitizer/完整构建/未过滤全量/仓库合同已有 §11 的新鲜结果；验证提交上的最终 HEAD 合同只在实际运行后写入 Task 3 report。首轮普通 fast-forward 已到 `201271a53977d30eab8b2783689c8d4ec8f166d8` 并经 `ls-remote` 核对；CI NOT RUN（无 Actions 行，不是 PASS），PR=`[]`。最终状态 HEAD 的三项合同与后续 fast-forward 仍须按 Step 6 执行，最终 SHA 不预写；生产三进程 full-process Lua/core_app TSan 继续 NOT RUN。不得从 Tasks 1–2 或前序切片推断结果，长期精确 CryENGINE parity 继续 active。


## 11. Task 3 final-code 门禁实测（2026-12-11）

本节的实际代码 HEAD 是 `750b1d321b810f8b89e9162b847fc1eb33055986`。最终 scoped 复审（agent-787）确认 whole-branch 首轮的三项 Minor 全部 **ADDRESSED**、无新破坏，原 deferred Minor 已解决，零未关闭 Critical/Important/Minor。三项分别是生产错误矩阵/早期业务 trace 覆盖、完整 varargs cast、parity/integration 中生产 CLI 与组件 trace-failure 的证据归属。该结论与下面重新执行的门禁分开记录。

所有原始日志使用新目录 `build-baseline/task3-final-20261211-163524/`、`build-combat-asan/task3-final-20261211-163524/`、`build-combat-tsan/task3-final-20261211-163524/`。每个测试/构建命令的实际输出均由 `tee` 保留，并附 shell `real/user/sys` 时间；完整命令和退出状态见 Task 3 report。

- **focused**：Task 2 Step 6 的精确十项选择实测 **10/10 PASS、0 FAIL（5.60 秒）**，见 `01-focused.log`。fix-wave 报告中的 10/10（5.51 秒）和 Task 2 的 10/10（5.67 秒）均保留为不同历史运行。
- **全部 fuzz**：`ctest -L fuzz` 实测 **36/36 PASS、0 FAIL（6.64 秒）**，见 `02-fuzz.log`。
- **ASan+UBSan/LSan**：指定目标构建最终通过，19 项选择实测 **19/19 PASS、0 FAIL（26.75 秒）**，`ASAN_OPTIONS=detect_leaks=1`、`UBSAN_OPTIONS=halt_on_error=1`，无 sanitizer/leak 诊断，见 `04-asan-ubsan-lsan.log`。第一次构建因自动重新生成前已读入的旧 Makefile 不含新 direct target 而 exit 2（`01-build.log`）；缓存确认 tests=ON，重新生成后的 Makefile/CTest 含该 target，单项 probe 通过（`02-target-probe.log`），原精确构建随后通过（`03-build-green.log`）。这是构建规则陈旧，不是行为 RED，未修改源码或测试。
- **TSan**：直接 remote mirror **10/10（0.009 秒）**、projectile Session **10/10（0.015 秒）**、combat Session **36/36（0.110 秒）**、projectile replica **10/10（0.009 秒）**，均使用 `TSAN_OPTIONS=halt_on_error=1` 且无诊断；canonical remote-combat CTest **1/1 PASS（1.06 秒）**，见 `04`–`08` 日志。TSan 初次构建也留下同类陈旧规则 exit 2（`01-build.log`），单项 probe 和原精确构建随后通过（`02-target-probe.log`、`03-build-green.log`）。生产三进程 full-process Lua/core_app TSan **NOT RUN**，没有为制造失败而运行。
- **Step 2 no-tests**：默认配置（`ENGINE_BUILD_TESTS=OFF`、Snowflake/network OFF）和 Snowflake-enabled 配置（tests OFF、Snowflake/network ON）的 `core_app` 构建分别通过，见 `03-no-tests-default.log`、`04-no-tests-snowflake.log`。仅有既有 Lua `tmpnam` 链接警告。
- **Step 3 构建**：完整普通 `cmake --build build-baseline --parallel 3` 通过（4.089 秒，`05-full-build.log`）；brief 列出的全部 fuzz targets 显式构建通过（3.759 秒，`06-fuzz-targets-build.log`）。
- **未过滤全量首轮 RED**：660 项首轮实际为 **655 个执行 PASS + 4 个既有 SKIP + 1 FAIL（377.74 秒）**，见 `07-full-ctest.log`。唯一失败是 `test_repo_naming_contract`：原规格“受限角色称谓”触发 stage-4 的中性命名规则。只把该词改为“角色生命”，不改生产行为或测试断言；覆盖合同随即 **1/1 PASS（3.48 秒）**，见 `07a-naming-fix-green.log`。
- **未过滤全量最终 GREEN**：修复后重新运行完整 660 项，实测 **660 total = 656 个执行 PASS + 4 个既有 SKIP + 0 FAIL（378.59 秒）**，见 `08-full-ctest-after-naming-fix.log`。四个 SKIP 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计 PASS。首轮 RED 和最终 GREEN 不合并，也没有沿用前序切片的 658 项。
- **全量后构建与仓库合同**：默认 no-tests `core_app` 再次通过（0.221 秒，`09-no-tests-after-full.log`）；naming/source-encoding/CI semantics **3/3 PASS（3.54 秒）**，见 `10-repo-contracts.log`。`git diff --check` 通过，Step 3 时只有上述规格 naming 修复尚未提交（`11-diff-and-status.log`）。

Step 4 的验证文档提交 SHA、该确切 HEAD 上 crash-build/contract-compat/CTest-config 的实际命令和结果只在执行后写入 `.superpowers/sdd/2026-12-11-core-app-remote-combat/task-3-report.md`，不在待提交文档中预写。首轮 Step 5 已普通 fast-forward 到 `201271a53977d30eab8b2783689c8d4ec8f166d8` 并经 post-push `ls-remote` 确认，旧远端为 `43de64387f87d25472bc015b1fc468e9df2ad92d`；CI NOT RUN、PR=`[]`，无强推/master 合并。Step 6 最终状态提交不预写自身 SHA 或声称自身已推送；其实际合同和后续 controller fast-forward 另行记录。BRCF、生产战斗 Aspect、通用身份、真实远端 Actor 表现、动态 Cry 和长期完整 CryENGINE parity 的既有边界不变。
