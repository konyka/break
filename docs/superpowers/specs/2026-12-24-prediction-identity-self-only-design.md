# 按连接仅公开自己的预测槽身份设计

日期：2026-12-24
状态：实现已完成；最终文档 HEAD、主树复验及远端交付门禁待完成

## 1. 目标与范围

当前 `--prediction-anonymous` 从所有预测槽移除组件 10，默认模式则向每个能收到槽实体的连接公开其设备 `key_id`。状态台账仍明确缺少“按连接选择性公开 `key_id`”（`docs/Implementation_Status.md:15653`）。

本切片新增默认关闭的 `--prediction-identity-self-only`：每个连接仍可在自己的预测槽上读取组件 10，但其它预测槽的组件 10 对该连接不可见。未分配槽与无槽连接也不能借此读取任何设备身份。

这是 Break 已有网络身份隐私边界的补齐，不声称 CryENGINE 自身具有 `key_id` 或同名选项。它不改变默认模式、全局匿名模式、权威战斗、客户端伤害权限或既有 AOI 规则。长期完整 CryENGINE parity 保持 active。

网络继续使用 `~/opensource/snowflake` 的固定提交 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。不修改 Snowflake 源码，不增加或改变消息 ID、BRWD/aspect 线上布局、组件 10 的 `u64` 类型、schema hash 规则或权威 World 内容。

## 2. 已核实的现状

- 组件 10 是预测槽的设备身份；`--prediction-anonymous` 不注册、不写入它，默认模式写入 AUTH v2 `key_id`：`engine/apps/core_app/core_app_net_transport.c`、`docs/Implementation_Status.md:15643-15653`。
- 每个接收方已经可以通过 `BreakRuntimeWorldSessionConfig.publish_keep` 得到独立的 immutable snapshot 视图；publication 与 reliable log 共用该机制：`engine/src/runtime/runtime_world_session.h:63-102`。
- 当前视图只按实体过滤，保留实体的全部组件：`engine/src/ecs/world_snapshot.h:29-44`、`engine/src/ecs/world_snapshot.c`。
- `BreakWorldDelta` 已能表达组件新增与删除：`engine/src/ecs/world_delta.c:125-131,227-231`；BRWD 应用已有 COMPONENT_REMOVE 路径，因此不需要新 wire record。
- `CoreAppNetPredictionInterest` 已由 `publish_keep_user_for` 按连接重置并携带 slot、AOI、分组和持久身份 scope：`engine/apps/core_app/core_app_net_transport.c:1629-1733`。
- 本文的 legacy publication 指 Runtime adapter 的共享 publication 路径，与 reliable log 相对。`CoreAppNetTransportConfig.world_use_legacy_publish` 是另一条诊断回退路径，不支持逐连接裁剪，不能与前两者混淆：`engine/apps/core_app/core_app_net_transport.h:62-70,141-145`。
- 现有 Runtime publication 与 reliable log 都经过 adapter；OVERLOAD resume 保留已开始 attempt，可靠日志只有在建立 attempt 后才消费 epoch：`engine/src/runtime/runtime_world_session.c`、`engine/src/ecs/world_session.c`。
- `core_app_net_transport_world_prediction_view_for_test` 是 transport 单元测试取得私有视图的入口；它也必须走新组件过滤，否则单元测试会绕过生产语义。

## 3. 方案比较

### 方案 A：immutable snapshot 的实体 + 组件联合视图（采用）

扩展现有 snapshot 视图，让实体谓词先决定保留哪些实体，再让组件谓词过滤这些实体的组件。World Session 和 Runtime adapter 在两条发布路径上使用同一视图描述。

优点：权威 World 只有一个；每个接收方保留独立 baseline；现有 full/delta、可靠恢复、AOI、引用计数与重试模型可以复用。默认路径只做兼容包装，不改变结果。

### 方案 B：每连接复制并修改 World

先复制权威 World，再从副本删除其它槽的组件 10，最后构建 snapshot。该方案需要额外的 World 容量、实体句柄与 generation 管理、组件 schema 同步和销毁路径，也容易让接收方 baseline 与错误 World 关联。拒绝。

### 方案 C：每连接使用不同组件 schema

只给自己的连接注册组件 10，会使同一连接集合出现不同 schema hash，并把功能耦合到尚未交付的 wire schema negotiation。组件“值在某视图缺失”不等于“schema 未注册”。拒绝。

## 4. ECS snapshot 视图合同

新增组件谓词与联合视图描述，概念接口如下，最终命名与现有 C API 风格一致：

```c
typedef bool (*BreakWorldSnapshotComponentFilter)(
    void *user, const BreakWorldSnapshot *snapshot,
    Entity entity, ComponentType component);

typedef struct BreakWorldSnapshotViewFilter {
    BreakWorldSnapshotEntityFilter keep_entity;
    BreakWorldSnapshotComponentFilter keep_component;
    void *user;
} BreakWorldSnapshotViewFilter;

BreakWorldSnapshot *break_world_snapshot_filter_view(
    const BreakWorldSnapshot *snapshot,
    const BreakWorldSnapshotViewFilter *filter);
```

合同：

1. `snapshot`、`filter` 不能为空；`keep_entity` 与 `keep_component` 至少一个非空，否则返回 NULL。
2. 对输入 snapshot 按原实体顺序调用 `keep_entity`。NULL 表示保留全部实体。
3. 只对保留下来的实体调用 `keep_component`，组件顺序保持原顺序；NULL 表示保留全部组件。组件谓词只能读取传入 snapshot 和本次解析出的上下文，不能读取或修改权威 World。
4. 即使某实体的组件全部被过滤，实体仍保留；实体存在性与组件可见性是独立决定。
5. 新视图深拷贝所需字节，拥有独立引用计数，不借用源 snapshot 的组件存储；源视图可以先释放。
6. tick 与 schema hash 继承，hash 与 snapshot id 按过滤后的实体和组件内容重新计算，规则与 `break_world_snapshot_build` 一致。不同接收方的视图 id 可以不同，这与现有 AOI 视图一致。
7. 既有 `break_world_snapshot_filter` 成为 `keep_component == NULL` 的兼容包装，既有调用方的实体顺序、组件字节、id、hash 和错误结果不变。
8. 分配失败返回 NULL；不允许返回半成品或修改源 snapshot。

## 5. World Session 与 Runtime adapter

### 5.1 Session

新增接受 `BreakWorldSnapshotViewFilter` 的 publication 与 reliable-log 发布入口。既有 `...publish_snapshot_filtered_id` 与 `...publish_from_log_filtered` 保持为只含实体谓词的包装。

- 新入口先构造联合视图，再沿用现有 full/delta baseline、fragment、ACK、NEED_FULL 与恢复逻辑。
- 活跃 attempt 的 OVERLOAD resume 不重新过滤；它继续发送开始 attempt 时确定的视图。
- reliable log 只有在成功建立新 attempt 后才消费 epoch。视图构造失败返回既有 INVALID 类结果，不推进 reader，不丢失该 epoch。
- 没有组件谓词时，新入口与旧入口的结果和线上字节一致。

### 5.2 Runtime adapter

`BreakRuntimeWorldSessionConfig` 尾部新增可选 `publish_keep_component`，与 `publish_keep` 共用 `publish_keep_ctx` 和 `publish_keep_user_for` 解析出的每连接上下文。

- 任一谓词存在就启用私有视图；只有组件谓词时不过滤实体。
- `publish_keep_user_for` 可以在任一中存在，保持现有每次 publish 调用前解析的合同（包括 OVERLOAD resume）；是否重新构建视图由 Session 的 attempt 状态决定。没有谓词时仍拒绝孤立的 resolver。
- publication 与 log 都传递同一个联合视图描述；`publish_requires_ready`、公平 continuation、ACK gate、epoch 记账和 rebaseline 规则不变。
- 配置校验把 `publish_keep_component` 纳入“需要 publication 或 log”的条件，避免无数据源组件视图。
- adapter 既有只读统计不增加身份字节，也不泄露被过滤的组件。

## 6. core_app 行为与配置

### 6.1 CLI 与 transport 配置

新增 `CoreAppNetTransportConfig.prediction_identity_self_only` 和服务端 CLI `--prediction-identity-self-only`。

- 需要 `--network --world-replication --prediction`，缺前提在启动前失败。
- 与 `--prediction-anonymous` 组合在启动前拒绝，因为后者已从 schema 移除组件 10，新选项不会有任何效果。
- transport 配置同时出现 `prediction_identity_self_only` 与 `world_use_legacy_publish` 时拒绝，即使也启用了 reliable publish；这与既有逐连接 interest 规则一致，不宣称支持诊断回退路径。
- 可与 `--world-client-view`、距离 AOI、固定对象裁剪和 `--prediction-interest-same-group` 组合。
- remote `--connect` 不接受这个服务端发布策略；help、target contract 和 transport 配置测试覆盖。
- 默认 false。默认模式与 `--prediction-anonymous` 的 schema、组件注册和发布结果完全不变。

### 6.2 每连接组件谓词

`net_world_prediction_keep_user` 将本模式解析进当前连接的 interest。启用本模式时，即使没有任何 AOI 选项，也安装既有实体谓词与 resolver，以保留现有持久身份 scope 和 unslotted 行为。

组件谓词采用以下规则：

1. 组件不是 10：保留。
2. 当前上下文没有有效连接槽：拒绝组件 10。
3. 实体不是预测槽：拒绝组件 10；本模式只允许自己的预测槽公开身份。
4. 实体是当前连接自己的预测槽：保留组件 10。
5. 实体是其它预测槽：拒绝组件 10。

`net_world_prediction_keep_component` 只读取原始 snapshot 中的实体身份与已解析 slot，不读取 `key_id` 字节来决定权限，也不修改 World。

### 6.3 与分组/AOI 的组合顺序

实体谓词始终先于组件谓词，并读取原始 snapshot。因此 `--prediction-interest-same-group` 仍可使用所有槽的组件 10 做服务端分组判断，随后私有视图再隐藏其它槽的身份。组件过滤不能反向扩大实体可见性。

迁槽或重连后，resolver 按当前连接槽重新解析：新自己的槽可在后续 full/delta 中出现组件 10，其它槽继续缺失。其它连接不会因为我们迁槽而看到我们的身份。活跃 OVERLOAD attempt 例外地继续使用其原视图，与新 attempt 的既有规则一致。

## 7. 错误处理与兼容性

- 新配置错误在创建 manager/socket 前失败，不能静默退回默认公开模式。
- 视图分配或构造失败按既有发布失败路径处理，不发送缺少身份保护的部分 snapshot，不消费可靠 epoch。
- 默认配置下不得增加每连接组件遍历或私有视图分配；只有启用组件过滤时才走新路径。
- 组件 10 的缺失是普通 delta 语义，不是 schema 错误或 protocol error；客户端仍注册相同的组件类型。
- 组件 19/20、持久身份 scope、BRCE/BRPJ、语音和预测校正路径不改。
- 不交付通用字段级 ACL、角色权限系统、wire schema negotiation、跨 World id 编码或身份目录多副本交接。

## 8. TDD 与验收

### Task 1：snapshot 联合视图

先在 `test_world_snapshot_filter` 加入编译/行为 RED：

- 只按组件过滤可保留实体并删除指定组件；实体 + 组件联合过滤的顺序正确。
- 源 snapshot 先释放后视图字节仍有效；tick/schema 继承，id/hash 按内容重算。
- 组件全被过滤的实体仍存在；NULL 谓词、空参数和分配失败遵守合同。
- 既有实体过滤结果与旧路径逐字节一致。
- 变异：过滤实体、误删自己的组件、源存储 borrowed、忘记重算 id、组件全无时删除实体，均须判红。

随后补 Session 的 publication/log 视图测试，证明 full、delta、OVERLOAD resume 不重新过滤，以及构造失败不消费 epoch。

### Task 2：Runtime 两条发布路径

先在 adapter 直接测试中取得缺少组件过滤的 RED：

- publication 下 A 仅看 A 身份，B 仅看 B 身份；无实体谓词时仍建立组件视图。
- reliable log 每个 epoch 都应用相同规则，full 与 delta 均正确。
- adapter 可按既有合同在 resume 时解析 user，但 Session 不得再次调用实体/组件谓词或重建视图；用谓词调用次数不变证明。
- 没有谓词时既有 publication/log 回归不变。
- 变异：只接 publication、不接 log、误用全局上下文、resume 重滤、无数据源接受组件谓词，均须判红。

### Task 3：core_app 配置与真实双连接回路

先在 transport 直接测试与 CLI 合同取得 RED：

- 两个不同 `key_id` 的连接各自只能读取自己的组件 10；其它槽、未分配槽和无槽视图均无身份。
- legacy 与 reliable 下迁槽/重连后的新 own slot 正确出现组件 10，其它槽不泄露。
- 与 same-group/AOI 组合时，实体裁剪结果保持，身份只在组件层隐藏。
- 默认与全局匿名回归不变；缺少前提、与 anonymous 或 `world_use_legacy_publish` 组合、remote misuse 均明确拒绝。
- `core_app_net_transport_world_prediction_view_for_test` 必须覆盖生产同一过滤逻辑。

扩展真实 Snowflake 测试 harness，使用两个不同 keyring 身份同时连接生产服务端，分别验证 legacy publication 与 reliable log：

- A 的重建 World 只有 A 自己槽带 `key_id=A`，B 槽无组件 10；B 对称。
- full 后至少应用一次 delta；协议错误、schema mismatch 与非预期 NEED_FULL 为零。
- 既有默认公开、全局匿名、AOI、client-view、预测和语音测试保持通过。

### Task 4：评审、文档与交付门禁

- 对关键变异逐一取得 RED，精确恢复后重跑 GREEN，不用提高容量或删除断言掩盖失败。
- 请求独立评审，重点检查每连接上下文、重试视图固定性、可靠 epoch 消费、引用计数、迁槽、默认兼容和隐私泄漏；Critical/Important 必须先修复。
- focused 普通与 Clang ASan+UBSan 实际通过，无 sanitizer/leak 诊断。
- 默认全部目标与全部显式 fuzz 目标构建成功；未过滤 CTest 无失败，既有条件 SKIP 单列，Snowflake/fuzz 选择数按实际注册更新。
- 仓库命名、源码编码、CI 执行语义、core_app 兼容/配置、状态台账和 `git diff --check` 通过。
- 在最终文档 HEAD 复验后普通 fast-forward 推送，核对本地/远端 SHA 与实际远端作业；不强推，不制造自引用状态提交。

## 9. 文档与状态更新

实现时同步维护：

- `docs/design/ecs_snapshot_replication_aoi.md`：联合 snapshot 视图、Session/Runtime 合同。
- `docs/design/runtime_world_aoi_integration.md`、`docs/design/online_session_network.md`：两条生产发布路径及重试语义。
- `docs/design/core_app_integration.md`：CLI、组件 10 的每连接可见性和迁槽行为。
- `docs/cross_engine/missing_capabilities.md`：只收窄该项身份隐私边界，历史日期记录不改写。
- `docs/cross_engine/cryengine_parity_status.md` 与 `engine/tests/test_status_ledger.py`：新增交付行并移除“按连接选择性公开 `key_id`”开放行；预期台账由 **63/15/32** 变为 **64/14/32**，以验证器实际输出为准。
- `docs/Implementation_Status.md`：记录真实 RED/GREEN、变异、sanitizer、完整门禁、提交与实际远端结果，不预写通过。
- `docs/superpowers/plans/2026-12-24-prediction-identity-self-only.md`：书面规格复核后编写并逐步勾选。

## 10. 明确不交付

通用组件级权限管理、跨 World 持久身份 wire 编码、schema negotiation、多副本目录服务、跨实例交接、服务端合并视角驱动交互、完整物品实体拾取、跨机/公网、真实设备、真实 GPU 和完整 CryENGINE 行为一致性均不在本切片内。`#326` 未复现、未归因，继续开放。
