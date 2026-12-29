# Projectile 服务端实际射程设计

日期：2026-12-26

## 目标

前一切片的 `BreakKernelWeaponDesc.max_distance` 已约束 hitscan 和 Session 瞄准重建，但 projectile 仍只受 speed/lifetime 限制。本切片让同一武器字段也限制 projectile 的实际飞行距离，不新增公共配置或 wire。

core_app 已把武器值显式设为 2000；本切片自动继承该配置。0 继续表示旧无限射程，正值表示从 initial position 起累计的世界单位上限。

## 方案比较

### 采用：kernel projectile 私有 slot 累计实际段长

`break_kernel_projectile_fire` 已成功取得 `shot.fire.weapon_id` 和注册武器描述符，可直接把 max_distance 存入私有 slot。每个 advance 按实际 velocity*dt 段长累计，不依赖 Session，也不要求调用方新增 launch 字段。

### 不采用：max_distance / speed 换算 lifetime

继承速度会改变实际位移，单一 speed 换算不能表达真实飞行距离，还会混淆寿命到期与射程到期。

### 不采用：只改 Session launch

这会新增公共聚合兼容负担，并使直接调用 kernel projectile 的宿主绕过射程。武器与飞行都是 kernel 已有职责，居中实现更完整。

## 私有状态与发射

`ProjectileSlot` 增加：

```c
f32 max_distance;
f64 distance_traveled;
```

成功 `break_kernel_weapon_fire` 后，从同一 `shot.fire.weapon_id` 的注册描述符复制 max_distance，distance_traveled=0。描述符已在注册时保证 finite/nonnegative；slot 清空/复用时两字段一起归零。累计使用 `f64`，防止 `f32` 在大于 2^24 的累计值上加 1 停滞。

不修改 `BreakKernelProjectileLaunch`、`BreakKernelProjectileView`、公开函数签名或既有聚合初始化。

## Advance 事务与边界顺序

对每个 active projectile，先保持现有 deadline 检查，再计算 raw delta、candidate 和 length。方向仍由包含继承速度的实际 delta 归一化。正常有限非零长度保留原 `f32` 平方和、`sqrtf` 与方向计算；平方结果溢出，或非零 delta 的平方和下溢成长度 0 时，改用 double 计算长度和方向。未收窄的溢出仍报告 INVALID，下溢得到的可表示非零长度则正常 raycast/advance，不能静默停留。

若 max_distance>0：

1. `remaining=(f64)max_distance-distance_traveled`，正常 active slot 必须为正有限值。
2. 当 raw length>=remaining，本 tick 到达射程边界：direction 不变，把用于 raycast 的 length 和 candidate 位移收窄到 remaining。溢出段也按 double 实际长度参与此比较，只有实际收窄后才不再报原 INVALID。
3. 当 raw length<remaining，保持原段长。
4. 无论是否收窄，只调用一次既有 hit provider；射程外段不进入 raycast。

```mermaid
flowchart TD
    D[实际 velocity*dt，含继承速度] --> L[归一化方向与 raw length]
    M[max_distance-distance_traveled] --> R{raw length >= remaining?}
    L --> R
    R -->|是| C[段长/candidate 收窄到 remaining]
    R -->|否| N[保留原段长]
    C --> H[一次既有 raycast]
    N --> H
    H -->|边界内 target| I[IMPACT/伤害]
    H -->|边界内 blocked| B[BLOCKED]
    H -->|未命中且未达射程| A[提交 position；累计段长；advanced]
    H -->|未命中且达射程| E[提交边界位置后退休；EXPIRED]
```

边界内 target 或 blocked 优先于射程到期，沿用现有完成顺序。恰好位于 max_distance 的 target 可命中；超过它的 target 因 provider 收不到超出段而不能受伤。无命中到达边界时记 `expired`，不记 `advanced`，slot 只清理一次并回调 `BREAK_KERNEL_PROJECTILE_EXPIRED`；不新增 retirement 原因。

未达射程时按原逻辑提交 candidate，并把实际使用的段长累加到 `f64 distance_traveled`。max_distance=0 不启用射程封顶，仍只按 lifetime/blocked/impact 完成；非零段的平方下溢使用上述 double 兜底，其余旧行为不变。

## 保持不变的语义

- speed、speed_scale、lifetime、deadline、inherited velocity 和确定性顺序；
- damage drop 仍以 initial position/hit point 计算，边界命中不改变伤害公式；
- IMPACT/BLOCKED/EXPIRED 回调、capacity、reentry/busy、错误隔离和 active_count；
- 除末节零请求修正外，Session 的 ammo/replay/BRPJ/BRCE、Snowflake 和 wire。

## TDD 与验收

### Kernel projectile

在现有 **33** 项基线上先写测试并证明旧实现 RED，预计增至 **36**：

- 大于剩余射程的单 tick raw delta 被收窄，provider 只看到 remaining；无命中后同 tick EXPIRED，非 advanced，无伤害。
- 多 tick 累计后最后一页只走 remaining；继承速度增大 raw delta 也不能越过上限。
- 恰好边界 target 可 IMPACT，边界外 target 不受伤；边界内 blocked 保持 BLOCKED。
- max_distance=0 保持旧 advance/lifetime 行为，既有 33 项全回归。

变异至少覆盖“只限方向不限段长”“每 tick 重置累计”“先 expire 再 raycast 导致边界命中丢失”，并精确恢复。

### Session 与 core_app

新增一个 Session 用例，预计 **59→60**：服务端武器射程小于 speed*dt 且 lifetime 很长，客户端提供更大 max_distance；SPAWN 后 advance 在射程处 EXPIRED，射程外 target 无伤害，证明实际 Session 继承同一武器值。既有 0.001 秒 lifetime 用例仍按寿命到期，两种原因不得混淆。

core_app 不需新配置或 CLI；运行既有 hitscan/projectile/remote fire 和生产组合，确认 2000 对诚实客户端无回归。

### 最终门禁与文档

focused、ASan+UBSan+LSan、纯库 TSan、默认全部目标、732 项 CTest、独立 fuzz、七项合同、独立审查、archive/clean Git checkout。新增 CTest **0**；台账预计 **74→75 delivered**，开放行数不变。普通推送后按实际记录远端结果。

## 非目标

- 新公共 launch/view 字段、wire、消息 ID 或 projectile retirement 类型；
- 新的客户端预测/回滚、弹道重力或物理材料模型；
- 共享 live World、跨 World 持久化、QNX、`#326` 和完整 CryENGINE parity。

## 修正（2026-12-29）：数值边界与客户端零射程

公共累计回归使用 `max_distance=16777218`、方向 `(1,1,0)`、speed=16777218、origin `(-11863284,-11863284,0)`。首段保持实际 `f32` 长度 16777216；两个 `dt=2^-24` 小段各为 1，第二个小段达到上限并恰好 EXPIRED 一次，active=0，再次 advance 不产生 provider 调用。

speed=1e20、单位方向、dt=1、上限 5 时，虽然 `f32` 段长平方溢出，double 实际长度仍用于到达判断，candidate 与 provider 都收窄到 5，同 tick EXPIRED 且无错误。speed=1e-30、dt=1 的非零段即使平方下溢，也执行一次有限非零 raycast 并提交对应位置。非法 launch、非有限 delta/candidate、未收窄溢出及非法 dt 的拒绝不被放宽。

关联 Session 修正：注册 `shooter_origin` 后，若客户端请求 `max_distance=0`，即使 claimed 等于 client origin 而不等于 server origin，也不再以两者差值重建射线。hitscan/projectile 都在服务端瞄准 helper 中明确拒绝，ammo、velocity 查询、pending/SPAWN、raycast、damage 和事件均无副作用。未注册 origin 的行为不变；合法正射程、服务端武器封顶以及武器描述符 `max_distance=0` 的无限射程兼容均不变。

新增回归在旧实现上实测 projectile **36 PASS + 3 FAIL / 39**、Session **60 PASS + 2 FAIL / 62**；修复后为 projectile **39/39**、Session **62/62**、weapons **32/32**、kernel combat **12/12**，四项聚焦 CTest **4/4 PASS**。只扩展现有两个测试源，无新增测试文件或 CTest 注册，本次不运行全量构建。
