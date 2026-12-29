# Aspect 换级每连接 baseline 设计

日期：2026-12-26

## 背景与目标

core_app 换级当前只 rebaseline World、projectile 和 combat，并使远端 Aspect 投影失效；权威与远端 `BreakAspectStore` 本身继续存在。Aspect replication 只有首次入 scope 的 baseline 和值变化后的 dirty 发送，没有“值不变也重发完整状态”的入口。

本切片交付：权威 core_app 接受更高 `level_generation` 后，为当时已打开的每个 Aspect 连接请求一次完整 active baseline。即使 health/flags 等值完全不变，正式远端客户端也能通过既有 BRFG/BRA2/Session 路径重新收敛。

普通换级不再与跨 Store handoff 混淆：Store、persistent id、完整 handle 和值 revision 保持不变；只有复制 record epoch 随实际新包推进。真正替换 Store、跨 World 持久化和共享 live World 不在本切片内。

## 方案比较

### 采用：每连接强制 baseline + core_app 水位接线

新增窄复制 API，只修改指定连接的 ghost 发送状态。core_app 按连接保存换级请求，在下一次正常 AOI sync 消费。复用现有预算、分片、发送失败重试和 Session drain，不改变 wire。

### 不采用：一次强制所有连接

全局入口实现略少，但削弱单连接失败、迟到连接和“A 强制、B 不受影响”的独立验证，也不适合后续不同连接独立迁移。

### 不采用：换级重建 Store 并迁移状态

重建会额外重置 Session/encoder/record 生命周期并扩大旧包、清理和退休风险。当前 Store 本就能跨普通换级存活，为调用状态 handoff 而重建没有收益。

## 公共复制 API

```c
BreakRuntimeError break_aspect_replication_force_baseline(
    BreakAspectReplication *replication, u64 connection_id);
```

- NULL 或非 owner 调用返回 `BREAK_RUNTIME_REJECTED`；`connection_id=0` 返回 `INVALID`；未打开连接返回 `STALE`。
- 完成校验后，仅把该连接全部 ghost 的 `baseline_sent` 置为 false。没有分配、回调、编码或立即发送。
- `baseline_attempted`、dirty mask、pending leave、AOI scope、real object、authority Store 和其它连接不变。
- 下一次 enter/stay sync 按既有规则发送完整 active mask 的 BASELINE；成功发送后沿用现有逻辑清 dirty 并记录 sent revision。预算不足或发送失败时仍为未送达状态，后续 sync 重试。
- 在请求尚未完成时重复调用不增加队列或分配；一次已成功 baseline 后的新调用表示另一次显式请求。
- 不提供 ACK、远端 apply 通知或自动跨 Store 迁移。

## core_app 接线

`CoreAppNetTransport` 保存最高已见 Aspect level 和每连接 `aspect_synced_level` 水位，不增加待处理队列：

1. 初次见到非零 level 只初始化全局跟踪，不额外强制；新连接的每 slot 水位为 0，仍由既有首次 baseline 覆盖，并在正常 sync 时记录当前水位。
2. 更高 level 到达只更新全局最高值，不逐 slot 立即编码或发送；未打开 slot 没有水位，迟到连接仍走首次 baseline。
3. 每个 slot 正常 Aspect sync 前，若水位非零且低于全局 level，则调用强制 API。API 成功后立即把水位推进到全局 level；实际预算不足或发送失败由既有 `baseline_sent=false` 在后续 sync 重试，不重复 force。
4. close 将水位归零。更高 level 再次到来只改变全局值；旧 level 或相等 level 不触发。
5. 该接线由 transport tick 的 `level_generation` 驱动，同时覆盖是否启用 World replication 的 Aspect/combat 配置，不依赖 Runtime World adapter 是否已确认换代。
6. 私有 `CoreAppNetAspectStats` 增加 `level_baselines`，每次换级 force 请求成功后递增，并追加到既有 `network_aspect_stats` trace。它统计请求而非分片送达或远端 apply，供真实双进程测试区分自然 dirty 与换级接线。

```mermaid
flowchart TD
    L[Core tick 提供更高 level_generation] --> M[记录最高已见 level]
    M --> S[下一次该连接正常 AOI sync]
    S --> W{slot 水位低于全局 level?}
    W -->|是| F[force_baseline: 仅清 baseline_sent]
    F --> U[推进 slot 水位]
    U --> B[现有 publish 编码完整 active BRA2 baseline]
    W -->|否；发送失败重试| B
    B --> R{预算与发送结果}
    R -->|未发送或失败| S
    R -->|全部发送| C[既有 ghost 提交 baseline_sent/dirty]
    C --> D[远端 Session 到达并 drain 后重新投影]
```

## 到达、drain 与状态边界

```mermaid
sequenceDiagram
    participant C as CoreAppThread
    participant R as Aspect replication A
    participant S as Snowflake/BRFG Session
    participant V as Remote Aspect Store

    C->>R: level N+1；更新最高已见值
    R->>R: A 水位较低；force_baseline 仅重置 A ghost 发送状态
    C->>R: 正常 sync(STAY, budget)
    R->>S: 完整 active baseline，新的 record epoch
    Note over V: 包到达但尚未 drain，不提前推进投影 record
    S->>V: owner drain 原子 apply
    V->>V: id/handle/值不变；record epoch 推进；投影重新 valid
```

- 权威值 revision 不因强制 baseline 增加；远端 record epoch 只在新包实际 apply 后推进。
- 发送回调部分失败沿用既有 `baseline_attempted` 与退休语义，不把“已尝试”冒充“全部送达”。
- 普通 dirty 包和换级 baseline 使用同一编码与分片路径，不新增消息 ID、schema hash 或 Snowflake 修改。

## TDD 与验收

### 复制器直接测试

在 direct replication **26/26** 基线上先取得缺 API/C++20 签名编译 RED，再新增两组，预计 **28/28**：

- 已完成初始 baseline 后，相同值 sync 无新包；强制 A 后发送完整 active baseline，值/id/handle/revision 不变，远端 apply 后 record epoch 增加；B 无包且无状态变化。
- 首片失败和 post-delivery 失败仍按现有规则重试；强制请求不复活退休对象、不吞 pending leave，非法/未知连接的拒绝不改变既有发送序列。

至少用“强制后仍走 dirty/不发送”和“错误清掉 baseline_attempted 或 pending leave”两类变异取得区分性 RED，并精确恢复。

### 真实 core_app 回路

新增独立生产服务端→正式远端客户端场景，沿用固定 Snowflake、TLS/AUTH、真实 socket 和既有 Aspect/World launcher：

1. level N 收敛后记录 health、flags、source/target identity 和 record epoch。
2. 推进 level N+1，不制造伤害；chaser 等正常模拟可继续产生位置 dirty，测试不得为追求静止而修改生产模拟。
3. 旧实现的 `level_baselines` 请求计数为 0（或没有该字段），新 E2E 以此取得区分性 RED；不能假设自然 dirty 不存在或旧实现最终一定 `valid=0`。
4. 修复后请求计数恰好为 1，正式客户端最终 health/flags 与换级前相同，identity/handle 不变，record epoch 大于换级前，World 与 Aspect level 均为 N+1。请求计数证明生产接线，客户端状态证明真实回路收敛；不得用“marker 后恰好一个投影”排除合法 dirty。
5. 现有 remote Aspect/combat、普通换级、无 Aspect 配置和双连接用例保持通过；新增 CTest 预计 **1**。

### 最终门禁与文档

focused、ASan+UBSan+LSan、纯库 TSan、默认全部目标、30 个显式 fuzz targets、完整 CTest、独立 fuzz、七项合同、独立审查、无 `.git` archive 构建和同 SHA clean Git checkout。最终计数按新注册测试实际输出记录。

新增“Aspect 换级每连接 baseline”交付行，预计 **72→73 delivered**；开放行改为“Aspect 自动跨 Store/跨 World 持久化与共享 live World 仍开放”，开放行数不变。设计、网络/AOI 文档和状态台账同步，普通推送后按实际记录远端结果。

## 非目标

- 普通换级时重建 Store、跨 Store 自动 handoff、跨进程持久化或 schema 转换；
- 共享 live World、多写入者权威 simulation 合并、动态 persistent id 分配；
- 新 wire、ACK/可靠传输协议、AOI 算法或 Snowflake 修改；
- QNX、QNX present 日志 Minor、`#326` 和完整 CryENGINE parity。

## 当前修正（2026-12-29）：CSNP 水位与换级发送顺序

前述“下一次正常 AOI sync 消费换级请求”还需要一条传输前置条件：该 slot 必须已经成功把**当前 level 的 CSNP**交给 reactor 出站队列。`CoreAppNetTransport` 因此增加每 slot `aspect_csnp_level`，只在 CSNP 编码成功且该 slot `BREAK_NET_SEND_OK` 后记录 `snapshot.level_generation`；编码失败或 OVERLOAD/CLOSED 不推进它。最后成功水位可以仍是旧 level，不能误写为 0 或新 level。

发送分两段，避免把普通行为一并反转：

1. 已接受当前 level 的 slot 仍在 CSNP outbox 前执行普通 AOI sync；首次 baseline 的既有等待、同 level dirty 与 CSNP 的相对顺序不变。
2. 只有旧 `aspect_synced_level` 非零且落后、并已接受当前 level CSNP 的 slot，才在 outbox 后执行换级 sync。新 level CSNP 因而先于完整 active BRA；失败 slot 等待下一次成功，其它已就绪 slot 不被阻塞。`level_baselines` 仍只计成功 force 请求，恢复时恰好增加一次，后续同值 tick 不制造 DIRTY。

`net_slot_move` 同时迁移 `aspect_synced_level`、`aspect_csnp_level` 和既有首包/AOI 状态，并清源 slot；close、release、add 和 destroy 都清理新水位，禁止跨连接或代次复用。真实回归先让身份 A 在临时 slot 完成初始 baseline，再释放占用首选 slot 的未认证 blocker，并在同一 tick 换级且保持值不变，实际 reclaim 后恰好重发一次完整 baseline，源 slot 不残留水位。

新增真实 `net_send_pending` 回归在旧实现上为 **195 PASS + 4 FAIL / 199**，分别捕获换级 BRA 抢跑、CSNP encode/send 失败抢跑和 slot move 漏 full。最终直接套件 **199/199 PASS**；transport 重复 CTest 3 次通过，包含普通 Aspect loopback、remote Aspect 直接测试与 `test_core_app_network_remote_aspect_level` 的聚焦组合 **4/4 PASS**。这些是本次局部验证，不改写前述历史门禁或状态总账。
