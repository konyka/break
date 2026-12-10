# 弹丸距离伤害衰减设计

日期：2026-12-10

状态：Task 1–3 的可信配置、领域/Session 衰减和 core_app 生产接线已提交并通过各自独立评审；Task 4 最终评审的两项发现均已 ADDRESSED，复审无新增 Critical/Important 或 deferred/parked 发现。修复提交 `9e87b5f0744bd8385bfa058e62ff1e4f87f73ecc` 已完成首轮 fast-forward 交付；最终状态文档 HEAD 的完整 SHA 由最终 `ls-remote` 与交付回复确定，不在文档内自引用。本文仍不是完整 projectile、CryAction 或 CryENGINE 的完成声明。

## 1. 当前事实与目标

切片基线为 `d4e98b87330e81770e32f311c23f4e1e8df0a224`。该基线的 `break_kernel_projectile` 已提供固定容量、初速度继承、后续整段扫掠、首次碰撞销毁、帧开始到期、权威生命/死亡和真实 Snowflake 回路，但每次命中始终使用开火时的原始伤害。当前实现由 `5fdda4eae19e6f70fcf8f85ccbbae607dfd588b5`、`b0d5d2037daedab2db0696e60bce2e09c2e53874` 和 `94d26c00c297ed65a378ab24010f93aef0d248d3` 补齐下述有限切片。

本切片只补齐：**可信武器配置驱动弹丸在首次 Actor 碰撞时按 Cry 参考计算距离衰减，使用衰减后的伤害进入既有生命/死亡事务，并让 Session/Aspect 观察到同一结果。**

默认配置不改变即时命中、现有匀速弹丸、弹药、序号、BRCF/BRCE、事件顺序或 Snowflake 行为。

## 2. 固定参考与可观察契约

参考根目录：

```text
/home/timeshift/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742/Code
```

直接核对的源码：

- `Game/GameDll/Single.cpp:1499-1503`：武器伤害和 `fireparams.damage_drop_per_meter`、`damage_drop_min_distance` 进入 `CProjectile::SetParams`；player/AI 的分流不在本切片自动推断。
- `Game/GameDll/Projectile.cpp:582-590`：保存基础伤害、每米衰减和最小距离平方。
- 同文件 `:625-653`：发射时保存 `m_initial_pos=pos`、`m_initial_dir=dir`；初始方向不是由含继承速度的总速度反推。
- 同文件 `:405-488`：碰撞处理中，仅当 `drop>0.0001f` 且首次碰撞点相对发射原点的距离平方严格大于最小距离平方时，更新伤害。
- 首次满足条件时，先把衰减原点改为 `initial_pos + initial_dir * sqrt_fast_tpl(min_distance_squared)`；再计算碰撞点到该原点的浮点距离，执行 `damage -= (int)floor_tpl(drop * distance)`，最后钳到 `MIN_DAMAGE=5`。
- `Game/GameDll/Projectile.h:31`：`MIN_DAMAGE` 为 5。
- `Game/GameDll/Bullet.cpp:35-81`：`CBullet` 先调用基类碰撞处理，再用更新后的 `m_damage` 构造 HitInfo。
- `CryEngine/CryCommon/Cry_Math.h:370-375,399-403,462`：MSVC x86 的 fast sqrt 是 `rcp(rsqrt(x))`，可移植分支是 `sqrtf`；`:425,477` 的可移植 floor 是 `floorf`。
- `CryEngine/CryCommon/Cry_Vector3.h:305-309,811-824`：长度和长度平方使用 f32 分量运算。

本切片实现参考的**可移植 `sqrt_fast_tpl == sqrtf` 分支**。MSVC x86 的 rcp/rsqrt 近似、FMA 收缩差异和参考可执行程序动态差分仍未验证，不能声称跨平台逐位一致。

### 首次碰撞算法

对每个显式配置衰减的弹丸，设 `P0=launch.origin`、`D=launch.direction`（保留原始值，不归一化后替代）、`R=damage_drop_min_distance`、`K=damage_drop_per_meter`、`H=hit.point`、`B=shot.fire.damage`：

1. 若 `!(K > 0.0001f)`，伤害保持 B；负值和零与参考比较语义一样不会启用衰减。
2. 计算 `D2=(H-P0).len2()`。只有 `D2 > R*R` 才衰减，恰好等于阈值不衰减。R 是有限浮点，允许负值并像参考一样平方；定义时要求平方结果有限。
3. 首次越过阈值时，`Pdrop=P0 + D*sqrtf(R*R)`。这里必须使用原始 D；不能用当前速度方向、归一化方向或继承速度替代。
4. `L=(H-Pdrop).len()`；伤害为 `B - floorf(K*L)`，随后若小于 5 则取 5。
5. 钳制只在实际进入衰减分支时执行。因此 B<5 且未越阈值时仍为 B；B<5 且越阈值后可能成为 5，这是参考行为，不按直觉改成“最多只能降低”。
6. 当前弹丸首次碰撞即销毁，不实现穿透，所以不需要 `m_firstDropApplied`、碰撞后衰减原点或多次命中累计状态。

所有期望必须能手算或由独立的参考公式测试夹具计算，不用生产函数反推期望值。

## 3. 方案比较

### 采用：武器描述配置 + 弹丸内部快照

在 `BreakKernelWeaponDesc` 末尾追加：

```c
f32 damage_drop_per_meter;
f32 damage_drop_min_distance;
```

树内旧六字段初始化均显式补入两个 0，成员式旧夹具通过完整零初始化保持默认；旧即时命中不读取它们。弹丸在武器开火成功后，按返回的 weapon id 快照这两个参数及发射原点、原始方向。碰撞时先得到有效伤害，再用同一个值填写 `BreakKernelCombatShot.fire.damage` 和 `BreakKernelDamage.damage`。

优点是与 Cry 的 fireparams 来源一致，不复制 Session 配置，不让客户端控制参数，也不改变旧开火意图的字段或既有网络协议。

### 不采用：Session 另配一套衰减参数

这会形成武器与 Session 两处真相，换代和重绑时更容易不一致，也不符合参考的 fireparams 来源。

### 不采用：通用伤害修饰回调

回调可表达更多规则，但会把参考语义推给宿主，测试只能证明“调用了回调”，不能证明距离阈值、floor 和最小伤害已经对齐。

## 4. 领域接口、存储与错误边界

不新增公共伤害计算函数，不扩大 `BreakKernelProjectileLaunch` 或公共 `BreakKernelProjectileView`。`ProjectileSlot` 内部新增：

```c
Vec3 initial_position;
Vec3 initial_direction;
f32 damage_drop_per_meter;
f32 damage_drop_min_distance_squared;
```

`break_kernel_weapon_define` 对两个新增字段执行有限性检查，并要求最小距离平方有限。非法值返回 INVALID，不定义武器、不覆盖旧状态。有限负 drop 合法但禁用；有限负最小距离按平方生效。该安全校验不延伸到参考没有定义的 NaN/Inf 行为。

`break_kernel_projectile_fire` 仍在旧 `break_kernel_weapon_fire` 成功后一次提交槽。衰减快照不改变容量预留、弹药、冷却、序号或失败时输出不变的保证。

衰减启用时，碰撞点、差值、长度、平移原点及乘积必须可安全计算。遇到 NaN、非有限中间值或无法安全执行整数转换时，该弹丸报告 INVALID，保持原位置/槽且不调用伤害事务、不发完成通知；其它槽继续按既有逐槽错误规则处理。不复制参考中超范围 float→int 的未定义行为。

普通遮挡、过期、miss、provider 错误、死亡 shooter/target、重入和换代语义不变。衰减不改变“伤害事务失败则保留弹丸原状态”的规则；有效伤害在调用事务前计算到局部变量，失败不提交新的槽状态。

为 projectile 生产源和其直接测试追加既有 `-ffp-contract=off` 源属性，避免 FMA 改变长度和阈值比较。该措施不是跨平台逐位一致证明。

## 5. Session 与生产配置

Session 无需新增配置字段。现有 projectile 域在命中后产生的 shot 已携带最终伤害；测试同时断言 `shot.fire.damage`、生命事务结果、DAMAGE/DEATH 顺序和事件健康值，防止“领域扣血正确但通知仍使用原始伤害”。

`CoreAppCombatTransport` 末尾追加同名 `projectile_damage_drop_per_meter`、`projectile_damage_drop_min_distance`，由宿主提供。`core_app_combat_create` 按值保存；weapon prepare 把它们写入本场景的 `BreakKernelWeaponDesc`。非 projectile 模式下非零值拒绝；非有限值或平方溢出拒绝，不能只依赖稍后的 weapon define 才报错。

`CoreAppNetTransportConfig` 增加同名配置，transport 校验前提、按值复制并传入 `CoreAppCombatTransport`。现有默认零值保持不变。本切片不增加 CLI 参数，也不新增衰减专用网络消息或客户端模式；通过公共 C 配置进入真实 core_app 物理场景。命令行暴露和衰减专用跨进程验收仍是后续工作。

## 6. TDD 与验收

每个生产行为先取得真实 RED；缺字段/符号的编译 RED 后，还要以最小兼容桩取得行为 RED。

### 6.1 武器定义

- 新字段默认零通过；负 drop、阈值 `0.0001f` 及其下方值保留参考禁用语义。
- 正/负最小距离平方等价；NaN、Inf、平方溢出均 INVALID 且原武器状态不变。
- 非 owner、重复定义、旧非法矩阵和公共 C++20 头回归不削弱。

### 6.2 弹丸领域

至少覆盖：

- 未越阈值和恰好越阈值不扣衰减；严格大于才衰减。
- 手算示例：B=20、K=0.5、R=4、P0=(0,0,0)、D=(0,0,1)、H=(0,0,10)，Pdrop=(0,0,4)、L=6、floor(K*L)=3，最终伤害 17，目标 health=83。
- 小数 floor 边界、非零发射原点、非轴向命中、非单位原始 D、继承速度不得改变 Pdrop。
- `K=0.0001f` 与负值禁用；远距离大衰减钳到 5；B<5 在阈值两侧的区别。
- 衰减后的 shot/fire/damage 使用同一值；普通遮挡和 miss 不计算伤害。
- 非有限 hit point/中间值不扣血、不清槽、不计 impact，输出 first_error 正确。

实际变异至少包括：把严格 `>` 改成 `>=`、跳过衰减原点平移、使用归一化/速度方向、四舍五入代替 floor、去掉最小伤害钳制、只改伤害事务而不改 shot。每个变异必须 RED 后精确恢复并重跑。

### 6.3 Session 与真实 core_app

- Session projectile 用例取得延迟的衰减伤害，SHOT 仍先于 DAMAGE；死亡事件仍唯一。
- 真实 `test_core_app_combat` 场景通过 transport 配置启用衰减，至少验证一次真实 capsule 命中和最小值钳制；默认 projectile 与即时命中的旧数值不变。
- net transport 测试覆盖默认零、合法复制、缺 projectile/combat/aspect 前提和非法浮点拒绝。
- 既有生产服务端 + 独立客户端 projectile loopback 必须原断言通过，证明未启用衰减时协议与数值兼容；不把它写成衰减已跨进程验证。

### 6.4 完整门禁与文档

- 新领域、武器、Session、公共 C++20、runtime、transport、旧 hits an 和新旧真实 loopback focused CTest。
- 全部 fuzz、no-tests core_app、ASan+UBSan/LSan 和适用库级 TSan。
- 完整普通构建和未过滤的全量 CTest；fuzzer 按 CI 显式构建，条件 skip 不计 PASS。
- 独立评审 Critical/Important 必须先 RED 再修复。
- 最终 HEAD 重跑 crash/compat/CTest 配置合同；文档改变 HEAD 后重新执行。
- 更新 `items_weapons.md`、`online_session_network.md`、`core_app_integration.md`、`cryengine_parity.md`、`missing_capabilities.md`、`Implementation_Status.md` 和对应计划。
- 全部通过后只 fast-forward 推送 `cryengine-behavior-parity`，不强推、不合入 master；核对真实 SHA、Actions 和 PR，空列表不等于 CI 通过。

parity 契约新增稳定 id `CRY-ACTION-PROJECTILE-DAMAGE-DROP-001`，证据限定为 source-derived、unit、Session 与真实 physics；衰减专用 loopback、动态参考差分和实体平台保持 NOT RUN。

## 7. 明确不交付

穿透及连续碰撞衰减、水面、反弹、重力、阻力、爆炸、近战、散弹、弹丸实体/位置复制、客户端预测、完整生产客户端、player/AI 自动选择衰减、CLI 参数、衰减专用跨进程场景、MSVC fast-sqrt 实测、参考动态差分、真实 GPU、跨机和实体平台均不在本切片完成范围内。长期 CryENGINE parity 目标继续 active。

## 8. 自动模式决策记录

- 用户持续目标已明确要求检查、计划、TDD、文档及无问题后的远端提交；当前自动模式不进行额外问答，以上范围作为本次自主小切片的决策。
- 无需视觉辅助；本设计没有布局、图形或视觉方案选择。
- 网络只复用 `/home/timeshift/opensource/snowflake` 的既有 pin `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改、不复制其源码。
- 在现有外部管理的 `.worktrees/cryengine-projectile-remote` 工作区继续，保留原 `.worktrees/cryengine-behavior-parity`，不重写已推送历史。

## 9. 最终评审与实际交付状态

- 最终评审的字段布局 Important 与引用 Minor 均已修复并获 reviewer 确认 **ADDRESSED**；复审无新增 Critical/Important，也没有 deferred/parked 发现。修复提交为 `9e87b5f0744bd8385bfa058e62ff1e4f87f73ecc`。
- 修复后 focused **9/9**、fuzz **35/35**、完整普通 CTest **645 PASS + 4 个既有条件 SKIP + 0 FAIL/649**，修复提交上的三项最终 HEAD 合同 **3/3 PASS**。早期 sanitizer 证据仍只覆盖报告列出的 focused/库级范围，不是全进程 TSan 或本次布局/文本修复的新 sanitizer 运行。
- 首轮推送前远端为 `d4e98b87330e81770e32f311c23f4e1e8df0a224`；`git push origin HEAD:refs/heads/cryengine-behavior-parity` 后，`ls-remote` 实际返回 `9e87b5f0744bd8385bfa058e62ff1e4f87f73ecc`。没有强推、创建 PR 或合入 master。
- 首轮分支 run list 为空，PR 查询为 `[]`。主 CI 的 master push/PR、schedule、workflow_dispatch 触发条件均未由该分支 push 满足，故 CI **NOT RUN**、PR 不存在。最终状态文档提交仍须以自身 HEAD 通过三项合同后再 fast-forward；其 SHA 由最终 `ls-remote` 和交付回复记录。
- 衰减专用 loopback、CLI、MSVC fast-sqrt、动态参考差分、真实硬件、跨机和完整 CryENGINE parity 继续未交付或 NOT RUN；长期目标保持 active。

## 后续交付补充（2026-12-10）

后续切片 `docs/superpowers/specs/2026-12-10-projectile-damage-drop-loopback-design.md` 已在同一分支补齐正式 CLI 与衰减专用本机 Snowflake loopback。新场景以 drop=1000、minimum=0 将每发有效伤害钳到 5，实测 accepted=21、DAMAGE=20、DEATH=1、health=0、delayed_hits=20、quiet_frames=1、protocol_errors=0；旧 projectile 数值与 BRCF/BRCE 未改变。

该后续证据只扩展 CLI 和 loopback 验收，不改变本文的首次碰撞算法、领域边界或原设计历史。动态参考差分、真实 GPU、跨机、实体平台、弹丸复制/预测及完整 CryENGINE parity 仍未完成。
