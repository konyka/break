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
2. 每连接 drain 前后比较 `BreakWorldSessionStats.applied_packets`，只有计数实际增加才调用 client-view 私有 merge。`drained_packets`、分片到达、队列长度和 diagnostic World 非空都不能替代这个条件。
3. `break_authority_merge_apply` 返回 OK 后，既有 `report.written != 0` 路径保持不变；unchanged 路径必须同时满足 `entities==1`、`skipped==0`、`written==0`、`unchanged+kept==2`，才从 `world_authoritative` 的对应 prediction slot 读取组件 19/20。缺少任一组件则保持无效，不发布半快照。
4. 用局部 staged 快照填完元数据、原始值和三个方向分量后，一次性提交到该 slot。未 apply 的 diagnostic 变化、拒绝批次或他人 slot 的写入不得推进快照。
5. `yaw=0,pitch=0` 是合法看向 +Z 的视角，不能作为“未设置”哨兵；完整 unchanged merge 也能建立初始或新代快照。
6. close 立即使快照无效；rebaseline 在重新授权前使所有快照无效。查询还核对当前 `world_open`、session id 和 level generation，旧连接或旧关卡即使残留组件值也不能重新变为有效。
7. rejected merge 保留上一份仍属当前 session/level 的快照；close/rebaseline 后，rejected、malformed 或无新包的 drain 都不得复活旧快照。

```mermaid
sequenceDiagram
    participant R as 正式 remote
    participant S as Snowflake/World Session
    participant M as Authority merge
    participant A as Authoritative World
    participant Q as 只读快照查询
    R->>S: 所有候选slot写当前19/20的 BRWD full
    S->>S: owner drain且applied_packets增加
    S->>M: inbound id map + 当前连接grant
    M->>M: 校验连接、slot、组件和pitch门
    alt 接受写入，或完整unchanged
        M->>A: 写入或确认19/20
        A->>Q: 读取合并后的量化值
        Q->>Q: staged元数据+方向，单次提交
    else 拒绝或不完整
        M-->>Q: 不更新；当前代旧快照保持
    end
    Note over Q: close/rebaseline使旧代无效
```

### 客户端发送与独立 prediction 限制（2026-12-29 修订）

`remote_send_view` 不再调用 `remote_own_slot`。每次成功呈现一个新的服务端 World 包后，它深拷贝 presentation World，对固定 `{3+i,1}` 中实际同时具有组件 19/20 的槽写入当前量化 yaw/pitch，再沿用 full、`view_delta_id`、stream epoch 和既有发送路径。服务端 authority firewall 只接受当前连接拥有的 slot，因此共享 PSK、重复 key-id、匿名缺组件 10 和 slot 迁移都不需要客户端猜自己的槽；通用 `world_merge` 不变。

调用点仍位于 `remote_drain_world` 的单包 applied/presentation 成功路径，每个这样的包最多发送一次 full，不再以本地量化值等于呈现值为由抑制发送。初始 0/0、换代和重连的同值视角因此都会重新发出。代价是 unchanged 时也承担 clone、snapshot/full 编码、分片、带宽和服务端 merge/trace；这是本设计明确的流量取舍。

`view_sent` 只表示一个 full 的全部分片成功经过既有客户端发送入口，不是服务端 merge ACK。BRWC ACK 也不是 authority-merge 回执，本设计不虚构 merge ACK。

`remote_prediction_project` 与 `core_app_remote_prediction_world` 仍有意依赖唯一 `remote_own_slot`，本次不改变。重复/缺失身份或匿名缺组件 10 时，本地 prediction projection 和 prediction-world getter 仍回退到权威 presentation；能够发送权威视角不表示该独立限制已经解除。

### 共享 PSK 生产测试的协调回收（2026-12-29）

旧 dual 脚本让带固定自然 quit 的服务端与两个客户端并行结束；ASan 时序下服务端可能先退出，使仍有未 ACK 输入的客户端得到真实 CLOSED，也可能让最后视角缺少 fresh World 发送机会。测试现在从 `SERVER_SCENARIO` 生成去掉精确 `1500 quit` 行的常驻 scenario，未发生替换立即失败。scenario 语法仍要求 quit，因此追加最大 tick `1048576` 的哨兵；它有 supervisor 的有界 timeout 兜底，且测试必须观测 requested，不能靠自然 quit 通过。dual 客户端沿用 single 的 `100/120/300` 输入节奏，最终视角后保留 180 tick 的 fresh World 窗口，无需放宽原 launcher 60 秒上限。

服务端由复用的测试 supervisor 启动，两个 launcher 在客户端返回后先写实际返回码到自己的 done 文件，最后完成者写 stop-file；端口等待早失败会主动通知回收，避免并行 `execute_process` 等满服务端超时。CTest 等待 supervisor 和两个客户端全部结束，要求三者返回成功，并核对 `process.status` 为 `reason=requested、reaped=true`。

requested 使用真实 SIGCONT/SIGKILL 回收，不伪造优雅 shutdown，因此不依赖只在 shutdown 写出的 `network_client_view_stats/network_client_view` 汇总。测试仍断言客户端 applied/view_sent、每槽初始 +Z 和最终方向，并要求 A/B 最终方向分别只出现在一个不同 slot；这些判断直接读取每次 fresh merge 实时写出的 `network_authoritative_view`。dual 不产生优雅 shutdown 汇总，不声称另有 `rejected=0` 断言；非法 pitch 和越权拒绝由 direct 的真实 BRWD full 覆盖。single-client 仍走原有自然退出路径并保留其 `rejected=0` 断言。stop-file 只协调测试进程生命周期，requested 成功仍必须真实回收；这不是产品协议、remote 发送条件、authority merge 或 CLOSED 语义的变化。

本机实测普通 shared-PSK `ctest --repeat until-fail:10` 为 **10/10 PASS**，总计 **68.33s**；`/tmp/break-review32-asan` 在 `ASAN_OPTIONS=detect_leaks=0` 下同一命令为 **10/10 PASS**，总计 **192.84s**。最终普通九项 focused 为 **9/9 PASS**，总计 **21.99s**。这些是定向结果，不冒充全量 CTest 或远端 CI。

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
