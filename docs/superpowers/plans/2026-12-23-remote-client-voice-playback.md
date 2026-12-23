# Remote Client Voice Playback Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make an opted-in production `core_app --connect --voice-relay` play every mixed peer-voice frame through the existing AudioSystem PCM stream, with exact FAKE-render and null-backend evidence and no change to default clients.

**Architecture:** Add a borrowed `AudioSystem *` to `CoreAppRemoteConfig` and a stream handle to the client. First implement and self-test writes against an explicitly supplied stream, then add lazy stream creation for real relay input, and finally make the production CLI own the AudioSystem. Bounded writes preserve ordinary and concealment frames and propagate failures instead of dropping audio.

**Tech Stack:** C11, `CoreAppRemoteClient`, `BreakVoiceMixer`, `AudioSystem`, `audio_pcm_stream_*`, Snowflake loopback, CMake/CTest, Clang ASan+UBSan.

Spec: `docs/superpowers/specs/2026-12-23-remote-client-voice-playback-design.md`.

## Global Constraints

- Default `--connect` without `--voice-relay` remains statistics-only; existing zero-initialized configs change no behavior.
- Server relay behavior, Snowflake source/pin, message IDs, wire formats, ADPCM, jitter, mixing, saturation and existing stats stay unchanged.
- Write both ordinary and concealment frames. Never report partial writes as successful playback and never wait forever.
- A write loop waits in 1 ms units, with a 2000 ms total deadline per frame; failure increments `voice_playback_write_failures` and propagates `BREAK_RUNTIME_FAILED`.
- `--audio=null` is explicit deterministic output, not audible-hardware evidence. `--audio=record` is rejected for remote playback. Real-device Null fallback is an error.
- New stats fields are appended only: `voice_playback_frames`, `voice_playback_samples`, `voice_playback_write_failures`.
- Do not claim real listening, sound-card, macOS/iOS or remote Snowflake validation without actual receipts.
- Use TDD: run the stated RED before each production change and keep the exact failure evidence. Do not weaken old assertions to obtain GREEN.

---

## File Structure

- `engine/apps/core_app/core_app_remote.h`: borrowed playback config, playback statistics, test-only self-test declaration.
- `engine/apps/core_app/core_app_remote.c`: PCM write/backpressure, lazy open, tick/flush errors, destroy ordering and self-test.
- `engine/apps/core_app/main.c`: production AudioSystem ownership, CLI mapping and validation.
- `engine/tests/test_core_app_remote_driver.c`: self-test entry and real-peer FAKE-render driver.
- `engine/tests/test_core_app_remote_voice_playback.cmake`: real peer + FAKE client process contract.
- `engine/tests/test_core_app_remote_voice_playback_null.cmake`: production CLI + null backend contract.
- `engine/tests/test_core_app_remote_voice_options.cmake`: record/unknown-device rejection contracts.
- `engine/tests/test_core_app_remote_launch.cmake`: optional remote voice/audio CLI forwarding.
- `engine/tests/test_core_app_remote_voice.cmake`: assert legacy stats-only playback counters remain zero.
- `engine/CMakeLists.txt`: four new test registrations and required target dependencies.
- `.github/workflows/ci.yml`: add fake/null playback contracts to the existing Snowflake selection, 63 → 65.
- Documentation and status files listed in Task 4.

### Task 1: PCM write semantics and self-test

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.h`
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/tests/test_core_app_remote_driver.c`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Produces: `CoreAppRemoteConfig.voice_playback`, `CoreAppRemoteClient.voice_stream`, three playback stats, and `core_app_remote_voice_playback_self_test()` under `CORE_APP_REMOTE_TESTING`.
- Deliberately not produced yet: lazy open in `remote_voice_envelope`; the self-test opens its stream explicitly so Task 2 has a real RED.

- [x] **Step 1: Register the missing self-test and observe link RED**

Add to `core_app_remote.h` inside the existing testing block:

```c
#ifdef CORE_APP_REMOTE_TESTING
bool core_app_remote_voice_playback_self_test(void);
#endif
```

Add to `test_core_app_remote_driver.c` before the generic usage fallback:

```c
if (argc == 2 && strcmp(argv[1], "--voice-playback-self-test") == 0) {
    return core_app_remote_voice_playback_self_test() ? 0 : 1;
}
```

Register:

```cmake
add_test(NAME test_core_app_remote_voice_playback_unit
         COMMAND test_core_app_remote_driver --voice-playback-self-test)
set_tests_properties(test_core_app_remote_voice_playback_unit PROPERTIES
    LABELS "headless;core_app;voice" TIMEOUT 20)
```

Run:

```bash
cmake -S engine -B build-voice-playback -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_TESTS=ON \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-voice-playback --target test_core_app_remote_driver -j16
```

Expected: link RED for undefined `core_app_remote_voice_playback_self_test`. Do not add a stub that returns true.

- [x] **Step 2: Add the borrowed config and exact write helper**

Add `#include <audio/audio.h>` to `core_app_remote.h`, `AudioSystem *voice_playback` to `CoreAppRemoteConfig`, and append these fields to `CoreAppRemoteStats`:

```c
u64 voice_playback_frames;
u64 voice_playback_samples;
u64 voice_playback_write_failures;
```

Add `AudioPcmStreamHandle voice_stream` to `CoreAppRemoteClient` and include `audio/audio_extended.h` plus `platform/time.h` in `core_app_remote.c`.

Implement the helper with this exact contract (surrounding error paths may use the file's existing style):

```c
#define CORE_APP_REMOTE_VOICE_WRITE_TIMEOUT_MS 2000u

static BreakRuntimeError remote_voice_write(CoreAppRemoteClient *client,
                                            const i16 *samples, u32 sample_count) {
    if (!client->voice_stream) return BREAK_RUNTIME_FAILED;
    const u64 start_ms = SnowNowMonotonicMs();
    u32 offset = 0u;
    while (offset < sample_count) {
        u32 written = 0u;
        const AudioResult result = audio_pcm_stream_write_i16(
            client->config.voice_playback, client->voice_stream,
            samples + offset, sample_count - offset, &written);
        if (result != AUDIO_OK) {
            client->stats.voice_playback_write_failures++;
            return BREAK_RUNTIME_FAILED;
        }
        if (written > 0u) {
            offset += written;
            continue;
        }
        if (SnowNowMonotonicMs() - start_ms >= CORE_APP_REMOTE_VOICE_WRITE_TIMEOUT_MS) {
            client->stats.voice_playback_write_failures++;
            return BREAK_RUNTIME_FAILED;
        }
        time_sleep_us(1000u);
    }
    client->stats.voice_playback_frames++;
    client->stats.voice_playback_samples += sample_count;
    return BREAK_RUNTIME_OK;
}
```

In `remote_voice_pop`, preserve existing stats, then call this helper whenever `voice_stream != 0`, for both ordinary and concealed output. Return an error to the caller rather than treating a failed write as a successful pop.

- [x] **Step 3: Implement the self-test body**

Implement `core_app_remote_voice_playback_self_test()` in `core_app_remote.c` under `CORE_APP_REMOTE_TESTING` using real `BreakVoiceMixer` and FAKE AudioSystem. The test must:

1. Create a 48 kHz / 480-sample mixer with the same source/sequence pattern as `mixer_output_is_concealed_only_when_every_input_is` in `test_break_voice_mixer.c`, and open the client's PCM stream explicitly with `audio_pcm_stream_open_rate(system, 1u, 48000u, AUDIO_BUS_MASTER, 1.0f, &client->voice_stream)`.
2. Push the same sequence pattern: A seq0=100, B seq0=1000, A seq2=300, B seq1=2000, A seq4=500. Use `break_voice_encode` and `break_voice_mixer_push`, not a mocked filter result.
3. Call `remote_voice_pop` at 0/10/20/30 ms. Require four playback frames and 1920 playback samples, with the last concealed frame included. Require `voice_playback_write_failures=0`.
4. Render 1920 frames with `audio_system_render`; check the first mixed sample is 1100/32768, the second frame begins at 2000/32768, and all samples of the last concealed frame are zero.
5. Fill the remaining ring with `audio_pcm_stream_write_i16`, leaving no consumer. Call `remote_voice_write` for one more sample and require `BREAK_RUNTIME_FAILED` within the 2000 ms contract, one write failure, and unchanged successful frame/sample counts.
6. Close the stream, destroy mixer, AudioSystem and client on every path. Use a local `bool ok` and cleanup labels; do not return early with live resources.

Run:

```bash
cmake --build build-voice-playback --target test_core_app_remote_driver -j16
ctest --test-dir build-voice-playback --output-on-failure --no-tests=error \
  -R '^(test_core_app_remote_voice_playback_unit|test_break_voice_mixer|test_break_online_voice)$'
```

Expected: self-test plus receiver/mixer tests pass; timeout is bounded by the 20 s test property.

- [x] **Step 4: Verify no lazy-open was added and commit**

Temporarily set `client->voice_stream` to zero only in the new self-test before its first pop. The test must fail because no playback occurs, proving it exercises the new write path. Restore it and rerun Step 3.

Commit:

```bash
git add engine/apps/core_app/core_app_remote.h \
  engine/apps/core_app/core_app_remote.c \
  engine/tests/test_core_app_remote_driver.c engine/CMakeLists.txt
git commit -m "core_app: write mixed voice to pcm streams"
```

实施记录：基线 voice_mix/receiver/mixer **3/3 PASS**。新增 self-test 入口先因缺少定义链接 RED。初版夹具用 1000 Hz 打开 PCM stream，被 API 的 8000 Hz 下限拒绝；改为合法 48 kHz/480 样本后，self-test 与 receiver/mixer **3/3 PASS（2.02 秒）**，其中满 ring 有界等待约 2.00 秒。临时把首次 pop 的 stream 置零会立即失败，恢复后再次 **3/3 PASS**。此任务未加入 lazy open，留给 Task 2 的真实 peer 行为 RED。

### Task 2: Lazy production stream creation and real-peer FAKE render

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/tests/test_core_app_remote_driver.c`
- Create: `engine/tests/test_core_app_remote_voice_playback.cmake`
- Modify: `engine/tests/test_core_app_remote_voice.cmake`
- Modify: `engine/CMakeLists.txt`

**Interfaces:**
- Consumes: Task 1 `voice_playback`, `voice_stream`, `remote_voice_write` and stats.
- Produces: lazy `remote_voice_stream_open`, tick/flush error propagation and `test_core_app_network_remote_voice_playback`.

- [x] **Step 1: Add the real-peer FAKE test and observe behavioral RED**

Add `run_voice_playback` to `test_core_app_remote_driver.c`. It must:

- wait for the peer port, use `valid_config` plus `core_app_net_take_secret_env`, create `audio_system_create_ex(AUDIO_BACKEND_FAKE)`, and set `config.voice_playback` before `core_app_remote_create`;
- run the real client with `core_app_remote_connect`, then `core_app_remote_run(client, 0u, report)` until the peer closes;
- require the publicly accessible existing stats `voice_relays=42` and `voice_relay_invalid=1`, `voice_playback_frames >= 20`, `voice_playback_samples == 480 * voice_playback_frames`, and zero write failures; the legacy production voice_mix contract separately retains mixer `sources/accepted/invalid` assertions;
- render up to 32 chunks of 480 frames and require a non-silent sample with absolute magnitude greater than 5000/32768, proving two-source summation reached the AudioSystem, not merely a counter;
- print `client failures=0` only when all assertions pass, destroy client before AudioSystem, and return 0 only on success.

Add the mode parser and usage text for `voice_playback`.

Create `test_core_app_remote_voice_playback.cmake` by following the process pattern in `test_core_app_remote_voice.cmake`, but launch:

```cmake
execute_process(
    COMMAND "${REMOTE_PEER}" "${WORK_DIR}/voice_playback.port"
            "${TLS_CERT}" "${TLS_KEY}" voice_mix
    COMMAND "${REMOTE_CLIENT}" "${WORK_DIR}/voice_playback.port"
            "${WORK_DIR}/voice-playback.report" voice_playback --ca "${TLS_CERT}"
    RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
```

Require both exit codes zero, `client failures=0`, and removal of the peer port file. Register `test_core_app_network_remote_voice_playback` with labels `network;snowflake;core_app;voice` and timeout 180.

Run the new CTest before implementing lazy open:

```bash
cmake --build build-voice-playback --target test_core_app_remote_driver test_core_app_remote_peer -j16
ctest --test-dir build-voice-playback --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_voice_playback$'
```

Expected: the client runs but playback stats are zero and rendering is silent because `remote_voice_envelope` has not created a stream. This is the qualifying behavioral RED.

- [x] **Step 2: Add lazy stream creation and propagate tick/flush errors**

Implement `remote_voice_stream_open(client)` using:

```c
audio_pcm_stream_open(client->config.voice_playback, 1u, AUDIO_BUS_MASTER, 1.0f,
                      &client->voice_stream)
```

Call it beside mixer creation on the first valid relay only when `config.voice_playback != NULL && voice_stream == 0`. Open failure returns `BREAK_RUNTIME_FAILED`. Do not create anything for a NULL playback config.

Change `remote_voice_pop` to return an explicit status plus ready flag, and propagate write failure through `remote_voice_tick` and `remote_voice_flush` into `core_app_remote_run`. Do not silently turn write errors into end-of-stream.

In `core_app_remote_destroy`, close `voice_stream` with `audio_pcm_stream_close` when nonzero, set it to zero, then destroy the mixer. Keep AudioSystem ownership with the caller.

Append the three playback fields to `CoreAppRemoteStats` copying and to the end of `network_client_stats` after `voice_peak`:

```c
" voice_playback_frames=%llu voice_playback_samples=%llu"
" voice_playback_write_failures=%llu\n"
```

- [x] **Step 3: Run FAKE GREEN and legacy stats-only regression**

Update `test_core_app_remote_voice.cmake` to require these additional fields for a client without playback config:

```text
voice_playback_frames=0 voice_playback_samples=0 voice_playback_write_failures=0
```

Run:

```bash
cmake --build build-voice-playback --target core_app test_core_app_remote_driver test_core_app_remote_peer -j16
ctest --test-dir build-voice-playback --output-on-failure --no-tests=error \
  -R '^(test_core_app_remote_voice_playback_unit|test_core_app_network_remote_voice_playback|test_core_app_network_remote_voice_mix|test_core_app_network_remote_auth|test_core_app_network_remote_world)$'
```

Expected: all pass. The FAKE test must show two-source render evidence; the legacy production test must retain all old assertions and have zero playback counters.

- [x] **Step 4: Run mutations and commit**

Run these independent temporary mutations and restore after each RED:

1. Skip the PCM write in `remote_voice_pop`: FAKE test fails.
2. Skip only concealed writes: Task 1 self-test fails with three rather than four playback frames.
3. Accept a partial write and increment success stats: Task 1 backpressure assertion fails.
4. Remove lazy open: the real-peer FAKE test returns to zero playback.

Commit:

```bash
git add engine/apps/core_app/core_app_remote.c \
  engine/tests/test_core_app_remote_driver.c \
  engine/tests/test_core_app_remote_voice_playback.cmake \
  engine/tests/test_core_app_remote_voice.cmake engine/CMakeLists.txt
git commit -m "core_app: play relayed voice through audio streams"
```

实施记录：真实 peer 初次行为 RED 为 `result=0`、42 relays，但 `playback_frames=0`、`render_peak=0`。初版测试误把 mixer 局部 `sources/accepted/invalid` 当作 `CoreAppRemoteStats` 公共字段，编译失败后改为只断言公开 relay 字段，旧 production voice_mix 继续覆盖 mixer 统计。lazy open、tick/flush 错误传播、销毁和统计接线后，unit/FAKE/legacy/auth/world **5/5 PASS**。四项变异（不写 PCM、跳过 concealed、接受部分写入、移除 lazy open）分别 RED 并恢复。旧 voice_mix 行尾匹配修正后最终再次 **5/5 PASS（8.14 秒）**，无播放配置的三个新计数均为零。

### Task 3: Production CLI ownership, null loopback and rejection paths

**Files:**
- Modify: `engine/apps/core_app/main.c`
- Modify: `engine/tests/test_core_app_remote_launch.cmake`
- Create: `engine/tests/test_core_app_remote_voice_playback_null.cmake`
- Create: `engine/tests/test_core_app_remote_voice_options.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml`

**Interfaces:**
- Consumes: Task 2 lazy stream and error propagation.
- Produces: production `--connect --voice-relay --audio=null|device [--audio-device NAME]`, with AudioSystem owned by `run_remote_client`.

- [x] **Step 1: Add production null/options tests and observe CLI RED**

Add optional forwarding to `test_core_app_remote_launch.cmake`:

```cmake
if(CLIENT_VOICE_RELAY)
    list(APPEND client_input_args --voice-relay)
endif()
if(DEFINED CLIENT_AUDIO AND NOT "${CLIENT_AUDIO}" STREQUAL "")
    list(APPEND client_input_args --audio "${CLIENT_AUDIO}")
endif()
if(DEFINED CLIENT_AUDIO_DEVICE AND NOT "${CLIENT_AUDIO_DEVICE}" STREQUAL "")
    list(APPEND client_input_args --audio-device "${CLIENT_AUDIO_DEVICE}")
endif()
```

Create `test_core_app_remote_voice_playback_null.cmake` using the real `voice_mix` peer and production launcher with `CLIENT_VOICE_RELAY=ON`, `CLIENT_AUDIO=null`. Require:

```text
errors=0
voice_relays=42
voice_relay_invalid=1
voice_sources=2
voice_accepted=40
voice_invalid=1
voice_playback_write_failures=0
```

Also require `voice_playback_frames >= 20`, `voice_playback_samples == 480 * voice_playback_frames`, and playback frames equal to `voice_mixed_frames + voice_mixed_concealed`. Keep the old peak assertion.

Create `test_core_app_remote_voice_options.cmake` to run production `core_app` without any peer. Set a valid `CORE_APP_TEST_PSK` and use these common arguments, so missing credentials or connection refusal cannot be the reason for failure:

```cmake
set(common_args
    --network --connect 127.0.0.1:1 --world-replication
    --client-ca "${TLS_CERT}" --psk-env CORE_APP_TEST_PSK
    --trace "${WORK_DIR}/options.trace" --voice-relay)
execute_process(COMMAND "${CORE_APP}" ${common_args} --audio=record
    RESULT_VARIABLE record_rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
execute_process(COMMAND "${CORE_APP}" ${common_args}
    --audio=device --audio-device=break-no-such-output
    RESULT_VARIABLE device_rc OUTPUT_VARIABLE out ERROR_VARIABLE err)
```

- `--voice-relay --audio=record`: require exit 2 and the exact error `--voice-relay requires --audio=null|device for remote playback`.
- `--voice-relay --audio=device --audio-device=break-no-such-output`: require exit 2 and an error containing `remote voice playback device`, proving failure occurs before connection rather than silently becoming statistics-only.
- `--voice-relay --audio=device "--audio-device=NULL Playback Device"`: require exit 2 and `remote voice playback device unavailable`, explicitly proving a successfully created miniaudio Null backend is not accepted as a real output device.

Register both tests and run:

```bash
cmake --build build-voice-playback --target core_app test_core_app_remote_peer -j16
ctest --test-dir build-voice-playback --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_remote_voice_playback_null|test_core_app_remote_voice_options)$'
```

Expected: null fails with `--connect conflicts with server-only options`; record is also rejected, but only by the old server-only conflict, not by the required new validation. Unknown device must not be accepted as a successful playback run.

- [x] **Step 2: Own AudioSystem in run_remote_client**

Extend `run_remote_client` parameters with `CoreAppAudioMode audio_mode`, `const char *audio_device_name`, and `bool voice_playback`.

Before `core_app_remote_open`:

```c
AudioSystem *playback = NULL;
if (voice_playback) {
    if (audio_mode == CORE_APP_AUDIO_NULL) {
        playback = audio_system_create_ex(AUDIO_BACKEND_NULL);
    } else {
        AudioResult created = audio_system_create_named(
            AUDIO_BACKEND_DEFAULT, audio_device_name, &playback);
        if (created != AUDIO_OK) {
            fprintf(stderr, "core_app: remote voice playback device rejected\n");
            return BREAK_RUNTIME_REJECTED;
        }
        if (strcmp(audio_system_backend_name(playback), "Null") == 0) {
            audio_system_destroy(playback);
            fprintf(stderr, "core_app: remote voice playback device unavailable\n");
            return BREAK_RUNTIME_UNAVAILABLE;
        }
    }
    if (!playback) {
        fprintf(stderr, "core_app: remote voice playback device unavailable\n");
        return BREAK_RUNTIME_UNAVAILABLE;
    }
    config->voice_playback = playback;
}
```

After every success/failure path, destroy the client first and then `audio_system_destroy(playback)`. Refactor the existing early returns into the file's cleanup style so trace-open and remote-open failures cannot leak the system.

At the call site pass `config.audio_mode`, `config.audio_device_name`, and `net_config.voice_relay`. Remove `net_config.voice_relay` from the remote server-only conflict list. Add before it:

```c
if (net_config.voice_relay && config.audio_mode == CORE_APP_AUDIO_RECORD) {
    return cli_error("--voice-relay requires --audio=null|device for remote playback");
}
```

Server-only behavior must remain unchanged.

- [x] **Step 3: Run production GREEN and CI selection**

Run:

```bash
cmake --build build-voice-playback --target core_app test_core_app_remote_driver test_core_app_remote_peer -j16
ctest --test-dir build-voice-playback --output-on-failure --no-tests=error \
  -R '^(test_core_app_remote_voice_playback_unit|test_core_app_network_remote_voice_playback|test_core_app_network_remote_voice_playback_null|test_core_app_remote_voice_options|test_core_app_network_remote_voice_mix|test_core_app_network_remote_auth|test_core_app_network_remote_world)$'
```

Expected: all pass. Null playback counters match the ordinary+concealment outputs; record/unknown device fail with the required messages.

Add `test_core_app_network_remote_voice_playback` and `test_core_app_network_remote_voice_playback_null` to the existing Snowflake test regex in `.github/workflows/ci.yml`, and change only its exact registration assertion from `Total Tests: 63` to `Total Tests: 65`. Do not count queued/cancelled/token-skipped jobs as executed.

- [x] **Step 4: Run CLI mutations and commit**

Mutate and restore:

1. Restore `net_config.voice_relay` to the server-only conflict: null contract RED.
2. Accept `--audio=record` for remote playback: options contract RED.
3. Treat backend `Null` as a real device when `--audio=device`: unknown/unavailable device contract RED.
4. Destroy AudioSystem before the remote client: ASan focused test must expose the ownership violation; restore before continuing.

Commit:

```bash
git add engine/apps/core_app/main.c \
  engine/tests/test_core_app_remote_launch.cmake \
  engine/tests/test_core_app_remote_voice_playback_null.cmake \
  engine/tests/test_core_app_remote_voice_options.cmake \
  engine/CMakeLists.txt .github/workflows/ci.yml
git commit -m "core_app: enable remote voice playback"
```

实施记录：旧 CLI 的 server-only 冲突使 options 与 null 均 RED；null 初版夹具把冲突放大为 120 秒 peer 等待，改为 10 秒并检查结果数后明确看到同一冲突。生产 AudioSystem 所有权和 CLI 接线后，unit/FAKE/null/options/legacy/auth/world **7/7 PASS**。options 另以 `NULL Playback Device` 显式证明 Null 后端不能冒充真实设备。恢复 server-only 冲突、允许 record、接受 Null 后端三项变异均 RED 并恢复；提前销毁 AudioSystem 的变异在 ASan 下精确报告 `heap-use-after-free`，恢复后普通 focused 再次 **7/7 PASS（7.82 秒）**。Snowflake 选择已加入 fake/null 两项，注册与执行摘要均 **63→65**，CI 语义合同先 RED 后 GREEN。

### Task 4: Documentation, sanitizer, full gate and delivery

**Files:**
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/audio_extended.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/specs/2026-12-23-remote-client-voice-playback-design.md`
- Modify: `docs/superpowers/plans/2026-12-23-remote-client-voice-playback.md`
- Modify: `engine/tests/test_status_ledger.py`

- [x] **Step 1: Record behavior and narrow the ledger**

Document the borrowed/owned AudioSystem split, lazy stream lifecycle, ordinary+concealment writes, 2000 ms backpressure, CLI mapping, FAKE-render/null evidence, and real listening boundary. Keep historical dated text unchanged except the current-status line at `missing_capabilities.md:208`.

Change line 208 to say playback is delivered by the actual Task 3 commit and the remaining boundary is real listening/sound-card validation. Add a delivered row to `cryengine_parity_status.md` using the actual Task 3 short commit, capability `生产客户端对端语音 PCM 播放`, anchor file `engine/apps/core_app/main.c`, anchor literal `config->voice_playback = playback`, and registered test `test_core_app_network_remote_voice_playback`.

Replace open row `对端语音经音频设备播放` with `对端语音真实听测与声卡验收`, referencing `docs/cross_engine/missing_capabilities.md:208`. Update `DELIVERED` and `OPEN` in `engine/tests/test_status_ledger.py` to exactly match. Expected ledger: **61 delivered, 15 open, 32 kept, 0 findings**.

Run:

```bash
python3 engine/tests/test_status_ledger.py .
python3 engine/tests/verify_status_ledger.py .
```

- [x] **Step 2: Run focused ASan+UBSan**

```bash
cmake -S engine -B build-voice-playback-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER=clang -DENGINE_RHI_BACKEND=opengl \
  -DENGINE_BUILD_TESTS=ON -DENGINE_BUILD_FUZZ_SMOKE=ON \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-voice-playback-asan --target \
  test_core_app_remote_driver test_core_app_remote_peer core_app \
  test_break_voice_mixer test_break_online_voice -j16
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
ctest --test-dir build-voice-playback-asan --output-on-failure --no-tests=error \
  -R '^(test_core_app_remote_voice_playback_unit|test_core_app_network_remote_voice_playback|test_core_app_network_remote_voice_playback_null|test_core_app_remote_voice_options|test_core_app_network_remote_voice_mix|test_break_voice_mixer|test_break_online_voice)$'
```

Expected: 7/7 PASS, no sanitizer/leak diagnostics.

实施记录：最终恢复代码的 ASan+UBSan focused **7/7 PASS（2.57 秒）**，无 sanitizer/leak 诊断。提前销毁 AudioSystem 的变异在同一构建树精确报 `heap-use-after-free`，恢复后普通 focused 与 sanitizer focused 均通过。Scoped 自查未发现新的产品缺陷，未启动独立 reviewer。

- [x] **Step 3: Build all targets and run full CTest**

```bash
cmake --build build-voice-playback -j16
cmake --build build-voice-playback -j16 --target \
  fuzz_scene_serial fuzz_net_packet fuzz_decode_image fuzz_vfs_pak \
  fuzz_asset_gltf fuzz_mycompose_tree fuzz_mycompose_intent \
  fuzz_core_app_checkpoint fuzz_core_app_scenario fuzz_core_app_network \
  fuzz_core_app_identity_shared fuzz_world_delta_wire \
  fuzz_runtime_metrics_decode fuzz_runtime_metrics_retry_load \
  fuzz_runtime_metrics_decompress fuzz_prediction_wire fuzz_break_combat_wire \
  fuzz_projectile_replica fuzz_physics_replay_context \
  fuzz_core_app_character_prediction fuzz_break_online_voice \
  fuzz_crash_symbols fuzz_crash_record fuzz_crash_cluster fuzz_break_xml \
  fuzz_update_manifest fuzz_http_head fuzz_break_identity_directory_wire \
  fuzz_break_identity_directory_cache fuzz_editor_remote
ctest --test-dir build-voice-playback --output-on-failure --no-tests=error -j3
```

Expected baseline after four new registrations: **719 registered**, with only the four established conditional skips. Record actual PASS/SKIP/time rather than assuming the count.

实施记录：默认全部目标和 29 个显式 fuzz 目标构建成功，未过滤 CTest **719 = 715 PASS + 4 SKIP + 0 FAIL（426.15 秒）**，fuzz label **37 项**，四个 SKIP 均为既有配置项。

- [x] **Step 4: Run contracts and commit documentation**

```bash
ctest --test-dir build-voice-playback --output-on-failure --no-tests=error \
  -R '^(test_status_ledger|test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract|test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
python3 engine/tests/verify_status_ledger.py .
git diff --check origin/master...HEAD
```

Expected: 7/7 PASS, 61 Git rows, zero findings, no whitespace errors. Record actual RED/GREEN and gates in `Implementation_Status.md`, update spec status and plan checkboxes, then commit with `docs: record remote voice playback`.

实施记录：七项合同 **7/7 PASS（224.24 秒）**，Git 台账 **61 rows，0 findings**，whitespace 检查通过。RED/GREEN、变异、sanitizer、全量 CTest 与剩余边界已写入 `Implementation_Status.md`。

- [x] **Step 5: Reverify final documentation HEAD**

Require a clean worktree and rerun Step 3 and Step 4 on the exact documentation HEAD. Then fast-forward merge the isolated branch into `master`, rerun the same build/fuzz/full CTest/seven contracts on the merged SHA in the main worktree, and clean up only this slice's worktree and branch. Do not force-push.

实施记录：最终隔离 HEAD `9bb56ad1` 的默认/29 fuzz 构建、完整 CTest **719 = 715 PASS + 4 SKIP + 0 FAIL（426.84 秒）**、七项合同 **7/7（222.08 秒）**、Git 台账与干净工作区检查通过。主 worktree fast-forward 后全新构建，完整 CTest **719 = 715 PASS + 4 SKIP + 0 FAIL（425.60 秒）**、七项合同 **7/7（217.36 秒）**；隔离 worktree 与功能分支已清理。

- [x] **Step 6: Push and record actual remote results**

```bash
git fetch origin
git merge-base --is-ancestor origin/master HEAD
git push origin master
git ls-remote origin refs/heads/master
git rev-parse HEAD
```

Require matching SHAs and a clean worktree. Query actual CI, Windows D3D12, Proton and Snowflake jobs. Record overall status separately from job success/cancellation/token skips. Snowflake NOT RUN remains NOT RUN when the runner is not acquired or the token is missing. Keep real listening/sound-card validation and the long-lived full CryENGINE parity goal open.

实施记录：首轮推送 `2d55fbca..9bb56ad1` 后 `ls-remote` 与本地 HEAD 一致、左右计数 0 0。主 CI run `51323568031` 为 **22 success + 3 skipped + 3 cancelled，0 个产品失败作业**；macOS Redis、Snowflake、native Metal 均零步骤 runner 未接收。Windows run `51323568003` 与 Proton run `51326154636` 均 success。Snowflake 和 QUIC 均为零步骤基础设施取消、**NOT RUN**。实际结果已写入 `Implementation_Status.md`，最终状态文档提交须重新完整复验后再推送，长期 parity 继续 active。
