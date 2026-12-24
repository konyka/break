# BRWD/v2 跨 World 持久身份接收设计

日期：2026-12-24
状态：三层边界已由用户指定；书面规格待复核。本文件不表示功能已实现或测试已通过。

## 1. 目标与独立验收边界

把跨 World 持久身份接收收敛为三个可独立验证的层次：

1. **映射事务**：`BreakNetEntityMap` 支持深拷贝候选、全量重置绑定和无失败提交；失败只销毁候选，最后确认的映射不变。
2. **BRWD/v2 编解码**：在保留 BRWD/v1 字节格式的同时，增加可选的持久身份绑定记录和目标映射 hash，并提供 World 与映射的联合事务入口。
3. **World Session 每连接接收映射**：每个打开的连接持有独立接收映射；只有 owner-thread drain 才推进 World、baseline 和映射。

真实验收复用 `test_world_session_loopback` 的两个 TCP socket、Snowflake acceptor/reactor、`BreakSessionManager`、BRFG 分片及 World Session 回路。不得用两个内存对象代替双连接，也不得把该证据写成 core_app、aspect、TLS、跨机或完整生产发布验收。

网络继续使用 `/home/timeshift/opensource/snowflake` 的固定提交 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`，不修改 Snowflake 产品源码，不增加 Snowflake 消息 ID，不改变 BRFG/envelope/Session 线格式。

### 非目标

- core_app、Runtime adapter、aspect、权威 World 自动发布映射、slot 分配或身份目录接线。
- TLS/AUTH-v2 新协议、跨机部署、NAT、QUIC 或新的网络依赖。
- World/ECS 并行访问、跨线程事务、通用数据库事务或持久化磁盘事务。
- 完整 CryENGINE 行为一致性、预测回滚、共享 live World 或战斗裁决。

## 2. 已核实现状与基线

隔离工作树为 `.worktrees/brwd-persistent-identity`，分支 `brwd-persistent-identity`，基线提交 `6ae2b3754dbc7ab302d0bc9aecd7d377762cf6c3`，与当时 `master/origin/master` 相同。

- `net_entity_map.{h,c}` 已有非零 u64 id、双向查找、adopt/rebind/release、一一对应和容量约束，但没有 clone/swap 事务。
- `world_delta_wire.{h,c}` 只有 BRWD/v1：60 字节头、17 字节 World record header，full 只含 CREATE/ADD，delta 含五种 World record。
- `world_session.c` 的 `world_session_apply_completion` 已把接收 World 与 baseline 的成功提交放在 owner drain 中，但没有接收映射。
- `test_world_session_loopback` 已有真实双 socket、独立 remote World、交错分片、独立 ACK/NEED_FULL 和背压用例。
- 新建构建目录 `build-brwd-identity-session-v2` 后，基线 `test_net_entity_map`、`test_world_delta_wire`、`test_world_session_loopback` 为 **3/3 PASS，0 FAIL**。该结果只说明未改代码的基线健康，不表示本设计已经交付。

## 3. 方案比较

### 方案 A：独立身份记录 + map clone/swap + 每连接接收映射（采用）

BRWD/v2 把持久身份记录放在 World records 之后。full 携带完整目标绑定集，delta 携带相对当前接收映射的 BIND/UNBIND 变更和最终映射 hash。映射先在与 World 相同的事务边界内构造、校验，再以无失败 swap 提交。

优点：持久身份不依赖 ECS 组件是否被裁剪；v1 保持兼容；A/B 接收方可拥有不同映射；失败回滚与现有 World staging 语义一致。代价是 v2 full 需要传输完整绑定集，delta 发布方需要同时提供身份变更和目标 hash；本切片只实现编解码及接收侧，不自动推导 core_app 发布策略。

### 方案 B：用普通组件携带持久 id

实现看似最少，但组件过滤、schema 注册和 AOI 会改变身份是否可见；组件字节也不能自然表达“从旧 World Entity 重绑到新 Entity”的整表原子提交。拒绝。

### 方案 C：每连接复制完整 World 与映射

隔离直观，但重复 ECS 存储、schema 和生命周期管理，且仍需要协议记录与提交边界。对现有 per-connection baseline 没有额外收益。拒绝。

## 4. 分层与架构

### 4.1 分层图

```mermaid
flowchart TB
    subgraph Transport[既有 Snowflake / break_net，不改线协议]
        TCP[TCP socket]
        Session[BreakSessionManager]
        BRFG[BRFG fragment / reassembly]
    end
    subgraph Receive[World Session：每连接接收状态]
        Queue[per-connection completion queue]
        Tx[联合提交：World + baseline + identity map]
        Query[只读身份查询]
    end
    subgraph Codec[BRWD codec]
        V1[BRWD/v1：既有 World records]
        V2[BRWD/v2：World records + identity records + target hash]
    end
    subgraph Identity[映射事务]
        Clone[clone last-confirmed]
        Stage[full reset 或 delta BIND/UNBIND]
        Validate[一一对应、实体存活、目标 hash]
        Swap[无失败 commit]
    end
    TCP --> Session --> BRFG --> Queue --> V1
    Queue --> V2
    V1 --> Tx
    V2 --> Clone --> Stage --> Validate --> Tx
    Tx --> Swap --> Query
```

### 4.2 每连接架构图

```mermaid
flowchart LR
    subgraph Server[一个 BreakWorldSession]
        subgraph A[连接 A 私有状态]
            AQ[completion FIFO A]
            AB[baseline A]
            AW[remote World A]
            AM[identity map A]
        end
        subgraph B[连接 B 私有状态]
            BQ[completion FIFO B]
            BB[baseline B]
            BW[remote World B]
            BM[identity map B]
        end
    end
    CA[Snowflake client socket A] --> AQ
    CB[Snowflake client socket B] --> BQ
    AQ --> AW
    AQ --> AB
    AQ --> AM
    BQ --> BW
    BQ --> BB
    BQ --> BM
    AM -. 不共享可变状态 .-x BM
```

映射、baseline 和 remote World 都按 `BreakConnectionKey` 隔离。同 key close/reopen 创建全新映射；`BreakConnectionKey` 本身不是跨 World 持久身份。

## 5. 映射事务合同

在 `net_entity_map` 增加三类原语，具体命名在计划中按现有 C API 风格确定：

```c
BreakNetEntityMap *break_net_entity_map_clone(const BreakNetEntityMap *source);
bool break_net_entity_map_reset_bindings(BreakNetEntityMap *map);
bool break_net_entity_map_commit(BreakNetEntityMap *live,
                                 BreakNetEntityMap **candidate);
u64 break_net_entity_map_binding_hash(const BreakNetEntityMap *map);
```

### 5.1 clone 与候选

- clone 深拷贝绑定数组、capacity/count、next_id、conflicts/overloads；源与候选不共享可变数组。
- 候选上的 adopt/rebind/release/reset 不改变源。候选可直接 destroy，表示回滚。
- reset 只清除 live bindings，不复位 next_id 或累计诊断；已释放/已采用 id 的分配器高水位不能倒退。
- 既有 create/bind/adopt/rebind/release/query/scope API 结果不变。

### 5.2 hash

- hash 输入为规范排序后的 `(id:u64, entity.index:u32, entity.generation:u32)`，整数显式小端，并包含格式域分隔和记录数。
- 排序以 id 的无符号数值升序为准；map 内部 release-swap 顺序不得影响结果。world_key 不进入线上 hash，因为同一 id→Entity 绑定可被不同接收方放在各自的本地 world_key 下。
- 空映射也有固定非零 hash。算法采用与现有 snapshot id 同级的确定性内容校验，不把它声明为 MAC 或安全认证。
- hash 返回 0 保留给 NULL 输入或临时数组分配失败；任何有效映射（包括空映射）都不得返回 0。分配失败属于事务失败，不能返回未校验候选。

### 5.3 commit

- 前置条件为 live、candidate 及 `*candidate` 非空且不是同一对象；不满足时返回 false 且不改变任何对象。
- 满足前置条件后只交换两个对象的内部状态，销毁携带旧 live 状态的候选对象并把 `*candidate` 置 NULL。此阶段不分配、不查找、不调用可能失败的外部代码。
- World 提交成功后才调用 map commit；map commit 后不再执行可能失败的操作。随后才能替换 baseline 并生成 ACK。

## 6. BRWD/v2 线格式

### 6.1 兼容原则

- v1 的 `BRWD` magic、version=1、60 字节头、record offset、17 字节 record header、payload、snapshot id 和 canonical re-encoding 全部不变。
- 现有手工零初始化 `BreakWorldDeltaWire` 继续编码为 v1；现有 full-snapshot helper 也继续输出 v1。
- v1 不允许携带 identity count、identity records 或 identity hash；拒绝时不写输出。
- decode 根据 version 严格选择 v1 或 v2，其他版本拒绝。v1 的旧 golden bytes 逐字节不变。
- v2 是独立身份事务。既有只理解 World records 的 rebuild/apply 入口必须拒绝 v2，不能静默忽略身份记录。

### 6.2 v2 头与记录

v2 头为 **72 字节**：

```text
offset  size  meaning
0       60    与 v1 完全相同的字段和语义，version=2
60      8     identity_hash:u64 LE，最终完整目标映射的规范 hash
68      4     identity_record_count:u32 LE
72      ...   既有 World records，每条仍为 17 字节头 + payload
...     ...   identity records，每条固定 17 字节
```

identity record：

```text
kind:u8 || identity_id:u64 LE || entity.index:u32 LE || entity.generation:u32 LE
```

`kind` 只有 `BIND=1` 与 `UNBIND=2`。BIND 的 id 和 Entity 都必须有效；UNBIND 同时携带 id 与预期旧 Entity，用于检查接收方 base，不允许用“任意当前位置”解除绑定。

full：

- 只允许 BIND；这些记录是最终完整映射，不是叠加到旧映射上的补丁。
- 空身份记录表示最终空映射，identity_hash 必须是空映射 hash。
- 同一 id 不得重复，同一最终 Entity 不得绑定两个 id。

delta：

- BIND 把 id 绑定到目标 Entity，可表示新增或重绑；UNBIND 删除与 id、Entity 精确匹配的现有绑定。
- 同一 id 在一个包中至多出现一次；多个 BIND 不得争用同一目标 Entity。UNBIND/BIND 的记录顺序不影响最终目标语义。
- delta 可以没有身份变更，但仍须携带应用后的完整映射 hash；hash 覆盖未变更绑定。
- 最终所有绑定都必须指向 target snapshot 中存活的实体。被销毁实体若仍有绑定，整包拒绝；不静默隐式解绑。

identity_record_count 上限为 **65,536**，与 map 最大容量一致；full 与 delta 都按唯一 id 数执行该上限。World record count 上限、单包 64 MiB 上限、精确剩余长度、宽整数、非对齐输入和 decode 输出清零规则与 v1 一致。identity 数组由 decode 分配并由 `break_world_delta_wire_clear` 释放；World payload 仍借用输入 bytes。

### 6.3 联合事务

新增显式 v2 联合 apply 入口，输入包括 message、schemas、level、caller World/base、live map 和接收方 world_key，输出 target snapshot。内部顺序固定为：

1. 校验 v2 header、World records 和 identity records；重建并验证 target snapshot，但不修改 caller World。
2. clone live map；full 先 reset，delta 先执行精确 UNBIND，再移除 BIND id 的旧位置，最后统一 adopt 所有 BIND。
3. 检查一一对应、容量、target snapshot 实体存活和 candidate 的 identity_hash。任一失败销毁 candidate 和 target，World/map/baseline 不变。
4. 使用既有 full 原子替换或 delta staging apply 提交 World。失败仍不修改 map/baseline。
5. World 成功后执行无失败 map commit，再返回 target。调用方之后才能推进 baseline 和 ACK。

delta 的“先全部 UNBIND、再统一 BIND”允许同一事务交换或轮换实体位置，不依赖线上记录排列。候选上的冲突计数若未提交不影响 live 统计；Session 的 rejected/need_full 仍按实际拒绝累计。

## 7. World Session 每连接接收映射

### 7.1 配置与生命周期

`BreakWorldSessionConfig` 尾部追加可选接收身份配置：

- `identity_capacity`：0 表示禁用 v2 身份接收，非零范围 1..65536；默认 0 不分配每连接 map。
- `identity_first_id`：启用时 0 选择 1，非零作为接收 map 的本地分配器起点。
- `identity_world_key`：0 选择 1；该 key 是接收方本地命名，不进入线上 hash。

open 在桥接状态对外生效前同时准备 history 与 identity map，任何分配失败都回滚本次 open。close/reopen 销毁并重建映射，不继承旧绑定。

level rebaseline 与现有 remote World/baseline 规则一致：请求换代时保留最后确认的 World 和 map 供调用方读取，但拒绝没有新 baseline 的 delta；只有新代 full 成功后才一起替换。不能在新 full 到达前提前清空最后确认的 map。

### 7.2 drain 与查询

现有 `break_world_session_drain` 保持签名。配置启用后，Session 自动使用该连接的 map 处理 v2；配置禁用时 v1 行为完全不变，v2 被明确拒绝并进入 NEED_FULL，不生成 ACK。

新增按连接的只读查询：

```c
bool break_world_session_identity_entity(session, connection, id, out_entity);
bool break_world_session_identity_id(session, connection, entity, out_id);
```

未知连接、无效输入或未绑定均返回 false，输出清零。查询只读当前连接的 last-confirmed map，不能返回 staging 指针，也不能读到另一连接的绑定。

每个 completion 的处理结果为：

- v1 成功：只走既有 World/baseline/ACK 路径。
- v2 成功：World、该连接 map、baseline 同时推进，然后才产生 ACK。
- decode/base/schema/level/target/World apply/identity apply/hash 任一失败：该连接 last-good World/map/baseline 均不变，不计 applied，不 ACK；按现有规则产生 rejected/NEED_FULL。
- A 的失败、NEED_FULL、背压或 close 不改变 B 的 World/map/baseline/history。

### 7.3 成功时序图

```mermaid
sequenceDiagram
    participant C as Snowflake client socket
    participant R as Reactor + SessionManager
    participant B as BRFG bridge
    participant S as World Session connection slot
    participant T as v2 joint transaction
    C->>R: AUTHENTICATED World fragments
    R->>B: message handler（仅重组/入队）
    B-->>S: per-connection completion
    Note over S: 此时尚不改变 World/map/baseline
    S->>T: owner drain
    T->>T: rebuild target + clone/validate map
    T->>T: commit World，再 commit map
    T-->>S: target snapshot
    S->>S: replace baseline + queue ACK
    S-->>C: 既有 BRWC ACK 发送路径
```

### 7.4 失败回滚流程图

```mermaid
flowchart TD
    Start[取出该连接 completion] --> Decode{严格 decode 与 base 检查}
    Decode -- 失败 --> Reject[rejected；按规则 NEED_FULL]
    Decode -- 通过 --> Target[重建并验证 target snapshot]
    Target -- 失败 --> Reject
    Target --> Candidate[clone map 并应用身份目标]
    Candidate -- 冲突/容量/实体/hash 失败 --> Rollback[销毁 candidate/target]
    Rollback --> Reject
    Candidate --> WorldApply[既有原子 World apply]
    WorldApply -- 失败 --> Rollback
    WorldApply -- 成功 --> MapCommit[无失败 map commit]
    MapCommit --> Baseline[替换 baseline]
    Baseline --> Ack[生成 ACK]
    Reject --> Keep[保留 last-good World/map/baseline；不 ACK]
```

## 8. TDD 计划边界

所有新行为先在未修改实现上取得编译或行为 RED，记录实际命令和失败原因，再写最小 GREEN。不得通过删除断言、放大容量或修改 golden 预期掩盖产品缺陷。

### Task 1：映射事务

- clone 后修改/销毁候选不影响源；数组不共享。
- reset 清绑定但保留 next_id 和诊断；commit 成功交换状态并置空候选。
- 错误 commit 参数和候选冲突均无部分提交。用仅编入测试库的分配 failpoint 遍历 clone/hash 的临时分配失败；正式库不得导出该测试钩子。
- hash 与 release-swap 内部顺序无关，id/Entity 任一字节变化均改变 hash，空映射固定。
- 变异：浅拷贝、reset 重置分配器、commit 不释放旧状态、hash 使用内部顺序，均须判红。

### Task 2：BRWD/v2

- v2 full/delta golden bytes、宽 id/Entity、非对齐 decode、canonical re-encode、所有截断、尾随字节、count/size 上限。
- 非法 kind、零 id/Entity、重复 id、BIND 实体冲突、full UNBIND、delta 同 id 多操作均拒绝。
- v1 golden 与旧 helper 字节完全不变；v1 携带身份字段拒绝；旧 rebuild 遇到 v2 拒绝。
- full 重置、delta BIND/UNBIND、位置交换、无身份变更 hash、实体销毁未解绑、错误 base UNBIND、hash 篡改均验证联合原子性。
- 对每个失败点比较 World snapshot id、baseline 输入、map 全部绑定和 next_id，证明没有半提交。
- 扩展现有 `fuzz_world_delta_wire` 的版本与身份记录变异及参考模型，不新增另一套网络栈。

### Task 3：World Session 与真实双连接

先以库级 Session RED 验证默认关闭、open 失败回滚、v2 无 map 拒绝、查询隔离、close/reopen 和 rebaseline 保留最后确认状态。

随后扩展真实双 socket 用例：

1. A/B 经现有 AUTH 测试 handler 进入 `BREAK_SESSION_AUTHENTICATED`，打开各自 World Session connection。
2. A/B 接收不同 BRWD/v2 full，经反序和重复 BRFG 分片完成重组；drain 前 World/map/baseline 不变，drain 后分别只有自己的 id→Entity 绑定。
3. A/B 各应用至少一次合法 delta，包含 BIND、UNBIND 和重绑；对端 map 不变，ACK 与 target snapshot 对应。
4. 给 B 注入身份冲突或 hash 错误 delta：B 的 World/map/baseline 保持 last-good，产生 NEED_FULL、无该包 ACK；A 的正常 delta 和 ACK 不受影响。
5. B 用合法 full 恢复后再发 delta；close/reopen 后旧 id 查询失败。
6. 既有 v1 full/delta、NEED_FULL、ACK、背压和 Runtime 回路全部回归。

此验收不调用 core_app，不启用 aspect，也不声称自动发布映射已经交付。

### Task 4：验证、文档和交付

- 对关键事务、hash、v2 接线、每连接隔离做生产变异 RED，精确恢复后 GREEN。
- focused 普通与 Clang ASan+UBSan+LSan 通过，无 sanitizer/leak 诊断；网络库涉及共享状态时再运行既有 TSan focused，不伪称覆盖 core_app/Lua 的已知限制。
- 默认全部目标与显式 fuzz 目标构建成功；未过滤 CTest 无失败，条件 SKIP 和 NOT RUN 分开报告。
- 更新设计文档、状态台账和实现记录，只写实际执行结果。
- `git diff --check`、命名/发布符号/协议兼容合同通过；最终文档 HEAD 复验后普通 fast-forward 推送并核对远端 SHA 与实际 CI。

## 9. 文档维护

实现时同步更新：

- 本规格及 `docs/superpowers/plans/2026-12-24-brwd-persistent-identity.md`。
- `docs/design/ecs_snapshot_replication_aoi.md`：映射事务、v2 格式、联合提交和双连接证据。
- `docs/design/online_session_network.md`、`docs/design/runtime_network.md`：只追加本切片真实接收边界，不改写历史。
- `docs/cross_engine/missing_capabilities.md`、`docs/cross_engine/cryengine_parity_status.md`、`docs/Implementation_Status.md` 和状态台账：收窄“BRWD 持久身份编码/每连接接收映射”项，不提前关闭 core_app/aspect 或完整 CryENGINE parity。

## 10. 明确假设

1. 用户指定的“三层”就是本文件的独立交付边界；真实双连接仅指仓库已有 Snowflake Session socket 回路。
2. v2 只用于显式选择身份语义的调用方；旧调用方默认仍产生/消费 v1。
3. 本切片不需要自动从权威 map 生成 Session outbound delta；测试通过公开 v2 编码入口构造合法包，再经真实网络接收路径验证。
4. identity hash 是确定性目标校验，不代替 Snowflake Session 的认证与传输完整性。
5. `#326` 未复现、未归因，保持开放；QNX 工作保持暂停，不与本切片混合提交。
