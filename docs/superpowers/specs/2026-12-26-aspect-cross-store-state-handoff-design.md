# Aspect 显式跨 Store 状态 handoff 设计

日期：2026-12-26

## 目标

在既有 `break_aspect_object_migrate_identity_across_stores` 之上，交付同进程、同 owner、同 schema 的状态接续：source 退休，target 获得同一 persistent id、active Aspect 值、active mask 和 dormant，同时从新的本地 revision 与 record/encoder 生命周期开始。

这不是版本化序列化、跨进程持久化、schema 转换、自动 authority 同步或共享 live World。

## 方案比较

### 采用：共享校验的原子状态 handoff

复用跨 Store 身份 API 的全部预校验和无失败提交。target 初始化后按 source active mask 逐 Aspect 复制原始编码值与长度，再设置 active mask/dormant。固定最多 64 个 Aspect，无分配、I/O、回调或晚期失败。

### 不采用：版本化 blob 导出/导入

跨进程持久化需要格式版本、安全限制、schema 协商、损坏恢复和 authority 协议，不能靠当前原始内存复制冒充。

### 不采用：共享可变 Store

共享指针会引入并发 owner、连接隔离和回滚问题，不符合当前显式 handoff 边界。

## 公共 API

```c
BreakRuntimeError break_aspect_object_migrate_state_across_stores(
    BreakAspectStore *source_store, BreakOnlineHandle source,
    BreakAspectStore *target_store, BreakOnlineHandle target,
    u64 identity);
```

参数、owner/config、schema hash、不同完整 handle、双 Store 全槽 id 唯一性、source gen max 和 target generation 规则与既有身份 handoff 完全一致。同 Store 继续使用同 Store API；网络包不自动触发状态 handoff。

## 状态语义

| 状态 | target 结果 |
|---|---|
| persistent id / handle | 使用参数 identity 和完整 target handle |
| active Aspect 值与长度 | 从 source 原始编码存储逐字节复制 |
| active mask | 与 source 相同 |
| dormant | 与 source 相同 |
| 未激活 Aspect 的历史字节/长度 | 保持 target 初始化后的全零，不复制隐藏历史 |
| 本地 value revision | 0，不复制 source revision |
| record epoch/hash | 0 |
| automatic encoder epoch/hash | 0 |
| schema lock/hash | 成功后 schema lock 为 locked，hash 不变 |

schema hash 相同保证 Aspect 类型、版本和 byte capacity 一致；两个 Store 的 value stride 可以不同，因为复制按 Aspect 的已记录长度和目标 stride 进行。active 零长度 BYTES 是合法状态，必须复制其 active 位并保持读取 OK/size 0。

本地 revision 属于 Store 内 setter 历史，不是线传 record epoch。重置后，对相同 active 值的幂等 setter 不增加 revision，第一个实际变化将 revision 从 0 推到 1。record/encoder fresh 使第一次自动 baseline 仍为 BRA2 epoch 1。

## 原子提交

私有共享 helper 以 `copy_state` 区分身份与状态 handoff；既有身份 API 走 false，公共行为不得改变。

1. 完成现有全部校验，保存 source active mask/dormant；此时不得写入。
2. 按现有规则退休 source：used=false、generation 推进、active/revision 清零。
3. 初始化 target，清目标对象和值存储。
4. 状态路径仅对 source active mask 中的 Aspect 复制长度和字节，再写 target active mask/dormant；revision/record/encoder 保持初始化零值。

source 原始值存储在退休后仍可用于本次固定复制，但不能从其它线程并发访问。提交没有分配或回调，因此不会出现半复制返回。

## 与 baseline/Session 的关系

状态 handoff 后 target 的 active 值立即可读，dormant/active 状态与 source 一致，但 record epoch 仍为 0。目标 World 的 authority 随后通过现有 AOI/BRFG/Session 发送 fresh baseline：

```mermaid
sequenceDiagram
    participant A as Source remote Store
    participant O as Owner application
    participant B as Target remote Store
    participant N as Target authority/Session

    O->>A: validate source; save active state
    O->>B: validate target
    O->>O: atomically retire source + initialize target
    O->>B: copy active state in the same no-fail commit
    B->>B: values readable; revision=0; record epoch=0
    N->>B: BRA2 epoch 1 baseline arrives; no apply before drain
    O->>B: drain -> record epoch=1; normal baseline value/dormant rules
```

API 不同步 authority，也不保证 baseline 等于已复制值。应用负责让目标 authority 与接续语义一致；若 baseline 值不同，现有 apply 规则会提交 baseline 值。baseline 对 dormant 的既有处理不因本 API 改变。

旧 source 包仍由不同 handle 隔离，不能在 baseline 前后改写 replacement。状态 handoff 不把接收 Store 变成共享 live World，也不提供自动重试、ACK、跨连接协调或跨进程事务。

## TDD 与验收

### Store 直接测试

在 direct **35/35** 基线上先取得缺 API/C++20 签名编译 RED，再新增四组测试，预期 **39/39**：

- 四种类型 U32/I32/F32/BYTES 与 active mask 全复制，source 非零 record/encoder/revision 不转移；target revision/record/encoder 为 0，第一次自动 baseline 为 epoch 1，首个实际 setter 变化 revision=1，其它 live 对象不变；
- active 零长度 BYTES 读取 OK/size 0；dormant source 的 active mask/dormant 在 handoff 后准确保留，空 baseline 后按现有规则推进 fresh record；
- source `max_value_bytes=16`、target `max_value_bytes=32` 的不同 stride 组合仍逐 Aspect 正确复制 U32/BYTES，不读写越界，revision/record fresh；
- 代表性拒绝保持 source 值/revision/record/encoder 和退休 target 完整快照不变；既有身份 API 的 35 项矩阵作为共享 helper 回归。

变异至少覆盖“漏拷 active 值”和“误复制 source record/encoder 历史”，必须取得区分性 RED 并恢复。

### 真实 Session

将现有两个真实 socket 的跨 Store 测试提取为可复用 helper，保留原身份测试并新增状态测试，Session 预计 **19→20**。状态路径在 handoff 前让 source 与目标 authority 都具有 health=63、signed=-63：

- handoff 后、baseline 到达前 target 值已可读，active mask 已接续，record epoch=0；
- baseline 到达未 drain 时值不重复改变、record 仍为 0；drain 后值相同、record epoch=1；
- 第一条连接旧包经第二条 socket 重放仍被拒绝，applied/rejected/drained 精确计数与既有路径一致；
- 原身份 handoff 测试仍在 baseline 前无值，证明两种 API 没有混淆。

### 最终门禁与文档

focused、ASan+UBSan+LSan、纯库 TSan、默认全部目标、30 fuzz、731 项完整 CTest、独立 fuzz、七项合同、独立审查、无 `.git` archive 构建与同 SHA clean Git checkout 合同。新增 CTest 为 0。

新增“Aspect 显式跨 Store 状态接续”交付行，预计 **71→72 delivered**；开放行收窄为“Aspect 自动/跨 World **持久化**与共享 live World 仍开放”，开放行数不变。普通推送后按实际记录远端结果。

## 非目标

- 版本化 blob、跨进程/跨机持久化、schema 转换或任意 stride 的序列化格式；
- authority 自动同步、自动/多连接编排、拒绝后的恢复协议；
- core_app 自动换 World、共享 live World、权威 simulation 合并；
- QNX、`#326` 和完整 CryENGINE parity。
