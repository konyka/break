#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "core_app_network.h"

#include <ecs/world_session.h>
#include <network/break_combat_wire.h>
#include <network/break_net_adapter.h>
#include <network/break_net_envelope.h>
#include <network/break_online_aspect.h>
#include <network/break_online_voice.h>
#include <network/break_projectile_replica.h>
#include <network/break_replication_fragment.h>
#include <network/break_replication_wire.h>
#include <snow/acceptor.h>
#include <snow/common.h>
#include <snow/endpoint.h>
#include <snow/network_buffer.h>
#include <snow/openssl.h>
#include <snow/socket.h>

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef struct RemoteTestPeer {
    SnowSocket *listener;
    SnowSocket *socket;
    SnowSocketAddr *address;
    SnowSslCtx *context;
    SnowSsl *tls;
    SnowNetworkBuffer *plain;
    SnowNetworkBuffer *out;
    BreakNetEnvelopeContext decode;
    u32 next_sequence;
    u8 frame[BREAK_NET_ENVELOPE_MAX_SIZE];
    const char *port_path;
    bool coalesced_flight;
    bool bounded_reads;
} RemoteTestPeer;

static void peer_free(RemoteTestPeer *peer) {
    SnowNetworkBufferDestroy(peer->plain);
    SnowNetworkBufferDestroy(peer->out);
    SnowSslFree(peer->tls);
    SnowSslCtxFree(peer->context);
    SnowSocketFree(peer->socket);
    SnowSocketFree(peer->listener);
    SnowSocketAddrFree(peer->address);
    if (peer->port_path) remove(peer->port_path);
    memset(peer, 0, sizeof(*peer));
}

static bool peer_flush(RemoteTestPeer *peer) {
    usize size = SnowNetworkBufferLength(peer->out);
    usize copied = 0u;
    usize offset = 0u;
    u8 *bytes = NULL;
    if (size == 0u) return true;
    bytes = (u8 *)malloc(size);
    if (!bytes || SnowNetworkBufferCopyTo(peer->out, bytes, size, &copied) != SNOW_OK ||
        copied != size) {
        free(bytes);
        return false;
    }
    while (offset < size) {
        usize sent = 0u;
        SnowStatus status = SnowSocketSend(peer->socket, bytes + offset, size - offset, 0, &sent);
        if (status == SNOW_ERR_AGAIN) continue;
        if (status != SNOW_OK || sent == 0u) {
            free(bytes);
            return false;
        }
        offset += sent;
    }
    free(bytes);
    SnowNetworkBufferClear(peer->out);
    return true;
}

static bool peer_send_wire(RemoteTestPeer *peer, const u8 *wire, usize wire_size) {
    return SnowSslWrite(peer->tls, (const char *)wire, wire_size, peer->out) == 0 &&
           peer_flush(peer);
}

static bool peer_send(RemoteTestPeer *peer, u16 id, u16 version,
                      const void *payload, usize payload_size) {
    BreakNetEnvelope envelope;
    u8 wire[BREAK_NET_ENVELOPE_MAX_SIZE];
    usize wire_size = 0u;
    memset(&envelope, 0, sizeof(envelope));
    envelope.protocol_version = version;
    envelope.message_id = id;
    envelope.sequence = peer->next_sequence++;
    envelope.payload = payload;
    envelope.payload_size = payload_size;
    return break_net_envelope_encode(&envelope, wire, sizeof(wire), &wire_size) ==
               BREAK_NET_ENVELOPE_OK &&
           peer_send_wire(peer, wire, wire_size);
}

static bool peer_read_burst(RemoteTestPeer *peer) {
    u8 bytes[4096];
    usize received = 0u;
    SnowStatus status;
    u64 deadline = peer->bounded_reads ? SnowNowMonotonicMs() + 3000u : 0u;
    do {
        status = SnowSocketRecv(peer->socket, bytes, sizeof(bytes), 0, &received);
        if (status == SNOW_ERR_AGAIN && peer->bounded_reads) {
            if (SnowNowMonotonicMs() >= deadline) return false;
            struct timespec pause = {0, 1000000L};
            (void)nanosleep(&pause, NULL);
        }
    } while (status == SNOW_ERR_AGAIN);
    if (status != SNOW_OK || received == 0u) return false;
    if (SnowSslRead(peer->tls, bytes, received, peer->plain) != 0) return false;
    SnowNetworkBufferClear(SnowSslRecvBuffer(peer->tls));
    return true;
}

static bool peer_next(RemoteTestPeer *peer, BreakNetEnvelope *out) {
    for (;;) {
        usize have = SnowNetworkBufferLength(peer->plain);
        usize copied = 0u;
        if (have >= BREAK_NET_ENVELOPE_HEADER_SIZE) {
            if (SnowNetworkBufferGetHeader(peer->plain, BREAK_NET_ENVELOPE_HEADER_SIZE,
                                           peer->frame, sizeof(peer->frame), &copied) != SNOW_OK ||
                copied != BREAK_NET_ENVELOPE_HEADER_SIZE) {
                return false;
            }
            u32 body = (u32)peer->frame[14] | ((u32)peer->frame[15] << 8u) |
                       ((u32)peer->frame[16] << 16u) | ((u32)peer->frame[17] << 24u);
            if (body > BREAK_NET_ENVELOPE_MAX_BODY_SIZE) return false;
            usize need = BREAK_NET_ENVELOPE_HEADER_SIZE + (usize)body;
            if (have >= need) {
                if (SnowNetworkBufferGetHeader(peer->plain, need, peer->frame,
                                               sizeof(peer->frame), &copied) != SNOW_OK ||
                    copied != need || SnowNetworkBufferMoveHeader(peer->plain, need) != SNOW_OK) {
                    return false;
                }
                return break_net_envelope_decode_with_context(&peer->decode, peer->frame,
                                                              need, out) == BREAK_NET_ENVELOPE_OK;
            }
        }
        if (!peer_read_burst(peer)) return false;
    }
}

static bool peer_accept(RemoteTestPeer *peer, const char *port_path,
                        const char *cert_file, const char *key_file) {
    memset(peer, 0, sizeof(*peer));
    peer->port_path = port_path;
    peer->next_sequence = 1u;
    SnowSslCtxOpts options;
    memset(&options, 0, sizeof(options));
    options.cert_file = cert_file;
    options.key_file = key_file;
    if (SnowSocketAlloc(&peer->listener) != SNOW_OK ||
        SnowSocketAlloc(&peer->socket) != SNOW_OK ||
        SnowSocketAddrAlloc(&peer->address) != SNOW_OK ||
        SnowSocketCreate(peer->listener, kSnowSocketTypeStream, kSnowSocketDomainInet) != SNOW_OK ||
        SnowSocketAddrFromInet(peer->address, "127.0.0.1", 0u) != SNOW_OK ||
        SnowSocketBind(peer->listener, peer->address) != SNOW_OK ||
        SnowSocketListen(peer->listener, 1) != SNOW_OK ||
        SnowSocketGetsockname(peer->listener, peer->address) != SNOW_OK) {
        return false;
    }
    FILE *port = fopen(port_path, "wb");
    if (!port) return false;
    bool wrote = fprintf(port, "%u\n", (unsigned)SnowSocketAddrPort(peer->address)) > 0;
    if (fclose(port) != 0) wrote = false;
    if (!wrote || SnowSocketAccept(peer->listener, peer->socket, NULL) != SNOW_OK ||
        SnowSocketSetBlocking(peer->socket, true) != SNOW_OK) {
        return false;
    }
    peer->context = SnowSslCtxNew(&options, NULL);
    peer->tls = peer->context ? SnowSslNew(peer->context) : NULL;
    return peer->tls && SnowSslInit(peer->tls, true) == SNOW_OK &&
           SnowNetworkBufferCreate(&peer->plain) == SNOW_OK &&
           SnowNetworkBufferCreate(&peer->out) == SNOW_OK;
}

static bool peer_handshake_and_auth(RemoteTestPeer *peer, bool coalesce, u32 welcome_mode) {
    if (SnowSslDoHandshake(peer->tls, peer->out, NULL, 0u) != 0) return false;
    for (u32 round = 0u; !SnowSslIsHandshaked(peer->tls) && round < 100u; ++round) {
        if (!SnowSslIsHandshaked(peer->tls) && !peer_flush(peer)) return false;
        u8 bytes[4096];
        usize received = 0u;
        SnowStatus status;
        do {
            status = SnowSocketRecv(peer->socket, bytes, sizeof(bytes), 0, &received);
        } while (status == SNOW_ERR_AGAIN);
        if (status != SNOW_OK || received == 0u ||
            SnowSslDoHandshake(peer->tls, peer->out, bytes, received) != 0) {
            return false;
        }
    }
    if (!SnowSslIsHandshaked(peer->tls)) return false;
    peer->coalesced_flight = coalesce && SnowNetworkBufferLength(peer->out) != 0u;
    u8 challenge[16];
    for (u32 i = 0u; i < sizeof(challenge); ++i) challenge[i] = (u8)(0x40u + i);
    if (!peer_send(peer, BREAK_NET_MESSAGE_ID_CHALLENGE, 1u,
                   challenge, sizeof(challenge))) {
        return false;
    }
    BreakNetEnvelope auth;
    if (!peer_next(peer, &auth) || auth.message_id != BREAK_NET_MESSAGE_ID_AUTH ||
        auth.protocol_version != 2u || auth.payload_size != 56u) {
        return false;
    }
    if (welcome_mode == 1u) {
        return peer_send(peer, CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u, NULL, 0u);
    }
    if (welcome_mode == 2u) {
        u8 invalid = 0u;
        return peer_send(peer, CORE_APP_SESSION_WELCOME_MESSAGE_ID, 1u, &invalid, 1u);
    }
    u8 welcome[16];
    usize welcome_size = 0u;
    return core_app_session_welcome_encode(1u, welcome, sizeof(welcome), &welcome_size) ==
               CORE_APP_SNAPSHOT_OK &&
           peer_send(peer, CORE_APP_SESSION_WELCOME_MESSAGE_ID, 1u,
                     welcome, welcome_size);
}

static u64 peer_clock(void *user) {
    (void)user;
    return SnowNowMonotonicMs();
}

static bool peer_send_full(RemoteTestPeer *peer, u64 level, u64 frame) {
    bool ok = false;
    bool reactor_started = false;
    BreakNetReactor *reactor = NULL;
    BreakWorldSession *session = NULL;
    BreakComponentSchemaRegistry *schemas = NULL;
    World *world = NULL;
    SnowAcceptor *acceptor = NULL;
    SnowEndpoint *endpoint = NULL;
    BreakNetReactorConfig reactor_config;
    BreakWorldSessionConfig session_config;
    memset(&reactor_config, 0, sizeof(reactor_config));
    reactor_config.drive_mode = BREAK_NET_DRIVE_STEP;
    reactor_config.max_connections = 1u;
    reactor = break_net_reactor_create(&reactor_config);
    schemas = break_schema_registry_create();
    world = world_create();
    if (!reactor || !schemas || !world ||
        SnowEndpointCreate(&endpoint) != SNOW_OK ||
        SnowEndpointSetHost(endpoint, "127.0.0.1") != SNOW_OK ||
        SnowEndpointSetPort(endpoint, 0u) != SNOW_OK ||
        SnowAcceptorCreate(endpoint, &acceptor) != SNOW_OK ||
        SnowAcceptorBind(acceptor, 1u) != SNOW_OK ||
        !break_net_reactor_set_acceptor(reactor, acceptor) ||
        !break_net_reactor_start(reactor)) {
        goto done;
    }
    reactor_started = true;
    if (!break_net_reactor_add_identity_for_test(reactor, 1u, NULL)) goto done;
    static const u32 sizes[] = {
        (u32)sizeof(u32), (u32)sizeof(u32), (u32)sizeof(f32),
        (u32)sizeof(f32), (u32)sizeof(f32), (u32)sizeof(u32),
    };
    for (u32 i = 0u; i < 6u; ++i) {
        BreakComponentSchema schema;
        memset(&schema, 0, sizeof(schema));
        schema.component_id = i + 1u;
        schema.version = 1u;
        schema.size = sizes[i];
        schema.alignment = i == 2u || i == 3u || i == 4u ? _Alignof(f32) : _Alignof(u32);
        schema.flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES;
        if (break_schema_register(schemas, &schema) != BREAK_SCHEMA_OK) goto done;
        world_register_component(world, i + 1u, sizes[i]);
    }
    Entity entity = world_create_entity(world);
    u32 *value = (u32 *)world_add_component(world, entity, 1u);
    if (!value) goto done;
    *value = 42u;
    memset(&session_config, 0, sizeof(session_config));
    session_config.schemas = schemas;
    session_config.protocol_version = 1u;
    session_config.level_generation = level;
    session_config.bridge.reactor = reactor;
    session_config.bridge.max_connections = 1u;
    session_config.bridge.stream_capacity = 16u;
    session_config.bridge.max_pending_bytes_per_connection = 16384u;
    session_config.bridge.max_total_pending_bytes = 16384u;
    session_config.bridge.max_metadata_bytes_per_connection = 16384u;
    session_config.bridge.max_total_metadata_bytes = 16384u;
    session_config.bridge.max_fragment_bytes = 64u;
    session_config.bridge.max_fragment_count = 64u;
    session_config.bridge.completion_capacity = 64u;
    session_config.bridge.max_completion_packet_bytes = 16384u;
    session_config.bridge.max_completion_queue_bytes = 64u * 16384u;
    session_config.bridge.clock = peer_clock;
    session_config.packet_byte_limit = 16384u;
    session_config.need_full_tick_interval = 1u;
    session = break_world_session_create(&session_config);
    if (!session || !break_world_session_open(session, 1u) ||
        break_world_session_publish(session, 1u, world, frame) != BREAK_NET_SEND_OK) {
        goto done;
    }
    ok = true;
    for (;;) {
        BreakConnectionKey key = 0u;
        BreakNetOwnedMessage message;
        memset(&message, 0, sizeof(message));
        if (break_net_reactor_poll_outbound_for_test(reactor, &key, &message) !=
            BREAK_NET_EVENT_OK) {
            break;
        }
        if (key != 1u || message.message_id != BREAK_NET_MESSAGE_ID_WORLD_DELTA ||
            !peer_send(peer, message.message_id, message.protocol_version,
                       message.data, message.size)) {
            ok = false;
        }
        break_net_message_release(&message);
        if (!ok) break;
    }

done:
    break_world_session_destroy(session);
    world_destroy(world);
    break_schema_registry_destroy(schemas);
    if (reactor_started && !break_net_reactor_stop(reactor, 1000u)) ok = false;
    break_net_reactor_destroy(reactor);
    SnowAcceptorDestroy(acceptor);
    SnowEndpointDestroy(endpoint);
    return ok;
}

static bool peer_send_snapshot(RemoteTestPeer *peer, u64 level, u64 frame) {
    CoreAppSnapshot snapshot;
    u8 payload[CORE_APP_SNAPSHOT_HEADER_BYTES];
    usize payload_size = 0u;
    memset(&snapshot, 0, sizeof(snapshot));
    snapshot.schema_hash = core_app_snapshot_schema_hash();
    snapshot.level_generation = level;
    snapshot.frame_id = frame;
    return core_app_snapshot_encode(&snapshot, payload, sizeof(payload), &payload_size) ==
               CORE_APP_SNAPSHOT_OK &&
           peer_send(peer, CORE_APP_SNAPSHOT_MESSAGE_ID,
                     CORE_APP_SNAPSHOT_PROTOCOL_VERSION, payload, payload_size);
}

static bool peer_send_fire_snapshot(RemoteTestPeer *peer, u64 level, u64 frame) {
    CoreAppSnapshot snapshot;
    u8 payload[CORE_APP_SNAPSHOT_HEADER_BYTES + 2u * CORE_APP_SNAPSHOT_ENTITY_BYTES];
    usize payload_size = 0u;
    memset(&snapshot, 0, sizeof(snapshot));
    snapshot.schema_hash = core_app_snapshot_schema_hash();
    snapshot.level_generation = level;
    snapshot.frame_id = frame;
    snapshot.entity_count = 2u;
    snapshot.entities[0] = (CoreAppSnapshotEntity){2u, 1u, 0.0f, 1.0f, 0.0f, 1u};
    snapshot.entities[1] = (CoreAppSnapshotEntity){3u, 1u, 0.0f, 1.0f, 4.0f, 2u};
    if (core_app_snapshot_encode(&snapshot, payload, sizeof(payload), &payload_size) !=
            CORE_APP_SNAPSHOT_OK ||
        !peer_send(peer, CORE_APP_SNAPSHOT_MESSAGE_ID,
                   CORE_APP_SNAPSHOT_PROTOCOL_VERSION, payload, payload_size) ||
        !peer_send_full(peer, level, frame)) {
        return false;
    }
    BreakNetEnvelope ack;
    return peer_next(peer, &ack) &&
           ack.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
}

static bool peer_expect_fire(RemoteTestPeer *peer, u64 sequence, u64 level, u64 view_tick) {
    BreakNetEnvelope envelope;
    BreakCombatFireRequest request;
    return peer_next(peer, &envelope) &&
           envelope.message_id == BREAK_NET_MESSAGE_ID_COMBAT_FIRE &&
           envelope.protocol_version == BREAK_COMBAT_WIRE_VERSION &&
           envelope.payload_size == BREAK_COMBAT_FIRE_BYTES &&
           break_combat_fire_decode((const u8 *)envelope.payload,
                                    envelope.payload_size, &request) == BREAK_COMBAT_WIRE_OK &&
           request.sequence == sequence && request.level_generation == level &&
           request.view_tick == view_tick &&
           request.origin.e[0] == 0.0f && request.origin.e[1] == 1.25f &&
           request.origin.e[2] == 0.0f && request.direction.e[0] == 0.0f &&
           request.direction.e[1] == 0.0f && request.direction.e[2] == 1.0f &&
           request.max_distance == 2000.0f && request.prediction_handle == 0u;
}

static bool peer_wait_close(RemoteTestPeer *peer, u64 timeout_ms) {
    u64 deadline = SnowNowMonotonicMs() + timeout_ms;
    for (;;) {
        u8 bytes[4096];
        usize received = 0u;
        SnowStatus status = SnowSocketRecv(peer->socket, bytes, sizeof(bytes), 0, &received);
        if (status == SNOW_OK && received == 0u) return true;
        if (status != SNOW_OK && status != SNOW_ERR_AGAIN) return true;
        if (SnowNowMonotonicMs() >= deadline) return false;
        if (status == SNOW_ERR_AGAIN) {
            struct timespec pause = {0, 1000000L};
            (void)nanosleep(&pause, NULL);
        }
    }
}

static BreakNetEntityId peer_actor_id(u32 index) {
    BreakOnlineHandle handle = {index, 1u};
    return break_aspect_aoi_id(handle);
}

#define PEER_SOURCE_IDENTITY UINT64_C(0x1122334455667788)
#define PEER_TARGET_IDENTITY UINT64_C(0x2233445566778899)

static bool peer_encode_combat(BreakCombatEventKind kind, u64 id, u64 level,
                               u64 transaction, i32 health, u8 *payload, usize capacity) {
    BreakCombatEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = kind;
    event.flags = kind == BREAK_COMBAT_EVENT_SHOT ? 0u : BREAK_COMBAT_EVENT_FLAG_HIT;
    event.level_generation = level;
    event.event_id = id;
    event.transaction = transaction;
    event.source = peer_actor_id(1u);
    event.target = kind == BREAK_COMBAT_EVENT_SHOT ? 0u : peer_actor_id(2u);
    event.weapon_id = kind == BREAK_COMBAT_EVENT_REVIVE ? 0u : 1u;
    event.health = health;
    event.hit_distance = 1.0f;
    return break_combat_event_encode(&event, payload, capacity) == BREAK_COMBAT_WIRE_OK;
}

static bool peer_send_combat(RemoteTestPeer *peer, BreakCombatEventKind kind,
                             u64 id, u64 level, u64 transaction, i32 health) {
    u8 payload[BREAK_COMBAT_EVENT_BYTES];
    return peer_encode_combat(kind, id, level, transaction, health, payload, sizeof(payload)) &&
           peer_send(peer, BREAK_NET_MESSAGE_ID_COMBAT_EVENT,
                     BREAK_COMBAT_WIRE_VERSION, payload, sizeof(payload));
}

typedef struct RemoteAspectSource {
    BreakAspectStore *store;
    BreakOnlineHandle user;
    BreakOnlineHandle chaser;
} RemoteAspectSource;

static void peer_aspect_source_destroy(RemoteAspectSource *source) {
    break_aspect_store_destroy(source->store);
    memset(source, 0, sizeof(*source));
}

static bool peer_aspect_source_init(RemoteAspectSource *source, bool persistent_identity) {
    static const BreakAspectSchema schemas[] = {
        {1u, 1u, BREAK_ASPECT_U32, 4u},
        {2u, 1u, BREAK_ASPECT_U32, 4u},
        {3u, 1u, BREAK_ASPECT_F32, 4u},
        {4u, 1u, BREAK_ASPECT_F32, 4u},
        {5u, 1u, BREAK_ASPECT_F32, 4u},
        {6u, 1u, BREAK_ASPECT_U32, 4u},
        {7u, 1u, BREAK_ASPECT_I32, 4u},
        {8u, 1u, BREAK_ASPECT_U32, 4u},
    };
    BreakAspectStoreConfig config = {3u, 16u, 2048u, persistent_identity};
    memset(source, 0, sizeof(*source));
    source->user = (BreakOnlineHandle){1u, 1u};
    source->chaser = (BreakOnlineHandle){2u, 1u};
    if (break_aspect_store_create(&config, &source->store) != BREAK_RUNTIME_OK) return false;
    for (usize i = 0u; i < sizeof(schemas) / sizeof(schemas[0]); ++i) {
        if (break_aspect_schema_register(source->store, &schemas[i]) != BREAK_RUNTIME_OK) {
            peer_aspect_source_destroy(source);
            return false;
        }
    }
    if (break_aspect_object_adopt(source->store, source->user) != BREAK_RUNTIME_OK ||
        break_aspect_object_adopt(source->store, source->chaser) != BREAK_RUNTIME_OK) {
        peer_aspect_source_destroy(source);
        return false;
    }
    if (persistent_identity &&
        (break_aspect_object_bind_identity(source->store, source->user,
                                           PEER_SOURCE_IDENTITY) != BREAK_RUNTIME_OK ||
         break_aspect_object_bind_identity(source->store, source->chaser,
                                           PEER_TARGET_IDENTITY) != BREAK_RUNTIME_OK)) {
        peer_aspect_source_destroy(source);
        return false;
    }
    return true;
}

static bool peer_send_aspect_fragment(RemoteTestPeer *peer,
                                      const BreakReplicationFragment *fragment,
                                      bool wrong_base) {
    BreakReplicationFragment encoded = *fragment;
    u8 wire[BREAK_REPLICATION_WIRE_HEADER_SIZE + 17u];
    usize wire_size = 0u;
    if (wrong_base) encoded.base_id ^= 1u;
    return break_replication_wire_encode(&encoded, wire, sizeof(wire), &wire_size) ==
               BREAK_REPLICATION_FRAGMENT_OK &&
           peer_send(peer, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT,
                     BREAK_REPLICATION_WIRE_VERSION, wire, wire_size);
}

static bool peer_send_aspect_object_record(RemoteTestPeer *peer,
    RemoteAspectSource *source, BreakOnlineHandle object, u8 kind,
    u64 record_epoch, u64 delta_id, i32 health, u32 flags,
    bool duplicate_first, bool wrong_base, bool first_only) {
    u8 packet[2048];
    usize packet_size = 0u;
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    bool ok = break_aspect_set_i32(source->store, object, 7u, health) ==
                  BREAK_RUNTIME_OK &&
              break_aspect_set_u32(source->store, object, 8u, flags) ==
                  BREAK_RUNTIME_OK;
    ok = ok && break_aspect_encode_with_epoch(
                   source->store, object,
                   break_aspect_active_mask(source->store, object), kind, record_epoch,
                   packet, sizeof(packet), &packet_size) == BREAK_RUNTIME_OK;
    ok = ok && break_replication_fragment_payload(
                   delta_id, break_aspect_schema_hash(source->store), packet, packet_size, 17u,
                   &fragments, &fragment_count) == BREAK_REPLICATION_FRAGMENT_OK;
    if (ok && (wrong_base || first_only)) {
        ok = fragment_count != 0u &&
             peer_send_aspect_fragment(peer, &fragments[0], wrong_base);
    } else if (ok && fragment_count >= 3u) {
        ok = peer_send_aspect_fragment(peer, &fragments[fragment_count - 1u], false);
        ok = ok && peer_send_aspect_fragment(peer, &fragments[0], false);
        if (duplicate_first) {
            ok = ok && peer_send_aspect_fragment(peer, &fragments[0], false);
        }
        for (usize i = 1u; i + 1u < fragment_count; ++i) {
            ok = ok && peer_send_aspect_fragment(peer, &fragments[i], false);
        }
    } else if (ok && fragment_count == 2u) {
        ok = peer_send_aspect_fragment(peer, &fragments[1], false);
        if (duplicate_first) {
            ok = ok && peer_send_aspect_fragment(peer, &fragments[1], false);
        }
        ok = ok && peer_send_aspect_fragment(peer, &fragments[0], false);
    } else if (ok && fragment_count == 1u) {
        ok = peer_send_aspect_fragment(peer, &fragments[0], false);
    } else if (ok) {
        ok = false;
    }
    break_replication_fragments_free(fragments, fragment_count);
    return ok;
}

static bool peer_send_aspect_record(RemoteTestPeer *peer, RemoteAspectSource *source,
                                    u8 kind, u64 record_epoch, u64 delta_id,
                                    i32 health, u32 flags, bool duplicate_first,
                                    bool wrong_base, bool first_only) {
    return peer_send_aspect_object_record(peer, source, source->chaser, kind, record_epoch,
                                          delta_id, health, flags, duplicate_first, wrong_base,
                                          first_only);
}

static bool peer_aspect_clock_barrier(RemoteTestPeer *peer) {
    CoreAppClockProbe request;
    CoreAppClockProbe reply;
    BreakNetEnvelope envelope;
    u8 payload[CORE_APP_CLOCK_PROBE_BYTES];
    usize payload_size = 0u;
    bool ok;
    memset(&request, 0, sizeof(request));
    request.kind = CORE_APP_CLOCK_PROBE_REQUEST;
    request.t0 = SnowNowMonotonicUs();
    ok = core_app_clock_probe_encode(&request, payload, sizeof(payload), &payload_size) ==
             CORE_APP_SNAPSHOT_OK;
    ok = ok && peer_send(peer, CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u, payload, payload_size);
    ok = ok && peer_next(peer, &envelope) &&
         envelope.message_id == CORE_APP_CLOCK_PROBE_MESSAGE_ID &&
         envelope.protocol_version == 1u;
    ok = ok && core_app_clock_probe_decode((const u8 *)envelope.payload,
                                           envelope.payload_size,
                                           &reply) == CORE_APP_SNAPSHOT_OK &&
         reply.kind == CORE_APP_CLOCK_PROBE_REPLY && reply.t0 == request.t0;
    return ok;
}

static bool peer_send_combat_invalid(RemoteTestPeer *peer, const char *mode) {
    bool wrong_version = strcmp(mode, "combat_wrong_outer_version") == 0;
    bool truncated = strcmp(mode, "combat_truncated") == 0;
    bool trailing_zero = strcmp(mode, "combat_trailing_zero") == 0;
    bool illegal_field = strcmp(mode, "combat_illegal_field") == 0;
    BreakNetEnvelope envelope;
    u8 payload[BREAK_COMBAT_EVENT_BYTES];
    u8 wire[BREAK_NET_ENVELOPE_MAX_SIZE];
    usize wire_size = 0u;
    if (!wrong_version && !truncated && !trailing_zero && !illegal_field) return false;
    if (!peer_encode_combat(BREAK_COMBAT_EVENT_DAMAGE, 1u, 1u, 1u, 93,
                            payload, sizeof(payload))) {
        return false;
    }
    if (truncated) {
        return peer_send(peer, BREAK_NET_MESSAGE_ID_COMBAT_EVENT,
                         BREAK_COMBAT_WIRE_VERSION, payload, sizeof(payload) - 1u);
    }
    if (illegal_field) {
        payload[76] = 1u;
        return peer_send(peer, BREAK_NET_MESSAGE_ID_COMBAT_EVENT,
                         BREAK_COMBAT_WIRE_VERSION, payload, sizeof(payload));
    }
    memset(&envelope, 0, sizeof(envelope));
    envelope.protocol_version = BREAK_COMBAT_WIRE_VERSION;
    envelope.message_id = BREAK_NET_MESSAGE_ID_COMBAT_EVENT;
    envelope.sequence = peer->next_sequence++;
    envelope.payload = payload;
    envelope.payload_size = sizeof(payload);
    if (break_net_envelope_encode(&envelope, wire, sizeof(wire), &wire_size) !=
        BREAK_NET_ENVELOPE_OK) {
        return false;
    }
    if (wrong_version) {
        wire[4] = (u8)(BREAK_COMBAT_WIRE_VERSION + 1u);
    } else {
        wire[wire_size++] = 0u;
        wire[14] = (u8)(BREAK_COMBAT_EVENT_BYTES + 1u);
    }
    return peer_send_wire(peer, wire, wire_size);
}

static bool peer_send_projectile(RemoteTestPeer *peer, u8 kind, u64 event_id,
                                 u64 projectile_id, u64 level) {
    BreakProjectileReplicaEvent event;
    u8 payload[BREAK_PROJECTILE_WIRE_BYTES];
    memset(&event, 0, sizeof(event));
    event.kind = kind;
    event.event_id = event_id;
    event.projectile_id = projectile_id;
    event.level_generation = level;
    if (kind == BREAK_PROJECTILE_REPLICA_SPAWN) {
        event.owner_id = 1u;
        event.weapon_id = 1u;
        event.initial_position.e[0] = 1.0f;
        event.initial_position.e[1] = 2.0f;
        event.initial_position.e[2] = 3.0f;
        event.initial_direction.e[0] = 1.0f;
    } else {
        event.retirement = BREAK_PROJECTILE_RETIRE_IMPACT;
    }
    return break_projectile_replica_encode(&event, payload, sizeof(payload)) ==
               BREAK_PROJECTILE_WIRE_OK &&
           peer_send(peer, BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA,
                     BREAK_PROJECTILE_WIRE_VERSION, payload, sizeof(payload));
}

static bool peer_reset_after_ready(RemoteTestPeer *peer, const char *port_path) {
    usize path_size = strlen(port_path) + sizeof(".ready");
    char *path = (char *)malloc(path_size);
    if (!path) return false;
    snprintf(path, path_size, "%s.ready", port_path);
    u64 deadline = SnowNowMonotonicMs() + 3000u;
    bool ready = false;
    while (SnowNowMonotonicMs() < deadline) {
        FILE *file = fopen(path, "rb");
        if (file) {
            fclose(file);
            ready = true;
            break;
        }
        struct timespec pause = {0, 1000000L};
        (void)nanosleep(&pause, NULL);
    }
    free(path);
    return ready && SnowSocketSetLingerNone(peer->socket) == SNOW_OK &&
           SnowSocketClose(peer->socket) == SNOW_OK;
}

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
    if (break_voice_encode_adpcm(&frame, voice, sizeof(voice), &size) != BREAK_RUNTIME_OK) {
        return false;
    }
    if (bad_frame) voice[0] ^= 0xffu;
    return peer_send(peer, BREAK_NET_MESSAGE_ID_CORE_VOICE, 1u, voice, size);
}

/* One relayed 1 kHz tone frame of amplitude 3000. Every frame carries the
 * same samples, so two sources mixed in the same pop add in phase. */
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

static bool peer_receive_voice_upload(RemoteTestPeer *peer, u32 expected) {
    const BreakVoiceStreamConfig config = {
        .sample_rate = 48000u,
        .channels = 1u,
        .sample_count = BREAK_VOICE_MAX_SAMPLES,
        .jitter_delay_ms = 40u,
        .jitter_capacity = 64u,
        .queue_capacity = 4u,
    };
    BreakVoiceReceiver *receiver = NULL;
    bool ok = break_voice_receiver_create(NULL, &config, &receiver) == BREAK_RUNTIME_OK;
    u32 received = 0u;
    while (ok && received < expected) {
        BreakNetEnvelope envelope;
        ok = peer_next(peer, &envelope);
        if (!ok) break;
        if (envelope.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL) continue;
        if (envelope.message_id != BREAK_NET_MESSAGE_ID_CORE_VOICE ||
            envelope.protocol_version != 1u) {
            ok = false;
            break;
        }
        const BreakRuntimeError pushed = break_voice_receiver_push(
            receiver, envelope.payload, (u32)envelope.payload_size);
        const BreakRuntimeError pumped = break_voice_receiver_pump(
            receiver, 64u, SnowNowMonotonicMs());
        if (pushed != BREAK_RUNTIME_OK || pumped != BREAK_RUNTIME_OK) {
            ok = false;
            break;
        }
        received++;
    }
    u64 peak = 0u;
    for (u32 i = 0u; ok && i < 64u; ++i) {
        BreakVoicePlayback playback;
        bool ready = false;
        ok = break_voice_receiver_pop(receiver, UINT64_MAX, &playback, &ready) == BREAK_RUNTIME_OK;
        if (!ok || !ready) break;
        for (u32 sample = 0u; sample < playback.sample_count; ++sample) {
            const i32 value = playback.samples[sample];
            const u64 magnitude = (u64)(value < 0 ? -value : value);
            if (magnitude > peak) peak = magnitude;
        }
    }
    BreakVoiceReceiverStats stats;
    memset(&stats, 0, sizeof(stats));
    ok = ok && break_voice_receiver_stats(receiver, &stats) == BREAK_RUNTIME_OK &&
         stats.accepted == expected && stats.invalid == 0u && peak > 1000u;
    break_voice_receiver_destroy(receiver);
    return ok;
}

/* The client answers a clock probe only after it has handled every message
 * sent before it on the ordered stream. */
static bool peer_clock_barrier(RemoteTestPeer *peer) {
    CoreAppClockProbe request;
    CoreAppClockProbe reply;
    BreakNetEnvelope envelope;
    u8 payload[CORE_APP_CLOCK_PROBE_BYTES];
    usize payload_size = 0u;
    memset(&request, 0, sizeof(request));
    request.kind = CORE_APP_CLOCK_PROBE_REQUEST;
    request.t0 = SnowNowMonotonicUs();
    return core_app_clock_probe_encode(&request, payload, sizeof(payload), &payload_size) ==
               CORE_APP_SNAPSHOT_OK &&
           peer_send(peer, CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u, payload, payload_size) &&
           peer_next(peer, &envelope) &&
           envelope.message_id == CORE_APP_CLOCK_PROBE_MESSAGE_ID &&
           envelope.protocol_version == 1u &&
           core_app_clock_probe_decode((const u8 *)envelope.payload, envelope.payload_size,
                                       &reply) == CORE_APP_SNAPSHOT_OK &&
           reply.kind == CORE_APP_CLOCK_PROBE_REPLY && reply.t0 == request.t0;
}

static int peer_run(const char *port_path, const char *cert_file,
                    const char *key_file, const char *mode) {
    RemoteTestPeer peer;
    bool coalesce = strcmp(mode, "coalesce") == 0;
    bool partial = strcmp(mode, "partial") == 0;
    bool welcome_rejected = strcmp(mode, "welcome_rejected") == 0;
    bool welcome_invalid = strcmp(mode, "welcome_invalid") == 0;
    bool trace_failure = strcmp(mode, "trace_failure") == 0;
    bool send_reset = strcmp(mode, "send_reset") == 0;
    bool poller_mod = strcmp(mode, "poller_mod") == 0;
    bool stats_failure = strcmp(mode, "stats_failure") == 0;
    bool fire = strcmp(mode, "fire") == 0;
    bool fire_reload = strcmp(mode, "fire_reload") == 0;
    bool fire_timeout = strcmp(mode, "fire_timeout") == 0;
    bool fire_eof = strcmp(mode, "fire_eof") == 0;
    bool fire_trace_sent = strcmp(mode, "fire_trace_sent") == 0;
    bool fire_stale = strcmp(mode, "fire_stale") == 0;
    bool fire_zero_frame = strcmp(mode, "fire_zero_frame") == 0;
    bool fire_rejected = fire_trace_sent || fire_stale || fire_zero_frame;
    bool projectile = strcmp(mode, "projectile") == 0;
    bool projectile_before_snapshot = strcmp(mode, "projectile_before_snapshot") == 0;
    bool combat = strcmp(mode, "combat") == 0;
    bool combat_before_snapshot = strcmp(mode, "combat_before_snapshot") == 0;
    bool combat_conflicting_replay = strcmp(mode, "combat_conflicting_replay") == 0;
    bool combat_trace_failure = strcmp(mode, "combat_trace_failure") == 0;
    bool combat_aspect = strcmp(mode, "combat_aspect") == 0;
    bool combat_aspect_before_snapshot = strcmp(mode, "combat_aspect_before_snapshot") == 0;
    bool combat_aspect_schema_mismatch = strcmp(mode, "combat_aspect_schema_mismatch") == 0;
    bool combat_aspect_trace_failure = strcmp(mode, "combat_aspect_trace_failure") == 0;
    bool combat_aspect_identity = strcmp(mode, "combat_aspect_identity") == 0;
    bool combat_aspect_identity_ready = strcmp(mode, "combat_aspect_identity_ready") == 0;
    bool aspect_identity_mode = combat_aspect_identity || combat_aspect_identity_ready;
    bool aspect_mode = combat_aspect || combat_aspect_before_snapshot ||
                       combat_aspect_schema_mismatch || combat_aspect_trace_failure ||
                       aspect_identity_mode;
    bool combat_wrong_outer_version = strcmp(mode, "combat_wrong_outer_version") == 0;
    bool combat_truncated = strcmp(mode, "combat_truncated") == 0;
    bool combat_trailing_zero = strcmp(mode, "combat_trailing_zero") == 0;
    bool combat_illegal_field = strcmp(mode, "combat_illegal_field") == 0;
    bool voice_server_mix = strcmp(mode, "voice_server_mix") == 0;
    bool voice_mix = strcmp(mode, "voice_mix") == 0 || voice_server_mix;
    bool voice_upload = strcmp(mode, "voice_upload") == 0;
    bool voice_drain = strcmp(mode, "voice_drain") == 0;
    bool combat_invalid = combat_wrong_outer_version || combat_truncated ||
                          combat_trailing_zero || combat_illegal_field;
    if (!coalesce && !partial && !welcome_rejected && !welcome_invalid && !trace_failure &&
        !send_reset && !poller_mod && !stats_failure && !fire && !fire_reload &&
        !fire_timeout && !fire_eof && !fire_rejected && !projectile &&
        !projectile_before_snapshot && !combat && !combat_before_snapshot &&
        !combat_conflicting_replay && !combat_trace_failure && !aspect_mode &&
        !combat_invalid && !voice_mix && !voice_upload && !voice_drain) return 2;
    if (!peer_accept(&peer, port_path, cert_file, key_file)) {
        peer_free(&peer);
        return 1;
    }
    if (poller_mod) {
        u8 byte = 0u;
        usize received = 0u;
        SnowStatus status = SnowSocketRecv(peer.socket, &byte, 1u, 0, &received);
        bool ok = status == SNOW_OK && received == 0u;
        peer_free(&peer);
        return ok ? 0 : 1;
    }
    if (!peer_handshake_and_auth(&peer, coalesce,
                                 welcome_rejected ? 1u : (welcome_invalid ? 2u : 0u))) {
        peer_free(&peer);
        return 1;
    }
    peer.bounded_reads = fire || fire_reload || fire_timeout || fire_eof || fire_rejected ||
                         voice_upload || voice_drain;
    if (peer.bounded_reads && SnowSocketSetBlocking(peer.socket, false) != SNOW_OK) {
        peer_free(&peer);
        return 1;
    }
    bool ok = true;
    RemoteAspectSource aspect_source;
    memset(&aspect_source, 0, sizeof(aspect_source));
    if (aspect_mode) ok = peer_aspect_source_init(&aspect_source, aspect_identity_mode);
    if (fire_rejected) {
        ok = peer_send_fire_snapshot(&peer, 1u, 1u) &&
             peer_expect_fire(&peer, 1u, 1u, 1u);
        if (!fire_trace_sent) ok = ok && peer_send_snapshot(&peer, 1u, fire_stale ? 1u : 0u);
        ok = ok && peer_wait_close(&peer, 5000u);
    } else if (fire_timeout || fire_eof) {
        ok = peer_send_fire_snapshot(&peer, 1u, 1u) &&
             peer_expect_fire(&peer, 1u, 1u, 1u) &&
             peer_send_snapshot(&peer, 1u, 2u);
        if (fire_timeout) ok = ok && peer_wait_close(&peer, 5000u);
    } else if (fire || fire_reload) {
        ok = peer_send_fire_snapshot(&peer, 1u, 1u) &&
             peer_expect_fire(&peer, 1u, 1u, 1u);
        if (fire) {
            ok = ok && peer_send_snapshot(&peer, 1u, 2u);
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_SHOT,
                                        1u, 1u, 2u, 0);
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_SHOT,
                                        1u, 1u, 2u, 0);
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_SHOT,
                                        2u, 1u, 1u, 0);
        } else {
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_SHOT,
                                        1u, 1u, 1u, 0);
            ok = ok && peer_send_fire_snapshot(&peer, 2u, 2u);
            ok = ok && peer_expect_fire(&peer, 2u, 2u, 2u);
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_SHOT,
                                        2u, 2u, 2u, 0);
            ok = ok && peer_send_snapshot(&peer, 2u, 4u);
        }
    } else if (combat_aspect_identity_ready) {
        ok = ok && peer_send_snapshot(&peer, 1u, 1u) && peer_send_full(&peer, 1u, 1u);
        BreakNetEnvelope ack;
        if (ok) {
            ok = peer_next(&peer, &ack) &&
                 ack.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
        }
        ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_SHOT, 1u, 1u, 1u, 0);
        ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 2u, 1u, 1u, 93);
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_BASELINE,
                                           1u, 1u, 93, 0u, true, false, false);
    } else if (combat_aspect_before_snapshot) {
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_BASELINE,
                                           1u, 1u, 93, 0u, false, false, true);
    } else if (combat_aspect_schema_mismatch) {
        ok = ok && peer_send_snapshot(&peer, 1u, 1u);
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_BASELINE,
                                           1u, 1u, 93, 0u, false, true, true);
    } else if (combat_aspect_trace_failure) {
        ok = ok && peer_send_snapshot(&peer, 1u, 1u);
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_BASELINE,
                                           1u, 1u, 93, 0u, false, false, false);
    } else if (combat_aspect_identity) {
        ok = ok && peer_send_snapshot(&peer, 1u, 1u) && peer_send_full(&peer, 1u, 1u);
        BreakNetEnvelope ack;
        if (ok) {
            ok = peer_next(&peer, &ack) &&
                 ack.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
        }
        ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_SHOT, 1u, 1u, 1u, 0);
        ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 2u, 1u, 1u, 93);
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_BASELINE,
                                           1u, 1u, 92, 0u, true, false, false);
        ok = ok && peer_send_aspect_object_record(&peer, &aspect_source, aspect_source.user,
                                                  BREAK_ASPECT_BASELINE, 1u, 2u, 92, 0u,
                                                  false, false, false);
        ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 3u, 1u, 2u, 92);
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_DIRTY,
                                           2u, 3u, 92, 0u, false, false, false);
        ok = ok && peer_aspect_clock_barrier(&peer);
    } else if (combat_aspect) {
        ok = ok && peer_send_snapshot(&peer, 1u, 1u) && peer_send_full(&peer, 1u, 1u);
        BreakNetEnvelope ack;
        if (ok) {
            ok = peer_next(&peer, &ack) &&
                 ack.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
        }
        ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_SHOT, 1u, 1u, 1u, 0);
        ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 2u, 1u, 1u, 93);
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_BASELINE,
                                           1u, 1u, 93, 0u, true, false, false);
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_DIRTY,
                                           2u, 2u, 92, 0u, false, false, false);
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_DIRTY,
                                           3u, 3u, 93, 0u, false, false, false);
        ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 3u, 1u, 2u, 0);
        ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DEATH, 4u, 1u, 2u, 0);
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_DIRTY,
                                           4u, 4u, 0, 1u, false, false, false);
        ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_REVIVE, 5u, 1u, 3u, 100);
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_DIRTY,
                                           5u, 5u, 100, 0u, false, false, false);
        ok = ok && peer_send_snapshot(&peer, 2u, 2u);
        ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 6u, 2u, 1u, 93);
        ok = ok && peer_send_aspect_record(&peer, &aspect_source, BREAK_ASPECT_DIRTY,
                                           6u, 6u, 93, 0u, false, false, false);
        ok = ok && peer_aspect_clock_barrier(&peer);
    } else if (voice_mix) {
        ok = peer_send_snapshot(&peer, 1u, 1u) && peer_send_full(&peer, 1u, 1u);
        BreakNetEnvelope ack;
        if (ok) {
            ok = peer_next(&peer, &ack) &&
                 ack.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
        }
        if (voice_server_mix) {
            for (u32 i = 0u; ok && i <= 20u; ++i) {
                if (i != 10u) ok = peer_send_voice_server(&peer, i, false);
            }
            ok = ok && peer_send_voice_server(&peer, 21u, true) &&
                 peer_send_voice_server(&peer, 22u, true);
        }
        for (u32 i = 0u; ok && i < 20u; ++i) {
            ok = peer_send_voice_relay(&peer, 7u, i, false, false) &&
                 peer_send_voice_relay(&peer, 9u, i, false, false);
        }
        ok = ok && peer_send_voice_relay(&peer, 7u, 20u, true, false);
        ok = ok && peer_send_voice_relay(&peer, 9u, 20u, false, true);
        ok = ok && peer_clock_barrier(&peer);
    } else if (voice_upload || voice_drain) {
        ok = peer_send_snapshot(&peer, 1u, 1u) && peer_send_full(&peer, 1u, 1u);
        if (ok) ok = peer_receive_voice_upload(&peer, voice_drain ? 8u : 20u);
    } else if (combat_invalid) {
        ok = peer_send_snapshot(&peer, 1u, 1u) && peer_send_combat_invalid(&peer, mode);
    } else if (combat_before_snapshot) {
        ok = peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 1u, 1u, 1u, 93);
    } else if (combat_trace_failure) {
        ok = peer_send_snapshot(&peer, 1u, 1u) &&
             peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 1u, 1u, 1u, 93);
    } else if (combat || combat_conflicting_replay) {
        ok = peer_send_snapshot(&peer, 1u, 1u) && peer_send_full(&peer, 1u, 1u);
        BreakNetEnvelope ack;
        if (ok) {
            ok = peer_next(&peer, &ack) &&
                 ack.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
        }
        if (combat_conflicting_replay) {
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 1u, 1u, 1u, 93);
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 1u, 1u, 1u, 92);
        } else {
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_SHOT, 1u, 1u, 1u, 0);
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 2u, 1u, 1u, 93);
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 2u, 1u, 1u, 93);
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 3u, 1u, 2u, 0);
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DEATH, 4u, 1u, 2u, 0);
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_REVIVE, 5u, 1u, 3u, 100);
            ok = ok && peer_send_snapshot(&peer, 2u, 2u);
            ok = ok && peer_send_combat(&peer, BREAK_COMBAT_EVENT_DAMAGE, 6u, 2u, 1u, 93);
        }
        if (ok && combat) {
            CoreAppClockProbe request;
            u8 payload[CORE_APP_CLOCK_PROBE_BYTES];
            usize payload_size = 0u;
            memset(&request, 0, sizeof(request));
            request.kind = CORE_APP_CLOCK_PROBE_REQUEST;
            request.t0 = SnowNowMonotonicUs();
            ok = core_app_clock_probe_encode(&request, payload, sizeof(payload),
                                             &payload_size) == CORE_APP_SNAPSHOT_OK &&
                 peer_send(&peer, CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u,
                           payload, payload_size);
            if (ok) {
                BreakNetEnvelope envelope;
                CoreAppClockProbe reply;
                ok = peer_next(&peer, &envelope) &&
                     envelope.message_id == CORE_APP_CLOCK_PROBE_MESSAGE_ID &&
                     envelope.protocol_version == 1u &&
                     core_app_clock_probe_decode((const u8 *)envelope.payload,
                                                 envelope.payload_size,
                                                 &reply) == CORE_APP_SNAPSHOT_OK &&
                     reply.kind == CORE_APP_CLOCK_PROBE_REPLY && reply.t0 == request.t0;
            }
        }
    } else if (projectile_before_snapshot) {
        ok = peer_send_projectile(&peer, BREAK_PROJECTILE_REPLICA_SPAWN, 1u, 1u, 1u);
    } else if (projectile) {
        ok = peer_send_snapshot(&peer, 1u, 1u) && peer_send_full(&peer, 1u, 1u);
        BreakNetEnvelope ack;
        if (ok) {
            ok = peer_next(&peer, &ack) &&
                 ack.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
        }
        ok = ok && peer_send_projectile(&peer, BREAK_PROJECTILE_REPLICA_SPAWN, 1u, 1u, 1u);
        ok = ok && peer_send_projectile(&peer, BREAK_PROJECTILE_REPLICA_RETIRE, 2u, 1u, 1u);
        ok = ok && peer_send_snapshot(&peer, 2u, 2u);
        ok = ok && peer_send_projectile(&peer, BREAK_PROJECTILE_REPLICA_SPAWN, 3u, 1u, 2u);
        ok = ok && peer_send_projectile(&peer, BREAK_PROJECTILE_REPLICA_RETIRE, 4u, 1u, 2u);
        if (ok) {
            CoreAppClockProbe request;
            u8 payload[CORE_APP_CLOCK_PROBE_BYTES];
            usize payload_size = 0u;
            memset(&request, 0, sizeof(request));
            request.kind = CORE_APP_CLOCK_PROBE_REQUEST;
            request.t0 = SnowNowMonotonicUs();
            ok = core_app_clock_probe_encode(&request, payload, sizeof(payload),
                                             &payload_size) == CORE_APP_SNAPSHOT_OK &&
                 peer_send(&peer, CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u,
                           payload, payload_size);
            if (ok) {
                BreakNetEnvelope envelope;
                CoreAppClockProbe reply;
                ok = peer_next(&peer, &envelope) &&
                     envelope.message_id == CORE_APP_CLOCK_PROBE_MESSAGE_ID &&
                     envelope.protocol_version == 1u &&
                     core_app_clock_probe_decode((const u8 *)envelope.payload,
                                                 envelope.payload_size,
                                                 &reply) == CORE_APP_SNAPSHOT_OK &&
                     reply.kind == CORE_APP_CLOCK_PROBE_REPLY && reply.t0 == request.t0;
            }
        }
    } else if (coalesce) {
        ok = peer.coalesced_flight;
    } else if (partial || trace_failure || send_reset || stats_failure) {
        CoreAppSnapshot snapshot;
        u8 payload[CORE_APP_SNAPSHOT_HEADER_BYTES];
        usize payload_size = 0u;
        memset(&snapshot, 0, sizeof(snapshot));
        snapshot.schema_hash = core_app_snapshot_schema_hash();
        snapshot.frame_id = 1u;
        snapshot.level_generation = 1u;
        ok = core_app_snapshot_encode(&snapshot, payload, sizeof(payload), &payload_size) ==
                 CORE_APP_SNAPSHOT_OK &&
             peer_send(&peer, CORE_APP_SNAPSHOT_MESSAGE_ID, CORE_APP_SNAPSHOT_PROTOCOL_VERSION,
                       payload, payload_size) &&
             peer_send_full(&peer, 1u, 1u);
        if (ok && trace_failure) {
            BreakNetEnvelope ack;
            ok = !peer_next(&peer, &ack) && SnowNetworkBufferLength(peer.plain) == 0u;
        }
        if (ok && send_reset) ok = peer_reset_after_ready(&peer, port_path);
        if (ok && !trace_failure && !send_reset) {
            BreakNetEnvelope ack;
            ok = peer_next(&peer, &ack) &&
                 ack.message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
        }
        if (ok && stats_failure) {
            BreakNetEnvelope extra;
            ok = !peer_next(&peer, &extra) && SnowNetworkBufferLength(peer.plain) == 0u;
        }
        if (ok && partial) {
            u8 payload[4] = {1u, 2u, 3u, 4u};
            BreakNetEnvelope envelope;
            u8 wire[BREAK_NET_ENVELOPE_MAX_SIZE];
            usize wire_size = 0u;
            memset(&envelope, 0, sizeof(envelope));
            envelope.protocol_version = 1u;
            envelope.message_id = CORE_APP_CLOCK_PROBE_MESSAGE_ID;
            envelope.sequence = peer.next_sequence++;
            envelope.payload = payload;
            envelope.payload_size = sizeof(payload);
            ok = break_net_envelope_encode(&envelope, wire, sizeof(wire), &wire_size) ==
                     BREAK_NET_ENVELOPE_OK &&
                 SnowSslWrite(peer.tls, (const char *)wire, wire_size - 2u, peer.out) == 0 &&
                 peer_flush(&peer);
        }
    }
    peer_aspect_source_destroy(&aspect_source);
    peer_free(&peer);
    return ok ? 0 : 1;
}

int main(int argc, char **argv) {
    if (argc != 5) {
        fprintf(stderr,
                "usage: test_core_app_remote_peer PORT_FILE CERT KEY "
                "coalesce|partial|welcome_rejected|welcome_invalid|trace_failure|send_reset|"
                "poller_mod|stats_failure|fire|fire_reload|fire_timeout|fire_eof|fire_trace_sent|fire_stale|"
                "fire_zero_frame|projectile|projectile_before_snapshot|"
                "combat|combat_before_snapshot|combat_conflicting_replay|combat_trace_failure|"
                "combat_aspect|combat_aspect_before_snapshot|combat_aspect_schema_mismatch|"
                "combat_aspect_trace_failure|combat_aspect_identity|combat_aspect_identity_ready|"
                "combat_wrong_outer_version|combat_truncated|combat_trailing_zero|"
                "combat_illegal_field|voice_mix|voice_server_mix|voice_upload|voice_drain\n");
        return 2;
    }
    return peer_run(argv[1], argv[2], argv[3], argv[4]);
}
