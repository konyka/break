# BRWD/v2 生产身份发布设计

日期：2026-12-25
状态：规格已确认，待实施；隔离基线已通过。

## 1. 目标与独立验收边界

在既有 BRWD/v2 编解码和每连接接收事务之上，交付 core_app 的权威身份自动发布：服务端按连接发送 full/delta 身份记录，生产远端客户端按连接接收并查询同一身份。核心不变量是 **World 快照和身份映射必须来自同一历史基线，并在同一 attempt 中发布、确认和释放**。

真实验收沿用 Snowflake 固定提交 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、现有 `BreakNetReactor`、TLS/AUTH-v2、BRFG 分片和 World Session，不修改 Snowflake 产品源码，不新增网络依赖。

### 非目标

- aspect 线格式、共享 live World、跨 World 换级身份迁移、通用多人/NPC 身份和权威 simulation 合并。
- 公网、跨机、真实 GPU/声卡或完整 CryENGINE parity。
- 战斗裁决、预测回滚、QUIC、NAT 或新的 Session 消息 ID。
- 用当前映射简单对比最后 ACK 来生成 delta；该捷径不能处理连续未确认发布。

## 2. 现状与基线

隔离工作树为 `.worktrees/brwd-world-identity-production`，分支 `brwd-world-identity-production`，基线为 `a3d846f04bf6a92fe28879165b73c79872f3b341`。

- BRWD/v2 已支持 World+身份联合接收、目标 hash、每连接接收映射和 last-good 回滚。
- `BreakWorldSession` 的发布端仍编码 v1；历史项只保存 `BreakWorldSnapshot`，没有身份基线。
- core_app 的 `client_view_ids` 只绑定 8 个预测槽，不能表示两个固定对象及完整权威 World。
- 发布 attempt 已固定 snapshot、payload 和 fragment cursor，续发字节不变；身份必须进入同一不可变 attempt。
- `test_core_app_net_transport`、`test_world_session`、`test_world_session_loopback` 基线为 **3/3 PASS，0 FAIL**，不能据此宣称生产身份发布已实现。

## 3. 方案比较

### 方案 A：Session 原生身份历史（采用）

为每个发布 attempt 保存 World 快照及映射快照，ACK 后推进同一 confirmed 基线。优点是 full/delta、重试、背压和恢复语义完整；代价是扩展历史所有权与释放路径。

### 方案 B：仅以当前映射对比最后 ACK

实现较少，但连续未确认发布会生成错误身份基线。拒绝。

### 方案 C：以普通 ECS 组件表示身份

组件过滤、schema 和 AOI 会改变身份可见性，也无法自然表达整表重绑与位置交换。拒绝。

## 4. 分层与架构

```mermaid
flowchart TB
    subgraph Authoritative[core_app 权威状态]
        World[World / immutable snapshot]
        IDs[独立权威身份映射]
    end
    subgraph Publish[World Session 每连接发布]
        Attempt[不可变 attempt：World + map + payload + cursor]
        History[历史项：World + map + bytes]
        Confirmed[ACK 后的 confirmed World + map]
    end
    subgraph Receive[生产远端客户端]
        Drain[owner drain 联合事务]
        Query[每连接只读身份查询]
    end
    World --> Attempt
    IDs --> Attempt
    Attempt --> History --> Confirmed
    Attempt -->|full/delta 身份记录| Drain --> Query
```

`client_view_ids` 继续服务原有 prediction scope 与 authority merge，不复用、不改 id。新权威映射只属于 v2 生产发布。

## 5. World Session 发布合同

### 5.1 配置与所有权

在 `BreakWorldSessionConfig` 末尾追加独立的可选发布配置：

```c
const BreakNetEntityMap *identity_publisher;
```

- `NULL`：v1 行为完全不变。
- 非 NULL：启用 v2 发布；映射由调用方拥有，必须比 Session 活得更久。Session 在 attempt 创建时深拷贝，不读取调用方后续变化。
- 既有 `identity_capacity/identity_first_id/identity_world_key` 继续只控制接收；发布与接收不得共用一张可变映射。

每个历史项和 confirmed 都各自拥有映射快照。attempt 创建时即完成 clone 和编码，分配失败在发送首片前返回 `OVER_LIMIT`，不得产生部分发布。

### 5.2 基线选择

- `confirmed == NULL` 或 `force_full`：full。
- 否则 base 与当前 World 规则一致：最新未确认 history，若没有则 confirmed；身份基线必须取同一项的映射。
- full 清空旧历史和 confirmed World/map；新 full 的 World/map 进入 history。
- ACK 精确匹配后，将被确认项的 World/map 转为 confirmed；其他被裁剪项照常释放。
- close、destroy、rebaseline 和 full 清理必须同时释放 World 与 map，避免泄漏或跨代串用。

### 5.3 full 编码

- `kind=FULL`、version=2，72 字节头。
- 身份记录包含目标映射的完整 BIND 集合，空映射允许且必须带空映射 hash。
- World records 与映射 records 顺序分别确定；canonical re-encode 不依赖 map 内部 release-swap 顺序。
- 只有完整 World、映射、hash 和 packet 限制全部通过才创建 attempt。

### 5.4 delta 编码

设基线映射为 B，目标映射为 T：

- 仅存在于 B 的 id：生成精确 `UNBIND(id, B.entity)`。
- 仅存在于 T 的 id，或 id 相同但 Entity 不同：先移除旧位置，再生成 `BIND(id, T.entity)`。
- 两表相同的 id/Entity 不产生记录，但最终 hash 仍覆盖完整 T。
- 同一 id 不重复；不同 id 不得争用同一目标 Entity。交换/轮换位置必须产生一致最终映射，与记录排列无关。
- delta 即使无身份变化，也携带 T 的完整映射 hash。

发布和接收共享既有 v2 校验、容量、实体存活、目标 hash 和 last-good 规则。发布方失败不产生 ACK 或新 history；接收方失败保持原 World/map/baseline。

## 6. core_app 权威映射与 CLI

新增 `--world-identity`，默认关闭，要求 `--world-replication`。服务端和生产 `--connect` 客户端均接受；非法组合沿用现有 CLI 错误路径，`--help` 列出。

- 关闭：现有 v1、所有 CLI、golden、双连接和完整套件不变。
- 开启：服务端 `identity_publisher` 指向独立权威映射，远端 `identity_capacity` 启用每连接接收映射。
- 固定对象使用稳定 id 1、2；预测槽使用 3–10，不与既有 `client_view_ids` 的内部 id 混用或迁移。
- 映射在 World/预测槽创建完成后绑定，在 `net_world_destroy` 中后于 Session 销毁。
- `identity_publisher` 是权威源映射，不是未经筛选就直接上线的映射。每个 attempt 先 clone，再按 target snapshot 的实际实体集合过滤；过滤后才生成身份记录与 hash。未过滤视图保留全部绑定，兴趣裁剪视图只携带 target 中仍存活的绑定，隐藏 id 在 delta 中表现为 UNBIND，重新可见时表现为 BIND。任何 target 不包含的实体都不得进入该连接的发布映射。

```mermaid
sequenceDiagram
    participant S as core_app 权威发布
    participant H as Session history
    participant C as 远端接收
    S->>H: 创建 attempt（clone World + map）
    H->>C: v2 full/delta（同一基线）
    C->>C: 联合校验并提交 World/map
    C-->>H: ACK(target id/tick)
    H->>H: 确认同一 World/map 并裁剪历史
```

## 7. 错误与恢复语义

- clone/编码/容量失败：发送前返回 `OVER_LIMIT`，不创建 attempt，不推进 history。
- 发送背压：保留原 World/map/payload/cursor；后续 attempt 不重新编码。
- 接收 hash/绑定错误：该连接 NEED_FULL，其他连接不受影响。
- full 恢复后允许继续 delta；只有联合提交成功才推进接收 baseline/ACK。
- 旧 v1 对端收到 v2 时按既有规则拒绝并请求 full，不伪装成兼容成功。

## 8. TDD 与验收

### 8.1 Session 单元与所有权

先写失败测试，再实现：

1. full 携带完整映射和正确 hash；连续 delta 的 BIND/UNBIND 均引用各自历史基线。
2. 重绑、位置交换、UNBIND、空映射和无身份变化的 delta。
3. 连续未 ACK 的 S1/S2/S3：S3 必须以 S2 为基线，不得以最后 ACK 的 S1 为基线。
4. clone 失败、编码失败和 OVERLOAD 不推进历史；ACK 后只保留正确快照；close/rebaseline 无映射泄漏。
- 临时删除 history 中的 map clone、错误复用当前映射、漏释放 confirmed/history map，均须实际判红。

### 8.2 core_app 生产双连接

- publication 与 reliable 两条路径都启用 `--world-identity`。
- A/B 使用真实 TLS/AUTH-v2 连接；分别验证固定对象和预测槽 id、full/delta、重绑/UNBIND、独立 last-good 与 full 恢复。
- 兴趣裁剪用例额外证明：target 不包含的 id 不上线，隐藏时 UNBIND，重新可见时 BIND，接收 hash 与过滤后的映射一致。
- A 的失败不得改变 B；A/B 不得共享接收 map。
- 默认关闭路径的既有 network/world/remote/golden 断言必须全部保持。

### 8.3 门禁

focused、真实双连接、普通与 Clang ASan+UBSan+LSan、fuzz、完整 CTest 和仓库合同全部通过后，才允许普通推送。macOS/Windows、远端 Snowflake、QUIC、跨机和完整 CryENGINE parity 不因此声明完成。

## 9. 文档同步

实施时同步 `docs/design/ecs_snapshot_replication_aoi.md`、`runtime_network.md`、`online_session_network.md`、`core_app_integration.md`、`Implementation_Status.md` 和 `docs/cross_engine/cryengine_parity_status.md`。交付行锚定 `identity_publisher` 与真实生产测试；开放行仅保留本切片之外的 aspect、跨代迁移、共享 live World 和远端验收。
