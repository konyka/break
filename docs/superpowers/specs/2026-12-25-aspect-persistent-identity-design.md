# Aspect 持久身份线上编码设计

日期：2026-12-25

## 目标

让现有 Aspect 记录能够携带并接收非零的跨 World 稳定身份，同时保持默认 BRA1 字节、对象 handle、record epoch、AOI 调度、BRFG 分片和 Snowflake Session 行为不变。

本切片交付三个可独立验证的层：

1. `BreakAspectStore` 的可选身份绑定、BRA2 编解码、原子 apply 和身份查询；
2. 既有 AOI `BreakAspectReplication` 通过同一编码入口发送 BRA2；
3. `BreakAspectSession` 通过真实 AUTH/AOI/BRFG/socket 回路接收并查询身份。

网络继续直接使用 `/home/timeshift/opensource/snowflake` 的固定提交 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。不修改 Snowflake 产品源码，不新增消息 ID，不新增第二套网络栈。

## 范围边界

本切片不交付：

- core_app 的 aspect 身份生产开关或自动权威身份生成；
- 跨 World、跨 handle 自动迁移；
- 共享 live World、权威 simulation 合并或预测回滚；
- BRWD、BRCE、BRPJ、BRFG 或消息 ID 的格式变化；
- 完整 CryENGINE parity。

BRA2 提供稳定身份关联，不等于对象迁移。线传 handle 仍必须满足现有 pre-adopt、index/generation 和 record epoch 合同。

## 方案比较

### 采用：BRA2 可选头部元数据

在 BRA1 的 `object_id` 后增加非零 u64 身份，使用新 magic 明确区分解析格式。默认配置和未绑定对象继续产生 BRA1。

优点是身份不属于业务 aspect schema，不占 aspect id，不改变 schema hash；控制记录也携带相同身份；解析和错误边界清晰。代价是启用后每记录增加 8 字节。

### 不采用：占用一个 aspect id 保存身份字节

该方案会改变 schema hash，需要为身份保留业务 schema 位置，还要在值提交前额外查找身份字段。DESTROY/DORMANT 没有值字段，无法统一表达身份。

### 不采用：Session 身份 sidecar

sidecar 会引入另一套 full/delta 基线、确认和原子提交顺序。当前需求只是为现有 Aspect 对象增加稳定关联，独立 sidecar 的失败面过大。

## 公共 API 与所有权

在 `BreakAspectStoreConfig` 尾部增加：

```c
bool persistent_identity;
```

零初始化保持 false。只有 owner 线程可以绑定、查询或应用身份。

新增接口：

```c
BreakRuntimeError break_aspect_object_bind_identity(
    BreakAspectStore *store, BreakOnlineHandle object, u64 identity);
u64 break_aspect_object_identity(
    const BreakAspectStore *store, BreakOnlineHandle object);
BreakRuntimeError break_aspect_object_find_identity(
    const BreakAspectStore *store, u64 identity, BreakOnlineHandle *out);
```

约束：

- `identity == 0` 无效；查询未绑定、未知、退休或非 owner 对象时返回 0。
- 绑定要求 store 已启用 persistent identity、对象 live 且身份未被其他 live 对象占用。
- `bind_identity` 的 NULL/非 owner store 返回 REJECTED，零 id 或非法 handle 返回 INVALID，结构合法但非 live 的 handle 返回 STALE。
- 同一 live 对象重复绑定相同 id 幂等；绑定不同 id 或 id 冲突返回 REJECTED，不改变状态。
- 身份在一个 live 对象生命周期内不可改绑。DORMANT/DESTROY 记录不退休身份；显式对象销毁退休 generation 后，合法新一代可重新绑定同一 id。
- `find_identity` 的 NULL/非 owner store 返回 REJECTED，零 id/NULL 输出返回 INVALID，未找到返回 STALE；它只查询已绑定且 live 的对象，不修改 store，不执行 handle 迁移。
- Aspect 网络库使用 u64，不反向包含或链接 ECS `net_entity_map`。调用方可以直接传入 `BreakNetEntityId` 的数值。

## 线格式

默认 BRA1 完全不变：

```text
BRA1 || schema_hash:u64le || object_id:u64le ||
record_epoch:varuint || kind:u8 || aspect_mask:varuint || values...
```

绑定身份的对象在启用 store 上产生：

```text
BRA2 || schema_hash:u64le || object_id:u64le || persistent_id:u64le ||
record_epoch:varuint || kind:u8 || aspect_mask:varuint || values...
```

规则：

- `schema_hash` 仍只包含既有 aspect schema，不包含 persistent identity 开关或对象身份。
- BRA2 的 `persistent_id` 必须非零；对象 id 仍编码 index/generation。
- 值类型、顺序、varint、mask 和四种 record kind 完全复用 BRA1 规则。
- 启用身份但未绑定的对象继续输出 BRA1；未启用 store 不输出 BRA2。
- 未启用 store 拒绝 BRA2；启用 store 同时接受合法 BRA1/BRA2，BRA1 不清除已有绑定。
- BRFG 的 expected base 仍是既有 schema hash，BRFG 和 0x4009 不变。
- BRA2 增加的 8 字节参与既有包容量、分片和带宽预算；容量不足仍返回 OVERLOAD，不消耗 attempt。

## 编码与调度

`break_aspect_encode[_with_epoch]` 根据对象当前绑定自动选择 BRA1/BRA2，不增加平行编码 API。

既有 record/encoder epoch、packet hash、显式 epoch owner 和重试规则不变：

- 相同 epoch 只有逐字节相同才能重放；
- INVALID、STALE、OVERLOAD 不提交 encoder 状态；
- 调用方仍需冻结并复用失败 attempt 的原字节；
- BRA1 与 BRA2 不能用相同 epoch 冒充同一 attempt。

`BreakAspectReplication` 不创建身份映射或新调度器。调用方在对象注册后通过 store 绑定身份；enter/stay/leave 继续调用同一 encode/fragment/publish 路径。同步路径不分配内存，身份不增加每连接 ghost 状态。

## 原子接收

接收端仍先按线传 handle 找到已 pre-adopt 的 live 对象。本切片不按 persistent id 寻找另一个 handle，也不自动创建对象。

对于 BRA2：

1. 校验 store 开关、非零身份、schema、handle、kind、mask、全部值和精确包结束；
2. 若对象未绑定，暂存线传身份；若已绑定，必须与线传身份一致；
3. 检查该身份未被另一个 live 对象占用；
4. 使用现有 record epoch/hash 规则处理新记录、幂等、stale 和 conflict；
5. 只有整包可提交时，才同时提交暂存身份、aspect 值、active mask 和 record epoch/hash。

任何失败都保持原身份、值、active mask、value revision 和 record epoch/hash 不变。相同包的重复 apply 幂等，但不产生第二次绑定副作用。

BRA1 对已有身份的对象仍按原 handle/epoch 规则应用，且不清除身份。这允许同一对象接收旧式记录，但不提供身份改绑或降级迁移能力。

## 数据流

```mermaid
sequenceDiagram
    participant Owner as Authority owner
    participant Store as AspectStore+BRA2
    participant AOI as AspectReplication
    participant BRFG as Fragment/Session
    participant Drain as Remote owner drain
    participant Remote as Remote AspectStore

    Owner->>Store: create/adopt + bind_identity(id)
    Owner->>AOI: sync(enter/stay/leave)
    AOI->>Store: encode_with_epoch(existing epoch owner)
    Store-->>AOI: BRA2 immutable attempt
    AOI->>BRFG: existing fragment + send callback
    BRFG-->>Drain: authenticated completion FIFO
    Drain->>Remote: break_aspect_apply(BRA2)
    Remote->>Remote: validate all, then commit identity+values+epoch
    Drain-->>Owner: applied/rejected/drained stats
```

## 错误矩阵

| 情况 | 结果 | 状态要求 |
|---|---|---|
| 默认配置编码未绑定对象 | BRA1 OK | 原字节和 epoch 语义不变 |
| 绑定零 id/非法 handle、非 owner、非 live handle | 分别为 INVALID、REJECTED、STALE | 不变 |
| 重复绑定同 id | OK | 幂等 |
| live 对象改绑或身份冲突 | REJECTED | 不变 |
| 未启用 store 收到 BRA2 | INVALID | 不变 |
| BRA2 零 id、截断、尾随、非法 mask/value | INVALID | 不变 |
| BRA2 与已绑定身份不一致 | INVALID | 不变 |
| stale/conflict record epoch | STALE | 包括身份在内全部不变 |
| 编码容量/分片/带宽不足 | OVERLOAD 或既有预算结果 | 不消耗 attempt |
| 合法 BRA2 新身份 | OK | 一次性提交身份和记录 |
| gen2 复用已退休对象的身份 | OK | 旧 generation 仍不可复活 |

## TDD 与验收

### Task 1：Store 绑定与 BRA2 编码

先添加编译/行为 RED，再实现最小 GREEN：

- 默认配置和未绑定对象保持已有 BRA1 golden；
- 绑定后得到精确 BRA2 golden，非零 id 位于 object id 后；
- 绑定幂等、冲突、非 owner、零 id、退休 generation；
- 编码容量、相同 epoch 重放和 encoder 原子性。

### Task 2：BRA2 apply 与身份生命周期

- 启用/未启用接收、占位对象学习身份、按 handle/id 双向查询；
- BRA1 不清身份，BRA2 身份不匹配、重复 live id、零 id、截断、尾随和非法值；
- stale/conflict/ malformed 的身份与值原子不变；
- DORMANT/DESTROY、显式退休和 gen2 复用身份；
- C++20 公共头编译。

### Task 3：AOI 与真实 Session 回路

- AOI enter/stay/leave 真实产生 BRA2 baseline/dirty/control，默认路径仍为 BRA1；
- 真实 TCP AUTH 后由 AOI sync 产生 BRFG 分片；drain 前远程身份和值未提交，drain 后可查询；
- duplicate、identity mismatch、schema mismatch、stale/conflict 的 rejected 统计和 last-good；
- close/reopen 保留现有 bridge epoch 语义，gen2 合法重建；
- 不直接注入 completion 冒充真实 socket 主验收。

### 最终门禁

运行相关 direct/replication/session/public-api focused，Clang ASan+UBSan+LSan、TSan 纯库相关项、完整 CTest、既有 fuzz 和仓库合同。按实际输出更新状态文档；未运行项明确 NOT RUN。

## 文档与状态

交付后更新：

- `docs/design/online_session_network.md`：BRA2 格式和 Session 证据；
- `docs/design/ecs_snapshot_replication_aoi.md`：身份关联与迁移边界；
- `docs/design/runtime_network.md`：drain/所有权边界；
- `docs/cross_engine/missing_capabilities.md` 与 `cryengine_parity_status.md`：仅关闭 aspect 线上身份项，保留 core_app aspect 生产启用和跨 World 迁移；
- `docs/Implementation_Status.md`：RED/GREEN、实际命令和剩余边界。
