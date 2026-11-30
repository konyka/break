# 可靠日志发布路径的按连接裁剪（设计）

状态：设计，待实现。先设计后实现，实现采用 TDD。

状态更新（2026-11-30）：已实现。session 层 `16634634`、`df6157ba`；Runtime adapter `fd022509`、`8dd053a6`；core_app 与真实 TLS 场景见提交「core_app: cull prediction slots on the reliable World path and verify it over TLS」。实际测试：
- `test_world_session_recovery`：`world_session_publish_from_log_*` 旁的裁剪用例（逐 epoch 视图、离开再进入、LAGGED 后的 full、`keep == NULL` 与改动前路径逐字节相同、OVERLOAD 续发沿用原视图）。
- `test_runtime_world_session`：`publish_log_keep_*` 各例与更新后的 `publish_log_config_is_exclusive_with_publication_and_unsupported_gates`。
- `test_core_app_net_transport`：`world_prediction_interest_accepts_the_reliable_publish`（取代 `world_prediction_interest_refuses_the_reliable_publish`）与 `world_prediction_interest_reliable_culls_every_epoch_per_connection`。
- 真实 TLS：`test_core_app_network_world_reliable_prediction_interest`（MODE=world_reliable_prediction_interest）。
- 命令行合同：`test_core_app_target_contract` 的 `interest_radius_with_world_reliable_reaches_runtime`。

与第 4 节的差异：真实 TLS 场景中 A 必须逐包立即 ACK、待连接关闭后再按序重建（同 `world_reliable_prediction`），否则读者被日志驱逐；B 从不读取自己的 World 包，场景要求 B 的读者恰好被驱逐一次（`3e65d831` 起，`reliable_evictions=1`）。

## 1. 背景

按连接裁剪（AOI）只在 publication 发布路径上可用：`BreakRuntimeWorldSessionConfig.log`（可靠的逐 epoch 发布）与 `publish_keep` 同时设置时，`break_runtime_world_session_create` 返回 NULL（`runtime_world_session.c` 约 676 行）。core_app 因此拒绝 `--prediction-interest-radius` 与 `--world-reliable` 同用，可靠路径上的每个连接都会收到全部槽实体，包括范围外设备的位置与 `key_id`。

可靠路径在 session 层经 `break_world_session_publish_from_log` 发送，它对每个 epoch 调用 `break_world_session_publish_snapshot`。非可靠路径已有按连接裁剪的同类调用 `break_world_session_publish_snapshot_filtered_id`。2026-11-30 起 delta CREATE 按 wire 上的编号创建实体，实体离开再进入裁剪视图时以 delta 应用，因此逐 epoch 的裁剪视图链同样成立。

## 2. 目标与非目标

目标：

1. session 层新增 `break_world_session_publish_from_log_filtered`，与 `break_world_session_publish_from_log` 语义相同，只是每个 epoch 先按 `keep`/`keep_user` 裁剪再发送；`keep == NULL` 时与原函数完全一致。原函数改为调用新函数并传 NULL。
2. Runtime adapter 允许 `log` 与 `publish_keep`（及 `publish_keep_user_for`、`publish_keep_ctx`）同用，日志路径对每个连接、每个 epoch 用其裁剪谓词发送。`publish_waits_for_ack` 与 `publication` 与 `log` 仍互斥。
3. core_app 允许 `--prediction-interest-radius` 与 `--world-reliable` 同用：可靠路径也按半径裁剪预测槽。

非目标：

- 不改日志的读者、驱逐、LAGGED 处理与 `publish_log_max_unacked` 门控。
- 不改 publication 路径。
- 不引入多维空间索引。

## 3. 设计

### 3.1 session 层

```c
/* As break_world_session_publish_from_log, but each epoch is culled by keep
 * (with keep_user) before it is sent; keep == NULL sends the full epoch. A
 * resumed attempt keeps the view it was built with. */
BreakWorldSessionLogResult break_world_session_publish_from_log_filtered(
    BreakWorldSession *session, BreakConnectionKey connection, BreakWorldSnapshotLog *log,
    BreakWorldSnapshotReaderId reader, u64 level_generation,
    BreakWorldSnapshotEntityFilter keep, void *keep_user, u64 *out_epoch);
```

内部把读到的 epoch 交给 `break_world_session_publish_snapshot_filtered_id`（`keep` 为 NULL 时其行为与 `break_world_session_publish_snapshot` 相同，原函数已这样实现）。epoch 消费规则不变：只有 attempt 建立后才 `advance`；裁剪失败（返回 INVALID）时同一 epoch 下次再试。

### 3.2 Runtime adapter

日志路径 drain 中，若设置了 `publish_keep`，先用 `publish_keep_user_for(ctx, key)`（或 `publish_keep_ctx`）取得该连接的 `keep_user`，再调用新函数。配置校验去掉「`log` 与 `publish_keep` 互斥」，保留「`publish_keep_user_for` 需要 `publish_keep`」与其余互斥规则。

### 3.3 core_app

`core_app_net_transport_create` 与命令行不再拒绝半径加可靠发布；`net_world_adapter_register` 在可靠分支也设置三个裁剪字段（与非可靠分支相同的谓词与钩子）。legacy 发布下仍拒绝半径。

## 4. 测试

- `test_world_session_recovery`：可靠日志 + 裁剪谓词，逐 epoch 发送时每个包都是该连接的裁剪视图；实体离开、再进入跨 epoch 以 delta 应用，接收方 NEED_FULL 为 0 且 World 与视图一致；`keep == NULL` 与原函数逐字节相同；LAGGED 后的 full 也是裁剪视图。
- `test_runtime_world_session`：`log` + `publish_keep` 配置被接受；两个连接得到各自的裁剪视图；`publish_keep_user_for` 无 `publish_keep` 仍被拒绝；`log` 与 `publication`/`publish_waits_for_ack` 仍互斥。
- `test_core_app_net_transport`：可靠路径加半径时三个设备的视图与非可靠路径相同，逐 epoch 无跳号、无 NEED_FULL。
- 真实 TLS：在 `test_core_app_network_world_prediction_interest` 之外新增可靠模式（`--world-reliable`），断言同样的离开再进入与逐 tick 连续。
- 命令行合同改为接受该组合；原「半径与可靠发布同用」的报错断言删除并改为接受断言。

## 5. 假设（未经用户逐项确认，按「继续所有的开发项」的指令自行决定）

1. 恢复中的 attempt 继续使用它建立时的视图，不按新谓词重建。
2. 半径与可靠发布同用改为允许，这撤销 2026-11-30 加固中的「拒绝」规则；该规则当时只是因为日志路径不能裁剪。

## 6. 交付边界

完成后：可靠日志路径与 publication 路径都支持按连接裁剪。仍不包括：多维空间索引、关卡多用户 simulation、物理角色。
