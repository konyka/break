# core_app 每连接预测体进入权威 World（设计）

状态：已实现（2026-11-29）。先设计后实现，实现采用 TDD。

实现记录（2026-11-29）：
- 测试：`test_core_app_net_transport` 的 `world_prediction_slots_exist_only_in_combined_mode`、`world_prediction_slots_mirror_each_connection_state`、`world_prediction_slot_resets_on_close_and_keeps_its_handle`、`world_prediction_tick_publishes_inputs_applied_before_it`（不调用 sync seam，只靠 tick 发布的 full 读出槽值，固定写入顺序）、`world_prediction_rejected_pending_open_publishes_a_cleared_slot`（drain 中被拒绝的待定 open，同一 tick 发布的 full 中该槽为 0/0/0）、`world_prediction_unauthenticated_slot_syncs_as_empty`（未认证的槽同步为 0/0/0、flag 0，认证后为物体状态、flag 1）；真实 TLS loopback `test_core_app_network_world_prediction`。
- 实测大小：真实场景中第一个 full 为 16 个分片、986 B 有效载荷，低于 64 片 × 64 B 的上限；客户端在 1 个 delta 后读到自己的槽为位置 9、速度 3、flag 1，与本地 `core_app_prediction_step` 推算一致。
- 与 3.3 的差异：除每 tick 的同步外，`net_prediction_close` 在槽实体存在时也立即把该槽写为 0/0/0，因为 pump 之后的 drain 仍可能关闭一个槽。
- 终审修订（2026-11-29）：bit0 只在预测已打开且连接已认证（transport 的每槽 `authenticated[]`）时置位，已打开但未认证的槽写 0/0/0；测试 `world_prediction_unauthenticated_slot_syncs_as_empty`。
- 第 4 节其余条目按原文实现；第 6 节的交付边界不变。

## 1. 背景

`core_app --prediction` 在服务端为每个连接维护一个预测体（`core_app_net_transport.c` 的 `prediction_bodies[slot]`，8 字节：位置 i32、速度 i32），只经 `break_prediction_session` 的 0x400d 快照回给该连接自己。`--world-replication` 发布的权威 World（`world_authoritative`）只有 2 个固定物体，每 tick 由 `net_world_update` 用 simulation 输出重写。结果是：一个连接看不到其他连接的权威状态。

`docs/cross_engine/missing_capabilities.md` 把「多用户 simulation」列为未交付。完整的多用户 simulation（关卡中每个连接一个由其输入驱动的用户实体、物理角色）是较大的设计改变。本设计交付其中有界的第一块：服务端权威推进的每连接状态进入权威 World，经现有 world 快照与 delta 发给所有连接。

## 2. 目标与非目标

目标：

1. 同时启用 `--prediction` 与 `--world-replication` 时，权威 World 额外包含 `CORE_APP_NET_MAX_CONNECTIONS`（8）个预测槽实体，与连接槽一一对应。
2. 每个 tick 在输入处理（`net_pump`）之后、发布之前，把每个槽的预测体写入对应实体；空闲槽写为未占用且数值为 0。
3. 客户端从 world 流重建的 World 中能读到每个已占用槽的权威位置与速度。
4. 只启用其中一个选项时，行为、schema 与线上字节和改动前完全相同。

非目标：

- 关卡用户实体、物理角色、按连接输入驱动 `CoreAppSimulation`（仍是单用户）。
- AOI 裁剪、`net_entity_map` 绑定、客户端回滚改用 World 校正（0x400d 快照仍是预测校正来源）。
- 槽实体与持久用户身份的绑定；槽号只表示连接槽。

## 3. 设计

### 3.1 固定槽实体

槽实体在 `net_world_create` 中一次性创建，位于 2 个固定物体之后，按槽号顺序创建，生命周期与权威 World 相同，运行中不创建、不销毁。连接开闭只改组件值。

理由：运行中创建/销毁会复用实体编号；客户端经 full 重建后，其分配器空闲栈顺序可能与服务端不同，下一次 delta 的 CREATE 记录会因编号不一致而失败并回退到 full（`world_delta_wire.c` 的编号校验）。固定槽完全避开这一路径，delta 只含组件变化。

### 3.2 组件

只在两个选项同时启用时追加注册，现有组件 1..6 不变：

| id | 名称 | 类型 | 含义 |
|----|------|------|------|
| 7 | `prediction_position` | i32 | 预测体位置（状态字节 0..3，小端） |
| 8 | `prediction_velocity` | i32 | 预测体速度（状态字节 4..7，小端） |
| 9 | `prediction_slot_flags` | u32 | bit0 = 该槽的预测连接已打开且已认证；其余位为 0 |

2 个固定物体不带组件 7..9；槽实体只带组件 7..9。新组件改变 schema hash，因此只影响组合模式，单选项模式的 epoch 与 schema 不变。

### 3.3 写入时机

`net_tick` 的现有顺序是 `net_world_update` → `net_pump`（预测输入在其中应用）→ 发布。新增 `net_world_update_prediction` 放在 `net_pump` 之后、world 发布之前，使发布的快照包含本 tick 已应用的输入。`prediction_open[slot]` 为假、或该槽连接尚未认证时写 0/0/0（2026-11-29 终审修订：预测在 TLS 连接打开、AUTH 之前就已打开，未认证连接不能发送输入，其物体也不会前进；只对已认证连接置 bit0，已认证的对端就看不到认证前的连接）。

### 3.4 换关

`net_world_advance_level` 只重置流，不重建 World。槽实体保留，下一包按现有规则对所有连接发 full。

### 3.5 大小

每个槽实体 3 个 4 字节组件，8 个槽约 8 × (17 + 3 × 21) ≈ 640 B，加上 2 个固定物体约 300 B，低于 core_app 单包上限（64 分片 × 64 B ≈ 4 KB）。实现时以测试实测 full 包分片数，超限即失败。

## 4. 测试

- `test_core_app_net_transport`（testing seam，可开多个槽）：组合模式下权威 World 有 2 + 8 个实体；两个槽分别应用不同输入后，对应槽实体的组件 7/8 等于 `core_app_prediction_step` 推算值、组件 9 为 1，其余槽为 0；关闭一个槽后它回到 0/0/0 且实体编号与 generation 不变；单选项模式实体数仍为 2、未注册组件 7..9。
- 真实 TLS loopback（`test_core_app_net_client` 新场景 + `test_core_app_network.cmake` 新模式 `world_prediction`，CTest `test_core_app_network_world_prediction`）：客户端同时走 world 与 prediction，发送一组输入，等待服务端确认最后一个输入；从重建的 World 中读到恰好一个占用槽，其位置/速度等于客户端用 `core_app_prediction_step` 本地推算的结果；至少收到一个 delta（不只是 full）。
- 既有 `world`、`world_reliable`、`prediction` 模式不改断言，作为单选项不回归的证据。

## 5. 假设（未经用户逐项确认，按「继续所有的开发项」的指令自行决定）

1. 槽号与连接槽一一对应，槽实体按槽号顺序位于固定物体之后。
2. 预测状态保持整数（i32），不转换为组件 3..5 的 f32 坐标。
3. 只有两个选项同时启用时才改变 World；不新增 CLI 选项。
4. 0x400d 预测快照通道不变，World 中的槽状态是给其他连接观察用的权威副本。

## 6. 交付边界

完成后：每个连接的服务端权威状态对所有连接可见。仍不包括：关卡多用户 simulation、物理角色、AOI 裁剪、按持久身份的实体绑定、跨分区权威迁移。
