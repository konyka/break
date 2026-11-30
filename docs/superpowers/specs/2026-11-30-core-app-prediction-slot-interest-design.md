# core_app 预测槽按连接可见范围裁剪（设计）

状态：已实现（2026-11-30，`491ffa02`、`01737156` 与其后的 TLS 场景提交），实际测试见 §7。先设计后实现，实现采用 TDD。

状态更新（2026-11-30）：§2 目标 1「不启用 `--world-reliable` 时允许」、非目标「不支持 `--world-reliable`」与 §4 测试中 CLI「同时启用 `--world-reliable` … 时报错」三处已被取代：可靠日志路径现在也按连接裁剪，半径可与 `--world-reliable` 同用，legacy 下仍拒绝。见 `docs/superpowers/specs/2026-11-30-reliable-log-filtering-design.md`（提交 `243f72f0`）。原文保留。

## 1. 背景

`core_app --world-replication --prediction` 中，权威 World 有 2 个固定物体和 8 个预测槽实体（组件 7 位置 i32、8 速度 i32、9 标志 bit0 = 已打开且已认证、10 设备 `key_id`）。目前每个连接都收到全部 8 个槽。2026-11-26 的结论（`docs/design/runtime_world_aoi_integration.md`「core_app 接线的实际结论」）认为 core_app 没有可用于裁剪的位置数据；预测槽现在带一维整数位置，这个前提已经变了。

另一个前提也已满足：2026-11-30 起 delta 的 `ENTITY_CREATE` 按 wire 上的编号放置实体（`docs/superpowers/specs/2026-11-30-world-delta-explicit-create-design.md`），实体离开再进入某个连接的裁剪视图时，以 delta 应用，不再触发 NEED_FULL。

## 2. 目标与非目标

目标：

1. 新增 `--prediction-interest-radius N`（N 为 1..1000000 的整数）。只在同时启用 `--world-replication` 与 `--prediction` 且不启用 `--world-reliable` 时允许；不设置时行为与现在完全相同。
2. 设置后，每个连接看到的 World 视图包含：
   - 2 个固定物体；
   - 自己的槽（无论是否已认证）；
   - 其他已占用槽中，位置与自己槽位置之差的绝对值不大于 N 的那些。
   其余槽实体不出现在该连接的视图中。
3. 视图随位置变化：别的槽进入范围时以 delta 新增，离开时以 delta 删除，再次进入时以 delta 新增，整个过程不产生 NEED_FULL。

非目标：

- 不支持 `--world-reliable`：日志发布路径与按连接裁剪互斥（`runtime_world_session.c` 拒绝该组合），配置上直接报错。
- 不改 legacy 发布路径（`world_use_legacy_publish`）：它是回退诊断开关，组合使用时报错。
- 不使用 `break_aoi` 的空间网格与 witness。位置是一维整数，8 个槽逐对比较即可；多维位置与大量实体时再引入空间索引。
- 不改槽实体的固定布局，也不改组件 7..10 的写入规则。

## 3. 设计

### 3.1 判定函数

纯函数，便于单测：

```c
/* True when the slot entity of other_slot belongs in the view of viewer_slot:
 * it is the viewer's own slot, or both slots are occupied (bit0) and their
 * positions differ by at most radius. */
bool core_app_prediction_slot_in_interest(u32 viewer_slot, i32 viewer_position,
                                          bool viewer_occupied, u32 other_slot,
                                          i32 other_position, bool other_occupied,
                                          u32 radius);
```

差值按 i64 计算，避免 i32 溢出。

### 3.2 接线

`net_world_adapter_register` 在非 reliable 路径上，当半径非 0 时设置：

- `config.publish_keep = net_world_prediction_keep`，按实体判断：2 个固定物体一律保留；槽实体从快照读组件 7 与 9，用 §3.1 判定。
- `config.publish_keep_user_for = net_world_prediction_keep_user`，按连接 key 找到对应槽号，在每次发布调用时重置并返回该连接的上下文（存于 transport 的固定数组，不分配）。这个钩子在过滤之前运行，拿不到自己槽的位置；位置与占用由过滤器在本次过滤遇到第一个槽实体时从快照读出。
- `config.publish_keep_ctx = transport`。

判定只读快照字节，不读 transport 的实时状态，保证同一快照对同一连接得到确定的视图。

### 3.3 线程

谓词在 adapter 的 drain 中调用，core_app 在 transport 线程上 drain，与写槽同线程，不需要锁。

## 4. 测试

- 单元：`core_app_prediction_slot_in_interest` 的边界（差值等于半径、超出一、自己的槽、未占用、i32 两端相减不溢出）。
- `test_core_app_net_transport`：三个已认证连接 A、B、C，半径 10。A 在 0、B 在 5、C 在 100：A 的视图含 A、B，不含 C；C 移到 8 后 A 的视图含 C；C 再移到 100 后不含；再回到 8 又含。整个过程 A 的连接 NEED_FULL 计数为 0，且 A 端用 world session 应用的 World 与 A 的视图一致。
- CLI：未启用两个前提选项、或同时启用 `--world-reliable` 或 legacy 时报错；0 或超范围报错。
- 未设置半径时，既有 `world`、`world_prediction`、`world_reliable_prediction` 场景断言不变。

## 5. 假设（未经用户逐项确认，按「继续所有的开发项」的指令自行决定）

1. 可见范围按一维整数位置之差的绝对值判断，半径包含边界。
2. 自己的槽始终可见，用于客户端预测校正与显示自身状态。
3. 未占用的其他槽不可见。
4. 新选项默认关闭。

## 6. 交付边界

完成后：core_app 预测槽按连接可见范围发布，进入、离开、再进入都走 delta。仍不包括：可靠日志路径的裁剪、多维空间索引、关卡多用户 simulation、物理角色。

## 7. 实现记录（2026-11-30）

- 判定函数、CLI 与接线：`491ffa02`。`01737156` 删除过滤上下文中从不生效的 `snapshot_id` 比较：钩子每次发布都重置上下文，`captured` 足以保证每次过滤只读一次自己槽的位置。
- 单元：`test_core_app_network` 中 `core_app_prediction_slot_in_interest` 的边界用例（差值等于半径、超出一、自己的槽未占用、其他槽未占用、i32 两端）。
- `test_core_app_net_transport`：`world_prediction_interest_enter_leave_reenter_travel_as_deltas` 按 §4 执行，但 C 移到 10（恰为半径）而不是 8，`<=` 改成 `<` 时该例在 `near_view` 处判红。同文件另有视图内容、未设半径、可靠路径忽略半径、legacy 拒绝、只读快照不读实时状态各例。
- CLI：`test_core_app_target_contract.cmake` 断言命令行组合与取值的报错；legacy 发布下的拒绝由 `core_app_net_transport_create` 检查，在 `test_core_app_net_transport` 中测试。
- 真实 TLS：`test_core_app_network_world_prediction_interest`（MODE=world_prediction_interest，服务端 `--world-replication --prediction --prediction-interest-radius 5`，两设备 keyring）。A 停在 0，B 依次到 8、5、13、5；A 逐包应用 6 个 World 包（1 full、5 delta），B 的槽恰在距离不超过 5 时出现且位置正确，离开 2 次、再进入 2 次，全部为 delta，A 的 `need_full_packets` 与 `rejected_packets` 均为 0，服务端 `full_publishes=2`（A、B 各一次初始 full，A 若被强制重发 full 会变为 3），联网与离线 trace 相同。服务端 `need_full` 统计的是服务端会话自己拒绝的入站包，在本场景中恒为 0，不作为证据。过滤器改为保留全部实体或 `<=` 改为 `<` 时该场景判红。
- 未设置半径时 `world`、`world_prediction`、`world_reliable_prediction`、`prediction` 场景断言未改且通过。

## 8. 补充（2026-11-30）：加固

§3.1「差值按 i64 计算」与 §2 中「`--world-reliable` 在配置上直接报错」已由同日加固取代：距离改为在 u32 位置环上测量（`d = (u32)other - (u32)viewer`，取 `min(d, 2^32 - d)`，u64 计算），因为 `core_app_prediction_step` 让位置按 u32 回绕；`core_app_net_transport_create` 也拒绝半径与可靠发布同用，不只命令行。计划见 `docs/superpowers/plans/2026-11-30-prediction-interest-hardening.md`，记录见 `docs/design/core_app_integration.md` 同日补充。
