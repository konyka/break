#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "test_framework.h"

#include "../apps/core_app/core_app_identity_directory_server.h"
#include "../apps/core_app/core_app_identity_directory_store.h"

#include <network/break_identity_directory_client.h>
#include <network/break_identity_directory_socket.h>
#include <network/break_net_envelope.h>
#include <openssl/err.h>
#include <openssl/ssl.h>
#include <openssl/x509v3.h>
#include <platform/time.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define DIRECTORY_TEST_CERTS CORE_APP_IDENTITY_DIRECTORY_TEST_CERT_DIR
#define DIRECTORY_TEST_ITERATIONS 10000u

typedef struct DirectoryFixture {
    char storage[256];
    char lock_path[288];
    char port_file[288];
    char server_cert[256];
    char server_key[256];
    char no_ip_cert[256];
    char no_ip_key[256];
    char client_cert[256];
    char client_key[256];
    char wrong_client_cert[256];
    char wrong_client_key[256];
    char ca[256];
    char wrong_ca[256];
    CoreAppIdentityDirectoryServerConfig config;
    CoreAppIdentityDirectoryServer *server;
} DirectoryFixture;

typedef struct TestClock {
    u64 now_ms;
    u64 last_ms;
    u64 advance_ms;
    bool fail;
    bool stall_after_snapshot;
    u64 stall_release_ms;
    CoreAppIdentityDirectoryServer *server;
} TestClock;

typedef struct TestRandom {
    u64 value;
    u32 zero_count;
    u32 calls;
    bool fail;
    const u64 *sequence;
    usize sequence_size;
    usize sequence_index;
} TestRandom;

static void directory_sleep_ms(u32 milliseconds)
{
    struct timespec delay;
    delay.tv_sec = (time_t)(milliseconds / 1000u);
    delay.tv_nsec = (long)(milliseconds % 1000u) * 1000000L;
    while (nanosleep(&delay, &delay) != 0 && errno == EINTR) {
    }
}

static void directory_path(char *out, usize capacity, const char *name)
{
    int written = snprintf(out, capacity, "%s/%s", DIRECTORY_TEST_CERTS, name);
    if (written <= 0 || (usize)written >= capacity) abort();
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

static u64 directory_revision(const DirectoryFixture *fixture)
{
    CoreAppIdentityDirectoryStore *store;
    const BreakIdentityDirectorySnapshot *snapshot;
    if (fixture->server == NULL) return UINT64_MAX;
    store = core_app_identity_directory_server_store_for_test(fixture->server);
    snapshot = core_app_identity_directory_store_snapshot(store);
    return snapshot != NULL ? snapshot->revision : UINT64_MAX;
}

static void directory_fixture_init(DirectoryFixture *fixture, const char *name)
{
    char base[192];
    memset(fixture, 0, sizeof(*fixture));
    (void)test_tmp(base, sizeof(base), name);
    if (snprintf(fixture->storage, sizeof(fixture->storage), "%s.directory", base) <= 0 ||
        snprintf(fixture->lock_path, sizeof(fixture->lock_path), "%s.lock", fixture->storage) <= 0 ||
        snprintf(fixture->port_file, sizeof(fixture->port_file), "%s.port", base) <= 0) {
        abort();
    }
    directory_path(fixture->server_cert, sizeof(fixture->server_cert), "server.pem");
    directory_path(fixture->server_key, sizeof(fixture->server_key), "server.key");
    directory_path(fixture->no_ip_cert, sizeof(fixture->no_ip_cert), "no-ip-server.pem");
    directory_path(fixture->no_ip_key, sizeof(fixture->no_ip_key), "no-ip-server.key");
    directory_path(fixture->client_cert, sizeof(fixture->client_cert), "client.pem");
    directory_path(fixture->client_key, sizeof(fixture->client_key), "client.key");
    directory_path(fixture->wrong_client_cert, sizeof(fixture->wrong_client_cert),
                   "wrong-client.pem");
    directory_path(fixture->wrong_client_key, sizeof(fixture->wrong_client_key),
                   "wrong-client.key");
    directory_path(fixture->ca, sizeof(fixture->ca), "ca.pem");
    directory_path(fixture->wrong_ca, sizeof(fixture->wrong_ca), "wrong-ca.pem");
    (void)remove(fixture->storage);
    (void)remove(fixture->lock_path);
    (void)remove(fixture->port_file);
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
    return ok;
}

static bool directory_fixture_restart(DirectoryFixture *fixture)
{
    char bind[64];
    int port = directory_read_port(fixture->port_file);
    if (port <= 0 || fixture->server == NULL) return false;
    if (snprintf(bind, sizeof(bind), "127.0.0.1:%d", port) <= 0) return false;
    core_app_identity_directory_server_request_stop(fixture->server);
    if (!core_app_identity_directory_server_destroy(fixture->server)) return false;
    fixture->server = NULL;
    fixture->config.bind = bind;
    fixture->config.initialize = false;
    return directory_fixture_start(fixture);
}

static bool test_clock_ms(void *user, u64 *out_ms)
{
    TestClock *clock = (TestClock *)user;
    if (clock->fail) return false;
    if (clock->server != NULL &&
        (!clock->stall_after_snapshot ||
         core_app_identity_directory_server_stats(clock->server).snapshots == 0u ||
         (clock->stall_release_ms != 0u && clock->now_ms >= clock->stall_release_ms))) {
        (void)core_app_identity_directory_server_step(clock->server, 0);
    }
    *out_ms = clock->now_ms;
    clock->last_ms = clock->now_ms;
    clock->now_ms += clock->advance_ms;
    return true;
}

static bool test_random(void *user, u8 *out, usize size)
{
    TestRandom *random = (TestRandom *)user;
    u64 value;
    ++random->calls;
    if (random->fail || size != 8u) return false;
    if (random->zero_count != 0u) {
        --random->zero_count;
        value = 0u;
    } else if (random->sequence != NULL && random->sequence_index < random->sequence_size) {
        value = random->sequence[random->sequence_index++];
    } else {
        value = random->value;
    }
    for (u32 i = 0u; i < 8u; ++i) out[i] = (u8)(value >> (8u * i));
    return true;
}

static BreakIdentityDirectoryClientConfig client_config(
    const DirectoryFixture *fixture, TestClock *clock, TestRandom *random)
{
    BreakIdentityDirectoryClientConfig config;
    memset(&config, 0, sizeof(config));
    config.address = "127.0.0.1";
    config.port = (u16)directory_read_port(fixture->port_file);
    config.ca_file = fixture->ca;
    config.cert_file = fixture->client_cert;
    config.key_file = fixture->client_key;
    config.clock_ms = test_clock_ms;
    config.clock_user = clock;
    if (random != NULL) {
        config.random = test_random;
        config.random_user = random;
    }
    return config;
}

static u32 drain_events(BreakIdentityDirectoryClient *client)
{
    BreakIdentityDirectoryClientEvent event;
    u32 count = 0u;
    while (break_identity_directory_client_poll_event(client, &event)) ++count;
    return count;
}

static bool wait_for_event(BreakIdentityDirectoryClient *client, DirectoryFixture *fixture,
                           BreakIdentityDirectoryClientEventType type,
                           BreakIdentityDirectoryClientEvent *out)
{
    for (u32 i = 0u; i < DIRECTORY_TEST_ITERATIONS; ++i) {
        BreakIdentityDirectoryClientResult result = break_identity_directory_client_step(client);
        BreakIdentityDirectoryClientEvent event;
        if (result != BREAK_IDENTITY_DIRECTORY_CLIENT_OK &&
            result != BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED &&
            (type != BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_READY ||
             result != BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED)) {
            return false;
        }
        if (fixture->server != NULL &&
            !core_app_identity_directory_server_step(fixture->server, 0)) {
            return false;
        }
        if (break_identity_directory_client_poll_event(client, &event)) {
            if (event.type == type) {
                *out = event;
                return true;
            }
        }
        directory_sleep_ms(1u);
    }
    return false;
}

static bool encode_resolve_envelope(u64 correlation, u8 *out, usize capacity, usize *out_size)
{
    BreakIdentityDirectoryResolveResult result;
    BreakNetMessageRegistry registry;
    BreakNetEnvelope envelope;
    u8 payload[BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE];
    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    result.preferred_slot = 2u;
    result.revision = 1u;
    memcpy(result.key_id, "device0a", 8u);
    break_identity_directory_message_registry(&registry);
    memset(&envelope, 0, sizeof(envelope));
    envelope.protocol_version = BREAK_NET_PROTOCOL_VERSION;
    envelope.message_id = BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT;
    envelope.sequence = 500u;
    envelope.correlation_id = correlation;
    envelope.payload = payload;
    envelope.payload_size = sizeof(payload);
    return break_identity_directory_encode_resolve_result(&result, payload, sizeof(payload)) &&
           break_net_envelope_encode_with_registry(&registry, &envelope, out, capacity,
                                                   out_size) == BREAK_NET_ENVELOPE_OK;
}

TEST(checked_clock_reports_failures_and_overflow_without_touching_output)
{
    u64 value = 0u;
    ASSERT_TRUE(time_microseconds_checked(&value));
    ASSERT_TRUE(value != 0u);
    ASSERT_EQ(time_microseconds() != 0u, true);
    ASSERT_FALSE(time_microseconds_checked(NULL));
    value = 77u;
    time_set_failure_for_test(true);
    ASSERT_FALSE(time_microseconds_checked(&value));
    ASSERT_EQ(value, 77u);
    time_set_failure_for_test(false);
    time_set_overflow_for_test(true);
    ASSERT_FALSE(time_microseconds_checked(&value));
    ASSERT_EQ(value, 77u);
    time_set_overflow_for_test(false);
    ASSERT_TRUE(time_microseconds_checked(&value));
}

TEST(client_validates_config_and_socket_never_resolves_hostnames)
{
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectorySocket *socket;
    memset(&config, 0, sizeof(config));
    ASSERT_TRUE(break_identity_directory_client_create(NULL) == NULL);
    ASSERT_TRUE(break_identity_directory_client_create(&config) == NULL);
    config.address = "127.0.0.1";
    config.port = 9u;
    config.ca_file = DIRECTORY_TEST_CERTS "/ca.pem";
    config.cert_file = DIRECTORY_TEST_CERTS "/client.pem";
    ASSERT_TRUE(break_identity_directory_client_create(&config) == NULL);
    config.key_file = DIRECTORY_TEST_CERTS "/wrong-client.key";
    ASSERT_TRUE(break_identity_directory_client_create(&config) == NULL);
    socket = break_identity_directory_socket_create();
    ASSERT_NOT_NULL(socket);
    ASSERT_EQ(break_identity_directory_socket_connect(socket, "localhost", 9u),
              BREAK_IDENTITY_DIRECTORY_SOCKET_CONNECT_ERROR);
    break_identity_directory_socket_close(socket);
}

/* A directory that is down must not make bootstrap spin: a refused connect
 * returns at once, so the retry has to be paced or the whole 5 s budget is
 * burned on the CPU. Uses the real clock, because a fake clock paces the
 * loop by itself and would hide an unpaced retry. */
TEST(client_bootstrap_against_a_closed_port_paces_its_retries)
{
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    BreakIdentityDirectoryClientStats stats;
    char ca[512];
    char cert[512];
    char key[512];
    directory_path(ca, sizeof(ca), "ca.pem");
    directory_path(cert, sizeof(cert), "client.pem");
    directory_path(key, sizeof(key), "client.key");
    memset(&config, 0, sizeof(config));
    config.address = "127.0.0.1";
    config.port = 9u; /* discard, closed on the loopback */
    config.ca_file = ca;
    config.cert_file = cert;
    config.key_file = key;
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED);
    stats = break_identity_directory_client_stats(client);
    /* 5 s of real time paced at 20 ms per retry allows a few hundred
     * attempts; an unpaced loop reaches tens of thousands. */
    ASSERT_TRUE(stats.connections >= 1u);
    ASSERT_TRUE(stats.connections <= 1000u);
    break_identity_directory_client_destroy(client);
}

TEST(client_real_mtls_ip_bootstrap_resolve_snapshot_and_tls_floor)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x0102030405060708)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    BreakIdentityDirectoryClientEvent event;
    BreakIdentityDirectorySnapshotRequest request;
    u64 correlation = 0u;
    directory_fixture_init(&fixture, "client_ip_roundtrip");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    ASSERT_EQ(snapshot.revision, 0u);
    ASSERT_EQ(snapshot.count, 0u);
    ASSERT_TRUE(break_identity_directory_client_tls_version_for_test(client) >= TLS1_2_VERSION);
    ASSERT_TRUE(drain_events(client) >= 1u);
    clock.advance_ms = 0u;
    random.zero_count = 1u;
    random.value = UINT64_C(0xf1e2d3c4b5a69788);
    ASSERT_TRUE(break_identity_directory_client_send_resolve(
        client, (const u8 *)"device0a", 3u, &correlation));
    ASSERT_EQ(correlation, random.value);
    ASSERT_TRUE(random.calls >= 2u);
    ASSERT_TRUE(wait_for_event(client, &fixture, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_RESOLVE,
                               &event));
    ASSERT_EQ(event.correlation, correlation);
    ASSERT_EQ(event.result, BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    ASSERT_EQ(event.value.resolve.status, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(event.value.resolve.preferred_slot, 3u);
    ASSERT_EQ(directory_revision(&fixture), 1u);
    random.value = UINT64_C(0x88796a5b4c3d2e1f);
    memset(&request, 0, sizeof(request));
    request.epoch = snapshot.epoch;
    request.known_revision = snapshot.revision;
    request.known_hash = snapshot.hash;
    ASSERT_TRUE(break_identity_directory_client_send_snapshot(client, &request, &correlation));
    ASSERT_TRUE(wait_for_event(client, &fixture, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_SNAPSHOT,
                               &event));
    ASSERT_TRUE(event.value.snapshot.status == BREAK_IDENTITY_DIRECTORY_RETRY_LATER ||
                event.value.snapshot.status == BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(directory_revision(&fixture), 1u);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_real_mtls_explicit_localhost_verification)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    directory_fixture_init(&fixture, "client_dns_localhost");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, NULL);
    config.server_name = "localhost";
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    ASSERT_TRUE(break_identity_directory_client_tls_version_for_test(client) >= TLS1_2_VERSION);
    break_identity_directory_client_destroy(client);
    ASSERT_EQ(directory_revision(&fixture), 0u);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

static void assert_bootstrap_rejected_without_write(const char *name, int rejection)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x1234)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    directory_fixture_init(&fixture, name);
    if (rejection == 2) {
        fixture.config.tls_cert = fixture.no_ip_cert;
        fixture.config.tls_key = fixture.no_ip_key;
    }
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, &random);
    if (rejection == 0) {
        config.ca_file = fixture.wrong_ca;
    } else if (rejection == 1) {
        config.server_name = "wrong.localhost";
    } else if (rejection == 3) {
        config.cert_file = NULL;
        config.key_file = NULL;
    } else if (rejection == 4) {
        config.cert_file = fixture.wrong_client_cert;
        config.key_file = fixture.wrong_client_key;
    }
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED);
    ASSERT_EQ(directory_revision(&fixture), 0u);
    ASSERT_EQ(core_app_identity_directory_server_stats(fixture.server).resolve_ok, 0u);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_rejects_wrong_ca_dns_missing_ip_san_and_certless_without_writes)
{
    assert_bootstrap_rejected_without_write("client_wrong_ca", 0);
    assert_bootstrap_rejected_without_write("client_wrong_dns", 1);
    assert_bootstrap_rejected_without_write("client_missing_ip_san", 2);
    assert_bootstrap_rejected_without_write("client_certless", 3);
}

TEST(client_rejects_wrong_client_certificate_without_writes)
{
    assert_bootstrap_rejected_without_write("client_wrong_client_certificate", 4);
}

TEST(client_initial_full_can_complete_after_runtime_deadline)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x2250)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    directory_fixture_init(&fixture, "client_initial_full_delayed_2500");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 25u;
    clock.stall_after_snapshot = true;
    clock.stall_release_ms = 2500u;
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    ASSERT_TRUE(clock.now_ms >= 2001u && clock.now_ms < 5000u);
    ASSERT_EQ(snapshot.revision, 0u);
    ASSERT_EQ(snapshot.count, 0u);
    ASSERT_EQ(break_identity_directory_client_stats(client).connections, 1u);
    ASSERT_EQ(break_identity_directory_client_stats(client).timeouts, 0u);
    ASSERT_EQ(core_app_identity_directory_server_stats(fixture.server).snapshots, 1u);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_initial_full_timeout_is_bounded_and_never_succeeds)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x2345)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    BreakIdentityDirectorySnapshot before;
    directory_fixture_init(&fixture, "client_initial_full_timeout");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 25u;
    clock.stall_after_snapshot = true;
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    memset(&snapshot, 0xa5, sizeof(snapshot));
    before = snapshot;
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT);
    ASSERT_TRUE(memcmp(&snapshot, &before, sizeof(snapshot)) == 0);
    ASSERT_TRUE(break_identity_directory_client_stats(client).timeouts != 0u);
    ASSERT_EQ(break_identity_directory_client_stats(client).connections, 1u);
    ASSERT_EQ(clock.last_ms, 5000u);
    ASSERT_EQ(directory_revision(&fixture), 0u);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_runtime_connect_timeout_and_tcp_destroy)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x3456)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectoryClientEvent event;
    directory_fixture_init(&fixture, "client_connect_timeout");
    config = client_config(&fixture, &clock, &random);
    config.port = 9u;
    break_identity_directory_socket_hold_connect_for_test(true);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_step(client), BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    ASSERT_EQ(break_identity_directory_client_stage_for_test(client),
              BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_TCP);
    clock.now_ms += 2001u;
    ASSERT_EQ(break_identity_directory_client_step(client),
              BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT);
    ASSERT_EQ(break_identity_directory_client_stats(client).timeouts, 1u);
    ASSERT_TRUE(break_identity_directory_client_poll_event(client, &event));
    ASSERT_EQ(event.type, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_FAULT);
    ASSERT_EQ(event.result, BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT);
    ASSERT_TRUE(break_identity_directory_client_poll_event(client, &event));
    ASSERT_EQ(event.type, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_DISCONNECTED);
    break_identity_directory_client_destroy(client);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_step(client), BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    ASSERT_EQ(break_identity_directory_client_stage_for_test(client),
              BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_TCP);
    break_identity_directory_client_destroy(client);
    break_identity_directory_socket_hold_connect_for_test(false);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_runtime_request_timeout_and_clock_failure)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x4567)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    BreakIdentityDirectorySnapshot before;
    u64 correlation = 0u;
    directory_fixture_init(&fixture, "client_request_timeout");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    (void)drain_events(client);
    clock.advance_ms = 0u;
    random.value = UINT64_C(0x76543210);
    ASSERT_TRUE(break_identity_directory_client_send_resolve(
        client, (const u8 *)"device0a", 4u, &correlation));
    clock.now_ms += 2001u;
    ASSERT_EQ(break_identity_directory_client_step(client),
              BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT);
    ASSERT_EQ(directory_revision(&fixture), 0u);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));

    directory_fixture_init(&fixture, "client_clock_failure");
    memset(&clock, 0, sizeof(clock));
    clock.fail = true;
    config = client_config(&fixture, &clock, &random);
    config.port = 9u;
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_step(client),
              BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED);
    memset(&snapshot, 0xa5, sizeof(snapshot));
    before = snapshot;
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED);
    ASSERT_TRUE(memcmp(&snapshot, &before, sizeof(snapshot)) == 0);
    ASSERT_TRUE(break_identity_directory_client_stats(client).clock_failures >= 2u);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_ssl_write_want_read_and_write_reuse_exact_buffer)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x5678)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    const int wants[] = {SSL_ERROR_WANT_WRITE, SSL_ERROR_WANT_READ};
    usize count;
    directory_fixture_init(&fixture, "client_write_want");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    break_identity_directory_client_inject_write_want_for_test(client, wants, 2u);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    count = break_identity_directory_client_write_count_for_test(client);
    ASSERT_TRUE(count >= 3u);
    for (usize i = 1u; i < count; ++i) {
        ASSERT_TRUE(break_identity_directory_client_write_buffer_for_test(client, i) ==
                    break_identity_directory_client_write_buffer_for_test(client, 0u));
        ASSERT_EQ(break_identity_directory_client_write_size_for_test(client, i),
                  break_identity_directory_client_write_size_for_test(client, 0u));
        ASSERT_TRUE(memcmp(break_identity_directory_client_write_data_for_test(client, i),
                           break_identity_directory_client_write_data_for_test(client, 0u),
                           break_identity_directory_client_write_size_for_test(client, 0u)) == 0);
    }
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

/* SSL_get_error consults the thread error queue, so a failure another
 * OpenSSL user on this thread left behind must not be reported as a TLS
 * fault on a healthy, idle connection. */
TEST(client_ignores_a_foreign_openssl_error_queue_entry)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x7311)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    BreakIdentityDirectoryClientStats before;
    BreakIdentityDirectoryClientStats after;
    directory_fixture_init(&fixture, "client_foreign_error_queue");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    ASSERT_EQ(break_identity_directory_client_stage_for_test(client),
              BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_READY);
    (void)drain_events(client);
    before = break_identity_directory_client_stats(client);
    /* what a failed handshake on another connection leaves behind */
    ERR_put_error(ERR_LIB_SSL, 0, 1, "foreign", 1);
    ASSERT_EQ(break_identity_directory_client_step(client),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    after = break_identity_directory_client_stats(client);
    ASSERT_EQ(after.tls_failures, before.tls_failures);
    ASSERT_EQ(after.reconnects, before.reconnects);
    ASSERT_EQ(break_identity_directory_client_stage_for_test(client),
              BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_READY);
    ERR_clear_error();
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_tls_record_read_failure_is_tls_fault)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x6123)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    BreakIdentityDirectoryClientEvent event;
    BreakIdentityDirectoryClientStats before;
    BreakIdentityDirectoryClientStats after;
    u64 generation;
    directory_fixture_init(&fixture, "client_tls_record_read_failure");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    ASSERT_EQ(break_identity_directory_client_stage_for_test(client),
              BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_READY);
    (void)drain_events(client);
    before = break_identity_directory_client_stats(client);
    generation = break_identity_directory_client_generation_for_test(client);
    clock.advance_ms = 0u;
    break_identity_directory_client_inject_read_error_for_test(client, SSL_ERROR_SSL);
    ASSERT_EQ(break_identity_directory_client_step(client),
              BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED);
    after = break_identity_directory_client_stats(client);
    ASSERT_EQ(after.tls_failures, before.tls_failures + 1u);
    ASSERT_EQ(after.connections, before.connections);
    ASSERT_EQ(after.reconnects, before.reconnects);
    ASSERT_EQ(after.timeouts, before.timeouts);
    ASSERT_EQ(after.protocol_failures, before.protocol_failures);
    ASSERT_EQ(after.clock_failures, before.clock_failures);
    ASSERT_TRUE(break_identity_directory_client_poll_event(client, &event));
    ASSERT_EQ(event.type, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_FAULT);
    ASSERT_EQ(event.result, BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED);
    ASSERT_EQ(event.generation, generation);
    ASSERT_TRUE(break_identity_directory_client_poll_event(client, &event));
    ASSERT_EQ(event.type, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_DISCONNECTED);
    ASSERT_EQ(event.generation, generation);
    ASSERT_FALSE(break_identity_directory_client_poll_event(client, &event));
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_checks_verify_result_after_otherwise_successful_handshake)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x6789)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    directory_fixture_init(&fixture, "client_verify_result");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    break_identity_directory_client_override_verify_result_for_test(
        client, X509_V_ERR_HOSTNAME_MISMATCH);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED);
    ASSERT_EQ(directory_revision(&fixture), 0u);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_reconnects_with_new_generation_and_drops_stale_events)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x789a)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectoryClientEvent event;
    BreakIdentityDirectorySnapshot snapshot;
    u64 correlation = 0u;
    u64 first_generation;
    u64 generation_dropped;
    u8 encoded[128];
    usize encoded_size = 0u;
    directory_fixture_init(&fixture, "client_reconnect");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    first_generation = break_identity_directory_client_generation_for_test(client);
    (void)drain_events(client);
    clock.advance_ms = 0u;
    random.value = UINT64_C(0xa987);
    ASSERT_TRUE(break_identity_directory_client_send_resolve(
        client, (const u8 *)"device0a", 2u, &correlation));
    ASSERT_TRUE(encode_resolve_envelope(correlation + 1u, encoded, sizeof(encoded), &encoded_size));
    ASSERT_TRUE(break_identity_directory_client_process_envelope_for_test(
        client, first_generation, encoded, encoded_size));
    ASSERT_EQ(break_identity_directory_client_stats(client).stale_dropped, 1u);
    ASSERT_FALSE(break_identity_directory_client_poll_event(client, &event));
    ASSERT_TRUE(directory_fixture_restart(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    ASSERT_TRUE(wait_for_event(client, &fixture, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_READY,
                               &event));
    ASSERT_TRUE(event.generation > first_generation);
    ASSERT_TRUE(break_identity_directory_client_stats(client).reconnects >= 1u);
    generation_dropped = break_identity_directory_client_stats(client).generation_dropped;
    memset(&event, 0, sizeof(event));
    event.type = BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_RESOLVE;
    event.generation = first_generation;
    event.correlation = correlation;
    ASSERT_TRUE(break_identity_directory_client_queue_event_for_test(client, &event));
    ASSERT_FALSE(break_identity_directory_client_poll_event(client, &event));
    ASSERT_EQ(break_identity_directory_client_stats(client).generation_dropped,
              generation_dropped + 1u);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_four_event_queue_overflows_to_fault_and_disconnect)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x89ab)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectoryClientEvent event;
    BreakIdentityDirectorySnapshot snapshot;
    u64 generation;
    directory_fixture_init(&fixture, "client_event_overflow");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    (void)drain_events(client);
    generation = break_identity_directory_client_generation_for_test(client);
    memset(&event, 0, sizeof(event));
    event.type = BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_READY;
    event.generation = generation;
    for (u32 i = 0u; i < 4u; ++i) {
        ASSERT_TRUE(break_identity_directory_client_queue_event_for_test(client, &event));
    }
    ASSERT_FALSE(break_identity_directory_client_queue_event_for_test(client, &event));
    ASSERT_EQ(break_identity_directory_client_stats(client).overloads, 1u);
    ASSERT_TRUE(break_identity_directory_client_poll_event(client, &event));
    ASSERT_EQ(event.type, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_FAULT);
    ASSERT_EQ(event.result, BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD);
    ASSERT_TRUE(break_identity_directory_client_poll_event(client, &event));
    ASSERT_EQ(event.type, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_DISCONNECTED);
    ASSERT_FALSE(break_identity_directory_client_poll_event(client, &event));
    ASSERT_EQ(break_identity_directory_client_stage_for_test(client),
              BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_DISCONNECTED);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_destroy_during_tls_handshake)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x9abc)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    bool reached_tls = false;
    directory_fixture_init(&fixture, "client_tls_destroy");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    for (u32 i = 0u; i < 1000u && !reached_tls; ++i) {
        ASSERT_EQ(break_identity_directory_client_step(client),
                  BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
        reached_tls = break_identity_directory_client_stage_for_test(client) ==
                      BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_TLS;
        if (!reached_tls) directory_sleep_ms(1u);
    }
    ASSERT_TRUE(reached_tls);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

static bool send_resolve_and_wait(BreakIdentityDirectoryClient *client,
                                  DirectoryFixture *fixture, const u8 key_id[8],
                                  u32 candidate_slot, u64 expected_correlation)
{
    BreakIdentityDirectoryClientEvent event;
    u64 correlation = 0u;
    return break_identity_directory_client_send_resolve(
               client, key_id, candidate_slot, &correlation) &&
           correlation == expected_correlation &&
           wait_for_event(client, fixture, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_RESOLVE,
                          &event) &&
           event.correlation == expected_correlation &&
           event.result == BREAK_IDENTITY_DIRECTORY_CLIENT_OK &&
           event.value.resolve.status == BREAK_IDENTITY_DIRECTORY_OK;
}

TEST(client_correlation_rejects_immediate_duplicate_on_one_generation)
{
    static const u64 sequence[] = {UINT64_C(0x1111), UINT64_C(0x1111)};
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {0};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    u64 generation;
    u64 attempted = 1u;
    directory_fixture_init(&fixture, "client_correlation_immediate_duplicate");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    random.value = UINT64_C(0x1000);
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    (void)drain_events(client);
    clock.advance_ms = 0u;
    random.value = UINT64_C(0x1111);
    random.sequence = sequence;
    random.sequence_size = 2u;
    generation = break_identity_directory_client_generation_for_test(client);
    ASSERT_TRUE(send_resolve_and_wait(client, &fixture, (const u8 *)"device0a", 1u,
                                      UINT64_C(0x1111)));
    ASSERT_FALSE(break_identity_directory_client_send_resolve(
        client, (const u8 *)"device0b", 2u, &attempted));
    ASSERT_EQ(attempted, 0u);
    ASSERT_EQ(break_identity_directory_client_generation_for_test(client), generation);
    ASSERT_EQ(directory_revision(&fixture), 1u);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_correlation_rejects_nonadjacent_reuse_on_one_generation)
{
    static const u64 sequence[] = {
        UINT64_C(0x2111), UINT64_C(0x2222), UINT64_C(0x2111)
    };
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {0};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    u64 generation;
    u64 attempted = 1u;
    directory_fixture_init(&fixture, "client_correlation_nonadjacent_reuse");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    random.value = UINT64_C(0x2000);
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    (void)drain_events(client);
    clock.advance_ms = 0u;
    random.value = UINT64_C(0x2111);
    random.sequence = sequence;
    random.sequence_size = 3u;
    generation = break_identity_directory_client_generation_for_test(client);
    ASSERT_TRUE(send_resolve_and_wait(client, &fixture, (const u8 *)"device0a", 1u,
                                      UINT64_C(0x2111)));
    ASSERT_TRUE(send_resolve_and_wait(client, &fixture, (const u8 *)"device0b", 2u,
                                      UINT64_C(0x2222)));
    ASSERT_FALSE(break_identity_directory_client_send_resolve(
        client, (const u8 *)"device0c", 3u, &attempted));
    ASSERT_EQ(attempted, 0u);
    ASSERT_EQ(break_identity_directory_client_generation_for_test(client), generation);
    ASSERT_EQ(directory_revision(&fixture), 2u);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_correlation_exhaustion_faults_and_reconnects_with_fresh_scope)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    TestRandom random = {.value = UINT64_C(0x3000)};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    BreakIdentityDirectoryClientEvent event;
    u64 generation;
    u64 attempted = 1u;
    directory_fixture_init(&fixture, "client_correlation_exhaustion");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, &random);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    (void)drain_events(client);
    generation = break_identity_directory_client_generation_for_test(client);
    break_identity_directory_client_exhaust_correlations_for_test(client);
    ASSERT_FALSE(break_identity_directory_client_send_resolve(
        client, (const u8 *)"device0a", 1u, &attempted));
    ASSERT_EQ(attempted, 0u);
    ASSERT_EQ(break_identity_directory_client_stats(client).overloads, 1u);
    ASSERT_TRUE(break_identity_directory_client_poll_event(client, &event));
    ASSERT_EQ(event.type, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_FAULT);
    ASSERT_EQ(event.result, BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD);
    ASSERT_TRUE(break_identity_directory_client_poll_event(client, &event));
    ASSERT_EQ(event.type, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_DISCONNECTED);
    ASSERT_TRUE(wait_for_event(client, &fixture, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_READY,
                               &event));
    ASSERT_TRUE(event.generation > generation);
    random.value = UINT64_C(0x3000);
    clock.advance_ms = 0u;
    ASSERT_TRUE(send_resolve_and_wait(client, &fixture, (const u8 *)"device0a", 1u,
                                      UINT64_C(0x3000)));
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST(client_default_csprng_correlation_is_nonzero)
{
    DirectoryFixture fixture;
    TestClock clock = {0};
    BreakIdentityDirectoryClientConfig config;
    BreakIdentityDirectoryClient *client;
    BreakIdentityDirectorySnapshot snapshot;
    BreakIdentityDirectoryClientEvent event;
    u64 correlation = 0u;
    directory_fixture_init(&fixture, "client_default_random");
    ASSERT_TRUE(directory_fixture_start(&fixture));
    clock.server = fixture.server;
    clock.advance_ms = 1u;
    config = client_config(&fixture, &clock, NULL);
    client = break_identity_directory_client_create(&config);
    ASSERT_NOT_NULL(client);
    ASSERT_EQ(break_identity_directory_client_bootstrap(client, &snapshot),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    (void)drain_events(client);
    clock.advance_ms = 0u;
    ASSERT_TRUE(break_identity_directory_client_send_resolve(
        client, (const u8 *)"device0b", 5u, &correlation));
    ASSERT_TRUE(correlation != 0u);
    ASSERT_TRUE(wait_for_event(client, &fixture, BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_RESOLVE,
                               &event));
    ASSERT_EQ(event.correlation, correlation);
    break_identity_directory_client_destroy(client);
    ASSERT_TRUE(directory_fixture_destroy(&fixture));
}

TEST_MAIN_BEGIN()
    RUN_TEST(checked_clock_reports_failures_and_overflow_without_touching_output);
    RUN_TEST(client_validates_config_and_socket_never_resolves_hostnames);
    RUN_TEST(client_bootstrap_against_a_closed_port_paces_its_retries);
    RUN_TEST(client_real_mtls_ip_bootstrap_resolve_snapshot_and_tls_floor);
    RUN_TEST(client_real_mtls_explicit_localhost_verification);
    RUN_TEST(client_rejects_wrong_ca_dns_missing_ip_san_and_certless_without_writes);
    RUN_TEST(client_rejects_wrong_client_certificate_without_writes);
    RUN_TEST(client_initial_full_can_complete_after_runtime_deadline);
    RUN_TEST(client_initial_full_timeout_is_bounded_and_never_succeeds);
    RUN_TEST(client_runtime_connect_timeout_and_tcp_destroy);
    RUN_TEST(client_runtime_request_timeout_and_clock_failure);
    RUN_TEST(client_ssl_write_want_read_and_write_reuse_exact_buffer);
    RUN_TEST(client_ignores_a_foreign_openssl_error_queue_entry);
    RUN_TEST(client_tls_record_read_failure_is_tls_fault);
    RUN_TEST(client_checks_verify_result_after_otherwise_successful_handshake);
    RUN_TEST(client_reconnects_with_new_generation_and_drops_stale_events);
    RUN_TEST(client_four_event_queue_overflows_to_fault_and_disconnect);
    RUN_TEST(client_destroy_during_tls_handshake);
    RUN_TEST(client_correlation_rejects_immediate_duplicate_on_one_generation);
    RUN_TEST(client_correlation_rejects_nonadjacent_reuse_on_one_generation);
    RUN_TEST(client_correlation_exhaustion_faults_and_reconnects_with_fresh_scope);
    RUN_TEST(client_default_csprng_correlation_is_nonzero);
TEST_MAIN_END()
