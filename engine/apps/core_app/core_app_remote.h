#pragma once

#include <audio/audio.h>
#include <core/types.h>
#include <ecs/ecs.h>
#include <ecs/net_entity_map.h>
#include <runtime/runtime_types.h>

#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CoreAppRemoteClient CoreAppRemoteClient;
struct CoreAppVoice;

typedef struct CoreAppRemoteConfig {
    const char *host;
    u16 port;
    const char *ca_file;
    const char *cert_file;
    const char *key_file;
    u8 key_id[8];
    u8 psk[32];
    u32 io_timeout_ms;
    const char *scenario_path;
    const char *input_bindings_path;
    /* The server runs --prediction --level-users: the World carries the
     * prediction slot components, and with a scenario the client sends one
     * movement input (BRPI) per new snapshot tick for its level user. */
    bool level_users;
    /* --world-client-view: also register components 19 and 20 and send this
     * client's view yaw and pitch for its own prediction slot (needs
     * level_users). */
    bool world_client_view;
    /* cl.invert_mouse: negate the rotate_pitch delta the client integrates
     * (the reference cl_invertMouse). */
    bool invert_mouse;
    /* Borrowed optional playback system; NULL keeps statistics-only mixing. */
    AudioSystem *voice_playback;
    bool voice_server_receive;
    struct CoreAppVoice *voice_capture;
    AudioSystem *voice_reference;
    bool voice_capture_threaded;
    /* Receive the server's independent fixed-object/prediction-slot identity map. */
    bool world_identity;
    bool aspect_identity;
    bool automatic_fire;
} CoreAppRemoteConfig;

typedef struct CoreAppRemoteStats {
    u64 session_id;
    u64 level_generation;
    u64 snapshot_id;
    u64 snapshot_tick;
    u64 welcomes;
    u64 core_snapshots;
    u64 applied_packets;
    u64 level_rebaselines;
    u64 acks_sent;
    u64 need_full_sent;
    u64 protocol_errors;
    usize entity_count;
    usize tls_mirror_bytes;
    usize plaintext_bytes;
    u64 projectile_spawned;
    u64 projectile_retired;
    u64 projectile_stale;
    u64 projectile_rejected;
    u64 projectile_overloaded;
    u64 projectile_active;
    u64 projectile_level;
    u64 projectile_initializations;
    u64 projectile_rebaselines;
    u64 combat_shots;
    u64 combat_damage_events;
    u64 combat_death_events;
    u64 combat_revive_events;
    u64 combat_duplicates;
    u64 combat_event_highwater;
    u64 combat_target;
    u64 combat_health_level;
    i32 combat_health;
    u32 combat_dead;
    u32 combat_health_valid;
    u64 aspect_initializations;
    u64 aspect_applied_packets;
    u64 aspect_rejected_packets;
    u64 aspect_drained_packets;
    u64 aspect_duplicate_fragments;
    u64 aspect_pending_bytes;
    u64 aspect_pending_completions;
    u64 aspect_target;
    u64 aspect_record_epoch;
    u64 aspect_observed_sequence;
    i32 aspect_health;
    u32 aspect_flags;
    u32 aspect_health_valid;
    u64 combat_health_sequence;
    u64 combat_aspect_converged;
    u64 combat_aspect_convergences;
    u64 fire_edges;
    u64 fire_requests_sent;
    u64 fire_shot_acks;
    u64 fire_view_waits;
    u64 fire_timeouts;
    u64 fire_pending;
    u32 fire_quit_requested;
    u64 move_last_tick;
    u64 move_batches_sent;
    u64 move_snapshots;
    u64 move_acked_tick;
    u64 move_window_full;
    /* the character state of the latest accepted BRPS, authoritative for
     * input tick move_acked_tick; valid once one has been decoded */
    u32 move_character_valid;
    f32 move_character_x;
    f32 move_character_y;
    f32 move_character_z;
    /* collision contexts (BRCC) kept for the level, the newest revision, and
     * BRPS states whose collision fingerprint matched / did not match the
     * context for input tick + 1 (pending: that context had not arrived) */
    u64 move_contexts;
    u64 move_context_revision;
    u64 move_context_matched;
    u64 move_context_mismatched;
    u64 move_context_pending;
    /* local character prediction: created from the first matched BRPS,
     * inputs predicted locally, matched BRPS reconciled (corrections are
     * mispredicted snapshots, replayed the inputs re-run on top of them);
     * converged counts reconciles that left no pending input and a
     * prediction byte-identical to the server state */
    u32 predict_valid;
    u64 predict_inputs;
    u64 predict_reconciles;
    u64 predict_corrections;
    u64 predict_replayed;
    u64 predict_converged;
    u64 predict_failures;
    /* Predictor ticks are server simulation steps. Repeated same-input
     * snapshots insert server-reported idle steps instead of being deferred.
     * predict_deferred remains only for existing ABI/trace compatibility. */
    u64 predict_deferred;
    /* --world-client-view: view full packets sent for the own slot, and
     * the last yaw sent (1/65536 turns) */
    u64 view_sent;
    u32 view_yaw;
    /* The last sent view pitch, i32 in 1/65536 turns, positive up. */
    i32 view_pitch;
    /* reconciles where the server's simulation steps since the last one
     * equal the inputs they acknowledged (no idle frame in between), and
     * how many of those still mispredicted; the latter must stay 0 */
    u64 predict_aligned;
    u64 predict_aligned_mispredicted;
    f32 predict_x;
    /* Server-reported idle repetitions inserted and reconciled successfully. */
    u64 predict_idle_steps;
    /* Authoritative resets for unprovable timing/history; initial creation is excluded. */
    u64 predict_timing_resyncs;
    /* 0x4007 relays received, those whose envelope or relay header was
     * rejected (a malformed frame inside a valid relay is counted by the
     * mixer as voice_invalid), and the mixer output: frames with at least one
     * real source, frames every source concealed, and the largest absolute
     * mixed sample. */
    u64 voice_relays;
    u64 voice_relay_invalid;
    u64 voice_mixed_frames;
    u64 voice_mixed_concealed;
    u64 voice_peak;
    /* Fully written output frames/samples and failed PCM writes; zero when
     * playback is not configured or a frame is only partially written. */
    u64 voice_playback_frames;
    u64 voice_playback_samples;
    u64 voice_playback_write_failures;
    u64 voice_server_accepted;
    u64 voice_server_invalid;
    u64 voice_server_frames;
    u64 voice_server_concealed;
    u64 voice_server_peak;
    u64 voice_capture_frames;
    u64 voice_frames_sent;
    u64 voice_sequence_gaps;
    u64 voice_send_failures;
    u64 aspect_source_identity;
    u64 aspect_target_identity;
    u64 fire_repeats;
    u64 fire_backpressure;
} CoreAppRemoteStats;

typedef struct CoreAppRemoteCombatState {
    u64 target;
    u64 level;
    u64 transaction;
    i32 health;
    u32 dead;
    u32 valid;
} CoreAppRemoteCombatState;

typedef struct CoreAppRemoteAspectState {
    u64 target;
    u64 record_epoch;
    u64 observed_sequence;
    i32 health;
    u32 flags;
    u32 valid;
    u64 source_identity;
    u64 target_identity;
} CoreAppRemoteAspectState;

bool core_app_remote_parse_endpoint(const char *text, char *host,
                                    usize host_capacity, u16 *out_port);
BreakRuntimeError core_app_remote_open(const CoreAppRemoteConfig *config,
                                       CoreAppRemoteClient **out);
CoreAppRemoteClient *core_app_remote_create(const CoreAppRemoteConfig *config);
BreakRuntimeError core_app_remote_connect(CoreAppRemoteClient *client);
BreakRuntimeError core_app_remote_step(CoreAppRemoteClient *client);
BreakRuntimeError core_app_remote_run(CoreAppRemoteClient *client,
                                      u64 target_packets, FILE *trace);
const World *core_app_remote_world(const CoreAppRemoteClient *client);
const World *core_app_remote_prediction_world(const CoreAppRemoteClient *client);
bool core_app_remote_combat_state(const CoreAppRemoteClient *client,
                                  BreakNetEntityId target,
                                  CoreAppRemoteCombatState *out);
bool core_app_remote_aspect_state(const CoreAppRemoteClient *client,
                                  BreakNetEntityId target,
                                  CoreAppRemoteAspectState *out);
void core_app_remote_stats(const CoreAppRemoteClient *client, CoreAppRemoteStats *out);
void core_app_remote_destroy(CoreAppRemoteClient *client);

#ifdef CORE_APP_REMOTE_TESTING
#include <snow/socket.h>
#include <snow/socket_async.h>
typedef bool (*CoreAppRemoteMessageSendForTest)(u16 message_id, const void *payload,
                                                 usize payload_size, void *user);
void core_app_remote_set_message_send_for_test(CoreAppRemoteMessageSendForTest callback,
                                               void *user);
void core_app_remote_set_voice_capture_for_test(CoreAppRemoteClient *client,
                                                struct CoreAppVoice *capture,
                                                AudioSystem *reference, bool threaded);
typedef SnowStatus (*CoreAppRemoteSocketSendForTest)(SnowSocket *socket, const void *data,
                                                      usize size, int flags, usize *sent,
                                                      void *user);
void core_app_remote_set_socket_send_for_test(CoreAppRemoteSocketSendForTest callback,
                                              void *user);
typedef SnowStatus (*CoreAppRemotePollerModForTest)(SnowPoller *poller, SnowSocketFd fd,
                                                     u32 events, u64 user_data, void *user);
void core_app_remote_set_poller_mod_for_test(CoreAppRemotePollerModForTest callback,
                                             void *user);
/* One-shot local OOM/FAILED result at Aspect open; this is not allocator injection. */
void core_app_remote_aspect_open_local_result_for_test(BreakRuntimeError result);
bool core_app_remote_prediction_context_self_test(void);
bool core_app_remote_prediction_view_self_test(void);
bool core_app_remote_client_view_self_test(void);
bool core_app_remote_voice_playback_self_test(void);
bool core_app_remote_voice_close_boundary_self_test(void);
#endif

#ifdef __cplusplus
}
#endif
