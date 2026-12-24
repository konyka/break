# 生产客户端语音采集上行设计

日期：2026-12-24
状态：实现、独立审查与首轮远端核对已完成；长期完整 CryENGINE parity 继续 active

## 1. 目标与边界

关闭“生产客户端麦克风采集与语音上行”缺口：`core_app --connect --voice-relay` 在显式选择 `--voice=fake|device` 时，复用现有 `CoreAppVoice` 产生 48 kHz 单声道 PCM，编码为既有 BRV2，经 `BREAK_NET_MESSAGE_ID_CORE_VOICE`（`0x4006`）发给服务端。服务端继续按认证 session 限速、接收和 relay，另一个生产客户端经既有 mixer/PCM stream 播放。

不新增消息 ID、wire、codec、socket 或第二套语音泵。Snowflake 源码和 pin、BRV1/BRV2、relay source id、限速、静音、接收、混音和播放规则不变。默认 `--voice=off` 不改变客户端行为；已有 `voice_server_receive` 与 `voice_playback` 的语义不变。

本切片不交付 Opus、按对端空间化、push-to-talk 新交互、真实麦克风/扬声器/声卡、真实听测、跨机或公网验收。fake tone 与 null/FAKE 后端只证明数据路径，真实设备 worker 可用 fake backend 验证，不能冒充真实硬件。

## 2. 已核实现状

- `CoreAppVoice` 已实现 fake 注入、48 kHz/480 样本处理、播放参考、AEC/对齐/漂移补偿、手动泵、专用 worker、设备恢复和停止后队列读取（`core_app_voice.{h,c}`）。
- 普通 `core_app` 已有 `--voice=fake` 的确定性 440 Hz 输入及 `--voice=device` worker；`app_voice_config` 已有生产默认参数，但目前是 `core_app.c` 的静态函数。
- 服务端已接收 `0x4006`，以认证 session 限速、播放和 relay；生产客户端已有 `remote_send_envelope`、`0x4006` 原生接收、`0x4007` 混音和 PCM 输出。
- remote CLI 目前接受 `--voice=fake|device`，但没有创建 `CoreAppVoice`，也不发送语音。默认配置没有 capture/reference 指针。
- `core_app_remote_test` 可补编 `core_app_voice.c`，生产 `core_app` 已由 `core_app_runtime` 提供同一实现，不需要复制或抽取整个语音 lane。

## 3. 方案比较

### A. 借用 CoreAppVoice，分离 capture、fake reference 和输出（采用）

`CoreAppRemoteConfig` 增加借用 `CoreAppVoice *voice_capture`、借用 `AudioSystem *voice_reference` 和 `bool voice_capture_threaded`。零值表示无上行；reference 非空表示 fake 输入需要 remote step 注入固定 tone，threaded 仅控制手动/专用 worker。生产 runner 拥有这些对象，remote 只使用。

把现有静态默认配置移到 `core_app_voice_default_config`，普通 `core_app` 与 remote runner 共用。fake 可有独立 FAKE reference 和显式 null 输出；真实设备复用实际 AudioSystem 作为参考和输出。三进程回路可完整验证，改动范围最小。

### B. 抽取完整 CoreAppVoiceLane

把 `core_app.c` 的 lane、事件总线、设备切换和协调器生命周期全部抽成公共库，再让 remote 使用。会扩大 CMake pinned source 合同、运行时线程和状态机改动；当前上行只需要已有泵、默认配置和 fake tick，不采用。

### C. 只在测试中合成 BRV2

可以证明 wire，却不能证明生产采集、处理、线程和停止排空，更不能支持真实设备，因此不采用。

## 4. 配置、生命周期与 CLI

`CoreAppRemoteConfig` 新字段均为零值关闭：

- `voice_capture`：调用方拥有的 `CoreAppVoice`，remote 不销毁；
- `voice_reference`：fake 模式的借用播放参考，remote step 渲染 480 帧并注入同量 440 Hz 样本；真实设备为 NULL；
- `voice_capture_threaded`：true 用 `core_app_voice_start_threaded`，false 用 `core_app_voice_start`。

生产 `run_remote_client` 接收现有 `CoreAppConfig`，按 `voice_mode` 创建对象并设置这些借用字段。`core_app_voice_default_config(playback,capture)` 保持现有 aligner、drift 和 processor 参数，随后应用 CLI 的 sinc、crossfade、bypass、命名采集设备、null capture 和设备恢复设置。

仅在 `core_app_remote_connect` 已验证 welcome 后启动 capture，避免未认证语音。`--voice=fake|device` 必须同时有 `--voice-relay`，否则在连接前明确拒绝，不再静默忽略。真实输出仍沿用 `--audio=null|device` 校验；真实采集名称拒绝或后端为 `Null` 时明确失败。显式 `--voice-null-capture` 是确定性的静音输入，不冒充真实麦克风。

销毁顺序：停止 capture 并处理队列 → remote client/socket → 销毁 capture → fake reference → 输出 AudioSystem。connect/start 失败和正常退出使用同一顺序。

## 5. 上行数据流与停止语义

每个 remote step 在既有入站 tick 后执行：

1. fake 输入模式先生成 480 个固定 440 Hz 样本，注入 capture并渲染 480 帧 reference。手动模式随后调用 `core_app_voice_pump(...,4)`；threaded（包括 fake backend 的 threaded 验证）不直接 pump，而是检查 worker error。
2. 循环 `core_app_voice_pop`。检查序号连续性，调用 `break_voice_encode_adpcm`，以 `0x4006`/v1 经既有 `remote_send_envelope` 发送。编码/发送错误显式传播，不把失败计作成功。
3. 新统计只追加：`voice_capture_frames`、`voice_frames_sent`、`voice_sequence_gaps`、`voice_send_failures`。`voice_capture_frames` 取 `CoreAppVoiceStats.produced`，包含尚未 pop 的队列入项，不只统计已发送帧。连接可用且正常 drain 时要求 capture==sent、gaps=0、send_failures=0；对端已关闭时允许至多 17 个已产生但未发送的实时帧（16 个队列项加 1 个已弹出但未发送的当前帧），不能把它们计为发送成功。

结束前停止 capture；专用 worker 先 join，队列仍可读。只有 run 结果为 `BREAK_RUNTIME_OK` 时，才按同一编码/发送路径排空剩余帧，再做入站 flush 和最终统计。若已经失败或对端已关闭，只停止并保留未发实时帧，不重试失败帧、不继续 drain，也不把正常关闭变成新错误；`capture - sent - send_failures` 可显示未发余量，不能声称全部送达。`core_app_remote_destroy` 对未进入 run 的失败路径也停止 capture，不销毁借用对象。

## 6. 错误处理与兼容

- 未配置 capture：不创建 reference/worker，不发 `0x4006`，四个新统计为零。
- capture create/start、fake inject/render/pump、worker、codec 或 socket 失败：显式返回错误，按上述所有权顺序清理。
- 发送失败增加 `voice_send_failures`；部分发送不能增加 `voice_frames_sent`。
- 服务端 relay 不回传来源，所以发送客户端的 `voice_relays` 应为零；接收客户端的 relay/mixer/playback 统计必须对应上行帧。
- registry 不支持的 outer 版本、畸形帧、限速、重复和静音继续由既有服务端规则处理，本切片不放宽。

## 7. TDD 与验收

### 7.1 行为 RED/GREEN

新三进程 CTest 同时启动：

- 真实服务端：`--network --world-replication --voice-relay --frames 600`，不启用服务端本地语音；
- 发送客户端：`--connect --voice-relay --voice=fake --audio=null`；
- 接收客户端：`--connect --voice-relay --audio=null`。

先只追加零值统计，旧实现应得到 sender capture/sent=0、server received/relayed=0、receiver relays=0，构成有效 RED。实现后要求：

- sender：errors=0、capture==sent、capture>=20、gaps=0、send_failures=0、relays=0；
- server：received>=20、relayed>=20、invalid=0；
- receiver：errors=0、relays>=20、mixed/playback/peak 非零、samples=480×playback_frames、write_failures=0。

`core_app_network_loopback.scenario` 提供长场景，服务端在 600 tick 正常停止，三个进程由同一 CMake `execute_process` 并发启动，不用 test-only peer 代替生产路径。

### 7.2 配置与定向变异

- `--voice=fake` 未带 `--voice-relay` 在连接前拒绝；默认 off 不产生 capture/sent。
- 未知真实采集设备、真实采集 Null fallback、无输出系统均明确失败；显式 fake/null 输入不降级成真实设备证据。
- fake backend 的 threaded 配置验证 worker join 和停止排空，真实设备本身仍 NOT RUN。
- 分别验证不启动 capture、不编码/发送、跳过 fake pump、把发送失败计为成功、停止后不 drain、提前销毁 capture/AudioSystem，均 RED 后恢复。
- 既有 voice pump、原生语音、relay 混音、PCM 播放、auth/world 回归保持通过。

### 7.3 交付门禁

使用独立 Snowflake 构建树运行 focused 普通与 Clang ASan+UBSan/LSan；执行既有 voice/remote/auth/world 回归、默认全部目标与 29 个显式 fuzz 目标构建、未过滤完整 CTest、七项仓库/CI 合同。最终文档 HEAD 与合并结果重新完整复验，普通 fast-forward 推送。

更新 `core_app_integration.md`、`audio_extended.md`、`online_session_network.md`、`missing_capabilities.md`、`cryengine_parity_status.md`、状态台账与 `Implementation_Status.md`。删除“生产客户端麦克风采集与语音上行”开放行，新增真实听测/真实采集播放设备边界；不得把 fake/null 证据写成真实设备或完整 Cry VoIP parity。
