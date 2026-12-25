#include "core_app_remote_aspect.h"

#include <network/break_online_aspect_session.h>
#include <network/break_replication_session.h>
#include <network/break_replication_wire.h>
#include <snow/common.h>

#include <stdlib.h>
#include <string.h>

#define REMOTE_ASPECT_PACKET_BYTES 2048u
#define REMOTE_ASPECT_COMPLETION_CAPACITY 16u
#define REMOTE_ASPECT_COMBAT_MASK ((UINT64_C(1) << 6u) | (UINT64_C(1) << 7u))

struct CoreAppRemoteAspectReceiver {
    BreakSessionManager *manager;
    BreakAspectSession *session;
    BreakAspectStore *store;
    BreakConnectionKey connection;
    BreakOnlineHandle source_handle;
    BreakOnlineHandle target_handle;
    CoreAppRemoteAspectState state;
    u64 initializations;
};

static u64 remote_aspect_clock(void *user)
{
    (void)user;
    return SnowNowMonotonicMs();
}

static BreakRuntimeError remote_aspect_store_create(BreakAspectStore **out,
                                                     BreakOnlineHandle source,
                                                     BreakOnlineHandle target,
                                                     bool persistent_identity)
{
    static const BreakAspectSchema schemas[] = {
        {1u, 1u, BREAK_ASPECT_U32, 4u},
        {2u, 1u, BREAK_ASPECT_U32, 4u},
        {3u, 1u, BREAK_ASPECT_F32, 4u},
        {4u, 1u, BREAK_ASPECT_F32, 4u},
        {5u, 1u, BREAK_ASPECT_F32, 4u},
        {6u, 1u, BREAK_ASPECT_U32, 4u},
        {7u, 1u, BREAK_ASPECT_I32, 4u},
        {8u, 1u, BREAK_ASPECT_U32, 4u}
    };
    BreakAspectStoreConfig config = {3u, 16u, REMOTE_ASPECT_PACKET_BYTES,
                                     persistent_identity};
    BreakRuntimeError result;
    u32 i;
    *out = NULL;
    result = break_aspect_store_create(&config, out);
    if (result != BREAK_RUNTIME_OK) return result;
    for (i = 0u; i < sizeof(schemas) / sizeof(schemas[0]); ++i) {
        if (break_aspect_schema_register(*out, &schemas[i]) != BREAK_RUNTIME_OK) {
            break_aspect_store_destroy(*out);
            *out = NULL;
            return BREAK_RUNTIME_FAILED;
        }
    }
    if (break_aspect_object_adopt(*out, source) != BREAK_RUNTIME_OK ||
        break_aspect_object_adopt(*out, target) != BREAK_RUNTIME_OK) {
        break_aspect_store_destroy(*out);
        *out = NULL;
        return BREAK_RUNTIME_FAILED;
    }
    return BREAK_RUNTIME_OK;
}

static void remote_aspect_project(CoreAppRemoteAspectReceiver *receiver, u64 record_epoch,
                                  u64 observed_sequence)
{
    i32 health = 0;
    u32 flags = 0u;
    u64 active;
    receiver->state.record_epoch = record_epoch;
    receiver->state.observed_sequence = observed_sequence;
    receiver->state.health = 0;
    receiver->state.flags = 0u;
    receiver->state.valid = 0u;
    active = break_aspect_active_mask(receiver->store, receiver->target_handle);
    if ((active & REMOTE_ASPECT_COMBAT_MASK) != REMOTE_ASPECT_COMBAT_MASK ||
        break_aspect_get_i32(receiver->store, receiver->target_handle, 7u, &health) !=
            BREAK_RUNTIME_OK ||
        break_aspect_get_u32(receiver->store, receiver->target_handle, 8u, &flags) !=
            BREAK_RUNTIME_OK) {
        return;
    }
    receiver->state.health = health;
    receiver->state.flags = flags;
    receiver->state.valid = 1u;
}

BreakRuntimeError core_app_remote_aspect_open(
    CoreAppRemoteAspectReceiver **out, BreakConnectionKey connection,
    BreakNetEntityId source, BreakNetEntityId target,
    const BreakNetEnvelope *first, bool persistent_identity)
{
    BreakOnlineHandle source_handle = {1u, 1u};
    BreakOnlineHandle target_handle = {2u, 1u};
    CoreAppRemoteAspectReceiver *receiver = NULL;
    BreakAspectStore *store = NULL;
    BreakAspectSessionConfig session_config;
    BreakSessionConfig manager_config;
    BreakReplicationFragment fragment;
    BreakRuntimeError result;
    if (!out) return BREAK_RUNTIME_INVALID;
    *out = NULL;
    if (!first || connection == 0u ||
        source != break_aspect_aoi_id(source_handle) ||
        target != break_aspect_aoi_id(target_handle)) {
        return BREAK_RUNTIME_INVALID;
    }
    result = remote_aspect_store_create(&store, source_handle, target_handle,
                                        persistent_identity);
    if (result != BREAK_RUNTIME_OK) return result;
    if (first->message_id != BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT ||
        first->protocol_version != BREAK_REPLICATION_WIRE_VERSION ||
        break_replication_wire_decode(first->payload, first->payload_size, &fragment) !=
            BREAK_REPLICATION_FRAGMENT_OK ||
        fragment.base_id != break_aspect_schema_hash(store)) {
        break_aspect_store_destroy(store);
        return BREAK_RUNTIME_INVALID;
    }

    receiver = (CoreAppRemoteAspectReceiver *)calloc(1u, sizeof(*receiver));
    if (!receiver) {
        break_aspect_store_destroy(store);
        return BREAK_RUNTIME_OOM;
    }
    receiver->store = store;
    receiver->connection = connection;
    receiver->source_handle = source_handle;
    receiver->target_handle = target_handle;
    receiver->state.target = target;

    memset(&session_config, 0, sizeof(session_config));
    session_config.store = receiver->store;
    session_config.bridge.reactor = NULL;
    session_config.bridge.max_connections = 1u;
    session_config.bridge.stream_capacity = 8u;
    session_config.bridge.max_pending_bytes_per_connection = 8192u;
    session_config.bridge.max_total_pending_bytes = 8192u;
    session_config.bridge.max_metadata_bytes_per_connection = 8192u;
    session_config.bridge.max_total_metadata_bytes = 8192u;
    session_config.bridge.max_fragment_bytes = 1024u;
    session_config.bridge.max_fragment_count = 64u;
    session_config.bridge.completion_capacity = REMOTE_ASPECT_COMPLETION_CAPACITY;
    session_config.bridge.max_completion_packet_bytes = REMOTE_ASPECT_PACKET_BYTES;
    session_config.bridge.max_completion_queue_bytes =
        REMOTE_ASPECT_COMPLETION_CAPACITY * REMOTE_ASPECT_PACKET_BYTES;
    session_config.bridge.clock = remote_aspect_clock;
    receiver->session = break_aspect_session_create(&session_config);
    if (!receiver->session) {
        core_app_remote_aspect_destroy(receiver);
        return BREAK_RUNTIME_OOM;
    }

    memset(&manager_config, 0, sizeof(manager_config));
    manager_config.max_sessions = 1u;
    manager_config.first_session_id = 1u;
    manager_config.registry = break_net_message_registry_default();
    receiver->manager = break_session_manager_create(&manager_config);
    if (!receiver->manager) {
        core_app_remote_aspect_destroy(receiver);
        return BREAK_RUNTIME_OOM;
    }
    if (!break_session_manager_bind(receiver->manager, connection) ||
        !break_session_manager_begin_auth(receiver->manager, connection) ||
        !break_session_manager_auth_succeeded(receiver->manager, connection) ||
        !break_session_manager_set_message_handler(
            receiver->manager, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT,
            break_replication_session_handle_message,
            break_aspect_session_bridge(receiver->session)) ||
        !break_aspect_session_open(receiver->session, connection)) {
        core_app_remote_aspect_destroy(receiver);
        return BREAK_RUNTIME_FAILED;
    }
    result = core_app_remote_aspect_accept(receiver, first);
    if (result != BREAK_RUNTIME_OK) {
        core_app_remote_aspect_destroy(receiver);
        return result == BREAK_RUNTIME_REJECTED ? BREAK_RUNTIME_INVALID : result;
    }
    receiver->initializations = 1u;
    *out = receiver;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_remote_aspect_accept(
    CoreAppRemoteAspectReceiver *receiver, const BreakNetEnvelope *envelope)
{
    BreakNetEvent event;
    BreakAspectSessionStats before;
    BreakAspectSessionStats after;
    bool applied;
    if (!receiver || !envelope) return BREAK_RUNTIME_INVALID;
    memset(&event, 0, sizeof(event));
    event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    event.connection_key = receiver->connection;
    event.message.message_id = envelope->message_id;
    event.message.protocol_version = envelope->protocol_version;
    event.message.sequence = envelope->sequence;
    event.message.data = (void *)envelope->payload;
    event.message.size = envelope->payload_size;
    event.message.correlation_id = envelope->correlation_id;
    break_aspect_session_stats(receiver->session, &before);
    applied = break_session_manager_apply_adapter_event(receiver->manager, &event);
    break_aspect_session_stats(receiver->session, &after);
    if (!applied || after.bridge.rejected_fragments != before.bridge.rejected_fragments) {
        return BREAK_RUNTIME_INVALID;
    }

    for (;;) {
        u64 epoch_before;
        u64 epoch_after;
        size_t drained;
        before = after;
        epoch_before = break_aspect_object_record_epoch(receiver->store,
                                                        receiver->target_handle);
        drained = break_aspect_session_drain(receiver->session, 1u);
        break_aspect_session_stats(receiver->session, &after);
        if (after.rejected_packets != before.rejected_packets) {
            return BREAK_RUNTIME_REJECTED;
        }
        if (drained == 0u) break;
        if (after.applied_packets != before.applied_packets) {
            epoch_after = break_aspect_object_record_epoch(receiver->store,
                                                           receiver->target_handle);
            if (epoch_after > epoch_before) {
                remote_aspect_project(receiver, epoch_after, envelope->sequence);
            }
        }
    }
    return BREAK_RUNTIME_OK;
}

void core_app_remote_aspect_invalidate(CoreAppRemoteAspectReceiver *receiver)
{
    if (!receiver) return;
    receiver->state.health = 0;
    receiver->state.flags = 0u;
    receiver->state.valid = 0u;
}

bool core_app_remote_aspect_receiver_state(const CoreAppRemoteAspectReceiver *receiver,
                                           CoreAppRemoteAspectState *out)
{
    if (out) memset(out, 0, sizeof(*out));
    if (!receiver || !out) return false;
    *out = receiver->state;
    out->source_identity = break_aspect_object_identity(receiver->store,
                                                        receiver->source_handle);
    out->target_identity = break_aspect_object_identity(receiver->store,
                                                        receiver->target_handle);
    return true;
}

void core_app_remote_aspect_write_stats(
    const CoreAppRemoteAspectReceiver *receiver, CoreAppRemoteStats *stats)
{
    BreakAspectSessionStats session_stats;
    if (!stats) return;
    if (!receiver) {
        stats->aspect_initializations = 0u;
        stats->aspect_applied_packets = 0u;
        stats->aspect_rejected_packets = 0u;
        stats->aspect_drained_packets = 0u;
        stats->aspect_duplicate_fragments = 0u;
        stats->aspect_pending_bytes = 0u;
        stats->aspect_pending_completions = 0u;
        stats->aspect_target = 0u;
        stats->aspect_record_epoch = 0u;
        stats->aspect_observed_sequence = 0u;
        stats->aspect_health = 0;
        stats->aspect_flags = 0u;
        stats->aspect_health_valid = 0u;
        stats->aspect_source_identity = 0u;
        stats->aspect_target_identity = 0u;
        return;
    }
    break_aspect_session_stats(receiver->session, &session_stats);
    stats->aspect_initializations = receiver->initializations;
    stats->aspect_applied_packets = (u64)session_stats.applied_packets;
    stats->aspect_rejected_packets = (u64)session_stats.rejected_packets;
    stats->aspect_drained_packets = (u64)session_stats.drained_packets;
    stats->aspect_duplicate_fragments = session_stats.bridge.duplicate_fragments;
    stats->aspect_pending_bytes = (u64)session_stats.bridge.pending_bytes;
    stats->aspect_pending_completions = (u64)session_stats.bridge.completion_count;
    stats->aspect_target = receiver->state.valid ? receiver->state.target : 0u;
    stats->aspect_record_epoch = receiver->state.record_epoch;
    stats->aspect_observed_sequence = receiver->state.observed_sequence;
    stats->aspect_health = receiver->state.valid ? receiver->state.health : 0;
    stats->aspect_flags = receiver->state.valid ? receiver->state.flags : 0u;
    stats->aspect_health_valid = receiver->state.valid;
    stats->aspect_source_identity = break_aspect_object_identity(receiver->store,
                                                                 receiver->source_handle);
    stats->aspect_target_identity = break_aspect_object_identity(receiver->store,
                                                                 receiver->target_handle);
}

void core_app_remote_aspect_destroy(CoreAppRemoteAspectReceiver *receiver)
{
    if (!receiver) return;
    break_session_manager_destroy(receiver->manager);
    break_aspect_session_destroy(receiver->session);
    break_aspect_store_destroy(receiver->store);
    free(receiver);
}
