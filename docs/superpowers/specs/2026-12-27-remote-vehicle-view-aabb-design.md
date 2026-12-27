# 远端载具视线段/AABB fallback 设计

日期：2026-12-27

## 目标与参考语义

上一切片已为远端唯一载具 enter 交付“3 m 水平 reach + 当前权威视角 + 严格 dot > 0.8”。CryENGINE 默认 `CInteractor` 在没有 dot winner 时还有第二个选择路径：以眼位置为起点、眼方向乘查询半径为线段，对目标世界 AABB 做 `Overlap::Lineseg_AABB`；命中即可成为 box winner。它不是物理遮挡 raycast。

参考：

- `Interactor.cpp:264-300`：`viewDirection=GetDir()*m_lastRadius`，只有未刷新最佳 dot、当前没有 dot winner 且非空 AABB 时才测试线段；扫描结束仍无 dot winner 才采用 box winner。
- `Cry_GeoOverlap.h:330-344`：三个盒轴和三个叉积轴的 SAT，无除法；严格 `>` 拒绝使面/边/角接触算相交，内部起点也算相交。
- `Cry_Geo.h:257-262`：本路径的 `IsEmpty()` 是精确 `min==max`。
- `Entity.cpp:937-966`、`Cry_Geo.h:449-464`：世界 AABB 来自完整世界变换，不是忽略旋转的局部盒。

本切片为 Break 的现有唯一 chassis 盒实现这一 fallback，保持 dot 优先和所有既有录像兼容，不交付多候选 Interactor。

## 方案比较

### 采用：旋转后的精确世界 AABB + 六轴 SAT

复用 chassis 的 position、half extent 和 orientation，计算紧致世界 AABB；线段为 `eye + normalize(view_direction) * CORE_APP_VEHICLE_REACH`。这与参考的选择区域和边界语义一致，且保持纯计算和确定性。

### 不采用：球/圆柱近似

chassis 半尺寸 `(0.9,0.35,1.8)` 各向差异明显，包围球会扩大区域，内切近似会漏掉车身端部，都不能称为参考行为。

### 不采用：物理 raycast

raycast 会引入最近物理体和遮挡过滤语义，不是默认 Interactor 的目标盒 fallback；现有 BVH 的 `aabb_from_body` 还忽略 orientation，不能冒充精确旋转世界 AABB。

依据当前自主继续授权，采用第一种方案。

## 世界 AABB

在 vehicle 模块新增内部查询：

```c
bool vehicle_chassis_world_aabb(const RigidBody *chassis, AABB *out);
```

- 非空 out 先清零；NULL、非 `SHAPE_BOX`、非有限 position/half extent/orientation、负 half extent 或计算溢出返回 false。
- 零四元数按 vehicle 现有约定视为 identity；其它四元数先单位化。half extent 允许零，最终由 fallback 按参考空盒规则处理。
- 计算三个旋转局部轴 `rx/ry/rz`：

```text
world_half[i] = abs(rx[i])*half.x + abs(ry[i])*half.y + abs(rz[i])*half.z
min = position - world_half
max = position + world_half
```

- 输出必须有限且每轴 `min<=max`。identity、平移、Y 轴 90° 和任意旋转均与八角变换 min/max 一致；Y90 后 chassis 世界半尺寸为 `(1.8,0.35,0.9)`。
- 不修改现有 `aabb_from_body`、BVH 或物理 broadphase；本查询只服务交互目标。

## 线段/AABB 纯函数

在 core_app simulation 新增：

```c
bool core_app_level_user_view_segment_aabb_allows(
    const CoreAppLevelUserIntent *intent, Vec3 eye,
    f32 reach, AABB bounds);
```

- 仅 flags 精确为 `REQUIRED|VALID` 才可进入；NULL、legacy、REQUIRED/no-VALID 均 false，防止 fallback 绕过上一切片。
- eye、reach、bounds 必须有限，reach>0，逐轴 `min<=max`；精确 `min==max` 空盒 false，平面/线形退化盒仍按参考 SAT 处理。
- view direction 必须有限且长度>1e-6，单位化后构造 `end=eye+direction*reach`。
- 使用参考六式 SAT：`h=(max-min)/2`、`t=(start+end)/2-(max+min)/2`、`ld=(end-start)/2`，三个盒轴与三个叉积轴。任何严格 `>` 分离即 false，否则 true；面/边/角接触与内部起点均 true。
- 所有中间向量必须有限，避免 NaN 让全部比较为假而误判 true。不添加 epsilon，不使用除法或物理 raycast。

```mermaid
flowchart TD
    A[enter edge + applied intent] --> B{原3m XZ reach?}
    B -->|否| X[拒绝]
    B -->|是| D{dot > 0.8?}
    D -->|是| E[dot winner，允许]
    D -->|否| F{当前REQUIRED+VALID?}
    F -->|否| X
    F -->|是| G[旋转chassis世界AABB]
    G --> H{eye到eye+dir*3m线段与AABB相交?}
    H -->|否| X
    H -->|是| I[box fallback，允许]
    E --> J[既有vehicle_enter]
    I --> J
```

## 生产接线与兼容

`app_level_users_vehicle` 保持 reach 第一短路。reach 内先调用既有 `core_app_level_user_view_target_allows`；dot 成功立即允许，不计算 AABB。只有 dot 失败且 intent 当前 REQUIRED|VALID 时，才查询 chassis 世界 AABB 并调用线段 helper；任一步失败都 fail-closed。

- legacy 的 dot helper 已为 true，因此不会进入 fallback，旧 7/8 字段行为不变。
- REQUIRED/no-VALID、缺 applied intent、close/reconnect/rebaseline 后无效视角仍拒绝。
- eye 仍为 character+0.25Y，reach 仍为 3 m，目标仍是权威 chassis；local enter、exit、驾驶、session leave 和车辆物理不变。
- 12 字段 record/replay 已携带实际方向，本切片不改格式、不新增 wire、schema 或 Snowflake 逻辑。
- 只有一个候选，不引入 Cry 多候选的最近线距离排序；未来多候选必须另做严格 dot 全局优先与 box tie-break。

## TDD 与验收

### Task 1：世界 AABB 与 SAT 纯几何

先写缺 API 的真实 RED：

- `vehicle_chassis_world_aabb`：identity/平移、Y90、任意单位四元数与八角参考一致；零四元数 identity；NULL、非盒、负/非有限/溢出输入原子失败并清零。
- segment helper：单位盒、reach3 下 `eye=(1.5,0,-1.5),dir=(-1,0,0)` 的中心 dot 约0.707、旧 dot 门失败但线段穿盒，fallback true；`eye=(1.5,0,-2.0)` 同方向在 reach 内但距盒0.2，false。
- 面/边/角接触、内部起点、平行轴 true；真正分离 false；NULL/legacy/invalid、空盒、NaN/Inf、反向 bounds、零/负 reach、非有限中间值 false。
- 临时忽略 orientation、用球近似、去掉叉积轴或把边界严格性改错，相关测试分别 RED 并恢复。

### Task 2：真实 enter fallback 与既有回放

复用现有 `core_app_level_users_vehicle_view.log`，只把 tick60–69 的方向改为指向当时 chassis AABB 内非中心点。以实际 eye/chassis 计算：该方向对中心 dot≤0.8，旧 helper false；新 segment helper true，且 reach 内。tick80 +X 仍背向且线段离开 AABB，tick90 −X 仍走原 dot winner。

- 原超距 tick1=0、enter60=1、exit70=1、enter80=0、enter90=1、100 行和 101 quit 全部不变；旧 legacy 五事件不变。
- 新增直接几何断言使用与录像完全相同的 eye/chassis/direction bits，证明这是 box fallback 而非伪装的 dot 成功。
- 同一既有 CTest 运行 legacy+view，不新增 CTest，注册总数保持 **734**；既有正式 remote vehicle-view 回路继续通过。
- 变异“不接 fallback”“fallback 允许 invalid”“dot 失败后直接允许”“用未旋转 AABB”“删除 reach 条件”分别 RED 并恢复。

### Task 3：文档、审查与完整门禁

新增第 **79** 个 delivered“远端载具视线段/AABB fallback”，锚定真实生产实现 SHA；**14 open、32 kept** 不变，原“交互与视线”开放项保留。

更新 vehicle/core_app integration、online_session_network、ecs replication、两份 cross-engine 文档和 Implementation_Status。运行 focused、ASan+UBSan+LSan、适用 TSan、默认全部目标和30个fuzz targets、完整 **734 = 730 PASS + 4 既有 SKIP + 0 FAIL**、fuzz **37/37**、七项合同 **7/7**、逐任务/whole-branch审查、archive/clean。上一切片 TSan runtime 的 Lua longjmp 工具阻断若仍存在，继续如实记录，不伪写2/2。普通推送后按实际 run/job/steps记录远端，skipped/未选择为 NOT RUN。

## 非目标

- 不实现多候选 Interactor、最近线距离排序、通用 Usable 或 item/其它实体目标；
- 不做物理遮挡 LOS、OBB 精确命中、render proxy bounds 或 BVH 重构；
- 不改变 reach、dot 阈值、本地载具、exit、驾驶、物理或录像字段；
- 不改 wire、Snowflake、BRCF、伤害或 projectile；
- 不关闭完整“交互与视线”、共享 live World、QNX、`#326` 或完整 CryENGINE parity。
