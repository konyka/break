# core_app 权威客户端视角只读快照设计

日期：2026-12-27

## 目标与现状

正式 remote 已把本地视角量化为 World 组件 19/20，经 BRWD full、Snowflake Session 和每连接 authority merge 写入服务端的 `world_authoritative`。当前生产代码除最终诊断 trace 外不读取合并结果。本切片提供一个带连接、会话和关卡生命周期的只读快照，让后续战斗或交互代码可以消费**已合并**的视角，而不是读取客户端 inbound 或猜测默认零值。

本切片不改变开火、命中、交互或模拟结果。它只建立可独立验证的数据面，不能单独关闭“服务端读取合并的视角组件 19/20（交互与视线）”开放项。

## 方案比较

### 采用：合并后的只读权威视角快照

在 transport 内保存每个连接最后一次成功 merge 的视角及元数据，提供内部查询 API，并在成功 merge 时输出一条由该查询生成的诊断事件。直接测试覆盖合法、拒绝、断线、重连和换级；现有真实 client-view CTest 验证正式双进程链路。

优点是没有 wire、战斗或回放行为变化，生命周期可独立验证。限制是它只提供数据面，后续仍需定义开火时间对应或具体交互目标语义。

### 不采用：立即用合并视角替换或约束 BRCF

BRCF `view_tick` 是 core snapshot tick，不是 BRWD 视角修订号；服务端当前先 pump combat 再 drain/merge World。直接替换会使用旧视角，严格拒绝又会改变 accepted/ammo/ACK。combat shooter 与 prediction slot 身份也尚未统一，需要独立设计。

### 不采用：直接实现通用交互目标选择

该方案还需要候选实体集合、权威眼位、body 到 live Entity 映射、遮挡、优先级和 record/replay 扩展，远超本切片。

依据当前自主继续授权，采用第一种方案。

## 内部 API

在 `core_app_net_transport.h` 增加：

```c
typedef struct CoreAppNetClientViewSnapshot {
    bool valid;
    u32 slot;
    u64 session_id;
    u64 level_generation;
    u32 yaw;
    i32 pitch;
    f32 direction[3];
} CoreAppNetClientViewSnapshot;

BreakRuntimeError core_app_net_transport_client_view_snapshot(
    const CoreAppNetTransport *transport, u32 slot,
    CoreAppNetClientViewSnapshot *out);
```

- 只要 `out` 非空，入口先清零整个输出。
- `transport == NULL`、`out == NULL` 或 `slot >= CORE_APP_NET_MAX_CONNECTIONS` 返回 `BREAK_RUNTIME_INVALID`。
- 功能未启用、World 尚未打开、尚未成功 merge、连接已关闭或快照属于旧 session/level 时，返回 `BREAK_RUNTIME_OK` 和全零快照，`valid == false`。
- 成功时返回当前 slot、非零 session id、当前 level generation、原始量化 yaw/pitch 和单位方向。API 不分配、不加锁、不执行网络或 World 写操作，只允许 CoreAppThread 调用。

这是 core_app 内部 POD API，不进入线上格式或公共 C/C++ ABI。

## 生命周期与原子性

transport 为八个连接各保存一个快照，初始全部无效。

1. World open 在建立新 grant 前先使旧快照无效，map 分配失败也不能留下旧值。
2. 只有 `break_authority_merge_apply` 返回 OK 且 `report.written != 0` 后，才从 `world_authoritative` 的对应 prediction slot 读取组件 19/20。缺少任一组件则保持无效，不发布半快照。
3. 用局部 staged 快照填完元数据、原始值和三个方向分量后，一次性提交到该 slot。读取 diagnostic inbound、拒绝批次或他人 slot 的写入不得推进快照。
4. `yaw=0,pitch=0` 是合法看向 +Z 的视角，不能作为“未设置”哨兵。
5. close 立即使快照无效；rebaseline 在重新授权前使所有快照无效。查询还核对当前 `world_open`、session id 和 level generation，旧连接或旧关卡即使残留组件值也不能重新变为有效。
6. rejected merge 保留上一份仍属当前 session/level 的快照；close/rebaseline 后的旧快照不得保留为有效。

```mermaid
sequenceDiagram
    participant R as 正式 remote
    participant S as Snowflake/World Session
    participant M as Authority merge
    participant A as Authoritative World
    participant Q as 只读快照查询
    R->>S: 自己 slot 的组件19/20 BRWD full
    S->>M: owner drain + inbound id map
    M->>M: 校验连接、slot、组件和pitch门
    alt 接受且写入
        M->>A: 原子提交19/20
        A->>Q: 读取合并后的量化值
        Q->>Q: staged元数据+方向，单次提交
    else 拒绝
        M-->>Q: 不更新；当前代旧快照保持
    end
    Note over Q: close/rebaseline使旧代无效
```

## 方向换算

组件 19/20 均为 1/65536 圈。组件 19 是 wrapping u32，只有低 16 位决定一圈内相位；先取 `yaw & 0xffff` 再转弧度，避免把接近 `UINT32_MAX` 的负角直接变成巨大的正弧度而损失精度。组件 20 已被 merge 限制在 ±80°，按有符号 i32 转换。

```text
yaw_radians   = (yaw & 0xffff) * 2π / 65536
pitch_radians = pitch * 2π / 65536
direction     = (sin(yaw) * cos(pitch), sin(pitch), cos(yaw) * cos(pitch))
```

使用 double 中间计算，最终转为 f32。量化输入不会产生非有限三角函数结果。直接测试覆盖 +Z、±X、−Z、正负俯仰和 wrapping 负角；生产夹具 `yaw=4294904776,pitch=3126` 的六位小数方向为 `(0.272432,0.295235,0.915760)`。

## 生产诊断事件

成功提交快照后，通过新查询 API 取得当前值并追加：

```text
event=network_authoritative_view slot=0 session=1 level=1 yaw=4294904776 pitch=3126 direction=0.272432,0.295235,0.915760
```

每次成功 merge 可产生一条事件，测试取最后一条并同时检查元数据、量化值和方向。既有 `network_client_view` 和 `network_client_view_stats` 行保持原样，避免破坏历史诊断消费者。诊断事件不是送达、交互或开火计数。

## TDD 与验收

### Task 1：查询、换算与生命周期

在 `test_core_app_net_transport.c` 先写测试并观察缺 API/字段的真实 RED，再最小实现：

- disabled、未 open、未 merge、非法参数及输出清零；
- 自己 slot 合法非零和全零视角成功，元数据、原始量化值、方向和单位长度正确；
- 越界 pitch、他人 slot/组件拒绝后，当前代上一份快照不变；
- close、重连和 level rebaseline 使旧值无效，新 merge 后才以新 session/level 恢复；
- 变异“查询直接读取变化后的 diagnostic inbound”“把 0/0 当无效”“close/rebaseline 不失效”“错误把 2^32 当成一圈量化分母”分别产生区分性 RED，精确恢复后 GREEN。

### Task 2：正式生产回路

先给现有 `test_core_app_network_remote_client_view` 增加 `network_authoritative_view` 断言，旧实现因没有该事件而 RED；再接入成功 merge 后的查询与 trace。复用真实 core_app server、正式 remote、TLS/AUTH、Snowflake 和现有 scenario，不用测试 peer 代替。新增 CTest **0**，总数保持 **733**。

### Task 3：文档与完整门禁

新增第 **77** 个 delivered“core_app 权威客户端视角只读快照”，锚定 Task 1 实际最终 SHA；**14 open、32 kept** 不变，原“交互与视线”开放项保留。更新 `ecs_snapshot_replication_aoi.md`、`online_session_network.md`、两份 cross-engine 文档和 `Implementation_Status.md`。

运行 focused、适用的 ASan+UBSan+LSan/TSan、默认全部目标和 30 个显式 fuzz targets、完整 **733 = 729 PASS + 4 既有 SKIP + 0 FAIL**、fuzz **37/37**、七项合同 **7/7**、独立审查、无 `.git` archive 和短路径 clean checkout。普通推送后按实际 run/job/steps 记录 CI；success 但相关步骤 skipped 仍为 NOT RUN。

## 非目标

- 不用该视角替换、约束或拒绝 BRCF，不改 ammo、伤害、死亡或 projectile；
- 不做通用交互目标、视锥/LOS 选择、物品或载具行为变化；
- 不改 BRWD/BRCF/BRCE/BRPJ、消息 ID、schema、Snowflake 或 pin；
- 不合并 transport World 与关卡 World，不交付共享 live World 或跨 World 持久化；
- 不关闭完整 ActionMap、通用非零冷却、QNX、`#326` 或完整 CryENGINE parity。
