# 生产客户端对端语音 PCM 播放设计

日期：2026-12-23
状态：实现已完成；最终交付门禁与远端结果以 Implementation_Status 为准

## 1. 目标与边界

关闭当前开放缺口“对端语音经音频设备播放”的窄切片：`core_app --connect` 在显式启用 `--voice-relay` 时，把已经由 `BreakVoiceMixer` 混合的 PCM 帧交给既有 `AudioSystem` 的 live PCM stream，而不再只更新统计信息。

默认不启用 `--voice-relay` 的客户端保持当前统计-only 行为。服务端转发语义、Snowflake、消息 ID、wire 格式、ADPCM、抖动缓冲、混音顺序、饱和及既有统计字段不变。网络代码继续使用 `~/opensource/snowflake` 的固定提交，不修改其源码。

本切片不交付 Opus、每来源增益、空间化、漂移补偿的新改动、真实听测、麦克风/扬声器或声卡验收。`--audio=null` 与 FAKE 后端证明数据路径，不冒充真实听测。

## 2. 已核实现状

- `remote_voice_envelope` 已接收 `0x4007`，并按来源 session 推入 `BreakVoiceMixer`（`engine/apps/core_app/core_app_remote.c:2776`）。
- `remote_voice_pop` 目前只统计普通帧的峰值和 concealment 帧数，没有任何 AudioSystem/PCM stream（`:2732`）。
- `audio_pcm_stream_open` / `audio_pcm_stream_write_i16` 已提供 48 kHz 单声道 PCM 输出；FAKE 后端可由 `audio_system_render` 逐样本验证（`engine/tests/test_voice_playback.c:61-96`）。
- 生产 CLI 已有 `--voice-relay`、`--audio=null|record|device` 与 `--audio-device NAME`。目前 remote 分支把 `voice_relay` 当作 server-only 选项拒绝，未用这些选项创建播放系统（`engine/apps/core_app/main.c:975-1009`）。
- 当前 remote 不拥有音频设备，也没有 renderer/render loop；本切片只增加音频输出，不增加视频渲染。

## 3. 方案比较

### A. 复用 `--voice-relay` 与既有 AudioSystem/PCM stream（采用）

remote config 借用调用方 AudioSystem，生产 `run_remote_client` 在 opt-in 时拥有它。改动最小，直接覆盖生产路径，FAKE/null 可重复验证，默认配置零变化。

### B. 新增 `--voice-playback` 与专用音频 owner 线程

配置项和生命周期更多；当前 remote 在单线程产生混音帧，AudioSystem 自身的混音回调已能消费 PCM ring，不需要第二个应用 owner 线程，因此不采用。

### C. 只增加测试 sink 或写入计数

不能证明生产音频路径，不能关闭当前缺口，因此不采用。

## 4. 配置与所有权

`CoreAppRemoteConfig` 增加借用指针 `AudioSystem *voice_playback`，零值 NULL 表示统计-only。所有既有零初始化调用方因此行为不变。

`CoreAppRemoteClient` 增加 `AudioPcmStreamHandle voice_stream`，初始为 0。第一条合法 relay 创建 mixer 时，如果 config 提供播放系统，同时以 48 kHz、单声道、master bus、volume 1 打开 PCM stream；打开失败使该次 remote 操作显式失败。

`core_app_remote_destroy` 先停止进一步输入，再关闭 `voice_stream`，但不销毁借用的 AudioSystem。生产 `run_remote_client` 在 remote client 销毁之后销毁自己拥有的 AudioSystem，保证销毁顺序为 client/stream → AudioSystem。

生产 CLI 映射：

- `--voice-relay` 在 server 上保持原转发行为；在 `--connect` 上表示启用对端语音播放，不再作为 server-only 冲突项。
- `--audio=null` 创建明确的 `AUDIO_BACKEND_NULL` 系统，供无声卡环境与确定性生产回路使用。
- `--audio=device` 使用默认或 `--audio-device` 指定的真实输出。若创建失败、名称被拒绝或只得到 miniaudio `Null` 后端，返回错误，不静默降级。
- `--voice-relay --audio=record` 在 remote 上拒绝，因为 record 没有可写入的 AudioSystem。其它既有 remote/server 校验不变。

## 5. 播放与背压

每次 mixer pop 得到 ready 帧后：

1. 保留现有 `voice_mixed_frames`、`voice_mixed_concealed` 与 `voice_peak` 统计规则。
2. 如果配置了播放系统，普通帧和 concealment 帧都调用 `audio_pcm_stream_write_i16`。concealment 是接收器生成的补偿音频，不能为了统计整齐而从播放中省略。
3. 写返回可能少于 `sample_count`。剩余样本以 1 ms 为单位等待混音回调腾出 ring 空间后继续写；单帧总等待上限 2000 ms。超时、stale 或其它音频错误显式失败，不静默丢帧，也不无限阻塞。
4. 只有整帧全部写入后才增加 `voice_playback_frames` 和 `voice_playback_samples`。写失败增加 `voice_playback_write_failures`，并由 `remote_voice_tick` / `remote_voice_flush` 把错误传播给 `core_app_remote_run`。

新统计字段只追加到 `CoreAppRemoteStats` 和 `network_client_stats` 行末：`voice_playback_frames`、`voice_playback_samples`、`voice_playback_write_failures`。既有字段名称、顺序和含义不变。无播放配置时三个字段均为零。

结束前仍按现有上限冲刷 jitter buffer；播放模式下同样遵守上述写入和背压规则，不把最多 128 个帧一次性无检查塞进有限 ring。

## 6. 错误处理

- 无 config / 无播放指针：现有行为，不是错误。
- PCM open/write 失败：显式 `BREAK_RUNTIME_FAILED`，保留已写统计和错误计数，不伪造成功播放。
- 生产真实设备创建失败、未知设备名或 Null fallback：在连接前失败并释放系统。
- remote open/run/trace 任一路径失败：先销毁 remote client，再销毁生产 AudioSystem。
- 畸形 relay 仍按 best-effort 语音规则处理，不改变 session/protocol_errors 语义。

## 7. TDD 与验收

### 7.1 先 RED

1. 新 remote driver `voice_playback` 模式使用真实 `test_core_app_remote_peer voice_mix`、生产 `CoreAppRemoteClient` 和 FAKE AudioSystem。旧 config 没有播放指针/输出行为，因此新断言失败：没有 PCM stream、播放计数为零，渲染无法得到两路混合峰值。
2. 新生产 CTest 以 `--connect --voice-relay --audio=null` 运行，旧 CLI 以 server-only 冲突 RED；实现后要求 `errors=0`、既有 relay/mixer 统计保持，并满足 `voice_playback_samples = 480 × voice_playback_frames`、帧数等于普通与 concealment 输出之和、write_failures=0。
3. FAKE render 断言输出中存在两路混合后的非零峰值，不能只检查 write 计数。既有无播放 `test_core_app_network_remote_voice_mix` 保持全部旧断言，并要求新播放计数为零。
4. 直接测试有界背压：在 FAKE ring 已填满且没有消费者时，写入必须在 2000 ms 上限失败，而不是部分写入后报成功或永久等待。
5. 生产 CLI 测试 `--voice-relay --audio=record` 与未知真实设备名，均在连接前拒绝；不会退回统计-only。

### 7.2 GREEN 与变异

实现后逐项运行新测试及既有 voice_mix、voice receiver/mixer、remote auth/world 回归。至少验证以下变异分别 RED：

- 不写 PCM 或只写普通帧、不写 concealment 帧；
- 接受部分写入并增加成功计数；
- remote CLI 仍拒绝 `--voice-relay`，或真实设备 Null fallback 被当成真实设备；
- 无播放配置也创建 stream，改变旧行为。

### 7.3 交付门禁

- focused CTest：新 playback、既有 voice_mix、voice receiver/mixer、remote auth/world 和相关 target/naming/CI 合同。
- 独立 Clang ASan+UBSan 同一 focused 集，启用 leak detection 与 UBSan halt。
- 默认全部目标及全部 29 个显式 fuzz 目标构建，未过滤完整 CTest `-j3`，七项仓库/CI 合同。
- 文档 HEAD 再完整复验；普通 fast-forward 合并到 master 后，在主 worktree 再完整复验。
- 推送后查询实际 CI、Windows、Proton、Snowflake 结果。runner 取消、缺 token、未触发与 NOT RUN 分开记录。

## 8. 文档与剩余边界

同步 `core_app_integration.md`、`audio_extended.md`、`online_session_network.md`、`missing_capabilities.md`、`cryengine_parity_status.md`、状态台账和 `Implementation_Status.md`。交付行使用真实生产提交、源码锚点与注册测试名，不提前写未运行的 sanitizer、完整 CTest 或远端结果。

本切片只证明混音 PCM 已进入生产 AudioSystem/PCM stream，并有 FAKE 渲染与 null 后端回路证据。真实听测、真实声卡、跨采样率听感、macOS/iOS、远端 Snowflake 和完整 CryENGINE parity 仍分别保留边界。
