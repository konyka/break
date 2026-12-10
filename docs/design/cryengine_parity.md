# CryENGINE 行为契约与验证台账

## 口径

参考版本固定为 **CryENGINE v3.1.2 Build 1742**。本表把公开可观察行为映射到 Break 测试；`source-derived` 只表示从参考源码提取，不代表已构建或运行参考引擎。`NOT RUN` 和未知项不计入完成。

## 当前契约

| 合约 id | 参考证据 | 行为契约 | Break 验证状态 |
|---|---|---|---|
| `CRY-ACTOR-HEALTH-001` | 游戏逻辑层 `Actor.cpp` 构造函数 | 初始生命和生命上限均为 100 | `unit`：`test_break_kernel_combat`，11/11 |
| `CRY-ACTOR-HEALTH-002` | `Actor.cpp::SetHealth` | 生命不超过上限；只有实际变化并越过非正阈值才进入死亡边沿 | `unit`：`test_break_kernel_combat`，11/11 |
| `CRY-WEAPON-SERVER-001` | `WeaponClientServer.cpp::SvRequestShoot` | 无绑定 Actor 或生命非正的连接不能请求射击 | `unit` + `loopback`：死亡门控、认证绑定与未认证第二连接均有覆盖；完整所有权迁移未完成 |
| `CRY-HIT-SERVER-001` | `GameRulesClientServer.cpp::ServerHit` | 重入 hit 进入 FIFO，随后按序处理 | `unit`：Session FIFO 与禁止重入 pump 已覆盖；参考可执行差分 NOT RUN |
| `CRY-ACTOR-DEATH-001` | `Actor.cpp::NetKill`、`GameRules.cpp::KillPlayer` | 死亡通知驱动客户端状态和表现；客户端不授予伤害 | `loopback`：`test_core_app_network_combat` 验证唯一 DEATH、Aspect dead bit 与事务；完整生产客户端 NOT RUN |
| `CRY-ANIM-JOINT-MASK-001` | `SkeletonAnim.cpp:203-223`、`CommandBuffer_Create.cpp:671-673` | 每关节/层默认启用，显式 0 禁用；Break 新 API 覆盖 0–127，并与旧 64 位掩码兼容组合 | `source-derived` + `unit`：`test_animation` 45/45，相关 CTest 8/8；参考引擎动态差分、完整 virtual layers 与真实 GPU NOT RUN |
| `CRY-ACTION-UNIFORM-PROJECTILE-001` | `Single.cpp:1491-1512`、`Projectile.cpp:557-579,625-653`、`EntitySystem.cpp:730-732,1206-1242`、`Bullet.cpp:43-68,147-176` | 匀速点弹丸按方向/弹速/继承速度出生，后续整段扫掠，Actor 命中进入权威伤害/死亡，普通遮挡或帧开始到期退出 | `source-derived` + `unit` + `physics` + `loopback`：domain 18/18、scene 18/18、Session 24/24、真实生产服务端/独立客户端通过；完整 projectile 类型、动态参考差分、实体平台、跨机与真实 GPU NOT RUN |
| `CRY-ACTION-PROJECTILE-DAMAGE-DROP-001` | `Single.cpp:1499-1503`、`Projectile.cpp:405-488,582-590,625-653`、`Projectile.h:31`、`Bullet.cpp:35-81`、`Cry_Math.h:370-375,399-403,425,462,477` | 可信武器配置每米衰减和最小距离；严格越过平方阈值后，以原始未归一化方向平移衰减原点，`floorf` 后把有效伤害钳到至少 5，并让 shot、权威事务和 Session 通知使用同一值 | `source-derived` + `unit` + `physics` + `loopback`：domain **33/33**、Session **25/25**、真实 capsule core_app combat **20/20**、net transport **167/167**；采用可移植 `sqrtf` 分支。正式 CLI 已接入；`test_core_app_network_combat_projectile_drop` 实测 accepted=21、DAMAGE=20、DEATH=1、health=0、delayed_hits=20、quiet_frames=1、protocol_errors=0。MSVC fast-sqrt、动态参考差分、实体硬件、跨机与完整 CryENGINE parity **NOT RUN / 未交付** |
| `CRY-NETWORK-PROJECTILE-SPAWN-001` | `Projectile.cpp:1286-1289,1292-1335,242-245`、`WeaponSystem.cpp:346-405` | BRPJ/v1 保存远端弹丸出生的 owner/host、武器配置 id、初始位置、原始方向和继承速度，并以严格事件/弹丸高水位管理只读退役与换代 | `source-derived` + `unit` + `fuzz`：固定 88 字节 canonical codec、固定 64 上限、单 owner store；直接测试与独立参考模型。该 focused-library 条目证据时点不含 Session，后续独立接收见 `CRY-NETWORK-PROJECTILE-RECEIVE-001`；生产 core_app/完整客户端仍未接入，无 loopback、动态参考、跨机或实体平台证据 |
| `CRY-NETWORK-PROJECTILE-SESSION-001` | `Projectile.cpp:625-653,1286-1289,1292-1335`、`WeaponSystem.cpp:346-405` | 可选 Session 回调在权威弹丸接受后生成 BRPJ SPAWN、在正常完成后生成 canonical RETIRE；BRPJ/BRCE 共用事件高水位，显式 publisher 经既有 Snowflake reactor 单播/广播 88 字节 BRPJ/v1 | `source-derived` + `unit` + `Snowflake outbound queue`：Session **35/35**、focused CTest **4/4**；真实 reactor 观察接收者、消息/版本、canonical 字节、广播顺序与背压。queue 接受不等于对端应用；该条目证据时点不含接收 handler，后续独立库见 `CRY-NETWORK-PROJECTILE-RECEIVE-001`。core_app 回调配置/接收接线、远端实体/Launch、BRPJ socket loopback、动态参考、跨机与 native/CI 均未交付或 NOT RUN；本地完整回归已实测；首轮验证提交 `1d2bb0b9` 的三项最终 HEAD 合同通过并已 fast-forward 推送，最终状态提交不预写自身 SHA |
| `CRY-NETWORK-PROJECTILE-RECEIVE-001` | `Projectile.cpp:242-245,1286-1289,1292-1335`、`WeaponSystem.cpp:346-405` | 独立 `BreakProjectileSession` 只绑定一个已认证上游，把 canonical BRPJ SPAWN/RETIRE 同步 decode/apply 到自己拥有的真实 store；以一次性 open、close 不重置且不可重开、显式换代和事件高水位保护只读镜像 | `source-derived` + `unit` + `real Session/store handler`：receiver **10/10**、focused CTest **5/5**；真实 manager/codec/store 覆盖 OK、STALE、OVERLOAD、decode/registry/phase 分层、失败原子性、容量释放和换代。仅 adapter-event 直接注入，不是 socket loopback；core_app、远端实体/表现、位置/物理复制、预测、远端 Launch、动态参考、跨机与 native/CI 未交付或 NOT RUN；整分支评审及 NULL stats 修复复审已完成，无开放发现；本地完整门禁 **653 项 = 649 PASS + 4 SKIP + 0 FAIL** 已实测，首轮验证提交 `ec8b0b65` 的三项最终 HEAD 合同通过并已 fast-forward 推送，最终状态提交不预写自身 SHA |

## 参考安全发现

参考 `WeaponClientServer.cpp` 的 `CHECK_OWNER_REQUEST` 不能作为 Break 的授权依据。Break 只接受认证连接与其绑定 Actor 一致的开火请求；不得为了表面兼容而复制所有者检查异常。该差异是显式安全边界，不支持无限定的 parity 完成声明。

## 证据等级

- `source-derived`：参考源码中的可读行为。
- `unit`：直接调用真实 Break 生产实现。
- `real Session/store handler`：经真实 `BreakSessionManager` adapter-event 分派、认证/registry/phase、BRPJ decoder 和真实 store 验证接收语义；不经过 socket，不创建远端实体或表现。
- `loopback`：真实 Snowflake socket、认证 Session 和独立对端。
- `native/CI/hardware`：对应环境实际执行的结果。
- `NOT RUN`：没有执行证据，不推断通过。

## 2026-12-08 实测：Actor 生命事务

Task 1 完成时 `test_break_kernel_combat` 为 **7/7**：默认生命、普通/致死伤害、重复死亡、非法/失效/死亡 shooter、事务耗尽、复活、槽复用和非 owner 拒绝。相关 kernel focused CTest 为 **5/5**，命名合同为 **2/2**。

RED/GREEN 证据：缺少公共头时编译失败；失败桩下普通生命查询和致死伤害分别失败；复活桩下复活及非 owner 用例失败。实际变异中，死亡边沿和事务耗尽分别被判红。despawn 首次变异曾因后续 spawn 重置而存活，补充销毁后、替换前的槽状态断言后判红；恢复后完整 focused 集合通过。

这些只是本机 `unit` 证据，不是网络、参考引擎差分、跨平台或完整 CryENGINE 完成证明。

## 2026-12-08 实测：死亡门控与即时命中编排

新增 `break_kernel_combat_fire()` 及窄命中回调后，`test_break_kernel_combat` 为 **11/11**，`test_break_kernel_weapons` 为 **17/17**。覆盖真实扣弹、命中扣血、未命中、提供者失败保留已提交开火、非法输入原子性和非 owner 拒绝。死亡门控在实现前单独失败，实现后通过。

当前仍无生产网络接线，本结果不关闭真实战斗回路缺口。

## 2026-12-08 实测：当前物理与回溯命中

新增 `physics_raycast_filtered_ignore()`，按 body slot 与当前 generation 忽略射手，不改变旧 filtered raycast 的掩码语义。`CoreAppCombatScene` 将当前 tick 的真实 BVH 命中和较早 tick 的 `BreakLagComp` 命中映射到 Actor/持久 id，并校验未来、过老、失效和非法查询。

实际结果：`test_physics` **92/92**、`test_core_app_combat` **4/4**、`test_break_lag_compensation` **10/10**，联合 CTest **3/3**。删除射手过滤使物理用例判红；强制旧 view tick 走当前物理使回溯用例判红。恢复后联合测试通过。

这是库级真实几何与历史证据，不是生产 `core_app` 接线、公网延迟或实体跨机验收。

## 2026-12-08 实测：战斗线协议

新增 BRCF/BRCE codec 与两个默认 registry 项。`test_break_combat_wire` 为 **5/5**，registry 与 Session 联合 CTest 为 **3/3**。验证含固定字节 golden、全部截断、尾随、非法枚举/浮点/保留字段、完整输出原子性及 registry 上限。清零删除和尾随接受两个变异均分别判红，恢复后通过。

registry 旧自定义测试原先使用刚分配的 0x4010，已把测试专用 id 移到未注册的 0x7fff。后续全量 transport 回归发现 0x4010/0x4011 已被身份目录 wire 占用，因此战斗生产 id 最终迁移到 0x4020/0x4021，并通过两个 registry 的组合测试。通用 Session 和 `core_app` 的可选 runtime/transport 接线已完成直接测试；真实进程回路证据见下一节。

## 2026-12-08 实测：真实 Snowflake 战斗闭环

`test_core_app_network_combat` 使用生产 `core_app --network --aspect-replication --combat` 和独立 `test_core_app_net_client combat`，不是生产客户端。客户端从真实 snapshot 读取 level/frame/位置，从真实 BRFG/BRA1 重组取得 Aspect，不硬编码关卡坐标。

实测：首枪 health=93，提交后重复序号不再扣血，前两枪 health=86；第 15 次伤害 health=-5、dead=1，DEATH 恰好一次，死亡后请求没有新伤害，未认证第二连接不改变状态。客户端 `accepted=16 duplicates=1 damage_events=15 death_events=1 last_event_id=32 damage_transaction=15 death_transaction=15 protocol_errors=0`；服务端 `accepted=16 rejected=0 duplicates=1 events_sent=32 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0`。

回放窗口接受已提交重复序号时服务端变为 accepted=17、duplicates=0，场景判红；跳过 Aspect 写回时客户端停留在 health=100，场景判红。恢复后 combat、既有 Aspect、普通 loopback、Session、transport、registry 和命名联合 **8/8**。首次重复变异因 pending-queue 去重而存活，改为首枪提交后再重发才取得 RED；不是把存活变异省略。

这些仍是本机 loopback 证据，不是参考引擎动态差分、公网、实体 Windows/macOS 或真实 GPU 验收。

同连接换关卡也已实际执行：`core_app_combat_reload.scenario` 中旧 level 请求被拒绝，新 level 合法请求 health=93，持久 id 不变，新 level 的伤害事务从 1 开始。服务端最终 accepted=17、rejected=1、duplicates=1、events_sent=34、phase_rejected=1；缺换关卡重开授权的变异判红。普通非 combat 认证也有直接存活回归，避免可选功能破坏默认路径。

## 2026-12-08 实测：验证矩阵与 CI 注册边界

完整普通回归为 **638 项、0 失败**，四个既有条件 skip 逐项记录于 `docs/Implementation_Status.md`，33/33 fuzz 已显式构建并实际运行。修复后的 Clang ASan+UBSan（含真实战斗进程）为 **10/10**；GCC TSan 的库、Session 与 transport 为 **7/7**，不宣称真实 Lua/core_app 进程通过 TSan。无 Snowflake 构建合同发现公共 binding 类型错误后，类型已移到 `core_app.h`，三个独立/archive 构建合同在提交后的源码上通过。

macOS Snowflake CI 的既有选择式已加入 `test_core_app_network_combat`，本机注册检查为 25 项；只有凭证可用且该 job 实际成功才能记为远端执行证据。真实 GPU、实体 Windows/macOS、公网/跨机和参考引擎动态差分仍不是本轮证据，本切片不关闭完整 CryENGINE 行为 parity 目标。

## 2026-12-09 实测：终审命中语义修正

终审发现非单位方向的距离分叉和回溯忽略墙，均以新测试先判红再修复。方向在战斗适配入口归一化，当前/回溯共享世界距离与包含式射程边界；同 tick 遮挡体历史覆盖墙存在、尚未存在和已 park，遮挡先于或等于 Actor 命中时不伤害。没有通过 actor-only 掩码隐藏世界遮挡。

真实 fixture 原先依赖缺失的墙历史。改为左移并对真实 snapshot 加相同 0.25 高度偏移后，15 次伤害、唯一死亡、未认证拒绝、同连接换关卡仍全部通过；地面和载具遮挡没有被禁用。`test_core_app_combat` 为 13/13，另含近平行非零轴的 current/rewind 一致性；BVH 与回溯均只对精确零采用平行轴分支。ASan+UBSan 10/10，TSan 仍仅库/Session/transport 7/7；两者均在最后行为修正后重新执行通过。修复后的全量普通回归已实际取得 **638 项、0 失败**（四个既有条件 skip、无 Not Run）；远端 CI 不由本地结果推断：分支已推送，但 PR 创建和主 CI 手动 dispatch 均被当前 PAT 以 403 拒绝，实际 run 查询为空，故远端工作流为 NOT RUN。


## 2026-12-10 实测：Projectile Session 的有限生产/发布证据

`CRY-NETWORK-PROJECTILE-SESSION-001` 是新增条目，不改写或关闭 `CRY-NETWORK-PROJECTILE-SPAWN-001` 的 focused-library 记录。实现提交 `584c0b22`、`4eed466b`、`46928436` 分别提供 registry、Session producer 和显式 publisher。可选回调与 BRCE 共用 event 高水位；SPAWN 先于 SHOT，有效 IMPACT 的 DAMAGE（以及致死时的 DEATH）先于 RETIRE，BLOCKED/EXPIRED 也产生各自的 canonical RETIRE。close 不改写原 owner/source，rebaseline 保留事件高水位；同 kernel projectile id 继续递增，新 kernel/system 才可重启。

默认 registry 的 0x4023/v1 已注册为 AUTHENTICATED、IDEMPOTENT、88 字节上限，但该 producer 切片当时没有内置接收 handler；后续独立接收库见下节。单播/广播经真实 `BreakNetReactor` 和既有 Snowflake 路径提交 canonical 88 字节；直接 queue 观察覆盖 recipient、顺序、消息/版本、解码字段、CLOSED/OVERLOAD 与独立 BRPJ 统计。已有最终任务结果为 Session **35/35**、focused CTest **4/4（0.02 秒）**；此前 Task 1/2 focused 分别为 **5/5（7.11 秒）**、**3/3（0.02 秒）**。

这些证据只支持 **source-derived + unit + Snowflake outbound queue**。core_app 未配置 `emit_projectile`；`break_combat` 对 replica 库的生产链接不表示 core_app 自动接线。该 producer 切片没有 socket peer application 或 core_app 客户端 store 生命周期；当前独立 receiver 的真实 handler/store application 不等于远端表现。远端实体/表现、位置/物理复制、预测、远端 Launch 和 BRPJ socket loopback 证据仍未取得。该切片库级 sanitizer 和 **652 项 = 648 PASS + 4 SKIP + 0 FAIL** 的完整本地回归已实测；native/CI、跨机和实体平台仍 NOT RUN。首轮验证提交 `1d2bb0b9` 的三项最终 HEAD 合同已通过并 fast-forward 推送；最终状态提交不预写自身 SHA，最终 SHA 由 `ls-remote` 和交付回复记录。

参考 `Projectile.cpp:1286-1289` 的 `PostRemoteSpawn()` 实际文本是 `Launch(m_initial_pos, m_initial_vel, m_initial_dir)`。第二、第三实参的顺序不得在后续实现中按字段名自行“修正”；本切片只复制 spawn 字段并记录该约束，没有执行参考引擎或 Break 的远端 Launch。


## 2026-12-10 实测：Projectile 单上游接收与真实 store 应用

`CRY-NETWORK-PROJECTILE-RECEIVE-001` 是追加条目，保留而不是替换 `CRY-NETWORK-PROJECTILE-SPAWN-001` 的 codec/store 证据和 `CRY-NETWORK-PROJECTILE-SESSION-001` 的 producer/outbound queue 证据。实现提交 `67b2586b90d438d757f8967466671f73052062b2` 交付生命周期，`636fad7125f59f0c0207d5a5241196f826bcfdfa` 交付真实 receive/apply。参考源码只支持弹丸绑定网络、出生字段与远端职责划分；单上游一次性 open、STALE 幂等、统计和换代规则是 Break 设计，不冒充 Cry 原始协议或动态 parity。

独立 `BreakProjectileSession` 拥有真实 store，只接受一个 AUTHENTICATED 非零 connection 的一次成功 open。close 只关闭接收，不清镜像、统计或高水位，之后同/异 key 均不可 reopen。manager/handler 为 borrowed，manager 必须先销毁或永久停止 dispatch，再由原 owner destroy receiver；非 owner destroy 不释放。调用方通过 const borrowed store 做 `get`/`active_count`，通过 last_result 和 spawned/retired/stale/rejected/overloaded 统计观察结果。

真实 handler 同步调用既有 BRPJ decoder 和 store apply。OK SPAWN/RETIRE 才增加 spawned/retired；STALE 返回 true 但只增加 stale，不伪造新效果；OVERLOAD 返回 false、只增加 overloaded 且不覆盖旧槽；其它失败为 rejected。decode、store 和 rebaseline 失败均保持镜像原子性，RETIRE 释放容量，显式换代清活跃槽/代内 projectile 高水位而保留 event 高水位。

证据分层为：相同 transport sequence 由 manager 在 handler 前吞掉；新 sequence 的重复/旧 event 才由 store 判 STALE；通过 registry/phase 的畸形 payload 由 handler decoder 判 INVALID/rejected；over-limit、错误 envelope version 和未认证 phase 在 handler 前拒绝，不改变 receiver 统计。outbound queue 接受、handler OK/STALE 接受和远端表现提交是不同概念，本项没有最后一层。

任务最终报告记录 receiver **10/10**、既有 replica **10/10**、focused CTest **5/5（0.02 秒）**。错误连接接受、STALE 错计 SPAWN、满容量覆盖、换代清 event 高水位、非 owner 释放、RETIRE 补 owner 六项实际行为变异均 RED，精确恢复后回到 10/10。该条目只允许 **source-derived + unit + real Session/store handler**；没有 BRPJ socket loopback、core_app、远端实体/表现、位置/物理复制、预测、远端 Launch、动态 Cry、跨机或 native/CI 证据。

whole-branch 终审及 `c57ed542` 的 NULL stats 修复复审已完成，无开放发现。Task 3 实测 focused **11/11**、全部 fuzz **36/36**、ASan+UBSan/LSan **6/6**，TSan 为 receiver **10/10**、Session **35/35**、BRPJ **10/10**；完整未过滤 CTest 为 **653 项 = 649 PASS + 4 SKIP + 0 FAIL**（372.79 秒）。首轮验证提交 `ec8b0b650ab91fbea260fdf99e14e30d74463522` 的三项最终 HEAD 合同已通过并 fast-forward 推送；最终状态提交不预写自身 SHA，最终 SHA 由 `ls-remote` 和交付回复记录；上述数字不是完整 CryENGINE parity、跨机或实体平台声明。
