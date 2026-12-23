# core_app 生产路径接入持久身份 AOI scope 设计

日期：2026-12-23
状态：实现已完成；最终交付门禁与远端结果以 Implementation_Status 为准

## 1. 目标与边界

让 `core_app --world-replication --prediction` 的 legacy publication 与 reliable log 两条生产路径都实际调用 `break_net_entity_scope_keep`，在不改变现有物理裁剪语义和线上字节的前提下，对 prediction slot 增加持久身份校验。

本切片只交付 scope 适配器的生产接线。`break_aoi_compute` 和空间网格不接入 core_app；BRWD/aspect 的持久身份编码、跨 World 换级身份迁移、新的 AOI 规则或可见性变化不在范围内。

网络继续使用 `~/opensource/snowflake` 的既有固定提交，不修改 Snowflake 源码、消息格式、schema 或客户端权限。

## 2. 已核实现状

- `break_net_entity_scope_keep` 已能把 `BreakNetEntityScope{map,world_key,ids,count}` 转成 snapshot filter：只有绑定且属于 ids 集合的实体保留，NULL/未绑定/错误 world 都拒绝（`engine/src/ecs/net_entity_map.c:167-181`）。
- core_app 现有 `net_world_prediction_keep` 已处理固定对象、3D 距离、同组 key id 前缀和 level-user 物理范围；slot 实体当前直接返回 true，没有调用 scope 适配器（`core_app_net_transport.c:1630-1713`）。
- `client_view_ids` 和 `client_view_slot_ids` 已为每个 prediction slot 分配持久 id，但只在 `--world-client-view` 下创建，且供 client-view merge 使用（`core_app_net_transport.c:1408-1435`）。
- prediction slot 的 World Entity 随 world 生命周期存在，重连只改组件值，非过滤路径不销毁 slot（`core_app_net_transport.c:1298-1308`）。
- `break_aoi` 网格有意不接 core_app：8 槽逐对比较足够，而且 f32 坐标不能精确表达 u32 环上的回绕位置。不得以“使用 scope”为由改成另一套空间规则。
- `CoreAppNetWorldTestView` 已提供生产 world 的 test-only 观察入口，可借用映射指针并直接调用 `break_net_entity_map_id/release`，不需要新增生产测试 API。

## 3. 方案比较

### 方案 A：现有物理规则后接持久身份 scope（采用）

复用现有 slot id 映射，把 scope 作为现有规则之后的最后一道身份校验。优点是不改变 AOI 行为，能直接用“物理解除绑定”证明生产路径实际执行 scope，并同时覆盖 legacy 与 reliable 路径。

### 方案 B：用 `break_aoi_compute` 替换现有谓词

会引入 f32 精度、u32 环回绕和网格生命周期问题，违背当前明确的设计约束，并改变距离/组/live 规则，因此不采用。

### 方案 C：保留自定义谓词，不接 scope

实现最小，但不能关闭生产适配器未调用的缺口，也无法证明持久 id 与 World Entity 的绑定在生产中被执行，因此不采用。

## 4. 映射与生命周期

将 `client_view_ids` 的创建和 slot id 绑定从 `net_client_view_create` 前移到 `net_world_create_prediction_slots` 末尾，在全部 slot 创建成功后、设置 `world_prediction_slots_created=true` 前完成：

- 无论 `--world-client-view` 是否启用，只要 prediction slots 存在，就创建映射并绑定所有 slot，`world_key=1`。
- `net_client_view_create` 不再重复创建或绑定，只复用该映射构造 merge。
- `net_client_view_destroy` 继续统一释放映射和清空 slot id 数组；现有 world 销毁顺序覆盖正常与失败清理路径。
- 不为 scope 再分配一套 id，避免 merge 与 AOI 对同一实体使用不同身份。

`CoreAppNetPredictionInterest` 增加 `BreakNetEntityScope scope`。`net_world_prediction_keep_user` 每次重置 interest 时设置：

```c
interest->scope.map = t->client_view_ids;
interest->scope.world_key = 1u;
interest->scope.ids = t->client_view_slot_ids;
interest->scope.count = CORE_APP_NET_MAX_CONNECTIONS;
```

这些值都是 transport 拥有的借用数据，寿命不短于对应过滤调用。

## 5. 过滤顺序与行为合同

对 slot 实体，现有顺序保持为：

1. 固定对象规则（slot 之外的实体不进入 scope）。
2. 3D prediction 距离。
3. 同组身份前缀。
4. level-user live 状态与物理范围。
5. 新增 `break_net_entity_scope_keep(&interest->scope, snapshot, entity)`。

原有 `!interest` 或 `!has_slot` 拒绝逻辑不变。scope map 为 NULL、slot 未绑定或 id 不属于 slot 集合时必须裁掉；不得用 `return true` 掩盖这些状态。正常映射下所有 slot id 均在集合中，因此正常可见性、delta 和线上字节应与现状一致。

`CoreAppNetWorldTestView` 增加 `BreakNetEntityMap *prediction_ids`，实际返回 `client_view_ids`，仅供测试借用。测试通过 `break_net_entity_map_id` 找到一个 slot 的 id，再 `break_net_entity_map_release` 解除绑定；不得在测试进程内改变线上协议或伪造 scope 结果。

## 6. TDD 与验证

### 6.1 生产行为 RED

新增一个 test-only 解绑用例，覆盖 `--world-client-view` 关闭的场景：

1. 创建真实 transport，先证明目标 slot 在既有物理规则允许时出现在发布视图。
2. 通过 test view 解绑该 slot。
3. 在不改变其它输入的情况下再次发布，要求该 slot 被拒绝，其它 slot/固定对象保持原结果。
4. 分别在 legacy publication 和 reliable log 上验证。

未接 scope 时，旧谓词会继续接受该 slot，因此测试 RED。临时把最后一步改回 `return true` 或 `break_net_entity_scope_keep(NULL, ...)` 也必须判红；恢复后 GREEN。

### 6.2 现有回归

- `test_core_app_net_transport` 全部现有用例，尤其 interest radius、same-group、level-user、unslotted 和 reliable evictions。
- `test_core_app_network_world_prediction_interest`、`test_core_app_network_world_reliable_prediction_interest`、`test_core_app_network_world_level_users`、`test_core_app_network_remote_client_view` 的真实 Snowflake 回归。
- client-view merge/rebaseline、匿名 slot、level reload 与断开重连行为不得改变。
- Clang ASan+UBSan focused、完整默认构建及全部已注册 fuzz 目标、未过滤 CTest、仓库/CI 合同和 `git diff --check` 均通过。
- 提交并普通 fast-forward 推送后记录实际远端结果；缺 token 的 Snowflake lane、取消作业和未运行平台不得记为已验收。

## 7. 文档更新

实现时同步更新：

- `docs/design/ecs_snapshot_replication_aoi.md`：scope 的生产过滤顺序、映射生命周期和未绑定拒绝语义。
- `docs/design/runtime_world_aoi_integration.md`、`docs/design/core_app_integration.md`：legacy/reliable 共用路径与 test-only 解绑证据。
- `docs/cross_engine/missing_capabilities.md`：同位收窄旧缺口，历史日期记录不改写。
- `docs/cross_engine/cryengine_parity_status.md`：新增交付行；开放行明确仅剩 `break_aoi_compute` 输出组装、BRWD/aspect 编码及其它独立工作。
- `docs/Implementation_Status.md`：追加真实 RED/GREEN、回归、提交与远端证据，不预写结果。
- `docs/superpowers/plans/2026-12-23-production-entity-scope.md`：书面复核通过后编写实施计划。
