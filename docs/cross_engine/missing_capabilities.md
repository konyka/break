# Cross-Engine：Break 缺失能力清单

## 简介

本文以可追溯证据整理 Break 与 CryENGINE、BW191、Unreal Engine 5.8.3 的能力边界，并列出仍需补齐的缺口。目标不是宣布任何引擎“完整”。

比较固定覆盖以下 17 个模块，各节顺序不变：**模块系统、ECS/实体、世界/场景、任务、线程/消息、网络、UI/输入、渲染/RHI、物理、音频、资产/热重载、编辑器、诊断/远程调试、崩溃上传、在线更新、安全/反作弊、大世界/流式**。

**阅读顺序（2026-12-06 改写）**：“17 个模块”一节是**当前状态**，于 2026-12-06 按源码、`engine/CMakeLists.txt` 链接关系、测试注册和 `docs/design/*.md` 重新核对后改写。2026-10 的原始阶段 1 判断已过时，原文移到文末“附录：阶段 1 原始判断（2026-10，已过时）”，只作历史记录。“补充证据修订”与“补充交付记录”各节是按日期追加的交付日志，保持原文；它们与本节冲突时以本节为准。

## 证据口径

- Break 的状态以源码路径、`engine/CMakeLists.txt` 的目标与链接行、CTest 注册的测试名和设计文档为准；“有接口声明”不等于“已实现”。
- 外部资料以 [`cryengine_inventory.md`](cryengine_inventory.md)、[`bw191_inventory.md`](bw191_inventory.md)、[`unreal_inventory.md`](unreal_inventory.md) 及其引用的架构资料为限；未被直接证明的外部能力标为 **资料不足**。
- 一个模块内同时有多种状态时，标题给出主体状态，子项另行注明更严格的边界。
- 生产目标指 `engine`、`engine_demo`、`dxx_break`、`editor`、`core_app`。只被测试或未被任何生产目标链接的可选库算 focused/test-only。

## 统一状态分组

| 分组 | 含义 |
|---|---|
| 已具基础 | 有明确源码、公共接口或架构基础，可作为后续实现起点。 |
| focused/test-only | 有 API、库和测试，但没有被任何生产目标链接，或只在默认关闭的选项下链接。 |
| 正式 runtime | 已链接进生产目标，并有测试或运行证据；仍可能有平台/功能边界。 |
| 产品级未实现 | 缺少完整产品生命周期、工具、服务端、运营或安全闭环；不能按局部 API 推断已交付。 |
| 资料不足 | 现有外部资料不足以确认能力，保持未知。 |

## 跨模块的共同边界（2026-12-06）

- **网络在 CI 里没有被执行。** `break_net` 只在 `BREAK_ENABLE_SNOWFLAKE=ON` 时生成，`core_app` 的网络路径还要 `CORE_APP_ENABLE_NETWORK=ON`，两者默认 OFF。CI 中唯一开启两者的 lane 是 macOS Snowflake replication（`.github/workflows/ci.yml` 约 1460 行），它依赖私有 `SNOWFLAKE_READ_TOKEN`；未配置时报告 “UNAVAILABLE (no credential; no test ran)”，例如 run `47538409143`。网络、会话、TLS/AUTH-v2、复制、语音、编辑器 remote 的证据因此只来自本机 Linux 网络树、ASan 树和 TSan 树。
- **多个已交付库没有生产使用方。** `break_update`、`break_http`、`break_authority`、`break_integrity`、`break_lua_debug`、`break_system` 的 XML 与插件部分（编辑器插件选项默认 OFF）、`mycompose_myui` 都只被测试链接（CVar 已于 2026-12-06 拆到 `break_console`，进入 `core_app` 与 `editor`）；`render_graph.c` 在 `engine` 里但没有生产调用；物理的绳索/布料/软体/破坏和音频的扩展事件/音乐/HRTF/DSP 链在 `main.c` 与 `apps/` 中没有调用。
- **平台证据。** 大部分运行证据是 Linux 本机和 GitHub hosted runner。Linux GPU lane 是 lavapipe/llvmpipe 软件渲染；D3D12 真 GPU 与 Steam Deck lane 受 `ENABLE_GPU_LANES` 门控而 skipped；hosted macOS Metal lane 降级为 headless 收据；macOS/Windows 实体机、QNX 目标机、听测、实体触摸/振动设备均 NOT RUN。

## CrySystem 补齐小结（2026-12-06）

对照 CryENGINE 3.1 `CrySystem` 的差距拆成 10 个子项目，各自经过设计、计划、TDD、独立评审、原生 CI 后合入 master（第 10 个的合入状态以 `docs/Implementation_Status.md` 为准）：

| 子项目 | CrySystem 对应 | Break 交付 | 生产使用方 |
|---|---|---|---|
| 1 控制台核心 | `XConsole`、`XConsoleVariable`、`ConsoleBatchFile`、`SystemCFG`、`CmdLine` | `break_console`：CVar 标志与帮助、命令、`exec`、补全、`+name=value` | `core_app`（`--config`、`+` 参数）、编辑器命令输入框 |
| 2 日志 sink | `Log.cpp` | `log.c` 多 sink、无颜色记录、文件 sink | `core_app`（`--log-level`/`--log-file`）、编辑器控制台路由 |
| 3 帧计时器 | `Timer.cpp` | `FrameTimer`：缩放、暂停、平滑、最大步长、固定步长 | `engine_frame` |
| 4 进程内存 | `MemoryManager`/`CrySizer`（部分） | `platform_memory`：RSS、峰值、虚拟内存 | `core_app` trace、编辑器 `mem` 命令 |
| 5 VFS 挂载 | `CryPak`（部分） | 挂载句柄与优先级、卸载、PAK v2 CRC32、`verify_pak --self` | `core_app` 换关卡根、编辑器 PAK 列表、`packer` |
| 6 规格预设 | `AutoDetectSpec` | `spec_preset` 分级与预设、`platform_cpu` 线程与内存探测 | `engine_demo` 启动画质、`BREAK_SPEC` |
| 7 系统事件 | `SystemEventDispatcher`、`ESystemEvent` | `break_system_event`：有界、可重入的同步分发器 | `core_app` 关卡加载/卸载与关停事件（DEBUG 日志） |
| 8 本地化 | `LocalizedStringManager` | `core/localization`：按语言的 `.strings` 表、回退、`@key` 展开与位置参数 | `engine_demo` 设置面板（`BREAK_LANG`，中文字体回退） |
| 9 CVar 组 | `CXConsoleVariableCVarGroup`（`sys_spec_*`） | `break_cvar_group`：一个整数 CVar 按等级写一组 CVar，`real_level` 反查 | 编辑器控制台 `view.*` 与 `view.preset`、`group.status` |
| 10 访问记录 | CryPak 文件打开记录 | `vfs_set_access_log`、`vfs_access_list`、`packer --list` | `core_app --vfs-access-log`、按清单打包 |

仍未覆盖的 CrySystem 能力：`sys_spec_*` 的硬件上限钳制、按子系统的内存打标签与预算、分配回放、PAK 压缩与加密、关卡缓存 pak 的预加载与分段、远程控制台、运行期终端控制台。属于旧平台或第三方的部分（Xenon/PS3、Scaleform、Jira、Excel、AVI、DxDiag）不在范围内。

## 17 个模块

本节为 2026-12-06 的当前状态。外部证据（CryENGINE、BW191、Unreal 的对应能力）沿用阶段 1 的引用，见文末附录各节的“外部证据”，此处不重复。

### 1. 模块系统

- **Break 现状：已具基础；插件为 focused（默认关闭）。**
  - `framework/` 的 `RuntimeModuleInterface`、`BaseApplication` 提供 Init/Tick/DeInit 生命周期，编入 `empty`/`common`。`common_runtime`（`BREAK_FRAMEWORK_ENABLE_RUNTIME=ON`）的 `RuntimeBusApplication` 在 Tick 中消费运行时总线通知，测试 `test_framework_runtime_bus`。
  - `break_console`（`src/system/break_cvar.c`、`break_console.c`，不依赖 crypto）提供注册式 CVar 与控制台：命令注册、一行执行器、`exec` 脚本、补全、命令行 `+name=value`。**正式 runtime**：`core_app`（`--config` 与 `+` 参数）和 `editor`（控制台页签的命令输入框）都链接它（2026-12-06，见 `docs/design/system_extensions.md` 第 5 节）。测试 `test_break_cvar`、`test_break_console`、`test_break_console_target_contract`。
  - `break_system`（`break_xml.c`、`break_plugin.c`，`BREAK_ENABLE_CRYPTO`，并 `PUBLIC` 链接 `break_console`）提供有界 XML、PAL 动态插件：manifest、SHA-256 allowlist、`abi_version`/`struct_size` 门控、逆序卸载、引用非零拒绝卸载。`engine`/`engine_demo`/`dxx_break` 不链接它。测试 `test_break_xml`、`test_break_plugin`、`test_break_system_target_contract`。
  - 帧计时器 `FrameTimer`（`src/core/frame_timer.c`，编进 `engine`，对应 CrySystem `Timer.cpp`）：输入单调时钟微秒，输出真实/UI/模拟三种步长与累计时间，支持时间缩放（0..64）、暂停、最近 N≤32 帧平滑、可配置最大步长（默认 0.1 s，即 R147 的截断）和固定步长。**正式 runtime**：`engine_frame` 用它计算 `delta_time`，新增 `ui_delta_time` 与 `engine_set_timer_config`/`engine_get_timer_config`/`engine_set_paused`/`engine_paused`；默认配置下 `delta_time` 行为不变（2026-12-06，设计 `docs/superpowers/specs/2026-12-06-frame-timer-design.md`）。测试 `test_frame_timer`、`test_engine_mobile_host`、`test_engine_lifecycle`。
  - 编辑器插件：`BREAK_EDITOR_PLUGINS`（默认 OFF）时 `break_editor_plugin_loader` 链入 `editor`，插件可注册命令、面板（文本/按钮/输入框）、组件类型和 I18N。CI 的 Linux ASan lane 开启该选项（`ci.yml:162-165`）。测试 `test_editor_plugin_load`、`test_editor_plugin_manifest_cli`。
- **仍缺：**
  - 引擎子系统本身的模块依赖解析与热替换；插件之间的依赖声明。
  - 插件只有哈希 allowlist，不是签名认证（`docs/design/system_extensions.md`）。
  - 产品发行打包闭环。
  - 控制台：`core_app` 运行中没有控制台输入通道，没有远程控制台命令；CVar 组（`sys_spec_*` 式规格分组）未做，规格分级本身见第 8 节；`core_app` 只把 3 个参数迁成 CVar。
  - 帧计时器：没有 `t_Scale`/`t_Smoothing`/`t_FixedStep`/`t_MaxStep` 一类 CVar 接入（目前没有同时具备控制台并使用 `engine_frame` 的宿主）；`engine_demo` 的慢放仍只让物理 0.25 倍，没有改成全局时间缩放；没有多计时器分组与按计时器暂停。
  - Linux 以外的插件 PAL 只做了 CI 构建，原生运行结果见 `system_extensions.md:87`。

### 2. ECS / 实体

- **Break 现状：正式 runtime。**
  - `engine/src/ecs/`：archetype、缓存查询、快照/增量、replication schema、对象池。
  - `break_ecs_replication` 是独立静态库，被 `break_editor`（`CMakeLists.txt:2040`）、`break_kernel`、`break_replication_core` 链接，进入 `editor`；开启网络时 `core_app` 也直接链接它（`:1985`）。
  - `break_kernel`：实体类注册表（64 类、4096 个 Actor）、关卡、ActionMap、Area、物品/背包/武器，经 `core_app_runtime` 进入 `core_app`（`:1943-1944`）。
  - 测试 `test_ecs_replication`、`test_world_merge`、`test_world_session`、`test_break_kernel_*`、`test_break_kernel_target_contract`。
- **仍缺：**
  - 权威 simulation 合并、inbound 应用到权威 World、共享 live World；跨 World 持久身份已由 `a6b3523f` 交付为库，BRCE 的 source/target 与 BRPJ 的 owner 线上字段已用该 id（格式 `fa492ae9`、`b6ad7651`，从映射表取值 `3f7c10a1`、`4eed466b`）。BRWD/v2 的身份记录编解码与 World Session 每连接接收映射已由 `5d4c5523`、`8ca03865` 交付，真实双 socket 回路由 `cef5b2ba` 验证；core_app 权威映射的 BRWD 生产自动发布已由 `ec6b0189`、`7333dc3e` 和 `132211c4` 交付。Aspect 的可选持久身份绑定、BRA2 线上编码、原子 apply、AOI 与真实 Session 回路已由 `af63fbea`、`313e3213`、`4d68398c` 交付；core_app 固定对象绑定、独立客户端回路和生产 remote 学习已由 `962d3576`、`fcce8ad5`、`39dfa21a` 交付，同 Store 的 owner 显式跨 handle 身份切换已由 `2591fbec` 交付，独立 Store 间显式身份 handoff 与 active 状态接续已由 `145858cf`、`8ce7ef59` 交付；普通换级的每连接 Aspect baseline 已由 `43198d75`、`80f01bc6` 交付，复用原 Store/handle/id 和既有 Session drain。Aspect 自动跨 Store/跨 World 持久化与共享 live World 仍开放（`docs/design/runtime_network.md` 2026-12-26 补充）。
  - `BreakNetEntityId` 与 World Entity 的绑定仍由调用方维护；core_app prediction slot 的映射与生产 scope 校验已由 `f2ba9066`、`81234a93` 交付。`--world-identity` 另建固定对象 id 1/2 和预测槽 id 3–10 的权威映射，attempt clone 后按 target 过滤，默认关闭且不影响 `client_view_ids`。仍开放 `break_aoi_compute` 输出到 `BreakNetEntityScope` 的组装（有意不接 core_app）以及跨 World 换级身份迁移；Aspect BRA2 只关联调用方提供的 u64 与既有 pre-adopt handle。服务端 `--aspect-identity` 默认关闭，显式开启后固定对象绑定 id 1/2；生产 remote 同开关只 pre-adopt 固定 handle 后从合法 BRA2 学习自定义 id，不自动产生或迁移身份（`docs/design/online_session_network.md` 2026-12-26 补充）。
  - 关卡中每连接一个由其输入驱动的用户实体、物理角色与槽实体身份已由 `--level-users`（`8223d3ab`）和组件 10（`0f50fb87`）交付，见 `docs/design/core_app_integration.md` 2026-11-30 各补充。
  - 用组件代替 Cry 的代理/扩展体系，这是设计取舍，不计为缺口。

### 3. 世界 / 场景

- **Break 现状：正式 runtime。**
  - `scene_serial`（BSCN v3，兼容读取 v1/v2）、`scene_state` 关卡快照；`world_presentation`（LogicThread 快照、RenderThread 提交）；`world_stream*`、植被、昼夜、VisArea 都编入 `engine`（`CMakeLists.txt:1146-1148`）。
  - `break_editor` 与 `editor` 提供场景编辑与 BSCN 保存/加载 round-trip；`break_kernel` 的关卡加载/卸载进入 `core_app`。
  - 测试 `test_scene_serial`、`test_editor_scene`、`test_world_stream_*`、`test_world_presentation*`。
- **仍缺：**
  - prefab（`scene_save_prefab`/`scene_instantiate_prefab`）没有生产调用，只有测试。
  - 场景依赖图已建立：编辑器经 `break_editor_scene_deps_build`（`apps/editor/editor_panels.c`），`core_app` 在关卡加载时调用 `break_scene_manifest_graph_build`（`apps/core_app/core_app.c`）。`runtime_asset_streaming.md:471` 的“编辑器尚未调用”已过时。但 `core_app` 只用该图做加载校验，不驱动热重载（见第 11 节）。
  - 层级/关卡实例与多关卡并存：`break_kernel` 同时只允许一个已加载关卡。
  - 新增世界表现（植被、昼夜、VisArea、贴花等）没有真实 GPU 截图回归，CPU 结果不证明画面（`docs/design/core_style_runtime.md:11`）。
  - 实体多时需要的 `break_aoi` 网格未接入 `core_app`：它用 8 槽逐对比较（`runtime_world_aoi_integration.md:228`）。

### 4. 任务

- **Break 现状：正式 runtime。**
  - `task.c`/`task_frame.c` 在 `engine`（`CMakeLists.txt:1202-1203`）。已有 HIGH/NORMAL/LOW 优先级、工作窃取、`TaskCancelToken` 协作取消、`task_submit_dep` 依赖、`TaskFrameQueue` 跨帧 continuation、每 worker 计数、任务图 Chrome trace 导出（`task_trace_export`）。
  - 生产使用：`main.c` 的可见性任务与物理并行调度器（`physics_task_parallel_for`）、ECS `ecs_parallel_for`、`world_stream_job`；`runtime_core` 的 task facade 被 `core_app` 与 `editor` 使用。
  - 测试 `test_task`、`test_task_steal`、`test_task_frame`、`test_task_trace`、`test_main_physics_dispatch_contract`、`test_runtime_facade`。
- **仍缺：** 基于计数的窃取调优（批量窃取、按负载选择受害者）与交互式任务图可视化工具；目前只有 JSON 导出（`docs/Implementation_Status.md` 约 358、365 行）。

### 5. 线程 / 消息

- **Break 现状：正式 runtime（`runtime_core`，进入 `core_app` 与 `editor`，不进 `engine`）。**
  - `runtime_core` 提供有界线程 stop/join、异步 IO facade、MPSC 队列（满时 OVERLOAD、控制槽预留）、6 阶段关闭协调器、staged reload 状态机、依赖驱动 reload、主循环观察。
  - `BreakRuntimeBus`：kind 注册表（≤64）、订阅者（≤32）、按 kind 扇出与配额、控制 kind、拓扑 JSON 导出、丢弃/拒绝记入 profiler、进程内关联 ID。
  - 已接入总线的域：task、IO、`core_app` 网络与语音事件、主循环、编辑器 shell、C++ framework。
  - 测试 `test_runtime_core`、`test_runtime_bus`、`test_runtime_io`、`test_runtime_reload*`、`test_runtime_mainloop*`。
- **仍缺：**
  - `core_app` 之外的 LogicThread 现有队列尚未消费总线；C++ framework 只消费 IO 通知（`runtime_message_model.md` 约 398-441 行）。
  - 默认全局公平调度（`runtime_message_model.md:5`）。
  - schema negotiation、authority handoff 与认证后端（`runtime_thread_model.md:267`）。

### 6. 网络

- **Break 现状：正式 runtime，但仅在默认关闭的选项下构建；CI 未执行。**
  - `break_net`（`BREAK_ENABLE_SNOWFLAKE=ON` 时生成，不依赖 `ENGINE_BUILD_TESTS`）包含 UDP 可靠/不可靠、18 字节 envelope 会话、TLS/mTLS、CHALLENGE/AUTH-v2、keyring、注册、消息与身份限速、关联 ID。
  - `break_online` 提供大厅、匹配、NAT、语音、aspect 复制；`break_net_quic`（`BREAK_ENABLE_QUIC`）提供 QUIC。
  - 预测与时序相关：`break_prediction`（含 wire、session、World 组件）、`break_snapshot_interp`、`break_lag_compensation`。2026-12-09 新增 `physics_replay_context` 与 `core_app_prediction_context`：level-users 生产路径发布 BRCC/v1 canonical 碰撞上下文，独立客户端经真实 Snowflake 收包、保存历史、按输入 tick 显式应用，并验证重连 session 隔离。
  - 生产链接：`core_app` 在 `CORE_APP_ENABLE_NETWORK=ON` 且 `BREAK_ENABLE_SNOWFLAKE=ON` 时链接 `break_net`、`break_online`、`break_ecs_replication`、`runtime_world_session`（`CMakeLists.txt:1955-1985`）；`editor` 在 Snowflake 开启时链接 `break_net` 供 `--remote` 使用（`:2506-2507`）。
  - 证据：本机 loopback 与进程测试，如 `test_core_app_network_loopback`、`test_break_session`、`test_break_net_tls`、`test_break_prediction*`；新增 `test_core_app_network_prediction_context` 和 `fuzz_physics_replay_context_smoke`。CI 中唯一开启网络的 lane 无凭证，报告 UNAVAILABLE（见“跨模块的共同边界”）。
  - 2026-12-11 BRPJ 回路：core_app 仅在 projectile 模式配置 `emit_projectile` 并使用显式 publisher，hitscan/default-off 不产生 BRPJ 且新生产计数为零；`network_combat_stats` 追加真实 `projectile_events_sent/projectile_send_failed`。独立 `test_core_app_net_client` 使用真实 TLS/AUTH-v2 socket envelope 和 welcome session id，经真实 manager/receiver/store 接收而不直接写 store。普通/drop 实测 accepted=16/21、spawned=16/21、retired=16/21、BRPJ sent=32/42、failed=0、active=0，其余新接收错误和 protocol_errors 均为零。`CRY-NETWORK-PROJECTILE-LOOPBACK-001` 仅有 source-derived + unit + real production-server/independent-client loopback 证据；本地 manager 认证适配不是生产客户端 transport，完整生产客户端、远端实体/表现、位置/物理复制、预测、ACK/重试、远端 Launch、动态 Cry、跨机和实体平台仍未交付。
  - 2026-12-11 新增受控生产组合：生产 core_app 服务端、正式 `core_app --connect` 接收端和独立 fire-only 开火端实际完成一发 BRPJ loopback。两个 combat 连接共享同一 User，不是通用多人身份；fire-only 不接收或应用 BRPJ。新 `CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001` 只具有 source-derived + unit/focused + real core_app production-server/production-client Linux loopback 证据，不回溯升级旧条目。最终 whole-branch 无 Critical/Important，三个 Minor 已修复并全部 ADDRESSED；focused/fuzz/ASan、直接/canonical TSan、no-tests 和普通/显式 fuzz 构建已有实际结果。真实生产组合 TSan 因 server Lua longjmp/exit 66 在 READY 前中止，NOT RUN（无通过证据）；完整全量实测 **656 = 652 执行 PASS + 4 既有 SKIP + 0 FAIL（372.63 秒）**，skip 不计 PASS，仓库合同 **3/3 PASS（3.60 秒）**；首轮验证提交 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b` 的三项合同 **3/3 PASS（166.44 秒）**，远端由本地祖先 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a` fast-forward 至该 SHA，CI NOT RUN、PR=`[]`；当前执行最终状态事务，最终状态提交不预写自身 SHA，须重跑同三项合同后再 fast-forward，最终 SHA 由最终 `ls-remote`/交付回复记录。macOS 34 项仅为选择配置。
  - 2026-12-11 后续 reload 切片只收窄同一真实生产组合的“首发完成后换级再发”缺口：`75c9bb3291e17d5f9ef34c8768afd0cadae84320` 新增 reload CTest/fire-only sibling，未改生产代码。level-1 RETIRE 是 fire-only 的调度屏障而非接收证据；level 2 使用新首帧基线再等 25 帧。原单发+reload 实测 2/2，生产事件 1/4→rebaseline→5/8、spawned/retired=2/2，server BRCE/BRPJ sent=8/8、accepted=2、launch/impact=2/2；该次 observed applied/acks=203/203，不固定为预期。Tasks 1–2 spec compliant + quality Approved、无 findings，当时 focused 18/18。新 `CRY-NETWORK-PROJECTILE-PRODUCTION-RELOAD-001` 不回溯升级旧条目；Task 3 whole-branch **Ready=Yes，zero Critical/Important/Minor**，focused 复跑 **18/18（28.44 秒）**、fuzz **36/36（6.58 秒）**、ASan+UBSan/LSan **14/14（25.13 秒）**无诊断，直接 TSan 10/10+36/36+10/10、canonical **1/1（0.28 秒）**，两种 no-tests 与完整普通/显式 fuzz 构建通过且仅既有 Lua tmpnam 警告；日志在 `build-baseline/production-reload-final/`、`build-combat-asan/production-reload-final/`、`build-combat-tsan/production-reload-final/`。未过滤全量实测 **657 total = 653 executed PASS + 4 既有 SKIP + 0 FAIL（371.83 秒）**（`build-baseline/production-reload-final/07-full-ctest.log`），SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计 PASS；仓库合同 **3/3（3.58 秒）**（`build-baseline/production-reload-final/08-repo-contracts.log`），默认 no-tests 全量后复建通过（同目录 `09-no-tests-after-full.log`），Snowflake-enabled no-tests 此前已通过。首轮验证提交 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4` 的三项最终 HEAD 合同 **3/3 PASS（173.26 秒）**（`build-baseline/production-reload-final/10-final-head-contract-218d50f9.log`）；远端由本地祖先 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f` 在干净工作区 fast-forward 至该 SHA，无强推或 master 合并，CI NOT RUN（Actions 为空，不是 PASS）、PR=[]。Step 6 最终状态事务执行中，提交不预写自身 SHA，须在该提交重跑同三项合同后 fast-forward，最终 SHA 由最终 ls-remote/交付回复记录。macOS 35 仅配置，生产 full-process TSan 因已知 Lua longjmp 边界 NOT RUN（无通过证据），未为制造失败而重跑。
  - 2026-12-11 正式 `core_app --connect` 已接入 canonical BRCE receive：固定 handle `{1,1}`/`{2,1}` 的 User/Chaser 身份、只读战斗 state/十一项 stats、最新完全相同事件幂等和更高代健康失效均已实现。提交为 `22131d34289b30d6014192ca03441c33416de4c0`、`723444ce1497fd3fa152c9ae75bd7f183cb35d10`、`64ff9290f68243310d740c35061bb6fa8f3a34b1`。直接 10/10、canonical-peer 全 kind 与真实生产服务端 SHOT/DAMAGE 三组合是不同证据；Task 2 focused 10/10，macOS 37 仅配置。agent-787 最终 scoped 复审三项 ADDRESSED、deferred Minor 已解决；Task 3 final-code 门禁见文末新鲜记录；首轮 Step 5 已普通 fast-forward 至 `201271a53977d30eab8b2783689c8d4ec8f166d8` 并经 `ls-remote` 确认，CI NOT RUN（无 Actions 行，不是 PASS），PR=`[]` 且未创建。最终状态 HEAD 不预写自身 SHA，后续合同与 Step 6 fast-forward 仍 PENDING。详见 `CRY-NETWORK-REMOTE-COMBAT-001`。
  - 2026-12-11 正式 `core_app --connect` 的当前 combat 8-schema Aspect 接收与 BRCE 收敛已由 `48ab8edd3238e59a2e372012d25f7c250ee88d02`、`796b1ece81a9766d018857b5e706c43281c88059` 和评审修复 `b0db0936b4d6aad5eb7cd7d9643bedcd66f418ce` 实现。独立 receiver 拥有 manager/session/三槽 store 和两个固定逻辑对象，按目标 record epoch、严格 sequence、health/dead/flags 与换代规则投影。直接 **13/13 + 8/8**、Task 2 **12/12**、修复后 **15/15** 是 focused 证据；canonical DEATH/REVIVE 不属于真实生产服务端，真实三组合只证明 SHOT/DAMAGE+Aspect。新增 `CRY-NETWORK-REMOTE-COMBAT-ASPECT-001`，不升级旧条目。最终修复 `b7fe43812181f6bca0ae60ad797724b4335a5222` 经 agent-793 scoped 复审两项 ADDRESSED、无新破坏，deferred Minor 关闭；fresh focused/fuzz/no-tests/sanitizer/完整全量与仓库合同均通过，未过滤复跑 **662 = 658 执行 PASS + 4 SKIP + 0 FAIL（370.31 秒）**。精确验证 HEAD 合同见 Task 3 report；首轮 Step 5 已从 `9cf0398b407e5418d73554e0d36a35edfffa915f` 普通 fast-forward 到 `00ec0ebfcde816ac0d4825e2215abbb95d17f969` 且 `ls-remote` 一致，CI NOT RUN（Actions 无行）、PR=`[]`，无强推/master 合并。Step 6 最终状态提交不包含自身 SHA、不声称已推送，须 fresh 合同后由 controller 最终推送，此前 PENDING。macOS Snowflake **39** 仅配置，生产 full-process Lua/core_app TSan NOT RUN。
  - 2026-12-12 正式 `core_app --connect --scenario --input-bindings` 已能由共享 ActionMap 的 `fire` 按下边沿发送 canonical BRCF，并只以匹配 level/transaction 的 SHOT 解除 quit 等待；接收仍只读，客户端无权威 kernel。实现 `552b5b1c`、`876d52d3`、`0c381d17`、`827be58f`、`6fca95c9`；组件 13/13（输入游标修复后 15/15）、canonical fire/reload/timeout/EOF 和真实生产服务端/正式客户端两进程回路 PASS，四项定向变异 RED→恢复 GREEN。新增 `CRY-NETWORK-REMOTE-INPUT-FIRE-001`，旧 fire-only 条目不升级。Task 6 fresh 门禁：未过滤 673 = 669 PASS + 4 SKIP + 0 FAIL，ASan/TSan 适用选择通过；验证提交 `d20f6febe51f061e8213e017da60b96390a032cb` 三项 HEAD 合同 3/3，并已从 `1b8a23f34fb6887be9f406f5f65ba9fda235c2bf` 首轮普通 fast-forward 推送（`ls-remote` 一致）；CI NOT RUN（Actions 无行），PR=`[]`；最终状态提交不含自身 SHA，须重跑三项合同后由主代理 fast-forward，此前 PENDING。生产 full-process Lua/core_app TSan NOT RUN，macOS 49 仅配置（终审修复轮 46→49）。
- **仍缺：**
  - 生产客户端 BRCF 的通用部分：通用相机/瞄准与真实 muzzle、完整 Cry ActionMap activation/修饰键/hold、自动武器节奏、预测/回滚和多 sender 回执关联（受控拓扑下的输入→BRCF 开火已交付，见上）。服务端 `max_distance` 的武器描述符上限、Session/kernel 两层封顶和 core_app 2000 配置已由 2026-12-26 切片交付（见文末补充）；逐武器 projectile 飞行距离不在该交付内。
  - 2026-12-12 hitscan 服务端起点：注册回调的 `BreakCombatSession` 以服务端起点（core_app 为 User 位置 + 0.25 眼高）射向客户端声称命中点结算 hitscan，客户端 origin 不再决定起点和遮挡；回调失败/非 finite/退化/重合时拒绝且不标记 replay。`max_distance` 仍来自客户端；本项交付时 projectile 发射参数也来自客户端（Cry 普通子弹 CBullet 经 `NetShoot` 从服务端起点发射），该缺口已由下一项收窄；hitscan 射线截断在声称点是 Break 自身限制；散布、helper/weaponPosition、准星辅助、回溯起点不交付。证据 `CRY-NETWORK-HITSCAN-SERVER-ORIGIN-001`（Session unit + core_app component + 测试客户端/真实服务端两进程 Linux loopback）；生产 remote fire 走 projectile 路径，未覆盖 hitscan 分支（弹丸路径自 `19d22cda` 起调用同一回调）。Task 4 fresh 门禁（代码 HEAD `4b07f149`）：未过滤 674 = 670 PASS + 4 SKIP + 0 FAIL，fuzz 36/36，ASan+UBSan/LSan 36/36，origin_tamper ASan 重复 10/10、普通树 0/20 失败，TSan 直接 153/153；生产 full-process Lua/core_app TSan NOT RUN；macOS 50 仅配置。首轮交付已将 `origin/cryengine-behavior-parity` 从 `2b10771de8ff2b38e31f9bba0cd6bdb454d553cc` 普通 fast-forward 到验证提交 `c898552b68c699fcc51e0f698f527768caeaf908`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。验证提交精确 HEAD 三项合同 **3/3 PASS（173.20 秒）**。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。
  - 2026-12-12 projectile 服务端起点：注册回调时，弹丸与 hitscan 共用同一 helper，从服务端起点（User 位置 + 0.25 眼高）射向客户端声称命中点发射，BRPJ SPAWN 初始位置/方向为服务端值，飞行不截断（仅此一点与 Cry `Launch` 一致；继承速度未按开火方向点积缩放）；拒绝条件与 hitscan 相同且在占用 pending/发射前。证据 `CRY-NETWORK-PROJECTILE-SERVER-ORIGIN-001`（source-derived + Session unit + 测试客户端/真实 core_app 服务端两进程 Linux loopback `test_core_app_network_combat_projectile_origin_tamper`）；诚实模式不区分起点来源，生产 fire-only/remote fire 路径不检查起点，只靠既有数值回归。该切片时仍缺射程上限（已由 2026-12-26 切片交付，见文末）、散布、准星辅助、helper/weaponPosition、回溯起点、继承速度按开火方向点积缩放（Cry `GetFiringVelocity`）、serverSpawn 弹药类型（Cry 沿用客户端参数，Break 无对应类型）。fresh 门禁（代码 HEAD `34b91b38`）：未过滤 675 = 671 PASS + 4 SKIP + 0 FAIL、fuzz 36/36、ASan 37/37（两项 tamper 各 10/10）、TSan 直接 157/157；既有 `test_core_app_network_remote_projectile_production_lethal` 偶发失败（`576b8392` 8/120、HEAD 3/190，第 16 发偶为 BLOCKED）不是本切片引入，待下一切片修复。首轮交付已将 `origin/cryengine-behavior-parity` 从 `576b839200a8df83eda17a9066988a53b456755f` 普通 fast-forward 到验证提交 `7a80023bf262f56e8e41f0ad01a1a7b833fdceee`，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**（不是 PASS）；PR=`[]` 且未创建；无强推或 master 合并。验证提交精确 HEAD 三项合同 **3/3 PASS（179.01 秒）**。本最终状态提交不包含自身 SHA、不声称自身已推送，其精确 HEAD 须重跑三项合同后由主代理 fast-forward，此前 **PENDING**。macOS 51 仅配置。
  - 通用 Aspect schema 协商、通用多人/NPC/跨 World 身份和真实远端 Actor 表现；当前固定 combat 8-schema 的 Aspect receive 及 BRCE/Aspect 收敛不再列为完全缺失，BRCE receive 也不再列为完全缺失。生产服务端到正式客户端的 DEATH/REVIVE 回路已交付：`--combat-auto-revive`（`d2b62b5f`）与 `test_core_app_network_remote_input_revive`。
  - Session/bridge 接线已由 `a900c257` 交付：BRWD message ID、registry、fragment 映射、认证 phase、completion drain 都在 `0x400A`/`0x400B` 上，见 `docs/design/session_protocol.md` 2026-11-24 的 BRWD session 补充。
  - 完整 sanitizer suite 与远端验收仍未完成。`core_app` 网络默认 OFF；生产服务端的 World 自动 rebaseline 已由 `net_world_advance_level()` 交付。2026-12-10 新增正式 `core_app_remote` 和 `core_app --connect` 只读 World 接收器，已由生产进程间的 TLS/AUTH/full/delta/换代验证；它不是共享 live World 或完整游戏客户端。
  - 2026-12-10 已有独立客户端真实角色预测、权威校正和 pending 回放证据（`test_core_app_network_character_prediction`），使用 76 字节 BRLC、真实 BRCC 和 `BreakPrediction`。生产客户端已由 `11393b37` 交付只读 World 接收器，预测器接线由 `3c907e3a` 交付；仍缺跨连接共享 live World 与跨机/远端验收；本项不再描述为真实角色回滚或生产 World 接收完全未实现。
  - 认证后端、分布式 Cell、Lua logic callback、editor RPC（`runtime_network.md:19`）。
  - QUIC：Windows、IPv6、连接迁移上报、datagram 与 `break_replay_window` 接线（`quic_transport.md:248`）。
  - 让网络 lane 在 CI 中真正运行：需要 Snowflake 凭证，或不依赖私有仓库的构建方式。

### 7. UI / 输入

- **Break 现状：正式 runtime；Compose 为 focused/test-only。**
  - `myui_core`：retained 控件树、布局、CSS、YAML loader、MVVM、图表，以及 soft/GLES2/GL/Vulkan 四种 canvas。
  - 文本：可选 HarfBuzz 与 SheenBidi，UAX#14 官方语料 60,487/60,487 边界通过（`myui_remaining_work.md:2020`）；焦点与 IME 已有（`myui_integration.md` 约 2037-2047 行）。
  - `break_myui`（myui 桥接与 debug UI）被 `engine_demo`、`dxx_break`、`editor` 链接。
  - PAL：dummy/wayland/win32/cocoa/screen；Linux 只支持 Wayland，`MYUI_PAL=x11` 直接报错。
  - 输入：键鼠、手柄、ActionMap 整表重绑定（进入 `core_app`），Wayland/Win32 触摸，Linux/Windows 手柄振动。
  - `mycompose`（C 与 C++20 的 Compose + MVI）只被测试链接。
  - 编辑器 I18N 支持 en-US/zh-CN 运行时切换。
- **仍缺：**
  - 无障碍；UI 编辑器；可持久化的输入绑定配置资产已由 `input_bindings` 文本格式与 `core_app --input-bindings` 交付（文件未列出的动作保留内置默认；core_app 不认识的动作名使运行在启动前失败并报出该名字，此时 `--level-users-record` 已有的文件不会被截断；code/pad 的取值范围与 `break_kernel_bind_actions` 一致，能解析的文件就能绑定）；编辑器内的重绑定 UI 仍缺。
  - Vulkan/GL 真实窗口的运行时协商矩阵、HiDPI/输入/IME/显示设备矩阵（`myui_integration.md:1863`、`:1870`）。
  - 按可见区域分帧的重排预算；Vulkan、Win32、macOS 仍全屏 present；locale-specific tailoring（`myui_remaining_work.md:2017-2020`）。
  - Cocoa/移动端/QNX 原生触摸与振动，实体触摸屏与振动设备验证（`input_extended.md:9`、`:92`）。
  - I18N 不支持 RTL 语言（`editor_i18n.md:28`、`:56`）。
  - Windows/macOS 原生 smoke 与物理设备矩阵（`myui_remaining_work.md:2022`）；QNX 真实 Screen 为 NOT RUN（`qnx_compat.md`）。

### 8. 渲染 / RHI

- **Break 现状：正式 runtime。**
  - 默认构建是多后端加运行时回退：Linux/Windows 的 `auto` 选 Vulkan 并同时链接 OpenGL，设备创建失败时回退到 OpenGL（`CMakeLists.txt:252-281`、`:353-361`；`docs/design/rhi_runtime_backend.md`）。
  - D3D12、Metal、headless 后端都在；D3D12 有构建期 DXIL，Metal 有离线 MSL manifest。`engine_demo`、`dxx_break`、`editor`、`core_app` 都经 `engine_link_rhi_backend` 链接 RHI。
  - 测试 `test_vulkan`、`test_rhi_dispatch`、`test_rhi_runtime_select`、`test_rhi_golden_parity`、`test_d3d12_warp_runtime`、`test_rhi_runtime_fallback_*`、`test_render_graph`。
  - 硬件规格分级（2026-12-06，对应 CrySystem `AutoDetectSpec` 写出 `sys_spec` 的那一步）：`platform/platform_cpu.c` 采集逻辑线程数与物理内存，`renderer/spec_preset.c` 结合 RHI 设备类型分出 low/medium/high/ultra，并映射到 `engine_demo` 的渲染缩放、FXAA、bloom、SSAO、TAA；`engine_demo` 启动时自动选择，`BREAK_SPEC` 可覆盖。medium 等于此前的默认画质。测试 `test_spec_preset`、`test_platform_cpu`、`test_main_spec_preset_contract`。设计见 `docs/superpowers/specs/2026-12-06-spec-presets-design.md`。
- **仍缺：**
  - OpenGL、D3D12、Metal 后端不报告 GPU 类型（`rhi_gl.c` 只区分软件渲染器与 OTHER，`rhi_d3d12.c`、`rhi_metal.m` 固定 UNKNOWN），规格分级在这些后端上最高为 medium；只有 Vulkan 能分出独立显卡而到 high/ultra。
  - 规格分级只到 `engine_demo` 的五项画质：没有 `sys_spec_*` 式的 CVar 分组（`engine_demo` 没有控制台，`core_app`/编辑器不用这些参数）；不读显存容量，没有驱动黑名单，也没有基准测试式的自动调优。
  - D3D12 MSAA 未接线，能力只报 1x（`rhi_d3d12.c:6286`）。
  - Metal 没有 `indirect_count`，`rhi_cmd_bind_shadow_texture` 未实现（`rhi_metal.m` 约 3196、3325 行）。
  - 设备创建成功后不再回退，D3D12/Metal 不在回退链里，Windows 上的回退未验证（`rhi_runtime_backend.md:10-12`、`:102`）；rollout JSON 的 `fallback_chain` 运行时不读取（`graphics_backend_audit.md:76`）。
  - device-lost 只锁存状态后退出，不恢复。
  - 所有后端都没有 pipeline cache（无 `VkPipelineCache`/PipelineLibrary），Vulkan 在运行时用 shaderc 编译。
  - `render_graph.c` 在 `engine` 中但没有生产调用者。
  - 真 GPU 证据：Linux 只有软件渲染；D3D12 真 GPU 与 Steam Deck lane skipped；hosted macOS Metal 降级为 headless 收据；iOS/Android 无真机证据（`graphics_backend_audit.md:88-89`）。

### 9. 物理

- **Break 现状：正式 runtime。**
  - `engine` 内编入 `physics.c`、`physics_task.c`、`physics_replay.c`、`physics_sync.c`、`ragdoll.c`、`vehicle.c`、`rope.c`、`cloth.c`、`destructible.c`、`soft_body.c`、`bvh.c`、`character.c`（`CMakeLists.txt:1201-1212`）。
  - 已有约束：距离、球铰、铰链、滑轨、锥 twist。
  - 确定性：去掉 `rsqrtss`，物理与数学源码按 `-ffp-contract=off` 编译，使用确定性 `math_atan2f`/`math_sincosf`；平移、旋转、铰链三组金标准哈希在 x86-64 与 arm64 上逐位一致（`physics_extended.md:172-197`）。
  - 接触求解与积分并行，结果与串行逐位相同，`main.c` 已挂上 `TaskSystem`。
  - 生产调用：`engine_demo`（刚体同步、CCD、并行调度）、`core_app`（载具、布娃娃、角色控制、`physics_sync` 修正编码）。
  - 测试 `test_physics*`、`test_ragdoll`、`test_vehicle`、`test_character`、`test_rope`、`test_cloth`、`test_soft_body`、`test_destructible`、`test_core_app_lifecycle_vehicle`、`test_core_app_lifecycle_ragdoll`。
- **仍缺：**
  - 绳索、布料、软体、破坏在 `main.c` 与 `apps/` 中没有调用，只有测试。
  - 碰撞过滤：已交付 layer/mask（`physics_body_set_collision_filter`，双向判定 `(a->layer & b->mask) && (b->layer & a->mask)`，默认 layer 1 / mask ~0 与旧行为一致；判定在窄相之前，被过滤的碰撞对不花窄相开销；`physics_raycast_filtered` 按同一位掩码过滤射线命中；CCD 的静态与动态两遍扫掠也按同一规则跳过被过滤的物体；修改某物体的 layer/mask 会唤醒该物体和所有动态物体；layer 为 0 的物体不被任何带过滤的射线或扫掠命中；角色控制器的胶囊按 `CharacterController.collision_layer/mask` 走同一规则；`physics_sweep_test_filtered` 提供带掩码的扫掠；layer/mask 随快照与 revive 保留，并计入 `physics_state_hash`；车辆悬挂的扫掠用 `physics_sweep_test_for_body` 按底盘的 layer/mask 双向过滤；被过滤的碰撞对不把两个物体并入同一个并行求解岛）。车辆下车检测的扫掠有意不过滤：它检查的是乘员的落脚空间，乘员的过滤设置与底盘无关。*group* 由“一位 + 排除该位的掩码”表达，没有单独的 group API。
  - 射线轮不模拟轮胎几何或 Pacejka；布娃娃最多 32 骨、没有自碰撞过滤组（`physics_extended.md:133`）。
  - 约束求解不并行；演示世界容量 256，达不到并行积分阈值（`physics_extended.md:215`）。
  - 客户端物理预测与校正：2026-12-10 独立测试客户端已完成真实角色 BRLC 校正与 pending 回放；`core_app` 仍只在服务端编码修正（`physics_sync_encode_correction`），没有生产代码调用 `physics_sync_apply_received`。独立客户端证据不等于完整生产角色客户端或通用修正接收端已经接入。
  - 跨平台确定性：金标准之外的场景，以及布料、绳索、软体、破坏、滑轨不在 arm64 选择中（`physics_extended.md:162`）；MSVC 若开 `/arch:AVX2` 需补 `/fp:contract-`。

### 10. 音频

- **Break 现状：正式 runtime。**
  - `src/audio/*.c` 全部编入 `engine`（`CMakeLists.txt:1213-1223`）：miniaudio 设备、bus、命名声音事件与重触发策略、音乐 playlist 与交叉淡化、滤波/延迟/混响 DSP、射线遮挡与距离衰减、HRTF、PCM 流（sinc 重采样、声像、ITD）、采集、AEC、残余回声抑制、频谱降噪、AGC、对齐器、漂移补偿、WAV。
  - 生产使用：`core_app_runtime` 的 `core_app_audio.c`（三种模式、设备重开、命名设备切换）与 `core_app_voice.c` 语音泵；`editor` 的 `editor_audio_sink.c`；`engine_demo` 的 bus 与流。
  - 测试：20 余个 `test_audio*`（含 `test_audio_realtime_contract`），以及真机 lane `test_core_app_audio_device`、`_named_device`、`_voice_device`（无设备时以 77 跳过）。
- **仍缺：**
  - 扩展事件、音乐、HRTF、DSP 链没有生产调用者：`core_app` 仍用 `audio_play_3d_source`（`core_app_audio.c:419`），拾取声只发 PLAY_3D、不跟随用户移动。
  - 没有任何听测结论，没有真实麦克风/扬声器验证（`audio_extended.md:16`、`:386`）；arm64 只有 QEMU 证据（`:453`）。
  - 语音编码只有 IMA ADPCM（BRV2），没有 Opus；多声道 AEC 与立体声参考未做（`audio_extended.md:211`、`:223`）。
  - 对端混音器自 2026-12-23 起接入生产客户端 `--connect`（`0x4007` 转发按来源进 `BreakVoiceMixer`，此前缺口见 `core_app_integration.md:1776`）；`f536d925` 已把普通与 concealment 混音帧经 AudioSystem PCM stream 播放，仍有 FAKE render 与 null 后端证据。真实听测与声卡验收未做。
  - 2026-12-23 `b480f844`/`5ec11149` 又接入服务端原生 `0x4006`，独立 receiver 与 PCM stream 由 AudioSystem 和 relay stream 共同混音，不伪造来源 session；`254fabba` 保持未启用 `--voice-relay` 时的原生接收关闭。真实生产服务端/客户端 null 回路及三路 FAKE render 已验证。2026-12-24 `b9f4d678`/`c181bc60` 又把 `CoreAppVoice` 接入生产客户端上行，真实三进程 sender→server relay→receiver 已验证至少 20 帧与接收播放；Opus、空间化、真实听测和声卡仍开放。
  - 音频资产管线：未核实。

### 11. 资产 / 热重载

- **Break 现状：正式 runtime。**
  - `engine` 内：`asset.c`、`async_loader.c`、`decode_pipeline.c`、`hotreload.c`、`vfs.c`、`mipmap_stream.c`（`CMakeLists.txt:1194-1199`），提供 VFS 目录/PAK 挂载与安全校验、异步加载、mip 流式、多平台文件监视。
  - `runtime_core` 内：`asset_graph`（依赖图、加载顺序、环与缺失检测、失效传播）、`scene_manifest_graph`、staged reload（失败保留旧版本）、依赖驱动 reload。
  - 编辑器：场景、shader、图片/纹理、场景纹理热重载。
  - VFS 挂载管理（2026-12-06，CrySystem 补齐子项目 5，设计 `docs/superpowers/specs/2026-12-06-vfs-mounts-design.md`）：`vfs_mount_dir_priority`/`vfs_mount_pak_priority` 返回可卸载的 `VFSMountId`，查找顺序为优先级高者先、同优先级后挂载者先；`vfs_unmount` 释放 PAK 资源并压缩挂载表，旧 id 失效。`core_app` 换关卡根目录改用 `vfs_unmount`，不再直接改 `mount_count`（源码契约 `test_core_app_vfs_contract`）。
  - PAK v2：每条目 CRC-32（IEEE），`vfs_open` 读取时校验，不符返回 NULL 并计入 `vfs_crc_failures`；v1 仍可挂载读取（无校验）。`packer` 与 `vfs_pak_write` 写 v2，`verify_pak --self` 不需要源目录即可校验一个 pak，编辑器资源浏览器列出 pak 时显示格式版本与校验失败数。CRC-32 只用于发现损坏，不是安全校验；防篡改由 `break_update` 的签名 manifest 负责。
  - 工具：`packer`/`verify_pak` 对打不开的目录、列举失败、无法分类的条目、大小查询失败，以及输入在扫描大小之后变短、变长或内容改变都直接报错中止（fail-closed），4GiB 上限有动态测试（`docs/testing/resource_tools_pal.md`）。
  - 测试 `test_vfs`、`test_crc32`、`test_async_loader`、`test_hotreload`、`test_asset_graph`、`test_scene_manifest_graph`、`test_runtime_reload_deps`、`test_editor_scene_deps`、`test_packer_roundtrip`、`test_pak_tools_fail_closed`、`test_core_app_vfs_contract`。
- **仍缺：**
  - 完整导入器、派生数据缓存（DDC）、cook/package 流水线（`runtime_asset_streaming.md:316`）。
  - 跨设备依赖图、异步 GPU 上传、render-scene/SCENE_NODES 所有权、remote load/save（`editor_hot_reload.md:16`）。
  - 材质参数编辑；实体与材质之间没有数据关联（`editor_hot_reload.md:123`、`:136`）。
  - `core_app` 没有资产热重载协调器，依赖图只用于关卡加载校验。
  - 签名包与分布式资产缓存（`runtime_asset_streaming.md:14`）。
  - 相对 CryPak 仍缺：pak 压缩（需要新依赖）、pak 加密与签名（签名交给更新系统的 manifest）、目录通配枚举、文件访问记录、关卡缓存 pak 预加载。
  - Windows/macOS 实机验证。

### 12. 编辑器

- **Break 现状：正式 runtime。**
  - `break_editor` 库与 `editor` 可执行文件（`CMakeLists.txt:2037`、`:2477-2541`）。
  - 编辑能力：文档模型与撤销/重做、BSCN 存取、组件注册表、outliner/inspector、多选、3D viewport + gizmo + 相机聚焦、asset browser 与热加载。
  - 面板：profiler、network、render、audio、flow；Lua console（指令与 64 MiB 内存预算）；命令面板。
  - 其他：remote session（TLS + PSK、每客户端撤销 UNDO_OWN）、插件（面板/按钮/输入框/组件类型，`BREAK_EDITOR_PLUGINS`）、I18N、CLion 风格主题与字体。
  - 测试：27 项，包括 `test_editor_shell`、`test_editor_plugin_load`、`test_break_editor_target_contract`。
- **仍缺：**
  - PIE：F5–F8 只在当前进程内运行并回滚，不在独立 `core_app` 进程运行场景（`docs/Implementation_Status.md` 约 12791 行）。
  - 场景保真渲染：视口只画代理立方体，没有材质预览（`editor_viewport.md:57`、`:174`）。
  - Inspector 的整数、枚举、字符串字段（`editor_phase1.md:137`）；文件对话框与菜单栏（`:131`）；真正的线框光栅（`editor_viewport.md:208`）。
  - crash/trace 查看器：编辑器源码中没有。
  - render debugger 的帧捕获、逐 draw 检查、纹理查看器（`editor_render_debugger.md:9`）。
  - remote 的 WAN、权限、冲突合并、客户端选择保存路径（`editor_remote.md:157-164`）。
  - Windows/macOS 实机运行（`editor_hot_reload.md:101`、`:119`）；Windows MSVC 只有构建与部分测试证据。

### 13. 诊断 / 远程调试

- **Break 现状：正式 runtime（Lua 调试器为 focused/test-only）。**
  - `engine` 内：`profiler.c`（Chrome trace）、`trace_core_app`、`trace_merge`（多进程合并与时钟对齐）、`clock_offset`（NTP 式估计，`core_app` 网络传输实际使用）、`trace_schema.h`（`break.trace` v1）、任务图 trace 导出。
  - `runtime_core` 内：`runtime_profiler` 的关联事件与 flow 导出；`runtime_metrics` 的计数器/仪表、历史、阈值告警、边沿检测、持久化。`runtime_metrics_push_http` 提供 HTTP 推送，依赖 `break_http`。
  - 编辑器：profiler、render、network 面板，remote session（TLS/AUTH-v2、keyring 热重载与吊销、关联 ID、远程 Lua 求值）。
  - 进程内存（2026-12-06，`docs/design/system_extensions.md` 第 7 节）：`engine` 内的 `platform_memory` 采样 RSS、峰值和虚拟内存（Linux `/proc/self/status`、Windows `K32GetProcessMemoryInfo`、macOS `task_info`，其他平台不支持）；`core_app` 在 trace 中写 `event=memory stage=start|stop`；编辑器控制台命令 `mem` 显示进程内存与 Lua 控制台内存。测试 `test_platform_memory`。
  - `break_lua_debug`（断点、单步、调用栈、局部变量）只被测试链接。
  - 日志（2026-12-06）：`log.c` 支持最多 8 个带独立级别的 sink 和文件 sink；`core_app` 有 `--log-level`/`--log-file`（及 `log.level`/`log.file` CVar）；编辑器把 `LOG_*` 经暂存区送进控制台环，并提供 `log.level`/`log.console_level` 命令（`docs/design/system_extensions.md` 第 6 节）。
  - 测试 `test_profiler`、`test_clock_offset`、`test_trace_merge*`、`test_task_trace`、`test_runtime_metrics*`、`test_break_lua_debug`、`fuzz_editor_remote_smoke`。
- **仍缺：**
  - 生产部署的远程通道：WAN、多客户端管理、逐设备密钥分发/HSM（`editor_remote.md` §9）。
  - 指标采集服务端与告警订阅者：客户端推送已实现，服务端不在范围。
  - Lua 远程调试协议：设计上明确不做（`lua_debug_binding.md:23`）；`break_lua_debug` 也没有接入编辑器。
  - 线上采集的权限模型；关联 ID 尚未贯穿 session/replication 的全部路径。
  - 日志：没有分频道过滤、轮转和远程上传。
  - 内存：只有进程级总量。没有按子系统打标签的分配统计（`core/alloc.h` 的 `debug_alloc` 没有生产调用）、分配记录/回放、内存预算与告警、GPU 显存统计；`core_app` 只在开始与结束各采样一次；Windows 与 macOS 后端只做了交叉编译，未原生运行。

### 14. 崩溃上传

- **Break 现状：本地捕获为正式 runtime（`core_app`，Linux）；上传与服务端为 focused/test-only。**
  - `break_crash`（`BREAK_ENABLE_CRASH` 默认 ON）提供 async-signal-safe 捕获、`break-crash-v1` 记录、有界 spool、脱敏、上传回调与重试。`core_app` 经 `core_app_diagnostics` 链接，由 `--crash-context DIR` 开启。
  - 服务端库：`break_crash_symbolize`（ELF + Mach-O，仅 `UNIX AND NOT APPLE`）、`break_crash_cluster`（聚类与回归统计）、`break_crash_upload_http`。
  - 参考服务与工具 `break_crash_server`、`break_crash_report` 只在 `ENGINE_BUILD_TESTS` 块内构建。
  - 测试：`test_break_crash`（37 例）、`_symbolize`（45 例）、`_cluster`（26 例）、`_upload_http`（8 例）、`_e2e`（11 个场景）、`test_core_app_diagnostics`（`crash_symbolization.md:131`）。
- **仍缺：**
  - 没有发布二进制会真的上传：`core_app` 不链接也不调用 `break_crash_upload_http`（`crash_reporting.md:279`；`crash_symbolization.md:143`）。
  - 生产服务：认证上传者、按客户端限速、记录存储与保留、仪表板、告警（`crash_symbolization.md:141`）。
  - 格式与平台：没有 minidump/PE（`crash_reporting.md:226`）；Windows SEH/VEH 是 stub（`:228`）；没有 DWARF CFI（`crash_symbolization.md:140`）；没有验证 macOS 客户端生成的真实崩溃记录（`:139`）。

### 15. 在线更新

- **Break 现状：focused/test-only（没有生产使用方）。**
  - `break_update`（签名 manifest、内容寻址分块、断点续传、A/B 槽、原子激活、确认启动与回滚、渠道与灰度）与 `break_http`（HTTP/TLS、SPKI 钉扎、CRL、CONNECT 代理 Basic/Digest、OCSP stapling）均受 `BREAK_ENABLE_CRYPTO` 门控。
  - 离线签名工具 `break_manifest_tool`、`break_manifest_verify`（POSIX）；参考服务 `break_update_server` 只在测试块内。
  - 测试：`test_break_update`（21 例）、`_client`（44 例）、`test_break_http`（72 例）、`test_break_update_e2e`、`test_break_manifest_tool`。
- **仍缺：**
  - 应用接线：没有任何生产目标链接 `break_update`/`break_http`，没有发布二进制会下载更新（`update_transport.md:62`；`update_client.md:351` 的目标契约钉住了这一点）。
  - 签名密钥的保管、轮换、吊销与发布流水线（`update_client.md:346`）。
  - 生产更新服务、CDN、访问控制（`update_client.md:315`；`update_transport.md:57`）；HTTP/2、主动 OCSP、https 代理（`update_transport.md:134`）。
  - 本地 state 文件没有 MAC（`security_threat_model.md:137`）。
  - Windows/macOS 客户端未实现（`update_client.md:129`）。
  - 二进制差分包：未核实。

### 16. 安全 / 反作弊

- **Break 现状：传输安全为正式 runtime（随网络选项构建，CI 未执行）；服务器权威与客户端反篡改为 focused/test-only。**
  - 威胁模型见 `docs/design/security_threat_model.md`。
  - `break_crypto` 是 OpenSSL EVP 封装，不自造密码学。
  - `break_net` 内的安全部件：TLS 与 mTLS、CHALLENGE/AUTH-v2 HMAC、`break_keyring`（重载、轮换、吊销）、`break_enroll` 注册、admission 与每连接消息/字节限速、身份限速；`break_replay_window` 被 `break_authority`、`break_cell_link`、`break_net_quic`、`break_online` 使用。
  - `break_authority`：服务端权威输入校验库。`break_integrity`：客户端完整性检查库。两者都只被测试链接。
  - 测试：`test_break_crypto`（20 例）、`test_break_net_tls`（10 例）、`test_break_session`（53 例）、`test_break_keyring`（9 例）、`test_break_enroll`、`test_break_authority`（14 例）、`test_break_integrity`（8 例）。
- **仍缺：**
  - 服务器权威产品：没有服务端产品、网络前端和持久化，未接到 `break_session`（`server_authority.md:3`、`:55`）。
  - 客户端反篡改：没有任何目标链接 `break_integrity`，Windows/macOS 未实现（`client_integrity.md:39-40`）。
  - 凭证：硬件证明、托管/HSM、分布式吊销、Windows 权限保证、生产/WAN 验证（`transport_security.md:185`）；Windows 原生客户端 NOT RUN（`security_threat_model.md:216`）。
  - 战斗裁决：权威即时命中、生命扣减、死亡、认证连接去重和 Aspect 发布已交付，生产 `core_app` 服务端 + 独立 `test_core_app_net_client` 的真实 Snowflake loopback 已验收；匀速点弹丸的初速度继承、后续扫掠、帧开始到期和延迟伤害也已交付。首次 Actor 碰撞的可移植距离衰减、最小伤害 5、可信 core_app 配置和 Session 一致性现已交付，见 `CRY-ACTION-PROJECTILE-DAMAGE-DROP-001` 及 `docs/design/items_weapons.md`、`online_session_network.md` 的 2026-12-10 条目。仍缺完整 projectile 物理/其它参数与表现、近战/爆炸、完整多人 Actor 分配、完整生产客户端和公网/跨机验收；衰减专用 loopback、CLI、动态参考差分、实体硬件和跨机仍未执行。客户端只消费权威事件/状态，不是伤害授权方。

### 17. 大世界 / 流式

- **Break 现状：客户端流式为正式 runtime；分区与交接为 focused（库与测试，没有服务端产品）。**
  - `world_stream*` 在 `engine` 内：64 m 块驻留与卸载、任务系统写回、VFS `tile_<x>_<z>.bin` 加载。
  - `break_replication_core` 提供 `break_aoi`（空间网格、Witness、owner/dormant/relevancy、滞回）、`break_replication`（Real/Ghost、带宽预算、分片编解码与重组池超时/驱逐）、`break_cell_partition` 与 `break_cell_handoff`（含按负载拆分/合并）；`break_cell_link`（`BREAK_ENABLE_CRYPTO`）负责跨进程交接传输。
  - 这些库经 `break_net` 与 `break_online` 在网络选项开启时进入 `core_app`。
  - 测试 `test_world_stream_job`、`test_world_stream_world`、`test_break_cell_handoff`、`test_break_replication_fragment`、`test_break_replication_session`、`test_core_app_network_world_prediction_interest`。
- **仍缺：**
  - 分布式 Cell 服务与世界持久化：只有库与进程内/本机测试，没有服务端部署（`runtime_network.md:19`）。
  - 接收方 inbound 应用到 simulation、共享 live World；预测回滚已交付生产客户端（`3c907e3a`，`runtime_network.md:473`）。
  - 完整资产链（`ecs_snapshot_replication_aoi.md:283`）。
  - `core_app` 的兴趣裁剪默认不裁剪固定诊断对象，需 `--level-user-interest-radius` 加 `--interest-cull-fixed-objects`（`de96f8af`，`runtime_world_aoi_integration.md:245`）；`break_aoi` 网格未接入 `core_app`。
  - 流式 IO 优先级与大世界工具链。

## 与 Break 的比较边界

1. **比较的是能力边界，不是代码量。** CryENGINE/BW191 的架构文档是仓库内参考资料，Unreal 资料是 UE5.8.3 源码抽取导航；它们不能证明所有发行版、平台或线上服务能力。
2. **局部 API 不等于产品能力。** 一个库有 API 和测试，不等于有生产使用方；“跨模块的共同边界”列出了已交付但未被生产目标使用的库。
3. **证据分级。** 架构定位、源码存在、编译成功、headless/focused 测试、真实设备运行和可比基准是不同等级，不能互换。软件渲染 lane 的像素结果不等于真 GPU 证据，CI 中 UNAVAILABLE 的 lane 不算通过。
4. **外部未知不补齐。** 现有参考资料没有直接确认的外部模块、版本、平台、服务或安全性质，保持“资料不足”。
5. **范围。** 2026-12-06 的改写只改本文件，不改源码、CMake 或测试；“仍缺”是待立项清单，不是交付承诺。

## 来源与限制

- Break 状态主来源：2026-12-06 起为源码路径、`engine/CMakeLists.txt` 的目标与链接行、CTest 注册的测试名和 `docs/design/*.md`；[`docs/Implementation_Status.md`](../Implementation_Status.md) 与 [`docs/Architecture_Overview.md`](../Architecture_Overview.md) 作为交付日志参考，其中部分早期表述（例如编辑器“待创建”）已过时。
- CryENGINE 参考：[`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md)。该文件描述 CryENGINE v3.1.2 的仓库结构与模块概览，不是本阶段重新核验的完整源码审计。
- BW191 参考：[`docs/BW191_Architecture.md`](../BW191_Architecture.md)。该文件描述客户端、服务端 Cell/BaseApp、工具与脚本概览，不足以证明每个产品模块的运行时细节。
- Unreal 参考入口：[`docs/ue5.8.3/README.md`](../ue5.8.3/README.md)，并链接到本目录的 `design/01~32`、`appendix/` 和 `PROGRESS.md`。README 明确列出抽取器覆盖范围和第三方/平台闭源限制。
- Inventory 限制：阶段 1 写作时仓库没有三份 inventory 文件；它们现已存在于本目录，但外部证据部分在 2026-12-06 改写中没有重新逐项交叉复核。
- 覆盖统计：17/17 模块已逐节覆盖。当前状态一节每节包含 Break 现状与仍缺；外部证据、影响和建议见附录原文。正式 runtime、focused/test-only、产品级未实现和资料不足均有明确使用场景；外部引擎未核验的细节不作推测。

## 补充证据修订（2026-10-22）

### 修订背景

本次补充勘察取得 CryENGINE v3.1.2 实际源码树与 BW191 设计文档树（详见 [`cryengine_inventory.md` 附录 A](cryengine_inventory.md)、[`bw191_inventory.md` 附录 A](bw191_inventory.md)、[`feature_matrix.md` 补充证据修订](feature_matrix.md)）。三份阶段 inventory 现已全部存在并含源码/文档级补充证据，正文“来源与限制”中“本次读取时仓库没有三份阶段 inventory 文件”的限制已解除。

### 外部证据状态变化（Break 缺口不变）

以下只更新外部证据侧的描述，**Break 的缺口、影响与后续建议全部维持正文原状**：

- **第 4 节（任务）**：CryENGINE 的 `IThreadTask`/`StreamEngine` 任务机制与 BW191 的 MainLoopTask/BgTaskManager 现有源码/文档证据，不再是 `资料不足`。
- **第 5 节（线程/消息）**：CryENGINE 的 CryThread 平台原语族与“无统一消息总线、gEnv 接口互访”结构、BW191 的“客户端无独立渲染线程 + 单 Mercury 主线程 + cstdmf 同步原语”模型现有证据。
- **第 13 节（诊断/远程调试）**：CryENGINE 的 IRemoteControl/内置 HTTP/DebugKit/LuaDebugger 与 BW191 的 Watcher/Python 远程端口/web_console 三层体系现有证据。
- **第 14 节（崩溃上传）**：CryENGINE 客户端侧（DebugCallStack/WER/JiraClient）与 UE 的 CrashContext/CrashReportClient 现有证据；BW191 仍仅弱证据（Reviver/geh/stack_walker）。所有外部引擎的服务端符号化/聚合闭环仍 `资料不足`。
- **第 15 节（在线更新）**：CryENGINE 的 DownloadManager/HTTPDownloader 与 UE 的 ChunkDownloader/MobilePatchingUtils/BuildPatchServices 现有证据；BW191 仅 digest 校验/受控关闭弱证据。各引擎的签名/回滚/灰度完整闭环证据仍不完整。
- **第 16 节（安全/反作弊）**：CryENGINE 的 AntiCheat/DefenceContext + AES + 密钥交换 + 认证链、BW191 的 RSA/Blowfish/防重放/限速登录链、UE 的 Online 子系统 EOS AntiCheat 插件条目现有证据；产品级反作弊部署闭环仍 `资料不足`。

### 对 Break 缺口的补充说明

外部证据升级不改变 Break 侧任何状态，但使两处对比更具体：

1. **线程/消息缺口**：BW191 证明“单线程渲染 + 明确锁纪律”可以支撑大型 MMO 客户端，UE 证明 GT/RT/RHI 分离是高吞吐路线；Break 的 Stage 2 线程模型设计（`docs/design/runtime_thread_model.md`）在两者之间选择了显式线程域 + 消息/命令队列，该选择现有两个反例边界可参考：不要退回 BW191 式主线程全包，也不必一步到位 UE 式全分离。
2. **安全缺口**：CryENGINE 与 BW191 的证据表明“认证 + 信道加密 + 服务端权威 + 限速/防重放”是引擎层可交付的最小闭环；Break 第 16 节的后续建议（threat model → 加密认证 → 重放防护 → 审计）与该最小闭环一致，可按 Stage 5 子项目拆分独立验收。

## 补充证据修订（2026-11-15）

### 修订背景

正文与 2026-10-30 补充里的若干「仍缺」项已在后续提交中交付。本节按当前 `master` 重新核对，只记录有源码和测试证据的状态变化，不改写上面的原文。核对用的构建树是 `build-core-app-master`：全量 CTest 401/401 通过，下面列出的定向测试也都在这棵树里通过。

### Break 状态变化

- **第 9 节（物理）**：`engine/src/physics/` 现有刚体、BVH、角色、载具、布料、绳索、软体、布娃娃和可破坏体。定向测试 `test_physics`、`test_physics_hinge`、`test_physics_slider`、`test_physics_cone_twist`、`test_physics_identity`、`test_character`、`test_vehicle`、`test_cloth`、`test_rope`、`test_soft_body`、`test_ragdoll`、`test_destructible` 通过。状态由「已具基础」升为「正式 runtime（局部）」。仍缺：并行 solver、网络同步和回放。
- **第 10 节（音频）**：`engine/src/audio/` 有 DSP、流式播放和扩展模块；`core_app_audio` 使用 256 项命令队列，并有真实设备通道 `test_core_app_audio_device`。`test_audio`、`test_audio_dsp`、`test_audio_extended`、`test_audio_realtime_contract` 通过。仍缺：网络语音和音频编辑工具。
- **第 12 节（编辑器）**：编辑器 remote 已支持 HISTORY、SAVE、SET_FIELD（含 bool 字段）、多设备 keyring 与吊销，以及 RENDER 消息，见 `docs/Implementation_Status.md` 的 2026-10-30 与 2026-11-14 条目。`test_editor*` 共 16 个测试。仍缺项同 2026-10-30 补充。
- **第 14 节（崩溃上传）**：2026-10-30 补充所列缺口已交付。`break_crash_symbolize` 读取 ELF 符号并恢复最多 32 帧；`break_crash_cluster` 负责签名、回归统计和去重；`break_crash_upload_http` 是 HTTP 上传实现；`break_crash_server` 是参考收集服务，要求 TLS。见 [`docs/design/crash_symbolization.md`](../design/crash_symbolization.md)。`test_break_crash*` 与 `test_break_crash_e2e` 通过。仍缺：生产部署的收集服务、minidump 格式、Windows/macOS 符号化。
- **第 14 节（崩溃上传）追加**：2026-11-17 符号库支持 Mach-O。`break_macho_symbols_open` 读单架构 64 位小端 Mach-O（x86_64、arm64）的 `LC_SYMTAB`，构建 id 取 `LC_UUID`；`break_crash_symbols_open` 按 magic 分派，符号库用它。见 [`docs/design/crash_symbolization.md`](../design/crash_symbolization.md) 第 2 节。仍缺：生产部署的收集服务、minidump、Windows 符号化、arm64 帧展开、fat 文件。
- **第 15 节（在线更新）**：真实传输与参考服务端已交付。`break_http` 是有界 HTTP/1.1 客户端，强制 TLS 1.2 以上、要求 CA 文件并校验主机名；另有参考服务端 `break_update_server`，`test_break_update_e2e` 覆盖灰度拒绝、断点续传、篡改块拒绝和 manifest 验签失败。见 [`docs/design/update_transport.md`](../design/update_transport.md)。仍缺：生产更新服务、HTTP/2、代理、证书吊销与钉扎；目前没有发布二进制链接 `break_http`。
- **第 16 节（安全/反作弊）**：服务端权威参考引擎 `break_authority` 和客户端完整性信号 `break_integrity` 已交付，见 [`docs/design/server_authority.md`](../design/server_authority.md)、[`docs/design/client_integrity.md`](../design/client_integrity.md)。`break_integrity` 只观察和上报，不作为授权输入；契约测试禁止它导出任何「放行/拒绝」类函数。`test_break_authority`、`test_break_integrity` 及其 target contract 通过。仍缺：服务端产品与持久化、凭证 provisioning 和轮换。
- **第 17 节（大世界/流式）**：`test_world_stream`、`test_world_stream_job`、`test_world_stream_world`、`test_mipmap_stream`、`test_ecs_replication`、`test_net_replication` 通过。`break_aoi.c` 现在属于 `break_replication_core`（`engine/CMakeLists.txt` 第 827 行）。`break_net` 和 `break_online` 链接这个库；`core_app` 在 `CORE_APP_ENABLE_NETWORK` 与 `BREAK_ENABLE_SNOWFLAKE` 都开启时链接 `break_net`。因此 AoI 已不再是 test-only，但仍不在 `engine` static library 中，离线构建也不链接它。状态由「focused/test-only」改为「可选 runtime 组件」。分布式 Cell 服务和跨分区 authority handoff 仍未实现。

### 未变化

第 1–8、11、13 节的 Break 缺口维持正文和 2026-10-30 补充的描述，本次核对没有发现足以改变状态的新证据。

## 补充交付记录（2026-11-15 第二批）

本节只记录 2026-11-15 新交付的项，不修改上文状态描述。证据见 `docs/Implementation_Status.md` 同日条目。

- **第 13 节（诊断/跨线程关联）**
  - Runtime Core 消息和 profiler 事件带 `correlation_id`，`break_runtime_correlation_next()` 发号（`a4614457`）。
  - `break_runtime_profiler_export_flows` 把关联事件导出成 Chrome trace slice 和 flow 事件（`26e15d63`）。
  - 网络 envelope 新增可选 8 字节关联扩展，标志位 `0x0010`；不带 ID 的帧与原格式逐字节相同（`e507ef37`）。
  - `BreakNetMessageView`、owned message、adapter 收发路径传递 ID，新增 `break_net_reactor_send_correlated`（`937b69e9`）。
  - 编辑器远程响应回带请求 ID（`32a01091`）。
- **第 12 节（编辑器）**
  - Ctrl+Shift+P/D/L 诊断快捷键（`478a0aee`）。
  - F5–F8 play mode：进入时记录 history mark，停止时回滚场景（`0d06c0bb`）。这不是独立进程的 PIE。

仍缺：session 层与 Runtime Core 消息之间的 ID 映射，以及统一 trace schema。CI 不构建 Snowflake 网络目标，所以网络相关测试只在本地 Snowflake 构建树 `build-net-master` 里跑过（405/405）。

## 补充交付记录（2026-11-15 第三批）

本节只记录新交付的项，不修改上文状态描述。

- **第 13 节（诊断/跨线程关联）**
  - session 层回复 CHALLENGE 时，AUTH 帧回带 CHALLENGE 的 `correlation_id`（`9a958b68`），测试 `break_session_challenge_auth_reply_echoes_correlation_id`。上文「session 层与 Runtime Core 消息之间的 ID 映射」中，session 握手这一段已覆盖；core_app 快照路径仍未映射，因为快照目前只进入 inbox 计数，没有可观察的消费者。
- **第 9 节（物理）**
  - 世界快照 `physics_snapshot_save/restore` 和状态哈希 `physics_state_hash`（`65884bb1`）。
  - 输入录制与回放文件格式 `physics_replay.{h,c}`，`physics_replay_run` 返回 OK、DIVERGED 或 INVALID，并给出第一处分歧的记录下标（`03564f30`），测试 `test_physics_replay`。
  - 仍缺：并行 solver、网络同步、跨平台确定性。回放只保证同一构建、同一平台上的结果一致。
- **第 15 节（在线更新）**
  - `break_http` 支持可选的 SPKI SHA-256 钉扎，最多 8 个 pin，在 TLS 握手成功后比较（`21fd9e02`）。见 [`docs/design/update_transport.md`](../design/update_transport.md)。
  - 仍缺：代理、证书吊销（CRL/OCSP）、HTTP/2；发布二进制仍没有链接 `break_http`。
- **第 9 节（物理）追加**：`physics_sync` 提供基于 `physics_state_hash` 的 desync 检测报文和快照修正包（`a33587ea` 及后续提交）。它解决的是「发现分歧并整体恢复」，还不是增量状态同步，也没有接入网络层。
- **第 12 节（编辑器）追加**：插件系统的第一步是命令注册表 `editor_plugin_cmds`，插件可以向命令面板贡献命令，卸载前按 owner 移除。命令面板接入和 `break_plugin` 加载流程的接线还没做。
- **第 12 节（编辑器）追加**：命令面板已列出并执行插件命令。剩下的是编辑器在加载 `break_plugin` 插件时调用注册表，以及插件提供面板或检查器扩展。
- **第 12 节（编辑器）追加**：插件宿主桥 `editor_plugin_host` 已交付，真实动态库插件能通过 `break_plugin` 加载并向命令面板注册命令，失败加载不会留下命令。仍缺：编辑器启动时发现和加载插件、插件面板和检查器扩展。
- **第 9 节（物理）追加**：`physics_sync` 的报告（`0x4002`）和修正包（`0x4003`）已登记进 break_net 默认注册表，可以通过已认证会话的 envelope 传输。仍缺：core_app 等运行时在每帧发送报告并在 DESYNC 后请求修正、增量同步、并行 solver、跨平台确定性。
- **第 9 节（物理）追加**：core_app 已在认证通道上每帧发送物理状态哈希报告并检查对端回报，desync 会写入 trace 和 `network_stats`。仍缺：DESYNC 后自动下发修正包、增量同步、并行 solver、跨平台确定性。
- **第 9 节（物理）追加**：core_app 在对端报告 desync 后会自动下发完整物理快照修正包，只发给报告方。仍缺：接收端运行时应用修正、增量同步、并行 solver、跨平台确定性。
- **第 13 节（诊断/跨线程关联）追加**：Chrome trace 导出统一标记 schema `break.trace` v1，类别集中定义在 `core/trace_schema.h`。仍缺：跨进程/网络对端 trace 合并、core_app 文本 trace（COREAPPTRACE）纳入同一 schema。
- **第 9 节（物理）追加**：loopback 测试客户端已能把收到的修正包恢复到自己的物理世界，状态哈希与权威端该 tick 的报告一致，端到端证明修正包可用。仍缺：core_app 运行时作为客户端应用修正、增量同步、并行 solver、跨平台确定性。
- **第 12 节（编辑器）追加**：编辑器插件可通过文本 manifest（build id + SHA-256 + 路径）批量加载，经 plugin host 的加载窗口登记命令，失败的插件不会留下命令。仍缺：editor 二进制启动时读取 manifest 并接入真实 `break_plugin` 加载、插件面板、检查器扩展点。
- **第 13 节（诊断/跨线程关联）追加**：core_app 文本 trace（COREAPPTRACE）可通过 `break_trace_core_app_to_chrome` 转成带 `break.trace` v1 标记的 Chrome trace JSON。仍缺：转换的 CLI 入口、文本 trace 的真实时间戳、跨进程/网络对端 trace 合并。
- **第 13 节（诊断/跨线程关联）追加**：`core_app --trace-json PATH` 直接输出带 `break.trace` 标记的 Chrome trace，可在 trace 查看器中打开。仍缺：文本 trace 的真实时间戳、跨进程/网络对端 trace 合并。
- **第 13 节（诊断/跨线程关联）追加**：`break_trace_merge` 可把多个进程的 `break.trace` 文档合并成一条时间线，每个进程独立 pid 轨道并支持时间偏移。仍缺：合并的命令行入口、core_app 文本 trace 的真实时间戳、网络对端之间的时钟对齐。
- **第 13 节（诊断/跨线程关联）追加**：`trace_merge` 命令行工具已交付，可把多个进程的 `break.trace` 文件合并为一个时间线文件。仍缺：core_app 文本 trace 的真实时间戳、网络对端之间的时钟对齐。
- **第 12 节（编辑器）追加**：editor 二进制支持 `--plugin-manifest PATH`，启动前校验 manifest，错误时以 2 退出（fail closed），合法时列出条目。仍缺：editor 真正调用 `break_plugin` 加载（需要不违反 `test_break_system_target_contract` 的可选加载库）、插件面板、检查器扩展点。
- **第 12 节（编辑器）追加**：`BREAK_EDITOR_PLUGINS=ON` 构建的 editor 会真正加载 `--plugin-manifest` 列出的插件（SHA-256 校验后经 `break_plugin` 加载，命令进入命令面板，退出时卸载）；默认构建仍只校验 manifest。仍缺：插件面板、检查器扩展点、CI 中的 `BREAK_EDITOR_PLUGINS=ON` 构建任务。
- **第 12 节（编辑器）追加**：插件可通过 `add_section` 向检查器添加只读区块，按选中实体显示，插件卸载或加载失败时移除。仍缺：插件可编辑字段、可停靠的插件面板、插件文本的多语言。
- **第 12 节（编辑器）追加**：插件可为自己的命令标签和检查器区块标题登记各语言文本，并通过 `lang_tag` 读取当前语言；切换语言时命令面板与检查器随之切换。仍缺：插件可编辑字段、可停靠的插件面板。
- **第 12 节（编辑器）追加**：插件可注册可编辑组件类型，字段在检查器中编辑，支持撤销、保存/加载、Lua 与远程协议；加载失败的插件不留下类型。仍缺：可停靠的插件面板、插件卸载时移除其组件类型（目前保留到编辑器退出）。
- **第 12 节（编辑器）追加**：插件可在底部工具窗口的「插件」页添加只读文本面板，页面可见时定时刷新，标题支持多语言。仍缺：插件面板内的交互控件（按钮、输入框）、插件卸载时移除其组件类型。
- **第 15 节（在线更新）追加**：`break_http` 支持从本地文件加载 CRL 并检查整条证书链的吊销状态。仍缺：OCSP、代理、HTTP/2，发布二进制仍没有链接 `break_http`。
- **第 10 节（音频）追加**：网络语音已可播放：`break_online_voice` 接收的 PCM 经新的 `audio_pcm_stream_*` 写入混音器，按总线增益播放，缓冲耗尽时输出静音并计数。上文「仍缺：网络语音」中接收与播放部分由此交付。仍缺：麦克风采集与编码（目前是原始 16 位 PCM）、采样率转换、语音的空间化、音频编辑工具。
- **第 10 节（音频）追加**：PCM 流支持 8..192 kHz 输入并在混音器中转换到 48 kHz，常见的 16 kHz 语音可直接播放。仍缺：麦克风采集与编码、语音空间化、音频编辑工具。
- **第 10 节（音频）追加**：网络语音流可按声源位置随距离衰减（与空间事件同一模型，含遮挡）。仍缺：麦克风采集与编码、声像/HRTF、音频编辑工具。
- **第 10 节（音频）追加**：网络语音有了压缩帧格式 `BRV2`（4 位 IMA ADPCM，约为 16 位 PCM 的四分之一），接收器兼容旧的 `BRV1`。仍缺：麦克风采集、感知编码器（Opus 等）、声像/HRTF、音频编辑工具。
- **第 10 节（音频）追加**：网络语音接收器有了 fuzz 目标 `fuzz_break_online_voice`（参考解码器 + 影子抖动缓冲，进入 CI fuzz 冒烟）。仍缺：麦克风采集、感知编码器（Opus 等）、声像/HRTF、音频编辑工具。
- **第 12 节（编辑器）追加**：插件卸载时移除它注册且未被实体使用的组件类型（仍被使用的保留，下次 release 再试）。上文「插件卸载时移除其组件类型」由此交付。仍缺：插件面板内的交互控件（按钮、输入框）。
- **第 12 节（编辑器）追加**：插件面板可以带按钮（每个面板最多 4 个，标签可翻译，点击用编辑器文档运行插件回调，失败时记日志）。上文「插件面板内的交互控件」中的按钮由此交付。仍缺：插件面板内的输入框。
- **第 12 节（编辑器）追加**：插件面板可以带单行输入框（每个面板最多 2 个，提示文字可翻译，草稿在重建后保留，回车用编辑器文档提交给插件回调，失败时记日志）。「插件面板内的交互控件」（按钮、输入框）至此全部交付。
- **第 10 节（音频）追加**：高于 48 kHz 的 PCM 流在降采样前经过 4 阶 Butterworth 抗混叠低通（截止 21.6 kHz），上文「降采样前的低通滤波」由此交付。仍缺：麦克风采集、感知编码器（Opus 等）、声像/HRTF、高质量（sinc）重采样、音频编辑工具。
- **第 10 节（音频）追加**：空间 PCM 流可按监听者朝向做等功率立体声声像（`audio_pcm_stream_set_panning`），上文「声像/HRTF」中的声像部分由此交付。仍缺：HRTF 与前后区分、事件 voice 的声像、麦克风采集、感知编码器（Opus 等）、高质量（sinc）重采样、音频编辑工具。
- **第 10 节（音频）追加**：空间事件 voice 可按监听者朝向做等功率立体声声像（`AudioEventDesc.panned`），「事件 voice 的声像」由此交付。仍缺：HRTF 与前后区分、麦克风采集、感知编码器（Opus 等）、高质量（sinc）重采样、音频编辑工具。
- **第 10 节（音频）追加**：PCM 流可选 16 tap Lanczos 重采样（`audio_pcm_stream_set_resample`），「高质量（sinc）重采样」由此交付。仍缺：HRTF 与前后区分、麦克风采集、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：空间 PCM 流可打开后方提示（`audio_pcm_stream_set_rear_cue`，身后声源加低通），「前后区分」的基础部分由此交付。仍缺：HRTF、耳间时差、高度提示、麦克风采集、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：空间事件 voice 也可打开后方提示（`AudioEventDesc.rear_cue`），前后区分覆盖 PCM 流与事件两类声源。仍缺：HRTF、耳间时差、高度提示、麦克风采集、感知编码器（Opus 等）、音频编辑工具。
- **第 15 节（在线更新）追加**：`break_http` 可经 HTTP CONNECT 代理访问 https 目标（`BreakHttpConfig.proxy`），TLS 仍校验目标的证书、主机名、钉扎和 CRL。仍缺：代理认证、https 代理、OCSP、HTTP/2，发布二进制仍没有链接 `break_http`。
- **第 15 节（在线更新）追加**：`break_http` 支持代理 Basic 认证（`proxy_user`/`proxy_password`，只放在 CONNECT 请求中）。仍缺：Digest/NTLM 等其他代理认证、https 代理、OCSP、HTTP/2，发布二进制仍没有链接 `break_http`。
- **第 13 节（诊断/跨线程关联）追加**：core_app 文本 trace 转换器支持可选的 `ts_us` 微秒时间戳作为事件时间，无该字段的旧 trace 输出不变。仍缺：core_app 写出 `ts_us`、网络对端之间的时钟对齐。
- **第 13 节（诊断/跨线程关联）追加**：`core_app --trace-timestamps` 在文本 trace 每行写入单调时钟 `ts_us`，`--trace-json` 与 `trace_merge` 得到真实时间轴（同一台机器上的多个进程可直接对齐）。仍缺：不同机器上网络对端之间的时钟对齐。
- **第 13 节（诊断/跨线程关联）追加**：`core/clock_offset` 用 NTP 式探测样本估计两台机器的时钟偏移（最小延迟样本、误差上界 `ceil(delay/2)`），并换算成 `trace_merge --offset-us` 的平移量。仍缺：探测包在 core_app 会话协议上的收发、估计结果自动用于 trace 合并。
- **第 13 节（诊断/跨线程关联）追加**：时钟探测消息 `0x4004` 的 32 字节线格式与编解码（`core_app_clock_probe_*`）已加入默认注册表。服务端 transport 已应答探测，并主动探测每个对端、把偏移写入 `event=network_clock_offset` trace 行。`trace_merge --clock-offset SERVER_TRACE` 已从服务端 trace 读取该行并自动平移两个输入。仍缺：多个对端时只能手动指定 `--offset-us`；偏移只来自服务端探测。
- **第 10 节（音频）追加**：空间 PCM 流可打开耳间时差（`audio_pcm_stream_set_interaural_delay`，Woodworth 模型，远端耳朵最多延迟 31 帧），「耳间时差」由此交付。仍缺：HRTF、高度提示、事件 voice 的耳间时差、延迟变化的平滑、麦克风采集、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：空间事件 voice 也可打开耳间时差（`AudioEventDesc.interaural_delay`），耳间时差覆盖 PCM 流与事件两类声源，上文「事件 voice 的耳间时差」由此交付。仍缺：HRTF、高度提示、延迟变化的平滑、麦克风采集、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：耳间时差的延迟变化不再跳变，流与事件 voice 共用 `ItdLine`，在 32 帧（`AUDIO_PCM_STREAM_ITD_FADE_FRAMES`，约 0.67 ms）内线性交叉淡化，延迟未变的耳朵保持逐位精确；淡化中目标再变时等本次结束，尚未播放的延迟线直接采用目标。「延迟变化的平滑」由此交付。仍缺：HRTF、高度提示、麦克风采集、感知编码器（Opus 等）、音频编辑工具。
- **第 13 节（诊断/跨线程关联）追加**：`trace_merge --clock-offset SERVER_TRACE SERVER.json --session N PEER.json ...` 按会话从服务端 trace 读取每个对端的偏移（`break_trace_core_app_clock_offset_for_session`），用 `clock_offset_merge_shifts_many` 把服务端与所有对端放在同一时间轴上，「多个对端时只能手动指定 `--offset-us`」由此交付。仍缺：偏移只来自服务端探测。2026-11-20 补充：对端文档若带 `event=network_session_welcome`，`trace_merge` 会自行读出会话号，不再需要手动 `--session`（核心 `break_trace_core_app_session`/`_from_chrome`）；2026-11-20 补充：loopback 测试客户端新增 `--trace`，用 core_app 同一写入器写出自己的 `event=network_session_welcome` 行，驱动核对它命名的会话与服务端认证的会话一致。2026-11-20 补充：测试客户端新增 `single` 场景（单连接单会话）与 `trace_convert` 工具，`test_core_app_network_single_session` 端到端验证「对端自报会话号 -> trace_merge 自行读出 -> 同一时间轴」，不再需要 `--session`。仍缺：发布二进制中的客户端模式（目前只有测试客户端）。
- **第 10 节（音频）追加**：空间 PCM 流可打开高度提示（`audio_pcm_stream_set_elevation_cue`，按声源与 up 向量夹角做频谱倾斜：上方高架提升，下方低通），「高度提示」由此交付。仍缺：HRTF、事件 voice 的高度提示、麦克风采集、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：空间事件 voice 也可打开高度提示（`AudioEventDesc.elevation_cue`），高度提示覆盖 PCM 流与事件两类声源，「事件 voice 的高度提示」由此交付。仍缺：HRTF、麦克风采集、感知编码器（Opus 等）、音频编辑工具。
- **第 15 节（在线更新）追加**：`break_http` 可回应代理的 Digest 质询（RFC 7616，MD5/SHA-256，qop=auth 或 RFC 2069 形式），在新连接上重发一次 CONNECT，「Digest 代理认证」由此交付。仍缺：NTLM、https 代理、OCSP、HTTP/2，发布二进制仍没有链接 `break_http`。
- **第 15 节（在线更新）追加**：`break_http` 支持强制 OCSP stapling（`require_ocsp_staple`）：握手时请求证书状态，要求附带的响应由叶子的签发 CA 或其委托 responder 签名、状态为 good 且在有效期内，「OCSP」中的 stapling 部分由此交付。仍缺：主动查询 OCSP responder、NTLM、https 代理、HTTP/2，发布二进制仍没有链接 `break_http`。
- **第 9 节（物理）追加**：`physics_sync` 提供增量修正包（"PSND"，相对双方已持有的基线快照只发送变化的字节区段，接收端在临时缓冲区重建并校验后原子恢复），「增量同步」的编解码部分由此交付。仍缺：core_app 保存每个对端的基线并选择增量或完整包、core_app 运行时作为客户端应用修正、并行 solver、跨平台确定性。
- **第 9 节（物理）追加**：core_app 为每个对端保存最近修正的基线，对端用匹配报告确认后，下一次修正改发增量包（loopback 本机 10644 字节对 28 字节），接收端 `physics_sync_apply_received` 统一处理完整包和增量包并维护自己的基线，「增量同步」由此在运行时接入。仍缺：core_app 运行时作为客户端应用修正、并行 solver、跨平台确定性。
- **第 13 节（诊断/跨线程关联）追加**：服务端认证行带 `session=`（`network_session result=authenticated session=S tick=N`），与 `network_clock_offset` 的会话号一致，驱动脚本验证两者对应。只看服务端 trace 就能列出会话和偏移，但对端 trace 自身仍不记录会话号，`trace_merge` 中对端文件与会话的对应仍需手动指定。仍缺：对端 trace 写入自己的会话号（需要服务端在认证后告知对端）。
- **第 13 节（诊断/跨线程关联）追加**：2026-11-17 服务端在认证后发送会话欢迎消息 `0x4005`（16 字节，`SESW` + 保留 + u64 会话号），对端由此得知服务端 trace 中自己的会话号；欢迎是对端认证后收到的第一条应用消息，`network_stats` 追加 `session_welcomes_sent`。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「服务端告知对端会话号」。「需要服务端在认证后告知对端」由此交付。仍缺：core_app 运行时本身不作为客户端运行，没有发布二进制把会话号写进对端 trace（目前只有测试客户端读取）。
- **第 14 节（崩溃上传）追加**：2026-11-17 Mach-O 读取器支持通用（fat）文件，`break_macho_symbols_open_cpu` 取指定 CPU 的 slice，符号库默认取 x86_64；条目逐个校验（越界、重叠、重复 CPU、slice 与条目 CPU 不符都拒绝）。见 [`docs/design/crash_symbolization.md`](../design/crash_symbolization.md) 第 2 节。「fat 文件」由此交付。2026-11-20：arm64 帧展开已可用——AAPCS64 与 x86-64 的帧记录同为 `[fp]`/`[fp+8]`，同一套遍历通用并有 arm64 形状的用例；信号处理器在 Linux arm64 下读 `pc`/`sp`/`x29` 而不再写零，字段名已对照内核 aarch64 `asm/sigcontext.h` 编译验证；2026-11-20 新增 `toolchain-aarch64-linux.cmake` 与 CI 的 `lane-cross-aarch64-linux`（初版仅构建）；初版仍缺可运行 arm64 测试的通道，由下一条 QEMU 交付补齐。
- **第 14 节（崩溃上传）追加**：2026-11-20 `lane-cross-aarch64-linux` 增加 `qemu-user`，在保留 arm64 编译/链接和对象架构检查的同时执行 `test_break_crash`，37 项包含真实 SIGSEGV/SIGABRT 记录捕获。该步交付时 arm64 `test_break_crash_symbolize` 仍待工具链与嵌套 fixture 接入，由下一条补齐。
- **第 14 节（崩溃上传）追加**：2026-11-20 ELF64 读取器支持 `EM_AARCH64`，CI 通过显式交叉 `nm/readelf/strip` 和嵌套 QEMU runner 执行 `test_break_crash_symbolize`，45 项包含真实非 PIE/PIE arm64 调用链符号化。精简 QEMU 环境的两个真实 LLVM Mach-O 子检查可条件跳过，不记作已运行。仍缺：物理设备、GPU、生产部署的收集服务、minidump 和 Windows 符号化。
- **第 14 节（崩溃上传）追加**：2026-11-20 arm64 lane 统一执行 `^test_break_crash` 的七项 CTest：六个 `crash` 标签测试加服务端归档契约。聚类 26 例、上传 8 例、两项归档契约和 e2e 11 场景均接入，不再只有崩溃记录与符号化两项；目标 `nm` 和嵌套目标进程均显式配置。仍缺：全量其他 arm64 测试、物理设备、GPU、生产收集服务、minidump 和 Windows 符号化。
- **第 15 节（在线更新）追加**：2026-11-20 arm64 lane 新增七项 HTTP/更新测试，并与崩溃七项统一为十四项 CTest。更新核心 21 例、客户端 44 例、HTTP 72 例、manifest、两个归档契约和更新 e2e 七项均纳入 arm64 QEMU lane；目标进程由 QEMU 启动，HTTP 契约等宿主驱动由 CMake/交叉 `nm` 检查目标文件。仍缺：生产更新服务、HTTP/2、https 代理、主动 OCSP、其他 arm64 子系统、GPU 和物理设备证据。
- **第 16 节（安全/反作弊）追加**：2026-11-20 arm64 lane 新增六项安全/密码学测试，与既有十四项统一为二十项，覆盖全部 security 标签测试。crypto 20 例、keygen 权限/短写/并发、authority 14 例及两个契约通过；integrity 其他七项执行，ptrace 正例因 QEMU `PTRACE_TRACEME=ENOSYS` 仅跳过设置步骤，原生正例仍严格通过。客户端信号仍不参与授权；真机反调试、生产权威持久化及其他子系统未由此交付。
- **第 6 节（网络）追加**：2026-11-20 arm64 lane 新增八项无 Snowflake 依赖的核心网络测试，统一选择达到二十八项。packet/network、online lobby/NAT/voice、voice mixer、replay window、message rate 分项 20/18/10/23/16/11/5/4 均通过 QEMU，未改测试或产品代码。Snowflake 适配器/会话/TLS 和 QUIC 仍受依赖门控；QUIC 需要独立 Snowflake + OpenSSL≥3.5 交叉依赖项目，当前 OpenSSL 3.0.13 不会被当作通过。
- **第 10 节（音频）追加**：2026-11-17 新增独立的 HRTF 模块 `audio_hrtf`。它包含三部分：每个方向的左右耳脉冲响应集合，可从调用者数组、`BHRT` 文件或内置的 Brown–Duda 球头模型（217 个方向）创建；最近方向查找；不分配内存的单声道转立体声卷积渲染器，换方向时做 64 帧交叉淡化。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「HRTF」。「HRTF」的基础模块由此交付。仍缺：把 HRTF 接入 PCM 流和事件 voice（以及它与现有声像、耳间时差、后方提示、高度提示的取舍）、麦克风采集、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：2026-11-17 空间 PCM 流（网络语音、生成音频）可挂上 HRTF 集合做双耳渲染（`audio_pcm_stream_set_hrtf`）：按监听者坐标系的声源方向取最近方向，对左右声道平均后的单声道做卷积，换方向时 64 帧交叉淡化；挂上时声像、后方、高度提示和耳间时差不作用。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「PCM 流的 HRTF」。「把 HRTF 接入 PCM 流」由此交付。仍缺：事件 voice 的 HRTF、麦克风采集、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：2026-11-17 空间事件 voice 也可通过 `AudioEventDesc.hrtf` 做双耳渲染：注册时要求 spatial 与引擎采样率的集合，每个 voice 有自己的渲染器（START 时历史清零），下标随 trigger、`audio_voice_set_position` 和监听者更新按 revision 发布，换方向 64 帧交叉淡化；挂上时声像、后方、高度提示和耳间时差不作用。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「事件 voice 的 HRTF」。「事件 voice 的 HRTF」由此交付，HRTF 覆盖 PCM 流与事件两类声源。仍缺：麦克风采集、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：2026-11-17 新增麦克风采集模块 `audio_capture`：打开默认输入（或 miniaudio 空设备、无设备的 FAKE），把帧转换为 16 位放入单生产者单消费者环形缓冲，所有者线程读取后可交给 `break_voice_encode*`；缓冲满时丢弃最新帧并计数，回调纳入实时契约。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「麦克风采集」。「麦克风采集」由此交付。帧以配置的采样率交付（miniaudio 内置转换）。仍缺：回声消除、降噪、自动增益、指定输入设备、真实麦克风验证、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：2026-11-17 采集可按名称选择输入设备（`audio_capture_list_devices`、`audio_capture_create_named`，`audio_capture_device_name` 返回实际打开的设备），「指定输入设备」由此交付；采集帧以配置的采样率交付（miniaudio 内置转换），不存在采集端采样率转换的缺口。仍缺：回声消除、降噪、自动增益、设备热插拔、真实麦克风录音验证、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：2026-11-17 新增采集语音的自动增益 `audio_agc`（10 ms 均方电平、噪声门限下增益保持、±最大增益、attack/release、限幅不回绕），在 `audio_capture_read_i16` 与 `break_voice_encode*` 之间使用。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「自动增益（AGC）」。「自动增益」由此交付。仍缺：回声消除、降噪、设备热插拔、真实麦克风录音验证、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：2026-11-17 新增采集语音的噪声门 `audio_noise_gate`（时域降噪：10 ms 均方电平、自适应底噪、高出底噪达到阈值才开门、关门时按配置衰减、attack/release），建议放在 AGC 之前。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「噪声门（降噪）」。「降噪」以时域方式交付；频谱降噪（谱减、维纳滤波）没有做，因为引擎没有 FFT。仍缺：回声消除、设备热插拔、频谱降噪、真实麦克风录音验证、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：2026-11-17 新增采集语音的回声消除 `audio_echo_canceller`（NLMS 自适应滤波器学习扬声器到麦克风的路径并减去预测回声，Geigel 双讲检测加保持时间），放在噪声门与 AGC 之前。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「回声消除（AEC）」。「回声消除」由此交付；参考信号需由调用者对齐。仍缺：自动延迟估计、非线性残余回声抑制、设备热插拔、频谱降噪、真实麦克风与扬声器验证、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：2026-11-17 采集支持设备丢失检测与重新打开：`audio_capture_lost`（无停止请求时设备停止，来自 miniaudio 通知或设备状态轮询）、`audio_capture_reroutes`（后端自行切换设备的次数）、`audio_capture_reopen`（先开新设备再关旧设备，保留环形缓冲中的帧，失败时不变）。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「麦克风采集」。「设备热插拔」由此交付；新设备出现需轮询 `audio_capture_list_devices`。仍缺：真实设备拔插验证、频谱降噪、自动延迟估计、感知编码器（Opus 等）、音频编辑工具。
- **第 10 节（音频）追加**：2026-11-17 新增回声参考的延迟估计 `audio_delay_estimator`（归一化互相关，返回整数帧延迟与相关系数）与延迟线 `audio_delay_line`，用于在 `audio_echo_canceller` 之前对齐播放参考。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「延迟估计与参考延迟线」。「参考与采集自动对齐」由此交付。仍缺：亚帧精度、延迟漂移跟踪与时钟漂移补偿、非线性残余回声抑制、频谱降噪、真实设备验证、感知编码器（Opus 等）、音频编辑工具。

- **第 10 节（音频）追加**：2026-11-17 新增 `audio_fft`：4..65536 的基 2 实数正逆 FFT、周期 Hann 窗，计划只读且只有创建时分配。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「FFT」。上文「因为没有 FFT 而未做频谱降噪」的基础依赖由此交付，但频谱降噪本身仍未实现。仍缺：频谱降噪、非线性残余回声抑制、亚帧延迟与漂移补偿、感知编码器（Opus 等）、音频编辑工具、真实设备验证。

- **第 10 节（音频）追加**：2026-11-17 新增 `audio_noise_suppressor`，基于 `audio_fft` 提供单声道 Hann/STFT 频谱降噪：100 ms 平滑功率目标、受限底噪跟踪、2 倍谱减、可配置最大衰减、固定一帧 FFT 大小延迟与任意分块一致性。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「频谱降噪」。上文「频谱降噪未实现」由此交付。仍缺：多声道与学习型降噪、非线性残余回声抑制、感知编码器（Opus 等）、真实设备与听感验证。

- **第 10 节（音频）追加**：2026-11-17 新增 `audio_residual_echo_suppressor`，在线性 NLMS 之后按参考/误差包络比值抑制非线性残余回声，支持参考 hangover、受限路径跟踪、近端活动冻结及平滑增益。真实 AEC 端到端测试验证残余衰减超过 10 dB，38/38 定向变异被捕获。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「残余回声抑制」。上文「非线性残余回声抑制」的基础 postprocessor 由此交付；近端标志由调用者提供。仍缺：自动近端检测、频谱相干性抑制、多声道、真实声学验证。

- **第 10 节（音频）追加**：2026-11-18 `audio_delay_estimator_estimate_subframe` 以最佳绝对相关峰值的抛物线插值提供亚帧延迟，新增分数延迟线用线性插值对齐参考；旧整数接口与输出保持兼容。sinc 测试在 3.25/12.5/31.75 帧处误差小于 0.25 帧。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「延迟估计与参考延迟线」。上文「亚帧精度」的基础能力由此交付。仍缺：延迟漂移跟踪、时钟漂移补偿、GCC-PHAT、延迟线 sinc 模式及真实声学验证。

- **第 10 节（音频）追加**：2026-11-18 新增 `audio_delay_tracker`，在亚帧估计之上提供最小 |correlation| 门控、连续接受锁定、拒绝保持/解锁和按推送时间限制的双向延迟漂移。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「延迟估计与参考延迟线」。「按置信度自动跟踪延迟漂移」由此交付。仍缺：时钟漂移估计与重采样补偿、GCC-PHAT、自动更新调度及真实设备验证。

- **第 10 节（音频）追加**：2026-11-18 新增 `audio_gcc_phat`：使用现有实数 FFT 实现 GCC-PHAT 延迟估计，支持带符号 raw peak、整数端点与亚帧抛物线细化；只有 create 分配。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「延迟估计与参考延迟线」。上文「GCC-PHAT/频域加速」的独立频域能力由此交付。仍缺：与 tracker 的自动接线、时钟漂移补偿、多声道、归一化置信度与真实声学验证。

- **第 10 节（音频）追加**：2026-11-18 新增 `audio_drift_estimator`，对置信度门控的延迟样本做有界滑窗线性回归，输出相对时钟漂移 ppm 和平均相关性；严格递增帧号与相对索引避免大基准和环回绕误差。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「时钟漂移估计」。「时钟漂移估计」由此交付，但「重采样补偿」仍未实现。仍缺：补偿器、自动接线、抗离群点回归与真实设备验证。

- **第 10 节（音频）追加**：2026-11-18 新增 `audio_drift_resampler`，用可调输入/输出比率的流式线性插值补偿时钟漂移，支持任意分块、容量失败原子性和实际输出计数；真实估计器的 50 ppm 结果可直接设置比率。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「时钟漂移补偿」。上文「重采样补偿器」由此交付。仍缺：sinc 质量模式、多声道、自动闭环控制与真实设备验证。

- **第 10 节（音频）追加**：2026-11-18 新增 `audio_edit`，提供单/双声道 i16 原地裁剪、删除、线性淡入淡出、峰值归一化和限幅混合；无分配且覆盖零长度与失败原子性。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。上文「音频编辑工具」的基础库部分由此交付。仍缺：编辑器 UI、时间线/撤销、媒体文件解析、自动化和真实听测。

- **第 10 节（音频）追加**：2026-11-18 `AudioDelayLine` 新增可选 16 tap Blackman 加窗 sinc 模式，以明确的 8 帧额外延迟提供因果高质量分数延迟，支持原地/分块与 i16 过冲饱和，旧线性输出不变。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「延迟估计与参考延迟线」。上文「延迟线 sinc 模式」由此交付。仍缺：多声道、连续延迟交叉淡化、自动质量选择与真实声学验证。

- **第 10 节（音频）追加**：2026-11-18 `AudioDriftResampler` 新增固定 16 tap sinc 质量模式、8 输入帧前瞻、动态比率与双向模式切换，切回线性时按历史补齐积压位置并扩大安全容量。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「时钟漂移补偿」。上文漂移补偿的「sinc 质量模式」由此交付。仍缺：比例自适应强降采样抗混叠、多声道、自动闭环控制与真实设备验证。

- **第 10 节（音频）追加**：2026-11-18 `audio_gcc_phat_estimate_with_confidence` 在 PHAT 选中的整数 lag 上直接计算带符号归一化互相关，与 tracker 门控同义，旧 raw peak 保留。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「延迟估计与参考延迟线」。上文「归一化置信度」由此交付。仍缺：GCC-PHAT 与 tracker 的自动接线、多声道及真实声学验证。

- **第 10 节（音频）追加**：2026-11-18 `audio_delay_tracker_create_gcc` 提供显式 GCC-PHAT 后端，复用原配置、归一化门控和跟踪状态机，只分配选定后端；默认时域行为不变。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「延迟估计与参考延迟线」。上文「GCC-PHAT 与 tracker 接线」由此交付。仍缺：运行中后端切换、自动更新调度、多声道与真实声学验证。

- **第 10 节（音频）追加**：2026-11-18 `audio_drift_estimator_estimate_robust` 以 repeated-median 提供抗孤立离群点的漂移斜率，固定 scratch、无估计期分配，旧最小二乘接口不变。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「时钟漂移估计」。上文「抗离群点回归」由此交付。仍缺：自动闭环控制、多声道与真实设备验证。

- **第 10 节（音频）追加**：2026-11-18 AEC 暴露逐帧近端状态，`audio_residual_echo_suppressor_process_with_aec` 自动把该状态用于残余抑制，且与手工逐帧序列逐位一致。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「残余回声抑制」。上文「自动近端检测」的库集成由此交付。仍缺：频谱相干性、生产采集管线接线、多声道与真实声学验证。

- **第 10 节（音频）追加**：2026-11-18 新增 `AudioVoiceProcessor`，统一串联 AEC、残余抑制、频谱降噪、噪声门和 AGC，支持任意分块、reset 与尾部排空，手工参考链逐位一致。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「集成语音处理链」。这是可复用处理库，不是生产采集接线。仍缺：core_app 设备/网络集成、多声道、自动延迟跟踪与真实声学验证。

- **第 10 节（音频）追加**：2026-11-18 `AudioDelayLine` 支持可选连续延迟交叉淡化，新旧目标共用历史，活跃期拒绝重定向并保持状态原子性；默认立即切换不变。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「延迟估计与参考延迟线」。上文「连续延迟交叉淡化」由此交付。仍缺：多声道、自动淡化策略与真实声学验证。

- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-18 `BreakEditorDoc` 支持短 PCM 附件及 trim/cut/fade/normalize/mix 的真实快照 undo/redo，含 origin、drop-oldest、OOM 和 reset/load 生命周期。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。上文「音频编辑工具」的文档/撤销部分由此交付。仍缺：波形 UI、媒体文件解析、时间线/自动化与真实听测。

- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-18 `audio_wav` 与 `break_editor_doc_audio_attach_wav` 支持严格校验的 PCM16 单/双声道 WAV 导入，含结构 fuzz、OOM 和历史原子性。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。上文「媒体文件解析」的 PCM WAV 子集由此交付。仍缺：其他格式、导出、VFS、波形 UI、时间线与真实听测。


- **第 10 节（音频）追加**：2026-11-18 新增 `audio_reference_*` 播放参考捕获，真实设备与 FAKE 渲染共用引擎最终混音回调，以固定 48 kHz 单声道 i16 SPSC 环交付；支持启停、停止后排空、有界溢出计数与安全重置。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「播放参考捕获」。这补齐了语音处理链的真实参考来源，但不等于 core_app 采集/处理/网络接线完成。仍缺：参考与采集的自动延迟/漂移闭环、生产语音管线、多声道与真实声学验证。


- **第 10 节（音频）追加**：2026-11-18 新增 `AudioVoiceAligner`，把原始播放参考/采集的 tracker 推送、固定周期更新与分数延迟线应用接成确定性控制环；支持时域/GCC-PHAT 显式构造和任意调用分块一致。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「语音参考自动对齐」。上文「自动更新调度」和 tracker→延迟线接线由此交付。仍缺：漂移补偿闭环、reset、sinc/交叉淡化配置、生产采集/VoiceProcessor/core_app/网络接线与真实声学验证。


- **第 10 节（音频）追加**：2026-11-18 正式 `core_app_runtime` 新增 `CoreAppVoice` PCM 泵，将 48 kHz 单声道采集、播放参考、自动对齐与语音处理接成 480 帧处理路径，并以 16 项 SPSC 队列交付 PCM；手动和专用 worker 共用实现。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「Core App 语音 PCM 泵」。这是生产组件而非完整在线语音。仍缺：core_app CLI/协调器/网络 hook、编码发送、设备恢复、尾部排空、漂移补偿和真实声学验证。
- **第 10 节（音频）追加**：2026-11-18 `core_app` 新增 `--voice off|fake|device` 语音通道：PCM 泵进入真实可执行程序和协调器生命周期（`voice` 子系统先于 audio 停止并在 join 阶段销毁），Null 采集后端与打不开的采集设备按无麦克风处理（`--require-device` 时退出 77），运行中采集失败以 `stage=voice` 失败。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「Core App 语音通道」。上一条中的「core_app CLI/协调器」由此交付。仍缺：编码与通过网络 hook 发送、设备丢失自动恢复、尾部排空、漂移补偿、真实声学验证；CI 无音频设备，设备通道只在本机验证。
- **第 10 节（音频）追加**：2026-11-18 core_app 语音帧经 `--network` 发送：新消息 `0x4006`（AUTHENTICATED，上限一帧 BRV1），每帧编码为 BRV2 发给每个已认证对端，实时丢弃不排队；真实 TLS + AUTH-v2 对端解码 30 帧连续语音。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「语音帧经网络发送」。「编码与通过网络 hook 发送」由此交付。仍缺：服务端接收与混音对端语音、路由/静音、真实对端上的抖动与漂移处理、尾部排空、设备恢复、Opus。
- **第 10 节（音频）追加**：2026-11-18 core_app 服务端接收对端语音：`0x4006` 处理函数按连接做 40 ms 抖动缓冲，按单调时钟播放，连接关闭时尾部排空；真实对端突发 20 帧后服务端全部播放，重复帧与错误格式帧计为丢弃。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「服务端接收对端语音」。「服务端接收对端语音」和「尾部排空」由此交付。仍缺：混音与播放、对端之间转发与静音、漂移补偿、设备恢复、Opus。
- **第 10 节（音频）追加**：2026-11-18 core_app 语音采集设备丢失后自动重开默认输入（device 模式 100 ms × 50 次），恢复后丢弃播放参考积压并重置处理链，用尽才失败。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「语音采集设备自动恢复」。「设备恢复」中的采集部分由此交付。仍缺：命名设备切换、播放参考设备恢复、漂移补偿、Opus。
- **第 10 节（音频）追加**：2026-11-18 core_app 播放设备丢失后自动重开默认输出（device 模式 100 ms × 50 次），声源、总线、听者与播放参考环保留，语音通道跟随重开重新对齐参考，用尽才让当帧失败。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「播放设备自动恢复」。「设备恢复」中的播放部分由此交付。仍缺：命名设备切换、漂移补偿、对端语音混音与转发、Opus。
- **第 10 节（音频）追加**：2026-11-18 播放与采集设备可按名称列出、打开和切换（`audio_system_switch_device` 先开新设备，失败保留旧设备），core_app 通过 `--audio-device`、`--voice-capture-device` 选择设备，未知名称 exit 2 并写 rejected 行，恢复时重开已选设备。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「按名称选择音频设备」。「命名设备切换」由此交付。仍缺：漂移补偿、对端语音混音与转发、按对端静音、Opus、真实声学验证。
- **第 10 节（音频）追加**：2026-11-19 core_app 服务端开启 `--voice-relay` 后，把从一个对端接受的语音帧（经接收器校验）以 `0x4007` 转发给其他所有已认证对端，附来源会话号，不回传给来源。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「服务端语音转发」。「对端语音转发」由此交付。仍缺：对端语音混音、按对端静音、语音专用限速、漂移补偿、Opus、真实声学验证。
- **第 10 节（音频）追加**：2026-11-19 core_app 用户可通过 `0x4008` 请服务端停止或恢复把某个来源会话的语音转发给自己（每个连接最多 16 个，断开即清空）。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「按用户屏蔽语音」。「按对端静音」由此交付。仍缺：对端语音混音、语音专用限速、漂移补偿、Opus、真实声学验证。
- **第 10 节（音频）追加**：2026-11-19 core_app 服务端对每个连接的语音限速（120 帧/秒，突发 64 帧），超限帧在解码和转发前丢弃并计数，连接保持。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「语音限速」。「语音专用限速」由此交付。仍缺：对端语音混音、漂移补偿、Opus、真实声学验证。
- **第 10 节（音频）追加**：2026-11-19 core_app 可在运行中通过 scenario 命令 `audio-device [NAME]` 切换播放设备，切换在音频 owner 线程上按队列顺序执行，未知名称被拒且旧设备继续播放。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「运行中切换播放设备」。「运行中通过命令切换设备」中的播放部分由此交付。仍缺：运行中切换采集设备、对端语音混音、漂移补偿、Opus、真实声学验证。
- **第 10 节（音频）追加**：2026-11-19 core_app 可在运行中通过 scenario 命令 `voice-capture-device [NAME]` 切换语音采集设备，切换在语音泵线程上执行，未知名称被拒且旧输入继续采集，不退回默认。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「运行中切换采集设备」。「运行中切换采集设备」由此交付。仍缺：对端语音混音、漂移补偿、Opus、真实声学验证。
- **第 10 节（音频）追加**：2026-11-19 `break_online` 新增对端语音混音器 `BreakVoiceMixer`（`src/network/break_voice_mixer.h`）：每个来源会话一个抖动缓冲接收器，按插入顺序以 i32 累加并饱和到 i16，最多 16 个来源，超过时按空闲超时淘汰最久未活动的来源，否则拒绝。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「对端语音混音」。「对端语音混音」的客户端部件由此交付；core_app 没有客户端模式，尚未接入。仍缺：漂移补偿、Opus、真实声学验证。
- **第 10 节（音频）追加**：2026-11-19 新增闭环时钟漂移补偿器 `AudioDriftCompensator`（`src/audio/audio_drift_compensator.h`）：延迟测量送入漂移估计器，每次 update 把残余延迟斜率换算成重采样比率 `r·(1 - gain·slope)`，限幅到 `max_correction_ppm`，然后清空估计窗口；参考信号用该比率经 `audio_drift_resampler` 重采样。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「时钟漂移闭环补偿」。「漂移补偿」的组件部分由此交付；尚未接入 core_app 语音泵。仍缺：漂移补偿接入语音管线、Opus、真实声学验证。
- **第 10 节（音频）追加**：2026-11-19 core_app 语音泵接入 `AudioDriftCompensator`：播放参考先按当前比率重采样再交给对齐器，对齐器锁定后每 10 个包取一次延迟测量，每 32 个被接受的测量更新一次比率；采集恢复、切换设备和播放重开时比率归 1。见 [`docs/design/core_app_integration.md`](../design/core_app_integration.md)「语音漂移补偿」。「漂移补偿」由此交付。仍缺：Opus、真实声学验证。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 `audio_wav_encode_i16` 输出规范的 44 字节头 PCM16 WAV；`break_editor_doc_audio_save_wav` 把编辑器中的音频附件先写到 `<path>.tmp`，再重命名覆盖目标，失败时不留下半个文件，也不改动文档。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。上文「导出」由此交付（PCM16 WAV）。仍缺：其他格式、VFS、波形 UI、时间线与真实听测。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器底部工具窗新增“音频”页：显示文档音频附件的采样率、声道与时长，以及按像素列计算的最小/最大波形，随编辑、撤销和重置刷新；资源浏览器点击 `.wav` 打开附件（已有附件时拒绝替换）。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。上文「波形 UI」由此交付（只读）。仍缺：播放、选区编辑、时间线、其他格式、VFS 与真实听测。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频页可以播放附件：副本经引擎 PCM 流送到默认播放设备，写完排空后自动停止，编辑时停止，播放中显示位置。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。上文「播放」由此交付。仍缺：选区编辑、时间线、跳转/循环、其他格式、VFS 与真实听测。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频页支持点击波形跳转并显示播放光标：播放中从点击处重播，停止时作为下次播放起点。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「跳转」由此交付。仍缺：选区编辑、时间线、循环、其他格式、VFS 与真实听测。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频页支持 Shift+点击选区，并用“裁剪/剪切”按钮对选区执行可撤销编辑。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「选区编辑」中的裁剪与剪切由此交付；有选区时“播放”只播放选区；“淡入淡出/归一化”可只作用于选区。拖动波形可选区，波形上方有时间刻度条，可循环播放当前范围。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频页支持波形缩放与滚动：`+`/`-` 以视图中心折半或加倍（下限 16 帧），`<`/`>` 移动视图长度的四分之一，波形列与刻度步长随视图变细。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「缩放」由此交付。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频页支持滚轮缩放（以指针下的帧为锚点，Shift+滚轮平移）和“跟随”复选框（播放时视图按自身长度整段跳转以包住播放位置）。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「滚轮缩放」与「播放时自动滚动」由此交付。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频页支持键盘缩放与滚动：波形取得焦点后 `+`/`-` 缩放、左右方向键平移、`Home` 回到整段，命中的键不再落到 shell 全局快捷键。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「键盘缩放快捷键」由此交付。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频页新增视图滚动条（水平 `my_scroll_bar`，映射视图位置与占比并可拖动跳转）；`my_scroll_bar` 本身新增水平方向支持。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「滚动条控件」由此交付。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频页新增幅度缩放（只作用于显示的 1~32 倍，2 的幂步进），安静素材的包络也能看清。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。仍缺：dB/对数刻度、按峰值自动增益、逐帧平滑滚动、其他格式、VFS 与真实听测。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频页按声道分泳道绘制波形（核心 `break_editor_doc_audio_waveform_channel`），立体声可分别看左右声道。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「分声道显示」由此交付。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频页新增幅度自适应（"=" 按钮按当前视图峰值选显示倍数）。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「按峰值自动增益」由此交付。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频预览支持分声道独奏（独奏声道写进所有输出声道，`editor-audio-solo` 按钮循环切换）。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「分声道独奏」由此交付。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频预览支持分声道静音（该声道清零、其余保留，独奏生效时不应用），`editor-audio-mute` 按钮循环切换。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「分声道静音」由此交付。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-19 编辑器音频页显示当前视图的 peak/RMS dBFS 读数（核心 `break_editor_doc_audio_peak_range`）。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「dB 读数」由此交付。
- **第 10 节（音频）/第 12 节（编辑器）追加**：2026-11-20 编辑器音频波形新增 dB 网格（每泳道 -6/-12/-18/-24 dBFS 对称网格线，随幅度缩放移动）。见 [`docs/design/audio_extended.md`](../design/audio_extended.md)「离线音频编辑」。「波形上的 dB 网格」由此交付；2026-11-20 网格线另带级别标注（泳道过窄时只画线不标注），显示幅度倍数按泳道独立设置并可各自按峰值适配；电平读数另含 4 倍过采样的真峰值（dBTP）和门控整体响度（LUFS，K 加权 + 双门，系数按素材采样率推导）。另含末尾 3 秒的短期响度与 EBU R128 响度范围（LRA）。另可一键归一化到 -23 LUFS（增益按峰值余量封顶，不削波，可撤销）。波形上另画有随时间的响度曲线。另可一键把真峰值压到 -1 dBTP（整段缩放，可撤销）。另有前瞻式动态限幅（逐样本增益，不让单个瞬态压低整段）。另有过采样域动态限幅（所需增益取自 4 倍重建，约束采样间峰值）。仍缺：真实听测。

- **第 6 节（网络）追加**：2026-11-20 arm64 lane 新增 online aspect 12 例、aspect replication 9 例和 replication fragment 12 例，统一选择达到三十一项。未修改 QEMU 树三项全通过，无嵌套工具或新增 skip；Snowflake 适配器/会话/TLS、core_app 网络驱动、QUIC 和生产部署仍为独立边界。

- **第 6 节（网络）追加**：2026-11-20 arm64 lane 新增 core_app network 单元 25 例与 offline 确定性/无网络符号契约，统一选择达到三十三项。`CORE_APP_RUNNER` 只启动 core_app，精确正则排除 loopback/voice/start-failure/net-transport；这些 Snowflake 场景与 QUIC 仍未覆盖，未计为跳过或通过。


- **运行时/架构验证追加**：2026-11-20 arm64 lane 新增 runtime_core 生命周期协调器 9 例与目标结构契约，统一选择达到三十五项。两项在未修改 QEMU 树直接通过，无新增 skip；runtime IO/reload/facade、Lua/ECS 和其他 arm64 子系统仍需独立覆盖。


- **运行时/架构验证追加**：2026-11-20 arm64 lane 新增 runtime facade 18 例、runtime IO 16 例、runtime reload/profiler 34 例，统一选择达到三十八项。未修改 QEMU 树三项全通过，无嵌套工具或新增 skip；Lua/ECS、编辑器/渲染和其他 arm64 子系统仍需独立覆盖。


- **ECS/实体系统验证追加**：2026-11-20 arm64 lane 新增 ECS 核心 45 例、系统调度 6 例、ECS snapshot/delta/AOI 35 例和 replication 目标结构契约，统一选择达到四十二项。未修改 QEMU 树四项全通过，无新增 skip；Lua、world streaming、编辑器/渲染和其他 arm64 子系统仍需独立覆盖。


- **脚本/Lua 验证追加**：2026-11-20 arm64 lane 新增九个 Stage 3 Lua 可执行测试与目标契约，共 126 个分项，统一选择达到五十二项。未修改 QEMU 树十项全通过，无新增 skip；LuaJIT、旧版 `test_script_lua` 兼容层、编辑器/渲染和其他 arm64 子系统仍需独立覆盖。


- **资源/热加载验证追加**：2026-11-20 arm64 lane 新增 async loader 17 例、hotreload 7 例、VFS 36 例和 filewatch backend 26 例，统一选择达到五十六项。未修改 QEMU 树四项全通过，无新增 skip；材质/场景纹理、glTF、world streaming 和真实 GPU 热替换仍需独立覆盖。


- **渲染/RHI 验证追加**：2026-11-20 arm64 lane 新增 RHI dispatch 44 项检查、capabilities 59 例、error contract 7 例、frame lifecycle 5 例和 render graph 22 例，统一选择达到六十一项。未修改 QEMU 树五项全通过，无新增 skip；运行时 rollout、WSI、shader 工具、真实 OpenGL/Vulkan 和画面一致性仍需独立覆盖。


- **诊断/远程调试验证追加**：2026-11-20 arm64 lane 新增 profiler 28 例、clock offset 8 例、trace core 15 例、trace merge 5 例及真实 trace_merge 工具契约，统一选择达到六十六项。`TRACE_MERGE_RUNNER` 仅启动目标工具，空参数 shell 路径也实际通过；实时远程会话、生产授权和其他 arm64 子系统仍需独立覆盖。


- **PAL/线程与任务验证追加**：2026-11-20 arm64 lane 新增 platform config 10 例、null-safety 1 例、fs-write 11 例、size-semantics 3 例、task 16 例和 task-singleton 1 例，统一选择达到七十二项。未修改 QEMU 树六项全通过，无新增 skip 或 X11 内容；窗口/WSI、移动设备后端和其他 arm64 子系统仍需独立覆盖。


- **物理验证追加**：2026-11-20 arm64 lane 新增刚体核心、replay、sync、hinge、cone-twist、identity、ragdoll、vehicle 八项共 135 例，统一选择达到八十项。未修改 QEMU 树八项全通过，无新增 skip。仍缺：跨架构物理确定性（x86-64 录制在 arm64 回放、跨架构 lockstep）的专门测试，以及 cloth/rope/soft-body/destructible/slider 的 arm64 覆盖。另：`test_physics` 是同组中唯一缺少 `LABELS "headless;physics"` 的测试，`ctest -L physics` 会漏掉它（既有问题，不影响 `-R` 选择）。


- **扩展物理验证追加**：2026-11-20 arm64 lane 新增 slider、cloth、rope、soft-body、destructible 五项和 character 30 例，统一选择达到八十六项，所有以物理模块为主体的已注册测试均纳入 arm64。仍缺：五个扩展模块各只有一个测试场景，首个失败断言会提前返回并遮住后续检查，汇总只报 1 例。
- **动画验证追加**：2026-11-20 arm64 lane 新增八项动画测试（73 个分项），统一选择达到九十四项。仍缺：GPU 蒙皮、跨架构逐位回放验证；locomotion、socket、aim 各只有单个用例。
- **AI 验证追加**：2026-11-20 arm64 lane 新增 `break_ai` 十四项，统一选择达到一百零八项。仍缺：真实关卡 navmesh、大规模群体性能、编辑器 AI 工具；nav follow、perception、behavior、steer 各只有单个用例。
- **音频验证追加**：2026-11-20 arm64 lane 新增二十三项音频测试（348 个分项），统一选择达到一百三十一项。仍缺：真实音频设备后端在 arm64 上的验证、core_app 语音通道与编辑器音频的 arm64 运行、跨架构逐位一致的 DSP 输出与真机实时期限。
- **规则引擎验证追加**：2026-11-20 arm64 lane 新增二十一项规则引擎测试（643 个分项），统一选择达到一百五十二项。仍缺：Redis 路径（`RULE_ENGINE_ENABLE_REDIS` 默认关闭，stream ext 中 10 例只打印 SKIP，643 例中有断言的为 633 例）、C11 并行执行器压力测试与 fuzz 的 arm64 运行、大规则集性能。
- **QEMU 偶发挂起记录**：`test_runtime_io` 的 fork 子进程在 qemu-user 下创建线程时于高宿主负载下偶发死锁（12 路并行 180 次中 5 次），原生不复现；待评估在 QEMU 用户态下改用不在 fork 子进程中起线程的等价断言。 2026-11-20 又在 `test_runtime_reload` 的同类用例（fork 子进程建 worker 线程后期待 abort）观察到一次；最小复现与 QEMU 上游 issue 358 复现程序均未触发，根因未定位。
- **arm64 lane 时间预算追加**：2026-11-20 外层守护由 300 秒放宽到 600 秒（实测 171 秒）。仍缺：`test_break_http` 在 QEMU 下比原生慢约 6 倍，若后续继续扩选，需要评估拆分 lane。
- **fork 子进程截止等待追加**：2026-11-20 两个 fork 后 abort 的用例改用 `tests/test_fork.h` 的 30 秒有界等待（io 例的阶段管道读与两例的 waitpid 都已限定），QEMU 挂起时会以本用例失败结束并给出诊断，不再拖垮整条 lane。根因仍未定位。
- **macOS Cocoa + MoltenVK 偶发构建失败记录**：最近 39 次 CI 中该 job 失败 4 次（`7ae28b5b`、`e1944152`、`753765ff`、`60aeae9d`），其中前三次都是 `clang: error: unable to execute command: posix_spawn failed: Resource temporarily unavailable`，即 `cmake --build build --parallel`（未限定并发数）在 macOS 15 runner 上耗尽进程资源；`60aeae9d` 那次是 `test_fork_deadline` 的 `snprintf` 声明问题，已修。待评估给该 job 的两处 `--parallel` 设定上限。
- **kernel/flow 验证追加**：2026-11-20 arm64 lane 新增 kernel 八项、kernel target 契约与 flow 三项（62 个分项），统一选择达到一百六十四项。仍缺：kernel actions/move/level 各只有一个用例；Flow 侧车格式的跨架构逐位一致性未验证。
- **无头 world 验证追加**：2026-11-20 arm64 lane 新增十五项 `headless;world` 测试（29 个分项），统一选择达到一百七十九项。仍缺：GPU 呈现（`*_gl`）与真实设备渲染的 arm64 验证；十项只有单个用例。
- **编辑器核心验证追加**：2026-11-21 arm64 lane 新增九个 `headless;editor` 可执行目标（doc/cmd/scene/components/viewport/gizmo/assets/i18n/scene_textures，共 177 个分项）和宿主目标契约，统一选择达到一百八十九项。原生全量 456 项零失败；非 root 干净容器中 arm64 189/189；远端 CI run 44852395640 的 arm64 job 136686557790 在提交 `819579b8` 上成功，原始日志严格断言确认九个分项计数、全部旧契约/e2e 和唯一既有 ptrace 设置跳过；主 CI 与独立 Windows D3D12 工作流均整体成功。仍缺：编辑器 shell/UI、音频编辑器、插件、Lua 集成、字体/平台设置、远程会话、GPU/窗口渲染和物理设备验证。
- **编辑器音频核心验证追加**：2026-11-21 arm64 lane 新增 `test_editor_audio`（23 个纯 CPU 分项），统一选择达到一百九十项。原生全量 456 项零失败；非 root 干净容器中 arm64 190/190；远端 CI run 44856764765 的 arm64 job 136700677779 在提交 `783482de` 上成功，原始日志严格断言确认音频及此前全部编辑器计数、旧契约/e2e 和唯一 ptrace 设置跳过；主 CI 与独立 Windows D3D12 工作流均整体成功。音频编辑器 shell/UI、真实设备、听感和跨架构逐位输出仍未覆盖。
- **编辑器插件核心验证追加**：2026-11-21 arm64 lane 新增 plugin cmds/host/sections/panels/manifest 五项（7/8/5/9/10，共 39 个纯 CPU 分项），统一选择达到一百九十五项。初版聚合写法触发 CTest 32 捕获组上限并返回零项，改为五个独立精确 alternative 后保持 31 组和严格集合差。原生全量 456 项零失败；非 root 干净容器中 arm64 195/195；远端 CI run 44860821764 的 arm64 job 136713543834 在提交 `07e0aec0` 上成功，原始日志严格断言确认全部旧计数、契约/e2e 和唯一 ptrace 设置跳过；主 CI 与独立 Windows D3D12 工作流均整体成功。动态库加载、CLI、shell/UI、Lua 集成和物理设备仍未覆盖。
- **Compose 核心验证追加**：2026-11-21 arm64 lane 新增 mycompose tree/remember/store/runtime/async 五项（28/8/27/8/17，共 88 个纯 CPU 分项），统一选择达到二百项。表达式维持 31 个捕获组上限，采用平铺精确 alternative。原生全量 456 项零失败；非 root 干净容器中 arm64 200/200；远端 CI run 44863859591 的 arm64 job 136723065162 在提交 `6d79959c` 上成功，原始日志严格断言确认全部 20 组计数、旧契约/e2e 和唯一 ptrace 设置跳过；主 CI 与独立 Windows D3D12 工作流均整体成功。Compose 与 myui 控件集成、C++20 对等层的 arm64 运行和 GPU 呈现仍未覆盖。
- **系统扩展与着色器 I/O 验证追加**：2026-11-21 arm64 lane 新增 break_cvar、break_xml、editor_flow、editor_image、shader_io 五项（12/13/3/7/59，共 94 个纯 CPU 分项），统一选择达到二百零五项。原生全量 456 项零失败；非 root 干净容器中 arm64 205/205；远端 CI run 44865662299 的 arm64 job 136728628102 在提交 `1323cfe7` 上成功，原始日志严格断言确认全部 25 组计数、旧契约/e2e 和唯一 ptrace 设置跳过；主 CI 与独立 Windows D3D12 工作流均整体成功。shader_io 主要是源码结构检查，不代表 GPU 或着色器编译器证据。插件动态加载、编辑器字体/设置/输入脚本和 shell/UI 仍未覆盖。
- **UI/渲染 CPU 路径验证追加**：2026-11-21 arm64 lane 新增 mycompose_myui、mycompose_widget_primitives、render_features、rt_trace、rhi_tlas_instance_encode、rhi_metal_format_mapping、input_extended 七项（18/7/4/2/2/5/21，共 59 个纯 CPU 分项），统一选择达到二百一十二项。原生全量 456 项零失败；非 root 干净容器中 arm64 212/212；远端 CI run 44867577433 的 arm64 job 136734595535 在提交 `351a5dfa` 上成功，原始日志严格断言确认全部 32 组计数、旧契约/e2e 和唯一 ptrace 设置跳过；主 CI 与独立 Windows D3D12 工作流均整体成功。单核输入变体、Vulkan 设备探测、GPU 渲染与光追硬件、真实输入设备仍未覆盖。
- **C++20 对等层验证追加**：2026-11-21 arm64 lane 新增 mycompose C++20 对等层四项、public API C++20 门禁、core-style 原型与 fork 截止等待辅助测试，统一选择达到二百一十九项。C++20 目标由 `aarch64-linux-gnu-g++` 编译，`test_mycompose_cpp20` 在 arm64 上检查真实 C/C++ ABI。`test_fork_deadline` 的故意超时标记由专用脚本限定，其他超时标记仍判失败。原生全量 456 项零失败；非 root 干净容器中 arm64 219/219，全部旧计数与契约通过。远端 CI run 44870376931 的 arm64 job 136743338509 在提交 `2891bc9b` 上成功，原始日志严格断言确认全部 36 组计数、旧契约/e2e、唯一 ptrace 设置跳过与限定的超时标记；主 CI 与独立 Windows D3D12 工作流均整体成功。qemu-user 下 fork 后建线程挂起的根因、GPU Compose 和编辑器 shell/Lua 仍未覆盖。
- **音频 PCM 流握手修复追加**：2026-11-21 arm64 QEMU 全量运行暴露 `test_voice_playback` 偶发 SEGFAULT。根因是混音读取与 close/set_hrtf 的存-读握手在 x86 宿主 qemu-user 下可重排（试金石 200000 次中 45322 次），close 因而释放仍在读取的环形缓冲。三处握手加入 seq_cst 栅栏，`test_audio_realtime_contract` 新增结构检查（先 RED 后 GREEN），QEMU 循环 400 次由 20 次崩溃降为 0。arm64 真机未测。
- **平台输入/窗口验证追加**：2026-11-21 arm64 lane 新增 platform_screen_simulated、platform_window_mode、pad_linux_feedback、pad_win_feedback_portable、win32_touch、wayland_touch 六项（3/14/3/4/4/4，共 32 个纯 CPU 分项，Windows/QNX 路径经假头文件编译），统一选择达到二百二十五项。原生全量 456 项零失败；修复音频握手后，非 root 干净容器中 arm64 225/225，全部 43 组计数与契约通过。远端 CI run 44873919545 的 arm64 job 136754291598 在提交 `f93cdbe7` 上成功，原始日志严格断言确认全部 43 组计数、旧契约/e2e 与唯一 ptrace 设置跳过；主 CI 与独立 Windows D3D12 工作流均整体成功。真实输入设备、合成器交互、单核亲和性变体与宿主 CMake 编译矩阵仍未覆盖。
- **RHI CPU 路径验证追加**：2026-11-21 arm64 lane 新增 rhi_rollout_log、rhi_runtime_select（49 项选择检查）、rhi_fault_injection（6）、rhi_wsi_attach（3）、rhi_golden_parity 五项，统一选择达到二百三十项。golden 比较在 arm64 与原生上的 MAE（0.33/0.64）完全一致。原生全量 456 项零失败；非 root 干净容器中 arm64 230/230，全部 45 组计数与契约通过。远端 CI run 44876090860 的 arm64 job 136760982706 在提交 `f894c566` 上成功，原始日志严格断言确认全部 45 组计数、golden MAE 与本地一致、旧契约/e2e 与唯一 ptrace 设置跳过；主 CI 与独立 Windows D3D12 工作流均整体成功。Vulkan 探测、GPU 设备、多后端符号形状和 arm64 真实渲染仍未覆盖。
- **编辑器/core_app 纯 CPU 组件验证追加**：2026-11-21 arm64 lane 新增 editor_input_script、editor_settings、editor_fonts、editor_audio_sink、core_app_mesh、core_app_runtime 六项（8/7/7/5/3/60，共 90 个纯 CPU 分项），统一选择达到二百三十六项。原生全量 456 项零失败；非 root 干净容器中 arm64 236/236，全部 51 组计数与契约通过。远端 CI run 44878718341 的 arm64 job 136769073389 在提交 `93239517` 上成功，原始日志严格断言确认全部 51 组计数、旧契约/e2e 与唯一 ptrace 设置跳过；主 CI 与独立 Windows D3D12 工作流均整体成功。字体真实系统用例在托管 runner 上找到 3 个候选（仓库自带两款加一款预装系统字体），不经 fontconfig；系统字体发现、core_app 语音通道与 lifecycle、编辑器 shell/Lua 与插件动态加载仍未覆盖。
- **插件/Lua/shell 验证追加**：2026-11-21 arm64 lane 新增 break_plugin（11，真实 arm64 共享库 `dlopen`）、editor_plugin_load（5）、editor_lua（37）、editor_shell（185）四项，统一选择达到二百四十项。试跑中发现一个纯本地 shell 用例误入 Snowflake 门控块，已移出并在非 Snowflake 构建中执行。原生全量 456 项零失败；非 root 干净容器中 arm64 240/240，全部 55 组计数与契约通过。远端 CI run 44881560470 的 arm64 job 136777765750 在提交 `e91bb19c` 上成功，原始日志严格断言确认全部 55 组计数；主 CI 与独立 Windows D3D12 工作流均整体成功。随后远程 CLI 参数解析用例也移出门控并改用临时目录，非 Snowflake 构建的 shell 增至 186 例。其余 47 个远程会话/网络面板用例（需 Snowflake）、插件 manifest CLI 与编辑器 GPU 呈现仍未在 arm64 覆盖。
- **跨平台可移植契约验证追加**：2026-11-21 arm64 lane 新增 glad_wgl_loader、platform_wsi_lifecycle（8）、d3d12_lifetime_hresult_contract（7）、net_loop_qnx（17）、qnx_perf_smoke（3）、break_plugin_unsupported（1）六项，统一选择达到二百四十六项。`test_core_app_assets` 经 `system()` 启动的宿主 shell 无法执行 arm64 烘焙器（未注册 aarch64 binfmt_misc，9 例失败），lane 不依赖宿主 binfmt 状态，因此排除。原生全量 456 项零失败；非 root 干净容器中 arm64 246/246，全部 60 组计数与契约通过。远端 CI run 44884540793 的 arm64 job 136786851930 在提交 `fa564267` 上成功，原始日志严格断言确认全部 60 组计数（editor_fonts 因上游新增用例为 8 例）；主 CI 与独立 Windows D3D12 工作流均整体成功。Windows/QNX/D3D12 真机行为、资产烘焙子进程与 Vulkan 表面 ABI 仍未在 arm64 覆盖。
- **core_app 生命周期 arm64 验证追加**：2026-11-21 生命周期驱动接入 `CORE_APP_RUNNER`（交叉模拟器，原生为空），十二个 `test_core_app_lifecycle_*` 真实进程测试进入 arm64 lane，统一选择达到二百五十八项。`LD_PRELOAD` 故障注入在模拟运行时显式跳过并打印 UNVERIFIED，只在原生 Linux 覆盖。原生全量 456 项零失败；非 root 干净容器中 arm64 258/258。arm64 上的故障注入、资产烘焙子进程与 core_app 语音通道仍未覆盖。
- **core_app 语音通道 arm64 验证追加**：2026-11-21 语音通道驱动接入 `CORE_APP_RUNNER`，`test_core_app_voice_lane`（fake 语音通道、帧计数、trace 确定性与 CLI 拒绝）进入 arm64 lane，统一选择达到二百五十九项。生命周期切片在远端 CI run 44889138925 的 arm64 job 136800898270 上以精确 258 项通过。原生全量 456 项零失败；非 root 干净容器中 arm64 259/259。生命周期切片所在提交 `3d83a1d3` 的主 CI 与独立 Windows D3D12 工作流均整体成功。真实音频设备与回声消除质量仍未在 arm64 覆盖。
- **资源包打包往返 arm64 验证追加**：2026-11-21 打包往返驱动接入 `TOOL_RUNNER`，`test_packer_roundtrip` 在 arm64 上经 QEMU 运行真实的 `packer` 与 `verify_pak`，统一选择达到二百六十项。原生全量 456 项零失败；非 root 干净容器中 arm64 260/260。运行时 VFS 挂载已由 lane 内的 `test_vfs` 覆盖；该测试不覆盖打包成功替换已有包的路径。
- **编辑器插件清单命令行 arm64 验证追加**：2026-11-21 清单命令行驱动接入 `EDITOR_RUNNER`，lane 构建 `editor` 并经 QEMU 运行 `test_editor_plugin_manifest_cli`（非法清单在开窗前以退出码 2 拒绝、合法清单报告条目），统一选择达到二百六十一项。原生全量 456 项零失败；非 root 干净容器中 arm64 261/261。远端 CI run 44893304171 的 arm64 job 136813548754 在提交 `db25a513` 上以精确 261 项通过，主 CI 与独立 Windows D3D12 工作流均整体成功。开启 `BREAK_EDITOR_PLUGINS` 后的开窗加载路径与真实窗口仍未在 arm64 覆盖。
- **arm64 lane 收尾结论**：2026-11-21 对 lane 外剩余五十项 headless 测试逐项归类：宿主契约、嵌套构建与符号检查、真实设备依赖、qemu-user binfmt 限制，以及实测通过但耗时 104 秒且依赖挂钟轮询的 `test_core_app_voice`，均不纳入 arm64 QEMU lane；lane 稳定在二百六十一项。
- **qemu-user fork 挂起复查**：2026-11-21 两个 fork 后建线程的 abort 用例已有 30 秒子进程截止等待；arm64 QEMU 下交替运行各 60 次 0 次挂起，根因仍未定位，保持监测。
- **第 9 节（物理）追加**：2026-11-21 x86-64 与 arm64 的物理结果已逐位一致：根因是 `fast_rsqrt` 在 SSE 平台用近似 `rsqrtss`，现在所有架构都用正确舍入的 `1.0f / sqrtf`，物理与数学源码另以 `-ffp-contract=off` 禁止 FMA 融合（否则 AppleClang 与 x86-64-v3 构建会得到不同哈希）；`test_physics_replay` 以金标准哈希守住，x86 与 arm64 CI 同时运行。仍缺：金标准场景不含旋转，libm 三角函数的跨版本/跨平台差异（`atan2f` 实测 1 ULP）尚未纳入；Windows/macOS 已由 CI 7e6fb69d 验证通过；并行 solver。
- **第 9 节（物理）追加**：带旋转的金标准用例（非零惯量与恒定角速度，240 步内 `sinf`/`cosf` 各调用 240 次）在 glibc 2.39/2.44 x86-64 与 glibc 2.39 arm64 上哈希一致，加入 `test_physics_replay`。仍缺：hinge、cone-twist、slider 约束（使用 `atan2f`，不同 glibc 间实测 1 ULP 差异）的跨平台金标准。
- **第 9 节（物理）追加**：物理角度改用确定性 `math_atan2f`（只用 IEEE 基本运算，最大误差约 3.2e-7 弧度），带限位铰链在 glibc 2.39 与 2.44 间由分歧变为逐位一致，加入第三个金标准。仍缺：`sinf`/`cosf`（四元数积分与软体创建）与载具的常量 `tanf` 仍来自平台 libm（已测环境与 CI 一致），并行 solver。
- **第 9 节（物理）追加**：新增宿主契约 `test_physics_determinism_contract`，在任何主机上阻止三类跨平台确定性回退（平台 `atan2f`、SSE 近似倒数平方根、缺少 `-ffp-contract=off`），弥补金标准只在特定 glibc 上失败的检测缺口。
- **第 9 节（物理）追加**：2026-11-21 物理改用确定性 `math_sincosf`（`quat_from_axis_angle`、软体创建），载具 `tanf` 改为字面量，物理代码不再依赖任何平台三角函数，源码契约同步禁止。上一条中的「`sinf`/`cosf` 与载具 `tanf` 来自平台 libm」由此关闭。仍缺：并行 solver；MSVC 若启用 `/arch:AVX2` 需补 `/fp:contract-`。
- **第 9 节（物理）追加**：2026-11-21 新增并行接触求解：按刚体岛分发到 job，世界统计按配对顺序重放，与串行逐位相同；BVH refit 改为批量，32k 刚体串行步长 10.5→3.6 ms。上文「并行 solver」中的接触部分由此交付。仍缺：距离/铰链等约束求解、积分与 refit 的并行；引擎主循环（`main.c`）尚未启用调度器；MSVC 若启用 `/arch:AVX2` 需补 `/fp:contract-`。
- **第 4 节（任务）追加**：2026-11-22 任务系统新增协作式取消：调用方持有 `TaskCancelToken`，`task_submit_cancellable` 提交的任务在令牌置位后不再执行 `fn`，但仍完成并释放依赖它的任务；运行中的任务可轮询 `task_cancel_requested`。见 [`docs/design/runtime_thread_model.md`](../design/runtime_thread_model.md)「任务取消」。上文「取消」由此交付。仍缺：跨帧 continuation、任务图可视化、工作窃取调优。
- **物理验证追加**：2026-11-22 cloth、rope、soft-body、destructible、slider 测试按场景拆为独立用例（共 17 例），单个场景失败不再遮住其余场景。上文「五个扩展模块各只有一个测试场景」由此关闭。
- **动画验证追加**：2026-11-22 locomotion、socket、aim 测试分别补到 5、4、5 例，覆盖插值区间、旋转变换、名字与关节校验、权重夹取和链越界跳过。上文「locomotion、socket、aim 各只有单个用例」由此关闭。仍缺：GPU 蒙皮、跨架构逐位回放验证。
- **AI 验证追加**：2026-11-22 perception、steer、behavior、nav follow 测试分别补到 4、5、4、5 例，覆盖视锥边界与三维角度、侧移方向与邻居上限、行为树短路与畸形树、路径跳点与不越界步长。上文「nav follow、perception、behavior、steer 各只有单个用例」由此关闭。仍缺：真实关卡 navmesh、大规模群体性能、编辑器 AI 工具。
- **kernel/flow 验证追加**：2026-11-22 kernel move、actions、level 测试分别补到 5、4、4 例，覆盖输入夹取与方向、多来源绑定与非法绑定、侧车格式与各类错误回滚。上文「kernel actions/move/level 各只有一个用例」由此关闭。仍缺：Flow 侧车格式的跨架构逐位一致性未验证。
- **kernel/flow 验证追加**：2026-11-22 `test_break_flow_serial` 新增序列化字节金标准（336 字节，固定 FNV-1a 哈希，再加载写出逐字节相同），x86-64 与 arm64 CI 都对它断言。上文「Flow 侧车格式的跨架构逐位一致性未验证」由此关闭。
- **无头 world 验证追加**：2026-11-22 time_of_day、decal、road、voxel、world_stream、vegetation、visarea、mesh_stage、world_stream_job 都补到 3~5 例，期间修复 `visarea_visible` 对 NULL 房间数组的读取崩溃。上文「十项只有单个用例」中九项由此关闭；`test_mesh_gpu` 的上传与绘制需要真实设备，保持单个无头用例。仍缺：GPU 呈现与真实设备渲染的 arm64 验证。
- **规则引擎验证追加**：2026-11-22 arm64 lane 打开 `RULE_ENGINE_ENABLE_C11_PARALLEL`，C11 并行执行器压力测试与 `rule_engine_fuzz_smoke` 在 arm64 上运行。上文「C11 并行执行器压力测试与 fuzz 的 arm64 运行」由此关闭。仍缺：Redis 路径、大规则集性能。
- **规则引擎验证追加**：2026-11-22 `rule_engine_bench` 新增 100/300/1000 条规则场景。冷加载与规则数成线性，热求值约为 n²（1000 条规则单次约 390 ms），原因是每次触发后重新求值全部已见规则。上文「大规则集性能」由此有了测量；仍缺：按读集增量重算以消除 n² 增长、Redis 路径。
- **规则引擎验证追加**：2026-11-22 议程已触发键改为哈希索引查找，1000 条规则单次求值由约 390 ms 降至约 225 ms，去重语义不变。仍缺：按读集增量重算、`retracted_root` 线性扫描事实、Redis 路径。
- **规则引擎验证追加**：2026-11-22 没有 retract 标志时跳过 retract 门控扫描，1000 条规则单次求值降至约 171 ms（最初约 390 ms）。仍缺：按读集增量重算、条件求值中的字符串分配、Redis 路径。
- **规则引擎验证追加**：2026-11-22 条件求值的帧栈与规则栈改为栈上内置数组，简单条件匹配不再分配堆内存，1000 条规则单次求值降至约 152 ms（最初约 390 ms）。仍缺：按读集增量重算、Redis 路径。
- **规则引擎验证追加**：2026-11-22 新增 CI lane `lane-rule-engine-redis`，以 libhiredis 构建原生 Redis 提供者，并对临时 redis-server 运行规则引擎测试（不允许任何 SKIP）。上文「Redis 路径」在 Linux 上由此关闭；仍缺：Windows/macOS 上的 Redis 路径、按读集增量重算。
- **第 4 节（任务）追加**：2026-11-22 新增跨帧 continuation 队列 `TaskFrameQueue`（到第 N 帧执行，可在 TaskSystem 上并行并支持取消）。上文「跨帧 continuation」由此交付。仍缺：任务图可视化、工作窃取调优。
- **第 4 节（任务）追加**：2026-11-22 任务系统新增每 worker 的执行、窃取与空闲睡眠计数及 inline 执行计数，为工作窃取调优提供测量。仍缺：窃取策略调优本身、任务图可视化。
- **规则引擎验证追加**：2026-11-22 recognize-act 循环实现按读集增量重算（默认开启，以 400 个随机程序的开关差分测试和评审反例守护），1000 条规则单次求值降至约 37 ms（最初约 390 ms）。上文「按读集增量重算」由此交付。仍缺：Windows/macOS 上的 Redis 路径。
- **第 4 节（任务）追加**：2026-11-22 任务系统新增可选的任务图追踪：定长日志记录每个任务的开始/结束时间、执行线程和依赖边，并导出为 Chrome trace 文档（每个 worker 一条轨道，依赖画成 flow 箭头）。见 [`docs/design/runtime_thread_model.md`](../design/runtime_thread_model.md)「任务图追踪与 Chrome trace 导出」。上文「任务图可视化」由此交付。仍缺：工作窃取策略调优。
- **规则引擎验证追加**：2026-11-22 `lane-rule-engine-redis` 改为矩阵，新增 macOS 15（Homebrew hiredis 与 redis，Metal 后端需要的 shaderc/spirv-cross 一并安装）。macOS 作业 136971379894 成功，`redis_roundtrip_when_service_available` 通过，测试输出中没有 SKIP。上文「Windows/macOS 上的 Redis 路径」中的 macOS 部分由此关闭；仍缺：Windows 上的 Redis 路径（Windows runner 没有现成的 Redis 服务）。
- **第 4 节（任务）追加**：2026-11-22 工作窃取改为按优先级窃取（先扫所有 worker 的高优先级队列），并且 worker 先取全局提交再弹本地队列，外部提交的高优先级任务不再被本地低优先级任务挡住。见 [`docs/design/runtime_thread_model.md`](../design/runtime_thread_model.md)「工作窃取的优先级策略」。上文「工作窃取调优」由此交付，第 4 节列出的任务缺口全部关闭。
- **第 9 节（物理）追加**：2026-11-22 刚体积分与积分后 BVH 叶子 refit 可在 `parallel_for` 上按刚体区间并行（默认至少 8192 个刚体，有醒着的 CCD 刚体时保持串行），与串行逐位相同；32768 个刚体每步 2.73 → 2.27 ms。见 [`docs/design/physics_extended.md`](../design/physics_extended.md)「并行积分与积分后 BVH refit」。上文「积分与 refit 的并行」中积分与积分后 refit 由此交付。仍缺：距离/铰链等约束求解与积分前 refit 的并行；引擎主循环（`main.c`）尚未启用调度器；MSVC 若启用 `/arch:AVX2` 需补 `/fp:contract-`。
- **第 9 节（物理）追加**：2026-11-22 引擎主循环（`main.c`）把 `TaskSystem` 交给物理世界作为并行调度器，并在销毁前解除，由源码契约 `test_main_physics_dispatch_contract` 守住。上文「引擎主循环（`main.c`）尚未启用调度器」由此关闭。约束求解不做并行：每个世界最多 `PHYSICS_MAX_CONSTRAINTS`（64）个约束，Gauss-Seidel 只迭代 4 次，派发开销大于收益；积分前 refit 只被 CCD 扫掠读取，而有醒着的 CCD 刚体时积分本就串行（见上一条）。仍缺：若约束上限提高到数千，需要按岛着色的并行约束求解；MSVC 若启用 `/arch:AVX2` 需补 `/fp:contract-`。
- **第 5 节（线程/消息）追加**：2026-11-22 Runtime Core 新增消息总线 `BreakRuntimeBus`（`engine/src/runtime/runtime_bus.h`）：带版本上限和 payload 预算的 kind 注册表，按 kind 把消息复制给订阅者各自的有界队列；队列满时丢弃该份并计数，发布者得到 OVERLOAD 而不会阻塞；可导出 kind、订阅者与队列计数组成的 JSON 拓扑。见 [`docs/design/runtime_message_model.md`](../design/runtime_message_model.md)「消息总线」。上文「统一 engine-wide event bus、背压策略和可观测的消息拓扑」中的总线本身、背压与拓扑由此交付。仍缺：把各线程域现有队列接入总线；按 kind 的优先级与配额。
- **第 5 节（线程/消息）追加**：2026-11-22 消息总线的 kind 支持 `control`（副本使用订阅者队列的预留控制容量，数据占满队列时仍能送达）和 `max_per_tick`（每个 tick 的发布配额，超出即 OVERLOAD 并计数）。见 [`docs/design/runtime_message_model.md`](../design/runtime_message_model.md)「按 kind 的优先级与配额」。上一条中的「按 kind 的优先级与配额」由此交付。仍缺：把各线程域现有队列接入总线。
- **第 17 节（大世界/流式）追加**：2026-11-22 `break_replication_core` 新增跨 cell authority 交接 `BreakCell`（`engine/src/network/break_cell_handoff.h`）：OFFER/ACCEPT/COMMIT/COMMIT_ACK/ABORT 五种消息，源在发送 COMMIT 前放弃权威，目标只在 nonce 匹配时接受，丢包、重复、乱序和延迟下任何时刻最多一个权威，交接中的写入随 COMMIT 送达。见 [`docs/design/cell_handoff.md`](../design/cell_handoff.md)。上文「跨分区 authority handoff」的协议核心由此交付。仍缺：cell 划分与负载均衡、跨进程传输接线、持久化、AoI 与客户端连接随交接迁移。
- **第 17 节（大世界/流式）追加**：2026-11-22 新增均匀网格分区 `BreakCellPartition`（`engine/src/network/break_cell_partition.h`）：把位置映射到行优先的 cell id，并按到当前 cell 的欧氏距离加滞后带决定何时发起 `BreakCell` 交接，边界抖动不会导致反复交接。见 [`docs/design/cell_handoff.md`](../design/cell_handoff.md)「分区」。上一条中的「cell 划分」由此交付（均匀网格）。仍缺：按负载拆分或合并 cell、跨进程传输接线、持久化、AoI 与客户端连接随交接迁移。
- **第 17 节（大世界/流式）追加**：2026-11-22 新增按负载分配 cell 的规划器 `break_cell_balance`（`engine/src/network/break_cell_balance.h`）：按 Hilbert 曲线排序后切成每台服务器一段，使最忙的服务器负载最小（与穷举结果一致），并以 `break_cell_balance_needed` 按阈值判断是否值得重新分配。见 [`docs/design/cell_handoff.md`](../design/cell_handoff.md)「按负载分配」。上一条中的「按负载拆分或合并 cell」由此以“按负载把 cell 分给服务器”的方式交付。仍缺：跨进程传输接线、持久化、AoI 与客户端连接随交接迁移。
- **第 17 节（大世界/流式）追加**：2026-11-22 新增 cell 交接的跨进程传输 `break_cell_link`（`engine/src/network/break_cell_link.h`）：`BreakCellMsg` 以带 HMAC-SHA256 的 UDP 数据报发送，接收方校验头部、对端与每个对端的重放窗口；发送方重启后序号从墙钟开始，正常走时的时钟可避免误判重放，时钟不可用时创建失败，倒拨场景不属于持久化保证。见 [`docs/design/cell_handoff.md`](../design/cell_handoff.md)「跨进程传输」。上一条中的「跨进程传输接线」由此交付。仍缺：持久化、AoI 与客户端连接随交接迁移、密钥轮换。
- **第 17 节（大世界/流式）追加**：2026-11-22 `break_cell_link` 支持不停机的密钥轮换（线格式版本 2 带 `key_id`，link 同时接受当前与上一个密钥，退役后拒绝旧密钥）。见 [`docs/design/cell_handoff.md`](../design/cell_handoff.md)「跨进程传输」。上一条中的「密钥轮换」由此交付。仍缺：持久化、AoI 与客户端连接随交接迁移。
- **第 17 节（大世界/流式）追加**：2026-11-22 `BreakCell` 支持崩溃恢复：快照包含所有记录和事务号、nonce 计数器，带哈希校验；配合 `hold_outbox` 和“先快照再 flush”的顺序，从最新快照恢复的 cell 不会再次拥有已交出的实体。见 [`docs/design/cell_handoff.md`](../design/cell_handoff.md)「崩溃恢复」。上一条中的「持久化」由此交付。仍缺：AoI 与客户端连接随交接迁移。
- **第 17 节（大世界/流式）追加**：2026-11-22 新增 `BreakCellView`（合并各 cell 的 AoI 报告，带宽限期，实体交接时客户端看不到 leave/enter）和 `BreakCellRoute`（按最高 epoch 把输入路由到当前权威 cell），见 `engine/src/network/break_cell_view.h` 与 [`docs/design/cell_handoff.md`](../design/cell_handoff.md)「可见性与连接随交接迁移」。上一条中的「AoI 与客户端连接随交接迁移」由此交付，第 17 节 cell 交接相关的缺口已全部关闭。
- **第 5 节（线程/消息）追加**：2026-11-22 第一个线程域接入消息总线：core_app 语音 worker 的设备事件以 control kind 发布到 `BreakRuntimeBus`，不再只能靠轮询计数器发现；总线新增 `break_runtime_bus_kind_matches`，多个组件共用一个 kind 时检查登记参数一致。见 [`docs/design/runtime_message_model.md`](../design/runtime_message_model.md)「语音设备事件接入总线」。仍缺：LogicThread、Task、Network/IO、PAL/MainLoop、Profiler 队列接入总线，core_app 主循环改为订阅语音事件。
- **第 5 节（线程/消息）追加**：2026-11-22 core_app 主循环改为从总线队列读取语音切换结果，不再逐帧比较计数器。上一条中的「core_app 主循环改为订阅语音事件」由此交付。仍缺：LogicThread、Task、Network/IO、PAL/MainLoop、Profiler 队列接入总线。
- **动画验证追加**：2026-11-22 `test_animation` 固定了分层混合（加法层、骨骼掩码、交叉淡入）的跨架构金标准哈希，动画采样与混合源码改为 `-ffp-contract=off` 编译，并由 `test_physics_determinism_contract` 检查。见 [`docs/design/animation_extended.md`](../design/animation_extended.md)「跨架构逐位一致的混合」。上文「跨架构逐位回放验证」由此对混合部分交付。仍缺：GPU 蒙皮；两骨骼 IK 仍使用平台 `atan2f`。
- **动画验证追加**：2026-11-22 两骨骼 IK 改用 `math_atan2f`，固定了跨平台金标准哈希；同时修复已弯曲的链在弯曲平面与 pole 不一致时末端偏离目标（最多 0.5）的缺陷。见 [`docs/design/animation_extended.md`](../design/animation_extended.md)「跨架构逐位一致的混合」。上一条中的「两骨骼 IK 仍使用平台 `atan2f`」由此关闭。仍缺：GPU 蒙皮。
- **第 5 节（线程/消息）追加**：2026-11-22 Profiler 与消息总线接通：总线的丢弃与拒绝以带 correlation_id 的 profiler 事件记录，Chrome trace 中可见背压发生在因果链的哪一步。仍缺：LogicThread、Task、Network/IO、PAL/MainLoop 队列接入总线。
- **第 5 节（线程/消息）追加**：2026-11-22 Task workers 接入消息总线：任务完成后由 worker 发布带 correlation_id 的完成通知，拥有者从自己的队列得知完成情况。见 [`docs/design/runtime_message_model.md`](../design/runtime_message_model.md)「任务完成接入总线」。仍缺：LogicThread、Network/IO、PAL/MainLoop 队列接入总线。
- **第 5 节（线程/消息）追加**：2026-11-22 IO workers 接入消息总线：每个 IO 完成都会在总线上发一条不含文件内容的通知。仍缺：LogicThread、Network、PAL/MainLoop 队列接入总线。
- **动画验证追加**：2026-11-22 GPU 蒙皮实际已实现（GL/Vulkan/D3D12 蒙皮顶点着色器、`skinned_pipeline`、关节矩阵 texel buffer），此前「仍缺：GPU 蒙皮」的记录有误。`test_vulkan` 新增 GPU 与 CPU（`lod_skin_positions`）的逐列像素对照，误差 1 像素以内，并用反向权重检查斜率方向。见 [`docs/design/animation_extended.md`](../design/animation_extended.md)「GPU 蒙皮与 CPU 参考对照」。动画验证的缺口由此关闭。
- **第 5 节（线程/消息）追加**：2026-11-22 Network 接入消息总线：`break_net` reactor 提供事件 hook（入队与丢弃都上报，不含负载），core_app transport 把每个网络事件以带 correlation_id 的 control 通知发布到总线，CoreAppThread 每个 tick 取空。见 [`docs/design/runtime_message_model.md`](../design/runtime_message_model.md)「网络事件接入总线」。仍缺：LogicThread、PAL/MainLoop 队列接入总线。
- **第 5 节（线程/消息）追加**：2026-11-22 PAL/MainLoop 接入消息总线：`runtime_mainloop` 观察器把主循环每帧读取的平台事实（尺寸、关闭请求、WSI 状态、缩放）的变化发布为 control 通知，编辑器主循环已接入。见 [`docs/design/runtime_message_model.md`](../design/runtime_message_model.md)「PAL/MainLoop 接入总线」。仍缺：LogicThread 队列接入总线；编辑器内的通知订阅方。
- **第 5 节（线程/消息）追加**：2026-11-22 LogicThread 接入消息总线：core_app 的 CoreAppThread 订阅 IO 完成通知，每个 tick 取空，并核对每条通知对应一次已完成的场景读取。见 [`docs/design/runtime_message_model.md`](../design/runtime_message_model.md)「LogicThread 订阅 IO 通知」。上文各条「仍缺：LogicThread …接入总线」由此对 core_app 交付。仍缺：C++ framework 的 LogicThread 消费总线；编辑器内的主循环通知订阅方。
- **第 5 节（线程/消息）追加**：2026-11-22 编辑器 shell 订阅主循环通知，渲染调试面板显示窗口尺寸、缩放、WSI 状态与关闭请求次数。见 [`docs/design/runtime_message_model.md`](../design/runtime_message_model.md)「编辑器订阅主循环通知」。上一条中的「编辑器内的主循环通知订阅方」由此交付。仍缺：C++ framework 的 LogicThread 消费总线。
- **资源/热加载验证追加**：2026-11-22 修复兼容 async loader 在完成发布后读取请求槽写日志的数据竞争，五类失败路径都先记录日志再发布完成。增强后的真实 burst 用例在修复前由 TSan 检出，修复后两个 CPU 上连续 100 次完整测试通过；TSan CI 不再排除 `test_async_loader`。详见 [`docs/design/runtime_asset_streaming.md`](../design/runtime_asset_streaming.md)「兼容 loader 的完成发布所有权」。


## 补充（2026-11-22）：第 5 节的 C++ framework IO 通知消费

`bk::RuntimeBusApplication` 与可选静态库 `common_runtime` 现已让 C++20 framework 的 `Init/Tick/DeInit` 生命周期消费 `BREAK_RUNTIME_IO_NOTICE_KIND`：应用借用总线，自有 64 槽（16 个 control 预留）队列，以 `framework.application.io` 订阅，并在 Tick 所有者线程回调 `OnRuntimeIoNotice`。调用方负责 IO attach/kind 注册、IO 生产者与全局 shutdown；总线必须比挂接关系长寿。Attach、失败重试、重复 Init 拒绝、畸形计数、先退订后销毁队列及幂等清理的完整契约见 [`docs/design/runtime_message_model.md`](../design/runtime_message_model.md)「C++20 framework 消费 IO 通知」，使用顺序见 [`docs/Build_Guide.md`](../Build_Guide.md)。

上文“C++ framework 的 LogicThread 消费总线”这一后续追加缺口由此对 IO notice 关闭，但不表示创建了新的线程，也不表示所有消息类型已经接入。`common_runtime` 使用 C++20；本文历史段落中的 C++11 仅为旧记录。根 `BREAK_FRAMEWORK_ENABLE_RUNTIME` 默认 OFF，默认 `empty` 仍无 `common_runtime`、`runtime_core` 或 `engine` 依赖，因此本项是显式可选能力，不是默认应用行为。

当前证据限于 `test_framework_runtime_bus` 的 9 个行为用例、focused CTest 3/3、根契约 1/1（四个子树）以及实现者记录的 focused ASan/UBSan/TSan 通过。完整 Vulkan/OpenGL、ASan 非图形套件、fuzz、Windows/macOS/其他生成器与远端 CI 尚待最终验收；不能据此把第 5 节全部线程/消息能力或全平台验收标记为完成。

验证补充（2026-11-22）：本项在 rebase 后源码上完成标准 Wayland Vulkan 453/453、OpenGL 451/451、ASan+UBSan 非图形 438/438、fuzz 14/14 与相关 TSan 6/6，未改变默认依赖边界。arm64、Windows、macOS 和远端流水线结果不由 Linux 本地证据推断，须以实际平台收据关闭对应验证缺口。

平台验证补充（2026-11-22）：本项的 arm64 QEMU 276/276、Windows MSVC/D3D12 远端作业、macOS Metal/MoltenVK 实机及两种根构建生成器均已取得实际通过证据；主 CI 为 24 成功、3 条件跳过、0 失败。Proton 仅按兼容通道记录，两个合同在无 GPU 时返回 77 跳过，不将其写成 GPU 通过。详见 `docs/Implementation_Status.md` 的 framework 总线远端与实机验收。

## 补充交付记录（2026-11-22）：第 14 节的 core_app 本地崩溃上下文

- **自动摘要缺口的部分关闭**：正式 `core_app` 现在可通过显式 `--crash-context DIR` 安装既有 `break_crash` 处理器，并把 RHI/GPU、网络计数和输入计数发布到 context-blob。它关闭的是上文“各子系统自动填写摘要”在这一应用内的缺口，不代表所有 engine、演示或编辑器已经接入，也不代表崩溃上传已成为产品能力。
- **默认与生命周期**：运行时默认 OFF；未传选项时不安装、不建 spool、不发布。start 在参数与网络配置校验后、`core_app_run` 前执行；随后先发布请求的 backend、`gpu=pending`、其余值归零的初始快照，`runtime_running` 后发布真实 tick 0，之后只在完整 tick 末尾发布。运行返回后 stop 恰好一次，先清 blob 再卸载，成功与失败都保留原运行结果。`BREAK_ENABLE_CRASH=OFF` 时选项明确 unavailable 并退出 2。
- **privacy allowlist**：只允许 `backend/gpu`、`live/seen/dropped`、`tick/keys/pads/touches/gestures/touch_status/haptic_status`。不包含原始按键码、文本、坐标、输入设备名、触摸来源 ID、网络地址、连接 key、session id、PSK 或数据包内容。快照仅在 `CoreAppThread` 上生成，字符串仅回调期间借用，无堆分配、跨线程采集或信号内发布。
- **无上传边界**：`core_app` 不链接 `break_crash_upload_http`，该选项只写本地捕获/spool，不上传记录。生产收集服务、上传者认证与运营保留策略仍是缺口。
- **真实证据**：原生 Linux 已验证第 2 帧 SIGABRT 的严格 `record/none/tick=1/keys=1` 和全部零计数、`runtime_running` 前 SIGABRT 的 `pending/tick=0/keys=0`，以及成功/失败退出时的 stop 与零 pending。focused CTest **7/7**、diagnostics **7/7**；compat/NM/config 为 **3 pass + 3 expected skip + 0 fail**。ASan/TSan 无 runtime 和 native preload 不可用均明确 77，UBSan 无额外 runtime 的强制路径完整执行并返回 0。
- **仍未交付/未验证**：Windows 仍是 start=false stub，非 Linux full-process 不声称捕获；ASan/TSan 插桩后的真实崩溃序列未运行。完整 Vulkan/OpenGL、ASan/UBSan 非图形与 fuzz、相关 TSan、root/default 契约、Windows/macOS/arm64 及远端 CI 尚待 Task 4 后续验收，本记录不预写成功或 run-id。

## 最终验收补充（2026-11-23）：第 14 节 core_app 本地崩溃上下文

本节是上一追加段“尚未验证”之后的证据更新，历史时点保持不变。

- **Linux 本地矩阵**：rebase 前 `acc3c5d2` 的 Vulkan/OpenGL 分别为 470/470、468/468（各 4 项条件 skip），ASan+UBSan 非图形 443/443（4 项条件 skip）+ fuzz 14/14，TSan 相关 8/8，两种根契约各 1/1。rebase 到 `33cc4be4` 后的 `321cf4f9` 的 Vulkan/OpenGL 资源交集各 3/3、core_app focused 7/7、ASan 资源/崩溃交集 7/7 + fuzz 14/14、TSan 资源与并发交集 9/9、两种根契约各 1/1；无冲突标记，双方追加内容均保留。
- **sanitizer 能力边界**：ASan 真实 full-process 已通过，真实 runtime 为 `libasan.so.8`/`libtsan.so.2`；ASCII 或空 ASan/TSan runtime 均在创建工作目录/进程前返回 77，UBSan 不需要额外 runtime。早期 sigaction 懒解析与 helper 去插桩只影响测试基础设施，`core_app` 保持插桩。TSan full-process 在本机 Fedora GCC 16/glibc 2.44 仍以 Lua longjmp CHECK 退出 66，未验证通过，等待 Ubuntu CI。
- **macOS ARM64**：中间 `0ddd` 的 Metal 全量 435/435、MoltenVK 修正 SDK 前缀后全量 438/438，各 5 项条件 skip（含 crash_context）；最终 `321cf4f9` 两套资源/diagnostics/lifecycle 交集各 7/7（crash_context 明确 skip）、graphics/gpu 各 6/6。MoltenVK 初轮因 Homebrew 顶层 include 符号链接发生 staging 失败，改用实际 `vulkan-headers`/`shaderc` 前缀后才通过，保留该失败历史。非 Linux 捕获仍不能据此声称。
- **仍缺外部验收**：Windows 实机、主 CI、windows-d3d12、由 `engine/CMakeLists.txt` 触发的 QUIC 和 Proton 待后续结果，不预写 run-id 或成功。Windows install=false stub、无上传接线及非 Linux full-process 不声称捕获的边界不变。

### Windows 实机补充（`321cf4f9`）

前述 Windows 实机待办已有结果：Windows Clang 的 D3D12 树构建成功，完整非图形 CTest 共 **425 项，4 失败、5 项条件 skip**，不能写成全套通过。diagnostics **7/7**（POSIX 用例只是占位，install=false stub 不是捕获证据）、runtime **65/65**；crash_build OFF、nested 契约通过，target、crash_context 按平台 skip；VFS、async loader、Runtime IO 分别通过。

`test_locked_dependencies` 首轮缺少 `ENGINE_LOCKED_DEPS_ALLOW_ABSENT=1` 失败，按 CI 环境设置后通过。平台 runtime 为 **20/26**，远程桌面窗口样式、最大化、全屏恢复失败；D3D12 UAV 交换链创建返回 `0x887a0022`，WARP 亦失败，warp_runtime 条件 skip，不声称 GPU 或交互桌面通过。

`test_scene_serial` 为 **121/122**，`failed_load_keeps_previous_scene` 中 `scene_load_binary(wd,&dst,pa)` 失败。scene 实现和测试从 `0ddd`、rebase base 到当前均无变化，故不是本分支改动引入；根因仍未关闭，记录为独立既有/平台问题，不谎称环境原因已证明，待 Windows CI 交叉核验。

主 CI、windows-d3d12、QUIC（因 `engine/CMakeLists.txt` 变更会触发）和 Proton 仍待，不预写 run-id 或成功。Windows install=false stub、无上传接线及非 Linux 捕获边界不变。

### 远端验收收据（`7fdcdfe318f43ce4f8620f0e455be795bb66e87b`）

[主 CI 45101195431](https://github.com/konyka/break/actions/runs/45101195431)：27 个矩阵作业，24 success、3 conditional skipped、0 failure；arm64 job `137452184436` 的 QEMU 选择套件 276/276，含 VFS、async loader、Runtime IO、core_app runtime。Ubuntu 24.04 TSan job `137452533153` 的 Configure/Build/Test (headless suite) 全成功，但无逐项 crash-context/BCR 日志，只称 TSan headless suite 通过，不伪造独立 SIGABRT/BCR artifact；Fedora longjmp 边界不变。

[windows-d3d12 45101195116](https://github.com/konyka/break/actions/runs/45101195116) 成功，Headless+contract、WARP floor、push-constant gate、Agility deployment、artifact upload 均成功；托管 Windows Clang 也成功。本机 scene_serial 单例失败仍未定位，本机全套不称通过。[QUIC 45101195104](https://github.com/konyka/break/actions/runs/45101195104) conclusion=success，但 `SNOWFLAKE_READ_TOKEN` 未配置，UNAVAILABLE、No test ran，四个场景未执行，不是 QUIC 测试通过。[Proton 45102712864](https://github.com/konyka/break/actions/runs/45102712864) 成功，上游 run-id=`45101195116`、artifact ID `14785842612`，device/pipeline contract 均 77，仅兼容通道，不是 GPU 或原生 D3D12 通过。

这些收据不属于本收据文档提交之后的工作流；新主 CI、windows-d3d12、Proton 待实际核验，不预写成功或 run-id。Windows install=false stub 与非 Linux 捕获边界不变。


## 补充（2026-11-23）：fork 截止等待清理与剩余边界

本次只关闭测试基础设施中的 waitpid 中断与错误所有权缺口。`test_waitpid_deadline(pid_t pid, int *status, unsigned timeout_ms)` 的签名和返回语义保持不变；EINTR 会重试，其他错误清零非 NULL 的 `*status`，并且只有 `pid > 0`、错误非 ECHILD 时才 kill/reap。原超时路径与符合条件的错误路径使用同一个私有清理 helper。

五个确定性注入覆盖正常退出前的 EINTR、超时前的 EINTR、EIO、ECHILD 和 PID 0。实际 RED 为五个旧用例通过、五个新用例失败，GREEN 为 **10/10**，focused CTest 为 **4/4**。fallback 必须经真实 `waitpid(..., WNOHANG)` 返回 0 确认存活后才发送信号，GREEN 的三个子进程用例均为 `cleanup=0`，所以 fallback 不能替代被测 helper 获得通过。ECHILD/PID 0 用例的 kill spy 仅作记录，不真实发送信号。

以下缺口保持打开：qemu-user 下 fork 后创建线程的挂起尚未解决；Windows scene 独立问题尚未解决。本地完整矩阵结果见下节；远端验收结果见下文收据。


### 本地完整验证补充（2026-11-23）

本地完整原生套件实测为 Vulkan **455/455**、OpenGL **454/454**，均 **0 失败**，且两套各有 **4 个既有平台条件 skip**；skip 不转换为执行通过。ASan+UBSan focused **4/4**、TSan focused **4/4**，仅表示四项 focused 测试在对应 sanitizer 下通过，不表示完整 sanitizer suite 已执行。

上述本地结果不关闭 qemu-user 下 fork 后创建线程的挂起或 Windows scene 独立问题；两项仍未解决。远端验收结果见下文收据。


### 远端验收收据（`3cbe982d`，2026-11-23）

以下收据属于 `3cbe982d341e42f6bc93afb618c1193a2aa3ea86`：[主 CI 45111186620](https://github.com/konyka/break/actions/runs/45111186620) 共 27 个作业，**24 success、3 conditional skipped、0 failure**；arm64 job `137483673104` 的 QEMU 选择套件 **276/276**，且 `test_fork_deadline` 实际编译并在 QEMU 中通过。[windows-d3d12 45111186576](https://github.com/konyka/break/actions/runs/45111186576) 成功。

[Proton 45112518778](https://github.com/konyka/break/actions/runs/45112518778) 成功，artifact 上游 run-id=`45111186576`，artifact ID `14789468602`；`device_contract=77`、`pipeline_contract=77`，仅表示兼容通道，不是 GPU 或原生 D3D12 通过。QUIC 未触发，不声称测试通过。

这些结果不关闭 qemu-user 下 fork 后创建线程的挂起或 Windows scene 独立问题，两者仍未解决。本收据提交还会触发新的工作流，待实际核验，不预写其结果。


## Scene 临时路径隔离后的剩余缺口（2026-11-23）

本次仅关闭 `failed_load_keeps_previous_scene` 的局部路径碰撞：Windows 旧 fixture 的 `pa`、`pb` 都为 63 字节且相同，保存 B 覆盖 A，造成第一次加载 A 失败及 **121/122**。提交 `c4c0d966` 将两者改为 512 字节，并在第一次 save 前加入路径相异断言；最终 Windows 完整 `test_scene_serial` **122/122**、Linux focused **4/4**。共享 `test_tmp`、产品代码和场景文件格式没有改动。

以下缺口保持打开：

- 共享 `test_tmp` 的截断整改尚未完成，局部 512 字节缓冲区不构成共享 helper 修复。
- qemu-user 下 fork 后创建线程的挂起尚未解决。
- 无关 Windows 平台/GPU 问题尚未解决，不能由本场景用例通过推断其状态。
- 完整 Vulkan/OpenGL 与 ASan+UBSan/TSan 矩阵、远端结果仍待执行和核验；此处不预写通过结论或运行编号。


### Scene 临时路径完整验证后的缺口（2026-11-23）

上一追加段的本地完整矩阵待验证状态已由实测更新：Vulkan **455/455**、OpenGL **454/454**，均 **0 失败**，各有 **4 个既有条件 skip**；ASan+UBSan focused **4/4**、TSan focused **4/4**。条件 skip 不计为执行通过，sanitizer 计数不表示完整 sanitizer suite。

Windows 在最终 `c4c0d966` 上取得完整 `test_scene_serial` **122/122**，以及 `test_runtime_io`、`test_runtime_reload`、`test_core_app_diagnostics` 各 **1/1**。

远端验收结果见下节。以下事项仍未解决：共享 `test_tmp` 截断整改、qemu-user 下 fork 后创建线程的挂起，以及无关 Windows 平台/GPU 问题。


### Scene 临时路径远端验收收据（`cb38913d`，2026-11-23）

以下结果属于 `cb38913d2a353193b3fd52a8b265570b80dba941`，不是本收据提交之后新触发工作流的结果。

- **主 CI**：[run 45117520898](https://github.com/konyka/break/actions/runs/45117520898) 共 27 个作业，**24 success、3 conditional skipped、0 failure**。
- **arm64**：job `137503639503` 的 QEMU 选择套件 **276/276**。scene 修复不在该选择中，本结果不覆盖 scene 修复。
- **Windows D3D12**：[run 45117520942](https://github.com/konyka/break/actions/runs/45117520942) 成功。
- **Proton**：[run 45119309958](https://github.com/konyka/break/actions/runs/45119309958) 成功；artifact 上游 run-id=`45117520942`，artifact ID `14792364601`。`device_contract=77`、`pipeline_contract=77`，仅表示兼容通道，不是 GPU 或原生 D3D12 通过。
- **QUIC**：未触发，不声称测试通过。

共享 `test_tmp` 截断整改、qemu-user 下 fork 后创建线程的挂起，以及无关 Windows 平台/GPU 问题仍未解决。

本收据提交还会触发新的工作流，待实际核验，不预写其结果或 run-id。


## fork 持续 EINTR 期限修复后的边界（2026-11-23）

上一波 EINTR 重试在持续中断时绕过超时计数。本轮改用 `CLOCK_MONOTONIC` 绝对截止时间，EINTR 和子进程仍运行都经过同一个期限检查；签名、返回语义、非 EINTR 错误所有权和 ECHILD/PID 0 防护不变。新增持续 200 ms EINTR、50 ms 期限用例，旧实现 **10/11**，修复后 **11/11**，且 fallback 均为 `cleanup=0`。两套 macOS 后端 focused 均 **4/4**，直接 ASan+UBSan **11/11**、无诊断；本机没有 LeakSanitizer 或本轮 TSan 通过结论。

仍保留以下边界：本修改只涉及 POSIX 测试 helper，不解决 qemu-user 下 fork 后创建线程的独立挂起，也不改变产品运行时；Windows/Linux 与远端矩阵须以各自实际结果为准。修复后最终本地完整矩阵：Metal 435/435、MoltenVK 438/438，各 5 项既有条件 skip（不计为执行通过）；未运行 TSan/LSan。

## 共享 test_tmp 截断缺口关闭与剩余边界（2026-11-23）

上文历史段落中的“共享 `test_tmp` 截断整改尚未完成”由本次追加所记录的整改关闭，历史时点保持不改。正常 `snprintf` 能完整写入时，路径字节保持原样；只有该最终格式化确认截断，才在原临时根下使用掩码后的 32 位 FNV-1a 哈希叶名。POSIX 根保持 `/tmp`，Windows 根保持规范化后的原 TEMP，不以替换根目录规避长度问题。

两个截断层都已加防护。Windows 的 `test_tmp` 和 `test_tmp_root` 在规范化后直接检查源字符串是否完整，溢出即输出 `TEST PATH TRUNCATED` 并 `abort()`。常规路径截断后的名称若含 `/` 或 `\` 会失败，避免哈希吞掉父目录；`cap < 32`、常规或回退 `snprintf` 的负结果、回退后仍然溢出，也都明确失败。Windows 动态容量使用 `R + 17 + P` 并 clamp 到 32，其中 `R` 为根长度、`P` 为 PID 位数；17 字节已包含分隔符、固定叶名前缀、八位哈希和 NUL，实际路径长度严格小于容量。

验证包含真实行为而非仅字符串形状：async 用例在文件 I/O 前核对叶名，写入已知字节后挂载临时根，经真实 VFS/async loader 请求该精确叶名并检查一次回调及其字节。两个 Windows 溢出探针分别覆盖 root/tmp 规范化入口，要求非零进程结果和截断标记，并有 30 秒进程超时；旧实现返回 0 时均为 RED，无标记崩溃不能冒充通过。

已取得的结果为 Linux fork **14/14**、async **19/19**、focused CTest **6/6** 和 mipmap/editor **2/2**；Windows scene **123/123**、async **19/19**、root/tmp 溢出探针 **2/2**，以及 mipmap、editor、runtime I/O/reload、diagnostics **5/5**。这些 focused 收据不扩展为完整矩阵或全平台结论。

以下缺口保持打开：

- 完整 Vulkan/OpenGL、ASan+UBSan、TSan 矩阵仍待实际执行，条件跳过必须在结果中保持可见。
- 远端工作流结果仍待核验，不预写通过结论或运行编号。
- qemu-user 下 fork 后创建线程的挂起尚未解决。
- 无关 Windows 平台/GPU 问题尚未解决，不能由上述临时路径测试推断其状态。


### 共享 test_tmp 完整验证后的剩余缺口（2026-11-23）

上一追加段的本地验证待执行状态由实测结果更新：Vulkan **455/455**、OpenGL **454/454**，均 **0 失败**，各有 **4 个既有条件 skip**；skip 不计为执行通过。ASan+UBSan focused **8/8**、TSan focused **8/8**，两项计数仅覆盖本次 focused 范围，不表示完整 sanitizer suite 已执行。

Windows scene **123/123**、async **19/19**，两个溢出探针通过；mipmap、editor、runtime_io、runtime_reload、core_app_diagnostics 均通过。共享截断场景仅说明 norm 溢出明确失败，不扩大其验证结论。

以下事项保持打开：qemu-user 下 fork 后创建线程的挂起仍未解决；无关 Windows 平台/GPU 问题仍未解决。远端结果待推送后核验，不预写 run-id 或成功结论。


#### 共享 test_tmp 紧凑路径远端收据（2026-11-23）

- 变基到 `234c3bbe` 后，最终提交 `a45ebe8e`（含 `a96c9e88` `test(temp): add compact paths for long temporary names`）已直接推送 `master`。变基后本地默认 Vulkan 全量 **462/462**、0 失败、4 个既有条件 skip；`test_fork_deadline` 合入上游 EINTR 用例后 **15/15**。变基后未重跑 OpenGL 与 sanitizer 树，此前结果来自变基前代码。
- CI run `45135178329`：completed/success，27 个 job 中 24 个 success，3 个按条件 skip（`lane-gpu-runtime-windows-d3d12`、Steam Deck 实机基准、Proton 参考 lane），skip 不计为执行通过。
- arm64：`Linux arm64 cross-build + QEMU tests (GCC)` 日志确认选择套件 **276/276** 通过，其中包含 `test_async_loader` 与 `test_fork_deadline`。
- windows-d3d12 run `45135178298`：completed/success。
- QUIC Weak Network run `45135178436`：completed/success（4 个独立场景）。
- Proton run `45137309048`：success，artifact 上游 run-id=`45135178298`（即本提交的 windows-d3d12），`device_contract=77`、`pipeline_contract=77`，仅表示兼容通道，不是 GPU 或原生 D3D12 通过。同 SHA 另一 Proton run `45135718032` 的上游为更早的 `45134413135`，不作为本提交证据。
- qemu-user 下 fork 后创建线程的挂起和无关 Windows 平台/GPU 问题仍未解决。本收据提交自身触发的工作流结果不在此预写。

## 第 10 节（音频）补充（2026-11-23）：延迟线与对齐器复位

`audio_delay_line_reset` 与 `audio_voice_aligner_reset` 已交付，设备重开或会话切换后无需销毁重建，复位后的行为与新建对象逐位一致。语音对齐器剩余缺口：sinc/交叉淡化配置、多声道，以及设备/VoiceProcessor/core_app/网络接线与真实声学验证。

## 第 10 节（音频）补充（2026-11-23）：对齐器 sinc 与交叉淡化配置

语音对齐器现在可选 sinc 延迟（自动扣除 8 帧固定延迟，输出总延迟仍等于测得延迟）和交叉淡化，淡化期间到达的更新被跳过并在下一周期重试。剩余缺口：多声道，以及设备/VoiceProcessor/core_app/网络接线与真实声学验证；core_app 语音泵仍使用默认线性、立即切换模式。

#### 延迟线复位与对齐器 sinc/淡化配置远端收据（2026-11-23）

- `e38b633a`（`feat(audio): reset delay lines and voice aligners`）：CI run `45142486616` completed/success，27 个 job 中 24 个 success、3 个按条件 skip（Windows D3D12 GPU lane、Steam Deck 实机基准、Proton 参考 lane），skip 不计为执行通过；arm64 QEMU 选择套件 **276/276**，含 `test_audio_delay_estimator` 与 `test_audio_voice_aligner`。windows-d3d12 run `45142486473` success；Proton run `45144037463` success，artifact 上游 run-id=`45142486473`，`device_contract=77`、`pipeline_contract=77`，仅表示兼容通道。
- `0e31707c`（`feat(audio): configure sinc and crossfade on voice aligners`）：CI run `45146038454` completed/success，24 success、3 个同样的条件 skip；arm64 **276/276**，含 `test_audio_voice_aligner`。windows-d3d12 run `45146038451` success；Proton run `45147666121` success，上游 run-id=`45146038451`，两项 contract 退出码均为 77，仅表示兼容通道。
- 同一提交更正 `docs/design/audio_extended.md` 两处过时的“自动更新调度”未做项：固定周期调度已由 `AudioVoiceAligner` 提供。本收据提交自身触发的工作流结果不在此预写。

## 第 10 节（音频）补充（2026-11-23）：core_app 语音泵可选对齐器模式

`CoreAppVoiceConfig` 可选 sinc 与交叉淡化，对齐器“core_app 接线”缺口中的模式配置部分关闭。剩余：CLI 开关、多声道、真实声学验证。

## 第 10 节（音频）补充（2026-11-23）：语音对齐器模式命令行开关

core_app 新增 `--voice-aligner-sinc` 与 `--voice-aligner-crossfade`，对齐器模式可从命令行开启并写入 trace。剩余：多声道与真实声学验证。

## 第 10 节（音频）补充（2026-11-23）：语音处理链可配置 bypass

`AudioVoiceProcessor` 可在创建时关闭 AEC/残余、频谱降噪、噪声门、AGC 中任意阶段，用于对照与排查。剩余：多声道、运行中切换（受频谱延迟约束未提供）、真实声学验证；core_app 语音泵尚未暴露该选项（2026-11-23 更新：已由 `--voice-bypass` 暴露，见下文）。

## 第 10 节（音频）补充（2026-11-23）：语音处理链 bypass 命令行开关

core_app 新增 `--voice-bypass`，可从命令行关闭语音处理链的任意阶段并写入 trace。语音处理链剩余：多声道与真实声学验证。

## 第 17 节（大世界/流式）补充（2026-11-23）：分片重组超时与驱逐原语

复制分片重组器可按调用者时钟驱逐空闲的未完成 stream。剩余：周期调度器、session/网络接线、多 delta 并发重组。

#### 语音 bypass 开关、macOS 超时与分片驱逐远端收据（2026-11-23）

- `c16476a1`（`feat(core_app): expose voice processor bypass on the command line`）：CI run `45166223978` completed/success，27 个 job 中 24 个 success、3 个按条件 skip（Windows D3D12 GPU lane、Steam Deck 实机基准、Proton 参考 lane），skip 不计为执行通过；windows-d3d12 run `45166223756` success；Proton run `45168644953` success，artifact 上游 run-id=`45166223756`。
- `299a3337`（`test(core_app): give the nested CTest config contract room on macOS`）：CI run `45167286694` 24 success、3 个同样的条件 skip；`macOS native Metal (Clang)` 中 `test_core_app_ctest_config_contract` 以 **552.63 s** 通过，仍在旧 600 s 上限附近，说明放宽上限是必要的。windows-d3d12 run `45167286084`、QUIC Weak Network run `45167286090` success；Proton run `45169821245` success，上游 run-id=`45167286084`。
- `64d1c961`（`feat(replication): expire idle fragment reassembly`）：CI run `45171258607` 24 success、3 个同样的条件 skip；windows-d3d12 run `45171259132` success；Proton run `45173437232` success，上游 run-id=`45171259132`。
- Proton 两项 contract 退出码均为 77，仅表示兼容通道，不是 GPU 或原生 D3D12 通过。
- 同一提交更正 `docs/design/cell_handoff.md` 分区一节过时的“按负载拆分或合并 cell 尚未实现”：cell 网格不随负载拆分合并，按负载把 cell 分配给服务器已由「按负载分配」提供。本收据提交自身触发的工作流结果不在此预写。

## 第 10 节（音频）补充（2026-11-23）：频谱降噪多声道

`AudioNoiseSuppressorBank` 提供 1..8 声道交织 PCM 的每声道独立降噪。剩余：跨声道共享噪声估计、学习型降噪与真实听感验证。


## 第 17 节（大世界/流式）补充（2026-11-23）：多 delta 并发重组池缺口关闭

上一追加段所列“多 delta 并发重组”由 `BreakReplicationReassemblyPool` 关闭；历史段落保留不改。池提供固定槽位按 `delta_id` 路由、共享负载预算、失败原子拒绝、完成/过期高水位、逐流 expire 和保留配置的 reset。旧单流语义不变，池 API 不读墙钟、不加锁，仍属所有者线程的传输无关原语。

剩余缺口仅为本项明确边界：**周期性调用 expire 的调度器、session/网络接线、真实网络与生产服务验收仍未完成**；FNV-1a 仍不是认证。focused 22/22、八项定向变异全部判红；Vulkan 458/462、OpenGL 449/453 实际通过且各 4 条件 skip、0 失败；ASan+UBSan（含 leak 检测）和 TSan focused 均 22/22、无诊断。上述结果不构成 session、真实网络、生产服务或完整 sanitizer suite 的验收。


## 第 17 节（大世界/流式）补充（2026-11-24）：重组池周期调度缺口关闭

上一追加段中的“周期性调用 expire 的调度器”由池内 set/disable/tick API 关闭，历史段落保持不改。默认禁用；set 替换 `interval/max_idle` 并清纪元，第一次 tick 立即检查，后续按 `now-last_tick>=interval` 单次维护，回退不改纪元，长间隔不 catch-up。零 interval 每次到期，零 max_idle 到期时驱逐全部计时流；手动 expire 不推进纪元。`push_at` 在校验与准入前先维护，disable 保留流，reset 保留策略但清纪元。实现不新增分配、墙钟、锁、线程或网络调用。

严格 TDD 证据为缺失三个 API 的编译 RED 到 focused **28/28**（基线 **24/24**）。八项可构建变异均判红：首次不立即 **27/1**、严格大于边界 **24/4**、准入后维护 **27/1**、无符号回退 **27/1**、disable 仍执行 **27/1**、reset 丢策略 **26/2**、reset 留旧纪元 **27/1**、catch-up **27/1**（通过/失败）；恢复后 **28/28**。

完整 Vulkan **458/462**、OpenGL **449/453** 实际通过，各 **4 条件 skip、0 失败**；跳过 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`。ASan+UBSan（显式 leak 检测）与 TSan focused 均 **28/28**、无诊断，不构成完整 sanitizer suite。

剩余边界是调用与集成责任：应用必须在 owner tick/frame 显式 `pool_tick`，或由 `push_at` 触发；无后台线程。session/网络接线、真实网络和生产服务验收仍未完成，FNV-1a 仍不是认证。


## 第 17 节（大世界/流式）补充（2026-11-24）：仅关闭分片 wire 表达缺口

复制分片现在具有独立 BRFG/v1 canonical codec：40 字节显式小端头、最多 65496 字节非空数据、精确长度与字段准入、失败输出清零，以及不分配的 borrowed decode。它消除的是“内存中的指针/size_t fragment 没有稳定跨端表达”这一局部缺口，不改变旧 fragmenter、重组池或调度器语义。

以下缺口明确保留：

- 尚未注册复制分片消息 ID（预留 `0x4009` 仍属后续独立工作），未接 Session、reactor、online aspect 或 Runtime Core 消息路径。
- aspect 发送侧仍须把 fragment_size 收窄到 65496，并另设完成队列、每连接与全 manager 预算；1048576 只是 codec 绝对 count 上限，不是生产配置。
- decode 的输入生命周期由调用者管理，FNV-1a 由重组池验证且不提供认证。可靠性、拥塞控制、安全传输、World delta 协议与生产服务均未因此交付。
- 本机证据只覆盖 focused normal/ASan+UBSan/TSan 与另行记录的完整 CTest，不代表 Windows、Proton、远端 CI 或真实网络验收。


## 第 17 节（大世界/流式）补充（2026-11-24）：wire 最终证据与未关闭边界

最终验证 SHA 为 `2f1c28d08ab9444f119fdf24bdc5d1c4fac16a26`。控制器实测 Vulkan **100%（463/463）**：459 执行通过、4 条件 skip、0 失败；OpenGL **100%（454/454）**：450 执行通过、4 条件 skip、0 失败。skip 仍是 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计为执行通过。

fix 后 normal、ASan+UBSan/LSan、TSan focused 均为 wire **9/9**、旧 fragment/scheduler **28/28**，首轮与 fix 合计 **14 项定向变异均判红并恢复**。此前 **7/7** 和八项变异属于 fix 前历史记录，最终计数以 **9/9、14 项**为准。

未关闭的边界保持不变：完整 sanitizer suite 未验收，Session/reactor/aspect 和真实网络未接线或验收，Windows/Proton/远端 CI 未由本补充验收；不预写推送或 CI 结果。

## 降噪多声道与复制分片重组池远端收据（2026-11-24）

- `3638b5f4c296b06a0f9da72c4a868d56904ea22a`：CI run `45175673038`、windows-d3d12 run `45175672986`、Proton run `45177986640` 均 completed/success；CI 为 24 success、3 条件 skip，Proton 上游 run-id=`45175672986`，两个 contract 均为 77。
- `6a00e90f8b2dc4385c989dee5fe9ba9b5658561f`：CI run `45303490912`、windows-d3d12 run `45303490847`、Proton run `45304823104` 均 completed/success；CI 为 24 success、3 条件 skip，Proton 上游 run-id=`45303490847`，两个 contract 均为 77。arm64、Windows、macOS 和 Linux sanitizer/RHI 矩阵 job 均成功。
- skip 与 Proton 77 均不升级为原生 GPU 验收。`6a00e90f` 的本地最终树 Vulkan/OpenGL 各 0 失败（462/453 项注册，各 4 条件 skip），focused normal/ASan+UBSan/LSan/TSan 均 24/24。


### 重组池周期调度器验证记录（2026-11-24）

`2a827dbb63c44e0872f632b7f48ece7bf8163cab` 的本地最终树 Vulkan/OpenGL 各 0 失败（462/453 项注册，各 4 条件 skip），focused normal/ASan+UBSan/LSan/TSan 均 28/28，11 项定向变异均判红。CI run `45308826810` 首轮有一个 job 在构建前因 runner 只取得 Microsoft apt 源、无法定位 Ubuntu 包而失败；这不是代码测试失败。该 run 最终结论为 failure；令牌无权重跑。后续 `d79ef1cd` 的 CI run `45316281060` 含本代码且为 success（24 success、3 条件 skip），作为后续集成证据。完整 sanitizer suite、session/真实网络与生产服务验收仍未完成。

#### wire codec 远端收据（2026-11-24）

`d79ef1cd` 的 CI `45316281060`、windows-d3d12 `45316281126`、QUIC `45316280930` 均 success。Proton `45317802330` 在安装 Wine 时 20 分钟超时，未进入构建，不计为通过；Proton 仅为兼容参考通道。


## 第 17 节（大世界/流式）补充（2026-11-24）：仅关闭库级 session fragment bridge 缺口

`0x4009` 已作为 BRFG/v1 分片消息注册（64 KiB、`AUTHENTICATED + IDEMPOTENT`），默认 registry 在 crypto 开启/关闭时为 **30/29** 项。`BreakReplicationSessionBridge` 的 create/destroy、open/close、send、tick、handler、poll/release 与 stats 已交付，真实 Session/reactor/socket 路径不再属于“未接线”。

每连接 pool 和 expected base 在 open 时建立；每连接 pending 乘积受总预算约束。完成 queue 有独立条数、单包和总字节上限，FIFO 中的 owned payload 只在 `poll_completed` 时按 ownership-at-poll 移交，release 由调用者显式执行；close 清理池与未取项，同 key 重开不继承 high-water。stats 提供连接/pending/completion 快照和 rejected/duplicate/completed/dropped/expired 计数。handler 不修改 World/aspect，也没有新增线程或锁。

真实 loopback 覆盖 AUTH、两个 delta 的乱序与相同 BRFG bytes 重复、expected base 拒绝、FIFO/connection/delta/payload、poll 前 consumer=0，以及同 connection key 真实重连后的 high-water 重置。normal focused 为 bridge **19/19**、Session **43/43**、wire **9/9**、fragment **28/28**；完整 Vulkan **464 通过 + 4 条件 skip/468，0 失败**，OpenGL **455 通过 + 4 条件 skip/459，0 失败**。ASan+UBSan（显式 leak 检测）与 TSan focused 均 **4/4**，直接 case 计数与 normal 相同，无诊断；条件 skip 不计执行通过。

以下缺口仍然开放：**生产 core_app/editor 接线、aspect drain、World delta、可靠恢复和完整资产链**。此外，完整 sanitizer suite、远端和其他平台验收不在本项证据内，不能以库级 loopback 代替这些工作。

#### session bridge 远端收据（2026-11-24）

`3b775bd2` 的 CI `45332414619`、windows-d3d12 `45332414595`、QUIC `45332414708` 均 success。Proton `45333934438` 在安装 Wine 时 20 分钟超时，未进入构建，不计为通过；Proton 仅为兼容参考通道。生产 core_app/editor 接线、World delta 与可靠恢复仍未实现，aspect drain 由后续子项目接入。


## 第 17 节（大世界/流式）补充（2026-11-24）：仅关闭 aspect session drain 缺口

`BreakAspectSession` 已把认证 Session 的 completion queue 接到 aspect store：expected base 由 `break_aspect_schema_hash(store)` 固定，handler 只入队，owner-thread `break_aspect_session_drain` 才 apply 并 release。拒绝计入 rejected 后继续，applied/rejected/drained 与 bridge stats 可直接观测。发送片长上限为 **65496**；`break_net`/`break_net_test` PUBLIC 传递 `break_online`，link-only **1/1** 防止漏依赖。上一节的“aspect drain 未完成”仅由这一库级切片关闭，历史段落保留不改。

真实 raw socket/AUTH/AOI-sync 证据覆盖 drain 前无 active aspect 或字段、首次 drain 后 42/-17、schema mismatch 拒绝且原值不变，以及同 key 重开后 delta 1 在旧 40/41 后完成并得到 84/-34。发送回调、BRA1 分片和 completion 各 3，consumer 0→3，applied/rejected/drained=2/1/3。0x4009 registry 负对照 **11/12**，恢复 **12/12**。normal、ASan+UBSan（显式 leak 检测）和 TSan 六项目标均 **6/6、112/112**。完整 Vulkan 注册 **463** 项，**459 执行通过、4 条件 skip、0 失败**；OpenGL 注册 **461** 项，**457 执行通过、4 条件 skip、0 失败**。四项为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行通过。

以下缺口明确保留，不因 loopback 通过而关闭：

- **生产 core_app/editor 接线**尚未实现；owner 仍需显式调用 drain。
- **World delta** 协议与本切片无关，未定义或接入。
- **可靠恢复**（丢包重试、断线恢复、持久高水位）未实现。
- **完整资产链**及依赖解析未实现。
- 完整 sanitizer suite、远端和其他平台验收不在本项证据内；条件 skip 不计执行通过。

#### aspect session drain 远端收据（2026-11-24）

`c97c20c2` 的 CI `45340766116`、windows-d3d12 `45340765950`、QUIC `45340766073`、Proton `45342271652` 均 success，Proton device/pipeline contract 均为 77，上游 run-id `45340765950`。drain 只负责把完成包交给 aspect store，生产 core_app 接入、World delta 与可靠恢复仍未实现。


## 第 17 节（大世界/流式）补充（2026-11-24）：仅关闭 core_app 诊断 aspect 接线缺口

生产 `core_app` 现在可用默认关闭的 `--aspect-replication` 启用两个固定 POD 对象的 AOI 发送与 Session 接收。authoritative/inbound store 使用相同 schema 和固定 handle 1/2，owner-thread drain 才 apply；inbound 只用于诊断，不写 simulation/World。`network_aspect_stats` 提供 opened/closed、applied/rejected/drained、sent_fragments、queue_depth、dropped、duplicates、pending_bytes，默认关闭无该行。

真实 loopback **1/1** 覆盖两个 handle 的值、本地 BRFG 重组、反序 3 个有效片、1 个重复片、3 个 schema-mismatch 片，以及服务端 1/1/2 的 applied/rejected/drained、至少 2 个发送片和零 queue/drop。0x4009 负对照 **0/1** 后恢复 **1/1**；network **12/12**、lifecycle **12/12**、ASan+UBSan **9/9**、TSan 直接目标 **7/7** 与 TSan 客户端 loopback **1/1**。两个 core_app TSan 场景保留既有 Lua longjmp 环境失败。

以下缺口明确保留，不因生产 loopback 通过而关闭：

- **World delta** 协议未定义或接入。
- **inbound 到 simulation** 未实现，diagnostic store 不会反向修改权威状态。
- **level rebaseline** 与跨 level 代际策略未实现。
- **可靠恢复**（丢包重试、断线恢复、持久高水位）未实现。
- editor 接线、完整资产链、远端和其他平台验收不在本项；core_app TSan 的 Lua 环境限制也未在本项修复。

#### core_app aspect 复制远端收据（2026-11-24）

`146b9dcb` 的 CI `45353129203`、windows-d3d12 `45353129052`、QUIC `45353129051`、Proton `45355543355` 均 success，Proton device/pipeline contract 均为 77，上游 run-id `45353129052`。inbound 仍为诊断专用，World delta wire、inbound 到 simulation 与可靠恢复未实现。


## 第 17 节（大世界/流式）补充（2026-11-24）：仅关闭 World delta 线表达与重建缺口

BRWD/v1 现在为 ECS World full snapshot 和 delta 提供传输无关的 canonical 表达：60 字节显式 little-endian 消息头、17 字节记录头、generation-aware u64 entity handle、schema/level/base/target/tick 和精确 payload。整包限制 **67,108,864** 字节、**1,048,576** 条记录；严格枚举/字段形状/count/size/tick/终止校验，失败输出清零，成功消息可重复逐字节重编码。

目标重建不直接信任 wire id。full 在空 staging World 上通过临时占位支持稀疏 entity index，随后销毁占位；delta 验证 caller World/base/schema/level/tick 后只修改 deep clone。两边均通过 `break_world_snapshot_build` 重算 target，并要求 `break_world_snapshot_id` 与线传 target id 相等，失败不改变 caller World。`test_world_delta_wire` **21/21**，deterministic fuzz **2000** 次（534 accepted、1324 rejected、142 over_limit），libFuzzer **20000 runs**。

以下能力明确仍然缺失：

- BRWD 的 message ID、Session/bridge 注册、fragment/transport 映射、owner-thread drain 和 core_app/editor 生产接线。
- ACK/NACK、重试、断线恢复、base snapshot 获取/再基线、权威 simulation 应用及安全准入策略。
- 完整资产链、跨 World 持久身份、预测回滚和生产服务验收。

本补充只关闭独立 codec 与 staging 重建缺口，不把既有 BRFG Session bridge 或 AOI drain 宣称为 BRWD 集成。

最终完整 CTest：Vulkan **471 注册、467 执行通过、4 条件 skip、0 失败**；OpenGL **462 注册、458 执行通过、4 条件 skip、0 失败**。五项 focused ASan+UBSan（`detect_leaks=1`）与 TSan 均为 **5/5 CTest、146/146 直接测试**，无诊断；条件 skip 不计执行通过，也不关闭上述集成缺口。

#### World delta wire 远端收据（2026-11-24）

`fc26e099` 的 CI `45382035753`、windows-d3d12 `45382035415`、Proton `45384575836` 均 success，contract 77。此前 `546fc25e` 的 CI 失败是 fuzz 目标未构建的环境配置问题，已由该提交修复。session/ACK/生产启用仍未实现。


## 第 17 节（大世界/流式）补充（2026-11-24）：World session 恢复缺口关闭

BRWD 不再只是独立 codec：0x400A 已把 full/delta 接入认证 Session，0x400B 已提供 ACK 与 NEED_FULL 控制。接收方只在 owner drain 重建、校验 target hash 并 staging apply，NEED_FULL 携带 last-good id/tick 且按连接每 N tick 限流。发送方保存有界未确认历史，精确 ACK 裁剪；未知 baseline、NEED_FULL 或 entry/byte/packet 超限回退为 fresh-delta-id full。OVERLOAD 不重新生成 World 内容，只续发原 attempt 的未发片段；重连清空双方状态。

真实 raw socket/AUTH 验收覆盖乱序重复、drain 后 snapshot id、base mismatch 后 NEED_FULL/full 恢复，以及移除 0x400A 注册时 invalid/零 completion、恢复后成功。直接测试 **189/189**，新增 recovery **6/6**、loopback **2/2**；normal focused **11/11**，ASan+UBSan（detect_leaks=1）与 TSan focused 均 **9/9**。完整 Vulkan **463/467 执行通过、4 条件 skip、0 失败**；OpenGL **461/465 执行通过、4 条件 skip、0 失败**，条件 skip 不计通过。

以下缺口明确保留：

- **core_app 启用**尚未实现，库级 loopback 不等于生产应用接线。
- **生产 level rebaseline 策略**尚未实现；当前 level 是 session 配置的一部分，不自动选择或迁移。
- **跨连接共享 World**尚未实现；每个 drain 显式接收 owner World，没有共享 publication、锁或 epoch reclamation。
- 权威 simulation 合并、跨 World 持久身份、预测回滚和完整资产链不在本项；只提供 at-least-once/final-consistency，未承诺 exactly-once。
- 完整 sanitizer suite、远端和其他平台验收不在本记录内，条件 skip 不转为执行通过。


#### World session 最终验证与远端收据（2026-11-24）

`7fe52ca3` 的独立复审已 approve。最终本地直接测试 **193/193**，world session **13/13**、recovery **8/8**、loopback **2/2**；ASan+UBSan（显式 leak 检测）与 TSan focused 均 **9/9**。完整 Vulkan **463/467 执行通过、4 条件 skip、0 失败**，OpenGL **461/465 执行通过、4 条件 skip、0 失败**。

远端 CI `45391323592`、windows-d3d12 `45391323870`、QUIC `45391323798`、Proton `45393974894` 均 success；CI 为 24 success、3 条件 skip、0 failure。Proton 上游 run-id=`45391323870`，device/pipeline contract 均为 77，只表示兼容通道。

本节只关闭库级 World session 与恢复切片。core_app 启用、生产 level rebaseline、跨连接共享 World、Runtime Core 映射、权威 simulation 合并和完整资产链仍未完成；条件 skip 与 Proton 77 不升级为原生 GPU 验收。本收据提交自身触发的工作流结果不在此预写。


## 第 17 节（大世界/流式）补充（2026-11-24）：仅关闭 core_app 诊断 World loopback 验收缺口

可选 `--world-replication` 现在有生产进程级真实 TLS/AUTH 验收：服务端 full/delta 在客户端 drain 后重建出相同 target snapshot id，反序和重复分片有实际计数；客户端 full、base mismatch delta、恢复 full 得到服务端 ACK、NEED_FULL、ACK。诊断 apply 不修改权威 simulation，非 network trace 与离线一致，默认关闭无 `network_world_stats`。0x400A 注册负对照失败、恢复后通过，证明用例依赖真实 handler。

以下缺口明确保留，不因该 loopback 通过而关闭：

- **生产 level rebaseline** 尚未实现；首 tick 锁定的 level generation 不是后续关卡切换策略。
- **跨连接共享 live World** 尚未实现；每连接 diagnostic World 只用于隔离验收。
- **Runtime Core 映射** 尚未实现；CoreAppThread drain 不是 Runtime Core 消息集成。
- **权威 simulation 合并** 尚未实现；inbound 永不反向修改生产 World。
- **完整资产链**、跨 World 持久身份、预测回滚与生产部署仍未完成；语义仅为 at-least-once/final-consistency。

TSan 的 core_app target/离线 record 仍有既有 Lua longjmp 环境失败；正常服务端 + TSan 客户端不能替代 TSan 服务端验收。完整 sanitizer suite、远端和其他平台结论不在本补充内。


### 最终 HEAD 验证补充（2026-11-24）

代码与测试提交 `13d74092e52b084e8036c9d0324abd99079f584c` 的完整 CTest 实际结果：OpenGL 注册 **477**，**473 执行通过、4 条件 skip、0 失败**（310.06 s）；Vulkan 注册 **479**，**475 执行通过、4 条件 skip、0 失败**（297.11 s）。两项 skip 均为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计执行通过。World loopback、clean-room 与两个 core_app archive 契约在两套后端均实际通过。后续仅追加验证文档，最终文档 HEAD 的 naming 门禁为 **2/2**；不重跑已完整通过的套件，不预写远端结果。


### core_app World replication 推送与远端收据（2026-11-24）

`35e8d55c` 已完成任务与整分支独立评审并推送。最终 HEAD 的 OpenGL 全量为 **473/477 执行通过、4 条件 skip、0 失败**，Vulkan 为 **475/479 执行通过、4 条件 skip、0 失败**；ASan+UBSan focused **14/14**，TSan 相关库 **12/12** 与混合 loopback **1/1**。诊断 OOM 更新原子性和发送片数精确断言仍是 deferred Minor，不改变本项边界。

windows-d3d12 `45414002947`、QUIC `45414003043`、Proton `45417162209` 均 success，Proton 上游 run-id=`45414002947`，两个 contract 均为 77。CI `45414003035` 为 **failure**：22 success、3 条件 skip、2 cancelled、0 failed；两个 macOS job 在步骤开始前取消，未产生代码或测试失败。令牌无权重跑，故不宣称首轮 CI 全绿。

生产 level rebaseline、跨连接共享 live World、Runtime Core 映射、权威 simulation 合并和完整资产链仍未完成；条件 skip、Proton 77 与混合 TSan 不升级为原生 GPU 或完整 sanitizer 验收。本收据提交自身触发的工作流结果不在此预写。


#### core_app World replication 后续集成复验（2026-11-24）

`f5c0f44c` 的 CI `45418377037` 最终 success（24 success、3 条件 skip、0 cancelled、0 failed），首轮两个 macOS 取消未复现；windows-d3d12 `45418377300` 与 Proton `45420887374` 均 success，Proton 上游 run-id=`45418377300`，两个 contract 均为 77。该结果闭合首轮基础设施取消，不改变生产 level rebaseline、共享 live World、Runtime Core 映射、权威 simulation 合并与完整资产链缺口；本追加提交自身的工作流结果不在此预写。


## 第 17 节（大世界/流式）补充（2026-11-24）：仅关闭库级显式 World session 换代缺口

pool/bridge 现在能在不重新分配固定存储的情况下复位 World stream epoch；World session 的新 level 必须非零且严格递增，每连接独立清旧 baseline/history/attempt 并经过新 full、当前 ACK 后才恢复 delta。连接 key、容量、expiry 和单调统计保留，旧 completion/high-water 不进入新代。full 成功 drain 前 caller World 不变，full 仍在 staging 重建并校验 target 后原子提交。

初始代发送保持 32 字节 BRWC/v1、outer/payload v1；v1 接收仅限 current==initial。v2 接收要求 outer/payload v2、40 字节且 offset 32 的 level==current，包括初始 current=0 时的 level=0。换代后 v1 拒绝；v2 的旧、零或未来 level 均按 current 等值校验，错误版本、长度或不匹配 level 均在状态变更前拒绝，防止 delta id/target/tick 跨代相同时的旧 ACK 碰撞。BRWD/v1 不变。真实同一 TCP/AUTH 用例覆盖 level 7→8、旧 epoch 反序重复片、旧 v1/v2 ACK/NEED_FULL、新代 NEED_FULL/full/target/ACK/delta，并证明连接身份连续且没有直接 completion 注入；移除 v2 level 校验的临时负对照真实失败，恢复后通过。

以下能力明确仍未交付，不能把显式库级 rebaseline 扩大解释为生产大世界流式系统：

- **自动换级与资产链**：没有自动 level 选择、资产选择/加载、schema online migration 或完整资产依赖链。
- **混合 level**：同一 session 只有一个 active generation，没有多代并行或跨代 delta。
- **共享 live World**：没有跨连接共享可变 World、publication 或 epoch reclamation；drain World 仍由 owner 显式提供。
- **Runtime Core 与权威合并**：没有 Runtime Core 消息映射、权威 simulation 合并、预测回滚或 authority handoff。
- **生产与远端范围**：core_app 自动换代和完整资产链仍开放；条件 skip/既有 Proton 77 不升级为原生 GPU 通过。既有集成复验段保持唯一、不复制，本补充不预写新的推送或远端结果。


### World session rebaseline 最终验证与远端收据（2026-11-25）

`e7c9b059` 已完成任务与整分支独立评审并推送。最终 HEAD 的 OpenGL 全量为 **473/477 执行通过、4 条件 skip、0 失败**，Vulkan 为 **475/479 执行通过、4 条件 skip、0 失败**。focused normal 库级 **11/11**、直接 **245/245**，ASan+UBSan 与 TSan 库级均 **11/11**；core_app normal/ASan 各 **25/25**，混合 TSan 不覆盖服务端的限制不变。

远端 CI `45449211965`、windows-d3d12 `45449211975`、Proton `45451294974` 均 success；CI 为 24 success、3 条件 skip、0 cancelled、0 failed。Proton 上游 run-id=`45449211975`，device/pipeline contract 均为 77，仅表示兼容通道；QUIC 未触发，不补写结论。

本节只关闭库级显式 level rebaseline，不关闭自动换级、资产链、混合 level、共享 live World、Runtime Core 映射或权威 simulation 合并。条件 skip、Proton 77 与混合 TSan 不升级为原生 GPU 或完整 sanitizer 验收；本收据提交自身的工作流结果不在此预写。


## 第 17 节（大世界/流式）补充（2026-11-25）：仅关闭 immutable publication 与共享 target fan-out 缺口

只读 publication 现在允许 owner 在结构屏障后构建一次 snapshot，并由多个连接复用同一 immutable target。短锁仅保护 acquire/replace/close 的准入、retain 和 current/元数据替换；build、diff、AOI、编码、发送、drain 和回调均在锁外。publish/close 为 single-owner，destroy 前必须 close 并停止并发 publication 调用。lease 通过 refcount 独立拥有 snapshot，replace/close/destroy 后仍可读并延迟 release；schema/tick/level/closed/epoch 准入失败保持 current 原子不变，同代 tick 递增，更高代可重置 tick。

World session 对每连接 retain borrowed target，full/delta、confirmed/history、ACK/NEED_FULL、OVERLOAD 与 rebaseline 仍独立。delta base 是该连接 newest-unacknowledged target 或 confirmed，不是 publisher current。真实双 socket/AUTH 证据覆盖交错收片、A 背压与 NEED_FULL 隔离、B 未 ACK S2 时 S3 以 S2 为 base、drain 前 World 不变，以及 level 7→8 后旧 lease 可读但不可发布、新代双 full；移除 level 校验的反向控制会失败，恢复后通过。

以下能力明确仍然缺失，不能因上述切片而关闭：

- **共享 live World**：跨连接共享的是 immutable snapshot，不是 live `World *`；没有多写入者共享、通用 hazard/epoch 回收或 inbound 合并到同一 World。
- **权威与 Runtime 集成**：权威 simulation 合并、Runtime Core 消息映射、跨 World 持久身份、预测回滚和 authority handoff 未实现。
- **流式与资产链**：自动换级、资产选择/加载、schema online migration 和完整资产依赖链未实现；publication_epoch 不进入 BRWD/BRWC。
- **验收边界**：focused normal/ASan+UBSan 各 39/39，TSan library/server-socket 13/13；core_app 的既有 Lua longjmp 与混合 TSan 不覆盖服务端的限制不变。完整 sanitizer suite、远端和其他平台结果不在本追加中预写。


## 第 17 节补充（2026-11-25）：公平背压与 legacy 兼容边界

outbound 每 key 公平配额现在是显式 opt-in，而不是默认全局能力。`fair_outbound_admission=false` 保持旧全局 256；true 时才使用 `share=max(1,256/max(1,active_count))`，active 为 `valid && key!=0 && !retired` 且 closing 未退休仍计入。key 达份额或全局满均拒绝；unknown key 不占 active 但按自己的 queued 检查。late join 不驱逐旧消息，global full 必须等 drain，退休后才恢复份额，FIFO 与 ownership 不变。

World session 的旧 API 保留 full tick 兼容：首 full 未 ACK 或 NEED_FULL 后可同 tick fresh full，delta 非递增仍拒绝；borrowed snapshot API 的 full 准入仍严格。publication 公共头已补 single-owner、并发 acquire、destroy 前置和 lease 晚于 publication 的生命期说明。

这些修正不关闭其他能力缺口：默认全局公平调度未迁移，跨连接共享 live World、权威 simulation 合并、Runtime Core 映射、自动换级和完整资产链仍未实现。此前 loopback 4/4、direct 300/300 仅是中间轮次，不是最终 HEAD 全量证明；最终全量与远端结果不在本追加中预写。


### 共享 snapshot publication 最终验证与远端收据（2026-11-25）

`bf9d08ab` 已完成任务与整分支独立评审并推送。最终 HEAD 的 OpenGL 全量为 **474/478 执行通过、4 条件 skip、0 失败**，Vulkan 为 **476/480 执行通过、4 条件 skip、0 失败**。normal library **10/10**、直接 **218/218**；ASan+UBSan **11/11**，TSan **10/10**；core_app normal/ASan 各 **5/5**、TSan **2/2**，既有 Lua longjmp 与混合 TSan 不覆盖服务端的限制不变。

远端 CI `45487057078`、windows-d3d12 `45487057107`、QUIC `45487057440`、Proton `45490144324` 均 success；CI 为 24 success、3 条件 skip、0 cancelled、0 failed。Proton 上游 run-id=`45487057107`，两个 contract 均为 77，仅表示兼容通道。

本节只关闭库级只读 publication 和共享 snapshot fan-out，不关闭共享 live World、Runtime Core 映射、权威 simulation 合并、自动换级或完整资产链。公平 admission 是默认关闭的 opt-in，不宣称默认全局公平调度。本收据提交自身的工作流结果不在此预写。


## 第 17 节补充（2026-11-25）：仅关闭 Runtime World 标量控制生命周期缺口

新增的独立 bridge 只覆盖标量控制：kind `0x5753`/version 1 的 **56 字节**命令由 u32 kind/reserved_zero 和 connection key、connection epoch、level、delta id、target snapshot id、target tick 六个 u64 构成。`connection_epoch` 是 open 后由 bridge 分配的本地非零单调代次，不复用，也不替代 level、queue generation、publication epoch 或 correlation；完整 u64 cid 经 correlated BRWC 保留，和网络 sequence 无关。

submit 不调用 World，owner drain 是唯一应用入口。queue OVERLOAD 时 World 不变，排空后同内容/cid 可重试；ACK/NEED_FULL 的 transport OVERLOAD 保留同一 control/level/epoch/cid，下一 drain 优先重试，逐次记录 OVERLOAD 且只应用一次。close 停止 admission 但允许 FIFO/pending 恰好一次排空；pending 非零 destroy=false 且资源保留，清空后 destroy=true，再由调用方销毁 session/publication。默认 `fair_outbound_admission=false` 仍是全局 256，显式 true 才使用逐 key 公平份额。

以下能力仍明确缺失，不能由本控制面切片推断为完成：

- **Runtime 数据面**：snapshot/lease/BRWD/BRFG 未映射到 Runtime owned message，既有 completion、publication 和 AOI 不自动接入。
- **生命周期集成**：没有 Runtime Coordinator 自动注册或 callback，调用方仍须显式执行 stop admission、drain、destroy 与最后销毁。
- **权威与共享状态**：没有 core_app authoritative World 接线、共享 live World、权威 simulation 合并、预测回滚或跨 World 持久身份。

本地测试覆盖上述背压、shutdown、默认/opt-in admission 和反向变异，但没有因此关闭完整 sanitizer、原生 GPU 或远端矩阵；core_app/editor Lua longjmp 环境限制仍须独立记录，不预写远端结果。


## 第 17 节修订（2026-11-25）：仅关闭 Runtime 外部 ingress 与 shutdown 竞态

本次修复关闭的是一个既有控制桥缺陷，而不是新增数据面能力：direct submit 只进入自有 queue，外部同 kind Bus publish 保留独立 fan-out；submitted/drained 不再相减表示占用，pending 使用真实 queue 计数加 transport pending。destroy 在判定前关闭 admission 并退订，false 后可继续 drain，重试不重复退订；connection epoch 耗尽为计数的 REJECTED。并发测试覆盖真实 submit/publish/close/drain/destroy 交错及 accepted 控制恰好一次。

以下边界保持开放：Runtime snapshot/lease/BRWD/BRFG 映射、Coordinator 自动注册、core_app authoritative World 接线、共享 live World、权威 simulation 合并、预测回滚和完整资产链均未因此实现。成功 destroy 仍要求调用方外部 quiesce 其他 adapter API，World 仍只允许 owner drain；本追加不预写完整 sanitizer、原生 GPU 或远端矩阵结果。


### Runtime World 控制面最终验证与远端收据（2026-11-25）

`61c792eb` 已完成任务与整分支独立评审并推送。最终 HEAD 的 OpenGL 全量为 **476/480 执行通过、4 条件 skip、0 失败**，Vulkan 为 **478/482 执行通过、4 条件 skip、0 失败**。focused normal、ASan+UBSan、TSan 均 **12/12**，adapter **17/17**，含真实并发 ingress/shutdown 证据。

远端 CI `45512281106`、windows-d3d12 `45512280291`、QUIC `45512282037`、Proton `45514116011` 均 success；CI 为 24 success、3 条件 skip、0 cancelled、0 failed。Proton 上游 run-id=`45512280291`，两个 contract 均为 77，仅表示兼容通道。

本节只关闭 Runtime 标量控制与生命周期切片，不关闭 snapshot/BRWD 数据面、Coordinator 自动注册、core_app authoritative World 或权威 simulation 合并。默认 fair_outbound_admission=false 的兼容不变，混合 TSan 与既有 Lua longjmp 不升级为完整 sanitizer 验收。本收据提交自身的工作流结果不在此预写。
## 第 17 节补充（2026-11-24）：分片声明的元数据放大边界

上一实现中“每流 16 MiB 元数据上限”不足以约束多流总占用；仅发送一字节分片并声明很大的 count，就能在 64 条流上请求约 870 MiB 动态数组。现已增加池级共享元数据预算，Session 另以每连接和总预算的乘积做静态约束，不再只按 payload 字节准入。原 pool create 默认整个池 16 MiB 元数据，显式 create_with_metadata 可进一步收紧；上方 core_app 调用点也已配置该预算。

此修复不完成可靠重传、持久高水位、World delta 或 editor 接线。主 CI 新增 Snowflake focused job 前，普通 CI 总数不包含这些条件编译测试；该 job 的私有依赖不可用时应记为未验证，而不是通过。


## 第 17 节补充（2026-11-25）：仅关闭 Runtime World 控制的六阶段生命周期绑定

较早“无 Runtime Coordinator 注册”描述之后，独立 adapter 现已提供显式 `break_runtime_world_session_register_subsystem`，由真实 Coordinator 执行 stop_admission、stop_producers、close_queues、drain、join、destroy。close 幂等；外部 stop_producers/join hooks 不虚构 adapter worker。direct/Bus 已接受控制在关闭前恰好一次 drain，关闭后不增加 pending，退订后 delivered=0。

`pending = queued + control_pending` 决定有界 drain、transport 背压和 destroy 是否可继续。pending 非零或 OVERLOAD 为 TIMEOUT，重试只恢复当前阶段；控制重试保持 level/epoch/cid，applied 只一次。已消费 STALE/INVALID/REJECTED/CLOSED 且 pending=0 不再阻塞 STOPPED，transport CLOSED 后剩余 queue 项也能排空。join TIMEOUT 与 destroy=false 都保留资源并精确重试，成功时只销毁 adapter，借用 Bus、World Session 和 publication 不归它释放。

以下缺口仍然存在：没有 Runtime snapshot/lease/BRWD/BRFG 数据面，没有 core_app World adapter 自动注册、共享 live World、跨 World 持久身份、权威 simulation 合并、预测回滚或 authority handoff。core_app 的既有 transport 当前已经注册名为 `"network"` 的 subsystem，因此旧“network 未注册”描述不再代表现状；这不等于上述 World adapter 已注册。focused sanitizer、条件 skip 与既有 editor/core_app Lua longjmp 限制分别记录，不升级为完整 sanitizer、原生 GPU 或远端验收结论；本节不预写远端结果。


## 第 17 节修正（2026-11-25）：完整 network 矩阵不是 OFF 子集

前次 OpenGL 469 / Vulkan 470 的两套 cache 都关闭了 `CORE_APP_ENABLE_NETWORK`，导致 11 个真实 `test_core_app_network_*` 场景和独立 `test_core_app_net_transport` 未注册。恢复原 backend、tests 和固定 Snowflake pin，仅启用 ON 后，这 12 项全部恢复；前次结果只能称 OFF 配置全集，不能称与旧 ON 矩阵等价的完整验收。

当前 OpenGL 为 **481**：相较旧 480 的唯一名称差异是 `test_rhi_device_type`，其注册来自当前旧 cache 中残留的 Vulkan include/library 变量。相同 ON/backend/pin 的新 OpenGL 探针没有这些变量而为 480。该配置差异与 network 差集分离记录，当前完整树仍执行全部 481 项，没有过滤 transport 或网络场景。

最终 OpenGL **477 通过、4 skip、0 失败**，build 11.72 s、CTest 303.85 s；Vulkan **478 通过、4 skip、0 失败**，build 11.85 s、CTest 306.76 s。共同 skip 为 D3D12 dependency gate 和三个 core_app NM negative/unsupported 项，准确名称见 Task 2 报告。条件 skip 不计通过，本修正不关闭其他平台、完整 sanitizer 或远端能力缺口，也不改生产源码和历史收据。


## 第 17 节修订（2026-11-25）：仅关闭 Runtime World binding 所有权缺口

此前同一 adapter 可在同一或不同 Coordinator 重复注册，形成两个 binding 并在 stop 时二次 destroy；FAILED 或直接销毁 Coordinator 也缺少 binding 回收和 adapter 所有权恢复。现在 adapter mutex 保护唯一 binding 与 lifecycle_destroying，重复注册和已注册直接 destroy 均拒绝，注册失败回滚，lifecycle destroy 成功才清占用。

通用 Coordinator 新增仅限 CREATED/FAILED 的精确 user_data unregister。`break_runtime_world_session_abandon` 先注销精确 binding，再 detach/free 并归还 adapter 所有权；失败保持双方状态。任何未达 STOPPED 的 Coordinator 在 destroy 前，调用方必须先 quiesce 外部生产者和其他 adapter API，再 abandon World adapter，随后手动 close/drain/destroy；FAILED 后 pending 不得丢弃。

本修订只关闭上述所有权缺口。Runtime snapshot/lease/BRWD/BRFG 数据面、core_app World 自动注册、共享 live World、跨 World 身份、权威 simulation 合并和预测回滚仍未实现。TIMEOUT callback 按恢复点精确重入，成功销毁一次；不预写远端或其他 deferred 验收。


### 第 17 节补充（2026-11-25）：Coordinator binding 验证与剩余边界

`ac427378` 已完成任务与整分支独立评审并推送。最终 focused normal、ASan+UBSan（显式 leak 检测）、TSan 各 **16/16**，fragment **30/30**，adapter **34/34**。OpenGL 全量 **477/481 执行通过、4 条件 skip、0 失败**（308.81 s），Vulkan **478/482 执行通过、4 条件 skip、0 失败**（310.24 s）；条件 skip 不计执行通过。

远端 CI `45537875941`、windows-d3d12 `45537875813`、QUIC `45537875888`、Proton `45539232571` 均 completed/success；CI 为 **25 success、3 条件 skip、0 cancelled、0 failed**。Proton 上游 run-id=`45537875813`，device/pipeline contract 均为 77，只代表兼容通道。macOS Snowflake job 的私有依赖不可用，checkout/configure/build/14 项测试均 skipped 并记录 UNAVAILABLE，不将 job success 解释为这些测试通过。

本节只关闭显式 binding、TIMEOUT 恢复和 CREATED/FAILED 回收；core_app World adapter 注册、Runtime snapshot/lease/BRWD/BRFG 数据面、共享 live World、权威 simulation 合并、预测回滚和跨 World 身份仍未关闭。既有 Lua longjmp、混合 TSan、条件 skip 和完整 sanitizer suite 的边界不变；本收据提交自身的工作流结果不在此预写。



## 第 17 节补充（2026-11-25）：只关闭 core_app World adapter 注册与组合关闭

生产 core_app 现在显式注册独立 `runtime_world_session`，不再是只有 `"network"` transport subsystem 的状态。world on 的六项顺序为 adapter→network→voice→audio→render→level；world off 不创建 adapter、kind 或 subscription，原五项不变。首 tick 不替换 World Session，OPEN/CLOSE 与本地 ACK/NEED_FULL 经 owner drain，入站 0x400B 仍只裁剪 history/设置 force_full。

正常关闭和 CREATED/FAILED 回滚都保证 adapter 先于 network/session/reactor，net_bus 最后回收；pending 未排空不能先销毁 network，`on_destroy` 仅在成功销毁后清指针。真实 BRWC/v2 loopback 同时固定服务端 correlated 出站和客户端 uncorrelated 入站兼容，不代表线协议或数据面扩张。

以下能力仍然缺失，不能由本切片推断完成：

- **Runtime 数据面**：snapshot/lease/BRWD/BRFG 没有映射为新的 Runtime owned-message 流，诊断 World drain 不是权威数据面。
- **换级与共享状态**：没有自动后续换级、混合 level、共享 live World、跨 World 持久身份或 authority handoff。
- **权威与调度**：没有权威 simulation 合并、预测回滚或默认全局公平调度；fair admission 仍为显式 opt-in，控制投递也不是 exactly-once。
- **验收范围**：focused sanitizer、条件 skip、既有 Lua longjmp 和混合 TSan 边界分别记录，不升级为完整 sanitizer、原生 GPU 或远端矩阵结论；本追加不预写远端结果。



## 第 17 节补充（2026-11-25）：只关闭 core_app 跨槽代际与拒绝清理缺口

同 key 跨槽复用现在受全槽 World 代际所有权约束：旧 OPEN/CLOSE/补偿 CLOSE 未对账完成前，
新 OPEN 延迟；OPEN 必须取得相对提交前已变化的非零 epoch。延迟 OPEN 拒绝复用正常断连的
完整槽位清理，认证期间建立的 voice、clock、physics 和 session 状态不得传给后续槽位使用者。
离线 hooks 半对与任何非 NULL 成对配置均明确 INVALID，不引入 concrete transport 链接。

本修复不新增 Runtime/wire 协议，也不关闭既有能力缺口：Runtime snapshot/lease/BRWD/BRFG
数据面、自动后续换级、共享 live World、跨 World 持久身份、权威 simulation 合并、预测回滚、
authority handoff 和默认全局公平调度仍未交付。正常断连顺序与 world off 五项、真实 world on
六项保持不变；完整 sanitizer、其他平台和远端结果不在本追加中预写。


### 第 17 节补充（2026-11-25）：core_app World adapter 最终验证与剩余边界

`c43a07c7` 已完成任务与整分支独立评审并推送。最终直接 normal、ASan+UBSan（显式 leak 检测）、TSan 均为 transport **36/36**、Runtime World Session **34/34**、core_app runtime **68/68**；实际离线 runtime **68/68**。focused normal 与 ASan+UBSan 均 **32/32**，真实 World loopback 通过。OpenGL 全量 **477/481 执行通过、4 条件 skip、0 失败**（301.59 s），Vulkan **478/482 执行通过、4 条件 skip、0 失败**（304.83 s）；条件 skip 不计执行通过。

远端 CI `45586796211`、windows-d3d12 `45586795726`、QUIC `45586795878`、Proton `45589459606` 均 completed/success；CI 为 **25 success、3 条件 skip、0 cancelled、0 failed**。Proton 上游 run-id=`45586795726`，device/pipeline contract 均为 77，只代表兼容通道。macOS Snowflake job 的 checkout/configure/build/14 项测试仍因私有依赖不可用而 skipped 并记录 UNAVAILABLE，不计执行通过。

本节只关闭 core_app World adapter 注册、控制路径、跨槽代际与组合关闭缺口。Runtime snapshot/lease/BRWD/BRFG 数据面、自动后续换级、共享 live World、跨 World 身份、权威 simulation 合并、预测回滚和默认全局公平调度仍未关闭。既有 Lua/TSan 进程限制和完整 sanitizer suite 边界不变；同步 CLOSE 失败的保存 key 文档承诺留作后续 Minor 收窄。本收据提交自身的工作流结果不在此预写。

### 第 17 节补充（2026-11-25）：snapshot notice 数据面真实 socket 验证后的剩余缺口

本节记录 Runtime snapshot notice 数据面经真实双 socket loopback 验证后仍未关闭的缺口，不改写历史收据，也不预写远端结果。

本切片只关闭了「Runtime snapshot notice 数据面在真实双认证连接上的端到端 outbound-only 验证」这一项：真实 publication publish → direct notice → owner drain → 每连接 BRWD/BRFG → AUTH socket → 每连接独立入站 World drain，含 budget/cursor、独立 full/delta/ACK、E1/E2 续发、publication replace 后恢复与真线程竞态。

仍未交付：共享 live World、权威 simulation 合并、跨 World 持久身份、AOI/可见性裁剪、自动后续换级、完整资产链、inbound completion 的 Runtime 数据面注入、可靠的每 epoch 广播（当前为非可靠、允许中间 epoch coalesce）、预测回滚与 authority handoff、默认全局公平调度（仍默认 false）。core_app 不自动接线该数据面。既有 Lua/TSan 进程限制与完整 sanitizer suite 边界不变。


### 第 17 节补充（2026-11-26）：snapshot notice 数据面远端收据与剩余边界

`48d383c8` 已完成任务级与整分支独立评审并推送。最终本地库级 **47/47**、真实双 socket **10/10**，normal / ASan+UBSan（显式 leak 检测）/ TSan 三树均通过，focused 13/13×3 无 Not Run。OpenGL 全量 **476/480 执行通过、4 条件 skip、0 失败**（291.35 s），Vulkan **478/482 执行通过、4 条件 skip、0 失败**（300.50 s）；条件 skip 不计执行通过。

远端 CI `45684529232`、windows-d3d12 `45684529198`、QUIC `45684529212`、Proton `45687424089` 均 completed/success；CI 为 **25 success、3 条件 skip、0 cancelled、0 failed**。Proton 上游 run-id=`45684529198`，device/pipeline contract 均为 77，只代表兼容通道。macOS Snowflake job 的私有依赖不可用，checkout/configure/build/14 项测试均 skipped 并记录 UNAVAILABLE，不计执行通过。

本切片只关闭 outbound-only 的 snapshot notice 数据面及真实双 socket 端到端验证，不关闭共享 live World、权威 simulation 合并、跨 World 持久身份、AOI/可见性裁剪、自动换级、完整资产链、inbound completion 的 Runtime 注入、可靠每 epoch 广播（仍允许中间 epoch coalesce）、预测回滚、authority handoff 或默认全局公平调度。core_app 不自动接线该数据面。既有 Lua/TSan 进程限制、条件 skip 与完整 sanitizer suite 边界不变；本收据提交自身的工作流结果不在此预写。


### 第 17 节补充（2026-11-26）：arm64 lane 环境不可用的记录方式

`Linux arm64 cross-build + QEMU tests (GCC)` 目前因 runner 镜像 `ubuntu24/20261116.376` 上 `mesa-libgallium:arm64` 与 arm64 `libelf1t64` 的依赖冲突而在安装步骤失败（此前镜像 `...133` 上通过）。该 lane 的失败不提供代码正确性证据，其通过也不应被当作本切片证据；arm64 交叉编译与 QEMU 套件的实际可用性在修复镜像或依赖集合前保持**未验证**。

本记录不改变任何能力边界：共享 live World、权威 simulation 合并、跨 World 持久身份、AOI 裁剪、自动换级、资产链、inbound completion 映射、可靠每 epoch 广播与默认全局公平调度仍未交付；既有 Lua/TSan、条件 skip 与完整 sanitizer suite 的限制同样不变。


### 第 17 节更正（2026-11-26）：arm64 lane 可安装性已修复，套件结果待远端复验

上一小节记录 arm64 lane 因镜像滚动而「环境不可用」。实际根因是 multiarch 版本冲突：镜像预装 amd64 `libelf1t64` 时，ports 上更新的 arm64 `libelf1t64` 使 `mesa-libgallium:arm64` 无法求解。lane 现改为先把 arm64 `libelf1t64` 钉到 amd64 已装版本，再安装 arm64 图形开发包；Ubuntu 24.04 容器内已复现旧脚本退出 100、新脚本成功。

这只关闭「安装步骤不可用」，不关闭 arm64 交叉编译与 QEMU 套件本身的验证：其实际结果需由修复后触发的远端 CI 给出，未发生前仍记为未验证。其余能力缺口与既有 Lua/TSan、条件 skip、完整 sanitizer 边界不变。


### 第 17 节补充（2026-11-26）：arm64 lane 钉扎的远端结果

`85a6e99e` 已推送并在远端 CI `45701310004` 上 completed/success：**25 success、3 条件 skip、0 cancelled、0 failed**，其中 `Linux arm64 cross-build + QEMU tests (GCC)` 由连续 failure 转为 success；windows-d3d12 `45701309975` 与 Proton `45703923624` 亦 success（Proton 上游 run-id=`45701309975`，contract 77 仅兼容通道）。

这只关闭「arm64 依赖安装不可用」：arm64 交叉编译链路在远端已恢复，但 QEMU 套件的用例级覆盖仍以 CI 日志为准，不代表新增覆盖面。能力缺口与既有 Lua/TSan、条件 skip、完整 sanitizer 边界不变；本收据提交自身的工作流结果不在此预写。

### 第 17 节补充（2026-11-26）：逐连接诊断不关闭的缺口

`break_runtime_world_session_connection_snapshots()` 只提供库内只读的逐连接判账视图，用于定位“哪条连接还欠发布”。它不导出指标、不做历史采样、不产生告警，也不暴露 World Session 私有 attempt 字节或快照内容，因此不能替代远程可观测性。

仍开放：远程指标与告警、共享 live World、权威 simulation 合并、跨 World 持久身份、AOI 裁剪、自动换级、完整资产链、inbound completion 映射与可靠每 epoch 广播；既有 Lua/TSan、条件 skip 与完整 sanitizer 边界不变。

### 第 17 节补充（2026-11-26）：诊断快照远端收据与剩余缺口

`d7a26154` 已在远端 CI `45714760373`（25 success、3 条件 skip、0 failed）、windows-d3d12 `45714760345` 与 Proton `45716945025` 上通过，本地 OpenGL 480/480、Vulkan 482/482 与三树 49/49 亦通过。

这仍只关闭库内只读的逐连接判账视图。远程指标导出、历史采样与告警，以及共享 live World、权威 simulation 合并、跨 World 持久身份、AOI 裁剪、自动换级、完整资产链、inbound completion 映射和可靠每 epoch 广播都未交付；`publish_dirty` 也不等同于 `pending()==0`。既有 Lua/TSan、条件 skip 与完整 sanitizer 边界不变。

### 第 17 节补充（2026-11-26）：发布进度摘要不关闭的可观测性缺口

`break_runtime_world_session_publish_progress()` 只提供进程内、只读的 adapter 级发布进度，用于回答“推进到哪个 epoch、剩几条连接、是否有待处理 request/续发”。它不导出指标、不做历史采样、不产生告警、不监听网络，也不查询 Session active attempt，因此不能替代远程可观测性，也不等同 `pending()==0`。

仍开放：指标协议与远程采集、告警，以及共享 live World、权威 simulation 合并、跨 World 持久身份、AOI 裁剪、自动换级、完整资产链、inbound completion 映射与可靠每 epoch 广播。既有 Lua/TSan、条件 skip 与完整 sanitizer 边界不变。

### 第 17 节补充（2026-11-26）：发布进度摘要远端收据与剩余缺口

`038ffcac` 已在远端 CI `45721079110`（25 success、3 条件 skip、0 failed）、windows-d3d12 `45721079010` 与 Proton `45723273130` 上通过；本地 OpenGL 480/480、Vulkan 482/482 与三树 50/50 亦通过。

这仍只关闭进程内只读的发布进度视图。指标协议与远程采集、告警，以及共享 live World、权威 simulation 合并、跨 World 持久身份、AOI 裁剪、自动换级、完整资产链、inbound completion 映射和可靠每 epoch 广播都未交付；`continuation_pending` 含 Session `attempt_pending`，`observed_publication_epoch == 0` 也不代表从未 drain，两者都不能当作 `pending()==0` 的证据。既有 Lua/TSan、条件 skip 与完整 sanitizer 边界不变。

### 第 17 节补充（2026-11-26）：诊断测试拆分不改变能力边界

诊断快照用例已拆成三个独立用例并补上槽位复用后的升序断言，`test_runtime_world_session` 52/52，双后端完整 CTest 与远端 CI `45725560238`、windows-d3d12 `45725560433` 均通过；这只是测试可定位性的提升，不新增生产行为。

能力边界不变：指标协议与远程采集、告警，以及共享 live World、权威 simulation 合并、跨 World 持久身份、AOI 裁剪、自动换级、完整资产链、inbound completion 映射与可靠每 epoch 广播仍未交付。既有 Lua/TSan、条件 skip 与完整 sanitizer 边界不变。

## 第 17 节补充（2026-11-26）：生产 Runtime 发布接线完成，权威 simulation 仍未接入

可选 `--world-replication` 的生产 transport 现在默认经 Runtime adapter 发布：它拥有自己的 publication，按认证状态同步就绪位，每次结构屏障后构建快照、publish、提交 direct notice，由 adapter owner drain 完成 full/delta。逐槽 legacy 发布保留为 `world_use_legacy_publish` 回退位，真实 loopback 做相等断言的既有计数（full/delta 发布、apply、need_full、rejected、queue_depth、dropped 等）在默认 Runtime 路径下与 legacy 相同，`sent_fragments` 只断言下限。

因此以下缺口的状态发生变化：

- **“core_app 不自动接线这条数据面”**：不再成立，本切片已接线。
- **publication 生命周期**：由 transport 拥有，与权威 World 同生命周期；adapter 销毁失败时保留。

以下缺口不因本次接线关闭：

- **权威 simulation 合并 / inbound apply 到权威 World**：仍未实现；收到对端快照仍只进每连接 diagnostic World，与权威 World 无关。
- **预测/回滚、共享 live World、跨 World 持久身份、AOI 裁剪、自动换级、完整资产链、可靠每 epoch 广播、指标协议与远程采集、告警**：仍未实现。
- **生产 level rebaseline 策略**：publication 接受更高 level（lease 自带 level），但"何时换级"仍由外部首 tick 锁定，不是自动策略。

## 第 17 节补充（2026-11-26）：arm64 lane 的 libelf1t64 固定随 ports 版本漂移再次失效

`lane-cross-aarch64-linux` 的依赖安装步骤在 CI run `45767205442` 失败（该 run 其余 24 条 success、3 条条件 skip）。原因是 runner 镜像预装的 amd64 `libelf1t64` 为 `0.190-1.1ubuntu0.1`，而 arm64 ports 归档只保留 `0.190-1.1ubuntu0.2`；旧步骤把 arm64 固定到“镜像已装的 amd64 版本”，apt 报 `Version '0.190-1.1ubuntu0.1' for 'libelf1t64:arm64' was not found`（exit 100），后续配置、构建与 QEMU 测试全部跳过。此前记录的“arm64 可安装性已修复”只在当时的归档版本组合下成立，这是真实回归，不是偶发 flake。

修复改为取 `apt-cache policy libelf1t64:arm64` 的 candidate 版本，并把 amd64 与 arm64 两侧一并固定到该版本，且在图形开发包安装之前完成；`test_ci_execution_semantics` 的契约同步改为断言此顺序，并禁止再出现“按镜像已装版本固定”的写法。反向核验：只还原旧 workflow、保留新契约时，契约按预期失败。

证据：在 `ubuntu:24.04` 容器中先装 amd64 `libelf1t64 0.190-1.1ubuntu0.1`、再加 arm64 ports 源，旧逻辑复现同一 exit 100，新 step 文本（从 `ci.yml` 原样提取）exit 0，两侧 `libelf1t64` 均为 `0.190-1.1ubuntu0.2`，`mesa-libgallium:arm64` 与 `aarch64-linux-gnu-gcc` 可用。这只证明安装步骤；QEMU 套件在真实 runner 上的结果以后续远端 CI 为准。

能力边界不变：权威 simulation 合并、inbound apply、预测/回滚、共享 live World、AOI 裁剪、自动换级、完整资产链、指标协议与远程采集、告警仍未交付。既有 Lua/TSan、条件 skip 与完整 sanitizer 边界不变。

## 第 17 节补充（2026-11-26）：core_app transport 自动换级已交付

此前 `net_world_initialize_level` 在首个 tick 把 `world_level_generation` 锁定，`net_tick` 不会在核心随后汇报更高 `level_generation` 时重定基线——这正是历次收据所记的「自动换级」缺口在 core_app 侧的表现。

本切片新增 `net_world_advance_level`：当 replication 已初始化且核心 tick 汇报的 `level_generation` 高于当前锁定值时，经 Runtime adapter 提交 `REBASELINE` 命令并 drain，使 adapter 的发布 request/continuation/cursor/observed epoch 与 Session 流一起前进，Session 随之为每条打开连接强制新的 full；仅当 Session 确认新代际后才推进 `world_level_generation` 并计 `level_rebaselines`。更低或相等的代际被忽略（不回退）。无 adapter 的回退路径直接调用 `break_world_session_rebaseline`。TDD 的 `world_publication_level_advance_rebaselines_and_republishes_full` 先写 RED，覆盖「换级后发 full→ACK→发 delta」「随后更低 level 不回退」，三项变异（不推进代际、不计数、去掉不回退守卫）均实际判红；第二个用例 `world_publication_level_advance_resumes_after_submit_overload` 守住「换级当 tick OVERLOAD 则保持旧代际、下一 tick 自动同步」。决策读 Session 已确认代际而非单次 drain 结果，OVERLOAD 不丢换级也不误报 terminal。

因此「自动换级」在 core_app 发布路径上关闭：历次收据中「`world_level_generation` 首 tick 锁定，自动换级接入时须同步更新否则发布持续被拒」的告警不再适用于 core_app transport。

仍未交付：权威 simulation 合并、inbound apply 到权威 World、预测/回滚、共享 live World、跨 World 持久身份、AOI 裁剪、完整资产链、可靠每 epoch 广播、指标协议与远程采集、告警。rebaseline 的触发仍由核心 tick 汇报的 `level_generation` 驱动，资产选择/加载与混合 level 不在本切片。既有 Lua/TSan、条件 skip 与完整 sanitizer 边界不变。

## 第 17 节补充（2026-11-26）：Runtime 指标注册表（指标协议第一块）已交付

此前「指标协议与远程采集、告警」整体列为未交付。本切片交付其中的进程内基座：`runtime_core` 新增 `runtime_metrics`（`engine/src/runtime/runtime_metrics.{h,c}`，设计见 [`docs/design/runtime_metrics.md`](../design/runtime_metrics.md)）——一个线程安全、非阻塞的命名 counter/gauge 注册表，加上稳定文本编码 `BRKM1 <name> <counter|gauge> <value>\n`，供远程采集器逐行解析。

契约与 `runtime_profiler` 同构：`add`/`set` 可任意线程调用、短互斥 leaf 锁、不分配不回调；counter 溢出饱和到 `UINT64_MAX`（计数，不回绕）；槽满 → `OVERLOAD`（计数，不扰动既有槽）；kind 不符 → `INVALID`；关闭后 → `CLOSED` 但快照仍可读；`snapshot`/`encode` 仅拥有线程（非拥有线程 `REJECTED`）。TDD 10 个用例（含饱和、kind 不符、name 校验、槽满、缓冲不足回报所需长度、关闭语义、跨线程 REJECTED），两项变异（去掉饱和、owner 检查恒真）实际判红；normal/ASan+UBSan/TSan 各 10/10，`runtime_core` 目标契约与 facade/bus/io/reload/mainloop 套件全绿。

仍未交付：远程传输（把编码推给采集端）、历史采样/时间序列、聚合窗口与告警规则，以及各子系统把自身计数接线到该注册表的具体 name 绑定。权威 simulation 合并、inbound apply、预测/回滚、共享 live World、跨 World 持久身份、AOI、完整资产链、可靠每 epoch 广播仍未交付。既有 Lua/TSan、条件 skip 与完整 sanitizer 边界不变。

## 第 17 节补充（2026-11-26）：World session 按连接 AOI 过滤发布已交付（库级）

`break_world_session_publish_filtered` 让 world session 可按连接的谓词裁剪 snapshot 后再走 full/delta 链，每个连接的 baseline 都是自己的过滤视图。这只关闭库级 session 层的缺口：Publication 共享 fan-out、Runtime adapter 与 core_app `--world-replication` 尚未使用它，生产路径仍向每个连接发送完整 World。

仍未交付：AOI scope 到谓词的接线与 `BreakNetEntityId` 对应、权威 simulation 合并、inbound apply、预测回滚、共享 live World、完整资产链、可靠每 epoch 广播。既有 Lua/TSan、条件 skip 与完整 sanitizer 边界不变；本节不预写远端结果。

## 第 17 节补充（2026-11-26）：AOI scope→过滤谓词适配器已交付（库级）

`break_net_entity_scope_keep`/`BreakNetEntityScope`（`engine/src/ecs/net_entity_map.{h,c}`）把连接的可见 `BreakNetEntityId` 集合变成 `break_world_snapshot_filter`/`break_world_session_publish_filtered` 的谓词，基于跨 World 稳定身份裁剪。这补上了「AOI scope 到谓词的接线与 `BreakNetEntityId` 对应」中的库级胶水。

仍未交付：`break_aoi_compute` 输出到 `BreakNetEntityScope` 的生产组装、Publication 共享 fan-out 与 Runtime adapter/core_app `--world-replication` 启用过滤、权威 simulation 合并、inbound apply、预测回滚、共享 live World。既有 Lua/TSan、条件 skip 与完整 sanitizer 边界不变；本节不预写远端结果。

## 第 17 节补充（2026-11-26）：共享发布 target 的按连接 AOI 过滤已交付（库级）

`break_world_session_publish_snapshot_filtered` 对共享 immutable target 按连接谓词裁剪出私有视图，支持一份已发布快照 fan-out 给多条连接各带不同 scope，补上了 publication 共享 fan-out 路径所缺的按连接裁剪原语。

仍未交付：core_app `net_world_publish_runtime`/Runtime adapter 调用该原语、`break_aoi_compute`→`BreakNetEntityScope` 的生产组装与启用、权威 simulation 合并、inbound apply、预测回滚、共享 live World。既有 Lua/TSan、条件 skip 与完整 sanitizer 边界不变；本节不预写远端结果。

## 第 17 节与指标协议的状态对账（2026-11-26 汇总）

上文若干条按时间顺序追加的「仍未交付」列表里，有一部分项目已在随后的切片中交付。历史段落
保持原样不改写（它们记录的是当时的状态），本节给出当前 `master` 的核对结果，避免读者把
早期条目当作现状。

**已交付（均有源码、TDD 用例、变异检查与全量 CTest 证据）**：

| 早期列为未交付 | 现状 | 位置 |
|---|---|---|
| AOI scope 到谓词的接线、`BreakNetEntityId` 对应 | 已交付 | `break_net_entity_scope_keep` / `BreakNetEntityScope`（`engine/src/ecs/net_entity_map.h`） |
| 按连接 AOI 裁剪 World 快照 | 已交付 | `break_world_snapshot_filter`（`engine/src/ecs/world_snapshot.h`） |
| world session 按连接过滤发布（权威 World 现场构建） | 已交付 | `break_world_session_publish_filtered` |
| Publication 共享 fan-out 的按连接裁剪 | 已交付 | `break_world_session_publish_snapshot_filtered` 及回传身份的 `_id` 变体 |
| Runtime adapter 调用该原语 | 已交付 | `BreakRuntimeWorldSessionConfig.publish_keep`（默认 NULL，显式 opt-in） |
| 指标协议：远程传输 | 已交付 | `break_runtime_metrics_push_http`（`runtime_metrics_push_http`，POSIX 与 Windows） |
| 指标协议：历史采样/时间序列 | 已交付 | `BreakRuntimeMetricsHistory` |
| 指标协议：聚合窗口与告警规则 | 已交付 | 阈值/持续/边沿求值与 `history_delta` |
| 指标协议：告警投递 | 已交付 | `break_runtime_metrics_encode_alert_edges` + `push_alerts_http` |
| 指标协议：子系统 name 绑定 | 已交付 | runtime_core 六个带 stats 的子系统全部导出 |
| 投递失败的重试 backlog | 已交付 | `BreakRuntimeMetricsRetryQueue`（设计 §22） |

**仍未交付（经本次核对确认）**：

- **权威 simulation 合并 / inbound apply 到权威 World**：合并原语已由 `BreakWorldMerge` 交付（按持久 id 的所有权、可写组件白名单、逐值校验回调、整批事务、不改结构，见 `docs/design/ecs_snapshot_replication_aoi.md` 2026-11-27「权威合并」）。core_app 中每连接诊断 World 不接入合并：core_app 的权威 World 每个 tick 都由 simulation 输出整体重写（`core_app_net_transport.c` 的 `net_world_update`），合并进去的对端值会在下一个 tick 被覆盖；客户端影响服务端的通道是输入（`core_app_simulation_intent` 与预测输入收件箱），不是 World 状态。要让合并生效，simulation 必须改为从权威 World 读取状态，这是 simulation 设计的改变，不属于接线项（2026-11-27 核对）。
- **预测与回滚**：核心算法已由 `break_prediction` 交付（立即应用输入、快照校正、回滚重放、resync），wire 格式与服务端按序去重的输入收件箱已由 `break_prediction_wire` 交付（见 `docs/design/client_prediction.md` 第 5 节）；服务端延迟补偿已由 `break_lag_compensation` 交付（见 `docs/design/lag_compensation.md`）；远端实体的快照插值已由 `break_snapshot_interp` 交付（`client_prediction.md` 第 6 节）；两种报文已登记为 `break_net` 消息 `0x400c`/`0x400d`（第 7 节）；服务端的会话层收发接线已由 `break_prediction_session` 交付（第 8 节）；预测器绑定到 ECS World 组件、服务端权威 step、从 `break_world_session` 增量所应用的镜像 World 校正，已由 `break_prediction_world` 交付（第 9 节）；`core_app --prediction` 已在服务端启用，经真实 TLS loopback 验证（每连接一个非关卡物体）；改用关卡中的真实用户实体不接线：关卡只有一个用户实体（`core_app.c` 的 `CORE_APP_USER_ENTITY_INDEX`），`CoreAppSimulation` 只驱动这一个、输入来自本机输入帧，而预测需要每个连接各有一个用户实体。这要求多用户 simulation，属于 simulation 设计改变，不是缺少的接线（2026-11-27 核对）。
- **共享 live World**：跨连接共享的是 immutable snapshot，不是可变 `World *`。
- **完整资产链**、跨 World 资产依赖解析：依赖图已由 `asset_graph` 交付（加载顺序、缺失与环检测、受影响资产的重建顺序、外部 id 经回调做跨 World 解析，见 `docs/design/runtime_asset_streaming.md` 2026-11-27「资产依赖图」）。依赖图已编入正式 `runtime_core`，并经 `runtime_reload_deps` 接入热重载协调器：依赖者按依赖在前的顺序逐个重载，失败者保留旧版本并跳过依赖它的项（见 `docs/design/runtime_hot_reload.md` 2026-11-27「依赖驱动的热重载」）。协调器的 commit 钩子可经 `break_runtime_reload_deps_committed_path` 转发提交，文件事件即可自动启动整条重建链。`scene_manifest_graph` 可从 BSCN 资源 manifest 建立依赖图并给出每个 id 的重载文件（见 `docs/design/runtime_asset_streaming.md` 2026-11-27「场景 manifest 依赖图」）。core_app 关卡加载已在 `deps` 阶段调用它（建不起来时拒绝候选关卡）；编辑器打开或重载场景时也会建图（`editor_scene_deps`，见同文档 2026-11-27「编辑器的场景依赖图」）。编辑器热重载可经 `break_editor_hot_reload_attach_reload_deps` 接入协调器，按路径转发时同一文件的依赖者不再重复重载，依赖链重载的其他文件也不会替换当前文档（2026-11-27）。编辑器外壳不自动接线，原因是编辑器里没有需要重建的依赖者：纹理变化由每个纹理自己的重载对象直接替换 GPU 纹理，不经过场景协调器；材质和场景节点都记录在场景文件里，场景提交后无需再重载。core_app 没有资产热重载协调器，它的图只用于关卡加载时的校验。
- **可靠的每 epoch 广播**：原语已由 `BreakWorldSnapshotLog` 交付，每个读者按序收到全部 epoch，满时拒绝或可选驱逐慢读者，见 `docs/design/ecs_snapshot_replication_aoi.md` 2026-11-27 补充。World session 层已能从日志按序发送每个 epoch（`break_world_session_publish_from_log`：先续发、只在 attempt 建立后消费、驱逐后改发最新 epoch 的 full）。core_app 已可选启用（`--world-reliable`，经真实 TLS loopback 验证连续 60 个 tick 无间断）。Runtime adapter 已支持日志发布（配置 `log`，每连接一个读者，见同文档 2026-11-27「Runtime adapter 的日志发布路径」）；core_app 的 adapter 在 `--world-reliable` 模式下现已改用日志模式（`config.log`），不再传入 publication；非 reliable 路径仍使用 publication（2026-11-27）。
- **core_app 启用 AOI 过滤**：前置条件未满足（该诊断 World 无位置/空间索引/witness，
  详见 `docs/design/runtime_world_aoi_integration.md`「core_app 接线的实际结论」），不属于
  可接线项而非缺实现。
- **指标协议**：无剩余未交付项。
  （HTTP 推送的 Windows 实现已由 `break_http` 的 Winsock 移植交付，见 `runtime_metrics.md` 第 36 节；去重已由 `coalesce_repeats` 交付，见 `runtime_metrics.md` 第 24 节；自动退避计时已由
  `break_runtime_metrics_retry_drain_timed` 交付，见第 31 节；批量合并已由
  `break_runtime_metrics_merge` 交付，见第 32 节；磁盘持久化已由
  `break_runtime_metrics_retry_save`/`_load` 交付，见第 33 节；按渠道分队列已由
  `BreakRuntimeMetricsRetryRouter` 交付，见第 34 节；压缩已由
  `break_runtime_metrics_compress`/`_decompress` 交付，见第 35 节。）

既有 Lua/TSan 进程限制、条件 skip 与完整 sanitizer suite 边界不变。本节不预写远端结果。

## 补充（2026-11-29）：每连接权威状态对所有连接可见

`core_app --world-replication --prediction` 同时启用时，服务端为每个连接权威推进的预测体（位置、速度）每 tick 写入权威 World 的 8 个固定槽实体（组件 7..9），经现有 world full/delta 发给所有连接。槽只在预测已打开且连接已认证时标记为占用（bit0），认证前的连接为 0/0/0。此前一个连接看不到其他连接的权威状态；现在所有已认证连接收到同一个发布的 World 快照，其中包含全部 8 个槽，跨连接可见性来自这份共享发布。真实 TLS loopback `test_core_app_network_world_prediction` 只有一个连接，验证的是该连接自己的槽：重建出的槽与本地 `core_app_prediction_step` 推算一致（位置 9、速度 3），并且至少应用了一个 delta；两个连接分别写入各自槽由单元测试 `world_prediction_slots_mirror_each_connection_state` 覆盖；实测 full 为 16 片、986 B。只启用其中一个选项时行为与 schema 不变。设计见 `docs/superpowers/specs/2026-11-29-core-app-world-prediction-bodies-design.md`。

对上文 2026-11-27 核对的说明（2026-11-29）：「权威 simulation 合并 / inbound apply 到权威 World」一条写的「core_app 的权威 World 每个 tick 都由 simulation 输出整体重写」，现在只对 2 个固定物体成立；组合模式下另有 8 个槽实体由 `net_world_update_prediction` 用预测体写入。「预测与回滚」一条的结论不变：预测体仍不是关卡实体。旧条目保留原文。

仍未交付：
- **关卡多用户 simulation**：`CoreAppSimulation` 仍只驱动一个关卡用户实体，输入来自本机输入帧；槽实体不是关卡实体，不参与 simulation trace。
- **物理角色**：预测体是一维整数模型，没有接入物理。
- **AOI 绑定**：槽实体不经 AOI 裁剪，所有连接收到全部 8 个槽；也没有绑定 `net_entity_map` 或持久身份，槽号只表示连接槽。
- 客户端预测校正仍只用 `0x400d` 快照，不使用 World 中的槽。

既有 Lua/TSan 进程限制不变：TSan 下真实 core_app 进程场景仍停在 Lua longjmp，不计为通过。本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-29）：可靠 World 路径上的预测槽有了真实 TLS 覆盖

上一条补充的真实 TLS 证据只覆盖非可靠发布路径（`test_core_app_network_world_prediction`）；`--world-reliable` 与 `--prediction` 同时启用时没有端到端测试。现由 `test_core_app_network_world_reliable_prediction` 覆盖：客户端在 TLS 上收到 60 个连续 tick 的可靠 World 包（1 个 full、59 个 delta，无跳过、delta 链不断），全部 ACK 后按序重建，自己的槽与本地 `core_app_prediction_step` 推算一致（位置 9、速度 3），恰好一个槽被占用。跳过 `net_world_update_prediction` 时该测试只在槽断言处失败。没有修改生产代码；详细记录见 `docs/design/core_app_integration.md` 同日补充。

上一条补充中列出的「仍未交付」各项不变。既有 Lua/TSan 进程限制不变：TSan 下真实 core_app 进程场景仍停在 Lua longjmp，不计为通过。本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：World 预测槽可按设备身份识别

上文 2026-11-29 补充列为未交付的「槽实体与持久身份的绑定」中，按设备身份识别槽这一部分已交付：`core_app --world-replication --prediction` 下每个槽实体新增组件 10（u64），值为占用该槽的已认证连接的 AUTH v2 `key_id`（8 字节小端），未占用为 0。其他连接因此能从重建的 World 中分辨每个槽属于哪台设备，同一设备重连后 `key_id` 相同而槽号可能不同。`--psk-env` 模式下所有设备共享 `key_id` `coreapp1`，组件 10 不区分设备；逐设备身份需要 `--keyring-file`。单元测试 `world_prediction_slot_identity_is_the_device_key_id` 用两个不同 `key_id` 的真实 AUTH v2 连接验证，真实 TLS 场景 `test_core_app_network_world_prediction` 与 `_world_reliable_prediction` 验证客户端自己的槽带自己的 `key_id`。详细记录见 `docs/design/core_app_integration.md` 同日补充。

对上文 2026-11-29「AOI 绑定」一条的说明（2026-11-30）：「也没有绑定 `net_entity_map` 或持久身份，槽号只表示连接槽」中，持久身份一项现由组件 10 的设备 `key_id` 部分覆盖；`net_entity_map` 绑定与 AOI 裁剪仍未交付。旧条目保留原文。

仍未交付：关卡多用户 simulation、物理角色、AOI 裁剪、跨进程身份目录、匿名模式（不向其他连接公开 `key_id` 的选项）；槽号不按 `key_id` 固定。本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：按连接裁剪的视图可让实体离开后再进入

此前按连接 AOI 裁剪的 World 视图中，实体离开范围后再进入，或在 full 留下的空洞编号上首次进入时，delta 应用失败并触发 NEED_FULL 与一次 full：delta 的 `ENTITY_CREATE` 依赖接收方分配器碰巧给出与服务端相同的编号。现在 `break_world_delta_apply` 与 `break_world_delta_wire_rebuild` 的 delta 分支用 `world_create_entity_at` 按 wire 上的 index 与 generation 直接放置实体，这几种情况都以 delta 应用；真实 world session 回归 `world_session_publish_filtered_entity_reenters_scope_without_need_full` 中 NEED_FULL 计数为 0。非法 CREATE（编号在本包 DESTROY 后仍存活、同包重复、index 0、generation 0、越界）仍整包失败且 World 不变。详细记录见 `docs/design/ecs_snapshot_replication_aoi.md` 同日补充。

上文 2026-11-29、2026-11-30 补充中「AOI 裁剪」仍列为 core_app 未交付，这一点不变：core_app 预测槽仍是 8 个固定实体，在 core_app 中启用 AOI 裁剪是单独的后续切片。本补充只关闭引擎层 delta 链路上的编号缺口。本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：core_app 预测槽按连接可见半径裁剪

上文 2026-11-29 与 2026-11-30 补充中列为 core_app 未交付的「AOI 裁剪」，对预测槽已按一维半径交付。`core_app --world-replication --prediction --prediction-interest-radius N` 下，每个连接只收到 2 个固定物体、自己的槽和位置差不超过 N 的其他已占用槽。槽进入、离开、再进入都以 delta 发布，不触发 NEED_FULL。真实 TLS 场景 `test_core_app_network_world_prediction_interest` 用两个 keyring 设备验证。详细记录见 `docs/design/core_app_integration.md` 与 `docs/design/runtime_world_aoi_integration.md` 同日补充。旧条目保留原文。

仍未交付：`--world-reliable` 路径的裁剪、多维空间索引与 `break_aoi` 网格接线、按身份的裁剪范围、关卡多用户 simulation、物理角色、跨进程身份目录、匿名模式。本提交自身的远端工作流结果不在此预写。

终审记录的已知边界（2026-11-30，均未修改代码）：
- 命令行拒绝半径与 `--world-reliable` 同用，但直接调用 `core_app_net_transport_create` 时这一组合会被接受并按未裁剪发布；只有命令行入口受保护。
- 连接没有对应槽时的回退（只保留 2 个固定物体）没有单独测试。
- 距离按 i32 线性差计算，而 `core_app_prediction_step` 让位置在 i32 两端回绕；回绕点两侧的两个物体互相看不见。
- `delta_publishes` 等计数在快照构建失败后的那一 tick 只反映所发布的那份快照，不是回归，记录备查。

上文「终审记录的已知边界（2026-11-30）」前三项的关闭说明（2026-11-30）：
- `core_app_net_transport_create` 现在拒绝 `prediction_interest_radius` 非 0 与 `world_reliable_publish` 同用（返回 NULL），与命令行一致；半径 0 加可靠发布仍被接受。
- 没有槽的连接 key 只看到 2 个固定物体，现由 `world_prediction_interest_unslotted_key_sees_only_the_fixed_objects` 经测试接口直接调用注册为 `publish_keep_user_for` 的钩子与过滤器验证（不经运行时适配器分发）。
- 距离改为在 u32 位置环上测量：`d = (u32)other - (u32)viewer`，取 `min(d, 2^32 - d)`（u64 计算），比较仍为 `<= radius`。回绕点两侧相距不超过半径的物体互相可见；相距 2^31 的对径点在任何允许的半径下都不可见。
第四项（`delta_publishes` 等计数）不是回归，保持原记录。可靠日志路径仍不裁剪，只是不再接受半径。旧条目保留原文。本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：可靠 World 路径的预测槽裁剪已交付

上文同日补充「仍未交付」中的「`--world-reliable` 路径的裁剪」已交付：`--world-reliable` 加 `--prediction-interest-radius N` 下，可靠日志路径的每个 epoch 都按连接裁剪，逐 tick 发送，离开与再进入以 delta 应用，不触发 NEED_FULL。session 层 `break_world_session_publish_from_log_filtered` 与 Runtime adapter 的 `log` + `publish_keep` 组合是这一能力的引擎部件。真实 TLS 场景 `test_core_app_network_world_reliable_prediction_interest` 用两个 keyring 设备验证。

同日加固中「可靠日志路径仍不裁剪，只是不再接受半径」所述的拒绝规则（命令行报错与 `core_app_net_transport_create` 返回 NULL）现已撤销，半径与可靠发布可以同用；legacy 发布下仍拒绝半径。详细记录见 `docs/design/core_app_integration.md` 与 `docs/design/runtime_world_aoi_integration.md` 同日补充。旧条目保留原文。

仍未交付：多维空间索引与 `break_aoi` 网格接线、按身份的裁剪范围、关卡多用户 simulation、物理角色、跨进程身份目录、匿名模式。本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：core_app 预测槽的多维位置以二维交付

上文同日补充「仍未交付」中的「多维空间索引与 `break_aoi` 网格接线」对 core_app 预测槽部分交付：预测体与槽实体改为二维（组件 7 x、8 vx、11 y、12 vy），`--prediction-interest-radius N` 按每轴 u32 环距离的平方和 `dx² + dy² <= N²` 裁剪（u64 整数），publication 与可靠日志路径都生效，进入与离开以 delta 应用。core_app 有意不接 `break_aoi` 网格：8 个槽逐对比较即可，`break_aoi` 的 f32 坐标在 u32 环上超过 2^24 后失去精度且无法表达回绕；网格仍是实体多、有空间语义的宿主的接入路径。详细记录见 `docs/design/core_app_integration.md` 与 `docs/design/runtime_world_aoi_integration.md` 同日补充。旧条目保留原文。

仍未交付：三维、按身份的裁剪范围、固定诊断对象的裁剪、关卡多用户 simulation、物理角色、跨进程身份目录、匿名模式。本提交自身的远端工作流结果不在此预写。

## 补充（2026-11-30）：关卡多用户 simulation 与物理角色已交付（--level-users）

上文多次列为未交付的「关卡多用户 simulation」与「物理角色」现由 `core_app --world-replication --prediction --level-users` 交付：每个已认证连接在权威关卡 simulation 中拥有一个 `CharacterController` 物理角色，由该连接的预测输入驱动（`strafe = ax/8`、`forward = ay/8`），位置经 World 槽实体组件 13..16 对所有连接发布。联网输入经有界、校验、可记录的意图通道进入 simulation，`--level-users-record` / `--level-users-replay` 使联网运行可离线逐行重放。设计见 `docs/superpowers/specs/2026-11-30-core-app-level-users-design.md`，实现记录见 `docs/design/core_app_integration.md` 同日补充。

仍未交付：客户端对物理角色的预测与校正、远端用户与关卡玩法对象（区域、物品、载具、chaser）的交互、用户间碰撞、远端用户的渲染与存档、按物理位置的 AOI 裁剪、三维预测体、跨进程身份目录、匿名模式。旧条目保留原文。

## 补充（2026-11-30）：匿名模式已交付

「匿名模式（不向其他连接公开 `key_id` 的选项）」由 `--prediction-anonymous` 交付：预测槽实体不再携带组件 10，任何连接都读不到设备 `key_id`；认证与 `session_ids` 不变。实现与验证见 `docs/design/core_app_integration.md` 同日补充。按连接选择性公开 `key_id`（只对自己的槽可见）未交付，需要视图层的组件级重写。旧条目保留原文。

## 补充（2026-11-30）：按物理位置的 AOI 裁剪已交付

`--level-user-interest-radius M` 按 level users 的物理位置（组件 13、15，xz 平面）与 live 状态裁剪每个连接可见的槽实体，与 `--prediction-interest-radius` 可叠加（逻辑与）。详见 `docs/design/core_app_integration.md` 同日补充。另：大记录重放测试的 tick 数由 520 降为 514，仍为 8 槽 × 513 tick = 4104 条，刚好超过旧 4096 条上限，减轻 QEMU 套件时间压力。

## 补充（2026-11-30）：跨进程身份目录已交付（进程内）

「跨进程身份目录」与「槽号不按 `key_id` 固定」现由身份目录与槽迁移交付：同一设备重连时回到原槽（目录槽空闲时），预测体、level users 角色与 World 组件随之连续。目录保存在进程内存中，进程重启后失效；跨服务端实例的目录共享与磁盘持久化仍未交付。详见 `docs/design/core_app_integration.md` 同日补充。旧条目保留原文。

## 补充（2026-11-30）：按身份组的裁剪已交付

「按身份或按组的裁剪范围」由 `--prediction-interest-same-group` 交付：按 `key_id` 前 4 字节划组，不同组的槽实体互不发布，与半径规则叠加。详见 `docs/design/core_app_integration.md` 同日补充。旧条目保留原文。

## 补充（2026-11-30）：身份目录可持久化

`--identity-directory-file PATH` 把身份目录原子写入磁盘并在启动时读回，跨服务端重启保持「同一设备同一槽」。多服务端实例共享同一目录仍未交付（需要目录服务或共享存储协议）。详见 `docs/design/core_app_integration.md` 同日补充。

## 补充（2026-11-30）：三维预测体已交付

预测体状态 24 字节、输入 12 字节，组件 17/18 携带 z 与 vz，可见范围按三维环距离裁剪。见 `docs/design/core_app_integration.md` 同日补充。至此「多维位置」完整交付；`break_aoi` 网格在 core_app 中的接线仍不适用（8 槽、f32 精度与 u32 环），多服务端实例共享身份目录仍未交付。


## 补充（2026-12-01）：只关闭本地共享文件系统的多实例偏好目录

`--identity-directory-shared-file` 已交付后，上文“多服务端实例共享同一目录仍未交付”的结论只在以下精确范围内关闭：**同一本地共享文件系统上的协作 core_app 实例，可以通过稳定 sidecar 锁、锁内重读、不可变记录和原子 rename 共享“设备 key_id → 偏好槽”**。真实 Linux TLS + AUTH v2 + World 场景（两个 core_app 实例先后运行、共享同一文件，另有独立写者进程并发持锁或写入；两个 core_app 进程并未同时运行争锁）已验证偏好被占用时不抢占、异步关闭完成后迁移，以及锁忙、打开失败、损坏刷新和独立写入后的恢复。默认关闭和原单实例目录不受此结论影响。

这项交付**不关闭**以下能力缺口：

1. **跨机器 TLS 目录服务**：仍需独立设计请求协议、认证与授权、服务发现、租约、重连防护、容量、恢复和可用性。当前文件没有 MAC/签名，网络文件系统语义未验收，不能把本地路径直接当成跨机器服务。
2. **跨实例状态交接**：共享记录不是连接租约或全局占用证明。`net_slot_move` 只迁移单进程内的连接/World 状态，不交接其他实例的 World、物理、预测、会话或 admission 状态；跨实例连接所有权与状态迁移仍未实现。
3. **历史身份回收**：记录只新增，不因离线、断开或迁移删除；1024 条容量用尽是 OVERLOAD，不是自动回收。实例世代、revision、tombstone、离线过期、吊销联动和历史偏好清理策略均未交付。

因此，早期条目中的广义“跨进程/跨实例身份目录”不得整体标成完成；本次关闭项始终限定为本地文件系统多实例偏好共享。Windows 原生多写者、OS lock fault 与真实 TLS 证据缺口，以及真实 core_app/Lua 的 TSan 进程限制保持不变。


## 补充（2026-12-03）：只关闭“跨机器单写者不可变偏好目录”的实现切片

Tasks 1–10 已交付独立 mTLS 单写者目录、四消息协议、POSIX confirmed/pending 持久化与恢复、非阻塞客户端、base+overlay 缓存、default-off core_app 接线，以及本机独立进程 remote/recovery/concurrent 验证。因此，上文“跨机器 TLS 目录服务仍未交付”的结论只在 **“跨机器单写者不可变偏好目录”的代码与本地测试实现切片** 上关闭。

这不是物理跨机器验收完成声明：macOS 与 Windows 的后续 SSH 检查均在命令执行前以 255/connection-closed 结束，未传输 archive，未执行远端构建、测试或进程；两个物理 Fedora↔macOS 方向、macOS 原生和 Windows 原生/client-to-POSIX 均为 **NOT RUN**。`f10a53b1` 只增加 macOS CI 覆盖源，实际 CI run ID/结果仍为 PENDING。不得把 Fedora loopback、故障注入、源码评审或 CI 配置写成真实跨机器通过。

以下能力继续作为开放项或明确非目标，不因本切片而关闭：

1. **服务发现、多副本与故障转移**：动态发现、选主、复制、跨地域部署、备份回滚和灾难恢复仍未交付；目录仍是单点。
2. **活跃连接 lease 与 fencing**：偏好记录不证明在线或槽占用，不提供全局槽独占、实例世代、连接所有权、强制单实例登录或跨机器 fencing。
3. **历史回收与授权收窄**：没有 tombstone、自动过期、历史偏好清理、吊销联动或逐设备目录写授权；1024 条容量耗尽仍不是回收机制。
4. **跨实例状态交接**：不在实例间交接 World、物理、预测、输入队列、session 或 admission 状态；`net_slot_move` 仍只迁移单进程状态。
5. **客户端物理预测**：客户端双 World/表现 World 聚合、物理角色预测与校正及远端实体表现接线不因偏好目录交付而完成。
6. **Windows 强持久化服务端**：Windows rename-after-unknown、fsync/锁与断电语义仍未实现或验收；规划中的 Windows 原生客户端证据也不能替代该服务端能力。

本项不表示更大的跨实例 World、权威模拟、物理预测或高可用引擎已经完成。默认关闭时既有单实例、本地共享目录、设备 TLS+AUTH v2、World 与槽迁移保持兼容；最终本地矩阵和未执行平台的准确边界分别见 `docs/Implementation_Status.md`、`docs/testing/cross_platform_matrix.md` 同日记录。

## 附录：阶段 1 原始判断（2026-10，已过时）

以下是 2026-10 阶段 1 的原文，保留作历史记录。其中多数“Break 现状”和“缺口”已被后续交付推翻，当前状态以前文“17 个模块”一节为准；各节的“外部证据”仍是本文对外部引擎的唯一引用来源。原文第 5 条“本阶段只创建缺口文档”指当时的阶段 1。


### 原 1. 模块系统

- **Break 现状：已具基础 / 正式 runtime。** `docs/Architecture_Overview.md` 描述 `engine/`、`framework/`、`empty/` 的分层；`framework/interface/` 与 `framework/common/` 提供 `RuntimeModuleInterface`、`BaseApplication` 的 Init/Tick/DeInit 生命周期。架构还明确目录隔离、头文件接口和 CMake 单后端链接边界。
- **外部证据：** CryENGINE 的模块化 DLL 由 [`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md#L24) 直接记载；BW191 的客户端/服务端独立进程由 [`docs/BW191_Architecture.md`](../BW191_Architecture.md#L52) 记载；Unreal 的 `FModuleManager`/插件加载见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L34) 和第 24、25 章。具体版本级模块热替换、卸载保证和部署策略：**资料不足**。
- **缺口、影响与后续：** Break 没有被证据覆盖的统一插件目录、模块依赖解析、运行时热卸载/热替换和产品发行打包闭环。后续阶段建议先定义模块 manifest、依赖拓扑、加载相位和失败回滚，再连接 framework 与 editor/tooling。

### 原 2. ECS / 实体

- **Break 现状：已具基础；focused/test-only。** `engine/src/ecs/` 有 ECS；`world_snapshot.*`、`world_delta.*`、`replication_schema.*` 的 snapshot、delta、schema 和 generation 证据见 [`docs/Implementation_Status.md`](../Implementation_Status.md#L32) 与 [`docs/Architecture_Overview.md`](../Architecture_Overview.md#L482)。这些 snapshot/schema/delta/AoI/replication focused sources 当前直接编入测试 target，不在正式 `engine` static library。
- **外部证据：** CryENGINE 的 `CryEntitySystem` 组件实体见 [`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md#L139)；BW191 的 entity manager/type 和 BaseApp 实体见 [`docs/BW191_Architecture.md`](../BW191_Architecture.md#L39)；Unreal 的 UObject/Actor/组件见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L19)。跨引擎 ECS 数据布局、反射和迁移细节：**资料不足**。
- **缺口、影响与后续：** Break 缺正式 runtime 的实体世界接入、schema negotiation、持久化/编辑器反射和 logic-facing API。后续阶段建议把 focused sources 纳入受控 runtime target，补实体生命周期、组件注册 ABI、序列化版本和真实 session/replication 链路。

### 原 3. 世界 / 场景

- **Break 现状：已具基础。** [`docs/Architecture_Overview.md`](../Architecture_Overview.md#L133-L136) 将 ECS、Asset、Renderer 列为核心模块；RHI、相机、剔除、地形、水体和后处理在 renderer 目录中有架构定位。当前 snapshot/AoI 只证明确定性数据和可见性范围切片，不证明完整可编辑 world/scene runtime。
- **外部证据：** CryENGINE 的 3D 场景、sector、地形、遮挡裁剪在 [`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md#L47)；BW191 的 chunk/cell 空间模型在 [`docs/BW191_Architecture.md`](../BW191_Architecture.md#L110)；Unreal 的 `UWorld`、Actor 和 World Partition 见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L20-L21)。三者的完整场景编辑、保存和跨版本迁移闭环：**资料不足**。
- **缺口、影响与后续：** Break 缺少被证实的场景资产编排、层级/关卡实例、世界保存与编辑器 round-trip。后续阶段建议先确定 world ownership、场景序列化格式、加载事务和运行时场景变更边界，再接流式系统。

### 原 4. 任务

- **Break 现状：已具基础 / 正式 runtime。** `engine/src/task/task.h` 定义 `TaskSystem`；架构文档说明 worker、外部提交和 `task_wait` 的线程约束（[`docs/Architecture_Overview.md`](../Architecture_Overview.md#L438-L440)）。
- **外部证据：** Unreal 的 TaskGraph/UE Tasks 在 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L19) 和第 26 章有索引；CryENGINE、BW191 在当前参考资料中没有可核验的任务调度 API/调度策略：**资料不足**。
- **缺口、影响与后续：** Break 尚无证据覆盖优先级、取消、跨帧 continuation、任务图可视化和产品级工作窃取调优。后续建议补 task ownership/cancellation、fence/continuation 契约，以及诊断导出；不得把现有线程池基础误报为完整作业系统。

### 原 5. 线程 / 消息

- **Break 现状：已具基础；网络消息为 focused/test-only。** Task worker 与主线程边界见 `engine/src/task/task.h`；Session/adapter 的消息 view/copy、队列和 close watermark 见 [`docs/Architecture_Overview.md`](../Architecture_Overview.md#L442-L480)。网络线程不直接访问 LogicThread、ECS、Lua、UI 或 RHI。
- **外部证据：** Unreal 的线程、队列、消息、委托专题见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L42-L47)；CryENGINE/BW191 的通用消息总线、跨进程事件和线程模型：**资料不足**。
- **缺口、影响与后续：** Break 缺统一 engine-wide event bus、跨线程取消/背压策略和可观测的消息拓扑。后续建议制定消息所有权、序列化、队列容量、优先级与关停协议，并把 network/session 的局部队列接入统一诊断，而不是直接扩大共享状态。

### 原 6. 网络

- **Break 现状：focused/test-only。** `engine/src/network/break_net_{adapter,message,protocol}.{h,c}` 与 `break_net` 仅在 `ENGINE_BUILD_TESTS=ON && BREAK_ENABLE_SNOWFLAKE=ON` 时生成；真实 loopback 覆盖 inbound/outbound/close，Session 有 18-byte envelope，但 `engine_demo`/`dxx_break` 不链接它。证据见 [`docs/Implementation_Status.md`](../Implementation_Status.md#L50-L55)。
- **外部证据：** CryENGINE 有 CryNetwork、RMI、同步、预测/回滚的仓库参考描述，见 [`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md#L147-L153)；BW191 有 LoginApp/BaseApp/CellApp、服务端连接和过滤器，见 [`docs/BW191_Architecture.md`](../BW191_Architecture.md#L52-L107)；Unreal NetDriver/Iris/复制见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L27)。具体可靠性、部署规模和运营工具：**资料不足**。
- **缺口、影响与后续：** Break 缺正式 socket/session 接线、认证后端、重连、预测/回滚、schema negotiation、超时/eviction scheduler、加密认证和服务端集群。后续建议先把 adapter 从 test-only 提升为显式 runtime 组件，再按认证、可靠传输、复制和服务端部署分阶段验收。

### 原 7. UI / 输入

- **Break 现状：正式 runtime（边界明确）。** `engine/src/ui/`、`engine/src/platform/` 提供 debug UI、字体、窗口、键鼠/手柄输入；2.0.0 起 Linux 仅使用 Wayland，另有 Win32、Cocoa 和输入能力（[`docs/Architecture_Overview.md`](../Architecture_Overview.md#L125-L142)、[`docs/Architecture_Overview.md`](../Architecture_Overview.md#L428-L436)）。
- **外部证据：** CryInput/CryFont 见 [`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md#L163-L172)；BW191 的 GUI、输入和客户端脚本见 [`docs/BW191_Architecture.md`](../BW191_Architecture.md#L35-L50)；Unreal Slate/UMG/Input/IME 见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L26)。完整 UI 编辑器、无障碍和输入重映射产品能力：**资料不足**。
- **缺口、影响与后续：** Break 的证据集中在 debug/UI 与平台输入，不足以证明完整 retained-mode UI、复杂文本、焦点/无障碍、输入配置资产和 UI 编辑器。后续建议先抽离正式 UI runtime 与 debug UI 的边界，再补布局/文本/焦点/输入映射的可部署契约。

### 原 8. 渲染 / RHI

- **Break 现状：正式 runtime。** `engine/src/rhi/` 的 compile-time single backend 模型、Vulkan/Metal/D3D12/OpenGL/headless 边界和 capability contract 见 [`docs/Architecture_Overview.md`](../Architecture_Overview.md#L125-L135)、[`docs/Architecture_Overview.md`](../Architecture_Overview.md#L243-L295)。D3D12 仍有 MRT MSAA、cubemap FBO 等明确限制；Implementation Status 记录了 focused/WARP 和 GPU/runtime 证据及未实现项（[`docs/Implementation_Status.md`](../Implementation_Status.md#L57-L64)、[`docs/Implementation_Status.md`](../Implementation_Status.md#L107-L123)）。
- **外部证据：** CryENGINE RenderDLL/D3D9/NULL 与后处理见 [`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md#L69-L87)；BW191 客户端渲染能力只有概览级说明；Unreal RHI、RenderCore/RDG、Renderer 和 shader/DDC 见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L22-L25)。BW191 的后端细节与跨平台性能等级：**资料不足**。
- **缺口、影响与后续：** Break 缺产品级渲染资产/shader 编译与缓存、完整 render graph、跨后端 feature parity、GPU crash recovery 和全平台 benchmark gate。后续建议优先收口后端能力矩阵、render-pass/资源生命周期和 shader pipeline cache，再扩展高级 renderer；不可将 headless 或 focused 像素测试等同于全部产品渲染能力。

### 原 9. 物理

- **Break 现状：已具基础；产品级未实现。** `engine/src/physics/` 在架构核心模块表中存在并声明刚体/角色控制方向（[`docs/Architecture_Overview.md`](../Architecture_Overview.md#L136-L139)），但当前状态文档没有足以证明完整 solver、车辆、布料、破坏和正式 logic 集成的统一 runtime 收据。
- **外部证据：** CryPhysics 明确列出刚体、碰撞、角色、载具、布料、破坏，见 [`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md#L129-L137)；Unreal Chaos 见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L28)；BW191 的物理源码绑定有概览记录，完整 solver 能力：**资料不足**。
- **缺口、影响与后续：** Break 缺被验证的确定性/并行 solver、角色/车辆（碰撞过滤已交付，见上文物理条目）、布料破坏、回放和网络同步。后续建议先定义 physics world ownership、固定步长、查询/事件 API 和 snapshot 边界，再按功能增加 solver 与工具。

### 原 10. 音频

- **Break 现状：已具基础；产品级未实现。** `engine/src/audio/` 与 miniaudio 依赖在 [`docs/Architecture_Overview.md`](../Architecture_Overview.md#L139-L140)、[`docs/Architecture_Overview.md`](../Architecture_Overview.md#L221-L233) 可见；当前证据未证明完整 mixer、空间音频、资源热加载、音频线程和发行级设备恢复。
- **外部证据：** CrySoundSystem 有音频播放/3D 音效概览，见 [`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md#L163-L172)；BW191 有 FantasyDemo 音频资源和 FMOD runtime 目录，见 [`docs/BW191_Architecture.md`](../BW191_Architecture.md#L22-L30)、[`docs/BW191_Architecture.md`](../BW191_Architecture.md#L159-L162)；Unreal AudioDevice/Mixer/MetaSound 见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L30)。具体能力等级和混音拓扑：**资料不足**。
- **缺口、影响与后续：** Break 缺音频资产管线、bus/mixer、3D attenuation、设备热插拔、录制/混音诊断和网络语音。后续建议先固化 audio thread/command ownership 与设备错误恢复，再接资源、空间化和工具。

### 原 11. 资产 / 热重载

- **Break 现状：已具基础。** `engine/src/asset/` 的 asset、hotreload、vfs 在 [`docs/Architecture_Overview.md`](../Architecture_Overview.md#L133-L135) 列出；平台 filewatch 与 shader/资源热重载方向见 [`docs/Architecture_Overview.md`](../Architecture_Overview.md#L428-L436)、[`docs/Architecture_Overview.md`](../Architecture_Overview.md#L204-L217)。
- **外部证据：** CryENGINE 有 CGF/MeshCompiler 和资源编译器目录，见 [`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md#L47-L67)；BW191 有 res、doc_watcher、内容工具，见 [`docs/BW191_Architecture.md`](../BW191_Architecture.md#L110-L123)、[`docs/BW191_Architecture.md`](../BW191_Architecture.md#L175-L190)；Unreal AssetRegistry/Cook/Pak/IoStore/DDC 见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L36-L37)。
- **缺口、影响与后续：** Break 缺完整导入器、依赖图、派生数据缓存、cook/package、版本化资产格式和编辑器 round-trip。后续建议从 VFS/asset identity/异步 IO 契约开始，随后建设 importer、缓存、打包和热重载失效策略；当前不能把 filewatch 视为完整资产管线。

### 原 12. 编辑器

- **Break 现状：产品级未实现。** `framework/` 与 demo/工具提供应用骨架，但 [`docs/Architecture_Overview.md`](../Architecture_Overview.md#L542-L548) 仍将编辑器/设计工具列为待创建文档，当前状态没有正式 level/content editor runtime 证据。
- **外部证据：** CryENGINE Sandbox/工具集在参考资料中仅以目录和架构定位出现；BW191 有 content tools reference、运行工具和 FantasyDemo；Unreal UnrealEd/LevelEditor/ContentBrowser/事务见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L38)。具体编辑器能力、可扩展 API 和版本：CryENGINE/BW191 **资料不足**（仅有仓库概览）。
- **缺口、影响与后续：** Break 缺场景编辑、属性检查、资源浏览、撤销/事务、PIE/预览、工具插件和内容验证。后续建议以资产/场景 round-trip 为第一阶段验收，不应先做孤立 UI 外壳。
- **2026-10-30 补充：** 场景编辑器已作为可选目标交付（`break_editor` + `editor`）：文档模型与撤销/重做、BSCN 场景存取、组件注册表、outliner/inspector、3D viewport + gizmo + 相机聚焦、asset browser 与热加载、profiler/network/render 诊断面板、Lua console（带指令与 64 MiB 内存预算）、命令面板、I18N 与 CLion 风格主题，见 [`docs/design/editor_phase1.md`](../design/editor_phase1.md) 及 `docs/design/editor_*.md`。仍缺：PIE、多选、插件系统、场景保真渲染。

### 原 13. 诊断 / 远程调试

- **Break 现状：已具基础 / 正式 runtime（局部）。** Core 包含 log、profiler、assert；架构文档记载 profiler provenance/chrome trace sidecar（[`docs/Architecture_Overview.md`](../Architecture_Overview.md#L270-L272)），Implementation Status 还记录 sanitizer、CTest 和各后端证据边界。远程调试协议与统一 Insights 类工具未见正式 runtime 证据。
- **外部证据：** CrySystem 有 CVar、调试/性能分析概览，见 [`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md#L215-L223)；BW191 有 watcher、message_logger、运维工具，见 [`docs/BW191_Architecture.md`](../BW191_Architecture.md#L70-L79)；Unreal Trace/Insights/Stats/Automation 与远程控制见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L39-L47)。跨引擎远程协议的部署细节：**资料不足**。
- **缺口、影响与后续：** Break 缺统一 trace schema、远程 console/inspector、线上采集权限和跨线程/网络关联 ID。后续建议先统一事件、时间戳、线程和 provenance schema，再提供本地导出与受控远程通道。
- **2026-10-30 补充（阶段 1 之后的交付）：** 编辑器 remote session（TLS + PSK 认证、服务端关闭与认证 deadline、network 面板含会话计数与 `rate_limited`）、render debugger 面板、profiler 面板已交付，见 [`docs/design/editor_remote.md`](../design/editor_remote.md)、[`docs/design/editor_render_debugger.md`](../design/editor_render_debugger.md)。仍缺：统一 trace schema、跨线程/网络关联 ID、生产部署的远程通道。

### 原 14. 崩溃上传

- **Break 现状：产品级未实现。** 当前证据覆盖 assert/log/profiler、ASan/UBSan/TSan 与测试日志，但没有崩溃捕获、minidump、符号服务器、脱敏或上传服务的正式 runtime 证据。
- **外部证据：** Unreal 诊断章节包含崩溃相关方向，见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L39-L40)；CryENGINE/BW191 的崩溃收集、上传、保留和隐私策略：**资料不足**。
- **缺口、影响与后续：** 缺口会使现场崩溃难以归因，也无法形成版本/平台/符号关联。后续建议先实现本地 crash envelope、线程/构建/GPU provenance 和符号化，再独立设计上传、重试、脱敏、限流与删除政策；不应把测试 sanitizer 报告称为崩溃上传能力。
- **2026-10-30 补充：** 客户端半侧已交付（`break_crash`：async-signal-safe 捕获、`break-crash-v1` 记录、有界 spool、脱敏、调用方提供的上传回调与重试策略），见 [`docs/design/crash_reporting.md`](../design/crash_reporting.md)。仍缺：真实上传传输、服务端符号化、聚类与回归统计。

### 原 15. 在线更新

- **Break 现状：产品级未实现。** `docs/Implementation_Status.md` 明确将 online update 列为未实现边界（例如网络/session 与 ECS 集成限制，见 [`docs/Implementation_Status.md`](../Implementation_Status.md#L30-L38)、[`docs/Implementation_Status.md`](../Implementation_Status.md#L46-L48)）；未发现正式 patch/manifest/回滚服务链路。
- **外部证据：** Unreal 的 BuildGraph/UAT、Cook/Package/IoStore 可作为构建和分发相关参考，见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L35-L37)，但不自动证明在线更新；CryENGINE/BW191 的在线更新协议、签名和回滚：**资料不足**。
- **缺口、影响与后续：** 缺 manifest、差分包、签名验证、原子切换、失败回滚、版本兼容和 CDN/服务端运维。后续建议先定义内容版本与兼容矩阵，再实现离线可重复 apply/rollback，最后接在线服务；不得由 asset hot reload 推断为在线更新。
- **2026-10-30 补充：** 客户端离线机制已交付（`break_update`：签名 manifest、内容寻址分块、断点续传、A/B 槽、原子激活、确认启动与回滚、渠道策略、灰度分桶客户端半侧），见 [`docs/design/update_client.md`](../design/update_client.md)。仍缺：真实 HTTP/TLS 传输、更新服务端、离线签名工具与密钥生命周期。

### 原 16. 安全 / 反作弊

- **Break 现状：产品级未实现。** Session 有 envelope 校验、长度/版本/序列检查；fragment checksum 是完整性校验而非加密认证，Implementation Status 明确将 cryptographic authentication、security integration 列为未实现边界（[`docs/Implementation_Status.md`](../Implementation_Status.md#L36-L38)、[`docs/Implementation_Status.md`](../Implementation_Status.md#L46-L48)）。
- **外部证据：** 现有 CryENGINE、BW191、UE5.8.3 参考资料未提供足以核验的完整反作弊、密钥生命周期、服务器权威安全模型或发行安全方案：**资料不足**。
- **缺口、影响与后续：** Break 缺认证/授权、密钥轮换、传输和存储保护、反篡改、服务器权威校验、审计与隐私边界。后续建议先做 threat model 与 trust boundary，再定义加密认证、重放防护、权限和审计；不能把 magic/length/checksum 校验升级为安全能力。
- **2026-10-30 补充：** 已交付：威胁模型（[`docs/design/security_threat_model.md`](../design/security_threat_model.md)）、`break_crypto`（OpenSSL EVP 封装，零自造密码学）、TLS 传输与 mTLS、CHALLENGE/AUTH-v2 HMAC 会话认证、握手级重放论证、admission 限速、每连接消息/字节限速（`break_session_manager_set_message_rate`，默认关闭）、应用消息防重放窗口库（`break_replay_window`，流式传输上已决定不接入：重连重放已被握手 nonce 阻断，连接内由严格递增序号阻断；留给将来的数据报 / 逐消息 AEAD 通道，采用 epoch+64 位计数方案，见 [`docs/design/transport_security.md`](../design/transport_security.md) §3 的 2026-10-30 决策）。仍缺：服务器权威实现、客户端反篡改（仅成本模型文档）、凭证 provisioning/轮换/吊销。

### 原 17. 大世界 / 流式

- **Break 现状：focused/test-only；产品级未实现。** `break_aoi.*` 有空间网格、Witness、owner/dormant/relevancy、hysteresis 和确定性 enter/stay/leave；`break_replication.*` 有 Real/Ghost 与带宽预算，但 focused sources 不在正式 `engine` static library，且 distributed Cell service、timeout/eviction、正式 session integration 未实现。证据见 [`docs/Architecture_Overview.md`](../Architecture_Overview.md#L482-L506)。
- **外部证据：** BW191 的 CellApp 分区、chunk portal 和分布式空间是直接可见的参考，见 [`docs/BW191_Architecture.md`](../BW191_Architecture.md#L52-L107)、[`docs/BW191_Architecture.md`](../BW191_Architecture.md#L110-L123)； CryENGINE sector/场景管理见 [`docs/CryENGINE_Architecture.md`](../CryENGINE_Architecture.md#L47-L67)；Unreal World Partition/LevelStreaming/DataLayer 见 [`docs/ue5.8.3/README.md`](../ue5.8.3/README.md#L20-L21)。具体容量、迁移和线上 SLA：**资料不足**。
- **缺口、影响与后续：** Break 缺世界分区服务、持久化、跨分区 authority handoff、流式 IO/优先级、客户端预测/回滚和大世界工具链。后续建议先把 AoI 与正式网络/session 接上，再定义 cell ownership、迁移事务、持久化和可观测性；当前 AoI 不能称为完整大世界系统。

### 原比较边界

1. **比较的是能力边界，不是代码量。** CryENGINE/BW191 的架构文档是仓库内参考资料，Unreal 资料是 UE5.8.3 源码抽取导航；它们不能证明所有发行版、平台或线上服务能力。
2. **局部 API 不等于产品能力。** Break 的 ECS/replication/AoI/fragment 与 Snowflake adapter 有明确 focused 证据，但 source/target 边界仍决定其不是正式 runtime；同理 RHI contract test 不等于所有后端 feature parity。
3. **文档、编译、focused、runtime 分开。** `docs/Architecture_Overview.md` 的架构定位、源码存在、编译成功、headless/focused 测试、native-surface/GPU runtime 和 benchmark-comparable 是不同证据等级，不能互换。
4. **外部未知不补齐。** 对 CryENGINE、BW191、Unreal 未在现有参考资料中直接确认的模块、版本、平台、服务或安全性质，保持“资料不足”；本文件不根据产品声誉或名称推断实现。
5. **范围限制。** 本阶段只创建缺口文档；不改变源码、CMake、测试或其他文档，也不把后续建议写成当前交付。

- **动画遮罩追加（2026-12-10）**：`AnimationLayer` 新增八层各自的固定 128 项启用数组及 `anim_layer_set_joint_enabled`/`anim_layer_joint_enabled`，默认全 1，显式 0 可禁用 0–127 任意关节；与旧 64 位 `bone_mask` 的兼容组合已接入真实混合。`test_animation` 45/45、相关 CTest 8/8，实际变异均判红后恢复。只关闭原“0–63 之外不能逐骨选择”的缺口；完整 Cry virtual-layer 体系、参考动态差分、实体平台与真实 GPU 验收仍未完成。


## 补充（2026-12-10）：只关闭匀速点弹丸这一缺口

原“projectile 弹道未交付”不再无限定成立。`break_kernel_projectile`、认证 Session 的延迟事件、`core_app --combat-projectile` 和真实独立客户端回路已覆盖匀速单点弹丸的速度继承、整段扫掠、Actor 伤害/死亡、普通遮挡、寿命及容量/换代清理。证据与数字见 `docs/design/items_weapons.md`、`online_session_network.md`、`core_app_integration.md`。

本次进一步只收窄“距离衰减未交付”：可信武器配置和 core_app 两层生产配置已支持首次 Actor 碰撞的可移植 `sqrtf` 距离衰减、严格阈值、原始方向、`floorf`、最小伤害 5 及 Session 一致性，稳定契约为 `CRY-ACTION-PROJECTILE-DAMAGE-DROP-001`。衰减专用 loopback、CLI、MSVC fast-sqrt 和动态参考差分没有执行。

仍开放：完整 Cry 弹药/物理类型、重力/阻力、穿透、水面、反弹、爆炸、近战/散弹、弹丸实体及位置复制、客户端弹道预测、完整多人 Actor 分配、完整生产客户端、参考引擎动态差分、真实 GPU、实体平台和跨机验收。本项不关闭完整 CryENGINE parity。

## 补充（2026-12-10）：收窄衰减生产入口与专用回路缺口

`CRY-ACTION-PROJECTILE-DAMAGE-DROP-001` 现在除 source-derived、unit、Session 和真实 physics 外，还具有正式 CLI 与本机生产服务端/独立测试客户端的专用 Snowflake loopback。两个 CLI 严格解析并进入既有生产配置；drop=1000、minimum=0 的实测得到 accepted=21、DAMAGE=20、DEATH=1、health=0、delayed_hits=20、quiet_frames=1、protocol_errors=0，旧 projectile 报告未改。

这只关闭“衰减没有正式 CLI/专用 loopback 证据”的缺口，不把独立测试客户端称为完整生产客户端。弹丸实体/位置复制、客户端弹道预测、共享可变权威 World、完整弹药/物理类型、动态参考差分、真实 GPU、跨机和实体平台仍未完成，长期 CryENGINE parity 继续 active。

## 补充（2026-12-10）：弹丸复制仅有 focused 基础，不关闭生产缺口

新增 `CRY-NETWORK-PROJECTILE-SPAWN-001` 记录 BRPJ/v1 的 source-derived 字段与严格 codec/只读镜像。直接测试 10/10、全部 fuzz 36/36；独立 fuzz 参考模型直接解析原始字节并检查 canonical，容量/生命周期不变量另有确定性满槽探针。

该基础库切片当时没有生产链接方，也没有 Session、core_app 或生产客户端接线；后续 Session producer/publisher 与独立 receiver 已分别复用该库。它仍不关闭远端弹丸实体、可靠 spawn、位置/状态复制、共享可变权威 World 或客户端预测缺口。真实 loopback、动态参考、远端 CI、跨机和实体平台均不得预写。完整 CryENGINE parity 继续 active。


## 补充（2026-12-10）：只收窄 Session 生产与显式 outbound 缺口

新增 `CRY-NETWORK-PROJECTILE-SESSION-001`，保留而不是关闭上一节的 `CRY-NETWORK-PROJECTILE-SPAWN-001` focused-library 条目。当前 Session 可通过可选 typed 回调产生与 BRCE 共享事件高水位的 SPAWN/RETIRE，保证 SPAWN 先于 SHOT、有效 IMPACT 的 DAMAGE（以及致死时的 DEATH）先于 RETIRE，并以零扩展负载表达 IMPACT/BLOCKED/EXPIRED 退役；显式 publisher 可把 canonical BRPJ/v1 单播或广播到既有 Snowflake outbound queue，独立统计成功接受与发送失败。证据仅限 **source-derived + unit + Snowflake outbound queue**。

上节“没有生产链接方”已被当前 `BREAK_ENABLE_SNOWFLAKE=ON` 时 `break_combat` 链接 `break_projectile_replica` 的事实收窄；这只是 Session 编解码依赖。该 producer 切片时点的 core_app 仍未设置 `emit_projectile`，不会自动产生新流量，也没有因此获得 BRPJ 接收或客户端应用能力；当前显式 producer 与独立客户端真实接收见文末 2026-12-11 记录，不回溯提升本节证据。

该 producer 切片仍开放的内置 BRPJ receive handler、库级客户端 store 所有权/代切换和 handler 对端去重/应用，已由后续独立 `break_projectile_session` 补齐，见下节；正式 core_app/core_app_remote 的接收接线与宿主 store 生命周期仍开放。远端实体与表现、位置/物理复制、客户端预测及远端 Launch 也仍开放。queue 接受不是可靠送达、handler 接受或 peer application，不能据此关闭可靠远端出生缺口。Cry `PostRemoteSpawn()` 的 `Launch(m_initial_pos, m_initial_vel, m_initial_dir)` 实参顺序仍是后续 Launch 必须单独验证的约束。该 producer 切片时点的 BRPJ socket loopback、动态 Cry 参考、跨机、实体平台和 native/CI 证据均未取得；当前真实 BRPJ loopback 由文末新条目单独记录，不回溯升级本项。该 producer 切片的库级 sanitizer 与 **652 项 0 FAIL** 完整本地回归已实测；首轮验证提交 `1d2bb0b9b518ca434eb3315d160ab09500f050eb` 的三项最终 HEAD 合同通过并已推送。最终状态提交不预写自身 SHA，长期 CryENGINE parity 继续 active。


## 补充（2026-12-10）：只收窄独立 BRPJ 接收库缺口

新增 `CRY-NETWORK-PROJECTILE-RECEIVE-001`，保留 SPAWN 与 SESSION 条目。`break_projectile_session` 已是 Snowflake 条件下的独立生产源码库：每个对象拥有真实 store，在 borrowed `BreakSessionManager` 上注册 BRPJ handler，对一个已认证上游同步执行既有 canonical decoder 和 store apply。它关闭的是“没有任何库级接收 handler、store 所有权或对端事件应用”的旧缺口，不是 core_app 集成或远端实体能力。

生命周期与状态边界已经实现：终身一次成功 open；close 不重置镜像、统计或高水位且禁止 reopen；manager 先销毁/永久停止 dispatch，再由原 owner destroy receiver，非 owner destroy 不释放。const store 只允许既有 `get`/`active_count`，last_result/stats 暴露真实结果。OK、STALE、OVERLOAD 和其它失败分别映射为 spawned/retired、幂等 stale、overloaded+false、rejected+false；OVERLOAD 不覆盖旧槽，RETIRE 释放容量。失败保持镜像原子性，显式 rebaseline 清活跃槽和代内 projectile 高水位而保留 event 高水位。

真实 manager/store 测试分别证明 transport 相同 sequence 重放不到达 receiver、新 sequence 的旧/重复 event 为 STALE、handler decoder 拒绝为 INVALID/rejected、registry/phase 在 handler 前拒绝且不更新 receiver 统计。outbound queue 接受、handler 接受和 remote presentation 不得互换。最终报告为 receiver **10/10**、focused CTest **5/5**，既有 replica **10/10**；六项行为变异实际 RED 并精确恢复。证据仅限 **source-derived + unit + real Session/store handler**。

从生产接入分类看，接收库的生产源码已经存在，但没有 core_app/core_app_remote 宿主创建或管理它，因此不能写成这些正式宿主已具备弹丸接收。该 receiver 切片时点的 core_app 回调和 BRPJ socket loopback 也仍开放；后续 core_app producer 与独立测试客户端的真实回路见文末 2026-12-11 记录，不回溯提升本节证据。仍开放：正式 core_app/core_app_remote receiver/store 生命周期、可靠跨机远端出生、远端实体与表现、位置/物理复制、共享可变权威 World、客户端预测和远端 Launch。动态 Cry、native/CI、跨机和实体平台证据均未取得，长期 CryENGINE parity 继续 active。

本 receiver 的 focused **11/11**、全部 fuzz **36/36**、库级 sanitizer 和 **653 项 = 649 PASS + 4 SKIP + 0 FAIL** 的完整本地回归已实测。whole-branch 终审及 `c57ed542` 的 NULL stats 修复复审已完成，无开放发现；首轮验证提交 `ec8b0b650ab91fbea260fdf99e14e30d74463522` 的三项最终 HEAD 合同已通过并 fast-forward 推送；最终状态提交不预写自身 SHA。既有 producer 切片的 sanitizer、652 项和远端收据没有转记成新 receiver 的证据。


## 补充（2026-12-11）：只收窄 core_app BRPJ producer 与独立客户端真实回路缺口

新增 `CRY-NETWORK-PROJECTILE-LOOPBACK-001`，保留 SPAWN、SESSION、RECEIVE 的原始证据等级。实现提交 `a74da4b0a72ec5652987f12d3177037c1e056010` 让生产 core_app 仅在 projectile 模式配置 `emit_projectile/emit_projectile_user`，并显式调用既有 publisher；hitscan/default-off 不产生 BRPJ，新生产计数为零。`network_combat_stats` 现追加真实 Session 的 `projectile_events_sent/projectile_send_failed`。

独立 `test_core_app_net_client` 的两条 projectile 场景使用真实 TLS/AUTH-v2 socket envelope、实际 welcome session id 和真实 manager/receiver/store。它在真实初始快照/健康后完成本地 manager 适配，再把 socket payload 借给同步 manager 调用；不直接 apply store。该适配不是完整生产客户端 transport，也不表示 core_app/core_app_remote 已接入 receiver 生命周期。

真实断言覆盖 SPAWN 字段与保存请求、BRPJ/BRCE 共享高水位、SHOT transaction、RETIRE IMPACT、重复请求和最终空镜像。普通回路实测 accepted=16、spawned=16、retired=16、BRPJ sent=32、failed=0、active=0；drop 为 accepted=21、spawned=21、retired=21、BRPJ sent=42、failed=0、active=0。两者 stale/rejected/overloaded/protocol_errors 均为零，旧 combat/damage/death/duplicate/offline 断言保持。主实现 focused **9/9 PASS（23.22 秒）**，controller 独立复验 **9/9 PASS（22.89 秒）**；省略回调和跳过 RETIRE 的生产变异均 RED，精确恢复后 GREEN。本切片没有新增 receiver 换代场景。

因此只关闭“core_app 没有显式 BRPJ producer、独立客户端没有真实 socket→manager→receiver/store 证据”这一限定缺口，证据为 **source-derived + unit + real production-server/independent-client loopback**。仍缺完整生产客户端、远端实体/表现、位置/物理复制、预测、应用层 ACK/重试、远端 Launch、动态 Cry、跨机和实体平台。没有新增 CTest。whole-branch 终审发现的 RETIRE 前置顺序与 hitscan 计数漏洞已由 `bd6ba271` 修复并通过 scoped 复审，无开放发现。本切片 focused **12/12**、全部 fuzz **36/36**、真实回路 ASan+UBSan/LSan **8/8**、完整本地回归 **653 项 = 649 PASS + 4 SKIP + 0 FAIL** 均已实测；首轮验证提交 `aafc1ba113495a783349663e978b49e0938c8c1e` 的三项最终 HEAD 合同已通过并 fast-forward 推送；最终状态提交不预写自身 SHA。前序 receiver 的 653 项没有转记为本切片证据。


## 补充（2026-12-11）：只收窄独立 BRPJ 客户端的换代/重连生命周期缺口

新增 `CRY-NETWORK-PROJECTILE-LIFECYCLE-001`，保留 SPAWN、SESSION、RECEIVE、LOOPBACK 的原始证据等级。实现提交 `949f408f3870cfefa07ecad950f3bb9a846e5077` 和 `07057c8ae93d0c2247280784d46aaa2db5b50567` 新增 `test_core_app_network_combat_projectile_lifecycle`、专用 scenario 与 `combat-projectile-lifecycle` 独立客户端模式；真实 core_app TLS/AUTH-v2 回路不变，正式 core_app/core_app_remote 仍没有 projectile receiver 宿主生命周期。

snapshot 在 decode/shape 成功且 level 变化时于替换前 rebaseline，同 level 不调用；store 清活跃槽与代内 projectile 高水位而保留 event 高水位。scenario 保留 tick 500，只有原序列完成/active=0 后才换级并等待 25 个 fixture frames。实际重连先关闭 socket，再恰好一次累计 spawned/retired base、清 request/spawn 有效标志并按 manager→receiver 销毁；fresh snapshot/health 与不同非零 welcome session 是创建新对象的必要条件。一次性 open 对象不复用，成功总数使用 base+current，失败诊断不再包装。

request sequence 在新代/重连后为 **17→18**；代内 projectile id 和 BRCE SHOT transaction 源自新 kernel 的 `shot.fire.sequence`，为 **1→2**，不能视为请求去重序号。真实 Linux loopback 得到 accepted=18、duplicates=1、damage/death=17/1、health=86、dead=0、delayed/quiet=17/1、spawned/retired=18/18、active/stale/rejected/overloaded/protocol_errors=0、rebaselines/initializations=1/2；服务端 accepted/launched/impacted=18/18/18、BRCE/BRPJ sent=36/36，指定失败计数全为 0，两个真实 welcome/session 不同且非零。

首次真实新代 STALE RED 仅由 implementer 观察到，原始 STALE 行未保留。parent 另以 CI selection、no-rebaseline、retained-old-receiver 受控变异取得 RED 并恢复 GREEN，原始日志仅在 `build-baseline/projectile-lifecycle-tdd/` 本机构建目录。implementer 报告计划精确 regex **11/11 PASS**，parent 生命周期 **1/1 PASS**；规格/质量评审在 Minor 修正后为 **SPEC PASS**/**QUALITY PASS**。这些不是完整门禁收据。

因此只关闭“独立真实 socket 客户端没有换级 rebaseline 与新连接新 receiver 证据”的限定缺口，证据为 **source-derived + unit/focused CTest + real production-server/independent-client Linux loopback**。macOS Snowflake 的 **32** 项只是 workflow 注册配置，远端未运行；parent 已实测 focused **13/13 PASS（24.00 秒）**、全部 fuzz **36/36 PASS（6.61 秒）**、ASan+UBSan/LSan **9/9 PASS（23.78 秒）**、TSan 直接 receiver/Session/replica **10/10、35/35、10/10**，no-tests `core_app` 构建通过；未过滤 CTest 实测 **654 项 = 650 PASS + 4 SKIP + 0 FAIL（375.29 秒）**，仓库合同 **3/3 PASS（3.51 秒）**；验证提交 `7193ac3d60c4010b819ccca791da3de99ce40f65` 的最终 HEAD 合同 **3/3 PASS（176.39 秒）**，已 fast-forward 推送；CI **NOT RUN**（Actions 为空），PR 为 `[]`。最终状态提交不预写自身 SHA。在飞取消、跨连接旧包重放注入、完整生产客户端、远端实体/表现、位置/物理复制、预测、远端 Launch、动态 Cry 差分、跨机、实体平台/GPU 与全进程 Lua/core_app TSan 仍未交付或未验证，长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


## 补充（2026-12-11）：只收窄生产 remote client 的 BRPJ receiver 宿主缺口

新增 `CRY-NETWORK-REMOTE-PROJECTILE-001`，保留 SPAWN、SESSION、RECEIVE、LOOPBACK、LIFECYCLE 的原始证据等级。实现提交 `f69bbbfa820c97c108abdbe3fbb451a3e7038658` 让正式 `core_app --connect --world-replication` 创建、调度、查询、换代并销毁真实 `BreakProjectileSession`，因此只关闭“生产 core_app_remote 没有 projectile receiver/store 宿主生命周期”的限定缺口。对端是 canonical `test_core_app_remote_peer`，证据严格为 **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback**，不是生产服务端/生产客户端组合。

receiver 在 welcome 和首个非零 CSNP 后按 accepted level 惰性初始化，World-only 客户端不分配；本地 manager 的认证推进只是单上游 dispatch 适配，一次性 open 不在换代时重用。CSNP 前 BRPJ 计 protocol error 并 REJECTED，实际 envelope 经 borrowed event 同步进入真实 manager/receiver/store，decoder 重读仅用于 trace。严格更高 CSNP 在 World rebaseline 后、accepted level/pending replay 更新前 rebaseline projectile，清活跃槽与代内 id 高水位而保留 event 高水位，World/projectile 不声称原子跨资源事务。

公开 stats 尾部追加 spawned/retired/stale/rejected/overloaded/active/level/initializations/rebaselines 九个 `u64` 字段，分别来自真实 Session、active 查询和宿主状态；dispatch/rebaseline 失败及 run 收尾刷新。target-limited run 不 close/reset receiver，destroy 在 World/TLS/socket 清理前按 manager→receiver 执行，早期无 receiver 路径不解引用空对象。上述实现不新增生产 CLI、公共 receiver API、wire 或 Snowflake 依赖变化。

实际 `test_core_app_network_remote_projectile` **1/1 PASS**，包含正常与早期用例。正常事件依次为 event=1 spawn(level=1,id=1,active=1)、event=2 retire(active=0)、level=2 rebaseline(active=0)、event=3 spawn(level=2,id=1,active=1)、event=4 retire(active=0)；最终 spawned/retired=2/2、stale/rejected/overloaded/active=0、projectile level=2、init/rebaseline=1/1，同时 World `level=1 applied=1 rebased=1 acks=1 errors=0 entities=1`。早期 CLI=2、`applied=0 errors=1` 且九个 projectile 字段全零；peer 均 0，port 文件均清理，clock reply 不是 BRPJ ACK。

唯一夹具修正是事实性的：既有 World snapshot ID 为内容 hash，本次为 `9089082597983675954`，只把无关 `snapshot=1` matcher 改为非零 `[1-9][0-9]*`，所有 projectile 事件/统计和其它原 stats 断言保持精确。CI registration 0/1→1/1、初始生产缺 dispatch 的行为 RED→GREEN、两项 dispatch/rebaseline 生产变异 RED→精确恢复 GREEN 均有原始记录；Tasks 1–2 focused **16/16 PASS（28.27 秒）**。macOS Snowflake **33** 项只表示选择式注册配置，不是远端运行。

**仍缺或 PENDING：** 真实生产服务端与生产客户端同时接入的组合没有交付；生产 combat `max_connections=1`，开火端占用唯一 slot，双 combat 连接、身份分配与独立开火端须另行设计。whole-branch 评审无 Critical/Important，唯一 launcher Minor 已由 `ffe48ee984f54689f1ff86f1543d50a974be5404` 修复并复审关闭。parent 实测 focused **16/16（28.31 秒）**、fuzz **36/36（6.70 秒）**、ASan+UBSan/LSan **12/12（24.28 秒）**、TSan 直接库 **10/10 + 35/35 + 10/10** 和真实 remote projectile TSan **1/1**；两种 no-tests 及完整普通/显式 fuzz 构建通过。未过滤全量实测 **655 项 = 651 PASS + 4 SKIP + 0 FAIL（372.49 秒）**，全量后 no-tests 复建与仓库合同 **3/3 PASS（3.62 秒）** 通过；验证提交 `230d0461eed48135204e4f3c2388c2991f061a2b` 的最终 HEAD 合同 **3/3 PASS（166.62 秒）**，已 fast-forward 推送；CI **NOT RUN**（Actions 为空），PR 为 `[]`。最终状态提交不预写自身 SHA，不能把前序切片的 654 项或远端收据转记到本切片。完整生产客户端、远端实体/表现、位置/物理复制、预测、在飞取消、应用层 ACK/重试、远端 Launch、动态 Cry、跨机、实体平台/GPU 和全进程 Lua/core_app TSan 继续开放，长期 CryENGINE parity 继续 active。


## 补充（2026-12-11）：只收窄受控生产服务端/生产客户端 BRPJ 组合缺口

新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-LOOPBACK-001`，保留 SPAWN、SESSION、RECEIVE、LOOPBACK、LIFECYCLE、REMOTE-PROJECTILE 的原始证据等级。实现提交 `7b7661900861912e6099ef26fb64a12f3f33c34a`、Tasks 1–2 评审修复 `d18439fa52e8a43a67706595632912c1940c7867` 和最终 whole-branch 修复 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 只关闭“真实生产 core_app 服务端与正式生产 `core_app --connect` 尚未同时参与 BRPJ 回路”的限定缺口，不合并旧拓扑成更大的能力声明。

实际 CTest 运行生产 core_app 服务端、经既有 launcher 启动的正式 `core_app --connect --world-replication` 接收端和独立 `test_core_app_net_client combat-projectile-fire-only`。生产 combat `max_connections=2`，scalar `runtime->connection` 及 open/close/unbind 单连接状态删除；基础 null/zero close guard 因非 combat transport 保留。两个连接共享同一 `runtime->user`、弹匣和共享 kernel 的 fire/projectile id，request replay/FIFO/close 各自独立。这不是不同账号到不同 Actor 的通用多人身份；Session 生产库未改。

fire-only 先等生产接收端 session 的服务端 clock-offset `samples=4`，再建立第二 TLS/AUTH-v2 连接，只校验 CSNP 并等待首帧后的 25 个实际 fixture frames，最后以既有路径发一次 BRCF。它不调用 `combat_process()`、不创建 AspectPeer/projectile receiver，BRPJ/BRCE/Aspect/World 只丢弃，因此接收证据只能归于正式生产客户端。评审后以 frame 回退拒绝（100→99）、边界接受（100→125）、空 `SERVER_TRACE` 退出 2 和有界直接 drain launcher stdin 至 EOF 加固同步；成功报告必须 `launcher_eof=1`。

直接 Session 双连接表征 **36/36 PASS**，覆盖相同 request sequence 的每连接独立接受、不同 projectile/fire id 和独立 close。旧 combat 第二 open 改为成功并保留重复/第三连接拒绝与 close/reopen；旧 transport 第二 session 改为 AUTHENTICATED，其它普通/drop/lifecycle 和早期拒绝保持。launch health=100、后续 advance 才伤害的测试修正没有改库。

最终生产 receiver=session 1、fire-only=session 2，两个不同 session 均 authenticated/welcomed。生产 receiver 依次应用 SPAWN event=1/projectile=1/level=1/active=1 和 RETIRE event=4/active=0，中间 BRCE SHOT/DAMAGE 为 2/3。服务端 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=1 rejected=0 duplicates=0 events_sent=4 send_failed=0 projectiles_launched=1 projectile_impacts=1 projectile_events_sent=4 projectile_send_failed=0`，相关错误/blocked/expired 全为 0。生产 receiver `errors=0 applied=acks>0 spawned=1 retired=1 active=0 stale=0 rejected=0 overloaded=0 level=1 initializations=1 rebaselines=0`；fire-only `session=2 fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`。BRCE/BRPJ 的 4/4 是两个接收者各一份的精确双份计数。

初始旧合同 focused **1/3 PASS**，命中第二 open=false 和第二 session=CLOSING；有效旧生产 RED 为 fire-only=1、`fire_sent=0`、welcomes=1、无 BRPJ/launch/impact，server/receiver 正常退出。CI 选择配置先 RED 后 GREEN，macOS Snowflake **34** 项只是配置。三项生产变异——容量回 1、恢复 scalar guard、BRPJ 只发首个接收者——分别得到 3/4 failed、3/4 failed、`projectile_events_sent=2` 的 RED；SHA-256 精确恢复后分别为 4/4、4/4、production+Session 2/2 GREEN。

初始精确 focused 在评审修复前为 **17/17 PASS（29.28 秒）**。后续评审的 launcher EOF Important 与 frame 下溢、空路径 Minor 均先 RED 再修复并 scoped 复审；skip-EOF 变异 RED 后恢复，错误 PSK 路径也得到 `launcher_eof=1`。覆盖修复的后续回归为 **8/8 PASS（22.75 秒）**，不是 17 项复跑或当前 Task 3 新结果。

因此仍开放：通用多人身份与 Actor 分配、生产客户端 BRCF/BRCE/Aspect/伤害/死亡处理、远端实体/资源/表现、Cry `PostRemoteSpawn()`/远端 Launch、位置/物理状态复制、预测/回滚、共享可变权威 World、在飞取消、自动重连、跨连接旧包注入、BRPJ ACK/重试、late-join 历史、动态 Cry、跨机、实体平台/GPU 与全进程 Lua/core_app TSan。

最终 whole-branch 评审无 Critical/Important；null-open、非 EOF 分类和 peer-close 措辞三个 Minor 由 `adf6f2a778d1fdd725b0b251876f96b4c3f4a404` 修复，scoped 复审全部 ADDRESSED，无残余发现。null-open 的真实 SIGSEGV 由最小 guard 修复；非 EOF 接收失败不再冒充 clean close，真实 EOF 仍保持精确报告；peer close/EOF、server/launcher EOF 和 local close 的顺序措辞已同步。上述修复不扩大本切片能力范围。

最终代码 direct/production/remote **6/6 PASS（7.17 秒）**，精确 focused **17/17 PASS（29.57 秒）**。初始 17/17（29.28 秒）和 fix-only 8/8（22.75 秒）保留为不同历史运行。fuzz-final **36/36 PASS（6.71 秒）**；ASan+UBSan/LSan **13/13 PASS（23.95 秒）**，无 sanitizer/leak 诊断。

直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical production-client/canonical-peer CTest **1/1 PASS（0.27 秒）**。真实 production-server/production-client TSan **NOT RUN（无通过证据）**：GCC 16 与新 Clang 23.1.6 均在 server Lua `longjmp` 报 `can't find longjmp buf`、exit 66，receiver READY 前中止，原始日志为 `build-combat-tsan/production-loopback-final/05-remote-ctest.log` 和 `build-baseline/production-loopback-final/06-clang-tsan-production.log`。这是已知 Fedora/glibc 全进程边界，不是 BRPJ 断言失败、SKIP 或 PASS；不宣称所有本地 sanitizer 或全进程 Lua/core_app 通过。

默认与 Snowflake-enabled no-tests、完整普通构建和显式 fuzz targets 通过，仅有既有 Lua `tmpnam` 警告；默认 no-tests 在全量后复建成功。未过滤 CTest 实测 **656 = 652 个执行 PASS + 4 个既有 SKIP + 0 FAIL（372.63 秒）**；SKIP 为 D3D12 dependency gate 和三个 core_app NM 能力合同，不计 PASS。仓库命名/源码编码/CI 语义 **3/3 PASS（3.60 秒）**，`git diff --check` 通过。

首轮验证提交 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b` 的 crash-build/contract-compat/CTest-config **3/3 PASS（166.44 秒）**，见 `build-baseline/production-loopback-final/14-final-head-contract-11883279.log`。推送前远端 `f8fc69a8ae8a61ef1da2a1319bc1026a889dc20a` 是本地祖先且工作区干净；fast-forward 后远端为 `11883279c728c92a3b2703b8da8bbc2d9f6cfd8b`，无强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建 PR。macOS Snowflake 34 项仅为选择配置。

当前八份文档正在执行最终状态事务：最终状态提交不包含自身 SHA，必须在该提交重跑同一三项合同后再 fast-forward；最终完整 SHA 仅由最终 `ls-remote` 和交付回复记录。不得把前序切片的 655 项、36 fuzz、sanitizer 或远端收据转记为本切片结果；长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


## 补充（2026-12-11）：只收窄真实生产组合的 quiescent reload 缺口

新增 `CRY-NETWORK-PROJECTILE-PRODUCTION-RELOAD-001`，保留所有旧条目的原始证据等级。实现提交 `75c9bb3291e17d5f9ef34c8768afd0cadae84320` 只关闭“既有生产服务端/生产客户端组合尚未在同一连接完成 level-1 弹丸后换级并再完成一发”的限定缺口，不把 canonical、independent 或旧单发拓扑拼接为更大的能力声明。

实际 driver 仍运行生产 core_app 服务端、正式 `core_app --connect --world-replication` 生产接收端和独立 `test_core_app_net_client combat-projectile-fire-only-reload`，复用 lifecycle scenario、使用独立 WORK_DIR 并保留原单发。共享 User 不是通用多人身份。提交仅改测试、CTest 和 CI 配置，**没有生产代码变化**。

quiescent-before-reload 合同是 sequence=1 → level-1 RETIRE → level-2 snapshot；level 2 若早于 RETIRE 即失败。fire-only 的 RETIRE decode 只作调度屏障，不创建/应用 receiver、不调用 `projectile_process()`、不输出 receiver stats；接收证据只属于生产客户端。level 2 从该代首个 snapshot 建立 fresh `first_frame`，等待 25 个该代实际 fixture frames 后才发 sequence=2，再等待第二 RETIRE。每代 projectile id/BRCE transaction 从 1 重启，request sequence=1→2 仅是每连接去重序号。

原单发与 reload 实测 **2/2 PASS**。生产事件为 event=1 spawn(level=1,id=1) → event=4 retire → level=2 rebaseline → event=5 spawn(level=2,id=1) → event=8 retire。最终 `session=1 level=2`，该次 observed `applied=203 acks=203`，rebased=1、need_full/errors=0，spawned/retired=2/2，stale/rejected/overloaded/active=0，projectile level=2、init/rebaseline=1/1；断言仍是 applied==acks>=2，不固定 203。

server 精确为 `opened=2 closed=2 authenticated=2 session_welcomes_sent=2 accepted=2 rejected=0 duplicates=0 events_sent=8 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=2 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=8 projectile_send_failed=0`。BRCE/BRPJ 8/8 是两代 × 两个接收者各一份的双份计数。fire-only 报告为 `session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`，三进程均 0。

作为证据的初始 RED 使用正常单发并得到 `fire_sent=1 closed=1 protocol_errors=0 launcher_eof=1`、三个进程先正常退出；server 仅 1/4/1/1 accepted/events/launch/impact，生产只有 event 1/4、换代后无 event 5/8、spawned/retired=1/1，最终 receiver stats RED。两次更早 protocol_errors=1 尝试不算 qualifying RED。CI 缺测试/34 计数也先 RED，改 35 后 GREEN，但 macOS 仅配置。

四项变异均 RED 后 SHA-256 精确恢复并各自 reload 1/1 GREEN：跳过第二 send 得 fire_sent=1、server 1/4/1/1、无 event 5/8；删除 unbind 与换代 bind 两处 combat key reset 得 fire_sent=2、第二 RETIRE 失败、accepted/rejected=1/1（bind-only memset 校准 GREEN 不计数）；跳过生产 projectile rebaseline 得第二代 id=1 STALE、stale/errors=1/1、REJECTED；保留 replica largest id 时 server 两发完成而生产仍 stale/errors=1/1、REJECTED。最终无生产变异残留。

Tasks 1–2 评审为 **spec compliant + quality Approved，无 findings**，当时 focused **18/18 PASS**；该历史结果与下述 Task 3 复跑分开保留。

Task 3 whole-branch 独立评审 **Ready=Yes，zero Critical/Important/Minor**。focused 复跑 **18/18 PASS（28.44 秒）**（`build-baseline/production-reload-final/01-focused.log`），fuzz-final **36/36 PASS（6.58 秒）**（同目录 `02-fuzz.log`），ASan+UBSan/LSan **14/14 PASS（25.13 秒）**且无 sanitizer/leak 诊断（`build-combat-asan/production-reload-final/02-asan-ubsan-lsan.log`）。直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical remote TSan CTest **1/1 PASS（0.28 秒）**，原始日志在 `build-combat-tsan/production-reload-final/`。

默认与 Snowflake-enabled no-tests、完整普通构建及显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。默认 no-tests `core_app` 在全量后复建成功（`build-baseline/production-reload-final/09-no-tests-after-full.log`），Snowflake-enabled no-tests 此前已通过。

未过滤 CTest 实测 **657 total = 653 executed PASS + 4 个既有 SKIP + 0 FAIL（371.83 秒）**，见 `build-baseline/production-reload-final/07-full-ctest.log`。四个 SKIP 为 `test_d3d12_dependency_gate`、`test_core_app_nm_missing`、`test_core_app_nm_unsupported`、`test_core_app_nm_symbol_missing_unsupported`，不计 PASS。仓库 naming/source-encoding/CI semantics **3/3 PASS（3.58 秒）**，见 `build-baseline/production-reload-final/08-repo-contracts.log`。

首轮验证提交 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4` 的 crash-build/contract-compat/CTest-config **3/3 PASS（173.26 秒）**，原始日志为 `build-baseline/production-reload-final/10-final-head-contract-218d50f9.log`。推送前远端 `f8f6a823049c3f3ac4db72c84c78ab3199e3bc4f` 是本地祖先且工作区干净；fast-forward 后远端为 `218d50f9ef17af340819df8b5fcfb43e7a1dcaa4`，没有强推或 master 合并。Actions 为空，CI **NOT RUN**，不是 PASS；PR 查询为 `[]`，未创建 PR。

Step 6 正在执行最终状态事务：最终状态提交不包含自身 SHA，必须在该提交重跑同一三项合同后再 fast-forward；最终完整 SHA 仅由最终 `ls-remote` 和交付回复记录。macOS 35 仅配置。生产 full-process TSan 因已知 Lua `longjmp` 边界 **NOT RUN（无通过证据）**，未为制造失败而重跑，永不记作 PASS。

仍缺通用多人身份、生产客户端 BRCF/BRCE/Aspect/伤害/死亡、远端实体/资源/表现、远端 Launch、位置/物理复制、预测、在飞取消、自动重连、跨连接旧包注入、BRPJ ACK/重试、late-join、动态 Cry、跨机和实体平台/GPU；长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


## 补充（2026-12-11）：只收窄真实生产组合的首发在飞换级缺口

新增 `CRY-NETWORK-PROJECTILE-INFLIGHT-RELOAD-001`，保留所有旧条目的原始证据等级。实现提交 `49c106b17e1ede1f2ee319d0c8bca79a13585ae1` 只关闭“既有生产服务端/生产客户端组合尚未证明首发仍存活时换级、清旧代镜像且不伪造 RETIRE，再由新代完成一发”的限定缺口，不把它扩大成通用取消协议、自动重连或完整 CryENGINE parity。

实际 driver 仍运行生产 core_app 服务端、正式 `core_app --connect --world-replication` 生产接收端和独立 `test_core_app_net_client combat-projectile-fire-only-inflight`，复用 lifecycle scenario、使用独立 WORK_DIR 并保留原单发与 quiescent RELOAD。共享 User 不是通用多人身份。提交仅改测试、CTest 和 CI 配置，**没有生产代码变化**。

INFLIGHT 等到 level-1 实际 CSNP `frame_id>=450` 后发 sequence=1，并要求真实 canonical SPAWN event=1/id=1/level=1 存在后才允许 level 2；任何早到的 level 2 或 level-1 RETIRE 都失败。level 2 重新等待 25 个该代 fixture frames，再发 sequence=2 并等第二 RETIRE。fire-only 的 SPAWN/RETIRE decode 只作调度，不创建/应用 receiver、不调用 `projectile_process()`、不输出 receiver stats；接收证据只属于生产客户端。正常关闭保持 peer EOF → server stop → launcher EOF。

生产事件严格为 event=1 spawn(level=1,id=1,active=1) → level=2 rebaseline(active=0)、无旧代 RETIRE → event=3 spawn(level=2,id=1,active=1) → event=6 retire(active=0)；共享 Session 的 BRCE SHOT/DAMAGE 为 event=2/4/5。最终 `session=1 level=2`，该次 observed `applied=219 acks=219`，rebased=1、need_full/errors=0，spawned/retired=2/1，stale/rejected/overloaded/active=0，projectile level=2、init/rebaseline=1/1；断言仍是 applied==acks>=2，不固定 219。server accepted/events/launched/impacts/BRCE sent/BRPJ sent=2/6/2/1/6/6，rejected/send_failed/projectile_send_failed=0；6/6 是两连接双份计数。fire-only 为 `session=2 fire_sent=2 closed=1 protocol_errors=0 launcher_eof=1`，三进程均 0。

旧 domain/pending 与生产 receiver active 槽均在换级时清理，代内 projectile 高水位重置而 event 高水位保留。直接 Session 用例把 replacement domain 容量从 2 收紧到 1，第二发仍作为 projectile 1 成功，提供同容量 pending 释放的直接证据；原直接基线已通过，没有生产修复。

Qualifying RED 暂用既有 quiescent RELOAD：三进程先正常返回 0，旧事件为 1/4→rebaseline→5/8、spawned/retired=2/2、server accepted/events/launched/impacts/BRPJ=2/8/2/2/8，由新 receiver stats 断言判 RED。首次暂存 attempt 的 fire-only receive failure 当时根因未确立（后续证据见文末），未作为 qualifying RED，未改代码掩盖，也不宣称已修复。CI 缺测试/35 计数先 RED，更新为 36 后 GREEN；macOS Snowflake 36 项只是配置，不是远端执行。

四项变异均 RED、SHA-256 精确恢复并分别恢复 GREEN：receiver rebaseline 不清 active 槽使直接和生产检查失败；旧代额外 RETIRE 成为 event=3 并在第二发前失败；保留代内 projectile 高水位使新 id=1 STALE；省略 unbind/bind 两处 combat key reset 使第二请求 rejected、第二 RETIRE 缺失。最终无生产变异残留。Tasks 1–2 integration/direct **4/4 PASS**、最终 focused **19/19 PASS**，任务级评审 **spec compliant + quality Approved，无 findings**。

Task 3 Step 1 final whole-branch 独立评审为 **Ready=Yes，zero Critical/Important/Minor**。Step 2 精确 19 项 focused 复跑 **19/19 PASS（28.61 秒）**（`build-baseline/inflight-final/01-focused.log`），fuzz-final **36/36 PASS（6.60 秒）**（`build-baseline/inflight-final/02-fuzz.log`），ASan+UBSan/LSan **15/15 PASS（24.71 秒）**且无 sanitizer/leak 诊断（`build-combat-asan/inflight-final/02-asan-ubsan-lsan.log`）。直接 TSan receiver/Session/replica 为 **10/10、36/36、10/10**，canonical remote TSan **1/1 PASS（0.28 秒）**，原始日志在 `build-combat-tsan/inflight-final/`。

默认和 Snowflake-enabled no-tests、完整普通构建及显式 fuzz targets 均通过，仅有既有 Lua `tmpnam` 警告。Step 3 首轮完整 **658** 项实际 **3 FAIL**；修正后的复跑以最终记录为准。**658 = 654 PASS + 4 个既有 SKIP + 0 FAIL** 仍为 projection，不是实测完成结果，SKIP 不计 PASS。仓库合同、文档 commits、最终 HEAD 合同及远端交付均为 **PENDING**，Steps 3–6 未完成，不转记上一切片的数字。macOS Snowflake 36 项仅为选择配置。

生产 INFLIGHT full-process TSan 因已知 Lua `longjmp` 边界 **NOT RUN（无通过证据）**，未为制造失败而重跑，永不记作 PASS。该 INFLIGHT 切片当时仍缺通用多人身份、生产客户端 BRCF/BRCE/Aspect/伤害/死亡、远端实体/资源/表现、远端 Launch、位置/物理复制、预测、通用取消协议、自动重连、跨连接旧包注入、BRPJ ACK/重试、late-join、动态 Cry、跨机和实体平台/GPU；后续窄 BRCE 镜像只关闭其明确缺口，不回溯改写本历史记录，长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


## 追加：网络生产组合门禁修正（2026-12-11）

首轮完整 658 项为 **3 FAIL**，第二轮为 **1 FAIL**；没有把串行重试当作通过。随后定位并修正测试客户端的停止后 `ECONNRESET` 分类、预测旧 90-tick 终点竞态、同 tick 等待匹配指纹，以及旧 tick 的实际保留前驱/fresh-World 前提。真实 RST、错误指纹和旧 revision 仍按边界拒绝；没有生产源码或 Snowflake 改动。错误的容量/FULL-retry 方案已撤回。

修正后并行压力 **60/60 轮 PASS（114.52 秒）**，focused **19/19 PASS（24.60 秒）**，fuzz **36/36 PASS（6.55 秒）**，ASan+UBSan/LSan **16/16 PASS（26.58 秒）**。最新 scoped 独立评审 **Ready=Yes，零 Critical/Important/Minor**。完整日志与 RED/撤回证据见 `docs/superpowers/specs/2026-12-11-core-app-projectile-inflight-reload-design.md` 末节及 `docs/design/client_prediction.md` §12。最终未过滤全量实测 **658 = 654 PASS + 4 个既有 SKIP + 0 FAIL（377.02 秒）**（`20-full-final-code.log`），修正提交为 `d6f96c74eceff505a466939f5fb1e6e3637578fa`；首轮文档提交与最终 HEAD 合同 **3/3 PASS（185.70 秒）**；fast-forward 远端为 `1523f33649054c2918113fad1d56277909e44304`，Actions **NOT RUN**、PR=`[]`，最终状态事务见状态页；生产 INFLIGHT full-process TSan 继续 NOT RUN。

## 补充（2026-12-11）：只关闭正式生产客户端的窄 BRCE 接收缺口

新增 `CRY-NETWORK-REMOTE-COMBAT-001`，不回溯升级 SPAWN、SESSION、RECEIVE、LOOPBACK、LIFECYCLE、REMOTE-PROJECTILE 或任何 PRODUCTION 条目。Task 1 `22131d34289b30d6014192ca03441c33416de4c0` 提供无网络原子镜像和只读 API；Task 2 `723444ce1497fd3fa152c9ae75bd7f183cb35d10` 把 canonical BRCE 接入正式 `core_app --connect`；`64ff9290f68243310d740c35061bb6fa8f3a34b1` 只修复 stats trace 的显式 varargs cast。此处不再声称正式生产客户端“完全没有 BRCE receive”，但也不把该能力扩大为完整生产客户端。

实际身份仍限于 handle `{1,1}`/`{2,1}` 经 `break_aspect_aoi_id` 导出的固定 User/Chaser。镜像以值嵌入 remote client，使用 canonical 80 字节校验、event 高水位和最新完全相同重放幂等，分别投影 SHOT/DAMAGE/DEATH/REVIVE 与当前健康。pre-CSNP、version/decode、level/身份/事务/状态失败不提交；trace failure 保留 post-commit 状态且不加 protocol error。更高 CSNP 在 World/projectile rebaseline 后使当前 combat 健康无效，再提交新 accepted level；计数和 event 高水位保留。

证据严格分开：

1. **source-derived + unit/focused + real production-client/canonical-test-peer Linux loopback**：直接测试从行为 RED 1/10 到 GREEN 10/10；canonical 生产 CLI 顺序覆盖 SHOT、DAMAGE、最新完全相同重放、致死 DAMAGE、DEATH、REVIVE、level 2 和新代 DAMAGE，最终 shots/damage/death/revive/duplicates/highwater=`1/3/1/1/1/6`。早期/冲突 CLI 非零退出和 post-commit trace failure 另覆盖。canonical peer 不是生产服务端。
2. **real core_app production-server/production-client Linux loopback**：单发/reload/inflight 三进程组合分别实测 shots/damage/highwater=`1/1/3`、`2/2/7`、`2/1/5`，最终 target=4294967298、新代 health=93/valid=1，death/revive/duplicates=0。这只证明生产 SHOT/DAMAGE；生产服务端 DEATH/REVIVE 仍 NOT RUN/未交付，fire-only 不是接收端。

Task 2 的旧生产 canonical 与真实单发均先 RED；五项变异（不 apply、保留换代 valid、删除最新 replay、允许重复 DEATH、放宽 DAMAGE transaction）均 RED、SHA-256 恢复并 GREEN。reload/inflight 的首次 8/10 只是四个 transaction fixture 从真实值 1 错写为 2，修正夹具后定向 2/2 GREEN，未改生产行为。Task 2 focused **10/10 PASS（5.67 秒）** 见 `build-baseline/task-2-evidence/final-green.log`；Task 1 证据在 `build-baseline/remote-combat-task1-*`，五项变异在同目录 `mutation1-*` 至 `mutation5-*`。评审修复后的 canonical+auth **2/2 PASS（5.73 秒）** 见 `fix-round1-tests.log`，不是 Task 3 复跑。本次文档同步未重跑。

原 deferred Minor（wrong-outer-version/malformed production CLI branches and absence of early rejected business trace lack focused coverage）已解决：四类无效输入经过真实生产 CLI 与组件 driver，早期/无效输入显式无业务 trace，decode-guard 受控 RED 后精确恢复 GREEN。agent-787 scoped 复审确认三项发现全部 ADDRESSED、无新破坏，零未关闭 Critical/Important/Minor。

仍开放：生产 BRCF 开火、战斗 Aspect 与跨通道收敛、通用多人/NPC/跨 World 身份、自动重连/完整历史、真实远端 Actor 实体/资源/动画/布娃娃/音频/死亡画面、Cry `PostRemoteSpawn()`/远端 Launch、位置/物理复制和预测、动态 Cry。macOS Snowflake **37** 仅为选择配置。Task 3 final-code focused/fuzz/no-tests/适用 sanitizer/完整构建/未过滤全量/仓库合同已有下文实测；最终 HEAD 合同结果由 Task 3 report 记录。首轮 Step 5 已普通 fast-forward 至 `201271a53977d30eab8b2783689c8d4ec8f166d8` 且 post-push `ls-remote` 一致；CI NOT RUN（无 Actions 行，不是 PASS），PR=`[]` 且未创建。最终状态 HEAD 不预写自身 SHA，须重跑三项合同后再由 controller fast-forward，后续 Step 6 交付 PENDING；生产三进程 full-process Lua/core_app TSan 继续 NOT RUN。长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


### BRCE 接收切片的最终评审与实测门禁（2026-12-11）

agent-787 的最终 scoped 复审确认 whole-branch 三项 Minor 全部 **ADDRESSED**、无新破坏，deferred Minor 已关闭，零未关闭 Critical/Important/Minor。这只允许本切片进入实际门禁，不关闭 BRCF、战斗 Aspect、通用身份、远端表现或动态 Cry。

代码 HEAD `750b1d321b810f8b89e9162b847fc1eb33055986` 上的新结果为：focused **10/10（5.60 秒）**、全部 fuzz **36/36（6.64 秒）**、ASan+UBSan/LSan **19/19（26.75 秒）**；TSan 直接 mirror/projectile Session/combat Session/replica 为 **10/10、10/10、36/36、10/10**，canonical remote-combat TSan **1/1（1.06 秒）**。无适用 sanitizer 诊断，生产三进程 full-process Lua/core_app TSan NOT RUN。

默认和 Snowflake-enabled no-tests、完整普通构建及全部显式 fuzz targets 通过。首轮完整 **660 = 655 执行 PASS + 4 SKIP + 1 FAIL（377.74 秒）** 唯一失败为规格中性命名；仅修正“受限角色称谓”为“角色生命”并取得覆盖 GREEN 后，未过滤复跑为 **660 total = 656 执行 PASS + 4 个既有 SKIP + 0 FAIL（378.59 秒）**。四个 SKIP 不计 PASS。全量后 no-tests 与 naming/source-encoding/CI semantics **3/3（3.54 秒）**通过。

原始证据位于 `build-baseline/task3-final-20261211-163524/`、`build-combat-asan/task3-final-20261211-163524/`、`build-combat-tsan/task3-final-20261211-163524/`。两次 sanitizer 构建的初次陈旧 Makefile exit 2、单项 probe 和恢复构建，以及首轮全量 RED/修复/最终 GREEN 均分别保留；没有生产行为或测试期望改动。逐命令见规格 §11 与 Task 3 report。

验证文档提交 SHA 和该 HEAD 的最终合同结果只在实际产生后写入 Task 3 report。首轮 Step 5 已到 `201271a53977d30eab8b2783689c8d4ec8f166d8` 并经 `ls-remote` 确认，CI NOT RUN、PR=`[]`；Step 6 最终状态 HEAD 不预写自身 SHA 或声称已推送，其合同和后续 fast-forward 按实际结果记录。完整 sanitizer suite、实体平台/跨机与长期精确 CryENGINE parity 不由此推断完成。


## 补充（2026-12-11）：只关闭正式生产客户端的当前 combat Aspect 接收/收敛缺口

新增 **`CRY-NETWORK-REMOTE-COMBAT-ASPECT-001`**，不回溯升级 `CRY-NETWORK-REMOTE-COMBAT-001` 或任何旧条目。Task 1 `48ab8edd3238e59a2e372012d25f7c250ee88d02` 提供 record-epoch getter、独立 receiver 和纯收敛 predicate；容量校正 `8108073ec288a4415a1c780f3818253a5d020123` 固定三槽/两逻辑对象布局；Task 2 `796b1ece81a9766d018857b5e706c43281c88059` 接入正式 remote 宿主和真实组合；评审修复 `b0db0936b4d6aad5eb7cd7d9643bedcd66f418ce` 提供 per-slot initial-CSNP 门控。

正式 `core_app --connect` 现在以独立 manager、receive-only session/bridge 和固定 combat 8-schema store 接收 BRFG/BRA1。store 保留 index 0，adopt User `{1,1}`、Chaser `{2,1}`；只接受当前 8-schema，World-only 不分配，CSNP 前和 schema mismatch 拒绝。真实 envelope 经 manager/bridge 逐条 drain，只有目标 record epoch 前进才更新健康/flags/observed sequence；record epoch 与本地 value revision 不混用。

BRCE 与 Aspect 不互相覆盖。收敛要求有效 target/health 相同、flags 只有 bit0 且等于 dead、两个 sequence 非零且 **Aspect sequence 严格大于最新 BRCE DAMAGE/DEATH/REVIVE sequence**。SHOT/duplicate 不推进健康顺序；未知 flags 和暂时 mismatch 只表示未收敛。false→true 才累计；更高 CSNP 清当前健康/flags/valid/converged，保留 bridge/store 高水位、record/observed 诊断与累计计数，不做 Aspect bridge rebaseline。销毁为 manager→session→store，先于 projectile/World/TLS/socket。

证据按拓扑分开：

1. **source-derived + unit/focused**：直接 **13/13 + 8/8**、focused **6/6（0.02 秒）**，覆盖 epoch、本地 revision 分离、幂等/stale/conflict、缺字段、DORMANT/DESTROY、User/duplicate、严格 predicate、invalidate/reproject 和失败原子性。不是 socket 证据。
2. **real production-client/canonical-test-peer Linux loopback**：真实分片乱序/incomplete duplicate、92 暂时 mismatch、DEATH/REVIVE、level 2 失效和再收敛；最终 epoch=6、observed=25、BRCE health sequence=23、convergences=5。early/schema 真实 CLI=2，trace failure 只属组件。**canonical DEATH/REVIVE 不是生产服务端 DEATH/REVIVE。**
3. **real core_app production-server/production-client Linux loopback**：single/reload/inflight 均最终 health=93/flags=0/valid=1/converged=1；applied/drained=`2920/2920`、`2900/2900`、`2910/2910`，epoch=`2828/2810/2819`，Aspect/BRCE sequence=`6535>552`、`6551>2183`、`6515>2190`。reload/inflight 证明 level-2 invalid→BRCE→再收敛，fire-only 不是接收证据；生产服务端只证明 SHOT/DAMAGE+Aspect。

Task 1 的合法 epoch/合法收敛均先 RED；三槽、include/指针/DTO、wire buffer 和 borrowed packet 生命周期为夹具修正。Task 2 的旧 canonical 零投影和真实单发缺 stats 为行为 RED；故意 health=92 mismatch 的独立列表、实际 valid rebaseline trace 也是夹具修正。五项变异覆盖 dispatch、严格 epoch、严格 sequence、invalidate 和 rejected delta，均 RED、SHA-256 恢复并 GREEN。Task 2 实现后的 focused **12/12（5.61 秒）**。

Task 2 评审另以真实 CSNP send OVERLOAD、真实 encode failure 和 two-session 隔离证明旧全局 one-pump skip RED（**167 passed / 3 failed / 170 total**）。per-slot flag 只在真实 CSNP encode+send OK 后置位，并覆盖 release/add/move；修复后 transport **1/1（7.22 秒）**、focused **15/15（24.56 秒）**。旧 Aspect 两初始记录和 combat reload 断言未削弱。

本段首版仅以 focused 证据收窄缺口；后续最终评审、deferred Minor 关闭和 fresh 本地门禁见末节。macOS Snowflake **39** 仅配置，远端 macOS NOT RUN，生产三进程 full-process Lua/core_app TSan NOT RUN。CI/远端交付 PENDING，长期非目标不变。

仍开放：生产 BRCF、通用 Aspect schema 协商、通用多人/NPC/跨 World 身份、自动重连、真实远端 Actor 实体/资源/动画/布娃娃/音频/死亡表现、位置/物理复制与预测、动态 Cry、跨机和实体平台/GPU。长期精确 CryENGINE parity 继续 active。


### combat Aspect 缺口的最终评审与本地门禁收口（2026-12-11）

`b7fe43812181f6bca0ae60ad797724b4335a5222` 修复本地 OOM/FAILED 误分类并补真实非 owner record-epoch 覆盖。agent-793 scoped 复审两项均 **ADDRESSED**、无新破坏，deferred Minor 关闭。host fault 用例仅为组件 driver 的一次性本地结果注入，不是实际 allocator exhaustion 或生产 CLI 注入；非 owner 覆盖是既有 guard 的直接 PASS。

当前固定 combat 8-schema 接收/收敛缺口由以下 fresh 证据收口：focused **15/15（24.58 秒）**、全部 fuzz **36/36（6.55 秒）**、两种 no-tests 构建通过；ASan+UBSan/LSan **22/22（26.49 秒）**，TSan 直接 **8/8、13/13、12/12、10/10、36/36、10/10** 与 canonical **1/1（0.54 秒）**，无诊断。完整普通构建和全部 29 个显式 fuzz targets 通过。

未过滤首轮 **662 = 657 PASS + 4 SKIP + 1 FAIL（373.20 秒）** 的仅有失败来自规格中性命名；单行文档修正后覆盖 **1/1 GREEN（3.56 秒）**，完整复跑 **662 = 658 PASS + 4 SKIP + 0 FAIL（370.31 秒）**。全量后 no-tests 与仓库合同 **3/3（3.56 秒）**通过。所有失败和恢复日志均保留，SKIP 不计 PASS。

最终验证提交与精确 HEAD 合同结果由 Task 3 report 记录，文档 HEAD 改变时重跑。首轮 Step 5 推送与 CI/PR 实际收据见末节；Step 6 最终状态提交须 fresh 合同并由 controller 最终推送，此前 PENDING。macOS 39 仅配置，生产 full-process Lua/core_app TSan NOT RUN。仍开放 BRCF、通用 Aspect schema/身份、自动重连、远端实体/表现、位置/预测、动态 Cry、跨机和实体平台/GPU，长期精确 CryENGINE parity 继续 active。


### combat Aspect 首轮推送和 Step 6 待交付边界（2026-12-11）

首轮 Step 5 已普通 fast-forward：`origin/cryengine-behavior-parity` 从 `9cf0398b407e5418d73554e0d36a35edfffa915f` 到 `00ec0ebfcde816ac0d4825e2215abbb95d17f969`，post-push `ls-remote` 一致。Actions 查询无行，CI **NOT RUN**，不是 PASS；PR=`[]`，未创建。无强推或 master 合并，功能证据不因此升级。

Step 6 本地状态提交只记录该首轮事实，不包含自身 SHA、不声称自身已推送。其精确 HEAD 须 fresh 通过三项合同，再由 controller 最终 fast-forward 并以 `ls-remote` 核对；最终 SHA 仅由 controller 的最终远端输出/回复记录。Step 6 在此之前保持 PENDING。

这不改变组件本地结果注入、canonical/production 拓扑分离、macOS 39 仅配置或生产 full-process Lua/core_app TSan NOT RUN。BRCF、通用身份/schema、远端表现、动态 Cry 和长期缺口均保持开放。


## 补充（2026-12-11）：只收窄真实生产组合的 projectile DEATH 缺口

新增 **`CRY-NETWORK-PROJECTILE-PRODUCTION-LETHAL-001`**，不回溯升级旧条目。实现 `7f6afba85ec39f1ea0db8ef33ea0f3d0328d8199` 与三项评审合同修复 `83ea4b7062f03fbaa078856948a32cb71c9c3317` 只关闭“真实 core_app 生产服务端到正式生产客户端尚缺 projectile DEATH/死亡后请求证据”的窄缺口。证据仅为 **source-derived + unit/focused + real core_app production-server/production-client Linux loopback**，不是完整生产客户端或 CryENGINE parity。

同一 level 实际完成 16 个逐 id canonical 请求、16 次 SPAWN/RETIRE、16 个 SHOT、15 次 DAMAGE 和唯一 DEATH；第 15 发致死屏障后才发第 16 发，死亡后不再产生 DAMAGE/DEATH。最终 health=-5/dead=1、Aspect health=-5/flags=1/converged=1，BRCE-only highwater=63 与 projectile RETIRE 64 分离。收敛证明为 **14 个普通边沿 + 1 个 coalesced 致死对边沿 = 15**，并由位置敏感 validator 与两个 validator-only 负副本加固。

LETHAL-only 派生 scenario 使用 exactly-once key-up 插入，验证零预存 key-up、长度/位置和移除插入后的原文逐字节恢复；重复点/预存 key-up 在生产启动前拒绝。fire-only 的完整行致死读取以共同 30 秒 deadline 约束内外循环，只用于调度，不是接收证据。永久生产源码、Snowflake pin、源 scenario 和原 single/reload/inflight 合同均未改变。

漏 DEATH、允许死亡目标继续扣血、停在 15 三项均实际 RED、SHA-256 精确恢复并 GREEN。实际 RED 分别体现为 death=0 与 BRCE/Aspect 不收敛；server events_sent=66 且生产 receiver 拒绝 already-dead DAMAGE（没有客户端 -12 提交记录）；fire/shots/highwater=15/15/60 且缺 62/63/64。最终 focused **5/5 PASS（0.56 秒）** 和 verbose lethal **1/1 PASS（0.27 秒）** 已实测，raw 证据在未提交 build 目录。

**仍缺或 PENDING：** 生产 BRCF 输入、生产 REVIVE、通用多人/NPC/跨 World 身份、远端 Actor 实体/资源/动画/布娃娃/音频/死亡表现、位置/预测、动态 Cry、跨机和实体平台/GPU。canonical REVIVE 与本项无关。该段为前半快照时点；clean whole-branch/scoped 评审与 fresh 本地门禁见末节，精确 HEAD 合同见 Task 2 report。最终状态、Step 6 和 push 均 PENDING；macOS **40** 仅配置，生产 full-process Lua/core_app TSan NOT RUN。长期精确 CryENGINE v3.1.2 Build 1742 parity 继续 active。


### projectile DEATH 切片的最终评审与门禁边界（2026-12-11）

whole-branch 无实现侧缺陷；agent-797 已在任何禁止运行前将 TSan 计划修复复审为 **ADDRESSED、无新破坏**。fresh focused **22/22（38.10 秒）**、fuzz-label **36/36（6.86 秒）**、ASan+UBSan+LSan **21/21（50.82 秒）**、direct/component TSan **99/99**，均无诊断。两种 no-tests、完整构建和全部 29 个 fuzz target 构建通过。

未过滤 CTest 实测 **663 total = 659 PASS + 4 SKIP + 0 FAIL（375.63 秒）**，SKIP 不计 PASS；全量后 no-tests 与仓库合同 **3/3** 通过。证据在 `build-baseline/projectile-lethal-final-20261211-230516/`、`build-combat-asan/projectile-lethal-final-20261211-230516/`、`build-combat-tsan/projectile-lethal-final-20261211-230516/`。精确验证提交/HEAD 合同见 Task 2 report。

这些结果只收窄本切片缺口。Step 5 已完成：验证提交 `526a5b04dc74c4b912501edb50eaedfb9097b533` 的三项合同 **3/3 PASS（168.93 秒）**。首轮交付已将 `origin/cryengine-behavior-parity` 从 `f5ca92f34c992f43bf010e435b9a385fce24f280` 普通 fast-forward 到该 SHA，post-push `ls-remote` 一致；Actions 无行，CI **NOT RUN**，PR=`[]` 且未创建，无强推或 master 合并。本次最终状态提交不包含自身 SHA、不声称已推送；其精确 HEAD 须 fresh 三项合同，再由 controller fast-forward，最终 SHA 由 controller 的 `ls-remote`/最终回复给出，Step 6 在此之前 PENDING；生产 BRCF、生产 REVIVE、通用身份、remote presentation、动态 Cry、跨机和实体平台仍开放。production-lethal TSan CTest 与 full three-process Lua/core_app TSan 未运行，继续 NOT RUN，长期 CryENGINE parity 继续 active。

## 2026-12-14：逐模块缺口的当前状态（汇总）

以下对应一份逐模块缺口表中的每一行，只引用已经在仓库中的证据，不重复细节。“与参考一致”指已对照 `~/opensource/game_engine/CryENGINE_FullCode_PC_v3_1_2_1742` 的源码确认原描述不构成 parity 缺口。

| 模块 | 原缺口 | 当前状态 | 证据 |
|---|---|---|---|
| Cry3DEngine | 世界表现缺真实 GPU 截图；“没有光照材质” | 光照材质已在（`d3e4f374`）；Vulkan（RTX A5000）与 OpenGL（Mesa Intel）真实 GPU 截图测试 PASS。D3D12/Metal 与其它平台 NOT RUN | `docs/design/world_presentation.md` 2026-12-13 补充 |
| CryAction | 只输出开火意图；命中、生命、死亡、弹道、客户端伤害裁决未交付 | 已交付：服务端即时命中与匀速弹丸、生命扣减、死亡、复活、伤害距离衰减、散布，经 Snowflake 复制到生产客户端；客户端不能自报命中 | `docs/design/items_weapons.md`；`online_session_network.md` 2026-12-11/12 各节 |
| CryAISystem | 不做 RVO 避障 | 与参考一致：参考用 `CAIRadialOccypancy` 占用图而非 RVO；该算法已逐行移植并接入 core_app（`--ai-occupancy-steering`） | `docs/design/ai_dynamic.md` 第 184–218 行 |
| CryAnimation | 骨骼遮罩只能单选 0–63 号关节 | 已交付：每层 128 个关节的启用位，旧掩码兼容 | `docs/design/animation_extended.md` 2026-12-10 |
| CryEntitySystem | 组件代替代理/扩展体系 | 设计取舍，保持不变 | `docs/design/core_style_runtime.md` 第 33 行 |
| CryInput | 只实现 Linux 和 Windows 后端 | 与参考一致：参考 PC 版也只有 DirectInput/XInput 与 SDL 两条后端 | `docs/design/input_extended.md` 2026-12-13 |
| CryNetwork | core_app 启用、生产关卡重建基线、跨连接共享 World、预测回滚、远端验收 | 前四项已交付到生产路径。共享 World：生产客户端的鼠标视角（参考 `rotateyaw`/`rotatepitch`，偏航为组件 19，俯仰为组件 20 且限 ±80°，`cl.invert_mouse` 对应 `cl_invertMouse`）写入自己的槽，经权威合并发布给其它连接，同一视角按参考客户端的做法旋转移动输入（`test_core_app_network_remote_client_view`、`test_core_app_network_remote_turn_move`）。预测回滚的空闲帧对齐有已记录的限制。远端 CI 覆盖三平台与 arm64，跨机与实体机 NOT RUN | `docs/design/online_session_network.md` 2026-12-14 清单；`input_extended.md` 2026-12-14 |
| CryPhysics | 跨平台浮点逐位一致没有完全保证；部分物理功能未纳入 arm64 测试 | 回放与扩展物理（布料、绳索、软体、破坏、载具、角色）均有跨架构金标准，`-ffp-contract=off`；扩展金标准已纳入 arm64 QEMU CI 并在 aarch64 -O0/-O2 本机核对 | `docs/design/physics_extended.md`；`Implementation_Status.md` 2026-12-14 合并一节 |
| CryScriptSystem | 不支持的类型直接返回失败 | 与参考一致（参考 `ToAny` 对 thread 等同样失败）；函数值已按参考转为引用 | `docs/design/lua_debug_binding.md` 2026-12-13 |
| CrySoundSystem | 真实听测、跨采样率、真机验证未做 | 跨采样率 DSP 已有 16 kHz、24 kHz、88.2 kHz 测试与 sinc 重采样模型对照；真实听测、麦克风/扬声器与声卡验证仍未做 | `docs/design/audio_extended.md` 第 374、390 行 |
| CrySystem | XML 是受限格式；插件只做哈希白名单 | XML：BOM、数值引用、硬上限已按参考语料对齐；插件：参考没有任何校验，哈希白名单比参考更严，不做 | `docs/design/system_extensions.md` 2026-12-13 各节 |

不在上表模块中、仍未覆盖的参考部分：CryFont（排版、字体描述加载、字形四边形、纹理槽缓存、myui 光栅化与 CPU 合成已移植，合成结果经 RHI 在真实 GPU 上逐像素一致，见 `docs/design/font_layout.md`；GPU 直接绘制字形四边形已交付，含 64 种混合组合、逐调用不可变资源及 Vulkan/OpenGL 真实 GPU 对照；统一 canvas 批处理接入和 D3D12/Metal 真机验收未做）、CryMovie（过场：样条、TCB 向量/旋转、离散轨道、播放（含在 Animate 中播放与停止序列）、序列与序列库（`<SequenceData>`）、参考 `CreateNodeInternal` 的全部八种节点（实体、导演、相机、控制台变量、脚本变量、材质、事件、组，含 ParentNode 关系）、导演的子序列轨道与父序列过场标志合并、实体节点的 Noise、LookAt、Sound、Expression、Facial Sequence 与角色动画轨道、相机的 FOV / 景深 / 焦点 / Shake 轨道、视图系统的相机交接与混合（真实设备上 Vulkan 与 OpenGL 截图核对）、视图震屏、ViewShake 与 ViewShakeEx 流图节点逻辑及其 break_flow/core_app 接入（含本地实体判定、Trigger/Frequency/Stop 端口激活、失败回滚与加载清理）、`Environment/Shake.cpp` 的距离衰减视图更新及 core_app 显式配置源接入（正式 Shake 单源关卡实体已接入（无绘制 id 8，多源与代理扩展体系未做）；Lua 沙箱已交付有界只读嵌套值查询，Lua Properties 已接入 `shake.lua`，显式源属性、位置与启用状态的 checkpoint v6 及 v5 读取已交付，MovieView 瞬态不随该切片序列化，见 `docs/design/movie_sequence.md` 第 55、58、65 节）、视锥默认值、YPR 转换数学与 Camera:Camera / Camera:CameraYPR 节点事件逻辑、VECTOR/标量输入激活、定期 Update 及 core_app 系统相机接入（含真实 Vulkan/OpenGL 对照），以及 core_app `--movie` 已交付；脚本变量节点已接入 core_app 的 director Lua 模块，材质节点已接入 core_app 命名材质（diffuse 同步 WorldObject；specular/shininess/自定义参数为运行时状态，未虚构 PBR 映射，emissive 已进入 WorldObject 着色器；opacity 已支持普通/透明分层、由远及近排序和透明禁用深度写入），角色动画轨道已接管 core_app locomotion 的 CPU 局部姿势并支持时长、混合、定位与停止恢复（walk/run 已有独立命名 clip 与选择/时长/seek 逻辑（初始数据一致保持基线），GPU 姿势验收已由 CPU 蒙皮上传路径交付（普通 cube，不是新增 SkinnedMesh 资产管线）），见 `docs/design/movie_sequence.md`）、Sandbox 编辑器（Break 用自有 myui 编辑器，不是移植）。`break_kernel` 与 `break_ai` 仍是独立静态库，接入 core_app 应用线，不链入 engine 主库。

## 现状核对（2026-12-22）

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-23）：只关闭远端关卡用户的 kernel Area 缺口

`b96c8aa7` 与 `de78776e` 让远端关卡用户按槽号/session 拥有 World Entity、`Position` 和 kernel Actor，并复用现有 Area tick/despawn 的 enter/leave 与滞后语义。trigger/sight 均输出 `event=level_user_area`；session swap 和关卡重载有真实 replay 覆盖。远端 enter 不执行本地用户的 Flow post、区域音效或 haptic，网络 schema 与 Snowflake 未改。

因此，上文 2026-11-30 的“远端用户与关卡玩法对象（区域、物品、载具、chaser）的交互”中，**区域的 kernel Actor 接入与事件观察**已交付；通用远端 trigger Flow 映射、物品、chaser 目标选择、用户间碰撞、渲染与存档仍未交付。直接测试、完整普通 CTest、ASan+UBSan 和固定 Snowflake 三条真实回路的实测边界见 `docs/design/core_app_integration.md` 同日补充。旧条目保留原文，当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准。本提交自身的远端工作流结果不在此预写。


## 补充（2026-12-23）：只关闭远端 Area/Flow 背包归属

`55d49a12` 复用现有 trigger Area → Flow 1001 → DELAY → AddItem，让物品 1 进入对应远端 Actor 的权威 kernel 背包。targeted post 不改变普通固定节点目标；离开或 session swap 按旧 Entity generation 取消未执行事件，避免重试和跨代继承。确定性 replay 覆盖两个独立入库、一个到期前换 session 和 NO_TRIGGERS；真实 Snowflake 生产客户端也取得一条服务端远端物品记录，本地物品为 0。

因此，旧缺口中的**内置关卡 Area/Flow 背包归属**已关闭；远端 trigger 的通用 Flow 目标映射、完整物品实体拾取/附件/respawn、拾取音效与 RMI、客户端背包复制/渲染/存档、chaser 目标选择、用户间碰撞仍未交付。八项 focused 和四项 CI/命名/配置/编码合同通过；sanitizer、完整 CTest 与远端工作流不预写。当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准，旧条目保留原文。


## 补充（2026-12-23）：只关闭生产 prediction slot 的持久身份 scope 接线

`f2ba9066` 让 8 个 prediction slot 在创建时就具有 `world_key=1` 的持久 id 映射，不再以 `--world-client-view` 为前提；`81234a93` 让 legacy publication 与 reliable log 的同一生产谓词在既有物理规则之后调用 `break_net_entity_scope_keep`。client-view merge 与 scope 使用同一映射和统一销毁路径，没有第二套 id。

映射存在性测试先编译 RED，随后 direct **177/177**。legacy/reliable 解绑测试先取得 **177 PASS + 2 FAIL**，接入后 **179/179**，网络 focused **5/5**；最终谓词改回 `return true` 的变异再次得到两项失败，恢复后全绿。正常可见性、delta、wire schema、消息 ID 和 Snowflake 未变。

因此只关闭“core_app 已计算生产视图但未执行持久身份 scope 校验”这一缺口。`break_aoi_compute` 输出到 `BreakNetEntityScope` 的组装仍是有意不接 core_app 的开放边界；BRWD/aspect 持久身份编码、跨 World 换级身份迁移、跨机/实体平台验收均不因此交付。旧日期段落保持原文，当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；sanitizer、完整 CTest 与远端工作流不预写。


## 补充（2026-12-23）：只关闭对端语音 PCM 播放接线

`5325c6f1`、`7ba567b5`、`f536d925` 将生产客户端的混合语音接入 AudioSystem PCM stream：lazy open、普通/concealment 全帧写入、2000 ms 有界背压、tick/flush 错误传播，以及生产 CLI 的 AudioSystem 所有权与销毁顺序。`--voice-relay` 在 remote 上成为播放 opt-in，`--audio=null|device` 与 `--audio-device` 复用既有选项；record、未知名称和 Null 后端均拒绝。

因此旧缺口中的“混音结果不经音频设备播放”已关闭为 PCM 数据路径。真实 peer + FAKE render 证明两路混合样本，生产 null 回路证明播放帧等于普通加 concealment 帧且样本数按 480 对齐。无播放配置的新计数仍为零，旧 voice_mix 行为未改变。

仍开放：真实听测与声卡验收、Opus、空间化、跨采样率听感、跨机和远端 Snowflake 实际执行。旧日期段落保持原文，当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；sanitizer、完整 CTest 与远端结果不预写。


## 补充（2026-12-24）：只关闭按连接选择性公开预测槽 `key_id` 的缺口

`--prediction-identity-self-only` 现可在 Runtime publication 与 reliable log 两条生产路径上按连接过滤组件 10：可见的其它 prediction slot 实体不再携带其 `key_id`，自己的身份保留，未知/未分配连接不获得身份。联合视图保持原实体 AOI/同组规则、权威 World、schema/hash、BRWD/aspect 和 Snowflake 不变；重连迁回原槽后按新连接重新确定自己的槽。

因此，旧缺口“按连接选择性公开 `key_id`”在本节限定的 prediction slot 范围内关闭。它是 Break 新增的隐私策略，不证明 CryENGINE 具有同名字段/选项，也不是任意组件的通用 ACL。`world_use_legacy_publish` 明确不支持并拒绝，没有宣称三条发布路径都支持。

双设备本机 Linux publication/reliable 回路、直接测试和生产变异已验证身份不跨连接泄漏；跨机、公网、实体平台、远端 Snowflake 和完整 CryENGINE parity 仍开放。旧日期段落保留原文，当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；sanitizer、完整 CTest 与远端结果见 `docs/Implementation_Status.md`，不预写。

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-24）：只关闭 BRWD/v2 每连接持久身份接收

BRWD/v2 在既有 v1 的 60 字节头之后增加目标映射 hash 与身份记录数，头长 72 字节；World records 保持 17 字节头及 payload，之后的 BIND/UNBIND 身份记录固定 17 字节。full 携带完整绑定集，delta 携带变更与最终完整映射 hash。`BreakNetEntityMap` 的 clone/reset/commit 把映射候选与 last-confirmed 分离；`break_world_delta_wire_apply_identity` 先重建 target、校验一一对应、实体存活和 hash，World 成功后才无失败提交映射。旧 v1 字节、默认配置及旧 rebuild/apply 入口不变，后者明确拒绝 v2。

World Session 的 `identity_capacity` 默认 0；显式启用后，每个打开的连接有独立接收 map。drain 前不改变 World/map/baseline，成功后只推进当前连接，失败保留 last-good 并产生 NEED_FULL。close/reopen 清空映射，rebaseline 在新 full 成功前保留最后确认值。固定 Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`、BRFG/envelope/Session 和消息 ID 未改。

focused 普通与 Clang ASan+UBSan+LSan 均 **6/6 PASS**；直接 fuzz 2000 次为 **587 accepted / 1223 rejected / 190 over_limit**。真实双 socket/Session 用例 `world_session_two_sockets_apply_independent_brwd_v2_identity` 覆盖 A/B 不同 full、各自 BIND/UNBIND/重绑、B hash 错误不影响 A、B full 恢复后再 delta 和 close/reopen，loopback 合计 **11/11 PASS**。共享 map、失败仍 ACK、full 不替换映射等生产变异均判红并恢复。

本节只关闭库与 World Session 的 BRWD/v2 每连接接收。**aspect 线上格式、core_app/Runtime adapter、权威映射自动生产发布、跨 World 换级身份迁移、跨机/实体平台验收仍未交付**；真实证据仅为本机 Linux TCP socket/Session 回路，不是 TLS、core_app、跨机或完整 CryENGINE parity。旧日期段落保持原文，当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；完整 CTest 与远端结果见 `docs/Implementation_Status.md`，不预写。

本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-25）：只关闭 Aspect 持久身份线上编码

`af63fbea` 增加可选身份绑定、查询和 BRA2 编码，`313e3213` 增加原子 apply、控制记录与 gen2 生命周期，`4d68398c` 完成 AOI 与真实 Session socket 验收。默认配置和启用但未绑定对象仍为 BRA1；BRA2 只在 offset 20..27 增加非零 `persistent_id:u64le`，epoch 从 offset 28 开始，schema hash、BRFG、消息 ID 和固定 Snowflake 不变。

接收端仍要求线传 handle 对应的 pre-adopt live 对象。合法首包可学习身份，但身份、值、active mask 和 record epoch/hash 只在完整校验后一起提交；DORMANT/DESTROY 控制记录遵守相同原子边界。live 对象不可改绑，显式退休后的 gen2 可复用 id，旧 gen1 包仍 STALE。persistent id 不会触发自动创建、换 handle 或跨 World 隐式迁移。

因此，旧缺口中的 Aspect 线上身份表达与库级/AOI/真实 Session 关联已关闭。仍开放：core_app aspect 持久身份生产启用与自动权威身份生成、跨 World/跨 handle 迁移、共享 live World；core_app 现有 Aspect Store 全部显式关闭该开关。BRA2 不等同于 BRWD/v2 的 World+映射迁移事务，也不关闭权威 simulation 合并或完整 CryENGINE parity。Tasks 1–3 的最终 focused CTest 为 `5/5 PASS`；Task 4 最终门禁与远端结果以 `docs/Implementation_Status.md` 的实际记录为准。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：只关闭 core_app Aspect 持久身份生产接线

`962d3576`、`fcce8ad5`、`39dfa21a` 关闭了旧缺口中的固定 core_app 生产接线：`--aspect-identity` 默认关闭且独立于 `--world-identity`，服务端要求 Aspect replication 并绑定固定 id **1/2**，生产 remote 只 pre-adopt 固定 handle 后学习合法 BRA2 中的自定义 id。默认路径仍是 **BRA1**，BRCE 继续使用原 handle-derived id，验收 target 为 **4294967298**。

两种拓扑分别验证：生产服务端/独立客户端学习 id 1/2；canonical peer/生产 remote（及公共组件 driver）学习 source **1234605616436508552**、target **2464388554683811993**。最终修正的 ready 配对对启用/未启用生产 remote 重放相同 level/combat prelude 和完整 BRA2；未启用方 `errors=1`，保留 World applied=1、combat shots=1、damage=1、health=93，但 Aspect initializations/applied/rejected/drained/projection/identities 全为 0。首个 completed packet 在任何 Aspect commit 前被拒绝会销毁半初始化 receiver。实测 Task 1 transport **190/190**、focused **2/2（10.84 秒）**，Task 2 新旧回路 **2/2（48.47 秒）**，Task 3 direct **10/10**、当时 focused **10/10（32.08 秒）**。本地 CI 选择注册 **79**、新项 **2**、语义 **1/1 PASS**，远端工作流 **NOT RUN**。

仍开放：动态 Aspect id 分配、跨 World/跨 handle 迁移、共享 live World 和权威 simulation 合并。生产服务端/生产客户端专用 Aspect 回路 **NOT RUN**；不能把上述两种拓扑拼接成该结论。跨机、公网、实体平台、QNX、`#326`、全进程 core_app TSan 和完整 CryENGINE parity 也保持开放。Task 4 的本地 sanitizer、完整 CTest/fuzz、七项合同与最终 HEAD archive 结果以 `docs/Implementation_Status.md` 的实际记录为准。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


验证补充（2026-12-26）：上一追加段关于“生产服务端/生产客户端专用 Aspect 回路 NOT RUN”的时点边界已收窄。既有生产 projectile 三进程测试原本就覆盖生产双端 BRA1 Aspect；新增 `test_core_app_network_remote_projectile_production_aspect_identity` 在同一拓扑上交付 BRA2 身份验收。生产 remote 从线上学习 source/target id 1/2，默认四项继续 BRA1 且身份 0/0。launcher 未接线和 remote opt-in 缺失两种 RED 均已实测，恢复后新旧 **2/2 PASS（2.69 秒）**。

这只关闭固定对象的本地生产双端身份回路缺口，不关闭动态 Aspect id、跨 World/跨 handle 迁移、共享 live World、跨机、公网、实体平台、QNX、`#326` 或完整 CryENGINE parity。完整门禁与远端结果以 `docs/Implementation_Status.md` 为准。


## 补充（2026-12-26）：只关闭 Aspect AOI Real 本地 generation 退休

`1a75065f` 交付 `BreakAspectReplication` 的显式两阶段退休，`c400df77` 与 `585b59bc` 交付多连接、失败、BRA2 和真实 AUTH/BRFG/TCP Session 验收。retire 先退出空间索引并安排每连接 DESTROY，再在全部可见连接收尾后销毁本地 Store generation；pending DORMANT 会升级为 DESTROY，预算/发送失败和未完成的其他连接会保留 pending，disconnect 可解除该连接的阻塞。

因此，本线不再缺少上述**本地 AOI Real generation 的显式退休生命周期**。远端 DESTROY 仍只清 active mask，BRA2 identity/find_identity 保留原 handle；gen2 槽位复用要求远端显式 adopt，不是远端 generation 或身份迁移。直接 **21/21** 与真实 Session **16/16** 的详细 RED/GREEN、变异和门禁证据见 `docs/Implementation_Status.md` 及对应设计文档。

仍开放：**Aspect 跨 World/跨 handle 迁移与共享 live World**。本项也不提供 core_app 自动退休、动态身份分配、权威 simulation 合并、跨机/公网/实体平台验收或完整 CryENGINE parity；QNX 与 `#326` 不因此关闭。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：只关闭 Aspect 显式跨 handle 身份切换

`2591fbec` 交付同一 `BreakAspectStore` 内的 owner 显式身份切换，`127081e2`、`cfa3929e` 和 `cb1277cd` 分别交付同槽/异槽 AOI 组合、强化旧包/身份断言和真实 Session gen2 验收。API 完整预校验后才原子提交，任何失败不改变身份、值、active mask、revision、record epoch/hash 或 schema 状态。同槽 target 必须是严格下一代，异槽 target 必须 unused 且不属于旧退休代；used target 包括空 placeholder，防御性 live-id 冲突同样拒绝。

成功只移动 live id 关联并退休旧 source，不搬值、active/revision、自动编码器历史或 record epoch/hash。target 保留 schema lock/hash，从无可读值和全零 fresh 状态开始，后续由 BRA2 **epoch 1 baseline** 重建。remote owner 必须先显式 cutover，再让 authority 计算并发送 replacement baseline；独立 no-migrate 负例保持 `STALE`，旧 gen1 包在成功后仍不能修改 replacement。

实测 direct **27/27**、replication **23/23**、真实 Session **18/18**、focused **5/5**；fresh-epoch 和 stale 误记 applied 两类变异分别取得区分性 RED，并按原 SHA-256 恢复。Task 2 审查补强的异槽重放后 identity 与 BRA2 magic 断言已合入。详细 TDD、变异和最终门禁只按实际结果记录于 `docs/Implementation_Status.md`。

因此关闭的只是**单连接、同 Store、owner 显式跨 handle 身份切换**。仍开放：**Aspect 自动/跨 World 迁移与共享 live World**；多连接自动协调、拒绝后的自动重发、core_app 自动对象替换、权威 simulation 合并、跨机/公网/实体平台、QNX、`#326` 和完整 CryENGINE parity 也不因此关闭。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：关闭显式迁移 automatic-encoder 的覆盖 Minor

`ecc11c99` 新增两个公开 API direct 探针，实测 **30/30**、focused **5/5**。同槽/异槽成功路径从非零 source/旧 target automatic 历史出发，第一次 replacement 自动 baseline 必须为 BRA2 epoch 1；同槽错误下一代与异槽 used-target 拒绝后，最近自动包可逐字节重放，下一包继续使用原 epoch 序列，source/target 的身份和值状态不变。

这是覆盖补强，没有生产代码变更。保留目标 encoder 历史与拒绝时清 source 历史的临时变异分别变红，恢复后源码 SHA-256 与基线一致并回到 **30/30**。因此原切片“nonzero automatic-encoder history preservation/reset probes 未补”不再成立；开放能力仍是 **Aspect 自动/跨 World 迁移与共享 live World**，多连接协调、QNX、`#326` 和完整 CryENGINE parity 不因此关闭。


## 补充（2026-12-26）：只关闭 Aspect 显式跨 Store 身份 handoff

`145858cf` 交付两个独立 `BreakAspectStore` 间的 owner 显式身份 handoff，`d0fa9310` 和 `6954240f` 分别交付 AOI 组合与真实双 Session/socket 验收。两个 Store 必须同 owner、同 schema hash、启用 persistent identity，source/target 完整 handle 不同；全部 source/target、双 Store 全槽 id 冲突和 generation 校验先于首次写入。source gen max 返回 OVERLOAD，失败保持双 Store 身份、值、active/revision、record/encoder 和 schema 状态不变。

成功只延续非零 id，source 退休，target 从无可读值和全零 fresh 状态开始，由目标 World 的 BRA2 epoch 1 baseline 重建。不同 handle 防止旧 World epoch 1 包命中 replacement。实测 direct **35/35**、replication **25/25**、Session **19/19**、focused **5/5**；真实 socket 到达/drain 分界和旧包 applied/rejected/drained 计数均有断言，临时变异均取得区分性 RED 并按原哈希恢复。

因此本项关闭的只是**同进程、单 owner、应用显式的跨 Store 身份连续性原语**。仍开放：**Aspect 自动/跨 World 状态迁移与共享 live World**；值/状态/schema 转换、自动/多连接协调、跨进程事务、core_app 自动换 World、权威 simulation 合并、跨机/公网/实体平台、QNX、`#326` 和完整 CryENGINE parity 不因此关闭。


## 补充（2026-12-26）：只关闭同进程 Aspect 跨 Store 状态接续

`8ce7ef59` 交付 `break_aspect_object_migrate_state_across_stores`，`1eeda199` 交付真实双 socket 状态/身份对照。新 API 与身份 handoff 共用全部预校验，复制 active Aspect 原始值/长度、active mask 和 dormant；未激活历史不复制，目标本地 revision、record 和 automatic encoder 从 fresh 状态开始。

四种类型、零长度 BYTES、dormant、不同 stride、拒绝原子性和第一次 epoch 1 baseline 均有直接覆盖。实测 direct **39/39**、Session **20/20**、focused **5/5**；漏拷值、误复制 epoch 和屏蔽 active mask 的变异均取得区分性 RED 并恢复。真实路径在 baseline 前值已可读但 record=0，drain 后 record=1，旧包不能改写 replacement。

因此关闭的是**同进程、同 owner、同 schema 的显式 active 状态接续**。仍开放：**Aspect 自动/跨 World 持久化与共享 live World**；版本化 blob、跨进程/跨机、schema 转换、authority 自动同步、自动/多连接协调、core_app 自动换 World、QNX、`#326` 和完整 CryENGINE parity 不因此关闭。


## 补充（2026-12-26）：只关闭 Aspect 普通换级每连接 baseline

`43198d75` 交付每连接 `break_aspect_replication_force_baseline`，`191580be` 补强拒绝原子性，`80f01bc6` 接入 core_app 单调 level 水位。force 只清指定 ghost 的 `baseline_sent`，保留 attempted、dirty、pending leave 和其它连接；只有非零旧水位落后才请求，首次/迟到连接走原 baseline，发送失败由 ghost 重试而不重复 force。普通换级继续使用原 Store、persistent id、完整 handle 和 authority revision，远端 owner drain/apply 后才推进 record。

直接 direct **41/41**、replication **28/28**、Session **20/20**、core transport **191/191**；真实生产服务端/正式 remote 组合 **6/6**，CTest 注册 **732**。`level_baselines` 仅是成功换级 force 请求数，不是送达或 apply 数；E2E 保留自主 chaser 的自然 dirty，不添加伤害或 dirty 驱动。

因此关闭的只是普通换级时值不变也按既有连接重发完整 active baseline 的缺口。**Aspect 自动跨 Store/跨 World 持久化与共享 live World 仍开放**；显式跨 Store 身份/状态 handoff 不是自动迁移，本项也不提供多连接协调、跨进程事务、权威 simulation 合并、QNX、`#326` 或完整 CryENGINE parity。最终本地门禁与 clean 结果见 `docs/Implementation_Status.md` 实际收据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-26）：只关闭服务端武器射程上限

`1fda992f5af83762741addde73a1cb0f45698e56` 与 `735603c0808ec964996fe4e2fe2c42849d33ef4a` 交付 `BreakKernelWeaponDesc.max_distance`、只读查询、Session 两条路径的请求收窄、kernel hit provider 前的独立封顶，以及 core_app 显式 **2000.0f** 配置。描述符 **0 仅为旧配置的无限射程兼容**；较小客户端值不放大，较大值封顶而不作为协议错误拒绝。注册/查询失败保持原子性，非 owner 查询被拒绝。

有 server-origin 的测试直接鉴别收窄后 claimed 点对应的服务端方向，并另查最终 ray 长度，防止 kernel 第二层掩盖 Session 第一层缺失。projectile 仅验证同一瞄准方向与既有服务端 **speed/lifetime** 权威；实际飞行不采用新的距离积分或 lifetime 换算。**逐武器 projectile 飞行距离、通用 BRCF 相机/真实 muzzle 和完整 BRCF parity 仍未交付。**BRCF/BRCE/BRPJ wire 与 Snowflake 未改变。

最终内部计数为 weapons **32/32**、combat **12/12**、Session **59/59**、core_app combat **35/35**，八项组合 **8/8 PASS（24.04 秒）**，CTest 注册 **732**。本项不关闭共享 live World、跨 World 持久化、跨机/公网/实体平台、QNX、`#326` 或完整 CryENGINE parity，长期 goal 不 complete。Task 3 完整本地门禁和 clean 收据见任务报告。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-26）：只关闭 Projectile 服务端实际射程缺口

前节所述“逐武器 projectile 飞行距离未交付”是前一切片的时点边界；`a05c689d9fae97d73616110ee192cea6acba169d` 与 `59f714051e8e9d840666a37bd2da26dc2e6abbdb` 只关闭这一缺口。发射从实际 `shot.fire.weapon_id` 对应的注册武器复制射程到私有 slot，并清零 `distance_traveled`。公共 launch/view/API、Session 配置、BRCF/BRCE/BRPJ wire、registry、Snowflake、core_app CLI 和 CTest 注册均未增加。

advance 保持 deadline 优先，以含继承速度的实际 velocity 计算 raw delta；raw length 达到或超过 remaining 时，同时收窄 provider 长度与 candidate。provider 前不改 slot，provider、有效伤害或伤害应用失败不提交位置/累计。边界内 IMPACT 和 BLOCKED 优先；MISS 才提交 candidate/实际段长，再在边界计 EXPIRED 而非 advanced。`max_distance=0` 保留旧无限射程兼容，lifetime、speed/speed_scale、damage drop 和既有完成回调不变。

直接 projectile 从旧实现 **33 PASS + 3 FAIL / 36** 到 **36/36**，三种生产变异均实际 RED 并精确恢复。真实 Session 对照以 lifetime=100 排除寿命到期：speed=10、射程 0.05、dt=0.5 的 raw length=5 被收窄为 0.05，最终 RETIRE_EXPIRED、无 DAMAGE、仅 SHOT、active=0；旧实现与段长变异均为 **59 PASS + 1 FAIL / 60**，恢复后 **60/60**。core_app combat **35/35**，七项组合两轮 **7/7（26.57/23.73 秒）**，CTest 注册 **732**。

本项没有建立通用弹道模型、客户端预测或完整 BRCF parity；共享 live World、跨 World 持久化、跨机/公网/实体平台、QNX、`#326` 和完整 CryENGINE parity 继续开放，长期 goal 不 complete。Task 3 的 sanitizer、完整门禁、archive/clean 结果以 `.superpowers/sdd/2026-12-26-projectile-server-range/task-3-report.md` 的实际记录为准。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：只关闭 core_app 固定零冷却自动开火缺口

Task 1 原始提交 `3ce681bc` 和最终修复 HEAD `5a68bb5c`、Task 2 `5ae7bb32` 只关闭“正式 remote 按住 fire 仍只有物理按下边沿一发”的窄缺口。新内部 automatic 配置默认 **off**；held 由既有 ActionMap `CORE_APP_ACTION_FIRE.down` 求值，并在跨模式切换的 key/pad 事件后刷新。每个新接受快照在全部同快照事件应用后最多提交一个 slot：physical edge 优先，否则仅 held 且未 quit 时提交一个 repeat；release/quit/stale 不生成新 repeat。

edge/repeat 继续占用既有 RemoteFireSlot，复用 FIFO sequence、prepare/mark_sent、SHOT ACK、prefix compaction、pending/done 和 sent-unacknowledged 背压。repeat 满槽只增加 `fire_backpressure`，不覆盖旧 slot、不使快照失败；physical edge 保留原 OVERLOAD。`--auto-fire` 只对正式 `--connect` 与输入 scenario 同时存在的路径有效，两个负路径均 exit 2。没有新 wire、hold 协议、自动武器协商或 Snowflake 改动，服务端固定零冷却、ammo、命中和伤害规则不变。

真实生产 fixture 为 tick 55 瞄准、60 press、65 release、400 quit，接受 tick 60–64 快照后精确生成 **edge=1、repeat=4**。动态 World 下 auto 组实测 **5 SHOT/5 DAMAGE、sent=ACK=5、pending=0、backpressure=0**，默认 off 对照为 **1 SHOT/1 DAMAGE、sent=ACK=1、repeat=0**。release 后允许发送已排队 slot；同批可共享 `view_tick`，跨批不得回退，release 后不生成新 repeat。Task 1 实现者 direct **36/36**，Task 2 实现者 focused **5/5**，主会话交接复跑 focused **5/5**，CTest 注册/复跑总数均为 **733**。

Task 3 实际完整回归为 **733 = 729 PASS + 4 既有 SKIP + 0 FAIL**，fuzz **37/37**、七项合同 **7/7**，默认全部目标与 **30** 个显式 fuzz targets 构建成功；TSan **1/1**。ASan+UBSan+LSan 的注册 CTest **1/1** 与 driver 三个直接自检均通过、无诊断，但 driver 没有 `add_test`，不能伪写为 2/2。完整本地收据与 archive/clean 边界见 Task 3 report。

## 补充（2026-12-27）：只关闭 core_app 权威客户端视角只读快照缺口

`8a7d6847` 与 `d98516f4` 只关闭“正式 remote 的组件 19/20 已合并到 authoritative World，但 core_app 没有带 session/level 生命周期的只读消费快照”这一窄缺口。每连接快照仅在当前连接自己的 authority merge 成功且实际写入后，从 `world_authoritative` 读取组件 19/20；staged 完整后一次提交。diagnostic inbound 未 tick 的变化、rejected merge、他人 slot 和非可写组件不推进快照；当前代拒绝保留上一份有效值，缺任一组件则不发布半快照。

open/close/rebaseline 分别在新授权、断线和换级时清理快照，查询再核对 `world_open`、当前非零 session 与 level generation。输出先清零；非法参数返回 INVALID，未启用/未 merge/旧 session/旧 level 返回 OK + 全零无效快照。`yaw=0,pitch=0` 是合法 +Z 视角。方向换算取 wrapping yaw 的低 16 位和有符号 pitch，量化分母为 65536，API 不分配、不加锁、不访问网络、不写 World。

生产服务端在成功提交后通过查询追加 `event=network_authoritative_view`，真实 server + 正式 remote + TLS/AUTH-v2 + Snowflake 回路精确检查 slot、session、level、原始 yaw/pitch 和方向 `(0.272432,0.295235,0.915760)`，并保留原 sent/merged/raw landed 断言。诊断事件不是送达、交互或开火计数。

因此交付的是 **authoritative-only 只读快照及诊断**，不是通用交互或 LOS，不表示 BRCF 已使用合并视角，也不交付共享 live World、跨 World 持久化或完整 CryENGINE parity。原“服务端读取合并的视角组件 19/20（交互与视线）”开放项继续保留；跨机、公网、实体平台、QNX 和 `#326` 也不因此关闭。Task 3 本地门禁、Task 1 等价变异事实与 archive/clean 只按实际结果记录。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

因此仍开放的包括：**通用非零冷却自动武器节奏、武器模式协商、可靠拒绝回执、新 hold wire、完整 ActionMap activation/修饰键、真实 muzzle、共享 live World、跨机/实体平台、QNX、`#326` 和完整 CryENGINE parity**。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：只关闭远端单载具进入的权威视角目标门

`ff666dd2` 与 `f5f9dbbf` 关闭的是“权威视角只读快照没有真实玩法消费者”的窄缺口：view 与 interact 在同一服务端应用 tick 进入 intent；开启 client-view 后无有效快照 fail-closed，未开启则保持 legacy。进入先检查既有 **3 m** 水平 reach，再对人物 +0.25Y 眼位到 chassis 中心的方向与权威视角做归一化三维严格 **dot > 0.8**。缺 applied intent 或非法方向拒绝；local enter、exit、驾驶和 session leave 不变。

旧 **7/8** 字段录像仍按零 view 解析，新 **12** 字段录像保留三个 f32 bits，replay 不重新访问网络。Cry v3.1.2 参考 `CInteractor` 的 `"p"` 查询和严格 dot 阈值只约束这个单候选入口，**完整 Interactor、通用候选/AABB/AABB fallback、物理 LOS、BRCF 视角约束仍开放**。原“交互与视线”开放项不关闭，共享 live World、跨机、QNX、`#326` 和完整 CryENGINE parity 也不因此完成。

真实 server/正式 remote 回路保留 legacy/view 对照和 record→replay 完整事件一致。离线 tick 60 的 +X 因实际 dot 约 -0.332 修为 +Z（约 0.913），正式 remote 首次鼠标修为 0.1，没有放宽事件期望。supervisor 的内层超时、STOP 外层 SIGKILL 与 CTest 硬超时故障均已在 Linux 实测回收；非 Linux PDEATHSIG 和 `select` 计时未实测。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：只关闭远端单载具视线段/AABB fallback 缺口

`576f0ed7` 和真实生产 `8f8a4270` 只关闭“唯一载具在 reach 内、中心 dot 失败时缺少 Cry 默认目标盒 fallback”的窄缺口。chassis 世界 AABB 使用完整旋转，线段/AABB 以三个盒轴和三个叉积轴的严格分离 SAT 判定；接触、内部起点有效，精确空盒、反向 bounds 和 NaN/Inf 拒绝。生产顺序保持 **reach → dot → box**，dot winner 不经 AABB 二次否决，只有 REQUIRED|VALID 可进入 fallback，legacy/no-VALID 行为不变。

fixture 方向 bits **3210656048 1050693244 1052966569** 的中心 dot 为 **0.710799**，盒内非中心目标距离 **1.837998**；因此 tick60 不是伪装的 dot 成功。原超距 tick1=0、enter60=1、exit70=1、enter80=0、enter90=1、100 条记录、101 quit 和 legacy 五事件均保留，旧 7/8 与新 12 字段录像格式不变，local enter、exit、驾驶、session leave 和物理不变。

仍开放的是**完整 Interactor、通用多候选及全局 dot 优先/box tie-break、物理遮挡 LOS、OBB/render bounds、BRCF 视角约束、共享 live World、跨机/公网/实体平台、QNX、`#326` 和完整 CryENGINE parity**。原“交互与视线”开放行不关闭，长期 goal 不 complete。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-27）：只关闭Cry兼容255关节容量缺口

旧“只能单独选择0–63号关节”早已由每层0–127 `joint_enabled` API关闭，不再列为当前缺口。最终生产 `467bfb17be81e99a4769299a40ed370d1966a1aa` 只关闭共享骨架仍限128的问题：`SKELETON_MAX_JOINTS=255u`，有效索引0–254，CPU混合、parent/socket/IK、LOD、BANM/BSCN/glTF和GPU双姿态统一容量；公开struct调用方须整体重编译，旧C源API与低关节golden不变。

BANM/BSCN接受255/254并严格拒绝256/255；glTF对更多源关节继续保留Scene计数、告警，在Skeleton边界截断255并clamp顶点索引到254。`370a8600` 保留并验证256源关节Scene计数，`17bd6ff7` 在真实Intel/Mesa OpenGL验证joint254 current/previous/MRT/LOD fade；每slot **32640 bytes**、previous **16320 bytes / 1020 texels**。Vulkan、D3D12、Metal **NOT RUN**，静态shader构建不冒充平台GPU验收。

本项不交付 **16 virtual layers、255以上有效关节、完整CryAnimation、多平台真实GPU、任意大资产、QNX、`#326` 或完整CryENGINE parity**；长期goal不complete。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：只关闭Cry兼容16层CPU动画混合容量缺口

上一节的“16 virtual layers”开放表述由本项仅收窄为固定CPU容量已交付。最终生产 `7f2f1c39c2330964c792a343cec915e4feb67429` 把 `ANIM_MAX_LAYERS` 从8扩为 **16**，有效层索引 **0–15**；沿用255关节容量，有效关节索引 **0–254**。层16和关节255及更大索引拒绝且保持原子性，旧低层API、golden和64位掩码不变。

公开 `AnimBlendState` 含16个定长 `AnimationLayer`，调用方必须整体重编译，无动态分配。测试覆盖高层override顺序、层15 additive和关节254禁用、单槽crossfade、高层事件及locomotion层14/15；从层15开始因需要层16而原子失败。Task 1五个新用例在旧8层实现上全部RED，Task 2五项独立生产变异均RED并恢复；最终直接animation **56/56**、locomotion **8/8**，两项CTest **2/2 PASS**、四项focused **4/4 PASS**。

仍开放的是**每层FIFO、多动画队列、额外Cry权重、完整virtual-layer调度、动态参考差分、255以上关节和完整CryAnimation/CryENGINE parity**；本项不声称完整虚拟层或CryAnimation对等。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：只关闭Cry兼容整层关节遮罩缺口

最终生产 `b89a83e5ef2ac826dcdfc9f9e6f8bf77b05fc333` 新增 `bool anim_layer_set_all_joints_enabled(AnimBlendState *state, u32 layer, u8 value)`，只关闭逐关节设置之外缺少整层开关的窄缺口。对非NULL状态及层 **0–15** 返回 `true`，0/1/2/3按最低位写为0/1/0/1；当前 `bone_count` 决定写入长度，关节容量仍为 **0–254**，较小状态的容量尾部不变。空骨架成功且不改变状态；NULL和层16及更大索引返回 `false` 且完整状态不变。

公开struct布局不变，旧逐关节API与64位mask继续组合，目标层之外的启用位保持隔离。真实姿态验证整层禁用后关节0/63/64/254为0/0/0/0，启用后为4/6/8/10，旧mask只选bit 0时为4/0/8/10，相邻层14关节1保持12。Task 2六项安全变异均RED并恢复，最终focused **4/4 PASS**、直接animation **58/58**。

仍开放的是**每层FIFO、多动画队列、额外Cry权重、完整virtual-layer调度、动态参考差分、255以上关节和完整CryAnimation/CryENGINE parity**；本项不声称完整虚拟层或CryAnimation对等。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：只关闭Cry兼容单位区间additive weight缺口

最终生产 `755268d38ac79bea4b4ea2bd71cd4f300c4839bf` 在 `AnimationLayer` 增加独立 `f32 additive_weight` 和 `anim_layer_set_additive_weight`，只关闭现有layer weight之外缺少单位区间additive乘子的窄缺口。层 **0–15** 可调用，weight必须有限且在 **[0,1]**；NULL、非法层、负数、大于1、NaN和±Inf原子拒绝，有效调用只写目标层。

层0默认 **0** 且不乘，层1–15默认 **1** 并与clamp后的现有weight相乘，override/additive都生效。真实手算姿态为 **4.5/5**，crossfade为 **1.5/2**，play/stop保持0.25；公开struct布局变化要求整体重编译，默认行为和旧golden不变。Task 2七类变异（第4类双向）均RED并恢复，最终focused **4/4 PASS**、直接animation **61/61**。

仍开放的是**原始越界/NaN/±Inf数值parity、每层FIFO/多动画队列、完整五因子权重链（含全局multilayer、动态blending和transition）、动态参考差分及完整CryAnimation/CryENGINE parity**；本项不声称完整虚拟层、完整权重链或CryAnimation对等。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：只关闭Cry兼容二值multilayer门控缺口

最终生产 `d26b0bd0afc668cc51838cf957cd37d9f68bda46` 增加每层 `bool disable_multilayer` 和 `anim_layer_set_multilayer_disabled`，只关闭单基础clip下缺少二值multilayer开关的窄缺口。全部层默认false；层 **0–15** 的成功调用只写目标层，NULL、层16及更大索引原子拒绝。只有层0 flag控制层1–15，其他层flag被存储但不参与门控。

层0基础层始终保留，override/additive在additive-weight乘法后共同接受0/1门控；真实结果为 **5→4→5** 和 **6→4→6**。play重置目标flag，stop/crossfade保持，crossfade中点/完成后为 **6/8**。公开struct变化要求整体重编译，默认行为和旧golden不变。Task 2八类变异（第4类双向）均RED并恢复，最终focused **4/4 PASS**、直接animation **64/64**。

仍开放的是**多基础动画的transition-weighted分数汇总、from/to独立flags、任意浮点multilayer setter、动态blending、transition/FIFO与多动画队列、动态参考差分及完整CryAnimation/CryENGINE parity**；本项不声称完整虚拟层、完整权重链或CryAnimation对等。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：只关闭Cry兼容线性layer blend包络缺口

最终生产 `22fb25004f305dd0b4896a2621d5633b3bb0a5e2` 增加每层 `layer_blend`/`layer_blend_time` 与 `anim_layer_fade_in`/`anim_layer_fade_out`，只关闭非基础层缺少独立线性包络的窄缺口。API仅接受层 **1–15** 和有限非负duration，NULL、层0/16+、负数、NaN和±Inf原子失败。fade-in从先前blend恢复，fade-out在active=false后继续采样至零，随后冻结clip time；公开struct布局变化要求整体重编译。

求值以 `time=max(duration,0.00001)` 更新 `clamp(blend±dt/time,0,1)`，零duration在dt=0不变、正dt到端点。手算验证fade-in **4/5/6/8**、fade-out **7/6**、中途恢复 **0.75/7**、clip-crossfade **9.25→4** 和零duration additive **6→4**。layer/additive weight之后乘layer blend，再由multilayer门控屏蔽，override/additive共用；层0不参与包络。旧play/stop、fresh crossfade和locomotion均迁移到即时1/0与time=0，默认输出和两个旧golden保持。

Task 2九类变异（第7类双向，第8类play、fresh-crossfade、locomotion分别）均RED并精确恢复，最终focused **4/4 PASS**、animation **68/68**、locomotion **8/8**。仍开放的是**基础层fade、负duration、per-animation transition、多动画FIFO与到零后的队列移除、动态参考差分及完整CryAnimation/CryENGINE parity**。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：只关闭Cry兼容两项顺序动画队列缺口

最终生产 `4db9474d6242617b9db76bea57bd7e3c7329f10d` 只关闭每层完全缺少顺序后继的窄缺口：当前clip之外可保存一个待播clip，`anim_layer_queue_count` 报告0/1/2，第三次入队原子拒绝。空层首次入队立即play；公开struct布局变化要求整体重编译，无动态分配，旧golden不变。

looping保持待播项；非循环到尾和fade-out到零均在旧事件/采样及全局fade-done后推进，新项time=0并从下一次求值显示。fade-out到零且无待播项时weight/count归零，后续time冻结。play/stop清待播项，fade-in/fade-out/crossfade保留，locomotion清除覆盖层对的待播项。Task 2九类变异均RED并精确恢复，最终focused **4/4 PASS**、animation **72/72**、locomotion **9/9**。

仍开放的是**八项活动队列容量、同时活动多动画、delay/repeat/start-after flags、独立per-animation transition、deferred queue、动态参考差分及完整CryAnimation/CryENGINE parity**；本项不声称完整Cry FIFO或CryAnimation对等。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：只关闭两项FIFO存储上限

Cry参考 `SkeletonAnim_Queue.cpp:712-725` 使用动态 `push_back`，8是 `MAX_EXEC_QUEUE` 活动执行窗口而不是FIFO总容量。最终生产 `415341cc9ca84ffffb5f6c84b8affb1e540e5d8c` 因此把Break两项存储扩为当前项、内联首待播项和动态尾队列；第三项起可继续追加，不再有第3/9/17项的固定容量拒绝。OOM和计数/字节溢出仍原子失败。

每项保存clip/speed/loop；每次求值只推进一个队首，tail 0补入内联并左移余项，旧事件/采样/fade-done顺序不变。play/stop/locomotion清逻辑队列但复用容量，fade/crossfade保留完整FIFO，destroy释放。拥有状态禁止浅拷贝后分别destroy，公开布局变化要求整体重编译。

Task 1取得编译RED、存储后 **80 PASS + 2 FAIL / 82** 和locomotion **8 PASS + 1 FAIL / 9** 的行为RED，修复后focused **4/4 PASS**、animation **82/82**、locomotion **9/9**。九类Task 2变异均RED并恢复；destroy变异由LSan实际报告576字节泄漏，恢复后无诊断。

本项只关闭两项存储上限。**八项活动执行窗口及transition权重、同时活动多动画、delay/repeat/start-after flags、独立per-animation transition、deferred queue、Cry超16项性能告警、动态参考差分及完整CryAnimation/CryENGINE parity**仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：只关闭FIFO超16项性能告警缺口

Cry `SkeletonAnim_Queue.cpp:712-725` 在成功 `push_back` 后按完整FIFO条数执行 `>16` 告警；`>128` 只有注释。Break生产 `9bf9ffd8fe103489ab3098eff21495544b0d6a12` 采用相同可观察边界：第17、18…次成功追加各一条WARN，失败入队静默，129项成功且不新增ERROR/FATAL。

真实LogSink验证16/17/18阈值、OOM与计数溢出静默、恢复后重试、17..129共 **113** 条WARN和最后129条消息。无生产告警时取得 **82 PASS + 1 FAIL / 83** RED，实现后focused **4/4 PASS**、animation **83/83**、locomotion **9/9**；四类变异均RED并精确恢复。

本项只关闭超16项性能告警，未交付Cry模型资源路径前缀。**八项活动执行窗口、同时活动动画、复杂flags、独立transition、deferred queue、动态参考差分和完整CryAnimation/CryENGINE parity**仍开放。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：只关闭两项活动override transition子集

`ea62175676b1b1fac10ce0459203a0fc0c1d6fcb` 将此前完全缺少同时活动动画的缺口收窄为两项override实现。第二项立即活动，priority按Cry公式推进，原始1-p/p权重经shaping；两项独立time/event/TRS采样，旧4新8得到4.4/6/8。旧项到尾或p完成后保留新time提升。

普通顺序FIFO不变，active_count区分待播与活动。第三项、additive、无pose及冲突fade/crossfade原子拒绝；play/stop/locomotion清理。非零time TRS、第二项loop/reverse-wrap、完整周期事件和其他层crossfade顺序均有直接回归，完整周期修复为 `a247d3c49dfe263a26fbcd49da04e9f5f0f14ce3`。最终focused **4/4 PASS**、animation **88/88**、locomotion **10/10**，九类变异均RED后恢复。

仍开放：**三到八项活动窗口、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、动态参考差分和完整CryAnimation/CryENGINE parity**。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-28）：只关闭三项活动override transition子集

`80f903124745ba5b162281a0889f5ff8ef288987` 将活动能力扩为三项override：第三项存动态尾项，三项独立priority/time/event/TRS，raw按1-p2缩放先前项后shaping/归一化。手算72/7和8.4；每次求值只移除一个队首，提升保留第三项全部元数据。OOM、第四项、zero-weight、预淡出和locomotion均覆盖。

独立审查发现第二项lookup缺失会跳过第三项，`beb483832c725e4755b847d311832ea1bed9fb3a` 以seeded-pose语义解耦，64/7回归证明第三项仍采样。最终focused **4/4 PASS**、animation **95/95**、locomotion **10/10**，十类变异均RED并恢复。

仍开放：**四到八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、动态参考差分和完整CryAnimation/CryENGINE parity**。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-29）：只关闭四项活动override transition子集

`6a201d32ee987be17bd087ed7b0679b1f521dfa4` 将活动能力扩为四项override：第四项存tail 1，第五项原子拒绝，容量复用和强制OOM保持旧tail及完整state。四项raw按1-p3缩放先前项后shaping/归一化，手算14.75和12.4；四项独立time/event/TRS，每次求值只移除一个队首，第四项左移并保留全部元数据。zero-weight、预淡出no-pose和locomotion均覆盖。

第二/第三项clip缺失仍采样第四项，第四项缺失以seeded pose和weight参与，覆盖61/16、57/32和nlerp。最终focused **4/4 PASS**、animation **103/103**、locomotion **10/10**，十一类变异均RED后精确恢复；`1d0c8528d3496746b4850bc300c4a48c0e9ce570` 只补强深快照观测。旧两项、三项和普通FIFO保持通过。

仍开放：**五到八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：只关闭五项活动override transition子集

`00f440e5fd30f47377603a171075bafdc5d07a76` 将活动能力扩为五项override：第五项存tail 2，第六项原子拒绝，容量复用和强制OOM保持旧tail及完整state；`86d0ee8d4ac3cb6ca9daf8bacc4b86ba85565861` 修正完成帧第五项time推进。五项raw按1-p4缩放先前项后shaping/归一化，手算 **67196/3553** 和 **16.4**；五项独立time/event/TRS，每次求值只移除一个队首，第四/第五项左移并保留全部元数据。zero-weight、预淡出no-pose和locomotion均覆盖。

第二/第三/第四项clip缺失仍采样第五项，第五项缺失以seeded pose和weight参与，覆盖 **16346/3553**、**6378/3553** 和nlerp。最终focused **5/5 PASS**、animation **117/117**、locomotion **10/10**、AIM **5/5**，十二类变异均RED后精确恢复；第六项覆盖与OOM分别使用三项和两项深尾heap快照，OOM只进入第五项扩容提交路径。旧两项、三项、四项和普通FIFO保持通过。

仍开放：**六到八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：只关闭六项活动override transition子集

`66825c6912fde0d64b7c8bcbb060e0808c7ad1ad` 将活动能力扩为六项override：第六项存tail 3，第七项原子拒绝，容量复用和强制OOM保持旧tail及完整state。六项raw按1-p5缩放先前项后shaping/归一化，手算 **19547474/851309** 和 **20.4**；六项独立time/event/TRS，每次求值只移除一个队首，第四/第五/第六项左移并保留全部元数据。zero-weight、预淡出no-pose和locomotion均覆盖。

第二/第三/第四/第五项clip缺失仍采样第六项，第六项缺失以seeded pose和weight参与，覆盖 **4600399/851309**、**3061443/1702618** 和nlerp；完成帧覆盖24、scale 3和180°Z。最终focused **5/5 PASS**、animation **124/124**、locomotion **10/10**、AIM **5/5**，十三类变异均RED后精确恢复；第七项覆盖与OOM分别使用四项和三项真实深尾heap快照，OOM只进入第六项扩容提交路径。旧两项、三项、四项、五项和普通FIFO保持通过。

仍开放：**七到八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：只关闭七项活动override transition子集

`294b59f2d273fcef0fcf030e343a373813147d9c` 将活动能力扩为七项override：第七项存tail 4，第八项原子拒绝，容量4到8必要增长保留旧尾字节，强制OOM保持旧四项真实深尾heap及完整state。七项raw按1-p6缩放先前项后shaping/归一化，手算 **18218740720/675361351** 和 **24.4**；七项独立time/event/TRS，每次求值只移除一个队首，第四/第五/第六/第七项左移并保留全部元数据。zero-weight、预淡出no-pose和locomotion均覆盖。

第二/第三/第四/第五/第六项clip缺失仍采样第七项，第七项缺失以seeded pose和weight参与，覆盖 **4192949070/675361351**、**1214814876/675361351** 和nlerp；完成帧覆盖28、scale 3和180°Z。最终focused **5/5 PASS**、animation **131/131**、locomotion **10/10**、AIM **5/5**，十四类共16个有效变异轮均RED后精确恢复；第八项覆盖与OOM分别使用五项和四项真实深尾heap快照，OOM只进入第七项扩容失败提交路径。普通FIFO七项active_count=1，旧两项至六项和普通FIFO保持通过。

仍开放：**第八项、additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：只关闭八项活动override transition子集

`5e7ce59f177340171ff2d77706413ada9929f66b` 将活动能力扩为八项override：第八项存tail 5，第九项原子拒绝；`bbea92c28b075986d1f7fb2b52230940061534f6` 仅将八项raw/shaping中间精度改为double，二至七项不变。capacity 8直接复用和下一次realloc故障注入、强制capacity 5 OOM五项真实深尾heap快照、八项raw/shaping/归一化、8435512012728/272283820907和28.4、独立time/event/TRS、逐帧单项出队、第四至第八项左移及元数据保留均有直接回归。`.25^7` shaped>0，raw0精确为0仍出队。

第二至第七项任一clip缺失仍采样第八项，第八项缺失以seeded pose和weight参与，覆盖 **545563712583/77795377402**、**1959273819453/1089135283628** 和nlerp；完成帧覆盖32、scale 3和180°Z。zero-weight、预淡出no-pose和locomotion均覆盖，普通FIFO八项active_count=1，旧两项至七项及普通FIFO保持通过。最终focused **5/5 PASS**、animation **138/138**、locomotion **10/10**、AIM **5/5**，十七类共19个有效变异轮均RED后精确恢复；第九项覆盖与OOM分别使用六项和五项真实深尾heap快照，OOM只进入第八项扩容失败提交路径。

仍开放：**additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据；八项活动窗口不写成完整parity。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 补充（2026-12-30）：只关闭两项活动additive transition子集

`94079efc97348dfcb3f60cf24cbf227f2c329391` 将此前完全开放的additive活动混合收窄为两项实现：当前有pose的additive层可激活第二项，active_count为2，第三项additive原子拒绝且完整state不变。两项独立推进time/speed/loop/event并采样TRS，沿用两项priority/shaping/归一化；逐帧只提升一个队首并保留第二项元数据。

当前项和第二项都使用position 0、identity rotation、scale 1的additive-neutral seed，override的state-local seed不变；缺失当前或第二项clip仍进入求值。手算 **7/2.5/7.5**、缺失场景 **6.25/6.75**、层权重 **6.5/2.25**、独立nlerp分量、mid/loop-wrap、zero-weight/no-pose和零duration/反向dt均有直接回归。旧override及FIFO保持通过。

最终focused **5/5 PASS**、animation **145/145**、locomotion **10/10**、AIM **5/5**；十二类有效变异均目标RED并精确恢复，生产与Task 1正式测试diff为0，逐轮日志保留在 `build-animation-two-active-additive/task2-mutations/`。仍开放：**三至八项additive活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据；两项additive活动不写成完整parity。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：只关闭三项活动additive transition子集

`72fa4f869df48b1df9f4805d00f2e6b532448eb5` 将ADDITIVE活动能力由两项扩为三项实现：空tail时允许第三项，active_count为3，第四项在分配前原子拒绝；OVERRIDE-only守卫、公开布局与动态FIFO所有权不变。三项独立推进time/speed/loop/event并采样TRS，第三项使用additive-neutral seed，OVERRIDE的state-local seed不变。三项raw经shaping/归一化得到 **1/7、1/7、5/7**，输出 **477/56、25/7**，逐帧 **3→2→1** 后输出 **73/8、4**。

第三项缺失、第二项缺失和当前项缺失分别为 **44/7、15/7**，**465/56、24/7**，**473/56、25/7**；首次扩容OOM深尾快照、第三项metadata、zero-weight/no-pose、mid/loop-wrap、零duration/反向dt均有直接回归。layer/additive/blend后由层0 multilayer门控，组合为 **813/112、39/14**，基层保持 **6/2** 和identity，旋转按独立nlerp分量计算。旧两项ADDITIVE、二至八项OVERRIDE及FIFO保持通过。

最终focused **5/5 PASS**、animation **152/152**、locomotion **10/10**、AIM **5/5**；十三类所需RED目标均逐项取得，天然不敏感项与未触及字段单列PASS不变量并精确恢复，生产与Task 1正式测试diff为0，逐轮日志保留在 `build-animation-three-active-additive/task2-mutations/`。仍开放：**四至八项ADDITIVE活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据；三项ADDITIVE活动不写成完整parity。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。



## 补充（2026-12-30）：只关闭四项活动additive transition子集

`e4980f11e4789e464bf42345aa683aa6c7c3736f` 将ADDITIVE活动能力由三项扩为四项实现：tail 1接受第四项，active_count为4，第五项ADDITIVE在分配前原子拒绝且完整state与两项深尾字节不变；OVERRIDE-only守卫、公开布局与动态FIFO所有权不变。正常第四项复用capacity 4且realloc为0；强制第四项扩容OOM保持完整state、pointer/capacity/count和旧尾字节，重试成功，OVERRIDE第五项仍活动。

四项独立time/speed/loop/event/TRS，第四项使用additive-neutral seed。四项raw经shaping/归一化得到 **1/32、1/32、5/32、25/32**，输出 **2677/256、75/16**，逐帧 **4→3→2→1** 后输出 **11、5**。第四项缺失为 **1677/256、75/32**，第三项缺失为 **319/32、35/8**，第二项缺失为 **2665/256、149/32**，当前项缺失为 **2673/256、75/16**，第四项time均为 `.03125`。bone1保持 **6/2/90°Z**；公开nlerp首帧z/w **0.1394800533/0.9902248809**、最终 **0.0970662752/0.9952779201**。

逐帧只提升一个队首并保留第四项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight/no-pose不停止后续项也不复活，mid/loop/reverse-wrap及零duration/反向dt均有直接回归。layer/additive/blend后由层0 multilayer门控，组合 **4213/512、107/32**，基层保持 **6/2**、identity和bone1旋转。旧两项/三项ADDITIVE、二至八项OVERRIDE及FIFO保持通过。

最终focused **5/5 PASS**、animation **159/159**、locomotion **10/10**、AIM **5/5**，注册 **704**；十三类27个有效变异轮均目标RED并精确恢复，两轮弱变异PASS和两轮排除探针单列，PASS不变量不写成失败，生产与Task 1正式测试diff为0，逐轮日志保留在 `build-animation-four-active-additive/task2-mutations/`。仍开放：**五至八项ADDITIVE活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据；四项ADDITIVE活动不写成完整parity。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-30）：只关闭五项活动additive transition子集

`dc8c3f056e3bf2fabf75b98a61b3ec334b27d86c` 将ADDITIVE活动能力由四项扩为五项实现：tail 2接受第五项，active_count为5，第六项ADDITIVE在分配前原子拒绝且完整state与三项深尾字节不变；OVERRIDE-only守卫、公开布局与动态FIFO所有权不变。正常第五项复用capacity 4且realloc为0；强制第五项扩容OOM保持完整state、pointer/capacity/count和两项深尾字节，重试成功，OVERRIDE第六项仍活动。

五项独立time/speed/loop/event/TRS，第五项使用additive-neutral seed。五项raw经shaping/归一化得到 **25/3553、25/3553、113/3553、565/3553、2825/3553**，输出 **43968/3553、20352/3553**，逐帧 **5→4→3→2→1** 后输出 **103/8、6**。第五项缺失为 **196369/28424、9052/3553**，第四项缺失为 **41143/3553、18657/3553**，第三项缺失为 **348919/28424、20126/3553**，第二项缺失为 **87861/7106、20327/3553**，当前项缺失为 **87911/7106、20352/3553**，第五项time均为 `.015625`。bone1保持 **6/2/90°Z**；公开nlerp首帧z/w **0.2420905894/0.9702536506**、最终 **0.2634702856/0.9646675120**。

逐帧只提升一个队首并保留第五项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight/no-pose不停止后续项也不复活，mid/loop/reverse-wrap及零duration/反向dt均有直接回归。layer/additive/blend后由层0 multilayer门控，组合 **32643/3553、13729/3553**，基层保持 **6/2**、identity和bone1旋转。旧两项至四项ADDITIVE、二至八项OVERRIDE及FIFO保持通过。

最终focused **5/5 PASS**、animation **166/166**、locomotion **10/10**、AIM **5/5**，注册 **704**；十三类19个有效变异轮均目标RED并精确恢复，PASS不变量不写成失败。类6的 **5→4→3→2** 中间active_count/current clip均为RED，终端 `step5.active_count` 和 `step5.current_clip` 的1/clip 5收敛为PASS不变量。普通第六项acceptor的旧三项深尾PASS，独立提交覆盖旧tail子变异取得深尾RED；缺失第五项弱drop与有效transition-drop分组举证；一个崩溃的count-precommit版本保留并排除，替换轮覆盖count/retry且正常结束。生产与Task 1正式测试diff为0，逐轮日志保留在 `build-animation-five-active-additive/task2-mutations/`，验证器实测 **13 classes + 19 rounds + 0 findings**。仍开放：**六至八项ADDITIVE活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据；五项ADDITIVE活动不写成完整parity。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：只关闭六项活动additive transition子集

`e2516b3fc3c17d77f0d599a3de5cef66dd9b4357` 将ADDITIVE活动能力由五项扩为六项实现：tail 3接受第六项，active_count为6，第七项ADDITIVE在分配前原子拒绝且完整state与四份深尾字节不变；OVERRIDE-only守卫、公开布局与动态FIFO所有权不变。正常第六项复用capacity 4且realloc为0；强制第六项扩容OOM保持完整state、pointer/capacity/count和三份深尾字节，重试成功，OVERRIDE第七项仍活动。

六项独立time/speed/loop/event/TRS，第六项使用additive-neutral seed。六项raw经shaping/归一化得到 **2825/1702618、2825/1702618、12025/1702618、54353/1702618、271765/1702618、1358825/1702618**，输出 **97155217/6810472、11476355/1702618**，逐帧 **6→5→4→3→2→1** 后输出 **59/4、7**。第六项缺失为 **24798171/3405236、2341115/851309**，第五项缺失为 **179363359/13620944、611135/100154**，第四项缺失为 **96068157/6810472、332744/50077**，第三项缺失为 **194009809/13620944、673665/100154**，第二项缺失为 **97138267/6810472、5736765/851309**，当前项缺失为 **97149567/6810472、11476355/1702618**，第六项time均为 `.0078125`。bone1保持 **6/2/90°Z**；公开nlerp首帧z/w **0.1526471599/0.9882807519**、最终 **0.1282635287/0.9917401208**。

逐帧只提升一个队首并保留第六项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight/no-pose不停止后续项也不复活，mid/loop/reverse-wrap及零duration/反向dt均有直接回归。layer/additive/blend后由层0 multilayer门控，组合 **138018049/13620944、14881591/3405236**，基层保持 **6/2**、identity和bone1旋转。旧两至五项ADDITIVE、二至八项OVERRIDE及FIFO保持通过。

最终focused **5/5 PASS**、animation **173/173**、locomotion **10/10**、AIM **5/5**，注册 **704**；十三类22个有效变异轮均目标RED并精确恢复，PASS不变量不写成失败。类6的 **6→5→4→3→2** 中间active_count/current clip均为RED，最终active_count 1/current clip 6收敛为PASS不变量。正确第七项拒绝的旧四份深尾与未移动pointer为PASS，独立覆盖旧tail子变异取得深尾RED；缺失第六项弱drop与有效transition-drop分组举证；一个后续SEGFAULT的retry-corruption保留并排除，替换轮覆盖retry且完整结束。生产与Task 1正式测试diff为0，逐轮日志保留在 `build-animation-six-active-additive/task2-mutations/`，显式manifest验证器实测 **13 classes + 22 rounds + 13 exclusions + 0 findings**。仍开放：**七至八项ADDITIVE活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据；六项ADDITIVE活动不写成完整parity。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：只关闭七项活动additive transition子集

`ea2c5654ef701f2a18618286c3d2fd9233b5952b` 将ADDITIVE活动能力由六项扩为七项实现：tail 4接受第七项，active_count为7，第八项ADDITIVE在分配前原子拒绝且完整state与五份深尾字节不变；OVERRIDE-only守卫、公开布局与动态FIFO所有权不变。自然第七项从4/4单次扩容4→8且realloc为1，旧四项字节保留；强制第七项扩容OOM保持完整state、pointer/capacity/count和四份深尾字节，重试成功，OVERRIDE第八项仍活动。

七项独立time/speed/loop/event/TRS，第七项使用additive-neutral seed。七项raw经shaping/归一化得到 **271765/675361351、271765/675361351、1121525/675361351、4773925/675361351、21578141/675361351、107890705/675361351、539453525/675361351**，输出 **87233384943/5402890808、5230046531/675361351**，逐帧 **7→6→5→4→3→2→1** 后输出 **133/8、8**。第七项缺失为 **20689917659/2701445404、1993325381/675361351**，第六项缺失为 **79681035593/5402890808、4690593006/675361351**，第五项缺失为 **21511646797/1350722702、5143733967/675361351**，第四项缺失为 **87042427943/5402890808、5215724756/675361351**，第三项缺失为 **43602673409/2701445404、5227803481/675361351**，第二项缺失为 **87230123763/5402890808、5229774766/675361351**，当前项缺失为 **87232297883/5402890808、5230046531/675361351**，第七项time均为 `.00390625`。bone1保持 **6/2/90°Z**；公开nlerp首帧z/w **0.0830484342/0.9965455120**、最终 **0.0651221584/0.9978772993**。

逐帧只提升一个队首并保留第七项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight/no-pose不停止后续项也不复活，mid/loop/reverse-wrap及零duration/反向dt均有直接回归。layer/additive/blend后由层0 multilayer门控，组合 **119650729791/10805781616、6580769233/1350722702**，基层保持 **6/2**、identity和bone1旋转。旧两至六项ADDITIVE、二至八项OVERRIDE及FIFO保持通过。

最终focused **5/5 PASS**、animation **180/180**、locomotion **10/10**、AIM **5/5**，注册 **704**；十三类23个有效变异轮均目标RED并精确恢复，显式manifest验证器实测 **13 classes + 23 rounds + 1 exclusion + 8 PASS invariant groups + 0 findings**，24项负向自测通过。class 2同一state-local-seed变异在缺失第七项时另取得neutral position **20689917659/2701445404**、scale **1993325381/675361351** RED；主场景全通道bone0 TRS、首末公开旋转及缺失场景time/event均为PASS不变量。类6的 **7→6→5→4→3→2** 中间active_count/current clip均为RED，最终active_count 1/current clip 7为PASS不变量。class 10普通acceptor的旧五份深尾与未移动pointer为PASS，独立覆盖旧tail子变异另取得五份深尾RED；class 11未触及字段和OVERRIDE清零均为PASS；缺失第七项position-only弱变异单独排除，有效transition-drop取得position/scale/time RED。生产与Task 1正式测试diff为0，逐轮日志保留在 `build-animation-seven-active-additive/task2-mutations/`。仍开放：**八项ADDITIVE活动混合、复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**。动态参考差分和真实GPU未验收，QNX暂停且不读取凭据；七项ADDITIVE活动不写成完整parity。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：只关闭八项活动additive transition子集

`824ef510390e8111fb91e142adb6ef1acae761e6` 将ADDITIVE活动能力由七项扩为八项实现：tail 5接受第八项，active_count为8，第九项ADDITIVE在分配前原子拒绝且完整state与六份深尾字节不变；OVERRIDE-only守卫、公开布局与动态FIFO所有权不变。正常第八项复用capacity 8且realloc为0；强制第八项扩容OOM保持完整state、pointer/capacity/count和五份深尾字节，重试成功并增长到capacity 10。OVERRIDE第八项仍活动而第九项拒绝，旧两至七项ADDITIVE、二至八项OVERRIDE和普通FIFO保持兼容。

八项独立time/speed/loop/event/TRS，第八项使用additive-neutral seed。八项raw `(1-p1)(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p1(1-p2)(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p2(1-p3)(1-p4)(1-p5)(1-p6)(1-p7),p3(1-p4)(1-p5)(1-p6)(1-p7),p4(1-p5)(1-p6)(1-p7),p5(1-p6)(1-p7),p6(1-p7),p7` 分别shaping并归一化，weights为 **107890705/1089135283628、107890705/1089135283628、438356945/1089135283628、1809019825/1089135283628、7700341025/1089135283628、34805541433/1089135283628、174027707165/1089135283628、870138535825/1089135283628**，输出 **157029654930259/8713082269024、2381161824089/272283820907**，公开nlerp首帧z/w **0.0430188721/0.9990742598**；逐帧 **8→7→6→5→4→3→2→1** 后输出 **37/2、9**，公开nlerp z/w **0.0326840182/0.9994657348**。bone1保持 **6/2/90°Z**。

第八/第七/第六/第五/第四/第三/第二/当前项缺失分别为 **70015801347759/8713082269024、3433677545581/1089135283628**，**71118649910617/4356541134512、605748646669/77795377402**，**154593267029949/8713082269024、9350619589191/1089135283628**，**39151534043471/2178270567256、339065926152/38897688701**，**22422470591037/1244726038432、9519220236881/1089135283628**，**11215621143331/622363019216、680269327319/77795377402**，**157028360241799/8713082269024、9524539405651/1089135283628**，**157029223367439/8713082269024、2381161824089/272283820907**，第八项time均为 `.001953125`。逐帧只提升一个队首并保留第八项time/speed/loop/priority/weight/trans_time，OVERRIDE清零语义不变。zero-weight/no-pose不停止后续项也不复活，mid、loop/reverse-wrap及零duration/反向dt均有直接回归。layer/additive/blend后由层0 multilayer门控，组合 **209308148544403/17426164538048、2925729465903/544567641814**，基层保持 **6/2**、identity和bone1旋转。

最终focused **5/5 PASS**、animation **187/187**、locomotion **10/10**、AIM **5/5**，注册 **704**；十三类19个有效变异轮均目标RED并精确恢复，显式manifest验证器实测 **13 classes + 19 rounds + 9 exclusions + 0 findings**，34项自测（33项负向及1个有效fixture）通过。class 2取得bone1及缺失neutral seed RED而主通道TRS为PASS；class 6终态active_count 1/current clip 8为PASS；class 8缺失neutral position零贡献为PASS，scale/time及主输出取得RED；class 10普通acceptor的旧六份深尾与未移动pointer为PASS，独立第九项提交覆盖另取得六份深尾RED；class 11 count/retry子变异、未触及字段和OVERRIDE清零分别记录RED/PASS。每轮临时探针与正式测试合计188项、CTest exit 8、locomotion/AIM PASS，恢复控制188/188且两文件hash精确还原。生产与Task 1正式测试diff为0，逐轮日志保留在 `build-animation-eight-active-additive/task2-mutations/`。

新anchor `fill_bind_pose(eighth_pos, eighth_rot, eighth_scl, bc);` 的首次引入仅为上述Task 1生产提交，既有两至七项ADDITIVE anchor未改。合同-only RED exit 1且唯一finding为缺 `824ef510` 第102行，输出 **101 delivered + 14 open + 32 kept + 9 documents + 1 finding**；GREEN后树半 **102 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **102 rows + 0 findings**。本项只有source-derived与unit/CTest证据，未运行完整704、sanitizer、fuzz、Task 3或远端门禁。仍开放：**复杂flags、fade/crossfade完整组合、deferred queue、repeat/start-after、动态参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity**；QNX暂停且不读取凭据，八项ADDITIVE活动不写成完整parity。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


八项活动additive实际恢复记录验证修正（2026-12-31，fix 1/5）：runner恢复后实测两文件hash并同步 `status.json` 与实际 `restoration.json`，既有19轮已按当前文件同步。validator逐轮强制实际记录存在，要求精确顶层键和两文件hash键、baseline/status/记录一致、flag为true，并独立哈希当前文件；缺失、部分/额外键、错误轮名、错误hash、false或当前文件变化均fail closed。新增8个status不变的负向用例，自测 **33/33（32负向+1有效fixture）**，真实记录复验 **13 classes + 19 rounds + 9 exclusions + 0 findings**。该修正只加强证据可追溯性，不关闭任何长期缺口，生产与Task 1正式测试未改。


八项活动additive容量修复后证据再生成（2026-12-31）：原始19轮包未改写，历史完整保留在 `build-animation-eight-active-additive/task2-mutations-pre-capacity-fix/`；再生成前current-file验证为 **19 stale-hash findings**。新 `task2-mutations/` 基于 `9f17d121b2a97fc49f5d35f0aca690bd1ff2e606` 和 `g_clips[9]`，`engine/src/animation/animation.c` SHA-256为 `e6832339bf876eb8580a25ec6f174289f28924e2ea16e25be2406d28e8b8a751`，`engine/tests/test_animation.c` 为 `0f3ac306e1d4531e58795c5fb9d94df828dd9a18a05d07d8e47ce2c705b30530`。无 `--only` 过滤重跑19轮（55.02秒）均取得目标RED、CTest exit 8、PASS-control 188/188并精确恢复；当前validator输出 `validated_classes=13 validated_rounds=19 exclusions=9 findings=0`，34项自测（33项负向及1个有效fixture）全部OK。当前证据保留在 `build-animation-eight-active-additive/task2-mutations/`。


## 补充（2026-12-31）：只关闭显式 repeat-last-key 子集

`c28becc788c7467df19921cf45e60386f2a32ac3` 只关闭当前动画的repeat-last-key窄缺口：调用方逐层显式opt-in，默认false/0；正向严格越过非循环正duration尾端保持最后key，反向严格越过首端保持第一key并把当前项count锁存为1。恰好端点不锁存，loop优先清count，零/负duration、缺失clip和零speed/dt不虚构完成。普通FIFO与活动transition旧尾端保持，fade-out到零和transition weight=0仍移除；play/stop/FIFO与transition提升/crossfade/locomotion清count而保留配置。公开 `AnimationLayer`/`AnimBlendState` 布局变化要求整体重编译。

七项新测试覆盖API/原子性、正反向与loop、生命周期、FIFO/fade、transition及精确/无效duration。Task 3八类18个有效变异轮均目标RED并精确恢复，覆盖两条FIFO路径、fade释放、transition、play/提升、三种crossfade、两层locomotion、setter/default和边界duration；每轮locomotion/AIM与四个非animation focused CTest均PASS。恢复后直接animation **195/195**、locomotion **10/10**、AIM **5/5**，focused **5/5 PASS**，四文件与Task 2 diff为0，证据在 `build-animation-repeat-last-key/task3-mutations/`。合同-only RED只有缺第103行一个finding；GREEN后树半 **103 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **103 rows + 0 findings**。

本项只有source-derived与unit/CTest证据，未运行完整CTest、sanitizer、fuzz、archive、Task 4或远端门禁。**repeat-last-key已交付；start-after仍开放**。自动flags默认策略、独立per-animation flags、deferred queue、动态Cry参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放，Snowflake与QNX边界未改；本项不声称完整CryAnimation对等。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：只关闭内联 start-after 后继子集

`467d227be51e3ebbfdbcec4030fc1aa6e8dc9b27` 只关闭当前项与第一个内联后继之间的start-after窄缺口。后继pending时计queue_count、不计active_count，time/priority/event冻结；前项loop或已有非零repeat_count时，下一次evaluate帧首激活。本帧新形成count仍等待，loop不会永久等待，激活后清count不退回。无repeat非循环前项到尾走普通FIFO提升，后继作为time0/count0的新队首，不声称渐变。空层首项立即play；普通FIFO、即时transition、重复start-after、fade-in/out、mode和crossfade原子拒绝，play/stop/locomotion清pending，旧无delay与活动tail不变。公开 `AnimationLayer`/`AnimBlendState` 布局变化要求所有调用方整体重编译。

六项新测试覆盖API默认与原子性、正反向repeat、loop与旧入口对照、无repeat回退与零speed等待、ADDITIVE neutral-seed/shaping及生命周期。Task 2十类 **24** 个有效变异轮均命名行为RED并精确恢复，每轮build成功、animation exit 1、三项CTest exit 8，直接locomotion **10/10**和AIM **5/5**保持PASS；逐轮保存PASS不变量、diff、原始日志/状态及四文件SHA恢复。最终animation **201/201**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，四文件与Task 1一致，证据在 `build-animation-start-after/task2-mutations/`。合同-only RED只有缺第104行一个finding；GREEN后树半 **104 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **104 rows + 0 findings**。

本项只有source-derived与unit/CTest证据，未运行完整CTest、sanitizer、fuzz、archive、Task 3完整门禁、动态Cry参考差分或远端门禁。**内联start-after后继已交付；tail链start-after和通用逐动画flags仍开放**。start-at-keytime、idle/move flags、deferred queue、Cry自动flags默认策略、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放；`g_clips[9]`、Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：只关闭内联 start-at-keytime 后继子集

`b2a5a79d97138a0aaab4e2186932bfadf9f75157` 只关闭当前项与第一个内联后继之间的start-at-keytime窄缺口。后继pending时计queue_count、不计active_count，time/priority/event冻结；每次evaluate先物化后继 `keytime*duration` seek，再以前项归一化位置执行严格 `atold<key && atnew>key` 近端比较，`atold=atnew-0.000001f`。精确等于、大步进和反向不激活；loop前项可继续等待，零speed/key=0不伪造完成。

激活后复用活动transition，从keytime位置推进time/event/TRS和ADDITIVE neutral-seed/shaping。无repeat非循环前项到尾走普通FIFO提升并保留time3；普通FIFO、即时transition、start-after、重复keytime、fade/mode/crossfade及活动tail冲突原子拒绝，play/stop/locomotion清flag/keytime，旧start-after/no-delay不变。公开 `AnimationLayer`/`AnimBlendState` 布局变化要求所有调用方整体重编译，`g_clips[9]`未变。

六项新测试覆盖API默认与原子性、精确端点/近端激活/seek/event/promote、大步进和反向、loop/零speed、无repeat回退、ADDITIVE及生命周期。Task 2十类 **24** 个有效变异轮均命名行为RED并精确恢复，每轮build成功、animation exit 1、三项CTest exit 8，直接locomotion **10/10**和AIM **5/5**保持PASS；逐轮保存RED/PASS目标、diff、原始日志/状态及四文件SHA恢复。最终animation **207/207**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，四文件与Task 1一致，证据在 `build-animation-start-at-keytime/task2-mutations/`。

合同-only RED只有缺第105行一个finding，输出 **104 delivered + 14 open + 32 kept + 9 documents + 1 finding**。其后误选不存在的 `&&` anchor形式，两半各出现一次literal-not-found finding；根因是文档anchor选择错误，并非生产行为缺失。现统一采用实际稳定条件 `if (L->queued_start_at_keytime) {`，pickaxe仅返回Task 1 `b2a5a79d97138a0aaab4e2186932bfadf9f75157`；更正后树半 **105 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **105 rows + 0 findings**，生产、正式测试、四文件hash和两个validators未改。内联keytime已交付；**空层首项seek、tail链start-after/keytime和通用逐动画flags仍开放**。idle/move、deferred queue、Cry自动flags默认策略、动态Cry参考差分、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放；Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。


## 补充（2026-12-31）：只关闭空层首项 initial keytime seek

`11e80d363091a532babf90c3d9a825330d9aa83d` 交付 `CRY-ANIM-INITIAL-KEYTIME-001`，只关闭空层首项初始seek窄缺口。首项立即active，queue/active count均为1，`has_queued_clip=false`；独立initial状态与queued后继隔离，不进入delay/transition计数，非空keytime、start-after和无delay入口保持。首次evaluate仅物化一次 `keytime*当前正duration` 并清pending/value，之后不再seek。`prev_time` 在物化后取得，dt=0只采样key姿态而不伪造pre-key事件，正dt只发实际跨过的key后事件。

缺失clip或duration<=0保持time=0并消费pending，后续有效clip不受陈旧seek影响；ADDITIVE首项复用neutral-seed，基层6加delta 2得到8，后续为8.25。play/fade-in/普通提升、stop、instant crossfade、gradual fade_done、跨层旧fade提交和locomotion primary/secondary均清initial；未提交fade的from clip仍可物化，tail capacity/repeat配置不变。公开 `AnimationLayer/AnimBlendState` 布局变化要求所有调用方整体重编译，最终构建包含core_app和 `test_public_api_cpp20`，`g_clips[9]`未变。

四项新测试与Task 2六类 **20** 个有效变异轮按类 **2/2/3/2/7/4** 覆盖上述行为。每轮build成功、命名animation RED/exit 1、三项CTest exit 8，直接locomotion **10/10**和AIM **5/5**及其CTest保持PASS；逐轮保存RED/PASS目标、diff、原始日志/状态及四文件SHA恢复。一个同时改变普通no-delay的inactive探针因locomotion失败被排除，缩小后重新取得有效RED。最终animation **211/211**、locomotion **10/10**、AIM **5/5**、focused **5/5 PASS**，四文件与Task 1一致，证据在 `build-animation-initial-keytime/task2-mutations/`。

合同-only RED只有缺第106行一个finding，输出 **105 delivered + 14 open + 32 kept + 9 documents + 1 finding**。稳定anchor `if (L->initial_keytime_pending) {` 仅由Task 1首次引入；同步文档后树半 **106 delivered + 14 open + 32 kept + 9 documents + 0 findings**，Git半 **106 rows + 0 findings**。本项只有source-derived与unit/CTest证据，完整Task 3门禁、动态Cry参考差分和远端验收未执行。**空层首项seek已交付；tail链start-after/keytime和通用逐动画flags仍开放**。idle/move、deferred queue、自动flags默认策略、真实GPU、多平台实体机、QNX、`#326` 和完整CryAnimation/CryENGINE parity继续开放；Snowflake与QNX边界未改。本线各能力的当前状态以 `docs/cross_engine/cryengine_parity_status.md` 为准；本文按日期追加的交付日志保持原文。

## 修正（2027-01-01）：keytime边界而非新增能力

循环时钟零位移不再取模，initial/FIFO looping的key=1在dt=0不再伪回绕。start-at-keytime保留严格近端比较：反向整段跨越不命中，但帧首已在窗口内时即使负speed也命中。缺失/非正duration的initial-keytime不seek并清pending，time=0仅为已验证的首次dt=0，正dt沿用旧时钟。本段取代上文相应无条件简写，不新增能力delivered行。
