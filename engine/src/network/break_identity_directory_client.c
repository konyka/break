#include "network/break_identity_directory_client.h"

#include "crypto/break_crypto.h"
#include "network/break_identity_directory_socket.h"
#include "network/break_net_envelope.h"
#include "platform/time.h"

#include <openssl/bio.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <limits.h>
#include <stdlib.h>
#include <string.h>

#define DIRECTORY_CONNECTION_TIMEOUT_MS UINT64_C(2000)
#define DIRECTORY_BOOTSTRAP_TIMEOUT_MS UINT64_C(5000)
#define DIRECTORY_BOOTSTRAP_RETRY_US 20000u
#define DIRECTORY_EVENT_CAPACITY 4u
#define DIRECTORY_IO_BUDGET 4u
#define DIRECTORY_RANDOM_ATTEMPTS 8u
#define DIRECTORY_CORRELATION_CAPACITY 1024u

#ifdef BREAK_NET_TESTING
#define DIRECTORY_WRITE_TRACE_CAPACITY 4u
#define DIRECTORY_WRITE_TRACE_DATA_SIZE 128u
#endif

typedef enum DirectoryConnectionState {
    DIRECTORY_DISCONNECTED = 0,
    DIRECTORY_TCP_CONNECTING,
    DIRECTORY_TLS_HANDSHAKING,
    DIRECTORY_READY
} DirectoryConnectionState;

struct BreakIdentityDirectoryClient {
    char *address;
    u16 port;
    char *ca_file;
    char *cert_file;
    char *key_file;
    char *server_name;
    BreakIdentityDirectoryClockMsFn clock_ms;
    void *clock_user;
    BreakIdentityDirectoryRandomFn random;
    void *random_user;
    SSL_CTX *tls_context;
    BIO_METHOD *bio_method;
    BreakIdentityDirectorySocket *socket;
    SSL *tls;
    BreakNetMessageRegistry registry;
    BreakNetEnvelopeContext decode_context;
    DirectoryConnectionState state;
    u64 generation;
    u64 connection_started_ms;
    u64 request_started_ms;
    u64 request_correlation;
    u64 used_correlations[DIRECTORY_CORRELATION_CAPACITY];
    u32 correlation_count;
    u16 request_message_id;
    bool request_active;
    bool tx_active;
    u32 next_sequence;
    u8 tx[BREAK_NET_ENVELOPE_MAX_SIZE];
    usize tx_size;
    usize tx_sent;
    u8 rx[BREAK_NET_ENVELOPE_MAX_SIZE];
    usize rx_size;
    BreakIdentityDirectoryClientEvent events[DIRECTORY_EVENT_CAPACITY];
    u32 event_head;
    u32 event_count;
    bool bootstrap_active;
    bool bootstrap_complete;
    u64 bootstrap_started_ms;
    BreakIdentityDirectorySnapshot bootstrap_snapshot;
    BreakIdentityDirectoryClientStats statistics;
#ifdef BREAK_NET_TESTING
    int write_wants[2];
    usize write_want_count;
    const void *write_buffers[DIRECTORY_WRITE_TRACE_CAPACITY];
    usize write_sizes[DIRECTORY_WRITE_TRACE_CAPACITY];
    u8 write_data[DIRECTORY_WRITE_TRACE_CAPACITY][DIRECTORY_WRITE_TRACE_DATA_SIZE];
    usize write_count;
    bool override_verify_result;
    long verify_result;
    int read_error;
#endif
};

static char *directory_copy_string(const char *source)
{
    char *copy;
    usize size;
    if (source == NULL) return NULL;
    size = strlen(source) + 1u;
    copy = malloc(size);
    if (copy != NULL) memcpy(copy, source, size);
    return copy;
}

static int directory_password(char *buffer, int size, int writing, void *user)
{
    (void)writing;
    (void)user;
    if (buffer != NULL && size > 0) buffer[0] = '\0';
    return 0;
}

static int directory_bio_write(BIO *bio, const char *data, int size)
{
    BreakIdentityDirectorySocket *socket = BIO_get_data(bio);
    isize result;
    BIO_clear_retry_flags(bio);
    result = break_identity_directory_socket_write(socket, data, size > 0 ? (usize)size : 0u);
    if (result == BREAK_IDENTITY_DIRECTORY_SOCKET_IO_WOULD_BLOCK) {
        BIO_set_retry_write(bio);
        return -1;
    }
    if (result == BREAK_IDENTITY_DIRECTORY_SOCKET_IO_ERROR) return -1;
    return (int)result;
}

static int directory_bio_read(BIO *bio, char *out, int size)
{
    BreakIdentityDirectorySocket *socket = BIO_get_data(bio);
    isize result;
    BIO_clear_retry_flags(bio);
    result = break_identity_directory_socket_read(socket, out, size > 0 ? (usize)size : 0u);
    if (result == BREAK_IDENTITY_DIRECTORY_SOCKET_IO_WOULD_BLOCK) {
        BIO_set_retry_read(bio);
        return -1;
    }
    if (result == BREAK_IDENTITY_DIRECTORY_SOCKET_IO_ERROR) return -1;
    return (int)result;
}

static long directory_bio_ctrl(BIO *bio, int command, long number, void *pointer)
{
    (void)bio;
    (void)number;
    (void)pointer;
    return command == BIO_CTRL_FLUSH ? 1L : 0L;
}

static BIO_METHOD *directory_create_bio_method(void)
{
    BIO_METHOD *method = BIO_meth_new(BIO_TYPE_SOURCE_SINK, "break identity directory socket");
    if (method == NULL || BIO_meth_set_write(method, directory_bio_write) != 1 ||
        BIO_meth_set_read(method, directory_bio_read) != 1 ||
        BIO_meth_set_ctrl(method, directory_bio_ctrl) != 1) {
        BIO_meth_free(method);
        return NULL;
    }
    return method;
}

static void directory_clear_request(BreakIdentityDirectoryClient *client)
{
    client->request_active = false;
    client->request_message_id = 0u;
    client->request_correlation = 0u;
    client->request_started_ms = 0u;
    client->tx_active = false;
    client->tx_size = 0u;
    client->tx_sent = 0u;
}

static void directory_close_transport(BreakIdentityDirectoryClient *client)
{
    SSL_free(client->tls);
    client->tls = NULL;
    break_identity_directory_socket_close(client->socket);
    client->socket = NULL;
    client->state = DIRECTORY_DISCONNECTED;
    client->connection_started_ms = 0u;
    client->rx_size = 0u;
    client->next_sequence = 1u;
    memset(&client->decode_context, 0, sizeof(client->decode_context));
    directory_clear_request(client);
}

static void directory_clear_events(BreakIdentityDirectoryClient *client)
{
    client->event_head = 0u;
    client->event_count = 0u;
}

static void directory_push_event(BreakIdentityDirectoryClient *client,
                                 const BreakIdentityDirectoryClientEvent *event)
{
    u32 tail = (client->event_head + client->event_count) % DIRECTORY_EVENT_CAPACITY;
    client->events[tail] = *event;
    ++client->event_count;
}

static BreakIdentityDirectoryClientResult directory_overload(
    BreakIdentityDirectoryClient *client)
{
    BreakIdentityDirectoryClientEvent event;
    u64 generation = client->generation;
    ++client->statistics.overloads;
    directory_clear_events(client);
    directory_close_transport(client);
    memset(&event, 0, sizeof(event));
    event.generation = generation;
    event.type = BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_FAULT;
    event.result = BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD;
    directory_push_event(client, &event);
    event.type = BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_DISCONNECTED;
    directory_push_event(client, &event);
    return BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD;
}

static bool directory_emit_event(BreakIdentityDirectoryClient *client,
                                 const BreakIdentityDirectoryClientEvent *event)
{
    if (client->event_count == DIRECTORY_EVENT_CAPACITY) {
        (void)directory_overload(client);
        return false;
    }
    directory_push_event(client, event);
    return true;
}

static BreakIdentityDirectoryClientResult directory_fail(
    BreakIdentityDirectoryClient *client, BreakIdentityDirectoryClientResult result)
{
    BreakIdentityDirectoryClientEvent event;
    u64 generation = client->generation;
    if (result == BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT) ++client->statistics.timeouts;
    if (result == BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED) ++client->statistics.tls_failures;
    if (result == BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED) {
        ++client->statistics.protocol_failures;
    }
    memset(&event, 0, sizeof(event));
    event.generation = generation;
    event.type = BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_FAULT;
    event.result = result;
    if (!directory_emit_event(client, &event)) return BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD;
    directory_close_transport(client);
    event.type = BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_DISCONNECTED;
    if (!directory_emit_event(client, &event)) return BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD;
    return result;
}

static BreakIdentityDirectoryClientResult directory_disconnected(
    BreakIdentityDirectoryClient *client)
{
    BreakIdentityDirectoryClientEvent event;
    u64 generation = client->generation;
    memset(&event, 0, sizeof(event));
    event.generation = generation;
    event.type = BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_DISCONNECTED;
    event.result = BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED;
    directory_close_transport(client);
    if (!directory_emit_event(client, &event)) return BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD;
    return BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED;
}

static bool directory_now(BreakIdentityDirectoryClient *client, u64 *out_ms)
{
    bool ok;
    if (client->clock_ms != NULL) {
        ok = client->clock_ms(client->clock_user, out_ms);
    } else {
        u64 microseconds;
        ok = time_microseconds_checked(&microseconds);
        if (ok) *out_ms = microseconds / 1000u;
    }
    if (!ok) ++client->statistics.clock_failures;
    return ok;
}

static BreakIdentityDirectoryClientResult directory_new_correlation(
    BreakIdentityDirectoryClient *client, u64 *out_correlation)
{
    if (client->correlation_count == DIRECTORY_CORRELATION_CAPACITY) {
        return BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD;
    }
    for (u32 attempt = 0u; attempt < DIRECTORY_RANDOM_ATTEMPTS; ++attempt) {
        u8 bytes[8];
        u64 value = 0u;
        bool used = false;
        bool ok = client->random != NULL
                      ? client->random(client->random_user, bytes, sizeof(bytes))
                      : break_crypto_random(bytes, sizeof(bytes));
        if (!ok) return BREAK_IDENTITY_DIRECTORY_CLIENT_INVALID;
        for (u32 i = 0u; i < 8u; ++i) value |= (u64)bytes[i] << (8u * i);
        if (value == 0u) continue;
        for (u32 i = 0u; i < client->correlation_count; ++i) {
            if (client->used_correlations[i] == value) {
                used = true;
                break;
            }
        }
        if (used) continue;
        client->used_correlations[client->correlation_count++] = value;
        *out_correlation = value;
        return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
    }
    return BREAK_IDENTITY_DIRECTORY_CLIENT_INVALID;
}

static BreakIdentityDirectoryClientResult directory_queue_request(
    BreakIdentityDirectoryClient *client, u16 message_id, const void *payload,
    usize payload_size, u64 now_ms, u64 *out_correlation)
{
    BreakNetEnvelope envelope;
    BreakIdentityDirectoryClientResult correlation_result;
    u64 correlation;
    usize encoded_size = 0u;
    if (client->request_active || client->tx_active || client->next_sequence == 0u) {
        return BREAK_IDENTITY_DIRECTORY_CLIENT_INVALID;
    }
    correlation_result = directory_new_correlation(client, &correlation);
    if (correlation_result != BREAK_IDENTITY_DIRECTORY_CLIENT_OK) return correlation_result;
    memset(&envelope, 0, sizeof(envelope));
    envelope.protocol_version = BREAK_NET_PROTOCOL_VERSION;
    envelope.message_id = message_id;
    envelope.sequence = client->next_sequence++;
    envelope.correlation_id = correlation;
    envelope.payload = payload;
    envelope.payload_size = payload_size;
    if (break_net_envelope_encode_with_registry(
            &client->registry, &envelope, client->tx, sizeof(client->tx), &encoded_size) !=
        BREAK_NET_ENVELOPE_OK) {
        return BREAK_IDENTITY_DIRECTORY_CLIENT_INVALID;
    }
    client->request_active = true;
    client->request_message_id = message_id;
    client->request_correlation = correlation;
    client->request_started_ms = now_ms;
    client->tx_active = true;
    client->tx_size = encoded_size;
    client->tx_sent = 0u;
    if (out_correlation != NULL) *out_correlation = correlation;
    return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
}

static BreakIdentityDirectoryClientResult directory_start_connection(
    BreakIdentityDirectoryClient *client, u64 now_ms)
{
    BreakIdentityDirectorySocketConnectResult connected;
    if (client->generation == UINT64_MAX) return BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD;
    ++client->generation;
    client->correlation_count = 0u;
    if (client->statistics.connections != 0u) ++client->statistics.reconnects;
    ++client->statistics.connections;
    client->connection_started_ms = now_ms;
    client->state = DIRECTORY_TCP_CONNECTING;
    client->socket = break_identity_directory_socket_create();
    if (client->socket == NULL) return BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED;
    connected = break_identity_directory_socket_connect(client->socket, client->address,
                                                        client->port);
    return connected == BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECT_ERROR
               ? BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED
               : BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
}

static bool directory_begin_tls(BreakIdentityDirectoryClient *client)
{
    BIO *bio;
    client->state = DIRECTORY_TLS_HANDSHAKING;
    client->tls = SSL_new(client->tls_context);
    if (client->tls == NULL) return false;
    bio = BIO_new(client->bio_method);
    if (bio == NULL) return false;
    BIO_set_data(bio, client->socket);
    BIO_set_init(bio, 1);
    BIO_set_close(bio, BIO_NOCLOSE);
    SSL_set_bio(client->tls, bio, bio);
    if (client->server_name != NULL) {
        if (SSL_set_tlsext_host_name(client->tls, client->server_name) != 1) return false;
#if defined(OPENSSL_VERSION_MAJOR) && OPENSSL_VERSION_MAJOR >= 4
        if (SSL_set1_dnsname(client->tls, client->server_name) != 1) return false;
#else
        if (SSL_set1_host(client->tls, client->server_name) != 1) return false;
#endif
        SSL_set_hostflags(client->tls, X509_CHECK_FLAG_NO_PARTIAL_WILDCARDS);
    } else if (X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(client->tls), client->address) != 1) {
        return false;
    }
    SSL_set_connect_state(client->tls);
    return true;
}

static long directory_verify_result(BreakIdentityDirectoryClient *client)
{
#ifdef BREAK_NET_TESTING
    if (client->override_verify_result) return client->verify_result;
#endif
    return SSL_get_verify_result(client->tls);
}

static int directory_tls_write(BreakIdentityDirectoryClient *client, const u8 *data,
                               usize size, int *out_error)
{
    int result;
#ifdef BREAK_NET_TESTING
    usize trace = client->write_count;
    if (trace < DIRECTORY_WRITE_TRACE_CAPACITY) {
        client->write_buffers[trace] = data;
        client->write_sizes[trace] = size;
        memcpy(client->write_data[trace], data,
               size < DIRECTORY_WRITE_TRACE_DATA_SIZE ? size : DIRECTORY_WRITE_TRACE_DATA_SIZE);
        ++client->write_count;
        if (trace < client->write_want_count) {
            *out_error = client->write_wants[trace];
            return -1;
        }
    }
#endif
    /* SSL_get_error consults the thread error queue, so a failure left there
     * by any other OpenSSL user on this thread would be reported as a TLS
     * error on a healthy connection. */
    ERR_clear_error();
    result = SSL_write(client->tls, data, (int)size);
    *out_error = result > 0 ? SSL_ERROR_NONE : SSL_get_error(client->tls, result);
    return result;
}

static int directory_tls_read_error(BreakIdentityDirectoryClient *client, int result)
{
    int error = SSL_get_error(client->tls, result);
#ifdef BREAK_NET_TESTING
    if (client->read_error != SSL_ERROR_NONE) {
        error = client->read_error;
        client->read_error = SSL_ERROR_NONE;
    }
#endif
    return error;
}

static u32 directory_get32(const u8 *input)
{
    return (u32)input[0] | ((u32)input[1] << 8u) |
           ((u32)input[2] << 16u) | ((u32)input[3] << 24u);
}

static BreakIdentityDirectoryClientResult directory_handle_envelope(
    BreakIdentityDirectoryClient *client, u64 generation, const u8 *data, usize size)
{
    BreakNetEnvelope envelope;
    BreakIdentityDirectoryClientEvent event;
    if (generation != client->generation) {
        ++client->statistics.generation_dropped;
        return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
    }
    if (break_net_envelope_decode_with_context_and_registry(
            &client->registry, &client->decode_context, data, size, &envelope) !=
        BREAK_NET_ENVELOPE_OK) {
        return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED);
    }
    if (!client->request_active || envelope.correlation_id == 0u ||
        envelope.correlation_id != client->request_correlation) {
        ++client->statistics.stale_dropped;
        return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
    }
    memset(&event, 0, sizeof(event));
    event.generation = generation;
    event.correlation = envelope.correlation_id;
    event.result = BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
    if (client->request_message_id == BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE &&
        envelope.message_id == BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT) {
        if (!break_identity_directory_decode_resolve_result(
                envelope.payload, envelope.payload_size, &event.value.resolve)) {
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED);
        }
        event.type = BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_RESOLVE;
    } else if (client->request_message_id == BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT &&
               envelope.message_id == BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT_RESULT) {
        if (!break_identity_directory_decode_snapshot_result(
                envelope.payload, envelope.payload_size, &event.value.snapshot)) {
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED);
        }
        event.type = BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_SNAPSHOT;
    } else {
        return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED);
    }
    if (client->bootstrap_active) {
        if (event.type != BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_SNAPSHOT ||
            event.value.snapshot.status != BREAK_IDENTITY_DIRECTORY_OK) {
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED);
        }
        client->bootstrap_snapshot = event.value.snapshot.snapshot;
        client->bootstrap_complete = true;
        directory_clear_request(client);
        return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
    }
    directory_clear_request(client);
    if (!directory_emit_event(client, &event)) return BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD;
    return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
}

static BreakIdentityDirectoryClientResult directory_process_frames(
    BreakIdentityDirectoryClient *client)
{
    for (u32 budget = 0u; budget < DIRECTORY_IO_BUDGET; ++budget) {
        usize total;
        BreakIdentityDirectoryClientResult result;
        if (client->rx_size < BREAK_NET_ENVELOPE_HEADER_SIZE) return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
        total = BREAK_NET_ENVELOPE_HEADER_SIZE +
                (usize)directory_get32(client->rx + 14u);
        if (total > sizeof(client->rx)) {
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED);
        }
        if (client->rx_size < total) return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
        result = directory_handle_envelope(client, client->generation, client->rx, total);
        if (result != BREAK_IDENTITY_DIRECTORY_CLIENT_OK) return result;
        client->rx_size -= total;
        if (client->rx_size != 0u) memmove(client->rx, client->rx + total, client->rx_size);
    }
    return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
}

static u64 directory_attempt_timeout_ms(const BreakIdentityDirectoryClient *client,
                                        u64 attempt_started_ms)
{
    if (!client->bootstrap_active) return DIRECTORY_CONNECTION_TIMEOUT_MS;
    return DIRECTORY_BOOTSTRAP_TIMEOUT_MS -
           (attempt_started_ms - client->bootstrap_started_ms);
}

static BreakIdentityDirectoryClientResult directory_step_ready(
    BreakIdentityDirectoryClient *client, u64 now_ms)
{
    bool readable = false;
    bool writable = false;
    bool connected = false;
    if (client->request_active) {
        if (now_ms < client->request_started_ms) {
            ++client->statistics.clock_failures;
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED);
        }
        if (now_ms - client->request_started_ms >=
            directory_attempt_timeout_ms(client, client->request_started_ms)) {
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT);
        }
    }
    if (break_identity_directory_socket_poll(client->socket, &readable, &writable, &connected) ==
        BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR) {
        return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED);
    }
    if (client->tx_active) {
        int error = SSL_ERROR_NONE;
        int result = directory_tls_write(client, client->tx + client->tx_sent,
                                         client->tx_size - client->tx_sent, &error);
        if (result > 0) {
            client->tx_sent += (usize)result;
            if (client->tx_sent == client->tx_size) client->tx_active = false;
        } else if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) {
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED);
        }
    }
    for (u32 budget = 0u; budget < DIRECTORY_IO_BUDGET; ++budget) {
        int result;
        int error;
        BreakIdentityDirectoryClientResult frame_result = directory_process_frames(client);
        if (frame_result != BREAK_IDENTITY_DIRECTORY_CLIENT_OK) return frame_result;
        if (client->rx_size == sizeof(client->rx)) {
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED);
        }
        ERR_clear_error();
        result = SSL_read(client->tls, client->rx + client->rx_size,
                          (int)(sizeof(client->rx) - client->rx_size));
        if (result > 0) {
            client->rx_size += (usize)result;
            continue;
        }
        error = directory_tls_read_error(client, result);
        if (error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE) break;
        if (error == SSL_ERROR_ZERO_RETURN || (error == SSL_ERROR_SYSCALL && result == 0)) {
            return directory_disconnected(client);
        }
        if (error == SSL_ERROR_SSL)
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED);
        return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED);
    }
    return directory_process_frames(client);
}

static BreakIdentityDirectoryClientResult directory_step_at(
    BreakIdentityDirectoryClient *client, u64 now_ms)
{
    BreakIdentityDirectoryClientResult result;
    if (client->state == DIRECTORY_DISCONNECTED) {
        result = directory_start_connection(client, now_ms);
        if (result != BREAK_IDENTITY_DIRECTORY_CLIENT_OK) return directory_fail(client, result);
    }
    if (client->state == DIRECTORY_TCP_CONNECTING ||
        client->state == DIRECTORY_TLS_HANDSHAKING) {
        if (now_ms < client->connection_started_ms) {
            ++client->statistics.clock_failures;
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED);
        }
        if (now_ms - client->connection_started_ms >=
            directory_attempt_timeout_ms(client, client->connection_started_ms)) {
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT);
        }
    }
    if (client->state == DIRECTORY_TCP_CONNECTING) {
        bool readable = false;
        bool writable = false;
        bool connected = false;
        BreakIdentityDirectorySocketPollResult poll_result =
            break_identity_directory_socket_poll(client->socket, &readable, &writable, &connected);
        if (poll_result == BREAK_IDENTITY_DIRECTORY_SOCKET_POLL_ERROR) {
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED);
        }
        if (!connected) return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
        if (!directory_begin_tls(client)) {
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED);
        }
    }
    if (client->state == DIRECTORY_TLS_HANDSHAKING) {
        int handshake;
        ERR_clear_error();
        handshake = SSL_connect(client->tls);
        if (handshake == 1) {
            BreakIdentityDirectoryClientEvent event;
            if (directory_verify_result(client) != X509_V_OK) {
                return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED);
            }
            client->state = DIRECTORY_READY;
            memset(&event, 0, sizeof(event));
            event.type = BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_READY;
            event.generation = client->generation;
            event.result = BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
            if (!directory_emit_event(client, &event)) {
                return BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD;
            }
        } else {
            int error = SSL_get_error(client->tls, handshake);
            if (error == SSL_ERROR_WANT_READ || error == SSL_ERROR_WANT_WRITE) {
                return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
            }
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED);
        }
    }
    return directory_step_ready(client, now_ms);
}

BreakIdentityDirectoryClient *break_identity_directory_client_create(
    const BreakIdentityDirectoryClientConfig *config)
{
    BreakIdentityDirectoryClient *client;
    if (config == NULL || config->address == NULL || config->address[0] == '\0' ||
        config->port == 0u || config->ca_file == NULL || config->ca_file[0] == '\0' ||
        ((config->cert_file == NULL) != (config->key_file == NULL)) ||
        (config->server_name != NULL && config->server_name[0] == '\0')) {
        return NULL;
    }
    client = calloc(1u, sizeof(*client));
    if (client == NULL) return NULL;
    client->port = config->port;
    client->clock_ms = config->clock_ms;
    client->clock_user = config->clock_user;
    client->random = config->random;
    client->random_user = config->random_user;
    client->next_sequence = 1u;
    client->address = directory_copy_string(config->address);
    client->ca_file = directory_copy_string(config->ca_file);
    client->cert_file = directory_copy_string(config->cert_file);
    client->key_file = directory_copy_string(config->key_file);
    client->server_name = directory_copy_string(config->server_name);
    if (client->address == NULL || client->ca_file == NULL ||
        (config->cert_file != NULL && (client->cert_file == NULL || client->key_file == NULL)) ||
        (config->server_name != NULL && client->server_name == NULL)) {
        break_identity_directory_client_destroy(client);
        return NULL;
    }
    break_identity_directory_message_registry(&client->registry);
    client->bio_method = directory_create_bio_method();
    client->tls_context = SSL_CTX_new(TLS_client_method());
    if (client->bio_method == NULL || client->tls_context == NULL ||
        SSL_CTX_set_min_proto_version(client->tls_context, TLS1_2_VERSION) != 1) {
        break_identity_directory_client_destroy(client);
        return NULL;
    }
    SSL_CTX_set_default_passwd_cb(client->tls_context, directory_password);
    SSL_CTX_set_verify(client->tls_context, SSL_VERIFY_PEER, NULL);
    if (SSL_CTX_load_verify_locations(client->tls_context, client->ca_file, NULL) !=1 ||
        (client->cert_file != NULL &&
         (SSL_CTX_use_certificate_file(client->tls_context, client->cert_file,
                                       SSL_FILETYPE_PEM) != 1 ||
          SSL_CTX_use_PrivateKey_file(client->tls_context, client->key_file,
                                      SSL_FILETYPE_PEM) != 1 ||
          SSL_CTX_check_private_key(client->tls_context) != 1))) {
        break_identity_directory_client_destroy(client);
        return NULL;
    }
    return client;
}

void break_identity_directory_client_destroy(BreakIdentityDirectoryClient *client)
{
    if (client == NULL) return;
    directory_close_transport(client);
    SSL_CTX_free(client->tls_context);
    BIO_meth_free(client->bio_method);
    free(client->address);
    free(client->ca_file);
    free(client->cert_file);
    free(client->key_file);
    free(client->server_name);
    free(client);
}

BreakIdentityDirectoryClientResult break_identity_directory_client_bootstrap(
    BreakIdentityDirectoryClient *client, BreakIdentityDirectorySnapshot *out_snapshot)
{
    u64 started_ms;
    BreakIdentityDirectoryClientResult last_result = BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED;
    bool need_request = true;
    if (client == NULL || out_snapshot == NULL || client->bootstrap_active ||
        client->state != DIRECTORY_DISCONNECTED || client->request_active) {
        return BREAK_IDENTITY_DIRECTORY_CLIENT_INVALID;
    }
    client->bootstrap_active = true;
    client->bootstrap_complete = false;
    directory_clear_events(client);
    if (!directory_now(client, &started_ms)) {
        client->bootstrap_active = false;
        return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED);
    }
    client->bootstrap_started_ms = started_ms;
    for (;;) {
        u64 now_ms;
        BreakIdentityDirectoryClientResult result;
        if (!directory_now(client, &now_ms)) {
            client->bootstrap_active = false;
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED);
        }
        if (now_ms < started_ms) {
            ++client->statistics.clock_failures;
            client->bootstrap_active = false;
            return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED);
        }
        if (now_ms - started_ms >= DIRECTORY_BOOTSTRAP_TIMEOUT_MS) {
            client->bootstrap_active = false;
            if (client->state != DIRECTORY_DISCONNECTED) {
                return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT);
            }
            return last_result;
        }
        if (need_request) {
            BreakIdentityDirectorySnapshotRequest request;
            result = directory_start_connection(client, now_ms);
            if (result != BREAK_IDENTITY_DIRECTORY_CLIENT_OK) {
                result = directory_fail(client, result);
            } else {
                memset(&request, 0, sizeof(request));
                request.force_full = true;
                result = directory_queue_request(
                    client, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT,
                    &request, sizeof(request), now_ms, NULL);
                if (result == BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD) {
                    client->bootstrap_active = false;
                    return directory_overload(client);
                }
                if (result != BREAK_IDENTITY_DIRECTORY_CLIENT_OK) {
                    client->bootstrap_active = false;
                    return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED);
                }
                need_request = false;
            }
        }
        if (!need_request) result = directory_step_at(client, now_ms);
        if (client->bootstrap_complete) {
            *out_snapshot = client->bootstrap_snapshot;
            client->bootstrap_active = false;
            return BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
        }
        if (result == BREAK_IDENTITY_DIRECTORY_CLIENT_OK) {
            time_sleep_us(1000u);
            continue;
        }
        last_result = result;
        if (result != BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED &&
            result != BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT) {
            client->bootstrap_active = false;
            return result;
        }
        directory_clear_events(client);
        need_request = true;
        /* A refused connect returns at once, so an unpaced retry would spin
         * on the CPU for the whole bootstrap budget. Pace it like the
         * progress path. */
        time_sleep_us(DIRECTORY_BOOTSTRAP_RETRY_US);
    }
}

BreakIdentityDirectoryClientResult break_identity_directory_client_step(
    BreakIdentityDirectoryClient *client)
{
    u64 now_ms;
    if (client == NULL || client->bootstrap_active) return BREAK_IDENTITY_DIRECTORY_CLIENT_INVALID;
    if (!directory_now(client, &now_ms)) {
        return directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED);
    }
    return directory_step_at(client, now_ms);
}

bool break_identity_directory_client_send_resolve(
    BreakIdentityDirectoryClient *client, const u8 key_id[8],
    u32 candidate_slot, u64 *out_correlation)
{
    BreakIdentityDirectoryResolveRequest request;
    u8 payload[BREAK_IDENTITY_DIRECTORY_RESOLVE_REQUEST_SIZE];
    u64 now_ms;
    BreakIdentityDirectoryClientResult result;
    if (client == NULL || key_id == NULL || out_correlation == NULL ||
        client->state != DIRECTORY_READY || client->bootstrap_active) {
        return false;
    }
    *out_correlation = 0u;
    memcpy(request.key_id, key_id, 8u);
    request.candidate_slot = candidate_slot;
    if (!break_identity_directory_encode_resolve_request(&request, payload, sizeof(payload))) {
        return false;
    }
    if (!directory_now(client, &now_ms)) {
        (void)directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED);
        return false;
    }
    result = directory_queue_request(client, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE,
                                     payload, sizeof(payload), now_ms, out_correlation);
    if (result == BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD) {
        (void)directory_overload(client);
        return false;
    }
    return result == BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
}

bool break_identity_directory_client_send_snapshot(
    BreakIdentityDirectoryClient *client,
    const BreakIdentityDirectorySnapshotRequest *request, u64 *out_correlation)
{
    u8 payload[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE];
    u64 now_ms;
    BreakIdentityDirectoryClientResult result;
    if (client == NULL || request == NULL || out_correlation == NULL ||
        client->state != DIRECTORY_READY || client->bootstrap_active) {
        return false;
    }
    *out_correlation = 0u;
    if (!break_identity_directory_encode_snapshot_request(request, payload, sizeof(payload))) {
        return false;
    }
    if (!directory_now(client, &now_ms)) {
        (void)directory_fail(client, BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED);
        return false;
    }
    result = directory_queue_request(client, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT,
                                     payload, sizeof(payload), now_ms, out_correlation);
    if (result == BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD) {
        (void)directory_overload(client);
        return false;
    }
    return result == BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
}

bool break_identity_directory_client_poll_event(
    BreakIdentityDirectoryClient *client, BreakIdentityDirectoryClientEvent *event)
{
    if (event != NULL) memset(event, 0, sizeof(*event));
    if (client == NULL || event == NULL) return false;
    while (client->event_count != 0u) {
        *event = client->events[client->event_head];
        client->event_head = (client->event_head + 1u) % DIRECTORY_EVENT_CAPACITY;
        --client->event_count;
        if (event->generation != client->generation) {
            ++client->statistics.generation_dropped;
            continue;
        }
        return true;
    }
    return false;
}

BreakIdentityDirectoryClientStats break_identity_directory_client_stats(
    const BreakIdentityDirectoryClient *client)
{
    BreakIdentityDirectoryClientStats statistics;
    memset(&statistics, 0, sizeof(statistics));
    if (client != NULL) statistics = client->statistics;
    return statistics;
}

#ifdef BREAK_NET_TESTING
BreakIdentityDirectoryClientStageForTest break_identity_directory_client_stage_for_test(
    const BreakIdentityDirectoryClient *client)
{
    if (client == NULL) return BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_DISCONNECTED;
    return (BreakIdentityDirectoryClientStageForTest)client->state;
}

int break_identity_directory_client_tls_version_for_test(
    const BreakIdentityDirectoryClient *client)
{
    return client != NULL && client->tls != NULL && client->state == DIRECTORY_READY
               ? SSL_version(client->tls)
               : 0;
}

u64 break_identity_directory_client_generation_for_test(
    const BreakIdentityDirectoryClient *client)
{
    return client != NULL ? client->generation : 0u;
}

void break_identity_directory_client_exhaust_correlations_for_test(
    BreakIdentityDirectoryClient *client)
{
    if (client != NULL) client->correlation_count = DIRECTORY_CORRELATION_CAPACITY;
}

void break_identity_directory_client_inject_write_want_for_test(
    BreakIdentityDirectoryClient *client, const int *errors, usize count)
{
    if (client == NULL || (errors == NULL && count != 0u)) return;
    memset(client->write_wants, 0, sizeof(client->write_wants));
    memset(client->write_buffers, 0, sizeof(client->write_buffers));
    memset(client->write_sizes, 0, sizeof(client->write_sizes));
    memset(client->write_data, 0, sizeof(client->write_data));
    client->write_count = 0u;
    client->write_want_count = count > 2u ? 2u : count;
    for (usize i = 0u; i < client->write_want_count; ++i) client->write_wants[i] = errors[i];
}

void break_identity_directory_client_inject_read_error_for_test(
    BreakIdentityDirectoryClient *client, int error)
{
    if (client != NULL) client->read_error = error;
}

usize break_identity_directory_client_write_count_for_test(
    const BreakIdentityDirectoryClient *client)
{
    return client != NULL ? client->write_count : 0u;
}

const void *break_identity_directory_client_write_buffer_for_test(
    const BreakIdentityDirectoryClient *client, usize index)
{
    if (client == NULL || index >= client->write_count) return NULL;
    return client->write_buffers[index];
}

usize break_identity_directory_client_write_size_for_test(
    const BreakIdentityDirectoryClient *client, usize index)
{
    if (client == NULL || index >= client->write_count) return 0u;
    return client->write_sizes[index];
}

const u8 *break_identity_directory_client_write_data_for_test(
    const BreakIdentityDirectoryClient *client, usize index)
{
    if (client == NULL || index >= client->write_count) return NULL;
    return client->write_data[index];
}

void break_identity_directory_client_override_verify_result_for_test(
    BreakIdentityDirectoryClient *client, long result)
{
    if (client == NULL) return;
    client->override_verify_result = true;
    client->verify_result = result;
}

bool break_identity_directory_client_process_envelope_for_test(
    BreakIdentityDirectoryClient *client, u64 generation, const void *data, usize size)
{
    if (client == NULL || data == NULL) return false;
    return directory_handle_envelope(client, generation, data, size) ==
           BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
}

bool break_identity_directory_client_queue_event_for_test(
    BreakIdentityDirectoryClient *client, const BreakIdentityDirectoryClientEvent *event)
{
    return client != NULL && event != NULL && directory_emit_event(client, event);
}
#endif
