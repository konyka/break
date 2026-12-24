# Runtime World Session 的按连接 AOI 过滤接入（设计）

状态：adapter 接入已交付（`BreakRuntimeWorldSessionConfig.publish_keep`，提交 `8aacfc87`、`c091604c`）。core_app 在 2026-11-26 时未接线，原因见文末「core_app 接线的实际结论」；2026-11-30 起 core_app 预测槽已在运行时发布与可靠日志两条路径上按半径裁剪（`--prediction-interest-radius`），同日先改为二维环距离，现为三维（每轴 u32 环距离，三轴平方和 `<= N²`），见文末 2026-11-30 各补充与 `docs/cross_engine/cryengine_parity_status.md`。以下为原设计。

本文规划把已交付的按连接 AOI 裁剪原语接入 `BreakRuntimeWorldSession`
共享发布 fan-out 路径，供 core_app `--world-replication` 实际按连接裁剪。先设计后实现，
实现时采用 TDD。

## 背景与已交付基础

- `break_world_snapshot_filter(snapshot, keep, user)`：从 immutable snapshot 派生只含谓词接纳
  实体的新视图，hash/id 与直接 build 同一组实体一致，可直接走 delta。
- `break_net_entity_scope_keep` / `BreakNetEntityScope`：把连接的稳定 `BreakNetEntityId` 集合
  变成上述谓词。
- `break_world_session_publish_filtered`：对权威 World 现场 build 后按连接裁剪再发布。
- `break_world_session_publish_snapshot_filtered`：对共享 immutable target 按连接裁剪出私有
  视图再发布，target 借用不变，可 fan-out 给多条连接。

以上均为库级、已通过 TDD/变异/ASan+UBSan/TSan 与全量 CTest。

## 现状（2026-11-26 设计时）：共享 target fan-out 不裁剪；现已按连接裁剪

`engine/src/runtime/runtime_world_session.c` 的 `runtime_world_publish_connection`（约 334 行）
对每条连接调用 `break_world_session_publish_snapshot(session, key, lease->snapshot, level)`，
即所有连接收到同一份完整 target。core_app `net_world_publish_runtime` 先把权威 snapshot
publish 给 `BreakWorldSnapshotPublication`，adapter 再 acquire lease 并 fan-out。

## 关键约束：per-connection target 身份

`runtime_world_publish_connection` 用 `lease_id = break_world_snapshot_id(lease->snapshot)`
和 `lease_tick` 做三件事：

1. attempt 身份对账：`same_current`、`after_current`（OVERLOAD 续发时判断新 attempt 是否
   就是本 lease 的 target）。
2. publication epoch 归属：`attempt_publication_epoch`、`held_publication_epoch` 等按 lease
   epoch 记账。
3. 幂等/去重：`same_saved` 保留 E1 等历史 attempt 的 epoch。

如果每条连接把 lease target 裁剪成自己的视图，该连接 attempt 的 target id 变成**过滤视图的
id**，不再等于共享 `lease_id`。直接把 334 行换成 `publish_snapshot_filtered` 会让上述对账全部
落空：`same_current`/`after_current` 永远为假，epoch 记账错位，OVERLOAD 续发与 ACK 流程紊乱。

因此接入 AOI **不是** 把一个调用替换成过滤版本，而要让 per-connection 记账改用“该连接应得的
目标 id”。

## 方案

### 配置

`BreakRuntimeWorldSessionConfig` 增加可选：

```c
BreakWorldSnapshotEntityFilter publish_keep; /* NULL = 不裁剪，现状行为 */
void *(*publish_keep_user_for)(void *ctx, u64 connection_key); /* 每连接 scope */
void *publish_keep_ctx;
```

`publish_keep == NULL` 时行为与今天逐字节一致（默认关闭，零风险）。非 NULL 时，fanout 对每条
连接用 `publish_keep_user_for(ctx, key)` 取该连接的 `BreakNetEntityScope*`（或等价 user），
调用 `break_world_session_publish_snapshot_filtered`。

### per-connection 目标 id

在 publish 之前，为每条 ready 连接预计算它这次应得的目标视图 id/tick：

- 选项 A（精确）：fanout 时先 `break_world_snapshot_filter(lease->snapshot, keep, user)` 得到
  视图，取其 id/tick 作为对账基准，再把这个视图交给一个新的
  `break_world_session_publish_snapshot_view`（接收已 build 好的视图，避免重复过滤）。缺点：
  需要再加一个库级入口；优点：adapter 记账只需把 `lease_id/lease_tick` 换成 `view_id/view_tick`。
- 选项 B（在原语内回传）：扩展 `break_world_session_publish_snapshot_filtered` 增加可选
  `out_target_id`/`out_target_tick`，publish 时回传实际视图 id/tick，adapter 用它对账。
  优点：不重复过滤；缺点：改已交付原语签名（可用新函数名避免破坏）。

倾向选项 B 的“新函数 + 回传”：新增
`break_world_session_publish_snapshot_filtered_id(..., u64 *out_id, u64 *out_tick)`，
`runtime_world_publish_connection` 把 `lease_id/lease_tick` 替换为回传值用于 `same_current` 等。
`publish_keep == NULL` 时回传等于 lease id/tick，保持现状。

### epoch 归属不变

publication epoch 仍来自 lease，不随过滤改变；每条连接的 `held/attempt/completed/terminal_
publication_epoch` 语义不变，只是 target id/tick 改用该连接视图的值。

## TDD 计划

库级（非 Snowflake 优先，能在 `build-current-vk` 跑的先跑）：

1. `break_world_session_publish_snapshot_filtered_id` 回传过滤视图 id/tick；NULL keep 回传
   lease id/tick。RED：未定义引用。
2. 变异：回传 lease id 而非视图 id、NULL keep 不回传。

adapter 级（Snowflake，`build-aoi-net`，`test_runtime_world_session`）：

3. 两条连接不同 scope，同一 publish 各自收到自己视图，`continuation`/`dirty`/epoch 记账正确。
4. OVERLOAD 续发：被裁连接的续发 attempt identity 用视图 id 对账，不误判为“换了 target”。
5. NULL keep 回归：所有既有 `test_runtime_world_session` 用例逐位不变。
6. 变异：adapter 仍用 lease_id 对账（应使 overload 续发用例 RED）。

core_app 级（`test_core_app_net_transport` / loopback）：

7. `--world-replication` 打开 per-connection scope 后，两个对端各自 drain 出自己可见实体集合，
   `network_world_stats` 的 applied/need_full 等计数一致。

## 边界

- 本设计不涉及权威 simulation 合并、inbound apply、预测回滚、共享 live World。
- scope 的来源（`break_aoi_compute` → `BreakNetEntityScope`）的生产组装单列一个 core_app 切片。
- 默认 `publish_keep == NULL`，不改变现有生产行为；启用过滤是显式 opt-in。

## 实现记录（2026-11-26）：adapter 侧已接入

本文规划的 adapter 接入已实现，采用上文「选项 B」。

- **配置**：`BreakRuntimeWorldSessionConfig` 新增 `publish_keep`、`publish_keep_user_for`、
  `publish_keep_ctx`。`publish_keep == NULL`（默认）时行为与接入前完全一致；`publish_keep`
  需要 publication，缺 publication 或「只给 user 解析器不给 filter」都在 create 时返回 NULL。
- **发布路径**：`runtime_world_publish_connection` 改调
  `break_world_session_publish_snapshot_filtered_id`，并把 attempt 身份对账的
  `lease_id/lease_tick` 换成回传的 `target_id/target_tick`（该连接过滤视图的身份）。
  `publish_keep` 为空时回传即 lease 身份，因此既有记账逐位不变。
  publication epoch 仍取自 lease，不随过滤改变。
- **每连接 scope**：`publish_keep_user_for(ctx, connection_key)` 为每条连接返回谓词 user
  （例如其 `BreakNetEntityScope`）；未提供时所有连接共用 `publish_keep_ctx`。

### 验证

`test_runtime_world_session` 60/60（原 57 例，新增 3 例；normal/ASan+UBSan 含 leak 检测/TSan
均 60/60）：

1. `publish_keep_requires_a_publication_and_a_filter`：无 publication 的 filter、无 filter 的
   user 解析器都被 create 拒绝。
2. `publish_keep_fans_one_target_into_per_connection_views`：一份共享已发布 target，两条连接
   用不同 scope，各自以**自己过滤视图的 id/tick** 被 ACK 后 `confirmed_snapshot_id` 才前进，
   且都不等于共享 target 的 id。
3. `publish_keep_overload_resume_tracks_the_filtered_view_identity`：填满出站队列迫使过滤
   fanout 进入 OVERLOAD，断言每条连接 pending attempt 的 `attempt_target_snapshot_id` 等于
   自己的视图 id、`attempt_publication_epoch` 非零、`retry_publish` 为真；排空后同一不可变
   attempt 续发完成，`publish_terminal` 为 0，两条连接都不再 dirty。

既有回归：`test_world_session_loopback` 10/10、`test_world_session_recovery` 31/31 不变。

### 变异检查

- **「永不过滤」**（filter 分支短路成未过滤发布）：用例 2 判红（ACK 与实际 attempt 不匹配，
  `confirmed` 无法前进）。注意：初版用例只断言 history 计数与 dirty 标志时该变异存活，
  补上「按各自视图 id ACK」后才判红，已按此加强。
- **「用 lease 身份而非视图身份对账」**（`same_current`/`after_current` 换回 lease）：经分析与
  实测确认为**等价变异**，在 adapter 当前控制流下分歧不可达。两条路径互斥：
  `had_active == false`（无进行中 attempt）时，`attempt_publication_epoch` 的
  `!had_active || after_current` 直接短路，身份比较不参与；`had_active == true` 时，
  `break_world_session_publish_snapshot_filtered_id` 在 `state->attempt.active` 分支提前返回
  续发结果，回传的 `target_id/target_tick` 取自该 attempt 自身，根本不执行过滤，因此与 lease
  比较和与回传值比较得到相同结论。曾按 `publish_unknown_old_attempt_does_not_complete_current`
  的形状写过 E1→E2 过滤用例试图暴露该分歧：正确实现与变异实现的
  `publish_dirty/completed/attempt_epoch` 探针输出完全相同，证明不可达，该用例已删除而不是
  留作假阳性保护。实现保留视图身份仍是正确取向（语义更准确，且一旦将来续发路径改为重新过滤
  就会变得可达），但不为等价变异编造测试。
- **更正（2026-11-27）**：上面的「等价」结论不成立，漏看了续发**再次 OVERLOAD** 的路径。
  `had_active == true` 时续发回传的是旧 attempt（E1）自己的 id/tick，于是 `after_current`
  恒为真，`attempt_publication_epoch` 被改写为当前 lease 的 E2；随后续发 OK 走 `same_saved`，
  把从未发送的 E2 记为 completed，该连接停在 E1 直到下一个 epoch。lease 身份对账在这一步给出
  false，`same_saved` 保留 E1，因此原实现才是对的，变异的方向反了。复现序列：E1 在出站队列满时
  OVERLOAD → 发布 E2 且队列仍满，续发再次 OVERLOAD → 清空队列，续发 OK。修复：
  `runtime_world_publish_connection` 在 `had_active` 时只用 lease 身份对账，回传身份只用于新建
  attempt；`break_world_session_publish_snapshot_filtered_id` 的新建路径也改为只在 OK/OVERLOAD
  时写出参（此前 INVALID 时也会改写，违反头文件约定）。回归用例
  `publish_repeated_overload_resume_keeps_e1_epoch_and_sends_e2`（修复前在
  `stats.publish_pending` 断言判红）。

## 仍未交付

- core_app `net_world_publish_runtime` 未设置 `publish_keep`（原因见下节「core_app 接线的实际
  结论」：该 World 无位置/空间索引/witness，没有 AOI 数据来源，不属于可接线项）。
- 权威 simulation 合并、inbound apply、预测回滚、共享 live World 不在本切片。

## core_app 接线的实际结论（2026-11-26 勘察）

原计划的「core_app `net_world_publish_runtime` 设置 `publish_keep`」在当前 core_app 形态下
**没有可用的 AOI 数据来源**，因此不作为实现项，改记为前置条件未满足。

勘察结果（`engine/apps/core_app/core_app_net_transport.c`）：

- World 侧：`net_world_create` 建立 `world_authoritative`，注册的 schema 只有 POD 计数类组件
  （`u32` 等，无位置/朝向），并创建固定 `CORE_APP_WORLD_OBJECT_COUNT` 个实体作为诊断对象。
  该 World 没有空间索引，也没有任何 witness/观察者状态。
- aspect 侧确实有 AOI：`aspect_index`（`break_spatial_index_create(16.0f)`）、
  `aspect_aoi[]`、`aspect_scopes[]`，由 `net_aspect_sync_slot` 调 `break_aoi_compute` 维护。
  但它服务的是 `aspect_objects[CORE_APP_ASPECT_OBJECT_COUNT]`（2 个固定诊断对象），
  与 `world_objects[]` 是两套互不相关的身份，aspect 的 `BreakAoIEntityId` 不是 World Entity，
  也没有经 `break_net_entity_map` 绑定到 World。

因此在 core_app 里启用过滤，必须先为 World 诊断对象编造位置分量、空间索引与 witness，
或把 aspect 的 AOI 身份经 `BreakNetEntityMap` 映射到 World Entity。两者都不是「接线」，
而是给一个刻意保持为固定 POD 计数器的诊断 World 新增空间语义；在没有产品需求驱动前
不实现（YAGNI）。

真正需要 AOI 裁剪的接入点是有空间语义的宿主：它自己持有 World、位置组件、空间索引与每连接
witness，用 `break_aoi_compute` 得到 scope，经 `break_net_entity_map` 绑定 `BreakNetEntityId`，
填 `BreakNetEntityScope`，再把 `break_net_entity_scope_keep` 作为 `publish_keep`、
以 `publish_keep_user_for` 按连接返回该 scope 交给 adapter。本仓库已交付这条链路的全部库级
与 adapter 级部件并有回归保护；缺的只是一个具备空间语义的宿主应用，不是缺实现。

## 补充（2026-11-30）：core_app 预测槽按一维半径裁剪

本节取代上文 2026-11-26「core_app 接线的实际结论」对预测槽的结论；该节原文保留，对 World 的 2 个固定诊断对象仍然成立。当时的前提是 core_app 的 World 没有位置数据。`--prediction` 与 `--world-replication` 同时启用后，8 个预测槽实体带一维整数位置（组件 7）与占用标志（组件 9 bit0），这个前提对预测槽不再成立。

- **接线**：`--prediction-interest-radius N`（1..1000000）只在运行时发布路径（`config.publication`）上生效。`core_app_net_transport_world_adapter_register` 设置 `publish_keep = net_world_prediction_keep`、`publish_keep_user_for = net_world_prediction_keep_user`、`publish_keep_ctx = transport`。钩子在每次发布调用时按连接 key 重置 transport 固定数组中该槽的上下文；过滤器从本次快照读自己槽与其他槽的组件 7、9，用 `core_app_prediction_slot_in_interest` 判定，不读 transport 实时状态。每个连接看到 2 个固定物体、自己的槽、以及位置差不超过 N 的其他已占用槽。未设置半径时行为不变。
  - 更新（2026-11-30）：本条「只在运行时发布路径（`config.publication`）上生效」已不再成立，半径在 `--world-reliable` 日志路径上同样逐 epoch 裁剪，见文末「补充（2026-11-30）：可靠日志路径同样按半径裁剪预测槽」。旧文保留。
- **没有使用的部件**：没有使用 `break_aoi` 空间网格、witness、`break_net_entity_map` 或 `BreakNetEntityScope`。8 个槽的一维位置逐对比较即可。
- **验证**：`test_core_app_net_transport` 的 `world_prediction_interest_enter_leave_reenter_travel_as_deltas`（进程内三设备真实 TLS，半径 10，C 在 100 与恰为半径的 10 之间往返）；真实进程场景 `test_core_app_network_world_prediction_interest`（两设备 keyring，半径 5，B 依次到 8、5、13、5）。两者中进入、离开、再进入都以 delta 应用，接收端 NEED_FULL 为 0。依赖 2026-11-30 delta CREATE 按 wire 编号放置实体的修复（`docs/design/ecs_snapshot_replication_aoi.md` 同日补充）。

仍未交付：
- `--world-reliable` 日志路径的按连接裁剪。`runtime_world_session.c` 拒绝 log 与 `publish_keep` 同时配置，core_app 对该组合报 CLI 错误。
  - 更新（2026-11-30）：上一句已不再成立，见文末「补充（2026-11-30）：可靠日志路径同样按半径裁剪预测槽」。旧文保留。
- 多维位置与空间索引。实体多时需要的 `break_aoi` 网格接线也未交付。
- 按身份或按组的裁剪范围。当前只按连接槽的位置判定，不按设备 `key_id`、队伍或其他身份定义可见集合。
- 固定诊断对象仍不裁剪。
- 关卡多用户 simulation 与物理角色也未交付。

## 补充（2026-11-30）：可靠日志路径同样按半径裁剪预测槽

上节「仍未交付」第一项中「`runtime_world_session.c` 拒绝 log 与 `publish_keep` 同时配置，core_app 对该组合报 CLI 错误」已不再成立。

- **adapter**：`BreakRuntimeWorldSessionConfig.log` 现在可与 `publish_keep`、`publish_keep_user_for`、`publish_keep_ctx` 同用（`fd022509`、`8dd053a6`），只与 `publication`、`publish_waits_for_ack` 互斥。日志路径每发一个 epoch 前都按连接重新取 keep user，再调用 session 层的 `break_world_session_publish_from_log_filtered`（`16634634`、`df6157ba`），把该 epoch 裁剪成该连接的视图。OVERLOAD 续发沿用最初构建的视图。
- **core_app**：`core_app_net_transport_world_adapter_register` 在可靠分支也设置三个裁剪字段，谓词与钩子和 publication 分支相同。core_app 的钩子每次调用都重置该槽的上下文，过滤器从本次快照锁存观察者位置，所以每个 epoch 都按该 epoch 的位置判定。`core_app_net_transport_create` 与命令行都接受 `--prediction-interest-radius` 加 `--world-reliable`；legacy 发布下仍拒绝半径。
- **验证**：进程内 `world_prediction_interest_reliable_culls_every_epoch_per_connection`（三个连接逐 epoch 与该连接视图一致、无跳号、无 NEED_FULL、离开与再进入均为 delta，最后视图与 publication 路径相同）；真实进程场景 `test_core_app_network_world_reliable_prediction_interest`（两设备 keyring，半径 5）。详细记录见 `docs/design/core_app_integration.md` 同日补充。

仍未交付：多维位置与空间索引、按身份或按组的裁剪范围、固定诊断对象的裁剪、关卡多用户 simulation、物理角色。

## 补充（2026-11-30）：core_app 预测槽的多维位置以二维交付

上文各节「仍未交付」中的「多维位置与空间索引」对 core_app 预测槽已部分交付：预测体改为二维（状态 `[0] x`、`[4] vx`、`[8] y`、`[12] vy`，输入 `[0] ax`、`[4] ay`），槽实体新增组件 11（y）与 12（vy），`--prediction-interest-radius N` 改为按二维环距离裁剪：每轴取 u32 环距离 `min(d, 2^32 - d)`，`dx² + dy² <= N²`，全部 u64 整数运算。publication 与可靠日志两条路径共用同一谓词，y 恒为 0 时结果与一维规则相同。旧文保留。

- **不接 `break_aoi` 网格**：这是有意的取舍，不是遗漏。core_app 最多 8 个槽，逐对比较是 28 次整数运算；`break_aoi` 用 f32 坐标，u32 环上的位置超过 2^24 后失去精度，环回绕也无法表达。`break_aoi` 网格仍是实体多、有空间语义的宿主的接入路径（见上文 2026-11-26 结论与设计 `docs/superpowers/specs/2026-11-30-prediction-body-2d-design.md` §2）。
- **验证**：进程内 `world_prediction_interest_full_culls_by_the_2d_distance` 与三设备真实 TLS `world_prediction_interest_diagonal_enter_travels_as_a_delta`（半径 5，A (0,0)、B (3,4)、C (4,4)；C 移到 (3,4) 后以 delta 进入，NEED_FULL 为 0）；真实进程场景 `test_core_app_network_world_prediction` 断言组件 11、12 等于本地推进结果。详细记录见 `docs/design/core_app_integration.md` 同日补充。

仍未交付：三维、按身份或按组的裁剪范围、固定诊断对象的裁剪、关卡多用户 simulation、物理角色。

## 补充（2026-11-30）：关卡多用户 simulation 与物理角色已交付

上节「仍未交付」中的「关卡多用户 simulation、物理角色」两项已由 `--level-users` 交付，见 `docs/design/core_app_integration.md` 同日补充。角色状态经 World 槽实体组件 13..16 发布，随槽实体受 `--prediction-interest-radius` 的二维整数距离裁剪；按物理位置（组件 13..15）的裁剪仍未交付。旧条目保留原文。

## 补充（2026-11-30）：按物理位置的裁剪已交付

上文列为未交付的「按物理位置（组件 13..15）的裁剪」现由 `--level-user-interest-radius` 交付：按组件 13（x）、15（z）的 f32 距离与 live 标志过滤槽实体，与整数半径为逻辑与。见 `docs/design/core_app_integration.md` 同日补充。仍未交付：按身份或按组的裁剪范围、固定诊断对象的裁剪、跨进程身份目录。

## 补充（2026-11-30）：固定诊断对象的裁剪已交付（可选）

`--interest-cull-fixed-objects` 让固定诊断对象与 level users 共用物理半径裁剪，默认不裁剪。见 `docs/design/core_app_integration.md` 同日补充。仍未交付：按身份或按组的裁剪范围、目录的磁盘持久化与跨实例共享。

## 补充（2026-11-30）：按身份组的裁剪范围已交付

`--prediction-interest-same-group` 按 `key_id` 前 4 字节划组，只与同组共享槽实体，与其他裁剪规则为逻辑与。见 `docs/design/core_app_integration.md` 同日补充。仍未交付：目录的磁盘持久化与跨实例共享、三维预测体。

## 补充（2026-11-30）：三维位置已交付

预测体与可见范围现为三维：`--prediction-interest-radius` 按三轴 u32 环距离的平方和裁剪，组件 17、18 携带 z 与 vz。见 `docs/design/core_app_integration.md` 同日补充。`break_aoi` 网格仍不接 core_app（8 个槽逐对比较，f32 无法表达 u32 环）。


## 补充（2026-12-04）：永久实现复验与旧 AOI 补丁处置

在 `859ad833b73a943ff8d1b881ffd69418e67e3506` 的 `build-branch-equivalence` 中，固定 Snowflake、Vulkan 和完整 Core App 网络配置成功，指定目标以并行度 3 构建成功。`T5-WORLD` 精确集合实际执行为 **9 PASS、0 SKIP、0 FAIL、0 Not Run，exit 0**，没有使用空正则或旧构建收据。

场景证据包括：

- `test_world_snapshot_filter` 的 `filtered_views_diff_and_apply_like_full_snapshots` 与 AOI scope 用例通过。
- `test_world_session_recovery` 的 filtered delta chain、实体重新进入视图、`publish_from_log_filtered_full_after_lagged_is_the_view` 和 filtered OVERLOAD 原视图续发通过。
- `test_runtime_world_session` 的 `publish_repeated_overload_resume_keeps_e1_epoch_and_sends_e2`、`publish_waits_for_ack_holds_until_ack_or_need_full`、`publish_keep_overload_resume_tracks_the_filtered_view_identity` 及 reliable-log keep 用例通过。
- `test_core_app_network_world_reliable_prediction_interest` 不是单元替身：A、B 两个客户端均真实认证，分别取得 session 1/2；A 的 `read_and_acked_every_packet` 与 B 的 `moves_confirmed` 均通过。实际日志出现 `kind=full view=unopened`，随后 B 在 interest 外/内移动形成 `view=absent`、`view=b0`、`view=b5` 等 delta 视图。

归档的未提交旧 AOI `publish_filter` 补丁保持 **SUPERSEDED**。它在 clean/ACK gate 之前插入过滤、没有当前永久实现的完整身份对账与恢复语义；该问题不进入主分支。当前入口仍是 `BreakRuntimeWorldSessionConfig.publish_keep` 及配套的 per-connection view 身份处理，`8aacfc87` 之后由 `c091604c` 的重复 OVERLOAD 恢复修正和 `fd022509` 等可靠日志过滤实现补足；本次没有引入或恢复第二套 `publish_filter` API，也没有替换 `publish_keep`。

完整配置、构建、CTest 命令和退出码见 `docs/testing/branch_completion_matrix.md` 的 `T5-WORLD` 与 Task 5 报告。本次只追加实测证据，未改动已通过的 runtime/Core App 产品实现。

## 现状核对（2026-12-22）

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-23）：生产 prediction slot 最终经过持久身份 scope

上文 2026-11-30「没有使用 `break_net_entity_map` 或 `BreakNetEntityScope`」是当日记录。当前 `f2ba9066` 已在 prediction slot 创建阶段为全部 8 个槽建立并绑定 `client_view_ids`，与是否启用 `--world-client-view` 无关；merge 与 scope 复用同一组 `world_key=1` 的持久 id，销毁仍集中在 `net_client_view_destroy`。

`81234a93` 给每条连接的 interest 上下文设置 `BreakNetEntityScope{map, world_key, ids, count}`。legacy publication 和 reliable log 都继续执行原有固定对象、三维 u32 环距离、同组、level-user 与未分配槽规则，只有这些规则全部通过后才由 `break_net_entity_scope_keep` 做最终身份校验。正常可见性、视图 delta、wire schema 和 Snowflake 不变；未绑定或已释放的 slot 不再因物理规则通过而泄漏进视图。

测试先用缺少 `prediction_ids` 的编译 RED 证明映射独立于 client-view，随后 direct **177/177**。legacy/reliable 解绑用例在旧生产谓词上精确为 **177 PASS + 2 FAIL**，接入后 **179/179**，网络 focused **5/5**。把最终调用变异为 `return true` 会恢复这两项失败，还原后再次全绿。

本切片不组装 `break_aoi_compute` 输出：8 槽整数规则有意保留，f32 网格仍不能表达 u32 环。该组装、BRWD/aspect 持久身份线上编码和跨 World 身份迁移仍是独立边界。后续 sanitizer、完整门禁与远端结果见 `docs/Implementation_Status.md`，不在此预写。


## 补充（2026-12-24）：publication 与 reliable log 的联合组件视图

`BreakRuntimeWorldSessionConfig.publish_keep_component` 与既有 `publish_keep` 共用 `publish_keep_user_for`/`publish_keep_ctx`。至少一个谓词存在时，两条发布路径都构造 `BreakWorldSnapshotViewFilter`；两个谓词都为空时仍走旧 NULL-filter 路径。没有 publication/log 数据源却配置谓词，或只有 resolver 而没有任何谓词，create 均拒绝。

publication 对每个共享 target、reliable log 对每个 epoch 分别取得当前连接的上下文，并调用 World Session 的联合视图 API。per-connection target id/tick、ACK gate、publication epoch、continuation 和 reader 记账保持原语义。adapter 的 OVERLOAD resume 可以按既有合同解析 user，但 Session 不重新过滤或替换 attempt 视图；过滤失败不会提前消费可靠 epoch。

TDD 先因 `publish_keep_component` 不存在而编译 RED。实现后 `test_runtime_world_session` **86/86**，相关 Runtime/Session CTest **4/4**；覆盖两条连接的独立组件视图、两个可靠 epoch、resume 谓词次数与 target id、非法配置。只接 publication、只接 log、误用全局上下文、resume 重滤和无数据源接受组件谓词的变异均判红后恢复。

本切片没有新增第三种发布路径，也不表示支持 `world_use_legacy_publish`；core_app 的 self-only 配置明确拒绝该诊断回退。权威合并、网格 AOI、线上身份格式和跨 World 身份迁移未改变。完整验证与远端边界以 `docs/Implementation_Status.md` 的实际记录为准。

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。
