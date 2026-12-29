#pragma once

/* Authenticated snapshot transport for core_app.
 *
 * Compiled into the executable only when CORE_APP_ENABLE_NETWORK and
 * BREAK_ENABLE_SNOWFLAKE are both on. It owns one STEP-mode reactor, one
 * session manager and one acceptor, all driven from the CoreAppThread
 * through CoreAppNetworkHooks. TLS and AUTH-v2 are mandatory: there is no
 * plaintext or unauthenticated path. Only AUTHENTICATED sessions receive
 * snapshots. Peer snapshots go through core_app_snapshot_admit and only
 * change counters; the transport has no pointer to the level.
 */

#include "core_app.h"

#include <ecs/net_entity_map.h>
#include <runtime/runtime_world_session.h>

typedef struct CoreAppNetTransport CoreAppNetTransport;

/* Connection slots per server; also the number of prediction slot entities. */
#define CORE_APP_NET_MAX_CONNECTIONS 8u

/* Epochs the reliable World log (world_reliable_publish) keeps. */
#define CORE_APP_NET_WORLD_LOG_CAPACITY 32u
/* Unacknowledged reliable World packets per connection, kept below the World
 * session's default history limit of 8 entries. */
#define CORE_APP_NET_WORLD_RELIABLE_IN_FLIGHT 4u
/* Device keys a keyring_file may list (break_keyring capacity). */
#define CORE_APP_NET_KEYRING_CAPACITY 1024u
/* A running server re-reads keyring_file and enroll_codes_file every this many ticks. */
#define CORE_APP_NET_KEYRING_RELOAD_TICKS 60u
/* Enrollment accepts per source IP in a one-minute sliding window. */
#define CORE_APP_NET_ENROLL_DEFAULT_PER_IP_PER_MINUTE 60u
/* Largest --prediction-interest-radius. */
#define CORE_APP_NET_PREDICTION_INTEREST_RADIUS_MAX 1000000u

typedef struct CoreAppNetTransportConfig {
    const char *bind;      /* "HOST:PORT"; PORT 0 picks an ephemeral port */
    const char *tls_cert;  /* PEM server certificate */
    const char *tls_key;   /* PEM server key */
    /* Exactly one of psk_env and keyring_file is set. */
    const char *psk_env;   /* environment variable holding 64 hex digits; key id "coreapp1" */
    /* break_keyring file of per-device keys ("<16 hex key id> <64 hex psk>"
     * per line). Start fails unless it loads. While running it is re-read
     * every CORE_APP_NET_KEYRING_RELOAD_TICKS ticks; a key no longer listed
     * (or listed with a new psk) closes its sessions, and a file that does
     * not load keeps the current keys. */
    const char *keyring_file;
    /* Optional one-time enrollment codes. Requires keyring_file. Each issued
     * key is appended to that file before the success reply is queued. */
    const char *enroll_codes_file;
    /* Zero selects CORE_APP_NET_ENROLL_DEFAULT_PER_IP_PER_MINUTE. */
    u32 enroll_per_ip_per_minute;
    const char *port_file; /* receives the bound port after start; removed on exit */
    u32 poll_ms;           /* per-tick socket wait, 0..100; 0 never blocks the tick */
    bool voice_relay;      /* forward accepted peer voice to every other peer */
    bool aspect_replication;
    bool combat;
    bool combat_projectile;
    bool world_replication;
    /* World replication publishes through the Runtime adapter by default; true
     * restores the per-slot legacy publish for fallback diagnosis. */
    bool world_use_legacy_publish;
    /* Reliable per-epoch World publishing: every tick's snapshot goes into a
     * BreakWorldSnapshotLog and each connection receives all of them in
     * order (break_world_session_publish_from_log_filtered) instead of only the
     * latest. A connection more than CORE_APP_NET_WORLD_LOG_CAPACITY epochs
     * behind is evicted and gets a full packet next. Requires
     * world_replication; takes precedence over world_use_legacy_publish. */
    bool world_reliable_publish;
    /* Each connection drives one server-owned body through prediction input
     * batches and receives prediction snapshots (core_app_network.h
     * "Prediction channel"). The body is not a level entity. */
    bool prediction;
    /* Physical interest radius (--level-user-interest-radius): 0 (default)
     * culls nothing by physics position. Otherwise another slot is published
     * only while its level user is live (component 16 bit0) and within this
     * distance of the viewer's own level user in the xz plane (components 13
     * and 15). Combined with prediction_interest_radius both rules must pass.
     * Requires level_users. */
    u32 level_user_interest_radius;
    /* Optional identity directory file (--identity-directory-file): the
     * per-slot key_id directory is loaded at start (a malformed file fails
     * the start), checked every 60 ticks and saved atomically when its
     * content changed, and saved once more on destroy, so a device keeps its
     * slot across a server restart. A failed save is retried at the next
     * check. Without it the directory lives only in memory. */
    const char *identity_directory_file;
    /* Optional shared identity directory (--identity-directory-shared-file):
     * registers a device's first slot immediately and looks up its preferred
     * slot on reconnect. Requires keyring_file and is mutually exclusive with
     * identity_directory_file. */
    const char *identity_directory_shared_file;
    /* Group culling (--prediction-interest-same-group): another slot is
     * published only when the first four bytes of its key_id match the viewer's
     * (the deployment's group id), in addition to the other interest rules.
     * Slots without an identity are never shared. Requires world_replication
     * and prediction, and is incompatible with prediction_anonymous and
     * world_use_legacy_publish. */
    bool prediction_interest_same_group;
    /* Also cull the fixed diagnostic objects by the physical radius
     * (--interest-cull-fixed-objects): without it they are always published.
     * Requires level_user_interest_radius. */
    bool interest_cull_fixed_objects;
    /* Anonymous prediction slots (--prediction-anonymous): slot entities do
     * not carry component 10, so no connection can read any device's key_id
     * from the World. Authentication is unchanged; only publication changes.
     * Requires world_replication and prediction. The identity directory
     * still returns a device to its slot, so the slot entity id stays the
     * same across that device's sessions (and restarts, with
     * identity_directory_file): peers can link its sessions without
     * learning the key_id. */
    bool prediction_anonymous;
    /* Client view (--world-client-view): each prediction slot also carries
     * component 19, a u32 view yaw in 1/65536 turns, and component 20, an
     * i32 view pitch in 1/65536 turns (positive up, at most +-80 degrees),
     * which the connection that owns the slot may write through its own
     * inbound World. Like the
     * reference's DelegateAuthority to the connection's actor, a connection
     * is granted only its own slot while open; other slots and every other
     * component stay server-written. Requires world_replication and
     * prediction. */
    bool world_client_view;
    /* Level users (--level-users): each authenticated prediction connection
     * also drives a physics character in the level simulation. The transport
     * offers the intents through CoreAppNetworkHooks.level_user_intents and
     * accepts the resulting states through level_user_states, published on
     * the slot's World components 13..16. Requires world_replication and
     * prediction. */
    bool level_users;
    /* 0 (default) publishes every prediction slot to every connection.
     * 1..CORE_APP_NET_PREDICTION_INTEREST_RADIUS_MAX culls each connection's
     * World view to the fixed objects, its own slot and the other occupied
     * slots whose 3D position is within this distance of its own, each axis
     * measured around the u32 position ring
     * (core_app_prediction_slot_in_interest). x, y and z are read from
     * components 7, 11 and 17 of the published snapshot. It applies on the
     * Runtime publication path and, with world_reliable_publish, to every
     * epoch of the reliable log path.
     * Requires world_replication and prediction. create refuses it, as well
     * as level_user_interest_radius and prediction_interest_same_group,
     * whenever world_use_legacy_publish is set (even together with
     * world_reliable_publish), because the legacy path has no per-connection
     * cull. */
    u32 prediction_interest_radius;
    /* Optional remote identity directory. Address, port, CA, client cert and
     * client key are required together; server_name alone is optional. Remote
     * mode requires keyring_file and excludes both local directory modes. */
    const char *identity_directory_address;
    const char *identity_directory_ca;
    const char *identity_directory_cert;
    const char *identity_directory_key;
    const char *identity_directory_server_name;
    u32 identity_directory_port;
    f32 projectile_damage_drop_per_meter;
    f32 projectile_damage_drop_min_distance;
    /* Reference rifle spread on the User's weapon; requires combat. */
    bool combat_weapon_spread;
    bool combat_auto_revive;
    u64 combat_spread_seed;
    /* Publish component 10 only for the receiving connection's own prediction
     * slot. Requires world_replication and prediction; incompatible with
     * prediction_anonymous and world_use_legacy_publish. */
    bool prediction_identity_self_only;
    /* Publish fixed objects as ids 1..2 and prediction slots as ids 3..10 in a
     * separate BRWD/v2 identity namespace. Requires world_replication. */
    bool world_identity;
    /* Bind fixed Aspect objects to persistent ids 1..2. Requires
     * aspect_replication. */
    bool aspect_identity;
} CoreAppNetTransportConfig;

typedef struct CoreAppNetClientViewSnapshot {
    bool valid;
    u32 slot;
    u64 session_id;
    u64 level_generation;
    u32 yaw;
    i32 pitch;
    f32 direction[3];
} CoreAppNetClientViewSnapshot;

BreakRuntimeError core_app_net_transport_client_view_snapshot(
    const CoreAppNetTransport *transport, u32 slot,
    CoreAppNetClientViewSnapshot *out);

/* Validates the configuration shape (every field present, exactly one of
 * psk_env and keyring_file, bind parses, prediction_interest_radius within
 * range, with its prerequisites, and no culling option with the legacy
 * World publish).
 * Reads no secret and opens no socket; start does both. */
CoreAppNetTransport *core_app_net_transport_create(const CoreAppNetTransportConfig *config);
/* Destroys and frees the transport. When the destroy fails (the reactor did
 * not stop, or the global auth hook could not be cleared) the memory is
 * leaked on purpose, because live code still points at it. */
void core_app_net_transport_free(CoreAppNetTransport *transport);

/* Fills hooks bound to the transport. The transport must outlive the run. */
void core_app_net_transport_hooks(CoreAppNetTransport *transport, CoreAppNetworkHooks *out);

/* Network events on the runtime message bus (design:
 * docs/design/runtime_message_model.md "网络事件接入总线"). After attach,
 * every event the reactor produces (queued, or dropped because the reactor
 * queue was full) is published as one message of kind
 * CORE_APP_NET_EVENT_KIND on the thread that steps the reactor. The
 * payload is a CoreAppNetEventNotice in little-endian order
 * (CORE_APP_NET_EVENT_SIZE bytes) and the message carries the event's
 * correlation id; the event payload itself never goes on the bus, the
 * transport still handles it. Publishing never waits: a full subscriber
 * queue drops that copy and the event counts as undelivered. attach
 * registers the kind as a control kind unless it is registered already
 * with the same parameters (REJECTED otherwise), and is REJECTED while the
 * transport runs; NULL detaches. The bus must outlive the run. */
#define CORE_APP_NET_EVENT_VERSION 1u
#define CORE_APP_NET_EVENT_SIZE 40u

typedef struct {
    u32 type;            /* BreakNetEventType */
    u32 reason;
    u64 connection_key;
    u64 correlation_id;  /* MESSAGE_RECEIVED only */
    u64 payload_size;    /* MESSAGE_RECEIVED only */
    u16 message_id;      /* MESSAGE_RECEIVED only */
    bool queued;         /* false: the reactor queue was full */
} CoreAppNetEventNotice;

typedef struct {
    u64 published;    /* notices delivered to at least one subscriber */
    u64 undelivered;  /* notices at least one subscriber missed */
} CoreAppNetEventStats;

struct BreakRuntimeBus;
BreakRuntimeError core_app_net_transport_world_adapter_register(
    CoreAppNetTransport *transport, BreakRuntimeBus *bus,
    BreakRuntimeCoordinator *coordinator);
BreakRuntimeWorldSession *core_app_net_transport_world_adapter(
    CoreAppNetTransport *transport);
/* The publication the adapter fans out from: owned by the transport, created
 * with the World state and destroyed only after the adapter. NULL while World
 * replication is off or not started. */
BreakWorldSnapshotPublication *core_app_net_transport_world_publication(
    const CoreAppNetTransport *transport);
BreakRuntimeError core_app_net_transport_world_submit(
    CoreAppNetTransport *transport,
    const BreakRuntimeWorldCommand *command, u64 correlation_id);
BreakRuntimeError core_app_net_transport_attach_bus(CoreAppNetTransport *transport,
                                                    struct BreakRuntimeBus *bus);
BreakRuntimeError core_app_net_transport_event_stats(CoreAppNetTransport *transport,
                                                     CoreAppNetEventStats *out);
/* False for a wrong size or a nonzero reserved byte. */
bool core_app_net_event_notice_decode(const void *data, usize size, CoreAppNetEventNotice *out);

#ifdef CORE_APP_NET_TRANSPORT_TESTING
#include "core_app_identity_remote.h"
#include "core_app_prediction_context.h"

#include <ecs/world_session.h>
#include <network/break_online_types.h>

typedef struct BreakNetReactor BreakNetReactor;
typedef struct BreakAspectStore BreakAspectStore;
typedef struct BreakSpatialIndex BreakSpatialIndex;
typedef struct BreakAspectReplication BreakAspectReplication;
typedef struct BreakAspectSession BreakAspectSession;

typedef struct CoreAppNetAspectTestView {
    bool enabled;
    bool created;
    BreakAspectStore *authoritative;
    BreakAspectStore *inbound;
    BreakSpatialIndex *spatial_index;
    BreakAspectReplication *replication;
    BreakAspectSession *session;
    BreakOnlineHandle objects[2];
    u32 open_count;
    usize scope_count;
    u64 opened;
    u64 closed;
    u64 sent_fragments;
    u64 level_baselines;
    u64 synced_levels[CORE_APP_NET_MAX_CONNECTIONS];
    u64 csnp_levels[CORE_APP_NET_MAX_CONNECTIONS];
} CoreAppNetAspectTestView;

bool core_app_net_transport_aspect_for_test(CoreAppNetTransport *transport,
                                            CoreAppNetAspectTestView *out);
BreakRuntimeError core_app_net_transport_aspect_sync_for_test(CoreAppNetTransport *transport,
                                                              u64 key);

typedef struct CoreAppNetWorldTestView {
    bool enabled;
    bool created;
    BreakComponentSchemaRegistry *schemas;
    World *authoritative;
    World *diagnostic;
    BreakWorldSession *session;
    Entity objects[2];
    /* Combined --world-replication --prediction only; zero otherwise. */
    Entity prediction_slots[CORE_APP_NET_MAX_CONNECTIONS];
    BreakNetEntityMap *prediction_ids;
    BreakNetEntityMap *identity_publisher;
    u32 prediction_slot_count;
    u64 level_generation;
    u32 open_count;
    u64 opened;
    u64 closed;
    u64 sent_fragments;
    u64 terminal_errors;
    u64 snapshot_build_failures;
    u64 publish_rejected;
    u64 notice_overloads;
    u64 level_rebaselines;
    u64 client_view_merged;   /* fresh complete client-view merges, including unchanged */
    u64 client_view_rejected; /* inbound batches the merge refused */
    u64 client_view_regranted; /* grants given back after a level rebaseline */
    bool reliable;
    u64 reliable_published;
    u64 reliable_evictions;
    u64 reliable_backlog_max;
    u32 reliable_readers;
} CoreAppNetWorldTestView;

typedef struct CoreAppNetConnectionTestView {
    u64 key;
    bool authenticated;
    bool reclaim_pending;
    u64 session_id;
    int session_state;
    bool correction_pending;
    bool physics_baseline_owned;
    usize physics_baseline_size;
    bool clock_probe_pending;
    u32 clock_samples;
    bool world_open;
    bool world_desired_open;
    bool world_admission_pending;
    u32 world_transition_kind;
    u64 world_transition_key;
    u64 world_epoch;
    World *world_diagnostic;
    World *world_pending_diagnostic;
    bool voice_rate_ready;
    struct BreakVoiceReceiver *voice_receiver;
    u64 voice_accepted;
    u64 voice_played;
    u32 voice_mute_count;
} CoreAppNetConnectionTestView;

bool core_app_net_transport_connection_for_test(CoreAppNetTransport *transport, u32 slot,
                                                CoreAppNetConnectionTestView *out);
bool core_app_net_transport_authenticate_for_test(CoreAppNetTransport *transport, u64 key);
bool core_app_net_transport_seed_physics_for_test(CoreAppNetTransport *transport, u64 key);
void core_app_net_transport_pump_for_test(CoreAppNetTransport *transport);
/* Runs the next real CSNP encode with zero capacity in net_send_pending. */
void core_app_net_transport_snapshot_fail_next_encode_for_test(CoreAppNetTransport *transport);
/* Fills the real reactor immediately before the next CSNP send. */
void core_app_net_transport_snapshot_overload_next_send_for_test(CoreAppNetTransport *transport);

bool core_app_net_transport_world_for_test(CoreAppNetTransport *transport,
                                           CoreAppNetWorldTestView *out);
BreakNetSendResult core_app_net_transport_world_publish_for_test(CoreAppNetTransport *transport,
                                                                 u64 key);
bool core_app_net_transport_world_control_for_test(CoreAppNetTransport *transport, u64 key,
                                                   const BreakNetOwnedMessage *message);
World *core_app_net_transport_world_reopen_for_test(CoreAppNetTransport *transport, u64 key);
/* The open connection's inbound (diagnostic) World, or NULL. */
World *core_app_net_transport_world_inbound_for_test(CoreAppNetTransport *transport, u64 key);
/* Stages a u32 component of prediction slot `slot` in `key`'s diagnostic
 * World. This is not an applied packet or a merge; client-view tests must
 * subsequently encode and queue a real full before draining. */
bool core_app_net_transport_world_inbound_set_for_test(CoreAppNetTransport *transport, u64 key,
                                                       u32 slot, u32 component, u32 value);
/* True when some connection currently holds the client-view grant of
 * prediction slot `slot`. */
bool core_app_net_transport_world_owns_for_test(CoreAppNetTransport *transport, u32 slot);
bool core_app_net_transport_world_open_for_test(CoreAppNetTransport *transport, u64 key);
void core_app_net_transport_world_close_for_test(CoreAppNetTransport *transport, u64 key);
void core_app_net_transport_world_disconnect_for_test(CoreAppNetTransport *transport, u64 key);
int core_app_net_transport_world_slot_for_test(CoreAppNetTransport *transport, u64 key);
void core_app_net_transport_world_drain_for_test(CoreAppNetTransport *transport, u64 now_ms);
/* Runs only the reliable World publish step of a tick at `tick`, without
 * stepping the reactor, so a test can keep the outbound queue full. */
void core_app_net_transport_world_reliable_tick_for_test(CoreAppNetTransport *transport, u32 tick);
/* Makes the next Runtime-path snapshot build fail once. */
void core_app_net_transport_world_fail_next_build_for_test(CoreAppNetTransport *transport);
/* Prediction seams: open the body of the slot holding `key` and apply one
 * input (accelerations on x, y and z) to it through the transport's prediction
 * apply path.
 * Opening returns true, without resetting the body, when it is already open.
 * Both return false when prediction is off or the key has no slot; opening
 * also returns false when the prediction session refuses the key, and
 * applying when the body is not open or the step refuses. */
bool core_app_net_transport_prediction_open_for_test(CoreAppNetTransport *transport, u64 key);
/* Closes the prediction body of the slot holding `key`, as a disconnect
 * would: queued level user inputs and the published level user state are
 * dropped and the slot's World components read as empty afterwards. */
void core_app_net_transport_prediction_close_for_test(CoreAppNetTransport *transport, u64 key);
bool core_app_net_transport_prediction_apply_for_test(CoreAppNetTransport *transport, u64 key,
                                                      i32 accel_x, i32 accel_y,
                                                      i32 accel_z);
bool core_app_net_transport_prediction_deliver_for_test(CoreAppNetTransport *transport,
                                                        u64 key, const void *bytes, usize size,
                                                        u64 sequence);
bool core_app_net_transport_prediction_last_tick_for_test(CoreAppNetTransport *transport,
                                                          u64 key, u64 *out_tick);
bool core_app_net_transport_prediction_context_stats_for_test(
    CoreAppNetTransport *transport, CoreAppPredictionContextDriverStats *out);
/* Copies every slot's prediction body into the authoritative World once, as
 * the tick does after the pump. */
void core_app_net_transport_world_prediction_sync_for_test(CoreAppNetTransport *transport);
/* Filters `snapshot` the way the Runtime publication and reliable log paths
 * fan it out to `key` with the configured integer, physical or same-group
 * interest rule: the context comes from the transport's publish_keep_user_for
 * hook, so a key without a slot gets the fallback. NULL when no interest rule
 * is configured or the view cannot be built; the caller releases the view. */
BreakWorldSnapshot *core_app_net_transport_world_prediction_view_for_test(
    CoreAppNetTransport *transport, u64 key, const BreakWorldSnapshot *snapshot);
CoreAppIdentityRemote *core_app_net_transport_identity_remote_for_test(
    CoreAppNetTransport *transport);
void core_app_net_transport_identity_remote_clock_for_test(
    CoreAppNetTransport *transport, BreakIdentityDirectoryClockMsFn clock_ms, void *clock_user);
void core_app_net_transport_identity_close_for_test(CoreAppNetTransport *transport, u64 key,
                                                    bool release);
/* Test-only (test_core_app_net_transport): the live reactor, or NULL. */
BreakNetReactor *core_app_net_transport_reactor_for_test(CoreAppNetTransport *transport);
/* Test-only: after the step that blocked the stop has returned, stops and
 * destroys the reactor and the acceptor a timed-out destroy kept, then frees
 * the transport. Returns false if the reactor still does not stop. */
bool core_app_net_transport_reclaim_for_test(CoreAppNetTransport *transport);
/* Test-only: runs one keyring reload now, as the tick does every
 * CORE_APP_NET_KEYRING_RELOAD_TICKS ticks. No-op without a keyring. */
void core_app_net_transport_keyring_reload_for_test(CoreAppNetTransport *transport);
/* Test-only: keys in the transport's ring; 0 when it holds none. */
u32 core_app_net_transport_keyring_count_for_test(const CoreAppNetTransport *transport);
/* Test-only: unused codes in the optional enrollment table; 0 when disabled. */
u32 core_app_net_transport_enroll_code_count_for_test(const CoreAppNetTransport *transport);

typedef enum CoreAppNetEnrollIoFault {
    CORE_APP_NET_ENROLL_IO_FAULT_NONE = 0,
    CORE_APP_NET_ENROLL_IO_FAULT_SHORT_WRITE = 1u << 0,
    CORE_APP_NET_ENROLL_IO_FAULT_EINTR_ONCE = 1u << 1,
    CORE_APP_NET_ENROLL_IO_FAULT_FSYNC_FIRST = 1u << 2,
    CORE_APP_NET_ENROLL_IO_FAULT_FSYNC_SECOND = 1u << 3,
    CORE_APP_NET_ENROLL_IO_FAULT_TRUNCATE = 1u << 4,
    CORE_APP_NET_ENROLL_IO_FAULT_EXTERNAL_APPEND_BEFORE_TRUNCATE = 1u << 5
} CoreAppNetEnrollIoFault;

typedef struct CoreAppNetEnrollIoTestView {
    u64 writes;
    u64 syncs;
    u64 truncates;
    bool unknown;
    bool lock_held;
} CoreAppNetEnrollIoTestView;

typedef void (*CoreAppNetEnrollIoHookFn)(void *user);
void core_app_net_transport_enroll_io_hook_for_test(CoreAppNetTransport *transport,
                                                     CoreAppNetEnrollIoHookFn hook,
                                                     void *user);
void core_app_net_transport_enroll_io_fault_for_test(CoreAppNetTransport *transport,
                                                      u32 fault_mask);
void core_app_net_transport_enroll_io_view_for_test(const CoreAppNetTransport *transport,
                                                     CoreAppNetEnrollIoTestView *out);
/* Test-only: while fail is true the enrollment UTC clock reports a read
 * failure, as a failing timespec_get would. */
void core_app_net_transport_enroll_clock_fault_for_test(CoreAppNetTransport *transport,
                                                         bool fail);
bool core_app_net_transport_enroll_cancel_for_test(CoreAppNetTransport *transport,
                                                    const u8 code[16],
                                                    const u8 key_id[8]);
#endif

/* Parses "HOST:PORT" with a dotted IPv4 host. Exposed for the CLI so a
 * malformed value fails before the runtime starts. */
bool core_app_net_parse_bind(const char *bind, char *host, usize host_capacity, u16 *port);
