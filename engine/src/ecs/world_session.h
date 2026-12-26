#pragma once

#include <ecs/world_delta_wire.h>
#include <ecs/world_snapshot_log.h>
#include <network/break_replication_session.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Every function is owner-thread only. The bridge callback only reassembles and
 * queues BRFG completions; break_world_session_drain is the sole World apply
 * entry point. schemas, clock state and each drained World are borrowed. */
typedef struct BreakWorldSession BreakWorldSession;

typedef struct {
    const BreakComponentSchemaRegistry *schemas;
    u64 protocol_version;
    u64 level_generation;
    BreakReplicationSessionBridgeConfig bridge;
    /* Zero selects 8 entries, 1 MiB of BRWD history, 64 KiB per packet and a
     * 30-tick need-full interval. Limits are per connection. */
    size_t history_entry_limit;
    size_t history_byte_limit;
    size_t packet_byte_limit;
    u64 need_full_tick_interval;
    u32 identity_capacity;
    u64 identity_first_id;
    u32 identity_world_key;
    const BreakNetEntityMap *identity_publisher;
} BreakWorldSessionConfig;

#define BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE 32u
#define BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2 40u

typedef enum {
    BREAK_WORLD_SESSION_CONTROL_NEED_FULL = 1,
    BREAK_WORLD_SESSION_CONTROL_ACK = 2
} BreakWorldSessionControlKind;

typedef struct {
    BreakWorldSessionControlKind kind;
    u64 delta_id;
    u64 target_snapshot_id;
    u64 target_tick;
    u64 level_generation;
} BreakWorldSessionControl;

typedef struct {
    size_t history_count;
    size_t history_bytes;
    u64 confirmed_snapshot_id;
    u64 confirmed_tick;
    u64 next_delta_id;
    bool attempt_pending;
    u64 attempt_target_snapshot_id;
    u64 attempt_target_tick;
    bool force_full; /* the next new attempt must be full (NEED_FULL or rebaseline) */
} BreakWorldSessionSenderState;

typedef struct {
    size_t applied_packets;
    size_t need_full_packets;
    size_t rejected_packets;
    size_t drained_packets;
    size_t need_full_suppressed;
    size_t published_full_packets;
    size_t published_delta_packets;
    size_t acknowledged_packets;
    BreakReplicationSessionBridgeStats bridge;
} BreakWorldSessionStats;

u64 break_world_session_stream_epoch(u64 protocol_version, u64 schema_hash,
                                     u64 level_generation);
BreakWorldSession *break_world_session_create(const BreakWorldSessionConfig *config);
void break_world_session_destroy(BreakWorldSession *session);
BreakReplicationSessionBridge *break_world_session_bridge(BreakWorldSession *session);
bool break_world_session_rebaseline(BreakWorldSession *session, u64 level_generation);
u64 break_world_session_level_generation(const BreakWorldSession *session);
bool break_world_session_open(BreakWorldSession *session, BreakConnectionKey connection);
bool break_world_session_close(BreakWorldSession *session, BreakConnectionKey connection);
/* Returns false for an unknown connection. An open connection without a
 * confirmed target reports zero id/tick. Outputs are optional. */
bool break_world_session_baseline(const BreakWorldSession *session,
                                  BreakConnectionKey connection,
                                  u64 *out_snapshot_id, u64 *out_tick);
/* Returns only this connection's last-confirmed BRWD/v2 identity binding.
 * False for unknown connections, disabled identity receive or missing bindings;
 * outputs are cleared on every failure. */
bool break_world_session_identity_entity(const BreakWorldSession *session,
                                         BreakConnectionKey connection,
                                         BreakNetEntityId id, Entity *out_entity);
bool break_world_session_identity_id(const BreakWorldSession *session,
                                     BreakConnectionKey connection, Entity entity,
                                     BreakNetEntityId *out_id);
/* Drains only this connection, preserving every other connection's queue order.
 * Decode failures increment rejected_packets. Valid BRWD packets rejected for
 * base/schema/level/target/apply also increment need_full_packets; rejected is
 * therefore the total failure count and need_full is a subset. */
size_t break_world_session_drain(BreakWorldSession *session,
                                 BreakConnectionKey connection, World *world,
                                 size_t max_packets);
/* NEED_FULL is rate-limited per connection and takes priority over the latest
 * coalesced ACK. The caller may send the returned value more than once after a
 * transport overload; polling consumes only the local event. */
bool break_world_session_poll_control(BreakWorldSession *session,
                                      BreakConnectionKey connection,
                                      BreakWorldSessionControl *out_control);
/* Returns the exact BRWC size (32 for initial-level v1, 40 after rebaseline).
 * Invalid fields or insufficient capacity return 0 without modifying out. */
usize break_world_session_encode_control(const BreakWorldSession *session,
                                         const BreakWorldSessionControl *control,
                                         u8 *out, usize capacity);
BreakNetSendResult break_world_session_send_control(
    BreakWorldSession *session, BreakConnectionKey connection,
    const BreakWorldSessionControl *control);
BreakNetSendResult break_world_session_send_control_correlated(
    BreakWorldSession *session, BreakConnectionKey connection,
    const BreakWorldSessionControl *control, u64 correlation_id);
/* BreakSessionMessageHandler for 0x400B. ACK requires an exact history
 * (delta_id, target id, tick) match and trims through that entry. NEED_FULL
 * forces the next newly created attempt to be full. */
bool break_world_session_handle_control(BreakConnectionKey connection,
                                        const BreakNetOwnedMessage *message,
                                        void *user_data);
/* Publishes a full packet until an ACK establishes a baseline. Delta chains
 * use the newest unacknowledged target. History or packet budget pressure and
 * NEED_FULL fall back to full with a fresh delta_id. Transport backpressure
 * after attempt creation leaves the immutable attempt pending; the next call
 * resumes unsent fragments without reading the supplied World again. An
 * OVERLOAD while cloning, encoding or fragmenting creates no attempt, and the
 * next call builds the same publication again. */
BreakNetSendResult break_world_session_publish(BreakWorldSession *session,
                                               BreakConnectionKey connection,
                                               World *world, u64 tick);
/* Like break_world_session_publish, but culls the built snapshot to this
 * connection's AOI scope before it enters the attempt/delta chain: `keep` is
 * called once per entity of the full snapshot (snapshot order, this thread)
 * and only admitted entities reach the connection. The connection's history
 * and confirmed baseline are its own filtered views, so deltas stay correct
 * per connection; a NULL `keep` behaves like break_world_session_publish. An
 * active attempt resumes without rebuilding or refiltering. */
BreakNetSendResult break_world_session_publish_filtered(
    BreakWorldSession *session, BreakConnectionKey connection, World *world,
    u64 tick, BreakWorldSnapshotEntityFilter keep, void *keep_user);
/* Borrows an immutable target and lets this connection's attempt/history retain
 * it. An active attempt resumes without inspecting target or level_generation. */
BreakNetSendResult break_world_session_publish_snapshot(
    BreakWorldSession *session, BreakConnectionKey connection,
    BreakWorldSnapshot *target, u64 level_generation);
/* Like break_world_session_publish_snapshot, but culls the shared immutable
 * `target` to this connection's AOI scope before it enters the attempt/delta
 * chain. `target` is borrowed and unchanged (the connection retains its own
 * filtered view); callers can fan one published snapshot out to many
 * connections with different scopes. A NULL `keep` behaves like
 * break_world_session_publish_snapshot. An active attempt resumes without
 * refiltering. Returns INVALID when the filtered view cannot be built. */
BreakNetSendResult break_world_session_publish_snapshot_filtered(
    BreakWorldSession *session, BreakConnectionKey connection,
    BreakWorldSnapshot *target, u64 level_generation,
    BreakWorldSnapshotEntityFilter keep, void *keep_user);
/* As break_world_session_publish_snapshot_filtered, but reports the id and tick
 * of the snapshot this connection actually targets: the filtered view's id/tick
 * when `keep` is set, or `target`'s own id/tick when `keep` is NULL. Callers
 * that track per-connection target identity (the Runtime adapter's attempt/epoch
 * bookkeeping) must use these, since each connection's filtered view has its own
 * id. Outputs are written only on BREAK_NET_SEND_OK or BREAK_NET_SEND_OVERLOAD
 * (a new or resumed attempt exists); otherwise they are left unchanged. Either
 * out pointer may be NULL. */
BreakNetSendResult break_world_session_publish_snapshot_filtered_id(
    BreakWorldSession *session, BreakConnectionKey connection,
    BreakWorldSnapshot *target, u64 level_generation,
    BreakWorldSnapshotEntityFilter keep, void *keep_user,
    u64 *out_target_id, u64 *out_target_tick);
/* As break_world_session_publish_snapshot_filtered_id, but applies both the
 * entity and component predicates of a view filter. A NULL filter preserves
 * the unfiltered target. An active attempt resumes without evaluating it. */
BreakNetSendResult break_world_session_publish_snapshot_view_id(
    BreakWorldSession *session, BreakConnectionKey connection,
    BreakWorldSnapshot *target, u64 level_generation,
    const BreakWorldSnapshotViewFilter *filter,
    u64 *out_target_id, u64 *out_target_tick);
/* Reliable per-epoch publishing: sends this connection the next epoch of
 * `log` that `reader` has not read yet (ecs/world_snapshot_log.h), so every
 * epoch reaches the connection in order instead of only the latest one.
 *
 * - An active attempt (a previous transport OVERLOAD) is resumed first; no
 *   epoch is read until it finished, so an epoch is never skipped behind it.
 * - The next epoch goes through break_world_session_publish_snapshot_filtered_id
 *   (culled by `keep`, or unfiltered when it is NULL): full until an ACK
 *   establishes a baseline, then deltas.
 * - LAGGED (the reader was evicted from the log) forces the next packet to
 *   be full, because the epochs in between are gone. The full carries the
 *   newest epoch; the older retained ones are skipped, since resuming from
 *   the oldest would leave the reader a whole log behind.
 * - The epoch is consumed (break_world_snapshot_log_advance) only once an
 *   attempt exists; INVALID or OVERLOAD before attempt creation leaves the
 *   same epoch to be offered again on the next call.
 *
 * *out_epoch (may be NULL) gets the epoch sent or resumed on SENT and
 * OVERLOAD when an attempt exists; 0 when the resumed attempt was started by
 * another publish call or no attempt was created. Owner thread only, like
 * the other publish calls. */
typedef enum {
    BREAK_WORLD_SESSION_LOG_SENT = 0,  /* one epoch fully sent */
    BREAK_WORLD_SESSION_LOG_IDLE,      /* the reader is up to date */
    BREAK_WORLD_SESSION_LOG_OVERLOAD,  /* transport backpressure or pre-attempt build failure */
    BREAK_WORLD_SESSION_LOG_CLOSED,    /* unknown connection or closed session */
    BREAK_WORLD_SESSION_LOG_INVALID    /* bad argument, reader or snapshot */
} BreakWorldSessionLogResult;

BreakWorldSessionLogResult break_world_session_publish_from_log(
    BreakWorldSession *session, BreakConnectionKey connection, BreakWorldSnapshotLog *log,
    BreakWorldSnapshotReaderId reader, u64 level_generation, u64 *out_epoch);
/* As break_world_session_publish_from_log, but each epoch is culled by `keep`
 * (with `keep_user`) to this connection's view before it is sent; a NULL
 * `keep` sends the full epoch, exactly as break_world_session_publish_from_log.
 * A resumed attempt keeps the view it was built with. INVALID, or OVERLOAD
 * before attempt creation, leaves the epoch to be offered again. */
BreakWorldSessionLogResult break_world_session_publish_from_log_filtered(
    BreakWorldSession *session, BreakConnectionKey connection, BreakWorldSnapshotLog *log,
    BreakWorldSnapshotReaderId reader, u64 level_generation,
    BreakWorldSnapshotEntityFilter keep, void *keep_user, u64 *out_epoch);
/* As break_world_session_publish_from_log_filtered, with a combined entity and
 * component view filter. Invalid view construction leaves the epoch unread. */
BreakWorldSessionLogResult break_world_session_publish_from_log_view(
    BreakWorldSession *session, BreakConnectionKey connection, BreakWorldSnapshotLog *log,
    BreakWorldSnapshotReaderId reader, u64 level_generation,
    const BreakWorldSnapshotViewFilter *filter, u64 *out_epoch);

bool break_world_session_sender_state(const BreakWorldSession *session,
                                      BreakConnectionKey connection,
                                      BreakWorldSessionSenderState *out_state);
void break_world_session_stats(const BreakWorldSession *session,
                               BreakWorldSessionStats *out_stats);

#ifdef BREAK_WORLD_DELTA_TESTING
void break_world_session_test_fail_identity_delta_once(void);
void break_world_session_test_fail_fragment_once(void);
#endif

#ifdef __cplusplus
}
#endif
