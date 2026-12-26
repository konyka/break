# 服务端武器射程权威设计

日期：2026-12-26

## 目标与现状

`BreakCombatFireRequest.max_distance` 是线传客户端声称值。现有 `resolve_server_aim` 已把 hitscan/projectile 起点换成服务端位置，但 hitscan 实际 raycast 长度仍来自该请求或由它重建；客户端可以提高声称值扩大命中范围。

本切片让武器注册方提供权威射程，并在不修改 BRCF/wire 的前提下约束两条 Session 路径。较小客户端值仍表示较短瞄准距离，较大值被服务端收窄而不是作为协议错误拒绝。SHOT/ammo/replay 流程保持：接受的是一次合法开火，超出射程的结果由现有 MISS/EXPIRE 规则决定。

## 方案比较

### 采用：武器描述符 + Session 入口收窄 + kernel hitscan 居中封顶

`BreakKernelWeaponDesc` 持有权威值。Session 在分支前收窄本地 request，使 server-origin 重建使用同一上界；`break_kernel_combat_fire` 在调用 hit provider 前再次封顶，覆盖不经过 Session 的本地宿主。

### 不采用：仅 Session range 回调

新增平行配置容易与武器注册脱节，也不能保护直接调用 kernel combat 的宿主。相同武器属性应由同一描述符拥有。

### 不采用：超射程请求直接拒绝

这会把合法的“射程外开火/未命中”变成客户端协议错误，并改变 ammo、replay 和 SHOT 语义。封顶更接近现有 raycast range 参数和 Cry 武器射程边界。

## 公共配置与查询

在 `BreakKernelWeaponDesc` 的现有 `has_recoil_max` 之后追加字段，保持已有聚合初始化中所有旧字段的位置：

```c
f32 max_distance; /* finite, >= 0; 0 preserves legacy unlimited behavior */
```

`break_kernel_weapon_define` 在首次注册写入前要求该字段 finite 且非负；NaN、Inf、负值返回 `BREAK_KERNEL_INVALID`，原武器注册保持不变。0 只用于源码/旧夹具兼容，生产 core_app 必须显式配置正值。

新增只读查询，供 Session 在消费 ammo 前取得当前装备武器的权威射程：

```c
BreakKernelError break_kernel_weapon_max_distance(
    const BreakKernel *kernel, Entity shooter, f32 *out_max_distance);
```

参数、owner 和 equipped-slot 错误顺序与 `break_kernel_weapon_ammo` 一致；失败不改变输出。成功返回 0 或正有限值，不分配、不修改武器/库存。

## Session 与 kernel 数据流

```mermaid
flowchart TD
    W[BRCF 客户端 max_distance] --> S[Session 通过身份/replay/level 校验]
    K[服务端已装备武器 max_distance] --> Q[只读查询]
    Q --> S
    S --> C{服务端值大于0且客户端值更大?}
    C -->|是| M[本地 request 收窄到服务端值]
    C -->|否| N[保留较小客户端值或旧无限语义]
    M --> B{射击路径}
    N --> B
    B -->|hitscan| O[服务端起点/方向重建]
    O --> R[kernel 在 raycast 前再次封顶]
    B -->|projectile| P[既有服务端 speed/lifetime 发射]
```

### Hitscan

- 无 `shooter_origin`：分支前的 request 已收窄，后续 spread 和 raycast 使用该值。
- 有 `shooter_origin`：`resolve_server_aim` 仍根据收窄后的声称点求服务端方向；其几何长度可能因客户端/服务端起点不同而更大，因此交给 kernel 前还要取 `min(length, authoritative_max)`。
- `break_kernel_combat_fire` 在成功取得 fire intent、调用 hit provider 前再次执行相同上界。 ammo 消耗和 SHOT 事件不因封顶新增失败分支。
- damage drop、遮挡、回溯 tick 和最近命中规则不变；只限制 raycast 可达距离。

### Projectile

- 分支前收窄后的 request 用于 server-origin 瞄准点重建；BRPJ/BRCE 没有独立 `max_distance` 字段，不得虚构事件镜像射程断言。方向测试应直接比较 BRPJ SPAWN 的服务端 initial direction。
- 实际飞行仍由既有 `BreakCombatProjectileConfig.speed`、`speed_scale`、`lifetime` 和服务端继承速度决定；本切片不新增第二套 projectile 距离积分或把 max_distance 换算成 lifetime。
- 因而客户端提高 max_distance 不能延长 projectile 生存时间或命中距离。若未来需要逐武器 projectile 射程，应另设独立规格。

## core_app 配置与兼容

core_app 唯一武器显式设置 `max_distance=2000.0f`，与现有正式 remote input 的 2000 相同，因此诚实客户端行为不变。服务端仍忽略超过 2000 的篡改值。BRCF 字节、版本、消息 ID、BRPJ/BRCE、Snowflake 和网络 schema 不变。

新增字段位于描述符末尾，现有零初始化得到 0，保持旧配置行为。项目使用 `-Werror=missing-field-initializers`，因此所有既有位置聚合初始化必须在 Task 1 机械追加尾部 `0.0f`，包括 Session、kernel projectile 和 core_app 夹具；不得关闭警告或留下不可构建的中间提交。core_app 生产描述符在 Task 1 同样先显式补 0，Task 2 再以行为测试改为 2000。新查询进入 C++20 精确签名检查；没有新依赖或 CTest 注册。

## TDD 与验收

### Kernel 与描述符

- 先以缺字段/缺查询编译 RED 证明新测试有效。
- 描述符 negative/NaN/Inf 注册失败且原子；0 保留旧行为；查询覆盖 NULL、非 owner、未装备和成功输出。
- kernel combat 在配置 5、请求 100 时 provider 实际收到 5；请求 2 时仍收到 2；0 配置保持 100。测试同时检查 ammo、伤害/SHOT 与现有失败原子性。

### Session 两条路径

- hitscan 无 server-origin 与有 server-origin 各覆盖大值封顶、小值不放大；有 origin 的旧重建长度大于上界时，provider 仍只能看到上界。
- projectile 使用超大客户端值和不同的客户端/服务端起点，BRPJ SPAWN initial direction 必须对应收窄后的声称点；推进超过服务端 lifetime 后仍 EXPIRE，不能靠客户端值继续命中。既有 spread、起点篡改、伤害、死亡、库存和 replay 用例保持通过。
- core_app 检查武器描述符显式 2000，并运行现有生产 hitscan/projectile/remote fire 组合。无需为测试增加生产 CLI。

### 最终门禁与文档

focused、ASan+UBSan+LSan、纯库 TSan、完整默认构建、732 项 CTest、独立 fuzz、七项合同、独立审查、archive/clean Git checkout。新增 CTest **0**；台账预计 **73→74 delivered**，开放行数不变。普通推送后按实际记录 CI/Windows/Proton/Snowflake/QUIC。

## 非目标

- 新 wire、客户端预测/回滚、散布、helper/muzzle、真实 weaponPosition、弹药类型协商；
- 新的 projectile 飞行距离积分、逐武器 lifetime 换算或修改既有 speed/lifetime；
- 共享 live World、通用权威 simulation 合并、跨 World 持久化；
- QNX、`#326` 和完整 CryENGINE parity。
