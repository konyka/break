# core_app 关卡多用户 simulation 与物理角色（设计）

状态：已实现（2026-11-30，`9966a236`、`d613e676`、`8223d3ab` 与真实 TLS 场景提交）。先设计后实现，实现采用 TDD。

## 1. 背景

`CoreAppSimulation`（`engine/apps/core_app/core_app_simulation.{h,c}`）只为本机用户驱动一个 `CharacterController`，输入来自本机输入帧。`--prediction` 下每个连接有一个服务端推进的整数预测体（16 字节状态、8 字节输入，`core_app_prediction_step`），经 World 槽实体组件 7..12 发布；它不接物理、不进关卡。`docs/cross_engine/missing_capabilities.md` 把「关卡多用户 simulation」与「物理角色」列为未交付。

`core_app.c` 约 2694 行写明「网络永不回灌」：网络钩子不返回 tick 会应用的值，联网 trace 与离线 trace 逐行相同（`test_core_app_network.cmake` 的 `read_core_lines`）。

## 2. 目标与非目标

目标（全部只在新选项 `--level-users` 下生效；不加该选项时行为、trace 与 schema 字节相同）：

1. 每个已认证并打开预测的连接在权威关卡 simulation 中拥有一个物理角色（`CharacterController`，与本机用户同半径、同高度），由该连接的预测输入驱动。
2. 输入映射：`strafe = ax / 8`、`forward = ay / 8`、`jump = false`，经 `break_kernel_move_wish`（`camera_yaw = 0`）后调用 `character_update`，与本机用户同一路径。每 tick 每槽最多消费一个输入，按槽号升序，在本机用户之后、chaser 与 `physics_step` 之前推进。
3. 连接加入时在本机用户出生点按槽偏移生成角色，断开或会话变化时移除；关卡重载时全部重建。
4. 每个远端用户的物理位置写入其 World 槽实体的新组件 13..16（x、y、z 为 f32，16 为 u32 标志：bit0 存在、bit1 着地），对所有连接发布，随槽实体一起受 `--prediction-interest-radius` 裁剪。
5. 可重放：`--level-users-record PATH` 记录 app 实际应用的每条输入；离线 `--level-users-replay PATH` 用同一路径重放，其核心 trace 与联网运行逐行相同。网络回灌只在此模式下、只经这条有界、已校验、可重放的通道发生。

非目标：

- 客户端不预测物理角色：`character_update` 依赖服务端关卡物理世界与浮点顺序，客户端没有关卡，无法跨平台逐位复现。客户端显示 World 中的权威位置（约晚一个往返）。整数预测体与 `0x400d` 校正不变。
- 远端用户不是关卡 World 实体、不注册 kernel actor、没有刚体：不触发区域、物品、flow、chaser、载具，不被渲染或播放音频，不存档。
- 用户之间不碰撞；远端角色推动动态刚体的行为与本机角色相同（`char_slide_resolve`），由重放保证确定性。
- 不跳跃、不交互（8 字节输入没有空位，改输入尺寸会破坏既有预测合同）。
- 不按物理位置裁剪；裁剪仍按整数预测体位置。

## 3. 设计

### 3.1 应用侧接口（`core_app.h`）

```c
#define CORE_APP_LEVEL_USERS_MAX 8u
typedef struct CoreAppLevelUserIntent {
    u32 slot;      /* 0..MAX-1，单次调用内严格升序 */
    u32 flags;     /* bit0 present，bit1 has_input */
    u64 session;   /* present 时非 0；变化视为离开后加入 */
    i32 ax, ay;    /* ±CORE_APP_PREDICTION_MAX_ACCEL */
} CoreAppLevelUserIntent;
typedef struct CoreAppLevelUserState {
    u32 slot;
    u64 session;
    f32 x, y, z;
    u32 flags;     /* bit0 live，bit1 grounded */
} CoreAppLevelUserState;
```

`CoreAppNetworkHooks` 新增一对可选钩子（只设一个为 INVALID）：`level_user_intents(user, tick, out, capacity)` 每个关卡 tick 调用一次；`level_user_states(user, tick, generation, states, count)` 在 `app_network_publish` 中、`tick` 钩子之前调用。

app 在信任边界再次校验：槽越界、非升序或重复、present 但 session 为 0、加速度越界的条目丢弃，不记录、不应用。

### 3.2 `CoreAppLevelUsers`（`core_app_simulation.{h,c}`）

固定 8 槽表：每槽 `session`、`CharacterController`、`live`。接口：

- `core_app_level_users_reset(users, spawn)`：清空并设置出生点。
- `core_app_level_users_apply(users, physics, intents, count, events)`：先按 intents 计算加入与离开（会话变化为先离开后加入），再按槽号升序推进 live 槽；输出本 tick 的加入、离开与状态。出生点为 `spawn + (0.9 × (slot + 1), 0, 0)`。
- 纯逻辑，不依赖网络，便于离线单测。

### 3.3 trace

均不以 `network` 开头，因而参与联网与离线比较：

- `event=level_user_join tick= generation= slot= x= y= z=`
- `event=level_user_leave tick= generation= slot=`
- `event=level_user tick= generation= slot= ax= ay= x= y= z= grounded=`：每个 live 槽每 tick 一行，在 `event=user` 之后。

session 不进 trace。

### 3.4 记录与重放

文件格式：首行 `core-app-level-users 1`，之后每个 present 槽每 tick 一行 `<generation> <tick> <slot> <session> <has_input> <ax> <ay>`。解析器有上限（64 KiB、4096 行），要求 (generation, tick) 不减、同 tick 槽号升序。`--level-users-replay` 只能离线使用（与 `--network` 互斥），`--level-users-record` 需要 `--level-users`。

### 3.5 传输侧

- `CoreAppNetTransportConfig.level_users`；`--level-users` 需要 `--world-replication` 与 `--prediction`。
- `net_prediction_apply` 在推进整数预测体的同时，把输入压入每槽 8 项 FIFO，满时丢弃最新输入并计数。
- `level_user_intents` 按槽号升序为每个已打开且已认证的槽返回一条：session 为该连接的会话号，有排队输入时弹出一条（has_input=1），否则为 0 加速度。
- `level_user_states` 保存每槽最新状态；`net_world_write_prediction_slot` 只在槽已打开、已认证且状态 session 与当前会话一致时写组件 13..16，否则写 0。组件 13..16 只在 `level_users` 开启时注册，其他模式 schema 哈希不变。
- 停止时输出 `event=network_level_user_stats accepted= queue_dropped=`。

## 4. 测试

- 离线单元（`test_core_app_runtime.c` 或新的 simulation 用例）：记录文件解析的接受与拒绝；加入、推进、离开、会话变化；无效条目被丢弃。
- app 级：钩子返回 0 条时 trace 与无钩子相同；假钩子运行并记录，离线重放该记录得到相同 trace，且包含 join 与 level_user 行；半对钩子为 INVALID。
- 传输进程内（`test_core_app_net_transport.c`）：意图顺序与 FIFO、未认证与关闭后缺席、组件 13..16 的会话匹配写入、schema 哈希只在开启时变化、CLI 与 create 的前提检查。
- 真实 TLS（`test_core_app_network.cmake` 新 MODE `world_level_users`）：客户端发送 ay=8 的输入；服务端 trace 出现该槽的 join 与递增的位置；客户端在 World 中读到组件 16 bit0 与变化的位置；离线重放记录文件得到相同核心 trace；无重放的普通离线 trace 与之不同（防止空转通过）。

## 5. 假设（按「继续所有的开发项」的指令自行决定）

1. 槽偏移 0.9 m × (slot + 1) 沿 x，在实现时用关卡几何验证可站立；不可站立则调整偏移并记录。
2. 远端用户只持有角色控制器，不进关卡 World，避免运行时实体影响渲染、Lua、flow 与存档。
3. 记录文件大小随运行时长线性增长，不设上限；重放解析器有上限。

## 6. 交付边界

完成后：关卡 simulation 驱动多个用户的物理角色，状态经 World 对所有连接可见，联网运行可离线逐行重放。仍不包括：客户端物理预测、远端用户与关卡玩法对象的交互、用户间碰撞、渲染、存档、按物理位置裁剪、三维预测体。

## 7. 实现记录（2026-11-30）

- `9966a236`：`CoreAppLevelUsers` 表与 `core-app-level-users 1` 记录文件解析器；意图类型放在 `core_app_network.h`（`core_app.h` 已包含，避免循环）。出生偏移 `0.9 × (slot + 1)` 在测试夹具与真实关卡中都落在可行走地面。
- `d613e676`：app 对接、三条 trace、`--level-users-record` 与 `--level-users-replay`。`CoreAppLevelUserEvents.applied` 只含被接受且 present 的意图，与 `states` 同序，记录文件因此只写实际应用的意图；重放时离开的槽自然缺席。
- `8223d3ab`：transport 的 FIFO、两个钩子、组件 13..16 与 CLI。`level_user_states` 每 tick 以本次 live 集合替换旧集合，离开的槽自动写 0。
- 真实 TLS 场景 `test_core_app_network_world_level_users`：单连接 8 个 ax=8 输入，join 时 x=0.9，随后 x=1.58；`accepted=8 queue_dropped=0`；`--level-users-replay` 重放记录得到逐行相同的核心 trace，普通离线 trace 不同。
- 与 §4 的差异：真实 TLS 场景只用一个连接，两连接互相可见由 `test_core_app_net_transport` 的进程内用例覆盖；「apply 移到本机用户之前」这一变异在 trace 上不可观察，改用八个可观察变异，全部判红后恢复。

## 8. 独立评审修复（2026-11-30）

- **记录可超出整块解析上限**：原实现中记录不设上限，而 replay 用的整块解析器限 4096 条 / 64 KiB，8 槽约 8.6 秒后记录便无法重放。replay 改用流式读取器 `core_app_level_user_log_stream_open/next/close`，逐行校验规则不变（头部、字段范围、(generation, tick) 单调、同 tick 槽号升序），不再设总量上限。整块解析器保留给单元测试与小文件。端到端测试 `level_users_replay_streams_beyond_the_whole_file_cap` 用 8 槽 × 513 tick = 4104 条记录（超过 4096 条上限；文件约 64,823 字节，不到 64 KiB）验证重放逐行一致。
- **replay 不再静默丢弃**：早于当前 (generation, tick) 的条目现在使运行失败，而不是跳过；运行成功结束前要求记录全部消费完（`stage=replay_incomplete`），否则以退出码 2 失败。用例：`level_users_replay_rejects_stale_entries`（level 晚于首条记录加载）、`level_users_replay_rejects_unconsumed_entries`（quit 之后仍有记录）。
- **关闭与多槽覆盖**：新增测试口 `core_app_net_transport_prediction_close_for_test`，用例 `level_users_two_slots_publish_and_close_clears_state` 验证两个槽各自的状态、关闭后该槽组件清零且从意图中消失。上文「两连接互相可见」指的是这条进程内路径加上既有 full/delta 发布；真实 TLS 场景仍是单连接。
- **与 §4 的输入轴差异**：§4 写 ay=8，实现的真实 TLS 场景用 ax=8、ay=0（strafe，x 方向），因为 x 的变化比 forward 更直观；§4 原文保留，在此说明。

## 9. 复审修正（2026-11-30）

- 流式读取器按字节读行，内嵌 NUL、超长行、读错误都判 INVALID 且失败后保持失败（`failed`  latch），header 在 `open` 时校验（含 CR 剥离）；新增 `level_user_log_stream_validates_lines_and_latches_failures` 覆盖 CRLF、无尾换行、EOF、坏 header、NUL、超长行与失败 latch。
- 测试辅助 `level_user_core_trace` 在缓冲不足时返回 `(size_t)-1`，不再让截断的前缀冒充完整比较；大记录用例改用 4 MiB 静态缓冲。
- 关闭用例补上另一槽不受影响与该槽 13..16 全部为零的检查。
