# Aspect 显式跨 handle 身份切换设计

日期：2026-12-26

## 目标

在既有 BRA2 持久身份和 AOI Real 两阶段退休之上，交付一个 owner 显式调用、同 Store 原子的跨 handle 身份切换 API。它用于接收端在应用已经确定换 handle 时，把同一个非零 persistent id 从旧 live handle 移到空闲目标 handle，同时让旧 generation 永久拒绝后续包。

首切片覆盖同槽 gen1→gen2 和不同槽 handle 替换，并以真实 Session 验证“旧对象退休 → 应用显式切换远端 Store → 新 BRA2 baseline”。

## 方案比较

### 采用：显式原子 cutover，fresh-baseline 新生命周期

API 只负责本地 Store 身份/handle 切换，不隐式解释网络包。新 handle 的值、active mask、value revision 和 record epoch/hash 从零开始，由后续 baseline 重建。旧 handle 退休，延迟包返回 STALE。

优点是复用现有 BRA2/AOI/退休语义，不增加 sidecar、消息 ID 或隐式排序；失败前置校验可保证原子性。

### 不采用：收到任意 BRA2 后自动按 id 改选 handle

乱序、重放和冲突包可能未经应用授权就改写实体关联，也无法定义旧/新 epoch 的全局顺序。

### 不采用：把旧值和 epoch 搬到新 handle

AOI scheduler 的 Real/ghost epoch 独立，简单搬 Store 状态会造成新旧发送序列冲突；跨 World 时值/schema 生命周期也不同。本切片不伪装支持这种状态迁移。

## 公共 API

在 `break_online_aspect.h` 增加：

```c
BreakRuntimeError break_aspect_object_migrate_identity(
    BreakAspectStore *store, BreakOnlineHandle source,
    BreakOnlineHandle target, u64 identity);
```

这是本地 Store 操作，不发送数据，不调用 AOI，不分配内存。调用方必须在 owner 线程显式编排；网络到达顺序本身不会触发它。

## 前置校验与错误

所有校验在修改 Store 前完成，任何失败都保持 source、target、身份、值、active mask、revision 和 record epoch/hash 不变。

| 情况 | 结果 |
|---|---|
| NULL/非 owner Store，或 Store 未启用 persistent identity | REJECTED |
| identity==0、source/target handle 结构非法、完全相同 handle | INVALID |
| source 未知、非 live 或 generation 过期 | STALE |
| source 未绑定 id，或绑定 id 与参数不一致 | REJECTED |
| 防御性发现另一 live 对象已占用 id | REJECTED |
| 不同槽 target 当前已 used（包括空 placeholder） | REJECTED |
| 不同槽 target generation 低于该槽已退休 generation | STALE |
| 同槽 target generation 不等于 source 的唯一下一代 | STALE |
| 同槽 source generation==UINT32_MAX，无法形成下一代；异槽已退休 target generation==UINT32_MAX，无法建立不复用完整 handle 的新生命周期 | OVERLOAD |

同槽 target 不要求目标槽预先空闲，因为该槽当前就是 source；但必须严格是下一代。不同槽 target 必须是未使用槽，不能通过销毁空 placeholder 来绕过预校验。

## 成功提交

### 同槽 gen1→gen2

一次性清空该槽的对象状态、值存储和 epoch，写入：

- `used=true`；
- `generation=target.generation`；
- `persistent_id=identity`。

旧 gen1 因 generation 不匹配而 STALE。目标 id 立即可查询。

### 不同槽替换

先按现有 destroy 规则退休 source 槽（used=false、推进退休 generation、清 active/revision），再在 target 槽一次性写入新的 live generation 和 identity，并清目标全部值/epoch 状态。

source 槽中的旧 id 可以随退休对象保留作内部历史，但 live 查询忽略它；未来 create/adopt 会清零。任何时刻对 owner 可见的 live id 只有 target。

### 共同结果

- `break_aspect_object_identity(source)=0`，旧 source getter/setter/apply 为 STALE；
- `break_aspect_object_identity(target)=identity`；
- `find_identity(identity)` 返回完整 target handle；
- target active mask、value revision、record epoch/hash 为 0，值未设置；
- target 后续 setter 和 BRA2 epoch 1 baseline 正常工作；
- schema hash、schema lock 和 Store 容量不变。

提交路径在所有校验成功后不调用可能失败的分配、I/O 或外部回调，因此不会出现半迁移返回值。

## AOI/Session 显式编排

真实验收按以下顺序：

1. authority 旧 Real baseline，remote 学习 id；
2. authority `break_aspect_object_retire`，旧 DESTROY 经现有 BRFG/TCP 到 remote，drain 后 active=0，本地退休完成；
3. authority 注册替代 Real，绑定同一 id，准备新值；
4. remote 应用显式调用 `migrate_identity(old,new,id)`；此时尚未发送新 baseline；
5. authority 用新 AOI enter 发送新 handle 的 BRA2 epoch 1 baseline；
6. remote drain 后同一 id 反查新 handle，新值可读，旧 handle 永远 STALE。

必须先完成远端显式切换，再发新 baseline。若调用方先发新包，未 adopt 的 target 会拒绝；本切片不添加自动重试/ACK/编排协议。

## 数据流

```mermaid
sequenceDiagram
    participant A as Authority AOI/Store
    participant N as Snowflake BRFG/TCP
    participant R as Remote Store owner

    A->>N: old BRA2 baseline(id, old handle)
    N->>R: drain; learn id + values
    A->>A: retire old Real; finalize generation
    A->>N: old DESTROY
    N->>R: drain; active=0, id retained
    A->>A: register new Real; bind same id; set new values
    R->>R: migrate_identity(old,new,id) atomic cutover
    A->>N: new BRA2 baseline(epoch=1,new handle)
    N->>R: drain; same id -> new handle + new values
```

## 非目标

- 任意 BRA2 包触发自动迁移；
- 跨 Store/跨 World 状态导出导入；
- 旧值、ghost、dirty mask 或 epoch 搬移；
- 多连接自动逐连接切换、应用层 ACK 或迁移恢复；
- core_app 自动对象替换；
- 共享 live World、权威 simulation 合并或完整 CryENGINE parity。

多连接可以在各 Store 上分别显式调用 API，但本切片不保证一个连接的切换会驱动另一个连接，也不解决“新 baseline 已被拒绝后的自动重发”。

## TDD 与验收

### Task 1：Store 原子 API

先取得缺 API 编译 RED，再覆盖：

- 同槽 gen2 和不同槽成功，id 正反映射、旧包 STALE、fresh epoch 1 BRA2；
- target 值/active/revision/record epoch 清零；
- 所有错误矩阵和失败原子性；
- used target、空 placeholder、错误 id、旧 generation、gen max 和非 owner；
- C++20 public header。

### Task 2：与 AOI 退休组合

直接 scheduler/remote：

- 旧 baseline → retire/DESTROY → authority 新 Real → remote 显式 cutover → 新 baseline；
- 同槽 gen2 与不同槽 replacement；
- 新 baseline 前未 cutover 必须 STALE，不能把后续成功解释成自动恢复；
- 旧 gen1 baseline/dirty/control 重放均 STALE，BRA1 默认路径不变。

### Task 3：真实 Session

真实 AUTH/AOI/BRFG/TCP 完成上述顺序，drain 前后分别断言身份、值、active 和 epoch；新旧 baseline 与中间 DESTROY 计数精确。使用同槽 gen2 证明 generation 切换，直接测试覆盖不同槽。

### 最终门禁

direct/replication/session/link/public-api focused、Clang ASan+UBSan+LSan、纯库 TSan、完整 CTest/fuzz、七项合同、状态台账、最终 HEAD archive 和独立审查。普通推送后按实际记录远端工作流。

## 文档与状态

新增“Aspect 显式跨 handle 身份切换”交付行；开放行收窄为自动/跨 World 迁移与共享 live World。不得把本 API 或单连接显式编排写成自动、多连接、跨 World 或完整迁移。
