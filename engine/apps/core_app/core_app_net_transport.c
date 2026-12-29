#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__linux__) && !defined(_DEFAULT_SOURCE)
#define _DEFAULT_SOURCE 1
#endif
#if defined(__APPLE__) && !defined(_DARWIN_C_SOURCE)
#define _DARWIN_C_SOURCE 1
#endif
#include "core_app_net_transport.h"
#include "core_app_combat.h"
#include "core_app_prediction_context.h"
#include "core_app_character_prediction.h"
#include "core_app_simulation.h"

#include "core_app_identity_remote.h"
#include "core_app_identity_shared.h"

#include <ecs/authority_merge.h>
#include <ecs/net_entity_map.h>
#include <ecs/world_session.h>
#include <network/break_enroll.h>
#include <network/break_keyring.h>
#include <network/break_net_adapter.h>
#include <network/break_net_events.h>
#include <network/break_net_message_registry.h>
#include <network/break_msg_rate.h>
#include <network/break_online_aspect_replication.h>
#include <network/break_online_aspect_session.h>
#include <network/break_online_voice.h>
#include <network/break_prediction_session.h>
#include <network/break_session.h>
#include <physics/physics_sync.h>
#include <platform/keyring_lock.h>
#include <platform/platform_fs.h>
#include <core/clock_offset.h>
#include <core/trace_core_app.h>
#include <platform/time.h>
#include <runtime/runtime_bus.h>
#include <snow/acceptor.h>
#include <snow/endpoint.h>

#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#if defined(_WIN32)
#include <io.h>
#define NET_OPEN _open
#define NET_CLOSE _close
#define NET_READ _read
#define NET_WRITE _write
#define NET_LSEEK _lseek
#define NET_TRUNCATE _chsize
#else
#include <sys/file.h>
#include <unistd.h>
#define NET_OPEN open
#define NET_CLOSE close
#define NET_READ read
#define NET_WRITE write
#define NET_LSEEK lseek
#define NET_TRUNCATE ftruncate
#endif

#ifndef BREAK_ENABLE_CRYPTO
#error "the core_app transport requires AUTH-v2 (BREAK_ENABLE_CRYPTO)"
#endif

#if CORE_APP_SNAPSHOT_MESSAGE_ID != BREAK_NET_MESSAGE_ID_CORE_SNAPSHOT
#error "core_app snapshot id must match the default message registry"
#endif
#if CORE_APP_CLOCK_PROBE_MESSAGE_ID != BREAK_NET_MESSAGE_ID_CLOCK_PROBE
#error "core_app clock probe id must match the default message registry"
#endif
#if CORE_APP_SESSION_WELCOME_MESSAGE_ID != BREAK_NET_MESSAGE_ID_SESSION_WELCOME
#error "core_app session welcome id must match the default message registry"
#endif
_Static_assert(CORE_APP_SESSION_WELCOME_BYTES == BREAK_NET_SESSION_WELCOME_PAYLOAD,
               "core_app session welcome size must match the registry payload limit");
_Static_assert(CORE_APP_CLOCK_PROBE_BYTES == BREAK_NET_CLOCK_PROBE_PAYLOAD,
               "core_app clock probe size must match the registry payload limit");
_Static_assert(CORE_APP_SNAPSHOT_MAX_BYTES == BREAK_NET_CORE_SNAPSHOT_MAX_PAYLOAD,
               "core_app snapshot size must match the registry payload limit");
_Static_assert(CORE_APP_PHYSICS_CORRECTION_MAX_BYTES == BREAK_NET_MAX_PAYLOAD_SIZE,
               "core_app correction cap must match the net payload cap");
_Static_assert(PHYSICS_SYNC_REPORT_BYTES == BREAK_NET_PHYSICS_SYNC_REPORT_PAYLOAD,
               "physics report size must match the registry payload limit");
_Static_assert(BREAK_NET_CORE_VOICE_MAX_PAYLOAD == BREAK_VOICE_MAX_DATAGRAM_SIZE,
               "core_app voice limit must be one full BRV1 frame");
#if CORE_APP_VOICE_RELAY_MESSAGE_ID != BREAK_NET_MESSAGE_ID_CORE_VOICE_RELAY
#error "core_app voice relay id must match the default message registry"
#endif
_Static_assert(CORE_APP_VOICE_RELAY_MAX_BYTES == BREAK_NET_CORE_VOICE_RELAY_MAX_PAYLOAD,
               "core_app voice relay size must match the registry payload limit");
_Static_assert(CORE_APP_VOICE_RELAY_MAX_FRAME_BYTES == BREAK_NET_CORE_VOICE_MAX_PAYLOAD,
               "a relayed frame must fit one core_app voice message");
#if CORE_APP_VOICE_MUTE_MESSAGE_ID != BREAK_NET_MESSAGE_ID_CORE_VOICE_MUTE
#error "core_app voice mute id must match the default message registry"
#endif
_Static_assert(CORE_APP_VOICE_MUTE_BYTES == BREAK_NET_CORE_VOICE_MUTE_PAYLOAD,
               "core_app voice mute size must match the registry payload limit");

#define CORE_APP_NET_EVENTS_PER_TICK 64u
#define CORE_APP_NET_DRAIN_STEP_MS 1
#define CORE_APP_NET_MAX_POLL_MS 100u
/* The reference standing pitch limit, 80 degrees, in 1/65536 turns. */
#define CORE_APP_NET_VIEW_PITCH_LIMIT 14564
/* A connection that has not authenticated this long after it opened is
 * closed, so idle TLS peers cannot hold every slot. Measured on the
 * monotonic clock: the tick rate depends on --net-poll-ms and on whether
 * the output paces frames, so a tick count is no deadline a peer can meet. */
#define CORE_APP_NET_AUTH_DEADLINE_MS 3000u
/* Server-initiated clock probes: one outstanding request per peer, sent
 * every INTERVAL_TICKS ticks and dropped after TIMEOUT_TICKS ticks without
 * a reply. Both are counted in ticks, not wall time, because a headless
 * run may advance many ticks per millisecond. The offset is traced once
 * the estimator holds TRACE_SAMPLES samples. */
#define CORE_APP_NET_CLOCK_PROBE_INTERVAL_TICKS 8u
#define CORE_APP_NET_CLOCK_PROBE_TIMEOUT_TICKS 32u
#define CORE_APP_NET_CLOCK_OFFSET_TRACE_SAMPLES 4u
#define CORE_APP_NET_PATH_CAPACITY 512u
/* Peer voice: one jitter buffer per connection, created on its first voice
 * message. The buffer holds the receiver maximum, so a burst queued on the
 * ordered TLS stream does not overflow it. Pops are capped per call: a frame
 * with a far later sequence would otherwise make the receiver conceal every
 * missing frame before it in one loop. The per-tick cap keeps up with one
 * 10 ms frame stream only while ticks take at most 160 ms; a slower server
 * falls behind and the receiver then counts overloads. */
#define CORE_APP_NET_VOICE_DELAY_MS 40u
#define CORE_APP_NET_VOICE_JITTER_FRAMES 64u
#define CORE_APP_NET_VOICE_QUEUE 4u
#define CORE_APP_NET_VOICE_POPS_PER_TICK 16u
#define CORE_APP_NET_VOICE_FLUSH_POPS 128u
/* Accepted frames waiting for net_send_pending to relay them. Sends wait
 * until the event queue is empty, like every other send; a burst larger
 * than the ring is dropped and counted. */
#define CORE_APP_NET_VOICE_RELAY_QUEUE 32u
/* Source sessions one peer muted. Session ids are never reused, so an id
 * of a peer that left stays harmless until the slot is released. */
#define CORE_APP_NET_VOICE_MUTE_CAPACITY 16u
/* Voice a single connection may send: one 10 ms stream is 100 frames/s,
 * plus 20% for jitter; the burst equals the jitter buffer. The byte bucket
 * allows the same number of full BRV1 frames, so the frame bucket binds. */
#define CORE_APP_NET_VOICE_RATE_PER_SEC 120u
#define CORE_APP_NET_VOICE_RATE_BURST 64u
#define CORE_APP_ASPECT_OBJECT_COUNT 2u
#define CORE_APP_ASPECT_STORE_OBJECTS 3u
#define CORE_APP_ASPECT_PACKET_BYTES 2048u
#define CORE_APP_ASPECT_FRAGMENT_BYTES 512u
#define CORE_APP_ASPECT_MAX_FRAGMENTS 16u
#define CORE_APP_ASPECT_BANDWIDTH_BUDGET 16384u
#define CORE_APP_ASPECT_DRAIN_BUDGET 64u
#define CORE_APP_ASPECT_STREAM_CAPACITY 16u
#define CORE_APP_ASPECT_PENDING_BYTES 16384u
#define CORE_APP_ASPECT_METADATA_BYTES 16384u
#define CORE_APP_ASPECT_COMPLETION_CAPACITY 64u
#define CORE_APP_ASPECT_EXPIRY_INTERVAL_MS 10u
#define CORE_APP_ASPECT_EXPIRY_IDLE_MS 50u
#define CORE_APP_WORLD_OBJECT_COUNT 2u
#define CORE_APP_WORLD_PACKET_BYTES 16384u
#define CORE_APP_WORLD_FRAGMENT_BYTES 64u
#define CORE_APP_WORLD_MAX_FRAGMENTS 64u
#define CORE_APP_WORLD_DRAIN_BUDGET 1u
#define CORE_APP_WORLD_STREAM_CAPACITY 16u
#define CORE_APP_WORLD_PENDING_BYTES 16384u
#define CORE_APP_WORLD_COMPLETION_CAPACITY 64u

static const u8 k_core_app_net_key_id[8] = {'c', 'o', 'r', 'e', 'a', 'p', 'p', '1'};

typedef struct CoreAppNetStats {
    u64 opened;
    u64 closed;
    u64 refused;
    u64 authenticated;
    u64 snapshots_sent;
    u64 send_overloads;
    u64 send_closed;
    u64 outbox_overloads;
    u64 auth_timeouts;
    u64 decode_failed;
    u64 physics_reports_sent;
    u64 physics_matched;
    u64 physics_desynced;
    u64 physics_unknown;
    u64 physics_decode_failed;
    u64 physics_corrections_sent;
    u64 physics_delta_corrections_sent;
    u64 clock_probes_answered;
    u64 clock_probe_decode_failed;
    u64 clock_probes_sent;
    u64 clock_replies_matched;
    u64 clock_replies_unmatched;
    u64 clock_probes_lost;
    u64 clock_samples_rejected;
    u64 session_welcomes_sent;
    u64 voice_frames_sent;
    u64 voice_frames_skipped;
    u64 voice_frames_invalid;
    u64 voice_frames_received;
    u64 voice_frames_played;
    u64 voice_frames_concealed;
    u64 voice_frames_dropped;
    u64 voice_peak;
    u64 voice_frames_relayed;
    u64 voice_relay_dropped;
    u64 voice_mute_requests;
    u64 voice_mute_rejected;
    u64 voice_frames_muted;
    u64 voice_frames_rate_limited;
    u64 enroll_persisted;
    u64 enroll_persist_failed;
    u64 enroll_rollback_failed;
    u64 enroll_persist_unknown;
    u64 enroll_disabled;
} CoreAppNetStats;

typedef struct CoreAppNetIdentitySharedStats {
    u64 busy;
    u64 conflict;
    u64 overload;
    u64 failed;
    u64 durability_unknown;
    u64 saved;
    u64 loaded;
    u64 recovered;
} CoreAppNetIdentitySharedStats;

typedef enum CoreAppNetIdentitySharedOperation {
    NET_IDENTITY_SHARED_LOAD = 0,
    NET_IDENTITY_SHARED_REFRESH,
    NET_IDENTITY_SHARED_REGISTER
} CoreAppNetIdentitySharedOperation;

typedef struct CoreAppNetAspectStats {
    u64 opened;
    u64 closed;
    u64 sent_fragments;
    u64 level_baselines;
} CoreAppNetAspectStats;

typedef struct CoreAppNetPredictionStats {
    u64 opened;
    u64 closed;
} CoreAppNetPredictionStats;

/* publish_keep user of one connection (net_world_prediction_keep).
 * net_world_prediction_keep_user resets it before each filter pass and sets
 * slot and has_slot; position (x, y, z) and occupied are captured from the
 * snapshot being filtered on its first slot entity. */
typedef struct CoreAppNetPredictionInterest {
    u32 radius;
    bool has_slot;
    u32 slot;
    bool captured;
    i32 position[3];
    bool occupied;
    /* physical rule: the viewer's level user position, latched from the same
     * snapshot as the integer position above */
    u32 level_radius;
    f32 level_x;
    f32 level_z;
    bool level_live;
    bool cull_fixed;
    bool same_group;
    bool identity_self_only;
    u64 identity;
    BreakNetEntityScope scope;
} CoreAppNetPredictionInterest;

typedef struct CoreAppNetWorldStats {
    u64 opened;
    u64 closed;
    u64 sent_fragments;
    u64 terminal_errors;
    u64 snapshot_build_failures;
    u64 publish_rejected;
    u64 notice_overloads;
    u64 level_rebaselines;
    u64 client_view_merged;
    u64 client_view_rejected;
    u64 client_view_regranted;
    u64 reliable_published;
    u64 reliable_refused;
    u64 reliable_backlog_max;
} CoreAppNetWorldStats;

typedef struct CoreAppNetRelayFrame {
    BreakSessionId source;
    u32 size;
    u8 bytes[CORE_APP_VOICE_RELAY_MAX_FRAME_BYTES];
} CoreAppNetRelayFrame;

/* Probes this server sends to one peer. */
typedef struct CoreAppNetClockState {
    ClockOffsetEstimator estimator;
    u64 outstanding_t0;
    u32 last_probe_tick;
    bool probed;
    bool outstanding;
    bool traced;
} CoreAppNetClockState;

struct CoreAppNetTransport {
    char host[64];
    u16 port;
    char tls_cert[CORE_APP_NET_PATH_CAPACITY];
    char tls_key[CORE_APP_NET_PATH_CAPACITY];
    char psk_env[128];
    char keyring_file[CORE_APP_NET_PATH_CAPACITY];
    char enroll_codes_file[CORE_APP_NET_PATH_CAPACITY];
    u32 enroll_per_ip_per_minute;
    char port_file[CORE_APP_NET_PATH_CAPACITY];
    u8 psk[32];
    /* Per-device keys (keyring_file set); installed as the process-wide
     * auth user, so it is destroyed only once that is cleared. */
    BreakKeyring *keyring;
    BreakEnroll *enroll;
    u32 keyring_ticks;
    bool keyring_rejected;
    bool enroll_codes_rejected;
    bool enroll_append_valid;
    bool enroll_persistence_unknown;
    BreakKeyringLock keyring_lock;
#ifdef CORE_APP_NET_TRANSPORT_TESTING
    CoreAppNetEnrollIoHookFn enroll_io_hook;
    void *enroll_io_hook_user;
    bool enroll_io_lock_held;
    u32 enroll_io_fault;
    u32 enroll_io_sync_index;
    u64 enroll_io_writes;
    u64 enroll_io_syncs;
    u64 enroll_io_truncates;
    bool enroll_clock_fault;
#endif
    u8 enroll_append_key_id[8];
    long enroll_append_start;
    long enroll_append_end;
#if !defined(_WIN32)
    dev_t enroll_append_dev;
    ino_t enroll_append_ino;
#endif
    u32 poll_ms;
    u32 current_tick;
    FILE *trace;
    BreakNetReactor *reactor;
    BreakRuntimeBus *bus;
    u64 events_published;
    u64 events_undelivered;
    BreakSessionManager *manager;
    SnowAcceptor *acceptor;
    bool started;
    bool listening;
    bool port_file_written;
    bool auth_installed;
    bool admission_open;
    bool producing;
    bool leaked;
    u64 live_generation;
    BreakConnectionKey keys[CORE_APP_NET_MAX_CONNECTIONS];
    bool authenticated[CORE_APP_NET_MAX_CONNECTIONS];
    bool welcomed[CORE_APP_NET_MAX_CONNECTIONS];
    bool closing[CORE_APP_NET_MAX_CONNECTIONS];
    bool correction_pending[CORE_APP_NET_MAX_CONNECTIONS];
    PhysicsSyncBaseline physics_baselines[CORE_APP_NET_MAX_CONNECTIONS];
    bool clock_probe_pending[CORE_APP_NET_MAX_CONNECTIONS];
    CoreAppClockProbe clock_probes[CORE_APP_NET_MAX_CONNECTIONS];
    CoreAppNetClockState clock[CORE_APP_NET_MAX_CONNECTIONS];
    BreakSessionId session_ids[CORE_APP_NET_MAX_CONNECTIONS];
    u8 slot_key_ids[CORE_APP_NET_MAX_CONNECTIONS][8];
    /* Identity directory: the last authenticated key_id of each slot, kept
     * independently of whoever is using the slot right now. A connection
     * that merely passes through a slot therefore does not erase the
     * previous device's claim to it. */
    u8 identity_directory[CORE_APP_NET_MAX_CONNECTIONS][8];
    /* set on authentication, cleared once net_reclaim_identity_slots has
     * moved the connection or found it needs no move */
    bool reclaim_pending[CORE_APP_NET_MAX_CONNECTIONS];
    char identity_directory_file[512];
    u32 identity_directory_ticks;
    CoreAppIdentityShared *identity_directory_shared;
    char identity_directory_shared_file[CORE_APP_NET_PATH_CAPACITY];
    u32 identity_shared_ticks;
    bool identity_shared_sync_pending;
    CoreAppNetIdentitySharedStats identity_shared_stats;
    CoreAppIdentitySharedResult identity_shared_last_result;
    CoreAppIdentitySharedStage identity_shared_last_stage;
    CoreAppNetIdentitySharedOperation identity_shared_last_operation;
    bool identity_shared_trace_valid;
    bool identity_shared_pending[CORE_APP_NET_MAX_CONNECTIONS];
    u32 identity_shared_candidate[CORE_APP_NET_MAX_CONNECTIONS];
    CoreAppIdentityRemote *identity_remote;
    char identity_directory_address[64];
    char identity_directory_ca[CORE_APP_NET_PATH_CAPACITY];
    char identity_directory_cert[CORE_APP_NET_PATH_CAPACITY];
    char identity_directory_key[CORE_APP_NET_PATH_CAPACITY];
    char identity_directory_server_name[256];
    u32 identity_directory_port;
    CoreAppIdentityRemoteStats identity_remote_last_stats;
    bool identity_remote_trace_valid;
    bool identity_remote_degraded;
    bool identity_remote_conflict_traced;
#ifdef CORE_APP_NET_TRANSPORT_TESTING
    BreakIdentityDirectoryClockMsFn identity_remote_clock_ms;
    void *identity_remote_clock_user;
#endif
    /* last content committed to identity_directory_file; a save with the
     * same content is skipped */
    char identity_directory_saved[1024];
    usize identity_directory_saved_size;
    u64 opened_us[CORE_APP_NET_MAX_CONNECTIONS];
    BreakVoiceReceiver *voice_receivers[CORE_APP_NET_MAX_CONNECTIONS];
    BreakMsgRate voice_rates[CORE_APP_NET_MAX_CONNECTIONS];
    bool voice_rate_ready[CORE_APP_NET_MAX_CONNECTIONS];
    BreakSessionId voice_mutes[CORE_APP_NET_MAX_CONNECTIONS][CORE_APP_NET_VOICE_MUTE_CAPACITY];
    u32 voice_mute_count[CORE_APP_NET_MAX_CONNECTIONS];
    bool voice_relay;
    u32 relay_head;
    u32 relay_count;
    CoreAppNetRelayFrame relay_queue[CORE_APP_NET_VOICE_RELAY_QUEUE];
    u8 relay_wire[CORE_APP_VOICE_RELAY_MAX_BYTES];
    CoreAppSnapshot scratch_snapshot;
    u8 scratch_wire[CORE_APP_SNAPSHOT_MAX_BYTES];
    CoreAppSnapshotInbox inbox;
    CoreAppSnapshotOutbox outbox;
    PhysicsSyncTracker physics;
    u8 physics_report[PHYSICS_SYNC_REPORT_BYTES];
    bool physics_report_pending;
    bool physics_desync_traced;
    bool aspect_replication;
    bool aspect_identity;
    bool combat;
    bool combat_projectile;
    f32 projectile_damage_drop_per_meter;
    f32 projectile_damage_drop_min_distance;
    bool combat_weapon_spread;
    bool combat_auto_revive;
    u64 combat_spread_seed;
    CoreAppCombatRuntime *combat_runtime;
    BreakConnectionKey combat_keys[CORE_APP_NET_MAX_CONNECTIONS];
    u64 combat_level_generation;
    u64 combat_bind_errors;
    u64 combat_tick_errors;
    u64 combat_projectile_trace_count;
    u64 combat_projectile_trace_generation;
    BreakAspectStore *aspect_authoritative;
    BreakAspectStore *aspect_inbound;
    BreakSpatialIndex *aspect_index;
    BreakAspectReplication *aspect_replication_state;
    u64 aspect_level_generation;
    u64 aspect_synced_level[CORE_APP_NET_MAX_CONNECTIONS];
    u64 aspect_csnp_level[CORE_APP_NET_MAX_CONNECTIONS];
    BreakAspectSession *aspect_session;
    BreakOnlineHandle aspect_objects[CORE_APP_ASPECT_OBJECT_COUNT];
    bool aspect_open[CORE_APP_NET_MAX_CONNECTIONS];
    bool aspect_initial_csnp_sent[CORE_APP_NET_MAX_CONNECTIONS];
    BreakAoIScope aspect_scopes[CORE_APP_NET_MAX_CONNECTIONS];
    BreakAoIResult aspect_aoi[CORE_APP_NET_MAX_CONNECTIONS];
    CoreAppNetAspectStats aspect_stats;
    bool world_replication;
    bool world_identity;
    BreakNetEntityMap *world_identity_publisher;
    BreakComponentSchemaRegistry *world_schemas;
    World *world_authoritative;
    World *world_diagnostics[CORE_APP_NET_MAX_CONNECTIONS];
    BreakWorldSession *world_session;
    BreakRuntimeWorldSession *world_adapter;
    BreakWorldSnapshotPublication *world_publication;
    bool world_use_legacy_publish;
    bool world_fail_next_build;
#ifdef CORE_APP_NET_TRANSPORT_TESTING
    bool snapshot_fail_next_encode;
    bool snapshot_overload_next_send;
#endif
    bool world_reliable;
    BreakWorldSnapshotLog *world_log;
    u64 world_publish_tick;
    BreakRuntimeCoordinator *world_coordinator;
    bool world_adapter_abandoned;
    Entity world_objects[CORE_APP_WORLD_OBJECT_COUNT];
    bool world_prediction_slots_created;
    Entity world_prediction_slots[CORE_APP_NET_MAX_CONNECTIONS];
    bool world_open[CORE_APP_NET_MAX_CONNECTIONS];
    bool world_desired_open[CORE_APP_NET_MAX_CONNECTIONS];
    bool world_admission_pending[CORE_APP_NET_MAX_CONNECTIONS];
    u32 world_transition_kind[CORE_APP_NET_MAX_CONNECTIONS];
    u64 world_transition_keys[CORE_APP_NET_MAX_CONNECTIONS];
    u64 world_open_previous_epochs[CORE_APP_NET_MAX_CONNECTIONS];
    u64 world_connection_epochs[CORE_APP_NET_MAX_CONNECTIONS];
    World *world_pending_diagnostics[CORE_APP_NET_MAX_CONNECTIONS];
    bool world_control_pending[CORE_APP_NET_MAX_CONNECTIONS];
    bool world_control_submitted[CORE_APP_NET_MAX_CONNECTIONS];
    u64 world_control_correlations[CORE_APP_NET_MAX_CONNECTIONS];
    BreakWorldSessionControl world_controls[CORE_APP_NET_MAX_CONNECTIONS];
    bool world_force_full[CORE_APP_NET_MAX_CONNECTIONS];
    bool world_level_initialized;
    u64 world_level_generation;
    CoreAppNetWorldStats world_stats;
    bool prediction;
    u32 prediction_interest_radius;
    CoreAppNetPredictionInterest prediction_interest[CORE_APP_NET_MAX_CONNECTIONS];
    CoreAppNetPredictionInterest prediction_interest_unslotted;
    BreakPredictionSession *prediction_session;
    CoreAppPredictionContextDriver *prediction_context_driver;
    bool prediction_open[CORE_APP_NET_MAX_CONNECTIONS];
    u8 prediction_bodies[CORE_APP_NET_MAX_CONNECTIONS]
                        [CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    /* Level users: per-slot FIFO of accepted prediction inputs (oldest at
     * level_user_head), and the last state the runtime handed back. */
    bool level_users;
    bool prediction_anonymous;
    bool prediction_identity_self_only;
    bool world_client_view;
    /* Persistent prediction-slot ids shared by entity scope and the optional
     * client view merge; inbound World ids and grants belong to client view. */
    BreakNetEntityMap *client_view_ids;
    BreakNetEntityMap *client_view_inbound_ids[CORE_APP_NET_MAX_CONNECTIONS];
    BreakNetEntityId client_view_slot_ids[CORE_APP_NET_MAX_CONNECTIONS];
    BreakAuthorityMerge *client_view_merge;
    CoreAppNetClientViewSnapshot client_views[CORE_APP_NET_MAX_CONNECTIONS];
    u32 level_user_interest_radius;
    bool interest_cull_fixed_objects;
    bool prediction_interest_same_group;
    u8 level_user_inputs[CORE_APP_NET_MAX_CONNECTIONS][CORE_APP_LEVEL_USERS_MAX]
                        [CORE_APP_PREDICTION_INPUT_BYTES];
    u32 level_user_head[CORE_APP_NET_MAX_CONNECTIONS];
    u32 level_user_count[CORE_APP_NET_MAX_CONNECTIONS];
    u64 level_user_input_ticks[CORE_APP_NET_MAX_CONNECTIONS][CORE_APP_LEVEL_USERS_MAX];
    u64 level_user_committed_tick[CORE_APP_NET_MAX_CONNECTIONS];
    bool character_state_valid[CORE_APP_NET_MAX_CONNECTIONS];
    bool character_sent_valid[CORE_APP_NET_MAX_CONNECTIONS];
    u64 character_unbound_level;
    u8 character_sent_states[CORE_APP_NET_MAX_CONNECTIONS]
                           [CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    CoreAppLevelUserState level_user_states[CORE_APP_NET_MAX_CONNECTIONS];
    u64 level_user_accepted;
    u64 level_user_queue_dropped;
    u64 prediction_sent_tick[CORE_APP_NET_MAX_CONNECTIONS];
    CoreAppNetPredictionStats prediction_stats;
    CoreAppNetStats stats;
};

static void net_prediction_reset_character(CoreAppNetTransport *t, u32 slot) {
    t->level_user_head[slot] = 0u;
    t->level_user_count[slot] = 0u;
    t->level_user_committed_tick[slot] = 0u;
    t->character_state_valid[slot] = false;
    t->character_sent_valid[slot] = false;
    t->prediction_sent_tick[slot] = 0u;
    memset(t->level_user_input_ticks[slot], 0, sizeof(t->level_user_input_ticks[slot]));
    memset(t->prediction_bodies[slot], 0, sizeof(t->prediction_bodies[slot]));
    memset(t->character_sent_states[slot], 0, sizeof(t->character_sent_states[slot]));
}

static void net_wipe(void *p, usize size) {
    volatile u8 *bytes = (volatile u8 *)p;
    while (size--) *bytes++ = 0u;
}

static bool net_copy(char *out, usize capacity, const char *value) {
    if (!value || value[0] == '\0') return false;
    usize length = strlen(value);
    if (length >= capacity) return false;
    memcpy(out, value, length + 1u);
    return true;
}

bool core_app_net_parse_bind(const char *bind, char *host, usize host_capacity, u16 *port) {
    if (!bind || !host || !port || host_capacity == 0u) return false;
    const char *colon = strrchr(bind, ':');
    if (!colon || colon == bind) return false;
    usize host_length = (usize)(colon - bind);
    if (host_length >= host_capacity) return false;
    u32 dots = 0u, digits = 0u, octet = 0u;
    for (usize i = 0u; i < host_length; ++i) {
        char c = bind[i];
        if (c == '.') {
            if (digits == 0u) return false;
            dots++;
            digits = 0u;
            octet = 0u;
        } else if (c >= '0' && c <= '9') {
            octet = octet * 10u + (u32)(c - '0');
            if (++digits > 3u || octet > 255u) return false;
        } else {
            return false;
        }
    }
    if (dots != 3u || digits == 0u) return false;
    const char *p = colon + 1;
    if (*p == '\0') return false;
    u32 value = 0u;
    for (; *p; ++p) {
        if (*p < '0' || *p > '9') return false;
        value = value * 10u + (u32)(*p - '0');
        if (value > 65535u) return false;
    }
    memcpy(host, bind, host_length);
    host[host_length] = '\0';
    *port = (u16)value;
    return true;
}

/* AUTH-v2 key lookup in --psk-env mode (a keyring installs
 * break_keyring_resolve instead). The session layer calls it on this thread
 * while it verifies the HMAC; only the configured key id resolves. */
static bool net_auth_key(void *user, const u8 key_id[8], u8 out_psk[32]) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (!t || memcmp(key_id, k_core_app_net_key_id, 8u) != 0) return false;
    memcpy(out_psk, t->psk, 32u);
    return true;
}

static void net_trace(CoreAppNetTransport *t, const char *text) {
    if (t->trace) {
        (void)break_trace_core_app_write(t->trace, text);
        fflush(t->trace);
    }
}

/* A failed UTC read returns UINT64_MAX: every code then reads as expired
 * (now >= expires_ms holds even for expires_ms == UINT64_MAX), so a broken
 * clock rejects enrollment instead of issuing expired codes. */
static u64 net_enroll_unix_ms(void *user) {
    struct timespec now;
#ifdef CORE_APP_NET_TRANSPORT_TESTING
    if (((const CoreAppNetTransport *)user)->enroll_clock_fault) return UINT64_MAX;
#else
    (void)user;
#endif
    if (timespec_get(&now, TIME_UTC) != TIME_UTC) return UINT64_MAX;
    return (u64)now.tv_sec * 1000u + (u64)now.tv_nsec / 1000000u;
}

static int net_open_keyring(CoreAppNetTransport *t, const char *path) {
    int fd;
#if defined(_WIN32)
    fd = NET_OPEN(path, _O_RDWR | _O_APPEND | _O_BINARY);
#else
    fd = NET_OPEN(path, O_RDWR | O_APPEND | O_NOFOLLOW);
#endif
    memset(&t->keyring_lock, 0, sizeof(t->keyring_lock));
    if (fd >= 0 && !break_keyring_lock_acquire(&t->keyring_lock, fd)) {
        (void)NET_CLOSE(fd);
        return -1;
    }
    return fd;
}

static bool net_close_keyring(CoreAppNetTransport *t, int fd) {
    bool unlocked = break_keyring_lock_release(&t->keyring_lock);
    int closed = NET_CLOSE(fd);
    return unlocked && closed == 0;
}

#if !defined(_WIN32)
static bool net_keyring_path_matches(int fd, const char *path, struct stat *out) {
    struct stat disk;
    return fstat(fd, out) == 0 && S_ISREG(out->st_mode) && lstat(path, &disk) == 0 &&
           disk.st_dev == out->st_dev && disk.st_ino == out->st_ino;
}
#endif

static int net_write_once(CoreAppNetTransport *t, int fd, const char *data, unsigned size) {
#ifdef CORE_APP_NET_TRANSPORT_TESTING
    t->enroll_io_writes++;
    if ((t->enroll_io_fault & CORE_APP_NET_ENROLL_IO_FAULT_SHORT_WRITE) != 0u) {
        t->enroll_io_fault &= ~CORE_APP_NET_ENROLL_IO_FAULT_SHORT_WRITE;
        return (int)NET_WRITE(fd, data, size - 1u);
    }
    if ((t->enroll_io_fault & CORE_APP_NET_ENROLL_IO_FAULT_EINTR_ONCE) != 0u) {
        t->enroll_io_fault &= ~CORE_APP_NET_ENROLL_IO_FAULT_EINTR_ONCE;
        errno = EINTR;
        return -1;
    }
#else
    (void)t;
#endif
    return (int)NET_WRITE(fd, data, size);
}

static int net_sync_fd(CoreAppNetTransport *t, int fd) {
#ifdef CORE_APP_NET_TRANSPORT_TESTING
    t->enroll_io_syncs++;
    t->enroll_io_sync_index++;
    if (((t->enroll_io_fault & CORE_APP_NET_ENROLL_IO_FAULT_FSYNC_FIRST) != 0u &&
         t->enroll_io_sync_index == 1u) ||
        ((t->enroll_io_fault & CORE_APP_NET_ENROLL_IO_FAULT_FSYNC_SECOND) != 0u &&
         t->enroll_io_sync_index == 2u)) {
        t->enroll_io_fault &= ~(t->enroll_io_sync_index == 1u
                                    ? CORE_APP_NET_ENROLL_IO_FAULT_FSYNC_FIRST
                                    : CORE_APP_NET_ENROLL_IO_FAULT_FSYNC_SECOND);
        errno = EIO;
        return -1;
    }
#else
    (void)t;
#endif
#if defined(_WIN32)
    return _commit(fd);
#else
    return fsync(fd);
#endif
}

static int net_truncate_fd(CoreAppNetTransport *t, int fd, long size, long expected_end) {
#ifdef CORE_APP_NET_TRANSPORT_TESTING
    t->enroll_io_lock_held = t->keyring_lock.locked;
    t->enroll_io_truncates++;
    if ((t->enroll_io_fault & CORE_APP_NET_ENROLL_IO_FAULT_EXTERNAL_APPEND_BEFORE_TRUNCATE) != 0u) {
        t->enroll_io_fault &= ~CORE_APP_NET_ENROLL_IO_FAULT_EXTERNAL_APPEND_BEFORE_TRUNCATE;
        if (t->enroll_io_hook) t->enroll_io_hook(t->enroll_io_hook_user);
    }
    if ((t->enroll_io_fault & CORE_APP_NET_ENROLL_IO_FAULT_TRUNCATE) != 0u) {
        t->enroll_io_fault &= ~CORE_APP_NET_ENROLL_IO_FAULT_TRUNCATE;
        errno = EIO;
        return -1;
    }
#else
    (void)t;
#endif
    if (NET_LSEEK(fd, 0, SEEK_END) != expected_end) {
        errno = EIO;
        return -1;
    }
    return NET_TRUNCATE(fd, size);
}

static bool net_restore_keyring_size(CoreAppNetTransport *t, int fd, long size) {
    long expected_end = NET_LSEEK(fd, 0, SEEK_END);
    bool ok = expected_end >= 0 && net_truncate_fd(t, fd, size, expected_end) == 0;
    if (net_sync_fd(t, fd) != 0) ok = false;
    return ok;
}

/* Loads the keyring through the locked fd. Win32 byte-range locks are
 * mandatory, so a second handle (fopen in break_keyring_load_file) could not
 * read the range this process holds locked. The buffer is wiped. */
static bool net_keyring_load_locked(int fd, BreakKeyring *ring) {
    char *text = (char *)malloc(BREAK_KEYRING_MAX_FILE_BYTES + 1u);
    usize n = 0u;
    bool ok = false;
    if (!text) return false;
    if (NET_LSEEK(fd, 0, SEEK_SET) == 0) {
        ok = true;
        while (n < BREAK_KEYRING_MAX_FILE_BYTES + 1u) {
            int r = NET_READ(fd, text + n, (unsigned)(BREAK_KEYRING_MAX_FILE_BYTES + 1u - n));
            if (r < 0 && errno == EINTR) continue;
            if (r < 0) {
                ok = false;
                break;
            }
            if (r == 0) break;
            n += (usize)r;
        }
    }
    ok = ok && n <= BREAK_KEYRING_MAX_FILE_BYTES &&
         break_keyring_load_text(ring, text, n, NULL, NULL) == BREAK_KEYRING_LOAD_OK;
    net_wipe(text, n);
    free(text);
    return ok;
}

static BreakEnrollPersistResult net_keyring_append_record(CoreAppNetTransport *t,
                                                           const u8 key_id[8],
                                                           const u8 psk[32]) {
    static const char hex[] = "0123456789abcdef";
    BreakKeyring *disk = NULL;
    BreakEnrollPersistResult result = BREAK_ENROLL_PERSIST_FAILED_ROLLED_BACK;
    char line[84];
    char last = '\n';
    u8 existing_psk[32];
    usize add = 0u;
    long size = -1;
    int fd = -1;
    int written;
#if !defined(_WIN32)
    struct stat identity;
#endif
    t->enroll_append_valid = false;
    net_wipe(t->enroll_append_key_id, sizeof(t->enroll_append_key_id));
#ifdef CORE_APP_NET_TRANSPORT_TESTING
    t->enroll_io_sync_index = 0u;
#endif
    fd = net_open_keyring(t, t->keyring_file);
    if (fd < 0) goto done;
#if !defined(_WIN32)
    if (!net_keyring_path_matches(fd, t->keyring_file, &identity)) goto done;
#endif
    disk = break_keyring_create(CORE_APP_NET_KEYRING_CAPACITY);
    if (!disk || !net_keyring_load_locked(fd, disk) ||
        break_keyring_count(disk) >= CORE_APP_NET_KEYRING_CAPACITY ||
        break_keyring_resolve(disk, key_id, existing_psk)) {
        goto done;
    }
#if !defined(_WIN32)
    if (!net_keyring_path_matches(fd, t->keyring_file, &identity)) goto done;
#endif
    size = (long)NET_LSEEK(fd, 0, SEEK_END);
    if (size < 0) goto done;
    if (size > 0) {
        if (NET_LSEEK(fd, size - 1, SEEK_SET) != size - 1 ||
            NET_READ(fd, &last, 1u) != 1) {
            goto done;
        }
    }
    if (last != '\n') line[add++] = '\n';
    if ((usize)size + add + 82u > BREAK_KEYRING_MAX_FILE_BYTES) goto done;
    for (u32 i = 0u; i < 8u; ++i) {
        line[add + 2u * i] = hex[key_id[i] >> 4];
        line[add + 2u * i + 1u] = hex[key_id[i] & 0x0fu];
    }
    line[add + 16u] = ' ';
    for (u32 i = 0u; i < 32u; ++i) {
        line[add + 17u + 2u * i] = hex[psk[i] >> 4];
        line[add + 18u + 2u * i] = hex[psk[i] & 0x0fu];
    }
    line[add + 81u] = '\n';
    do {
        written = net_write_once(t, fd, line, (unsigned)(add + 82u));
    } while (written < 0 && errno == EINTR);
    if (written != (int)(add + 82u)) {
        if (!net_restore_keyring_size(t, fd, size)) result = BREAK_ENROLL_PERSIST_FAILED_UNKNOWN;
        goto done;
    }
    if (net_sync_fd(t, fd) != 0) {
        if (!net_restore_keyring_size(t, fd, size)) result = BREAK_ENROLL_PERSIST_FAILED_UNKNOWN;
        goto done;
    }
    memcpy(t->enroll_append_key_id, key_id, 8u);
    t->enroll_append_start = size;
    t->enroll_append_end = size + (long)add + 82;
    t->enroll_append_valid = true;
#if !defined(_WIN32)
    t->enroll_append_dev = identity.st_dev;
    t->enroll_append_ino = identity.st_ino;
#endif
    result = BREAK_ENROLL_PERSIST_OK;
done:
    if (fd >= 0 && !net_close_keyring(t, fd) && result != BREAK_ENROLL_PERSIST_FAILED_UNKNOWN) {
        result = BREAK_ENROLL_PERSIST_FAILED_UNKNOWN;
    }
    break_keyring_destroy(disk);
    net_wipe(existing_psk, sizeof(existing_psk));
    net_wipe(line, sizeof(line));
    return result;
}

static BreakEnrollPersistResult net_keyring_rollback_record(CoreAppNetTransport *t,
                                                             const u8 key_id[8]) {
    int fd;
    bool ok = false;
    if (!t->enroll_append_valid ||
        memcmp(t->enroll_append_key_id, key_id, 8u) != 0) {
        return BREAK_ENROLL_PERSIST_FAILED_UNKNOWN;
    }
    fd = net_open_keyring(t, t->keyring_file);
    if (fd < 0) return BREAK_ENROLL_PERSIST_FAILED_UNKNOWN;
#ifdef CORE_APP_NET_TRANSPORT_TESTING
    t->enroll_io_sync_index = 0u;
#endif
#if !defined(_WIN32)
    struct stat identity;
    ok = net_keyring_path_matches(fd, t->keyring_file, &identity) &&
         identity.st_dev == t->enroll_append_dev && identity.st_ino == t->enroll_append_ino;
#else
    ok = true;
#endif
    if (ok && NET_LSEEK(fd, 0, SEEK_END) == t->enroll_append_end) {
        bool truncated = net_truncate_fd(t, fd, t->enroll_append_start,
                                         t->enroll_append_end) == 0;
        bool synced = net_sync_fd(t, fd) == 0;
        ok = truncated && synced;
    } else {
        ok = false;
    }
    if (!net_close_keyring(t, fd)) ok = false;
    if (ok) {
        t->enroll_append_valid = false;
        net_wipe(t->enroll_append_key_id, sizeof(t->enroll_append_key_id));
        return BREAK_ENROLL_PERSIST_OK;
    }
    return BREAK_ENROLL_PERSIST_FAILED_UNKNOWN;
}

static BreakEnrollPersistResult net_enroll_append(void *user, const u8 key_id[8],
                                                   const u8 psk[32]) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    BreakEnrollPersistResult result;
    if (t->enroll_persistence_unknown) {
        t->stats.enroll_disabled++;
        net_trace(t, "COREAPPTRACE version=1 event=enroll_persist result=disabled\n");
        return BREAK_ENROLL_PERSIST_FAILED_ROLLED_BACK;
    }
    result = net_keyring_append_record(t, key_id, psk);
    if (result == BREAK_ENROLL_PERSIST_OK) {
        t->stats.enroll_persisted++;
        net_trace(t, "COREAPPTRACE version=1 event=enroll_persist result=appended\n");
    } else if (result == BREAK_ENROLL_PERSIST_FAILED_UNKNOWN) {
        t->enroll_persistence_unknown = true;
        t->stats.enroll_persist_unknown++;
        net_trace(t, "COREAPPTRACE version=1 event=enroll_persist result=unknown\n");
    } else {
        t->stats.enroll_persist_failed++;
        net_trace(t, "COREAPPTRACE version=1 event=enroll_persist result=failed\n");
    }
    return result;
}

static BreakEnrollPersistResult net_enroll_rollback(void *user, const u8 key_id[8]) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    BreakEnrollPersistResult result;
    if (t->enroll_persistence_unknown) {
        t->stats.enroll_disabled++;
        net_trace(t, "COREAPPTRACE version=1 event=enroll_persist result=disabled\n");
        return BREAK_ENROLL_PERSIST_FAILED_UNKNOWN;
    }
    result = net_keyring_rollback_record(t, key_id);
    if (result == BREAK_ENROLL_PERSIST_OK) {
        net_trace(t, "COREAPPTRACE version=1 event=enroll_persist result=rolled_back\n");
    } else {
        t->enroll_persistence_unknown = true;
        t->stats.enroll_rollback_failed++;
        t->stats.enroll_persist_unknown++;
        net_trace(t, "COREAPPTRACE version=1 event=enroll_persist result=rollback_unknown\n");
    }
    return result;
}

static void net_enroll_codes_reload(CoreAppNetTransport *t) {
    if (!t->enroll) return;
    if (break_enroll_load_codes_file(t->enroll, t->enroll_codes_file)) {
        if (t->enroll_codes_rejected) {
            char line[128];
            snprintf(line, sizeof(line),
                     "COREAPPTRACE version=1 event=enroll_codes result=reloaded codes=%u\n",
                     break_enroll_code_count(t->enroll));
            net_trace(t, line);
        }
        t->enroll_codes_rejected = false;
    } else {
        if (!t->enroll_codes_rejected) {
            net_trace(t, "COREAPPTRACE version=1 event=enroll_codes result=rejected\n");
        }
        t->enroll_codes_rejected = true;
    }
}

/* A key the reload removed or re-keyed: its sessions go to CLOSING, and
 * net_sync_sessions closes their connections on this tick's pump. */
static void net_keyring_revoked(void *user, const u8 key_id[8]) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (t->manager) (void)break_session_manager_close_key_id(t->manager, key_id);
}

/* Re-reads keyring_file and the optional codes file (all or nothing) and
 * restarts the reload countdown. A keyring file that does not load keeps the
 * current keys; only
 * a change between accepted and rejected is traced, so a file that stays
 * broken writes one line. */
static void net_keyring_reload(CoreAppNetTransport *t) {
    if (!t->keyring) return;
    t->keyring_ticks = 0u;
    if (break_keyring_load_file(t->keyring, t->keyring_file, net_keyring_revoked, t) ==
        BREAK_KEYRING_LOAD_OK) {
        if (t->keyring_rejected) {
            char line[128];
            snprintf(line, sizeof(line),
                     "COREAPPTRACE version=1 event=keyring result=reloaded keys=%u\n",
                     break_keyring_count(t->keyring));
            net_trace(t, line);
        }
        t->keyring_rejected = false;
    } else {
        if (!t->keyring_rejected) {
            net_trace(t, "COREAPPTRACE version=1 event=keyring result=rejected\n");
        }
        t->keyring_rejected = true;
    }
    net_enroll_codes_reload(t);
}

static void net_release_baselines(CoreAppNetTransport *t) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        physics_sync_baseline_release(&t->physics_baselines[i]);
    }
}

/* Plays the slot's buffered peer voice that is due at now_ms. Played frames
 * only raise the peak counter; nothing reaches the level or a device. */
static void net_voice_play(CoreAppNetTransport *t, u32 slot, u64 now_ms, u32 max_pops) {
    BreakVoiceReceiver *receiver = t->voice_receivers[slot];
    if (!receiver) return;
    for (u32 n = 0u; n < max_pops; ++n) {
        BreakVoicePlayback playback;
        bool ready = false;
        if (break_voice_receiver_pop(receiver, now_ms, &playback, &ready) != BREAK_RUNTIME_OK ||
            !ready) {
            return;
        }
        if (playback.concealed) {
            t->stats.voice_frames_concealed++;
            continue;
        }
        t->stats.voice_frames_played++;
        for (u32 i = 0u; i < playback.sample_count; ++i) {
            i32 sample = playback.samples[i];
            u64 magnitude = (u64)(sample < 0 ? -sample : sample);
            if (magnitude > t->stats.voice_peak) t->stats.voice_peak = magnitude;
        }
    }
}

/* Tail flush: whatever the peer sent before it closed still plays, in
 * order, then the receiver's counts join the totals. Frames the capped
 * flush could not reach count as dropped, so received always equals played
 * plus what is counted dropped among accepted frames. Must run on the
 * thread that created the receiver (this transport's owner thread): the
 * receiver refuses stats and destroy from any other. */
static void net_voice_release(CoreAppNetTransport *t, u32 slot) {
    BreakVoiceReceiver *receiver = t->voice_receivers[slot];
    BreakVoiceReceiverStats stats;
    t->voice_rate_ready[slot] = false;
    if (!receiver) return;
    net_voice_play(t, slot, UINT64_MAX, CORE_APP_NET_VOICE_FLUSH_POPS);
    memset(&stats, 0, sizeof(stats));
    if (break_voice_receiver_stats(receiver, &stats) == BREAK_RUNTIME_OK) {
        t->stats.voice_frames_received += stats.accepted;
        t->stats.voice_frames_dropped +=
            stats.invalid + stats.duplicate + stats.stale + stats.overload;
        if (stats.accepted > stats.played) {
            t->stats.voice_frames_dropped += stats.accepted - stats.played;
        }
    }
    break_voice_receiver_destroy(receiver);
    t->voice_receivers[slot] = NULL;
}

static void net_voice_release_all(CoreAppNetTransport *t) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) net_voice_release(t, i);
}

static u64 net_aspect_clock(void *user) {
    (void)user;
    return time_microseconds() / 1000u;
}

static BreakRuntimeError net_aspect_send(void *user, u64 connection_id,
                                         const BreakReplicationFragment *fragment) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    BreakRuntimeError result = break_aspect_session_send(t->aspect_session, connection_id, fragment);
    if (result == BREAK_RUNTIME_OK) t->aspect_stats.sent_fragments++;
    return result;
}

static bool net_aspect_store_create(BreakAspectStore **out, bool combat,
                                    bool persistent_identity) {
    static const BreakAspectSchema schemas[] = {
        {1u, 1u, BREAK_ASPECT_U32, 4u},
        {2u, 1u, BREAK_ASPECT_U32, 4u},
        {3u, 1u, BREAK_ASPECT_F32, 4u},
        {4u, 1u, BREAK_ASPECT_F32, 4u},
        {5u, 1u, BREAK_ASPECT_F32, 4u},
        {6u, 1u, BREAK_ASPECT_U32, 4u},
    };
    BreakAspectStoreConfig config = {
        CORE_APP_ASPECT_STORE_OBJECTS, 16u, CORE_APP_ASPECT_PACKET_BYTES,
        persistent_identity};
    *out = NULL;
    if (break_aspect_store_create(&config, out) != BREAK_RUNTIME_OK) return false;
    for (u32 i = 0u; i < sizeof(schemas) / sizeof(schemas[0]); ++i) {
        if (break_aspect_schema_register(*out, &schemas[i]) != BREAK_RUNTIME_OK) return false;
    }
    if (combat) {
        static const BreakAspectSchema combat_schemas[] = {
            {7u, 1u, BREAK_ASPECT_I32, 4u},
            {8u, 1u, BREAK_ASPECT_U32, 4u},
        };
        for (u32 i = 0u; i < sizeof(combat_schemas) / sizeof(combat_schemas[0]); ++i) {
            if (break_aspect_schema_register(*out, &combat_schemas[i]) != BREAK_RUNTIME_OK) {
                return false;
            }
        }
    }
    return true;
}

static bool net_aspect_create(CoreAppNetTransport *t) {
    BreakAspectReplicationConfig replication_config;
    BreakAspectSessionConfig session_config;
    BreakReplicationObject desc;
    BreakOnlineHandle reserved;
    if (!net_aspect_store_create(&t->aspect_authoritative, t->combat, t->aspect_identity) ||
        !net_aspect_store_create(&t->aspect_inbound, t->combat, t->aspect_identity)) {
        return false;
    }
    t->aspect_index = break_spatial_index_create(16.0f);
    if (!t->aspect_index ||
        break_aspect_object_create(t->aspect_authoritative, &reserved) != BREAK_RUNTIME_OK ||
        reserved.index != 0u) {
        return false;
    }
    memset(&replication_config, 0, sizeof(replication_config));
    replication_config.max_connections = CORE_APP_NET_MAX_CONNECTIONS;
    replication_config.max_objects = CORE_APP_ASPECT_STORE_OBJECTS;
    replication_config.max_packet_bytes = CORE_APP_ASPECT_PACKET_BYTES;
    replication_config.max_fragments = CORE_APP_ASPECT_MAX_FRAGMENTS;
    replication_config.send = net_aspect_send;
    replication_config.send_user = t;
    if (break_aspect_replication_create(&replication_config, t->aspect_authoritative,
                                        t->aspect_index, &t->aspect_replication_state) !=
        BREAK_RUNTIME_OK) {
        return false;
    }
    memset(&desc, 0, sizeof(desc));
    desc.flags = BREAK_AOI_OBJECT_ALWAYS_RELEVANT;
    for (u32 i = 0u; i < CORE_APP_ASPECT_OBJECT_COUNT; ++i) {
        desc.priority = i;
        if (break_aspect_object_register(t->aspect_replication_state, &desc,
                                         &t->aspect_objects[i]) != BREAK_RUNTIME_OK ||
            t->aspect_objects[i].index != i + 1u || t->aspect_objects[i].generation != 1u ||
            break_aspect_object_adopt(t->aspect_inbound, t->aspect_objects[i]) !=
                BREAK_RUNTIME_OK) {
            return false;
        }
        if (t->aspect_identity &&
            (break_aspect_object_bind_identity(t->aspect_authoritative,
                                               t->aspect_objects[i], i + 1u) != BREAK_RUNTIME_OK ||
             break_aspect_object_bind_identity(t->aspect_inbound,
                                               t->aspect_objects[i], i + 1u) != BREAK_RUNTIME_OK)) {
            return false;
        }
    }
    memset(&session_config, 0, sizeof(session_config));
    session_config.store = t->aspect_inbound;
    session_config.bridge.reactor = t->reactor;
    session_config.bridge.max_connections = CORE_APP_NET_MAX_CONNECTIONS;
    session_config.bridge.stream_capacity = CORE_APP_ASPECT_STREAM_CAPACITY;
    session_config.bridge.max_pending_bytes_per_connection = CORE_APP_ASPECT_PENDING_BYTES;
    session_config.bridge.max_total_pending_bytes =
        CORE_APP_NET_MAX_CONNECTIONS * CORE_APP_ASPECT_PENDING_BYTES;
    session_config.bridge.max_metadata_bytes_per_connection =
        CORE_APP_ASPECT_METADATA_BYTES;
    session_config.bridge.max_total_metadata_bytes =
        CORE_APP_NET_MAX_CONNECTIONS * CORE_APP_ASPECT_METADATA_BYTES;
    session_config.bridge.max_fragment_bytes = CORE_APP_ASPECT_FRAGMENT_BYTES;
    session_config.bridge.max_fragment_count = CORE_APP_ASPECT_MAX_FRAGMENTS;
    session_config.bridge.completion_capacity = CORE_APP_ASPECT_COMPLETION_CAPACITY;
    session_config.bridge.max_completion_packet_bytes = CORE_APP_ASPECT_PACKET_BYTES;
    session_config.bridge.max_completion_queue_bytes =
        CORE_APP_ASPECT_COMPLETION_CAPACITY * CORE_APP_ASPECT_PACKET_BYTES;
    session_config.bridge.expiry_enabled = true;
    session_config.bridge.expiry_interval = CORE_APP_ASPECT_EXPIRY_INTERVAL_MS;
    session_config.bridge.expiry_max_idle = CORE_APP_ASPECT_EXPIRY_IDLE_MS;
    session_config.bridge.clock = net_aspect_clock;
    session_config.bridge.clock_user = t;
    t->aspect_session = break_aspect_session_create(&session_config);
    return t->aspect_session != NULL;
}

static void net_aspect_close(CoreAppNetTransport *t, u32 slot) {
    t->aspect_synced_level[slot] = 0u;
    t->aspect_csnp_level[slot] = 0u;
    if (t->aspect_open[slot]) {
        (void)break_aspect_replication_disconnect(t->aspect_replication_state, t->keys[slot]);
        (void)break_aspect_session_close(t->aspect_session, t->keys[slot]);
        t->aspect_open[slot] = false;
        t->aspect_stats.closed++;
    }
    break_aoi_result_clear(&t->aspect_aoi[slot]);
    break_aoi_scope_clear(&t->aspect_scopes[slot]);
}

static void net_aspect_close_all(CoreAppNetTransport *t) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) net_aspect_close(t, i);
}

static void net_aspect_destroy(CoreAppNetTransport *t) {
    net_aspect_close_all(t);
    break_aspect_replication_destroy(t->aspect_replication_state);
    break_aspect_session_destroy(t->aspect_session);
    break_spatial_index_destroy(t->aspect_index);
    break_aspect_store_destroy(t->aspect_inbound);
    break_aspect_store_destroy(t->aspect_authoritative);
    t->aspect_replication_state = NULL;
    t->aspect_session = NULL;
    t->aspect_index = NULL;
    t->aspect_inbound = NULL;
    t->aspect_authoritative = NULL;
    memset(t->aspect_objects, 0, sizeof(t->aspect_objects));
    memset(t->aspect_synced_level, 0, sizeof(t->aspect_synced_level));
    memset(t->aspect_csnp_level, 0, sizeof(t->aspect_csnp_level));
}

static void net_aspect_tick_drain(CoreAppNetTransport *t, u64 now_ms) {
    if (!t->aspect_session) return;
    (void)break_aspect_session_tick(t->aspect_session, now_ms);
    (void)break_aspect_session_drain(t->aspect_session, CORE_APP_ASPECT_DRAIN_BUDGET);
}

static bool net_aspect_update_object(CoreAppNetTransport *t, u32 index,
                                     const CoreAppSnapshotEntity *entity) {
    BreakOnlineHandle handle = t->aspect_objects[index];
    BreakReplicationObject object;
    if (break_aspect_replication_set_u32(t->aspect_replication_state, handle, 1u,
                                         entity->index) != BREAK_RUNTIME_OK ||
        break_aspect_replication_set_u32(t->aspect_replication_state, handle, 2u,
                                         entity->generation) != BREAK_RUNTIME_OK ||
        break_aspect_replication_set_f32(t->aspect_replication_state, handle, 3u,
                                         entity->x) != BREAK_RUNTIME_OK ||
        break_aspect_replication_set_f32(t->aspect_replication_state, handle, 4u,
                                         entity->y) != BREAK_RUNTIME_OK ||
        break_aspect_replication_set_f32(t->aspect_replication_state, handle, 5u,
                                         entity->z) != BREAK_RUNTIME_OK ||
        break_aspect_replication_set_u32(t->aspect_replication_state, handle, 6u,
                                         entity->flags) != BREAK_RUNTIME_OK) {
        return false;
    }
    memset(&object, 0, sizeof(object));
    object.entity_id = break_aspect_aoi_id(handle);
    object.position[0] = entity->x;
    object.position[1] = entity->y;
    object.position[2] = entity->z;
    object.flags = BREAK_AOI_OBJECT_ALWAYS_RELEVANT;
    object.priority = index;
    return break_spatial_index_insert(t->aspect_index, &object);
}

static void net_aspect_update(CoreAppNetTransport *t, const CoreAppSnapshotEntity *entities,
                              u32 entity_count) {
    if (!t->aspect_replication_state || !entities || entity_count != CORE_APP_ASPECT_OBJECT_COUNT)
        return;
    for (u32 i = 0u; i < CORE_APP_ASPECT_OBJECT_COUNT; ++i) {
        if (!net_aspect_update_object(t, i, &entities[i])) return;
    }
}

static bool net_aspect_open(CoreAppNetTransport *t, u32 slot, BreakConnectionKey key) {
    if (!t->aspect_replication) return true;
    if (!break_aspect_session_open(t->aspect_session, key)) return false;
    if (break_aspect_connection_open(t->aspect_replication_state, key,
                                     CORE_APP_ASPECT_BANDWIDTH_BUDGET,
                                     CORE_APP_ASPECT_FRAGMENT_BYTES) != BREAK_RUNTIME_OK) {
        (void)break_aspect_session_close(t->aspect_session, key);
        break_aoi_result_clear(&t->aspect_aoi[slot]);
        break_aoi_scope_clear(&t->aspect_scopes[slot]);
        return false;
    }
    t->aspect_open[slot] = true;
    t->aspect_stats.opened++;
    return true;
}

static bool net_world_on_control(BreakConnectionKey connection,
                                 const BreakNetOwnedMessage *message, void *user);

static BreakWorldSession *net_world_session_create(CoreAppNetTransport *t,
                                                   u64 level_generation) {
    BreakWorldSessionConfig config;
    memset(&config, 0, sizeof(config));
    config.schemas = t->world_schemas;
    config.protocol_version = 1u;
    config.level_generation = level_generation;
    config.bridge.reactor = t->reactor;
    config.bridge.max_connections = CORE_APP_NET_MAX_CONNECTIONS;
    config.bridge.stream_capacity = CORE_APP_WORLD_STREAM_CAPACITY;
    config.bridge.max_pending_bytes_per_connection = CORE_APP_WORLD_PENDING_BYTES;
    config.bridge.max_total_pending_bytes =
        CORE_APP_NET_MAX_CONNECTIONS * CORE_APP_WORLD_PENDING_BYTES;
    config.bridge.max_metadata_bytes_per_connection = CORE_APP_WORLD_PENDING_BYTES;
    config.bridge.max_total_metadata_bytes =
        CORE_APP_NET_MAX_CONNECTIONS * CORE_APP_WORLD_PENDING_BYTES;
    config.bridge.max_fragment_bytes = CORE_APP_WORLD_FRAGMENT_BYTES;
    config.bridge.max_fragment_count = CORE_APP_WORLD_MAX_FRAGMENTS;
    config.bridge.completion_capacity = CORE_APP_WORLD_COMPLETION_CAPACITY;
    config.bridge.max_completion_packet_bytes = CORE_APP_WORLD_PACKET_BYTES;
    config.bridge.max_completion_queue_bytes =
        CORE_APP_WORLD_COMPLETION_CAPACITY * CORE_APP_WORLD_PACKET_BYTES;
    config.bridge.expiry_enabled = true;
    config.bridge.expiry_interval = CORE_APP_ASPECT_EXPIRY_INTERVAL_MS;
    config.bridge.expiry_max_idle = CORE_APP_ASPECT_EXPIRY_IDLE_MS;
    config.bridge.clock = net_aspect_clock;
    config.bridge.clock_user = t;
    config.packet_byte_limit = CORE_APP_WORLD_PACKET_BYTES;
    config.identity_publisher = t->world_identity_publisher;
    return break_world_session_create(&config);
}

static bool net_world_register_handlers(CoreAppNetTransport *t) {
    return break_session_manager_set_message_handler(
               t->manager, BREAK_NET_MESSAGE_ID_WORLD_DELTA,
               break_replication_session_handle_message,
               break_world_session_bridge(t->world_session)) &&
           break_session_manager_set_message_handler(
               t->manager, BREAK_NET_MESSAGE_ID_WORLD_CONTROL,
               net_world_on_control, t);
}

static World *net_world_diagnostic_create(const CoreAppNetTransport *t) {
    World *diagnostic = world_create();
    if (!diagnostic) return NULL;
    for (ComponentType component = 1u; component <= 6u; ++component) {
        const BreakComponentSchema *schema = break_schema_lookup(t->world_schemas, component);
        if (!schema) {
            world_destroy(diagnostic);
            return NULL;
        }
        world_register_component(diagnostic, component, (u32)schema->size);
    }
    if (t->world_client_view) {
        world_register_component(diagnostic, 19u, (u32)sizeof(u32));
        world_register_component(diagnostic, 20u, (u32)sizeof(i32));
    }
    return diagnostic;
}

/* With --world-replication and --prediction together, each connection slot's
 * prediction body is also a World entity: 7 x (i32), 8 vx (i32), 9 flags
 * (u32, bit0 = the slot's prediction connection is open and authenticated),
 * 10 identity (u64, the AUTH v2 key_id of that connection, its 8 bytes
 * little-endian), 11 y (i32), 12 vy (i32), 17 z (i32), 18 vz (i32). The slot
 * entities follow the fixed objects in slot order and live as long as the
 * World, so a connection opening or closing only changes component values. In
 * an unfiltered view a delta therefore never creates or destroys a slot
 * entity; with --prediction-interest-radius a connection's filtered view
 * destroys a slot entity when it leaves the radius and creates it again at the
 * same id when it comes back. Only this mode registers 7..12 and 17..18, so
 * the schema hash of either option alone stays as it was. */
static bool net_world_create_prediction_slots(CoreAppNetTransport *t) {
    static const BreakComponentSchema schemas[] = {
        {7u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {8u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {9u, 1u, sizeof(u32), _Alignof(u32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {10u, 1u, sizeof(u64), _Alignof(u64),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {11u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {12u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {13u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {14u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {15u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {16u, 1u, sizeof(u32), _Alignof(u32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {17u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {18u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {19u, 1u, sizeof(u32), _Alignof(u32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {20u, 1u, sizeof(i32), _Alignof(i32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
    };
    const usize schema_count = sizeof(schemas) / sizeof(schemas[0]);
    for (u32 i = 0u; i < schema_count; ++i) {
        /* 19 and 20 are the client view, only with --world-client-view */
        if (!t->world_client_view && schemas[i].component_id >= 19u) continue;
        /* 13..16 belong to --level-users only; 17 and 18 are the prediction
         * body's z axis and are always present in the combined mode */
        if (!t->level_users && schemas[i].component_id >= 13u &&
            schemas[i].component_id <= 16u) {
            continue;
        }
        /* anonymous slots never carry the device key_id (component 10) */
        if (t->prediction_anonymous && schemas[i].component_id == 10u) continue;
        if (break_schema_register(t->world_schemas, &schemas[i]) != BREAK_SCHEMA_OK) return false;
        world_register_component(t->world_authoritative, schemas[i].component_id,
                                 (u32)schemas[i].size);
    }
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        Entity slot = world_create_entity(t->world_authoritative);
        if (slot.index != CORE_APP_WORLD_OBJECT_COUNT + 1u + i || slot.generation != 1u) {
            return false;
        }
        for (u32 component = 0u; component < schema_count; ++component) {
            if (!t->level_users && schemas[component].component_id >= 13u &&
                schemas[component].component_id <= 16u) {
                continue;
            }
            if (t->prediction_anonymous && schemas[component].component_id == 10u) continue;
            if (!t->world_client_view && schemas[component].component_id >= 19u) continue;
            if (!world_add_component(t->world_authoritative, slot,
                                     schemas[component].component_id)) {
                return false;
            }
        }
        t->world_prediction_slots[i] = slot;
    }
    BreakNetEntityMapConfig map_config = {CORE_APP_NET_MAX_CONNECTIONS, 1u};
    if (!break_net_entity_map_create(&map_config, &t->client_view_ids)) return false;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (break_net_entity_map_bind_new(t->client_view_ids, 1u, t->world_prediction_slots[i],
                                          &t->client_view_slot_ids[i]) != BREAK_NET_ENTITY_OK) {
            return false;
        }
    }
    t->world_prediction_slots_created = true;
    return true;
}

/* The client view is the only client-written value: any u32 is a yaw
 * (component 19); a pitch (component 20) must stay within the reference
 * standing limit, +-80 degrees in 1/65536 turns. The reference server does
 * not check the pitch; Break checks it because the merge is an input gate. */
static BreakWorldMergeVerdict net_client_view_validate(void *user,
                                                       BreakWorldMergeConnection connection,
                                                       BreakNetEntityId id,
                                                       ComponentType component,
                                                       const void *current, const void *proposed,
                                                       void *accepted, u32 size) {
    (void)user;
    (void)connection;
    (void)id;
    (void)current;
    (void)accepted;
    if (component == 19u && size == sizeof(u32)) return BREAK_WORLD_MERGE_ACCEPT;
    if (component == 20u && size == sizeof(i32)) {
        i32 pitch;
        memcpy(&pitch, proposed, sizeof(pitch));
        return pitch >= -CORE_APP_NET_VIEW_PITCH_LIMIT && pitch <= CORE_APP_NET_VIEW_PITCH_LIMIT
                   ? BREAK_WORLD_MERGE_ACCEPT
                   : BREAK_WORLD_MERGE_REJECT;
    }
    return BREAK_WORLD_MERGE_REJECT;
}

/* One persistent id per prediction slot entity, and the merge that grants a
 * connection its own slot (components 19 and 20 only). */
static bool net_client_view_create(CoreAppNetTransport *t) {
    BreakAuthorityMergeComponent components[2];
    BreakAuthorityMergeConfig config;
    if (!t->world_prediction_slots_created || !t->client_view_ids) return false;
    memset(components, 0, sizeof(components));
    components[0].component = 19u;
    components[0].validate = net_client_view_validate;
    components[1].component = 20u;
    components[1].validate = net_client_view_validate;
    memset(&config, 0, sizeof(config));
    config.authoritative = t->world_authoritative;
    config.ids = t->client_view_ids;
    config.authoritative_key = 1u;
    config.components = components;
    config.component_count = 2u;
    config.max_owned_per_connection = 1u;
    config.slot_count = CORE_APP_NET_MAX_CONNECTIONS;
    return break_authority_merge_create(&config, &t->client_view_merge) == BREAK_WORLD_MERGE_OK;
}

static void net_client_view_destroy(CoreAppNetTransport *t) {
    break_authority_merge_destroy(t->client_view_merge);
    t->client_view_merge = NULL;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (t->client_view_inbound_ids[i]) {
            break_net_entity_map_destroy(t->client_view_inbound_ids[i]);
            t->client_view_inbound_ids[i] = NULL;
        }
    }
    if (t->client_view_ids) break_net_entity_map_destroy(t->client_view_ids);
    t->client_view_ids = NULL;
    memset(t->client_view_slot_ids, 0, sizeof(t->client_view_slot_ids));
}

/* A slot's World opened: grant its own slot and give it a fresh inbound id
 * map (the peer's entities are its own, so the map belongs to the slot). */
static void net_client_view_open(CoreAppNetTransport *t, u32 slot) {
    BreakNetEntityMapConfig map_config = {CORE_APP_NET_MAX_CONNECTIONS, 1u};
    memset(&t->client_views[slot], 0, sizeof(t->client_views[slot]));
    if (!t->client_view_merge) return;
    if (t->client_view_inbound_ids[slot]) break_net_entity_map_destroy(t->client_view_inbound_ids[slot]);
    t->client_view_inbound_ids[slot] = NULL;
    if (!break_net_entity_map_create(&map_config, &t->client_view_inbound_ids[slot])) return;
    /* A peer rebuilds the World it received, so its full or delta keeps the
     * server's entity handles: slot i is the same handle on both sides. */
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        (void)break_net_entity_map_adopt(t->client_view_inbound_ids[slot],
                                         t->client_view_slot_ids[i], 1u,
                                         t->world_prediction_slots[i]);
    }
    (void)break_authority_merge_open(t->client_view_merge, slot, &t->client_view_slot_ids[slot],
                                     1u);
}

static void net_client_view_close(CoreAppNetTransport *t, u32 slot) {
    memset(&t->client_views[slot], 0, sizeof(t->client_views[slot]));
    if (!t->client_view_merge) return;
    (void)break_authority_merge_close(t->client_view_merge, slot);
    if (t->client_view_inbound_ids[slot]) break_net_entity_map_destroy(t->client_view_inbound_ids[slot]);
    t->client_view_inbound_ids[slot] = NULL;
}

/* A level rebaseline re-grants every open slot its own entity. An open
 * replaces the slot's previous grant, so nothing from the old level stays,
 * and a closed slot already holds none. */
static void net_client_view_rebaseline(CoreAppNetTransport *t) {
    memset(t->client_views, 0, sizeof(t->client_views));
    if (!t->client_view_merge) return;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (t->world_open[i] &&
            break_authority_merge_open(t->client_view_merge, i, &t->client_view_slot_ids[i], 1u) ==
                BREAK_WORLD_MERGE_OK) {
            t->world_stats.client_view_regranted++;
        }
    }
}

/* After the slot's drain actually applied at least one fresh packet. */
static void net_client_view_apply(CoreAppNetTransport *t, u32 slot) {
    BreakWorldMergeReport report;
    BreakWorldMergeResult result;
    if (!t->client_view_merge || !t->world_diagnostics[slot] || !t->client_view_inbound_ids[slot]) {
        return;
    }
    result = break_authority_merge_apply(t->client_view_merge, slot, t->world_diagnostics[slot],
                                         t->client_view_inbound_ids[slot], 1u, &report);
    if (result == BREAK_WORLD_MERGE_OK &&
        (report.written != 0u ||
         (report.entities == 1u && report.skipped == 0u && report.written == 0u &&
          report.unchanged + report.kept == 2u))) {
        CoreAppNetClientViewSnapshot staged;
        CoreAppNetClientViewSnapshot snapshot;
        const u32 *yaw;
        const i32 *pitch;
        const f64 scale = 6.28318530717958647692 / 65536.0;
        char line[256];
        t->world_stats.client_view_merged++;
        memset(&staged, 0, sizeof(staged));
        yaw = (const u32 *)world_get_component(
            t->world_authoritative, t->world_prediction_slots[slot], 19u);
        pitch = (const i32 *)world_get_component(
            t->world_authoritative, t->world_prediction_slots[slot], 20u);
        if (!yaw || !pitch) {
            memset(&t->client_views[slot], 0, sizeof(t->client_views[slot]));
            return;
        }
        staged.slot = slot;
        staged.session_id = (u64)t->session_ids[slot];
        staged.level_generation = t->world_level_generation;
        staged.yaw = *yaw;
        staged.pitch = *pitch;
        {
            const f64 yaw_radians = (f64)(staged.yaw & 0xffffu) * scale;
            const f64 pitch_radians = (f64)staged.pitch * scale;
            staged.direction[0] = (f32)(sin(yaw_radians) * cos(pitch_radians));
            staged.direction[1] = (f32)sin(pitch_radians);
            staged.direction[2] = (f32)(cos(yaw_radians) * cos(pitch_radians));
        }
        staged.valid = true;
        t->client_views[slot] = staged;
        if (core_app_net_transport_client_view_snapshot(t, slot, &snapshot) == BREAK_RUNTIME_OK &&
            snapshot.valid) {
            snprintf(line, sizeof(line),
                     "COREAPPTRACE version=1 event=network_authoritative_view slot=%u "
                     "session=%" PRIu64 " level=%" PRIu64 " yaw=%u pitch=%d "
                     "direction=%.6f,%.6f,%.6f\n",
                     (unsigned)snapshot.slot, snapshot.session_id, snapshot.level_generation,
                     (unsigned)snapshot.yaw, (int)snapshot.pitch,
                     (double)snapshot.direction[0], (double)snapshot.direction[1],
                     (double)snapshot.direction[2]);
            net_trace(t, line);
        }
    } else if (result == BREAK_WORLD_MERGE_REJECTED) {
        t->world_stats.client_view_rejected++;
        t->world_force_full[slot] = true;
    }
}

BreakRuntimeError core_app_net_transport_client_view_snapshot(
    const CoreAppNetTransport *transport, u32 slot,
    CoreAppNetClientViewSnapshot *out) {
    CoreAppNetClientViewSnapshot snapshot;
    if (out) memset(out, 0, sizeof(*out));
    if (!transport || !out || slot >= CORE_APP_NET_MAX_CONNECTIONS) return BREAK_RUNTIME_INVALID;
    snapshot = transport->client_views[slot];
    if (!snapshot.valid || !transport->world_open[slot] || snapshot.session_id == 0u ||
        snapshot.session_id != (u64)transport->session_ids[slot] ||
        snapshot.level_generation != transport->world_level_generation) {
        return BREAK_RUNTIME_OK;
    }
    *out = snapshot;
    return BREAK_RUNTIME_OK;
}

static bool net_world_identity_create(CoreAppNetTransport *t) {
    BreakNetEntityMapConfig config = {
        CORE_APP_WORLD_OBJECT_COUNT + CORE_APP_NET_MAX_CONNECTIONS, 1u
    };
    if (!t->world_identity) return true;
    if (!break_net_entity_map_create(&config, &t->world_identity_publisher)) return false;
    for (u32 i = 0u; i < CORE_APP_WORLD_OBJECT_COUNT; ++i) {
        if (break_net_entity_map_adopt(t->world_identity_publisher, i + 1u, 1u,
                                       t->world_objects[i]) != BREAK_NET_ENTITY_OK) {
            return false;
        }
    }
    if (t->world_prediction_slots_created) {
        for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
            if (break_net_entity_map_adopt(t->world_identity_publisher,
                                           CORE_APP_WORLD_OBJECT_COUNT + i + 1u, 1u,
                                           t->world_prediction_slots[i]) != BREAK_NET_ENTITY_OK) {
                return false;
            }
        }
    }
    return true;
}

static bool net_world_create(CoreAppNetTransport *t) {
    static const BreakComponentSchema schemas[] = {
        {1u, 1u, sizeof(u32), _Alignof(u32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {2u, 1u, sizeof(u32), _Alignof(u32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {3u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {4u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {5u, 1u, sizeof(f32), _Alignof(f32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
        {6u, 1u, sizeof(u32), _Alignof(u32),
         BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES, NULL, NULL},
    };
    t->world_schemas = break_schema_registry_create();
    t->world_authoritative = world_create();
    if (!t->world_schemas || !t->world_authoritative) return false;
    for (u32 i = 0u; i < sizeof(schemas) / sizeof(schemas[0]); ++i) {
        if (break_schema_register(t->world_schemas, &schemas[i]) != BREAK_SCHEMA_OK) return false;
        world_register_component(t->world_authoritative, schemas[i].component_id,
                                 (u32)schemas[i].size);
    }
    for (u32 i = 0u; i < CORE_APP_WORLD_OBJECT_COUNT; ++i) {
        t->world_objects[i] = world_create_entity(t->world_authoritative);
        if (t->world_objects[i].index != i + 1u || t->world_objects[i].generation != 1u) {
            return false;
        }
    }
    if (t->prediction && t->world_replication && !net_world_create_prediction_slots(t)) {
        return false;
    }
    if (t->world_client_view && !net_client_view_create(t)) return false;
    if (!net_world_identity_create(t)) return false;
    t->world_session = net_world_session_create(t, 0u);
    if (!t->world_session) return false;
    {
        BreakWorldSnapshotPublicationConfig config;
        memset(&config, 0, sizeof(config));
        config.schema_hash = break_schema_hash(t->world_schemas);
        t->world_publication = break_world_snapshot_publication_create(&config);
    }
    if (t->world_reliable) {
        BreakWorldSnapshotLogConfig config;
        memset(&config, 0, sizeof(config));
        config.schema_hash = break_schema_hash(t->world_schemas);
        config.capacity = CORE_APP_NET_WORLD_LOG_CAPACITY;
        config.max_readers = CORE_APP_NET_MAX_CONNECTIONS;
        config.evict_slow_readers = true; /* a stalled peer must not stop the others */
        t->world_log = break_world_snapshot_log_create(&config);
        if (!t->world_log) return false;
    }
    return t->world_publication != NULL;
}

static int net_slot_find(const CoreAppNetTransport *t, BreakConnectionKey key);

/* Slot entities are CORE_APP_WORLD_OBJECT_COUNT + 1 + slot (generation 1). */
static bool net_world_prediction_slot_of(Entity entity, u32 *out_slot) {
    if (entity.index <= CORE_APP_WORLD_OBJECT_COUNT ||
        entity.index > CORE_APP_WORLD_OBJECT_COUNT + CORE_APP_NET_MAX_CONNECTIONS) {
        return false;
    }
    *out_slot = entity.index - CORE_APP_WORLD_OBJECT_COUNT - 1u;
    return true;
}

/* Components 7 (x), 11 (y), 17 (z) and 9 (flags bit0 = occupied) of `entity` in
 * `snapshot`; a missing position component reads as 0 and missing flags as
 * unoccupied. */
static void net_world_prediction_read(const BreakWorldSnapshot *snapshot, Entity entity,
                                      i32 out_position[3], bool *out_occupied) {
    static const ComponentType axes[3] = {7u, 11u, 17u};
    const void *bytes = NULL;
    usize size = 0u;
    u32 flags = 0u;
    *out_occupied = false;
    for (u32 axis = 0u; axis < 3u; ++axis) {
        out_position[axis] = 0;
        if (break_world_snapshot_component_bytes(snapshot, entity, axes[axis], &bytes, &size) &&
            size == sizeof(out_position[axis])) {
            memcpy(&out_position[axis], bytes, sizeof(out_position[axis]));
        }
    }
    if (break_world_snapshot_component_bytes(snapshot, entity, 9u, &bytes, &size) &&
        size == sizeof(flags)) {
        memcpy(&flags, bytes, sizeof(flags));
    }
    *out_occupied = (flags & 1u) != 0u;
}

/* publish_keep of the Runtime publication and reliable log paths with
 * --prediction-interest-radius. It reads only `snapshot`: the viewer's own
 * position and occupancy are captured from it on the first slot entity of
 * the pass, so the view never depends on live transport state. The adapter
 * resolves the context through publish_keep_user_for before every pass, so
 * each epoch latches the viewer afresh. */
/* Components 13 (x), 15 (z) and 16 (flags) of `entity`: the level user
 * position and whether it is live. Missing components read as not live. */
static void net_world_prediction_read_level(const BreakWorldSnapshot *snapshot, Entity entity,
                                            f32 *out_x, f32 *out_z, bool *out_live) {
    const void *bytes = NULL;
    usize size = 0u;
    u32 flags = 0u;
    *out_x = 0.0f;
    *out_z = 0.0f;
    *out_live = false;
    if (break_world_snapshot_component_bytes(snapshot, entity, 13u, &bytes, &size) &&
        size == sizeof(*out_x)) {
        memcpy(out_x, bytes, sizeof(*out_x));
    }
    if (break_world_snapshot_component_bytes(snapshot, entity, 15u, &bytes, &size) &&
        size == sizeof(*out_z)) {
        memcpy(out_z, bytes, sizeof(*out_z));
    }
    if (break_world_snapshot_component_bytes(snapshot, entity, 16u, &bytes, &size) &&
        size == sizeof(flags)) {
        memcpy(&flags, bytes, sizeof(flags));
    }
    *out_live = (flags & 1u) != 0u;
}

static bool net_world_prediction_keep(void *user, const BreakWorldSnapshot *snapshot,
                                      Entity entity) {
    CoreAppNetPredictionInterest *interest = (CoreAppNetPredictionInterest *)user;
    u32 other_slot = 0u;
    i32 other_position[3] = {0, 0, 0};
    bool other_occupied = false;
    if (interest && !interest->captured) {
        const Entity viewer = {CORE_APP_WORLD_OBJECT_COUNT + 1u + interest->slot, 1u};
        net_world_prediction_read(snapshot, viewer, interest->position, &interest->occupied);
        net_world_prediction_read_level(snapshot, viewer, &interest->level_x, &interest->level_z,
                                        &interest->level_live);
        {
            const void *bytes = NULL;
            usize size = 0u;
            if (break_world_snapshot_component_bytes(snapshot, viewer, 10u, &bytes, &size) &&
                size == sizeof(interest->identity)) {
                memcpy(&interest->identity, bytes, sizeof(interest->identity));
            }
        }
        interest->captured = true;
    }
    if (!net_world_prediction_slot_of(entity, &other_slot)) {
        /* the fixed diagnostic objects are always published unless
         * --interest-cull-fixed-objects applies the same physical radius */
        if (interest && interest->cull_fixed && interest->has_slot &&
            entity.index <= CORE_APP_WORLD_OBJECT_COUNT) {
            const void *bytes = NULL;
            usize size = 0u;
            f32 x = 0.0f;
            f32 z = 0.0f;
            f64 dx;
            f64 dz;
            if (break_world_snapshot_component_bytes(snapshot, entity, 3u, &bytes, &size) &&
                size == sizeof(x)) {
                memcpy(&x, bytes, sizeof(x));
            }
            if (break_world_snapshot_component_bytes(snapshot, entity, 5u, &bytes, &size) &&
                size == sizeof(z)) {
                memcpy(&z, bytes, sizeof(z));
            }
            if (!interest->level_live) return false;
            dx = (f64)x - (f64)interest->level_x;
            dz = (f64)z - (f64)interest->level_z;
            return dx * dx + dz * dz <=
                   (f64)interest->level_radius * (f64)interest->level_radius;
        }
        return true;
    }
    if (!interest || !interest->has_slot) return false;
    net_world_prediction_read(snapshot, entity, other_position, &other_occupied);
    /* a zero integer radius disables that rule, so a physical-only
     * configuration does not collapse to distance zero */
    if (interest->radius != 0u &&
        !core_app_prediction_slot_in_interest(interest->slot, interest->position,
                                              interest->occupied, other_slot, other_position,
                                              other_occupied, interest->radius)) {
        return false;
    }
    if (interest->same_group && other_slot != interest->slot) {
        const void *bytes = NULL;
        usize size = 0u;
        u64 other_identity = 0u;
        if (!break_world_snapshot_component_bytes(snapshot, entity, 10u, &bytes, &size) ||
            size != sizeof(other_identity)) {
            return false;
        }
        memcpy(&other_identity, bytes, sizeof(other_identity));
        if (other_identity == 0u || interest->identity == 0u) return false;
        /* group id: the first four bytes of the key_id (low u32, LE) */
        if ((other_identity & 0xffffffffu) != (interest->identity & 0xffffffffu)) return false;
    }
    if (interest->level_radius != 0u && other_slot != interest->slot) {
        f32 other_x = 0.0f;
        f32 other_z = 0.0f;
        bool other_live = false;
        f64 dx;
        f64 dz;
        net_world_prediction_read_level(snapshot, entity, &other_x, &other_z, &other_live);
        if (!interest->level_live || !other_live) return false;
        dx = (f64)other_x - (f64)interest->level_x;
        dz = (f64)other_z - (f64)interest->level_z;
        if (!(dx * dx + dz * dz <=
              (f64)interest->level_radius * (f64)interest->level_radius)) {
            return false;
        }
    }
    return break_net_entity_scope_keep(&interest->scope, snapshot, entity);
}

static bool net_world_prediction_keep_component(
    void *user, const BreakWorldSnapshot *snapshot, Entity entity,
    ComponentType component) {
    CoreAppNetPredictionInterest *interest = (CoreAppNetPredictionInterest *)user;
    u32 other_slot = 0u;
    (void)snapshot;
    if (component != 10u) return true;
    if (!interest || !interest->has_slot) return false;
    if (!net_world_prediction_slot_of(entity, &other_slot)) return false;
    return other_slot == interest->slot;
}

/* publish_keep_user_for: the fixed per-slot context of `connection_key`, or
 * one that keeps only the fixed objects when the key holds no slot. */
static void *net_world_prediction_keep_user(void *ctx, u64 connection_key) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)ctx;
    int slot = net_slot_find(t, connection_key);
    CoreAppNetPredictionInterest *interest =
        slot >= 0 ? &t->prediction_interest[slot] : &t->prediction_interest_unslotted;
    memset(interest, 0, sizeof(*interest));
    interest->radius = t->prediction_interest_radius;
    interest->level_radius = t->level_user_interest_radius;
    interest->cull_fixed = t->interest_cull_fixed_objects;
    interest->same_group = t->prediction_interest_same_group;
    interest->identity_self_only = t->prediction_identity_self_only;
    interest->has_slot = slot >= 0;
    interest->slot = slot >= 0 ? (u32)slot : 0u;
    interest->scope.map = t->client_view_ids;
    interest->scope.world_key = 1u;
    interest->scope.ids = t->client_view_slot_ids;
    interest->scope.count = CORE_APP_NET_MAX_CONNECTIONS;
    return interest;
}

static void net_world_adapter_on_destroy(void *user_data) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user_data;
    if (t) {
        t->world_adapter = NULL;
        t->world_coordinator = NULL;
        t->world_adapter_abandoned = false;
    }
}

BreakRuntimeError core_app_net_transport_world_adapter_register(
    CoreAppNetTransport *transport, BreakRuntimeBus *bus,
    BreakRuntimeCoordinator *coordinator) {
    BreakRuntimeWorldSessionConfig config;
    BreakRuntimeWorldSessionLifecycle lifecycle;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeError result;
    if (!transport) return BREAK_RUNTIME_INVALID;
    if (!transport->world_replication) return BREAK_RUNTIME_OK;
    if (!bus || !coordinator || !transport->world_session) return BREAK_RUNTIME_INVALID;
    if (break_runtime_coordinator_state(coordinator) != BREAK_RUNTIME_CREATED ||
        transport->world_adapter) {
        return BREAK_RUNTIME_REJECTED;
    }
    memset(&config, 0, sizeof(config));
    config.session = transport->world_session;
    config.bus = bus;
    config.subscriber_name = "core_app.world";
    config.max_connections = CORE_APP_NET_MAX_CONNECTIONS;
    config.publish_requires_ready = true;
    if (transport->world_reliable) {
        config.log = transport->world_log;
        config.publish_log_max_unacked = CORE_APP_NET_WORLD_RELIABLE_IN_FLIGHT;
        config.publish_connection_budget = 64u;
    } else {
        config.publication = transport->world_publication;
        config.publish_waits_for_ack = true;
    }
    if (transport->prediction_interest_radius != 0u ||
        transport->level_user_interest_radius != 0u ||
        transport->prediction_interest_same_group || transport->prediction_identity_self_only) {
        config.publish_keep = net_world_prediction_keep;
        config.publish_keep_user_for = net_world_prediction_keep_user;
        config.publish_keep_ctx = transport;
    }
    if (transport->prediction_identity_self_only) {
        config.publish_keep_component = net_world_prediction_keep_component;
    }
    adapter = break_runtime_world_session_create(&config);
    if (!adapter) return BREAK_RUNTIME_OOM;
    memset(&lifecycle, 0, sizeof(lifecycle));
    lifecycle.drain_budget = 256u;
    lifecycle.user_data = transport;
    lifecycle.on_destroy = net_world_adapter_on_destroy;
    result = break_runtime_world_session_register_subsystem(adapter, coordinator, &lifecycle);
    if (result != BREAK_RUNTIME_OK) {
        (void)break_runtime_world_session_destroy(adapter);
        return result;
    }
    transport->world_adapter = adapter;
    transport->world_coordinator = coordinator;
    transport->world_adapter_abandoned = false;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeWorldSession *core_app_net_transport_world_adapter(
    CoreAppNetTransport *transport) {
    return transport ? transport->world_adapter : NULL;
}

BreakWorldSnapshotPublication *core_app_net_transport_world_publication(
    const CoreAppNetTransport *transport) {
    return transport ? transport->world_publication : NULL;
}

BreakRuntimeError core_app_net_transport_world_submit(
    CoreAppNetTransport *transport,
    const BreakRuntimeWorldCommand *command, u64 correlation_id) {
    if (!transport) return BREAK_RUNTIME_INVALID;
    return break_runtime_world_session_submit(transport->world_adapter, command, correlation_id);
}

/* The Session level is the confirmed one. Any drain can apply a queued
 * REBASELINE, so the transport copies the level back whenever the Session is
 * ahead; one counted rebaseline per observed advance. A Session that is behind
 * (or equal) is left alone: the level never goes back. */
static void net_world_sync_level(CoreAppNetTransport *t) {
    u64 confirmed;
    if (!t->world_replication || !t->world_level_initialized || !t->world_session) return;
    confirmed = break_world_session_level_generation(t->world_session);
    if (confirmed > t->world_level_generation) {
        t->world_level_generation = confirmed;
        t->world_stats.level_rebaselines++;
        net_client_view_rebaseline(t);
    }
}

static BreakRuntimeError net_world_adapter_drain(CoreAppNetTransport *t) {
    BreakRuntimeError result;
    if (!t->world_adapter) return BREAK_RUNTIME_INVALID;
    result = break_runtime_world_session_drain(t->world_adapter, 256u, NULL);
    net_world_sync_level(t);
    return result;
}

typedef enum CoreAppNetWorldTransitionResult {
    NET_WORLD_TRANSITION_REJECTED = -1,
    NET_WORLD_TRANSITION_PENDING = 0,
    NET_WORLD_TRANSITION_OK = 1
} CoreAppNetWorldTransitionResult;

static void net_world_clear_control_state(CoreAppNetTransport *t, u32 slot) {
    t->world_control_pending[slot] = false;
    t->world_control_submitted[slot] = false;
    t->world_control_correlations[slot] = 0u;
    t->world_force_full[slot] = false;
    memset(&t->world_controls[slot], 0, sizeof(t->world_controls[slot]));
}

static bool net_world_key_owned_elsewhere(const CoreAppNetTransport *t, u32 slot,
                                          BreakConnectionKey key) {
    if (key == 0u) return false;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (i != slot && t->world_transition_keys[i] == key) return true;
    }
    return false;
}

static void net_world_finish_transition(CoreAppNetTransport *t, u32 slot) {
    if (!t->world_open[slot] || t->keys[slot] != 0u) {
        t->world_transition_keys[slot] = 0u;
    }
    t->world_open_previous_epochs[slot] = 0u;
}

static void net_release_slot(CoreAppNetTransport *t, u32 slot, bool close_connection);
static void net_prediction_close(CoreAppNetTransport *t, u32 slot);
static bool net_combat_open_slot(CoreAppNetTransport *t, u32 slot);

static void net_world_reject_admission(CoreAppNetTransport *t, u32 slot) {
    if (!t->world_admission_pending[slot]) return;
    t->world_admission_pending[slot] = false;
    t->stats.refused++;
    net_release_slot(t, slot, true);
}

static CoreAppNetWorldTransitionResult net_world_reconcile_slot(CoreAppNetTransport *t,
                                                                 u32 slot) {
    if (!t->world_adapter) return NET_WORLD_TRANSITION_REJECTED;
    for (u32 round = 0u; round < 2u; ++round) {
        BreakRuntimeWorldCommand command;
        BreakRuntimeError result;
        u64 epoch = 0u;
        u32 completed_kind;
        if (t->world_transition_kind[slot] == 0u) {
            if (t->world_desired_open[slot] == t->world_open[slot]) {
                net_world_finish_transition(t, slot);
                return NET_WORLD_TRANSITION_OK;
            }
            if (t->world_desired_open[slot] && t->world_transition_keys[slot] == 0u &&
                net_world_key_owned_elsewhere(t, slot, t->keys[slot])) {
                return NET_WORLD_TRANSITION_PENDING;
            }
            if (t->world_transition_keys[slot] == 0u) {
                t->world_transition_keys[slot] = t->keys[slot];
            }
            /* A queued REBASELINE ahead of this command would advance the Session
             * level before an OPEN/CLOSE stamped with the old level is applied,
             * making it STALE. Flush that queued work and resync the level first
             * so the command carries the Session's confirmed generation. */
            if (break_runtime_world_session_pending(t->world_adapter) != 0u) {
                (void)net_world_adapter_drain(t);
            }
            memset(&command, 0, sizeof(command));
            command.kind = t->world_desired_open[slot]
                               ? BREAK_RUNTIME_WORLD_COMMAND_OPEN
                               : BREAK_RUNTIME_WORLD_COMMAND_CLOSE;
            command.connection_key = t->world_transition_keys[slot];
            command.connection_epoch = t->world_desired_open[slot]
                                           ? 0u
                                           : t->world_connection_epochs[slot];
            command.level_generation = t->world_level_generation;
            t->world_open_previous_epochs[slot] = 0u;
            if (command.kind == BREAK_RUNTIME_WORLD_COMMAND_OPEN) {
                (void)break_runtime_world_session_connection_epoch(
                    t->world_adapter, command.connection_key,
                    &t->world_open_previous_epochs[slot]);
            }
            result = core_app_net_transport_world_submit(t, &command, 0u);
            if (result != BREAK_RUNTIME_OK) {
                t->world_desired_open[slot] = t->world_open[slot];
                net_world_finish_transition(t, slot);
                world_destroy(t->world_pending_diagnostics[slot]);
                t->world_pending_diagnostics[slot] = NULL;
                if (!t->world_open[slot]) net_world_reject_admission(t, slot);
                return NET_WORLD_TRANSITION_REJECTED;
            }
            t->world_transition_kind[slot] = command.kind;
        }
        (void)net_world_adapter_drain(t);
        if (break_runtime_world_session_pending(t->world_adapter) != 0u) {
            return NET_WORLD_TRANSITION_PENDING;
        }
        completed_kind = t->world_transition_kind[slot];
        t->world_transition_kind[slot] = 0u;
        if (completed_kind == BREAK_RUNTIME_WORLD_COMMAND_OPEN) {
            if (break_runtime_world_session_connection_epoch(t->world_adapter, t->world_transition_keys[slot],
                                                             &epoch) &&
                epoch != 0u && epoch != t->world_open_previous_epochs[slot]) {
                t->world_open[slot] = true;
                t->world_connection_epochs[slot] = epoch;
                t->world_diagnostics[slot] = t->world_pending_diagnostics[slot];
                t->world_pending_diagnostics[slot] = NULL;
                t->world_stats.opened++;
                net_client_view_open(t, slot);
                if (t->world_admission_pending[slot]) {
                    t->world_admission_pending[slot] = false;
                    if (t->world_desired_open[slot]) t->stats.opened++;
                }
                continue;
            }
            t->world_open[slot] = false;
            t->world_connection_epochs[slot] = 0u;
            t->world_desired_open[slot] = false;
            net_world_finish_transition(t, slot);
            world_destroy(t->world_pending_diagnostics[slot]);
            t->world_pending_diagnostics[slot] = NULL;
            net_world_reject_admission(t, slot);
            return NET_WORLD_TRANSITION_REJECTED;
        }
        if (!break_runtime_world_session_connection_epoch(t->world_adapter, t->world_transition_keys[slot],
                                                          &epoch)) {
            t->world_open[slot] = false;
            t->world_connection_epochs[slot] = 0u;
            t->world_stats.closed++;
            net_client_view_close(t, slot);
            world_destroy(t->world_diagnostics[slot]);
            t->world_diagnostics[slot] = NULL;
            net_world_clear_control_state(t, slot);
            continue;
        }
        t->world_desired_open[slot] = true;
        net_world_finish_transition(t, slot);
        world_destroy(t->world_pending_diagnostics[slot]);
        t->world_pending_diagnostics[slot] = NULL;
        return NET_WORLD_TRANSITION_REJECTED;
    }
    if (t->world_desired_open[slot] == t->world_open[slot] &&
        t->world_transition_kind[slot] == 0u) {
        net_world_finish_transition(t, slot);
        return NET_WORLD_TRANSITION_OK;
    }
    return NET_WORLD_TRANSITION_PENDING;
}

static bool net_world_initialize_level(CoreAppNetTransport *t, u64 level_generation) {
    if (!t->world_replication || t->world_level_initialized) return true;
    if (level_generation > break_world_session_level_generation(t->world_session) &&
        !break_world_session_rebaseline(t->world_session, level_generation)) {
        return false;
    }
    t->world_level_generation = level_generation;
    t->world_level_initialized = true;
    return true;
}

/* The core may reload into a higher level after ticks have started. Rebaseline
 * through the adapter so its publish request/continuation/cursor and the Session
 * streams move together; the Session then forces a fresh full for every open
 * connection. A lower or equal generation is ignored (no going back). The level
 * only advances once the Session confirms the new generation, and that is read
 * back by net_world_sync_level after every drain: a submit that overloads queues
 * nothing and is retried next tick, while a queued command that a later drain
 * completes is picked up by the sync rather than resubmitted. */
static void net_world_advance_level(CoreAppNetTransport *t, u64 level_generation) {
    if (!t->world_replication || !t->world_level_initialized) return;
    net_world_sync_level(t);
    if (level_generation <= t->world_level_generation) return;
    if (break_world_session_level_generation(t->world_session) < level_generation) {
        if (!t->world_adapter) {
            (void)break_world_session_rebaseline(t->world_session, level_generation);
            net_world_sync_level(t);
        } else {
            BreakRuntimeWorldCommand command;
            BreakRuntimeError result;
            memset(&command, 0, sizeof(command));
            command.kind = BREAK_RUNTIME_WORLD_COMMAND_REBASELINE;
            command.level_generation = level_generation;
            result = core_app_net_transport_world_submit(t, &command, 0u);
            if (result == BREAK_RUNTIME_OVERLOAD) return;
            if (result == BREAK_RUNTIME_OK &&
                net_world_adapter_drain(t) == BREAK_RUNTIME_OVERLOAD) {
                return;
            }
        }
    }
    if (t->world_level_generation < level_generation) t->world_stats.terminal_errors++;
}

static void net_world_close(CoreAppNetTransport *t, u32 slot) {
    t->world_desired_open[slot] = false;
    world_destroy(t->world_pending_diagnostics[slot]);
    t->world_pending_diagnostics[slot] = NULL;
    if (t->world_adapter) {
        (void)net_world_reconcile_slot(t, slot);
        if (t->world_open[slot] || t->world_transition_kind[slot] != 0u) return;
    } else {
        t->world_transition_kind[slot] = 0u;
        t->world_transition_keys[slot] = 0u;
        t->world_open_previous_epochs[slot] = 0u;
        if (t->world_open[slot]) {
            t->world_open[slot] = false;
            t->world_connection_epochs[slot] = 0u;
            t->world_stats.closed++;
        }
    }
    t->world_admission_pending[slot] = false;
    net_client_view_close(t, slot);
    world_destroy(t->world_diagnostics[slot]);
    t->world_diagnostics[slot] = NULL;
    net_world_clear_control_state(t, slot);
}

/* Records a slot's authenticated identity in the directory before the live
 * key_id is cleared. Slots that never authenticated keep their old entry. */
static void net_slot_record_identity(CoreAppNetTransport *t, u32 slot) {
    bool nonzero = false;
    for (u32 b = 0u; b < 8u; ++b) nonzero = nonzero || t->slot_key_ids[slot][b] != 0u;
    if (!t->identity_remote && nonzero) {
        memcpy(t->identity_directory[slot], t->slot_key_ids[slot],
               sizeof(t->identity_directory[slot]));
    }
    memset(t->slot_key_ids[slot], 0, sizeof(t->slot_key_ids[slot]));
}

static void net_release_slot(CoreAppNetTransport *t, u32 slot, bool close_connection) {
    core_app_identity_remote_cancel(t->identity_remote, t->slot_key_ids[slot],
                                    t->session_ids[slot]);
    net_voice_release(t, slot);
    core_app_combat_close(t->combat_runtime, t->keys[slot]);
    t->combat_keys[slot] = 0u;
    net_aspect_close(t, slot);
    net_prediction_close(t, slot);
    net_world_close(t, slot);
    if (close_connection) {
        (void)break_session_manager_close(t->manager, t->keys[slot], 0u);
        (void)break_net_reactor_close(t->reactor, t->keys[slot]);
    }
    t->keys[slot] = 0u;
    t->authenticated[slot] = false;
    t->welcomed[slot] = false;
    t->aspect_initial_csnp_sent[slot] = false;
    t->aspect_csnp_level[slot] = 0u;
    t->closing[slot] = false;
    t->session_ids[slot] = 0u;
    t->identity_shared_pending[slot] = false;
    t->identity_shared_candidate[slot] = 0u;
    t->reclaim_pending[slot] = false;
    net_prediction_reset_character(t, slot);
    memset(&t->level_user_states[slot], 0, sizeof(t->level_user_states[slot]));
    net_slot_record_identity(t, slot);
    t->voice_mute_count[slot] = 0u;
    t->correction_pending[slot] = false;
    physics_sync_baseline_release(&t->physics_baselines[slot]);
    t->clock_probe_pending[slot] = false;
}

static void net_world_close_all(CoreAppNetTransport *t) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) net_world_close(t, i);
}

static void net_world_destroy(CoreAppNetTransport *t) {
    net_world_close_all(t);
    if (t->world_publication) {
        break_world_snapshot_publication_close(t->world_publication);
        break_world_snapshot_publication_destroy(t->world_publication);
        t->world_publication = NULL;
    }
    t->world_publish_tick = 0u;
    break_world_snapshot_log_destroy(t->world_log);
    t->world_log = NULL;
    break_world_session_destroy(t->world_session);
    break_net_entity_map_destroy(t->world_identity_publisher);
    t->world_identity_publisher = NULL;
    net_client_view_destroy(t);
    world_destroy(t->world_authoritative);
    break_schema_registry_destroy(t->world_schemas);
    t->world_session = NULL;
    t->world_authoritative = NULL;
    t->world_schemas = NULL;
    t->world_level_initialized = false;
    t->world_level_generation = 0u;
    memset(t->world_objects, 0, sizeof(t->world_objects));
    t->world_prediction_slots_created = false;
    memset(t->world_prediction_slots, 0, sizeof(t->world_prediction_slots));
}

static bool net_world_set_component_bytes(World *world, Entity entity, ComponentType component,
                                          const void *bytes, usize size) {
    void *value = world_add_component(world, entity, component);
    if (!value) return false;
    memcpy(value, bytes, size);
    return true;
}

static bool net_world_set_component(World *world, Entity entity, ComponentType component,
                                    const void *bytes) {
    return net_world_set_component_bytes(world, entity, component, bytes, sizeof(u32));
}

static void net_world_update(CoreAppNetTransport *t, const CoreAppSnapshotEntity *entities,
                             u32 entity_count) {
    if (!t->world_authoritative || !entities || entity_count != CORE_APP_WORLD_OBJECT_COUNT) {
        return;
    }
    for (u32 i = 0u; i < CORE_APP_WORLD_OBJECT_COUNT; ++i) {
        const CoreAppSnapshotEntity *entity = &entities[i];
        Entity handle = t->world_objects[i];
        if (!net_world_set_component(t->world_authoritative, handle, 1u, &entity->index) ||
            !net_world_set_component(t->world_authoritative, handle, 2u, &entity->generation) ||
            !net_world_set_component(t->world_authoritative, handle, 3u, &entity->x) ||
            !net_world_set_component(t->world_authoritative, handle, 4u, &entity->y) ||
            !net_world_set_component(t->world_authoritative, handle, 5u, &entity->z) ||
            !net_world_set_component(t->world_authoritative, handle, 6u, &entity->flags)) {
            return;
        }
    }
}

static u32 net_world_prediction_get_u32(const u8 *bytes) {
    return (u32)bytes[0] | ((u32)bytes[1] << 8u) | ((u32)bytes[2] << 16u) |
           ((u32)bytes[3] << 24u);
}

static u64 net_world_prediction_identity(const u8 key_id[8]) {
    u64 identity = 0u;
    for (u32 i = 0u; i < 8u; ++i) identity |= (u64)key_id[i] << (8u * i);
    return identity;
}

static bool net_world_write_level_user(CoreAppNetTransport *t, u32 slot, Entity handle);

/* Ordinary prediction writes its integer body to components 7..12 and 17..18
 * only while open and authenticated. Level-users keep the legacy position and
 * velocity zero: BRLC is not an integer body, and components 13..16 carry its
 * public character position and flags. Slot occupancy and identity stay intact. */
static bool net_world_write_prediction_slot(CoreAppNetTransport *t, u32 slot) {
    bool open;
    u32 position;
    u32 velocity;
    u32 position_y;
    u32 velocity_y;
    u32 position_z;
    u32 velocity_z;
    u32 flags;
    u64 identity;
    Entity handle;
    if (!t->world_authoritative || !t->world_prediction_slots_created) return true;
    open = t->prediction_open[slot] && t->authenticated[slot];
    position = open && !t->level_users ?
        net_world_prediction_get_u32(t->prediction_bodies[slot]) : 0u;
    velocity = open && !t->level_users ?
        net_world_prediction_get_u32(t->prediction_bodies[slot] + 4) : 0u;
    position_y = open && !t->level_users ?
        net_world_prediction_get_u32(t->prediction_bodies[slot] + 8) : 0u;
    velocity_y = open && !t->level_users ?
        net_world_prediction_get_u32(t->prediction_bodies[slot] + 12) : 0u;
    position_z = open && !t->level_users ?
        net_world_prediction_get_u32(t->prediction_bodies[slot] + 16) : 0u;
    velocity_z = open && !t->level_users ?
        net_world_prediction_get_u32(t->prediction_bodies[slot] + 20) : 0u;
    flags = open ? 1u : 0u;
    identity = open ? net_world_prediction_identity(t->slot_key_ids[slot]) : 0u;
    handle = t->world_prediction_slots[slot];
    return net_world_set_component(t->world_authoritative, handle, 7u, &position) &&
           net_world_set_component(t->world_authoritative, handle, 8u, &velocity) &&
           net_world_set_component(t->world_authoritative, handle, 9u, &flags) &&
           (t->prediction_anonymous ||
            net_world_set_component_bytes(t->world_authoritative, handle, 10u, &identity,
                                          sizeof(identity))) &&
           net_world_set_component(t->world_authoritative, handle, 11u, &position_y) &&
           net_world_set_component(t->world_authoritative, handle, 12u, &velocity_y) &&
           net_world_set_component(t->world_authoritative, handle, 17u, &position_z) &&
           net_world_set_component(t->world_authoritative, handle, 18u, &velocity_z) &&
           net_world_write_level_user(t, slot, handle);
}

/* Level user state (components 13..16) of one slot: the last state the
 * runtime reported, but only while the slot is open, authenticated and the
 * state still belongs to the slot's current session. Anything else is zero,
 * so a reconnect never shows the previous session's character. */
static bool net_world_write_level_user(CoreAppNetTransport *t, u32 slot, Entity handle) {
    CoreAppLevelUserState state;
    if (!t->level_users) return true;
    state = t->level_user_states[slot];
    if (!t->prediction_open[slot] || !t->authenticated[slot] ||
        state.session != t->session_ids[slot] || state.session == 0u ||
        (state.flags & CORE_APP_LEVEL_USER_LIVE) == 0u) {
        memset(&state, 0, sizeof(state));
    }
    return net_world_set_component(t->world_authoritative, handle, 13u, &state.x) &&
           net_world_set_component(t->world_authoritative, handle, 14u, &state.y) &&
           net_world_set_component(t->world_authoritative, handle, 15u, &state.z) &&
           net_world_set_component(t->world_authoritative, handle, 16u, &state.flags);
}

/* Runs after the pump has applied this tick's prediction inputs and before
 * the World is published, so the published snapshot carries them. A slot
 * closed later in the tick (a World open rejected by the drain) is cleared by
 * net_prediction_close itself, so the publish never shows it as occupied. */
static void net_world_update_prediction(CoreAppNetTransport *t) {
    if (!t->world_authoritative || !t->world_prediction_slots_created) return;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (!net_world_write_prediction_slot(t, i)) return;
    }
}

static CoreAppNetWorldTransitionResult net_world_open(CoreAppNetTransport *t, u32 slot,
                                                       BreakConnectionKey key) {
    if (!t->world_replication) return NET_WORLD_TRANSITION_OK;
    if (!t->world_level_initialized || !t->world_adapter) return NET_WORLD_TRANSITION_REJECTED;
    if (t->world_transition_keys[slot] != 0u && key != t->world_transition_keys[slot]) {
        return NET_WORLD_TRANSITION_REJECTED;
    }
    if (t->world_desired_open[slot] && t->world_open[slot] &&
        t->world_transition_kind[slot] == 0u) {
        return NET_WORLD_TRANSITION_OK;
    }
    if (!t->world_pending_diagnostics[slot]) {
        t->world_pending_diagnostics[slot] = net_world_diagnostic_create(t);
        if (!t->world_pending_diagnostics[slot]) return NET_WORLD_TRANSITION_REJECTED;
    }
    t->world_desired_open[slot] = true;
    return net_world_reconcile_slot(t, slot);
}

static BreakNetSendResult net_world_publish_slot(CoreAppNetTransport *t, u32 slot) {
    BreakWorldSessionSenderState state;
    BreakWorldSessionStats before;
    BreakWorldSessionStats after;
    BreakNetSendResult result;
    usize outbound_before;
    usize outbound_after;
    if (!t->world_open[slot] || !t->world_level_initialized) return BREAK_NET_SEND_CLOSED;
    if (!break_world_session_sender_state(t->world_session, t->keys[slot], &state)) {
        return BREAK_NET_SEND_CLOSED;
    }
    if (!state.attempt_pending && state.history_count != 0u && !t->world_force_full[slot]) {
        return BREAK_NET_SEND_OK;
    }
    break_world_session_stats(t->world_session, &before);
    outbound_before = break_net_reactor_outbound_count(t->reactor);
    result = break_world_session_publish(t->world_session, t->keys[slot],
                                         t->world_authoritative, t->current_tick);
    outbound_after = break_net_reactor_outbound_count(t->reactor);
    if (outbound_after >= outbound_before) {
        t->world_stats.sent_fragments += outbound_after - outbound_before;
    }
    break_world_session_stats(t->world_session, &after);
    if (result == BREAK_NET_SEND_OK &&
        after.published_full_packets > before.published_full_packets) {
        t->world_force_full[slot] = false;
    } else if (result != BREAK_NET_SEND_OK && result != BREAK_NET_SEND_OVERLOAD) {
        t->world_stats.terminal_errors++;
    }
    return result;
}

static bool net_slot_sendable(const CoreAppNetTransport *t, u32 i);

/* Runtime publish path. Readiness mirrors net_slot_sendable() so only
 * authenticated, welcomed peers receive World packets; the adapter applies
 * the legacy stop-and-wait rule itself. A snapshot is built only when some
 * ready slot can take a new target, and its tick is kept strictly increasing
 * because a level reload may restart core ticks. */
static void net_world_publish_runtime(CoreAppNetTransport *t) {
    bool wants_target = false;
    usize outbound_before;
    usize outbound_after;
    if (!t->world_adapter || !t->world_publication || !t->world_level_initialized) return;
    /* Fragments leave the reactor while the adapter drains below, so the counter
     * is the reactor outbound growth across this whole path. That also includes
     * any control retry the same drain sends; it is not an exact fragment count. */
    outbound_before = break_net_reactor_outbound_count(t->reactor);
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        BreakWorldSessionSenderState state;
        bool ready;
        if (!t->world_open[i]) continue;
        ready = net_slot_sendable(t, i);
        if (break_runtime_world_session_set_publish_ready(
                t->world_adapter, t->keys[i], t->world_connection_epochs[i], ready) !=
            BREAK_RUNTIME_OK) {
            continue;
        }
        if (ready && break_world_session_sender_state(t->world_session, t->keys[i], &state) &&
            !state.attempt_pending && (state.history_count == 0u || state.force_full)) {
            wants_target = true;
        }
    }
    if (wants_target) {
        u64 tick = (u64)t->current_tick > t->world_publish_tick ? (u64)t->current_tick
                                                                : t->world_publish_tick + 1u;
        BreakWorldSnapshot *snapshot =
            t->world_fail_next_build
                ? NULL
                : break_world_snapshot_build(t->world_authoritative, t->world_schemas, tick);
        t->world_fail_next_build = false;
        if (!snapshot) {
            t->world_stats.snapshot_build_failures++;
        } else {
            bool published = break_world_snapshot_publication_publish(
                t->world_publication, snapshot, t->world_level_generation);
            break_world_snapshot_release(snapshot);
            if (!published) {
                t->world_stats.publish_rejected++;
            } else {
                BreakRuntimeWorldPublishCurrentNotice notice;
                BreakRuntimeError result;
                t->world_publish_tick = tick;
                memset(&notice, 0, sizeof(notice));
                notice.level_generation = t->world_level_generation;
                result = break_runtime_world_session_submit_publish_current(t->world_adapter,
                                                                            &notice, 0u);
                if (result == BREAK_RUNTIME_OVERLOAD) {
                    t->world_stats.notice_overloads++;
                } else if (result != BREAK_RUNTIME_OK) {
                    t->world_stats.terminal_errors++;
                }
            }
        }
    }
    if (break_runtime_world_session_pending(t->world_adapter) != 0u) {
        BreakRuntimeError result = net_world_adapter_drain(t);
        if (result != BREAK_RUNTIME_OK && result != BREAK_RUNTIME_OVERLOAD) {
            t->world_stats.terminal_errors++;
        }
    }
    outbound_after = break_net_reactor_outbound_count(t->reactor);
    if (outbound_after >= outbound_before) {
        t->world_stats.sent_fragments += outbound_after - outbound_before;
    }
}

/* Reliable path (--world-reliable). Every tick's snapshot goes into the log
 * (a FULL log cannot happen: slow readers are evicted) and the Runtime World
 * adapter, registered in snapshot-log mode, sends each ready connection what
 * its reader has not sent yet, in order. The adapter adds the reader when the
 * connection opens, so epochs published before the connection is ready wait in
 * the log; with no confirmed baseline the first of them goes out as a full.
 * Sending pauses while a full waits for its ACK and while
 * CORE_APP_NET_WORLD_RELIABLE_IN_FLIGHT packets are unACKed (the adapter's
 * publish_log_max_unacked gate); a connection that stays paused for more than
 * the log holds is evicted and its next packet is full. */
static void net_world_reliable_backlog(CoreAppNetTransport *t) {
    BreakRuntimeWorldConnectionSnapshot snapshots[CORE_APP_NET_MAX_CONNECTIONS];
    usize count = break_runtime_world_session_connection_snapshots(
        t->world_adapter, snapshots, CORE_APP_NET_MAX_CONNECTIONS);
    if (count > CORE_APP_NET_MAX_CONNECTIONS) count = CORE_APP_NET_MAX_CONNECTIONS;
    for (usize i = 0u; i < count; ++i) {
        if (!snapshots[i].publish_ready) continue;
        if (snapshots[i].log_backlog > t->world_stats.reliable_backlog_max) {
            t->world_stats.reliable_backlog_max = snapshots[i].log_backlog;
        }
    }
}

static void net_world_publish_reliable(CoreAppNetTransport *t) {
    u64 tick;
    BreakWorldSnapshot *snapshot;
    usize outbound_before;
    usize outbound_after;
    if (!t->world_adapter || !t->world_log || !t->world_level_initialized) return;
    outbound_before = break_net_reactor_outbound_count(t->reactor);
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (!t->world_open[i]) continue;
        (void)break_runtime_world_session_set_publish_ready(
            t->world_adapter, t->keys[i], t->world_connection_epochs[i], net_slot_sendable(t, i));
    }
    tick = (u64)t->current_tick > t->world_publish_tick ? (u64)t->current_tick
                                                        : t->world_publish_tick + 1u;
    snapshot = t->world_fail_next_build
                   ? NULL
                   : break_world_snapshot_build(t->world_authoritative, t->world_schemas, tick);
    t->world_fail_next_build = false;
    if (!snapshot) {
        t->world_stats.snapshot_build_failures++;
    } else {
        if (break_world_snapshot_log_publish(t->world_log, snapshot, NULL) ==
            BREAK_WORLD_SNAPSHOT_LOG_OK) {
            t->world_publish_tick = tick;
            t->world_stats.reliable_published++;
        } else {
            t->world_stats.reliable_refused++;
        }
        break_world_snapshot_release(snapshot);
    }
    /* measured before the drain sends: what each ready reader still owes */
    net_world_reliable_backlog(t);
    {
        BreakRuntimeWorldPublishCurrentNotice notice;
        BreakRuntimeError result;
        memset(&notice, 0, sizeof(notice));
        notice.level_generation = t->world_level_generation;
        result = break_runtime_world_session_submit_publish_current(t->world_adapter, &notice, 0u);
        if (result == BREAK_RUNTIME_OVERLOAD) {
            t->world_stats.notice_overloads++;
        } else if (result != BREAK_RUNTIME_OK) {
            t->world_stats.terminal_errors++;
        }
    }
    if (break_runtime_world_session_pending(t->world_adapter) != 0u) {
        BreakRuntimeError result = net_world_adapter_drain(t);
        if (result != BREAK_RUNTIME_OK && result != BREAK_RUNTIME_OVERLOAD) {
            t->world_stats.terminal_errors++;
        }
    }
    outbound_after = break_net_reactor_outbound_count(t->reactor);
    if (outbound_after >= outbound_before) {
        t->world_stats.sent_fragments += outbound_after - outbound_before;
    }
}

static void net_world_tick_drain(CoreAppNetTransport *t, u64 now_ms) {
    if (!t->world_session || !t->world_level_initialized) return;
    (void)break_replication_session_bridge_tick(break_world_session_bridge(t->world_session),
                                                now_ms);
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        BreakRuntimeWorldCommand command;
        BreakRuntimeError result;
        BreakWorldSessionStats before;
        BreakWorldSessionStats after;
        (void)net_world_reconcile_slot(t, i);
        if (!t->world_open[i]) continue;
        break_world_session_stats(t->world_session, &before);
        (void)break_world_session_drain(t->world_session, t->keys[i], t->world_diagnostics[i],
                                        CORE_APP_WORLD_DRAIN_BUDGET);
        break_world_session_stats(t->world_session, &after);
        if (after.applied_packets > before.applied_packets) net_client_view_apply(t, i);
        if (!t->world_adapter) continue;
        if (!t->world_control_pending[i]) {
            t->world_control_pending[i] = break_world_session_poll_control(
                t->world_session, t->keys[i], &t->world_controls[i]);
            if (t->world_control_pending[i]) {
                t->world_control_submitted[i] = false;
                t->world_control_correlations[i] = break_runtime_correlation_next();
            }
        }
        if (!t->world_control_pending[i]) continue;
        memset(&command, 0, sizeof(command));
        command.kind = t->world_controls[i].kind == BREAK_WORLD_SESSION_CONTROL_ACK
                           ? BREAK_RUNTIME_WORLD_COMMAND_ACK
                           : BREAK_RUNTIME_WORLD_COMMAND_NEED_FULL;
        command.connection_key = t->keys[i];
        command.connection_epoch = t->world_connection_epochs[i];
        command.level_generation = t->world_controls[i].level_generation;
        command.delta_id = t->world_controls[i].delta_id;
        command.target_snapshot_id = t->world_controls[i].target_snapshot_id;
        command.target_tick = t->world_controls[i].target_tick;
        if (!t->world_control_submitted[i]) {
            result = core_app_net_transport_world_submit(
                t, &command, t->world_control_correlations[i]);
            if (result == BREAK_RUNTIME_OK) {
                t->world_control_submitted[i] = true;
            } else if (result == BREAK_RUNTIME_OVERLOAD) {
                (void)net_world_adapter_drain(t);
                continue;
            } else {
                t->world_control_pending[i] = false;
                t->world_control_correlations[i] = 0u;
                t->world_stats.terminal_errors++;
                continue;
            }
        }
        result = net_world_adapter_drain(t);
        if (result == BREAK_RUNTIME_OVERLOAD) continue;
        t->world_control_pending[i] = false;
        t->world_control_submitted[i] = false;
        t->world_control_correlations[i] = 0u;
        if (result != BREAK_RUNTIME_OK) t->world_stats.terminal_errors++;
    }
}

static int net_slot_find(const CoreAppNetTransport *t, BreakConnectionKey key) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (t->keys[i] == key && key != 0u) return (int)i;
    }
    return -1;
}

static bool net_world_on_control(BreakConnectionKey connection,
                                 const BreakNetOwnedMessage *message, void *user) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    BreakWorldSessionStats before;
    BreakWorldSessionStats after;
    bool handled;
    int slot;
    if (!t || !t->world_session) return false;
    break_world_session_stats(t->world_session, &before);
    handled = break_world_session_handle_control(connection, message, t->world_session);
    if (!handled) return false;
    break_world_session_stats(t->world_session, &after);
    if (after.acknowledged_packets == before.acknowledged_packets) {
        slot = net_slot_find(t, connection);
        if (slot >= 0) t->world_force_full[slot] = true;
    }
    return true;
}

static bool net_slot_reusable(const CoreAppNetTransport *t, u32 slot) {
    return t->keys[slot] == 0u && !t->world_open[slot] &&
           t->world_transition_kind[slot] == 0u && t->world_transition_keys[slot] == 0u &&
           !t->world_admission_pending[slot];
}

static int net_slot_add(CoreAppNetTransport *t, BreakConnectionKey key) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (net_slot_reusable(t, i)) {
            t->keys[i] = key;
            t->authenticated[i] = false;
            t->welcomed[i] = false;
            t->aspect_initial_csnp_sent[i] = false;
            t->aspect_synced_level[i] = 0u;
            t->aspect_csnp_level[i] = 0u;
            t->closing[i] = false;
            t->correction_pending[i] = false;
            physics_sync_baseline_release(&t->physics_baselines[i]);
            t->clock_probe_pending[i] = false;
            memset(&t->clock[i], 0, sizeof(t->clock[i]));
            clock_offset_init(&t->clock[i].estimator);
            t->session_ids[i] = 0u;
            t->identity_shared_pending[i] = false;
            t->identity_shared_candidate[i] = 0u;
            t->reclaim_pending[i] = false;
            net_slot_record_identity(t, i);
            t->voice_mute_count[i] = 0u;
            t->opened_us[i] = time_microseconds();
            return (int)i;
        }
    }
    return -1;
}

/* Peer snapshots only reach the authority firewall. The handler has no
 * pointer to the level, and its result only changes counters. A payload
 * with bytes past the declared entities is a decode failure. */
static bool net_on_snapshot(BreakConnectionKey connection, const BreakNetOwnedMessage *message,
                            void *user) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    CoreAppSnapshot *peer = &t->scratch_snapshot;
    memset(peer, 0, sizeof(*peer));
    if (core_app_snapshot_decode((const u8 *)message->data, message->size, peer) !=
            CORE_APP_SNAPSHOT_OK ||
        message->size != CORE_APP_SNAPSHOT_HEADER_BYTES +
                             (usize)peer->entity_count * CORE_APP_SNAPSHOT_ENTITY_BYTES) {
        t->stats.decode_failed++;
        return false;
    }
    t->inbox.authenticated = break_session_manager_state(t->manager, connection) ==
                             BREAK_SESSION_AUTHENTICATED;
    (void)core_app_snapshot_admit(&t->inbox, message->message_id, peer, t->live_generation);
    t->inbox.authenticated = false;
    return true;
}

/* Peer physics reports only change counters and, on the first desync, one
 * trace line. The world is never touched from here. */
static bool net_on_physics_report(BreakConnectionKey connection,
                                  const BreakNetOwnedMessage *message, void *user) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    u32 tick = 0u;
    u64 hash = 0u;
    if (!physics_sync_decode_report((const u8 *)message->data, message->size, &tick, &hash)) {
        t->stats.physics_decode_failed++;
        return false;
    }
    PhysicsSyncVerdict verdict = physics_sync_check(&t->physics, tick, hash);
    if (verdict == PHYSICS_SYNC_MATCH) {
        t->stats.physics_matched++;
        int slot = net_slot_find(t, connection);
        if (slot >= 0) physics_sync_baseline_confirm(&t->physics_baselines[slot], tick);
    } else if (verdict == PHYSICS_SYNC_DESYNC) {
        t->stats.physics_desynced++;
        int slot = net_slot_find(t, connection);
        if (slot >= 0) t->correction_pending[slot] = true;
        if (!t->physics_desync_traced) {
            char line[128];
            t->physics_desync_traced = true;
            snprintf(line, sizeof(line),
                     "COREAPPTRACE version=1 event=network_physics_sync result=desync"
                     " tick=%u\n", tick);
            net_trace(t, line);
        }
    } else {
        t->stats.physics_unknown++;
    }
    return true;
}

/* A reply that echoes the outstanding t0 becomes one estimator sample;
 * the offset is traced once, when the window first holds enough samples. */

/* Moves every per-slot piece of connection state from `from` to the free
 * slot `to`. Pointer-owning fields are transferred, not shared: the source
 * slot is zeroed so nothing is released twice. world_prediction_slots is
 * not state of the connection (the entity belongs to the slot), and
 * prediction_interest is rebuilt on every publish, so neither is moved. */
static void net_slot_move(CoreAppNetTransport *t, u32 from, u32 to) {
#define NET_SLOT_MOVE(field)                          \
    do {                                              \
        memcpy(&t->field[to], &t->field[from], sizeof(t->field[from])); \
        memset(&t->field[from], 0, sizeof(t->field[from])); \
    } while (0)
    NET_SLOT_MOVE(keys);
    NET_SLOT_MOVE(authenticated);
    NET_SLOT_MOVE(welcomed);
    NET_SLOT_MOVE(closing);
    NET_SLOT_MOVE(correction_pending);
    NET_SLOT_MOVE(physics_baselines);
    NET_SLOT_MOVE(clock_probe_pending);
    NET_SLOT_MOVE(clock_probes);
    NET_SLOT_MOVE(clock);
    NET_SLOT_MOVE(session_ids);
    NET_SLOT_MOVE(slot_key_ids);
    NET_SLOT_MOVE(reclaim_pending);
    NET_SLOT_MOVE(identity_shared_pending);
    NET_SLOT_MOVE(identity_shared_candidate);
    NET_SLOT_MOVE(opened_us);
    NET_SLOT_MOVE(voice_receivers);
    NET_SLOT_MOVE(voice_rates);
    NET_SLOT_MOVE(voice_rate_ready);
    NET_SLOT_MOVE(voice_mutes);
    NET_SLOT_MOVE(voice_mute_count);
    NET_SLOT_MOVE(aspect_open);
    NET_SLOT_MOVE(aspect_initial_csnp_sent);
    NET_SLOT_MOVE(aspect_synced_level);
    NET_SLOT_MOVE(aspect_csnp_level);
    NET_SLOT_MOVE(aspect_scopes);
    NET_SLOT_MOVE(aspect_aoi);
    NET_SLOT_MOVE(combat_keys);
    NET_SLOT_MOVE(world_diagnostics);
    NET_SLOT_MOVE(world_open);
    NET_SLOT_MOVE(world_desired_open);
    NET_SLOT_MOVE(world_admission_pending);
    NET_SLOT_MOVE(world_transition_kind);
    NET_SLOT_MOVE(world_transition_keys);
    NET_SLOT_MOVE(world_open_previous_epochs);
    NET_SLOT_MOVE(world_connection_epochs);
    NET_SLOT_MOVE(world_pending_diagnostics);
    NET_SLOT_MOVE(world_control_pending);
    NET_SLOT_MOVE(world_control_submitted);
    NET_SLOT_MOVE(world_control_correlations);
    NET_SLOT_MOVE(world_controls);
    NET_SLOT_MOVE(world_force_full);
    NET_SLOT_MOVE(prediction_open);
    NET_SLOT_MOVE(prediction_bodies);
    NET_SLOT_MOVE(prediction_sent_tick);
    NET_SLOT_MOVE(level_user_inputs);
    NET_SLOT_MOVE(level_user_head);
    NET_SLOT_MOVE(level_user_count);
    NET_SLOT_MOVE(level_user_input_ticks);
    NET_SLOT_MOVE(level_user_committed_tick);
    NET_SLOT_MOVE(character_state_valid);
    NET_SLOT_MOVE(character_sent_valid);
    NET_SLOT_MOVE(character_sent_states);
    NET_SLOT_MOVE(level_user_states);
    /* the directory is not moved: the source slot keeps its own history */
    memset(&t->prediction_interest[from], 0, sizeof(t->prediction_interest[from]));
    if (t->client_view_merge && t->world_open[to]) {
        net_client_view_close(t, from);
        net_client_view_open(t, to);
    }
#undef NET_SLOT_MOVE
}

static const char *net_identity_shared_result_name(CoreAppIdentitySharedResult result) {
    switch (result) {
        case CORE_APP_IDENTITY_SHARED_OK: return "unchanged";
        case CORE_APP_IDENTITY_SHARED_BUSY: return "busy";
        case CORE_APP_IDENTITY_SHARED_FAILED: return "failed";
        case CORE_APP_IDENTITY_SHARED_CONFLICT: return "conflict";
        case CORE_APP_IDENTITY_SHARED_OVERLOAD: return "overload";
        case CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN: return "durability_unknown";
    }
    return "failed";
}

static const char *net_identity_shared_stage_name(CoreAppIdentitySharedStage stage) {
    switch (stage) {
        case CORE_APP_IDENTITY_SHARED_STAGE_NONE: return "none";
        case CORE_APP_IDENTITY_SHARED_STAGE_OPEN: return "open";
        case CORE_APP_IDENTITY_SHARED_STAGE_LOCK: return "lock";
        case CORE_APP_IDENTITY_SHARED_STAGE_READ: return "read";
        case CORE_APP_IDENTITY_SHARED_STAGE_PARSE: return "parse";
        case CORE_APP_IDENTITY_SHARED_STAGE_WRITE: return "write";
        case CORE_APP_IDENTITY_SHARED_STAGE_COMMIT: return "commit";
        case CORE_APP_IDENTITY_SHARED_STAGE_UNLOCK: return "unlock";
        case CORE_APP_IDENTITY_SHARED_STAGE_CLOSE: return "close";
    }
    return "unknown";
}

static const char *net_identity_shared_operation_name(CoreAppNetIdentitySharedOperation operation) {
    switch (operation) {
        case NET_IDENTITY_SHARED_LOAD: return "load";
        case NET_IDENTITY_SHARED_REFRESH: return "refresh";
        case NET_IDENTITY_SHARED_REGISTER: return "register";
    }
    return "unknown";
}

static void net_identity_shared_observe(CoreAppNetTransport *t,
                                        CoreAppIdentitySharedOutcome outcome,
                                        CoreAppNetIdentitySharedOperation operation) {
    const char *actual_result = net_identity_shared_result_name(outcome.result);
    const char *result = actual_result;
    char line[256];
    bool changed = outcome.changed || operation == NET_IDENTITY_SHARED_LOAD;
    bool recovering;
    bool operation_change;
    bool emit = false;
    switch (outcome.result) {
        case CORE_APP_IDENTITY_SHARED_OK:
            if (operation == NET_IDENTITY_SHARED_LOAD ||
                (operation == NET_IDENTITY_SHARED_REFRESH && outcome.changed)) {
                t->identity_shared_stats.loaded++;
            } else if (operation == NET_IDENTITY_SHARED_REGISTER && outcome.changed) {
                t->identity_shared_stats.saved++;
            }
            break;
        case CORE_APP_IDENTITY_SHARED_BUSY: t->identity_shared_stats.busy++; break;
        case CORE_APP_IDENTITY_SHARED_FAILED: t->identity_shared_stats.failed++; break;
        case CORE_APP_IDENTITY_SHARED_CONFLICT: t->identity_shared_stats.conflict++; break;
        case CORE_APP_IDENTITY_SHARED_OVERLOAD: t->identity_shared_stats.overload++; break;
        case CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN:
            t->identity_shared_stats.durability_unknown++;
            break;
    }
    if (outcome.result == CORE_APP_IDENTITY_SHARED_OK) {
        actual_result = changed ? (operation == NET_IDENTITY_SHARED_REGISTER ? "saved" : "loaded")
                                : "unchanged";
    }
    result = actual_result;
    recovering = outcome.result == CORE_APP_IDENTITY_SHARED_OK && t->identity_shared_trace_valid &&
                 t->identity_shared_last_result != CORE_APP_IDENTITY_SHARED_OK &&
                 t->identity_shared_last_operation == operation;
    operation_change = outcome.result == CORE_APP_IDENTITY_SHARED_OK && !changed &&
                       t->identity_shared_trace_valid &&
                       t->identity_shared_last_result == CORE_APP_IDENTITY_SHARED_OK &&
                       t->identity_shared_last_operation != operation;
    if (outcome.result == CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN) {
        emit = true;
    } else if (outcome.result != CORE_APP_IDENTITY_SHARED_OK) {
        emit = !t->identity_shared_trace_valid ||
               t->identity_shared_last_result != outcome.result ||
               t->identity_shared_last_stage != outcome.stage ||
               t->identity_shared_last_operation != operation;
    } else {
        emit = recovering || changed || operation_change;
    }
    if (!emit) return;
    if (recovering) {
        t->identity_shared_stats.recovered++;
        result = "recovered";
    }
    if (recovering) {
        snprintf(line, sizeof(line),
                 "COREAPPTRACE version=1 event=identity_directory_shared result=%s stage=%s"
                 " operation=%s outcome=%s\n",
                 result, net_identity_shared_stage_name(outcome.stage),
                 net_identity_shared_operation_name(operation), actual_result);
    } else {
        snprintf(line, sizeof(line),
                 "COREAPPTRACE version=1 event=identity_directory_shared result=%s stage=%s"
                 " operation=%s\n",
                 result, net_identity_shared_stage_name(outcome.stage),
                 net_identity_shared_operation_name(operation));
    }
    net_trace(t, line);
    t->identity_shared_last_result = outcome.result;
    t->identity_shared_last_stage = outcome.stage;
    t->identity_shared_last_operation = operation;
    t->identity_shared_trace_valid = true;
}

static void net_identity_shared_resolve_slot(CoreAppNetTransport *t, u32 slot) {
    CoreAppIdentitySharedOutcome outcome;
    u32 preferred_slot = 0u;
    if (!t->identity_directory_shared || !t->identity_shared_pending[slot]) return;
    outcome = core_app_identity_shared_resolve(t->identity_directory_shared, t->slot_key_ids[slot],
                                               t->identity_shared_candidate[slot], &preferred_slot);
    net_identity_shared_observe(t, outcome, NET_IDENTITY_SHARED_REGISTER);
    if (outcome.result == CORE_APP_IDENTITY_SHARED_OK ||
        outcome.result == CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN) {
        t->identity_shared_pending[slot] = false;
    }
}

static void net_identity_remote_event(CoreAppNetTransport *t, const char *result,
                                      const char *stage) {
    char line[192];
    snprintf(line, sizeof(line),
             "COREAPPTRACE version=1 event=identity_directory_remote result=%s stage=%s\n",
             result, stage);
    net_trace(t, line);
}

static void net_identity_remote_bootstrap_failed(CoreAppNetTransport *t,
                                                 BreakIdentityDirectoryClientResult result) {
    const char *name = "protocol_failed";
    switch (result) {
        case BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED:
            name = "tls_failed";
            break;
        case BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT: name = "timeout"; break;
        case BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED: name = "clock_failed"; break;
        case BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD: name = "overloaded"; break;
        case BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED: name = "degraded"; break;
        case BREAK_IDENTITY_DIRECTORY_CLIENT_OK:
        case BREAK_IDENTITY_DIRECTORY_CLIENT_INVALID:
        case BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED: break;
    }
    net_identity_remote_event(t, name, "bootstrap");
}

static void net_identity_remote_observe(CoreAppNetTransport *t) {
    CoreAppIdentityRemoteStats current = core_app_identity_remote_stats(t->identity_remote);
    const CoreAppIdentityRemoteStats previous = t->identity_remote_last_stats;
    bool degraded;
    bool progress;
    if (!t->identity_remote_trace_valid) {
        t->identity_remote_last_stats = current;
        t->identity_remote_trace_valid = true;
        return;
    }
    degraded = current.client.reconnects != previous.client.reconnects ||
               current.client.tls_failures != previous.client.tls_failures ||
               current.client.timeouts != previous.client.timeouts ||
               current.client.protocol_failures != previous.client.protocol_failures ||
               current.client.clock_failures != previous.client.clock_failures ||
               current.client.overloads != previous.client.overloads ||
               current.content_conflicts != previous.content_conflicts;
    if (current.client.reconnects != previous.client.reconnects) {
        net_identity_remote_event(t, "reconnect", "sync");
        net_identity_remote_event(t, "connecting", "sync");
    } else if (current.client.connections != previous.client.connections) {
        net_identity_remote_event(t, "connecting", "sync");
    }
    if (degraded && !t->identity_remote_degraded) {
        net_identity_remote_event(t, "degraded", "sync");
    }
    t->identity_remote_degraded = t->identity_remote_degraded || degraded;
    if (current.client.timeouts != previous.client.timeouts) {
        net_identity_remote_event(t, "timeout", "sync");
    }
    if (current.client.tls_failures != previous.client.tls_failures) {
        net_identity_remote_event(t, "tls_failed", "sync");
    }
    if (current.client.stale_dropped != previous.client.stale_dropped ||
        current.cache_stale_dropped != previous.cache_stale_dropped) {
        net_identity_remote_event(t, "stale_response_dropped", "sync");
    }
    if (current.client.generation_dropped != previous.client.generation_dropped) {
        net_identity_remote_event(t, "generation_dropped", "sync");
    }
    if (current.client.protocol_failures != previous.client.protocol_failures) {
        net_identity_remote_event(t, "protocol_failed", "sync");
    }
    if (current.client.clock_failures != previous.client.clock_failures) {
        net_identity_remote_event(t, "clock_failed", "sync");
    }
    if (current.client.overloads != previous.client.overloads) {
        net_identity_remote_event(t, "overloaded", "sync");
    }
    if (current.content_conflicts != previous.content_conflicts &&
        !t->identity_remote_conflict_traced) {
        net_identity_remote_event(t, "content_conflict", "sync");
        t->identity_remote_conflict_traced = true;
    }
    if (current.resolve_ok != previous.resolve_ok) {
        net_identity_remote_event(t, "resolve_ok", "resolve");
    }
    if (current.snapshots != previous.snapshots) {
        net_identity_remote_event(t, "snapshot_ok", "snapshot");
    }
    if (current.unchanged != previous.unchanged) {
        net_identity_remote_event(t, "unchanged", "snapshot");
    }
    progress = current.resolve_ok != previous.resolve_ok ||
               current.snapshots != previous.snapshots || current.unchanged != previous.unchanged;
    if (progress && t->identity_remote_degraded) {
        net_identity_remote_event(t, "recovered", "sync");
        net_identity_remote_event(t, "ready", "sync");
        t->identity_remote_degraded = false;
    }
    t->identity_remote_last_stats = current;
}

static void net_trace_identity_remote_stats(CoreAppNetTransport *t) {
    CoreAppIdentityRemoteStats stats;
    char line[1024];
    if (!t->identity_remote) return;
    stats = core_app_identity_remote_stats(t->identity_remote);
    snprintf(line, sizeof(line),
             "COREAPPTRACE version=1 event=network_identity_remote_stats resolve_ok=%" PRIu64
             " snapshots=%" PRIu64 " unchanged=%" PRIu64 " pending=%" PRIu64
             " capacity_terminal=%" PRIu64 " content_conflict=%" PRIu64
             " stale_response_dropped=%" PRIu64 " generation_dropped=%" PRIu64
             " connections=%" PRIu64 " reconnect=%" PRIu64 " timeout=%" PRIu64
             " tls_failed=%" PRIu64 " protocol_failed=%" PRIu64 " clock_failed=%" PRIu64
             " overloaded=%" PRIu64 "\n",
             stats.resolve_ok, stats.snapshots, stats.unchanged, stats.pending,
             stats.capacity_terminal, stats.content_conflicts,
             stats.cache_stale_dropped + stats.client.stale_dropped,
             stats.client.generation_dropped, stats.client.connections, stats.client.reconnects,
             stats.client.timeouts, stats.client.tls_failures,
             stats.client.protocol_failures, stats.client.clock_failures,
             stats.client.overloads);
    net_trace(t, line);
}

/* Only newly authenticated connections reclaim a preferred slot. A busy
 * preference leaves the connection pending until the target is fully
 * reusable; a connection already at its preference never moves. */
static void net_reclaim_identity_slots(CoreAppNetTransport *t) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        u32 target = CORE_APP_NET_MAX_CONNECTIONS;
        bool preference = false;
        bool nonzero = false;
        if (!t->reclaim_pending[i]) continue;
        if (!t->authenticated[i] || t->closing[i] || t->keys[i] == 0u) {
            t->reclaim_pending[i] = false;
            continue;
        }
        for (u32 b = 0u; b < 8u; ++b) nonzero = nonzero || t->slot_key_ids[i][b] != 0u;
        if (!nonzero) {
            t->reclaim_pending[i] = false;
            continue;
        }
        if (t->identity_remote) {
            CoreAppIdentityRemoteResolution resolution = core_app_identity_remote_resolve(
                t->identity_remote, t->slot_key_ids[i], i, t->session_ids[i], &target);
            if (resolution == CORE_APP_IDENTITY_REMOTE_OK) {
                preference = target < CORE_APP_NET_MAX_CONNECTIONS;
            } else if (resolution == CORE_APP_IDENTITY_REMOTE_PENDING ||
                       resolution == CORE_APP_IDENTITY_REMOTE_OVERLOAD) {
                continue;
            } else {
                t->reclaim_pending[i] = false;
                if (resolution == CORE_APP_IDENTITY_REMOTE_CAPACITY_FULL) {
                    net_identity_remote_event(t, "capacity_terminal", "resolve");
                } else if (resolution == CORE_APP_IDENTITY_REMOTE_CONTENT_CONFLICT &&
                           !t->identity_remote_conflict_traced) {
                    net_identity_remote_event(t, "content_conflict", "resolve");
                    t->identity_remote_conflict_traced = true;
                }
                continue;
            }
        } else if (t->identity_directory_shared) {
            preference = core_app_identity_shared_lookup(t->identity_directory_shared,
                                                         t->slot_key_ids[i], &target) &&
                         target < CORE_APP_NET_MAX_CONNECTIONS;
        } else {
            if (memcmp(t->identity_directory[i], t->slot_key_ids[i],
                       sizeof(t->identity_directory[i])) == 0) {
                t->reclaim_pending[i] = false;
                continue;
            }
            for (u32 j = 0u; j < CORE_APP_NET_MAX_CONNECTIONS; ++j) {
                if (j == i || memcmp(t->identity_directory[j], t->slot_key_ids[i],
                                     sizeof(t->identity_directory[j])) != 0) {
                    continue;
                }
                preference = true;
                if (net_slot_reusable(t, j)) {
                    target = j;
                    break;
                }
            }
        }
        if (!preference) {
            if (!t->identity_directory_shared || !t->identity_shared_pending[i]) {
                t->reclaim_pending[i] = false;
            }
            continue;
        }
        if (target == i) {
            t->reclaim_pending[i] = false;
            continue;
        }
        if (target != CORE_APP_NET_MAX_CONNECTIONS && net_slot_reusable(t, target)) {
            net_slot_move(t, i, target);
            t->reclaim_pending[i] = false;
            t->reclaim_pending[target] = false;
        }
    }
}

static bool net_on_clock_reply(CoreAppNetTransport *t, int slot, const CoreAppClockProbe *reply,
                               u64 t3) {
    CoreAppNetClockState *clock = &t->clock[slot];
    if (!clock->outstanding || reply->t0 != clock->outstanding_t0) {
        t->stats.clock_replies_unmatched++;
        return false;
    }
    ClockOffsetSample sample = {reply->t0, reply->t1, reply->t2, t3};
    ClockOffsetEstimate estimate;
    clock->outstanding = false;
    t->stats.clock_replies_matched++;
    if (clock_offset_add(&clock->estimator, &sample) != CLOCK_OFFSET_OK) {
        t->stats.clock_samples_rejected++;
    }
    if (!clock->traced && clock_offset_estimate(&clock->estimator, &estimate) == CLOCK_OFFSET_OK &&
        estimate.samples >= CORE_APP_NET_CLOCK_OFFSET_TRACE_SAMPLES) {
        char line[192];
        clock->traced = true;
        snprintf(line, sizeof(line),
                 "COREAPPTRACE version=1 event=network_clock_offset session=%llu"
                 " offset_us=%lld error_us=%llu samples=%u\n",
                 (unsigned long long)t->session_ids[slot], (long long)estimate.offset_us,
                 (unsigned long long)estimate.error_us, estimate.samples);
        net_trace(t, line);
    }
    return true;
}

/* Requests are stored per connection with their receive time t1 and
 * answered in net_send_pending so t2 is the actual send time; replies feed
 * this server's own estimate. t1/t3 are read before decoding. */
static bool net_on_clock_probe(BreakConnectionKey connection,
                               const BreakNetOwnedMessage *message, void *user) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    u64 t1 = time_microseconds();
    CoreAppClockProbe probe;
    if (core_app_clock_probe_decode((const u8 *)message->data, message->size, &probe) !=
        CORE_APP_SNAPSHOT_OK) {
        t->stats.clock_probe_decode_failed++;
        return false;
    }
    int slot = net_slot_find(t, connection);
    if (slot < 0) return false;
    if (probe.kind == CORE_APP_CLOCK_PROBE_REPLY) return net_on_clock_reply(t, slot, &probe, t1);
    probe.t1 = t1;
    t->clock_probes[slot] = probe;
    t->clock_probe_pending[slot] = true;
    return true;
}

static void net_close_slot(CoreAppNetTransport *t, u32 i) {
    core_app_identity_remote_cancel(t->identity_remote, t->slot_key_ids[i], t->session_ids[i]);
    net_slot_record_identity(t, i);
    t->identity_shared_pending[i] = false;
    t->identity_shared_candidate[i] = 0u;
    t->authenticated[i] = false;
    memset(t->slot_key_ids[i], 0, sizeof(t->slot_key_ids[i]));
    core_app_combat_close(t->combat_runtime, t->keys[i]);
    t->combat_keys[i] = 0u;
    if (t->closing[i]) return;
    net_aspect_close(t, i);
    net_prediction_close(t, i);
    net_world_close(t, i);
    t->closing[i] = true;
    (void)break_session_manager_close(t->manager, t->keys[i], 0u);
    (void)break_net_reactor_close(t->reactor, t->keys[i]);
}

static void net_sync_sessions(CoreAppNetTransport *t, u32 tick) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        BreakConnectionKey key = t->keys[i];
        if (key == 0u || t->closing[i]) continue;
        BreakSessionState state = break_session_manager_state(t->manager, key);
        if (state == BREAK_SESSION_AUTHENTICATED && !t->authenticated[i]) {
            char line[160];
            t->authenticated[i] = true;
            t->session_ids[i] = break_session_manager_session_id(t->manager, key);
            /* auth is always installed, so AUTHENTICATED implies AUTH v2 and a
             * key_id; a false return would leave the zeroed id. */
            (void)break_session_manager_key_id(t->manager, key, t->slot_key_ids[i]);
            if (t->identity_remote) net_identity_remote_event(t, "pending", "resolve");
            if (t->identity_directory_shared) {
                bool nonzero = false;
                for (u32 b = 0u; b < 8u; ++b) nonzero = nonzero || t->slot_key_ids[i][b] != 0u;
                if (nonzero) {
                    t->identity_shared_pending[i] = true;
                    t->identity_shared_candidate[i] = i;
                    net_identity_shared_resolve_slot(t, i);
                } else {
                    CoreAppIdentitySharedOutcome outcome;
                    outcome.result = CORE_APP_IDENTITY_SHARED_FAILED;
                    outcome.stage = CORE_APP_IDENTITY_SHARED_STAGE_WRITE;
                    outcome.changed = false;
                    net_identity_shared_observe(t, outcome, NET_IDENTITY_SHARED_REGISTER);
                }
            }
            t->reclaim_pending[i] = true;
            t->stats.authenticated++;
            snprintf(line, sizeof(line),
                     "COREAPPTRACE version=1 event=network_session result=authenticated"
                     " session=%llu tick=%u\n",
                     (unsigned long long)t->session_ids[i], tick);
            net_trace(t, line);
            if (t->combat && !net_combat_open_slot(t, i)) {
                net_close_slot(t, i);
                continue;
            }
        } else if (state == BREAK_SESSION_CLOSING || state == BREAK_SESSION_CLOSED ||
                   state == BREAK_SESSION_UNKNOWN) {
            net_close_slot(t, i);
        } else if (!t->authenticated[i] &&
                   time_microseconds() - t->opened_us[i] >=
                       (u64)CORE_APP_NET_AUTH_DEADLINE_MS * 1000u) {
            t->stats.auth_timeouts++;
            net_close_slot(t, i);
        }
    }
    if (t->identity_shared_sync_pending) {
        CoreAppIdentitySharedOutcome refreshed =
            core_app_identity_shared_refresh(t->identity_directory_shared);
        net_identity_shared_observe(t, refreshed, NET_IDENTITY_SHARED_REFRESH);
        if (refreshed.result == CORE_APP_IDENTITY_SHARED_OK) {
            for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
                net_identity_shared_resolve_slot(t, i);
            }
        }
        t->identity_shared_sync_pending = false;
    }
    net_reclaim_identity_slots(t);
}

/* Ordinary prediction advances one integer body per inbox input. Level-users
 * only queue input bytes and their tick here; the CoreAppThread commits the
 * character and emits its state after the real level step succeeds. */
static bool net_prediction_apply(void *user, BreakConnectionKey connection, u64 tick,
                                 const void *input) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    const u8 *input_bytes = (const u8 *)input;
    int slot = net_slot_find(t, connection);
    /* the session only applies inputs for connections net_prediction_open
     * opened, so a known key always has prediction_open set */
    if (slot < 0 || !input) return false;
    if (t->level_users) {
        const i32 ax = (i32)net_world_prediction_get_u32(input_bytes);
        const i32 ay = (i32)net_world_prediction_get_u32(input_bytes + 4u);
        const i32 az = (i32)net_world_prediction_get_u32(input_bytes + 8u);
        u32 *count = &t->level_user_count[slot];
        u32 index;
        if (ax < -CORE_APP_PREDICTION_MAX_ACCEL || ax > CORE_APP_PREDICTION_MAX_ACCEL ||
            ay < -CORE_APP_PREDICTION_MAX_ACCEL || ay > CORE_APP_PREDICTION_MAX_ACCEL ||
            az < -CORE_APP_PREDICTION_MAX_ACCEL || az > CORE_APP_PREDICTION_MAX_ACCEL) {
            return false;
        }
        /* A level user's third axis carries its buttons (0 or 1: interact
         * held); the character moves in the plane and never reads it. */
        if (az != 0 && az != (i32)CORE_APP_LEVEL_USER_BUTTON_INTERACT) return false;
        if (*count == CORE_APP_LEVEL_USERS_MAX) {
            t->level_user_queue_dropped++;
            return false;
        }
        index = (t->level_user_head[slot] + *count) % CORE_APP_LEVEL_USERS_MAX;
        t->level_user_input_ticks[slot][index] = tick;
        memcpy(t->level_user_inputs[slot][index], input, CORE_APP_PREDICTION_INPUT_BYTES);
        (*count)++;
        t->level_user_accepted++;
        return true;
    }
    return core_app_prediction_step(NULL, t->prediction_bodies[slot], input,
                                    t->prediction_bodies[slot]);
}

static CoreAppPredictionContextSendResult net_prediction_context_send(
    void *user, u64 connection, const u8 *data, usize size) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    BreakNetSendResult result = break_net_reactor_send(t->reactor, connection,
                                                       BREAK_NET_MESSAGE_ID_PREDICTION_CONTEXT,
                                                       1u, data, size);
    switch (result) {
        case BREAK_NET_SEND_OK: return CORE_APP_PREDICTION_CONTEXT_SEND_ACCEPTED;
        case BREAK_NET_SEND_OVERLOAD: return CORE_APP_PREDICTION_CONTEXT_SEND_OVERLOAD;
        case BREAK_NET_SEND_CLOSED: return CORE_APP_PREDICTION_CONTEXT_SEND_CLOSED;
        default: return CORE_APP_PREDICTION_CONTEXT_SEND_INVALID;
    }
}

static bool net_prediction_context_tick(void *user, u64 connection, u64 *out_next_tick) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    int slot = net_slot_find(t, connection);
    u64 committed;
    if (!out_next_tick || slot < 0 || !net_slot_sendable(t, (u32)slot)) return false;
    committed = t->level_user_committed_tick[slot];
    if (committed == UINT64_MAX) return false;
    *out_next_tick = committed + 1u;
    return true;
}

static bool net_prediction_context_ready(void *user, u64 connection) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    int slot = net_slot_find(t, connection);
    return slot >= 0 && net_slot_sendable(t, (u32)slot);
}

static void net_prediction_context_publish(void *user, u32 tick, u64 level_generation,
                                           const PhysicsWorld *physics) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    (void)tick;
    if (t->prediction_context_driver) {
        (void)core_app_prediction_context_driver_publish(t->prediction_context_driver, physics,
                                                         level_generation);
    }
}

static void net_prediction_context_unbind(void *user, u64 level_generation) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (!t) return;
    t->character_unbound_level = level_generation;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (t->keys[i] != 0u) net_release_slot(t, i, true);
    }
    if (t->prediction_context_driver) {
        core_app_prediction_context_driver_reset(t->prediction_context_driver, level_generation);
    }
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        net_prediction_reset_character(t, i);
    }
}

static void net_character_prediction(void *user, u64 level_generation,
                                     const CoreAppLevelUsers *users,
                                     const PhysicsWorld *physics) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    u64 fingerprint = 0u;
    if (!t || !t->level_users || !users || !physics || level_generation == 0u ||
        level_generation == t->character_unbound_level ||
        !physics_replay_context_fingerprint(physics, &fingerprint)) {
        return;
    }
    for (u32 i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        CoreAppCharacterPredictionState current;
        u8 encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
        BreakNetSendResult result;
        if (!t->prediction_open[i] || !net_slot_sendable(t, i) ||
            !users->slots[i].live || users->slots[i].session != t->session_ids[i]) {
            continue;
        }
        current.character = users->slots[i].character;
        current.collision_context_fingerprint = fingerprint;
        if (!core_app_character_prediction_encode(&current, encoded, sizeof(encoded))) continue;
        memcpy(t->prediction_bodies[i], encoded, sizeof(encoded));
        t->character_state_valid[i] = true;

        if (t->character_sent_valid[i] &&
            t->prediction_sent_tick[i] == t->level_user_committed_tick[i] &&
            memcmp(t->character_sent_states[i], encoded, sizeof(encoded)) == 0) {
            continue;
        }
        result = break_prediction_session_send_snapshot_stepped(
            t->prediction_session, t->keys[i], t->level_user_committed_tick[i],
            users->slots[i].steps, t->prediction_bodies[i]);
        if (result == BREAK_NET_SEND_OK) {
            memcpy(t->character_sent_states[i], encoded, sizeof(encoded));
            t->character_sent_valid[i] = true;
            t->prediction_sent_tick[i] = t->level_user_committed_tick[i];
        } else if (result == BREAK_NET_SEND_OVERLOAD) {
            t->stats.send_overloads++;
        } else if (result == BREAK_NET_SEND_CLOSED) {
            t->stats.send_closed++;
        }
    }
}

static bool net_prediction_create(CoreAppNetTransport *t) {
    BreakPredictionSessionConfig config;
    memset(&config, 0, sizeof(config));
    config.reactor = t->reactor;
    config.max_connections = CORE_APP_NET_MAX_CONNECTIONS;
    config.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    config.state_size = t->level_users ? CORE_APP_CHARACTER_PREDICTION_STATE_BYTES
                                       : CORE_APP_PREDICTION_STATE_BYTES;
    config.apply = net_prediction_apply;
    config.apply_user = t;
    t->prediction_session = break_prediction_session_create(&config);
    if (!t->prediction_session ||
        !break_prediction_session_attach(t->prediction_session, t->manager)) {
        return false;
    }
    if (t->level_users) {
        CoreAppPredictionContextDriverConfig context_config;
        memset(&context_config, 0, sizeof(context_config));
        context_config.max_connections = CORE_APP_NET_MAX_CONNECTIONS;
        context_config.user = t;
        context_config.send = net_prediction_context_send;
        context_config.next_input_tick = net_prediction_context_tick;
        context_config.ready = net_prediction_context_ready;
        t->prediction_context_driver =
            core_app_prediction_context_driver_create(&context_config);
        if (!t->prediction_context_driver) return false;
    }
    return true;
}

static bool net_prediction_open(CoreAppNetTransport *t, u32 slot, BreakConnectionKey key) {
    if (!t->prediction) return true;
    if (!break_prediction_session_open(t->prediction_session, key, 1u)) return false;
    if (t->level_users &&
        !core_app_prediction_context_driver_open(t->prediction_context_driver, key)) {
        (void)break_prediction_session_close(t->prediction_session, key);
        return false;
    }
    net_prediction_reset_character(t, slot);
    t->prediction_open[slot] = true;
    t->prediction_stats.opened++;
    return true;
}

static void net_prediction_close(CoreAppNetTransport *t, u32 slot) {
    if (!t->prediction_open[slot]) return;
    core_app_prediction_context_driver_close(t->prediction_context_driver, t->keys[slot]);
    (void)break_prediction_session_close(t->prediction_session, t->keys[slot]);
    t->prediction_open[slot] = false;
    t->prediction_stats.closed++;
    net_prediction_reset_character(t, slot);
    memset(&t->level_user_states[slot], 0, sizeof(t->level_user_states[slot]));
    (void)net_world_write_prediction_slot(t, slot);
}

static void net_prediction_close_all(CoreAppNetTransport *t) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) net_prediction_close(t, i);
}

static void net_prediction_destroy(CoreAppNetTransport *t) {
    core_app_prediction_context_driver_destroy(t->prediction_context_driver);
    t->prediction_context_driver = NULL;
    break_prediction_session_destroy(t->prediction_session);
    t->prediction_session = NULL;
}

/* Sends a snapshot when the body advanced since the last one. A refused
 * send (queue full) is retried on a later tick. */
static void net_prediction_send(CoreAppNetTransport *t) {
    if (!t->prediction || t->level_users) return;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        u64 last = 0u;
        if (!t->prediction_open[i] || !net_slot_sendable(t, i) ||
            !break_prediction_session_last_tick(t->prediction_session, t->keys[i], &last) ||
            last == t->prediction_sent_tick[i]) {
            continue;
        }
        if (break_prediction_session_send_snapshot(t->prediction_session, t->keys[i],
                                                   t->prediction_bodies[i]) ==
            BREAK_NET_SEND_OK) {
            t->prediction_sent_tick[i] = last;
        }
    }
}

static void net_pump(CoreAppNetTransport *t, int timeout_ms, u32 *budget, u32 tick) {
    BreakNetEvent event;
    if (t->identity_remote) {
        core_app_identity_remote_step(t->identity_remote);
        net_identity_remote_observe(t);
    }
    if (break_net_reactor_event_queue_empty(t->reactor)) {
        (void)break_net_reactor_step(t->reactor, timeout_ms);
    }
    while (*budget > 0u && break_net_reactor_poll_event(t->reactor, &event) == BREAK_NET_EVENT_OK) {
        bool session_applied = false;
        (*budget)--;
        if (event.type == BREAK_NET_EVENT_SEND_DRAINED) {
            /* Flow-control notice only; the session layer has no use for it. */
            break_net_event_release(&event);
            continue;
        }
        if (event.type == BREAK_NET_EVENT_CONNECTION_OPENED) {
            int slot = -1;
            int previous_slot = net_slot_find(t, event.connection_key);
            CoreAppNetWorldTransitionResult world_result = NET_WORLD_TRANSITION_OK;
            if (previous_slot >= 0) {
                BreakSessionId previous_id = break_session_manager_session_id(
                    t->manager, event.connection_key);
                (void)break_session_manager_apply_adapter_event(t->manager, &event);
                session_applied = true;
                if (break_session_manager_state(t->manager, event.connection_key) ==
                        BREAK_SESSION_NEW &&
                    break_session_manager_session_id(t->manager, event.connection_key) !=
                        previous_id) {
                    net_release_slot(t, (u32)previous_slot, false);
                    t->stats.closed++;
                }
            }
            if (!t->admission_open || net_slot_find(t, event.connection_key) >= 0 ||
                (slot = net_slot_add(t, event.connection_key)) < 0) {
                t->stats.refused++;
                (void)break_net_reactor_close(t->reactor, event.connection_key);
                break_net_event_release(&event);
                continue;
            }
            if (!net_aspect_open(t, (u32)slot, event.connection_key) ||
                !net_prediction_open(t, (u32)slot, event.connection_key) ||
                (world_result = net_world_open(t, (u32)slot, event.connection_key)) ==
                    NET_WORLD_TRANSITION_REJECTED) {
                net_world_close(t, (u32)slot);
                net_prediction_close(t, (u32)slot);
                net_aspect_close(t, (u32)slot);
                t->keys[slot] = 0u;
                t->closing[slot] = false;
                net_slot_record_identity(t, slot);
                physics_sync_baseline_release(&t->physics_baselines[slot]);
                t->stats.refused++;
                (void)break_net_reactor_close(t->reactor, event.connection_key);
                break_net_event_release(&event);
                continue;
            }
            if (world_result == NET_WORLD_TRANSITION_PENDING) {
                t->world_admission_pending[slot] = true;
            } else {
                t->stats.opened++;
            }
        }
        if (!session_applied) {
            (void)break_session_manager_apply_adapter_event(t->manager, &event);
        }
        if (event.type == BREAK_NET_EVENT_CONNECTION_CLOSED ||
            event.type == BREAK_NET_EVENT_TRANSPORT_ERROR) {
            int slot = net_slot_find(t, event.connection_key);
            if (slot >= 0) {
                net_release_slot(t, (u32)slot, false);
                t->stats.closed++;
            }
        }
        break_net_event_release(&event);
    }
    if (break_net_reactor_event_queue_empty(t->reactor)) {
        (void)break_session_manager_poll(t->manager, 32u);
    }
    net_sync_sessions(t, tick);
}

/* A slot may receive a snapshot only while its key still names the session
 * that authenticated. Connection keys are reused with transport slots, so a
 * close still waiting in the event queue could otherwise let a new,
 * unauthenticated connection inherit the old key. */
static bool net_slot_live(const CoreAppNetTransport *t, u32 i) {
    BreakConnectionKey key = t->keys[i];
    return key != 0u && t->authenticated[i] && !t->closing[i] &&
           break_session_manager_state(t->manager, key) == BREAK_SESSION_AUTHENTICATED &&
           break_session_manager_session_id(t->manager, key) == t->session_ids[i];
}

/* Everything else waits for the welcome, so it is the first application
 * message a peer receives after AUTH. */
static bool net_slot_sendable(const CoreAppNetTransport *t, u32 i) {
    return t->welcomed[i] && net_slot_live(t, i);
}

static void net_aspect_track_level(CoreAppNetTransport *t, u64 level_generation) {
    if (t->aspect_replication_state && level_generation > t->aspect_level_generation) {
        t->aspect_level_generation = level_generation;
    }
}

static BreakRuntimeError net_aspect_sync_slot(CoreAppNetTransport *t, u32 slot) {
    BreakAoIResult *aoi = &t->aspect_aoi[slot];
    BreakAoIScope *scope = &t->aspect_scopes[slot];
    BreakAoIEntityId ids[CORE_APP_ASPECT_OBJECT_COUNT];
    usize count;
    BreakRuntimeError result;
    if (!break_aoi_compute(t->aspect_index, NULL, 0u, scope, aoi)) return BREAK_RUNTIME_FAILED;
    if (t->aspect_synced_level[slot] == 0u) {
        t->aspect_synced_level[slot] = t->aspect_level_generation;
    } else if (t->aspect_level_generation > t->aspect_synced_level[slot]) {
        result = break_aspect_replication_force_baseline(
            t->aspect_replication_state, t->keys[slot]);
        if (result != BREAK_RUNTIME_OK) return result;
        t->aspect_stats.level_baselines++;
        t->aspect_synced_level[slot] = t->aspect_level_generation;
    }
    result = break_aspect_replication_sync_default(t->aspect_replication_state, t->keys[slot], aoi);
    if (result != BREAK_RUNTIME_OK) return result;
    count = aoi->enter_count + aoi->stay_count;
    if (count > CORE_APP_ASPECT_OBJECT_COUNT) return BREAK_RUNTIME_FAILED;
    for (usize i = 0u; i < aoi->enter_count; ++i) ids[i] = aoi->enter[i];
    for (usize i = 0u; i < aoi->stay_count; ++i) ids[aoi->enter_count + i] = aoi->stay[i];
    if (!break_aoi_scope_assign(scope, ids, count)) return BREAK_RUNTIME_FAILED;
    return BREAK_RUNTIME_OK;
}

static void net_aspect_sync_sendable(CoreAppNetTransport *t) {
    if (!t->aspect_replication_state) return;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (t->aspect_open[i] && t->aspect_initial_csnp_sent[i] &&
            t->aspect_csnp_level[i] == t->aspect_level_generation && net_slot_sendable(t, i)) {
            (void)net_aspect_sync_slot(t, i);
        }
    }
}

static void net_aspect_sync_advanced(CoreAppNetTransport *t) {
    if (!t->aspect_replication_state) return;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (t->aspect_open[i] && t->aspect_initial_csnp_sent[i] &&
            t->aspect_synced_level[i] != 0u &&
            t->aspect_synced_level[i] < t->aspect_level_generation &&
            t->aspect_csnp_level[i] == t->aspect_level_generation && net_slot_sendable(t, i)) {
            (void)net_aspect_sync_slot(t, i);
        }
    }
}

/* Copies a frame the receiver accepted so net_send_pending can relay it.
 * The source is the session manager's id for the connection: voice can be
 * applied in the same batch as AUTH, before net_sync_sessions records the
 * slot's own id. */
static void net_voice_relay_queue(CoreAppNetTransport *t, BreakConnectionKey connection,
                                  const void *data, usize size) {
    BreakSessionId source = break_session_manager_session_id(t->manager, connection);
    if (source == 0u || size == 0u || size > CORE_APP_VOICE_RELAY_MAX_FRAME_BYTES) return;
    if (t->relay_count >= CORE_APP_NET_VOICE_RELAY_QUEUE) {
        t->stats.voice_relay_dropped++;
        return;
    }
    u32 tail = (t->relay_head + t->relay_count) % CORE_APP_NET_VOICE_RELAY_QUEUE;
    CoreAppNetRelayFrame *entry = &t->relay_queue[tail];
    entry->source = source;
    entry->size = (u32)size;
    memcpy(entry->bytes, data, size);
    t->relay_count++;
}

static bool net_voice_muted(const CoreAppNetTransport *t, u32 slot, BreakSessionId source) {
    for (u32 i = 0u; i < t->voice_mute_count[slot]; ++i) {
        if (t->voice_mutes[slot][i] == source) return true;
    }
    return false;
}

/* Sends every queued frame to each sendable slot except its source, so
 * voice_frames_relayed counts one per recipient. A peer welcomed after a
 * frame was queued still receives it. Only called from net_send_pending,
 * after the event queue is empty. */
static void net_send_voice_relay(CoreAppNetTransport *t) {
    while (t->relay_count > 0u) {
        const CoreAppNetRelayFrame *entry = &t->relay_queue[t->relay_head];
        usize size = 0u;
        bool encoded = core_app_voice_relay_encode(entry->source, entry->bytes, entry->size,
                                                   t->relay_wire, sizeof(t->relay_wire),
                                                   &size) == CORE_APP_SNAPSHOT_OK;
        for (u32 i = 0u; encoded && i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
            if (!net_slot_sendable(t, i) || t->session_ids[i] == entry->source) continue;
            if (net_voice_muted(t, i, entry->source)) {
                t->stats.voice_frames_muted++;
                continue;
            }
            BreakNetSendResult sent = break_net_reactor_send(
                t->reactor, t->keys[i], CORE_APP_VOICE_RELAY_MESSAGE_ID, 1u, t->relay_wire,
                size);
            if (sent == BREAK_NET_SEND_OK) t->stats.voice_frames_relayed++;
            else if (sent == BREAK_NET_SEND_OVERLOAD) t->stats.send_overloads++;
            else t->stats.send_closed++;
        }
        if (!encoded) t->stats.voice_relay_dropped++;
        t->relay_head = (t->relay_head + 1u) % CORE_APP_NET_VOICE_RELAY_QUEUE;
        t->relay_count--;
    }
}

/* A peer mutes or unmutes one source session in the relay to itself. Both
 * are idempotent. A payload that does not decode, or a mute when the list
 * is full, is counted and keeps the session open. */
static bool net_on_voice_mute(BreakConnectionKey connection, const BreakNetOwnedMessage *message,
                              void *user) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    int slot = net_slot_find(t, connection);
    if (slot < 0 || t->closing[slot]) return false;
    u64 target = 0u;
    bool muted = false;
    if (core_app_voice_mute_decode((const u8 *)message->data, message->size, &target, &muted) !=
        CORE_APP_SNAPSHOT_OK) {
        t->stats.voice_mute_rejected++;
        return true;
    }
    t->stats.voice_mute_requests++;
    BreakSessionId *list = t->voice_mutes[slot];
    u32 *count = &t->voice_mute_count[slot];
    for (u32 i = 0u; i < *count; ++i) {
        if (list[i] != target) continue;
        if (!muted) list[i] = list[--*count];
        return true;
    }
    if (!muted) return true;
    if (*count >= CORE_APP_NET_VOICE_MUTE_CAPACITY) {
        t->stats.voice_mute_rejected++;
        return true;
    }
    list[(*count)++] = target;
    return true;
}

/* Peer voice is decoded into the connection's jitter buffer at once, so the
 * receiver's inbox never holds more than this one message. The session
 * layer already admits 0x4006 only after AUTH; a slot that is closing (or
 * that no longer exists) refuses it. A frame over the connection's voice
 * rate limit is counted and dropped before it is decoded or relayed.
 * Malformed, duplicate and stale frames are counted by the receiver and
 * keep the session open. */
static bool net_on_voice(BreakConnectionKey connection, const BreakNetOwnedMessage *message,
                         void *user) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    int slot = net_slot_find(t, connection);
    if (slot < 0 || t->closing[slot]) return false;
    if (message->size == 0u) {
        t->stats.voice_frames_dropped++;
        return true;
    }
    const u64 now_ms = time_microseconds() / 1000u;
    if (!t->voice_rate_ready[slot]) {
        t->voice_rate_ready[slot] = break_msg_rate_init(
            &t->voice_rates[slot], CORE_APP_NET_VOICE_RATE_PER_SEC,
            CORE_APP_NET_VOICE_RATE_BURST,
            CORE_APP_NET_VOICE_RATE_PER_SEC * BREAK_NET_CORE_VOICE_MAX_PAYLOAD,
            CORE_APP_NET_VOICE_RATE_BURST * BREAK_NET_CORE_VOICE_MAX_PAYLOAD, now_ms);
        if (!t->voice_rate_ready[slot]) return false;
    }
    if (break_msg_rate_admit(&t->voice_rates[slot], (u32)message->size, now_ms) !=
        BREAK_MSG_RATE_OK) {
        t->stats.voice_frames_rate_limited++;
        return true;
    }
    if (!t->voice_receivers[slot]) {
        BreakVoiceStreamConfig config;
        memset(&config, 0, sizeof(config));
        config.sample_rate = 48000u;
        config.channels = 1u;
        config.sample_count = BREAK_VOICE_MAX_SAMPLES;
        config.jitter_delay_ms = CORE_APP_NET_VOICE_DELAY_MS;
        config.jitter_capacity = CORE_APP_NET_VOICE_JITTER_FRAMES;
        config.queue_capacity = CORE_APP_NET_VOICE_QUEUE;
        if (break_voice_receiver_create(NULL, &config, &t->voice_receivers[slot]) !=
            BREAK_RUNTIME_OK) {
            return false;
        }
    }
    BreakVoiceReceiver *receiver = t->voice_receivers[slot];
    BreakVoiceReceiverStats before;
    BreakVoiceReceiverStats after;
    if (break_voice_receiver_stats(receiver, &before) != BREAK_RUNTIME_OK ||
        break_voice_receiver_push(receiver, message->data, (u32)message->size) !=
            BREAK_RUNTIME_OK ||
        break_voice_receiver_pump(receiver, 1u, now_ms) != BREAK_RUNTIME_OK) {
        return false;
    }
    if (t->voice_relay && break_voice_receiver_stats(receiver, &after) == BREAK_RUNTIME_OK &&
        after.accepted > before.accepted) {
        net_voice_relay_queue(t, connection, message->data, message->size);
    }
    return true;
}

/* Tells each newly authenticated peer the session number this server's
 * trace names it by. A send that fails is retried on the next pump. */
static void net_send_welcomes(CoreAppNetTransport *t) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (t->welcomed[i] || !net_slot_live(t, i)) continue;
        u8 wire[CORE_APP_SESSION_WELCOME_BYTES];
        usize size = 0u;
        if (core_app_session_welcome_encode(t->session_ids[i], wire, sizeof(wire), &size) !=
            CORE_APP_SNAPSHOT_OK) {
            continue;
        }
        BreakNetSendResult sent = break_net_reactor_send(
            t->reactor, t->keys[i], CORE_APP_SESSION_WELCOME_MESSAGE_ID, 1u, wire, size);
        if (sent == BREAK_NET_SEND_OK) {
            t->welcomed[i] = true;
            t->stats.session_welcomes_sent++;
        } else if (sent == BREAK_NET_SEND_OVERLOAD) {
            t->stats.send_overloads++;
        } else {
            t->stats.send_closed++;
        }
    }
}

static void net_send_clock_replies(CoreAppNetTransport *t) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (!t->clock_probe_pending[i]) continue;
        t->clock_probe_pending[i] = false;
        if (!net_slot_sendable(t, i)) continue;
        CoreAppClockProbe request = t->clock_probes[i];
        CoreAppClockProbe reply;
        u8 wire[CORE_APP_CLOCK_PROBE_BYTES];
        usize size = 0u;
        u64 t1 = request.t1;
        request.t1 = 0u;
        if (core_app_clock_probe_answer(&request, t1, time_microseconds(), &reply) !=
                CORE_APP_SNAPSHOT_OK ||
            core_app_clock_probe_encode(&reply, wire, sizeof(wire), &size) !=
                CORE_APP_SNAPSHOT_OK) {
            continue;
        }
        BreakNetSendResult sent = break_net_reactor_send(
            t->reactor, t->keys[i], CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u, wire, size);
        if (sent == BREAK_NET_SEND_OK) t->stats.clock_probes_answered++;
        else if (sent == BREAK_NET_SEND_OVERLOAD) t->stats.send_overloads++;
        else t->stats.send_closed++;
    }
}

/* One outstanding request per peer. A request unanswered for TIMEOUT_TICKS
 * is dropped; the next one is sent once INTERVAL_TICKS have passed. A tick
 * counter that went backwards (a new level) counts as elapsed. */
static void net_send_clock_requests(CoreAppNetTransport *t) {
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (!net_slot_sendable(t, i)) continue;
        CoreAppNetClockState *clock = &t->clock[i];
        u32 tick = t->current_tick;
        bool restarted = tick < clock->last_probe_tick;
        u32 elapsed = restarted ? UINT32_MAX : tick - clock->last_probe_tick;
        if (clock->outstanding) {
            if (elapsed < CORE_APP_NET_CLOCK_PROBE_TIMEOUT_TICKS) continue;
            clock->outstanding = false;
            t->stats.clock_probes_lost++;
        }
        if (clock->probed && elapsed < CORE_APP_NET_CLOCK_PROBE_INTERVAL_TICKS) continue;
        u64 now = time_microseconds();
        CoreAppClockProbe request = {CORE_APP_CLOCK_PROBE_REQUEST, now, 0u, 0u};
        u8 wire[CORE_APP_CLOCK_PROBE_BYTES];
        usize size = 0u;
        if (core_app_clock_probe_encode(&request, wire, sizeof(wire), &size) !=
            CORE_APP_SNAPSHOT_OK) {
            continue;
        }
        BreakNetSendResult sent = break_net_reactor_send(
            t->reactor, t->keys[i], CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u, wire, size);
        if (sent == BREAK_NET_SEND_OK) {
            clock->outstanding = true;
            clock->outstanding_t0 = now;
            clock->last_probe_tick = tick;
            clock->probed = true;
            t->stats.clock_probes_sent++;
        } else if (sent == BREAK_NET_SEND_OVERLOAD) {
            t->stats.send_overloads++;
        } else {
            t->stats.send_closed++;
        }
    }
}

static void net_send_pending(CoreAppNetTransport *t) {
    CoreAppSnapshot *snapshot = &t->scratch_snapshot;
    u8 *wire = t->scratch_wire;
    /* Unprocessed events may include a close for a key that a new
     * connection already reuses; hold snapshots until the queue is empty. */
    if (!break_net_reactor_event_queue_empty(t->reactor)) return;
    net_send_welcomes(t);
    net_aspect_sync_sendable(t);
    net_send_voice_relay(t);
    net_send_clock_replies(t);
    if (t->producing) net_send_clock_requests(t);
    while (core_app_snapshot_outbox_pop(&t->outbox, snapshot)) {
        usize size = 0u;
        usize capacity = CORE_APP_SNAPSHOT_MAX_BYTES;
#ifdef CORE_APP_NET_TRANSPORT_TESTING
        if (t->snapshot_fail_next_encode) {
            t->snapshot_fail_next_encode = false;
            capacity = 0u;
        }
#endif
        if (core_app_snapshot_encode(snapshot, wire, capacity, &size) != CORE_APP_SNAPSHOT_OK) {
            continue;
        }
        for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
            if (!net_slot_sendable(t, i)) continue;
#ifdef CORE_APP_NET_TRANSPORT_TESTING
            if (t->snapshot_overload_next_send) {
                t->snapshot_overload_next_send = false;
                while (break_net_reactor_outbound_count(t->reactor) <
                       BREAK_NET_OUTBOUND_QUEUE_CAPACITY) {
                    if (break_net_reactor_send(t->reactor, t->keys[i],
                                               BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u) !=
                        BREAK_NET_SEND_OK) {
                        break;
                    }
                }
            }
#endif
            BreakNetSendResult sent = break_net_reactor_send(
                t->reactor, t->keys[i], CORE_APP_SNAPSHOT_MESSAGE_ID,
                CORE_APP_SNAPSHOT_PROTOCOL_VERSION, wire, size);
            if (sent == BREAK_NET_SEND_OK) {
                t->stats.snapshots_sent++;
                t->aspect_initial_csnp_sent[i] = true;
                t->aspect_csnp_level[i] = snapshot->level_generation;
            } else if (sent == BREAK_NET_SEND_OVERLOAD) t->stats.send_overloads++;
            else t->stats.send_closed++;
        }
    }
    net_aspect_sync_advanced(t);
    if (!t->physics_report_pending) return;
    t->physics_report_pending = false;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (!net_slot_sendable(t, i)) continue;
        BreakNetSendResult sent = break_net_reactor_send(
            t->reactor, t->keys[i], BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT, 1u,
            t->physics_report, sizeof(t->physics_report));
        if (sent == BREAK_NET_SEND_OK) t->stats.physics_reports_sent++;
        else if (sent == BREAK_NET_SEND_OVERLOAD) t->stats.send_overloads++;
        else t->stats.send_closed++;
    }
}

static BreakRuntimeError net_write_port_file(CoreAppNetTransport *t, u16 port) {
    char text[16];
    int length = snprintf(text, sizeof(text), "%u\n", (unsigned)port);
    PlatformAtomicWriter *writer = platform_atomic_writer_open(t->port_file);
    if (!writer) return BREAK_RUNTIME_FAILED;
    if (length <= 0 || !platform_atomic_writer_write(writer, text, (usize)length)) {
        platform_atomic_writer_abort(writer);
        return BREAK_RUNTIME_FAILED;
    }
    PlatformAtomicCommitResult committed = platform_atomic_writer_commit_status(writer);
    if (committed != PLATFORM_ATOMIC_SUCCESS_DURABLE &&
        committed != PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN) {
        return BREAK_RUNTIME_FAILED;
    }
    /* The reader only needs the file to exist; durability does not matter. */
    t->port_file_written = true;
    return BREAK_RUNTIME_OK;
}

static const BreakRuntimeBusKind k_net_event_kind = {
    CORE_APP_NET_EVENT_KIND, CORE_APP_NET_EVENT_VERSION, CORE_APP_NET_EVENT_SIZE,
    "core_app.net.event", true, 0u};

static void net_put(u8 *p, u64 v, u32 bytes) {
    for (u32 i = 0u; i < bytes; ++i) p[i] = (u8)(v >> (8u * i));
}

static u64 net_get(const u8 *p, u32 bytes) {
    u64 v = 0u;
    for (u32 i = 0u; i < bytes; ++i) v |= (u64)p[i] << (8u * i);
    return v;
}

/* Reactor event hook: runs on the stepping thread with no reactor lock. */
static void net_on_reactor_event(void *user, const BreakNetEventInfo *info) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    u8 payload[CORE_APP_NET_EVENT_SIZE] = {0};
    BreakRuntimeMessageView view;
    u32 delivered = 0u;
    if (!t->bus) return;
    net_put(payload, (u64)info->type, 4u);
    net_put(payload + 4, info->reason, 4u);
    net_put(payload + 8, info->connection_key, 8u);
    net_put(payload + 16, info->correlation_id, 8u);
    net_put(payload + 24, (u64)info->payload_size, 8u);
    net_put(payload + 32, info->message_id, 2u);
    payload[34] = info->queued ? 1u : 0u;
    memset(&view, 0, sizeof(view));
    view.kind = CORE_APP_NET_EVENT_KIND;
    view.version = CORE_APP_NET_EVENT_VERSION;
    view.correlation_id = info->correlation_id;
    view.data = payload;
    view.size = sizeof(payload);
    if (break_runtime_bus_publish(t->bus, &view, &delivered) != BREAK_RUNTIME_OK) {
        t->events_undelivered++;
    }
    if (delivered > 0u) t->events_published++;
}

bool core_app_net_event_notice_decode(const void *data, usize size, CoreAppNetEventNotice *out) {
    const u8 *p = (const u8 *)data;
    if (!data || !out || size != CORE_APP_NET_EVENT_SIZE) return false;
    if (p[34] > 1u) return false;
    for (u32 i = 35u; i < CORE_APP_NET_EVENT_SIZE; ++i)
        if (p[i] != 0u) return false;
    out->type = (u32)net_get(p, 4u);
    out->reason = (u32)net_get(p + 4, 4u);
    out->connection_key = net_get(p + 8, 8u);
    out->correlation_id = net_get(p + 16, 8u);
    out->payload_size = net_get(p + 24, 8u);
    out->message_id = (u16)net_get(p + 32, 2u);
    out->queued = p[34] == 1u;
    return true;
}

BreakRuntimeError core_app_net_transport_attach_bus(CoreAppNetTransport *transport,
                                                    BreakRuntimeBus *bus) {
    if (!transport) return BREAK_RUNTIME_INVALID;
    if (transport->started || transport->reactor) return BREAK_RUNTIME_REJECTED;
    if (bus) {
        const BreakRuntimeError registered = break_runtime_bus_register_kind(bus, &k_net_event_kind);
        if (registered == BREAK_RUNTIME_INVALID &&
            break_runtime_bus_kind_matches(bus, &k_net_event_kind) != BREAK_RUNTIME_OK) {
            return BREAK_RUNTIME_REJECTED;
        }
        if (registered != BREAK_RUNTIME_OK && registered != BREAK_RUNTIME_INVALID) return registered;
    }
    transport->bus = bus;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_net_transport_event_stats(CoreAppNetTransport *transport,
                                                     CoreAppNetEventStats *out) {
    if (!transport || !out) return BREAK_RUNTIME_INVALID;
    out->published = transport->events_published;
    out->undelivered = transport->events_undelivered;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError net_destroy(void *user);

static int net_identity_hex_digit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static bool net_identity_directory_record(
    const char *line, u8 loaded[CORE_APP_NET_MAX_CONNECTIONS][8],
    bool seen[CORE_APP_NET_MAX_CONNECTIONS]) {
    char record[128];
    char *end;
    unsigned long slot;
    const char *hex;
    usize length = strlen(line);
    if (length == 0u || line[length - 1u] != '\n' || length >= sizeof(record)) return false;
    memcpy(record, line, length + 1u);
    record[length - 1u] = '\0';
    if (record[0] < '0' || record[0] > '9') return false;
    errno = 0;
    slot = strtoul(record, &end, 10);
    if (errno != 0 || end == record || *end != ' ' || slot >= CORE_APP_NET_MAX_CONNECTIONS) {
        return false;
    }
    hex = end + 1;
    if (strlen(hex) != 16u || seen[slot]) return false;
    for (u32 i = 0u; i < 8u; ++i) {
        int high = net_identity_hex_digit(hex[2u * i]);
        int low = net_identity_hex_digit(hex[2u * i + 1u]);
        if (high < 0 || low < 0) return false;
        loaded[slot][i] = (u8)((high << 4) | low);
    }
    seen[slot] = true;
    return true;
}

/* Loads the directory file written by net_identity_directory_save. A missing
 * file just means the first run. Any malformed content fails the start without
 * changing the live directory. */
static bool net_identity_directory_load(CoreAppNetTransport *t) {
    FILE *file;
    char line[128];
    u8 loaded[CORE_APP_NET_MAX_CONNECTIONS][8];
    bool seen[CORE_APP_NET_MAX_CONNECTIONS];
    bool header = false;
    bool ok = true;
    if (t->identity_directory_file[0] == '\0') return true;
    file = fopen(t->identity_directory_file, "rb");
    if (!file) return errno == ENOENT;
    memset(loaded, 0, sizeof(loaded));
    memset(seen, 0, sizeof(seen));
    while (fgets(line, (int)sizeof(line), file)) {
        if (!header) {
            if (strcmp(line, "# core_app identity directory 1\n") != 0) {
                ok = false;
                break;
            }
            header = true;
            continue;
        }
        if (!net_identity_directory_record(line, loaded, seen)) {
            ok = false;
            break;
        }
    }
    if (!header || ferror(file)) ok = false;
    if (fclose(file) != 0) ok = false;
    if (ok) memcpy(t->identity_directory, loaded, sizeof(t->identity_directory));
    return ok;
}

/* Saves every non-empty directory entry, atomically: a restart must never
 * read a half-written directory. Content equal to the last committed save
 * is not written again. Every attempt is traced with its result; a failed
 * one leaves the last committed content in place and is retried by the
 * next call. A rename whose durability is unknown counts as committed. */
static void net_identity_directory_save(CoreAppNetTransport *t) {
    char text[1024];
    usize at = 0u;
    PlatformAtomicWriter *writer;
    if (t->identity_directory_file[0] == '\0') return;
    at += (usize)snprintf(text + at, sizeof(text) - at, "# core_app identity directory 1\n");
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        /* live identity while the slot is in use, otherwise the last
         * authenticated identity recorded on release */
        const u8 *identity = t->slot_key_ids[i];
        bool nonzero = false;
        for (u32 b = 0u; b < 8u; ++b) nonzero = nonzero || identity[b] != 0u;
        if (!nonzero) {
            identity = t->identity_directory[i];
            for (u32 b = 0u; b < 8u; ++b) nonzero = nonzero || identity[b] != 0u;
        }
        if (!nonzero) continue;
        at += (usize)snprintf(text + at, sizeof(text) - at, "%u ", i);
        for (u32 b = 0u; b < 8u; ++b) {
            at += (usize)snprintf(text + at, sizeof(text) - at, "%02x", identity[b]);
        }
        at += (usize)snprintf(text + at, sizeof(text) - at, "\n");
    }
    if (at == t->identity_directory_saved_size &&
        memcmp(text, t->identity_directory_saved, at) == 0) {
        return;
    }
    writer = platform_atomic_writer_open(t->identity_directory_file);
    if (!writer) {
        net_trace(t, "COREAPPTRACE version=1 event=identity_directory_save"
                     " result=failed stage=open\n");
        return;
    }
    if (!platform_atomic_writer_write(writer, text, at)) {
        platform_atomic_writer_abort(writer);
        net_trace(t, "COREAPPTRACE version=1 event=identity_directory_save"
                     " result=failed stage=write\n");
        return;
    }
    {
        PlatformAtomicCommitResult committed = platform_atomic_writer_commit_status(writer);
        if (committed == PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED) {
            net_trace(t, "COREAPPTRACE version=1 event=identity_directory_save"
                         " result=failed stage=commit\n");
        } else if (committed == PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN) {
            memcpy(t->identity_directory_saved, text, at);
            t->identity_directory_saved_size = at;
            net_trace(t, "COREAPPTRACE version=1 event=identity_directory_save"
                         " result=durability_unknown stage=commit\n");
        } else {
            memcpy(t->identity_directory_saved, text, at);
            t->identity_directory_saved_size = at;
            net_trace(t, "COREAPPTRACE version=1 event=identity_directory_save"
                         " result=saved stage=commit\n");
        }
    }
}

static bool net_combat_open_slot(CoreAppNetTransport *t, u32 slot) {
    if (!t || !t->combat || slot >= CORE_APP_NET_MAX_CONNECTIONS) return false;
    BreakConnectionKey key = t->keys[slot];
    if (key == 0u) return false;
    if (t->combat_keys[slot] == key) return true;
    if (!core_app_combat_open(t->combat_runtime, key)) return false;
    t->combat_keys[slot] = key;
    return true;
}

static void net_combat_trace_rebaseline(CoreAppNetTransport *t) {
    CoreAppCombatStats combat;
    if (core_app_combat_stats(t->combat_runtime, &combat)) {
        t->combat_projectile_trace_generation = t->combat_level_generation;
        t->combat_projectile_trace_count = combat.session.projectiles_launched;
    }
}

static bool net_combat_bind(void *user, const CoreAppCombatBinding *binding) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (!t || !t->combat_runtime || !binding) return false;
    if (!core_app_combat_bind(t->combat_runtime, binding)) {
        t->combat_bind_errors++;
        return false;
    }
    if (t->combat_level_generation != binding->level_generation) {
        t->combat_level_generation = binding->level_generation;
        net_combat_trace_rebaseline(t);
        memset(t->combat_keys, 0, sizeof(t->combat_keys));
    }
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (t->combat_keys[i] == 0u && net_slot_live(t, i) &&
            !net_combat_open_slot(t, i)) {
            net_close_slot(t, i);
        }
    }
    return true;
}

static void net_combat_unbind(void *user, u64 level_generation) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (!t) return;
    core_app_combat_unbind(t->combat_runtime, level_generation);
    if (t->combat_level_generation == level_generation) {
        t->combat_level_generation = 0u;
        net_combat_trace_rebaseline(t);
        memset(t->combat_keys, 0, sizeof(t->combat_keys));
    }
}

static BreakRuntimeError net_start(void *user, FILE *trace) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (!t || t->started || t->reactor || t->keyring || t->enroll ||
        t->identity_directory_shared || t->identity_remote) {
        return BREAK_RUNTIME_INVALID;
    }
    BreakNetReactorConfig reactor_config;
    BreakSessionConfig session_config;
    BreakNetTlsConfig tls;
    CoreAppIdentitySharedConfig identity_config;
    CoreAppIdentitySharedOutcome identity_outcome;
    SnowEndpoint *endpoint = NULL;
    SnowStatus status = SNOW_OK;
    const char *stage = t->keyring_file[0] != '\0' ? "keyring" : "psk";
    t->trace = trace;
    if (t->identity_directory_shared_file[0] != '\0') {
        stage = "identity_directory_shared";
        memset(&identity_config, 0, sizeof(identity_config));
        identity_config.path = t->identity_directory_shared_file;
        identity_config.slot_capacity = CORE_APP_NET_MAX_CONNECTIONS;
        t->identity_shared_ticks = 0u;
        t->identity_shared_sync_pending = false;
        memset(&t->identity_shared_stats, 0, sizeof(t->identity_shared_stats));
        t->identity_shared_trace_valid = false;
        t->identity_directory_shared =
            core_app_identity_shared_create(&identity_config, &identity_outcome);
        net_identity_shared_observe(t, identity_outcome, NET_IDENTITY_SHARED_LOAD);
        if (!t->identity_directory_shared) goto fail;
    } else {
        stage = "identity_directory";
        if (!net_identity_directory_load(t)) goto fail;
    }
    stage = t->keyring_file[0] != '\0' ? "keyring" : "psk";
    if (t->keyring_file[0] != '\0') {
        t->keyring = break_keyring_create(CORE_APP_NET_KEYRING_CAPACITY);
        if (!t->keyring) goto fail;
        if (break_keyring_load_file(t->keyring, t->keyring_file, NULL, NULL) !=
            BREAK_KEYRING_LOAD_OK) {
            goto fail;
        }
        t->keyring_ticks = 0u;
        t->keyring_rejected = false;
    } else if (!core_app_net_take_secret_env(t->psk_env, t->psk, sizeof(t->psk))) {
        goto fail;
    }
    if (t->enroll_codes_file[0] != '\0') {
        stage = "enroll_codes";
        t->enroll = break_enroll_create(t->keyring, BREAK_ENROLL_MAX_CODES,
                                        net_enroll_unix_ms, t);
        if (!t->enroll ||
            !break_enroll_set_persistence(t->enroll, net_enroll_append,
                                          net_enroll_rollback, t) ||
            !break_enroll_load_codes_file(t->enroll, t->enroll_codes_file)) {
            goto fail;
        }
        t->enroll_codes_rejected = false;
    }
    stage = "reactor";
    memset(&reactor_config, 0, sizeof(reactor_config));
    reactor_config.drive_mode = BREAK_NET_DRIVE_STEP;
    reactor_config.max_connections = CORE_APP_NET_MAX_CONNECTIONS;
    t->reactor = break_net_reactor_create(&reactor_config);
    if (t->reactor && t->bus && !break_net_reactor_set_event_hook(t->reactor, net_on_reactor_event, t))
        goto fail;
    if (t->enroll) {
        BreakNetRateLimitConfig limits;
        stage = "enroll_rate";
        memset(&limits, 0, sizeof(limits));
        limits.per_ip_per_minute = t->enroll_per_ip_per_minute;
        if (!break_net_reactor_set_rate_limits(t->reactor, &limits)) goto fail;
        stage = "reactor";
    }
    memset(&session_config, 0, sizeof(session_config));
    session_config.max_sessions = CORE_APP_NET_MAX_CONNECTIONS;
    session_config.first_session_id = 1u;
    t->manager = t->reactor ? break_session_manager_create(&session_config) : NULL;
    if (!t->manager || !break_session_manager_attach_reactor(t->manager, t->reactor) ||
        (t->enroll && !break_session_manager_set_enroll(t->manager, t->enroll)) ||
        !break_session_manager_set_message_handler(t->manager, CORE_APP_SNAPSHOT_MESSAGE_ID,
                                                   net_on_snapshot, t) ||
        !break_session_manager_set_message_handler(
            t->manager, BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_REPORT, net_on_physics_report, t) ||
        !break_session_manager_set_message_handler(t->manager, CORE_APP_CLOCK_PROBE_MESSAGE_ID,
                                                   net_on_clock_probe, t) ||
        !break_session_manager_set_message_handler(t->manager, BREAK_NET_MESSAGE_ID_CORE_VOICE,
                                                   net_on_voice, t) ||
        !break_session_manager_set_message_handler(
            t->manager, BREAK_NET_MESSAGE_ID_CORE_VOICE_MUTE, net_on_voice_mute, t)) {
        goto fail;
    }
    stage = "aspect";
    if (t->aspect_replication &&
        (!net_aspect_create(t) ||
         !break_session_manager_set_message_handler(
             t->manager, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT,
             break_replication_session_handle_message,
             break_aspect_session_bridge(t->aspect_session)))) {
        goto fail;
    }
    stage = "combat";
    if (t->combat) {
        CoreAppCombatTransport combat_transport = {t->manager, t->reactor,
                                                   t->aspect_replication_state, t->aspect_objects,
                                                   t->combat_projectile,
                                                   t->projectile_damage_drop_per_meter,
                                                   t->projectile_damage_drop_min_distance,
                                                   t->combat_weapon_spread,
                                                   t->combat_spread_seed,
                                                   t->combat_auto_revive};
        t->combat_runtime = core_app_combat_create(&combat_transport);
        if (!t->combat_runtime) goto fail;
    }
    stage = "world";
    if (t->world_replication && (!net_world_create(t) || !net_world_register_handlers(t))) {
        goto fail;
    }
    stage = "prediction";
    if (t->prediction && !net_prediction_create(t)) goto fail;
    if (t->identity_directory_address[0] != '\0') {
        stage = "identity_directory_remote";
        BreakIdentityDirectoryClientConfig remote_config = {0};
        BreakIdentityDirectoryClientResult remote_result;
        remote_config.address = t->identity_directory_address;
        remote_config.port = (u16)t->identity_directory_port;
        remote_config.ca_file = t->identity_directory_ca;
        remote_config.cert_file = t->identity_directory_cert;
        remote_config.key_file = t->identity_directory_key;
        remote_config.server_name = t->identity_directory_server_name[0] != '\0'
                                        ? t->identity_directory_server_name
                                        : NULL;
#ifdef CORE_APP_NET_TRANSPORT_TESTING
        remote_config.clock_ms = t->identity_remote_clock_ms;
        remote_config.clock_user = t->identity_remote_clock_user;
#endif
        memset(&t->identity_remote_last_stats, 0, sizeof(t->identity_remote_last_stats));
        t->identity_remote_trace_valid = false;
        t->identity_remote_degraded = false;
        t->identity_remote_conflict_traced = false;
        net_identity_remote_event(t, "bootstrap_started", "bootstrap");
        net_identity_remote_event(t, "listener_deferred", "bootstrap");
        t->identity_remote = core_app_identity_remote_create(&remote_config);
        if (t->identity_remote == NULL) goto fail;
        remote_result = core_app_identity_remote_bootstrap(t->identity_remote);
        if (remote_result != BREAK_IDENTITY_DIRECTORY_CLIENT_OK) {
            net_identity_remote_bootstrap_failed(t, remote_result);
            goto fail;
        }
        t->identity_remote_last_stats = core_app_identity_remote_stats(t->identity_remote);
        t->identity_remote_trace_valid = true;
        net_identity_remote_event(t, "synced", "bootstrap");
        net_identity_remote_event(t, "ready", "bootstrap");
    }
    stage = "bind";
    if (SnowEndpointCreate(&endpoint) != SNOW_OK) goto fail;
    status = SnowEndpointSetHost(endpoint, t->host);
    if (status == SNOW_OK) status = SnowEndpointSetPort(endpoint, (int)t->port);
    if (status == SNOW_OK) status = SnowAcceptorCreate(endpoint, &t->acceptor);
    SnowEndpointDestroy(endpoint);
    if (status != SNOW_OK || SnowAcceptorBind(t->acceptor, 8) != SNOW_OK) goto fail;
    stage = "tls";
    memset(&tls, 0, sizeof(tls));
    tls.cert_file = t->tls_cert;
    tls.key_file = t->tls_key;
    if (!break_net_reactor_set_tls(t->reactor, &tls)) goto fail;
    stage = "acceptor";
    if (!break_net_reactor_set_acceptor(t->reactor, t->acceptor)) goto fail;
    stage = "auth";
    if (t->keyring ? !break_session_set_auth(break_keyring_resolve, t->keyring)
                   : !break_session_set_auth(net_auth_key, t)) {
        goto fail;
    }
    t->auth_installed = true;
    stage = "listen";
    if (!break_net_reactor_start(t->reactor)) goto fail;
    stage = "port_file";
    if (net_write_port_file(t, (u16)SnowEndpointPort(SnowAcceptorEndpoint(t->acceptor))) !=
        BREAK_RUNTIME_OK) {
        goto fail;
    }
    t->started = true;
    t->listening = true;
    t->admission_open = true;
    t->producing = true;
    net_trace(t, "COREAPPTRACE version=1 event=network result=listening tls=1 auth=v2\n");
    return BREAK_RUNTIME_OK;
fail:
    {
        char line[128];
        snprintf(line, sizeof(line),
                 "COREAPPTRACE version=1 event=network result=rejected stage=%s\n", stage);
        net_trace(t, line);
    }
    (void)net_destroy(t);
    return BREAK_RUNTIME_FAILED;
}

static void net_tick(void *user, u32 tick, u64 level_generation,
                     const CoreAppSnapshotEntity *entities, u32 entity_count, u64 physics_hash) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (!t || !t->started) return;
    t->live_generation = level_generation;
    t->current_tick = tick;
    if (t->identity_directory_shared && ++t->identity_shared_ticks >= 60u) {
        t->identity_shared_ticks = 0u;
        t->identity_shared_sync_pending = true;
    }
    if (t->identity_directory_file[0] != '\0' && ++t->identity_directory_ticks >= 60u) {
        t->identity_directory_ticks = 0u;
        net_identity_directory_save(t);
    }
    /* Counted here, not from tick: a level reload restarts the tick. */
    if (t->keyring && ++t->keyring_ticks >= CORE_APP_NET_KEYRING_RELOAD_TICKS) {
        net_keyring_reload(t);
    }
    net_aspect_track_level(t, level_generation);
    if (t->world_replication && !t->world_level_initialized &&
        !net_world_initialize_level(t, level_generation)) {
        t->world_stats.terminal_errors++;
    } else if (t->world_replication && t->world_level_initialized &&
               level_generation > t->world_level_generation) {
        net_world_advance_level(t, level_generation);
    }
    if (t->producing) {
        net_aspect_update(t, entities, entity_count);
        net_world_update(t, entities, entity_count);
        /* A level reload may restart ticks; start a fresh history then. */
        if (!physics_sync_record(&t->physics, tick, physics_hash)) {
            physics_sync_init(&t->physics);
            t->physics_desync_traced = false;
            (void)physics_sync_record(&t->physics, tick, physics_hash);
        }
        t->physics_report_pending = physics_sync_encode_report(
            tick, physics_hash, t->physics_report, sizeof(t->physics_report));
        CoreAppSnapshot *snapshot = &t->scratch_snapshot;
        if (core_app_snapshot_build(snapshot, tick, level_generation,
                                    core_app_snapshot_schema_hash(), entities,
                                    entity_count) == CORE_APP_SNAPSHOT_OK &&
            core_app_snapshot_outbox_push(&t->outbox, snapshot) == CORE_APP_SNAPSHOT_OVER_LIMIT) {
            t->stats.outbox_overloads++;
        }
    }
    u32 budget = CORE_APP_NET_EVENTS_PER_TICK;
    net_pump(t, (int)t->poll_ms, &budget, tick);
    if (t->combat_runtime && !core_app_combat_tick(t->combat_runtime, tick)) {
        t->combat_tick_errors++;
    }
    if (t->combat_runtime &&
        t->combat_projectile_trace_generation == t->combat_level_generation) {
        char line[256];
        CoreAppCombatStats combat;
        if (core_app_combat_stats(t->combat_runtime, &combat) &&
            combat.session.projectiles_launched != t->combat_projectile_trace_count) {
            u64 previous_count = t->combat_projectile_trace_count;
            t->combat_projectile_trace_count = combat.session.projectiles_launched;
            if (combat.session.projectiles_launched != 0u) {
                snprintf(line, sizeof(line),
                         "COREAPPTRACE version=1 event=network_projectile_launch tick=%llu count=%llu\n",
                         (unsigned long long)tick,
                         (unsigned long long)combat.session.projectiles_launched);
                net_trace(t, line);
            }
            if (combat.session.projectiles_launched == previous_count + 1u &&
                combat.session.last_projectile_id != 0u) {
                snprintf(line, sizeof(line),
                         "COREAPPTRACE version=1 event=network_projectile_launch_shot tick=%llu"
                         " projectile=%llu transaction=%llu\n",
                         (unsigned long long)tick,
                         (unsigned long long)combat.session.last_projectile_id,
                         (unsigned long long)combat.session.last_projectile_id);
                net_trace(t, line);
            }
        }
    }
    net_world_update_prediction(t);
    const u64 now_ms = time_microseconds() / 1000u;
    net_aspect_tick_drain(t, now_ms);
    net_world_tick_drain(t, now_ms);
    if (t->producing && break_net_reactor_event_queue_empty(t->reactor)) {
        if (t->world_reliable) {
            net_world_publish_reliable(t);
        } else if (t->world_use_legacy_publish) {
            for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
                if (t->world_open[i] && net_slot_sendable(t, i)) {
                    (void)net_world_publish_slot(t, i);
                }
            }
        } else {
            net_world_publish_runtime(t);
        }
    }
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        net_voice_play(t, i, now_ms, CORE_APP_NET_VOICE_POPS_PER_TICK);
    }
    net_prediction_send(t);
    net_send_pending(t);
}

static BreakRuntimeError net_stop_admission(void *user) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (!t) return BREAK_RUNTIME_INVALID;
    t->admission_open = false;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError net_stop_producers(void *user) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (!t) return BREAK_RUNTIME_INVALID;
    t->producing = false;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError net_drain(void *user) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (!t) return BREAK_RUNTIME_INVALID;
    if (!t->started) return BREAK_RUNTIME_OK;
    net_send_pending(t);
    net_aspect_tick_drain(t, time_microseconds() / 1000u);
    net_world_tick_drain(t, time_microseconds() / 1000u);
    {
        const u64 deadline = time_microseconds() + UINT64_C(1000000);
        for (;;) {
            const u64 now = time_microseconds();
            u32 budget = CORE_APP_NET_EVENTS_PER_TICK;
            bool drained;
            if (now >= deadline) break;
            drained = break_net_reactor_drain(
                t->reactor, deadline - now >= UINT64_C(10000)
                                ? 10u
                                : (u32)((deadline - now) / UINT64_C(1000)));
            net_pump(t, 0, &budget, t->current_tick);
            net_aspect_tick_drain(t, time_microseconds() / 1000u);
            net_world_tick_drain(t, time_microseconds() / 1000u);
            if (drained) break;
        }
    }
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (t->keys[i] != 0u) net_close_slot(t, i);
    }
    for (u32 round = 0u; round < 8u; ++round) {
        u32 budget = CORE_APP_NET_EVENTS_PER_TICK;
        net_pump(t, CORE_APP_NET_DRAIN_STEP_MS, &budget, t->current_tick);
        net_aspect_tick_drain(t, time_microseconds() / 1000u);
        net_world_tick_drain(t, time_microseconds() / 1000u);
        bool open = false;
        for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) open = open || t->keys[i] != 0u;
        if (!open && break_net_reactor_event_queue_empty(t->reactor)) break;
    }
    return BREAK_RUNTIME_OK;
}

static void net_trace_aspect_stats(CoreAppNetTransport *t) {
    BreakAspectSessionStats aspect;
    char line[512];
    if (!t->aspect_replication || !t->aspect_session) return;
    break_aspect_session_stats(t->aspect_session, &aspect);
    snprintf(line, sizeof(line),
             "COREAPPTRACE version=1 event=network_aspect_stats opened=%" PRIu64
             " closed=%" PRIu64 " applied=%zu rejected=%zu drained=%zu"
             " sent_fragments=%" PRIu64 " queue_depth=%zu dropped=%" PRIu64
             " duplicates=%" PRIu64 " pending_bytes=%zu"
             " level_baselines=%" PRIu64 "\n",
             t->aspect_stats.opened, t->aspect_stats.closed, aspect.applied_packets,
             aspect.rejected_packets, aspect.drained_packets, t->aspect_stats.sent_fragments,
             aspect.bridge.completion_count, aspect.bridge.dropped_completions,
             aspect.bridge.duplicate_fragments, aspect.bridge.pending_bytes,
             t->aspect_stats.level_baselines);
    net_trace(t, line);
}

static void net_trace_prediction_context_stats(CoreAppNetTransport *t) {
    CoreAppPredictionContextDriverStats stats;
    char line[256];
    if (!t->level_users || !t->prediction_context_driver) return;
    core_app_prediction_context_driver_stats(t->prediction_context_driver, &stats);
    snprintf(line, sizeof(line),
             "COREAPPTRACE version=1 event=network_prediction_context_stats published=%" PRIu64
             " sent=%" PRIu64 " send_failed=%" PRIu64 " rejected=%" PRIu64
             " pending=%" PRIu64 "\n",
             stats.published, stats.sent, stats.send_failed, stats.rejected, stats.pending);
    net_trace(t, line);
}

static void net_trace_prediction_stats(CoreAppNetTransport *t) {
    BreakPredictionSessionStats prediction;
    char line[512];
    if (!t->prediction || !t->prediction_session) return;
    break_prediction_session_stats(t->prediction_session, &prediction);
    snprintf(line, sizeof(line),
             "COREAPPTRACE version=1 event=network_prediction_stats opened=%" PRIu64
             " closed=%" PRIu64 " batches=%" PRIu64 " applied=%" PRIu64 " rejected=%" PRIu64
             " apply_failed=%" PRIu64 " duplicates=%" PRIu64 " gaps=%" PRIu64
             " snapshots_sent=%" PRIu64 "\n",
             t->prediction_stats.opened, t->prediction_stats.closed, prediction.batches,
             prediction.applied, prediction.rejected, prediction.apply_failed,
             prediction.duplicates, prediction.gaps, prediction.snapshots_sent);
    net_trace(t, line);
    net_trace_prediction_context_stats(t);
}

static u64 net_world_reliable_evictions(const CoreAppNetTransport *t) {
    BreakWorldSnapshotLogStats stats;
    if (!t->world_log) return 0u;
    break_world_snapshot_log_stats(t->world_log, &stats);
    return stats.evicted_readers;
}

static void net_trace_world_stats(CoreAppNetTransport *t) {
    BreakWorldSessionStats world;
    char line[512];
    if (!t->world_replication || !t->world_session) return;
    break_world_session_stats(t->world_session, &world);
    snprintf(line, sizeof(line),
             "COREAPPTRACE version=1 event=network_world_stats opened=%" PRIu64
             " closed=%" PRIu64 " applied=%zu need_full=%zu rejected=%zu"
             " full_publishes=%zu delta_publishes=%zu sent_fragments=%" PRIu64
             " queue_depth=%zu dropped=%" PRIu64 " reliable=%d reliable_published=%" PRIu64
             " reliable_evictions=%" PRIu64 " reliable_backlog_max=%" PRIu64 "\n",
             t->world_stats.opened, t->world_stats.closed, world.applied_packets,
             world.need_full_packets, world.rejected_packets, world.published_full_packets,
             world.published_delta_packets, t->world_stats.sent_fragments,
             world.bridge.completion_count,
             t->world_stats.terminal_errors + world.bridge.dropped_completions,
             t->world_reliable ? 1 : 0, t->world_stats.reliable_published,
             net_world_reliable_evictions(t), t->world_stats.reliable_backlog_max);
    net_trace(t, line);
    if (t->world_client_view) {
        snprintf(line, sizeof(line),
                 "COREAPPTRACE version=1 event=network_client_view_stats merged=%" PRIu64
                 " rejected=%" PRIu64 " regranted=%" PRIu64 "\n",
                 t->world_stats.client_view_merged, t->world_stats.client_view_rejected,
                 t->world_stats.client_view_regranted);
        net_trace(t, line);
        for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS && t->world_prediction_slots_created;
             ++i) {
            const u32 *yaw = (const u32 *)world_get_component(
                t->world_authoritative, t->world_prediction_slots[i], 19u);
            const i32 *pitch = (const i32 *)world_get_component(
                t->world_authoritative, t->world_prediction_slots[i], 20u);
            if (!yaw || !pitch || (*yaw == 0u && *pitch == 0)) continue;
            snprintf(line, sizeof(line),
                     "COREAPPTRACE version=1 event=network_client_view slot=%u yaw=%u pitch=%d\n",
                     i, (unsigned)*yaw, (int)*pitch);
            net_trace(t, line);
        }
    }
}

static void net_trace_enroll_stats(CoreAppNetTransport *t) {
    BreakEnrollStats enroll;
    char line[384];
    if (!t->enroll) return;
    break_enroll_stats(t->enroll, &enroll);
    snprintf(line, sizeof(line),
             "COREAPPTRACE version=1 event=network_enroll_stats codes=%u redeemed=%" PRIu64
             " unknown=%" PRIu64 " reused=%" PRIu64 " expired=%" PRIu64
             " issue_failed=%" PRIu64 " persisted=%" PRIu64 " persist_failed=%" PRIu64
             " rollback_failed=%" PRIu64 " persist_unknown=%" PRIu64
             " disabled=%" PRIu64 " admission_denied=%" PRIu64 "\n",
             break_enroll_code_count(t->enroll), enroll.redeemed, enroll.unknown, enroll.reused,
             enroll.expired, enroll.ring_full, t->stats.enroll_persisted,
             t->stats.enroll_persist_failed, t->stats.enroll_rollback_failed,
             t->stats.enroll_persist_unknown, t->stats.enroll_disabled,
             t->reactor ? break_net_reactor_admission_denied(t->reactor) : 0u);
    net_trace(t, line);
}

static void net_trace_identity_shared_stats(CoreAppNetTransport *t) {
    char line[512];
    if (!t->identity_directory_shared) return;
    snprintf(line, sizeof(line),
             "COREAPPTRACE version=1 event=network_identity_shared_stats busy=%" PRIu64
             " conflict=%" PRIu64 " overload=%" PRIu64 " failed=%" PRIu64
             " durability_unknown=%" PRIu64 " saved=%" PRIu64 " loaded=%" PRIu64
             " recovered=%" PRIu64 "\n",
             t->identity_shared_stats.busy, t->identity_shared_stats.conflict,
             t->identity_shared_stats.overload, t->identity_shared_stats.failed,
             t->identity_shared_stats.durability_unknown, t->identity_shared_stats.saved,
             t->identity_shared_stats.loaded, t->identity_shared_stats.recovered);
    net_trace(t, line);
}

static void net_trace_stats(CoreAppNetTransport *t) {
    BreakSessionApplyStats session;
    memset(&session, 0, sizeof(session));
    if (t->manager) break_session_manager_apply_stats(t->manager, &session);
    char line[1536];
    snprintf(line, sizeof(line),
             "COREAPPTRACE version=1 event=network_stats opened=%" PRIu64 " closed=%" PRIu64
             " refused=%" PRIu64 " authenticated=%" PRIu64 " snapshots_sent=%" PRIu64
             " send_overloads=%" PRIu64 " send_closed=%" PRIu64 " outbox_overloads=%" PRIu64
             " auth_timeouts=%" PRIu64 " decode_failed=%" PRIu64
             " admitted=%" PRIu64 " rejected_unknown=%" PRIu64
             " rejected_unauthenticated=%" PRIu64 " rejected_schema=%" PRIu64
             " rejected_stale=%" PRIu64 " session_applied=%" PRIu64
             " session_phase_rejected=%" PRIu64 " session_invalid=%" PRIu64
             " session_handler_failed=%" PRIu64 " physics_reports_sent=%" PRIu64
             " physics_matched=%" PRIu64 " physics_desynced=%" PRIu64
             " physics_unknown=%" PRIu64 " physics_decode_failed=%" PRIu64
             " physics_corrections_sent=%" PRIu64 " clock_probes_answered=%" PRIu64
             " clock_probe_decode_failed=%" PRIu64 " clock_probes_sent=%" PRIu64
             " clock_replies_matched=%" PRIu64 " clock_replies_unmatched=%" PRIu64
             " clock_probes_lost=%" PRIu64 " clock_samples_rejected=%" PRIu64
             " physics_delta_corrections_sent=%" PRIu64 " session_welcomes_sent=%" PRIu64
             " voice_frames_sent=%" PRIu64 " voice_frames_skipped=%" PRIu64
             " voice_frames_invalid=%" PRIu64 " voice_frames_received=%" PRIu64
             " voice_frames_played=%" PRIu64 " voice_frames_concealed=%" PRIu64
             " voice_frames_dropped=%" PRIu64 " voice_peak=%" PRIu64
             " voice_frames_relayed=%" PRIu64 " voice_relay_dropped=%" PRIu64
             " voice_mute_requests=%" PRIu64 " voice_mute_rejected=%" PRIu64
             " voice_frames_muted=%" PRIu64 " voice_frames_rate_limited=%" PRIu64 "\n",
             t->stats.opened, t->stats.closed, t->stats.refused, t->stats.authenticated,
             t->stats.snapshots_sent, t->stats.send_overloads, t->stats.send_closed,
             t->stats.outbox_overloads, t->stats.auth_timeouts, t->stats.decode_failed, t->inbox.accepted_snapshots,
             t->inbox.rejected_unknown_message, t->inbox.rejected_unauthenticated,
             t->inbox.rejected_schema, t->inbox.rejected_stale_level, (u64)session.applied,
             (u64)session.phase_rejected, (u64)session.invalid, (u64)session.handler_failed,
             t->stats.physics_reports_sent, t->stats.physics_matched,
             t->stats.physics_desynced, t->stats.physics_unknown,
             t->stats.physics_decode_failed, t->stats.physics_corrections_sent,
             t->stats.clock_probes_answered, t->stats.clock_probe_decode_failed,
             t->stats.clock_probes_sent, t->stats.clock_replies_matched,
             t->stats.clock_replies_unmatched, t->stats.clock_probes_lost,
             t->stats.clock_samples_rejected, t->stats.physics_delta_corrections_sent,
             t->stats.session_welcomes_sent, t->stats.voice_frames_sent,
             t->stats.voice_frames_skipped, t->stats.voice_frames_invalid,
             t->stats.voice_frames_received, t->stats.voice_frames_played,
             t->stats.voice_frames_concealed, t->stats.voice_frames_dropped,
             t->stats.voice_peak, t->stats.voice_frames_relayed,
             t->stats.voice_relay_dropped, t->stats.voice_mute_requests,
             t->stats.voice_mute_rejected, t->stats.voice_frames_muted,
             t->stats.voice_frames_rate_limited);
    net_trace(t, line);
    net_trace_identity_shared_stats(t);
    net_trace_aspect_stats(t);
    if (t->combat) {
        CoreAppCombatStats combat;
        if (core_app_combat_stats(t->combat_runtime, &combat)) {
            snprintf(line, sizeof(line),
                     "COREAPPTRACE version=1 event=network_combat_stats accepted=%" PRIu64
                     " rejected=%" PRIu64 " duplicates=%" PRIu64 " events_sent=%" PRIu64
                     " send_failed=%" PRIu64 " aspect_errors=%" PRIu64
                     " bind_errors=%" PRIu64 " tick_errors=%" PRIu64
                     " projectiles_launched=%" PRIu64 " projectile_impacts=%" PRIu64
                     " projectile_blocked=%" PRIu64 " projectile_expired=%" PRIu64
                     " projectile_errors=%" PRIu64 " projectile_events_sent=%" PRIu64
                     " projectile_send_failed=%" PRIu64 "\n",
                     combat.session.accepted, combat.session.rejected, combat.session.duplicates,
                     combat.session.events_sent, combat.session.send_failed,
                     combat.aspect_errors, t->combat_bind_errors, t->combat_tick_errors,
                     combat.session.projectiles_launched, combat.session.projectile_impacts,
                     combat.session.projectile_blocked, combat.session.projectile_expired,
                     combat.session.projectile_errors, combat.session.projectile_events_sent,
                     combat.session.projectile_send_failed);
            net_trace(t, line);
        }
    }
    net_trace_world_stats(t);
    net_trace_prediction_stats(t);
    if (t->level_users) {
        snprintf(line, sizeof(line),
                 "COREAPPTRACE version=1 event=network_level_user_stats accepted=%" PRIu64
                 " queue_dropped=%" PRIu64 "\n",
                 t->level_user_accepted, t->level_user_queue_dropped);
        net_trace(t, line);
    }
    net_trace_enroll_stats(t);
    if (t->bus) {
        snprintf(line, sizeof(line),
                 "COREAPPTRACE version=1 event=network_bus net_events_published=%" PRIu64
                 " net_events_undelivered=%" PRIu64 "\n",
                 t->events_published, t->events_undelivered);
        net_trace(t, line);
    }
}

static BreakRuntimeError net_world_adapter_destroy_for_rollback(CoreAppNetTransport *t) {
    BreakRuntimeWorldSession *adapter = t->world_adapter;
    if (!adapter) return BREAK_RUNTIME_OK;
    if (!t->world_adapter_abandoned) {
        if (!break_runtime_world_session_abandon(adapter, t->world_coordinator)) {
            return BREAK_RUNTIME_TIMEOUT;
        }
        t->world_adapter_abandoned = true;
    }
    break_runtime_world_session_close(adapter);
    for (u32 round = 0u; round < 8u &&
         break_runtime_world_session_pending(adapter) != 0u; ++round) {
        (void)break_runtime_world_session_drain(adapter, 256u, NULL);
    }
    if (break_runtime_world_session_pending(adapter) != 0u ||
        !break_runtime_world_session_destroy(adapter)) {
        return BREAK_RUNTIME_TIMEOUT;
    }
    t->world_adapter = NULL;
    t->world_coordinator = NULL;
    t->world_adapter_abandoned = false;
    return BREAK_RUNTIME_OK;
}

/* Idempotent. The reactor is stopped whenever it exists, whatever state a
 * failed start left it in: break_net_reactor_destroy is a no-op on a
 * started reactor, and the acceptor must not die while a live reactor still
 * holds it. If the stop fails, both are kept (leaked on purpose), the
 * result says so, and every later call returns TIMEOUT without touching
 * them again. */
static BreakRuntimeError net_destroy(void *user) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    BreakRuntimeError result = BREAK_RUNTIME_OK;
    if (!t) return BREAK_RUNTIME_INVALID;
    if (t->leaked) return BREAK_RUNTIME_TIMEOUT;
    if (t->started) net_identity_directory_save(t);
    result = net_world_adapter_destroy_for_rollback(t);
    if (result != BREAK_RUNTIME_OK) return result;
    net_voice_release_all(t);
    net_aspect_close_all(t);
    net_prediction_close_all(t);
    net_world_close_all(t);
    t->stats.voice_relay_dropped += t->relay_count;
    t->relay_count = 0u;
    if (t->listening) net_trace_stats(t);
    t->listening = false;
    t->started = false;
    t->admission_open = false;
    t->producing = false;
    bool reactor_stopped = !t->reactor || break_net_reactor_stop(t->reactor, 1000u);
    if (reactor_stopped) {
        core_app_combat_destroy(t->combat_runtime);
        t->combat_runtime = NULL;
    }
    if (t->manager) break_session_manager_destroy(t->manager);
    t->manager = NULL;
    break_enroll_destroy(t->enroll);
    t->enroll = NULL;
    net_aspect_destroy(t);
    net_prediction_destroy(t);
    net_world_destroy(t);
    if (reactor_stopped) {
        if (t->reactor) break_net_reactor_destroy(t->reactor);
        if (t->acceptor) SnowAcceptorDestroy(t->acceptor);
        t->acceptor = NULL;
        t->reactor = NULL;
    } else {
        net_trace(t, "COREAPPTRACE version=1 event=network result=stop_timeout\n");
        t->leaked = true;
        result = BREAK_RUNTIME_TIMEOUT;
    }
    if (t->auth_installed) {
        if (break_session_set_auth(NULL, NULL)) {
            t->auth_installed = false;
        } else {
            /* The global auth hook still points at t (or at the ring);
             * keep the PSK and the ring readable only through it and report
             * the failure. */
            result = BREAK_RUNTIME_FAILED;
        }
    }
    if (t->port_file_written) {
        (void)remove(t->port_file);
        t->port_file_written = false;
    }
    net_trace_identity_remote_stats(t);
    if (reactor_stopped && t->identity_remote) {
        core_app_identity_remote_destroy(t->identity_remote);
        t->identity_remote = NULL;
        memset(&t->identity_remote_last_stats, 0, sizeof(t->identity_remote_last_stats));
        t->identity_remote_trace_valid = false;
        t->identity_remote_degraded = false;
        t->identity_remote_conflict_traced = false;
    }
    memset(t->keys, 0, sizeof(t->keys));
    memset(t->authenticated, 0, sizeof(t->authenticated));
    memset(t->welcomed, 0, sizeof(t->welcomed));
    memset(t->closing, 0, sizeof(t->closing));
    memset(t->session_ids, 0, sizeof(t->session_ids));
    net_release_baselines(t);
    if (!t->auth_installed) {
        net_wipe(t->psk, sizeof(t->psk));
        break_keyring_destroy(t->keyring);
        t->keyring = NULL;
    }
    if (reactor_stopped && !t->auth_installed && t->identity_directory_shared) {
        core_app_identity_shared_destroy(t->identity_directory_shared);
        t->identity_directory_shared = NULL;
        t->identity_shared_ticks = 0u;
        t->identity_shared_sync_pending = false;
        memset(&t->identity_shared_stats, 0, sizeof(t->identity_shared_stats));
        t->identity_shared_trace_valid = false;
        memset(t->identity_shared_pending, 0, sizeof(t->identity_shared_pending));
        memset(t->identity_shared_candidate, 0, sizeof(t->identity_shared_candidate));
    }
    t->trace = NULL;
    return result;
}

CoreAppNetTransport *core_app_net_transport_create(const CoreAppNetTransportConfig *config) {
    bool remote_identity;
    if (!config) return NULL;
    f32 minimum_squared = config->projectile_damage_drop_min_distance *
                          config->projectile_damage_drop_min_distance;
    if (!isfinite(config->projectile_damage_drop_per_meter) ||
        !isfinite(config->projectile_damage_drop_min_distance) || !isfinite(minimum_squared) ||
        (!config->combat_projectile && (config->projectile_damage_drop_per_meter != 0.0f ||
                                       config->projectile_damage_drop_min_distance != 0.0f))) {
        return NULL;
    }
    remote_identity = config->identity_directory_address != NULL ||
                      config->identity_directory_ca != NULL ||
                      config->identity_directory_cert != NULL ||
                      config->identity_directory_key != NULL ||
                      config->identity_directory_server_name != NULL ||
                      config->identity_directory_port != 0u;
    CoreAppNetTransport *t = (CoreAppNetTransport *)calloc(1u, sizeof(*t));
    if (!t) return NULL;
    if (!core_app_net_parse_bind(config->bind, t->host, sizeof(t->host), &t->port) ||
        !net_copy(t->tls_cert, sizeof(t->tls_cert), config->tls_cert) ||
        !net_copy(t->tls_key, sizeof(t->tls_key), config->tls_key) ||
        (config->psk_env != NULL) == (config->keyring_file != NULL) ||
        (config->psk_env && !net_copy(t->psk_env, sizeof(t->psk_env), config->psk_env)) ||
        (config->keyring_file &&
         !net_copy(t->keyring_file, sizeof(t->keyring_file), config->keyring_file)) ||
        (config->enroll_codes_file && !config->keyring_file) ||
        (config->enroll_codes_file &&
         !net_copy(t->enroll_codes_file, sizeof(t->enroll_codes_file),
                   config->enroll_codes_file)) ||
        (config->enroll_per_ip_per_minute != 0u && !config->enroll_codes_file) ||
        !net_copy(t->port_file, sizeof(t->port_file), config->port_file) ||
        (config->identity_directory_shared_file && !config->keyring_file) ||
        (config->identity_directory_shared_file && config->identity_directory_file) ||
        (config->identity_directory_file &&
         !net_copy(t->identity_directory_file, sizeof(t->identity_directory_file),
                   config->identity_directory_file)) ||
        (config->identity_directory_shared_file &&
         !net_copy(t->identity_directory_shared_file, sizeof(t->identity_directory_shared_file),
                   config->identity_directory_shared_file)) ||
        (remote_identity &&
         (!config->identity_directory_address || !config->identity_directory_ca ||
          !config->identity_directory_cert || !config->identity_directory_key ||
          config->identity_directory_port == 0u || config->identity_directory_port > 65535u ||
          !config->keyring_file || config->identity_directory_file ||
          config->identity_directory_shared_file)) ||
        (config->identity_directory_address &&
         !net_copy(t->identity_directory_address, sizeof(t->identity_directory_address),
                   config->identity_directory_address)) ||
        (config->identity_directory_ca &&
         !net_copy(t->identity_directory_ca, sizeof(t->identity_directory_ca),
                   config->identity_directory_ca)) ||
        (config->identity_directory_cert &&
         !net_copy(t->identity_directory_cert, sizeof(t->identity_directory_cert),
                   config->identity_directory_cert)) ||
        (config->identity_directory_key &&
         !net_copy(t->identity_directory_key, sizeof(t->identity_directory_key),
                   config->identity_directory_key)) ||
        (config->identity_directory_server_name &&
         !net_copy(t->identity_directory_server_name, sizeof(t->identity_directory_server_name),
                   config->identity_directory_server_name)) ||
        config->poll_ms > CORE_APP_NET_MAX_POLL_MS ||
        (config->combat_projectile && !config->combat) ||
        ((config->combat_weapon_spread || config->combat_spread_seed != 0u) &&
         !config->combat) ||
        (config->combat_spread_seed != 0u && !config->combat_weapon_spread) ||
        (config->combat_auto_revive && !config->combat) ||
        (config->combat && !config->aspect_replication) ||
        (config->aspect_identity && !config->aspect_replication) ||
        (config->world_identity && !config->world_replication) ||
        (config->level_users && (!config->world_replication || !config->prediction)) ||
        (config->prediction_anonymous && (!config->world_replication || !config->prediction)) ||
        (config->prediction_identity_self_only &&
         (!config->world_replication || !config->prediction || config->prediction_anonymous ||
          config->world_use_legacy_publish)) ||
        (config->world_client_view && (!config->world_replication || !config->prediction)) ||
        (config->level_user_interest_radius != 0u && !config->level_users) ||
        (config->interest_cull_fixed_objects && config->level_user_interest_radius == 0u) ||
        (config->prediction_interest_same_group &&
         (!config->world_replication || !config->prediction || config->prediction_anonymous ||
          config->world_use_legacy_publish)) ||
        config->prediction_interest_radius > CORE_APP_NET_PREDICTION_INTEREST_RADIUS_MAX ||
        (config->prediction_interest_radius != 0u &&
         (!config->world_replication || !config->prediction)) ||
        ((config->prediction_interest_radius != 0u || config->level_user_interest_radius != 0u ||
          config->prediction_interest_same_group) &&
         config->world_use_legacy_publish)) {
        free(t);
        return NULL;
    }
    core_app_snapshot_inbox_init(&t->inbox, false, CORE_APP_SNAPSHOT_MESSAGE_ID,
                                 core_app_snapshot_schema_hash());
    core_app_snapshot_outbox_init(&t->outbox);
    physics_sync_init(&t->physics);
    t->poll_ms = config->poll_ms;
    t->enroll_per_ip_per_minute = config->enroll_per_ip_per_minute != 0u
                                      ? config->enroll_per_ip_per_minute
                                      : CORE_APP_NET_ENROLL_DEFAULT_PER_IP_PER_MINUTE;
    t->voice_relay = config->voice_relay;
    t->aspect_replication = config->aspect_replication;
    t->aspect_identity = config->aspect_identity;
    t->combat = config->combat;
    t->combat_projectile = config->combat_projectile;
    t->projectile_damage_drop_per_meter = config->projectile_damage_drop_per_meter;
    t->projectile_damage_drop_min_distance = config->projectile_damage_drop_min_distance;
    t->combat_weapon_spread = config->combat_weapon_spread;
    t->combat_auto_revive = config->combat_auto_revive;
    t->combat_spread_seed = config->combat_spread_seed;
    t->world_replication = config->world_replication;
    t->world_identity = config->world_identity;
    t->world_use_legacy_publish = config->world_use_legacy_publish;
    t->world_reliable = config->world_replication && config->world_reliable_publish;
    t->prediction = config->prediction;
    t->level_users = config->level_users;
    t->prediction_anonymous = config->prediction_anonymous;
    t->prediction_identity_self_only = config->prediction_identity_self_only;
    t->world_client_view = config->world_client_view;
    t->level_user_interest_radius = config->level_user_interest_radius;
    t->interest_cull_fixed_objects = config->interest_cull_fixed_objects;
    t->prediction_interest_same_group = config->prediction_interest_same_group;
    t->prediction_interest_radius = config->prediction_interest_radius;
    t->identity_directory_port = config->identity_directory_port;
    return t;
}

/* A failed destroy leaves a running reactor or the global auth hook
 * pointing at the transport, so the memory is leaked on purpose instead
 * of freed under them. */
void core_app_net_transport_free(CoreAppNetTransport *transport) {
    if (!transport) return;
    if (net_destroy(transport) != BREAK_RUNTIME_OK) return;
    free(transport);
}

#ifdef CORE_APP_NET_TRANSPORT_TESTING
void core_app_net_transport_identity_shared_fault_for_test(CoreAppNetTransport *transport,
                                                            u32 fault_mask) {
    if (transport) {
        core_app_identity_shared_fault_for_test(transport->identity_directory_shared, fault_mask);
    }
}

bool core_app_net_transport_aspect_for_test(CoreAppNetTransport *transport,
                                            CoreAppNetAspectTestView *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!transport) return false;
    out->enabled = transport->aspect_replication;
    out->authoritative = transport->aspect_authoritative;
    out->inbound = transport->aspect_inbound;
    out->spatial_index = transport->aspect_index;
    out->replication = transport->aspect_replication_state;
    out->session = transport->aspect_session;
    out->created = out->authoritative && out->inbound && out->spatial_index &&
                   out->replication && out->session;
    memcpy(out->objects, transport->aspect_objects, sizeof(out->objects));
    out->opened = transport->aspect_stats.opened;
    out->closed = transport->aspect_stats.closed;
    out->sent_fragments = transport->aspect_stats.sent_fragments;
    out->level_baselines = transport->aspect_stats.level_baselines;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (transport->aspect_open[i]) out->open_count++;
        out->scope_count += transport->aspect_scopes[i].count;
        out->synced_levels[i] = transport->aspect_synced_level[i];
        out->csnp_levels[i] = transport->aspect_csnp_level[i];
    }
    return true;
}

BreakRuntimeError core_app_net_transport_aspect_sync_for_test(CoreAppNetTransport *transport,
                                                              u64 key) {
    int slot;
    if (!transport || !transport->aspect_replication || !transport->aspect_session)
        return BREAK_RUNTIME_INVALID;
    slot = net_slot_find(transport, key);
    if (slot < 0 || !transport->aspect_open[slot]) return BREAK_RUNTIME_CLOSED;
    return net_aspect_sync_slot(transport, (u32)slot);
}

bool core_app_net_transport_connection_for_test(CoreAppNetTransport *transport, u32 slot,
                                                CoreAppNetConnectionTestView *out) {
    BreakVoiceReceiverStats voice_stats;
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!transport || slot >= CORE_APP_NET_MAX_CONNECTIONS) return false;
    out->key = transport->keys[slot];
    out->authenticated = transport->authenticated[slot];
    out->reclaim_pending = transport->reclaim_pending[slot];
    out->session_id = transport->session_ids[slot];
    out->session_state = out->key != 0u
                             ? (int)break_session_manager_state(transport->manager, out->key)
                             : (int)BREAK_SESSION_UNKNOWN;
    out->correction_pending = transport->correction_pending[slot];
    out->physics_baseline_owned = transport->physics_baselines[slot].bytes != NULL;
    out->physics_baseline_size = transport->physics_baselines[slot].size;
    out->clock_probe_pending = transport->clock_probe_pending[slot];
    out->clock_samples = transport->clock[slot].estimator.count;
    out->world_open = transport->world_open[slot];
    out->world_desired_open = transport->world_desired_open[slot];
    out->world_admission_pending = transport->world_admission_pending[slot];
    out->world_transition_kind = transport->world_transition_kind[slot];
    out->world_transition_key = transport->world_transition_keys[slot];
    out->world_epoch = transport->world_connection_epochs[slot];
    out->world_diagnostic = transport->world_diagnostics[slot];
    out->world_pending_diagnostic = transport->world_pending_diagnostics[slot];
    out->voice_rate_ready = transport->voice_rate_ready[slot];
    out->voice_receiver = transport->voice_receivers[slot];
    if (out->voice_receiver &&
        break_voice_receiver_stats(out->voice_receiver, &voice_stats) == BREAK_RUNTIME_OK) {
        out->voice_accepted = voice_stats.accepted;
        out->voice_played = voice_stats.played;
    }
    out->voice_mute_count = transport->voice_mute_count[slot];
    return true;
}

bool core_app_net_transport_authenticate_for_test(CoreAppNetTransport *transport, u64 key) {
    int slot = transport ? net_slot_find(transport, key) : -1;
    BreakSessionState state;
    if (slot < 0) return false;
    state = break_session_manager_state(transport->manager, key);
    if (state == BREAK_SESSION_UNKNOWN && !break_session_manager_bind(transport->manager, key)) {
        return false;
    }
    if (state == BREAK_SESSION_UNKNOWN) state = BREAK_SESSION_NEW;
    if (state == BREAK_SESSION_NEW && !break_session_manager_begin_auth(transport->manager, key)) {
        return false;
    }
    return break_session_manager_auth_succeeded(transport->manager, key);
}

bool core_app_net_transport_seed_physics_for_test(CoreAppNetTransport *transport, u64 key) {
    static const u8 snapshot[] = {1u, 2u, 3u, 4u};
    int slot = transport ? net_slot_find(transport, key) : -1;
    if (slot < 0 ||
        !physics_sync_baseline_store(&transport->physics_baselines[slot], 7u, snapshot,
                                     sizeof(snapshot))) {
        return false;
    }
    transport->correction_pending[slot] = true;
    return true;
}

void core_app_net_transport_keyring_reload_for_test(CoreAppNetTransport *transport) {
    if (transport && transport->started) net_keyring_reload(transport);
}

u32 core_app_net_transport_keyring_count_for_test(const CoreAppNetTransport *transport) {
    return transport ? break_keyring_count(transport->keyring) : 0u;
}

u32 core_app_net_transport_enroll_code_count_for_test(const CoreAppNetTransport *transport) {
    return transport ? break_enroll_code_count(transport->enroll) : 0u;
}

void core_app_net_transport_enroll_io_hook_for_test(CoreAppNetTransport *transport,
                                                     CoreAppNetEnrollIoHookFn hook,
                                                     void *user) {
    if (!transport) return;
    transport->enroll_io_hook = hook;
    transport->enroll_io_hook_user = user;
}

void core_app_net_transport_enroll_io_fault_for_test(CoreAppNetTransport *transport,
                                                      u32 fault_mask) {
    if (transport) transport->enroll_io_fault = fault_mask;
}

void core_app_net_transport_enroll_clock_fault_for_test(CoreAppNetTransport *transport,
                                                         bool fail) {
    if (transport) transport->enroll_clock_fault = fail;
}

void core_app_net_transport_enroll_io_view_for_test(const CoreAppNetTransport *transport,
                                                     CoreAppNetEnrollIoTestView *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!transport) return;
    out->writes = transport->enroll_io_writes;
    out->syncs = transport->enroll_io_syncs;
    out->truncates = transport->enroll_io_truncates;
    out->unknown = transport->enroll_persistence_unknown;
    out->lock_held = transport->enroll_io_lock_held;
}

bool core_app_net_transport_enroll_cancel_for_test(CoreAppNetTransport *transport,
                                                    const u8 code[16],
                                                    const u8 key_id[8]) {
    if (!transport || !transport->enroll) return false;
    return break_enroll_cancel(transport->enroll, code, key_id);
}

void core_app_net_transport_pump_for_test(CoreAppNetTransport *transport) {
    u32 budget = CORE_APP_NET_EVENTS_PER_TICK;
    if (transport) net_pump(transport, 0, &budget, transport->current_tick);
}

void core_app_net_transport_snapshot_fail_next_encode_for_test(CoreAppNetTransport *transport) {
    if (transport) transport->snapshot_fail_next_encode = true;
}

void core_app_net_transport_snapshot_overload_next_send_for_test(CoreAppNetTransport *transport) {
    if (transport) transport->snapshot_overload_next_send = true;
}

bool core_app_net_transport_world_for_test(CoreAppNetTransport *transport,
                                           CoreAppNetWorldTestView *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!transport) return false;
    out->enabled = transport->world_replication;
    out->schemas = transport->world_schemas;
    out->authoritative = transport->world_authoritative;
    out->session = transport->world_session;
    out->created = out->schemas && out->authoritative && out->session;
    memcpy(out->objects, transport->world_objects, sizeof(out->objects));
    out->prediction_ids = transport->client_view_ids;
    out->identity_publisher = transport->world_identity_publisher;
    if (transport->world_prediction_slots_created) {
        memcpy(out->prediction_slots, transport->world_prediction_slots,
               sizeof(out->prediction_slots));
        out->prediction_slot_count = CORE_APP_NET_MAX_CONNECTIONS;
    }
    out->level_generation = transport->world_level_generation;
    out->opened = transport->world_stats.opened;
    out->closed = transport->world_stats.closed;
    out->sent_fragments = transport->world_stats.sent_fragments;
    out->terminal_errors = transport->world_stats.terminal_errors;
    out->snapshot_build_failures = transport->world_stats.snapshot_build_failures;
    out->publish_rejected = transport->world_stats.publish_rejected;
    out->notice_overloads = transport->world_stats.notice_overloads;
    out->level_rebaselines = transport->world_stats.level_rebaselines;
    out->client_view_merged = transport->world_stats.client_view_merged;
    out->client_view_rejected = transport->world_stats.client_view_rejected;
    out->client_view_regranted = transport->world_stats.client_view_regranted;
    out->reliable = transport->world_reliable;
    out->reliable_published = transport->world_stats.reliable_published;
    out->reliable_evictions = net_world_reliable_evictions(transport);
    out->reliable_backlog_max = transport->world_stats.reliable_backlog_max;
    if (transport->world_log) {
        BreakWorldSnapshotLogStats log_stats;
        break_world_snapshot_log_stats(transport->world_log, &log_stats);
        out->reliable_readers = log_stats.readers;
    }
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (transport->world_open[i]) out->open_count++;
        if (transport->world_diagnostics[i]) out->diagnostic = transport->world_diagnostics[i];
    }
    return true;
}

BreakNetSendResult core_app_net_transport_world_publish_for_test(CoreAppNetTransport *transport,
                                                                 u64 key) {
    int slot;
    if (!transport || !transport->world_replication || !transport->world_session) {
        return BREAK_NET_SEND_INVALID;
    }
    slot = net_slot_find(transport, key);
    if (slot < 0) return BREAK_NET_SEND_CLOSED;
    return net_world_publish_slot(transport, (u32)slot);
}

bool core_app_net_transport_world_control_for_test(CoreAppNetTransport *transport, u64 key,
                                                   const BreakNetOwnedMessage *message) {
    if (!transport || !transport->world_replication || !transport->world_session) return false;
    return net_world_on_control(key, message, transport);
}

bool core_app_net_transport_world_open_for_test(CoreAppNetTransport *transport, u64 key) {
    int slot;
    CoreAppNetWorldTransitionResult result;
    if (!transport || !transport->world_replication || !transport->world_session || key == 0u) {
        return false;
    }
    slot = net_slot_find(transport, key);
    if (slot < 0) slot = net_slot_add(transport, key);
    if (slot < 0) return false;
    result = net_world_open(transport, (u32)slot, key);
    if (result == NET_WORLD_TRANSITION_PENDING) transport->world_admission_pending[slot] = true;
    return result == NET_WORLD_TRANSITION_OK;
}

void core_app_net_transport_world_close_for_test(CoreAppNetTransport *transport, u64 key) {
    int slot = transport ? net_slot_find(transport, key) : -1;
    if (slot >= 0) net_world_close(transport, (u32)slot);
}

void core_app_net_transport_world_disconnect_for_test(CoreAppNetTransport *transport, u64 key) {
    int slot = transport ? net_slot_find(transport, key) : -1;
    if (slot >= 0) {
        net_world_close(transport, (u32)slot);
        transport->keys[slot] = 0u;
    }
}

int core_app_net_transport_world_slot_for_test(CoreAppNetTransport *transport, u64 key) {
    return transport ? net_slot_find(transport, key) : -1;
}

World *core_app_net_transport_world_inbound_for_test(CoreAppNetTransport *transport, u64 key) {
    int slot;
    if (!transport || !transport->world_replication) return NULL;
    slot = net_slot_find(transport, key);
    if (slot < 0 || !transport->world_open[slot]) return NULL;
    return transport->world_diagnostics[slot];
}

bool core_app_net_transport_world_inbound_set_for_test(CoreAppNetTransport *transport, u64 key,
                                                       u32 slot, u32 component, u32 value) {
    int owner;
    World *inbound;
    BreakNetEntityMap *ids;
    Entity entity = ENTITY_NULL;
    u32 world_key = 0u;
    u32 *bytes;
    if (!transport || slot >= CORE_APP_NET_MAX_CONNECTIONS) return false;
    owner = net_slot_find(transport, key);
    if (owner < 0 || !transport->world_open[owner]) return false;
    inbound = transport->world_diagnostics[owner];
    ids = transport->client_view_inbound_ids[owner];
    if (!inbound || !ids ||
        break_net_entity_map_entity(ids, transport->client_view_slot_ids[slot], &world_key,
                                    &entity) != BREAK_NET_ENTITY_OK) {
        return false;
    }
    /* Create entities up to the slot's handle, as a rebuilt full would. */
    while (!world_entity_exists(inbound, entity)) {
        Entity created = world_create_entity(inbound);
        if (created.index == 0u || created.index > entity.index) return false;
    }
    bytes = (u32 *)world_get_component(inbound, entity, component);
    if (!bytes) bytes = (u32 *)world_add_component(inbound, entity, component);
    if (!bytes) return false;
    *bytes = value;
    return true;
}

bool core_app_net_transport_world_owns_for_test(CoreAppNetTransport *transport, u32 slot) {
    if (!transport || !transport->client_view_merge || slot >= CORE_APP_NET_MAX_CONNECTIONS) {
        return false;
    }
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (break_authority_merge_owns(transport->client_view_merge, i,
                                       transport->client_view_slot_ids[slot])) {
            return true;
        }
    }
    return false;
}

World *core_app_net_transport_world_reopen_for_test(CoreAppNetTransport *transport, u64 key) {
    int slot;
    if (!transport || !transport->world_replication || !transport->world_session) return NULL;
    slot = net_slot_find(transport, key);
    if (slot < 0 || !transport->world_open[slot]) return NULL;
    net_world_close(transport, (u32)slot);
    if (net_world_open(transport, (u32)slot, key) != NET_WORLD_TRANSITION_OK) return NULL;
    return transport->world_diagnostics[slot];
}

void core_app_net_transport_world_drain_for_test(CoreAppNetTransport *transport, u64 now_ms) {
    net_world_tick_drain(transport, now_ms);
}

void core_app_net_transport_world_reliable_tick_for_test(CoreAppNetTransport *transport, u32 tick) {
    if (!transport) return;
    transport->current_tick = tick;
    net_world_publish_reliable(transport);
}

void core_app_net_transport_world_fail_next_build_for_test(CoreAppNetTransport *transport) {
    if (transport) transport->world_fail_next_build = true;
}

bool core_app_net_transport_prediction_open_for_test(CoreAppNetTransport *transport, u64 key) {
    int slot = transport ? net_slot_find(transport, key) : -1;
    if (slot < 0 || !transport->prediction || !transport->prediction_session) return false;
    if (transport->prediction_open[slot]) return true;
    return net_prediction_open(transport, (u32)slot, key);
}

bool core_app_net_transport_prediction_context_stats_for_test(
    CoreAppNetTransport *transport, CoreAppPredictionContextDriverStats *out) {
    if (!transport || !transport->prediction_context_driver || !out) return false;
    core_app_prediction_context_driver_stats(transport->prediction_context_driver, out);
    return true;
}

void core_app_net_transport_prediction_close_for_test(CoreAppNetTransport *transport, u64 key) {
    int slot = transport ? net_slot_find(transport, key) : -1;
    if (slot >= 0) net_prediction_close(transport, (u32)slot);
}

bool core_app_net_transport_prediction_apply_for_test(CoreAppNetTransport *transport, u64 key,
                                                      i32 accel_x, i32 accel_y, i32 accel_z) {
    const u32 bits_x = (u32)accel_x;
    const u32 bits_y = (u32)accel_y;
    const u32 bits_z = (u32)accel_z;
    const u8 input[CORE_APP_PREDICTION_INPUT_BYTES] = {
        (u8)bits_x, (u8)(bits_x >> 8u), (u8)(bits_x >> 16u), (u8)(bits_x >> 24u),
        (u8)bits_y, (u8)(bits_y >> 8u), (u8)(bits_y >> 16u), (u8)(bits_y >> 24u),
        (u8)bits_z, (u8)(bits_z >> 8u), (u8)(bits_z >> 16u), (u8)(bits_z >> 24u)};
    int slot = transport ? net_slot_find(transport, key) : -1;
    if (slot < 0 || !transport->prediction || !transport->prediction_open[slot]) return false;
    return net_prediction_apply(transport, key, transport->current_tick, input);
}

bool core_app_net_transport_prediction_deliver_for_test(CoreAppNetTransport *transport,
                                                        u64 key, const void *bytes, usize size,
                                                        u64 sequence) {
    BreakNetEvent event;
    if (!transport || !transport->manager || !bytes) return false;
    memset(&event, 0, sizeof(event));
    event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    event.connection_key = key;
    event.message.message_id = BREAK_NET_MESSAGE_ID_PREDICTION_INPUT;
    event.message.protocol_version = BREAK_PREDICTION_WIRE_VERSION;
    event.message.sequence = sequence;
    event.message.data = (void *)bytes;
    event.message.size = size;
    return break_session_manager_apply_adapter_event(transport->manager, &event);
}

bool core_app_net_transport_prediction_last_tick_for_test(CoreAppNetTransport *transport,
                                                          u64 key, u64 *out_tick) {
    if (!transport || !out_tick) return false;
    return break_prediction_session_last_tick(transport->prediction_session, key, out_tick);
}

void core_app_net_transport_world_prediction_sync_for_test(CoreAppNetTransport *transport) {
    if (transport) net_world_update_prediction(transport);
}

BreakWorldSnapshot *core_app_net_transport_world_prediction_view_for_test(
    CoreAppNetTransport *transport, u64 key, const BreakWorldSnapshot *snapshot) {
    BreakWorldSnapshotViewFilter filter = {0};
    if (!transport || !snapshot ||
        (transport->prediction_interest_radius == 0u &&
         transport->level_user_interest_radius == 0u &&
         !transport->prediction_interest_same_group && !transport->prediction_identity_self_only)) {
        return NULL;
    }
    filter.keep_entity = net_world_prediction_keep;
    filter.keep_component = transport->prediction_identity_self_only
                                ? net_world_prediction_keep_component
                                : NULL;
    filter.user = net_world_prediction_keep_user(transport, key);
    return break_world_snapshot_filter_view(snapshot, &filter);
}

CoreAppIdentityRemote *core_app_net_transport_identity_remote_for_test(
    CoreAppNetTransport *transport) {
    return transport ? transport->identity_remote : NULL;
}

void core_app_net_transport_identity_remote_clock_for_test(
    CoreAppNetTransport *transport, BreakIdentityDirectoryClockMsFn clock_ms, void *clock_user) {
    if (!transport) return;
    transport->identity_remote_clock_ms = clock_ms;
    transport->identity_remote_clock_user = clock_user;
}

void core_app_net_transport_identity_close_for_test(CoreAppNetTransport *transport, u64 key,
                                                    bool release) {
    int slot = transport ? net_slot_find(transport, key) : -1;
    if (slot < 0) return;
    if (release) {
        net_release_slot(transport, (u32)slot, false);
    } else {
        net_close_slot(transport, (u32)slot);
    }
}

BreakNetReactor *core_app_net_transport_reactor_for_test(CoreAppNetTransport *transport) {
    return transport ? transport->reactor : NULL;
}

bool core_app_net_transport_reclaim_for_test(CoreAppNetTransport *transport) {
    if (!transport || transport->auth_installed) return false;
    if (transport->reactor && !break_net_reactor_stop(transport->reactor, 1000u)) return false;
    if (transport->reactor) break_net_reactor_destroy(transport->reactor);
    if (transport->acceptor) SnowAcceptorDestroy(transport->acceptor);
    net_aspect_destroy(transport);
    net_world_destroy(transport);
    net_release_baselines(transport);
    core_app_identity_shared_destroy(transport->identity_directory_shared);
    transport->identity_directory_shared = NULL;
    core_app_identity_remote_destroy(transport->identity_remote);
    transport->identity_remote = NULL;
    free(transport);
    return true;
}
#endif

/* True while an authenticated peer that reported a desync still waits for
 * a correction. */
static bool net_physics_correction_wanted(void *user) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (!t || !t->started || !t->producing) return false;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (t->correction_pending[i] && net_slot_sendable(t, i)) return true;
    }
    return false;
}

/* Sends one correction to every waiting peer. Several desync reports before
 * the next tick collapse into this single correction. A peer that confirmed
 * the snapshot of its previous correction gets a delta against it when that
 * is smaller; the sent snapshot becomes its new, unconfirmed baseline. */
static void net_physics_correction(void *user, u32 tick, const u8 *data, usize size) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    const u8 *snapshot = NULL;
    usize snapshot_size = 0u;
    if (!t || !t->started || !data || size > BREAK_NET_MAX_PAYLOAD_SIZE) return;
    if (!break_net_reactor_event_queue_empty(t->reactor)) return;
    if (!physics_sync_correction_payload(data, size, &snapshot, &snapshot_size)) return;
    u8 *packet = (u8 *)malloc(size);
    if (!packet) return;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (!t->correction_pending[i] || !net_slot_sendable(t, i)) continue;
        usize packet_size = 0u;
        bool delta = false;
        if (!physics_sync_baseline_encode(&t->physics_baselines[i], tick, snapshot, snapshot_size,
                                          packet, size, &packet_size, &delta)) {
            continue;
        }
        BreakNetSendResult sent =
            break_net_reactor_send(t->reactor, t->keys[i],
                                   BREAK_NET_MESSAGE_ID_PHYSICS_SYNC_CORRECTION, 1u, packet,
                                   packet_size);
        if (sent == BREAK_NET_SEND_OK) {
            t->stats.physics_corrections_sent++;
            if (delta) t->stats.physics_delta_corrections_sent++;
            t->correction_pending[i] = false;
            (void)physics_sync_baseline_store(&t->physics_baselines[i], tick, snapshot,
                                              snapshot_size);
        } else if (sent == BREAK_NET_SEND_OVERLOAD) {
            t->stats.send_overloads++;
        } else {
            t->stats.send_closed++;
            t->correction_pending[i] = false;
        }
    }
    free(packet);
}

/* Encodes one voice frame as BRV2 and sends it to every welcomed peer, now
 * or never: a frame that cannot go out (producers stopped, events pending,
 * overload) is dropped, because a late voice frame is useless. A frame that
 * does not encode is a defect upstream and is counted as invalid. */
static void net_voice_frame(void *user, const BreakVoiceFrame *frame) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    if (!t) return;
    if (!frame) {
        t->stats.voice_frames_invalid++;
        return;
    }
    if (!t->started || !t->producing || !break_net_reactor_event_queue_empty(t->reactor)) {
        t->stats.voice_frames_skipped++;
        return;
    }
    u8 wire[BREAK_NET_CORE_VOICE_MAX_PAYLOAD] = {0};
    u32 size = 0u;
    if (break_voice_encode_adpcm(frame, wire, (u32)sizeof(wire), &size) != BREAK_RUNTIME_OK) {
        t->stats.voice_frames_invalid++;
        return;
    }
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (!net_slot_sendable(t, i)) continue;
        BreakNetSendResult sent = break_net_reactor_send(
            t->reactor, t->keys[i], BREAK_NET_MESSAGE_ID_CORE_VOICE, 1u, wire, size);
        if (sent == BREAK_NET_SEND_OK) t->stats.voice_frames_sent++;
        else if (sent == BREAK_NET_SEND_OVERLOAD) t->stats.send_overloads++;
        else t->stats.send_closed++;
    }
}


/* CoreAppNetworkHooks.level_user_intents: one entry per occupied slot
 * (prediction open and authenticated), in ascending slot order, popping at
 * most one queued input per slot. A slot without queued input reports no
 * HAS_INPUT, and core_app_level_users_apply steps it with the slot's last
 * input, as the reference's network input handler does. */
static u32 net_level_user_intents(void *user, u32 tick, CoreAppLevelUserIntent *out,
                                  u32 capacity) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    u32 count = 0u;
    (void)tick;
    if (!t || !out || !t->level_users) return 0u;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS && count < capacity; ++i) {
        CoreAppLevelUserIntent *intent;
        if (!t->prediction_open[i] || !t->authenticated[i] || t->session_ids[i] == 0u) continue;
        intent = &out[count++];
        memset(intent, 0, sizeof(*intent));
        intent->slot = i;
        intent->flags = CORE_APP_LEVEL_USER_PRESENT;
        intent->session = t->session_ids[i];
        if (t->world_client_view) {
            CoreAppNetClientViewSnapshot snapshot;
            intent->view_flags = CORE_APP_LEVEL_USER_VIEW_REQUIRED;
            if (core_app_net_transport_client_view_snapshot(t, i, &snapshot) == BREAK_RUNTIME_OK &&
                snapshot.valid) {
                intent->view_flags |= CORE_APP_LEVEL_USER_VIEW_VALID;
                memcpy(intent->view_direction, snapshot.direction, sizeof(intent->view_direction));
            }
        }
        if (t->level_user_count[i] != 0u) {
            const u8 *input = t->level_user_inputs[i][t->level_user_head[i]];
            intent->flags |= CORE_APP_LEVEL_USER_HAS_INPUT;
            intent->ax = (i32)net_world_prediction_get_u32(input);
            intent->ay = (i32)net_world_prediction_get_u32(input + 4);
            intent->buttons = net_world_prediction_get_u32(input + 8);
            t->level_user_committed_tick[i] =
                t->level_user_input_ticks[i][t->level_user_head[i]];
            t->level_user_head[i] = (t->level_user_head[i] + 1u) % CORE_APP_LEVEL_USERS_MAX;
            t->level_user_count[i]--;
        }
    }
    return count;
}

/* CoreAppNetworkHooks.level_user_states: the runtime's live slots for this
 * tick replace the previous set, so a slot that left publishes zeros. */
static void net_level_user_states(void *user, u32 tick, u64 generation,
                                  const CoreAppLevelUserState *states, u32 count) {
    CoreAppNetTransport *t = (CoreAppNetTransport *)user;
    (void)tick;
    (void)generation;
    if (!t || !t->level_users || (count != 0u && !states)) return;
    memset(t->level_user_states, 0, sizeof(t->level_user_states));
    for (u32 i = 0u; i < count; ++i) {
        if (states[i].slot < CORE_APP_NET_MAX_CONNECTIONS) {
            t->level_user_states[states[i].slot] = states[i];
        }
    }
}

static BreakRuntimeError net_attach_bus(void *user, BreakRuntimeBus *bus) {
    return core_app_net_transport_attach_bus((CoreAppNetTransport *)user, bus);
}

static BreakRuntimeError net_world_adapter_register_hook(void *user, BreakRuntimeBus *bus,
                                                         BreakRuntimeCoordinator *coordinator) {
    return core_app_net_transport_world_adapter_register((CoreAppNetTransport *)user, bus,
                                                         coordinator);
}

static BreakRuntimeWorldSession *net_world_adapter_hook(void *user) {
    return core_app_net_transport_world_adapter((CoreAppNetTransport *)user);
}

void core_app_net_transport_hooks(CoreAppNetTransport *transport, CoreAppNetworkHooks *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!transport) return;
    out->user = transport;
    out->start = net_start;
    out->tick = net_tick;
    out->stop_admission = net_stop_admission;
    out->stop_producers = net_stop_producers;
    out->drain = net_drain;
    out->destroy = net_destroy;
    out->physics_correction_wanted = net_physics_correction_wanted;
    out->physics_correction = net_physics_correction;
    out->voice_frame = net_voice_frame;
    out->attach_bus = net_attach_bus;
    out->world_adapter_register = net_world_adapter_register_hook;
    out->world_adapter = net_world_adapter_hook;
    if (transport->combat) {
        out->combat_bind = net_combat_bind;
        out->combat_unbind = net_combat_unbind;
    }
    if (transport->level_users) {
        out->level_user_intents = net_level_user_intents;
        out->level_user_states = net_level_user_states;
        out->prediction_context = net_prediction_context_publish;
        out->prediction_context_unbind = net_prediction_context_unbind;
        out->character_prediction = net_character_prediction;
    }
}
