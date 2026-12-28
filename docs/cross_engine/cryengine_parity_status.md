# World 复制线的当前状态

本文是 World 复制、按连接裁剪、权威合并、客户端视角、身份目录与关卡多用户这条线的当前状态单点参考。“交付”表每项给出交付提交、该提交在树中留下的身份锚点、以及覆盖它的已注册测试；“仍开放”表列出各文档仍写作未交付、而树中没有交付的边界；“保持原文的过时语句”表列出按日期追加的记录里已被取代、或被其它文档按行号引用、或属文档首行标明的原设计正文而不能改写的语句；原设计小节的标题另注明设计时点。

阅读规则：各文档按日期追加的交付日志保持原文；它们与本表冲突时以本表为准。本表由 `engine/tests/test_status_ledger.py`（CTest `test_status_ledger`）对树核对，不依赖 Git。Git 相关的两项（提交是 HEAD 的祖先、锚点文本由该提交引入该文件）由 `engine/tests/verify_status_ledger.py` 在交付时于完整克隆中核对。

## 交付

| 能力 | 提交 | 锚点文件 | 锚点文本 | 测试 |
|---|---|---|---|---|
| core_app 启用 World 复制 | `8183f552` | `engine/apps/core_app/main.c` | `"--world-replication"` | `test_core_app_network_world` |
| World delta 线上格式与 Session 接线 | `a900c257` | `engine/src/network/break_net_message_registry.h` | `BREAK_NET_MESSAGE_ID_WORLD_DELTA` | `test_world_session` |
| 分片 Session 桥与真实 socket loopback | `ec6cf06e` | `engine/src/network/break_net_message_registry.h` | `BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT` | `test_break_replication_session` |
| 重组超时原语 | `64d1c961` | `engine/src/network/break_replication_fragment.h` | `break_replication_reassembler_expire` | `test_break_replication_fragment` |
| 重组池超时驱逐 | `9e70a03a` | `engine/src/network/break_replication_fragment.h` | `break_replication_reassembly_pool_expire` | `test_break_replication_fragment` |
| 重组池周期过期调度 | `a5e5f44f` | `engine/src/network/break_replication_fragment.h` | `break_replication_reassembly_pool_set_expiry_schedule` | `test_break_replication_fragment` |
| core_app aspect 复制与 drain | `f32e3d73` | `engine/apps/core_app/main.c` | `"--aspect-replication"` | `test_core_app_network_aspect` |
| Runtime World adapter 由 core_app 注册 | `52a2fc2f` | `engine/apps/core_app/core_app_net_transport.c` | `core_app_net_transport_world_adapter_register` | `test_core_app_net_transport` |
| Runtime snapshot notice 数据面 | `14309349` | `engine/src/runtime/runtime_world_session.c` | `break_runtime_world_session_submit_publish_current` | `test_runtime_world_session` |
| 服务端自动换级 | `592095d2` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_advance_level` | `test_core_app_net_transport` |
| 生产客户端 level rebaseline | `aacb91dc` | `engine/apps/core_app/core_app_remote.c` | `network_client_rebaseline` | `test_core_app_network_remote_world` |
| 可靠每 epoch World 发布 | `fecfdcf8` | `engine/src/ecs/world_session.h` | `break_world_session_publish_from_log` | `test_world_session_recovery` |
| adapter 日志模式 | `a53aac0d` | `engine/src/runtime/runtime_world_session.c` | `runtime_world_drop_reader` | `test_runtime_world_session` |
| core_app --world-reliable 改走 adapter 日志模式 | `8d584134` | `engine/apps/core_app/core_app_net_transport.c` | `publish_log_max_unacked` | `test_core_app_net_transport` |
| publication 路径按连接裁剪 | `491ffa02` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_prediction_keep` | `test_core_app_network_world_prediction_interest` |
| 可靠日志路径按连接裁剪 | `61381f6e` | `engine/tests/test_core_app_net_transport.c` | `world_prediction_interest_reliable_culls_every_epoch_per_connection` | `test_core_app_network_world_reliable_prediction_interest` |
| delta CREATE 按 wire 编号放置 | `199e58a2` | `engine/src/ecs/world_delta.c` | `Entity created = world_create_entity_at(world, record->entity);` | `test_ecs_replication` |
| 二维预测体（已被三维取代） | `f2030fbc` | `engine/apps/core_app/core_app_network.c` | `static u64 prediction_ring_distance(i32 from, i32 to) {` | `test_core_app_network` |
| 三维预测体 | `5a737773` | `engine/apps/core_app/core_app_network.h` | `#define CORE_APP_PREDICTION_STATE_BYTES 24u` | `test_core_app_network` |
| 按物理距离裁剪 level users | `a6ec4303` | `engine/apps/core_app/core_app_net_transport.c` | `level_user_interest_radius` | `test_core_app_net_transport` |
| 固定诊断对象裁剪 | `de96f8af` | `engine/apps/core_app/core_app_net_transport.c` | `interest_cull_fixed_objects` | `test_core_app_net_transport` |
| 按身份组裁剪 | `5065659f` | `engine/apps/core_app/core_app_net_transport.c` | `prediction_interest_same_group` | `test_core_app_net_transport` |
| 预测槽设备身份 | `0f50fb87` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_prediction_identity` | `test_core_app_net_transport` |
| 匿名预测槽 | `075757ac` | `engine/apps/core_app/main.c` | `"--prediction-anonymous"` | `test_core_app_network_world_prediction_anonymous` |
| 身份目录持久化到文件 | `9080ce8f` | `engine/apps/core_app/main.c` | `"--identity-directory-file"` | `test_core_app_net_transport` |
| 共享文件身份目录 | `72c63755` | `engine/apps/core_app/main.c` | `"--identity-directory-shared-file"` | `test_core_app_network_shared_identity` |
| 远程 mTLS 身份目录 | `a6364b09` | `engine/apps/core_app/main.c` | `"--identity-directory-address"` | `test_core_app_network_identity_directory_remote` |
| 重连设备经身份目录回到原槽 | `ccf11d16` | `engine/apps/core_app/core_app_net_transport.c` | `static void net_reclaim_identity_slots(CoreAppNetTransport *t)` | `test_core_app_net_transport` |
| 关卡多用户与物理角色 | `8223d3ab` | `engine/apps/core_app/main.c` | `"--level-users"` | `test_core_app_network_world_level_users` |
| 权威合并接到连接生命周期 | `920a1bcd` | `engine/apps/core_app/core_app_net_transport.c` | `net_client_view_open` | `test_core_app_network_world_client_view` |
| 生产客户端发送视角偏航 | `799e2ce9` | `engine/apps/core_app/core_app_remote.c` | `view_sent` | `test_core_app_network_remote_client_view` |
| 视角偏航驱动移动方向 | `b88d2fde` | `engine/apps/core_app/core_app_remote_input.c` | `const f64 sy = sin(input->view_yaw);` | `test_core_app_network_remote_turn_move` |
| 客户端视角俯仰积分与站立限制 | `7b4bad49` | `engine/apps/core_app/core_app_remote_input.c` | `core_app_remote_input_view_pitch` | `test_core_app_remote_input` |
| 客户端视角俯仰按姿态夹取 | `9a785098` | `engine/apps/core_app/core_app_remote_input.c` | `#define CORE_APP_REMOTE_VIEW_PITCH_PRONE_UP_LIMIT` | `test_core_app_remote_input` |
| 视角方向驱动开火 | `b36ec634` | `engine/apps/core_app/core_app_remote_input.c` | `out->max_distance = 2000.0f;` | `test_core_app_network_remote_input_fire` |
| 客户端角色预测与校正 | `3c907e3a` | `engine/apps/core_app/core_app_remote.h` | `predict_reconciles` | `test_core_app_network_remote_level_user_move` |
| 服务端步校正的复审修正 | `e593bee5` | `engine/apps/core_app/core_app_remote.c` | `remote_prediction_first_pending_matches` | `test_core_app_network_remote_level_user_move` |
| 预测表现 mirror | `6875776f` | `engine/apps/core_app/core_app_remote.h` | `core_app_remote_prediction_world` | `test_core_app_network_remote_level_user_move` |
| 跨 World 持久身份映射 | `a6b3523f` | `engine/src/ecs/net_entity_map.h` | `BreakNetEntityId` | `test_net_entity_map` |
| BRCE 事件线上格式的 source/target 字段采用持久身份 id | `fa492ae9` | `engine/src/network/break_combat_wire.h` | `BreakNetEntityId source;` | `test_break_combat_wire` |
| 战斗 Session 从映射表取 BRCE 的 source/target 持久身份 id | `3f7c10a1` | `engine/src/network/break_combat_session.c` | `break_net_entity_map_id(session->entities, session->world_key, entity, out_id)` | `test_break_combat_session` |
| BRPJ 事件线上格式的 owner/host 字段采用持久身份 id | `b6ad7651` | `engine/src/network/break_projectile_replica.h` | `BreakNetEntityId owner_id;` | `test_break_projectile_replica` |
| 战斗 Session 用持久身份 id 填 BRPJ 的 owner | `4eed466b` | `engine/src/network/break_combat_session.c` | `event.owner_id = source_id;` | `test_break_combat_session` |
| AOI scope 到谓词的适配器 | `6a16139e` | `engine/src/ecs/net_entity_map.h` | `break_net_entity_scope_keep` | `test_net_entity_map` |
| 指标远程传输 | `baf4a14b` | `engine/src/runtime/runtime_metrics_push_http.h` | `break_runtime_metrics_push_http` | `test_runtime_metrics_push_http` |
| 指标快照历史 | `97271caa` | `engine/src/runtime/runtime_metrics.h` | `BreakRuntimeMetricsHistory` | `test_runtime_metrics` |
| 指标告警边沿投递 | `ee5a62df` | `engine/src/runtime/runtime_metrics_push_http.h` | `break_runtime_metrics_encode_alert_edges` | `test_runtime_metrics` |
| 生产远端客户端 | `11393b37` | `engine/apps/core_app/main.c` | `"--connect"` | `test_core_app_network_remote_world` |
| 只读 World snapshot publication | `97406a1a` | `engine/src/ecs/world_snapshot_publication.h` | `BreakWorldSnapshotPublication` | `test_world_snapshot_publication` |
| BRWD/v1 World delta codec | `34b882c3` | `engine/src/ecs/world_delta_wire.h` | `BREAK_WORLD_DELTA_WIRE_VERSION` | `test_world_delta_wire` |
| aspect completion drain | `0a13971a` | `engine/src/network/break_online_aspect_session.c` | `break_aspect_session_drain` | `test_break_online_aspect_session` |
| TLS 传输模式 | `576430fd` | `engine/src/network/break_net_adapter.h` | `break_net_reactor_set_tls` | `test_break_net_tls` |
| AUTH-v2 会话握手 | `aa57893c` | `engine/src/network/break_session.h` | `break_session_set_auth` | `test_break_session` |
| 生产服务端自动复活（`--combat-auto-revive`） | `d2b62b5f` | `engine/apps/core_app/main.c` | `"--combat-auto-revive"` | `test_core_app_network_remote_input_revive` |
| 开火方向取客户端视角（BRCF 方向由 `view_yaw/view_pitch` 生成） | `b36ec634` | `engine/apps/core_app/core_app_remote_input.c` | `sin(input->view_yaw) * cos_pitch` | `test_core_app_remote_input` |
| 远端关卡用户进出载具（交互键经 BRPI 第三轴） | `c6f2833f` | `engine/apps/core_app/core_app.c` | `app_level_users_vehicle` | `test_core_app_level_users_vehicle` |
| 生产客户端混音对端语音（`0x4007` → `BreakVoiceMixer`） | `c578e208` | `engine/apps/core_app/core_app_remote.c` | `remote_voice_envelope` | `test_core_app_network_remote_voice_mix` |
| 远端关卡用户 kernel Actor 与 Area enter/leave | `de78776e` | `engine/apps/core_app/core_app.c` | `core_app_level_user_actors_sync` | `test_core_app_level_users_area` |
| 远端关卡用户 Area/Flow 自身背包（targeted post 与旧代取消） | `55d49a12` | `engine/apps/core_app/core_app.c` | `event=level_user_item` | `test_core_app_level_users_item` |
| 生产 prediction slot 持久身份 scope 校验 | `81234a93` | `engine/apps/core_app/core_app_net_transport.c` | `break_net_entity_scope_keep(&interest->scope` | `test_core_app_net_transport` |
| 生产客户端对端语音 PCM 播放 | `f536d925` | `engine/apps/core_app/main.c` | `config->voice_playback = playback` | `test_core_app_network_remote_voice_playback` |
| 生产客户端接收服务端原生语音并播放 | `5ec11149` | `engine/apps/core_app/core_app_remote.c` | `client->voice_server_stream` | `test_core_app_network_remote_voice_server_null` |
| 生产客户端采集处理并上行语音 | `c181bc60` | `engine/apps/core_app/main.c` | `config->voice_capture = capture` | `test_core_app_network_remote_voice_uplink` |
| 按连接仅公开自己的预测槽身份 | `bdd6607e` | `engine/apps/core_app/core_app_net_transport.c` | `net_world_prediction_keep_component` | `test_core_app_network_world_prediction_identity_self_only` |
| BRWD/v2 每连接持久身份接收 | `8ca03865` | `engine/src/ecs/world_session.h` | `break_world_session_identity_entity` | `test_world_session_loopback` |
| core_app 权威映射的 BRWD/v2 生产发布 | `7333dc3e` | `engine/apps/core_app/core_app_net_transport.c` | `config.identity_publisher = t->world_identity_publisher;` | `test_core_app_network_world_identity` |
| Aspect 持久身份绑定与 BRA2 线上编码 | `af63fbea` | `engine/src/network/break_online_aspect.h` | `break_aspect_object_bind_identity` | `test_break_online_aspect` |
| core_app Aspect 持久身份生产启用 | `39dfa21a` | `engine/apps/core_app/core_app_remote_aspect.c` | `out->source_identity = break_aspect_object_identity(receiver->store,` | `test_core_app_network_remote_combat_aspect_identity` |
| Aspect AOI Real 两阶段退休 | `1a75065f` | `engine/src/network/break_online_aspect_replication.h` | `break_aspect_object_retire` | `test_break_online_aspect_replication` |
| Aspect 显式跨 handle 身份切换 | `2591fbec` | `engine/src/network/break_online_aspect.h` | `break_aspect_object_migrate_identity` | `test_break_online_aspect` |
| Aspect 显式跨 Store 身份 handoff | `145858cf` | `engine/src/network/break_online_aspect.h` | `break_aspect_object_migrate_identity_across_stores` | `test_break_online_aspect` |
| Aspect 显式跨 Store 状态接续 | `8ce7ef59` | `engine/src/network/break_online_aspect.h` | `break_aspect_object_migrate_state_across_stores` | `test_break_online_aspect` |
| Aspect 换级每连接 baseline | `43198d75` | `engine/src/network/break_online_aspect_replication.h` | `break_aspect_replication_force_baseline` | `test_break_online_aspect_replication` |
| 服务端武器射程上限 | `1fda992f` | `engine/src/kernel/break_kernel.h` | `break_kernel_weapon_max_distance` | `test_break_kernel_combat` |
| Projectile 服务端实际射程 | `a05c689d` | `engine/src/kernel/break_kernel_projectile.c` | `available->max_distance = weapon->max_distance;` | `test_break_kernel_projectile` |
| core_app 零冷却自动开火 | `5a68bb5c` | `engine/tests/test_core_app_remote_input.c` | `automatic_fire_disable_release_enable_does_not_repeat` | `test_core_app_remote_input` |
| core_app 权威客户端视角只读快照 | `8a7d6847` | `engine/apps/core_app/core_app_net_transport.h` | `core_app_net_transport_client_view_snapshot` | `test_core_app_net_transport` |
| 远端载具进入的权威视角目标门 | `f5f9dbbf` | `engine/apps/core_app/core_app_simulation.h` | `core_app_level_user_view_target_allows` | `test_core_app_level_users_vehicle` |
| 远端载具视线段/AABB fallback | `8f8a4270` | `engine/apps/core_app/core_app.c` | `core_app_level_user_view_segment_aabb_allows(` | `test_core_app_level_users_vehicle` |
| Cry兼容255关节容量 | `467bfb17` | `engine/src/animation/skeleton.h` | `#define SKELETON_MAX_JOINTS 255u` | `test_animation` |
| Cry兼容16层CPU动画混合容量 | `7f2f1c39` | `engine/src/animation/animation.h` | `#define ANIM_MAX_LAYERS        16` | `test_animation` |
| Cry兼容整层关节遮罩 | `b89a83e5` | `engine/src/animation/animation.h` | `anim_layer_set_all_joints_enabled` | `test_animation` |
| Cry兼容单位区间additive weight | `755268d3` | `engine/src/animation/animation.h` | `anim_layer_set_additive_weight` | `test_animation` |
| Cry兼容二值multilayer门控 | `d26b0bd0` | `engine/src/animation/animation.h` | `anim_layer_set_multilayer_disabled` | `test_animation` |
| Cry兼容线性layer blend包络 | `22fb2500` | `engine/src/animation/animation.h` | `anim_layer_fade_in` | `test_animation` |
| Cry兼容两项顺序动画队列 | `4db9474d` | `engine/src/animation/animation.h` | `anim_layer_queue_clip` | `test_animation` |

证据补充（2026-12-26）：core_app Aspect 持久身份生产启用交付行现也由 `test_core_app_network_remote_projectile_production_aspect_identity` 提供生产服务端/生产 remote 的同拓扑 BRA2 身份验收，实际学习 source/target id 1/2；既有生产 projectile 场景保留 BRA1 且身份 0/0。独立开火端只驱动战斗。这是测试证据扩展，不新增产品能力行，也不关闭下表迁移/共享 World 项。

证据补充（2026-12-26）：`ecc11c99` 为既有显式跨 handle 交付行补齐非零 automatic-encoder reset/preservation 直接探针，direct **30/30**、focused **5/5**；同槽/异槽成功和两类拒绝均覆盖，临时变异均取得预期 RED 并按原哈希恢复。这是测试证据扩展，不新增产品能力行，也不关闭自动/跨 World 迁移、多连接协调或共享 live World。

证据补充（2026-12-26）：`145858cf` 交付两个独立 Store 间的显式身份 handoff，要求同 owner、同 schema hash、不同完整 handle，并在双 Store 首次写入前完成全部校验。`d0fa9310` 与 `6954240f` 分别提供两组 AOI 和两个真实 AUTH/BRFG/TCP Session/socket 验收；direct **35/35**、replication **25/25**、Session **19/19**。仅身份连续性和 fresh baseline 已交付，值/状态迁移、自动/多连接协调、跨进程事务与共享 live World 仍开放。

证据补充（2026-12-26）：`8ce7ef59` 在身份 handoff 上交付同进程、同 owner、同 schema 的 active 状态接续，复制 active 值/长度、active mask 和 dormant，revision/record/encoder fresh；`1eeda199` 以原身份真实 socket 路径为对照，验证状态值在 baseline 前已可读、record 仍待 drain 推进。direct **39/39**、Session **20/20**，覆盖四种值类型、零长度 BYTES、dormant、不同 stride 和旧包重放。跨进程持久化、schema 转换、authority 自动同步和共享 live World 不因此关闭。

证据补充（2026-12-26）：`43198d75` 交付每连接 `break_aspect_replication_force_baseline`，只清指定连接的 ghost `baseline_sent`；`191580be` 补强拒绝原子性，`80f01bc6` 以非零旧水位接线普通 core_app 换级。首次/迟到连接仍走原 baseline，发送失败由既有 ghost 重试而不重复 force；Store、persistent id、完整 handle 和 authority revision 不变，远端 owner drain/apply 后才推进 record。direct **41/41**、replication **28/28**、Session **20/20**、core transport **191/191**，Task 2 真实生产服务端/正式 remote 组合 **6/6**，CTest 注册 **732**。`level_baselines` 只统计成功的换级 force 请求，不是送达或 apply 计数；真实 E2E 允许自主 chaser 的自然 dirty，不添加伤害或 dirty 驱动。本项不关闭自动跨 Store/跨 World 持久化、多连接协调或共享 live World。

证据补充（2026-12-26）：`1fda992f` 与 `735603c0` 交付服务端武器射程上限。描述符 `max_distance=0` 只保留旧配置的无限射程兼容，core_app 的 User/Chaser 显式配置 2000；较小客户端值不放大，较大值封顶而不作为协议错误拒绝。Session 在分支前收窄并有-origin 方向断言，kernel 在 hit provider 前独立封顶，两层测试不能互相替代。projectile 只验证收窄后的瞄准方向，实际飞行仍由既有服务端 speed/lifetime 权威控制，不交付逐武器 projectile 飞行距离。最终 weapons **32/32**、combat **12/12**、Session **59/59**、core_app combat **35/35**，八项组合 **8/8 PASS（24.04 秒）**，CTest 注册 **732**。本项不表示通用 BRCF 相机/真实 muzzle、完整 BRCF parity 或完整 CryENGINE parity 已交付。

证据补充（2026-12-26）：上一段 projectile 边界由 `a05c689d` 与 `59f71405` 收窄。实际 `shot.fire.weapon_id` 的注册射程被复制到私有 slot，advance 在 deadline 后按含继承速度的实际段长累计；raw length 达到 remaining 时同步收窄 raycast/candidate，provider 前不改 slot，provider/伤害失败不提交位置或累计。边界内 IMPACT/BLOCKED 优先，MISS 到边界才 EXPIRED 且不计 advanced；0 保留旧无限射程。公共 launch/view/API、wire、registry、Snowflake、CLI 和 CTest 均未新增。真实 Session 以 lifetime=100、speed=10、射程 0.05、dt=0.5 区分射程与寿命到期；最终 projectile **36/36**、Session **60/60**、core_app combat **35/35**，七项组合两轮 **7/7（26.57/23.73 秒）**，CTest 注册 **732**。本项不交付新弹道模型、客户端预测或完整 BRCF/CryENGINE parity。

证据补充（2026-12-27）：`3ce681bc` 提供快照自动调度，`5a68bb5c` 修复跨 automatic 开关的 ActionMap held 跟踪并作为本行锚定提交，`5ae7bb32` 完成正式 remote CLI/生产接线。默认 off，每接受快照最多一个 edge 或 repeat slot，复用既有 FIFO/SHOT ACK/compaction；repeat 满槽只计 backpressure。真实动态 World、固定零冷却 hitscan 回路以 tick 55 瞄准、60 press、65 release、400 quit 生成 tick 60–64 的 **edge=1 + repeat=4**，auto **5 SHOT/5 DAMAGE** 对默认 **1/1**，sent=ACK 分别 5/1，pending/backpressure=0。已排队 slot 可在 release 后发送，同批 `view_tick` 可相同、不得回退，release 不产生新 repeat。Task 1 实现者 direct **36/36**，Task 2 实现者 focused **5/5**，主会话交接复跑 focused **5/5** 与 CTest 总数 **733**。Task 3 实测完整 **733 = 729 PASS + 4 既有 SKIP + 0 FAIL**、独立 fuzz **37/37**、七项合同 **7/7**，默认全部目标和 **30** 个 fuzz targets 构建成功；纯库 TSan **1/1**。ASan+UBSan+LSan 注册选择器实际 **1/1**，driver 三个直接自检另通过且无诊断；该 driver 未 `add_test`，不写成 2/2。最终 HEAD archive/clean 收据见 Task 3 report。通用非零冷却、武器协商、完整 ActionMap、真实 muzzle、共享 live World、QNX、`#326` 和完整 parity 仍开放。

证据补充（2026-12-27）：`8a7d6847` 交付 core_app 权威客户端视角只读快照，`d98516f4` 通过同一查询在真实生产 server + 正式 remote 回路追加 `network_authoritative_view`。快照仅在当前 slot 成功且实际写入的 authority merge 后读取 `world_authoritative` 组件 19/20；0/0 合法，diagnostic 未 tick 不影响，open/close/rebaseline 与 session/level 查询门共同隔离旧代，yaw 使用低 16 位。Task 1 最终 direct **194/194**、focused **2/2**，Task 2 focused **4/4**，主会话复跑相同且 CTest **733**。真实事件精确为 `slot=0 session=1 level=1 yaw=4294904776 pitch=3126 direction=0.272432,0.295235,0.915760`，旧 sent/merged/raw landed 断言均保留。Task 1 的“仅删 close/rebaseline memset、保留查询门”变异实测 **194/194 GREEN**，是等价变异；对应复合门+清理变异分别 RED，最终源码核查确认清理存在，不宣称单变异 RED。本项不把合并视角用于 BRCF、通用交互/LOS 或共享 live World，下表原开放行保留。Task 3 Step 1 合同-only RED 为 **76 rows + 1 finding**；同步文档后树半 **77 delivered + 14 open + 32 kept、9 documents、0 findings**，Git 半 **77 rows、0 findings**。Task 3 实测 ASan+UBSan+LSan **2/2**、TSan **1/1** 且无诊断，默认全部目标与 **30** 个 fuzz targets 构建成功，完整 **733 = 729 PASS + 4 既有 SKIP + 0 FAIL（722.17 秒）**，fuzz **37/37**，七项合同首轮 **7/7**。无 `.git` archive 的 `core_app` 构建成功且 compat/config 注册为 0；同 SHA 短路径 clean checkout 的 compat/config **2/2 PASS**。最终文档 HEAD 合同复验与 SHA 见 Task 3 report。

证据补充（2026-12-27）：`ff666dd2` 让 view 与 interact 在同一服务端应用 tick 进入 applied intent，`f5f9dbbf` 将该数据用于现有唯一载具的远端进入。Cry v3.1.2 `CInteractor` 的 `"p"` 查询提供严格 `dotToItem > bestDotResult` 参考；Break 保留原 3 m 水平 reach、人物 +0.25Y 眼位和权威 chassis 目标，只接受归一化三维 **dot > 0.8**。REQUIRED/no-VALID、缺 applied intent 和非法方向 fail-closed，flags=0 保留 legacy；local enter、exit、驾驶与 session leave 不变。旧 7/8 字段录像继续兼容，新 12 字段以三个 u32 保存 f32 bits，replay 不重查网络。真实 server/正式 remote/TLS/AUTH-v2 保留 legacy/view 对照与 record→replay 完整事件一致；离线 tick 60 从 +X（dot 约 -0.332）修为 +Z（约 0.913），正式 remote 首次鼠标为 0.1，事件期望未放宽。`d4d4021f` 的 supervisor 已实测内层超时、STOP 外层 SIGKILL 与 CTest 硬超时清理；非 Linux PDEATHSIG 和 `select` 计时未实测。本项不交付完整 Interactor、多候选、AABB/fallback、物理 LOS 或 BRCF 视角约束，下表原“交互与视线”开放行保留。Step 1 合同-only RED 实测 **77 rows + 1 finding**；同步文档后树半 **78 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **78 rows + 0 findings**。Task 4 实测 ASan+UBSan+LSan **4/4**，默认全部目标与 **30** 个 fuzz targets 构建成功，完整 **734 = 730 PASS + 4 既有 SKIP + 0 FAIL（732.22 秒）**，fuzz **37/37**，首轮七项合同 **7/7**。TSan transport **PASS**，runtime 因 Clang 23.1.6 TSan 自身 Lua `longjmp` interceptor CHECK 阻断，实际为 **1 PASS + 1 FAIL / 2**，不写成 2/2；完整诊断与文档补录后合同、archive/clean 收据见 Task 4 report。

证据补充（2026-12-27）：Task 1 `576f0ed7` 交付旋转 chassis 世界 AABB 与线段/AABB 纯几何，真实生产 Task 2 `8f8a4270` 将 fallback 接入唯一 chassis 的 remote enter。世界盒使用完整 orientation；六轴 SAT 由三个盒轴和三个叉积轴组成，严格 `>` 分离使面/边/角接触与内部起点相交，精确空盒、反向 bounds、NaN/Inf 和非法中间值失败。生产顺序为 **reach → 中心 dot → box**：dot winner 直接放行，只有其失败且 intent 精确为 REQUIRED|VALID 才查询世界盒和视线段；legacy/no-VALID 不进入 fallback，local enter、exit、驾驶、session leave 和物理不变。fixture bits **3210656048 1050693244 1052966569** 的中心 dot **0.710799**、盒内目标距离 **1.837998**，证明 tick60 是 box 而非 dot；tick1=0、enter60=1、exit70=1、enter80=0、enter90=1、100 条数据、101 quit 和 legacy 五事件不变。Task 1 四类几何变异与 Task 2 五类生产变异均 RED 后恢复；逐任务审查通过，主会话复跑 Task 1/Task 2 focused **5/5** 和注册总数 **734**。本项不交付完整 Interactor、多候选、物理 LOS、OBB/render bounds 或 BRCF 视角约束，下表原“交互与视线”开放行保留。Task 3 合同-only RED 实测 exit 1，唯一 finding 为缺本交付行，输出 **78 delivered + 14 open + 32 kept + 9 documents + 1 finding**；同步六份文档后树半 **79 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git 半 **79 rows + 0 findings**。Task 3 实测 Clang **23.1.6** ASan+UBSan+显式 LSan focused **5/5 PASS（16.49 秒）**，默认全部目标与 **30** 个 fuzz targets 构建成功，完整 **734 = 730 PASS + 4 既有 SKIP + 0 FAIL（713.39 秒）**，fuzz **37/37 PASS（6.98 秒）**，首轮七项合同 **7/7 PASS（189.46 秒）**。TSan vehicle/transport **PASS**，runtime 因同一既有 Lua `longjmp` interceptor CHECK 工具阻断，实际 **2 PASS + 1 工具 FAIL / 3（11.08 秒）**，不写成 3/3 或 race-free。文档补录后合同、最终 HEAD archive/clean 和精确 SHA 见 Task 3 report。

证据补充（2026-12-28）：Task 1 `26b423d2` 先迁移GPU双姿态布局，`9951d5ae` 修复测试fixture；最终生产 `467bfb17` 交付 **Cry兼容255关节容量**，`370a8600` 补强glTF源Scene保留断言，Task 3 `17bd6ff7` 增加真实joint254 GPU对照。旧0–63逐关节选择缺口早已由0–127 API关闭，本项把 `SKELETON_MAX_JOINTS` 统一扩为255，有效索引0–254；`ANIM_BLEND_MAX_BONES`/`LOD_SKIN_MAX_JOINTS` 使用同一容量，公开定长struct调用方必须整体重编译，旧C源API、8层、64 channels、旧mask与低关节golden不变。BANM/BSCN接受255/254并拒绝256/255；glTF保留源Scene计数、告警、Skeleton截断255和顶点索引clamp254，256-joint用例在截断前明确检查 `joint_count=256` 与 `joint_parents[255]=UINT32_MAX`。

证据补充（2026-12-28）：每GPU slot为 **32640 bytes**，previous byte offset **16320**、texel base **1020**；12个skinned shader及测试fixture同步，无旧previous 512或临时GPU常量。真实 **Intel/Mesa OpenGL 4.6** joint254 current/previous/MRT/LOD fade通过，Vulkan、D3D12、Metal **NOT RUN**。Task 4合同-only RED实测exit 1、唯一finding为缺本行，输出 **79 delivered + 14 open + 32 kept + 9 documents + 1 finding**；同步七份文档后树半 **80 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **80 rows + 0 findings**。ASan+UBSan+显式LSan最终 **6/6 PASS（26.53秒）**，TSan五项CPU **5/5 PASS（12.83秒）**；ASan首轮外部 `libEGL_nvidia.so` 6509-byte/135-allocation LSan阻断已保留原始与慢速回溯诊断，最终仅复用既有NVIDIA模块suppression且未关闭LSan。默认全部目标与30个fuzz targets构建成功，完整 **734 = 730 PASS + 4 既有 SKIP + 0 FAIL（716.28秒）**，独立fuzz **37/37 PASS（6.77秒）**，首轮七项合同 **7/7 PASS（181.32秒）**。16 virtual layers、255以上关节、完整CryAnimation、多平台真实GPU、QNX、`#326` 和完整CryENGINE parity保持开放；文档补录后合同复验、whole-branch审查与最终HEAD archive/clean精确SHA见Task 4 report。

合并树证据补充（2026-12-28）：`d740c49a` 在主工作树Vulkan构建上实际执行joint254，Intel UHD设备、`skinned_vk.vert` 和 `FORWARD_MRT+LOD_FADE` 三次submit/drain/readback均成功；current 3844项像素覆盖、previous/MRT 896个像素各2个速度分量、LOD fade 7688项dither检查全部匹配，Vulkan **PASS**。这不改变分支阶段NOT RUN历史；D3D12、Metal仍 **NOT RUN**。

证据补充（2026-12-28）：`7f2f1c39` 的16层CPU混合容量完成Task 3本地门禁。Clang **23.1.6** ASan+UBSan+显式LSan focused **4/4 PASS（0.11秒）**、TSan **2/2 PASS（0.03秒）**，无sanitizer诊断且未关闭LSan；默认全部目标和原30个 `fuzz_` 目标构建成功。未过滤CTest **703 registered = 699 executed PASS + 4个既有条件SKIP + 0 FAIL（720.14秒）**，新增注册 **0**；四个SKIP为D3D12依赖门及三个core_app NM能力合同。独立fuzz首轮因 `test_core_app_checkpoint_mutator` 有 `fuzz` 标签但未列入显式构建清单，实际为 **36 PASS + 1 Not Run / 37（6.71秒）**，未写成37/37。`43c7d09064f89b148da89dd8d49968f36b832581` 仅修正plan/brief清单，补建该目标后完整fuzz复跑 **37/37 PASS（6.65秒）**，七项合同 **7/7 PASS（199.43秒）**。每层FIFO/多动画队列、完整virtual-layer调度、255以上关节、多平台真实GPU、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放，长期goal不complete。

推送与远端证据补充（2026-12-28）：最终HEAD `aed5126858cce3d62ebb1958301965f3caac09c4` 普通推送并与 `ls-remote` 核对一致，合并结果focused+七项合同 **11/11 PASS（203.39秒）**；最终HEAD archive `core_app` 构建成功、所选合同注册0，clean clone compat/config **2/2 PASS（196.77秒）**。主CI `52160200149` 为 `completed/failure`，精确 **22 success + 3 skipped + 3 cancelled + 0 failure job**；Windows Clang headless `161291098071` 的测试步骤中途取消，macOS Snowflake `161291098124` 与Metal `161291098159` 零步骤取消，相关完整验收不得计PASS。Windows D3D12 `52160200334` 和Proton `52162617958` 成功，实际合同/收据步骤完成，但不冒充16层实机GPU验收；该SHA未触发QUIC。FIFO、多动画队列、完整virtual-layer调度、QNX、`#326` 和完整CryENGINE parity保持开放。

证据补充（2026-12-28）：`b89a83e5ef2ac826dcdfc9f9e6f8bf77b05fc333` 交付 `bool anim_layer_set_all_joints_enabled(AnimBlendState *state, u32 layer, u8 value)`。有效层 **0–15** 返回 `true`，0/1/2/3按最低位写为0/1/0/1；只写当前 `bone_count` 个关节，容量有效索引 **0–254**，空骨架成功且状态不变，较小状态尾部保留。NULL或非法层返回 `false` 且完整状态原子不变。公开struct布局不变，整层位与旧mask逻辑与并隔离其他层；真实姿态验证层15禁用后关节0/63/64/254为0/0/0/0，启用后为4/6/8/10，旧mask仅选bit 0时为4/0/8/10，层14关节1保持12。Task 1 focused **4/4**、direct **58/58**；Task 2六项安全变异均RED并精确恢复，恢复后再次为 **4/4** 与 **58/58**。合同-only RED实际exit 1，唯一finding为缺本交付行，输出 **81 delivered + 14 open + 32 kept + 9 documents + 1 finding**；同步八份当前文档后树半 **82 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **82 rows + 0 findings**，`git diff --check` 通过。每层FIFO、多动画队列、额外Cry权重、动态参考差分和完整CryAnimation/CryENGINE parity继续开放。

证据补充（2026-12-28）：Task 3本地验证使用Clang **23.1.6**。ASan+UBSan+显式LSan focused **4/4 PASS（0.11秒）**、TSan **2/2 PASS（0.03秒）**，无sanitizer诊断且未关闭LSan；默认全部目标构建成功（**82.50秒**），独立fuzz树含 `test_core_app_checkpoint_mutator` 的31个显式目标构建成功（**29.18秒**）。未过滤CTest **703 registered = 699 executed PASS + 4个既有条件SKIP + 0 FAIL（723.31秒）**，四个SKIP为D3D12依赖门及三个core_app NM能力合同，不计执行PASS。独立fuzz **37/37 PASS（7.36秒）**，七项合同 **7/7 PASS（201.57秒）**。完整命令、取消片段和最终HEAD archive/clean收据见本切片Task 3 report。每层FIFO、多动画队列、额外Cry权重、完整virtual-layer调度、动态参考差分、255以上关节、多平台真实GPU、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放，长期goal不complete。

整层遮罩推送与远端证据补充（2026-12-28）：最终HEAD `df9aa6e217916e3f2f2fdccef10a87f11dad21ee` 普通推送并核对 `ls-remote`，合并focused+七项合同 **11/11 PASS（202.63秒）**；最终HEAD archive `core_app` 构建成功、所选合同注册0，clean nested-`r` compat/config **2/2 PASS（198.52秒）**。主CI `52172027838` 为 `completed/failure`，精确 **22 success + 3 skipped + 3 cancelled + 0 failure job**；macOS Snowflake `161329129797`、iOS Simulator `161329129980` 和Metal `161329129986` 均零步骤取消，相关验收NOT RUN。Windows D3D12 `52172027739` 与Proton `52174301923` 成功且合同/收据步骤实际完成，但不冒充整层遮罩实机GPU验收；该SHA未触发QUIC。FIFO、多动画队列、完整virtual-layer调度、QNX、`#326` 和完整CryENGINE parity保持开放。

证据补充（2026-12-28）：`755268d38ac79bea4b4ea2bd71cd4f300c4839bf` 交付每层独立 `f32 additive_weight` 与 `anim_layer_set_additive_weight`，仅接受有限 **[0,1]**，非法输入完整状态原子不变，有效调用只写目标层。层0默认 **0** 且不乘，层1–15默认 **1**，override/additive使用clamp后weight与该字段的乘积；真实手算姿态 **4.5/5**、crossfade **1.5/2**，play/stop保持0.25。公开定长struct须整体重编译，默认旧行为和两个golden哈希不变。Task 1 focused **4/4**、direct **61/61**；Task 2七类变异（第4类override-only/additive-only双向）均RED并精确恢复，恢复后再次为 **4/4** 与 **61/61**。合同-only RED实际exit 1，唯一finding为缺本交付行，输出 **82 delivered + 14 open + 32 kept + 9 documents + 1 finding**；同步八份当前文档后树半 **83 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **83 rows + 0 findings**，`git diff --check` 通过。**原始越界/NaN/±Inf数值parity、每层FIFO/多动画队列、完整五因子权重链（含全局multilayer、动态blending和transition）、动态参考差分和完整CryAnimation/CryENGINE parity**继续开放。

Task 3本地验证证据补充（2026-12-28）：Clang **23.1.6** ASan+UBSan+显式LSan **4/4 PASS（0.11秒）**、TSan **2/2 PASS（0.03秒）**，无sanitizer诊断且未关闭LSan。默认全部目标构建成功（**80.62秒**），brief全部31个显式fuzz相关目标构建成功（**28.09秒**）；未过滤CTest **703 registered = 699 executed PASS + 4个既有条件SKIP + 0 FAIL（722.05秒）**，独立fuzz **37/37 PASS（6.92秒）**，七项合同 **7/7 PASS（200.43秒）**。四个SKIP仍为D3D12依赖门及三个core_app NM能力合同，不计执行PASS。whole-branch自审未发现Critical/Important/Minor，未保留生产或功能测试改动。最终tree/Git台账、source encoding、diff、文档提交和精确HEAD archive/clean实际结果见 `.superpowers/sdd/2026-12-28-animation-additive-weight/task-3-report.md`，未执行结果不预写。原始数值parity、FIFO、多动画队列、完整五因子权重链、动态参考差分、255以上关节、多平台真实GPU、QNX、`#326` 和完整CryAnimation/CryENGINE parity保持开放，长期goal不complete。

Additive weight推送与远端证据补充（2026-12-28）：最终HEAD `9f2a3fd41205b94e14f6e795264f6ec1c6adaf94` 普通推送并核对 `ls-remote`，合并focused+七项合同 **11/11 PASS（202.27秒）**；最终HEAD archive `core_app` 构建成功、所选合同注册0，clean nested-`r` compat/config **2/2 PASS（196.28秒）**。主CI `52185768791` 为 `completed/success`，精确 **25 success + 3 skipped + 0 cancelled + 0 failure**；Windows D3D12 `52185768740` 和Proton `52187260811` 成功且合同/收据步骤实际完成。macOS Snowflake `161373576153` 虽success，但Snowflake checkout/build/socket/identity/fuzz步骤全skipped，远端Snowflake仍NOT RUN；Metal/iOS构建合同成功不冒充additive weight专用真实GPU验收，该SHA未触发QUIC。原始越界数值、完整五因子权重链、FIFO/多动画队列、QNX、`#326` 和完整CryENGINE parity保持开放。

证据补充（2026-12-28）：`d26b0bd0afc668cc51838cf957cd37d9f68bda46` 交付每层 `bool disable_multilayer` 与 `anim_layer_set_multilayer_disabled`。全部层默认false，有效层0–15只写目标层，NULL或非法层原子失败；只有层0 flag在additive-weight乘法后屏蔽层1–15，基础层保留，其他层flag隔离。真实override **5→4→5**、additive **6→4→6**，play重置目标flag，stop/crossfade保持，crossfade中点/完成后 **6/8**。公开定长struct须整体重编译，默认行为和两个旧golden不变。Task 1 focused **4/4**、direct **64/64**；Task 2八类变异（第4类双向）均RED并精确恢复，恢复后再次为 **4/4** 与 **64/64**。默认true孤立变异中两个旧golden均未RED：blending golden经 `anim_layer_play` 重置flag而保持GREEN；IK golden直接调用 `anim_ik_two_bone`，不执行 `AnimBlendState` 求值，因此也保持GREEN，未伪记为golden RED。合同-only RED实际exit 1，唯一finding为缺本交付行，输出 **83 delivered + 14 open + 32 kept + 9 documents + 1 finding**；同步八份当前文档后树半 **84 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **84 rows + 0 findings**，`git diff --check` 通过。多基础动画分数汇总、from/to独立flags、任意浮点multilayer、动态blending、transition/FIFO与多动画队列、动态参考差分和完整CryAnimation/CryENGINE parity继续开放。

Task 3本地验证证据补充（2026-12-28）：Clang **23.1.6** ASan+UBSan+显式LSan **4/4 PASS（0.11秒）**、TSan **2/2 PASS（0.03秒）**，无sanitizer诊断且未关闭LSan；ASan/TSan配置分别 **4.79/4.78秒**、目标构建分别 **19.38/0.96秒**。默认全部目标构建成功（**82.60秒**），独立fuzz树配置 **4.45秒**、brief全部31个显式目标构建成功（**29.22秒**）。未过滤CTest **703 registered = 699 executed PASS + 4个既有条件SKIP + 0 FAIL（723.92秒）**，独立fuzz **37/37 PASS（7.38秒）**，七项合同 **7/7 PASS（203.65秒）**，其中compat **50.21秒**、config **203.64秒**。四个SKIP仍为D3D12依赖门及三个core_app NM能力合同，不计执行PASS；仅见既有Lua `tmpnam`链接警告。本地自审未发现新的Critical/Important，Task 2已登记的golden-explanation Minor按控制器要求defer到最终review fix wave，本次未保留生产或功能测试改动。最终tree/Git台账、source encoding、diff、文档提交和精确HEAD archive/clean实际结果见 `.superpowers/sdd/2026-12-28-animation-multilayer-gate/task-3-report.md`，未执行结果不预写。多基础动画分数汇总、from/to独立flags、任意浮点multilayer、动态blending、transition/FIFO与多动画队列、动态参考差分、QNX、`#326` 和完整CryAnimation/CryENGINE parity保持开放，长期goal不complete。

Multilayer门控推送与远端证据补充（2026-12-28）：最终HEAD `4bedd9821a7a4062012a66903448824dfeabeff0` 普通推送并核对 `ls-remote`，合并focused+七项合同 **11/11 PASS（203.39秒）**；最终HEAD七项合同 **7/7（186.42秒）**，archive `core_app` 构建成功、所选合同注册0，clean nested-`r` compat/config **2/2 PASS（188.74秒）**。主CI `52200351187` 为 `completed/failure`，精确 **22 success + 3 skipped + 3 cancelled + 0 failure job**；macOS Cocoa+MoltenVK `161420468497`、Snowflake `161420468566` 和iOS `161420468635` 均零步骤取消，相关验收NOT RUN。Windows D3D12 `52200351222` 与Proton `52202694348` 成功且合同/收据步骤实际完成，但不冒充multilayer门控专用真实GPU验收；该SHA未触发QUIC。分数汇总、from/to独立flags、动态blending、transition/FIFO、QNX、`#326` 和完整CryENGINE parity保持开放。

证据补充（2026-12-28）：`22fb25004f305dd0b4896a2621d5633b3bb0a5e2` 交付层1–15的独立 `layer_blend`/`layer_blend_time` 与 `anim_layer_fade_in`/`anim_layer_fade_out`。NULL、层0/16+、负duration、NaN和±Inf在写入前原子拒绝；fade-in复用play并恢复先前blend，fade-out只清active，到零当帧继续采样，后续帧冻结clip time。求值以 `max(duration,0.00001)` 计算active方向 `±dt/time` 并clamp **[0,1]**，零duration在dt=0不变、正dt到端点。手算覆盖fade-in **4/5/6/8**、fade-out **7/6**、中途恢复 **0.75/7**、clip-crossfade **9.25→4** 和零duration additive **6→4**。layer/additive weight后乘layer blend再经multilayer门控，override/additive共用，层0不更新也不乘包络。旧play/stop、fresh crossfade和locomotion显式迁移为即时1/0与time=0；公开定长struct调用方必须整体重编译，默认行为和两个旧golden不变。

Task 2九类变异（第7类override-only/additive-only双向，第8类play、fresh-crossfade、locomotion分别）均RED并精确恢复，恢复后focused **4/4 PASS**、直接animation **68/68**、locomotion **8/8**。合同-only RED实际exit 1，唯一finding为缺本交付行，输出 **84 delivered + 14 open + 32 kept + 9 documents + 1 finding**；同步八份当前文档后树半 **85 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **85 rows + 0 findings**，`git diff --check` 通过。本Task 2未运行完整CTest、sanitizer、fuzz、archive或远端验收。**基础层fade、负duration、per-animation transition、多动画FIFO与到零队列移除、动态参考差分和完整CryAnimation/CryENGINE parity**继续开放。

Task 3本地验证证据补充（2026-12-28）：Clang **23.1.6** ASan+UBSan+显式LSan **4/4 PASS（0.11秒）**、TSan **2/2 PASS（0.03秒）**，无sanitizer诊断且未关闭LSan；ASan/TSan配置分别 **5.76/5.93秒**、目标构建分别 **19.26/0.93秒**。默认全部目标构建成功（**80.55秒**），独立fuzz树配置 **5.63秒**、brief全部31个显式目标构建成功（**28.49秒**）。未过滤CTest **703 registered = 699 executed PASS + 4个既有条件SKIP + 0 FAIL（724.63秒）**，独立fuzz **37/37 PASS（7.06秒）**，七项合同 **7/7 PASS（181.98秒）**，其中compat **50.58秒**、config **181.97秒**。四个SKIP仍为D3D12依赖门及三个core_app NM能力合同，不计执行PASS；仅见既有Lua `tmpnam`链接警告。whole-branch自审未发现Critical/Important/Minor，未保留生产或功能测试改动。最终tree/Git台账、source encoding、diff、文档提交和精确HEAD archive/clean实际结果见 `.superpowers/sdd/2026-12-28-animation-layer-blend-envelope/task-3-report.md`，未执行结果不预写。**基础层fade、负duration、per-animation transition、多动画FIFO与到零队列移除、动态参考差分、QNX、`#326` 和完整CryAnimation/CryENGINE parity**保持开放，长期goal不complete。

Layer blend包络推送与远端证据补充（2026-12-28）：最终HEAD `cfd19fb29a3aae1c768ae69c6a1b09f94a13ba7e` 普通推送并核对 `ls-remote`，合并focused+七项合同 **11/11 PASS（179.78秒）**；最终HEAD archive `core_app` 构建成功、所选合同注册0，clean nested-`r` compat/config **2/2 PASS（191.58秒）**。主CI `52213940193` 为 `completed/failure`，精确 **22 success + 3 skipped + 3 cancelled + 0 failure job**；macOS Cocoa+MoltenVK `161464047071`、iOS `161464047112` 和Snowflake `161464047118` 均零步骤取消，相关验收NOT RUN。Windows D3D12 `52213940114` 与Proton `52215906715` 成功且合同/收据步骤实际完成，但不冒充layer blend专用真实GPU验收；该SHA未触发QUIC。基础层fade、负duration、transition/FIFO、QNX、`#326` 和完整CryENGINE parity保持开放。

证据补充（2026-12-28）：`4db9474d6242617b9db76bea57bd7e3c7329f10d` 交付每层当前clip加一个待播clip及 `anim_layer_queue_clip`/`anim_layer_queue_count`。有效层0–15的当前项按 `active || weight>0` 判定，count只报告0/1/2；空层首次入队立即play，第二次保存clip/speed/loop，第三次原子拒绝。looping保持待播项；非循环到尾先交付旧事件、旧采样和混合，再完成全局fade-done，最后推进到time=0的新项，新姿态下次求值可见。fade-out到零有待播项则推进，无待播项则weight/count归零且后续旧time冻结。play/stop清待播项，fade-in/fade-out/crossfade保留，locomotion清除层对；公开定长struct调用方必须整体重编译，默认旧行为和两个旧golden不变。

Task 2九类变异均RED并精确恢复，恢复后focused **4/4 PASS**、直接animation **72/72**、locomotion **9/9**。合同-only RED实际exit 1，唯一finding为缺本交付行，输出 **85 delivered + 14 open + 32 kept + 9 documents + 1 finding**；同步八份当前文档后树半 **86 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **86 rows + 0 findings**，`git diff --check` 通过。本Task 2的验证范围仅限上述focused、变异与合同；完整CTest、sanitizer、fuzz、archive及远端验收由后续Task 3执行并记录。**八项活动队列容量、同时活动多动画、delay/repeat/start-after flags、独立per-animation transition、deferred queue、动态参考差分和完整CryAnimation/CryENGINE parity**继续开放。

Task 3本地验证证据补充（2026-12-28）：Clang **23.1.6** ASan+UBSan+显式LSan **4/4 PASS（0.11秒）**、TSan **2/2 PASS（0.03秒）**，无sanitizer诊断且未关闭LSan；ASan/TSan配置分别 **5.85/5.38秒**、目标构建分别 **19.46/0.94秒**。默认全部目标构建成功（**81.11秒**），独立fuzz树配置 **5.91秒**、brief全部31个显式目标构建成功（**28.35秒**）。未过滤CTest **703 registered = 699 executed PASS + 4个既有条件SKIP + 0 FAIL（725.15秒）**，独立fuzz **37/37 PASS（7.05秒）**，七项合同 **7/7 PASS（202.25秒）**，其中compat **50.15秒**、config **202.24秒**。四个SKIP仍为D3D12依赖门及三个core_app NM能力合同，不计执行PASS；仅见既有Lua `tmpnam`链接警告。whole-branch自审未发现Critical/Important/Minor，未保留生产或功能测试改动。提交前树半 **86 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **86 rows + 0 findings**，source encoding **5411 files PASS**，`git diff --check`通过。文档提交和精确HEAD archive/clean实际结果由随后推送收据补录，未执行结果不预写。**八项活动队列容量、同时活动多动画、delay/repeat/start-after flags、独立per-animation transition、deferred queue、动态参考差分、QNX、`#326` 和完整CryAnimation/CryENGINE parity**保持开放，长期goal不complete。

生命周期终审修复证据补充（2026-12-28）：后续final review取代上述阶段性无发现自审。**Important 1**为非循环到尾未要求active，导致长fade-out在旧clip到尾时提前推进；现active到尾才推进，inactive fade-out等待blend到零。**Important 2**为no-pose/zero-weight提前continue绕过无姿态weight清理与待播推进/完成处理；现无待播项保留旧零weight跳过，有待播项继续时间/事件路径并只跳过不可见采样。**Minor**为promoted-state覆盖不足，现直接断言queued speed/loop、正weight/additive-weight保留、multilayer-disable重置、time=0及后续计时。六项回归先行，旧生产实际 **74 PASS + 4 FAIL / 78**，四个生命周期用例RED，looping-fade与promoted-state控制GREEN；`9e5120660cf0106681afd8d70fa6b00cd5eea783` 修复后focused **4/4**、animation **78/78**、locomotion **9/9**，公开C++20/core_app与旧golden保持通过。scoped re-review确认三项全部ADDRESSED、无新增Critical/Important/Minor，复审clean；本轮默认树直接复跑同为 **78/78 + 9/9**。

生命周期修复fresh Task 3证据补充（2026-12-28）：以下全部在 `9e512066` 重新执行，未复用pre-fix结果。ASan+UBSan+显式LSan **4/4 PASS（0.11秒）**，配置/构建 **1.63/8.37秒**；TSan **2/2 PASS（0.04秒）**，配置/构建 **1.55/0.74秒**，无诊断且未关闭LSan。默认全部目标构建 **PASS（5.45秒）**；未过滤CTest **703 registered = 699 executed PASS + 4个既有条件SKIP + 0 FAIL（707.07秒）**，SKIP仍为D3D12依赖门和三个core_app NM能力合同。独立fuzz树配置/31个显式目标构建 **1.52/9.38秒**，fuzz **37/37 PASS（6.92秒）**；七项合同 **7/7 PASS（202.23秒）**，compat **50.43秒**、config **202.23秒**。仅见既有Lua `tmpnam`链接警告。提交前树半 **86 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **86 rows + 0 findings**，source encoding **5411 files PASS**，`git diff --check`通过；文档提交及精确HEAD archive/clean实际结果由随后推送收据补录，未执行结果不预写。**八项活动队列容量、同时活动多动画、delay/repeat/start-after flags、独立per-animation transition、deferred queue、动态参考差分、QNX、`#326` 和完整CryAnimation/CryENGINE parity**保持开放，长期goal不complete。

两项队列推送与远端证据补充（2026-12-28）：生产 `4db9474d6242617b9db76bea57bd7e3c7329f10d`、生命周期修复 `9e5120660cf0106681afd8d70fa6b00cd5eea783` 和最终交付 `721ea17a68a9c16cdbac4feb9bccbc0002fd2830` 已普通推送并核对 `ls-remote`，合并focused+七项合同 **11/11 PASS（189.08秒）**。最终修复后animation **78/78**、locomotion **9/9**、ASan+UBSan+显式LSan **4/4**、TSan **2/2**、普通 **703 = 699 PASS + 4既有SKIP + 0 FAIL（707.07秒）**、fuzz **37/37**、七项合同 **7/7（202.23秒）**。最终HEAD archive `core_app` 构建成功、compat/config注册0；同HEAD clean nested-`r` compat/config **2/2 PASS（182.76秒）**。主CI `52232968566` 为 `completed/success`，精确 **25 success + 3 skipped + 0 cancelled + 0 failure**；Windows D3D12 `52232968642` 与Proton `52235464559` 成功且WARP/合同/Proton-vkd3d收据步骤实际执行，但不冒充两项队列专用真实GPU验收。macOS Snowflake实际构建/socket/identity/fuzz步骤均skipped，Snowflake **NOT RUN**；该SHA未触发QUIC，QUIC **NOT RUN**。八项容量、同时活动动画、复杂flags、独立transition、deferred queue、动态参考差分、真实GPU、QNX、`#326` 和完整CryENGINE parity保持开放，长期goal不complete。

## 仍开放

| 能力 | 文档中的位置 |
|---|---|
| editor 的 aspect 接线 | `docs/design/ecs_snapshot_replication_aoi.md:241`、`docs/design/online_session_network.md:156`、`:169` |
| 权威 simulation 合并 | `docs/design/ecs_snapshot_replication_aoi.md:278`、`:287`、`docs/cross_engine/missing_capabilities.md:81`、`:1375` |
| 完整资产链 | `docs/design/ecs_snapshot_replication_aoi.md:241`、`docs/design/online_session_network.md:156`、`docs/cross_engine/missing_capabilities.md:315` |
| `break_aoi` 网格接入 `core_app`（有意不接） | `docs/cross_engine/missing_capabilities.md:97`、`:316`、`docs/design/runtime_world_aoi_integration.md:234` |
| 远端 trigger 的通用 Flow 目标映射、完整物品实体拾取与表现、chaser 的交互，用户间碰撞、渲染与存档 | `docs/Implementation_Status.md:15618`、`docs/cross_engine/missing_capabilities.md:1463`、`docs/design/core_app_integration.md:3497` |
| 跨机、公网与实体平台验收 | `docs/design/online_session_network.md:827` |
| 多副本目录服务与跨实例状态交接 | `docs/cross_engine/missing_capabilities.md:1511`、`:1514` |
| 对端语音真实听测与声卡验收 | `docs/cross_engine/missing_capabilities.md:208`、`:538` |
| 服务端读取合并的视角组件 19/20（交互与视线） | `docs/design/ecs_snapshot_replication_aoi.md:750` |
| 梯子、抓重物与趴下圆柱限制 | `docs/design/ecs_snapshot_replication_aoi.md:763` |
| break_aoi_compute 输出到 BreakNetEntityScope 的组装（有意不接 core_app） | `docs/cross_engine/missing_capabilities.md:82` |
| wire schema negotiation | `docs/design/runtime_network.md:96`、`:307`、`docs/design/runtime_message_model.md:249`、`:306` |
| Aspect 自动跨 Store/跨 World 持久化与共享 live World 仍开放 | `docs/cross_engine/missing_capabilities.md:81` |
| 通用 epoch reclamation 与 worker cancellation | `docs/design/runtime_network.md:312`、`docs/design/runtime_message_model.md:305` |

## 保持原文的过时语句

| 位置 | 过时语句 | 引用它的行 |
|---|---|---|
| `docs/design/ecs_snapshot_replication_aoi.md:3` | `formal runtime/session integration is a separate boundary` | `docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:71` | `Publication is not yet a separate mutex-protected current-snapshot service` | `docs/design/runtime_hot_reload.md:245`（`61-72`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:90`（`43-72`）、`docs/design/runtime_security.md:93`（`7-18,45-78`） |
| `docs/design/ecs_snapshot_replication_aoi.md:147` | `The focused API has no timeout or eviction policy` | `docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:153` | `formal runtime/session publication integration` | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:154` | `Wire schema/tick fields` | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:156` | `client prediction/rollback` | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:157` | `Real Snowflake registration/socket send integration` | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:158` | `security/authentication` | `docs/design/runtime_hot_reload.md:36`（`5-20,148-159`）、`docs/design/runtime_message_model.md:322`（`1-20,43-78,100-159`）、`docs/design/runtime_overview.md:32`（`134-159`） |
| `docs/design/ecs_snapshot_replication_aoi.md:160` | `cross-World persistent NetEntityId` | 无（现状表自身） |
| `docs/design/ecs_snapshot_replication_aoi.md:369` | `所以生产路径仍向每个连接发送完整 World` | `docs/cross_engine/missing_capabilities.md:82` |
| `docs/design/ecs_snapshot_replication_aoi.md:750` | `姿态相关的俯仰限制在 2026-12-14 当时记录为“趴下、梯子等”未做` | `docs/superpowers/specs/2026-12-20-remote-view-pitch-stance-design.md:10` |
| `docs/design/ecs_snapshot_replication_aoi.md:763` | `服务端仍没有用视角方向结算开火或视线` | 无；2026-12-20 远端视角俯仰的姿态限制小节 |
| `docs/design/core_app_integration.md:33` | `CLI 仍未接入` | 无；生产远端客户端 Task 4（2026-12-10）小节 |
| `docs/design/core_app_integration.md:41` | `当前尚未实现更高 CSNP 的换代和 CLI` | 无；生产远端客户端 Task 3（2026-12-10）小节 |
| `docs/design/core_app_integration.md:49` | `尚无 World 实例` | 无；生产远端客户端 Task 2（2026-12-10）小节 |
| `docs/design/core_app_integration.md:57` | `完整生产客户端仍未接入` | 无；角色预测的提交 tick（2026-12-10）小节 |
| `docs/design/core_app_integration.md:1776` | `仍缺：对端语音混音、按对端静音` | `docs/cross_engine/missing_capabilities.md:208` |
| `docs/design/core_app_integration.md:2264` | `不是关卡 World 实体、不注册 kernel actor` | 无；2026-11-30 历史边界，由 2026-12-23 Area 切片收窄 |
| `docs/design/runtime_message_model.md:248` | `当前文档明确此 service 尚不存在` | 无；Phase A 正式化顺序（2026-10-22）小节 |
| `docs/design/runtime_message_model.md:250` | `当前 reassembler 只支持 reset/destroy，无 timeout/eviction` | 无；同上 |
| `docs/design/runtime_network.md:19` | `生产客户端预测回滚集成` | `docs/cross_engine/missing_capabilities.md:141`、`docs/cross_engine/missing_capabilities.md:313` |
| `docs/design/runtime_network.md:473` | `本项没有自动换级` | `docs/cross_engine/missing_capabilities.md:81`、`docs/cross_engine/missing_capabilities.md:314` |
| `docs/design/runtime_world_aoi_integration.md:23` | `（约 334 行）` | 无；2026-11-26 原设计正文，小节标题已注明设计时点 |
| `docs/design/runtime_world_aoi_integration.md:24` | `break_world_session_publish_snapshot(session, key, lease->snapshot, level)` | 无；同上 |
| `docs/design/runtime_world_aoi_integration.md:25` | `即所有连接收到同一份完整 target` | 无；同上 |
| `docs/design/runtime_world_aoi_integration.md:172` | `` 未设置 `publish_keep` `` | 无；2026-11-26 原设计正文 |
| `docs/design/runtime_world_aoi_integration.md:173` | `没有 AOI 数据来源，不属于可接线项` | 无；2026-11-26 原设计正文 |
| `docs/design/runtime_world_aoi_integration.md:228` | `仍未交付：多维位置与空间索引` | `docs/cross_engine/missing_capabilities.md:97` |
| `docs/design/runtime_world_aoi_integration.md:245` | `仍未交付：按身份或按组的裁剪范围、固定诊断对象的裁剪` | `docs/cross_engine/missing_capabilities.md:316` |
| `docs/design/session_protocol.md:25` | `envelope codec 当前仍以 default registry 为编码/解码入口` | `docs/design/runtime_message_model.md:323`（`1-19,21-84,174-237`）、`docs/design/runtime_security.md:125`（`21-37,40-84,164-187`）、`docs/design/security_threat_model.md:23`（`21-37`）、`docs/design/security_threat_model.md:169`（`21-37`） |
| `docs/design/session_protocol.md:197` | `entry 关闭后不会复用` | `docs/design/runtime_message_model.md:323`（`1-19,21-84,174-237`） |
| `docs/design/session_protocol.md:332` | `没有 BRWD message ID` | 无；`missing_capabilities.md:138` 已更正，不再引用 |
