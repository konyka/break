# 权威匀速点弹丸设计

日期：2026-12-10

状态：设计已依据既定 CryENGINE 行为对齐目标定稿。实现、真实 loopback 与独立复审已完成；focused、fuzz、ASan+UBSan/LSan、适用库级 TSan、no-tests 和组合树完整 649 项普通 CTest 均已通过。实现/验证提交 `24a95e46` 的三项最终 HEAD 合同为 3/3，并已推送到 `origin/cryengine-behavior-parity`；独立分支 push 不触发主 CI，实际 Actions 为空、PR 为无，CI 保持 NOT RUN。最终状态文档提交自身也必须重跑同一合同并 fast-forward 推送。本文只定义一个可验收的小切片，不是完整 projectile、CryAction 或 CryENGINE 的完成声明。

## 1. 当前事实与目标

长期目标是与 CryENGINE v3.1.2 Build 1742 的实际行为一致。当前 `items_weapons.md` 和 `core_app_integration.md` 已证明即时命中、生命扣减、死亡、认证 Session 去重、Aspect 发布以及生产服务端与独立测试客户端的真实 Snowflake 回路。原始“只有开火意图”的判断已经过时，不能重复实现这些能力。

本切片补一个仍明确缺失的入口：**由权威服务端创建匀速点弹丸，在后续固定 tick 运动，对完整运动段检测首次碰撞，并在命中 Actor 时执行现有生命/死亡事务。**

所有公开完成声明必须限定到以上范围。完整 CryENGINE parity、完整生产客户端、跨机和实体平台验收继续保持未完成。

## 2. 固定参考证据

参考根目录：

```text
/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code
```

已直接核对的源码：

- `Game/GameDll/Single.cpp:1400-1423`：开火前检查弹药与准入；`:1491-1512` 创建 ammo、设置伤害与发射参数后调用 `Launch`。
- `Game/GameDll/Projectile.cpp:557-579`：初速度为 `dir * speed * speedScale + velocity`；particle 最终使用总速度的长度和归一化方向。
- 同文件 `:625-653`：先写世界位置，再设置速度，保存初始位置、方向和继承速度；弹丸不是开火调用内的即时命中结果。
- 同文件 `:257-259`、`:515-523`：弹药 lifetime 通过计时器结束生命周期；本切片只采用静默销毁，不把 timeout explosion 混入。
- `Game/GameDll/Bullet.cpp:43-68`：碰撞存在实体目标时构造带 owner、target、weapon 和 damage 的 `HitInfo`，交给游戏规则。
- 同文件 `:147-176`：普通非穿透 particle 在碰撞后销毁；穿透、水面等额外分支不属于本切片。
- `CryEngine/CryEntitySystem/EntitySystem.cpp:730-732`：EntitySystem 先处理 timer，再执行实体 update；`:1206-1242` 用 `upper_bound(GetFrameStartTime())` 取出并触发帧开始时已到期的 timer。

这些证据是 **source-derived**。没有构建或运行参考引擎，没有动态 differential，也没有据此推断所有弹药或所有物理类型都具有相同行为。

## 3. 方案比较

### 采用：独立固定容量点弹丸域 + 现有战斗/Session

新增 `break_kernel_projectile` 域对象，借用 `BreakKernel` 和窄命中提供者。它负责弹丸存储、初速度、运动、寿命和命中事务；Session 负责认证、去重、请求顺序和通知；core_app 负责真实物理适配及每个 owner tick 只推进一次。

优点是可以复用武器弹药、伤害、死亡、持久身份和 Snowflake 回路，且发射与碰撞事务边界可独立测试。网络回调不直接改生命，时间推进也不依赖 pump 被调用了几次。

### 不采用：以刚体接触回调代替弹丸域

现有刚体/CCD 的重力、接触过滤、事件次序和 Cry particle 并不等价。把刚体碰撞直接翻译成伤害会把场景接触顺序、睡眠和求解器行为混入战斗，需要另行完整对齐。

### 不采用：复制 Cry 的 Projectile/CWeapon 类层次

该方案依赖 IEntity、IPhysicalEntity、资源、渲染和游戏规则对象，会把本切片扩大成不可控移植。架构不同不能成为省略声明行为的理由；本切片只以可观察契约为边界，未覆盖行为保持开放。

## 4. 域层与公开契约

新增 `engine/src/kernel/break_kernel_projectile.{h,c}` 和 `test_break_kernel_projectile`。加入 `break_kernel`，不新增独立运行时线程、socket、资源或 wire 依赖。

### 4.1 创建、存储与查询

`BreakKernelProjectileSystem` 在创建时接收非空 kernel 和正且有上限的 capacity，一次性分配固定槽数组。raycast provider 由每次 advance 显式传入，不缓存可能随关卡销毁的场景指针。所有公共入口只允许 kernel 创建线程；非 owner 一律拒绝，不读取或修改可变的战斗/弹丸状态。

每个活跃槽保存：

- 由当前 kernel 的开火序号形成的非零 `projectile_id`；该系统生命周期内不复用。
- 发射者 Entity、武器 id、来自武器配置的 damage。
- 当前 position、恒定 velocity，以及由发射时帧开始时间和 lifetime 得到的绝对 deadline_ns。

提供按 id 的只读查询和活跃计数；不存在的 id 返回 STALE，不写查询输出。`break_kernel_projectile_destroy` 返回 `BreakKernelError`：NULL 返回 OK，非 owner 或 advance 忙时返回 REJECTED 且不释放，只有合法 owner 的非 busy 调用才释放。capacity/kernel 查询在非 owner 时分别返回 0/NULL。销毁只释放该系统自己的槽数组，不销毁借用 kernel 或场景。

### 4.2 发射

发射输入包含 shooter、origin、direction、inherited_velocity、speed、speed_scale、lifetime 和 frame_start_ns。约束：

- 所有向量分量与标量必须有限；origin 无范围限制但结果运算不得产生非有限值。
- direction 非零，先归一化；speed、speed_scale 和 lifetime 必须大于零；合成速度必须非零且有限。
- 按参考 `int(lifetime * 1000)` 截断为正整数毫秒，再转成纳秒；deadline=frame_start_ns+lifetime_ns 必须不溢出。非法转换或溢出在扣弹前拒绝。
- 不把 BRCF 的 `max_distance` 当作参考弹丸总射程。该字段仍按现有请求校验；运动终止由 lifetime 或碰撞决定。
- 在调用旧 `break_kernel_weapon_fire()` 前先验证所有输入并保留空槽。容量满、非法参数、错误 owner 或 stale shooter 不消耗弹药、不推进冷却/序号、不创建弹丸、不改变输出。
- 旧开火入口成功后提交一个弹丸，返回的 `BreakKernelCombatShot` 包含真实 fire，但 `has_hit=false`。发射调用本身不执行 raycast、不扣目标生命。
- 弹丸伤害只使用开火返回的武器配置值；发射输入和客户端报文都没有 damage 字段。

本切片不修改 `BreakKernelWeaponDesc` 的旧字段或旧默认行为。匀速 projectile 是宿主对 Session 的显式配置，不由客户端选择。

### 4.3 固定 tick 运动

新推进接口接收正且有限的 `dt`、当前 `current_tick` 和 `frame_start_ns`，按槽下标升序处理本步开始时的活跃弹丸。推进不是网络接收回调，也不得由 `pump(budget)` 的调用次数隐式驱动。发射和推进使用同一时间源；core_app 用 `tick * CORE_APP_FIXED_DT_NS` 计算帧开始时间并检查乘法溢出。

每一步对弹丸计算 `delta=velocity*dt`；候选终点是 `position+delta`。任何非有限中间值都使本次推进报告 INVALID，并保持该弹丸原状态。调用现有窄 raycast 时使用 `position`、归一化 `delta`、`length(delta)` 和 `current_tick`。零位移不执行查询或推进。

这提供的是 Break 固定步长的匀速点扫掠，不冒充 Cry 可变帧长 particle solver 的逐位等价；未纳入本切片的重力和阻力也不得以“子弹近似直线”为由宣称已对齐。

### 4.4 命中、寿命与退出

- raycast 正常 miss：提交新 position，弹丸继续。
- 命中有效 Actor：输出 hit point/distance，使用保存的 shooter/weapon/damage 调用 `break_kernel_combat_apply_damage()`；只有事务成功才输出带 `has_hit=true` 的 shot。随后销毁该弹丸。
- `BreakKernelCombatHit` 新增 `blocked`，区分无碰撞 miss 与命中普通世界遮挡；provider 正常返回时必须初始化整个 hit。普通世界遮挡不产生伤害，弹丸按首次碰撞销毁。Actor 身份解析由 provider 负责；未映射目标产生 STALE 错误而不是静默 miss，按下面的 provider 错误规则保留弹丸原状态。该公共 C 结构及包含它的 shot 布局变化要求所有调用方重编译，不声称旧二进制 ABI 兼容；BRCF/BRCE 不含此字段。
- provider 返回错误或伤害事务失败：弹丸 position 保持不变，错误显式报告；没有部分生命提交。后续可重试同一运动段。
- 每步开始先检查 `frame_start_ns >= deadline_ns`：到期弹丸静默销毁，不 raycast、不生成伤害或爆炸；未到期弹丸即使本步结束时跨过 deadline，也先完成整个本步运动，下一步帧开始才到期。参考依据为 `EntitySystem.cpp:730-732` 的 timer-before-entity-update 和 `:1206-1242` 的 `upper_bound(frame_start)`。直接测试恰好在边界、超过边界及到期步潜在碰撞均不生效；Cry 物理步相对 EntitySystem timer 的完整帧顺序和动态差分仍未验证。
- 已销毁或过期槽不再查询、推进或发射事件。clear/unbind/destroy 使本系统所有活跃弹丸失效，不能进入下一 level。

## 5. Session、事件与时间推进

BRCF/BRCE v1 的字段、长度和既有编码不变。旧配置没有 projectile 对象时，`break_combat_session_pump()` 必须继续执行原有即时命中，事件数字和输出保持兼容。Session 配置结构在 create/rebaseline 时按值复制，域对象、kernel、场景和回调 user 仍为借用；新增配置指针与统计尾字段要求旧二进制调用方重编译，不声称二进制 ABI 兼容。

显式 projectile 配置由服务端提供：域对象、speed、speed_scale、lifetime 以及可信 inherited-velocity provider。客户端不能通过 BRCF 选择这些参数。收到合法 BRCF 后仍先完成认证、连接 shooter、level、窗口和队列检查，再调用域发射入口；只有成功创建弹丸才把请求序号标记为 accepted。

- 发射成功只发一次 SHOT，transaction 为原 fire sequence；没有立即 DAMAGE。
- 每个弹丸在 Session 中按 projectile_id 保存 shooter 持久 id 和 prediction_handle 等通知上下文。发射前必须同时确认域槽和等容量通知上下文槽可用；任一耗尽都不扣弹、不标记 accepted。close/reopen 不复用该上下文；已发射弹丸不能误归到同 key 的新身份。
- 新增独立 owner advance 接口推进弹丸，并将碰撞结果交给同一事件构造与发送路径。成功改变生命时依次发 DAMAGE，再于跨越死亡阈值时发一次 DEATH；没有命中或生命未变不伪造 DAMAGE。命中、过期或 rebaseline 释放通知槽，任何退出路径都不能遗留永久占用的上下文。
- 网络 emit/publish 失败不回滚已发生的开火或伤害；稳定 event id 保持 Session 生命周期内不复用。
- rebaseline 清请求、弹丸通知上下文和域对象中的活跃弹丸；旧 level 的迟到请求和旧弹丸不得修改新关卡。
- advance 有明确重入保护；callback 重入不得重复积分或重复消费事件。

## 6. 真实物理与 core_app 接线

复用 `CoreAppCombatScene` 的真实 `physics_raycast_filtered_ignore()`、Actor proxy、持久 id 和当前 tick 场景记录。弹丸每段都在当前场景扫掠，而不是把发射时的 view tick 回退用于整段未来运动。

`core_app_combat_tick()` 的顺序固定为：同步真实位置/历史与可信射手速度 → 以 `CORE_APP_FIXED_DT`、当前 tick 和帧开始时间恰好推进一次已有弹丸 → 消费有界 BRCF 请求并创建新弹丸 → 既有 Aspect/事件发布。新弹丸至少到下一 owner tick 才运动；advance 在 pump 之前避免同 tick 先出生再移动。新增测试直接证明：目标不在出生点时不立即扣血；单步跨过目标仍命中；先撞墙不伤害后方 Actor；死亡/换关卡清理符合上述契约。可信射手速度从同 owner 的相邻真实位置和 `CORE_APP_FIXED_DT` 得到，首次绑定为 0；不得从客户端报文获取。

生产启用采用显式 opt-in，默认关闭的 combat 和已有即时命中回路不变。服务端 speed/lifetime 选择只用于本验收场景，不能写成 Cry 某把枪的通用参数。

真实进程验收继续使用生产 `core_app` 与独立 `test_core_app_net_client`，通过 Snowflake 的 socket/poller/TLS、AUTH-v2、BRCF、BRCE 和 Aspect，不新增第二套传输，不修改 Snowflake 或其 pin。测试必须等待并区分 SHOT 与之后的 DAMAGE/DEATH，不能仅用最终 health 掩盖实际即时命中。

本切片不交付弹丸模型、拖尾、声音、实体网络复制、客户端弹道预测或完整生产客户端。若需要展示弹丸位置，后续必须另行定义版本化协议和预测/校正，不在 BRCE 中暗中复用无关字段。

## 7. TDD、对抗与验证

每个生产行为先取得真实 RED，再最小实现 GREEN：

1. 缺公共 API/类型时先观察编译或链接 RED；桩加入后，有效发射/运动断言必须仍因行为缺失失败。
2. 域层：初速度与射手继承、非单位方向、发射不命中、后续运动、跨目标扫掠、普通遮挡、首次碰撞销毁、寿命、查询和活跃计数。
3. 原子性：NULL/NaN/Inf、零方向/合成速度、非法 speed/scale/lifetime/dt、帧开始时间与 deadline 溢出、非 owner、stale shooter、capacity=0/耗尽、武器拒绝、inherited-velocity/provider/伤害错误、通知上下文耗尽和输出不变。
4. Session：未认证/重复/乱序/错误 level 继续由旧路径处理；发射后只有 SHOT，advance 后才有真实命中事件；key 复用、rebaseline、通知重入、事件 id 与旧即时命中兼容。
5. 真实 core_app：物理 miss/命中/遮挡、固定 tick 只推进一次、生产服务端与独立客户端的延迟伤害闭环。
6. 变异：至少删除速度继承、取消方向归一化、把扫掠缩成零长度/仅终点、发射时提前伤害、命中后不销毁、重复 advance、容量满仍扣弹和旧配置改走 projectile；每项必须实际 RED 后精确恢复并重跑。

最低门禁为新增 focused、全部相关 kernel/combat/physics/network/core_app 回归、严格协议 fuzz、完整普通构建/CTest、no-tests 构建、ASan+UBSan/LSan 和适用的库级 TSan。新增 CTest 数量以 `ctest -N` 为准，条件 skip 不计 PASS。

最终 HEAD 必须重跑 crash/compat/CTest 配置合同；独立评审的 Critical/Important 必须先有能捕获缺陷的 RED 再修复。全部完成并核对远端 SHA 后才推送当前独立分支；没有 Actions 记录不等于 CI 成功。

## 8. 文档与完成边界

实施同步维护：

- `docs/design/items_weapons.md`
- `docs/design/cryengine_parity.md`
- `docs/design/online_session_network.md`
- `docs/design/core_app_integration.md`
- `docs/cross_engine/missing_capabilities.md`
- `docs/Implementation_Status.md`

当前事实区必须反映实际交付，历史段落保持原貌。每项结果区分 source-derived、unit、physics、loopback、sanitizer、CI 和 NOT RUN。

本切片完成也不能关闭：完整 projectile 参数和物理类型、重力/阻力、伤害随距离衰减、穿透、水面、反弹、爆炸、近战、散弹、弹丸实体/位置复制、客户端弹道预测、完整多人 Actor 分配、完整生产客户端、参考引擎动态差分、真实 GPU、跨机和实体平台。长期目标继续 active。

## 9. 假设与决策记录

- 既定用户目标已经明确要求检查、计划、TDD、文档及无问题后的远端提交；本规格在既定独立 worktree/branch 中执行，不重新询问已确定的方向，不合入 master。
- 当前 auto 模式不进行额外的设计问答；上述方案、范围和限制作为本次自主切片的决策记录。
- Snowflake 保持 `/home/timeshift/opensource/snowflake` 的既有 pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，只复用，不修改。
- 即使本切片全部通过，也只声明“权威匀速点弹丸及其当前场景闭环”有对应证据，不使用无限定的完全一致表述。
