#include "core_app_remote.h"

#include "core_app_network.h"

#include <crypto/break_crypto.h>
#include <network/break_net_envelope.h>
#include <snow/common.h>
#include <snow/network_buffer.h>
#include <snow/openssl.h>
#include <snow/socket.h>
#include <snow/socket_async.h>

#include <limits.h>
#include <stdlib.h>
#include <string.h>

struct CoreAppRemoteClient {
    CoreAppRemoteConfig config;
    CoreAppRemoteStats stats;
    SnowSocket *socket;
    SnowPoller *poller;
    SnowSslCtx *tls_context;
    SnowSsl *tls;
    SnowNetworkBuffer *plain;
    SnowNetworkBuffer *tls_out;
    BreakNetEnvelopeContext decode_context;
    u32 next_sequence;
    u8 server_nonce[16];
    u8 frame[BREAK_NET_ENVELOPE_MAX_SIZE];
    bool connected;
    bool failed;
};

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
                                         bool write, int timeout_ms) {
    SnowPollEvent events[4];
    uint32_t wanted = write ? kSnowPollWrite : kSnowPollRead;
    u64 deadline = timeout_ms < 0 ? UINT64_MAX : remote_deadline((u32)timeout_ms);
    bool first = true;
    if (!socket || !poller ||
        SnowPollerMod(poller, SnowSocketGetFd(socket), wanted, 0u) != SNOW_OK) {
        return BREAK_RUNTIME_INVALID;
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
            if (events[i].fd != SnowSocketGetFd(socket)) continue;
            if ((write && SnowPollEventIsWritable(&events[i])) ||
                (!write && SnowPollEventIsReadable(&events[i]))) {
                return BREAK_RUNTIME_OK;
            }
            if (SnowPollEventIsError(&events[i]) || SnowPollEventIsHup(&events[i])) {
                return BREAK_RUNTIME_CLOSED;
            }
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
        result = remote_wait_for(socket, poller, true, remote_remaining_ms(deadline));
        if (result != BREAK_RUNTIME_OK) goto done;
        status = SnowSocketConnectCheck(socket);
    }
    if (status != SNOW_OK) {
        result = BREAK_RUNTIME_FAILED;
        goto done;
    }
    if (!poller && SnowPollerCreate(&poller) != SNOW_OK) goto done;
    if ((status = SnowSocketIsValid(socket) ? SNOW_OK : SNOW_ERR_IO) != SNOW_OK) goto done;
    if (SnowPollerMod(poller, SnowSocketGetFd(socket), kSnowPollRead, 0u) == SNOW_ERR_NOTFOUND &&
        SnowPollerAdd(poller, SnowSocketGetFd(socket), kSnowPollRead, 0u) != SNOW_OK) {
        goto done;
    }
    client->socket = socket;
    client->poller = poller;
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
    if (size == 0u) return BREAK_RUNTIME_OK;
    bytes = (u8 *)malloc(size);
    if (!bytes) return BREAK_RUNTIME_OOM;
    if (SnowNetworkBufferCopyTo(out, bytes, size, &copied) != SNOW_OK || copied != size) {
        goto done;
    }
    while (offset < size) {
        usize sent = 0u;
        SnowStatus status = SnowSocketSend(client->socket, bytes + offset, size - offset,
                                           0, &sent);
        if (status == SNOW_OK) {
            if (sent == 0u) goto done;
            offset += sent;
            continue;
        }
        if (status != SNOW_ERR_AGAIN) goto done;
        result = remote_wait_for(client->socket, client->poller, true,
                                 remote_remaining_ms(deadline));
        if (result != BREAK_RUNTIME_OK) goto done;
    }
    SnowNetworkBufferClear(out);
    result = BREAK_RUNTIME_OK;

done:
    free(bytes);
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

static BreakRuntimeError remote_read_packet(CoreAppRemoteClient *client,
                                            u64 deadline, bool handshake) {
    u8 bytes[4096];
    usize received = 0u;
    SnowStatus status;
    BreakRuntimeError result = remote_wait_for(client->socket, client->poller, false,
                                               remote_remaining_ms(deadline));
    if (result != BREAK_RUNTIME_OK) return result;
    status = SnowSocketRecv(client->socket, bytes, sizeof(bytes), 0, &received);
    if (status == SNOW_ERR_AGAIN) return BREAK_RUNTIME_OK;
    if (status != SNOW_OK) return BREAK_RUNTIME_FAILED;
    if (received == 0u) return BREAK_RUNTIME_CLOSED;
    if (handshake) {
        return SnowSslDoHandshake(client->tls, client->tls_out, bytes, received) == 0
                   ? BREAK_RUNTIME_OK
                   : BREAK_RUNTIME_FAILED;
    }
    return SnowSslRead(client->tls, bytes, received, client->plain) == 0
               ? BREAK_RUNTIME_OK
               : BREAK_RUNTIME_FAILED;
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
        if (SnowSslIsHandshaked(client->tls)) return BREAK_RUNTIME_OK;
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
    return remote_send_envelope(client, CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u,
                                payload, size);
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
        client->stats.core_snapshots++;
        return BREAK_RUNTIME_OK;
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

CoreAppRemoteClient *core_app_remote_create(const CoreAppRemoteConfig *config) {
    CoreAppRemoteClient *client;
    bool nonzero_psk = false;
    if (!config || !config->host || config->host[0] == '\0' || config->port == 0u ||
        !config->ca_file || config->ca_file[0] == '\0' || config->io_timeout_ms == 0u ||
        (!config->cert_file) != (!config->key_file)) {
        return NULL;
    }
    for (usize i = 0u; i < sizeof(config->psk); ++i) {
        nonzero_psk = nonzero_psk || config->psk[i] != 0u;
    }
    if (!nonzero_psk) return NULL;
    client = (CoreAppRemoteClient *)calloc(1u, sizeof(*client));
    if (!client) return NULL;
    client->config = *config;
    client->config.host = NULL;
    client->config.ca_file = NULL;
    client->config.cert_file = NULL;
    client->config.key_file = NULL;
    client->next_sequence = 1u;
    if (!remote_copy_string(&client->config.host, config->host) ||
        !remote_copy_string(&client->config.ca_file, config->ca_file) ||
        !remote_copy_string(&client->config.cert_file, config->cert_file) ||
        !remote_copy_string(&client->config.key_file, config->key_file)) {
        core_app_remote_destroy(client);
        return NULL;
    }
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
    if (result != BREAK_RUNTIME_OK) goto failed;
    if (envelope.message_id != BREAK_NET_MESSAGE_ID_CHALLENGE ||
        envelope.protocol_version != 1u || envelope.payload_size != 16u) {
        result = BREAK_RUNTIME_INVALID;
        goto failed;
    }
    memcpy(client->server_nonce, envelope.payload, 16u);
    result = remote_send_auth(client);
    if (result != BREAK_RUNTIME_OK) goto failed;

    result = remote_read_frame(client, &envelope, deadline);
    if (result != BREAK_RUNTIME_OK) goto failed;
    if (envelope.message_id != CORE_APP_SESSION_WELCOME_MESSAGE_ID ||
        envelope.protocol_version != 1u) {
        result = BREAK_RUNTIME_REJECTED;
        goto failed;
    }
    if (core_app_session_welcome_decode((const u8 *)envelope.payload,
                                        envelope.payload_size,
                                        &client->stats.session_id) != CORE_APP_SNAPSHOT_OK) {
        result = BREAK_RUNTIME_INVALID;
        goto failed;
    }
    client->stats.welcomes = 1u;
    client->connected = true;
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
    if (!client) return BREAK_RUNTIME_INVALID;
    if (client->failed) return BREAK_RUNTIME_FAILED;
    if (!client->connected) return BREAK_RUNTIME_INVALID;
    result = remote_read_frame(client, &envelope, remote_deadline(timeout));
    if (result == BREAK_RUNTIME_TIMEOUT) return BREAK_RUNTIME_OK;
    if (result != BREAK_RUNTIME_OK) {
        if (result == BREAK_RUNTIME_INVALID || result == BREAK_RUNTIME_REJECTED) {
            client->stats.protocol_errors++;
        }
        client->failed = true;
        return result;
    }
    result = remote_dispatch(client, &envelope);
    if (result != BREAK_RUNTIME_OK) client->failed = true;
    return result;
}

const World *core_app_remote_world(const CoreAppRemoteClient *client) {
    (void)client;
    return NULL;
}

void core_app_remote_stats(const CoreAppRemoteClient *client, CoreAppRemoteStats *out) {
    if (!out) return;
    if (client) {
        *out = client->stats;
    } else {
        memset(out, 0, sizeof(*out));
    }
}

void core_app_remote_destroy(CoreAppRemoteClient *client) {
    if (!client) return;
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
    memset(client, 0, sizeof(*client));
    free(client);
}
