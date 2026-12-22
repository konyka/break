# Peer Voice Mixing in the Production Client Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** `core_app --connect` receives `0x4007` voice relays and mixes peer voice with `BreakVoiceMixer`.

**Architecture:** `remote_dispatch` in `engine/apps/core_app/core_app_remote.c` gets a `0x4007` branch that decodes the relay and pushes the frame into a lazily created mixer keyed by source session. Each step pops mixed frames; the run flushes the mixer before writing the stats line, which gains ten voice counters at its end.

**Tech Stack:** C11, Snowflake TLS loopback, CMake `-P` test scripts.

Design: `docs/superpowers/specs/2026-12-23-remote-client-voice-mix-design.md`.

## Global Constraints

- Naming contract: `engine/tests/test_repo_naming_contract.cmake` stage 4 must stay green; use the neutral role words of `core_app` (user, peer, source) in code, tests and docs.
- Mixer settings: 48000 Hz, 1 channel, 480 samples, jitter delay 40 ms, jitter capacity 64, queue 4, 16 sources, idle timeout 1000 ms.
- Per-step pop cap 16; final flush cap 128 with `now_ms = UINT64_MAX`.

> After review (`agent-947`) the per-step loop became a 10 ms frame clock (`remote_voice_tick`, at most 16 periods per step) and the flush `remote_voice_flush`; the code blocks in Task 2 show the first version.
- A bad relay is counted in `voice_relay_invalid`, never in `protocol_errors`, and does not fail the client.
- Stats line: the ten new fields are appended after `view_pitch=%d`, in this order: `voice_relays voice_relay_invalid voice_sources voice_sources_refused voice_accepted voice_invalid voice_mixed_frames voice_mixed_concealed voice_clipped voice_peak`.

---

### Task 1: Contract test (RED)

**Files:**
- Modify: `engine/tests/test_core_app_remote_peer.c` (new mode `voice_mix`)
- Create: `engine/tests/test_core_app_remote_voice.cmake`
- Modify: `engine/CMakeLists.txt` (register after `test_core_app_network_remote_combat`)

**Interfaces:**
- Produces: CTest `test_core_app_network_remote_voice_mix`; peer mode `voice_mix`.

- [ ] **Step 1: Peer mode.** Add `#include <network/break_online_voice.h>` and this helper before `peer_run`:

```c
static bool peer_send_voice_relay(RemoteTestPeer *peer, u64 source, u32 sequence,
                                  bool bad_magic, bool bad_frame) {
    BreakVoiceFrame frame;
    u8 voice[BREAK_VOICE_MAX_DATAGRAM_SIZE];
    u32 voice_size = 0u;
    u8 wire[CORE_APP_VOICE_RELAY_MAX_BYTES];
    usize wire_size = 0u;
    memset(&frame, 0, sizeof(frame));
    frame.sequence = sequence;
    frame.sample_rate = 48000u;
    frame.channels = 1u;
    frame.sample_count = BREAK_VOICE_MAX_SAMPLES;
    for (u32 i = 0u; i < frame.sample_count; ++i) {
        frame.samples[i] = (i16)lrint(3000.0 * sin(2.0 * 3.14159265358979323846 * 1000.0 *
                                                   (double)i / 48000.0));
    }
    if (break_voice_encode_adpcm(&frame, voice, sizeof(voice), &voice_size) !=
        BREAK_RUNTIME_OK) {
        return false;
    }
    if (bad_frame) voice[0] ^= 0xffu;
    if (core_app_voice_relay_encode(source, voice, voice_size, wire, sizeof(wire),
                                    &wire_size) != CORE_APP_SNAPSHOT_OK) {
        return false;
    }
    if (bad_magic) wire[0] ^= 0xffu;
    return peer_send(peer, CORE_APP_VOICE_RELAY_MESSAGE_ID, 1u, wire, wire_size);
}
```

In `peer_run` add `bool voice_mix = strcmp(mode, "voice_mix") == 0;`, include it in the condition that sends the snapshot path the way `combat` does, and add a branch before `combat_invalid`:

```c
    } else if (voice_mix) {
        ok = peer_send_snapshot(&peer, 1u, 1u) && peer_send_full(&peer, 1u, 1u);
        BreakNetEnvelope ack;
        if (ok) {
            ok = peer_next(&peer, &ack) &&
                 ack.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
        }
        for (u32 i = 0u; ok && i < 20u; ++i) {
            ok = peer_send_voice_relay(&peer, 7u, i, false, false) &&
                 peer_send_voice_relay(&peer, 9u, i, false, false);
        }
        ok = ok && peer_send_voice_relay(&peer, 7u, 20u, true, false);
        ok = ok && peer_send_voice_relay(&peer, 9u, 20u, false, true);
        ok = ok && peer_clock_barrier(&peer);
```

Add `static bool peer_clock_barrier(RemoteTestPeer *peer)`: send a clock-probe request and require the matching reply (the exchange the `combat` branch does inline, which stays as it is). Add `voice_mix` to the usage string. Link `m` if the target does not already.

- [ ] **Step 2: Test script** `engine/tests/test_core_app_remote_voice.cmake`: same prologue as `test_core_app_remote_combat.cmake` lines 1-34 with names `voice_mix` / `production-voice.trace`, then:

```cmake
string(REGEX MATCH "event=network_client_stats [^\n]*" stats "${trace}")
foreach(field "errors=0 " "voice_relays=42 " "voice_relay_invalid=1 " "voice_sources=2 "
              "voice_sources_refused=0 " "voice_accepted=40 " "voice_invalid=1 " "voice_clipped=0 ")
    string(FIND "${stats}" "${field}" at)
    if(at LESS 0)
        message(FATAL_ERROR "voice_mix: missing ${field}\n${stats}")
    endif()
endforeach()
if(NOT stats MATCHES " voice_mixed_frames=([0-9]+) " OR CMAKE_MATCH_1 LESS 20)
    message(FATAL_ERROR "voice_mix: fewer than 20 mixed frames\n${stats}")
endif()
if(NOT stats MATCHES " voice_peak=([0-9]+)$" OR CMAKE_MATCH_1 LESS 5000)
    message(FATAL_ERROR "voice_mix: peak does not show two summed sources\n${stats}")
endif()
message(STATUS "production core_app client mixed two relayed voice sources")
```

- [ ] **Step 3: Register** next to `test_core_app_network_remote_combat`, with the same variables, `-P .../test_core_app_remote_voice.cmake`, labels `network;snowflake;core_app;voice`, timeout 180.

- [ ] **Step 4: RED.** `cmake --build build-predict --target test_core_app_remote_peer core_app && ctest --test-dir build-predict -R '^test_core_app_network_remote_voice_mix$' --output-on-failure`. Expected: fails with `voice_mix: missing voice_relays=42`.

- [ ] **Step 5: Commit** `test: require the production client to mix relayed voice (RED)`.

### Task 2: Client mixing (GREEN)

**Files:**
- Modify: `engine/apps/core_app/core_app_remote.h` (stats fields)
- Modify: `engine/apps/core_app/core_app_remote.c`

**Interfaces:**
- Consumes: `break_voice_mixer_create/push/pop/stats/destroy`, `core_app_voice_relay_decode`.
- Produces: `CoreAppRemoteStats` fields `voice_relays`, `voice_relay_invalid`, `voice_mixed_frames`, `voice_mixed_concealed`, `voice_peak` (u64).

- [ ] **Step 1:** Add the five fields at the end of `CoreAppRemoteStats`. Add `BreakVoiceMixer *voice_mixer;` to `struct CoreAppRemoteClient`, `#include <network/break_voice_mixer.h>`, and constants `CORE_APP_REMOTE_VOICE_POPS_PER_STEP 16u`, `CORE_APP_REMOTE_VOICE_FLUSH_POPS 128u`.
- [ ] **Step 2:** Implement:

```c
static void remote_voice_play(CoreAppRemoteClient *client, u64 now_ms, u32 max_pops) {
    if (!client->voice_mixer) return;
    for (u32 n = 0u; n < max_pops; ++n) {
        BreakVoicePlayback playback;
        bool ready = false;
        if (break_voice_mixer_pop(client->voice_mixer, now_ms, &playback, &ready) !=
                BREAK_RUNTIME_OK ||
            !ready) {
            return;
        }
        if (playback.concealed) {
            client->stats.voice_mixed_concealed++;
            continue;
        }
        client->stats.voice_mixed_frames++;
        for (u32 i = 0u; i < playback.sample_count; ++i) {
            i32 sample = playback.samples[i];
            u64 magnitude = (u64)(sample < 0 ? -sample : sample);
            if (magnitude > client->stats.voice_peak) client->stats.voice_peak = magnitude;
        }
    }
}

static BreakRuntimeError remote_voice_envelope(CoreAppRemoteClient *client,
                                               const BreakNetEnvelope *envelope) {
    u64 source = 0u;
    const u8 *frame = NULL;
    size_t frame_size = 0u;
    client->stats.voice_relays++;
    if (envelope->protocol_version != 1u ||
        core_app_voice_relay_decode((const u8 *)envelope->payload, envelope->payload_size,
                                    &source, &frame, &frame_size) != CORE_APP_SNAPSHOT_OK) {
        client->stats.voice_relay_invalid++;
        return BREAK_RUNTIME_OK;
    }
    if (!client->voice_mixer) {
        BreakVoiceMixerConfig config;
        memset(&config, 0, sizeof(config));
        config.stream.sample_rate = 48000u;
        config.stream.channels = 1u;
        config.stream.sample_count = BREAK_VOICE_MAX_SAMPLES;
        config.stream.jitter_delay_ms = 40u;
        config.stream.jitter_capacity = 64u;
        config.stream.queue_capacity = 4u;
        config.max_sources = BREAK_VOICE_MIXER_MAX_SOURCES;
        config.idle_timeout_ms = 1000u;
        if (break_voice_mixer_create(&config, &client->voice_mixer) != BREAK_RUNTIME_OK) {
            return BREAK_RUNTIME_FAILED;
        }
    }
    BreakRuntimeError result = break_voice_mixer_push(client->voice_mixer, source, frame,
                                                      (u32)frame_size, SnowNowMonotonicMs());
    if (result == BREAK_RUNTIME_INVALID) {
        client->stats.voice_relay_invalid++;
        result = BREAK_RUNTIME_OK;
    }
    return result == BREAK_RUNTIME_OVERLOAD ? BREAK_RUNTIME_OK : result;
}
```

Dispatch: `if (envelope->message_id == CORE_APP_VOICE_RELAY_MESSAGE_ID) return remote_voice_envelope(client, envelope);`. In `core_app_remote_step`, after the dispatch block: `remote_voice_play(client, SnowNowMonotonicMs(), CORE_APP_REMOTE_VOICE_POPS_PER_STEP);`. In `core_app_remote_run`, before the stats line: `remote_voice_play(client, UINT64_MAX, CORE_APP_REMOTE_VOICE_FLUSH_POPS);` then read `BreakVoiceMixerStats` (zeroed when there is no mixer) and append the ten fields. Destroy the mixer in `core_app_remote_destroy`.

- [ ] **Step 3: GREEN.** Rebuild `core_app`; the test passes. Also run `ctest --test-dir build-predict -R '^test_core_app_network_remote_' -j3` (all pass: appended fields keep existing patterns).
- [ ] **Step 4: Mutations** (each reverted after): push every relay with source 7 (expect `voice_sources=2` missing); skip the final flush and the per-step pop (expect fewer than 20 mixed frames); skip the relay decode check (expect `voice_relay_invalid=1` missing).
- [ ] **Step 5: Commit** `core_app: mix relayed peer voice in the production client`.

### Task 3: Documentation, review, gate, push

- [ ] Dated section in `docs/design/core_app_integration.md`; ledger Delivered row (commit of Task 2, anchor `remote_voice_envelope` in `engine/apps/core_app/core_app_remote.c`, test `test_core_app_network_remote_voice_mix`); Open row renamed to `对端语音经音频设备播放`; update `DELIVERED`/`OPEN` in `engine/tests/test_status_ledger.py` and the counts in its docs; `docs/Implementation_Status.md` entry with actual results.
- [ ] `python3 engine/tests/test_status_ledger.py`, `python3 engine/tests/verify_status_ledger.py`, naming/encoding contracts.
- [ ] Independent `coder` review; fix Critical/Important.
- [ ] Full gate `cmake --build build-predict` + `ctest --test-dir build-predict -j3`; record; push; observe remote runs and record actual results.
