# Remote Server Voice Playback Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make an opted-in production remote client receive the server's existing `0x4006` BRV2 voice, apply jitter/concealment, and mix its PCM with existing peer relays through AudioSystem without inventing a session id.

**Architecture:** A separate `BreakVoiceReceiver` owns native server voice, while the existing `BreakVoiceMixer` remains exclusive to nonzero relay session ids. A second PCM stream sends native ordinary and concealed audio to AudioSystem, which performs the final server+relay mix. Existing borrowed AudioSystem ownership, bounded writes and stats-only defaults remain intact.

**Tech Stack:** C11, `CoreAppRemoteClient`, `BreakVoiceReceiver`, `BreakVoiceMixer`, `AudioSystem`, PCM streams, pinned Snowflake TLS/AUTH-v2, CMake/CTest, Clang ASan+UBSan.

Spec: `docs/superpowers/specs/2026-12-23-remote-server-voice-playback-design.md`.

## Global Constraints

- Do not change Snowflake source/pin, `0x4006`/`0x4007`, wire formats, ADPCM, source-id rules or existing relay statistics.
- Never feed native voice to `break_voice_mixer_push` as source 0 or another fabricated id.
- `CoreAppRemoteConfig.voice_server_receive` defaults to false and must be explicitly enabled by production `--voice-relay` or a stats-only test; disabled configs neither allocate a native receiver nor change old stats.
- No playback config means statistics-only; no native input means every new native statistic and stream remains zero/unopened.
- Both ordinary and concealed frames use their own stream. Never concatenate native PCM into the relay stream and call that mixing.
- Keep partial-write retry at 1 ms, bounded by 2000 ms per frame. Only complete frames increment playback success counters; failures propagate.
- New stats are appended only: `voice_server_accepted`, `voice_server_invalid`, `voice_server_frames`, `voice_server_concealed`, `voice_server_peak`.
- `--voice=fake`, FAKE render and `--audio=null` are deterministic data-plane evidence, not real microphone, speaker or listening evidence.
- Use TDD: obtain the stated behavioral RED before each implementation stage. Do not remove old assertions to obtain GREEN.
- Work inline in this session. Do not dispatch subagents. Do not address the unrelated unresolved `#326` in this slice.

---

## File Structure

- `engine/apps/core_app/core_app_remote.h`: append native receiver/output statistics.
- `engine/apps/core_app/core_app_remote.c`: native receiver lifecycle, tick/flush, second stream, common write helper and stats.
- `engine/tests/test_core_app_remote_peer.c`: deterministic native `0x4006`, one missing sequence, two invalid BRV2 inputs and existing two-source relay.
- `engine/tests/test_core_app_remote_driver.c`: native stats-only and FAKE playback clients.
- `engine/tests/test_core_app_remote_voice_server.cmake`: native stats-only real-peer contract.
- `engine/tests/test_core_app_remote_voice_server_playback.cmake`: native + two relay source FAKE-render contract.
- `engine/tests/test_core_app_remote_voice_server_null.cmake`: actual production server/client null-output contract.
- `engine/tests/test_core_app_remote_voice.cmake` and existing playback contracts: native fields remain zero for old peers.
- `engine/CMakeLists.txt`: register three network tests and a unit self-test only if a new one is needed.
- `.github/workflows/ci.yml`: add all three to the Snowflake selection; independently verified actual baseline 66 → final 69.
- `engine/tests/test_ci_execution_semantics.cmake`: require all three in the executed selection and update registration/execution counts to the CTest-verified 69.
- Documentation/status files listed in Task 3.

### Task 1: Native server receiver and statistics-only behavior

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.h`
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/tests/test_core_app_remote_peer.c`
- Modify: `engine/tests/test_core_app_remote_driver.c`
- Create: `engine/tests/test_core_app_remote_voice_server.cmake`
- Modify: `engine/tests/test_core_app_remote_voice.cmake`
- Modify: `engine/tests/test_core_app_remote_voice_playback.cmake`
- Modify: `engine/tests/test_core_app_remote_voice_playback_null.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml`

**Interfaces:**
- Produces: native `0x4006` receive, jitter/concealment and five public statistics. No native PCM stream yet.
- Consumes: existing `remote_voice_tick`, `remote_voice_flush`, `BreakVoiceReceiver` and peer `peer_send`.
- Deliberately deferred: `voice_server_stream`, so Task 2 starts with zero native playback and a real RED.

- [x] **Step 1: Configure the isolated build and append zero-compatible stats**

Use an isolated worktree after the committed design/plan. Configure:

```bash
cmake -S engine -B build-voice-server -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_TESTS=ON \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
```

Append to `CoreAppRemoteStats` after `voice_playback_write_failures`:

```c
u64 voice_server_accepted;
u64 voice_server_invalid;
u64 voice_server_frames;
u64 voice_server_concealed;
u64 voice_server_peak;
```

Append those five zero-valued fields to `network_client_stats`. Add zero assertions to the old `voice_mix`, FAKE playback and null playback scripts. Build and run these three tests; they must remain green before native behavior is added.

- [x] **Step 2: Add native input and the stats-only real-peer test**

In `test_core_app_remote_peer.c`, add:

```c
static bool peer_send_voice_server(RemoteTestPeer *peer, u32 sequence, bool bad_frame) {
    BreakVoiceFrame frame;
    u8 voice[BREAK_VOICE_MAX_DATAGRAM_SIZE];
    u32 size = 0u;
    memset(&frame, 0, sizeof(frame));
    frame.sequence = sequence;
    frame.sample_rate = 48000u;
    frame.channels = 1u;
    frame.sample_count = BREAK_VOICE_MAX_SAMPLES;
    for (u32 i = 0u; i < frame.sample_count; ++i) {
        frame.samples[i] = (i16)lrint(6000.0 * sin(2.0 * 3.14159265358979323846 *
                                                   1000.0 * (double)i / 48000.0));
    }
    if (break_voice_encode_adpcm(&frame, voice, sizeof(voice), &size) != BREAK_RUNTIME_OK)
        return false;
    if (bad_frame) voice[0] ^= 0xffu;
    return peer_send(peer, BREAK_NET_MESSAGE_ID_CORE_VOICE, 1u, voice, size);
}
```

Add `voice_server_mix` as an accepted peer mode. Reuse the existing snapshot/full/ACK prelude and the 20-frame two-source relay. Before the relays, send native sequences `0..20` except `10`, then two bad BRV2 frames. This yields 20 accepted native frames, one missing sequence for concealment and two invalid frames. Finish with the existing clock barrier and close. Do not wrap native packets in `0x4007`. Keep unsupported outer versions on the existing registry protocol-error path, outside this voice-best-effort test.

Add driver mode `voice_server` with a NULL `voice_playback` config and a real client. Require `protocol_errors=0`, `voice_relays=42`, `voice_relay_invalid=1`, `voice_server_accepted=20`, `voice_server_invalid=2`, `voice_server_frames=20`, `voice_server_concealed >= 1`, `voice_server_peak > 5000`, all three playback counters zero and `voice_sources=2` in the trace. Print all these values to its report. Register `test_core_app_network_remote_voice_server` with `network;snowflake;core_app;voice` and timeout 180; include it in the Snowflake selection and change the independently verified registration 66 → 67.

- [x] **Step 3: Observe behavioral RED**

```bash
cmake --build build-voice-server --target \
  test_core_app_remote_driver test_core_app_remote_peer core_app -j16
ctest --test-dir build-voice-server --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_voice_server$'
```

Expected: relay assertions still succeed, but native accepted/frames/peak are zero and concealed is zero because dispatch ignores `0x4006`. Do not create a fake passing stats implementation.

- [x] **Step 4: Implement receiver-only native processing**

Add these client fields:

```c
BreakVoiceReceiver *voice_server_receiver;
u64 voice_server_next_pop_ms;
```

Factor the existing relay stream settings into a shared value-returning helper:

```c
static BreakVoiceStreamConfig remote_voice_stream_config(void) {
    BreakVoiceStreamConfig config;
    memset(&config, 0, sizeof(config));
    config.sample_rate = 48000u;
    config.channels = 1u;
    config.sample_count = BREAK_VOICE_MAX_SAMPLES;
    config.jitter_delay_ms = 40u;
    config.jitter_capacity = 64u;
    config.queue_capacity = 4u;
    return config;
}
```

On the first version-1 `0x4006`, create `voice_server_receiver` with that config and set its next pop time from `SnowNowMonotonicMs()`. If a wrong version ever reaches dispatch, preserve the other handlers' protocol-error/INVALID behavior; the registry normally rejects it first. Push the exact payload, count an immediate INVALID as native invalid, pump 64 frames, and preserve best-effort voice behavior for malformed BRV1/BRV2 in a valid envelope. `remote_dispatch` must route `BREAK_NET_MESSAGE_ID_CORE_VOICE` here without changing the relay branch.

Implement `remote_server_voice_pop(client, now_ms, &ready)`: pop one due `BreakVoicePlayback`, increment native concealed or ordinary frames and ordinary peak. Implement independent 10 ms tick/catch-up and final flush loops. Call native tick before `remote_voice_tick`'s existing `if (!voice_mixer) return OK`; call native flush before the same early return in `remote_voice_flush`. Do not add PCM writes in this task.

Expose accepted and receiver-invalid plus any immediate payload rejection in both stats APIs, without double-counting receiver-reported malformed frames. Destroy the native receiver in `core_app_remote_destroy`. Old relay receiver creation and destruction stay unchanged.

- [x] **Step 5: Run native GREEN and old regressions**

```bash
cmake --build build-voice-server --target \
  test_core_app_remote_driver test_core_app_remote_peer core_app \
  test_break_voice_mixer test_break_online_voice -j16
ctest --test-dir build-voice-server --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_remote_voice_server|test_core_app_network_remote_voice_mix|test_core_app_network_remote_voice_playback|test_core_app_network_remote_voice_playback_null|test_core_app_remote_voice_playback_unit|test_break_voice_mixer|test_break_online_voice)$'
```

Expected: 7/7 PASS. Native stats-only has zero playback counters; old peers have zero native fields.

- [x] **Step 6: Prove receiver-path mutations and commit**

Temporarily remove only native dispatch: the new test returns to zero native statistics. Restore. Temporarily make native pop return without calling the receiver: accepted remains 20 but ordinary/concealed output and peak assertions fail. Restore and rerun the focused set. Verify `git diff --check`, then commit:

```bash
git add engine/apps/core_app/core_app_remote.h engine/apps/core_app/core_app_remote.c \
  engine/tests/test_core_app_remote_peer.c engine/tests/test_core_app_remote_driver.c \
  engine/tests/test_core_app_remote_voice_server.cmake \
  engine/tests/test_core_app_remote_voice.cmake \
  engine/tests/test_core_app_remote_voice_playback.cmake \
  engine/tests/test_core_app_remote_voice_playback_null.cmake \
  engine/CMakeLists.txt .github/workflows/ci.yml
git commit -m "core_app: receive native server voice"
```

### Task 2: Independent native PCM stream and production playback

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/tests/test_core_app_remote_driver.c`
- Create: `engine/tests/test_core_app_remote_voice_server_playback.cmake`
- Create: `engine/tests/test_core_app_remote_voice_server_null.cmake`
- Modify: `engine/tests/test_core_app_remote_voice_playback.cmake`
- Modify: `engine/tests/test_core_app_remote_voice_playback_null.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml`

**Interfaces:**
- Consumes: Task 1 receiver/pop/statistics.
- Produces: `voice_server_stream`, `remote_voice_stream_open(client, &handle)` and `remote_voice_write(client, handle, samples, count)`, with unchanged aggregate playback statistics.

- [x] **Step 1: Add FAKE three-source and real production null tests**

Generalize the existing `run_voice_playback` to accept `bool expect_server`. Keep its old `voice_playback` mode passing false. Add `voice_server_playback` passing true. In server mode require the Task 1 native counts, `voice_playback_frames >= 41`, samples exactly `480 * playback_frames`, zero write failures and rendered peak greater than `11000 / 32768.0`. The old two-relay mix peaks below 6000/32768; the aligned 6000-amplitude native tone must lift the real mix above the threshold. Preserve the old mode's `> 5000/32768` assertion.

Create `test_core_app_remote_voice_server_playback.cmake` using peer `voice_server_mix` and driver `voice_server_playback`. Require both exit codes zero and `client failures=0`.

Create `test_core_app_remote_voice_server_null.cmake` with concurrent commands:

```cmake
execute_process(
  COMMAND "${CORE_APP}" --render=record --audio=record --fixed-step
          --assets "${ASSET_DIR}" --scenario "${SCENARIO}" --frames 180
          --network --bind 127.0.0.1:0 --world-replication --voice=fake --voice-relay
          --tls-cert "${TLS_CERT}" --tls-key "${TLS_KEY}"
          --psk-env CORE_APP_TEST_PSK --port-file "${WORK_DIR}/server.port"
          --net-poll-ms 1 --trace "${WORK_DIR}/server.trace"
  COMMAND "${CMAKE_COMMAND}"
          -DCORE_APP=${CORE_APP} -DPORT_FILE=${WORK_DIR}/server.port
          -DCA_FILE=${TLS_CERT} -DTRACE_FILE=${WORK_DIR}/client.trace
          -DCLIENT_VOICE_RELAY=ON -DCLIENT_AUDIO=null
          -P ${CMAKE_CURRENT_LIST_DIR}/test_core_app_remote_launch.cmake
  RESULTS_VARIABLE results OUTPUT_VARIABLE out ERROR_VARIABLE err TIMEOUT 120)
```

Pass `SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app/deterministic.scenario` and `ASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app`. Require both exit codes zero, port-file cleanup, server `voice_frames_sent >= 20`, client `errors=0`, `voice_relays=0`, native accepted/ordinary output at least 20, native peak above 1000, write failures zero, samples `480 * playback_frames`, and `playback_frames = native_frames + native_concealed` because this circuit has no relay input.

Register both tests, include them in the Snowflake selection and change registration 67 → 69.

- [x] **Step 2: Observe playback RED before stream creation**

```bash
cmake --build build-voice-server --target \
  test_core_app_remote_driver test_core_app_remote_peer core_app -j16
ctest --test-dir build-voice-server --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_remote_voice_server_playback|test_core_app_network_remote_voice_server_null)$'
```

Expected: native accepted/ordinary/concealed statistics are present, but native playback is absent; FAKE remains a two-source mix and production null has zero playback frames. The stats-only Task 1 test must stay green.

- [x] **Step 3: Add the second stream without changing the relay path**

Add `AudioPcmStreamHandle voice_server_stream`; Task 1's `u64 voice_server_next_pop_ms` remains owned by the native receiver. Generalize the existing helpers to these signatures:

```c
static BreakRuntimeError remote_voice_stream_open(CoreAppRemoteClient *client,
                                                  AudioPcmStreamHandle *stream);
static BreakRuntimeError remote_voice_write(CoreAppRemoteClient *client,
                                            AudioPcmStreamHandle stream,
                                            const i16 *samples, u32 sample_count);
```

`remote_voice_stream_open` returns OK for a NULL playback config or nonzero `*stream`; otherwise it opens 48 kHz mono/master/volume 1 into `*stream`. `remote_voice_write` uses the passed handle and the existing 2000 ms loop unchanged. Update relay call sites and the existing self-test to pass `client->voice_stream`.

At native receiver creation, open `voice_server_stream` with the same lazy rule. After native ordinary or concealed pop, call `remote_voice_write(client, client->voice_server_stream, ...)` only when nonzero; propagate errors through native tick/flush. Never write native samples to `voice_stream`.

In destroy, close both stream handles before destroying the mixer and native receiver; production `run_remote_client` still destroys AudioSystem only after `core_app_remote_destroy`. Append no additional stats; the existing playback counters count both streams.

- [x] **Step 4: Run playback GREEN and compatibility regressions**

```bash
cmake --build build-voice-server --target \
  test_core_app_remote_driver test_core_app_remote_peer core_app \
  test_break_voice_mixer test_break_online_voice -j16
ctest --test-dir build-voice-server --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_remote_voice_server|test_core_app_network_remote_voice_server_playback|test_core_app_network_remote_voice_server_null|test_core_app_network_remote_voice_mix|test_core_app_network_remote_voice_playback|test_core_app_network_remote_voice_playback_null|test_core_app_remote_voice_playback_unit|test_core_app_remote_voice_options|test_break_voice_mixer|test_break_online_voice)$'
```

Expected: 10/10 PASS, including actual three-source FAKE render and production server `--voice=fake` → client null playback. Old native/playback defaults remain zero where appropriate.

- [x] **Step 5: Run stream/lifetime mutations and commit**

Independently verify and restore:

1. Do not open native stream: FAKE and production null tests fail.
2. Write native PCM into `voice_stream`: FAKE three-source peak assertion fails.
3. Skip native concealed writes: native `playback_frames = frames + concealed` production assertion fails.
4. Destroy AudioSystem before the remote client in the driver: focused ASan in Task 3 detects the invalid access; restore immediately after recording the diagnostic.

Run normal focused tests after every restore, `git diff --check`, then commit:

```bash
git add engine/apps/core_app/core_app_remote.c \
  engine/tests/test_core_app_remote_driver.c \
  engine/tests/test_core_app_remote_voice_server_playback.cmake \
  engine/tests/test_core_app_remote_voice_server_null.cmake \
  engine/tests/test_core_app_remote_voice_playback.cmake \
  engine/tests/test_core_app_remote_voice_playback_null.cmake \
  engine/CMakeLists.txt .github/workflows/ci.yml
git commit -m "core_app: play native server voice"
```

### Task 3: Documentation, sanitizer and final delivery

**Files:**
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/audio_extended.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/specs/2026-12-23-remote-server-voice-playback-design.md`
- Modify: `docs/superpowers/plans/2026-12-23-remote-server-voice-playback.md`
- Modify: `engine/tests/test_status_ledger.py`

- [x] **Step 1: Update current behavior and the status ledger**

Document independent native receiver/stream, no fabricated session id, unchanged relay mixer/source statistics, native ordinary+concealed playback, FAKE three-source proof and actual production null circuit. Preserve dated historical sections and state explicitly that client uplink, Opus, spatialization, real listening and hardware remain open.

Add a delivered row for the actual Task 2 commit: capability `生产客户端接收服务端原生语音并播放`, anchor file `engine/apps/core_app/core_app_remote.c`, anchor literal `client->voice_server_stream`, test `test_core_app_network_remote_voice_server_null`. Add an open row `生产客户端麦克风采集与语音上行`, referencing the new native-playback section's exact line in `docs/design/online_session_network.md`; keep the real-listening/hardware open row and do not claim full Cry VoIP parity. Update both `DELIVERED` and `OPEN` in `test_status_ledger.py` to match exactly. Expected ledger: **62 delivered, 16 open, 32 kept, 0 findings**.

```bash
python3 engine/tests/test_status_ledger.py .
python3 engine/tests/verify_status_ledger.py .
```

- [x] **Step 2: Run focused ASan+UBSan and lifetime mutation**

```bash
cmake -S engine -B build-voice-server-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER=clang -DENGINE_RHI_BACKEND=opengl \
  -DENGINE_BUILD_TESTS=ON -DENGINE_BUILD_FUZZ_SMOKE=ON \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-voice-server-asan --target \
  test_core_app_remote_driver test_core_app_remote_peer core_app \
  test_break_voice_mixer test_break_online_voice -j16
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
ctest --test-dir build-voice-server-asan --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_remote_voice_server|test_core_app_network_remote_voice_server_playback|test_core_app_network_remote_voice_server_null|test_core_app_network_remote_voice_mix|test_core_app_network_remote_voice_playback|test_core_app_network_remote_voice_playback_null|test_core_app_remote_voice_playback_unit|test_core_app_remote_voice_options|test_break_voice_mixer|test_break_online_voice)$'
```

Expected: 10/10 PASS, no sanitizer/leak output. Record the Task 2 premature-AudioSystem-destruction failure here, restore, and rerun this complete set. Do not interpret FAKE/null output as listening evidence.

- [x] **Step 3: Build all targets/fuzz and run full CTest**

```bash
cmake --build build-voice-server -j16
cmake --build build-voice-server -j16 --target \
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
ctest --test-dir build-voice-server --output-on-failure --no-tests=error -j3
```

Expected registration: **722** after three new tests, with only the four established conditional skips. Record actual PASS/SKIP/time and never replace failures with a filtered success claim.

- [x] **Step 4: Run contracts and commit documentation**

```bash
ctest --test-dir build-voice-server --output-on-failure --no-tests=error \
  -R '^(test_status_ledger|test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract|test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
python3 engine/tests/verify_status_ledger.py .
git diff --check origin/master...HEAD
```

Expected: 7/7 PASS, 62 Git rows and zero findings. Record exact RED/GREEN, mutations, sanitizer and full-suite results in `Implementation_Status.md`, mark completed plan checkboxes and update spec status. Commit with `docs: record native server voice playback`.

- [x] **Step 5: Reverify final documentation HEAD and merge result**

Require a clean isolated worktree; rerun the default/fuzz builds, full CTest and seven contracts on the exact documentation HEAD. Fast-forward `master` to that SHA, repeat the same fresh build/full CTest/contracts in the main worktree, then remove only this slice's worktree/branch. Do not force-push or make a merge commit. Resolve any product failure before claiming completion; infrastructure-only cancellations remain separately reported.

- [x] **Step 6: Push and inspect actual remote jobs**

```bash
git fetch origin
git merge-base --is-ancestor origin/master HEAD
git push origin master
git ls-remote origin refs/heads/master
git rev-parse HEAD
git status --short --branch
```

Require local/remote SHA equality and zero ahead/behind. Query the final commit's CI, Windows D3D12, Proton and Snowflake jobs. Record unavailable token/runner cancellation separately from executed results; do not call a green Snowflake setup job network-test evidence when its build/tests were skipped. Keep `#326`, client voice uplink, real listening/hardware and the long-term exact CryENGINE goal open. Do not create a self-referential status commit merely to embed its own SHA.
