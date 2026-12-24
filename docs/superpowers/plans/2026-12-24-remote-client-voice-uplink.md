# Remote Client Voice Uplink Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make a production remote client capture/process PCM with the existing `CoreAppVoice`, send BRV2 over `0x4006`, and have another production client hear it through the existing server relay and PCM playback path.

**Architecture:** Borrow caller-owned `CoreAppVoice` and fake reference objects in `CoreAppRemoteConfig`, starting only after AUTH welcome. Share the production voice defaults, pump/pop/encode/send on the remote owner thread, optionally use the existing voice worker, and stop/join before draining and destroying in ownership order. The production CLI creates these objects only for `--voice=fake|device` plus `--voice-relay`.

**Tech Stack:** C11, `CoreAppVoice`, `CoreAppRemoteClient`, BRV2/IMA ADPCM, AudioSystem, pinned Snowflake TLS/AUTH-v2, CMake/CTest, Clang ASan+UBSan.

Spec: `docs/superpowers/specs/2026-12-24-remote-client-voice-uplink-design.md`.

## Global Constraints

- Do not change Snowflake source/pin, message IDs, wire formats, codec, relay source ids, rate limiting, mute, receive, mixing or playback semantics.
- Reuse `CoreAppVoice`; do not implement a second voice pump or a test-only packet generator.
- `voice_capture == NULL` means no upload and no worker. `voice_reference == NULL` means no fake injection. `voice_capture_threaded` selects the existing worker, including fake-backend worker tests.
- Start capture only after welcome. Stop/join before draining, socket/client teardown, capture destruction, fake-reference destruction and output-system destruction, in that order.
- `voice_capture_frames` is `CoreAppVoiceStats.produced`, including queued frames; `voice_frames_sent` counts only successful sends. A live transport and complete drain require equality; a peer already closed permits at most `CORE_APP_VOICE_QUEUE_CAPACITY + 1` unsent real-time frames: the queue plus the currently popped but unsent frame. Gaps and send failures must remain zero in both paths.
- Do not report failed sends as successful. If the peer already closed, stop capture and leave unsent real-time frames unsent without turning normal close into a new error.
- `--voice=off` preserves old behavior. Remote `--voice=fake|device` requires `--voice-relay`; unknown/Null real devices fail explicitly and are not replaced by fake evidence.
- Fake tone, fake backend and null output are not real microphone, speaker, sound-card or listening evidence.
- Use TDD: obtain behavioral RED before implementation and do not weaken old assertions to obtain GREEN.
- Do not address unrelated `#326` in this slice.

---

## File Structure

- `engine/apps/core_app/core_app_voice.{h,c}`: shared `core_app_voice_default_config` implementation.
- `engine/apps/core_app/core_app.c`: consume the shared defaults without changing its voice lane behavior.
- `engine/apps/core_app/core_app_remote.{h,c}`: borrowed capture/reference config, worker lifecycle, fake tick, BRV2 send/drain and stats.
- `engine/apps/core_app/main.c`: production CLI validation and ownership of capture/reference/output.
- `engine/tests/test_core_app_remote_peer.c`: receive real uploaded frames and independently decode them.
- `engine/tests/test_core_app_remote_driver.c`: threaded fake capture/reference production-client driver.
- `engine/tests/test_core_app_remote_voice_upload.cmake`: real-peer worker/upload contract.
- `engine/tests/test_core_app_remote_voice_uplink.cmake`: three-production-process sender/server/receiver contract.
- `engine/tests/test_core_app_remote_launch.cmake`: optional voice CLI forwarding.
- `engine/tests/test_core_app_remote_voice_options.cmake`: remote voice mode rejection paths.
- `engine/tests/test_core_app_remote_voice.cmake`: old peers retain zero upload stats.
- `engine/CMakeLists.txt`: remote-test voice source and two new test registrations.
- `.github/workflows/ci.yml` and `engine/tests/test_ci_execution_semantics.cmake`: Snowflake selection 69 → 71 and matching execution assertions.
- Documentation/status files listed in Task 3.

### Task 1: Shared voice defaults and threaded remote upload

**Files:**
- Modify: `engine/apps/core_app/core_app_voice.h`
- Modify: `engine/apps/core_app/core_app_voice.c`
- Modify: `engine/apps/core_app/core_app.c`
- Modify: `engine/apps/core_app/core_app_remote.h`
- Modify: `engine/apps/core_app/core_app_remote.c`
- Modify: `engine/tests/test_core_app_remote_peer.c`
- Modify: `engine/tests/test_core_app_remote_driver.c`
- Create: `engine/tests/test_core_app_remote_voice_upload.cmake`
- Modify: `engine/tests/test_core_app_remote_voice.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`

**Interfaces:**
- Produces: `core_app_voice_default_config(playback,capture)`, borrowed `voice_capture`, `voice_reference`, `voice_capture_threaded`, four upload stats, and threaded `0x4006` upload.
- Deliberately deferred: production CLI object creation, so Task 2 gets a real zero-upload RED.

- [x] **Step 1: Configure isolation, share defaults and append zero-compatible scaffolding**

Create an isolated worktree after the committed design/plan. Configure:

```bash
cmake -S engine -B build-voice-uplink -DCMAKE_BUILD_TYPE=Debug \
  -DENGINE_RHI_BACKEND=opengl -DENGINE_BUILD_TESTS=ON \
  -DENGINE_BUILD_FUZZ_SMOKE=ON -DBREAK_ENABLE_SNOWFLAKE=ON \
  -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
```

Append to `CoreAppRemoteStats` and `network_client_stats`:

```c
u64 voice_capture_frames;
u64 voice_frames_sent;
u64 voice_sequence_gaps;
u64 voice_send_failures;
```

Keep all four zero for old configs. Move the existing static `app_voice_config` body unchanged to `core_app_voice_default_config(playback,capture)` in `core_app_voice.c`, declare it in `core_app_voice.h`, and make `core_app.c` call it. This is compatibility scaffolding, not the new behavior; `test_core_app_voice` must stay green before upload tests are added.

Also add these zero-default fields to `CoreAppRemoteConfig`, with `struct CoreAppVoice;` forward-declared in `core_app_remote.h`:

```c
struct CoreAppVoice *voice_capture;
AudioSystem *voice_reference;
bool voice_capture_threaded;
```

Add zero assertions to the existing stats-only `voice_mix` contract. Run the existing voice_mix, native receiver/playback, self-test, `test_core_app_voice` and voice receiver/mixer tests as the baseline.

- [x] **Step 2: Add the real-peer threaded upload test**

Add a `voice_upload` peer mode. It must use the existing snapshot/full/ACK prelude, then read 20 envelopes with `BREAK_NET_MESSAGE_ID_CORE_VOICE`/v1. Push each payload into a real `BreakVoiceReceiver` configured for 48 kHz mono/480 samples/40 ms jitter. Require exactly 20 accepted frames, no invalid frames and non-silent decoded output after a bounded flush. Set `peer.bounded_reads=true` for this mode so the old client fails in about three seconds rather than hanging.

Add a driver `voice_upload` mode that:

- creates a FAKE `AudioSystem` reference;
- obtains `CoreAppVoiceConfig` from the new shared default with FAKE capture;
- creates `CoreAppVoice` and assigns `config.voice_capture`, `config.voice_reference`, and `config.voice_capture_threaded=true`;
- runs the real `CoreAppRemoteClient` against that peer;
- requires `protocol_errors=0`, `voice_capture_frames >= 20`, `voice_frames_sent >= 20`, `0 <= voice_capture_frames - voice_frames_sent <= CORE_APP_VOICE_QUEUE_CAPACITY + 1`, `voice_sequence_gaps=0`, `voice_send_failures=0` and `voice_relays=0`; the bounded unsent tail is allowed only because the peer closes after its 20-frame contract;
- destroys client, capture and reference in that order on every path.

Add `apps/core_app/core_app_voice.c` to `core_app_remote_test` sources so the driver uses the real pump/worker, not a stub. Append `runtime_core engine` to the final `test_core_app_remote_driver` link libraries, matching the existing runtime-bus/profiler archive-link requirements; do not rely on a duplicate `engine` in the static library's transitive interface. Register `test_core_app_network_remote_voice_upload` with labels `network;snowflake;core_app;voice` and timeout 180. Add it to the Snowflake selection and set registration/execution counts to 70.

- [x] **Step 3: Observe real upload RED**

```bash
cmake --build build-voice-uplink --target \
  test_core_app_remote_driver test_core_app_remote_peer core_app -j16
ctest --test-dir build-voice-uplink --output-on-failure --no-tests=error \
  -R '^test_core_app_network_remote_voice_upload$'
```

Expected: peer times out waiting for `0x4006`, client has zero capture/sent stats because current remote code never starts or pumps capture. This is the qualifying RED; do not return fake success from the driver.

- [x] **Step 4: Implement remote upload lifecycle**

Confirm the Step 1 shared `core_app_voice_default_config` preserves every aligner/drift/processor value and that both production callers use it; do not introduce a second parameter set.

Add `core_app_voice.h` to `core_app_remote.c`, a monotone fake tone counter and next-expected sequence to the client. After welcome, start the Step 1 borrowed capture with `core_app_voice_start_threaded` or `core_app_voice_start` according to the flag; start errors go through existing failed cleanup.

Implement `remote_outbound_pop`:

```c
while (core_app_voice_pop(client->config.voice_capture, &frame, &ready) == BREAK_RUNTIME_OK && ready) {
    if (frame.sequence != client->voice_next_sequence) client->stats.voice_sequence_gaps++;
    client->voice_next_sequence = frame.sequence + 1u;
    if (break_voice_encode_adpcm(&frame, payload, sizeof(payload), &size) != BREAK_RUNTIME_OK) {
        client->stats.voice_send_failures++;
        return BREAK_RUNTIME_FAILED;
    }
    BreakRuntimeError result = remote_send_envelope(client, BREAK_NET_MESSAGE_ID_CORE_VOICE,
                                                    1u, payload, size);
    if (result != BREAK_RUNTIME_OK) {
        client->stats.voice_send_failures++;
        return result;
    }
    client->stats.voice_frames_sent++;
}
```

The actual implementation must preserve the pop error instead of treating it as an empty queue. Refresh `voice_capture_frames` from `CoreAppVoiceStats.produced`, not from pops.

Implement fake 480-frame 440 Hz injection and 480-frame reference render on every step with non-NULL reference. Manual mode then calls `core_app_voice_pump(...,4)`; threaded mode does not pump directly but checks `core_app_voice_worker_error`. Pop/send after inbound voice tick only while the step is otherwise healthy.

At run end, stop capture and join worker before draining. Drain only when the run result is `BREAK_RUNTIME_OK`; FAILED or CLOSED must stop without retrying failed frames or sending later queued frames. Preserve a genuine stop/worker error. Normalize ordinary CLOSED only after this stop handling, then perform the existing inbound flush and final stats. `core_app_remote_destroy` must stop a non-NULL borrowed capture on failed/unentered-run paths, but never destroy it.

- [x] **Step 5: Run GREEN and existing voice regressions**

```bash
cmake --build build-voice-uplink --target \
  test_core_app_remote_driver test_core_app_remote_peer core_app \
  test_core_app_voice test_break_voice_mixer test_break_online_voice -j16
ctest --test-dir build-voice-uplink --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_remote_voice_upload|test_core_app_network_remote_voice_mix|test_core_app_network_remote_voice_server|test_core_app_network_remote_voice_server_playback|test_core_app_network_remote_voice_server_null|test_core_app_network_remote_voice_playback|test_core_app_network_remote_voice_playback_null|test_core_app_remote_voice_options|test_core_app_remote_voice_playback_unit|test_core_app_voice|test_break_voice_mixer|test_break_online_voice)$'
```

Expected: 12/12 PASS, including both legacy relay playback regressions. Real peer independently decodes 20 frames and fake worker joins cleanly. Old no-upload configs retain zero new fields.

- [x] **Step 6: Run mutations and commit**

Independently verify and restore: do not start capture after welcome; skip fake injection/render; do not call `remote_send_envelope`; count failed sends as success; do not stop/join before draining. Require the real-peer test or a lifecycle/ASan check to fail for each, restore, and rerun Task 1 Step 5. Then commit:

```bash
git add engine/apps/core_app/core_app_voice.h engine/apps/core_app/core_app_voice.c \
  engine/apps/core_app/core_app.c engine/apps/core_app/core_app_remote.h \
  engine/apps/core_app/core_app_remote.c engine/tests/test_core_app_remote_peer.c \
  engine/tests/test_core_app_remote_driver.c \
  engine/tests/test_core_app_remote_voice_upload.cmake \
  engine/tests/test_core_app_remote_voice.cmake engine/CMakeLists.txt \
  .github/workflows/ci.yml engine/tests/test_ci_execution_semantics.cmake
git commit -m "core_app: upload remote client voice"
```

### Task 2: Production CLI ownership and three-process voice circuit

**Files:**
- Modify: `engine/apps/core_app/main.c`
- Modify: `engine/tests/test_core_app_remote_launch.cmake`
- Create: `engine/tests/test_core_app_remote_voice_uplink.cmake`
- Modify: `engine/tests/test_core_app_remote_voice_options.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`

**Interfaces:**
- Consumes: Task 1 config/start/pump/send/stop implementation.
- Produces: `--connect --voice-relay --voice=fake|device` with production ownership and validation; default off remains unchanged.

- [x] **Step 1: Add the production three-process test and option rejection**

Extend `test_core_app_remote_launch.cmake` with optional `CLIENT_VOICE` and `CLIENT_VOICE_CAPTURE_DEVICE` forwarding.

Create `test_core_app_remote_voice_uplink.cmake` using one `execute_process` with three concurrent commands:

1. server: real `core_app --render=record --audio=record --fixed-step --assets ASSET_DIR --scenario SCENARIO --frames 600 --network --bind 127.0.0.1:0 --world-replication --voice-relay --tls-cert/--tls-key --psk-env --port-file --net-poll-ms 1 --trace server.trace`;
2. sender launcher: existing production launcher plus `CLIENT_VOICE_RELAY=ON`, `CLIENT_AUDIO=null`, `CLIENT_VOICE=fake`;
3. receiver launcher: `CLIENT_VOICE_RELAY=ON`, `CLIENT_AUDIO=null` and no `CLIENT_VOICE`.

Use `SCENARIO=${CMAKE_CURRENT_SOURCE_DIR}/tests/data/core_app_network_loopback.scenario` and `ASSET_DIR=${CMAKE_CURRENT_SOURCE_DIR}/assets/core_app`. Require all three exit codes zero and port-file cleanup. Assert:

```text
sender: errors=0, capture>=20, sent>=20, capture-sent<=17, gaps=0, send_failures=0, relays=0
server: received>=20, relayed>=20, invalid=0
receiver: errors=0, relays>=20, mixed/playback/peak nonzero,
          samples=480*playback_frames, write_failures=0
```

Register `test_core_app_network_remote_voice_uplink` and include both new tests in Snowflake selection/execution counts 70 → 71.

Extend `test_core_app_remote_voice_options.cmake` with remote `--voice=fake --audio=null` but no `--voice-relay`; require exit 2 and an explicit `--voice=fake|device requires --voice-relay` diagnostic before connecting. Preserve record, unknown output and Null-output assertions.

- [x] **Step 2: Observe production CLI RED**

```bash
cmake --build build-voice-uplink --target core_app -j16
ctest --test-dir build-voice-uplink --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_remote_voice_uplink|test_core_app_remote_voice_options)$'
```

Expected: the three processes run, but sender capture/sent, server received/relayed and receiver relays remain zero because the runner never creates `CoreAppVoice`. The no-relay fake invocation lacks the new explicit rejection. These are two independent RED contracts.

- [x] **Step 3: Implement CLI validation and object ownership**

Inside remote validation, reject non-off `voice_mode` without `voice_relay`. Change `run_remote_client` to accept the existing `const CoreAppConfig *app_config`, using its `audio_mode`, `audio_device_name`, voice mode and voice processing options instead of disconnected parameters.

After creating the optional playback system:

- FAKE: create an independent FAKE reference, use `core_app_voice_default_config(reference,AUDIO_BACKEND_FAKE)`, set `config.voice_reference=reference`, `voice_capture_threaded=false`;
- DEVICE: use the real playback as reference, `AUDIO_BACKEND_DEFAULT` or `AUDIO_BACKEND_NULL` for explicit null capture, apply named capture and 100 ms × 50 recovery, set `voice_capture_threaded=true`;
- both: apply sinc, crossfade and bypass, create `CoreAppVoice`, assign borrowed `config.voice_capture`;
- reject create failures and a real capture backend named `Null`; do not silently disable upload.

Use one cleanup path that stops/destroys client before `core_app_voice_destroy(capture)`, fake reference and output AudioSystem. Early playback failures occur before capture allocation; every later error uses full cleanup. Leave all fields NULL/false when voice mode is off.

- [x] **Step 4: Run production GREEN and compatibility regressions**

```bash
cmake --build build-voice-uplink --target \
  core_app test_core_app_remote_driver test_core_app_remote_peer \
  test_core_app_voice -j16
ctest --test-dir build-voice-uplink --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_remote_voice_upload|test_core_app_network_remote_voice_uplink|test_core_app_remote_voice_options|test_core_app_network_remote_voice_mix|test_core_app_network_remote_voice_server|test_core_app_network_remote_voice_server_playback|test_core_app_network_remote_voice_server_null|test_core_app_network_remote_voice_playback|test_core_app_network_remote_voice_playback_null|test_core_app_remote_voice_options|test_core_app_remote_voice_playback_unit|test_core_app_voice)$'
```

Expected: 13/13 PASS, including both legacy relay playback regressions. Sender generates at least 20 real BRV2 frames, server relays them only to the other client, receiver plays non-silent PCM, and source client gets no echo.

- [x] **Step 5: Verify ownership mutations and commit**

Independently verify and restore: runner does not create capture; capture destroyed before remote client; fake reference destroyed before client; output AudioSystem destroyed before client. The first must reproduce the production RED, and the lifetime mutations must fail under ASan in Task 3. Restore and rerun normal focused tests, then commit:

```bash
git add engine/apps/core_app/main.c engine/tests/test_core_app_remote_launch.cmake \
  engine/tests/test_core_app_remote_voice_uplink.cmake \
  engine/tests/test_core_app_remote_voice_options.cmake engine/CMakeLists.txt \
  .github/workflows/ci.yml engine/tests/test_ci_execution_semantics.cmake
git commit -m "core_app: enable remote voice upload"
```

### Task 3: Documentation, sanitizer and delivery

**Files:**
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/audio_extended.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/cross_engine/missing_capabilities.md`
- Modify: `docs/cross_engine/cryengine_parity_status.md`
- Modify: `docs/Implementation_Status.md`
- Modify: `docs/superpowers/specs/2026-12-24-remote-client-voice-uplink-design.md`
- Modify: `docs/superpowers/plans/2026-12-24-remote-client-voice-uplink.md`
- Modify: `engine/tests/test_status_ledger.py`

- [x] **Step 1: Update behavior and ledger**

Document borrowed ownership, welcome-gated start, fake/reference split, shared defaults, BRV2 send/drain, fake worker and actual three-process evidence. Keep real devices/listening and Opus/spatialization open.

Add delivered row with actual Task 2 commit, capability `生产客户端采集处理并上行语音`, anchor file `engine/apps/core_app/main.c`, anchor literal `config->voice_capture = capture`, test `test_core_app_network_remote_voice_uplink`. Remove open row `生产客户端麦克风采集与语音上行`. Update `DELIVERED` and `OPEN` in `test_status_ledger.py` to exactly match. Expected: **63 delivered, 15 open, 32 kept, 0 findings**.

```bash
python3 engine/tests/test_status_ledger.py .
python3 engine/tests/verify_status_ledger.py .
```

- [x] **Step 2: Run focused ASan+UBSan and ownership mutations**

```bash
cmake -S engine -B build-voice-uplink-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_C_COMPILER=clang -DENGINE_RHI_BACKEND=opengl \
  -DENGINE_BUILD_TESTS=ON -DENGINE_BUILD_FUZZ_SMOKE=ON \
  -DENGINE_USE_ASAN=ON -DENGINE_USE_UBSAN=ON \
  -DBREAK_ENABLE_SNOWFLAKE=ON -DCORE_APP_ENABLE_NETWORK=ON \
  -DSNOWFLAKE_SOURCE_DIR=/home/timeshift/opensource/snowflake
cmake --build build-voice-uplink-asan --target \
  core_app test_core_app_remote_driver test_core_app_remote_peer \
  test_core_app_voice test_break_voice_mixer test_break_online_voice -j16
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
ctest --test-dir build-voice-uplink-asan --output-on-failure --no-tests=error \
  -R '^(test_core_app_network_remote_voice_upload|test_core_app_network_remote_voice_uplink|test_core_app_remote_voice_options|test_core_app_network_remote_voice_mix|test_core_app_network_remote_voice_server|test_core_app_network_remote_voice_server_playback|test_core_app_network_remote_voice_server_null|test_core_app_network_remote_voice_playback|test_core_app_network_remote_voice_playback_null|test_core_app_remote_voice_options|test_core_app_remote_voice_playback_unit|test_core_app_voice|test_break_voice_mixer|test_break_online_voice)$'
```

Expected: 13/13 PASS, no sanitizer/leak diagnostics. Record each premature capture/reference/output destruction diagnostic, restore and rerun this full set. Do not call fake threaded evidence a real microphone test.

- [x] **Step 3: Build all targets/fuzz and run full CTest**

```bash
cmake --build build-voice-uplink -j16
cmake --build build-voice-uplink -j16 --target \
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
ctest --test-dir build-voice-uplink --output-on-failure --no-tests=error -j3
```

Expected: **724** registrations after two new tests, only four established conditional skips. Record actual results and fuzz label 37; do not hide failures behind focused reruns.

- [x] **Step 4: Run seven contracts and commit documentation**

```bash
ctest --test-dir build-voice-uplink --output-on-failure --no-tests=error \
  -R '^(test_status_ledger|test_repo_naming_contract|test_source_encoding|test_ci_execution_semantics|test_core_app_naming_contract|test_core_app_contract_compat|test_core_app_ctest_config_contract)$'
python3 engine/tests/verify_status_ledger.py .
git diff --check origin/master...HEAD
```

Expected: 7/7 PASS and 63 Git rows with zero findings. Record exact RED/GREEN, mutations, sanitizer and full-suite results in `Implementation_Status.md`, update spec status and plan checkboxes, and commit with `docs: record remote voice uplink`.

- [x] **Step 5: Reverify final documentation HEAD and merge result**

Require a clean isolated worktree and rerun default/fuzz builds, full CTest and seven contracts on the exact documentation HEAD. Fast-forward `master` to that SHA and repeat on merged result. Request independent review before merge; fix Critical/Important findings and verify their resolution. Then remove only this slice's worktree and branch after all pushes. Do not force-push or create a merge commit.

- [x] **Step 6: Push and inspect actual remote jobs**

```bash
git fetch origin
git merge-base --is-ancestor origin/master HEAD
git push origin master
git ls-remote origin refs/heads/master
git rev-parse HEAD
git status --short --branch
```

Require matching local/remote SHAs and zero ahead/behind. Query final CI, Windows D3D12, Proton and Snowflake results. Record actual job counts, runner cancellations and missing tokens separately. Do not call Snowflake setup success network-test evidence when configure/build/tests were skipped. Keep `#326`, real devices/listening and long-term CryENGINE parity open. Do not create a self-referential status commit just to embed its own SHA.
