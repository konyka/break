# 真实生产组合的 projectile 致死回路设计

日期：2026-12-11

状态：书面规格待复核；不是实现或完成声明。唯一范围是新增真实 core_app 生产服务端→正式生产客户端的 projectile 致死验收，证明 15 次权威伤害、唯一死亡、死亡后第 16 发不新增伤害，以及 BRCE/Aspect 的逐次收敛。生产 BRCF 输入、REVIVE 生产回路和远端死亡表现不在本切片内。

## 1. 基线与目标

长期目标仍是逐项接近 **CryENGINE v3.1.2 Build 1742** 的可观察行为。本切片只关闭当前“真实生产服务端到正式生产客户端的 DEATH 证据”缺口，不完成整个长期目标。

设计时 HEAD 与 `origin/cryengine-behavior-parity` 均为 `f5ca92f34c992f43bf010e435b9a385fce24f280`。沿用 `/home/timeshift/opensource/break/.worktrees/cryengine-projectile-remote` 的 detached linked worktree，不改其它 worktree。

Snowflake 直接使用 `/home/timeshift/opensource/snowflake` 的 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改、复制或清理其内容。BRCE/BRPJ/BRFG/BRA1 字节、消息 id、registry phase、生产 CLI 和 pin 均不变。

设计阶段仅做只读源码/文档/git/远端检查，没有运行本切片产品测试，也不转记前序 662 项或其它结果。

## 2. 已核实现状

- `BreakCombatSession` 对 projectile 的顺序是 BRPJ SPAWN→BRCE SHOT；有效 IMPACT 先 DAMAGE、若跨越死亡阈值再 DEATH，最后 BRPJ RETIRE。死亡目标上的后续碰撞仍可产生 RETIRE，但不产生新的伤害事务。
- 当前 core_app combat 武器 1 的固定夹具伤害为 7，初始健康为 100；第 15 次实际伤害得到 `100-15*7=-5`。
- 既有独立 `test_core_app_net_client` projectile 回路已经实际覆盖 16 次接受、15 次伤害、唯一死亡和死亡后请求，但那是独立接收客户端证据，不是正式生产客户端证据。
- 正式生产客户端已有 BRCE 只读镜像和独立 Aspect receiver；health、dead、flags、record epoch、sequence 和收敛统计均可观察。
- 现有三进程生产 driver 已包含生产 core_app 服务端、正式 `core_app --connect` 和独立 fire-only 端。fire-only 有 canonical BRCF、逐发 RETIRE 等待、最后 RETIRE 等待和有界生产 trace 收敛屏障，不创建 receiver 或应用 Aspect。
- 普通 `core_app_network_loopback.scenario` 在 1500 帧退出且不切换 level，适合同一身份的 16 发回路。
- 当前文档明确把 DEATH/REVIVE 限定为直接和 canonical-peer 证据；本切片只新增真实生产 DEATH，不虚构 REVIVE 生产入口。

## 3. Cry 参考与证据边界

参考根为 `/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code`。

- `Game/GameDll/Actor.cpp:3416-3430,3474-3480`：`NetKill`/`NetSimpleKill` 在客户端消费死亡并驱动相关表现。
- `Game/GameDll/GameRules.cpp:1056-1065`：服务端死亡后向客户端发布 `ClKill`。
- `Game/GameDll/Player.cpp:3411-3513,3853-3864`：健康变化同步到健康 Aspect。
- `Game/GameDll/Projectile.cpp:625-653` 与既有 Break 对照记录：弹丸首次碰撞完成和权威伤害职责。

本切片使用 Break 自有协议与受控 core_app  fixture 验证职责和状态，不声称 Cry 原始 wire、动态参考差分、实际 ragdoll/画面或全部游戏规则已经一致。真实 GPU、实体平台和跨机继续 NOT RUN。

## 4. 方案选择

### 采用：现有 fire-only 状态机的 LETHAL sibling

新增 `COMBAT_FIRE_ONLY_LETHAL` 和 `combat-projectile-fire-only-lethal`，复用现有认证、READY、初始 25 帧、瞄准、canonical send、RETIRE、trace 和关闭路径。生产 driver 增加与其它模式互斥的 `LETHAL=1`，使用独立 WORK_DIR 和唯一新 CTest。

优点是保留清晰的生产接收证据、复用已验证调度、不改变权威代码。测试预期先由现有实现的真实输出约束，不能用错误的事件编号或时间假设修正生产行为。

### 不采用：让完整独立 combat 客户端同时作为另一个接收端

该客户端会实际处理自己的 BRCE/Aspect、预测状态和重连生命周期，既扩大调度变量，也容易把它的接收结果误算为正式生产客户端结果。

### 不采用：本切片实现生产 BRCF 输入

正式 remote 当前没有本地输入/权威 Actor 回路。输入来源、view tick、瞄准和预测需要独立设计，与致死验收不属于同一最小切片。

自动模式下不调用提问工具；连续继续指令用于推进已展示的推荐方案。书面规格复核后才编写实施计划。本设计是协议/状态关系，不需要视觉辅助。

## 5. 状态机与屏障

### 5.1 初始化和逐发循环

LETHAL 复用现有 fire-only 初始化：有界等待生产接收端 clock-offset READY、真实 TLS/AUTH-v2/welcome、首个 snapshot 和 25 个实际 fixture frames。

随后对 sequence=1..16 依次执行：

1. 用最新真实 snapshot 计算瞄准，发送该序号的 canonical BRCF，成功后才增加 `fire_sent`；
2. 等待 level 1 当前弹丸的真实 canonical RETIRE，不用固定 sleep；
3. 在 sequence=15 的 RETIRE 后，额外等待生产接收端已经应用致死 DAMAGE/DEATH 且 Aspect health=-5/flags=1/converged=1；
4. 只有该屏障成功才发送 sequence=16；
5. 第 16 发 RETIRE 后保留既有最终收敛屏障和正常 peer EOF→server runtime_stopped→launcher EOF 关闭顺序。

每发 RETIRE 必须对应当前 level 和该次实际 projectile id，不能只靠任意后续流量唤醒。fire-only 只 decode 作调度，不调用 receiver apply、不创建 Aspect store、不输出 receiver stats。所有读取和等待均为有界；trace 路径缺失/为空或超时都是测试失败。

### 5.2 致死屏障

屏障必须读取生产接收端的完整 trace 行，并同时确认：

- 已有 `kind=damage event_id=59 level=1 transaction=15 ... health=-5 dead=0 valid=1`；
- 随后有 `kind=death event_id=60 level=1 transaction=15 ... health=-5 dead=1 valid=1`；
- 随后有目标 Aspect `health=-5 flags=1 valid=1 converged=1`；
- DAMAGE 59/DEATH 60 必须位于第 15 发 RETIRE 61 之前；目标 Aspect 的致死记录可在 RETIRE 61 后完成，但必须在第 16 发之前。屏障在收到 RETIRE 61 后有界读取这些已经或随后完整写出的行，不要求把 DAMAGE/DEATH 错移到 RETIRE 之后。

它只用于调度，最终证据仍由生产接收端自己的状态、完整事件序列和 driver 断言提供。不得把 fire-only 读到这些文本写成它应用了伤害或死亡。

## 6. 精确事件与统计合同

### 6.1 共享事件编号

BRPJ 和 BRCE 共用 Session event 高水位，编号不能按 BRCE-only 连续性检查。

- 首发为 SPAWN event=1/projectile=1 → SHOT event=2/transaction=1 → DAMAGE event=3/transaction=1/health=93 → RETIRE event=4。
- 第 15 发在该发之前的高水位为 56，因此为 SPAWN 57 → SHOT 58 → DAMAGE 59/transaction=15/health=-5 → DEATH 60/transaction=15/health=-5 → RETIRE 61。
- 第 16 发不再有 DAMAGE，为 SPAWN 62/projectile=16 → SHOT 63/transaction=16 → RETIRE 64。
- 最终 Session 全局 event 高水位=64，但正式接收端的 `combat_event_highwater=63`，因为最后的 BRPJ RETIRE 64 只由 projectile receiver 应用，不能写入 BRCE-only 镜像。死亡事件 60 和第 16 发 SHOT 63 之间不得存在任何新 DAMAGE/DEATH；第 16 发只有 62/63/64 三个事件。测试分别接受 BRCE 镜像 63 和 projectile RETIRE 64，不把两个存储的高水位混写。

### 6.2 正式生产接收端最终状态

必须精确满足：

```text
session=1 level=1 rebased=0 errors=0
projectile_spawned=16 projectile_retired=16 projectile_active=0
projectile_level=1 projectile_initializations=1 projectile_rebaselines=0
combat_shots=16 combat_damage_events=15 combat_death_events=1 combat_revive_events=0
combat_duplicates=0 combat_event_highwater=63
combat_target=4294967298 combat_health_level=1 combat_health=-5 combat_dead=1 combat_health_valid=1
aspect_initializations=1 aspect_rejected_packets=0 aspect_pending_bytes=0 aspect_pending_completions=0
aspect_target=4294967298 aspect_health=-5 aspect_flags=1 aspect_health_valid=1
combat_aspect_converged=1 combat_aspect_convergences=15
```

其它要求：

- projectile stale/rejected/overloaded=0，active=0；Aspect applied==drained、均为正且 rejected/pending=0。
- Aspect observed sequence 必须严格大于最新 BRCE 健康 sequence；record epoch 和实际调度计数不硬编码。
- 14 个普通 DAMAGE 各产生一个 false→true 收敛边沿；致死 DAMAGE 59 与 DEATH 60 在下一次目标 Aspect 记录前连续提交，保持同一未收敛区间并合并为一个边沿，因此总边沿为 **15**。第 16 发没有健康事件，不新增边沿。逐发健康/死亡事件仍全部精确验证，最终收敛和顺序不得减弱。
- World applied==acks 且为正，不把时间相关值固定为某次观察数字。

### 6.3 服务端和 fire-only

服务端精确为：

```text
accepted=16 rejected=0 duplicates=0 events_sent=64 send_failed=0
aspect_errors=0 bind_errors=0 tick_errors=0
projectiles_launched=16 projectile_impacts=16 projectile_blocked=0 projectile_expired=0
projectile_errors=0 projectile_events_sent=64 projectile_send_failed=0
```

两个真实认证连接仍为不同 session 1/2，opened/closed/authenticated/session_welcomes_sent 均为 2。BRCE/BRPJ 的 64/64 都是两个接收者各一份的双份统计，不是生产接收端重复应用。

fire-only 精确为 `session=2 fire_sent=16 closed=1 protocol_errors=0 launcher_eof=1`，无 receiver stats；服务端、正式接收端和 fire-only 三进程均返回 0，port 文件清理。

## 7. TDD、变异和回归

### Task 1：致死 fire-only 与真实生产 RED

1. 在 driver 中加入互斥 LETHAL、独立 WORK_DIR、唯一 CTest 和完整断言；先把 LETHAL 映射到已工作的单发逻辑。
2. 真实三进程应当先完成一发并正常退出，再由最终 shots/damage/death/highwater 和事件断言取得 RED。不得把 unknown mode、构建失败或注册缺失误作行为 RED。
3. 新增 fire-only 16 发循环、逐发 RETIRE、致死屏障和关闭合同，使真实回路转 GREEN。预期不需要生产源码改动；若发现真实产品缺陷，必须另行保留最小 RED、根因和评审，不得为通过修改权威语义。
4. 原 single/reload/inflight 的 WORK_DIR、fire 数、事件和统计断言保持。

### Task 2：定向变异、独立评审和交付

至少实际执行并精确恢复：

- 在服务端临时漏发 DEATH：生产最终 death=0，Aspect dead 与 BRCE 不再收敛，驱动 RED；
- 临时允许死亡目标继续扣血：第 16 发出现额外 DAMAGE/health 下降，生产统计和事件断言 RED；
- 在 fire-only 临时停在第 15 发：最终 shots=15、BRCE 镜像 event 高水位=60，缺第 16 发，驱动 RED；全局 Session 仍另有 RETIRE 61，不写入 BRCE 镜像。

每项保存修改前后 SHA-256，以反向 Edit 精确恢复并重跑 GREEN，不使用 git checkout/reset，不留下生产或测试变异。

随后完成任务级规格/质量评审和 whole-branch 独立评审；所有 Critical/Important/Minor 均关闭。重点检查事件算术、死亡后第 16 发、15 次实际收敛边沿及致死对 coalescing、trace 屏障只读性、原三回路无回归和证据归属。

### 实施中 oracle 与夹具调查记录

真实 16 发运行最初因持续移动/下落和静态遮挡在第 4/5 发附近出现 BLOCKED。实现者逐发记录真实 snapshot/RETIRE，未修改权威命中；最终只在 LETHAL driver 中读取原 scenario 的副本，于 `1 key w 1` 后插入确定的 `150 key w 0`，写入独立 WORK_DIR 的 `lethal.scenario`，其它模式仍使用原 scenario。该夹具只让角色停在已验证的无遮挡通道，不改生产源码、武器、协议或原 scenario 文件。

首次完整 LETHAL 实现随后真实完成 16 发、15 次伤害和唯一死亡，但 focused 为 **4/5 PASS**，因为原 oracle 错写为 BRCE highwater=64/收敛=16。真实 trace 证明最后 BRCE 是 SHOT 63、BRPJ RETIRE 64 属于另一 receiver；致死 DAMAGE 59 和 DEATH 60 在 Aspect 更新前连续提交，合并为一个收敛边沿。该 RED 保留为 oracle 调查证据，不能写成产品缺陷或通过；修正后的预期仍需在同一真实回路上重跑验证。

## 8. 验证、文档和远端交付

最终代码必须实际执行：

- 新 lethal、原 single/reload/inflight、canonical remote combat/Aspect、独立普通/drop/lifecycle combat、直接 mirror/receiver/Session/Aspect/wire、transport 和公共 C++20 回归；
- 全部 fuzz、适用 ASan+UBSan（显式 leak）/TSan、两种 no-tests、完整普通构建、未过滤 CTest、命名/源码编码/CI 合同；
- 验证提交和最终状态提交分别运行 crash-build/contract-compat/CTest-config；最终状态提交不得预写自身 SHA。

记录真实 total/PASS/SKIP/FAIL 和时间。新增唯一 CTest 后 macOS Snowflake 选择从 39 调整为 40；这只是配置，不是远端执行。生产 full-process Lua/core_app TSan 继续 NOT RUN。不得转记前序全量或 sanitizer 结果。

维护 `items_weapons.md`、`online_session_network.md`、`core_app_integration.md`、`cryengine_parity.md`、`Implementation_Status.md` 和 `cross_engine/missing_capabilities.md`，以及本规格和对应计划。新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-LETHAL-001`，证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**；不回溯升级旧条目，不把 canonical REVIVE 或其它历史记录并入本次证据。

只有评审无开放问题、所有要求的验证通过且工作树干净，才普通 fast-forward 到 `origin/cryengine-behavior-parity`。不强推、不合入 master、不自动建 PR、不清理其它 worktree；核对完整 SHA、Actions 和 PR，空 Actions 为 NOT RUN。

## 9. 明确不关闭的缺口

- 生产 BRCF 输入、完整交互、客户端预测/回滚；
- 真实生产 REVIVE、通用多人身份、自动重连、跨连接历史或 late-join；
- 远端 Actor 实体/资源/动画/布娃娃/音频和真实死亡画面；
- 动态 Cry 差分、跨机、公网、实体 Windows/macOS、真实 GPU 或全进程 Lua/core_app TSan；
- 完整 CryENGINE v3.1.2 Build 1742 parity。长期目标继续 active。
