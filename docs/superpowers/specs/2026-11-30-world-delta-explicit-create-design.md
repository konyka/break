# World delta 按 wire 上的编号创建实体（设计）

状态：已实现（2026-11-30）。先设计后实现，实现采用 TDD。原语与测试见 `test_ecs`；delta 路径的回归为 `test_ecs_replication` 的 `filtered_view_entity_leaves_and_reenters_as_deltas`、`filtered_view_first_enter_at_full_gap_index_applies_as_delta`、`filtered_view_two_entities_reenter_in_one_delta`、`snapshot_delta_rejects_create_of_index_live_after_destroys_before_mutation`、`snapshot_delta_rejects_duplicate_create_before_mutation`、`snapshot_delta_rejects_out_of_range_create_before_mutation`，`test_world_delta_wire` 的 `world_delta_wire_filtered_view_leave_and_reenter_rebuilds_as_deltas`、`world_delta_wire_rejects_create_of_index_live_after_destroys`、`world_delta_wire_rejects_duplicate_create_in_one_packet`，以及 `test_world_session_recovery` 的 `world_session_publish_filtered_entity_reenters_scope_without_need_full`。修正轮（2026-11-30）补充 `snapshot_delta_rejects_duplicate_destroy_before_mutation`、`snapshot_delta_rejects_create_of_handle_destroyed_in_same_packet_before_mutation`、`filtered_view_first_enter_beyond_client_entity_count_applies_as_delta`、`world_delta_wire_rejects_create_of_live_or_generation_zero_index`（原 `world_delta_wire_rejects_create_of_index_live_after_destroys`，加入 generation 0 的情形）、`world_delta_wire_rejects_create_of_handle_destroyed_in_same_packet`，以及 nm 合同 `test_replication_hook_symbol_contract`。

## 1. 背景与缺陷

`break_world_delta_apply`（`engine/src/ecs/world_delta.c`）与 `break_world_delta_wire_rebuild`（`world_delta_wire.c`）处理 `BREAK_DELTA_ENTITY_CREATE` 时，都调用接收方 World 的 `world_create_entity`，再要求结果的 index 与 generation 等于 delta 记录中的值，否则整包失败。`world_create_entity` 从接收方自己的空闲栈（LIFO）取编号并把 generation 加一，或在末尾追加 generation 1 的新编号。

接收方的分配器只有在它与服务端经历了完全相同的创建/销毁历史时才会给出相同编号。按连接裁剪（AOI）的视图打破了这个前提：服务端实体一直存在，只是对某个连接时而可见、时而不可见。实测（2026-11-30，`build-aoi-net` 临时探针）：

| tick | 实体 b | 视图实体数 | `break_world_delta_apply` |
|------|--------|------------|---------------------------|
| 1 | 在范围内 | 2 | OK |
| 2 | 离开范围 | 1 | OK（DESTROY {i,1}，客户端 generation 变 2，i 入空闲栈） |
| 3 | 回到范围 | 2 | **APPLY_FAILED**：服务端仍发 CREATE {i,1}，客户端只能给出 {i,3} |

此外 full 重建会为跳过的编号创建占位实体再销毁，这些编号以 generation 2 留在客户端空闲栈中；之后某个落在空洞编号上的实体首次进入范围也会失败。每次失败都触发 NEED_FULL（限频 30 tick 一次）和一次 full。

`docs/design/ecs_snapshot_replication_aoi.md` 2026-11-29 补充已把它记为调用方需要处理的约束，core_app 预测槽因此改用固定实体。真正按连接裁剪的宿主无法绕开它，所以这是 AOI 链路上的真实缺口。

## 2. 目标与非目标

目标：

1. delta 中的 `ENTITY_CREATE` 在接收方 World 上创建**恰好**为记录所给 index 与 generation 的实体，不依赖接收方分配器的历史。
2. 离开范围后再次进入、在 full 的空洞编号上首次进入、同一 tick 内多个实体进入，都能作为 delta 成功应用，并通过既有的目标快照 hash 校验。
3. 现有行为不变：非法记录（index 0、generation 0、编号已被存活实体占用、超出 `ECS_MAX_ENTITIES`）仍然整包失败且不修改 World；成功路径仍在 staging World 上完成后原子替换。
4. wire 格式与快照 hash 不变。

非目标：

- 不在 core_app 中启用 AOI（预测槽仍是固定实体）；那是后续切片。
- 不改 full 重建的现有算法（它已能还原编号）。

## 3. 设计

### 3.1 ECS 原语

在 `ecs_internal.h`（仅复制/会话内部使用，不进公开 `ecs.h`）新增：

```c
/* Creates the entity with exactly this index and generation. The index must
 * be free (not live) and below ECS_MAX_ENTITIES; generation must be nonzero.
 * Indices between the current entity_count and index become free slots.
 * Returns ENTITY_NULL and leaves the World unchanged on any violation or
 * allocation failure. */
Entity world_create_entity_at(World *world, Entity wanted);
```

语义：

- `wanted.index == 0`、`wanted.generation == 0`、`wanted.index >= ECS_MAX_ENTITIES`，或该编号当前存活，返回 `ENTITY_NULL`，World 不变。
- 编号小于 `entity_count` 且空闲：把它从空闲栈中移除（保持其余空闲项相对顺序），把该槽 generation 设为 `wanted.generation`，按 `world_create_entity` 的方式放入空 archetype。
- 编号不小于 `entity_count`：把 `entity_count .. index-1` 之间的编号作为空闲槽加入空闲栈，每个槽写 `entities[i].index = i`、generation 保持 0（`world_create_entity` 从空闲栈取出时会把 generation 加一，得到 1，与追加新编号时的结果一致），再按上一条创建 `index`，`entity_count` 变为 `index + 1`。
- 分配失败时按 `create_entity_rollback` 的思路恢复空闲栈、`entity_count` 与位图，返回 `ENTITY_NULL`。

### 3.2 delta 应用

`world_delta.c` 的 `apply_records`：删除对接收方分配器的预测（`predicted_generations`、`predicted_free_stack` 两个临时数组及其分配），改为预检每条 CREATE：在应用了本包所有 DESTROY 之后，该编号不得存活；同一包内不得有两条 CREATE 指向同一编号。随后按原顺序先 DESTROY、再用 `world_create_entity_at` 执行 CREATE。最终的 `world_matches_snapshot(world, delta->target)` 校验保持不变，它保证结果与目标快照逐实体一致。

`world_delta_wire.c` 的 `create_entities` 在 delta 分支同样改用 `world_create_entity_at`；full 分支保持 `create_full_entity` 不变。

所有修改都发生在 staging World 上，失败时 staging 被丢弃，目标 World 不变，这一保证由现有结构提供。

## 4. 测试

- `test_ecs`：`world_create_entity_at` 在空闲编号、超出末尾（含中间空洞）、已存活编号、index 0、generation 0、超上限各情况下的结果；成功后普通 `world_create_entity` 仍能正确分配（不重复、不越界）；分配失败注入（若 ECS 已有测试钩子）时 World 不变。
- `test_ecs_replication`：服务端实体离开再进入过滤视图，三个 tick 的 delta 都 OK，客户端快照 hash 与视图一致（即 §1 表格的回归）；full 之后在空洞编号上首次进入；同一 delta 中两个实体进入。
- `test_world_delta_wire`：同样的离开再进入序列经 BRWD 编码、`break_world_delta_wire_rebuild` 重建成功，目标 hash 一致；非法 CREATE（编号已存活、generation 0）仍为 `APPLY_FAILED` 且 World 不变。
- `test_world_session_recovery`：经真实 world session 的过滤发布，实体离开再进入范围不产生 NEED_FULL（计数为 0），远端 World 与视图一致。
- 既有全部 delta/wire/session 测试不改断言。

## 5. 假设（未经用户逐项确认，按「继续所有的开发项」的指令自行决定）

1. 新原语只放在 `ecs_internal.h`，不扩大公开 ECS API。
2. 去掉分配器预测不会降低安全性：预测原本只是让「接收方分配器碰巧一致」成为前提；新的预检（编号空闲、不重复、上限）加上原有的最终目标快照校验，覆盖了原先能拒绝的非法输入。

   更正（2026-11-30）：上一句最初不成立。分配器预测还隐式拒绝了两类输入，新预检起初没有覆盖：同一包内两次 DESTROY 同一编号（第二次的 generation 与预测不符），以及 DESTROY 后又以完全相同的 index 与 generation CREATE 同一句柄。两者现在都由预检显式拒绝（wire delta 路径对后者同样拒绝），并有 `snapshot_delta_rejects_duplicate_destroy_before_mutation`、`snapshot_delta_rejects_create_of_handle_destroyed_in_same_packet_before_mutation`、`world_delta_wire_rejects_create_of_handle_destroyed_in_same_packet` 覆盖。generation 有意不要求单调递增：实体再进入时服务端发来的是它的原始 generation（例如 {i,1}），低于客户端死槽在 DESTROY 后的 generation，单调性规则会拒绝本设计要修复的情形。任意 generation 的正确性由最终目标快照校验（`world_matches_snapshot` 要求每个目标实体的 index 与 generation 精确存活）与 wire 路径的目标 hash（覆盖每个实体的 index 与 generation）约束。
3. 中间空洞编号以 generation 0 入空闲栈，与 `world_create_entity` 在末尾追加时 generation 从 1 开始一致。

## 6. 交付边界

完成后：按连接裁剪的视图中，实体进入、离开、再进入都能以 delta 应用，不再强制 full。仍不包括：core_app 启用 AOI、跨 World 稳定身份目录。
