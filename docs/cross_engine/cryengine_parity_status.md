# World 复制线的当前状态

本文是 World 复制、按连接裁剪、权威合并、客户端视角、身份目录与关卡多用户这条线的当前状态单点参考。“交付”表每项给出交付提交、该提交在树中留下的身份锚点、以及覆盖它的已注册测试；“仍开放”表列出各文档仍写作未交付、而树中没有交付的边界；“保持原文的过时语句”表列出按日期追加的记录里已被取代、或被其它文档按行号引用而不能改写的语句。

阅读规则：各文档按日期追加的交付日志保持原文；它们与本表冲突时以本表为准。本表由 `engine/tests/test_status_ledger.py`（CTest `test_status_ledger`）对树核对，不依赖 Git。Git 相关的两项（提交是 HEAD 的祖先、锚点文本由该提交引入该文件）由 `engine/tests/verify_status_ledger.py` 在交付时于完整克隆中核对。

## 交付

| 能力 | 提交 | 锚点文件 | 锚点文本 | 测试 |
|---|---|---|---|---|
| core_app 启用 World 复制 | `8183f552` | `engine/apps/core_app/main.c` | `"--world-replication"` | `test_core_app_network_world` |
| World delta 线上格式与 Session 接线 | `a900c257` | `engine/src/network/break_net_message_registry.h` | `BREAK_NET_MESSAGE_ID_WORLD_DELTA` | `test_world_session` |
| 分片 Session 桥与真实 socket loopback | `ec6cf06e` | `engine/src/network/break_net_message_registry.h` | `BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT` | `test_break_replication_session` |
| 重组池周期过期调度 | `a5e5f44f` | `engine/src/network/break_replication_fragment.h` | `break_replication_reassembly_pool_set_expiry_schedule` | `test_break_replication_fragment` |
| core_app aspect 复制与 drain | `f32e3d73` | `engine/apps/core_app/main.c` | `"--aspect-replication"` | `test_core_app_network_aspect` |
| Runtime World adapter 由 core_app 注册 | `52a2fc2f` | `engine/apps/core_app/core_app_net_transport.c` | `core_app_net_transport_world_adapter_register` | `test_core_app_net_transport` |
| Runtime snapshot notice 数据面 | `14309349` | `engine/src/runtime/runtime_world_session.c` | `break_runtime_world_session_submit_publish_current` | `test_runtime_world_session` |
| 服务端自动换级 | `592095d2` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_advance_level` | `test_core_app_net_transport` |
| 生产客户端 level rebaseline | `aacb91dc` | `engine/apps/core_app/core_app_remote.c` | `network_client_rebaseline` | `test_core_app_network_remote_world` |
| 可靠每 epoch World 发布 | `fecfdcf8` | `engine/src/ecs/world_session.h` | `break_world_session_publish_from_log` | `test_world_session` |
| adapter 日志模式 | `a53aac0d` | `engine/src/runtime/runtime_world_session.c` | `runtime_world_drop_reader` | `test_runtime_world_session` |
| core_app --world-reliable 改走 adapter 日志模式 | `8d584134` | `engine/apps/core_app/core_app_net_transport.c` | `publish_log_max_unacked` | `test_core_app_net_transport` |
| publication 路径按连接裁剪 | `491ffa02` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_prediction_keep` | `test_core_app_network_world_prediction_interest` |
| 可靠日志路径按连接裁剪 | `61381f6e` | `engine/apps/core_app/core_app_net_transport.c` | `latches the viewer afresh` | `test_core_app_network_world_reliable_prediction_interest` |
| delta CREATE 按 wire 编号放置 | `572de061` | `engine/src/ecs/ecs_internal.h` | `Entity world_create_entity_at(World *world, Entity wanted);` | `test_ecs_replication` |
| 二维预测体 | `f2030fbc` | `engine/apps/core_app/core_app_network.c` | `static u64 prediction_ring_distance(i32 from, i32 to) {` | `test_core_app_network` |
| 三维预测体 | `5a737773` | `engine/apps/core_app/core_app_network.h` | `#define CORE_APP_PREDICTION_STATE_BYTES 24u` | `test_core_app_network` |
| 按物理距离裁剪 level users | `a6ec4303` | `engine/apps/core_app/core_app_net_transport.c` | `level_user_interest_radius` | `test_core_app_net_transport` |
| 固定诊断对象裁剪 | `de96f8af` | `engine/apps/core_app/core_app_net_transport.c` | `interest_cull_fixed_objects` | `test_core_app_net_transport` |
| 按身份组裁剪 | `5065659f` | `engine/apps/core_app/core_app_net_transport.c` | `prediction_interest_same_group` | `test_core_app_net_transport` |
| 预测槽设备身份 | `0f50fb87` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_prediction_identity` | `test_core_app_net_transport` |
| 匿名预测槽 | `075757ac` | `engine/apps/core_app/main.c` | `"--prediction-anonymous"` | `test_core_app_network_world_prediction_anonymous` |
| 身份目录持久化到文件 | `9080ce8f` | `engine/apps/core_app/main.c` | `"--identity-directory-file"` | `test_core_app_net_transport` |
| 共享文件身份目录 | `72c63755` | `engine/apps/core_app/main.c` | `"--identity-directory-shared-file"` | `test_core_app_network_shared_identity` |
| 远程 mTLS 身份目录 | `a6364b09` | `engine/apps/core_app/main.c` | `"--identity-directory-address"` | `test_core_app_network_identity_directory_remote` |
| 关卡多用户与物理角色 | `8223d3ab` | `engine/apps/core_app/main.c` | `"--level-users"` | `test_core_app_network_world_level_users` |
| 权威合并接到连接生命周期 | `920a1bcd` | `engine/apps/core_app/core_app_net_transport.c` | `net_client_view_open` | `test_core_app_network_world_client_view` |
| 生产客户端发送视角偏航 | `799e2ce9` | `engine/apps/core_app/core_app_remote.c` | `view_sent` | `test_core_app_network_remote_client_view` |
| 视角偏航驱动移动方向 | `b88d2fde` | `engine/apps/core_app/core_app_remote_input.c` | `const f64 sy = sin(input->view_yaw);` | `test_core_app_network_remote_turn_move` |
| 视角方向驱动开火 | `b36ec634` | `engine/apps/core_app/core_app_remote_input.c` | `out->max_distance = 2000.0f;` | `test_core_app_network_remote_input_fire` |
| 客户端角色预测与校正 | `3c907e3a` | `engine/apps/core_app/core_app_remote.h` | `predict_reconciles` | `test_core_app_network_remote_level_user_move` |
| 服务端步校正的复审修正 | `e593bee5` | `engine/apps/core_app/core_app_remote.c` | `remote_prediction_first_pending_matches` | `test_core_app_network_remote_level_user_move` |
| 预测表现 mirror | `6875776f` | `engine/apps/core_app/core_app_remote.h` | `core_app_remote_prediction_world` | `test_core_app_network_remote_level_user_move` |
| 跨 World 持久身份映射 | `a6b3523f` | `engine/src/ecs/net_entity_map.h` | `BreakNetEntityId` | `test_net_entity_map` |
| AOI scope 到谓词的适配器 | `6a16139e` | `engine/src/ecs/net_entity_map.h` | `break_net_entity_scope_keep` | `test_net_entity_map` |
| 指标远程传输 | `baf4a14b` | `engine/src/runtime/runtime_metrics_push_http.h` | `break_runtime_metrics_push_http` | `test_runtime_metrics` |
| 指标快照历史 | `97271caa` | `engine/src/runtime/runtime_metrics.h` | `BreakRuntimeMetricsHistory` | `test_runtime_metrics` |
| 指标告警边沿投递 | `ee5a62df` | `engine/src/runtime/runtime_metrics_push_http.h` | `break_runtime_metrics_encode_alert_edges` | `test_runtime_metrics` |
| 生产远端客户端 | `11393b37` | `engine/apps/core_app/main.c` | `"--connect"` | `test_core_app_network_remote_world` |
| 只读 World snapshot publication | `97406a1a` | `engine/src/ecs/world_snapshot_publication.h` | `BreakWorldSnapshotPublication` | `test_world_snapshot_publication` |
| BRWD/v1 World delta codec | `34b882c3` | `engine/src/ecs/world_delta_wire.h` | `BREAK_WORLD_DELTA_WIRE_VERSION` | `test_world_delta_wire` |
| aspect drain 与 BRA1 schema-hash 校验 | `0a13971a` | `engine/src/network/break_online_aspect_session.c` | `break_aspect_session_drain` | `test_break_online_aspect_session` |
| TLS 传输模式 | `576430fd` | `engine/src/network/break_net_adapter.h` | `break_net_reactor_set_tls` | `test_break_net_tls` |
| AUTH-v2 会话握手 | `aa57893c` | `engine/src/network/break_session.h` | `break_session_set_auth` | `test_break_session` |
| 生产远端复活回路 | `e4e73591` | `engine/tests/test_core_app_remote_input_fire.cmake` | `EXPECT_REVIVE` | `test_core_app_network_remote_input_revive` |

## 仍开放

| 能力 | 文档中的位置 |
|---|---|
| editor 的 aspect 接线 | `docs/design/ecs_snapshot_replication_aoi.md:241`、`docs/design/online_session_network.md:156`、`:169` |
| 权威 simulation 合并 | `docs/design/ecs_snapshot_replication_aoi.md:278`、`:287`、`docs/cross_engine/missing_capabilities.md:81`、`:1375` |
| 完整资产链 | `docs/design/ecs_snapshot_replication_aoi.md:241`、`docs/design/online_session_network.md:156`、`docs/cross_engine/missing_capabilities.md:315` |
| `break_aoi` 网格接入 `core_app`（有意不接） | `docs/cross_engine/missing_capabilities.md:97`、`:316`、`docs/design/runtime_world_aoi_integration.md:234` |
| 槽号不按 `key_id` 固定 | `docs/Implementation_Status.md:15514`、`docs/cross_engine/missing_capabilities.md:1419`、`docs/design/core_app_integration.md:2175` |
| 远端用户的交互、碰撞、渲染与存档 | `docs/Implementation_Status.md:15618`、`docs/cross_engine/missing_capabilities.md:1463`、`docs/design/core_app_integration.md:2264` |
| 跨机、公网与实体平台验收 | `docs/design/online_session_network.md:827` |
| 多副本目录服务与跨实例状态交接 | `docs/cross_engine/missing_capabilities.md:1511`、`:1514` |
| 按连接选择性公开 `key_id` | `docs/Implementation_Status.md:15653`、`docs/cross_engine/missing_capabilities.md:1467` |
| 对端语音混音器接入生产客户端 | `docs/cross_engine/missing_capabilities.md:208`、`:538` |
| 视线按视角方向结算 | `docs/design/ecs_snapshot_replication_aoi.md:750` |
| 梯子、抓重物与趴下圆柱限制 | `docs/design/ecs_snapshot_replication_aoi.md:763` |
| AOI scope 谓词未被生产调用 | `docs/cross_engine/missing_capabilities.md:82` |

## 保持原文的过时语句

| 位置 | 过时语句 | 引用它的行 |
|---|---|---|
| `docs/design/ecs_snapshot_replication_aoi.md:3` | `formal runtime/session integration is a separate boundary` | `docs/design/runtime_message_model.md:322`（`1-20`） |
| `docs/design/ecs_snapshot_replication_aoi.md:153` | `formal runtime/session publication integration` | `docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:154` | `Wire schema/tick fields` | `docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:156` | `client prediction/rollback` | `docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:157` | `Real Snowflake registration/socket send integration` | `docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:158` | `security/authentication` | `docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:160` | `cross-World persistent NetEntityId` | 无（现状表自身） |
| `docs/design/ecs_snapshot_replication_aoi.md:369` | `所以生产路径仍向每个连接发送完整 World` | `docs/cross_engine/missing_capabilities.md:82` |
| `docs/design/ecs_snapshot_replication_aoi.md:750` | `服务端还没有用视角方向结算开火或视线` | `docs/superpowers/specs/2026-12-20-remote-view-pitch-stance-design.md:10` |
| `docs/design/runtime_network.md:19` | `生产客户端预测回滚集成` | `docs/cross_engine/missing_capabilities.md:141`、`:313` |
| `docs/design/runtime_world_aoi_integration.md:228` | `仍未交付：多维位置与空间索引` | `docs/cross_engine/missing_capabilities.md:97` |
| `docs/design/session_protocol.md:332` | `没有 BRWD message ID` | `docs/cross_engine/missing_capabilities.md:138` |
