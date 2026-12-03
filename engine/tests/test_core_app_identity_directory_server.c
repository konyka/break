#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "test_framework.h"

#include "../apps/core_app/core_app_identity_directory_server.h"
#include "../apps/core_app/core_app_identity_directory_store.h"

#include <network/break_net_envelope.h>
#include <network/break_net_message.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define DIRECTORY_TEST_DEADLINE_MS 5000
#define DIRECTORY_TEST_CERTS CORE_APP_IDENTITY_DIRECTORY_TEST_CERT_DIR
#define DIRECTORY_TEST_EXECUTABLE CORE_APP_IDENTITY_DIRECTORY_TEST_EXECUTABLE
#define DIRECTORY_RELEASE_EXECUTABLE CORE_APP_IDENTITY_DIRECTORY_RELEASE_EXECUTABLE

typedef struct DirectoryFixture {
    char storage[256];
    char lock_path[288];
    char port_file[288];
    char diagnostic_log[256];
    char server_cert[256];
    char server_key[256];
    char client_cert[256];
    char client_key[256];
    char wrong_client_cert[256];
    char wrong_client_key[256];
    char ca[256];
    CoreAppIdentityDirectoryServerConfig config;
    CoreAppIdentityDirectoryServer *server;
} DirectoryFixture;

typedef struct DirectoryDiagnosticCapture {
    CoreAppIdentityDirectoryServer *server;
    CoreAppIdentityDirectoryServerStage stages[128];
    CoreAppIdentityDirectoryServerResult results[128];
    u64 revisions[128];
    u32 count;
    CoreAppIdentityDirectoryServerStats stats;
} DirectoryDiagnosticCapture;

static void directory_capture_diagnostic(void *user, CoreAppIdentityDirectoryServerStage stage,
                                         CoreAppIdentityDirectoryServerResult result,
                                         u64 revision)
{
    DirectoryDiagnosticCapture *capture = (DirectoryDiagnosticCapture *)user;
    if (capture->count < 128u) {
        capture->stages[capture->count] = stage;
        capture->results[capture->count] = result;
        capture->revisions[capture->count] = revision;
        ++capture->count;
    }
    if (capture->server != NULL) {
        capture->stats = core_app_identity_directory_server_stats(capture->server);
    }
}

static u32 directory_capture_count(const DirectoryDiagnosticCapture *capture,
                                   CoreAppIdentityDirectoryServerStage stage,
                                   CoreAppIdentityDirectoryServerResult result)
{
    u32 count = 0u;
    for (u32 i = 0u; i < capture->count; ++i) {
        if (capture->stages[i] == stage && capture->results[i] == result) ++count;
    }
    return count;
}

static void directory_capture_reset(DirectoryDiagnosticCapture *capture)
{
    CoreAppIdentityDirectoryServer *server = capture->server;
    memset(capture, 0, sizeof(*capture));
    capture->server = server;
}

static void directory_fixture_capture(DirectoryFixture *fixture,
                                      DirectoryDiagnosticCapture *capture)
{
    memset(capture, 0, sizeof(*capture));
    fixture->config.diagnostic = directory_capture_diagnostic;
    fixture->config.diagnostic_user = capture;
}

static void directory_capture_bind(DirectoryDiagnosticCapture *capture,
                                   CoreAppIdentityDirectoryServer *server)
{
    capture->server = server;
    if (server != NULL) capture->stats = core_app_identity_directory_server_stats(server);
}

typedef struct DirectoryClient {
    int fd;
    SSL_CTX *ctx;
    SSL *ssl;
    u32 next_sequence;
    BreakNetEnvelopeContext decode_context;
    u8 input[BREAK_NET_ENVELOPE_MAX_SIZE];
    usize input_size;
} DirectoryClient;

static u64 directory_monotonic_ms(void)
{
    struct timespec now;
    if (clock_gettime(CLOCK_MONOTONIC, &now) != 0) abort();
    return (u64)now.tv_sec * 1000u + (u64)now.tv_nsec / 1000000u;
}

static void directory_sleep_ms(u32 milliseconds)
{
    struct timespec delay;
    delay.tv_sec = (time_t)(milliseconds / 1000u);
    delay.tv_nsec = (long)(milliseconds % 1000u) * 1000000L;
    while (nanosleep(&delay, &delay) != 0 && errno == EINTR) {
    }
}

static void directory_path(char *out, usize capacity, const char *directory, const char *name)
{
    int written = snprintf(out, capacity, "%s/%s", directory, name);
    if (written <= 0 || (usize)written >= capacity) abort();
}

static const BreakNetMessageRegistry *directory_test_registry(void)
{
    static BreakNetMessageRegistry registry;
    static bool initialized;
    if (!initialized) {
        break_identity_directory_message_registry(&registry);
        initialized = true;
    }
    return &registry;
}

static u32 directory_get32(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8u) | ((u32)p[2] << 16u) |
           ((u32)p[3] << 24u);
}

static int directory_read_port(const char *path)
{
    FILE *file = fopen(path, "rb");
    unsigned port = 0u;
    int result;
    if (file == NULL) return -1;
    result = fscanf(file, "%u", &port);
    (void)fclose(file);
    return result == 1 && port <= 65535u ? (int)port : -1;
}

static bool directory_wait_port(const char *path, int *out_port)
{
    u64 deadline = directory_monotonic_ms() + DIRECTORY_TEST_DEADLINE_MS;
    while (directory_monotonic_ms() < deadline) {
        int port = directory_read_port(path);
        if (port > 0) {
            *out_port = port;
            return true;
        }
        directory_sleep_ms(10u);
    }
    return false;
}

static void directory_fixture_init(DirectoryFixture *fixture, const char *name)
{
    char base[192];
    memset(fixture, 0, sizeof(*fixture));
    (void)test_tmp(base, sizeof(base), name);
    if (snprintf(fixture->storage, sizeof(fixture->storage), "%s.directory", base) <= 0 ||
        snprintf(fixture->lock_path, sizeof(fixture->lock_path), "%s.lock", fixture->storage) <= 0 ||
        snprintf(fixture->port_file, sizeof(fixture->port_file), "%s.port", base) <= 0 ||
        snprintf(fixture->diagnostic_log, sizeof(fixture->diagnostic_log), "%s.log", base) <= 0) {
        abort();
    }
    directory_path(fixture->server_cert, sizeof(fixture->server_cert), DIRECTORY_TEST_CERTS,
                   "server.pem");
    directory_path(fixture->server_key, sizeof(fixture->server_key), DIRECTORY_TEST_CERTS,
                   "server.key");
    directory_path(fixture->client_cert, sizeof(fixture->client_cert), DIRECTORY_TEST_CERTS,
                   "client.pem");
    directory_path(fixture->client_key, sizeof(fixture->client_key), DIRECTORY_TEST_CERTS,
                   "client.key");
    directory_path(fixture->wrong_client_cert, sizeof(fixture->wrong_client_cert),
                   DIRECTORY_TEST_CERTS, "wrong-client.pem");
    directory_path(fixture->wrong_client_key, sizeof(fixture->wrong_client_key),
                   DIRECTORY_TEST_CERTS, "wrong-client.key");
    directory_path(fixture->ca, sizeof(fixture->ca), DIRECTORY_TEST_CERTS, "ca.pem");
    (void)remove(fixture->storage);
    (void)remove(fixture->lock_path);
    (void)remove(fixture->port_file);
    (void)remove(fixture->diagnostic_log);
    fixture->config.bind = "127.0.0.1:0";
    fixture->config.tls_cert = fixture->server_cert;
    fixture->config.tls_key = fixture->server_key;
    fixture->config.tls_client_ca = fixture->ca;
    fixture->config.storage = fixture->storage;
    fixture->config.port_file = fixture->port_file;
    fixture->config.initialize = true;
}

static bool directory_fixture_start(DirectoryFixture *fixture)
{
    fixture->server = core_app_identity_directory_server_create(&fixture->config);
    return fixture->server != NULL && core_app_identity_directory_server_start(fixture->server);
}

static bool directory_fixture_destroy(DirectoryFixture *fixture)
{
    bool ok = true;
    if (fixture->server != NULL) {
        core_app_identity_directory_server_request_stop(fixture->server);
        ok = core_app_identity_directory_server_destroy(fixture->server);
        fixture->server = NULL;
    }
    if (remove(fixture->storage) != 0 && errno != ENOENT) ok = false;
    if (remove(fixture->lock_path) != 0 && errno != ENOENT) ok = false;
    if (remove(fixture->port_file) != 0 && errno != ENOENT) ok = false;
    if (remove(fixture->diagnostic_log) != 0 && errno != ENOENT) ok = false;
    return ok;
}

static u64 directory_fixture_revision(const DirectoryFixture *fixture)
{
    CoreAppIdentityDirectoryStore *store =
        core_app_identity_directory_server_store_for_test(fixture->server);
    const BreakIdentityDirectorySnapshot *snapshot =
        core_app_identity_directory_store_snapshot(store);
    return snapshot != NULL ? snapshot->revision : UINT64_MAX;
}

static int directory_socket_connect(int port)
{
    struct sockaddr_in address;
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    int flags;
    if (fd < 0) return -1;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons((uint16_t)port);
    if (connect(fd, (const struct sockaddr *)&address, sizeof(address)) != 0) {
        (void)close(fd);
        return -1;
    }
    flags = fcntl(fd, F_GETFL, 0);
    if (flags < 0 || fcntl(fd, F_SETFL, flags | O_NONBLOCK) != 0) {
        (void)close(fd);
        return -1;
    }
    return fd;
}

static bool directory_client_open(DirectoryClient *client, const DirectoryFixture *fixture,
                                  bool with_certificate, bool wrong_ca, int max_version)
{
    int port = directory_read_port(fixture->port_file);
    memset(client, 0, sizeof(*client));
    client->fd = -1;
    client->next_sequence = 1u;
    if (port <= 0) return false;
    client->ctx = SSL_CTX_new(TLS_client_method());
    if (client->ctx == NULL) return false;
    SSL_CTX_set_verify(client->ctx, SSL_VERIFY_PEER, NULL);
    if (SSL_CTX_load_verify_locations(client->ctx, fixture->ca, NULL) != 1) return false;
    if (with_certificate) {
        const char *cert = wrong_ca ? fixture->wrong_client_cert : fixture->client_cert;
        const char *key = wrong_ca ? fixture->wrong_client_key : fixture->client_key;
        if (SSL_CTX_use_certificate_file(client->ctx, cert, SSL_FILETYPE_PEM) != 1 ||
            SSL_CTX_use_PrivateKey_file(client->ctx, key, SSL_FILETYPE_PEM) != 1 ||
            SSL_CTX_check_private_key(client->ctx) != 1) {
            return false;
        }
    }
    if (max_version != 0 && SSL_CTX_set_max_proto_version(client->ctx, max_version) != 1) {
        return false;
    }
    client->fd = directory_socket_connect(port);
    if (client->fd < 0) return false;
    client->ssl = SSL_new(client->ctx);
    if (client->ssl == NULL || SSL_set_fd(client->ssl, client->fd) != 1 ||
        X509_VERIFY_PARAM_set1_ip_asc(SSL_get0_param(client->ssl), "127.0.0.1") != 1) {
        return false;
    }
    SSL_set_connect_state(client->ssl);
    return true;
}

static void directory_client_close(DirectoryClient *client)
{
    SSL_free(client->ssl);
    SSL_CTX_free(client->ctx);
    if (client->fd >= 0) (void)close(client->fd);
    client->ssl = NULL;
    client->ctx = NULL;
    client->fd = -1;
}

static void directory_client_wait(DirectoryClient *client,
                                  CoreAppIdentityDirectoryServer *server, bool write)
{
    struct pollfd pfd;
    if (server != NULL) {
        (void)core_app_identity_directory_server_step(server, 1);
        return;
    }
    pfd.fd = client->fd;
    pfd.events = (short)(write ? POLLOUT : POLLIN);
    pfd.revents = 0;
    (void)poll(&pfd, 1, 10);
}

static bool directory_client_handshake(DirectoryClient *client,
                                       CoreAppIdentityDirectoryServer *server)
{
    u64 deadline = directory_monotonic_ms() + DIRECTORY_TEST_DEADLINE_MS;
    while (directory_monotonic_ms() < deadline) {
        int result = SSL_connect(client->ssl);
        int error;
        if (result == 1) return true;
        error = SSL_get_error(client->ssl, result);
        if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) return false;
        directory_client_wait(client, server, error == SSL_ERROR_WANT_WRITE);
    }
    return false;
}

static bool directory_client_send(DirectoryClient *client,
                                  CoreAppIdentityDirectoryServer *server,
                                  u16 message_id, u64 correlation,
                                  const void *payload, usize payload_size)
{
    BreakNetEnvelope envelope;
    u8 encoded[BREAK_NET_ENVELOPE_MAX_SIZE];
    usize encoded_size = 0u;
    usize offset = 0u;
    u64 deadline = directory_monotonic_ms() + DIRECTORY_TEST_DEADLINE_MS;
    memset(&envelope, 0, sizeof(envelope));
    envelope.protocol_version = BREAK_NET_PROTOCOL_VERSION;
    envelope.message_id = message_id;
    envelope.sequence = client->next_sequence++;
    envelope.correlation_id = correlation;
    envelope.payload = payload;
    envelope.payload_size = payload_size;
    if (break_net_envelope_encode_with_registry(directory_test_registry(), &envelope,
                                                encoded, sizeof(encoded),
                                                &encoded_size) != BREAK_NET_ENVELOPE_OK) {
        return false;
    }
    while (offset < encoded_size && directory_monotonic_ms() < deadline) {
        int result = SSL_write(client->ssl, encoded + offset, (int)(encoded_size - offset));
        int error;
        if (result > 0) {
            offset += (usize)result;
            continue;
        }
        error = SSL_get_error(client->ssl, result);
        if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) return false;
        directory_client_wait(client, server, error == SSL_ERROR_WANT_WRITE);
    }
    return offset == encoded_size;
}

static bool directory_client_receive(DirectoryClient *client,
                                     CoreAppIdentityDirectoryServer *server,
                                     u16 message_id, u64 correlation,
                                     void *payload, usize payload_capacity,
                                     usize *out_payload_size)
{
    u64 deadline = directory_monotonic_ms() + DIRECTORY_TEST_DEADLINE_MS;
    while (directory_monotonic_ms() < deadline) {
        if (client->input_size >= BREAK_NET_ENVELOPE_HEADER_SIZE) {
            usize total = BREAK_NET_ENVELOPE_HEADER_SIZE +
                          (usize)directory_get32(client->input + 14u);
            if (total > sizeof(client->input)) return false;
            if (client->input_size >= total) {
                BreakNetEnvelope envelope;
                if (break_net_envelope_decode_with_context_and_registry(
                        directory_test_registry(), &client->decode_context,
                        client->input, total, &envelope) != BREAK_NET_ENVELOPE_OK ||
                    envelope.message_id != message_id || envelope.correlation_id != correlation ||
                    envelope.payload_size > payload_capacity) {
                    return false;
                }
                memcpy(payload, envelope.payload, envelope.payload_size);
                *out_payload_size = envelope.payload_size;
                client->input_size -= total;
                if (client->input_size != 0u) {
                    memmove(client->input, client->input + total, client->input_size);
                }
                if (server != NULL) {
                    u32 i;
                    for (i = 0u; i < 4u; ++i) {
                        if (!core_app_identity_directory_server_step(server, 0)) return false;
                    }
                }
                return true;
            }
        }
        {
            u8 buffer[4096];
            int result = SSL_read(client->ssl, buffer, (int)sizeof(buffer));
            int error;
            if (result > 0) {
                if (client->input_size + (usize)result > sizeof(client->input)) return false;
                memcpy(client->input + client->input_size, buffer, (usize)result);
                client->input_size += (usize)result;
                continue;
            }
            error = SSL_get_error(client->ssl, result);
            if (error != SSL_ERROR_WANT_READ && error != SSL_ERROR_WANT_WRITE) return false;
            directory_client_wait(client, server, error == SSL_ERROR_WANT_WRITE);
        }
    }
    return false;
}

static bool directory_client_resolve(DirectoryClient *client,
                                     CoreAppIdentityDirectoryServer *server,
                                     const u8 key_id[8], u32 candidate, u64 correlation,
                                     BreakIdentityDirectoryResolveResult *result)
{
    BreakIdentityDirectoryResolveRequest request;
    u8 payload[BREAK_IDENTITY_DIRECTORY_RESOLVE_REQUEST_SIZE];
    u8 response[BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE];
    usize response_size = 0u;
    memcpy(request.key_id, key_id, 8u);
    request.candidate_slot = candidate;
    return break_identity_directory_encode_resolve_request(&request, payload, sizeof(payload)) &&
           directory_client_send(client, server, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE,
                                 correlation, payload, sizeof(payload)) &&
           directory_client_receive(client, server,
                                    BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT,
                                    correlation, response, sizeof(response), &response_size) &&
           break_identity_directory_decode_resolve_result(response, response_size, result);
}

static bool directory_client_snapshot(DirectoryClient *client,
                                      CoreAppIdentityDirectoryServer *server,
                                      const BreakIdentityDirectorySnapshotRequest *request,
                                      u64 correlation,
                                      BreakIdentityDirectorySnapshotResult *result)
{
    u8 payload[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE];
    u8 response[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE];
    usize response_size = 0u;
    return break_identity_directory_encode_snapshot_request(request, payload, sizeof(payload)) &&
           directory_client_send(client, server, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT,
                                 correlation, payload, sizeof(payload)) &&
           directory_client_receive(client, server,
                                    BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT_RESULT,
                                    correlation, response, sizeof(response), &response_size) &&
           break_identity_directory_decode_snapshot_result(response, response_size, result);
}

static void directory_make_resolve(u8 out[12], const u8 key_id[8], u32 candidate)
{
    BreakIdentityDirectoryResolveRequest request;
    memcpy(request.key_id, key_id, 8u);
    request.candidate_slot = candidate;
    if (!break_identity_directory_encode_resolve_request(&request, out, 12u)) abort();
}

static bool directory_queue_resolve(CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch,
                                    u64 correlation, const u8 key_id[8], u32 candidate)
{
    u8 payload[12];
    directory_make_resolve(payload, key_id, candidate);
    return core_app_identity_directory_server_message_for_test(
        server, key, epoch, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE,
        (u32)correlation, correlation, payload, sizeof(payload));
}

static bool directory_poll_resolve(BreakNetReactor *reactor, u64 expected_key,
                                   u64 expected_correlation,
                                   BreakIdentityDirectoryResolveResult *out_result)
{
    BreakNetOwnedMessage message;
    BreakIdentityDirectoryResolveResult result;
    u64 sent_key = 0u;
    bool ok;
    memset(&message, 0, sizeof(message));
    memset(&result, 0, sizeof(result));
    ok = break_net_reactor_poll_outbound_for_test(reactor, &sent_key, &message) ==
             BREAK_NET_EVENT_OK &&
         sent_key == expected_key && message.correlation_id == expected_correlation &&
         message.message_id == BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT &&
         break_identity_directory_decode_resolve_result(message.data, message.size, &result);
    break_net_message_release(&message);
    if (ok) *out_result = result;
    return ok;
}

static bool directory_queue_snapshot(CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch,
                                     u64 correlation,
                                     const BreakIdentityDirectorySnapshotRequest *request)
{
    u8 payload[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE];
    return break_identity_directory_encode_snapshot_request(request, payload, sizeof(payload)) &&
           core_app_identity_directory_server_message_for_test(
               server, key, epoch, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT,
               (u32)correlation, correlation, payload, sizeof(payload));
}

static bool directory_poll_snapshot(BreakNetReactor *reactor, u64 expected_key,
                                    u64 expected_correlation,
                                    BreakIdentityDirectorySnapshotResult *out_result)
{
    BreakNetOwnedMessage message;
    BreakIdentityDirectorySnapshotResult result;
    u64 sent_key = 0u;
    bool ok;
    memset(&message, 0, sizeof(message));
    memset(&result, 0, sizeof(result));
    ok = break_net_reactor_poll_outbound_for_test(reactor, &sent_key, &message) ==
             BREAK_NET_EVENT_OK &&
         sent_key == expected_key && message.correlation_id == expected_correlation &&
         message.message_id == BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT_RESULT &&
         break_identity_directory_decode_snapshot_result(message.data, message.size, &result);
    break_net_message_release(&message);
    if (ok) *out_result = result;
    return ok;
}

static bool directory_read_store(const DirectoryFixture *fixture, char *out, usize capacity,
                                 usize *out_size)
{
    FILE *file = fopen(fixture->storage, "rb");
    usize size;
    if (file == NULL) return false;
    size = fread(out, 1u, capacity, file);
    if (ferror(file) || !feof(file) || fclose(file) != 0) return false;
    *out_size = size;
    return true;
}

static bool directory_write_store(const DirectoryFixture *fixture, const char *text, usize size)
{
    FILE *file = fopen(fixture->storage, "wb");
    bool ok;
    if (file == NULL) return false;
    ok = fwrite(text, 1u, size, file) == size && fflush(file) == 0 &&
         fsync(fileno(file)) == 0;
    return fclose(file) == 0 && ok;
}

static bool directory_write_third_party_store(const DirectoryFixture *fixture)
{
    static const char hex[] = "0123456789abcdef";
    const BreakIdentityDirectorySnapshot *confirmed = core_app_identity_directory_store_snapshot(
        core_app_identity_directory_server_store_for_test(fixture->server));
    BreakIdentityDirectorySnapshot third = *confirmed;
    char epoch[33];
    char hash[65];
    char text[512];
    int size;
    third.count = 1u;
    third.revision = 1u;
    memcpy(third.records[0].key_id, "device0c", 8u);
    third.records[0].preferred_slot = 6u;
    if (!break_identity_directory_compute_hash(&third.epoch, third.revision, third.records,
                                               third.count, &third.hash)) {
        return false;
    }
    for (u32 i = 0u; i < 16u; ++i) {
        epoch[i * 2u] = hex[third.epoch.bytes[i] >> 4u];
        epoch[i * 2u + 1u] = hex[third.epoch.bytes[i] & 0x0fu];
    }
    epoch[32] = '\0';
    for (u32 i = 0u; i < 32u; ++i) {
        hash[i * 2u] = hex[third.hash.bytes[i] >> 4u];
        hash[i * 2u + 1u] = hex[third.hash.bytes[i] & 0x0fu];
    }
    hash[64] = '\0';
    size = snprintf(text, sizeof(text),
                    "# core_app remote identity directory 1\n"
                    "epoch %s\nrevision 1\nsha256 %s\n"
                    "6465766963653063 6\n",
                    epoch, hash);
    return size > 0 && (usize)size < sizeof(text) &&
           directory_write_store(fixture, text, (usize)size);
}

TEST(identity_directory_config_and_cipher_passthrough)
{
    BreakNetReactorConfig reactor_config;
    BreakNetReactor *default_reactor;
    BreakNetReactor *bad_cipher_reactor;
    BreakNetReactor *directory_reactor;
    BreakNetTlsConfig tls;
    CoreAppIdentityDirectoryServerConfig config;
    memset(&config, 0, sizeof(config));
    memset(&reactor_config, 0, sizeof(reactor_config));
    memset(&tls, 0, sizeof(tls));
    reactor_config.drive_mode = BREAK_NET_DRIVE_STEP;
    reactor_config.max_connections = 1u;
    tls.cert_file = DIRECTORY_TEST_CERTS "/server.pem";
    tls.key_file = DIRECTORY_TEST_CERTS "/server.key";
    ASSERT_TRUE(core_app_identity_directory_server_create(NULL) == NULL);
    ASSERT_TRUE(core_app_identity_directory_server_create(&config) == NULL);

    default_reactor = break_net_reactor_create(&reactor_config);
    bad_cipher_reactor = break_net_reactor_create(&reactor_config);
    directory_reactor = break_net_reactor_create(&reactor_config);
    ASSERT_NOT_NULL(default_reactor);
    ASSERT_NOT_NULL(bad_cipher_reactor);
    ASSERT_NOT_NULL(directory_reactor);
    ASSERT_TRUE(break_net_reactor_set_tls(default_reactor, &tls));
    tls.ciphers = "BREAK-NOT-A-CIPHER";
    ASSERT_FALSE(break_net_reactor_set_tls(bad_cipher_reactor, &tls));
    tls.ca_file = DIRECTORY_TEST_CERTS "/ca.pem";
    tls.verify_peer = 1;
    tls.ciphers = "ECDHE+AESGCM";
    ASSERT_TRUE(break_net_reactor_set_tls(directory_reactor, &tls));
    break_net_reactor_destroy(default_reactor);
    break_net_reactor_destroy(bad_cipher_reactor);
    break_net_reactor_destroy(directory_reactor);
}

TEST(identity_directory_diagnostics_distinguish_initialization_lock_and_read)
{
    DirectoryFixture fixture;
    DirectoryFixture second;
    DirectoryDiagnosticCapture capture;
    DirectoryDiagnosticCapture second_capture;
    CoreAppIdentityDirectoryServerStats stats;
    u32 idle_events;
    directory_fixture_init(&fixture, "directory_diagnostics_init");
    directory_fixture_capture(&fixture, &capture);
    ASSERT_TRUE(directory_fixture_start(&fixture));
    directory_capture_bind(&capture, fixture.server);
    ASSERT_EQ(directory_capture_count(
                  &capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION,
                  CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK),
              1u);
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.initialization.ok, 1u);
    idle_events = capture.count;
    for (u32 i = 0u; i < 10u; ++i) {
        ASSERT_TRUE(core_app_identity_directory_server_step(fixture.server, 0));
    }
    ASSERT_EQ(capture.count, idle_events);

    directory_fixture_init(&second, "directory_diagnostics_lock");
    second.config.storage = fixture.storage;
    second.config.initialize = false;
    directory_fixture_capture(&second, &second_capture);
    second.server = core_app_identity_directory_server_create(&second.config);
    ASSERT_TRUE(second.server == NULL);
    ASSERT_EQ(directory_capture_count(&second_capture,
                                      CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_LOCK,
                                      CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_BUSY),
              1u);
    ASSERT_EQ(directory_capture_count(
                  &second_capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION,
                  CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_FAILED),
              1u);

    core_app_identity_directory_server_request_stop(fixture.server);
    ASSERT_TRUE(core_app_identity_directory_server_destroy(fixture.server));
    fixture.server = NULL;
    ASSERT_EQ(directory_capture_count(&capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_STOP,
                                      CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK),
              1u);
    ASSERT_EQ(capture.stats.stop.ok, 1u);
    capture.server = NULL;
    directory_capture_reset(&capture);
    ASSERT_TRUE(directory_write_store(&fixture, "broken\n", 7u));
    fixture.config.initialize = false;
    fixture.server = core_app_identity_directory_server_create(&fixture.config);
    ASSERT_TRUE(fixture.server == NULL);
    ASSERT_EQ(directory_capture_count(&capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_READ,
                                      CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_FAILED),
              1u);
    ASSERT_EQ(directory_capture_count(
                  &capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION,
                  CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_FAILED),
              1u);
    ASSERT_TRUE(directory_fixture_destroy(&second));
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(identity_directory_mtls_resolve_snapshot_and_idempotence)
{
    DirectoryFixture fixture;
    DirectoryClient client;
    BreakIdentityDirectoryResolveResult resolve;
    BreakIdentityDirectorySnapshotRequest snapshot_request;
    BreakIdentityDirectorySnapshotResult snapshot;
    CoreAppIdentityDirectoryServerStats stats;
    u64 deadline;
    directory_fixture_init(&fixture, "directory_mtls_roundtrip");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    ASSERT_TRUE(directory_client_open(&client, &fixture, true, false, TLS1_2_VERSION));
    ASSERT_TRUE(directory_client_handshake(&client, fixture.server));
    ASSERT_TRUE(directory_client_resolve(&client, fixture.server, (const u8 *)"device0a", 3u,
                                         0x101u, &resolve));
    ASSERT_EQ(resolve.status, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(resolve.preferred_slot, 3u);
    ASSERT_EQ(resolve.revision, 1u);
    ASSERT_TRUE(directory_client_resolve(&client, fixture.server, (const u8 *)"device0a", 7u,
                                         0x102u, &resolve));
    ASSERT_EQ(resolve.status, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(resolve.preferred_slot, 3u);
    ASSERT_EQ(resolve.revision, 1u);
    ASSERT_EQ(directory_fixture_revision(&fixture), 1u);

    memset(&snapshot_request, 0, sizeof(snapshot_request));
    snapshot_request.force_full = true;
    ASSERT_TRUE(directory_client_snapshot(&client, fixture.server, &snapshot_request,
                                          0x103u, &snapshot));
    ASSERT_EQ(snapshot.status, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(snapshot.snapshot.revision, 1u);
    ASSERT_EQ(snapshot.snapshot.count, 1u);
    ASSERT_EQ(snapshot.snapshot.records[0].preferred_slot, 3u);
    ASSERT_TRUE(directory_client_snapshot(&client, fixture.server, &snapshot_request,
                                          0x104u, &snapshot));
    ASSERT_EQ(snapshot.status, BREAK_IDENTITY_DIRECTORY_RETRY_LATER);
    ASSERT_EQ(snapshot.snapshot.count, 0u);
    ASSERT_EQ(snapshot.snapshot.revision, 1u);

    deadline = directory_monotonic_ms() + 1050u;
    while (directory_monotonic_ms() < deadline) {
        ASSERT_TRUE(core_app_identity_directory_server_step(fixture.server, 10));
    }
    ASSERT_TRUE(directory_client_snapshot(&client, fixture.server, &snapshot_request,
                                          0x105u, &snapshot));
    ASSERT_EQ(snapshot.status, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(snapshot.snapshot.count, 1u);

    snapshot_request.epoch = snapshot.snapshot.epoch;
    snapshot_request.known_revision = snapshot.snapshot.revision;
    snapshot_request.known_hash = snapshot.snapshot.hash;
    snapshot_request.force_full = false;
    ASSERT_TRUE(directory_client_snapshot(&client, fixture.server, &snapshot_request,
                                          0x106u, &snapshot));
    ASSERT_EQ(snapshot.status, BREAK_IDENTITY_DIRECTORY_UNCHANGED);
    ASSERT_EQ(snapshot.snapshot.count, 0u);
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.authenticated, 1u);
    ASSERT_EQ(stats.resolve_ok, 2u);
    ASSERT_TRUE(stats.snapshots >= 3u);
    directory_client_close(&client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(identity_directory_rejects_certless_wrong_ca_and_old_tls_without_writes)
{
    DirectoryFixture fixture;
    DirectoryClient client;
    CoreAppIdentityDirectoryServerStats stats;
    int raw_fd;
    int port;
    directory_fixture_init(&fixture, "directory_mtls_negatives");
    ASSERT_TRUE(directory_fixture_start(&fixture));

    ASSERT_TRUE(directory_client_open(&client, &fixture, false, false, TLS1_2_VERSION));
    ASSERT_FALSE(directory_client_handshake(&client, fixture.server));
    directory_client_close(&client);
    ASSERT_TRUE(directory_client_open(&client, &fixture, true, true, TLS1_2_VERSION));
    ASSERT_FALSE(directory_client_handshake(&client, fixture.server));
    directory_client_close(&client);
    ASSERT_TRUE(directory_client_open(&client, &fixture, true, false, TLS1_1_VERSION));
    ASSERT_FALSE(directory_client_handshake(&client, fixture.server));
    directory_client_close(&client);

    port = directory_read_port(fixture.port_file);
    raw_fd = directory_socket_connect(port);
    ASSERT_TRUE(raw_fd >= 0);
    ASSERT_TRUE(core_app_identity_directory_server_step(fixture.server, 0));
    ASSERT_TRUE(core_app_identity_directory_server_step(fixture.server, 0));
    (void)close(raw_fd);
    ASSERT_TRUE(core_app_identity_directory_server_step(fixture.server, 0));
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.authenticated, 0u);
    ASSERT_EQ(stats.resolve_ok, 0u);
    ASSERT_EQ(directory_fixture_revision(&fixture), 0u);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(identity_directory_stale_epochs_cannot_auth_write_reply_or_close_successor)
{
    DirectoryFixture fixture;
    BreakNetReactor *reactor;
    CoreAppIdentityDirectoryServerStats stats;
    BreakIdentityDirectoryResolveResult result;
    const u64 key = 0xd00du;
    u8 invalid[12] = {0};
    directory_fixture_init(&fixture, "directory_stale_epochs");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    reactor = core_app_identity_directory_server_reactor_for_test(fixture.server);
    ASSERT_NOT_NULL(reactor);
    ASSERT_TRUE(break_net_reactor_add_identity_with_epoch_for_test(reactor, key, 11u, NULL));
    core_app_identity_directory_server_opened_for_test(fixture.server, key, 11u);
    break_net_reactor_retire_key_for_test(reactor, key);
    ASSERT_TRUE(break_net_reactor_add_identity_with_epoch_for_test(reactor, key, 12u, NULL));
    core_app_identity_directory_server_opened_for_test(fixture.server, key, 12u);
    ASSERT_TRUE(directory_queue_resolve(fixture.server, key, 11u, 0x555u,
                                        (const u8 *)"device0a", 5u));
    core_app_identity_directory_server_process_events_for_test(fixture.server);
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.authenticated, 0u);
    ASSERT_EQ(stats.resolve_ok, 0u);
    ASSERT_EQ(stats.stale_dropped, 1u);
    ASSERT_EQ(directory_fixture_revision(&fixture), 0u);
    ASSERT_EQ(break_net_reactor_outbound_count(reactor), 0u);
    ASSERT_FALSE(break_net_reactor_close_requested_for_test(reactor, key));

    ASSERT_TRUE(directory_queue_resolve(fixture.server, key, 12u, 0x555u,
                                        (const u8 *)"device0a", 5u));
    core_app_identity_directory_server_process_events_for_test(fixture.server);
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.authenticated, 1u);
    ASSERT_EQ(stats.resolve_ok, 1u);
    ASSERT_EQ(directory_fixture_revision(&fixture), 1u);
    ASSERT_EQ(break_net_reactor_outbound_count(reactor), 1u);
    ASSERT_TRUE(directory_poll_resolve(reactor, key, 0x555u, &result));
    ASSERT_EQ(result.status, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(result.preferred_slot, 5u);
    core_app_identity_directory_server_drained_for_test(fixture.server, key, 12u);

    ASSERT_EQ(core_app_identity_directory_server_send_stale_resolve_for_test(
                  fixture.server, key, 11u, 0x556u), BREAK_NET_SEND_STALE);
    ASSERT_EQ(break_net_reactor_outbound_count(reactor), 0u);
    ASSERT_FALSE(break_net_reactor_close_requested_for_test(reactor, key));

    ASSERT_TRUE(core_app_identity_directory_server_message_for_test(
        fixture.server, key, 11u, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE,
        0x557u, 0x557u, invalid, sizeof(invalid)));
    core_app_identity_directory_server_process_events_for_test(fixture.server);
    ASSERT_EQ(break_net_reactor_outbound_count(reactor), 0u);
    ASSERT_FALSE(break_net_reactor_close_requested_for_test(reactor, key));
    ASSERT_TRUE(core_app_identity_directory_server_message_for_test(
        fixture.server, key, 12u, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE,
        0x558u, 0x558u, invalid, sizeof(invalid)));
    core_app_identity_directory_server_process_events_for_test(fixture.server);
    ASSERT_TRUE(break_net_reactor_close_requested_for_test(reactor, key));
    ASSERT_TRUE(directory_poll_resolve(reactor, key, 0x558u, &result));
    ASSERT_EQ(result.status, BREAK_IDENTITY_DIRECTORY_INVALID);
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.protocol_errors, 1u);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(identity_directory_second_outstanding_closes_without_second_commit)
{
    DirectoryFixture fixture;
    BreakNetReactor *reactor;
    CoreAppIdentityDirectoryServerStats stats;
    const u64 key = 0xabcdu;
    directory_fixture_init(&fixture, "directory_second_outstanding");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    reactor = core_app_identity_directory_server_reactor_for_test(fixture.server);
    ASSERT_TRUE(break_net_reactor_add_identity_with_epoch_for_test(reactor, key, 21u, NULL));
    core_app_identity_directory_server_opened_for_test(fixture.server, key, 21u);
    ASSERT_TRUE(directory_queue_resolve(fixture.server, key, 21u, 1u,
                                        (const u8 *)"device0a", 1u));
    ASSERT_TRUE(directory_queue_resolve(fixture.server, key, 21u, 2u,
                                        (const u8 *)"device0b", 2u));
    core_app_identity_directory_server_process_events_for_test(fixture.server);
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.resolve_ok, 1u);
    ASSERT_EQ(stats.protocol_errors, 1u);
    ASSERT_EQ(directory_fixture_revision(&fixture), 1u);
    ASSERT_EQ(break_net_reactor_outbound_count(reactor), 1u);
    ASSERT_TRUE(break_net_reactor_close_requested_for_test(reactor, key));
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(identity_directory_outbound_overload_closes_without_rolling_back_commit)
{
    DirectoryFixture fixture;
    BreakNetReactor *reactor;
    CoreAppIdentityDirectoryServerStats stats;
    DirectoryDiagnosticCapture capture;
    u8 response[BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE] = {0};
    const u64 key = 0x51u;
    u32 i;
    directory_fixture_init(&fixture, "directory_outbound_overload");
    directory_fixture_capture(&fixture, &capture);
    ASSERT_TRUE(directory_fixture_start(&fixture));
    directory_capture_bind(&capture, fixture.server);
    reactor = core_app_identity_directory_server_reactor_for_test(fixture.server);
    ASSERT_TRUE(break_net_reactor_add_identity_with_epoch_for_test(reactor, key, 31u, NULL));
    core_app_identity_directory_server_opened_for_test(fixture.server, key, 31u);
    ASSERT_TRUE(directory_queue_resolve(fixture.server, key, 31u, 1u,
                                        (const u8 *)"device0a", 1u));
    core_app_identity_directory_server_process_events_for_test(fixture.server);
    core_app_identity_directory_server_drained_for_test(fixture.server, key, 31u);
    for (i = 1u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_net_reactor_send_if_epoch(
                      reactor, key, 31u, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT,
                      BREAK_NET_PROTOCOL_VERSION, 100u + i, response, sizeof(response)),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(break_net_reactor_outbound_count(reactor), BREAK_NET_OUTBOUND_QUEUE_CAPACITY);
    ASSERT_TRUE(directory_queue_resolve(fixture.server, key, 31u, 0x999u,
                                        (const u8 *)"device0b", 2u));
    core_app_identity_directory_server_process_events_for_test(fixture.server);
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.overloaded, 1u);
    ASSERT_EQ(stats.response_send.overloaded, 1u);
    ASSERT_EQ(directory_capture_count(
                  &capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RESPONSE_SEND,
                  CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OVERLOADED),
              1u);
    ASSERT_EQ(directory_fixture_revision(&fixture), 2u);
    ASSERT_EQ(break_net_reactor_outbound_count(reactor), BREAK_NET_OUTBOUND_QUEUE_CAPACITY);
    ASSERT_TRUE(break_net_reactor_close_requested_for_test(reactor, key));
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(identity_directory_unknown_durability_returns_retry_later)
{
    DirectoryFixture fixture;
    BreakNetReactor *reactor;
    CoreAppIdentityDirectoryStore *store;
    CoreAppIdentityDirectoryServerStats stats;
    BreakIdentityDirectoryResolveResult result;
    const u64 key = 0x61u;
    directory_fixture_init(&fixture, "directory_unknown_durability");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    reactor = core_app_identity_directory_server_reactor_for_test(fixture.server);
    store = core_app_identity_directory_server_store_for_test(fixture.server);
    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN);
    ASSERT_TRUE(break_net_reactor_add_identity_with_epoch_for_test(reactor, key, 41u, NULL));
    core_app_identity_directory_server_opened_for_test(fixture.server, key, 41u);
    ASSERT_TRUE(directory_queue_resolve(fixture.server, key, 41u, 0x777u,
                                        (const u8 *)"device0a", 4u));
    core_app_identity_directory_server_process_events_for_test(fixture.server);
    ASSERT_TRUE(directory_poll_resolve(reactor, key, 0x777u, &result));
    ASSERT_EQ(result.status, BREAK_IDENTITY_DIRECTORY_RETRY_LATER);
    ASSERT_EQ(result.revision, 0u);
    ASSERT_EQ(directory_fixture_revision(&fixture), 0u);
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.resolve_ok, 0u);
    ASSERT_EQ(stats.storage_retries, 1u);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

static bool directory_service_resolve(DirectoryFixture *fixture, BreakNetReactor *reactor,
                                      u64 key, u64 epoch, u64 correlation, const u8 key_id[8],
                                      u32 candidate, BreakIdentityDirectoryResolveResult *result)
{
    bool ok = directory_queue_resolve(fixture->server, key, epoch, correlation, key_id, candidate);
    core_app_identity_directory_server_process_events_for_test(fixture->server);
    ok = directory_poll_resolve(reactor, key, correlation, result) && ok;
    core_app_identity_directory_server_drained_for_test(fixture->server, key, epoch);
    return ok;
}

TEST(identity_directory_unknown_durability_recovers_in_running_service)
{
    DirectoryFixture fixture;
    BreakNetReactor *reactor;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryResolveResult resolve;
    BreakIdentityDirectorySnapshotResult snapshot;
    BreakIdentityDirectorySnapshotRequest snapshot_request;
    DirectoryDiagnosticCapture capture;
    CoreAppIdentityDirectoryServerStats stats;
    static char old_text[32769];
    static char pending_text[32769];
    static char third_text[32769];
    static char visible_text[32769];
    usize old_size = 0u;
    usize pending_size = 0u;
    usize third_size = 0u;
    usize visible_size = 0u;
    const u64 key = 0x62u;
    directory_fixture_init(&fixture, "directory_service_recovery");
    directory_fixture_capture(&fixture, &capture);
    ASSERT_TRUE(directory_fixture_start(&fixture));
    directory_capture_bind(&capture, fixture.server);
    reactor = core_app_identity_directory_server_reactor_for_test(fixture.server);
    store = core_app_identity_directory_server_store_for_test(fixture.server);
    ASSERT_TRUE(directory_read_store(&fixture, old_text, sizeof(old_text), &old_size));
    ASSERT_TRUE(break_net_reactor_add_identity_with_epoch_for_test(reactor, key, 42u, NULL));
    core_app_identity_directory_server_opened_for_test(fixture.server, key, 42u);

    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN);
    ASSERT_TRUE(directory_service_resolve(&fixture, reactor, key, 42u, 0x1001u,
                                          (const u8 *)"device0a", 4u, &resolve));
    ASSERT_EQ(resolve.status, BREAK_IDENTITY_DIRECTORY_RETRY_LATER);
    ASSERT_EQ(resolve.revision, 0u);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.commit.retry_later, 1u);
    ASSERT_EQ(stats.response_send.ok, 1u);
    ASSERT_EQ(directory_capture_count(&capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COMMIT,
                                      CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_RETRY_LATER),
              1u);
    ASSERT_TRUE(directory_read_store(&fixture, pending_text, sizeof(pending_text), &pending_size));
    ASSERT_TRUE(pending_size != old_size || memcmp(pending_text, old_text, old_size) != 0);

    memset(&snapshot_request, 0, sizeof(snapshot_request));
    snapshot_request.epoch.bytes[0] = 0xffu;
    snapshot_request.known_hash.bytes[0] = 0xffu;
    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED);
    ASSERT_TRUE(directory_queue_snapshot(fixture.server, key, 42u, 0x1002u, &snapshot_request));
    core_app_identity_directory_server_process_events_for_test(fixture.server);
    ASSERT_TRUE(directory_poll_snapshot(reactor, key, 0x1002u, &snapshot));
    core_app_identity_directory_server_drained_for_test(fixture.server, key, 42u);
    ASSERT_EQ(snapshot.status, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(snapshot.snapshot.revision, 0u);
    ASSERT_EQ(snapshot.snapshot.count, 0u);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));

    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED);
    ASSERT_TRUE(directory_service_resolve(&fixture, reactor, key, 42u, 0x1003u,
                                          (const u8 *)"device0b", 2u, &resolve));
    ASSERT_EQ(resolve.status, BREAK_IDENTITY_DIRECTORY_RETRY_LATER);
    ASSERT_EQ(resolve.revision, 0u);
    ASSERT_EQ(directory_fixture_revision(&fixture), 0u);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));

    core_app_identity_directory_store_inject_commit_for_test(
        store, PLATFORM_ATOMIC_NOT_COMMITTED_TARGET_UNCHANGED);
    ASSERT_TRUE(directory_service_resolve(&fixture, reactor, key, 42u, 0x1004u,
                                          (const u8 *)"device0a", 4u, &resolve));
    ASSERT_EQ(resolve.status, BREAK_IDENTITY_DIRECTORY_RETRY_LATER);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.recovery.retry_later, 2u);
    ASSERT_EQ(directory_capture_count(&capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RECOVERY,
                                      CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_RETRY_LATER),
              1u);

    ASSERT_TRUE(directory_write_store(&fixture, old_text, old_size));
    ASSERT_TRUE(directory_service_resolve(&fixture, reactor, key, 42u, 0x1005u,
                                          (const u8 *)"device0a", 4u, &resolve));
    ASSERT_EQ(resolve.status, BREAK_IDENTITY_DIRECTORY_RETRY_LATER);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
    ASSERT_TRUE(directory_read_store(&fixture, visible_text, sizeof(visible_text), &visible_size));
    ASSERT_EQ(visible_size, old_size);
    ASSERT_TRUE(memcmp(visible_text, old_text, old_size) == 0);

    ASSERT_TRUE(directory_write_store(&fixture, pending_text, pending_size));
    ASSERT_TRUE(directory_write_third_party_store(&fixture));
    ASSERT_TRUE(directory_read_store(&fixture, third_text, sizeof(third_text), &third_size));
    ASSERT_TRUE(directory_service_resolve(&fixture, reactor, key, 42u, 0x1006u,
                                          (const u8 *)"device0a", 4u, &resolve));
    ASSERT_EQ(resolve.status, BREAK_IDENTITY_DIRECTORY_RETRY_LATER);
    ASSERT_TRUE(core_app_identity_directory_store_needs_recovery(store));
    ASSERT_TRUE(directory_read_store(&fixture, visible_text, sizeof(visible_text), &visible_size));
    ASSERT_EQ(visible_size, third_size);
    ASSERT_TRUE(memcmp(visible_text, third_text, third_size) == 0);
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.recovery.conflict, 2u);
    ASSERT_EQ(directory_capture_count(&capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RECOVERY,
                                      CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_CONFLICT),
              1u);

    ASSERT_TRUE(directory_write_store(&fixture, pending_text, pending_size));
    ASSERT_TRUE(directory_service_resolve(&fixture, reactor, key, 42u, 0x1007u,
                                          (const u8 *)"device0a", 4u, &resolve));
    ASSERT_EQ(resolve.status, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(resolve.preferred_slot, 4u);
    ASSERT_EQ(resolve.revision, 1u);
    ASSERT_FALSE(core_app_identity_directory_store_needs_recovery(store));
    ASSERT_EQ(directory_fixture_revision(&fixture), 1u);
    ASSERT_TRUE(directory_read_store(&fixture, visible_text, sizeof(visible_text), &visible_size));
    ASSERT_EQ(visible_size, pending_size);
    ASSERT_TRUE(memcmp(visible_text, pending_text, pending_size) == 0);
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.recovery.ok, 1u);
    ASSERT_EQ(stats.response_send.ok, 7u);
    ASSERT_EQ(directory_capture_count(&capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RECOVERY,
                                      CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK),
              1u);
    ASSERT_EQ(directory_capture_count(
                  &capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RESPONSE_SEND,
                  CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK),
              1u);

    ASSERT_TRUE(directory_service_resolve(&fixture, reactor, key, 42u, 0x1008u,
                                          (const u8 *)"device0a", 7u, &resolve));
    ASSERT_EQ(resolve.status, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(resolve.preferred_slot, 4u);
    ASSERT_EQ(resolve.revision, 1u);
    ASSERT_TRUE(directory_service_resolve(&fixture, reactor, key, 42u, 0x1009u,
                                          (const u8 *)"device0b", 2u, &resolve));
    ASSERT_EQ(resolve.status, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(resolve.preferred_slot, 2u);
    ASSERT_EQ(resolve.revision, 2u);
    stats = core_app_identity_directory_server_stats(fixture.server);
    ASSERT_EQ(stats.commit.ok, 1u);
    ASSERT_EQ(stats.response_send.ok, 9u);
    ASSERT_EQ(directory_capture_count(
                  &capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RESPONSE_SEND,
                  CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK),
              1u);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(identity_directory_dropped_event_is_fatal_and_stops_writes)
{
    DirectoryFixture fixture;
    BreakNetReactor *reactor;
    u8 payload = 0u;
    u32 i;
    directory_fixture_init(&fixture, "directory_event_drop");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    reactor = core_app_identity_directory_server_reactor_for_test(fixture.server);
    for (i = 0u; i < BREAK_NET_EVENT_QUEUE_CAPACITY; ++i) {
        ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, i + 1u));
    }
    ASSERT_FALSE(break_net_reactor_enqueue_message_for_test(
        reactor, 999u, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE,
        BREAK_NET_PROTOCOL_VERSION, &payload, sizeof(payload)));
    ASSERT_FALSE(core_app_identity_directory_server_step(fixture.server, 0));
    ASSERT_TRUE(break_net_reactor_add_identity_with_epoch_for_test(reactor, 0x71u, 51u, NULL));
    ASSERT_EQ(core_app_identity_directory_server_send_stale_resolve_for_test(
                  fixture.server, 0x71u, 51u, 1u), BREAK_NET_SEND_CLOSED);
    ASSERT_EQ(break_net_reactor_outbound_count(reactor), 0u);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

typedef struct DirectoryStepThread {
    CoreAppIdentityDirectoryServer *server;
    bool result;
} DirectoryStepThread;

static void *directory_step_thread_main(void *user)
{
    DirectoryStepThread *thread = (DirectoryStepThread *)user;
    thread->result = core_app_identity_directory_server_step(thread->server, 0);
    return NULL;
}

TEST(identity_directory_stop_timeout_retains_server_lock_and_port_file)
{
    DirectoryFixture fixture;
    CoreAppIdentityDirectoryServer *second;
    pthread_t thread;
    DirectoryStepThread args;
    DirectoryDiagnosticCapture capture;
    CoreAppIdentityDirectoryServerStats stats;
    bool first_destroy;
    bool second_destroy;
    bool second_rejected;
    bool port_retained;
    directory_fixture_init(&fixture, "directory_stop_timeout");
    directory_fixture_capture(&fixture, &capture);
    ASSERT_TRUE(directory_fixture_start(&fixture));
    directory_capture_bind(&capture, fixture.server);
    ASSERT_TRUE(break_net_reactor_step_delay_for_test(
        core_app_identity_directory_server_reactor_for_test(fixture.server), 100u));
    memset(&args, 0, sizeof(args));
    args.server = fixture.server;
    ASSERT_EQ(pthread_create(&thread, NULL, directory_step_thread_main, &args), 0);
    directory_sleep_ms(20u);
    first_destroy = core_app_identity_directory_server_destroy(fixture.server);
    stats = core_app_identity_directory_server_stats(fixture.server);
    port_retained = access(fixture.port_file, F_OK) == 0;
    fixture.config.initialize = false;
    second = core_app_identity_directory_server_create(&fixture.config);
    second_rejected = second == NULL;
    if (second != NULL) (void)core_app_identity_directory_server_destroy(second);
    ASSERT_EQ(pthread_join(thread, NULL), 0);
    second_destroy = core_app_identity_directory_server_destroy(fixture.server);
    fixture.server = NULL;
    ASSERT_FALSE(first_destroy);
    ASSERT_EQ(stats.stop.timeout, 1u);
    ASSERT_EQ(directory_capture_count(&capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_STOP,
                                      CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_TIMEOUT),
              1u);
    ASSERT_TRUE(port_retained);
    ASSERT_TRUE(second_rejected);
    ASSERT_TRUE(args.result);
    ASSERT_TRUE(second_destroy);
    ASSERT_EQ(capture.stats.stop.ok, 1u);
    ASSERT_EQ(directory_capture_count(&capture, CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_STOP,
                                      CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK),
              1u);
    ASSERT_FALSE(access(fixture.port_file, F_OK) == 0);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(identity_directory_port_file_unknown_fails_start)
{
    DirectoryFixture fixture;
    bool started;
    bool port_visible;
    bool destroyed;
    directory_fixture_init(&fixture, "directory_port_unknown_start");
    fixture.server = core_app_identity_directory_server_create(&fixture.config);
    ASSERT_NOT_NULL(fixture.server);
    core_app_identity_directory_server_inject_port_commit_for_test(
        fixture.server, PLATFORM_ATOMIC_RENAMED_DURABILITY_UNKNOWN);
    started = core_app_identity_directory_server_start(fixture.server);
    port_visible = access(fixture.port_file, F_OK) == 0;
    destroyed = directory_fixture_destroy(&fixture);
    ASSERT_FALSE(started);
    ASSERT_FALSE(port_visible);
    ASSERT_TRUE(destroyed);
}

static pid_t directory_process_start(const char *executable, const DirectoryFixture *fixture,
                                     bool initialize, bool crash_after_commit,
                                     bool port_file_durability_unknown, bool cleanup_failure,
                                     const char *output_path)
{
    char *arguments[18];
    usize count = 0u;
    pid_t pid;
    arguments[count++] = (char *)executable;
    arguments[count++] = "--bind";
    arguments[count++] = "127.0.0.1:0";
    arguments[count++] = "--tls-cert";
    arguments[count++] = (char *)fixture->server_cert;
    arguments[count++] = "--tls-key";
    arguments[count++] = (char *)fixture->server_key;
    arguments[count++] = "--tls-client-ca";
    arguments[count++] = (char *)fixture->ca;
    arguments[count++] = "--storage";
    arguments[count++] = (char *)fixture->storage;
    arguments[count++] = "--port-file";
    arguments[count++] = (char *)fixture->port_file;
    if (initialize) arguments[count++] = "--initialize";
    if (crash_after_commit) arguments[count++] = "--test-crash-after-commit";
    if (port_file_durability_unknown) {
        arguments[count++] = "--test-port-file-durability-unknown";
    }
    if (cleanup_failure) arguments[count++] = "--test-cleanup-failure";
    arguments[count] = NULL;
    pid = fork();
    if (pid == 0) {
        int nullfd = output_path != NULL
                         ? open(output_path, O_WRONLY | O_CREAT | O_TRUNC, 0600)
                         : open("/dev/null", O_WRONLY);
        if (nullfd >= 0) {
            (void)dup2(nullfd, STDOUT_FILENO);
            (void)dup2(nullfd, STDERR_FILENO);
            (void)close(nullfd);
        }
        execv(executable, arguments);
        _exit(127);
    }
    return pid;
}

static bool directory_process_wait(pid_t pid, int expected_status)
{
    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) return false;
    }
    return WIFEXITED(status) && WEXITSTATUS(status) == expected_status;
}

static int directory_process_wait_bounded(pid_t pid, u32 timeout_ms)
{
    u64 deadline = directory_monotonic_ms() + timeout_ms;
    for (;;) {
        int status = 0;
        pid_t result = waitpid(pid, &status, WNOHANG);
        if (result == pid) {
            if (WIFEXITED(status)) return WEXITSTATUS(status);
            if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
            return -1;
        }
        if (result < 0 && errno != EINTR) return -1;
        if (directory_monotonic_ms() >= deadline) return -1;
        directory_sleep_ms(10u);
    }
}

static bool directory_read_diagnostic_log(const DirectoryFixture *fixture, char *out,
                                          usize capacity)
{
    FILE *file;
    usize size;
    bool ok;
    if (capacity == 0u) return false;
    file = fopen(fixture->diagnostic_log, "rb");
    if (file == NULL) return false;
    size = fread(out, 1u, capacity - 1u, file);
    ok = !ferror(file) && fclose(file) == 0;
    out[size] = '\0';
    return ok;
}

static u32 directory_text_count(const char *text, const char *needle)
{
    u32 count = 0u;
    usize size = strlen(needle);
    const char *at = text;
    while ((at = strstr(at, needle)) != NULL) {
        ++count;
        at += size;
    }
    return count;
}

TEST(identity_directory_cli_port_file_unknown_is_not_ready)
{
    DirectoryFixture fixture;
    pid_t process;
    int exit_code;
    bool ready;
    bool log_read;
    bool cleaned;
    char log[16384];
    const char *initialization_stats =
        "event=identity_directory_server_stats stage=initialization ok=1 failed=1 busy=0 "
        "conflict=0 retry_later=0 timeout=0 overloaded=0 stale=0\n";
    const char *stop_stats =
        "event=identity_directory_server_stats stage=stop ok=1 failed=0 busy=0 conflict=0 "
        "retry_later=0 timeout=0 overloaded=0 stale=0\n";
    directory_fixture_init(&fixture, "directory_port_unknown_cli");
    process = directory_process_start(DIRECTORY_RELEASE_EXECUTABLE, &fixture,
                                      true, false, true, false, NULL);
    ASSERT_TRUE(process > 0);
    ASSERT_TRUE(directory_process_wait(process, 2u));
    ASSERT_FALSE(access(fixture.storage, F_OK) == 0);

    process = directory_process_start(DIRECTORY_TEST_EXECUTABLE, &fixture,
                                      true, false, true, false, fixture.diagnostic_log);
    ASSERT_TRUE(process > 0);
    exit_code = directory_process_wait_bounded(process, 2000u);
    ready = directory_read_port(fixture.port_file) > 0;
    if (exit_code < 0) {
        (void)kill(process, SIGTERM);
        (void)directory_process_wait(process, 0u);
    }
    log_read = directory_read_diagnostic_log(&fixture, log, sizeof(log));
    cleaned = directory_fixture_destroy(&fixture);
    ASSERT_FALSE(ready);
    ASSERT_EQ(exit_code, 1);
    ASSERT_TRUE(log_read);
    ASSERT_EQ(directory_text_count(
                  log, "event=identity_directory_server stage=initialization result=failed "
                       "revision=0\n"),
              1u);
    ASSERT_EQ(directory_text_count(log, initialization_stats), 1u);
    ASSERT_EQ(directory_text_count(log, stop_stats), 1u);
    ASSERT_TRUE(strstr(log, fixture.storage) == NULL);
    ASSERT_TRUE(cleaned);
}

TEST(identity_directory_cli_crash_is_test_only_and_commit_is_idempotent)
{
    DirectoryFixture fixture;
    DirectoryClient client;
    CoreAppIdentityDirectoryStoreConfig store_config;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    BreakIdentityDirectoryResolveResult result;
    pid_t process;
    int port = 0;
    bool received;
    directory_fixture_init(&fixture, "directory_cli_crash");
    process = directory_process_start(DIRECTORY_RELEASE_EXECUTABLE, &fixture, true, true, false, false, NULL);
    ASSERT_TRUE(process > 0);
    ASSERT_TRUE(directory_process_wait(process, 2u));
    ASSERT_FALSE(access(fixture.storage, F_OK) == 0);

    process = directory_process_start(DIRECTORY_TEST_EXECUTABLE, &fixture, true, true, false, false, NULL);
    ASSERT_TRUE(process > 0);
    ASSERT_TRUE(directory_wait_port(fixture.port_file, &port));
    ASSERT_TRUE(directory_client_open(&client, &fixture, true, false, TLS1_2_VERSION));
    ASSERT_TRUE(directory_client_handshake(&client, NULL));
    {
        BreakIdentityDirectoryResolveRequest request;
        u8 payload[12];
        memcpy(request.key_id, "device0a", 8u);
        request.candidate_slot = 6u;
        ASSERT_TRUE(break_identity_directory_encode_resolve_request(&request, payload,
                                                                    sizeof(payload)));
        ASSERT_TRUE(directory_client_send(&client, NULL,
                                          BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE,
                                          0x888u, payload, sizeof(payload)));
    }
    received = directory_client_receive(
        &client, NULL, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT,
        0x888u, &result, sizeof(result), &(usize){0});
    ASSERT_FALSE(received);
    directory_client_close(&client);
    ASSERT_TRUE(directory_process_wait(process, 70));

    memset(&store_config, 0, sizeof(store_config));
    store_config.path = fixture.storage;
    store = core_app_identity_directory_store_create(&store_config, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->revision, 1u);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->count, 1u);
    ASSERT_EQ(core_app_identity_directory_store_snapshot(store)->records[0].preferred_slot, 6u);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(identity_directory_cli_read_failure_has_causal_final_counters)
{
    DirectoryFixture fixture;
    CoreAppIdentityDirectoryStoreConfig store_config;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    pid_t process;
    char log[16384];
    size_t log_size;
    FILE *log_file;
    int exit_code;
    directory_fixture_init(&fixture, "directory_cli_read_failure");
    memset(&store_config, 0, sizeof(store_config));
    store_config.path = fixture.storage;
    store_config.initialize = true;
    store = core_app_identity_directory_store_create(&store_config, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    ASSERT_TRUE(directory_write_store(&fixture, "broken\n", 7u));
    process = directory_process_start(DIRECTORY_RELEASE_EXECUTABLE, &fixture, false, false, false, false,
                                      fixture.diagnostic_log);
    ASSERT_TRUE(process > 0);
    exit_code = directory_process_wait_bounded(process, 2000u);
    ASSERT_EQ(exit_code, 1);
    log_file = fopen(fixture.diagnostic_log, "rb");
    ASSERT_NOT_NULL(log_file);
    log_size = fread(log, 1u, sizeof(log) - 1u, log_file);
    ASSERT_FALSE(ferror(log_file));
    ASSERT_EQ(fclose(log_file), 0);
    log[log_size] = '\0';
    ASSERT_EQ(directory_text_count(log, "event=identity_directory_server stage=read result=failed "
                                        "revision=0\n"),
              1u);
    ASSERT_EQ(directory_text_count(log, "event=identity_directory_server_stats stage=read ok=0 "
                                        "failed=1 busy=0 conflict=0 retry_later=0 timeout=0 "
                                        "overloaded=0 stale=0\n"),
              1u);
    ASSERT_EQ(directory_text_count(log, "event=identity_directory_server_stats stage=initialization "
                                        "ok=0 failed=1 busy=0 conflict=0 retry_later=0 timeout=0 "
                                        "overloaded=0 stale=0\n"),
              1u);
    ASSERT_TRUE(strstr(log, fixture.storage) == NULL);
    ASSERT_TRUE(strstr(log, fixture.server_cert) == NULL);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(identity_directory_cli_cleanup_failure_is_destroyed_and_reports_once)
{
    DirectoryFixture fixture;
    pid_t process;
    int port = 0;
    char log[16384];
    const char *stop_event =
        "event=identity_directory_server stage=stop result=failed revision=0\n";
    const char *stop_stats =
        "event=identity_directory_server_stats stage=stop ok=0 failed=1 busy=0 conflict=0 "
        "retry_later=0 timeout=0 overloaded=0 stale=0\n";
    const char *initialization_stats =
        "event=identity_directory_server_stats stage=initialization ok=1 failed=0 busy=0 "
        "conflict=0 retry_later=0 timeout=0 overloaded=0 stale=0\n";
    directory_fixture_init(&fixture, "directory_cli_cleanup_failure");
    process = directory_process_start(DIRECTORY_RELEASE_EXECUTABLE, &fixture, true, false, false,
                                      true, NULL);
    ASSERT_TRUE(process > 0);
    ASSERT_TRUE(directory_process_wait(process, 2u));
    ASSERT_FALSE(access(fixture.storage, F_OK) == 0);
    process = directory_process_start(DIRECTORY_TEST_EXECUTABLE, &fixture, true, false, false,
                                      true, fixture.diagnostic_log);
    ASSERT_TRUE(process > 0);
    ASSERT_TRUE(directory_wait_port(fixture.port_file, &port));
    ASSERT_EQ(kill(process, SIGTERM), 0);
    ASSERT_TRUE(directory_process_wait(process, 1u));
    ASSERT_FALSE(access(fixture.port_file, F_OK) == 0);
    ASSERT_TRUE(directory_read_diagnostic_log(&fixture, log, sizeof(log)));
    ASSERT_EQ(directory_text_count(log, stop_event), 1u);
    ASSERT_EQ(directory_text_count(log, stop_stats), 1u);
    ASSERT_EQ(directory_text_count(log, initialization_stats), 1u);
    ASSERT_TRUE(strstr(log, "AddressSanitizer") == NULL);
    ASSERT_TRUE(strstr(log, fixture.storage) == NULL);
    ASSERT_TRUE(strstr(log, fixture.server_cert) == NULL);
    ASSERT_TRUE(strstr(log, "device0a") == NULL);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(identity_directory_cli_signal_stop_removes_port_file)
{
    DirectoryFixture fixture;
    CoreAppIdentityDirectoryStoreConfig store_config;
    CoreAppIdentityDirectoryStoreOutcome outcome;
    CoreAppIdentityDirectoryStore *store;
    pid_t process;
    int port = 0;
    char log[16384];
    size_t log_size;
    FILE *log_file;
    directory_fixture_init(&fixture, "directory_cli_signal");
    process = directory_process_start(DIRECTORY_RELEASE_EXECUTABLE, &fixture, true, false, false, false,
                                      fixture.diagnostic_log);
    ASSERT_TRUE(process > 0);
    ASSERT_TRUE(directory_wait_port(fixture.port_file, &port));
    ASSERT_EQ(kill(process, SIGTERM), 0);
    ASSERT_TRUE(directory_process_wait(process, 0));
    ASSERT_FALSE(access(fixture.port_file, F_OK) == 0);
    log_file = fopen(fixture.diagnostic_log, "rb");
    ASSERT_NOT_NULL(log_file);
    log_size = fread(log, 1u, sizeof(log) - 1u, log_file);
    ASSERT_FALSE(ferror(log_file));
    ASSERT_EQ(fclose(log_file), 0);
    log[log_size] = '\0';
    ASSERT_EQ(directory_text_count(log, "event=identity_directory_server stage=initialization "
                                        "result=ok revision=0\n"),
              1u);
    ASSERT_EQ(directory_text_count(log, "event=identity_directory_server stage=stop result=ok "
                                        "revision=0\n"),
              1u);
    ASSERT_EQ(directory_text_count(log, "event=identity_directory_server_stats stage=stop ok=1 "
                                        "failed=0 busy=0 conflict=0 retry_later=0 timeout=0 "
                                        "overloaded=0 stale=0\n"),
              1u);
    ASSERT_TRUE(strstr(log, fixture.storage) == NULL);
    ASSERT_TRUE(strstr(log, fixture.server_cert) == NULL);
    ASSERT_TRUE(strstr(log, fixture.client_key) == NULL);
    ASSERT_TRUE(strstr(log, "device0a") == NULL);
    ASSERT_TRUE(strstr(log, "PRIVATE KEY") == NULL);
    memset(&store_config, 0, sizeof(store_config));
    store_config.path = fixture.storage;
    store = core_app_identity_directory_store_create(&store_config, &outcome);
    ASSERT_NOT_NULL(store);
    ASSERT_TRUE(core_app_identity_directory_store_destroy(store));
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST_MAIN_BEGIN()
    RUN_TEST(identity_directory_config_and_cipher_passthrough);
    RUN_TEST(identity_directory_diagnostics_distinguish_initialization_lock_and_read);
    RUN_TEST(identity_directory_mtls_resolve_snapshot_and_idempotence);
    RUN_TEST(identity_directory_rejects_certless_wrong_ca_and_old_tls_without_writes);
    RUN_TEST(identity_directory_stale_epochs_cannot_auth_write_reply_or_close_successor);
    RUN_TEST(identity_directory_second_outstanding_closes_without_second_commit);
    RUN_TEST(identity_directory_outbound_overload_closes_without_rolling_back_commit);
    RUN_TEST(identity_directory_unknown_durability_returns_retry_later);
    RUN_TEST(identity_directory_unknown_durability_recovers_in_running_service);
    RUN_TEST(identity_directory_dropped_event_is_fatal_and_stops_writes);
    RUN_TEST(identity_directory_stop_timeout_retains_server_lock_and_port_file);
    RUN_TEST(identity_directory_port_file_unknown_fails_start);
    RUN_TEST(identity_directory_cli_port_file_unknown_is_not_ready);
    RUN_TEST(identity_directory_cli_crash_is_test_only_and_commit_is_idempotent);
    RUN_TEST(identity_directory_cli_read_failure_has_causal_final_counters);
    RUN_TEST(identity_directory_cli_cleanup_failure_is_destroyed_and_reports_once);
    RUN_TEST(identity_directory_cli_signal_stop_removes_port_file);
TEST_MAIN_END()
