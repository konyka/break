# 生产客户端接收服务端原生语音设计

日期：2026-12-23
状态：实现已完成；最终门禁与远端结果以 Implementation_Status 的实际记录为准

## 1. 目标与边界

补齐现有生产语音链的一条真实断线：服务端 `core_app --voice=fake|device` 已通过 `BREAK_NET_MESSAGE_ID_CORE_VOICE`（`0x4006`）发送本地采集语音，但 `core_app --connect --voice-relay` 目前只接收 `0x4007`，原生帧不会进入客户端 jitter/concealment/AudioSystem 播放路径。

本切片让显式启用 `--voice-relay` 的生产客户端接收 `0x4006`，经既有 `BreakVoiceReceiver` 输出 48 kHz 单声道 PCM，并由独立 AudioSystem PCM stream 与现有 relay 混音流共同播放。不新增 CLI 开关、消息 ID、wire 格式或网络实现；继续使用固定提交的 `~/opensource/snowflake`，不修改其源码。

未配置 `voice_playback` 的 remote driver 保留统计-only；没有 `0x4006` 输入的旧客户端统计和渲染行为不变。完整客户端语音上行、Opus、每来源音量、空间化、真实麦克风/扬声器、听测、跨机和实体声卡不在本切片。

参考 `VoiceListener.cpp:92,129-145` 确认 Cry 的 listener 是网络 PCM 到声音播放的数据面；本切片只复用 Break 已有协议和接收规则，不声称由此实现 Cry 的 8 kHz 网络声音、entity 空间化或完整 VoIP parity。

## 2. 已核实现状

- 服务端 `net_voice_frame` 已将 `BreakVoiceFrame` 编码为 BRV2，以 `0x4006`/v1 发给 welcomed peer（`core_app_net_transport.c:5384-5412`）。`--voice=fake` 已提供确定性 440 Hz 输入，无需真实麦克风。
- remote dispatch 仅把 `CORE_APP_VOICE_RELAY_MESSAGE_ID`（`0x4007`）送入 `remote_voice_envelope`（`core_app_remote.c:3021-3023`）。
- relay 按非零 session 创建 `BreakVoiceMixer` source。`break_voice_mixer_push` 明确拒绝 source 0（`break_voice_mixer.c:135-149`），因此不能为服务端原生语音虚构 session 0。
- 已有 `voice_stream`、有界部分写入、普通/concealed 帧输出、flush 和 client/stream → AudioSystem 销毁顺序可以复用。

## 3. 方案比较

### A. 原生帧使用独立 receiver 和 PCM stream（采用）

`0x4006` 没有来源 session，独立 `BreakVoiceReceiver` 精确表达这条通道。独立 PCM stream 由 AudioSystem 与 relay stream 同时混音，不修改 mixer 的非零来源约束，不改变 relay 的 source 数、混音顺序或统计。可分别验证两条路径及三路叠加。

### B. 为 mixer 增加保留 session 或允许 source 0

`UINT64_MAX` 等保留值可能与合法 relay id 冲突；直接放开 source 0 会改变既有库契约和无效来源测试。把原生帧伪造成 `0x4007` 也会改变统计和协议分层，因此不采用。

### C. 一次完成双客户端采集上行

需要把完整 `CoreAppVoice`、设备恢复、fake tone 和两个并发生产客户端的生命周期迁入 remote runner，范围显著更大。它不是接收既有 `0x4006` 所必需，留作后续独立设计。

## 4. 组件、数据流与所有权

`CoreAppRemoteConfig.voice_server_receive` 是独立的原生接收 opt-in，零值默认关闭；生产 `--voice-relay` 显式开启，测试中的统计-only 客户端也可单独开启。`CoreAppRemoteClient` 新增：

- `BreakVoiceReceiver *voice_server_receiver`：第一条版本正确的 `0x4006` 懒建，格式与 relay source 相同：48 kHz、单声道、480 样本、40 ms jitter、64 项 jitter 容量、4 项网络队列。
- `AudioPcmStreamHandle voice_server_stream`：配置播放系统时随 receiver 懒建，参数与 relay stream 相同；无播放配置保持 0。
- 独立下次 pop 时刻。每个 10 ms 周期最多按现有限额追赶，最终 flush 仍最多 128 帧。

`remote_dispatch` 增加 `0x4006` 分支。版本必须为 1；registry 不允许的 outer envelope 版本在 dispatch 前保持既有 protocol error/断开语义，不把它降格为语音错误。receiver 负责严格 BRV1/BRV2 校验、排序、重复/迟到拒绝、抖动和 concealment。合法 envelope 中的畸形语音仍是 best effort：计数但不升级为 session protocol error，网络接收继续运行。

`remote_voice_write` 改为对调用方指定 stream 写入，保留 1 ms 等待、单帧 2000 ms 上限、部分写入循环、失败计数及整帧成功计数。relay 与 server 的普通和 concealed 帧均写入各自 stream；只有 AudioSystem 负责两条流的最终叠加，不把两段 PCM 串接后称为混音。

销毁顺序为 remote client、两个 stream、两个接收对象，然后才由生产 runner 销毁借来的 AudioSystem。任一路径失败都遵守同一顺序，不销毁 Snowflake 或修改其生命周期。

## 5. 可观察性与兼容约束

`network_client_stats` 行末追加：

- `voice_server_accepted`：receiver 已接受的帧数；
- `voice_server_invalid`：receiver 报告的无效帧数及被立即拒绝的非法语音载荷；
- `voice_server_frames`、`voice_server_concealed`：原生通道普通/补偿输出帧；
- `voice_server_peak`：原生普通帧的最大绝对样本。

既有 `voice_relays`、`voice_sources`、`voice_accepted`、`voice_mixed_*`、`voice_peak` 仍只描述 `0x4007` 和其 mixer，不计入原生通道。既有 `voice_playback_frames/samples/write_failures` 仍是全部输出 stream 的总计数；无播放配置时保持为零。

旧 peer 不发送 `0x4006` 时，新字段全部为零，旧 `voice_mix` 和 playback 合同保持原断言。未启用 `--voice-relay` 不新增播放配置、receiver 或 PCM stream，行为不变。

## 6. TDD 与验收

### 6.1 行为 RED 与 GREEN

1. canonical peer 新增 `voice_server_mix`：发送有界确定性原生 `0x4006` 和已有两路 relay。remote driver 新增 `voice_server_playback`，使用生产 `CoreAppRemoteClient` 和 FAKE AudioSystem。旧实现原生统计为零、渲染只有两路；实现后要求原生 accepted/frames/peak 非零、旧 relay 计数不变，FAKE 渲染峰值证明第三路已进入真实混音。
2. 新生产回路同时启动真实 `core_app --network --world-replication --voice=fake --voice-relay` 和生产 `--connect --voice-relay --audio=null`。服务端 trace 必须证明 `voice_frames_sent >= 20`；客户端要求 `errors=0`、`voice_server_accepted >= 20`、普通输出非零且非静音、`voice_playback_samples = 480 × voice_playback_frames`、`voice_playback_frames = voice_server_frames + voice_server_concealed`（该回路无 relay）、write_failures=0。
3. 既有 `voice_mix`、两路 playback、统计-only 和 voice receiver/mixer 测试全部保留，旧无原生输入的新统计必须为零。
4. 两个畸形 BRV2 只增加原生 invalid，不增加 protocol_errors，也不阻止后续 relay。registry 拒绝的 outer 版本不属于这条 best-effort 路径。

### 6.2 定向变异

至少分别验证并恢复：

- dispatch 不接 `0x4006`：两个新行为测试 RED；
- 原生帧仍推入 relay mixer/伪造来源：旧 mixer 约束或原生验收 RED；
- 有 receiver 但不创建或不写独立 stream：FAKE 与生产播放计数 RED；
- 把原生 PCM 串入 relay stream：FAKE 三路叠加验收 RED；
- 不输出 concealed 或不传播 PCM 写失败：既有有界写入/flush 合同 RED；
- 提前销毁 AudioSystem：ASan 生命周期验收 RED。

### 6.3 交付门禁

使用独立 Snowflake 构建树完成 focused 普通与 Clang ASan+UBSan/LSan 验收；运行既有 voice/auth/world/remote 回归、全部显式 fuzz 目标构建、未过滤完整 CTest 和七项仓库/CI 合同。最终文档 HEAD 与合并后的主 worktree 均须 fresh 验证，普通 fast-forward 推送，不制造合并提交或强推。

更新 `core_app_integration.md`、`audio_extended.md`、`online_session_network.md`、`missing_capabilities.md`、`cryengine_parity_status.md`、状态台账和 `Implementation_Status.md`。交付行只写真实实现提交、树内锚点和注册测试；远端 Snowflake 缺 token、runner 取消、未运行和通过分开记录。
