# Peer voice mixing in the production client

## Problem

The server relays peer voice to every other connection as `0x4007` (`core_app_integration.md`
"服务端语音转发", 2026-11-19), and `break_online` has the peer mixer `BreakVoiceMixer`
(`engine/src/network/break_voice_mixer.h`). The production client `core_app --connect`
(`engine/apps/core_app/core_app_remote.c`) ignores `0x4007`: `remote_dispatch` has no branch for it,
so relayed voice is dropped. The ledger lists this as the open row "对端语音混音器接入生产客户端"
(`docs/cross_engine/missing_capabilities.md:208`, `:538`).

In CryENGINE the client side of voice (`CVoiceContext` / `CVoicePacketListener`) keeps one decoder
stream per remote speaker and mixes them for playback. This slice gives the production client the
same receive-and-mix path.

## Approach

Handle `0x4007` in the client and feed a `BreakVoiceMixer` keyed by the relay's source session.

1. `remote_dispatch` gains a branch for `CORE_APP_VOICE_RELAY_MESSAGE_ID`. The envelope must carry
   protocol version 1 and decode with `core_app_voice_relay_decode`; otherwise the client counts
   `voice_relay_invalid` and continues. (The envelope codec already rejects any other version for
   `0x4007`, so the version check is defensive.) Voice is best effort: a bad relay does not end the session,
   which differs from the combat and World handlers on purpose.
2. On the first valid relay the client creates the mixer: 48 kHz mono, 480 samples, jitter delay
   40 ms, jitter capacity 64, queue 4 (the server's receiver settings), 16 sources, idle timeout
   1000 ms. The frame goes to `break_voice_mixer_push(mixer, source, frame, size, now_ms)` with
   `now_ms = SnowNowMonotonicMs()`. A refused source (`OVERLOAD`) is counted by the mixer.
3. The mixer takes one due frame from every source per pop, so the client pops once per 10 ms frame
   period on its own frame clock; a step that falls behind catches up by at most 16 periods (the
   server's per-tick cap). A played
   frame raises `voice_mixed_frames` and updates `voice_peak` (largest absolute sample); an
   all-concealed frame raises `voice_mixed_concealed`.
4. Before the final stats line, `core_app_remote_run` flushes up to 128 pops with
   `now_ms = UINT64_MAX`, as the server does when a connection closes, so frames still in the jitter
   buffers are mixed.
5. The `network_client_stats` trace line gains, at its end:
   `voice_relays voice_relay_invalid voice_sources voice_sources_refused voice_accepted voice_invalid
   voice_mixed_frames voice_mixed_concealed voice_clipped voice_peak`. Appending keeps every existing
   pattern on that line matching.

The mixed PCM is not sent to an audio device: the `--connect` path does not open the audio system.
Playback through a device stays open and replaces the old ledger row with a narrower one.

## Alternatives considered

- **A client flag (`--voice`) to opt in.** The server only relays when it runs `--voice-relay`, so a
  client flag adds a second switch without protecting anything. Rejected.
- **Count a malformed relay as `protocol_errors` and fail the client**, like combat. A broken voice
  frame would then end the World session. Rejected; the count is kept separately.
- **Open the audio device in the client and play the mix.** This needs the audio owner thread in
  the remote path and a device in CI. Deferred.

## Testing (TDD)

A new peer mode `voice_mix` in `engine/tests/test_core_app_remote_peer.c`: after the snapshot it
sends 20 ADPCM frames from source 7 and 20 from source 9, each a 1 kHz tone of amplitude 3000 (every
frame identical, so any pairing is in phase), one relay with a bad magic, one relay with a valid
header and a malformed frame, then a clock-probe barrier.
`engine/tests/test_core_app_remote_voice.cmake` runs it against `core_app --connect` and requires on
the stats line `errors=0`, `voice_relays=42`, `voice_relay_invalid=1`, `voice_sources=2`,
`voice_sources_refused=0`, `voice_accepted=40`, `voice_invalid=1`, `voice_mixed_frames>=20`,
`voice_peak>=5000` (one source alone stays near 3000, so 5000 proves summation) and `voice_clipped=0`.
Registered as `test_core_app_network_remote_voice_mix` under the same condition as the other
`test_core_app_network_remote_*` tests. RED first: the client ignores `0x4007`, so the counters are
absent and the test fails.

Mutations that must turn the test red: not pushing to the mixer, keying every relay by one source,
skipping the final flush, skipping the relay decode check.

## Documentation

- `docs/design/core_app_integration.md`: a dated section for this slice.
- `docs/cross_engine/cryengine_parity_status.md`: a Delivered row for this commit; the Open row
  becomes "对端语音经音频设备播放" with the same citations; the contract tuples change with it.
- `docs/Implementation_Status.md`: the slice entry with the actual results.

## Assumptions

- Auto mode: no user questions were asked; the choices above are mine.
- The server's receiver settings are the right defaults for the client mixer.
- Idle timeout 1000 ms is well above the 40 ms jitter delay, as the mixer header requires.
