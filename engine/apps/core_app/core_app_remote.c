#include "core_app_remote.h"

#include "core_app_character_prediction.h"
#include "core_app_network.h"
#include "core_app_remote_aspect.h"
#include "core_app_remote_combat.h"
#include "core_app_remote_input.h"
#include "core_app_voice.h"

#include <audio/audio_extended.h>
#include <core/trace_core_app.h>
#include <crypto/break_crypto.h>
#include <ecs/ecs_internal.h>
#include <ecs/world_session.h>
#include <ecs/world_snapshot.h>
#include <network/break_net_envelope.h>
#include <network/break_online_aspect.h>
#include <network/break_prediction.h>
#include <network/break_prediction_wire.h>
#include <physics/physics_replay_context.h>
#include <platform/time.h>
#include <network/break_projectile_session.h>
#include <ecs/world_delta_wire.h>
#include <network/break_replication_fragment.h>
#include <network/break_replication_wire.h>
#include <network/break_voice_mixer.h>
#include <snow/common.h>
#include <snow/network_buffer.h>
#include <snow/openssl.h>
#include <snow/socket.h>
#include <snow/socket_async.h>

#include <limits.h>
#include <math.h>

/* At most this many unacknowledged movement inputs: the server queues
 * CORE_APP_LEVEL_USERS_MAX inputs per connection and refuses the rest. */
#define CORE_APP_REMOTE_MOVE_WINDOW CORE_APP_LEVEL_USERS_MAX
#define CORE_APP_REMOTE_PREDICTION_CAPACITY 64u
#include <stdlib.h>
#include <string.h>

typedef struct CoreAppRemotePredictionObservation {
    Entity entity;
    Vec3 predicted;
    Vec3 authoritative;
    bool valid;
} CoreAppRemotePredictionObservation;

struct CoreAppRemoteClient {
    CoreAppRemoteConfig config;
    CoreAppRemoteStats stats;
    SnowSocket *socket;
    SnowPoller *poller;
    u32 poller_events;
    SnowSslCtx *tls_context;
    SnowSsl *tls;
    SnowNetworkBuffer *plain;
    SnowNetworkBuffer *tls_out;
    BreakComponentSchemaRegistry *world_schemas;
    World *presentation_world;
    World *prediction_world;
    BreakWorldSession *world_session;
    BreakVoiceMixer *voice_mixer;
    BreakVoiceReceiver *voice_server_receiver;
    AudioPcmStreamHandle voice_server_stream;
    AudioPcmStreamHandle voice_stream;
    u64 voice_next_pop_ms;
    u64 voice_server_next_pop_ms;
    u64 voice_server_rejected;
    u64 voice_tone_frame;
    u32 voice_next_sequence;
    bool voice_capture_active;
    BreakSessionManager *projectile_manager;
    BreakProjectileSession *projectile_receiver;
    CoreAppRemoteCombatMirror combat;
    CoreAppRemoteAspectReceiver *aspect;
    CoreAppRemoteInput *input;
    u64 combat_health_sequence;
    u64 fire_timeouts;
    u64 move_tick;
    u64 move_first_tick;
    PhysicsReplayContextHistory *move_contexts;
    PhysicsReplayContextWorld *move_context_world;
    CoreAppCharacterPredictionStepContext move_step;
    BreakPrediction *predictor;
    CoreAppCharacterPredictionState prediction_state;
    bool prediction_state_valid;
    CoreAppRemotePredictionObservation prediction_observation;
    u64 view_delta_id;
    u64 predict_confirmed_input_tick;
    u64 predict_confirmed_step;
    u64 predict_context_steps[CORE_APP_REMOTE_PREDICTION_CAPACITY];
    u64 predict_context_ticks[CORE_APP_REMOTE_PREDICTION_CAPACITY];
    u8 predict_confirmed_input[CORE_APP_PREDICTION_INPUT_BYTES];
    bool predict_confirmed_input_valid;
#ifdef CORE_APP_REMOTE_TESTING
    BreakPredictionStepTickFn test_prediction_step;
    void *test_prediction_user;
#endif
    u64 move_context_level;
    u32 move_pending;
    u8 move_inputs[CORE_APP_LEVEL_USERS_MAX][CORE_APP_PREDICTION_INPUT_BYTES];
    u64 accepted_level;
    u64 pending_world_epoch;
    u64 pending_world_delta;
    u32 pending_world_fragments;
    u32 pending_world_present;
    usize pending_world_sizes[64];
    u8 pending_world_order[64];
    u8 pending_world_data[64][BREAK_REPLICATION_WIRE_HEADER_SIZE + 64u];
    bool pending_world_seen[64];
    bool pending_world_valid;
    BreakNetEnvelopeContext decode_context;
    u32 next_sequence;
    u8 server_nonce[16];
    u8 frame[BREAK_NET_ENVELOPE_MAX_SIZE];
    FILE *trace;
    bool move_draining;
    bool send_terminal;
    bool connected;
    bool failed;
};

#ifdef CORE_APP_REMOTE_TESTING
static CoreAppRemoteSocketSendForTest remote_socket_send_for_test;
static void *remote_socket_send_for_test_user;
static CoreAppRemoteMessageSendForTest remote_message_send_for_test;
static void *remote_message_send_for_test_user;
static CoreAppRemotePollerModForTest remote_poller_mod_for_test;
static void *remote_poller_mod_for_test_user;
static BreakRuntimeError remote_aspect_open_local_result = BREAK_RUNTIME_OK;
#endif

static SnowStatus remote_socket_send(SnowSocket *socket, const void *data, usize size,
                                     int flags, usize *sent) {
#ifdef CORE_APP_REMOTE_TESTING
    if (remote_socket_send_for_test) {
        return remote_socket_send_for_test(socket, data, size, flags, sent,
                                           remote_socket_send_for_test_user);
    }
#endif
    return SnowSocketSend(socket, data, size, flags, sent);
}

#ifdef CORE_APP_REMOTE_TESTING
void core_app_remote_set_socket_send_for_test(CoreAppRemoteSocketSendForTest callback,
                                              void *user) {
    remote_socket_send_for_test = callback;
    remote_socket_send_for_test_user = user;
}
void core_app_remote_set_message_send_for_test(CoreAppRemoteMessageSendForTest callback,
                                               void *user) {
    remote_message_send_for_test = callback;
    remote_message_send_for_test_user = user;
}
void core_app_remote_set_voice_capture_for_test(CoreAppRemoteClient *client,
                                                struct CoreAppVoice *capture,
                                                AudioSystem *reference, bool threaded) {
    if (!client) return;
    client->config.voice_capture = capture;
    client->config.voice_reference = reference;
    client->config.voice_capture_threaded = threaded;
}
void core_app_remote_set_poller_mod_for_test(CoreAppRemotePollerModForTest callback,
                                             void *user) {
    remote_poller_mod_for_test = callback;
    remote_poller_mod_for_test_user = user;
}
void core_app_remote_aspect_open_local_result_for_test(BreakRuntimeError result) {
    remote_aspect_open_local_result =
        result == BREAK_RUNTIME_OOM || result == BREAK_RUNTIME_FAILED ? result : BREAK_RUNTIME_OK;
}
#endif

static SnowStatus remote_poller_mod(SnowPoller *poller, SnowSocketFd fd, u32 events,
                                    u64 user_data) {
#ifdef CORE_APP_REMOTE_TESTING
    if (remote_poller_mod_for_test) {
        return remote_poller_mod_for_test(poller, fd, events, user_data,
                                          remote_poller_mod_for_test_user);
    }
#endif
    return SnowPollerMod(poller, fd, events, user_data);
}

static u64 remote_deadline(u32 timeout_ms) {
    u64 now = SnowNowMonotonicMs();
    return UINT64_MAX - now < timeout_ms ? UINT64_MAX : now + timeout_ms;
}

static int remote_remaining_ms(u64 deadline) {
    u64 now = SnowNowMonotonicMs();
    u64 left;
    if (now >= deadline) return 0;
    left = deadline - now;
    return left > (u64)INT_MAX ? INT_MAX : (int)left;
}

static bool remote_copy_string(const char **out, const char *value) {
    size_t length;
    char *copy;
    if (!value) return true;
    length = strlen(value);
    copy = (char *)malloc(length + 1u);
    if (!copy) return false;
    memcpy(copy, value, length + 1u);
    *out = copy;
    return true;
}

static bool remote_endpoint_host_characters(const char *host) {
    for (const u8 *p = (const u8 *)host; *p != 0u; ++p) {
        if (*p <= 0x20u || *p == 0x7fu) return false;
    }
    return true;
}

static bool remote_valid_ipv6(const char *host) {
    SnowSocketAddr *address = NULL;
    bool valid = SnowSocketAddrAlloc(&address) == SNOW_OK &&
                 SnowSocketAddrFromInet6(address, host, 1u) == SNOW_OK;
    SnowSocketAddrFree(address);
    return valid;
}

bool core_app_remote_parse_endpoint(const char *text, char *host,
                                    usize host_capacity, u16 *out_port) {
    const char *host_begin;
    const char *port_begin;
    const char *close = NULL;
    usize host_length;
    u32 port = 0u;
    char *copy;
    bool valid;
    if (!text || !host || host_capacity == 0u || !out_port || text[0] == '\0') return false;
    if (text[0] == '[') {
        close = strchr(text + 1, ']');
        if (!close || close[1] != ':') return false;
        host_begin = text + 1;
        host_length = (usize)(close - host_begin);
        port_begin = close + 2;
    } else {
        const char *last = strrchr(text, ':');
        if (!last || strchr(text, ':') != last) return false;
        host_begin = text;
        host_length = (usize)(last - host_begin);
        port_begin = last + 1;
    }
    if (host_length == 0u || *port_begin == '\0') return false;
    for (const char *p = port_begin; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') return false;
        if (port > 65535u / 10u) return false;
        port = port * 10u + (u32)(*p - '0');
        if (port > 65535u) return false;
    }
    if (port == 0u || host_length >= host_capacity) return false;
    copy = (char *)malloc(host_length + 1u);
    if (!copy) return false;
    memcpy(copy, host_begin, host_length);
    copy[host_length] = '\0';
    valid = remote_endpoint_host_characters(copy) && (!close || remote_valid_ipv6(copy));
    if (valid) {
        memmove(host, copy, host_length + 1u);
        *out_port = (u16)port;
    }
    free(copy);
    return valid;
}

static BreakRuntimeError remote_wait_for(SnowSocket *socket, SnowPoller *poller,
                                         bool write, int timeout_ms, bool *out_terminal,
                                         u32 *registered_events) {
    SnowPollEvent events[4];
    uint32_t wanted = write ? kSnowPollWrite : kSnowPollRead;
    u64 deadline = timeout_ms < 0 ? UINT64_MAX : remote_deadline((u32)timeout_ms);
    bool first = true;
    if (out_terminal) *out_terminal = false;
    if (!socket || !poller) return BREAK_RUNTIME_INVALID;
    if (!registered_events) {
        if (SnowPollerMod(poller, SnowSocketGetFd(socket), wanted, 0u) != SNOW_OK) {
            return BREAK_RUNTIME_INVALID;
        }
    } else if (*registered_events != wanted) {
        if (remote_poller_mod(poller, SnowSocketGetFd(socket), wanted, 0u) != SNOW_OK) {
            return BREAK_RUNTIME_INVALID;
        }
        *registered_events = wanted;
    }
    for (;;) {
        usize count = 0u;
        int wait_ms = first ? timeout_ms
                            : (timeout_ms < 0 ? -1 : remote_remaining_ms(deadline));
        first = false;
        if (SnowPollerWait(poller, events, 4u, wait_ms, &count) != SNOW_OK) {
            return BREAK_RUNTIME_FAILED;
        }
        for (usize i = 0u; i < count; ++i) {
            bool terminal;
            if (events[i].fd != SnowSocketGetFd(socket)) continue;
            terminal = SnowPollEventIsError(&events[i]) || SnowPollEventIsHup(&events[i]);
            if (terminal && out_terminal) *out_terminal = true;
            if ((write && SnowPollEventIsWritable(&events[i])) ||
                (!write && SnowPollEventIsReadable(&events[i]))) {
                return BREAK_RUNTIME_OK;
            }
            if (terminal) return BREAK_RUNTIME_CLOSED;
        }
        if (timeout_ms >= 0 && remote_remaining_ms(deadline) == 0) {
            return BREAK_RUNTIME_TIMEOUT;
        }
    }
}

static BreakRuntimeError remote_try_address(CoreAppRemoteClient *client,
                                            const SnowSocketAddr *address,
                                            u64 deadline) {
    SnowSocket *socket = NULL;
    SnowPoller *poller = NULL;
    SnowStatus status;
    BreakRuntimeError result = BREAK_RUNTIME_FAILED;
    if (SnowSocketAlloc(&socket) != SNOW_OK) goto done;
    status = SnowSocketCreate(socket, kSnowSocketTypeStream, SnowSocketAddrDomain(address));
    if (status != SNOW_OK || SnowSocketSetBlocking(socket, false) != SNOW_OK) goto done;
    status = SnowSocketConnect(socket, address);
    if (status == SNOW_ERR_AGAIN) {
        if (SnowPollerCreate(&poller) != SNOW_OK ||
            SnowPollerAdd(poller, SnowSocketGetFd(socket), kSnowPollWrite, 0u) != SNOW_OK) {
            goto done;
        }
        result = remote_wait_for(socket, poller, true, remote_remaining_ms(deadline), NULL, NULL);
        if (result != BREAK_RUNTIME_OK) goto done;
        status = SnowSocketConnectCheck(socket);
    }
    if (status != SNOW_OK) {
        result = BREAK_RUNTIME_FAILED;
        goto done;
    }
    if (!poller && SnowPollerCreate(&poller) != SNOW_OK) goto done;
    if ((status = SnowSocketIsValid(socket) ? SNOW_OK : SNOW_ERR_IO) != SNOW_OK) goto done;
    status = remote_poller_mod(poller, SnowSocketGetFd(socket), kSnowPollRead, 0u);
    if (status == SNOW_ERR_NOTFOUND) {
        status = SnowPollerAdd(poller, SnowSocketGetFd(socket), kSnowPollRead, 0u);
    }
    if (status != SNOW_OK) goto done;
    client->socket = socket;
    client->poller = poller;
    client->poller_events = kSnowPollRead;
    socket = NULL;
    poller = NULL;
    result = BREAK_RUNTIME_OK;

done:
    SnowPollerDestroy(poller);
    SnowSocketFree(socket);
    return result;
}

static BreakRuntimeError remote_open_socket(CoreAppRemoteClient *client) {
    static const SnowSocketDomain families[] = {
        kSnowSocketDomainInet, kSnowSocketDomainInet6
    };
    u64 deadline = remote_deadline(client->config.io_timeout_ms);
    BreakRuntimeError result = BREAK_RUNTIME_FAILED;
    for (usize family = 0u; family < 2u; ++family) {
        SnowSocketResolveIter *resolved = NULL;
        SnowSocketAddr *address = NULL;
        if (SnowSocketResolve(client->config.host, client->config.port, families[family],
                              kSnowSocketTypeStream, false, &resolved) != SNOW_OK) {
            continue;
        }
        if (SnowSocketAddrAlloc(&address) != SNOW_OK) {
            SnowSocketResolveFree(resolved);
            return BREAK_RUNTIME_OOM;
        }
        while (remote_remaining_ms(deadline) > 0 &&
               SnowSocketResolveNext(resolved, address) == SNOW_OK) {
            result = remote_try_address(client, address, deadline);
            if (result == BREAK_RUNTIME_OK) break;
        }
        SnowSocketAddrFree(address);
        SnowSocketResolveFree(resolved);
        if (result == BREAK_RUNTIME_OK || remote_remaining_ms(deadline) == 0) break;
    }
    if (result != BREAK_RUNTIME_OK && remote_remaining_ms(deadline) == 0) {
        return BREAK_RUNTIME_TIMEOUT;
    }
    return result;
}

static BreakRuntimeError remote_flush(CoreAppRemoteClient *client,
                                      SnowNetworkBuffer *out, u64 deadline) {
    usize size = SnowNetworkBufferLength(out);
    usize copied = 0u;
    usize offset = 0u;
    u8 *bytes = NULL;
    BreakRuntimeError result = BREAK_RUNTIME_FAILED;
    client->send_terminal = false;
    if (size == 0u) return BREAK_RUNTIME_OK;
    bytes = (u8 *)malloc(size);
    if (!bytes) return BREAK_RUNTIME_OOM;
    if (SnowNetworkBufferCopyTo(out, bytes, size, &copied) != SNOW_OK || copied != size) {
        goto done;
    }
    while (offset < size) {
        usize sent = 0u;
        SnowStatus status = remote_socket_send(client->socket, bytes + offset, size - offset,
                                               0, &sent);
        if (status == SNOW_OK) {
            if (sent == 0u) goto done;
            offset += sent;
            continue;
        }
        if (status != SNOW_ERR_AGAIN) {
            bool terminal = false;
            BreakRuntimeError probe = remote_wait_for(client->socket, client->poller,
                                                      false, 0, &terminal,
                                                      &client->poller_events);
            if (status == SNOW_ERR_IO && (terminal || probe == BREAK_RUNTIME_CLOSED)) {
                result = BREAK_RUNTIME_CLOSED;
            } else if (status == SNOW_ERR_IO && probe == BREAK_RUNTIME_OK) {
                u8 byte;
                usize probe_size = 0u;
                if (SnowSocketRecv(client->socket, &byte, 1u, 0, &probe_size) == SNOW_OK &&
                    probe_size == 0u) {
                    result = BREAK_RUNTIME_CLOSED;
                }
            }
            goto done;
        }
        result = remote_wait_for(client->socket, client->poller, true,
                                 remote_remaining_ms(deadline), NULL,
                                 &client->poller_events);
        if (result != BREAK_RUNTIME_OK) goto done;
    }
    SnowNetworkBufferClear(out);
    result = BREAK_RUNTIME_OK;

done:
    free(bytes);
    if (result == BREAK_RUNTIME_CLOSED) {
        client->send_terminal = true;
        result = BREAK_RUNTIME_FAILED;
    }
    return result;
}

static BreakRuntimeError remote_send_envelope(CoreAppRemoteClient *client, u16 id,
                                              u16 version, const void *payload,
                                              usize payload_size) {
    BreakNetEnvelope envelope;
    u8 wire[BREAK_NET_ENVELOPE_MAX_SIZE];
    usize wire_size = 0u;
    SnowNetworkBuffer *out = NULL;
    BreakRuntimeError result = BREAK_RUNTIME_FAILED;
    memset(&envelope, 0, sizeof(envelope));
    envelope.protocol_version = version;
    envelope.message_id = id;
    envelope.sequence = client->next_sequence++;
    envelope.payload = payload;
    envelope.payload_size = payload_size;
#ifdef CORE_APP_REMOTE_TESTING
    if (remote_message_send_for_test) {
        if (!remote_message_send_for_test(id, payload, payload_size,
                                          remote_message_send_for_test_user)) {
            return BREAK_RUNTIME_FAILED;
        }
        /* A bare self-test client ends at the decoded-message boundary. */
        if (!client->tls) return BREAK_RUNTIME_OK;
    }
#endif
    if (break_net_envelope_encode(&envelope, wire, sizeof(wire), &wire_size) !=
        BREAK_NET_ENVELOPE_OK) {
        return BREAK_RUNTIME_INVALID;
    }
    if (SnowNetworkBufferCreate(&out) != SNOW_OK) return BREAK_RUNTIME_OOM;
    if (SnowSslWrite(client->tls, (const char *)wire, wire_size, out) == 0) {
        result = remote_flush(client, out, remote_deadline(client->config.io_timeout_ms));
    }
    SnowNetworkBufferDestroy(out);
    return result;
}

static void remote_outbound_refresh_stats(CoreAppRemoteClient *client) {
    CoreAppVoiceStats stats;
    if (client->config.voice_capture &&
        core_app_voice_stats(client->config.voice_capture, &stats) == BREAK_RUNTIME_OK) {
        client->stats.voice_capture_frames = stats.produced;
    }
}

static BreakRuntimeError remote_outbound_pop(CoreAppRemoteClient *client) {
    BreakRuntimeError result = BREAK_RUNTIME_OK;
    for (;;) {
        BreakVoiceFrame frame;
        bool ready = false;
        u8 payload[BREAK_NET_CORE_VOICE_MAX_PAYLOAD];
        u32 size = 0u;
        result = core_app_voice_pop(client->config.voice_capture, &frame, &ready);
        if (result != BREAK_RUNTIME_OK || !ready) break;
        if (frame.sequence != client->voice_next_sequence) client->stats.voice_sequence_gaps++;
        client->voice_next_sequence = frame.sequence + 1u;
        if (break_voice_encode_adpcm(&frame, payload, (u32)sizeof(payload), &size) !=
            BREAK_RUNTIME_OK) {
            client->stats.voice_send_failures++;
            result = BREAK_RUNTIME_FAILED;
            break;
        }
        result = remote_send_envelope(client, BREAK_NET_MESSAGE_ID_CORE_VOICE, 1u,
                                      payload, size);
        if (result != BREAK_RUNTIME_OK) {
            if (result == BREAK_RUNTIME_FAILED && client->send_terminal) {
                result = BREAK_RUNTIME_CLOSED;
            } else {
                client->stats.voice_send_failures++;
            }
            break;
        }
        client->stats.voice_frames_sent++;
    }
    remote_outbound_refresh_stats(client);
    return result;
}

static BreakRuntimeError remote_outbound_start(CoreAppRemoteClient *client) {
    if (!client->config.voice_capture || client->voice_capture_active) return BREAK_RUNTIME_OK;
    const BreakRuntimeError result =
        client->config.voice_capture_threaded
            ? core_app_voice_start_threaded(client->config.voice_capture)
            : core_app_voice_start(client->config.voice_capture);
    if (result == BREAK_RUNTIME_OK) client->voice_capture_active = true;
    return result;
}

static BreakRuntimeError remote_outbound_tick(CoreAppRemoteClient *client) {
    if (!client->config.voice_capture) return BREAK_RUNTIME_OK;
    if (client->config.voice_capture_threaded) {
        const BreakRuntimeError worker =
            core_app_voice_worker_error(client->config.voice_capture);
        if (worker != BREAK_RUNTIME_OK) return worker;
    }
    if (client->config.voice_reference) {
        f32 capture[CORE_APP_VOICE_FRAME_FRAMES];
        f32 rendered[CORE_APP_VOICE_FRAME_FRAMES * 2u];
        for (u32 i = 0u; i < CORE_APP_VOICE_FRAME_FRAMES; ++i) {
            const double t = (double)(client->voice_tone_frame + i) / 48000.0;
            capture[i] = (f32)(0.25 * sin(2.0 * 3.14159265358979323846 * 440.0 * t));
        }
        client->voice_tone_frame += CORE_APP_VOICE_FRAME_FRAMES;
        BreakRuntimeError result = core_app_voice_inject(
            client->config.voice_capture, capture, CORE_APP_VOICE_FRAME_FRAMES);
        if (result != BREAK_RUNTIME_OK) {
            if (client->config.voice_capture_threaded) {
                const BreakRuntimeError worker =
                    core_app_voice_worker_error(client->config.voice_capture);
                if (worker != BREAK_RUNTIME_OK) return worker;
            }
            return result;
        }
        if (audio_system_render(client->config.voice_reference, rendered,
                                CORE_APP_VOICE_FRAME_FRAMES) != AUDIO_OK) {
            if (client->config.voice_capture_threaded) {
                const BreakRuntimeError worker =
                    core_app_voice_worker_error(client->config.voice_capture);
                if (worker != BREAK_RUNTIME_OK) return worker;
            }
            return BREAK_RUNTIME_FAILED;
        }
    }
    if (client->config.voice_capture_threaded) {
        const BreakRuntimeError worker =
            core_app_voice_worker_error(client->config.voice_capture);
        if (worker != BREAK_RUNTIME_OK) return worker;
    } else {
        const BreakRuntimeError pumped = core_app_voice_pump(client->config.voice_capture, 4u);
        if (pumped != BREAK_RUNTIME_OK) return pumped;
    }
    return remote_outbound_pop(client);
}

static BreakRuntimeError remote_outbound_stop(CoreAppRemoteClient *client, bool drain) {
    if (!client->config.voice_capture || !client->voice_capture_active) return BREAK_RUNTIME_OK;
    const BreakRuntimeError stopped = core_app_voice_stop(client->config.voice_capture);
    client->voice_capture_active = false;
    remote_outbound_refresh_stats(client);
    if (stopped != BREAK_RUNTIME_OK || !drain) return stopped;
    return remote_outbound_pop(client);
}

static void remote_input_refresh_stats(CoreAppRemoteClient *client) {
    CoreAppRemoteInputStats stats;
    core_app_remote_input_stats(client->input, &stats);
    client->stats.fire_edges = stats.fire_edges;
    client->stats.fire_requests_sent = stats.fire_requests_sent;
    client->stats.fire_shot_acks = stats.fire_shot_acks;
    client->stats.fire_view_waits = stats.fire_view_waits;
    client->stats.fire_pending = stats.fire_pending;
    client->stats.fire_quit_requested = stats.quit_requested;
    client->stats.fire_timeouts = client->fire_timeouts;
    client->stats.fire_repeats = stats.fire_repeats;
    client->stats.fire_backpressure = stats.fire_backpressure;
}

static BreakRuntimeError remote_pump_input(CoreAppRemoteClient *client) {
    if (!client->input) return BREAK_RUNTIME_OK;
    for (;;) {
        BreakCombatFireRequest request;
        bool ready = false;
        BreakRuntimeError result = core_app_remote_input_prepare(
            client->input, client->accepted_level,
            client->stats.level_generation, client->stats.snapshot_tick,
            &request, &ready);
        u8 payload[BREAK_COMBAT_FIRE_BYTES];
        if (result != BREAK_RUNTIME_OK || !ready) return result;
        if (break_combat_fire_encode(&request, payload, sizeof(payload)) !=
            BREAK_COMBAT_WIRE_OK) {
            return BREAK_RUNTIME_INVALID;
        }
        if (client->trace &&
            break_trace_core_app_fprintf(
                client->trace,
                "COREAPPTRACE version=1 event=network_client_fire phase=send"
                " sequence=%llu level=%llu view_tick=%llu origin=%.9g,%.9g,%.9g"
                " direction=%.9g,%.9g,%.9g max_distance=%.9g\n",
                (unsigned long long)request.sequence,
                (unsigned long long)request.level_generation,
                (unsigned long long)request.view_tick,
                (double)request.origin.e[0], (double)request.origin.e[1],
                (double)request.origin.e[2], (double)request.direction.e[0],
                (double)request.direction.e[1], (double)request.direction.e[2],
                (double)request.max_distance) < 0) {
            return BREAK_RUNTIME_FAILED;
        }
        result = remote_send_envelope(client, BREAK_NET_MESSAGE_ID_COMBAT_FIRE,
                                      BREAK_COMBAT_WIRE_VERSION, payload, sizeof(payload));
        if (result != BREAK_RUNTIME_OK) return result;
        result = core_app_remote_input_mark_sent(client->input, &request);
        if (result != BREAK_RUNTIME_OK) return result;
        if (client->trace &&
            break_trace_core_app_fprintf(
                client->trace,
                "COREAPPTRACE version=1 event=network_client_fire phase=sent"
                " sequence=%llu level=%llu view_tick=%llu\n",
                (unsigned long long)request.sequence,
                (unsigned long long)request.level_generation,
                (unsigned long long)request.view_tick) < 0) {
            return BREAK_RUNTIME_FAILED;
        }
    }
}

static BreakRuntimeError remote_predict_input(CoreAppRemoteClient *client, u64 tick,
                                              const u8 *input);
static BreakRuntimeError remote_prediction_project(CoreAppRemoteClient *client);
static BreakRuntimeError remote_prediction_refresh(CoreAppRemoteClient *client);
static BreakRuntimeError remote_world_initialize(CoreAppRemoteClient *client,
                                                 u64 level_generation);

static void remote_prediction_clear_metadata(CoreAppRemoteClient *client) {
    client->predict_confirmed_input_tick = 0u;
    client->predict_confirmed_step = 0u;
    memset(client->predict_context_steps, 0, sizeof(client->predict_context_steps));
    memset(client->predict_context_ticks, 0, sizeof(client->predict_context_ticks));
    memset(client->predict_confirmed_input, 0, sizeof(client->predict_confirmed_input));
    client->predict_confirmed_input_valid = false;
}

static bool remote_prediction_step_tick(void *user, u64 sim_step,
                                        const void *state, const void *input,
                                        void *out_state) {
    CoreAppRemoteClient *client = (CoreAppRemoteClient *)user;
    const usize slot = (usize)(sim_step % CORE_APP_REMOTE_PREDICTION_CAPACITY);
    if (client->predict_context_steps[slot] != sim_step) return false;
    return core_app_character_prediction_step_tick(
        &client->move_step, client->predict_context_ticks[slot], state, input, out_state);
}

static bool remote_move_drained(const CoreAppRemoteClient *client) {
    if (client->stats.move_last_tick != client->stats.move_acked_tick ||
        client->move_pending != 0u) {
        return false;
    }
    if (client->predictor) {
        return break_prediction_pending_count(client->predictor) == 0u;
    }
    return client->stats.move_last_tick == 0u;
}

/* One movement input per new snapshot tick, numbered from 1 in the order
 * produced (the server applies BRPI ticks in order from 1). Inputs stay
 * pending until a BRPS snapshot acknowledges their tick, and every batch
 * resends all of them, so an input the server could not queue yet is
 * delivered again. At CORE_APP_REMOTE_MOVE_WINDOW pending inputs the client
 * produces nothing for that snapshot and counts move_window_full. Scenario
 * completion stops production but continues resending the remaining window. */
static BreakRuntimeError remote_pump_move(CoreAppRemoteClient *client) {
    u8 payload[BREAK_PREDICTION_WIRE_INPUT_SIZE(CORE_APP_REMOTE_MOVE_WINDOW,
                                                CORE_APP_PREDICTION_INPUT_BYTES)];
    usize size = 0u;
    BreakRuntimeError result;
    if (!client->config.level_users || !client->input || client->accepted_level == 0u) {
        return BREAK_RUNTIME_OK;
    }
    if (client->config.scenario_path && core_app_remote_input_done(client->input)) {
        client->move_draining = true;
    }
    if (client->stats.core_snapshots == client->move_tick ||
        (client->move_draining && client->move_pending == 0u)) {
        return BREAK_RUNTIME_OK;
    }
    client->move_tick = client->stats.core_snapshots;
    if (!client->move_draining && client->move_pending < CORE_APP_REMOTE_MOVE_WINDOW) {
        if (client->stats.move_last_tick == UINT64_MAX) return BREAK_RUNTIME_OVERLOAD;
        result = core_app_remote_input_move(client->input,
                                            client->move_inputs[client->move_pending]);
        if (result != BREAK_RUNTIME_OK) return result;
        if (client->move_pending == 0u) {
            client->move_first_tick = client->stats.move_last_tick + 1u;
        }
        client->move_pending++;
        client->stats.move_last_tick++;
        result = remote_predict_input(client, client->stats.move_last_tick,
                                      client->move_inputs[client->move_pending - 1u]);
        if (result != BREAK_RUNTIME_OK) return result;
    } else if (!client->move_draining) {
        client->stats.move_window_full++;
    }
    if (break_prediction_wire_encode_batch(client->move_first_tick, client->move_inputs,
                                           client->move_pending,
                                           CORE_APP_PREDICTION_INPUT_BYTES, payload,
                                           sizeof(payload), &size) != BREAK_PREDICTION_OK) {
        return BREAK_RUNTIME_INVALID;
    }
    result = remote_send_envelope(client, BREAK_NET_MESSAGE_ID_PREDICTION_INPUT,
                                  BREAK_PREDICTION_WIRE_VERSION, payload, size);
    if (result != BREAK_RUNTIME_OK) return result;
    client->stats.move_batches_sent++;
    return BREAK_RUNTIME_OK;
}

/* The collision context history belongs to one level; a new level starts it
 * empty. */
static BreakRuntimeError remote_move_contexts_for_level(CoreAppRemoteClient *client) {
    if (!client->move_contexts) {
        client->move_contexts = physics_replay_context_history_create(64u);
        client->move_context_world =
            physics_replay_context_world_create(PHYSICS_REPLAY_CONTEXT_MAX_BODIES);
        if (!client->move_contexts || !client->move_context_world) return BREAK_RUNTIME_OOM;
    }
    if (client->move_context_level != client->accepted_level) {
        physics_replay_context_history_reset(client->move_contexts, client->accepted_level);
        client->move_context_level = client->accepted_level;
        break_prediction_destroy(client->predictor);
        client->predictor = NULL;
        client->prediction_state_valid = false;
        memset(&client->prediction_observation, 0, sizeof(client->prediction_observation));
        remote_prediction_clear_metadata(client);
        client->stats.predict_valid = 0u;
        client->stats.move_contexts = 0u;
        client->stats.move_context_revision = 0u;
    }
    return BREAK_RUNTIME_OK;
}

/* A BRCC collision context of the accepted level joins the history; one for
 * another level is stale and ignored; one that does not decode or breaks the
 * history order is a protocol error. A full history drops the contexts older
 * than the newest acknowledged input first. */
static BreakRuntimeError remote_move_context(CoreAppRemoteClient *client,
                                             const BreakNetEnvelope *envelope) {
    PhysicsReplayContextFrame frame;
    PhysicsReplayContextResult appended;
    BreakRuntimeError result;
    if (!client->config.level_users) return BREAK_RUNTIME_OK;
    if (envelope->protocol_version != PHYSICS_REPLAY_CONTEXT_VERSION ||
        !physics_replay_context_decode((const u8 *)envelope->payload, envelope->payload_size,
                                       &frame)) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_INVALID;
    }
    if (client->accepted_level == 0u ||
        frame.header.level_generation != client->accepted_level) {
        return BREAK_RUNTIME_OK;
    }
    result = remote_move_contexts_for_level(client);
    if (result != BREAK_RUNTIME_OK) return result;
    appended = physics_replay_context_history_append(
        client->move_contexts, (const u8 *)envelope->payload, envelope->payload_size);
    if (appended == PHYSICS_REPLAY_CONTEXT_FULL) {
        (void)physics_replay_context_history_discard_before(
            client->move_contexts, client->accepted_level, client->stats.move_acked_tick + 1u);
        appended = physics_replay_context_history_append(
            client->move_contexts, (const u8 *)envelope->payload, envelope->payload_size);
    }
    if (appended == PHYSICS_REPLAY_CONTEXT_STALE) return BREAK_RUNTIME_OK;
    if (appended != PHYSICS_REPLAY_CONTEXT_OK) {
        client->stats.protocol_errors++;
        return appended == PHYSICS_REPLAY_CONTEXT_OOM ? BREAK_RUNTIME_OOM
                                                       : BREAK_RUNTIME_INVALID;
    }
    client->stats.move_contexts = physics_replay_context_history_count(client->move_contexts);
    client->stats.move_context_revision = frame.header.revision;
    return BREAK_RUNTIME_OK;
}

/* The character state after input tick T was stepped in the context for
 * tick T + 1 (tick 0, the birth state, in the context for tick 1), so its
 * fingerprint must equal that context's. A context not yet received leaves
 * the state pending. */
static BreakRuntimeError remote_move_match_context(CoreAppRemoteClient *client, u64 tick,
                                                   u64 fingerprint, bool *out_matched) {
    PhysicsReplayContextView view;
    PhysicsReplayContextResult selected;
    BreakRuntimeError result = remote_move_contexts_for_level(client);
    *out_matched = false;
    if (result != BREAK_RUNTIME_OK) return result;
    if (tick == UINT64_MAX) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_INVALID;
    }
    selected = physics_replay_context_history_select(client->move_contexts,
                                                     client->accepted_level, tick + 1u, &view);
    if (selected != PHYSICS_REPLAY_CONTEXT_OK) {
        client->stats.move_context_pending++;
        return BREAK_RUNTIME_OK;
    }
    if (view.header.content_fingerprint == fingerprint) {
        client->stats.move_context_matched++;
        *out_matched = true;
    } else {
        client->stats.move_context_mismatched++;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_predict_present(CoreAppRemoteClient *client) {
    CoreAppCharacterPredictionState predicted;
    if (client->predictor &&
        core_app_character_prediction_decode(break_prediction_predicted_state(client->predictor),
                                             CORE_APP_CHARACTER_PREDICTION_STATE_BYTES,
                                             &predicted)) {
        client->prediction_state = predicted;
        client->prediction_state_valid = true;
        client->stats.predict_valid = 1u;
        client->stats.predict_x = predicted.character.position.e[0];
    } else {
        client->prediction_state_valid = false;
    }
    return remote_prediction_project(client);
}

static BreakPredictionResult remote_prediction_apply(CoreAppRemoteClient *client,
                                                      u64 input_tick, const u8 *input) {
    u64 sim_step;
    u64 previous_step;
    u64 previous_context;
    usize slot;
    BreakPredictionResult result;
    if (!client->predictor) return BREAK_PREDICTION_INVALID;
    sim_step = break_prediction_predicted_tick(client->predictor);
    if (sim_step == UINT64_MAX || input_tick == UINT64_MAX) return BREAK_PREDICTION_INVALID;
    sim_step++;
    slot = (usize)(sim_step % CORE_APP_REMOTE_PREDICTION_CAPACITY);
    previous_step = client->predict_context_steps[slot];
    previous_context = client->predict_context_ticks[slot];
    client->predict_context_steps[slot] = sim_step;
    client->predict_context_ticks[slot] = input_tick + 1u;
    result = break_prediction_apply_input(client->predictor, sim_step, input);
    if (result != BREAK_PREDICTION_OK) {
        client->predict_context_steps[slot] = previous_step;
        client->predict_context_ticks[slot] = previous_context;
    }
    return result;
}

/* Predicts one real movement input on the next server simulation step. */
static BreakRuntimeError remote_predict_input(CoreAppRemoteClient *client, u64 tick,
                                              const u8 *input) {
    if (!client->predictor) return BREAK_RUNTIME_OK;
    if (remote_prediction_apply(client, tick, input) != BREAK_PREDICTION_OK) {
        client->stats.predict_failures++;
        return BREAK_RUNTIME_OK;
    }
    client->stats.predict_inputs++;
    return remote_predict_present(client);
}

static BreakPredictionResult remote_prediction_insert(CoreAppRemoteClient *client,
                                                       u32 index, u32 count,
                                                       u64 context_tick, const void *input) {
    u64 backup_steps[CORE_APP_REMOTE_PREDICTION_CAPACITY];
    u64 backup_ticks[CORE_APP_REMOTE_PREDICTION_CAPACITY];
    u64 confirmed_tick;
    u32 pending_count;
    BreakPredictionResult result = BREAK_PREDICTION_FAILED;
    u32 i;
    if (!client || !client->predictor || !input || count == 0u) return BREAK_PREDICTION_INVALID;
    confirmed_tick = break_prediction_confirmed_tick(client->predictor);
    pending_count = break_prediction_pending_count(client->predictor);
    if (index > pending_count) return BREAK_PREDICTION_INVALID;
    if (count > CORE_APP_REMOTE_PREDICTION_CAPACITY - pending_count) {
        return BREAK_PREDICTION_FULL;
    }
    if ((u64)pending_count + count > UINT64_MAX - confirmed_tick) {
        return BREAK_PREDICTION_FAILED;
    }
    memcpy(backup_steps, client->predict_context_steps, sizeof(backup_steps));
    memcpy(backup_ticks, client->predict_context_ticks, sizeof(backup_ticks));
    for (i = index; i < pending_count; ++i) {
        const void *pending_input;
        u64 old_tick;
        usize old_slot;
        if (break_prediction_pending_input(client->predictor, i, &old_tick,
                                           &pending_input) != BREAK_PREDICTION_OK) {
            goto restore;
        }
        old_slot = (usize)(old_tick % CORE_APP_REMOTE_PREDICTION_CAPACITY);
        if (backup_steps[old_slot] != old_tick || old_tick > UINT64_MAX - count) {
            goto restore;
        }
    }
    for (i = index; i < pending_count; ++i) {
        const void *pending_input;
        u64 old_tick;
        u64 new_tick;
        usize old_slot;
        usize new_slot;
        if (break_prediction_pending_input(client->predictor, i, &old_tick,
                                           &pending_input) != BREAK_PREDICTION_OK) {
            goto restore;
        }
        new_tick = old_tick + count;
        old_slot = (usize)(old_tick % CORE_APP_REMOTE_PREDICTION_CAPACITY);
        new_slot = (usize)(new_tick % CORE_APP_REMOTE_PREDICTION_CAPACITY);
        client->predict_context_steps[new_slot] = new_tick;
        client->predict_context_ticks[new_slot] = backup_ticks[old_slot];
    }
    for (i = 0u; i < count; ++i) {
        const u64 sim_step = confirmed_tick + index + i + 1u;
        const usize slot = (usize)(sim_step % CORE_APP_REMOTE_PREDICTION_CAPACITY);
        client->predict_context_steps[slot] = sim_step;
        client->predict_context_ticks[slot] = context_tick;
    }
    result = break_prediction_insert_steps(client->predictor, index, count, input);
    if (result == BREAK_PREDICTION_OK) return result;
restore:
    memcpy(client->predict_context_steps, backup_steps, sizeof(backup_steps));
    memcpy(client->predict_context_ticks, backup_ticks, sizeof(backup_ticks));
    return result;
}

static BreakRuntimeError remote_prediction_reset(CoreAppRemoteClient *client,
                                                 u64 input_tick, u64 sim_step,
                                                 const u8 *state, bool count_resync) {
    BreakPredictionConfig config;
    break_prediction_destroy(client->predictor);
    client->predictor = NULL;
    client->prediction_state_valid = false;
    memset(&client->prediction_observation, 0, sizeof(client->prediction_observation));
    remote_prediction_clear_metadata(client);
    client->stats.predict_valid = 0u;
    memset(&config, 0, sizeof(config));
    client->move_step.history = client->move_contexts;
    client->move_step.world = client->move_context_world;
    client->move_step.level_generation = client->accepted_level;
    config.state_size = CORE_APP_CHARACTER_PREDICTION_STATE_BYTES;
    config.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    config.capacity = CORE_APP_REMOTE_PREDICTION_CAPACITY;
    config.step_tick = remote_prediction_step_tick;
    config.user = client;
#ifdef CORE_APP_REMOTE_TESTING
    if (client->test_prediction_step) {
        config.step_tick = client->test_prediction_step;
        config.user = client->test_prediction_user;
    }
#endif
    config.initial_tick = sim_step;
    config.initial_state = state;
    if (break_prediction_create(&config, &client->predictor) != BREAK_PREDICTION_OK) {
        return BREAK_RUNTIME_OOM;
    }
    client->predict_confirmed_input_tick = input_tick;
    client->predict_confirmed_step = sim_step;
    if (count_resync) client->stats.predict_timing_resyncs++;
    if (input_tick == 0u) {
        client->predict_confirmed_input_valid = true;
    }
    if (client->move_pending > 0u && input_tick >= client->move_first_tick &&
        input_tick - client->move_first_tick < client->move_pending) {
        const u32 consumed = (u32)(input_tick - client->move_first_tick);
        memcpy(client->predict_confirmed_input, client->move_inputs[consumed],
               sizeof(client->predict_confirmed_input));
        client->predict_confirmed_input_valid = true;
    }
    for (u32 i = 0u; i < client->move_pending; ++i) {
        u64 pending_tick;
        if (client->move_first_tick > UINT64_MAX - i) {
            client->stats.predict_failures++;
            break;
        }
        pending_tick = client->move_first_tick + i;
        if (pending_tick <= input_tick) continue;
        if (remote_prediction_apply(client, pending_tick, client->move_inputs[i]) !=
            BREAK_PREDICTION_OK) {
            client->stats.predict_failures++;
            break;
        }
        if (!count_resync) client->stats.predict_inputs++;
    }
    return remote_predict_present(client);
}

static bool remote_prediction_first_pending_matches(const CoreAppRemoteClient *client,
                                                     u64 input_tick, u64 confirmed_step) {
    const void *pending_input;
    u64 pending_step;
    usize slot;
    if (input_tick == UINT64_MAX || confirmed_step == UINT64_MAX ||
        break_prediction_pending_input(client->predictor, 0u, &pending_step,
                                       &pending_input) != BREAK_PREDICTION_OK ||
        pending_step != confirmed_step + 1u) {
        return false;
    }
    slot = (usize)(pending_step % CORE_APP_REMOTE_PREDICTION_CAPACITY);
    return client->predict_context_steps[slot] == pending_step &&
           client->predict_context_ticks[slot] == input_tick + 1u &&
           memcmp(pending_input, client->move_inputs[0], CORE_APP_PREDICTION_INPUT_BYTES) == 0;
}

/* Reconcile at the server's simulation step after inserting exactly the idle
 * repetitions implied by the previous acknowledged input and step. */
static BreakRuntimeError remote_predict_snapshot(CoreAppRemoteClient *client, u64 tick,
                                                 u64 sim_step, const u8 *state) {
    BreakPredictionReconcile report;
    const u64 confirmed = client->predict_confirmed_input_tick;
    const u64 confirmed_step = client->predict_confirmed_step;
    const bool aligned = tick > confirmed && sim_step > confirmed_step &&
                         sim_step - confirmed_step == tick - confirmed;
    BreakPredictionResult reconciled;
    BreakPredictionResult insertion_error = BREAK_PREDICTION_OK;
    u64 idle = 0u;
    u8 consumed_input[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
    if (!client->predictor) {
        return remote_prediction_reset(client, tick, sim_step, state, false);
    }
    if (tick == confirmed + 1u && client->move_pending > 0u) {
        memcpy(consumed_input, client->move_inputs[0], sizeof(consumed_input));
    }
    if (sim_step < confirmed_step) {
        client->stats.predict_failures++;
        return BREAK_RUNTIME_OK;
    }
    if (tick == confirmed) {
        idle = sim_step - confirmed_step;
    } else if (tick == confirmed + 1u && sim_step >= confirmed_step + 1u &&
               client->move_pending > 0u && client->move_first_tick == tick &&
               break_prediction_pending_count(client->predictor) > 0u &&
               remote_prediction_first_pending_matches(client, tick, confirmed_step)) {
        idle = sim_step - confirmed_step - 1u;
    } else {
        return remote_prediction_reset(client, tick, sim_step, state, true);
    }
    if (idle > 0u) {
        if (!client->predict_confirmed_input_valid) {
            return remote_prediction_reset(client, tick, sim_step, state, true);
        }
        if (idle > UINT32_MAX) {
            return remote_prediction_reset(client, tick, sim_step, state, true);
        }
        insertion_error = remote_prediction_insert(
            client, 0u, (u32)idle, confirmed + 1u, client->predict_confirmed_input);
        if (insertion_error != BREAK_PREDICTION_OK) {
            return remote_prediction_reset(client, tick, sim_step, state, true);
        }
    }
    reconciled = break_prediction_reconcile(client->predictor, sim_step, state, &report);
    if (reconciled != BREAK_PREDICTION_OK) {
        return remote_prediction_reset(client, tick, sim_step, state, true);
    }
    if (tick == confirmed + 1u) {
        memcpy(client->predict_confirmed_input, consumed_input,
               sizeof(client->predict_confirmed_input));
        client->predict_confirmed_input_valid = true;
    }
    client->predict_confirmed_input_tick = tick;
    client->predict_confirmed_step = sim_step;
    client->stats.predict_idle_steps += idle;
    client->stats.predict_reconciles++;
    client->stats.predict_corrections += report.mispredicted ? 1u : 0u;
    client->stats.predict_replayed += report.replayed;
    if (aligned) {
        client->stats.predict_aligned++;
        client->stats.predict_aligned_mispredicted += report.mispredicted ? 1u : 0u;
    }
    if (break_prediction_pending_count(client->predictor) == 0u &&
        memcmp(break_prediction_predicted_state(client->predictor), state,
               CORE_APP_CHARACTER_PREDICTION_STATE_BYTES) == 0) {
        client->stats.predict_converged++;
    }
    return remote_predict_present(client);
}

#ifdef CORE_APP_REMOTE_TESTING
static bool remote_prediction_view_self_step(void *user, u64 sim_step,
                                             const void *state, const void *input,
                                             void *out_state) {
    (void)user;
    (void)sim_step;
    (void)input;
    if (!state || !out_state) return false;
    memcpy(out_state, state, CORE_APP_CHARACTER_PREDICTION_STATE_BYTES);
    return true;
}

static bool remote_prediction_view_self_check(bool condition, const char *name) {
    if (!condition) fprintf(stderr, "prediction view self-test: %s failed\n", name);
    return condition;
}

static bool remote_prediction_view_self_position(World *world, Entity entity,
                                                 f32 expected_x, f32 expected_y,
                                                 f32 expected_z) {
    const f32 *x = (const f32 *)world_get_component(world, entity, 13u);
    const f32 *y = (const f32 *)world_get_component(world, entity, 14u);
    const f32 *z = (const f32 *)world_get_component(world, entity, 15u);
    return x && y && z && *x == expected_x && *y == expected_y && *z == expected_z;
}

static bool remote_prediction_view_self_set_position(World *world, Entity entity,
                                                     f32 x_value, f32 y_value,
                                                     f32 z_value) {
    f32 *x = (f32 *)world_get_component(world, entity, 13u);
    f32 *y = (f32 *)world_get_component(world, entity, 14u);
    f32 *z = (f32 *)world_get_component(world, entity, 15u);
    if (!x || !y || !z) return false;
    *x = x_value;
    *y = y_value;
    *z = z_value;
    return true;
}

static bool remote_prediction_view_self_component(World *world, Entity entity,
                                                  u32 component, const void *expected,
                                                  usize size) {
    const void *actual = world_get_component(world, entity, component);
    return actual && memcmp(actual, expected, size) == 0;
}

static bool remote_prediction_view_self_trace(FILE *trace, const char *expected) {
    char actual[4096];
    usize size;
    if (!trace || fflush(trace) != 0 || fseek(trace, 0, SEEK_SET) != 0) return false;
    size = fread(actual, 1u, sizeof(actual) - 1u, trace);
    actual[size] = '\0';
    return ferror(trace) == 0 && feof(trace) != 0 && strcmp(actual, expected) == 0;
}

static bool remote_prediction_view_self_slot(World *world, Entity entity, u64 identity,
                                             f32 x, f32 y, f32 z, u32 flags) {
    u32 *live;
    u64 *slot_identity;
    u32 *slot_flags;
    if (!world_add_component(world, entity, 9u) ||
        !world_add_component(world, entity, 10u) ||
        !world_add_component(world, entity, 13u) ||
        !world_add_component(world, entity, 14u) ||
        !world_add_component(world, entity, 15u) ||
        !world_add_component(world, entity, 16u)) {
        return false;
    }
    live = (u32 *)world_get_component(world, entity, 9u);
    slot_identity = (u64 *)world_get_component(world, entity, 10u);
    slot_flags = (u32 *)world_get_component(world, entity, 16u);
    if (!live || !slot_identity || !slot_flags) return false;
    *live = 1u;
    *slot_identity = identity;
    *slot_flags = flags;
    return remote_prediction_view_self_set_position(world, entity, x, y, z);
}

bool core_app_remote_prediction_view_self_test(void) {
    CoreAppRemoteClient *client = (CoreAppRemoteClient *)calloc(1u, sizeof(*client));
    BreakWorldSnapshot *before = NULL;
    BreakWorldSnapshot *after = NULL;
    World *staging = NULL;
    FILE *trace = NULL;
    BreakPredictionConfig predictor_config;
    CoreAppCharacterPredictionState initial;
    BreakWorldSession *session;
    BreakComponentSchemaRegistry *schemas;
    u8 encoded[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    const Entity own = {3u, 1u};
    const Entity other = {4u, 1u};
    u64 identity = 0u;
    u64 snapshot_id = 0u;
    u64 snapshot_tick = 0u;
    u64 snapshot_schema_hash = 0u;
    usize snapshot_entity_count = 0u;
    bool ok = false;
    if (!client) return false;
    client->config.level_users = true;
    memcpy(client->config.key_id, "coreapp1", 8u);
    for (u32 i = 0u; i < 8u; ++i) identity |= (u64)client->config.key_id[i] << (8u * i);
    if (!remote_prediction_view_self_check(
            remote_world_initialize(client, 1u) == BREAK_RUNTIME_OK, "initialize")) {
        goto cleanup;
    }
    session = client->world_session;
    schemas = client->world_schemas;
    for (u32 i = 1u; i <= 4u; ++i) {
        const Entity created = world_create_entity(client->presentation_world);
        if (!remote_prediction_view_self_check(created.index == i && created.generation == 1u,
                                               "create_entities")) {
            goto cleanup;
        }
    }
    if (!remote_prediction_view_self_check(
            remote_prediction_view_self_slot(client->presentation_world, own, identity,
                                             1.0f, 2.0f, 3.0f, 7u) &&
                remote_prediction_view_self_slot(client->presentation_world, other,
                                                 identity ^ 1u, 4.0f, 5.0f, 6.0f, 11u),
            "populate_slots")) {
        goto cleanup;
    }
    if (!remote_prediction_view_self_check(
            core_app_remote_prediction_world(client) == core_app_remote_world(client) &&
                core_app_remote_prediction_world(client) == client->presentation_world,
            "authoritative_fallback_before_prediction")) {
        goto cleanup;
    }
    if (!remote_prediction_view_self_check(
            remote_prediction_refresh(client) == BREAK_RUNTIME_OK, "initial_refresh")) {
        goto cleanup;
    }
    before = break_world_snapshot_build(client->presentation_world, client->world_schemas, 99u);
    if (!remote_prediction_view_self_check(before != NULL, "authoritative_snapshot")) {
        goto cleanup;
    }
    snapshot_id = break_world_snapshot_id(before);
    snapshot_tick = break_world_snapshot_tick(before);
    snapshot_schema_hash = break_world_snapshot_schema_hash(before);
    snapshot_entity_count = break_world_snapshot_entity_count(before);
    memset(&initial, 0, sizeof(initial));
    initial.character.position = (Vec3){{7.0f, 8.0f, 9.0f}};
    initial.character.radius = 1.0f;
    initial.character.height = 2.0f;
    initial.character.ground_body.index = UINT32_MAX;
    if (!remote_prediction_view_self_check(
            core_app_character_prediction_encode(&initial, encoded, sizeof(encoded)),
            "encode_initial_prediction")) {
        goto cleanup;
    }
    memset(&predictor_config, 0, sizeof(predictor_config));
    predictor_config.state_size = CORE_APP_CHARACTER_PREDICTION_STATE_BYTES;
    predictor_config.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    predictor_config.capacity = 64u;
    predictor_config.step_tick = remote_prediction_view_self_step;
    predictor_config.initial_tick = 99u;
    predictor_config.initial_state = encoded;
    if (!remote_prediction_view_self_check(
            break_prediction_create(&predictor_config, &client->predictor) == BREAK_PREDICTION_OK,
            "create_predictor")) {
        goto cleanup;
    }
    if (!remote_prediction_view_self_check(
            remote_predict_present(client) == BREAK_RUNTIME_OK, "project_prediction")) {
        goto cleanup;
    }
    after = break_world_snapshot_build(client->presentation_world, client->world_schemas, 99u);
    if (!remote_prediction_view_self_check(
            after && break_world_snapshot_id(after) == snapshot_id &&
                break_world_snapshot_tick(after) == snapshot_tick &&
                break_world_snapshot_schema_hash(after) == snapshot_schema_hash &&
                break_world_snapshot_entity_count(after) == snapshot_entity_count,
            "authoritative_snapshot_invariance")) {
        goto cleanup;
    }
    break_world_snapshot_release(after);
    after = NULL;
    break_world_snapshot_release(before);
    before = NULL;
    if (!remote_prediction_view_self_check(
            client->prediction_state_valid && client->stats.predict_valid == 1u &&
                client->stats.predict_x == 7.0f &&
                memcmp(&client->prediction_state, &initial, sizeof(initial)) == 0 &&
                core_app_remote_prediction_world(client) == client->prediction_world &&
                client->prediction_world != client->presentation_world &&
                remote_prediction_view_self_position(client->prediction_world, own,
                                                     7.0f, 8.0f, 9.0f),
            "predicted_local_position")) {
        goto cleanup;
    }
    if (!remote_prediction_view_self_check(
            remote_prediction_view_self_component(client->prediction_world, own, 9u,
                                                  &(u32){1u}, sizeof(u32)) &&
                remote_prediction_view_self_component(client->prediction_world, own, 10u,
                                                      &identity, sizeof(identity)) &&
                remote_prediction_view_self_component(client->prediction_world, own, 16u,
                                                      &(u32){7u}, sizeof(u32)) &&
                remote_prediction_view_self_position(client->prediction_world, other,
                                                     4.0f, 5.0f, 6.0f) &&
                remote_prediction_view_self_component(client->prediction_world, other, 10u,
                                                      &(u64){identity ^ 1u}, sizeof(u64)) &&
                remote_prediction_view_self_component(client->prediction_world, other, 16u,
                                                      &(u32){11u}, sizeof(u32)),
            "prediction_preserves_non_position_components")) {
        goto cleanup;
    }
    if (!remote_prediction_view_self_check(
            remote_prediction_view_self_position(client->presentation_world, own,
                                                 1.0f, 2.0f, 3.0f) &&
                remote_prediction_view_self_position(client->presentation_world, other,
                                                     4.0f, 5.0f, 6.0f) &&
                client->world_session == session && client->world_schemas == schemas &&
                client->accepted_level == 1u &&
                break_world_entity_count(client->prediction_world) ==
                    break_world_entity_count(client->presentation_world),
            "authoritative_world_and_session_invariance")) {
        goto cleanup;
    }
    trace = tmpfile();
    if (!remote_prediction_view_self_check(trace != NULL, "projection_trace_open")) {
        goto cleanup;
    }
    client->trace = trace;
    client->prediction_state.character.position = (Vec3){{17.0f, 18.0f, 19.0f}};
    if (!remote_prediction_view_self_check(
            remote_prediction_project(client) == BREAK_RUNTIME_OK,
            "first_successive_projection")) {
        goto cleanup;
    }
    client->prediction_state.character.position = (Vec3){{27.0f, 28.0f, 29.0f}};
    if (!remote_prediction_view_self_check(
            remote_prediction_project(client) == BREAK_RUNTIME_OK &&
                remote_prediction_project(client) == BREAK_RUNTIME_OK,
            "second_successive_projection_and_duplicate_suppression")) {
        goto cleanup;
    }
    client->trace = NULL;
    if (!remote_prediction_view_self_check(
            remote_prediction_view_self_trace(
                trace,
                "COREAPPTRACE version=1 event=network_client_prediction_present entity=3"
                " predicted=17,18,19 authoritative=1,2,3\n"
                "COREAPPTRACE version=1 event=network_client_prediction_present entity=3"
                " predicted=27,28,29 authoritative=1,2,3\n") &&
                remote_prediction_view_self_position(client->presentation_world, own,
                                                     1.0f, 2.0f, 3.0f),
            "successive_projection_trace")) {
        goto cleanup;
    }
    client->prediction_state.character.position = (Vec3){{7.0f, 8.0f, 9.0f}};
    if (!remote_prediction_view_self_check(
            remote_prediction_project(client) == BREAK_RUNTIME_OK,
            "restore_prediction_after_trace")) {
        goto cleanup;
    }
    (void)fclose(trace);
    trace = NULL;
    staging = world_clone_deep(client->presentation_world);
    if (!remote_prediction_view_self_check(
            staging && remote_prediction_view_self_set_position(staging, own,
                                                                100.0f, 101.0f, 102.0f) &&
                remote_prediction_view_self_set_position(staging, other, 200.0f, 5.0f, 6.0f),
            "stage_authoritative_commit")) {
        goto cleanup;
    }
    if (!remote_prediction_view_self_check(
            world_replace_contents(client->presentation_world, staging),
            "authoritative_commit")) {
        goto cleanup;
    }
    staging = NULL;
    trace = tmpfile();
    if (!remote_prediction_view_self_check(trace != NULL, "refresh_trace_open")) {
        goto cleanup;
    }
    client->trace = trace;
    if (!remote_prediction_view_self_check(
            remote_prediction_refresh(client) == BREAK_RUNTIME_OK, "refresh_prediction_view")) {
        goto cleanup;
    }
    if (!remote_prediction_view_self_check(
            remote_prediction_view_self_position(client->prediction_world, own,
                                                 7.0f, 8.0f, 9.0f),
            "refresh_local_prediction")) {
        goto cleanup;
    }
    if (!remote_prediction_view_self_check(
            remote_prediction_view_self_position(client->prediction_world, other,
                                                 200.0f, 5.0f, 6.0f) &&
                remote_prediction_view_self_component(client->prediction_world, own, 16u,
                                                      &(u32){7u}, sizeof(u32)) &&
                remote_prediction_view_self_component(client->prediction_world, own, 10u,
                                                      &identity, sizeof(identity)) &&
                remote_prediction_view_self_position(client->presentation_world, own,
                                                     100.0f, 101.0f, 102.0f) &&
                remote_prediction_view_self_position(client->presentation_world, other,
                                                     200.0f, 5.0f, 6.0f),
            "refresh_preserves_authoritative_and_other_slots")) {
        goto cleanup;
    }
    if (!remote_prediction_view_self_check(
            remote_prediction_refresh(client) == BREAK_RUNTIME_OK &&
                remote_prediction_view_self_position(client->prediction_world, own,
                                                     7.0f, 8.0f, 9.0f) &&
                remote_prediction_view_self_position(client->presentation_world, own,
                                                     100.0f, 101.0f, 102.0f),
            "identical_authoritative_refresh")) {
        goto cleanup;
    }
    staging = world_clone_deep(client->presentation_world);
    if (!remote_prediction_view_self_check(
            staging && remote_prediction_view_self_set_position(staging, own,
                                                                110.0f, 111.0f, 112.0f),
            "stage_authoritative_only_change")) {
        goto cleanup;
    }
    if (!remote_prediction_view_self_check(
            world_replace_contents(client->presentation_world, staging),
            "authoritative_only_commit")) {
        goto cleanup;
    }
    staging = NULL;
    if (!remote_prediction_view_self_check(
            remote_prediction_refresh(client) == BREAK_RUNTIME_OK &&
                remote_prediction_view_self_position(client->prediction_world, own,
                                                     7.0f, 8.0f, 9.0f) &&
                remote_prediction_view_self_position(client->presentation_world, own,
                                                     110.0f, 111.0f, 112.0f) &&
                remote_prediction_view_self_position(client->prediction_world, other,
                                                     200.0f, 5.0f, 6.0f),
            "authoritative_only_refresh")) {
        goto cleanup;
    }
    client->prediction_state.character.position = (Vec3){{110.0f, 111.0f, 112.0f}};
    if (!remote_prediction_view_self_check(
            remote_prediction_project(client) == BREAK_RUNTIME_OK &&
                remote_prediction_view_self_position(client->prediction_world, own,
                                                     110.0f, 111.0f, 112.0f),
            "equal_prediction_projection")) {
        goto cleanup;
    }
    client->prediction_state.character.position = (Vec3){{7.0f, 8.0f, 9.0f}};
    if (!remote_prediction_view_self_check(
            remote_prediction_project(client) == BREAK_RUNTIME_OK &&
                remote_prediction_view_self_position(client->prediction_world, own,
                                                     7.0f, 8.0f, 9.0f),
            "redivergent_prediction_projection")) {
        goto cleanup;
    }
    client->trace = NULL;
    if (!remote_prediction_view_self_check(
            remote_prediction_view_self_trace(
                trace,
                "COREAPPTRACE version=1 event=network_client_prediction_present entity=3"
                " predicted=7,8,9 authoritative=100,101,102\n"
                "COREAPPTRACE version=1 event=network_client_prediction_present entity=3"
                " predicted=7,8,9 authoritative=110,111,112\n"
                "COREAPPTRACE version=1 event=network_client_prediction_present entity=3"
                " predicted=7,8,9 authoritative=110,111,112\n"),
            "refresh_tuple_trace")) {
        goto cleanup;
    }
    world_remove_component(client->presentation_world, own, 10u);
    client->prediction_state.character.position = (Vec3){{30.0f, 40.0f, 50.0f}};
    if (!remote_prediction_view_self_check(
            remote_prediction_project(client) == BREAK_RUNTIME_OK &&
                core_app_remote_prediction_world(client) == client->presentation_world &&
                remote_prediction_view_self_position(client->prediction_world, other,
                                                     200.0f, 5.0f, 6.0f),
            "missing_identity_fallback")) {
        goto cleanup;
    }
    {
        u64 *restored = (u64 *)world_add_component(client->presentation_world, own, 10u);
        if (!remote_prediction_view_self_check(restored != NULL, "restore_identity")) {
            goto cleanup;
        }
        *restored = identity;
    }
    if (!remote_prediction_view_self_check(
            remote_prediction_project(client) == BREAK_RUNTIME_OK &&
                core_app_remote_prediction_world(client) == client->prediction_world &&
                remote_prediction_view_self_position(client->prediction_world, own,
                                                     30.0f, 40.0f, 50.0f) &&
                remote_prediction_view_self_position(client->prediction_world, other,
                                                     200.0f, 5.0f, 6.0f),
            "missing_identity_recovery")) {
        goto cleanup;
    }
    {
        u64 *other_identity = (u64 *)world_get_component(client->presentation_world, other, 10u);
        if (!remote_prediction_view_self_check(other_identity != NULL, "ambiguous_identity_setup")) {
            goto cleanup;
        }
        *other_identity = identity;
        client->prediction_state.character.position = (Vec3){{60.0f, 70.0f, 80.0f}};
        if (!remote_prediction_view_self_check(
                remote_prediction_project(client) == BREAK_RUNTIME_OK &&
                    core_app_remote_prediction_world(client) == client->presentation_world &&
                    remote_prediction_view_self_position(client->prediction_world, other,
                                                         200.0f, 5.0f, 6.0f),
                "ambiguous_identity_fallback")) {
            goto cleanup;
        }
        *other_identity = identity ^ 1u;
    }
    if (!remote_prediction_view_self_check(
            remote_prediction_project(client) == BREAK_RUNTIME_OK &&
                core_app_remote_prediction_world(client) == client->prediction_world &&
                remote_prediction_view_self_position(client->prediction_world, own,
                                                     60.0f, 70.0f, 80.0f) &&
                remote_prediction_view_self_position(client->prediction_world, other,
                                                     200.0f, 5.0f, 6.0f),
            "ambiguous_identity_recovery")) {
        goto cleanup;
    }
    client->prediction_state_valid = false;
    if (!remote_prediction_view_self_check(
            core_app_remote_prediction_world(client) == client->presentation_world,
            "invalid_saved_prediction_fallback")) {
        goto cleanup;
    }
    break_prediction_destroy(client->predictor);
    client->predictor = NULL;
    if (!remote_prediction_view_self_check(
            core_app_remote_prediction_world(client) == client->presentation_world,
            "predictor_teardown_fallback")) {
        goto cleanup;
    }
    ok = true;

cleanup:
    client->trace = NULL;
    if (trace) fclose(trace);
    break_world_snapshot_release(after);
    break_world_snapshot_release(before);
    world_destroy(staging);
    core_app_remote_destroy(client);
    return ok;
}

typedef struct RemotePredictionContextSelfTest {
    CoreAppRemoteClient *client;
    u64 steps[4];
    u64 contexts[4];
    u8 inputs[4];
    u32 calls;
    bool fail;
} RemotePredictionContextSelfTest;

static bool remote_prediction_context_self_step(void *user, u64 sim_step,
                                                const void *state, const void *input,
                                                void *out_state) {
    RemotePredictionContextSelfTest *test = (RemotePredictionContextSelfTest *)user;
    const usize slot = (usize)(sim_step % CORE_APP_REMOTE_PREDICTION_CAPACITY);
    if (test->fail) return false;
    if (test->calls == 4u) return false;
    test->steps[test->calls] = sim_step;
    test->contexts[test->calls] = test->client->predict_context_ticks[slot];
    test->inputs[test->calls] = ((const u8 *)input)[0];
    test->calls++;
    if (test->client->predict_context_steps[slot] != sim_step) return false;
    memcpy(out_state, state, CORE_APP_CHARACTER_PREDICTION_STATE_BYTES);
    ((u8 *)out_state)[0] = (u8)(((const u8 *)state)[0] + ((const u8 *)input)[0]);
    return true;
}

static bool remote_prediction_first_pending_self_test(void) {
    CoreAppRemoteClient client;
    RemotePredictionContextSelfTest test;
    BreakPredictionConfig config;
    u8 initial[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES] = {0};
    u8 accepted[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES] = {0};
    u8 expected[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES] = {0};
    u8 repeated[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
    u8 skipped[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
    u8 next[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
    const void *pending_input = NULL;
    const u8 *predicted_state;
    const u8 *confirmed_state;
    u64 pending_tick = 0u;
    BreakPredictionResult pending_result;
    BreakRuntimeError result;
    bool ok;
    memset(&client, 0, sizeof(client));
    memset(&test, 0, sizeof(test));
    test.client = &client;
    client.test_prediction_step = remote_prediction_context_self_step;
    client.test_prediction_user = &test;
    initial[0] = 10u;
    accepted[0] = 40u;
    expected[0] = 43u;
    repeated[0] = 1u;
    skipped[0] = 2u;
    next[0] = 3u;
    client.predict_confirmed_input_tick = 1u;
    client.predict_confirmed_step = 7u;
    memcpy(client.predict_confirmed_input, repeated, sizeof(repeated));
    client.predict_confirmed_input_valid = true;
    client.move_first_tick = 2u;
    client.move_pending = 2u;
    memcpy(client.move_inputs[0], skipped, sizeof(skipped));
    memcpy(client.move_inputs[1], next, sizeof(next));
    memset(&config, 0, sizeof(config));
    config.state_size = CORE_APP_CHARACTER_PREDICTION_STATE_BYTES;
    config.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    config.capacity = CORE_APP_REMOTE_PREDICTION_CAPACITY;
    config.step_tick = remote_prediction_context_self_step;
    config.user = &test;
    config.initial_tick = 7u;
    config.initial_state = initial;
    if (break_prediction_create(&config, &client.predictor) != BREAK_PREDICTION_OK) {
        return false;
    }
    test.fail = true;
    if (remote_prediction_apply(&client, 2u, skipped) != BREAK_PREDICTION_FAILED) {
        break_prediction_destroy(client.predictor);
        return false;
    }
    test.fail = false;
    if (remote_prediction_apply(&client, 3u, next) != BREAK_PREDICTION_OK ||
        test.calls != 1u || test.steps[0] != 8u || test.contexts[0] != 4u ||
        test.inputs[0] != 3u) {
        break_prediction_destroy(client.predictor);
        return false;
    }
    test.calls = 0u;
    memset(test.steps, 0, sizeof(test.steps));
    memset(test.contexts, 0, sizeof(test.contexts));
    memset(test.inputs, 0, sizeof(test.inputs));
    result = remote_predict_snapshot(&client, 2u, 8u, accepted);
    pending_result = break_prediction_pending_input(client.predictor, 0u, &pending_tick,
                                                    &pending_input);
    predicted_state = (const u8 *)break_prediction_predicted_state(client.predictor);
    confirmed_state = (const u8 *)break_prediction_confirmed_state(client.predictor);
    ok = result == BREAK_RUNTIME_OK && test.calls == 1u && test.steps[0] == 9u &&
         test.contexts[0] == 4u && test.inputs[0] == 3u &&
         pending_result == BREAK_PREDICTION_OK && pending_tick == 9u && pending_input &&
         memcmp(pending_input, next, sizeof(next)) == 0 && predicted_state && confirmed_state &&
         memcmp(predicted_state, expected, sizeof(expected)) == 0 &&
         memcmp(confirmed_state, accepted, sizeof(accepted)) == 0 &&
         break_prediction_predicted_tick(client.predictor) == 9u &&
         break_prediction_confirmed_tick(client.predictor) == 8u &&
         break_prediction_pending_count(client.predictor) == 1u &&
         client.predict_confirmed_input_tick == 2u && client.predict_confirmed_step == 8u &&
         client.predict_confirmed_input_valid &&
         memcmp(client.predict_confirmed_input, skipped, sizeof(skipped)) == 0 &&
         client.stats.predict_reconciles == 0u && client.stats.predict_corrections == 0u &&
         client.stats.predict_replayed == 0u && client.stats.predict_converged == 0u &&
         client.stats.predict_idle_steps == 0u && client.stats.predict_failures == 0u &&
         client.stats.predict_timing_resyncs == 1u;
    if (!ok) {
        fprintf(stderr,
                "first-pending self-test: result=%d calls=%u step=%llu context=%llu input=%u "
                "pending=%u pending_result=%d pending_tick=%llu predicted_tick=%llu "
                "confirmed=(%llu,%llu) reconciles=%llu corrections=%llu converged=%llu "
                "timing_resyncs=%llu\n",
                (int)result, test.calls, (unsigned long long)test.steps[0],
                (unsigned long long)test.contexts[0], (unsigned)test.inputs[0],
                break_prediction_pending_count(client.predictor), (int)pending_result,
                (unsigned long long)pending_tick,
                (unsigned long long)break_prediction_predicted_tick(client.predictor),
                (unsigned long long)client.predict_confirmed_input_tick,
                (unsigned long long)client.predict_confirmed_step,
                (unsigned long long)client.stats.predict_reconciles,
                (unsigned long long)client.stats.predict_corrections,
                (unsigned long long)client.stats.predict_converged,
                (unsigned long long)client.stats.predict_timing_resyncs);
    }
    break_prediction_destroy(client.predictor);
    return ok;
}

bool core_app_remote_prediction_context_self_test(void) {
    CoreAppRemoteClient client;
    RemotePredictionContextSelfTest test;
    BreakPredictionConfig config;
    u8 initial[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES] = {0};
    u8 accepted[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES] = {0};
    u8 repeated[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
    u8 real[CORE_APP_PREDICTION_INPUT_BYTES] = {0};
    u64 backup_steps[CORE_APP_REMOTE_PREDICTION_CAPACITY];
    u64 backup_ticks[CORE_APP_REMOTE_PREDICTION_CAPACITY];
    BreakPredictionResult insertion_result;
    BreakRuntimeError result;
    bool rollback_ok;
    bool ok;
    memset(&client, 0, sizeof(client));
    memset(&test, 0, sizeof(test));
    test.client = &client;
    initial[0] = 10u;
    accepted[0] = 13u;
    repeated[0] = 1u;
    real[0] = 2u;
    client.predict_confirmed_input_tick = 1u;
    client.predict_confirmed_step = 7u;
    memcpy(client.predict_confirmed_input, repeated, sizeof(repeated));
    client.predict_confirmed_input_valid = true;
    client.move_first_tick = 2u;
    client.move_pending = 1u;
    memcpy(client.move_inputs[0], real, sizeof(real));
    if (remote_prediction_insert(NULL, 0u, 1u, 2u, repeated) != BREAK_PREDICTION_INVALID ||
        remote_prediction_insert(&client, 0u, 1u, 2u, repeated) != BREAK_PREDICTION_INVALID) {
        return false;
    }
    memset(&config, 0, sizeof(config));
    config.state_size = CORE_APP_CHARACTER_PREDICTION_STATE_BYTES;
    config.input_size = CORE_APP_PREDICTION_INPUT_BYTES;
    config.capacity = CORE_APP_REMOTE_PREDICTION_CAPACITY;
    config.step_tick = remote_prediction_context_self_step;
    config.user = &test;
    config.initial_tick = 7u;
    config.initial_state = initial;
    if (break_prediction_create(&config, &client.predictor) != BREAK_PREDICTION_OK) {
        return false;
    }
    if (remote_prediction_apply(&client, 2u, real) != BREAK_PREDICTION_OK) {
        break_prediction_destroy(client.predictor);
        return false;
    }
    test.calls = 0u;
    result = remote_predict_snapshot(&client, 2u, 9u, accepted);
    ok = result == BREAK_RUNTIME_OK && test.calls == 2u && test.steps[0] == 8u &&
         test.contexts[0] == 2u && test.steps[1] == 9u && test.contexts[1] == 3u &&
         memcmp(break_prediction_predicted_state(client.predictor), accepted,
                sizeof(accepted)) == 0 &&
         break_prediction_pending_count(client.predictor) == 0u &&
         client.predict_confirmed_input_tick == 2u && client.predict_confirmed_step == 9u &&
         client.stats.predict_reconciles == 1u && client.stats.predict_corrections == 0u &&
         client.stats.predict_replayed == 0u && client.stats.predict_converged == 1u &&
         client.stats.predict_idle_steps == 1u && client.stats.predict_failures == 0u &&
         client.stats.predict_timing_resyncs == 0u;
    memcpy(backup_steps, client.predict_context_steps, sizeof(backup_steps));
    memcpy(backup_ticks, client.predict_context_ticks, sizeof(backup_ticks));
    test.fail = true;
    test.calls = 0u;
    insertion_result = remote_prediction_insert(&client, 0u, 1u, 2u, repeated);
    rollback_ok = insertion_result == BREAK_PREDICTION_FAILED &&
                  memcmp(client.predict_context_steps, backup_steps, sizeof(backup_steps)) == 0 &&
                  memcmp(client.predict_context_ticks, backup_ticks, sizeof(backup_ticks)) == 0 &&
                  break_prediction_pending_count(client.predictor) == 0u &&
                  memcmp(break_prediction_predicted_state(client.predictor), accepted,
                         sizeof(accepted)) == 0;
    test.fail = false;
    test.calls = 0u;
    insertion_result = remote_prediction_insert(&client, 0u, 1u, 2u, repeated);
    rollback_ok = rollback_ok && insertion_result == BREAK_PREDICTION_OK && test.calls == 1u &&
                  test.steps[0] == 10u && test.contexts[0] == 2u &&
                  break_prediction_pending_count(client.predictor) == 1u &&
                  ((const u8 *)break_prediction_predicted_state(client.predictor))[0] == 14u;
    ok = rollback_ok && ok;
    break_prediction_destroy(client.predictor);
    return remote_prediction_first_pending_self_test() && ok;
}
#endif

/* A BRPS snapshot names the last input tick the server applied and carries
 * the character state after it: drop the pending inputs up to that tick and
 * keep the newest state. A tick above the last one produced or a state that
 * does not decode is a protocol error. An older snapshot only counts. */
static BreakRuntimeError remote_move_snapshot(CoreAppRemoteClient *client,
                                              const BreakNetEnvelope *envelope) {
    BreakPredictionSnapshot snapshot;
    CoreAppCharacterPredictionState character;
    BreakRuntimeError result;
    bool matched = false;
    u64 drop;
    if (!client->config.level_users) return BREAK_RUNTIME_OK;
    if (envelope->protocol_version != BREAK_PREDICTION_WIRE_VERSION ||
        break_prediction_wire_decode_snapshot((const u8 *)envelope->payload,
                                              envelope->payload_size,
                                              CORE_APP_CHARACTER_PREDICTION_STATE_BYTES,
                                              &snapshot) != BREAK_PREDICTION_OK ||
        snapshot.tick > client->stats.move_last_tick ||
        !core_app_character_prediction_decode(snapshot.state, snapshot.state_size,
                                              &character)) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_INVALID;
    }
    client->stats.move_snapshots++;
    if (snapshot.tick >= client->stats.move_acked_tick) {
        client->stats.move_acked_tick = snapshot.tick;
        client->stats.move_character_valid = 1u;
        client->stats.move_character_x = character.character.position.e[0];
        client->stats.move_character_y = character.character.position.e[1];
        client->stats.move_character_z = character.character.position.e[2];
        result = remote_move_match_context(client, snapshot.tick,
                                           character.collision_context_fingerprint, &matched);
        if (result != BREAK_RUNTIME_OK) return result;
        if (matched) {
            result = remote_predict_snapshot(client, snapshot.tick, snapshot.sim_step,
                                             snapshot.state);
            if (result != BREAK_RUNTIME_OK) return result;
        }
    }
    if (client->move_pending == 0u || snapshot.tick < client->move_first_tick) {
        return BREAK_RUNTIME_OK;
    }
    drop = snapshot.tick - client->move_first_tick + 1u;
    if (drop > client->move_pending) drop = client->move_pending;
    memmove(client->move_inputs, client->move_inputs + drop,
            (client->move_pending - (u32)drop) * sizeof(client->move_inputs[0]));
    client->move_pending -= (u32)drop;
    client->move_first_tick += drop;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_read_packet(CoreAppRemoteClient *client,
                                            u64 deadline, bool handshake) {
    u8 bytes[4096];
    usize received = 0u;
    bool terminal = false;
    SnowStatus status;
    BreakRuntimeError result = remote_wait_for(client->socket, client->poller, false,
                                               remote_remaining_ms(deadline), &terminal,
                                               &client->poller_events);
    if (result != BREAK_RUNTIME_OK) return result;
    status = SnowSocketRecv(client->socket, bytes, sizeof(bytes), 0, &received);
    if (status == SNOW_ERR_AGAIN) return BREAK_RUNTIME_OK;
    if (status != SNOW_OK) {
        return status == SNOW_ERR_IO && terminal ? BREAK_RUNTIME_CLOSED
                                                 : BREAK_RUNTIME_FAILED;
    }
    if (received == 0u) return BREAK_RUNTIME_CLOSED;
    if (handshake) {
        return SnowSslDoHandshake(client->tls, client->tls_out, bytes, received) == 0
                   ? BREAK_RUNTIME_OK
                   : BREAK_RUNTIME_FAILED;
    }
    {
        int tls_result = SnowSslRead(client->tls, bytes, received, client->plain);
        if (tls_result != 0) {
            if (SnowNetworkBufferLength(client->plain) == 0u && terminal) {
                return BREAK_RUNTIME_CLOSED;
            }
            if (SnowNetworkBufferLength(client->plain) == 0u) {
                received = 0u;
                status = SnowSocketRecv(client->socket, bytes, sizeof(bytes), 0, &received);
                if (status == SNOW_OK && received == 0u) return BREAK_RUNTIME_CLOSED;
            }
            return BREAK_RUNTIME_FAILED;
        }
        SnowNetworkBufferClear(SnowSslRecvBuffer(client->tls));
        return BREAK_RUNTIME_OK;
    }
}

static BreakRuntimeError remote_pop_frame(CoreAppRemoteClient *client,
                                          BreakNetEnvelope *envelope, bool *available) {
    usize have = SnowNetworkBufferLength(client->plain);
    usize copied = 0u;
    u32 body;
    usize need;
    *available = false;
    if (have < BREAK_NET_ENVELOPE_HEADER_SIZE) return BREAK_RUNTIME_OK;
    if (SnowNetworkBufferGetHeader(client->plain, BREAK_NET_ENVELOPE_HEADER_SIZE,
                                   client->frame, sizeof(client->frame), &copied) != SNOW_OK ||
        copied != BREAK_NET_ENVELOPE_HEADER_SIZE) {
        return BREAK_RUNTIME_INVALID;
    }
    body = (u32)client->frame[14] | ((u32)client->frame[15] << 8u) |
           ((u32)client->frame[16] << 16u) | ((u32)client->frame[17] << 24u);
    if (body > BREAK_NET_ENVELOPE_MAX_BODY_SIZE) return BREAK_RUNTIME_INVALID;
    need = BREAK_NET_ENVELOPE_HEADER_SIZE + (usize)body;
    if (have < need) return BREAK_RUNTIME_OK;
    if (SnowNetworkBufferGetHeader(client->plain, need, client->frame,
                                   sizeof(client->frame), &copied) != SNOW_OK ||
        copied != need || SnowNetworkBufferMoveHeader(client->plain, need) != SNOW_OK) {
        return BREAK_RUNTIME_INVALID;
    }
    if (break_net_envelope_decode_with_context(&client->decode_context, client->frame,
                                               need, envelope) != BREAK_NET_ENVELOPE_OK) {
        return BREAK_RUNTIME_INVALID;
    }
    *available = true;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_read_frame(CoreAppRemoteClient *client,
                                           BreakNetEnvelope *envelope, u64 deadline) {
    for (;;) {
        bool available = false;
        BreakRuntimeError result = remote_pop_frame(client, envelope, &available);
        if (result != BREAK_RUNTIME_OK || available) return result;
        if (remote_remaining_ms(deadline) == 0) return BREAK_RUNTIME_TIMEOUT;
        result = remote_read_packet(client, deadline, false);
        if (result == BREAK_RUNTIME_CLOSED && SnowNetworkBufferLength(client->plain) != 0u) {
            return BREAK_RUNTIME_INVALID;
        }
        if (result != BREAK_RUNTIME_OK) return result;
    }
}

static BreakRuntimeError remote_tls_handshake(CoreAppRemoteClient *client) {
    SnowSslCtxOpts options;
    u64 deadline = remote_deadline(client->config.io_timeout_ms);
    memset(&options, 0, sizeof(options));
    options.ca_file = client->config.ca_file;
    options.cert_file = client->config.cert_file;
    options.key_file = client->config.key_file;
    options.verify_peer = true;
    client->tls_context = SnowSslCtxNew(&options, NULL);
    client->tls = client->tls_context ? SnowSslNew(client->tls_context) : NULL;
    if (!client->tls || SnowSslInit(client->tls, false) != SNOW_OK ||
        SnowNetworkBufferCreate(&client->plain) != SNOW_OK ||
        SnowNetworkBufferCreate(&client->tls_out) != SNOW_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    if (SnowSslDoHandshake(client->tls, client->tls_out, NULL, 0u) != 0) {
        return BREAK_RUNTIME_FAILED;
    }
    for (;;) {
        BreakRuntimeError result = remote_flush(client, client->tls_out, deadline);
        if (result != BREAK_RUNTIME_OK) return result;
        if (SnowSslIsHandshaked(client->tls)) {
            if (SnowSslRead(client->tls, NULL, 0u, client->plain) != 0) {
                return BREAK_RUNTIME_FAILED;
            }
            SnowNetworkBufferClear(SnowSslRecvBuffer(client->tls));
            return BREAK_RUNTIME_OK;
        }
        if (remote_remaining_ms(deadline) == 0) return BREAK_RUNTIME_TIMEOUT;
        result = remote_read_packet(client, deadline, true);
        if (result != BREAK_RUNTIME_OK) return result;
    }
}

static BreakRuntimeError remote_send_auth(CoreAppRemoteClient *client) {
    u8 payload[56];
    u8 context[40];
    memcpy(payload, client->config.key_id, 8u);
    if (!break_crypto_random(payload + 8u, 16u)) return BREAK_RUNTIME_FAILED;
    memcpy(context, "BRKAUTH2", 8u);
    memcpy(context + 8u, client->server_nonce, 16u);
    memcpy(context + 24u, payload + 8u, 16u);
    if (!break_crypto_hmac_sha256(client->config.psk, sizeof(client->config.psk),
                                  context, sizeof(context), payload + 24u)) {
        return BREAK_RUNTIME_FAILED;
    }
    return remote_send_envelope(client, BREAK_NET_MESSAGE_ID_AUTH, 2u,
                                payload, sizeof(payload));
}

static BreakRuntimeError remote_answer_clock(CoreAppRemoteClient *client,
                                             const CoreAppClockProbe *request) {
    CoreAppClockProbe reply;
    u8 payload[CORE_APP_CLOCK_PROBE_BYTES];
    usize size = 0u;
    u64 received = SnowNowMonotonicUs();
    if (core_app_clock_probe_answer(request, received, SnowNowMonotonicUs(), &reply) !=
            CORE_APP_SNAPSHOT_OK ||
        core_app_clock_probe_encode(&reply, payload, sizeof(payload), &size) !=
            CORE_APP_SNAPSHOT_OK) {
        return BREAK_RUNTIME_INVALID;
    }
    {
        BreakRuntimeError result = remote_send_envelope(client, CORE_APP_CLOCK_PROBE_MESSAGE_ID,
                                                        1u, payload, size);
        if (result == BREAK_RUNTIME_FAILED && client->send_terminal) return BREAK_RUNTIME_OK;
        return result;
    }
}

static BreakRuntimeError remote_projectile_refresh(CoreAppRemoteClient *client) {
    BreakProjectileSessionStats current;
    u32 active = 0u;
    if (!client->projectile_receiver) {
        client->stats.projectile_spawned = 0u;
        client->stats.projectile_retired = 0u;
        client->stats.projectile_stale = 0u;
        client->stats.projectile_rejected = 0u;
        client->stats.projectile_overloaded = 0u;
        client->stats.projectile_active = 0u;
        return BREAK_RUNTIME_OK;
    }
    break_projectile_session_stats(client->projectile_receiver, &current);
    if (break_projectile_replica_active_count(
            break_projectile_session_store(client->projectile_receiver), &active) !=
        BREAK_PROJECTILE_REPLICA_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    client->stats.projectile_spawned = current.spawned;
    client->stats.projectile_retired = current.retired;
    client->stats.projectile_stale = current.stale;
    client->stats.projectile_rejected = current.rejected;
    client->stats.projectile_overloaded = current.overloaded;
    client->stats.projectile_active = (u64)active;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_projectile_initialize(CoreAppRemoteClient *client) {
    BreakProjectileSessionConfig receiver_config = {
        BREAK_PROJECTILE_REPLICA_MAX_CAPACITY, client->accepted_level
    };
    BreakSessionConfig manager_config = {0};
    BreakConnectionKey key;
    bool ready;
    BreakRuntimeError result;
    if (client->projectile_manager || client->projectile_receiver ||
        client->stats.session_id == 0u || client->accepted_level == 0u) {
        return BREAK_RUNTIME_INVALID;
    }
    client->projectile_receiver = break_projectile_session_create(&receiver_config);
    client->projectile_manager = break_session_manager_create(&manager_config);
    key = client->stats.session_id;
    ready = client->projectile_receiver && client->projectile_manager &&
            break_projectile_session_attach(client->projectile_receiver,
                                            client->projectile_manager) &&
            break_session_manager_bind(client->projectile_manager, key) &&
            break_session_manager_begin_auth(client->projectile_manager, key) &&
            break_session_manager_auth_succeeded(client->projectile_manager, key) &&
            break_projectile_session_open(client->projectile_receiver, key);
    if (ready) {
        client->stats.projectile_level = client->accepted_level;
        client->stats.projectile_initializations++;
        return BREAK_RUNTIME_OK;
    }
    result = !client->projectile_receiver || !client->projectile_manager
                 ? BREAK_RUNTIME_OOM
                 : BREAK_RUNTIME_FAILED;
    break_session_manager_destroy(client->projectile_manager);
    client->projectile_manager = NULL;
    if (break_projectile_session_destroy(client->projectile_receiver) !=
        BREAK_PROJECTILE_REPLICA_OK) {
        client->failed = true;
    }
    client->projectile_receiver = NULL;
    return result;
}

static BreakRuntimeError remote_projectile_envelope(CoreAppRemoteClient *client,
                                                    const BreakNetEnvelope *envelope) {
    BreakNetEvent inbound;
    BreakProjectileReplicaResult replica_result;
    BreakRuntimeError refresh_result;
    bool applied;
    if (client->accepted_level == 0u) {
        client->stats.protocol_errors++;
        refresh_result = remote_projectile_refresh(client);
        return refresh_result == BREAK_RUNTIME_OK ? BREAK_RUNTIME_REJECTED : refresh_result;
    }
    if (!client->projectile_receiver) {
        BreakRuntimeError result = remote_projectile_initialize(client);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    memset(&inbound, 0, sizeof(inbound));
    inbound.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    inbound.connection_key = client->stats.session_id;
    inbound.message.message_id = envelope->message_id;
    inbound.message.protocol_version = envelope->protocol_version;
    inbound.message.sequence = envelope->sequence;
    inbound.message.data = (void *)envelope->payload;
    inbound.message.size = envelope->payload_size;
    applied = break_session_manager_apply_adapter_event(client->projectile_manager, &inbound);
    replica_result = break_projectile_session_last_result(client->projectile_receiver);
    refresh_result = remote_projectile_refresh(client);
    if (refresh_result != BREAK_RUNTIME_OK) return refresh_result;
    if (!applied || replica_result != BREAK_PROJECTILE_REPLICA_OK) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_REJECTED;
    }
    {
        BreakProjectileReplicaEvent event;
        const char *kind;
        if (break_projectile_replica_decode((const u8 *)envelope->payload,
                                            envelope->payload_size,
                                            &event) != BREAK_PROJECTILE_WIRE_OK) {
            return BREAK_RUNTIME_INVALID;
        }
        kind = event.kind == BREAK_PROJECTILE_REPLICA_SPAWN ? "spawn" : "retire";
        if (client->trace &&
            break_trace_core_app_fprintf(
                client->trace,
                "COREAPPTRACE version=1 event=network_client_projectile kind=%s"
                " event_id=%llu projectile=%llu level=%llu active=%llu\n",
                kind, (unsigned long long)event.event_id,
                (unsigned long long)event.projectile_id,
                (unsigned long long)event.level_generation,
                (unsigned long long)client->stats.projectile_active) < 0) {
            return BREAK_RUNTIME_FAILED;
        }
        if (event.kind == BREAK_PROJECTILE_REPLICA_SPAWN && client->trace &&
            break_trace_core_app_fprintf(
                client->trace,
                "COREAPPTRACE version=1 event=network_client_projectile_geometry"
                " event_id=%llu projectile=%llu level=%llu position=%.9g,%.9g,%.9g"
                " direction=%.9g,%.9g,%.9g inherited=%.9g,%.9g,%.9g\n",
                (unsigned long long)event.event_id,
                (unsigned long long)event.projectile_id,
                (unsigned long long)event.level_generation,
                (double)event.initial_position.e[0], (double)event.initial_position.e[1],
                (double)event.initial_position.e[2], (double)event.initial_direction.e[0],
                (double)event.initial_direction.e[1], (double)event.initial_direction.e[2],
                (double)event.inherited_velocity.e[0], (double)event.inherited_velocity.e[1],
                (double)event.inherited_velocity.e[2]) < 0) {
            return BREAK_RUNTIME_FAILED;
        }
    }
    return BREAK_RUNTIME_OK;
}

static void remote_combat_convergence_update(CoreAppRemoteClient *client) {
    CoreAppRemoteAspectState aspect;
    u64 previous = client->stats.combat_aspect_converged;
    memset(&aspect, 0, sizeof(aspect));
    if (client->aspect) {
        (void)core_app_remote_aspect_receiver_state(client->aspect, &aspect);
    }
    client->stats.combat_health_sequence = client->aspect ? client->combat_health_sequence : 0u;
    client->stats.combat_aspect_converged = core_app_remote_combat_aspect_converged(
        &client->combat, &aspect, client->combat_health_sequence);
    if (client->stats.combat_aspect_converged && !previous) {
        client->stats.combat_aspect_convergences++;
    }
}

static BreakRuntimeError remote_combat_convergence_trace(CoreAppRemoteClient *client,
                                                         u64 previous) {
    CoreAppRemoteAspectState aspect;
    if (!client->trace || previous == client->stats.combat_aspect_converged) {
        return BREAK_RUNTIME_OK;
    }
    memset(&aspect, 0, sizeof(aspect));
    if (client->aspect) {
        (void)core_app_remote_aspect_receiver_state(client->aspect, &aspect);
    }
    if (break_trace_core_app_fprintf(
            client->trace,
            "COREAPPTRACE version=1 event=network_client_combat_convergence level=%llu"
            " combat_health=%d combat_sequence=%llu aspect_health=%d aspect_sequence=%llu"
            " converged=%u\n",
            (unsigned long long)client->accepted_level, (int)client->combat.target.health,
            (unsigned long long)client->combat_health_sequence, (int)aspect.health,
            (unsigned long long)aspect.observed_sequence,
            (unsigned int)client->stats.combat_aspect_converged) < 0) {
        return BREAK_RUNTIME_FAILED;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_aspect_envelope(CoreAppRemoteClient *client,
                                                const BreakNetEnvelope *envelope) {
    CoreAppRemoteAspectState before;
    CoreAppRemoteAspectState after;
    BreakRuntimeError result;
    u64 previous;
    bool initializing;
    memset(&before, 0, sizeof(before));
    memset(&after, 0, sizeof(after));
    if (client->accepted_level == 0u) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_REJECTED;
    }
    if (client->aspect) {
        (void)core_app_remote_aspect_receiver_state(client->aspect, &before);
    }
    initializing = client->aspect && client->stats.aspect_applied_packets == 0u &&
                   client->stats.aspect_record_epoch == 0u;
    if (!client->aspect) {
#ifdef CORE_APP_REMOTE_TESTING
        if (remote_aspect_open_local_result != BREAK_RUNTIME_OK) {
            result = remote_aspect_open_local_result;
            remote_aspect_open_local_result = BREAK_RUNTIME_OK;
        } else {
            result = core_app_remote_aspect_open(&client->aspect, client->stats.session_id,
                                                 client->combat.source_id,
                                                 client->combat.target.target, envelope,
                                                 client->config.aspect_identity);
        }
#else
        result = core_app_remote_aspect_open(&client->aspect, client->stats.session_id,
                                             client->combat.source_id,
                                             client->combat.target.target, envelope,
                                             client->config.aspect_identity);
#endif
    } else {
        result = core_app_remote_aspect_accept(client->aspect, envelope);
    }
    if (result != BREAK_RUNTIME_OK && initializing) {
        core_app_remote_aspect_destroy(client->aspect);
        client->aspect = NULL;
    }
    core_app_remote_aspect_write_stats(client->aspect, &client->stats);
    if (result != BREAK_RUNTIME_OK) {
        if (result == BREAK_RUNTIME_INVALID || result == BREAK_RUNTIME_REJECTED) {
            client->stats.protocol_errors++;
        }
        return result;
    }
    if (!core_app_remote_aspect_receiver_state(client->aspect, &after)) {
        return BREAK_RUNTIME_FAILED;
    }
    previous = client->stats.combat_aspect_converged;
    remote_combat_convergence_update(client);
    if (before.record_epoch != after.record_epoch || before.valid != after.valid) {
        if (client->trace &&
            break_trace_core_app_fprintf(
                client->trace,
                "COREAPPTRACE version=1 event=network_client_aspect target=%llu epoch=%llu"
                " sequence=%llu health=%d flags=%u valid=%u converged=%u\n",
                (unsigned long long)after.target,
                (unsigned long long)after.record_epoch,
                (unsigned long long)after.observed_sequence, (int)after.health,
                (unsigned int)after.flags, (unsigned int)after.valid,
                (unsigned int)client->stats.combat_aspect_converged) < 0) {
            return BREAK_RUNTIME_FAILED;
        }
    }
    return remote_combat_convergence_trace(client, previous);
}

static BreakRuntimeError remote_combat_envelope(CoreAppRemoteClient *client,
                                                const BreakNetEnvelope *envelope) {
    BreakCombatEvent event;
    BreakRuntimeError result;
    u64 duplicates;
    if (client->accepted_level == 0u) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_REJECTED;
    }
    if (envelope->protocol_version != BREAK_COMBAT_WIRE_VERSION ||
        break_combat_event_decode((const u8 *)envelope->payload,
                                  envelope->payload_size, &event) != BREAK_COMBAT_WIRE_OK) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_INVALID;
    }
    duplicates = client->combat.duplicates;
    result = core_app_remote_combat_mirror_apply(&client->combat, &event);
    core_app_remote_combat_mirror_write_stats(&client->combat, &client->stats);
    if (result != BREAK_RUNTIME_OK) {
        client->stats.protocol_errors++;
        return result;
    }
    if (client->combat.duplicates != duplicates) return BREAK_RUNTIME_OK;
    core_app_remote_input_acknowledge(client->input, &client->combat.last_event);
    if (event.kind != BREAK_COMBAT_EVENT_SHOT) {
        u64 previous = client->stats.combat_aspect_converged;
        client->combat_health_sequence = envelope->sequence;
        remote_combat_convergence_update(client);
        result = remote_combat_convergence_trace(client, previous);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    if (client->trace) {
        const CoreAppRemoteCombatState *state = &client->combat.target;
        const char *kind = event.kind == BREAK_COMBAT_EVENT_SHOT ? "shot" :
                           event.kind == BREAK_COMBAT_EVENT_DAMAGE ? "damage" :
                           event.kind == BREAK_COMBAT_EVENT_DEATH ? "death" : "revive";
        if (break_trace_core_app_fprintf(
                client->trace,
                "COREAPPTRACE version=1 event=network_client_combat kind=%s"
                " event_id=%llu level=%llu transaction=%llu source=%llu target=%llu"
                " weapon=%u health=%d dead=%u valid=%u\n",
                kind, (unsigned long long)event.event_id,
                (unsigned long long)event.level_generation,
                (unsigned long long)event.transaction,
                (unsigned long long)event.source, (unsigned long long)event.target,
                (unsigned int)event.weapon_id, (int)state->health,
                (unsigned int)state->dead, (unsigned int)state->valid) < 0) {
            return BREAK_RUNTIME_FAILED;
        }
    }
    return BREAK_RUNTIME_OK;
}

static u64 remote_world_clock(void *user) {
    (void)user;
    return SnowNowMonotonicMs();
}

static BreakRuntimeError remote_world_initialize(CoreAppRemoteClient *client,
                                                 u64 level_generation) {
    static const struct {
        u32 id;
        u32 size;
        u32 alignment;
    } schemas[] = {
        {1u, (u32)sizeof(u32), (u32)_Alignof(u32)},
        {2u, (u32)sizeof(u32), (u32)_Alignof(u32)},
        {3u, (u32)sizeof(f32), (u32)_Alignof(f32)},
        {4u, (u32)sizeof(f32), (u32)_Alignof(f32)},
        {5u, (u32)sizeof(f32), (u32)_Alignof(f32)},
        {6u, (u32)sizeof(u32), (u32)_Alignof(u32)},
    };
    /* the --prediction --level-users server's slot components (7..18) */
    static const struct {
        u32 id;
        u32 size;
        u32 alignment;
    } level_user_schemas[] = {
        {7u, (u32)sizeof(i32), (u32)_Alignof(i32)},
        {8u, (u32)sizeof(i32), (u32)_Alignof(i32)},
        {9u, (u32)sizeof(u32), (u32)_Alignof(u32)},
        {10u, (u32)sizeof(u64), (u32)_Alignof(u64)},
        {11u, (u32)sizeof(i32), (u32)_Alignof(i32)},
        {12u, (u32)sizeof(i32), (u32)_Alignof(i32)},
        {13u, (u32)sizeof(f32), (u32)_Alignof(f32)},
        {14u, (u32)sizeof(f32), (u32)_Alignof(f32)},
        {15u, (u32)sizeof(f32), (u32)_Alignof(f32)},
        {16u, (u32)sizeof(u32), (u32)_Alignof(u32)},
        {17u, (u32)sizeof(i32), (u32)_Alignof(i32)},
        {18u, (u32)sizeof(i32), (u32)_Alignof(i32)},
    };
    BreakComponentSchemaRegistry *registry = NULL;
    World *presentation = NULL;
    World *prediction = NULL;
    BreakWorldSession *session = NULL;
    BreakWorldSessionConfig config;
    if (level_generation == 0u) return BREAK_RUNTIME_INVALID;
    registry = break_schema_registry_create();
    presentation = world_create();
    if (!registry || !presentation) goto failed;
    for (usize i = 0u; i < sizeof(schemas) / sizeof(schemas[0]); ++i) {
        BreakComponentSchema schema;
        memset(&schema, 0, sizeof(schema));
        schema.component_id = schemas[i].id;
        schema.version = 1u;
        schema.size = schemas[i].size;
        schema.alignment = schemas[i].alignment;
        schema.flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES;
        if (break_schema_register(registry, &schema) != BREAK_SCHEMA_OK) goto failed;
        world_register_component(presentation, schemas[i].id, schemas[i].size);
    }
    for (usize i = 0u; client->config.level_users &&
                       i < sizeof(level_user_schemas) / sizeof(level_user_schemas[0]);
         ++i) {
        BreakComponentSchema schema;
        memset(&schema, 0, sizeof(schema));
        schema.component_id = level_user_schemas[i].id;
        schema.version = 1u;
        schema.size = level_user_schemas[i].size;
        schema.alignment = level_user_schemas[i].alignment;
        schema.flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES;
        if (break_schema_register(registry, &schema) != BREAK_SCHEMA_OK) goto failed;
        world_register_component(presentation, level_user_schemas[i].id,
                                 level_user_schemas[i].size);
    }
    /* --world-client-view servers add the client view: component 19 (u32
     * yaw) and 20 (i32 pitch). */
    if (client->config.level_users && client->config.world_client_view) {
        BreakComponentSchema schema;
        for (u32 component = 19u; component <= 20u; ++component) {
            memset(&schema, 0, sizeof(schema));
            schema.component_id = component;
            schema.version = 1u;
            schema.size = 4u;
            schema.alignment = 4u;
            schema.flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES;
            if (break_schema_register(registry, &schema) != BREAK_SCHEMA_OK) goto failed;
            world_register_component(presentation, component, 4u);
        }
    }
    prediction = world_clone_deep(presentation);
    if (!prediction) goto failed;
    memset(&config, 0, sizeof(config));
    config.schemas = registry;
    config.protocol_version = 1u;
    config.level_generation = 0u;
    config.bridge.max_connections = 1u;
    config.bridge.stream_capacity = 16u;
    config.bridge.max_pending_bytes_per_connection = 16384u;
    config.bridge.max_total_pending_bytes = 16384u;
    config.bridge.max_metadata_bytes_per_connection = 16384u;
    config.bridge.max_total_metadata_bytes = 16384u;
    config.bridge.max_fragment_bytes = 64u;
    config.bridge.max_fragment_count = 64u;
    config.bridge.completion_capacity = 64u;
    config.bridge.max_completion_packet_bytes = 16384u;
    config.bridge.max_completion_queue_bytes = 64u * 16384u;
    config.bridge.clock = remote_world_clock;
    config.packet_byte_limit = 16384u;
    config.need_full_tick_interval = 1u;
    if (client->config.world_identity) {
        config.identity_capacity = 10u;
        config.identity_first_id = 1u;
        config.identity_world_key = 1u;
    }
    session = break_world_session_create(&config);
    if (!session || !break_world_session_open(session, 1u) ||
        !break_world_session_rebaseline(session, level_generation)) {
        goto failed;
    }
    client->world_schemas = registry;
    client->presentation_world = presentation;
    client->prediction_world = prediction;
    client->prediction_state_valid = false;
    memset(&client->prediction_observation, 0, sizeof(client->prediction_observation));
    client->world_session = session;
    client->accepted_level = level_generation;
    return BREAK_RUNTIME_OK;

failed:
    break_world_session_destroy(session);
    world_destroy(prediction);
    world_destroy(presentation);
    break_schema_registry_destroy(registry);
    return BREAK_RUNTIME_OOM;
}

static BreakRuntimeError remote_send_world_controls(CoreAppRemoteClient *client) {
    BreakWorldSessionControl control;
    while (break_world_session_poll_control(client->world_session, 1u, &control)) {
        u8 payload[BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2];
        usize size = break_world_session_encode_control(client->world_session, &control,
                                                        payload, sizeof(payload));
        BreakRuntimeError result;
        if (size == 0u) return BREAK_RUNTIME_INVALID;
        result = remote_send_envelope(client, BREAK_NET_MESSAGE_ID_WORLD_CONTROL,
                                      size == BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2 ? 2u : 1u,
                                      payload, size);
        if (result != BREAK_RUNTIME_OK) return result;
        if (control.kind == BREAK_WORLD_SESSION_CONTROL_ACK) {
            client->stats.acks_sent++;
        } else {
            client->stats.need_full_sent++;
        }
    }
    return BREAK_RUNTIME_OK;
}

/* The own prediction slot: the one live slot whose component 10 is this
 * client's AUTH key id (slots are entities 3..10, generation 1). */
static bool remote_own_slot(const CoreAppRemoteClient *client, Entity *out) {
    u64 wanted = 0u;
    bool found = false;
    for (u32 b = 0u; b < 8u; ++b) wanted |= (u64)client->config.key_id[b] << (8u * b);
    for (u32 i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        const Entity entity = {3u + i, 1u};
        const u32 *flags =
            (const u32 *)world_get_component(client->presentation_world, entity, 9u);
        const u64 *identity =
            (const u64 *)world_get_component(client->presentation_world, entity, 10u);
        if (!flags || !identity || (*flags & 1u) == 0u || *identity != wanted) continue;
        if (found) return false;
        found = true;
        *out = entity;
    }
    return found;
}

static BreakRuntimeError remote_prediction_project(CoreAppRemoteClient *client) {
    Entity own;
    f32 *x;
    f32 *y;
    f32 *z;
    const f32 *authoritative_x;
    const f32 *authoritative_y;
    const f32 *authoritative_z;
    Vec3 previous;
    CoreAppRemotePredictionObservation observed;
    bool tuple_changed;
    if (!client->prediction_state_valid || !client->prediction_world) return BREAK_RUNTIME_OK;
    if (!remote_own_slot(client, &own)) return BREAK_RUNTIME_OK;
    x = (f32 *)world_get_component(client->prediction_world, own, 13u);
    y = (f32 *)world_get_component(client->prediction_world, own, 14u);
    z = (f32 *)world_get_component(client->prediction_world, own, 15u);
    authoritative_x = (const f32 *)world_get_component(client->presentation_world, own, 13u);
    authoritative_y = (const f32 *)world_get_component(client->presentation_world, own, 14u);
    authoritative_z = (const f32 *)world_get_component(client->presentation_world, own, 15u);
    if (!x || !y || !z || !authoritative_x || !authoritative_y || !authoritative_z) {
        return BREAK_RUNTIME_FAILED;
    }
    previous = (Vec3){{*x, *y, *z}};
    observed.entity = own;
    observed.predicted = client->prediction_state.character.position;
    observed.authoritative =
        (Vec3){{*authoritative_x, *authoritative_y, *authoritative_z}};
    observed.valid = true;
    tuple_changed = !client->prediction_observation.valid ||
                    client->prediction_observation.entity.index != observed.entity.index ||
                    client->prediction_observation.entity.generation != observed.entity.generation ||
                    memcmp(&client->prediction_observation.predicted, &observed.predicted,
                           sizeof(observed.predicted)) != 0 ||
                    memcmp(&client->prediction_observation.authoritative, &observed.authoritative,
                           sizeof(observed.authoritative)) != 0;
    if (tuple_changed) client->prediction_observation = observed;
    if (memcmp(&previous, &observed.predicted, sizeof(previous)) != 0) {
        *x = observed.predicted.e[0];
        *y = observed.predicted.e[1];
        *z = observed.predicted.e[2];
    }
    if (tuple_changed &&
        memcmp(&observed.predicted, &observed.authoritative, sizeof(observed.predicted)) != 0 &&
        client->trace && break_trace_core_app_fprintf(
            client->trace,
            "COREAPPTRACE version=1 event=network_client_prediction_present"
            " entity=%u predicted=%.9g,%.9g,%.9g authoritative=%.9g,%.9g,%.9g\n",
            observed.entity.index, (double)observed.predicted.e[0],
            (double)observed.predicted.e[1], (double)observed.predicted.e[2],
            (double)observed.authoritative.e[0], (double)observed.authoritative.e[1],
            (double)observed.authoritative.e[2]) < 0) {
        return BREAK_RUNTIME_FAILED;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_prediction_refresh(CoreAppRemoteClient *client) {
    World *prediction_next = world_clone_deep(client->presentation_world);
    if (!prediction_next) return BREAK_RUNTIME_OOM;
    if (!world_replace_contents(client->prediction_world, prediction_next)) {
        world_destroy(prediction_next);
        return BREAK_RUNTIME_FAILED;
    }
    return remote_prediction_project(client);
}

/* With --world-client-view, each newly presented server World produces at
 * most one BRWD full carrying the current quantized view. Every candidate
 * slot with both view components is staged; the server's connection grant,
 * not a client-side identity guess, selects the one slot that may merge. */
static BreakRuntimeError remote_send_view(CoreAppRemoteClient *client) {
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    BreakWorldSnapshot *snapshot = NULL;
    u8 *wire = NULL;
    usize wire_size = 0u;
    World *outbound;
    u32 yaw = 0u;
    i32 pitch = 0;
    f64 pitch_radians = 0.0;
    u64 epoch;
    BreakRuntimeError result = BREAK_RUNTIME_OK;
    if (!client->config.world_client_view || !client->config.level_users || !client->input ||
        !client->presentation_world ||
        core_app_remote_input_view_yaw(client->input, &yaw) != BREAK_RUNTIME_OK ||
        core_app_remote_input_view_pitch(client->input, &pitch_radians) != BREAK_RUNTIME_OK) {
        return BREAK_RUNTIME_OK;
    }
    /* Radians to 1/65536 turns; the stance clamp (at most +-80 degrees) keeps it in range. */
    pitch = (i32)lround(pitch_radians / (2.0 * 3.14159265358979323846) * 65536.0);
    outbound = world_clone_deep(client->presentation_world);
    if (!outbound) return BREAK_RUNTIME_OOM;
    for (u32 i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        const Entity entity = {3u + i, 1u};
        u32 *slot_yaw = (u32 *)world_get_component(outbound, entity, 19u);
        i32 *slot_pitch = (i32 *)world_get_component(outbound, entity, 20u);
        if (!slot_yaw || !slot_pitch) continue;
        *slot_yaw = yaw;
        *slot_pitch = pitch;
    }
    snapshot = break_world_snapshot_build(outbound, client->world_schemas,
                                          client->stats.snapshot_tick + 1u);
    epoch = break_world_session_stream_epoch(
        1u, break_schema_hash(client->world_schemas),
        break_world_session_level_generation(client->world_session));
    if (!snapshot ||
        break_world_delta_wire_encode_full_snapshot(
            snapshot, break_world_session_level_generation(client->world_session), &wire,
            &wire_size) != BREAK_WORLD_DELTA_WIRE_OK ||
        break_replication_fragment_payload(++client->view_delta_id, epoch, wire, wire_size, 64u,
                                           &fragments, &fragment_count) !=
            BREAK_REPLICATION_FRAGMENT_OK) {
        result = BREAK_RUNTIME_FAILED;
    }
    for (usize i = 0u; result == BREAK_RUNTIME_OK && i < fragment_count; ++i) {
        u8 packet[BREAK_REPLICATION_WIRE_HEADER_SIZE + 64u];
        usize packet_size = 0u;
        if (break_replication_wire_encode(&fragments[i], packet, sizeof(packet), &packet_size) !=
            BREAK_REPLICATION_FRAGMENT_OK) {
            result = BREAK_RUNTIME_FAILED;
            break;
        }
        result = remote_send_envelope(client, BREAK_NET_MESSAGE_ID_WORLD_DELTA,
                                      BREAK_REPLICATION_WIRE_VERSION, packet, packet_size);
    }
    if (result == BREAK_RUNTIME_OK) {
        client->stats.view_sent++;
        client->stats.view_yaw = yaw;
        client->stats.view_pitch = pitch;
    }
    break_replication_fragments_free(fragments, fragment_count);
    free(wire);
    break_world_snapshot_release(snapshot);
    world_destroy(outbound);
    return result;
}

#ifdef CORE_APP_REMOTE_TESTING
typedef struct RemoteClientViewSelfTest {
    BreakReplicationReassembler *reassembler;
    u8 *payload;
    usize payload_size;
    u32 fragments;
    bool complete;
} RemoteClientViewSelfTest;

static bool remote_client_view_self_check(bool condition, bool anonymous, const char *name) {
    if (!condition) {
        fprintf(stderr, "client view self-test (%s): %s failed\n",
                anonymous ? "anonymous" : "shared-key", name);
    }
    return condition;
}

static bool remote_client_view_capture(u16 message_id, const void *payload, usize payload_size,
                                       void *user) {
    RemoteClientViewSelfTest *test = (RemoteClientViewSelfTest *)user;
    BreakReplicationFragment fragment;
    BreakReplicationReassemblyResult result;
    u8 *completed = NULL;
    usize completed_size = 0u;
    if (!test || test->complete || message_id != BREAK_NET_MESSAGE_ID_WORLD_DELTA ||
        break_replication_wire_decode(payload, payload_size, &fragment) !=
            BREAK_REPLICATION_FRAGMENT_OK) {
        return false;
    }
    test->fragments++;
    result = break_replication_reassembler_push(test->reassembler, &fragment,
                                                &completed, &completed_size);
    if (result == BREAK_REPLICATION_REASSEMBLY_INCOMPLETE) return true;
    if (result != BREAK_REPLICATION_REASSEMBLY_COMPLETE) return false;
    test->payload = completed;
    test->payload_size = completed_size;
    test->complete = true;
    return true;
}

static bool remote_client_view_self_case(bool anonymous) {
    CoreAppRemoteClient *client = (CoreAppRemoteClient *)calloc(1u, sizeof(*client));
    RemoteClientViewSelfTest test;
    BreakWorldDeltaWire decoded;
    u8 seen[CORE_APP_LEVEL_USERS_MAX] = {0};
    u64 identity = 0u;
    u64 epoch;
    bool ok = false;
    memset(&test, 0, sizeof(test));
    memset(&decoded, 0, sizeof(decoded));
    if (!client) return false;
    client->config.level_users = true;
    client->config.world_client_view = true;
    memcpy(client->config.key_id, "coreapp1", 8u);
    for (u32 i = 0u; i < 8u; ++i) identity |= (u64)client->config.key_id[i] << (8u * i);
    client->input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_client_view.scenario", NULL);
    if (!remote_client_view_self_check(client->input != NULL, anonymous, "input") ||
        !remote_client_view_self_check(
            remote_world_initialize(client, 1u) == BREAK_RUNTIME_OK, anonymous, "initialize")) {
        goto cleanup;
    }
    for (u32 i = 0u; i < 2u + CORE_APP_LEVEL_USERS_MAX; ++i) {
        const Entity created = world_create_entity(client->presentation_world);
        if (!remote_client_view_self_check(created.index == i + 1u && created.generation == 1u,
                                           anonymous, "create_entities")) {
            goto cleanup;
        }
    }
    for (u32 i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        const Entity entity = {3u + i, 1u};
        u32 *flags;
        u64 *slot_identity = NULL;
        if (!world_add_component(client->presentation_world, entity, 9u) ||
            !world_add_component(client->presentation_world, entity, 19u) ||
            !world_add_component(client->presentation_world, entity, 20u) ||
            (!anonymous && !world_add_component(client->presentation_world, entity, 10u))) {
            goto cleanup;
        }
        flags = (u32 *)world_get_component(client->presentation_world, entity, 9u);
        if (!anonymous) {
            slot_identity = (u64 *)world_get_component(client->presentation_world, entity, 10u);
        }
        if (!flags || (!anonymous && !slot_identity)) goto cleanup;
        *flags = 1u;
        if (slot_identity) *slot_identity = identity;
    }
    Entity own = ENTITY_NULL;
    if (!remote_client_view_self_check(!remote_own_slot(client, &own), anonymous,
                                       "no_unique_identity_slot")) {
        goto cleanup;
    }
    epoch = break_world_session_stream_epoch(1u, break_schema_hash(client->world_schemas), 1u);
    test.reassembler = break_replication_reassembler_create(epoch);
    if (!remote_client_view_self_check(test.reassembler != NULL, anonymous, "reassembler")) {
        goto cleanup;
    }
    core_app_remote_set_message_send_for_test(remote_client_view_capture, &test);
    const BreakRuntimeError result = remote_send_view(client);
    core_app_remote_set_message_send_for_test(NULL, NULL);
    if (!remote_client_view_self_check(result == BREAK_RUNTIME_OK && test.complete &&
                                           test.fragments != 0u && client->stats.view_sent == 1u,
                                       anonymous, "send_initial_unchanged_full") ||
        !remote_client_view_self_check(
            break_world_delta_wire_decode(test.payload, test.payload_size, &decoded) ==
                BREAK_WORLD_DELTA_WIRE_OK,
            anonymous, "decode_full") ||
        !remote_client_view_self_check(decoded.kind == BREAK_WORLD_DELTA_WIRE_FULL &&
                                           decoded.level_generation == 1u,
                                       anonymous, "full_metadata")) {
        goto cleanup;
    }
    for (u32 i = 0u; i < decoded.record_count; ++i) {
        const BreakWorldDeltaRecord *record = &decoded.records[i];
        u32 slot;
        u32 value;
        if (record->entity.generation != 1u || record->entity.index < 3u ||
            record->entity.index >= 3u + CORE_APP_LEVEL_USERS_MAX ||
            (record->component != 19u && record->component != 20u)) {
            continue;
        }
        slot = record->entity.index - 3u;
        if (!remote_client_view_self_check(record->size == sizeof(value), anonymous,
                                           "component_size")) {
            goto cleanup;
        }
        memcpy(&value, record->bytes, sizeof(value));
        if (!remote_client_view_self_check(value == 0u, anonymous, "initial_zero_value")) {
            goto cleanup;
        }
        seen[slot] |= record->component == 19u ? 1u : 2u;
    }
    for (u32 i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        const Entity entity = {3u + i, 1u};
        const u32 *yaw = (const u32 *)world_get_component(client->presentation_world, entity, 19u);
        const i32 *pitch = (const i32 *)world_get_component(client->presentation_world, entity, 20u);
        if (!remote_client_view_self_check(seen[i] == 3u && yaw && pitch && *yaw == 0u &&
                                               *pitch == 0,
                                           anonymous, "all_candidate_slots_staged_atomically")) {
            goto cleanup;
        }
    }
    ok = true;

cleanup:
    core_app_remote_set_message_send_for_test(NULL, NULL);
    break_world_delta_wire_clear(&decoded);
    break_replication_reassembly_free(test.payload);
    break_replication_reassembler_destroy(test.reassembler);
    core_app_remote_destroy(client);
    return ok;
}

bool core_app_remote_client_view_self_test(void) {
    return remote_client_view_self_case(false) && remote_client_view_self_case(true);
}
#endif

static BreakRuntimeError remote_drain_world(CoreAppRemoteClient *client) {
    BreakWorldSessionStats before;
    BreakWorldSessionStats after;
    World *staging;
    usize drained;
    if (!client->world_session || !client->presentation_world) return BREAK_RUNTIME_INVALID;
    break_world_session_stats(client->world_session, &before);
    staging = world_clone_deep(client->presentation_world);
    if (!staging) return BREAK_RUNTIME_OOM;
    drained = break_world_session_drain(client->world_session, 1u, staging, 1u);
    break_world_session_stats(client->world_session, &after);
    if (drained == 0u) {
        world_destroy(staging);
        return BREAK_RUNTIME_OK;
    }
    if (after.applied_packets == before.applied_packets) {
        world_destroy(staging);
        if (after.rejected_packets != before.rejected_packets &&
            after.need_full_packets == before.need_full_packets) {
            client->stats.protocol_errors++;
            return BREAK_RUNTIME_REJECTED;
        }
        return remote_send_world_controls(client);
    }
    if (after.applied_packets != before.applied_packets + 1u) {
        world_destroy(staging);
        return BREAK_RUNTIME_FAILED;
    }
    {
        u64 snapshot_id = 0u;
        u64 snapshot_tick = 0u;
        BreakWorldSnapshot *snapshot = NULL;
        BreakRuntimeError result = BREAK_RUNTIME_FAILED;
        if (!break_world_session_baseline(client->world_session, 1u,
                                          &snapshot_id, &snapshot_tick)) {
            world_destroy(staging);
            return BREAK_RUNTIME_FAILED;
        }
        snapshot = break_world_snapshot_build(staging, client->world_schemas, snapshot_tick);
        if (!snapshot) {
            world_destroy(staging);
            return BREAK_RUNTIME_OOM;
        }
        if (break_world_snapshot_id(snapshot) != snapshot_id ||
            break_world_snapshot_tick(snapshot) != snapshot_tick ||
            break_world_snapshot_schema_hash(snapshot) !=
                break_schema_hash(client->world_schemas)) {
            goto committed;
        }
        if (!world_replace_contents(client->presentation_world, staging)) {
            goto committed;
        }
        staging = NULL;
        BreakRuntimeError refresh_result = remote_prediction_refresh(client);
        if (refresh_result != BREAK_RUNTIME_OK) {
            result = refresh_result;
            goto committed;
        }
        client->stats.level_generation = client->accepted_level;
        client->stats.snapshot_id = snapshot_id;
        client->stats.snapshot_tick = snapshot_tick;
        client->stats.applied_packets = after.applied_packets;
        client->stats.entity_count = break_world_snapshot_entity_count(snapshot);
        if (client->trace &&
            break_trace_core_app_fprintf(
                client->trace,
                "COREAPPTRACE version=1 event=network_client_world level=%llu tick=%llu"
                " snapshot=%llu entities=%lu\n",
                (unsigned long long)client->stats.level_generation,
                (unsigned long long)snapshot_tick, (unsigned long long)snapshot_id,
                (unsigned long)client->stats.entity_count) < 0) {
            goto committed;
        }
        result = BREAK_RUNTIME_OK;

committed:
        world_destroy(staging);
        break_world_snapshot_release(snapshot);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    {
        BreakRuntimeError result = remote_send_world_controls(client);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    return remote_send_view(client);
}

static BreakRuntimeError remote_world_replay_pending(CoreAppRemoteClient *client);

static BreakRuntimeError remote_core_snapshot(CoreAppRemoteClient *client,
                                              const CoreAppSnapshot *snapshot) {
    if (!client->world_session) {
        BreakRuntimeError result = remote_world_initialize(client, snapshot->level_generation);
        if (result != BREAK_RUNTIME_OK) return result;
        result = core_app_remote_combat_mirror_accept_level(&client->combat,
                                                            snapshot->level_generation);
        core_app_remote_combat_mirror_write_stats(&client->combat, &client->stats);
        if (result != BREAK_RUNTIME_OK) return result;
        client->combat_health_sequence = 0u;
        client->stats.combat_health_sequence = 0u;
        client->stats.combat_aspect_converged = 0u;
    } else if (snapshot->level_generation < client->accepted_level) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_STALE;
    } else if (snapshot->level_generation > client->accepted_level) {
        if (!break_world_session_rebaseline(client->world_session,
                                            snapshot->level_generation)) {
            return BREAK_RUNTIME_FAILED;
        }
        client->prediction_state_valid = false;
        memset(&client->prediction_observation, 0, sizeof(client->prediction_observation));
        if (client->projectile_receiver) {
            if (!break_projectile_session_rebaseline(
                    client->projectile_receiver, snapshot->level_generation)) {
                return BREAK_RUNTIME_FAILED;
            }
            client->stats.projectile_rebaselines++;
            client->stats.projectile_level = snapshot->level_generation;
            if (remote_projectile_refresh(client) != BREAK_RUNTIME_OK ||
                client->stats.projectile_active != 0u) {
                return BREAK_RUNTIME_FAILED;
            }
            if (client->trace &&
                break_trace_core_app_fprintf(
                    client->trace,
                    "COREAPPTRACE version=1 event=network_client_projectile_rebaseline"
                    " level=%llu active=%llu\n",
                    (unsigned long long)snapshot->level_generation,
                    (unsigned long long)client->stats.projectile_active) < 0) {
                return BREAK_RUNTIME_FAILED;
            }
        }
        {
            BreakRuntimeError result = core_app_remote_combat_mirror_accept_level(
                &client->combat, snapshot->level_generation);
            core_app_remote_combat_mirror_write_stats(&client->combat, &client->stats);
            if (result != BREAK_RUNTIME_OK) return result;
            if (client->trace &&
                break_trace_core_app_fprintf(
                    client->trace,
                    "COREAPPTRACE version=1 event=network_client_combat_rebaseline"
                    " level=%llu health_valid=%u\n",
                    (unsigned long long)snapshot->level_generation,
                    (unsigned int)client->stats.combat_health_valid) < 0) {
                return BREAK_RUNTIME_FAILED;
            }
        }
        client->combat_health_sequence = 0u;
        client->stats.combat_health_sequence = 0u;
        client->stats.combat_aspect_converged = 0u;
        core_app_remote_aspect_invalidate(client->aspect);
        core_app_remote_aspect_write_stats(client->aspect, &client->stats);
        if (client->aspect && client->trace) {
            CoreAppRemoteAspectState invalidated;
            memset(&invalidated, 0, sizeof(invalidated));
            (void)core_app_remote_aspect_receiver_state(client->aspect, &invalidated);
            if (break_trace_core_app_fprintf(
                    client->trace,
                    "COREAPPTRACE version=1 event=network_client_combat_aspect_rebaseline"
                    " level=%llu valid=%u converged=%u\n",
                    (unsigned long long)snapshot->level_generation,
                    (unsigned int)invalidated.valid,
                    (unsigned int)client->stats.combat_aspect_converged) < 0) {
                return BREAK_RUNTIME_FAILED;
            }
        }
        client->accepted_level = snapshot->level_generation;
        client->stats.level_rebaselines++;
        if (client->trace) {
            BreakWorldSnapshot *visible = break_world_snapshot_build(
                client->presentation_world, client->world_schemas,
                client->stats.snapshot_tick);
            int written;
            if (!visible) return BREAK_RUNTIME_OOM;
            written = break_trace_core_app_fprintf(
                client->trace,
                "COREAPPTRACE version=1 event=network_client_rebaseline accepted=%llu"
                " presented=%llu snapshot=%llu entities=%lu\n",
                (unsigned long long)client->accepted_level,
                (unsigned long long)client->stats.level_generation,
                (unsigned long long)break_world_snapshot_id(visible),
                (unsigned long)break_world_snapshot_entity_count(visible));
            break_world_snapshot_release(visible);
            if (written < 0) return BREAK_RUNTIME_FAILED;
        }
        if (client->pending_world_valid) {
            BreakRuntimeError result = remote_world_replay_pending(client);
            if (result != BREAK_RUNTIME_OK) return result;
        }
    }
    client->stats.core_snapshots++;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_world_accept(CoreAppRemoteClient *client,
                                             const BreakNetEnvelope *envelope) {
    BreakNetOwnedMessage message;
    memset(&message, 0, sizeof(message));
    message.message_id = envelope->message_id;
    message.protocol_version = envelope->protocol_version;
    message.sequence = envelope->sequence;
    message.data = (void *)envelope->payload;
    message.size = envelope->payload_size;
    if (!break_replication_session_handle_message(
            1u, &message, break_world_session_bridge(client->world_session))) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_REJECTED;
    }
    return remote_drain_world(client);
}

static BreakRuntimeError remote_world_defer(CoreAppRemoteClient *client,
                                            const BreakNetEnvelope *envelope,
                                            const BreakReplicationFragment *fragment) {
    usize index = fragment->fragment_index;
    usize wire_bytes = BREAK_REPLICATION_WIRE_HEADER_SIZE + 64u;
    if (fragment->fragment_count == 0u || fragment->fragment_count > 64u ||
        index >= fragment->fragment_count || envelope->payload_size > wire_bytes) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_INVALID;
    }
    if (!client->pending_world_valid) {
        client->pending_world_epoch = fragment->base_id;
        client->pending_world_delta = fragment->delta_id;
        client->pending_world_fragments = fragment->fragment_count;
        client->pending_world_present = 0u;
        memset(client->pending_world_seen, 0, sizeof(client->pending_world_seen));
        client->pending_world_valid = true;
    } else if (client->pending_world_epoch != fragment->base_id ||
               client->pending_world_delta != fragment->delta_id ||
               client->pending_world_fragments != fragment->fragment_count) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_REJECTED;
    }
    if (client->pending_world_seen[index]) {
        if (client->pending_world_sizes[index] != envelope->payload_size ||
            memcmp(client->pending_world_data[index], envelope->payload,
                   envelope->payload_size) != 0) {
            client->stats.protocol_errors++;
            return BREAK_RUNTIME_REJECTED;
        }
        return BREAK_RUNTIME_OK;
    }
    if (client->pending_world_present >= fragment->fragment_count) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_REJECTED;
    }
    memcpy(client->pending_world_data[index], envelope->payload, envelope->payload_size);
    client->pending_world_sizes[index] = envelope->payload_size;
    client->pending_world_order[client->pending_world_present] = (u8)index;
    client->pending_world_seen[index] = true;
    client->pending_world_present++;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_world_replay_pending(CoreAppRemoteClient *client) {
    u64 expected = break_world_session_stream_epoch(
        1u, break_schema_hash(client->world_schemas),
        break_world_session_level_generation(client->world_session));
    if (!client->pending_world_valid) return BREAK_RUNTIME_OK;
    if (client->pending_world_epoch != expected) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_STALE;
    }
    for (u32 i = 0u; i < client->pending_world_present; ++i) {
        u32 index = client->pending_world_order[i];
        BreakNetOwnedMessage replay;
        memset(&replay, 0, sizeof(replay));
        replay.message_id = BREAK_NET_MESSAGE_ID_WORLD_DELTA;
        replay.protocol_version = BREAK_REPLICATION_WIRE_VERSION;
        replay.sequence = i + 1u;
        replay.data = client->pending_world_data[index];
        replay.size = client->pending_world_sizes[index];
        if (!break_replication_session_handle_message(
                1u, &replay, break_world_session_bridge(client->world_session))) {
            client->stats.protocol_errors++;
            return BREAK_RUNTIME_REJECTED;
        }
    }
    client->pending_world_valid = false;
    return remote_drain_world(client);
}

static BreakRuntimeError remote_world_envelope(CoreAppRemoteClient *client,
                                               const BreakNetEnvelope *envelope) {
    BreakReplicationFragment fragment;
    u64 current_epoch;
    if (!client->world_session) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_INVALID;
    }
    if (envelope->protocol_version != BREAK_REPLICATION_WIRE_VERSION ||
        break_replication_wire_decode(envelope->payload, envelope->payload_size,
                                      &fragment) != BREAK_REPLICATION_FRAGMENT_OK) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_INVALID;
    }
    current_epoch = break_world_session_stream_epoch(
        1u, break_schema_hash(client->world_schemas),
        break_world_session_level_generation(client->world_session));
    if (fragment.base_id != current_epoch) {
        return remote_world_defer(client, envelope, &fragment);
    }
    return remote_world_accept(client, envelope);
}

/* Peer voice relayed by the server: one jitter buffer per source session,
 * with the server's receiver settings, mixed into one stream. The mixer
 * takes one due frame from every source per pop, so it is popped once per
 * 10 ms frame period: popping in a loop would mix a source that is due
 * with nothing from one due a moment later. A step that falls behind
 * catches up by at most 16 periods (the server's per-tick cap). The flush
 * before the final stats line plays what is still buffered. */
#define CORE_APP_REMOTE_VOICE_FRAME_MS 10u
#define CORE_APP_REMOTE_VOICE_POPS_PER_STEP 16u
#define CORE_APP_REMOTE_VOICE_FLUSH_POPS 128u
#define CORE_APP_REMOTE_VOICE_IDLE_MS 1000u

#define CORE_APP_REMOTE_VOICE_WRITE_TIMEOUT_MS 2000u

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

static BreakRuntimeError remote_voice_write(CoreAppRemoteClient *client,
                                            AudioPcmStreamHandle stream,
                                            const i16 *samples, u32 sample_count) {
    if (!stream) return BREAK_RUNTIME_FAILED;
    const u64 start_ms = SnowNowMonotonicMs();
    u32 offset = 0u;
    while (offset < sample_count) {
        u32 written = 0u;
        const AudioResult result = audio_pcm_stream_write_i16(
            client->config.voice_playback, stream,
            samples + offset, sample_count - offset, &written);
        if (result != AUDIO_OK) {
            client->stats.voice_playback_write_failures++;
            return BREAK_RUNTIME_FAILED;
        }
        if (written > 0u) {
            offset += written;
            continue;
        }
        if (SnowNowMonotonicMs() - start_ms >= CORE_APP_REMOTE_VOICE_WRITE_TIMEOUT_MS) {
            client->stats.voice_playback_write_failures++;
            return BREAK_RUNTIME_FAILED;
        }
        time_sleep_us(1000u);
    }
    client->stats.voice_playback_frames++;
    client->stats.voice_playback_samples += sample_count;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_voice_stream_open(CoreAppRemoteClient *client,
                                                  AudioPcmStreamHandle *stream) {
    if (!client->config.voice_playback || *stream) return BREAK_RUNTIME_OK;
    return audio_pcm_stream_open(client->config.voice_playback, 1u, AUDIO_BUS_MASTER, 1.0f,
                                 stream) == AUDIO_OK
               ? BREAK_RUNTIME_OK
               : BREAK_RUNTIME_FAILED;
}

static BreakRuntimeError remote_voice_pop(CoreAppRemoteClient *client, u64 now_ms,
                                          bool *out_ready) {
    BreakVoicePlayback playback;
    bool ready = false;
    BreakRuntimeError result;
    *out_ready = false;
    result = break_voice_mixer_pop(client->voice_mixer, now_ms, &playback, &ready);
    if (result != BREAK_RUNTIME_OK || !ready) return result;
    if (playback.concealed) {
        client->stats.voice_mixed_concealed++;
    } else {
        client->stats.voice_mixed_frames++;
        for (u32 i = 0u; i < playback.sample_count; ++i) {
            i32 sample = playback.samples[i];
            u64 magnitude = (u64)(sample < 0 ? -sample : sample);
            if (magnitude > client->stats.voice_peak) client->stats.voice_peak = magnitude;
        }
    }
    if (client->voice_stream) {
        result = remote_voice_write(client, client->voice_stream,
                                    playback.samples, playback.sample_count);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    *out_ready = true;
    return BREAK_RUNTIME_OK;
}

#ifdef CORE_APP_REMOTE_TESTING
static BreakRuntimeError remote_voice_test_push(BreakVoiceMixer *mixer, u64 source,
                                                u32 sequence, i16 first) {
    BreakVoiceFrame frame;
    memset(&frame, 0, sizeof(frame));
    frame.sequence = sequence;
    frame.sample_rate = 48000u;
    frame.channels = 1u;
    frame.sample_count = 480u;
    for (u32 i = 0u; i < frame.sample_count; ++i) frame.samples[i] = (i16)(first + (i16)i);
    u8 packet[BREAK_VOICE_MAX_DATAGRAM_SIZE];
    u32 size = 0u;
    const BreakRuntimeError encoded = break_voice_encode(&frame, packet, sizeof(packet), &size);
    return encoded == BREAK_RUNTIME_OK
               ? break_voice_mixer_push(mixer, source, packet, size, 0u)
               : encoded;
}

bool core_app_remote_voice_playback_self_test(void) {
    CoreAppRemoteClient *client = (CoreAppRemoteClient *)calloc(1u, sizeof(*client));
    AudioSystem *system = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    bool ok = client && system;
    if (!ok) goto done;
    client->config.voice_playback = system;
    {
        BreakVoiceMixerConfig config;
        memset(&config, 0, sizeof(config));
        config.stream.sample_rate = 48000u;
        config.stream.channels = 1u;
        config.stream.sample_count = 480u;
        config.stream.jitter_delay_ms = 0u;
        config.stream.jitter_capacity = 8u;
        config.stream.queue_capacity = 8u;
        config.max_sources = 4u;
        config.idle_timeout_ms = 0u;
        if (break_voice_mixer_create(&config, &client->voice_mixer) != BREAK_RUNTIME_OK) {
            ok = false;
            goto done;
        }
    }
    if (audio_pcm_stream_open_rate(system, 1u, 48000u, AUDIO_BUS_MASTER, 1.0f,
                                   &client->voice_stream) != AUDIO_OK) {
        ok = false;
        goto done;
    }
    ok = remote_voice_test_push(client->voice_mixer, 1u, 0u, 100) == BREAK_RUNTIME_OK && ok;
    ok = remote_voice_test_push(client->voice_mixer, 2u, 0u, 1000) == BREAK_RUNTIME_OK && ok;
    ok = remote_voice_test_push(client->voice_mixer, 1u, 2u, 300) == BREAK_RUNTIME_OK && ok;
    ok = remote_voice_test_push(client->voice_mixer, 2u, 1u, 2000) == BREAK_RUNTIME_OK && ok;
    ok = remote_voice_test_push(client->voice_mixer, 1u, 4u, 500) == BREAK_RUNTIME_OK && ok;
    if (!ok) goto done;
    for (u64 now = 0u; now <= 30u; now += 10u) {
        bool ready = false;
        if (remote_voice_pop(client, now, &ready) != BREAK_RUNTIME_OK || !ready) {
            ok = false;
            goto done;
        }
    }
    ok = client->stats.voice_playback_frames == 4u &&
         client->stats.voice_playback_samples == 1920u &&
         client->stats.voice_playback_write_failures == 0u &&
         client->stats.voice_mixed_frames == 3u &&
         client->stats.voice_mixed_concealed == 1u && ok;
    {
        f32 rendered[3840];
        memset(rendered, 0, sizeof(rendered));
        if (audio_system_render(system, rendered, 1920u) != AUDIO_OK) {
            ok = false;
            goto done;
        }
        ok = fabsf(rendered[0] - 1100.0f / 32768.0f) < 1e-7f &&
             fabsf(rendered[1] - 1100.0f / 32768.0f) < 1e-7f &&
             fabsf(rendered[960] - 2000.0f / 32768.0f) < 1e-7f && ok;
        for (u32 i = 2880u; i < 3840u; ++i) ok = rendered[i] == 0.0f && ok;
    }
    {
        i16 silence[512];
        memset(silence, 0, sizeof(silence));
        for (u32 block = 0u; block < 32u; ++block) {
            u32 written = 0u;
            if (audio_pcm_stream_write_i16(system, client->voice_stream, silence, 512u,
                                           &written) != AUDIO_OK ||
                written != 512u) {
                ok = false;
                goto done;
            }
        }
        u32 queued = 0u;
        ok = audio_pcm_stream_queued(system, client->voice_stream, &queued) == AUDIO_OK &&
             queued == AUDIO_PCM_STREAM_FRAMES && ok;
        const u64 started = SnowNowMonotonicMs();
        const i16 one = 1;
        ok = remote_voice_write(client, client->voice_stream, &one, 1u) == BREAK_RUNTIME_FAILED &&
             client->stats.voice_playback_write_failures == 1u &&
             client->stats.voice_playback_frames == 4u &&
             client->stats.voice_playback_samples == 1920u && ok;
        const u64 elapsed = SnowNowMonotonicMs() - started;
        ok = elapsed >= 1900u && elapsed <= 5000u && ok;
    }

done:
    if (client && client->voice_stream) {
        (void)audio_pcm_stream_close(system, client->voice_stream);
        client->voice_stream = 0u;
    }
    if (client) break_voice_mixer_destroy(client->voice_mixer);
    audio_system_destroy(system);
    free(client);
    return ok;
}

static BreakRuntimeError remote_voice_test_fill(CoreAppVoice *capture, AudioSystem *reference) {
    f32 samples[CORE_APP_VOICE_FRAME_FRAMES] = {0};
    f32 rendered[CORE_APP_VOICE_FRAME_FRAMES * 2u];
    BreakRuntimeError result = core_app_voice_inject(capture, samples,
                                                     CORE_APP_VOICE_FRAME_FRAMES);
    if (result != BREAK_RUNTIME_OK) return result;
    if (audio_system_render(reference, rendered, CORE_APP_VOICE_FRAME_FRAMES) != AUDIO_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    return core_app_voice_pump(capture, 1u);
}

static bool remote_voice_close_for_test(u16 message_id, const void *payload, usize size,
                                        void *user) {
    CoreAppRemoteClient *client = (CoreAppRemoteClient *)user;
    (void)message_id;
    (void)payload;
    (void)size;
    (void)remote_voice_test_fill(client->config.voice_capture, client->config.voice_reference);
    return false;
}

bool core_app_remote_voice_close_boundary_self_test(void) {
    bool ok = false;
    AudioSystem *reference = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    CoreAppVoice *capture = NULL;
    CoreAppRemoteClient *client = (CoreAppRemoteClient *)calloc(1u, sizeof(*client));
    if (!reference || !client) goto done;
    const CoreAppVoiceConfig config = core_app_voice_default_config(reference,
                                                                     AUDIO_BACKEND_FAKE);
    if (core_app_voice_create(&config, &capture) != BREAK_RUNTIME_OK) goto done;
    client->config.voice_capture = capture;
    client->config.voice_reference = reference;
    client->send_terminal = true;
    if (core_app_voice_start(capture) != BREAK_RUNTIME_OK) goto done;
    for (u32 i = 0u; i < CORE_APP_VOICE_QUEUE_CAPACITY; ++i) {
        if (remote_voice_test_fill(capture, reference) != BREAK_RUNTIME_OK) goto done;
    }
    core_app_remote_set_message_send_for_test(remote_voice_close_for_test, client);
    const BreakRuntimeError result = remote_outbound_pop(client);
    core_app_remote_set_message_send_for_test(NULL, NULL);
    ok = result == BREAK_RUNTIME_CLOSED && client->stats.voice_capture_frames == 17u &&
         client->stats.voice_frames_sent == 0u && client->stats.voice_send_failures == 0u &&
         client->stats.voice_capture_frames - client->stats.voice_frames_sent ==
             CORE_APP_VOICE_QUEUE_CAPACITY + 1u;

done:
    core_app_remote_set_message_send_for_test(NULL, NULL);
    core_app_voice_destroy(capture);
    audio_system_destroy(reference);
    free(client);
    return ok;
}
#endif

static BreakRuntimeError remote_server_voice_pop(CoreAppRemoteClient *client, u64 now_ms,
                                                bool *out_ready) {
    BreakVoicePlayback playback;
    bool ready = false;
    *out_ready = false;
    BreakRuntimeError result = break_voice_receiver_pop(client->voice_server_receiver, now_ms,
                                                        &playback, &ready);
    if (result != BREAK_RUNTIME_OK || !ready) return result;
    if (playback.concealed) {
        client->stats.voice_server_concealed++;
    } else {
        client->stats.voice_server_frames++;
        for (u32 i = 0u; i < playback.sample_count; ++i) {
            const i32 sample = playback.samples[i];
            const u64 magnitude = (u64)(sample < 0 ? -sample : sample);
            if (magnitude > client->stats.voice_server_peak) {
                client->stats.voice_server_peak = magnitude;
            }
        }
    }
    if (client->voice_server_stream) {
        result = remote_voice_write(client, client->voice_server_stream,
                                    playback.samples, playback.sample_count);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    *out_ready = true;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_server_voice_tick(CoreAppRemoteClient *client, u64 now_ms) {
    if (!client->voice_server_receiver) return BREAK_RUNTIME_OK;
    for (u32 n = 0u; n < CORE_APP_REMOTE_VOICE_POPS_PER_STEP &&
                     now_ms >= client->voice_server_next_pop_ms;
         ++n) {
        bool ready = false;
        client->voice_server_next_pop_ms += CORE_APP_REMOTE_VOICE_FRAME_MS;
        const BreakRuntimeError result = remote_server_voice_pop(client, now_ms, &ready);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    if (now_ms >= client->voice_server_next_pop_ms) {
        client->voice_server_next_pop_ms = now_ms + CORE_APP_REMOTE_VOICE_FRAME_MS;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_server_voice_flush(CoreAppRemoteClient *client) {
    if (!client->voice_server_receiver) return BREAK_RUNTIME_OK;
    for (u32 n = 0u; n < CORE_APP_REMOTE_VOICE_FLUSH_POPS; ++n) {
        bool ready = false;
        const BreakRuntimeError result = remote_server_voice_pop(client, UINT64_MAX, &ready);
        if (result != BREAK_RUNTIME_OK) return result;
        if (!ready) break;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_server_voice_envelope(CoreAppRemoteClient *client,
                                                      const BreakNetEnvelope *envelope) {
    if (!client->config.voice_server_receive) return BREAK_RUNTIME_OK;
    if (envelope->protocol_version != 1u) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_INVALID;
    }
    if (!client->voice_server_receiver) {
        const BreakVoiceStreamConfig config = remote_voice_stream_config();
        const BreakRuntimeError created = break_voice_receiver_create(
            NULL, &config, &client->voice_server_receiver);
        if (created != BREAK_RUNTIME_OK) return created;
        client->voice_server_next_pop_ms = SnowNowMonotonicMs();
        if (remote_voice_stream_open(client, &client->voice_server_stream) != BREAK_RUNTIME_OK) {
            return BREAK_RUNTIME_FAILED;
        }
    }
    const BreakRuntimeError pushed = break_voice_receiver_push(
        client->voice_server_receiver, envelope->payload, (u32)envelope->payload_size);
    if (pushed == BREAK_RUNTIME_INVALID) {
        client->voice_server_rejected++;
        return BREAK_RUNTIME_OK;
    }
    if (pushed != BREAK_RUNTIME_OK) return pushed;
    return break_voice_receiver_pump(client->voice_server_receiver, 64u, SnowNowMonotonicMs());
}

static void remote_server_voice_refresh_stats(const CoreAppRemoteClient *client,
                                              CoreAppRemoteStats *out) {
    BreakVoiceReceiverStats receiver;
    memset(&receiver, 0, sizeof(receiver));
    if (client->voice_server_receiver) {
        (void)break_voice_receiver_stats(client->voice_server_receiver, &receiver);
    }
    out->voice_server_accepted = receiver.accepted;
    out->voice_server_invalid = receiver.invalid + client->voice_server_rejected;
}

static BreakRuntimeError remote_voice_tick(CoreAppRemoteClient *client, u64 now_ms) {
    const BreakRuntimeError server_result = remote_server_voice_tick(client, now_ms);
    if (server_result != BREAK_RUNTIME_OK) return server_result;
    if (!client->voice_mixer) return BREAK_RUNTIME_OK;
    for (u32 n = 0u; n < CORE_APP_REMOTE_VOICE_POPS_PER_STEP &&
                     now_ms >= client->voice_next_pop_ms;
         ++n) {
        bool ready = false;
        client->voice_next_pop_ms += CORE_APP_REMOTE_VOICE_FRAME_MS;
        const BreakRuntimeError result = remote_voice_pop(client, now_ms, &ready);
        if (result != BREAK_RUNTIME_OK) return result;
    }
    if (now_ms >= client->voice_next_pop_ms) {
        client->voice_next_pop_ms = now_ms + CORE_APP_REMOTE_VOICE_FRAME_MS;
    }
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError remote_voice_flush(CoreAppRemoteClient *client) {
    const BreakRuntimeError server_result = remote_server_voice_flush(client);
    if (server_result != BREAK_RUNTIME_OK) return server_result;
    if (!client->voice_mixer) return BREAK_RUNTIME_OK;
    for (u32 n = 0u; n < CORE_APP_REMOTE_VOICE_FLUSH_POPS; ++n) {
        bool ready = false;
        const BreakRuntimeError result = remote_voice_pop(client, UINT64_MAX, &ready);
        if (result != BREAK_RUNTIME_OK) return result;
        if (!ready) break;
    }
    return BREAK_RUNTIME_OK;
}

/* Voice is best effort: a relay that does not decode is counted and the
 * session goes on. A malformed frame inside a valid relay is counted by
 * the mixer's receiver as invalid. */
static BreakRuntimeError remote_voice_envelope(CoreAppRemoteClient *client,
                                               const BreakNetEnvelope *envelope) {
    u64 source = 0u;
    const u8 *frame = NULL;
    size_t frame_size = 0u;
    BreakRuntimeError result;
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
        config.stream = remote_voice_stream_config();
        config.max_sources = BREAK_VOICE_MIXER_MAX_SOURCES;
        config.idle_timeout_ms = CORE_APP_REMOTE_VOICE_IDLE_MS;
        if (break_voice_mixer_create(&config, &client->voice_mixer) != BREAK_RUNTIME_OK) {
            return BREAK_RUNTIME_FAILED;
        }
        client->voice_next_pop_ms = SnowNowMonotonicMs();
    }
    if (remote_voice_stream_open(client, &client->voice_stream) != BREAK_RUNTIME_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    result = break_voice_mixer_push(client->voice_mixer, source, frame, (u32)frame_size,
                                    SnowNowMonotonicMs());
    if (result == BREAK_RUNTIME_INVALID) {
        client->stats.voice_relay_invalid++;
        return BREAK_RUNTIME_OK;
    }
    return result == BREAK_RUNTIME_OVERLOAD ? BREAK_RUNTIME_OK : result;
}

static BreakRuntimeError remote_dispatch(CoreAppRemoteClient *client,
                                         const BreakNetEnvelope *envelope) {
    if (envelope->message_id == CORE_APP_SESSION_WELCOME_MESSAGE_ID) {
        client->stats.protocol_errors++;
        return BREAK_RUNTIME_REJECTED;
    }
    if (envelope->message_id == CORE_APP_SNAPSHOT_MESSAGE_ID) {
        CoreAppSnapshot snapshot;
        if (envelope->protocol_version != CORE_APP_SNAPSHOT_PROTOCOL_VERSION ||
            core_app_snapshot_decode((const u8 *)envelope->payload, envelope->payload_size,
                                     &snapshot) != CORE_APP_SNAPSHOT_OK) {
            client->stats.protocol_errors++;
            return BREAK_RUNTIME_INVALID;
        }
        BreakRuntimeError result = remote_core_snapshot(client, &snapshot);
        if (result != BREAK_RUNTIME_OK || !client->input) return result;
        result = core_app_remote_input_accept_snapshot(client->input, &snapshot);
        if (result == BREAK_RUNTIME_STALE || result == BREAK_RUNTIME_INVALID) {
            client->stats.protocol_errors++;
        }
        return result;
    }
    if (envelope->message_id == BREAK_NET_MESSAGE_ID_PREDICTION_SNAPSHOT) {
        return remote_move_snapshot(client, envelope);
    }
    if (envelope->message_id == BREAK_NET_MESSAGE_ID_PREDICTION_CONTEXT) {
        return remote_move_context(client, envelope);
    }
    if (envelope->message_id == BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT) {
        return remote_aspect_envelope(client, envelope);
    }
    if (envelope->message_id == BREAK_NET_MESSAGE_ID_COMBAT_EVENT) {
        return remote_combat_envelope(client, envelope);
    }
    if (envelope->message_id == BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA) {
        return remote_projectile_envelope(client, envelope);
    }
    if (envelope->message_id == BREAK_NET_MESSAGE_ID_WORLD_DELTA) {
        return remote_world_envelope(client, envelope);
    }
    if (envelope->message_id == BREAK_NET_MESSAGE_ID_CORE_VOICE) {
        return remote_server_voice_envelope(client, envelope);
    }
    if (envelope->message_id == CORE_APP_VOICE_RELAY_MESSAGE_ID) {
        return remote_voice_envelope(client, envelope);
    }
    if (envelope->message_id == CORE_APP_CLOCK_PROBE_MESSAGE_ID) {
        CoreAppClockProbe probe;
        if (envelope->protocol_version != 1u ||
            core_app_clock_probe_decode((const u8 *)envelope->payload,
                                        envelope->payload_size, &probe) != CORE_APP_SNAPSHOT_OK) {
            client->stats.protocol_errors++;
            return BREAK_RUNTIME_INVALID;
        }
        if (probe.kind == CORE_APP_CLOCK_PROBE_REQUEST) {
            BreakRuntimeError result = remote_answer_clock(client, &probe);
            if (result != BREAK_RUNTIME_OK) return result;
        }
    }
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_remote_open(const CoreAppRemoteConfig *config,
                                       CoreAppRemoteClient **out) {
    CoreAppRemoteClient *client;
    BreakRuntimeError result;
    bool nonzero_psk = false;
    if (out) *out = NULL;
    if (!out || !config || !config->host || config->host[0] == '\0' || config->port == 0u ||
        !config->ca_file || config->ca_file[0] == '\0' || config->io_timeout_ms == 0u ||
        (!config->cert_file) != (!config->key_file)) {
        return BREAK_RUNTIME_INVALID;
    }
    for (usize i = 0u; i < sizeof(config->psk); ++i) {
        nonzero_psk = nonzero_psk || config->psk[i] != 0u;
    }
    if (!nonzero_psk) return BREAK_RUNTIME_INVALID;
    client = (CoreAppRemoteClient *)calloc(1u, sizeof(*client));
    if (!client) return BREAK_RUNTIME_OOM;
    client->config = *config;
    client->config.host = NULL;
    client->config.ca_file = NULL;
    client->config.cert_file = NULL;
    client->config.key_file = NULL;
    client->config.scenario_path = NULL;
    client->config.input_bindings_path = NULL;
    client->next_sequence = 1u;
    if (!remote_copy_string(&client->config.host, config->host) ||
        !remote_copy_string(&client->config.ca_file, config->ca_file) ||
        !remote_copy_string(&client->config.cert_file, config->cert_file) ||
        !remote_copy_string(&client->config.key_file, config->key_file) ||
        !remote_copy_string(&client->config.scenario_path, config->scenario_path) ||
        !remote_copy_string(&client->config.input_bindings_path, config->input_bindings_path)) {
        core_app_remote_destroy(client);
        return BREAK_RUNTIME_OOM;
    }
    if (client->config.scenario_path || client->config.input_bindings_path) {
        result = core_app_remote_input_open(&client->input, client->config.scenario_path,
                                            client->config.input_bindings_path);
        if (result != BREAK_RUNTIME_OK) {
            core_app_remote_destroy(client);
            return result;
        }
        if (core_app_remote_input_set_invert_mouse(client->input,
                                                   client->config.invert_mouse) != BREAK_RUNTIME_OK ||
            core_app_remote_input_set_latch_interact(client->input,
                                                     client->config.level_users) !=
                BREAK_RUNTIME_OK ||
            core_app_remote_input_set_automatic_fire(client->input,
                                                     client->config.automatic_fire) !=
                BREAK_RUNTIME_OK) {
            core_app_remote_destroy(client);
            return BREAK_RUNTIME_FAILED;
        }
    }
    {
        BreakOnlineHandle source_handle = {1u, 1u};
        BreakOnlineHandle target_handle = {2u, 1u};
        if (!core_app_remote_combat_mirror_init(
                &client->combat, break_aspect_aoi_id(source_handle),
                break_aspect_aoi_id(target_handle))) {
            core_app_remote_destroy(client);
            return BREAK_RUNTIME_FAILED;
        }
    }
    *out = client;
    return BREAK_RUNTIME_OK;
}

CoreAppRemoteClient *core_app_remote_create(const CoreAppRemoteConfig *config) {
    CoreAppRemoteClient *client = NULL;
    (void)core_app_remote_open(config, &client);
    return client;
}

BreakRuntimeError core_app_remote_connect(CoreAppRemoteClient *client) {
    BreakNetEnvelope envelope;
    BreakRuntimeError result;
    u64 deadline;
    if (!client) return BREAK_RUNTIME_INVALID;
    if (client->failed) return BREAK_RUNTIME_FAILED;
    if (client->connected || client->socket || client->tls || client->stats.welcomes != 0u) {
        return BREAK_RUNTIME_INVALID;
    }
    result = remote_open_socket(client);
    if (result != BREAK_RUNTIME_OK) goto failed;
    result = remote_tls_handshake(client);
    if (result != BREAK_RUNTIME_OK) goto failed;

    deadline = remote_deadline(client->config.io_timeout_ms);
    result = remote_read_frame(client, &envelope, deadline);
    if (result == BREAK_RUNTIME_INVALID || result == BREAK_RUNTIME_REJECTED) {
        client->stats.protocol_errors++;
    }
    if (result != BREAK_RUNTIME_OK) goto failed;
    if (envelope.message_id != BREAK_NET_MESSAGE_ID_CHALLENGE ||
        envelope.protocol_version != 1u || envelope.payload_size != 16u) {
        client->stats.protocol_errors++;
        result = BREAK_RUNTIME_INVALID;
        goto failed;
    }
    memcpy(client->server_nonce, envelope.payload, 16u);
    result = remote_send_auth(client);
    if (result != BREAK_RUNTIME_OK) goto failed;

    result = remote_read_frame(client, &envelope, deadline);
    if (result == BREAK_RUNTIME_INVALID || result == BREAK_RUNTIME_REJECTED) {
        client->stats.protocol_errors++;
    }
    if (result != BREAK_RUNTIME_OK) goto failed;
    if (envelope.message_id != CORE_APP_SESSION_WELCOME_MESSAGE_ID ||
        envelope.protocol_version != 1u) {
        client->stats.protocol_errors++;
        result = BREAK_RUNTIME_REJECTED;
        goto failed;
    }
    if (core_app_session_welcome_decode((const u8 *)envelope.payload,
                                        envelope.payload_size,
                                        &client->stats.session_id) != CORE_APP_SNAPSHOT_OK) {
        client->stats.protocol_errors++;
        result = BREAK_RUNTIME_INVALID;
        goto failed;
    }
    client->stats.welcomes = 1u;
    client->connected = true;
    result = remote_outbound_start(client);
    if (result != BREAK_RUNTIME_OK) goto failed;
    return BREAK_RUNTIME_OK;

failed:
    client->failed = true;
    return result;
}

BreakRuntimeError core_app_remote_step(CoreAppRemoteClient *client) {
    BreakNetEnvelope envelope;
    BreakRuntimeError result;
    u32 timeout = client && client->config.io_timeout_ms < 10u
                      ? client->config.io_timeout_ms
                      : 10u;
    bool dispatch;
    if (!client) return BREAK_RUNTIME_INVALID;
    if (client->failed) return BREAK_RUNTIME_FAILED;
    if (!client->connected) return BREAK_RUNTIME_INVALID;
    result = remote_outbound_start(client);
    if (result != BREAK_RUNTIME_OK) {
        client->failed = true;
        return result;
    }
    result = remote_read_frame(client, &envelope, remote_deadline(timeout));
    dispatch = result == BREAK_RUNTIME_OK;
    if (result == BREAK_RUNTIME_TIMEOUT) {
        result = BREAK_RUNTIME_OK;
    } else if (result != BREAK_RUNTIME_OK) {
        if (result == BREAK_RUNTIME_INVALID || result == BREAK_RUNTIME_REJECTED) {
            client->stats.protocol_errors++;
        }
    }
    if (dispatch) {
        result = remote_dispatch(client, &envelope);
        BreakRuntimeError refresh_result = remote_projectile_refresh(client);
        if (refresh_result != BREAK_RUNTIME_OK) result = refresh_result;
    }
    {
        const BreakRuntimeError voice_result = remote_voice_tick(client, SnowNowMonotonicMs());
        if (voice_result != BREAK_RUNTIME_OK && result == BREAK_RUNTIME_OK) result = voice_result;
    }
    if (result == BREAK_RUNTIME_OK) result = remote_outbound_tick(client);
    if (result == BREAK_RUNTIME_OK) result = remote_pump_input(client);
    if (result == BREAK_RUNTIME_OK) result = remote_pump_move(client);
    remote_input_refresh_stats(client);
    if (result != BREAK_RUNTIME_OK) client->failed = true;
    return result;
}

BreakRuntimeError core_app_remote_run(CoreAppRemoteClient *client,
                                      u64 target_packets, FILE *trace) {
    BreakRuntimeError result = BREAK_RUNTIME_OK;
    u64 quit_deadline = 0u;
    if (!client) return BREAK_RUNTIME_INVALID;
    client->trace = trace;
    if (client->failed) {
        result = BREAK_RUNTIME_FAILED;
    } else if (!client->connected) {
        result = core_app_remote_connect(client);
    }
    if (result == BREAK_RUNTIME_OK) {
        result = remote_outbound_start(client);
        if (result != BREAK_RUNTIME_OK) client->failed = true;
    }
    while (result == BREAK_RUNTIME_OK &&
           (target_packets == 0u || client->stats.applied_packets < target_packets)) {
        if (target_packets == 0u && client->config.scenario_path) {
            if (core_app_remote_input_done(client->input)) {
                if (!client->config.level_users) break;
                client->move_draining = true;
                if (remote_move_drained(client)) break;
            }
            if (client->stats.fire_quit_requested != 0u || client->move_draining) {
                if (quit_deadline == 0u) {
                    quit_deadline = remote_deadline(client->config.io_timeout_ms);
                } else if (SnowNowMonotonicMs() >= quit_deadline) {
                    client->fire_timeouts++;
                    client->failed = true;
                    result = BREAK_RUNTIME_TIMEOUT;
                    break;
                }
            }
        }
        result = core_app_remote_step(client);
    }
    {
        const BreakRuntimeError outbound_result =
            remote_outbound_stop(client, result == BREAK_RUNTIME_OK);
        if (outbound_result != BREAK_RUNTIME_OK &&
            (result == BREAK_RUNTIME_OK || result == BREAK_RUNTIME_CLOSED ||
             result == BREAK_RUNTIME_FAILED || result == BREAK_RUNTIME_REJECTED)) {
            result = outbound_result;
            client->failed = true;
        }
    }
    if (result == BREAK_RUNTIME_CLOSED && target_packets == 0u &&
        client->stats.applied_packets != 0u &&
        (!client->config.scenario_path || core_app_remote_input_done(client->input)) &&
        (!client->config.level_users || remote_move_drained(client))) {
        result = BREAK_RUNTIME_OK;
    }
    {
        BreakRuntimeError refresh_result = remote_projectile_refresh(client);
        if (refresh_result != BREAK_RUNTIME_OK && result == BREAK_RUNTIME_OK) {
            result = refresh_result;
            client->failed = true;
        }
    }
    {
        const BreakRuntimeError voice_result = remote_voice_flush(client);
        if (voice_result != BREAK_RUNTIME_OK && result == BREAK_RUNTIME_OK) {
            result = voice_result;
            client->failed = true;
        }
    }
    BreakVoiceMixerStats voice;
    memset(&voice, 0, sizeof(voice));
    if (client->voice_mixer) (void)break_voice_mixer_stats(client->voice_mixer, &voice);
    remote_server_voice_refresh_stats(client, &client->stats);
    core_app_remote_aspect_write_stats(client->aspect, &client->stats);
    client->stats.combat_health_sequence = client->aspect ? client->combat_health_sequence : 0u;
    remote_input_refresh_stats(client);
    if (trace &&
        break_trace_core_app_fprintf(
            trace,
            "COREAPPTRACE version=1 event=network_client_stats session=%llu level=%llu"
            " snapshot=%llu tick=%llu applied=%llu rebased=%llu acks=%llu"
            " need_full=%llu errors=%llu entities=%lu projectile_spawned=%llu"
            " projectile_retired=%llu projectile_stale=%llu projectile_rejected=%llu"
            " projectile_overloaded=%llu projectile_active=%llu projectile_level=%llu"
            " projectile_initializations=%llu projectile_rebaselines=%llu"
            " combat_shots=%llu combat_damage_events=%llu combat_death_events=%llu"
            " combat_revive_events=%llu combat_duplicates=%llu combat_event_highwater=%llu"
            " combat_target=%llu combat_health_level=%llu combat_health=%d combat_dead=%u"
            " combat_health_valid=%u aspect_initializations=%llu aspect_applied_packets=%llu"
            " aspect_rejected_packets=%llu aspect_drained_packets=%llu"
            " aspect_duplicate_fragments=%llu aspect_pending_bytes=%llu"
            " aspect_pending_completions=%llu aspect_target=%llu aspect_record_epoch=%llu"
            " aspect_observed_sequence=%llu aspect_health=%d aspect_flags=%u"
            " aspect_health_valid=%u combat_health_sequence=%llu combat_aspect_converged=%llu"
            " combat_aspect_convergences=%llu fire_edges=%llu fire_requests_sent=%llu"
            " fire_shot_acks=%llu fire_view_waits=%llu fire_timeouts=%llu fire_pending=%llu"
            " fire_quit_requested=%u move_last_tick=%llu move_batches_sent=%llu"
            " move_snapshots=%llu move_acked_tick=%llu move_window_full=%llu"
            " move_character_valid=%u move_character_x=%.9g move_character_y=%.9g"
            " move_character_z=%.9g move_contexts=%llu move_context_revision=%llu"
            " move_context_matched=%llu move_context_mismatched=%llu"
            " move_context_pending=%llu predict_valid=%u predict_inputs=%llu"
            " predict_reconciles=%llu predict_corrections=%llu predict_replayed=%llu"
            " predict_converged=%llu predict_failures=%llu predict_deferred=%llu"
            " predict_aligned=%llu predict_aligned_mispredicted=%llu"
            " predict_x=%.9g predict_idle_steps=%llu predict_timing_resyncs=%llu"
            " view_sent=%llu view_yaw=%u view_pitch=%d voice_relays=%llu"
            " voice_relay_invalid=%llu voice_sources=%u voice_sources_refused=%llu"
            " voice_accepted=%llu voice_invalid=%llu voice_mixed_frames=%llu"
            " voice_mixed_concealed=%llu voice_clipped=%llu voice_peak=%llu"
            " voice_playback_frames=%llu voice_playback_samples=%llu"
            " voice_playback_write_failures=%llu voice_server_accepted=%llu"
            " voice_server_invalid=%llu voice_server_frames=%llu"
            " voice_server_concealed=%llu voice_server_peak=%llu"
            " voice_capture_frames=%llu voice_frames_sent=%llu"
            " voice_sequence_gaps=%llu voice_send_failures=%llu"
            " aspect_source_identity=%llu aspect_target_identity=%llu"
            " fire_repeats=%llu fire_backpressure=%llu\n",
            (unsigned long long)client->stats.session_id,
            (unsigned long long)client->stats.level_generation,
            (unsigned long long)client->stats.snapshot_id,
            (unsigned long long)client->stats.snapshot_tick,
            (unsigned long long)client->stats.applied_packets,
            (unsigned long long)client->stats.level_rebaselines,
            (unsigned long long)client->stats.acks_sent,
            (unsigned long long)client->stats.need_full_sent,
            (unsigned long long)client->stats.protocol_errors,
            (unsigned long)client->stats.entity_count,
            (unsigned long long)client->stats.projectile_spawned,
            (unsigned long long)client->stats.projectile_retired,
            (unsigned long long)client->stats.projectile_stale,
            (unsigned long long)client->stats.projectile_rejected,
            (unsigned long long)client->stats.projectile_overloaded,
            (unsigned long long)client->stats.projectile_active,
            (unsigned long long)client->stats.projectile_level,
            (unsigned long long)client->stats.projectile_initializations,
            (unsigned long long)client->stats.projectile_rebaselines,
            (unsigned long long)client->stats.combat_shots,
            (unsigned long long)client->stats.combat_damage_events,
            (unsigned long long)client->stats.combat_death_events,
            (unsigned long long)client->stats.combat_revive_events,
            (unsigned long long)client->stats.combat_duplicates,
            (unsigned long long)client->stats.combat_event_highwater,
            (unsigned long long)client->stats.combat_target,
            (unsigned long long)client->stats.combat_health_level,
            (int)client->stats.combat_health, (unsigned int)client->stats.combat_dead,
            (unsigned int)client->stats.combat_health_valid,
            (unsigned long long)client->stats.aspect_initializations,
            (unsigned long long)client->stats.aspect_applied_packets,
            (unsigned long long)client->stats.aspect_rejected_packets,
            (unsigned long long)client->stats.aspect_drained_packets,
            (unsigned long long)client->stats.aspect_duplicate_fragments,
            (unsigned long long)client->stats.aspect_pending_bytes,
            (unsigned long long)client->stats.aspect_pending_completions,
            (unsigned long long)client->stats.aspect_target,
            (unsigned long long)client->stats.aspect_record_epoch,
            (unsigned long long)client->stats.aspect_observed_sequence,
            (int)client->stats.aspect_health, (unsigned int)client->stats.aspect_flags,
            (unsigned int)client->stats.aspect_health_valid,
            (unsigned long long)client->stats.combat_health_sequence,
            (unsigned long long)client->stats.combat_aspect_converged,
            (unsigned long long)client->stats.combat_aspect_convergences,
            (unsigned long long)client->stats.fire_edges,
            (unsigned long long)client->stats.fire_requests_sent,
            (unsigned long long)client->stats.fire_shot_acks,
            (unsigned long long)client->stats.fire_view_waits,
            (unsigned long long)client->stats.fire_timeouts,
            (unsigned long long)client->stats.fire_pending,
            (unsigned int)client->stats.fire_quit_requested,
            (unsigned long long)client->stats.move_last_tick,
            (unsigned long long)client->stats.move_batches_sent,
            (unsigned long long)client->stats.move_snapshots,
            (unsigned long long)client->stats.move_acked_tick,
            (unsigned long long)client->stats.move_window_full,
            (unsigned int)client->stats.move_character_valid,
            (double)client->stats.move_character_x, (double)client->stats.move_character_y,
            (double)client->stats.move_character_z,
            (unsigned long long)client->stats.move_contexts,
            (unsigned long long)client->stats.move_context_revision,
            (unsigned long long)client->stats.move_context_matched,
            (unsigned long long)client->stats.move_context_mismatched,
            (unsigned long long)client->stats.move_context_pending,
            (unsigned int)client->stats.predict_valid,
            (unsigned long long)client->stats.predict_inputs,
            (unsigned long long)client->stats.predict_reconciles,
            (unsigned long long)client->stats.predict_corrections,
            (unsigned long long)client->stats.predict_replayed,
            (unsigned long long)client->stats.predict_converged,
            (unsigned long long)client->stats.predict_failures,
            (unsigned long long)client->stats.predict_deferred,
            (unsigned long long)client->stats.predict_aligned,
            (unsigned long long)client->stats.predict_aligned_mispredicted,
            (double)client->stats.predict_x,
            (unsigned long long)client->stats.predict_idle_steps,
            (unsigned long long)client->stats.predict_timing_resyncs,
            (unsigned long long)client->stats.view_sent,
            (unsigned int)client->stats.view_yaw, (int)client->stats.view_pitch,
            (unsigned long long)client->stats.voice_relays,
            (unsigned long long)client->stats.voice_relay_invalid,
            (unsigned int)voice.sources, (unsigned long long)voice.sources_refused,
            (unsigned long long)voice.accepted, (unsigned long long)voice.invalid,
            (unsigned long long)client->stats.voice_mixed_frames,
            (unsigned long long)client->stats.voice_mixed_concealed,
            (unsigned long long)voice.clipped_samples,
            (unsigned long long)client->stats.voice_peak,
            (unsigned long long)client->stats.voice_playback_frames,
            (unsigned long long)client->stats.voice_playback_samples,
            (unsigned long long)client->stats.voice_playback_write_failures,
            (unsigned long long)client->stats.voice_server_accepted,
            (unsigned long long)client->stats.voice_server_invalid,
            (unsigned long long)client->stats.voice_server_frames,
            (unsigned long long)client->stats.voice_server_concealed,
            (unsigned long long)client->stats.voice_server_peak,
            (unsigned long long)client->stats.voice_capture_frames,
            (unsigned long long)client->stats.voice_frames_sent,
            (unsigned long long)client->stats.voice_sequence_gaps,
            (unsigned long long)client->stats.voice_send_failures,
            (unsigned long long)client->stats.aspect_source_identity,
            (unsigned long long)client->stats.aspect_target_identity,
            (unsigned long long)client->stats.fire_repeats,
            (unsigned long long)client->stats.fire_backpressure) < 0 &&
        result == BREAK_RUNTIME_OK) {
        result = BREAK_RUNTIME_FAILED;
        client->failed = true;
    }
    client->trace = NULL;
    return result;
}

const World *core_app_remote_world(const CoreAppRemoteClient *client) {
    return client ? client->presentation_world : NULL;
}

const World *core_app_remote_prediction_world(const CoreAppRemoteClient *client) {
    Entity own;
    if (!client) return NULL;
    if (client->predictor && client->prediction_state_valid && client->prediction_world &&
        remote_own_slot(client, &own)) {
        return client->prediction_world;
    }
    return client->presentation_world;
}

bool core_app_remote_combat_state(const CoreAppRemoteClient *client,
                                  BreakNetEntityId target,
                                  CoreAppRemoteCombatState *out) {
    if (!client) {
        if (out) memset(out, 0, sizeof(*out));
        return false;
    }
    return core_app_remote_combat_mirror_state(&client->combat, target, out);
}

bool core_app_remote_aspect_state(const CoreAppRemoteClient *client,
                                  BreakNetEntityId target,
                                  CoreAppRemoteAspectState *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!client || !out || target != client->combat.target.target) return false;
    return core_app_remote_aspect_receiver_state(client->aspect, out);
}

void core_app_remote_stats(const CoreAppRemoteClient *client, CoreAppRemoteStats *out) {
    if (!out) return;
    if (client) {
        *out = client->stats;
        remote_server_voice_refresh_stats(client, out);
        out->tls_mirror_bytes = client->tls
                                    ? SnowNetworkBufferLength(SnowSslRecvBuffer(client->tls))
                                    : 0u;
        out->plaintext_bytes = client->plain ? SnowNetworkBufferLength(client->plain) : 0u;
    } else {
        memset(out, 0, sizeof(*out));
    }
}

void core_app_remote_destroy(CoreAppRemoteClient *client) {
    if (!client) return;
    if (client->config.voice_capture) {
        (void)core_app_voice_stop(client->config.voice_capture);
        client->voice_capture_active = false;
    }
    core_app_remote_input_destroy(client->input);
    client->input = NULL;
    break_prediction_destroy(client->predictor);
    client->predictor = NULL;
    client->prediction_state_valid = false;
    memset(&client->prediction_observation, 0, sizeof(client->prediction_observation));
    physics_replay_context_history_destroy(client->move_contexts);
    client->move_contexts = NULL;
    physics_replay_context_world_destroy(client->move_context_world);
    client->move_context_world = NULL;
    core_app_remote_aspect_destroy(client->aspect);
    client->aspect = NULL;
    break_session_manager_destroy(client->projectile_manager);
    client->projectile_manager = NULL;
    if (break_projectile_session_destroy(client->projectile_receiver) !=
        BREAK_PROJECTILE_REPLICA_OK) {
        client->failed = true;
    }
    client->projectile_receiver = NULL;
    if (client->voice_server_stream) {
        (void)audio_pcm_stream_close(client->config.voice_playback, client->voice_server_stream);
        client->voice_server_stream = 0u;
    }
    if (client->voice_stream) {
        (void)audio_pcm_stream_close(client->config.voice_playback, client->voice_stream);
        client->voice_stream = 0u;
    }
    break_voice_mixer_destroy(client->voice_mixer);
    client->voice_mixer = NULL;
    break_voice_receiver_destroy(client->voice_server_receiver);
    client->voice_server_receiver = NULL;
    break_world_session_destroy(client->world_session);
    world_destroy(client->prediction_world);
    world_destroy(client->presentation_world);
    break_schema_registry_destroy(client->world_schemas);
    SnowNetworkBufferDestroy(client->plain);
    SnowNetworkBufferDestroy(client->tls_out);
    SnowSslFree(client->tls);
    SnowSslCtxFree(client->tls_context);
    SnowPollerDestroy(client->poller);
    SnowSocketFree(client->socket);
    free((void *)client->config.host);
    free((void *)client->config.ca_file);
    free((void *)client->config.cert_file);
    free((void *)client->config.key_file);
    free((void *)client->config.scenario_path);
    free((void *)client->config.input_bindings_path);
    memset(client, 0, sizeof(*client));
    free(client);
}
