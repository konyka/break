# core_app 预测槽匿名模式（设计）

状态：已实现（2026-11-30）。先设计后实现，实现采用 TDD。

## 1. 背景

`--world-replication --prediction` 下，每个预测槽实体的组件 10 携带该连接 AUTH v2 的 `key_id`（u64），并对所有连接发布。`docs/cross_engine/missing_capabilities.md` 把「匿名模式（不向其他连接公开 `key_id` 的选项）」列为未交付。

## 2. 目标与非目标

目标：

1. 新增 `--prediction-anonymous`：只在同时启用 `--world-replication` 与 `--prediction` 时允许。
2. 开启后，预测槽实体**不注册、不携带**组件 10：任何连接都不会从 World 中读到任何设备的 `key_id`。组件 7..12（以及 `--level-users` 的 13..16）行为不变。
3. 未开启时行为、schema 哈希与现有测试完全一致。

非目标：

- 不做「只对自己的槽可见 `key_id`」的按连接组件屏蔽。那需要视图层的组件级重写；本选项是全局不公开，简单且满足匿名目的。客户端自己的 `key_id` 本来就由自己持有，不需要从 World 读回。
- 不改变认证、keyring、`session_ids` 的使用：匿名只影响发布内容，不影响身份验证。

## 3. 设计

- `CoreAppNetTransportConfig.prediction_anonymous`；CLI `--prediction-anonymous` 需要 `--world-replication` 与 `--prediction`。
- `net_world_create_prediction_slots`：匿名时跳过组件 10 的注册与 `world_add_component`（用与 `--level-users` 相同的按选项裁剪 schema 的方式）。
- `net_world_write_prediction_slot`：匿名时跳过组件 10 的写入（组件不存在，写入会失败）。
- schema 哈希在匿名模式下与默认不同（少了组件 10），测试客户端据此也不注册组件 10。

## 4. 测试

- 进程内：匿名时组件 10 不存在、组件 7..12 正常、未占用槽行为不变、schema 哈希与默认不同；未开启时组件 10 存在且为设备 `key_id`。
- CLI：前提校验、help。
- 真实 TLS（`MODE=world_prediction_anonymous`）：复用 world_prediction 场景，客户端不注册组件 10，断言组件 10 缺失、其余状态与本地推进一致；服务端 trace 的 level/prediction 行为不变。

## 5. 假设

1. 匿名是全局不公开 `key_id`，而不是按连接选择性公开（见非目标）。
2. 需要匿名的部署仍然使用 keyring 认证；匿名只减少向其他连接泄露的信息。
