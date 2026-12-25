# core_app Aspect 持久身份生产启用设计

日期：2026-12-26

## 目标

在既有 BRA2 库、AOI 和 Session 能力之上，为 core_app 的服务端 transport、独立真实 socket 客户端验收和正式 `core_app --connect` 接收器提供独立、默认关闭的持久身份开关。

本切片只把固定 Aspect 对象的非零 u64 身份接入现有生产路径。默认 BRA1 字节、Aspect handle、AOI 调度、record epoch/hash、BRFG 分片、BRCE 战斗事件和 Snowflake Session 行为保持不变。

网络继续直接使用固定提交 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d` 的 Snowflake。不得修改 Snowflake 产品源码，不新增消息 ID，不新增第二套网络栈。

## 范围与非目标

交付：

1. core_app 服务端 authoritative/inbound Store 的可选身份模式，固定 handle `{1,1}`、`{2,1}` 分别绑定持久 id `1`、`2`；
2. 真实 core_app 服务端与独立测试客户端之间的 BRA2 发送、接收、乱序/重复分片、identity 查询和服务端 drain 验收；
3. canonical test peer 与正式 `core_app --connect --aspect-identity` 之间的 BRA2 接收、实际学习身份、只读统计和既有 BRCE/Aspect 战斗收敛兼容验收；
4. 默认 BRA1 和禁用身份客户端拒绝 BRA2 的负对照，以及对应设计、状态和 CI 执行选择文档。

不交付：

- 跨 World、跨 handle 自动迁移，或按 persistent id 自动创建/换绑对象；
- 共享 live World、权威 simulation 合并、预测回滚；
- BRWD、BRCE、BRPJ、BRFG、envelope 或消息 ID 的格式变化；
- 动态实体身份分配、持久数据库、通用 CryEntity 代理/扩展映射；
- 完整生产服务端与完整生产客户端的双端 Aspect 专项回路；本切片使用下文两种明确分开的拓扑；
- QNX、`#326`、跨机、公网、实体平台或完整 CryENGINE parity。

Aspect 的 id `1/2` 与 BRWD/v2 固定对象 id 数值一致是有意的稳定约定，但两个命名空间仍独立。本切片不自动 join World map 与 Aspect Store，也不把 Aspect persistent id 写进 BRCE。

## 方案比较

### 采用：独立 `--aspect-identity`

服务端要求 `--aspect-replication`，客户端可在 `--connect` 上独立启用接收。该选项与 `--world-identity` 解耦，默认关闭。

优点是部署意图清晰、默认兼容、可分别验证服务端与客户端；代价是多一个 CLI/config 字段。

### 不采用：复用 `--world-identity`

虽然配置项较少，但会强迫只需要 World 或 Aspect 其中一项的部署同时启用两者，也把两个独立命名空间误表现为同一事务。

### 不采用：Aspect 开启后始终使用 BRA2

实现最短，但会改变既有 `--aspect-replication` 的默认线格式，并使未启用身份的既有接收端失效。

## 配置与 CLI

在 `CoreAppNetTransportConfig` 尾部追加零初始化即为 false 的字段：

```c
bool aspect_identity;
```

在 `CoreAppRemoteConfig` 尾部追加同名字段。二者互不从对方隐式推导。

CLI 规则：

- `--aspect-identity` 是网络选项；没有 `--network` 时仍由现有网络选项规则拒绝。
- 服务端模式要求 `--aspect-replication`，否则返回 CLI 错误；`CoreAppNetTransportConfig` 的直接创建也以 NULL 拒绝 `aspect_identity && !aspect_replication`。
- `--connect` 模式把该选项复制到 `CoreAppRemoteConfig.aspect_identity`，不要求服务端的 `--aspect-replication`，且不把它列入 server-only 冲突。
- CLI help 必须完整写为 `--aspect-identity (server: requires --aspect-replication; --connect: independent)`，避免向 remote 客户端暗示必须提供服务端专用选项。
- `--world-identity` 不隐含 `--aspect-identity`，反之亦然。
- 缺省配置、现有调用方和现有命令行继续 BRA1。

## 服务端绑定与所有权

`CoreAppNetTransport` 保存配置副本。创建 authoritative/inbound Store 时，将 `BreakAspectStoreConfig.persistent_identity` 设为该副本。

authoritative Store 的既有保留 index 0 不注册、不发布。两个固定对象经既有 AOI register 得到 `{1,1}`、`{2,1}` 后，立即分别绑定 id `1/2`；inbound Store 在既有 pre-adopt 后绑定相同 handle/id。

绑定必须在首条 Session 消息可处理之前完成。任何 create/register/adopt/bind 失败都沿现有启动失败和回收路径返回，不留下半初始化 transport。

不修改 `net_aspect_update_object` 的六个 POD 字段、combat 的 health/flags 字段、schema hash 或调度顺序。身份由既有 `break_aspect_encode_with_epoch` 自动选择 BRA2；服务端收到的 BRA2 仍由 owner-thread `break_aspect_session_drain` 原子应用。

## 正式 remote 接收

`core_app_remote_aspect_open` 在参数尾部接收 `bool persistent_identity`，用它创建接收 Store；对象仍只 pre-adopt，不预先绑定身份。这样测试观察到的 id 必须来自实际 BRA2 包，而不是客户端猜值。

`CoreAppRemoteAspectState` 尾部追加：

```c
u64 source_identity;
u64 target_identity;
```

getter 从 receiver 的 Store 查询当前 live handle 已实际学习的身份。尚未收到对应对象记录时为 0；health/flags 因换代失效不清除已学习身份；空 receiver 或空 client 的失败输出仍整体清零。

`CoreAppRemoteStats` 尾部追加 `aspect_source_identity`、`aspect_target_identity`，最终 `network_client_stats` 行也在末尾追加对应十进制字段。旧字段的名称、顺序和含义不变，缺省为 0。既有 `network_client_aspect` 和战斗 convergence 事件不改格式，避免把身份混进 BRCE 收敛条件。

remote 接收仍按现有顺序执行：

1. 真实 socket envelope 经 manager adapter 进入 BRFG handler；
2. completion 只有 drain 时才调用 `break_aspect_apply`；
3. BRA2 按线传 handle 找 pre-adopt 对象，再原子学习身份、值和 epoch；
4. target 的 health/flags 投影沿用现有 `target_handle`；
5. BRCE target、Aspect `state.target` 和 `aspect_target` 继续使用 `break_aspect_aoi_id({2,1}) == 4294967298`，不得替换为 persistent id `2`。

启用身份的 Store 仍按库合同接受合法 BRA1；它表示允许并学习 BRA2，不冒充对端一定启用身份。专项验收必须断言非零身份和精确预期值。未启用身份的正式客户端收到 BRA2 时沿用现有 rejected/protocol-error 路径，不提交业务投影。多分片首记录可能先建立只有 pending fragment 的 receiver；若首个 completed packet 在任何成功 Aspect apply/epoch projection 前被拒绝，remote 必须销毁该半初始化 receiver，使最终 initializations/applied/rejected/drained/projection/identities 与原子 open 失败一样全部为 0。已提交过 Aspect 数据的 receiver 不使用这条初始失败清理规则。

## 数据流

```mermaid
flowchart LR
    CLI[--aspect-identity] --> ServerCfg[CoreAppNetTransportConfig]
    CLI --> RemoteCfg[CoreAppRemoteConfig]
    ServerCfg --> Auth[authoritative Store + bind 1/2]
    ServerCfg --> Inbound[inbound Store + preadopt/bind 1/2]
    Auth --> AOI[existing AOI + BRA2 encode]
    AOI --> BRFG[BRFG + authenticated Snowflake Session]
    BRFG --> PeerDrain[independent client drain/apply]
    RemoteCfg --> RemoteStore[remote Store + preadopt only]
    CanonicalBRFG[canonical peer BRA2 + BRFG] --> RemoteDrain[production remote drain/apply]
    RemoteDrain --> RemoteStore
    RemoteStore --> Projection[learned ids + existing health projection]
```

```mermaid
sequenceDiagram
    participant S as core_app authority
    participant A as Aspect AOI/Store
    participant N as Snowflake Session/BRFG
    participant C as receiving owner
    participant B as Combat mirror

    S->>A: register/adopt fixed handles, bind ids when enabled
    C->>N: authenticated session open
    S->>A: unchanged snapshot/combat values
    A->>N: BRA2 immutable attempt + existing fragments
    N-->>C: authenticated ordered completion
    C->>C: owner drain; validate then commit identity+values+epoch
    Note over C,B: persistent ids are metadata only
    B-->>C: BRCE source/target remain 4294967297/4294967298
```

## 错误与兼容矩阵

| 情况 | 结果 | 必须保持 |
|---|---|---|
| 默认服务端配置 | 原 BRA1 | 默认 loopback 全部旧断言不变 |
| 服务端 identity 无 aspect replication | CLI/create 拒绝 | 不创建部分 transport |
| `--connect --aspect-identity` | 允许并创建可学习 BRA2 的 Store | 不要求 `--world-identity` |
| 启用身份的服务端 | handle 1/2 输出 id 1/2 的 BRA2 | schema hash、AOI、epoch 不变 |
| 对端 BRA2 回传到服务端 inbound | 匹配预绑定 id 后原子应用 | drain 前无业务提交 |
| 正式 remote 未启用身份却在 level/combat ready 后收到完整 BRA2 | 现有拒绝/协议错误，清理未提交的首个 receiver | 保留合法 World/BRCE prelude；Aspect 身份、health、epoch、receiver stats 和 convergence 不提交 |
| BRA2 身份冲突、stale、malformed | 既有库错误与 stats | last-good 和原子性不变 |
| 换代使 health 无效 | 原 rebaseline/invalidate 行为 | 已学习身份保留，BRCE id 不变 |
| 空 getter/stats 输出 | 原 false/清零规则 | 不读取不完整 receiver |

## TDD 与验收

### Task 1：服务端配置、绑定和入站

先在 `test_core_app_net_transport` 和 CLI 合同增加 RED：

- 配置字段缺失/非法组合先编译或行为失败；
- 默认对象 id 查询为 0，opt-in 后 authoritative/inbound 的 handle 1/2 精确为 id 1/2；
- opt-in 的真实 AOI 输出 BRFG payload 以 BRA2 开始，默认测试仍要求 BRA1；
- 服务端收到匹配 BRA2 后仅在 drain 提交，身份不匹配/malformed 保留 last-good；
- CLI help、无 `--aspect-replication` 的服务端负例、独立 `--connect` 正例、与 World identity 解耦。

实现只做配置复制、Store 创建参数和固定对象绑定，不改网络库。

### Task 2：真实 core_app 服务端与独立客户端

保留 `aspect` 场景和精确 BRA1 检查，新增独立 `aspect-identity` 场景。共享 helper 可以参数化，但旧入口继续调用 identity=false。

新场景必须：

- 从真实 socket 收到并应用两个固定对象的 BRA2，正反映射 id 1/2 到原 handle；
- 比较全部既有 POD 值与 snapshot；
- 继续反序发送、合法片重复、schema mismatch 和 drain barrier；
- 客户端从已学习的 source 对象生成 BRA2 回传，证明服务端 inbound 身份与值路径；
- 服务端 applied/rejected/drained/duplicates/pending 等原有统计语义不放宽。

新增 `test_core_app_network_aspect_identity`，不要改写默认 `test_core_app_network_aspect` 的验收名称或目的。

### Task 3：正式 remote 学习与战斗兼容

先增加 receiver 单元 RED，再扩展 canonical peer 和 remote driver：

- identity=false 的旧 fixture 全部保留；
- identity=true 的接收端 pre-adopt 后身份仍为 0，真实 BRA2 baseline 后学习到非零 id；
- source/target 对象分别学习不同且非 1/2 的测试 id，防止生产端硬编码伪通过学习；
- identity mismatch、未启用 Store、invalidate/rebaseline 保持库和现有投影边界；
- BRCE source/target、事件顺序、health/flags、record epoch 和 convergence 断言不因 persistent id 改写。

新增 `test_core_app_network_remote_combat_aspect_identity`，分别验收：

1. 丰富 canonical peer 场景 → 正式 CLI `--connect --aspect-identity`，保持 applied/drained=3/3、duplicates=1、两个 target projection 和一个 convergence edge；
2. 同一丰富场景 → 显式 `CoreAppRemoteConfig.aspect_identity=true` 的组件 driver；
3. 新增 `combat_aspect_identity_ready`，先发送相同 snapshot/full/ACK、SHOT 1、DAMAGE 2 health=93，再发送一个完整 chaser BRA2 BASELINE epoch=1 health=93 和合法重复首片，随后直接 clean close；
4. 同一 ready mode 分别运行启用与未启用身份的正式 CLI。启用方必须 applied/drained=1/1、duplicates=1、source identity=0、target identity=`0x2233445566778899`、target=4294967298、epoch=1、health=93、convergences=1；未启用方必须 rc=2、errors=1，保留 World applied=1、combat shots=1、damage=1、health=93，且 Aspect initializations/applied/rejected/drained/projection/identities 全为 0，无 Aspect/convergence 事件。

ready 配对必须复用同一 peer mode，不能退回 CSNP 前 `first_only` 首片；后者只命中通用 `accepted_level` 顺序门，不能证明 disabled Store 的 BRA2 拒绝。临时把两个 remote open 调用强制为 `true` 时，未启用配对方必须因实际接受 BRA2 而 RED；恢复精确生产字节后再跑 GREEN。

这些验收只证明正式生产客户端与可控 canonical 对端，不称为生产服务端/生产客户端双端验收。

### Task 4：文档、独立审查与最终门禁

- 更新 `online_session_network.md`、`ecs_snapshot_replication_aoi.md`、`runtime_network.md`、`core_app_integration.md`、`missing_capabilities.md`、`cryengine_parity_status.md` 和 `Implementation_Status.md`。
- 新 CTest 加入 Snowflake CI 选择及执行语义合同；注册数只按实际差集记录。
- 独立 scoped/whole-branch 审查无开放 Critical/Important 后才进入最终门禁。
- Clang ASan+UBSan+LSan 覆盖新增 direct/transport/两条真实回路及既有默认回路；TSan 只跑适合的纯库/direct 项，不把已知全进程 Lua 限制记为通过。
- 完整构建、未过滤 CTest、全部 fuzz label（显式包含 `fuzz_editor_remote`）、七项仓库/CI 合同、状态台账和最终 HEAD archive 均须在交付 HEAD 上通过。
- 仅在工作区干净、验证完整后普通 fast-forward 推送并核对远端 SHA；CI/Windows/Proton/QUIC/Snowflake 结果按实际 run 记录，不预写。

## 基线与证据边界

隔离工作树为 `.worktrees/core-app-aspect-identity`，新构建目录为 `build-core-app-aspect-identity`，起点 `8fec90d2`。固定 Snowflake pin 已核对。

初始旧目录 `build-aoi-net` 的尝试不是有效产品基线：其中 core_app/test client 为旧产物且缺 remote peer/receiver 可执行文件，三项因此未形成行为验收。全新构建后的 focused 基线实际为 **8/8 PASS（24.21 秒）**，包含默认 BRA1 direct/AOI/Session、transport、真实 core_app aspect、remote receiver、remote combat/aspect 和 C++20 public API。

最终状态只能记录本切片实际运行的结果。即使上述全部通过，也只关闭 core_app 固定 Aspect 对象的生产身份接线缺口，不宣称动态对象迁移、跨连接共享 World 或 CryENGINE 行为完全一致。
