#if !defined(__APPLE__) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include "test_framework.h"

#include "../apps/core_app/core_app_identity_directory_server.h"
#include "../apps/core_app/core_app_identity_remote.h"

#include <network/break_net_envelope.h>
#include <openssl/ssl.h>

#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define REMOTE_TEST_CERTS CORE_APP_IDENTITY_DIRECTORY_TEST_CERT_DIR
#define REMOTE_TEST_ITERATIONS 10000u

typedef struct RemoteFixture {
    char storage[256];
    char lock_path[288];
    char port_file[288];
    char server_cert[256];
    char server_key[256];
    char client_cert[256];
    char client_key[256];
    char ca[256];
    CoreAppIdentityDirectoryServerConfig server_config;
    CoreAppIdentityDirectoryServer *server;
    bool step_server;
    u64 now_ms;
    u64 advance_ms;
    u64 next_random;
    CoreAppIdentityRemote *remote;
} RemoteFixture;

static void remote_sleep_ms(u32 milliseconds)
{
    struct timespec delay;
    delay.tv_sec = (time_t)(milliseconds / 1000u);
    delay.tv_nsec = (long)(milliseconds % 1000u) * 1000000L;
    while (nanosleep(&delay, &delay) != 0 && errno == EINTR) {
    }
}

static void remote_path(char *out, usize capacity, const char *name)
{
    int written = snprintf(out, capacity, "%s/%s", REMOTE_TEST_CERTS, name);
    if (written <= 0 || (usize)written >= capacity) abort();
}

static int remote_read_port(const char *path)
{
    FILE *file = fopen(path, "rb");
    unsigned port = 0u;
    int result;
    if (file == NULL) return -1;
    result = fscanf(file, "%u", &port);
    (void)fclose(file);
    return result == 1 && port <= 65535u ? (int)port : -1;
}

static bool remote_clock_ms(void *user, u64 *out_ms)
{
    RemoteFixture *fixture = (RemoteFixture *)user;
    if (fixture->step_server && fixture->server != NULL &&
        !core_app_identity_directory_server_step(fixture->server, 0)) {
        return false;
    }
    *out_ms = fixture->now_ms;
    fixture->now_ms += fixture->advance_ms;
    return true;
}

static bool remote_random(void *user, u8 *out, usize size)
{
    RemoteFixture *fixture = (RemoteFixture *)user;
    u64 value;
    if (size != 8u) return false;
    value = fixture->next_random++;
    for (u32 i = 0u; i < 8u; ++i) out[i] = (u8)(value >> (8u * i));
    return true;
}

static bool remote_fixture_start_server(RemoteFixture *fixture)
{
    fixture->server = core_app_identity_directory_server_create(&fixture->server_config);
    return fixture->server != NULL && core_app_identity_directory_server_start(fixture->server);
}

static void remote_fixture_init(RemoteFixture *fixture, const char *name)
{
    char base[192];
    BreakIdentityDirectoryClientConfig config;
    memset(fixture, 0, sizeof(*fixture));
    (void)test_tmp(base, sizeof(base), name);
    if (snprintf(fixture->storage, sizeof(fixture->storage), "%s.directory", base) <= 0 ||
        snprintf(fixture->lock_path, sizeof(fixture->lock_path), "%s.lock", fixture->storage) <= 0 ||
        snprintf(fixture->port_file, sizeof(fixture->port_file), "%s.port", base) <= 0) {
        abort();
    }
    remote_path(fixture->server_cert, sizeof(fixture->server_cert), "server.pem");
    remote_path(fixture->server_key, sizeof(fixture->server_key), "server.key");
    remote_path(fixture->client_cert, sizeof(fixture->client_cert), "client.pem");
    remote_path(fixture->client_key, sizeof(fixture->client_key), "client.key");
    remote_path(fixture->ca, sizeof(fixture->ca), "ca.pem");
    (void)remove(fixture->storage);
    (void)remove(fixture->lock_path);
    (void)remove(fixture->port_file);
    fixture->server_config.bind = "127.0.0.1:0";
    fixture->server_config.tls_cert = fixture->server_cert;
    fixture->server_config.tls_key = fixture->server_key;
    fixture->server_config.tls_client_ca = fixture->ca;
    fixture->server_config.storage = fixture->storage;
    fixture->server_config.port_file = fixture->port_file;
    fixture->server_config.initialize = true;
    fixture->step_server = true;
    fixture->next_random = UINT64_C(0x1000);
    ASSERT_TRUE(remote_fixture_start_server(fixture));
    memset(&config, 0, sizeof(config));
    config.address = "127.0.0.1";
    config.port = (u16)remote_read_port(fixture->port_file);
    config.ca_file = fixture->ca;
    config.cert_file = fixture->client_cert;
    config.key_file = fixture->client_key;
    config.clock_ms = remote_clock_ms;
    config.clock_user = fixture;
    config.random = remote_random;
    config.random_user = fixture;
    fixture->advance_ms = 1u;
    fixture->remote = core_app_identity_remote_create(&config);
    ASSERT_NOT_NULL(fixture->remote);
    ASSERT_EQ(core_app_identity_remote_bootstrap(fixture->remote),
              BREAK_IDENTITY_DIRECTORY_CLIENT_OK);
    fixture->advance_ms = 0u;
}

static bool remote_fixture_restart_server(RemoteFixture *fixture)
{
    char bind[64];
    int port = remote_read_port(fixture->port_file);
    if (port <= 0 || fixture->server == NULL) return false;
    if (snprintf(bind, sizeof(bind), "127.0.0.1:%d", port) <= 0) return false;
    core_app_identity_directory_server_request_stop(fixture->server);
    if (!core_app_identity_directory_server_destroy(fixture->server)) return false;
    fixture->server = NULL;
    fixture->server_config.bind = bind;
    fixture->server_config.initialize = false;
    return remote_fixture_start_server(fixture);
}

static bool remote_fixture_destroy(RemoteFixture *fixture)
{
    bool ok = true;
    core_app_identity_remote_destroy(fixture->remote);
    fixture->remote = NULL;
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

static void remote_detach_server(RemoteFixture *fixture)
{
    fixture->step_server = false;
    fixture->advance_ms = 0u;
    fixture->now_ms += 10000u;
}

static CoreAppIdentityRemoteTestView remote_view(CoreAppIdentityRemote *remote)
{
    CoreAppIdentityRemoteTestView view;
    core_app_identity_remote_view_for_test(remote, &view);
    return view;
}

static const CoreAppIdentityRemoteTestOperation *remote_find_operation(
    const CoreAppIdentityRemoteTestView *view, const u8 key_id[8])
{
    for (u32 i = 0u; i < 8u; ++i) {
        if (view->operations[i].used && memcmp(view->operations[i].key_id, key_id, 8u) == 0) {
            return &view->operations[i];
        }
    }
    return NULL;
}

static bool remote_watch_exists(const CoreAppIdentityRemoteTestView *view,
                                const u8 key_id[8], u64 session_id)
{
    for (u32 i = 0u; i < 8u; ++i) {
        if (view->watches[i].used && view->watches[i].session_id == session_id &&
            memcmp(view->watches[i].key_id, key_id, 8u) == 0) {
            return true;
        }
    }
    return false;
}

static bool remote_encode_envelope(u16 message_id, u64 correlation,
                                   const void *payload, usize payload_size,
                                   u8 *out, usize capacity, usize *out_size)
{
    BreakNetMessageRegistry registry;
    BreakNetEnvelope envelope;
    break_identity_directory_message_registry(&registry);
    memset(&envelope, 0, sizeof(envelope));
    envelope.protocol_version = BREAK_NET_PROTOCOL_VERSION;
    envelope.message_id = message_id;
    static u32 next_sequence = 500u;
    envelope.sequence = next_sequence++;
    envelope.correlation_id = correlation;
    envelope.payload = payload;
    envelope.payload_size = payload_size;
    return break_net_envelope_encode_with_registry(
               &registry, &envelope, out, capacity, out_size) == BREAK_NET_ENVELOPE_OK;
}

static bool remote_inject_resolve(RemoteFixture *fixture, u64 generation, u64 correlation,
                                  const BreakIdentityDirectoryResolveResult *result)
{
    u8 payload[BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE];
    u8 encoded[128];
    usize encoded_size = 0u;
    return break_identity_directory_encode_resolve_result(result, payload, sizeof(payload)) &&
           remote_encode_envelope(BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT,
                                  correlation, payload, sizeof(payload), encoded, sizeof(encoded),
                                  &encoded_size) &&
           break_identity_directory_client_process_envelope_for_test(
               core_app_identity_remote_client_for_test(fixture->remote), generation,
               encoded, encoded_size);
}

static bool remote_inject_snapshot(RemoteFixture *fixture, u64 generation, u64 correlation,
                                   BreakIdentityDirectoryStatus status,
                                   const BreakIdentityDirectorySnapshot *snapshot)
{
    BreakIdentityDirectorySnapshotResult result;
    u8 payload[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE];
    usize payload_size = 0u;
    u8 encoded[BREAK_NET_ENVELOPE_MAX_SIZE];
    usize encoded_size = 0u;
    memset(&result, 0, sizeof(result));
    result.status = status;
    result.snapshot = *snapshot;
    return break_identity_directory_encode_snapshot_result(
               &result, payload, sizeof(payload), &payload_size) &&
           remote_encode_envelope(BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT_RESULT,
                                  correlation, payload, payload_size, encoded, sizeof(encoded),
                                  &encoded_size) &&
           break_identity_directory_client_process_envelope_for_test(
               core_app_identity_remote_client_for_test(fixture->remote), generation,
               encoded, encoded_size);
}

static BreakIdentityDirectoryResolveResult remote_resolve_result(
    const RemoteFixture *fixture, const u8 key_id[8], u32 preferred_slot, u64 revision,
    BreakIdentityDirectoryStatus status)
{
    BreakIdentityDirectoryResolveResult result;
    const BreakIdentityDirectoryCache *cache =
        core_app_identity_remote_cache_for_test(fixture->remote);
    memset(&result, 0, sizeof(result));
    result.status = status;
    result.preferred_slot = preferred_slot;
    result.revision = revision;
    memcpy(result.key_id, key_id, 8u);
    result.epoch = cache->base.epoch;
    return result;
}

static void remote_make_key(u8 key_id[8], u32 index)
{
    memcpy(key_id, "device0a", 8u);
    key_id[4] ^= (u8)(index >> 24u);
    key_id[5] ^= (u8)(index >> 16u);
    key_id[6] ^= (u8)(index >> 8u);
    key_id[7] = (u8)index;
}

static BreakIdentityDirectorySnapshot remote_full_from_cache(
    const BreakIdentityDirectoryCache *cache)
{
    BreakIdentityDirectorySnapshot full = cache->base;
    if (break_identity_directory_compute_hash(
            &full.epoch, full.revision, full.records, full.count, &full.hash) == false) {
        abort();
    }
    return full;
}

static bool remote_drive_real_resolve(RemoteFixture *fixture, const u8 key_id[8],
                                      u32 candidate, u64 session, u32 *out_preferred)
{
    fixture->advance_ms = 1u;
    for (u32 i = 0u; i < REMOTE_TEST_ITERATIONS; ++i) {
        CoreAppIdentityRemoteResolution resolution = core_app_identity_remote_resolve(
            fixture->remote, key_id, candidate, session, out_preferred);
        if (resolution == CORE_APP_IDENTITY_REMOTE_OK) {
            fixture->advance_ms = 0u;
            return true;
        }
        if (resolution != CORE_APP_IDENTITY_REMOTE_PENDING) return false;
        core_app_identity_remote_step(fixture->remote);
        remote_sleep_ms(1u);
    }
    return false;
}

TEST(remote_real_mtls_bootstrap_unchanged_resolve_and_cache_hit)
{
    RemoteFixture fixture;
    CoreAppIdentityRemoteStats stats;
    u32 preferred = 99u;
    remote_fixture_init(&fixture, "remote_real_integration");
    for (u32 i = 0u; i < 120u && core_app_identity_remote_stats(fixture.remote).unchanged == 0u;
         ++i) {
        core_app_identity_remote_step(fixture.remote);
        remote_sleep_ms(1u);
    }
    stats = core_app_identity_remote_stats(fixture.remote);
    ASSERT_EQ(stats.snapshots, 1u);
    ASSERT_EQ(stats.unchanged, 1u);
    ASSERT_TRUE(remote_drive_real_resolve(&fixture, (const u8 *)"device0a", 3u, 11u,
                                          &preferred));
    ASSERT_EQ(preferred, 3u);
    ASSERT_TRUE(core_app_identity_remote_lookup(
        fixture.remote, (const u8 *)"device0a", &preferred));
    ASSERT_EQ(preferred, 3u);
    ASSERT_EQ(core_app_identity_directory_server_stats(fixture.server).resolve_ok, 1u);
    preferred = 99u;
    ASSERT_EQ(core_app_identity_remote_resolve(
                  fixture.remote, (const u8 *)"device0a", 7u, 22u, &preferred),
              CORE_APP_IDENTITY_REMOTE_OK);
    ASSERT_EQ(preferred, 3u);
    ASSERT_EQ(core_app_identity_directory_server_stats(fixture.server).resolve_ok, 1u);
    ASSERT_TRUE(core_app_identity_remote_stats(fixture.remote).resolve_ok >= 1u);
    core_app_identity_remote_destroy(fixture.remote);
    fixture.remote = NULL;
    ASSERT_TRUE(remote_fixture_destroy(&fixture));
}

TEST(remote_watch_bounds_coalesce_by_key_and_keep_first_candidate)
{
    RemoteFixture fixture;
    CoreAppIdentityRemoteTestView view;
    const u8 *first = (const u8 *)"device0a";
    u8 key[8];
    remote_fixture_init(&fixture, "remote_watch_bounds");
    remote_detach_server(&fixture);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, first, 2u, 11u, NULL),
              CORE_APP_IDENTITY_REMOTE_PENDING);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, first, 6u, 22u, NULL),
              CORE_APP_IDENTITY_REMOTE_PENDING);
    view = remote_view(fixture.remote);
    ASSERT_EQ(view.watch_count, 2u);
    ASSERT_EQ(view.operation_count, 1u);
    ASSERT_EQ(remote_find_operation(&view, first)->candidate_slot, 2u);
    core_app_identity_remote_cancel(fixture.remote, first, 11u);
    for (u32 i = 0u; i < 7u; ++i) {
        remote_make_key(key, i);
        ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, i, 30u + i, NULL),
                  CORE_APP_IDENTITY_REMOTE_PENDING);
    }
    view = remote_view(fixture.remote);
    ASSERT_EQ(view.watch_count, 8u);
    ASSERT_EQ(view.operation_count, 8u);
    remote_make_key(key, 99u);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 1u, 99u, NULL),
              CORE_APP_IDENTITY_REMOTE_OVERLOAD);
    view = remote_view(fixture.remote);
    ASSERT_EQ(view.watch_count, 8u);
    ASSERT_EQ(view.operation_count, 8u);
    ASSERT_EQ(core_app_identity_remote_stats(fixture.remote).pending, 9u);
    for (u32 i = 0u; i < 60u; ++i) core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    ASSERT_EQ(view.tick, 60u);
    ASSERT_TRUE(view.snapshot_due);
    ASSERT_EQ(view.watch_count, 8u);
    ASSERT_EQ(view.operation_count, 8u);
    ASSERT_FALSE(view.snapshot_in_flight);
    core_app_identity_remote_cancel(fixture.remote, first, 22u);
    view = remote_view(fixture.remote);
    ASSERT_EQ(view.watch_count, 7u);
    ASSERT_EQ(view.operation_count, 8u);
    ASSERT_FALSE(remote_watch_exists(&view, first, 22u));
    ASSERT_FALSE(remote_watch_exists(&view, first, 11u));
    core_app_identity_remote_destroy(fixture.remote);
    fixture.remote = NULL;
    ASSERT_TRUE(remote_fixture_destroy(&fixture));
}

TEST(remote_old_response_does_not_complete_another_session_watch)
{
    RemoteFixture fixture;
    CoreAppIdentityRemoteTestView view;
    const CoreAppIdentityRemoteTestOperation *operation;
    BreakIdentityDirectoryResolveResult result;
    const u8 *key = (const u8 *)"device0a";
    u32 preferred = 99u;
    remote_fixture_init(&fixture, "remote_old_session");
    remote_detach_server(&fixture);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 2u, 11u, NULL),
              CORE_APP_IDENTITY_REMOTE_PENDING);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 6u, 22u, NULL),
              CORE_APP_IDENTITY_REMOTE_PENDING);
    core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    operation = remote_find_operation(&view, key);
    ASSERT_NOT_NULL(operation);
    ASSERT_TRUE(operation->in_flight);
    result = remote_resolve_result(&fixture, key, 2u, 1u, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_TRUE(remote_inject_resolve(&fixture, operation->generation, operation->correlation,
                                      &result));
    core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    ASSERT_TRUE(remote_watch_exists(&view, key, 11u));
    ASSERT_TRUE(remote_watch_exists(&view, key, 22u));
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 6u, 11u, &preferred),
              CORE_APP_IDENTITY_REMOTE_OK);
    ASSERT_EQ(preferred, 2u);
    view = remote_view(fixture.remote);
    ASSERT_FALSE(remote_watch_exists(&view, key, 11u));
    ASSERT_TRUE(remote_watch_exists(&view, key, 22u));
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 7u, 22u, &preferred),
              CORE_APP_IDENTITY_REMOTE_OK);
    view = remote_view(fixture.remote);
    ASSERT_FALSE(remote_watch_exists(&view, key, 22u));
    core_app_identity_remote_destroy(fixture.remote);
    fixture.remote = NULL;
    ASSERT_TRUE(remote_fixture_destroy(&fixture));
}

TEST(remote_stale_events_are_dropped_and_current_wrong_key_conflicts)
{
    RemoteFixture fixture;
    CoreAppIdentityRemoteTestView view;
    const CoreAppIdentityRemoteTestOperation *operation;
    BreakIdentityDirectoryClientEvent event;
    BreakIdentityDirectoryResolveResult result;
    BreakIdentityDirectoryCache before;
    const u8 *key = (const u8 *)"device0a";
    const u8 *other = (const u8 *)"device0b";
    u64 generation_dropped;
    u64 stale_dropped;
    remote_fixture_init(&fixture, "remote_stale_events");
    remote_detach_server(&fixture);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 3u, 11u, NULL),
              CORE_APP_IDENTITY_REMOTE_PENDING);
    core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    operation = remote_find_operation(&view, key);
    ASSERT_NOT_NULL(operation);
    ASSERT_TRUE(operation->in_flight);

    memset(&event, 0, sizeof(event));
    event.type = BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_RESOLVE;
    event.generation = operation->generation - 1u;
    event.correlation = operation->correlation;
    event.result = BREAK_IDENTITY_DIRECTORY_CLIENT_OK;
    event.value.resolve = remote_resolve_result(&fixture, key, 7u, 1u,
                                                BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_TRUE(break_identity_directory_client_queue_event_for_test(
        core_app_identity_remote_client_for_test(fixture.remote), &event));
    generation_dropped = core_app_identity_remote_stats(fixture.remote).client.generation_dropped;
    core_app_identity_remote_step(fixture.remote);
    ASSERT_TRUE(core_app_identity_remote_stats(fixture.remote).client.generation_dropped >
                generation_dropped);
    ASSERT_FALSE(core_app_identity_remote_lookup(fixture.remote, key, NULL));
    view = remote_view(fixture.remote);
    ASSERT_TRUE(remote_watch_exists(&view, key, 11u));
    operation = remote_find_operation(&view, key);
    ASSERT_NOT_NULL(operation);
    ASSERT_TRUE(operation->in_flight);

    event.generation = operation->generation;
    event.correlation = operation->correlation + 1u;
    ASSERT_TRUE(break_identity_directory_client_queue_event_for_test(
        core_app_identity_remote_client_for_test(fixture.remote), &event));
    stale_dropped = core_app_identity_remote_stats(fixture.remote).cache_stale_dropped;
    core_app_identity_remote_step(fixture.remote);
    ASSERT_EQ(core_app_identity_remote_stats(fixture.remote).cache_stale_dropped,
              stale_dropped + 1u);
    ASSERT_FALSE(core_app_identity_remote_lookup(fixture.remote, key, NULL));
    view = remote_view(fixture.remote);
    operation = remote_find_operation(&view, key);
    ASSERT_NOT_NULL(operation);
    ASSERT_TRUE(operation->in_flight);

    before = *core_app_identity_remote_cache_for_test(fixture.remote);
    result = remote_resolve_result(&fixture, other, 7u, 1u, BREAK_IDENTITY_DIRECTORY_OK);
    stale_dropped = core_app_identity_remote_stats(fixture.remote).cache_stale_dropped;
    ASSERT_TRUE(remote_inject_resolve(&fixture, operation->generation, operation->correlation,
                                      &result));
    core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    ASSERT_TRUE(view.content_conflict);
    ASSERT_EQ(view.operation_count, 0u);
    ASSERT_EQ(view.watch_count, 1u);
    ASSERT_TRUE(remote_watch_exists(&view, key, 11u));
    ASSERT_EQ(core_app_identity_remote_stats(fixture.remote).content_conflicts, 1u);
    ASSERT_EQ(core_app_identity_remote_stats(fixture.remote).cache_stale_dropped, stale_dropped);
    ASSERT_TRUE(memcmp(core_app_identity_remote_cache_for_test(fixture.remote), &before,
                       sizeof(before)) == 0);
    ASSERT_FALSE(core_app_identity_remote_lookup(fixture.remote, key, NULL));
    ASSERT_FALSE(core_app_identity_remote_lookup(fixture.remote, other, NULL));
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 4u, 11u, NULL),
              CORE_APP_IDENTITY_REMOTE_CONTENT_CONFLICT);
    core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    ASSERT_TRUE(view.content_conflict);
    ASSERT_EQ(view.operation_count, 0u);
    ASSERT_TRUE(remote_watch_exists(&view, key, 11u));
    core_app_identity_remote_destroy(fixture.remote);
    fixture.remote = NULL;
    ASSERT_TRUE(remote_fixture_destroy(&fixture));
}

TEST(remote_full_overlay_count_pauses_and_full_refresh_resumes_resolve)
{
    RemoteFixture fixture;
    CoreAppIdentityRemoteTestView view;
    const CoreAppIdentityRemoteTestOperation *operation;
    BreakIdentityDirectoryCache *cache;
    BreakIdentityDirectoryResolveResult overlay;
    BreakIdentityDirectoryResolveResult result;
    BreakIdentityDirectorySnapshot full8;
    u8 key[8];
    u64 server_resolves;
    remote_fixture_init(&fixture, "remote_overlay_pause");
    remote_detach_server(&fixture);
    cache = core_app_identity_remote_cache_for_test(fixture.remote);
    memset(&full8, 0, sizeof(full8));
    full8.epoch = cache->base.epoch;
    full8.revision = 8u;
    full8.count = 8u;
    for (u32 i = 0u; i < 8u; ++i) {
        memcpy(key, "device0a", 8u);
        key[7] = (u8)('a' + i);
        overlay = remote_resolve_result(&fixture, key, i, i + 1u,
                                        BREAK_IDENTITY_DIRECTORY_OK);
        ASSERT_EQ(break_identity_directory_cache_apply_resolve(cache, &overlay),
                  BREAK_IDENTITY_DIRECTORY_CACHE_OK);
        memcpy(full8.records[i].key_id, key, 8u);
        full8.records[i].preferred_slot = i;
    }
    ASSERT_TRUE(break_identity_directory_compute_hash(
        &full8.epoch, full8.revision, full8.records, full8.count, &full8.hash));
    memcpy(key, "device0z", 8u);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 7u, 11u, NULL),
              CORE_APP_IDENTITY_REMOTE_PENDING);
    server_resolves = core_app_identity_directory_server_stats(fixture.server).resolve_ok;
    core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    operation = remote_find_operation(&view, key);
    ASSERT_NOT_NULL(operation);
    ASSERT_FALSE(operation->in_flight);
    ASSERT_EQ(core_app_identity_directory_server_stats(fixture.server).resolve_ok,
              server_resolves);
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  cache, BREAK_IDENTITY_DIRECTORY_OK, &full8, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(cache), 0u);
    core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    operation = remote_find_operation(&view, key);
    ASSERT_NOT_NULL(operation);
    ASSERT_TRUE(operation->in_flight);
    result = remote_resolve_result(&fixture, key, 7u, 9u, BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_TRUE(remote_inject_resolve(&fixture, operation->generation, operation->correlation,
                                      &result));
    core_app_identity_remote_step(fixture.remote);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 1u, 11u, NULL),
              CORE_APP_IDENTITY_REMOTE_OK);
    core_app_identity_remote_destroy(fixture.remote);
    fixture.remote = NULL;
    ASSERT_TRUE(remote_fixture_destroy(&fixture));
}

TEST(remote_due_snapshot_preempts_after_eight_consecutive_resolves)
{
    RemoteFixture fixture;
    CoreAppIdentityRemoteTestView view;
    const CoreAppIdentityRemoteTestOperation *operation;
    BreakIdentityDirectoryResolveResult result;
    BreakIdentityDirectorySnapshot full8;
    u8 keys[8][8];
    const u8 *pending_key = (const u8 *)"device0z";
    remote_fixture_init(&fixture, "remote_fairness");
    remote_detach_server(&fixture);
    for (u32 i = 0u; i < 8u; ++i) {
        memcpy(keys[i], "device0a", 8u);
        keys[i][7] = (u8)('a' + i);
        ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, keys[i], i, 10u + i, NULL),
                  CORE_APP_IDENTITY_REMOTE_PENDING);
        core_app_identity_remote_step(fixture.remote);
        view = remote_view(fixture.remote);
        operation = remote_find_operation(&view, keys[i]);
        ASSERT_NOT_NULL(operation);
        ASSERT_TRUE(operation->in_flight);
        result = remote_resolve_result(&fixture, keys[i], i, i + 1u,
                                       BREAK_IDENTITY_DIRECTORY_OK);
        ASSERT_TRUE(remote_inject_resolve(&fixture, operation->generation, operation->correlation,
                                          &result));
        core_app_identity_remote_step(fixture.remote);
        ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, keys[i], i, 10u + i, NULL),
                  CORE_APP_IDENTITY_REMOTE_OK);
    }
    view = remote_view(fixture.remote);
    ASSERT_EQ(view.consecutive_resolves, 8u);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(
                  core_app_identity_remote_cache_for_test(fixture.remote)), 8u);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, pending_key, 7u, 99u, NULL),
              CORE_APP_IDENTITY_REMOTE_PENDING);
    while (remote_view(fixture.remote).tick < 60u) {
        core_app_identity_remote_step(fixture.remote);
    }
    view = remote_view(fixture.remote);
    ASSERT_TRUE(view.snapshot_due);
    ASSERT_TRUE(view.snapshot_in_flight);
    ASSERT_TRUE(view.snapshot_force_full);
    operation = remote_find_operation(&view, pending_key);
    ASSERT_NOT_NULL(operation);
    ASSERT_FALSE(operation->in_flight);
    ASSERT_EQ(view.consecutive_resolves, 0u);

    memset(&full8, 0, sizeof(full8));
    full8.epoch = core_app_identity_remote_cache_for_test(fixture.remote)->base.epoch;
    full8.revision = 8u;
    full8.count = 8u;
    for (u32 i = 0u; i < 8u; ++i) {
        memcpy(full8.records[i].key_id, keys[i], 8u);
        full8.records[i].preferred_slot = i;
    }
    ASSERT_TRUE(break_identity_directory_compute_hash(
        &full8.epoch, full8.revision, full8.records, full8.count, &full8.hash));
    ASSERT_TRUE(remote_inject_snapshot(&fixture, view.snapshot_generation,
                                       view.snapshot_correlation, BREAK_IDENTITY_DIRECTORY_OK,
                                       &full8));
    core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    ASSERT_FALSE(view.snapshot_in_flight);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(
                  core_app_identity_remote_cache_for_test(fixture.remote)), 0u);
    ASSERT_EQ(core_app_identity_remote_stats(fixture.remote).snapshots, 2u);
    core_app_identity_remote_destroy(fixture.remote);
    fixture.remote = NULL;
    ASSERT_TRUE(remote_fixture_destroy(&fixture));
}

static bool remote_answer_due_unchanged(RemoteFixture *fixture)
{
    CoreAppIdentityRemoteTestView view = remote_view(fixture->remote);
    BreakIdentityDirectorySnapshot full;
    if (!view.snapshot_in_flight) return true;
    full = remote_full_from_cache(core_app_identity_remote_cache_for_test(fixture->remote));
    full.count = 0u;
    if (!remote_inject_snapshot(fixture, view.snapshot_generation, view.snapshot_correlation,
                                BREAK_IDENTITY_DIRECTORY_UNCHANGED, &full)) {
        return false;
    }
    core_app_identity_remote_step(fixture->remote);
    return true;
}

static bool remote_reconnect_preserving_state(RemoteFixture *fixture)
{
    BreakIdentityDirectoryClient *client =
        core_app_identity_remote_client_for_test(fixture->remote);
    u64 generation = break_identity_directory_client_generation_for_test(client);
    u32 terminal_count = remote_view(fixture->remote).terminal_count;
    if (!remote_fixture_restart_server(fixture)) return false;
    fixture->step_server = true;
    for (u32 i = 0u; i < REMOTE_TEST_ITERATIONS; ++i) {
        CoreAppIdentityRemoteTestView view = remote_view(fixture->remote);
        if (view.backoff_active) fixture->now_ms = view.retry_not_before_ms;
        core_app_identity_remote_step(fixture->remote);
        if (break_identity_directory_client_generation_for_test(client) > generation &&
            break_identity_directory_client_stage_for_test(client) ==
                BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_READY) {
            return remote_view(fixture->remote).terminal_count == terminal_count;
        }
        remote_sleep_ms(1u);
    }
    return false;
}

TEST(remote_capacity_terminal_is_bounded_and_survives_refresh_and_restart)
{
    RemoteFixture fixture;
    CoreAppIdentityRemoteTestView view;
    const CoreAppIdentityRemoteTestOperation *operation;
    BreakIdentityDirectoryResolveResult result;
    BreakIdentityDirectorySnapshot full0;
    u8 key[8];
    u8 first_key[8];
    remote_fixture_init(&fixture, "remote_terminal_capacity");
    remote_detach_server(&fixture);
    remote_make_key(first_key, 0u);
    for (u32 i = 0u; i < 1025u; ++i) {
        if (i == 900u) {
            ASSERT_TRUE(remote_reconnect_preserving_state(&fixture));
            remote_detach_server(&fixture);
            ASSERT_TRUE(remote_answer_due_unchanged(&fixture));
        }
        remote_make_key(key, i);
        ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, i % 8u, i + 1u, NULL),
                  CORE_APP_IDENTITY_REMOTE_PENDING);
        core_app_identity_remote_step(fixture.remote);
        view = remote_view(fixture.remote);
        if (view.snapshot_in_flight) {
            ASSERT_TRUE(remote_answer_due_unchanged(&fixture));
            core_app_identity_remote_step(fixture.remote);
            view = remote_view(fixture.remote);
        }
        operation = remote_find_operation(&view, key);
        ASSERT_NOT_NULL(operation);
        ASSERT_TRUE(operation->in_flight);
        result = remote_resolve_result(&fixture, key, 0u,
                                       core_app_identity_remote_cache_for_test(
                                           fixture.remote)->base.revision,
                                       BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL);
        ASSERT_TRUE(remote_inject_resolve(&fixture, operation->generation, operation->correlation,
                                          &result));
        core_app_identity_remote_step(fixture.remote);
        if (i < 1024u) {
            ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 7u, i + 1u, NULL),
                      CORE_APP_IDENTITY_REMOTE_CAPACITY_FULL);
            view = remote_view(fixture.remote);
            ASSERT_EQ(view.terminal_count, i + 1u);
        }
    }
    view = remote_view(fixture.remote);
    ASSERT_EQ(view.terminal_count, 1024u);
    ASSERT_EQ(core_app_identity_remote_stats(fixture.remote).capacity_terminal, 1024u);
    remote_make_key(key, 1024u);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 7u, 2000u, NULL),
              CORE_APP_IDENTITY_REMOTE_OVERLOAD);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, first_key, 7u, 3000u, NULL),
              CORE_APP_IDENTITY_REMOTE_CAPACITY_FULL);
    core_app_identity_remote_cancel(fixture.remote, first_key, 3000u);
    ASSERT_EQ(remote_view(fixture.remote).terminal_count, 1024u);

    full0 = remote_full_from_cache(core_app_identity_remote_cache_for_test(fixture.remote));
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  core_app_identity_remote_cache_for_test(fixture.remote),
                  BREAK_IDENTITY_DIRECTORY_OK, &full0, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_EQ(remote_view(fixture.remote).terminal_count, 1024u);
    result = remote_resolve_result(&fixture, (const u8 *)"device0a", 4u, 1u,
                                   BREAK_IDENTITY_DIRECTORY_OK);
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(
                  core_app_identity_remote_cache_for_test(fixture.remote), &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_TRUE(core_app_identity_remote_lookup(
        fixture.remote, (const u8 *)"device0a", NULL));
    ASSERT_EQ(core_app_identity_remote_resolve(
                  fixture.remote, (const u8 *)"device0a", 7u, 4000u, NULL),
              CORE_APP_IDENTITY_REMOTE_OK);
    core_app_identity_remote_destroy(fixture.remote);
    fixture.remote = NULL;
    ASSERT_TRUE(remote_fixture_destroy(&fixture));
}

TEST(remote_cancel_removes_only_exact_watch)
{
    RemoteFixture fixture;
    CoreAppIdentityRemoteTestView view;
    BreakIdentityDirectoryCache before;
    const u8 *key = (const u8 *)"device0a";
    remote_fixture_init(&fixture, "remote_cancel_identity");
    remote_detach_server(&fixture);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 2u, 11u, NULL),
              CORE_APP_IDENTITY_REMOTE_PENDING);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 2u, 22u, NULL),
              CORE_APP_IDENTITY_REMOTE_PENDING);
    before = *core_app_identity_remote_cache_for_test(fixture.remote);
    core_app_identity_remote_cancel(fixture.remote, key, 33u);
    view = remote_view(fixture.remote);
    ASSERT_EQ(view.watch_count, 2u);
    core_app_identity_remote_cancel(fixture.remote, key, 11u);
    view = remote_view(fixture.remote);
    ASSERT_EQ(view.watch_count, 1u);
    ASSERT_TRUE(remote_watch_exists(&view, key, 22u));
    ASSERT_EQ(view.operation_count, 1u);
    ASSERT_TRUE(memcmp(core_app_identity_remote_cache_for_test(fixture.remote), &before,
                       sizeof(before)) == 0);
    ASSERT_EQ(remote_view(fixture.remote).terminal_count, 0u);
    core_app_identity_remote_destroy(fixture.remote);
    fixture.remote = NULL;
    ASSERT_TRUE(remote_fixture_destroy(&fixture));
}

TEST(remote_content_conflict_preserves_cache_and_stops_new_requests)
{
    RemoteFixture fixture;
    CoreAppIdentityRemoteTestView view;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot changed;
    const u8 *key = (const u8 *)"device0a";
    const u8 *new_key = (const u8 *)"device0z";
    u32 preferred = 99u;
    remote_fixture_init(&fixture, "remote_content_conflict");
    ASSERT_TRUE(remote_drive_real_resolve(&fixture, key, 3u, 11u, &preferred));
    remote_detach_server(&fixture);
    while (!remote_view(fixture.remote).snapshot_in_flight) {
        core_app_identity_remote_step(fixture.remote);
    }
    view = remote_view(fixture.remote);
    before = *core_app_identity_remote_cache_for_test(fixture.remote);
    changed = before.base;
    changed.epoch.bytes[0] ^= 0x40u;
    changed.revision = 1u;
    changed.count = 1u;
    memcpy(changed.records[0].key_id, key, 8u);
    changed.records[0].preferred_slot = 3u;
    ASSERT_TRUE(break_identity_directory_compute_hash(
        &changed.epoch, changed.revision, changed.records, changed.count, &changed.hash));
    ASSERT_TRUE(remote_inject_snapshot(&fixture, view.snapshot_generation,
                                       view.snapshot_correlation, BREAK_IDENTITY_DIRECTORY_OK,
                                       &changed));
    core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    ASSERT_TRUE(view.content_conflict);
    ASSERT_EQ(core_app_identity_remote_stats(fixture.remote).content_conflicts, 1u);
    ASSERT_TRUE(memcmp(core_app_identity_remote_cache_for_test(fixture.remote), &before,
                       sizeof(before)) == 0);
    preferred = 99u;
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 7u, 22u, &preferred),
              CORE_APP_IDENTITY_REMOTE_OK);
    ASSERT_EQ(preferred, 3u);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, new_key, 7u, 22u, NULL),
              CORE_APP_IDENTITY_REMOTE_CONTENT_CONFLICT);
    ASSERT_EQ(remote_view(fixture.remote).operation_count, 0u);
    core_app_identity_remote_cancel(fixture.remote, key, 22u);
    ASSERT_TRUE(core_app_identity_remote_lookup(fixture.remote, key, &preferred));
    ASSERT_EQ(preferred, 3u);
    core_app_identity_remote_destroy(fixture.remote);
    fixture.remote = NULL;
    ASSERT_TRUE(remote_fixture_destroy(&fixture));
}

TEST(remote_retry_later_keeps_watch_operation_and_cache)
{
    RemoteFixture fixture;
    CoreAppIdentityRemoteTestView view;
    const CoreAppIdentityRemoteTestOperation *operation;
    BreakIdentityDirectoryResolveResult result;
    BreakIdentityDirectoryCache before;
    const u8 *key = (const u8 *)"device0a";
    remote_fixture_init(&fixture, "remote_retry_later");
    remote_detach_server(&fixture);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 4u, 11u, NULL),
              CORE_APP_IDENTITY_REMOTE_PENDING);
    core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    operation = remote_find_operation(&view, key);
    ASSERT_NOT_NULL(operation);
    before = *core_app_identity_remote_cache_for_test(fixture.remote);
    result = remote_resolve_result(&fixture, key, 0u, 0u,
                                   BREAK_IDENTITY_DIRECTORY_RETRY_LATER);
    ASSERT_TRUE(remote_inject_resolve(&fixture, operation->generation, operation->correlation,
                                      &result));
    core_app_identity_remote_step(fixture.remote);
    view = remote_view(fixture.remote);
    ASSERT_TRUE(remote_watch_exists(&view, key, 11u));
    operation = remote_find_operation(&view, key);
    ASSERT_NOT_NULL(operation);
    ASSERT_EQ(operation->candidate_slot, 4u);
    ASSERT_TRUE(view.backoff_active);
    ASSERT_FALSE(core_app_identity_remote_lookup(fixture.remote, key, NULL));
    ASSERT_TRUE(memcmp(core_app_identity_remote_cache_for_test(fixture.remote), &before,
                       sizeof(before)) == 0);
    ASSERT_EQ(core_app_identity_remote_resolve(fixture.remote, key, 7u, 11u, NULL),
              CORE_APP_IDENTITY_REMOTE_PENDING);
    view = remote_view(fixture.remote);
    operation = remote_find_operation(&view, key);
    ASSERT_NOT_NULL(operation);
    ASSERT_EQ(operation->candidate_slot, 4u);
    core_app_identity_remote_destroy(fixture.remote);
    fixture.remote = NULL;
    ASSERT_TRUE(remote_fixture_destroy(&fixture));
}

TEST(snapshot_only_retry_later_is_transient)
{
    for (u32 status = BREAK_IDENTITY_DIRECTORY_INVALID;
         status <= BREAK_IDENTITY_DIRECTORY_RETRY_LATER; ++status) {
        RemoteFixture fixture;
        CoreAppIdentityRemoteTestView view;
        BreakIdentityDirectoryCache before;
        BreakIdentityDirectorySnapshot snapshot;
        remote_fixture_init(&fixture, "remote_snapshot_status_admission");
        remote_detach_server(&fixture);
        for (u32 i = 0u;
             i < 60u && !remote_view(fixture.remote).snapshot_in_flight; ++i) {
            core_app_identity_remote_step(fixture.remote);
        }
        view = remote_view(fixture.remote);
        ASSERT_TRUE(view.snapshot_in_flight);
        before = *core_app_identity_remote_cache_for_test(fixture.remote);
        memset(&snapshot, 0, sizeof(snapshot));
        snapshot.epoch = before.base.epoch;
        ASSERT_TRUE(remote_inject_snapshot(&fixture, view.snapshot_generation,
                                           view.snapshot_correlation,
                                           (BreakIdentityDirectoryStatus)status, &snapshot));
        core_app_identity_remote_step(fixture.remote);
        view = remote_view(fixture.remote);
        ASSERT_FALSE(view.snapshot_in_flight);
        ASSERT_TRUE(memcmp(core_app_identity_remote_cache_for_test(fixture.remote), &before,
                           sizeof(before)) == 0);

        if (status == BREAK_IDENTITY_DIRECTORY_RETRY_LATER) {
            ASSERT_FALSE(view.content_conflict);
            ASSERT_EQ(core_app_identity_remote_stats(fixture.remote).content_conflicts, 0u);
            ASSERT_TRUE(view.backoff_active);
            ASSERT_TRUE(view.snapshot_due);
            fixture.now_ms = view.retry_not_before_ms;
            core_app_identity_remote_step(fixture.remote);
            view = remote_view(fixture.remote);
            ASSERT_FALSE(view.content_conflict);
            ASSERT_FALSE(view.backoff_active);
            ASSERT_TRUE(view.snapshot_in_flight);
        } else {
            ASSERT_TRUE(view.content_conflict);
            ASSERT_EQ(core_app_identity_remote_stats(fixture.remote).content_conflicts, 1u);
            ASSERT_FALSE(view.snapshot_due);
            for (u32 i = 0u; i < 120u; ++i) core_app_identity_remote_step(fixture.remote);
            view = remote_view(fixture.remote);
            ASSERT_FALSE(view.snapshot_in_flight);
            ASSERT_EQ(core_app_identity_remote_resolve(
                          fixture.remote, (const u8 *)"device0z", 7u, 22u, NULL),
                      CORE_APP_IDENTITY_REMOTE_CONTENT_CONFLICT);
        }
        core_app_identity_remote_destroy(fixture.remote);
        fixture.remote = NULL;
        ASSERT_TRUE(remote_fixture_destroy(&fixture));
    }
}

TEST_MAIN_BEGIN()
    RUN_TEST(remote_real_mtls_bootstrap_unchanged_resolve_and_cache_hit);
    RUN_TEST(remote_watch_bounds_coalesce_by_key_and_keep_first_candidate);
    RUN_TEST(remote_old_response_does_not_complete_another_session_watch);
    RUN_TEST(remote_stale_events_are_dropped_and_current_wrong_key_conflicts);
    RUN_TEST(remote_full_overlay_count_pauses_and_full_refresh_resumes_resolve);
    RUN_TEST(remote_due_snapshot_preempts_after_eight_consecutive_resolves);
    RUN_TEST(remote_capacity_terminal_is_bounded_and_survives_refresh_and_restart);
    RUN_TEST(remote_cancel_removes_only_exact_watch);
    RUN_TEST(remote_content_conflict_preserves_cache_and_stops_new_requests);
    RUN_TEST(remote_retry_later_keeps_watch_operation_and_cache);
    RUN_TEST(snapshot_only_retry_later_is_transient);
TEST_MAIN_END()
