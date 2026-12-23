# 远端关卡用户经 Area/Flow 获得物品设计

日期：2026-12-23
状态：实现已完成；最终交付门禁与远端结果以 Implementation_Status 为准

## 1. 目标与边界

本切片让 `core_app --level-users` 的远端用户通过现有 **trigger Area enter → Flow 事件 1001 → DELAY → Entity:AddItem** 链，在服务端获得自己背包中的物品 1。

只关闭内置关卡的“远端 Area → Flow → 远端背包”缺口。完整物品实体的 `PickUp`、武器/附件选择、拾取物移除与 respawn、拾取音效和 RMI 表现、客户端背包预测/渲染/存档，以及通用 trigger Flow 映射不在本切片内。长期完整 CryENGINE parity 继续 active。

网络继续使用 `~/opensource/snowflake` 的固定提交 `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`。不修改 Snowflake 源码，不增加 BRPI/BRWD/BRCE 字段、消息 ID 或客户端伤害/背包裁决入口。

## 2. 已核实依据

- 本地烘焙图是事件 `1001` → 30 tick `DELAY` → `ENTITY_ADD_ITEM`，节点固定目标为本地 User：`engine/apps/core_app/core_app_asset_bake.c:400-431`。
- `break_flow_runtime_post` 已把事件实体放入上下文，队列和 delay-resume 都保留该实体：`engine/src/kernel/break_flow_runtime.c:137-155,670-687`。
- AddItem 当前只使用节点固定实体：`engine/src/kernel/break_flow_runtime.c:508-527`。直接复用普通 post 无法给远端 Actor 加物品。
- Flow 执行或提交失败会恢复本 tick 前的队列，旧实体产生的 `STALE` 因此会重试并可能阻塞队列：`engine/src/kernel/break_flow_runtime.c:719-820`。远端 Actor 离开时必须取消其未执行事件。
- 远端 Actor 已按 slot/session 创建、销毁和换代：`engine/apps/core_app/core_app_simulation.c:223-257`；Area 回调已能识别对应 slot：`engine/apps/core_app/core_app.c:1191-1226`。
- CryENGINE v3.1.2 的 `CItem::PickUp` 从 `pickerId` 找 Actor，并调用该 Actor 背包的 `AddItem`：`Game/GameDll/Item.cpp:1403-1407,1444-1451,1548-1555`。本切片只对应这一背包归属语义，不声称实现整个函数。
- Cry FlowGraph 支持运行时改变节点实体：`CryEngine/CryAction/FlowSystem/FlowGraph.cpp:611-621`。Break 本切片采用显式事件目标覆盖，不改变普通图的固定目标默认值。

## 3. 方案比较与选择

### 方案 A：共享 runtime，显式目标覆盖与按实体取消（采用）

沿用一张图和一个 Flow runtime。新增 targeted post，让 AddItem 显式选择事件实体；新增按 Entity generation 取消待执行事件的 API。优点是保留图的延迟、预算、动作事务和既有本地默认行为，内存与生命周期改动最小，并支持多个远端用户的独立延迟事件。

### 方案 B：每个远端用户独立 runtime

取消事件可直接销毁对应 runtime，但需要为每个 slot 管理图/目标绑定、runtime 创建销毁、预算和 trace 生命周期。它增加重复状态，而共享队列本身已能保存不同事件实体，因此不采用。

### 方案 C：远端 Area 直接用 C 延迟加物品

虽然代码路径短，但会复制事件键、30 tick 和 AddItem 规则，修改图后本地与远端会分叉，也不复用 Flow 的事务/预算语义，因此不采用。

## 4. Flow runtime 合同

### 4.1 targeted post

新增：

```c
BreakFlowError break_flow_runtime_post_targeted(
    BreakFlowRuntime *runtime, u32 event_key, Entity entity, f32 value);
BreakFlowError break_flow_runtime_discard_entity(
    BreakFlowRuntime *runtime, Entity entity, u32 *out_discarded);
```

`break_flow_runtime_post_targeted` 与普通 `break_flow_runtime_post` 使用相同的事件查找、owner、graph revision、有限数值、队列容量和 sequence 规则，另有以下约束：

- targeted 的 `entity` 必须是有效非零 Entity；非法目标返回 `BREAK_FLOW_INVALID`，队列和 sequence 不变。
- 队列上下文增加“目标覆盖”标志。该标志必须随事件、delay-resume 和其它后续执行一起保留。
- 本切片只有 `ENTITY_ADD_ITEM` 读取该标志：标志为真时使用上下文 Entity，否则继续使用节点 `desc.entity`。
- `ENTITY_SET_POSITION`、相机、震屏和普通 `post`/`post_vector` 的现有行为不变；本切片不顺带扩展其它节点的目标语义。
- 普通 post 即使传入与节点不同的 Entity，AddItem 仍写节点目标。只有 targeted post 改变这一归属。

实现可用共享的 scalar-post 内部助手去除重复，但不得改变两个既有 post 入口的可观察行为。

### 4.2 按实体取消

`break_flow_runtime_discard_entity` 按 `(index, generation)` 精确匹配队列上下文 Entity，稳定保留其它事件的相对调度关系：

- 删除该实体的全部待执行项，包括已经过 delay 但尚未提交的项；返回 `OK` 并写出精确删除数，0 也是成功。
- 匹配不区分目标覆盖标志。调用者显式取消某 Entity 时，普通事件也不能遗留为旧 generation 的重试项。
- 不改变 `now_tick`、`next_sequence`、graph revision、其它事件、输入值或相机/震屏状态。
- 只检查 owner 和参数；即使 graph revision 已变化，也必须允许清理。非法 Entity 或空 `out_discarded` 返回 `INVALID`；失败时队列不变。
- 该 API 与现有公开调用一样只允许 runtime owner 线程调用，不提供并发取消。

## 5. core_app 接线与时序

### 5.1 Area 到 Flow

`CoreAppPendingLevelUserArea` 增加事件 Entity 快照，不能只靠稍后重新查询 slot 来推断目标。`app_trace_level_user_areas` 保留现有 Area trace，并对满足以下全部条件的事件调用 targeted post：

- 事件对应仍匹配的远端 Actor；
- `area_id == trigger_area`；
- `kind == BREAK_KERNEL_AREA_ENTER`；
- 当前没有 `NO_TRIGGERS`。

sight enter、trigger leave、被电影禁用的 trigger 不产生物品事件。`NO_TRIGGERS` 只抑制 Flow/物品效果，既有 Area 诊断 trace 保留。

远端 Flow post 写独立的 `event=level_user_flow` trace，包含 success/failure、slot、事件键和状态；不得伪造成本地 `event=flow kind=post key=1001`，也不得触发本地 haptic、chaser 音效或本地 `target_in_sight`。

### 5.2 Actor 同步与旧事件取消

新增 core_app 内部同步包装，复用 `core_app_level_user_actors_sync`，替换现有两个生产调用点：

1. 保存同步前的 slot/Entity/session。
2. 成功同步 Actor 后，对已移除或被新 session 替换的旧 Entity 调用 `break_flow_runtime_discard_entity`。
3. 旧 slot 的物品观察状态失效；新 Actor 从物品数 0 开始观察，不继承旧 session 的数量或延迟事件。
4. 删除数大于 0 时写 `event=level_user_flow kind=discarded` trace。同步失败时不先丢弃事件；同步成功后的取消失败作为 runtime 错误返回，不能静默继续。

关卡销毁继续沿用现有顺序：清理远端 Actor 后销毁整个 Flow runtime，销毁前不再执行 Flow tick，因此无需逐槽清空。

### 5.3 物品观察与本地隔离

每个远端 slot 保存“当前观察到的物品 1 数量”和有效标志。共享 `break_flow_runtime_tick` 之后、远端 intent/session 变更之前，查询当前有效远端 Actor 的背包：

- 数量变化时写 `event=level_user_item`，包含 tick、level generation、slot、Entity、item id 和新数量。
- 新 Actor 初始数量 0 不写获得事件；离开后的旧 Actor 不再查询。
- 本地 `event=item`、本地拾取音效、`user_items` 和 checkpoint 格式不变。
- 远端物品 trace 是服务端诊断，不是新的网络复制协议。

现有顺序是共享 Flow tick 先于远端 intent/session 变更。因此，若事件在某 tick 到期且旧 session 同 tick 离开，事件可先提交给旧 Actor，再由同步销毁旧 Actor；它绝不能应用给新 session。若离开发生在到期之前，取消必须阻止物品提交和 `STALE` 重试。

## 6. 错误处理与诊断

- targeted post 失败只记录远端 `post_failed`，不冒充成功，不写入本地 Flow post trace。
- 背包查询、Actor 同步或取消失败按现有 `BreakRuntimeError` 路径返回，不能部分更新观察计数后假装成功。
- Flow 的既有预算、队列容量和事务回滚保持；本切片不通过提高容量掩盖取消缺失。
- 现有 `test_core_app_level_users_area` 的八条 Area 事件与“远端 enter 不造成本地 Flow/音效/haptic”断言必须继续通过。

## 7. TDD 与验收

### 7.1 Flow 直接测试（先 RED）

在 `test_break_flow_runtime.c` 增加合同，先因 API 缺失编译/链接 RED，再最小实现到 GREEN：

1. targeted post 经 delay 后给事件 Entity 加物品，节点固定 Actor 数量不变；普通 post 仍只写节点 Actor。
2. 两个不同 Entity 的 targeted 延迟事件各自结算，数量与顺序正确。
3. 取消 A 的全部待执行项后，B 仍按原 sequence/delay 结算；重复取消 A 返回 0，时钟和 sequence 不回退。
4. 非法目标、空输出指针、错误 owner、未知 event key、队列容量和 graph revision 错误保持明确结果且无不完整写入。
5. delay-resume 丢失目标覆盖标志、普通 post 也覆盖目标、取消只删一项或误删其它 Entity 等变异必须判红。

### 7.2 确定性 core_app replay（先 RED）

新增 `test_core_app_level_users_item`，用记录回放驱动真实 `core_app` 生产路径，未接线时以缺少 `level_user_item` 取得行为 RED：

- 至少两个 slot 分别进入 trigger，按本地同一图的 30 tick 合同精确断言入库 tick和数量；不依赖网络等待时间。
- 本地 User 物品数保持 0，无本地 Flow post、本地拾取音效或 haptic。
- 一个 slot 在延迟到期前离开或换 session，旧 Entity 不得获得物品，新 session 不得继承；取消后其它 slot 到期事件仍执行。
- `NO_TRIGGERS` 场景没有远端物品效果；原 Area 测试继续通过。

### 7.3 真实 Snowflake 回路（先 RED）

新增 `test_core_app_network_remote_level_user_item`，复用现有生产 server/client 驱动和固定 Snowflake pin，让真实 `--connect --level-users` 客户端进入 trigger：

- 服务端最终出现对应 slot 的 `level_user_item count=1`，本地 `event=item` 不出现。
- 客户端只发送既有移动输入，协议错误为 0；测试不新增任何客户端物品请求或数量字段。
- 网络测试断言最终权威结果，不断言不可控的精确网络 tick；精确时序由 replay 覆盖。

### 7.4 回归与交付门禁

- focused Flow/runtime/Area/物品测试及真实 Snowflake 新合同通过。
- Clang ASan+UBSan 下 focused 测试无 sanitizer/leak 诊断。
- 完整构建包含所有已注册的 `EXCLUDE_FROM_ALL` fuzz 目标；未过滤 CTest 无失败，既有条件 SKIP 单独列出。
- 状态台账、Git 半边、core_app 兼容/命名、源码编码合同及 `git diff --check` 通过。
- 提交并普通 fast-forward 推送后记录远端 run id 和实际结论。macOS/iOS、远端 Snowflake lane、真实 GPU、跨机等未运行项不得写成已验收。

## 8. 文档与状态更新

实现时同步更新：

- `docs/design/flow_graph.md`：targeted post、目标覆盖范围和按实体取消合同。
- `docs/design/core_app_integration.md`、`docs/design/items_weapons.md`：远端 Area/Flow/背包行为、时序和剩余边界。
- `docs/cross_engine/missing_capabilities.md`：同位收窄旧缺口，历史日期记录不改写。
- `docs/cross_engine/cryengine_parity_status.md`：新增交付行；开放行收窄为完整物品实体、表现与通用映射等剩余工作。
- `docs/Implementation_Status.md`：追加真实 RED/GREEN、回归、提交和远端证据，不预写结果。
- `docs/superpowers/plans/2026-12-23-remote-user-area-item-flow.md`：书面设计复核通过后编写实施计划。
