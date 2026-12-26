# Aspect 显式跨 Store 身份 handoff 设计

日期：2026-12-26

## 目标

在同一线程拥有两个独立 `BreakAspectStore` 时，让应用能把一个非零 persistent id 从 source Store 的 live handle 原子切换到 target Store 的不同 handle。目标不继承旧运行态，由所属 World/连接的 authority 重新发送 BRA2 epoch 1 baseline。

这提供跨独立接收 World 的**显式身份连续性原语**。它不是跨 World 值/状态迁移、自动网络编排、跨进程 authority transfer 或共享 live World。

## 方案比较

### 采用：双 Store 原子 handoff + fresh baseline

完整预校验后，先退休 source，再初始化 target；提交路径没有分配、I/O、回调或错误返回。两个 Store 的 schema hash 必须相同，source/target 完整 handle 必须不同，以防旧 World 的 epoch 1 包在目标 Store 被误认为新生命周期。

### 不采用：跨 Store 搬值与 epoch

需要版本化序列化、schema 转换、权限检查、网络恢复和失败回滚，且 epoch 属于不同发送序列。当前切片不伪装支持完整状态持久化。

### 不采用：收到 BRA2 后自动按 id 改选 Store/handle

网络乱序和重放不能授予 World 间迁移权限；共享可变 Store 还会引入并发所有权和连接隔离问题。网络包永远不自动触发本 API。

## 公共 API

在 `break_online_aspect.h` 增加：

```c
BreakRuntimeError break_aspect_object_migrate_identity_across_stores(
    BreakAspectStore *source_store, BreakOnlineHandle source,
    BreakAspectStore *target_store, BreakOnlineHandle target,
    u64 identity);
```

`source_store == target_store` 返回 INVALID；同 Store 场景继续使用既有 `break_aspect_object_migrate_identity`。两个 Store 都必须由当前 owner 线程持有并启用 persistent identity。API 不分配内存、不发送数据、不调用 AOI/Session，也不修改 Snowflake。

## 前置校验与错误

所有校验在任一 Store 首次写入前完成。任何失败都保持两个 Store 的身份、值、active mask、revision、record epoch/hash、automatic encoder epoch/hash、generation、schema lock/hash 和其它 live 对象不变。

| 情况 | 结果 |
|---|---|
| 任一 Store NULL、非当前 owner 或未启用 persistent identity | REJECTED |
| 两个 Store 相同 | INVALID |
| identity==0、source/target handle 结构非法或 index 越界 | INVALID |
| 两个 Store 上 source 与 target 的完整 handle 相同 | REJECTED |
| 两个 Store schema hash 不同 | REJECTED |
| source 未知、非 live 或 generation 过期 | STALE |
| source 未绑定 id 或绑定 id 与参数不同 | REJECTED |
| source Store 另一 live 对象或 target Store 任一 live 对象已占用 id | REJECTED |
| source generation==UINT32_MAX，无法保证旧 source handle 退休；已退休 target generation==UINT32_MAX，无法建立不复用完整 handle 的新生命周期 | OVERLOAD |
| target 当前 used，包括空 placeholder | REJECTED |
| target generation 低于 target Store 该槽的退休 generation | STALE |

source/target Store 的唯一性检查都扫描全部 live 槽，不能用首个匹配项代替冲突检查。target 的历史 record/encoder 状态不妨碍 handoff，但目标 handle 必须满足该槽 generation 规则。

## 成功提交

1. source 按既有 destroy 规则退休：`used=false`、generation 严格推进、active mask 和 value revision 清零；source 的内部 record/encoder 历史不作为 live 状态导出。
2. target 槽整体清零后写入 `used=true`、`generation=target.generation`、`persistent_id=identity`，并清 target 值存储；schema lock/hash 保留。
3. target 的值不可读，active mask、value revision、record epoch/hash、automatic encoder epoch/hash 全为 0；随后第一次合法 baseline 是 BRA2 epoch 1。
4. source Store 的 id 反查不再返回 source；target Store 的 id 正反查只返回完整 target handle。其它 live 对象和 Store 容量不变。

完整 handle 不同意味着旧 source 包不会命中 target handle。主验收让 source handle 在 target Store 未使用或为旧 generation，旧 BASELINE/DIRTY/DESTROY 必须 STALE；若该 handle 在 target Store 属于另一个 live 对象，既有身份冲突检查可以返回 INVALID，但同样不得改变该对象或 target。任何结果都不能被表述为允许旧包修改 replacement。

## 显式应用编排

```mermaid
sequenceDiagram
    participant AA as Authority A / World A
    participant RA as Remote Store A
    participant O as Shared owner/application
    participant RB as Remote Store B
    participant AB as Authority B / World B

    AA->>RA: old BRA2 baseline(id, source handle)
    O->>O: stop A; choose different target handle in B
    AB->>AB: prepare replacement with same id
    O->>RA: prevalidate source without writes
    O->>RB: prevalidate target without writes
    O->>O: atomically retire A source + initialize B target
    AB->>RB: fresh BRA2 epoch 1 baseline via existing AOI/Session
    AA--xRB: delayed old packet: STALE or identity-conflict INVALID; no mutation
```

owner 必须在 replacement baseline 计算/发送前完成 handoff。旧 authority 是否退休由应用编排，本 API 只退休 source 接收 Store 的对象；它不停止网络发送、不切换 Session、不转发包，也不提供 ACK、重试、自动恢复或跨进程事务。

## 测试与 TDD

### Store 直接测试

先取得缺 API 的编译 RED，再覆盖：

- 同 index 不同 generation、不同 index 两类成功；目标 fresh epoch 1、值/active/revision/record/encoder 清零、旧 source handle/包失效；
- source/target 非零 automatic 与 record 历史，成功后不污染 replacement；所有失败后双 Store 状态与旧包重放不变；
- 上表完整错误矩阵，包括两个 Store 不同槽顺序的重复 id、schema mismatch、相同 handle、非 owner、disabled、used target、旧 generation 和 source gen max；
- C++20 public-header 精确签名。

### AOI 与真实 Session

- 两组独立 scheduler/remote：旧 baseline → 显式跨 Store handoff → replacement AOI fresh baseline；no-handoff 负例拒绝 replacement；
- 两个真实 AUTH/BRFG/TCP Session/连接，分别使用独立 remote Store；网络到达但 drain 前不改变 target，drain 后同 id 反查新 handle 和新值；
- 旧 World 保存包经目标连接重放不得修改 replacement，后续 sync 不重复；发送、applied/rejected/drained 计数按实际断言。

### 门禁

focused、Clang ASan+UBSan+LSan、纯库 TSan、默认全部目标、30 个显式 fuzz targets、未过滤 731 项基线上的完整 CTest（新增 CTest 必须为 0）、独立 fuzz、仓库/CI 合同、状态台账、独立审查以及无 `.git` archive 构建与同 SHA clean Git checkout 合同。普通推送后按实际记录 CI/Windows/Proton/QUIC/Snowflake；取消、skip 和 NOT RUN 分开。

## 文档与状态边界

新增“Aspect 显式跨 Store 身份 handoff”交付行，交付数预计 **70→71**，开放行数不变。开放表述收窄为“Aspect 自动/跨 World **状态**迁移与共享 live World 仍开放”，明确本切片只交付身份 handoff。

仍不交付：值/状态/schema 转换、自动/多连接协调、跨进程事务、core_app 自动换 World、共享 live World、权威 simulation 合并、QNX、`#326` 和完整 CryENGINE parity。
