#include "test_framework.h"

#include "../apps/core_app/core_app_net_transport.h"
#include "../apps/core_app/core_app_identity_remote.h"
#include "../apps/core_app/core_app_identity_shared.h"
#include "../apps/core_app/core_app_combat.h"
#include "../apps/core_app/core_app_character_prediction.h"
#include "../apps/core_app/core_app_simulation.h"

#include <crypto/break_crypto.h>
#include <ecs/world_session.h>
#include <network/break_keyring.h>
#include <network/break_combat_wire.h>
#include <network/break_net_adapter.h>
#include <network/break_net_envelope.h>
#include <network/break_net_message.h>
#include <network/break_net_message_registry.h>
#include <network/break_online_aspect_replication.h>
#include <network/break_online_aspect_session.h>
#include <network/break_online_voice.h>
#include <network/break_replication_wire.h>
#include <network/break_prediction_session.h>
#include <network/break_session.h>
#include <runtime/runtime_bus.h>
#include <runtime/runtime_coordinator.h>
#include <runtime/runtime_queue.h>
#include <runtime/runtime_world_session.h>
#include <snow/network_buffer.h>
#include <snow/openssl.h>

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <fcntl.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <unistd.h>

#ifndef CORE_APP_TEST_SSL_FIXTURE_DIR
#error "CORE_APP_TEST_SSL_FIXTURE_DIR must be defined by the build system"
#endif
#define CORE_APP_TEST_STR2(x) #x
#define CORE_APP_TEST_STR(x) CORE_APP_TEST_STR2(x)

static const char k_psk_env[] = "CORE_APP_NET_TRANSPORT_TEST_PSK";
static const char k_psk_hex[] =
    "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";

typedef struct StepThreadArgs {
    BreakNetReactor *reactor;
    bool result;
} StepThreadArgs;

static void *step_thread_main(void *arg) {
    StepThreadArgs *args = (StepThreadArgs *)arg;
    args->result = break_net_reactor_step(args->reactor, 0);
    return NULL;
}

static bool file_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

static bool trace_contains(FILE *trace, const char *needle) {
    char text[4096];
    usize length;
    fflush(trace);
    rewind(trace);
    length = fread(text, 1u, sizeof(text) - 1u, trace);
    text[length] = '\0';
    return strstr(text, needle) != NULL;
}

/* The reactor stop gives up after 1000 ms while another thread is still
 * inside a step. destroy must report TIMEOUT, keep the reactor and the
 * acceptor alive for that step, still clear the auth hook and the port file,
 * and answer every later call with TIMEOUT without touching them again. */
TEST(destroy_reports_stop_timeout_and_keeps_the_reactor) {
    const char *fixtures = CORE_APP_TEST_STR(CORE_APP_TEST_SSL_FIXTURE_DIR);
    char cert[512], key[512], port_file[256];
    CoreAppNetTransportConfig config;
    CoreAppNetworkHooks hooks;
    StepThreadArgs args;
    pthread_t thread;
    FILE *trace = test_tmpfile();
    snprintf(cert, sizeof(cert), "%s/snow_test_cert.pem", fixtures);
    snprintf(key, sizeof(key), "%s/snow_test_key.pem", fixtures);
    test_tmp(port_file, sizeof(port_file), "core_app_net_transport.port");
    (void)remove(port_file);
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(TEST_SETENV(k_psk_env, k_psk_hex), 0);

    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = cert;
    config.tls_key = key;
    config.psk_env = k_psk_env;
    config.port_file = port_file;
    CoreAppNetTransport *transport = core_app_net_transport_create(&config);
    ASSERT_NOT_NULL(transport);
    core_app_net_transport_hooks(transport, &hooks);
    ASSERT_EQ(hooks.start(hooks.user, trace), BREAK_RUNTIME_OK);
    ASSERT_TRUE(file_exists(port_file));

    BreakNetReactor *reactor = core_app_net_transport_reactor_for_test(transport);
    ASSERT_NOT_NULL(reactor);
    ASSERT_TRUE(break_net_reactor_step_delay_for_test(reactor, 1500u));
    memset(&args, 0, sizeof(args));
    args.reactor = reactor;
    ASSERT_EQ(pthread_create(&thread, NULL, step_thread_main, &args), 0);
    struct timespec pause = {0, 50000000L};
    nanosleep(&pause, NULL);

    ASSERT_EQ(hooks.destroy(hooks.user), BREAK_RUNTIME_TIMEOUT);
    ASSERT_TRUE(trace_contains(trace, "event=network result=stop_timeout"));
    ASSERT_FALSE(file_exists(port_file));
    ASSERT_TRUE(core_app_net_transport_reactor_for_test(transport) == reactor);
    ASSERT_TRUE(break_net_reactor_stop_pending_for_test(reactor));
    ASSERT_EQ(hooks.destroy(hooks.user), BREAK_RUNTIME_TIMEOUT);
    core_app_net_transport_free(transport);
    ASSERT_TRUE(core_app_net_transport_reactor_for_test(transport) == reactor);

    ASSERT_EQ(pthread_join(thread, NULL), 0);
    ASSERT_TRUE(core_app_net_transport_reclaim_for_test(transport));
    fclose(trace);
}

/* A NULL frame and a frame the encoder rejects are counted as invalid
 * while producing; a valid frame with no peer sends nothing; after
 * stop_producers a frame is skipped before it is encoded. */
TEST(voice_frame_counts_invalid_and_skipped_frames) {
    const char *fixtures = CORE_APP_TEST_STR(CORE_APP_TEST_SSL_FIXTURE_DIR);
    char cert[512], key[512], port_file[256];
    CoreAppNetTransportConfig config;
    CoreAppNetworkHooks hooks;
    BreakVoiceFrame frame;
    FILE *trace = test_tmpfile();
    snprintf(cert, sizeof(cert), "%s/snow_test_cert.pem", fixtures);
    snprintf(key, sizeof(key), "%s/snow_test_key.pem", fixtures);
    test_tmp(port_file, sizeof(port_file), "core_app_net_transport_voice.port");
    (void)remove(port_file);
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(TEST_SETENV(k_psk_env, k_psk_hex), 0);
    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = cert;
    config.tls_key = key;
    config.psk_env = k_psk_env;
    config.port_file = port_file;
    CoreAppNetTransport *transport = core_app_net_transport_create(&config);
    ASSERT_NOT_NULL(transport);
    core_app_net_transport_hooks(transport, &hooks);
    ASSERT_NOT_NULL(hooks.voice_frame);
    ASSERT_EQ(hooks.start(hooks.user, trace), BREAK_RUNTIME_OK);

    memset(&frame, 0, sizeof(frame));
    frame.sample_rate = 48000u;
    frame.channels = 1u;
    frame.sample_count = BREAK_VOICE_MAX_SAMPLES;
    hooks.voice_frame(hooks.user, NULL);
    BreakVoiceFrame bad = frame;
    bad.sample_count = 0u;
    hooks.voice_frame(hooks.user, &bad);
    hooks.voice_frame(hooks.user, &frame);
    ASSERT_EQ(hooks.stop_admission(hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(hooks.stop_producers(hooks.user), BREAK_RUNTIME_OK);
    hooks.voice_frame(hooks.user, &bad);
    hooks.voice_frame(hooks.user, &frame);
    ASSERT_EQ(hooks.drain(hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(hooks.destroy(hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(trace_contains(trace,
        "voice_frames_sent=0 voice_frames_skipped=2 voice_frames_invalid=2"
        " voice_frames_received=0 voice_frames_played=0 voice_frames_concealed=0"
        " voice_frames_dropped=0 voice_peak=0 voice_frames_relayed=0 voice_relay_dropped=0"
        " voice_mute_requests=0 voice_mute_rejected=0 voice_frames_muted=0"
        " voice_frames_rate_limited=0\n"));
    core_app_net_transport_free(transport);
    fclose(trace);
}

/* Every reactor event becomes one notice on an attached bus, whether the
 * reactor queued it or had to drop it; the notice carries the event's
 * identity and correlation id, never the payload. */
static bool net_next_notice(BreakRuntimeQueue *queue, CoreAppNetEventNotice *out) {
    BreakRuntimeOwnedMessage *m = NULL;
    BreakRuntimeMessageView view;
    bool ok;
    if (break_runtime_queue_poll(queue, &m) != BREAK_RUNTIME_OK || !m) return false;
    ok = break_runtime_message_view(m, &view) == BREAK_RUNTIME_OK &&
         view.kind == CORE_APP_NET_EVENT_KIND &&
         core_app_net_event_notice_decode(view.data, view.size, out) &&
         view.correlation_id == out->correlation_id;
    break_runtime_message_release(m);
    return ok;
}

TEST(reactor_events_are_published_on_the_bus) {
    const char *fixtures = CORE_APP_TEST_STR(CORE_APP_TEST_SSL_FIXTURE_DIR);
    char cert[512], key[512], port_file[256];
    CoreAppNetTransportConfig config;
    CoreAppNetworkHooks hooks;
    CoreAppNetEventNotice notice;
    CoreAppNetEventStats stats;
    BreakRuntimeBus *bus = NULL;
    BreakRuntimeQueue *queue = NULL;
    u32 sub = 0u;
    const BreakRuntimeQueueConfig queue_config = {2u, 0u};
    const u16 kind = CORE_APP_NET_EVENT_KIND;
    const unsigned char payload[3] = {1u, 2u, 3u};
    FILE *trace = test_tmpfile();
    snprintf(cert, sizeof(cert), "%s/snow_test_cert.pem", fixtures);
    snprintf(key, sizeof(key), "%s/snow_test_key.pem", fixtures);
    test_tmp(port_file, sizeof(port_file), "core_app_net_transport_bus.port");
    (void)remove(port_file);
    ASSERT_NOT_NULL(trace);
    ASSERT_EQ(TEST_SETENV(k_psk_env, k_psk_hex), 0);
    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = cert;
    config.tls_key = key;
    config.psk_env = k_psk_env;
    config.port_file = port_file;
    CoreAppNetTransport *transport = core_app_net_transport_create(&config);
    ASSERT_NOT_NULL(transport);
    ASSERT_EQ(break_runtime_bus_create(&bus), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_queue_create(&queue_config, &queue), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_net_transport_attach_bus(NULL, bus), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_net_transport_attach_bus(transport, bus), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_bus_subscribe(bus, "core_app.net", queue, &kind, 1u, &sub),
              BREAK_RUNTIME_OK);
    core_app_net_transport_hooks(transport, &hooks);
    ASSERT_EQ(hooks.start(hooks.user, trace), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_net_transport_attach_bus(transport, NULL), BREAK_RUNTIME_REJECTED);

    BreakNetReactor *reactor = core_app_net_transport_reactor_for_test(transport);
    ASSERT_NOT_NULL(reactor);
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, 41u));
    ASSERT_TRUE(break_net_reactor_enqueue_correlated_message_for_test(
        reactor, 41u, 77u, 1u, 0x5150u, payload, sizeof(payload)));
    ASSERT_TRUE(net_next_notice(queue, &notice));
    ASSERT_EQ(notice.type, (u32)BREAK_NET_EVENT_CONNECTION_OPENED);
    ASSERT_EQ(notice.connection_key, 41u);
    ASSERT_TRUE(notice.queued);
    ASSERT_EQ(notice.correlation_id, 0u);
    ASSERT_TRUE(net_next_notice(queue, &notice));
    ASSERT_EQ(notice.type, (u32)BREAK_NET_EVENT_MESSAGE_RECEIVED);
    ASSERT_EQ(notice.connection_key, 41u);
    ASSERT_EQ(notice.message_id, 77u);
    ASSERT_EQ(notice.correlation_id, 0x5150u);
    ASSERT_EQ(notice.payload_size, 3u);
    ASSERT_FALSE(net_next_notice(queue, &notice));

    /* a full subscriber queue drops notices without waiting */
    for (u32 i = 0; i < 4u; i++)
        ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(reactor, 100u + i));
    ASSERT_EQ(core_app_net_transport_event_stats(transport, &stats), BREAK_RUNTIME_OK);
    ASSERT_EQ(stats.published, 4u);
    ASSERT_EQ(stats.undelivered, 2u);
    while (net_next_notice(queue, &notice)) {}

    ASSERT_EQ(hooks.stop_admission(hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(hooks.stop_producers(hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(hooks.drain(hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(hooks.destroy(hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(trace_contains(trace, "net_events_published=4 net_events_undelivered=2"));
    core_app_net_transport_free(transport);
    (void)break_runtime_bus_unsubscribe(bus, sub);
    break_runtime_queue_destroy(queue);
    break_runtime_bus_destroy(bus);
    fclose(trace);
}

/* A kind registered with other parameters is refused. */
TEST(attach_bus_rejects_a_conflicting_kind) {
    CoreAppNetTransportConfig config;
    BreakRuntimeBus *bus = NULL;
    const BreakRuntimeBusKind other = {CORE_APP_NET_EVENT_KIND, 9u, 8u, "other", false, 0u};
    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = "c";
    config.tls_key = "k";
    config.psk_env = k_psk_env;
    config.port_file = "p";
    CoreAppNetTransport *transport = core_app_net_transport_create(&config);
    ASSERT_NOT_NULL(transport);
    ASSERT_EQ(break_runtime_bus_create(&bus), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_bus_register_kind(bus, &other), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_net_transport_attach_bus(transport, bus), BREAK_RUNTIME_REJECTED);
    core_app_net_transport_free(transport);
    break_runtime_bus_destroy(bus);
}

typedef struct AspectTransportFixture {
    CoreAppNetTransportConfig config;
    CoreAppNetTransport *transport;
    CoreAppNetworkHooks hooks;
    BreakNetReactor *reactor;
    BreakRuntimeBus *world_bus;
    BreakRuntimeCoordinator *world_coordinator;
    FILE *trace;
    char cert[512];
    char key[512];
    char port_file[256];
    u32 tick;
} AspectTransportFixture;

static bool transport_fixture_destroy(AspectTransportFixture *fixture);
static bool level_users_start(AspectTransportFixture *fixture, const char *name);

static bool aspect_fixture_start_combat_mode(AspectTransportFixture *fixture, const char *name,
                                             bool enabled, bool combat, bool projectile,
                                             f32 damage_drop, f32 minimum_distance,
                                             bool aspect_identity) {
    const char *fixtures = CORE_APP_TEST_STR(CORE_APP_TEST_SSL_FIXTURE_DIR);
    memset(fixture, 0, sizeof(*fixture));
    snprintf(fixture->cert, sizeof(fixture->cert), "%s/snow_test_cert.pem", fixtures);
    snprintf(fixture->key, sizeof(fixture->key), "%s/snow_test_key.pem", fixtures);
    test_tmp(fixture->port_file, sizeof(fixture->port_file), name);
    (void)remove(fixture->port_file);
    fixture->trace = test_tmpfile();
    if (!fixture->trace || TEST_SETENV(k_psk_env, k_psk_hex) != 0) return false;
    fixture->config.bind = "127.0.0.1:0";
    fixture->config.tls_cert = fixture->cert;
    fixture->config.tls_key = fixture->key;
    fixture->config.psk_env = k_psk_env;
    fixture->config.port_file = fixture->port_file;
    fixture->config.aspect_replication = enabled;
    fixture->config.combat = combat;
    fixture->config.combat_projectile = projectile;
    fixture->config.projectile_damage_drop_per_meter = damage_drop;
    fixture->config.projectile_damage_drop_min_distance = minimum_distance;
    fixture->config.aspect_identity = aspect_identity;
    fixture->transport = core_app_net_transport_create(&fixture->config);
    if (!fixture->transport) return false;
    core_app_net_transport_hooks(fixture->transport, &fixture->hooks);
    if (fixture->hooks.start(fixture->hooks.user, fixture->trace) != BREAK_RUNTIME_OK) return false;
    fixture->reactor = core_app_net_transport_reactor_for_test(fixture->transport);
    return fixture->reactor != NULL;
}

static bool aspect_fixture_start_mode(AspectTransportFixture *fixture, const char *name,
                                      bool enabled, bool combat) {
    return aspect_fixture_start_combat_mode(fixture, name, enabled, combat, false, 0.0f, 0.0f,
                                            false);
}

static bool aspect_fixture_start_projectile_drop(AspectTransportFixture *fixture, const char *name,
                                                 f32 damage_drop, f32 minimum_distance) {
    return aspect_fixture_start_combat_mode(fixture, name, true, true, true,
                                            damage_drop, minimum_distance, false);
}

static bool aspect_fixture_start(AspectTransportFixture *fixture, const char *name,
                                 bool enabled) {
    return aspect_fixture_start_mode(fixture, name, enabled, false);
}

static bool aspect_fixture_start_identity(AspectTransportFixture *fixture, const char *name,
                                          bool aspect_identity) {
    return aspect_fixture_start_combat_mode(fixture, name, true, false, false, 0.0f, 0.0f,
                                            aspect_identity);
}

static void aspect_fixture_dispose(AspectTransportFixture *fixture) {
    core_app_net_transport_free(fixture->transport);
    fixture->transport = NULL;
    if (fixture->trace) fclose(fixture->trace);
    fixture->trace = NULL;
    (void)remove(fixture->port_file);
}

static void aspect_fixture_tick_at_generation(AspectTransportFixture *fixture, u64 generation) {
    const CoreAppSnapshotEntity entities[2] = {
        {7u, 3u, 1.5f, -2.0f, 3.25f, 11u},
        {8u, 4u, -4.0f, 5.5f, 6.0f, 22u},
    };
    fixture->tick++;
    fixture->hooks.tick(fixture->hooks.user, fixture->tick, generation, entities, 2u, 0u);
}

static void aspect_fixture_tick(AspectTransportFixture *fixture) {
    aspect_fixture_tick_at_generation(fixture, 9u);
}

static bool aspect_fixture_open(AspectTransportFixture *fixture, BreakConnectionKey key) {
    if (!break_net_reactor_enqueue_opened_for_test(fixture->reactor, key)) return false;
    aspect_fixture_tick(fixture);
    CoreAppNetAspectTestView view;
    return core_app_net_transport_aspect_for_test(fixture->transport, &view) &&
           view.open_count == 1u;
}

static bool aspect_queue_packet(AspectTransportFixture *fixture, BreakConnectionKey key,
                                u64 delta_id, usize fragment_size, bool first_only,
                                bool wrong_identity) {
    CoreAppNetAspectTestView view;
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    u8 packet[2048];
    usize packet_size = 0u;
    bool handled = true;
    if (!core_app_net_transport_aspect_for_test(fixture->transport, &view) || !view.created)
        return false;
    if (break_aspect_encode_with_epoch(
            view.authoritative, view.objects[0],
            break_aspect_active_mask(view.authoritative, view.objects[0]),
            BREAK_ASPECT_BASELINE, 1u, packet, sizeof(packet), &packet_size) != BREAK_RUNTIME_OK) {
        return false;
    }
    if (wrong_identity) {
        if (packet_size < 28u || memcmp(packet, "BRA2", 4u) != 0) return false;
        packet[20] ^= 1u;
    }
    if (break_replication_fragment_payload(
            delta_id, break_aspect_schema_hash(view.authoritative), packet, packet_size,
            fragment_size, &fragments, &fragment_count) != BREAK_REPLICATION_FRAGMENT_OK) {
        return false;
    }
    for (usize i = 0u; i < fragment_count; ++i) {
        u8 wire[BREAK_REPLICATION_WIRE_HEADER_SIZE + 2048u];
        usize wire_size = 0u;
        BreakNetOwnedMessage message;
        memset(&message, 0, sizeof(message));
        if (break_replication_wire_encode(&fragments[i], wire, sizeof(wire), &wire_size) !=
            BREAK_REPLICATION_FRAGMENT_OK) {
            handled = false;
            break;
        }
        message.message_id = BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT;
        message.protocol_version = BREAK_REPLICATION_WIRE_VERSION;
        message.sequence = (u32)delta_id;
        message.data = wire;
        message.size = wire_size;
        if (!break_replication_session_handle_message(
                key, &message, break_aspect_session_bridge(view.session))) {
            handled = false;
            break;
        }
        if (first_only) break;
    }
    break_replication_fragments_free(fragments, fragment_count);
    return handled;
}

TEST(noncombat_authenticated_connection_remains_live) {
    AspectTransportFixture fixture;
    ASSERT_TRUE(aspect_fixture_start(&fixture, "core_app_noncombat_auth.port", true));
    const BreakConnectionKey key = 0x7311u;
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, key));
    aspect_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_authenticate_for_test(fixture.transport, key));
    aspect_fixture_tick(&fixture);
    int slot = core_app_net_transport_world_slot_for_test(fixture.transport, key);
    ASSERT_TRUE(slot >= 0);
    CoreAppNetConnectionTestView connection;
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.transport, (u32)slot,
                                                           &connection));
    ASSERT_TRUE(connection.authenticated);
    ASSERT_EQ(connection.session_state, BREAK_SESSION_AUTHENTICATED);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(prediction_context_hooks_are_default_off) {
    AspectTransportFixture fixture;
    ASSERT_TRUE(aspect_fixture_start(&fixture, "core_app_prediction_context_off.port", false));
    ASSERT_TRUE(fixture.hooks.prediction_context == NULL);
    ASSERT_TRUE(fixture.hooks.prediction_context_unbind == NULL);
    ASSERT_TRUE(fixture.hooks.character_prediction == NULL);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(level_user_prediction_context_uses_real_physics_and_reactor) {
    AspectTransportFixture fixture;
    ASSERT_TRUE(level_users_start(&fixture, "core_app_prediction_context.port"));
    ASSERT_TRUE(fixture.hooks.prediction_context != NULL);
    ASSERT_TRUE(fixture.hooks.prediction_context_unbind != NULL);
    PhysicsWorld *physics = physics_world_create(2u);
    ASSERT_NOT_NULL(physics);
    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create(physics, vec3(0,-1,0), vec3(16,1,16), 0.0f, true, 0u)));
    const BreakConnectionKey key = 0x73c1u;
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, key));
    aspect_fixture_tick(&fixture);
    CoreAppNetAspectTestView view;
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_FALSE(view.enabled);
    ASSERT_EQ(view.open_count, 0u);
    ASSERT_TRUE(core_app_net_transport_prediction_open_for_test(fixture.transport, key));
    ASSERT_TRUE(core_app_net_transport_authenticate_for_test(fixture.transport, key));
    aspect_fixture_tick(&fixture);
    usize before = break_net_reactor_outbound_count(fixture.reactor);
    fixture.hooks.prediction_context(fixture.hooks.user, fixture.tick, 9u, physics);
    CoreAppPredictionContextDriverStats stats;
    ASSERT_TRUE(core_app_net_transport_prediction_context_stats_for_test(fixture.transport,
                                                                         &stats));
    ASSERT_EQ(stats.published, 1u);
    ASSERT_EQ(stats.sent, 1u);
    ASSERT_EQ(stats.send_failed, 0u);
    ASSERT_EQ(stats.rejected, 0u);
    ASSERT_EQ(stats.pending, 0u);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), before + 1u);
    ASSERT_TRUE(physics_body_handle_is_valid(
        physics_body_create(physics, vec3(2.5f,1,1.5f), vec3(1.5f,1,0.5f),
                            0.0f, true, 0u)));
    fixture.hooks.prediction_context(fixture.hooks.user, fixture.tick, 9u, physics);
    ASSERT_TRUE(core_app_net_transport_prediction_context_stats_for_test(fixture.transport,
                                                                         &stats));
    ASSERT_EQ(stats.published, 2u);
    ASSERT_EQ(stats.sent, 2u);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), before + 2u);
    fixture.hooks.prediction_context_unbind(fixture.hooks.user, 9u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
    physics_world_destroy(physics);
}

TEST(combat_configuration_requires_aspect_replication) {
    CoreAppNetTransportConfig config;
    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = "c";
    config.tls_key = "k";
    config.psk_env = k_psk_env;
    config.port_file = "p";
    config.combat = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.aspect_replication = true;
    CoreAppNetTransport *transport = core_app_net_transport_create(&config);
    ASSERT_NOT_NULL(transport);
    core_app_net_transport_free(transport);
}

TEST(aspect_identity_configuration_requires_aspect_replication) {
    CoreAppNetTransportConfig config;
    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = "c";
    config.tls_key = "k";
    config.psk_env = k_psk_env;
    config.port_file = "p";
    config.aspect_identity = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.aspect_replication = true;
    CoreAppNetTransport *transport = core_app_net_transport_create(&config);
    ASSERT_NOT_NULL(transport);
    core_app_net_transport_free(transport);
}

TEST(combat_projectile_configuration_requires_combat) {
    CoreAppNetTransportConfig config;
    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = "c";
    config.tls_key = "k";
    config.psk_env = k_psk_env;
    config.port_file = "p";
    config.combat_projectile = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.combat = true;
    config.aspect_replication = true;
    CoreAppNetTransport *transport = core_app_net_transport_create(&config);
    ASSERT_NOT_NULL(transport);
    core_app_net_transport_free(transport);
}

TEST(combat_projectile_damage_drop_fields_append_to_net_transport_config) {
    ASSERT_EQ(offsetof(CoreAppNetTransportConfig, projectile_damage_drop_per_meter),
              offsetof(CoreAppNetTransportConfig, identity_directory_port) +
                  sizeof(((CoreAppNetTransportConfig *)0)->identity_directory_port));
    ASSERT_EQ(offsetof(CoreAppNetTransportConfig, projectile_damage_drop_min_distance),
              offsetof(CoreAppNetTransportConfig, projectile_damage_drop_per_meter) +
                  sizeof(((CoreAppNetTransportConfig *)0)->projectile_damage_drop_per_meter));
}

TEST(combat_weapon_spread_configuration_requires_combat_and_spread) {
    CoreAppNetTransportConfig config;
    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = "c";
    config.tls_key = "k";
    config.psk_env = k_psk_env;
    config.port_file = "p";
    config.combat_weapon_spread = true;
    CoreAppNetTransport *transport = core_app_net_transport_create(&config);
    core_app_net_transport_free(transport);
    ASSERT_TRUE(transport == NULL);
    config.combat_weapon_spread = false;
    config.combat_spread_seed = 7u;
    config.combat = true;
    config.aspect_replication = true;
    transport = core_app_net_transport_create(&config);
    core_app_net_transport_free(transport);
    ASSERT_TRUE(transport == NULL);
    config.combat_weapon_spread = true;
    transport = core_app_net_transport_create(&config);
    ASSERT_NOT_NULL(transport);
    core_app_net_transport_free(transport);
}

TEST(combat_projectile_damage_drop_configuration) {
    CoreAppNetTransportConfig config;
    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = "c";
    config.tls_key = "k";
    config.psk_env = k_psk_env;
    config.port_file = "p";
    config.projectile_damage_drop_per_meter = 1.0f;
    CoreAppNetTransport *transport = core_app_net_transport_create(&config);
    core_app_net_transport_free(transport);
    ASSERT_TRUE(transport == NULL);
    config.combat_projectile = true;
    transport = core_app_net_transport_create(&config);
    core_app_net_transport_free(transport);
    ASSERT_TRUE(transport == NULL);
    config.combat = true;
    transport = core_app_net_transport_create(&config);
    core_app_net_transport_free(transport);
    ASSERT_TRUE(transport == NULL);
    config.aspect_replication = true;
    config.projectile_damage_drop_per_meter = NAN;
    transport = core_app_net_transport_create(&config);
    core_app_net_transport_free(transport);
    ASSERT_TRUE(transport == NULL);
    config.projectile_damage_drop_per_meter = 1.0f;
    config.projectile_damage_drop_min_distance = INFINITY;
    transport = core_app_net_transport_create(&config);
    core_app_net_transport_free(transport);
    ASSERT_TRUE(transport == NULL);
    config.projectile_damage_drop_min_distance = 1.0e30f;
    transport = core_app_net_transport_create(&config);
    core_app_net_transport_free(transport);
    ASSERT_TRUE(transport == NULL);
    config.projectile_damage_drop_min_distance = -4.0f;
    transport = core_app_net_transport_create(&config);
    ASSERT_NOT_NULL(transport);
    core_app_net_transport_free(transport);
}

TEST(combat_projectile_damage_drop_reaches_weapon) {
    AspectTransportFixture fixture;
    ASSERT_TRUE(aspect_fixture_start_projectile_drop(
        &fixture, "core_app_combat_projectile_drop.port", 1000.0f, 0.0f));
    CoreAppNetAspectTestView view;
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    World *world = world_create();
    ASSERT_NOT_NULL(world);
    world_register_component(world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    BreakKernel *kernel = break_kernel_create(world, NULL);
    PhysicsWorld *physics = physics_world_create(8u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_NOT_NULL(physics);
    ComponentType position_component = BREAK_KERNEL_POSITION_COMPONENT;
    BreakKernelClassDesc actor_class = {"pawn", &position_component, 1u, NULL};
    u32 class_id = 0u;
    ASSERT_EQ(break_kernel_register_class(kernel, &actor_class, &class_id), BREAK_KERNEL_OK);
    BreakKernelSpawn spawn = {0};
    spawn.class_id = class_id;
    Entity user = ENTITY_NULL;
    Entity chaser = ENTITY_NULL;
    ASSERT_EQ(break_kernel_spawn(kernel, &spawn, &user), BREAK_KERNEL_OK);
    spawn.position = vec3(0.0f, 0.0f, 3.0f);
    ASSERT_EQ(break_kernel_spawn(kernel, &spawn, &chaser), BREAK_KERNEL_OK);
    CoreAppCombatBinding binding = {
        .actors = kernel, .physics = physics, .user = user, .chaser = chaser,
        .level_generation = 9u
    };
    ASSERT_TRUE(fixture.hooks.combat_bind(fixture.hooks.user, &binding));
    const BreakConnectionKey key = 0x740bu;
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, key));
    aspect_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_authenticate_for_test(fixture.transport, key));
    aspect_fixture_tick(&fixture);
    BreakCombatFireRequest request;
    memset(&request, 0, sizeof(request));
    request.sequence = 1u;
    request.level_generation = 9u;
    request.view_tick = 1u;
    request.direction = vec3(0.0f, 0.0f, 1.0f);
    request.max_distance = 100.0f;
    u8 bytes[BREAK_COMBAT_FIRE_BYTES];
    ASSERT_EQ(break_combat_fire_encode(&request, bytes, sizeof(bytes)), BREAK_COMBAT_WIRE_OK);
    ASSERT_TRUE(break_net_reactor_enqueue_message_for_test(
        fixture.reactor, key, BREAK_NET_MESSAGE_ID_COMBAT_FIRE, 1u, bytes, sizeof(bytes)));
    aspect_fixture_tick(&fixture);
    i32 health = -1;
    ASSERT_EQ(break_aspect_get_i32(view.authoritative, view.objects[1], 7u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 100);
    aspect_fixture_tick(&fixture);
    ASSERT_EQ(break_aspect_get_i32(view.authoritative, view.objects[1], 7u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 100);
    aspect_fixture_tick(&fixture);
    ASSERT_EQ(break_aspect_get_i32(view.authoritative, view.objects[1], 7u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
    physics_world_destroy(physics);
    break_kernel_destroy(kernel);
    world_destroy(world);
    ASSERT_EQ(health, 95);
}

TEST(combat_transport_authenticates_one_actor_and_emits_real_events) {
    AspectTransportFixture fixture;
    ASSERT_TRUE(aspect_fixture_start_mode(&fixture, "core_app_combat_transport.port", true, true));
    CoreAppNetAspectTestView view;
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    i32 health = -1;
    ASSERT_EQ(break_aspect_get_i32(view.authoritative, view.objects[1], 7u, &health),
              BREAK_RUNTIME_FAILED);
    World *world = world_create();
    ASSERT_NOT_NULL(world);
    world_register_component(world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    BreakKernel *kernel = break_kernel_create(world, NULL);
    PhysicsWorld *physics = physics_world_create(8u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_NOT_NULL(physics);
    ComponentType position_component = BREAK_KERNEL_POSITION_COMPONENT;
    BreakKernelClassDesc actor_class = {"pawn", &position_component, 1u, NULL};
    u32 class_id = 0u;
    ASSERT_EQ(break_kernel_register_class(kernel, &actor_class, &class_id), BREAK_KERNEL_OK);
    BreakKernelSpawn spawn = {0};
    spawn.class_id = class_id;
    Entity user = ENTITY_NULL;
    Entity chaser = ENTITY_NULL;
    ASSERT_EQ(break_kernel_spawn(kernel, &spawn, &user), BREAK_KERNEL_OK);
    spawn.position = vec3(0.0f, 0.0f, 3.0f);
    ASSERT_EQ(break_kernel_spawn(kernel, &spawn, &chaser), BREAK_KERNEL_OK);
    CoreAppCombatBinding binding = {
        .actors = kernel, .physics = physics, .user = user, .chaser = chaser,
        .level_generation = 9u
    };
    ASSERT_TRUE(fixture.hooks.combat_bind(fixture.hooks.user, &binding));
    ASSERT_EQ(break_aspect_get_i32(view.authoritative, view.objects[1], 7u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 100);
    const BreakConnectionKey first = 0x7409u;
    const BreakConnectionKey second = 0x740au;
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, first));
    aspect_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_authenticate_for_test(fixture.transport, first));
    aspect_fixture_tick(&fixture);
    BreakCombatFireRequest request;
    memset(&request, 0, sizeof(request));
    request.sequence = 1u;
    request.level_generation = 9u;
    request.view_tick = 1u;
    request.direction = vec3(0.0f, 0.0f, 1.0f);
    request.max_distance = 100.0f;
    u8 bytes[BREAK_COMBAT_FIRE_BYTES];
    ASSERT_EQ(break_combat_fire_encode(&request, bytes, sizeof(bytes)), BREAK_COMBAT_WIRE_OK);
    ASSERT_TRUE(break_net_reactor_enqueue_message_for_test(
        fixture.reactor, first, BREAK_NET_MESSAGE_ID_COMBAT_FIRE, 1u, bytes, sizeof(bytes)));
    aspect_fixture_tick(&fixture);
    ASSERT_EQ(break_aspect_get_i32(view.authoritative, view.objects[1], 7u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 93);
    u32 shots = 0u;
    u32 damages = 0u;
    BreakNetOwnedMessage outbound;
    BreakConnectionKey recipient = 0u;
    while (break_net_reactor_poll_outbound_for_test(fixture.reactor, &recipient, &outbound) ==
           BREAK_NET_EVENT_OK) {
        if (outbound.message_id == BREAK_NET_MESSAGE_ID_COMBAT_EVENT) {
            BreakCombatEvent event;
            ASSERT_EQ(break_combat_event_decode((const u8 *)outbound.data, outbound.size, &event),
                      BREAK_COMBAT_WIRE_OK);
            ASSERT_EQ(event.source, break_aspect_aoi_id(view.objects[0]));
            if (event.kind == BREAK_COMBAT_EVENT_SHOT) shots++;
            if (event.kind == BREAK_COMBAT_EVENT_DAMAGE) {
                damages++;
                ASSERT_EQ(event.health, 93);
                ASSERT_EQ(event.target, break_aspect_aoi_id(view.objects[1]));
            }
        }
        break_net_message_release(&outbound);
    }
    ASSERT_EQ(shots, 1u);
    ASSERT_EQ(damages, 1u);
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, second));
    aspect_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_authenticate_for_test(fixture.transport, second));
    aspect_fixture_tick(&fixture);
    int second_slot = core_app_net_transport_world_slot_for_test(fixture.transport, second);
    ASSERT_TRUE(second_slot >= 0);
    CoreAppNetConnectionTestView second_view;
    ASSERT_TRUE(core_app_net_transport_connection_for_test(
        fixture.transport, (u32)second_slot, &second_view));
    ASSERT_EQ(second_view.session_state, BREAK_SESSION_AUTHENTICATED);
    ASSERT_EQ(break_aspect_get_i32(view.authoritative, view.objects[1], 7u, &health),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(health, 93);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_aspect_stats"));
    ASSERT_TRUE(trace_contains(fixture.trace,
        "event=network_combat_stats accepted=1 rejected=0 duplicates=0 events_sent=2"
        " send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0"));
    aspect_fixture_dispose(&fixture);
    physics_world_destroy(physics);
    break_kernel_destroy(kernel);
    world_destroy(world);
}

TEST(combat_projectile_launch_trace_is_incremental_across_levels) {
    AspectTransportFixture fixture;
    ASSERT_TRUE(aspect_fixture_start_combat_mode(
        &fixture, "core_app_combat_launch_levels.port", true, true, true, 0.0f, 0.0f, false));
    World *world = world_create();
    ASSERT_NOT_NULL(world);
    world_register_component(world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    BreakKernel *kernel = break_kernel_create(world, NULL);
    PhysicsWorld *physics = physics_world_create(8u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_NOT_NULL(physics);
    ComponentType position_component = BREAK_KERNEL_POSITION_COMPONENT;
    BreakKernelClassDesc actor_class = {"pawn", &position_component, 1u, NULL};
    u32 class_id = 0u;
    ASSERT_EQ(break_kernel_register_class(kernel, &actor_class, &class_id), BREAK_KERNEL_OK);
    BreakKernelSpawn spawn = {0};
    spawn.class_id = class_id;
    Entity user = ENTITY_NULL;
    Entity chaser = ENTITY_NULL;
    ASSERT_EQ(break_kernel_spawn(kernel, &spawn, &user), BREAK_KERNEL_OK);
    spawn.position = vec3(0.0f, 0.0f, 3.0f);
    ASSERT_EQ(break_kernel_spawn(kernel, &spawn, &chaser), BREAK_KERNEL_OK);
    CoreAppCombatBinding binding = {
        .actors = kernel, .physics = physics, .user = user, .chaser = chaser,
        .level_generation = 9u
    };
    ASSERT_TRUE(fixture.hooks.combat_bind(fixture.hooks.user, &binding));
    const BreakConnectionKey key = 0x740bu;
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, key));
    aspect_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_authenticate_for_test(fixture.transport, key));
    aspect_fixture_tick(&fixture);
    BreakCombatFireRequest request;
    memset(&request, 0, sizeof(request));
    request.sequence = 1u;
    request.level_generation = 9u;
    request.view_tick = 3u;
    request.direction = vec3(0.0f, 0.0f, 1.0f);
    request.max_distance = 100.0f;
    u8 bytes[BREAK_COMBAT_FIRE_BYTES];
    ASSERT_EQ(break_combat_fire_encode(&request, bytes, sizeof(bytes)), BREAK_COMBAT_WIRE_OK);
    ASSERT_TRUE(break_net_reactor_enqueue_message_for_test(
        fixture.reactor, key, BREAK_NET_MESSAGE_ID_COMBAT_FIRE, 1u, bytes, sizeof(bytes)));
    aspect_fixture_tick(&fixture);
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_projectile_launch tick=3 count=1\n"));
    fixture.hooks.combat_unbind(fixture.hooks.user, 9u);
    aspect_fixture_tick(&fixture);
    ASSERT_FALSE(trace_contains(fixture.trace, "event=network_projectile_launch tick=4 count=1\n"));
    break_kernel_destroy(kernel);
    world_destroy(world);
    world = world_create();
    ASSERT_NOT_NULL(world);
    world_register_component(world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    kernel = break_kernel_create(world, NULL);
    ASSERT_NOT_NULL(kernel);
    ASSERT_EQ(break_kernel_register_class(kernel, &actor_class, &class_id), BREAK_KERNEL_OK);
    spawn.position = vec3(0.0f, 0.0f, 0.0f);
    ASSERT_EQ(break_kernel_spawn(kernel, &spawn, &user), BREAK_KERNEL_OK);
    spawn.position = vec3(0.0f, 0.0f, 3.0f);
    ASSERT_EQ(break_kernel_spawn(kernel, &spawn, &chaser), BREAK_KERNEL_OK);
    binding.actors = kernel;
    binding.user = user;
    binding.chaser = chaser;
    binding.level_generation = 10u;
    ASSERT_TRUE(fixture.hooks.combat_bind(fixture.hooks.user, &binding));
    aspect_fixture_tick_at_generation(&fixture, 10u);
    ASSERT_FALSE(trace_contains(fixture.trace, "event=network_projectile_launch tick=5 count=1\n"));
    request.sequence = 2u;
    request.level_generation = 10u;
    request.view_tick = 6u;
    ASSERT_EQ(break_combat_fire_encode(&request, bytes, sizeof(bytes)), BREAK_COMBAT_WIRE_OK);
    ASSERT_TRUE(break_net_reactor_enqueue_sequenced_message_for_test(
        fixture.reactor, key, BREAK_NET_MESSAGE_ID_COMBAT_FIRE, 1u, 1u, bytes, sizeof(bytes)));
    aspect_fixture_tick_at_generation(&fixture, 10u);
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_projectile_launch tick=6 count=2\n"));
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
    physics_world_destroy(physics);
    break_kernel_destroy(kernel);
    world_destroy(world);
}

TEST(aspect_transport_default_off_creates_no_state_or_trace) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    ASSERT_TRUE(aspect_fixture_start(&fixture, "core_app_aspect_default.port", false));
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_FALSE(view.enabled);
    ASSERT_FALSE(view.created);
    ASSERT_TRUE(view.authoritative == NULL);
    ASSERT_TRUE(view.inbound == NULL);
    ASSERT_TRUE(view.replication == NULL);
    ASSERT_TRUE(view.session == NULL);
    ASSERT_TRUE(view.spatial_index == NULL);
    ASSERT_EQ(view.open_count, 0u);
    ASSERT_EQ(view.scope_count, 0u);
    ASSERT_EQ(fixture.hooks.stop_admission(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.stop_producers(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.drain(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_stats"));
    ASSERT_FALSE(trace_contains(fixture.trace, "event=network_aspect_stats"));
    aspect_fixture_dispose(&fixture);
}

TEST(aspect_transport_open_copies_fixed_pod_objects) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    BreakAspectSessionStats stats;
    u32 unsigned_value = 0u;
    f32 float_value = 0.0f;
    ASSERT_TRUE(aspect_fixture_start(&fixture, "core_app_aspect_open.port", true));
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_TRUE(view.enabled);
    ASSERT_TRUE(view.created);
    ASSERT_NOT_NULL(view.authoritative);
    ASSERT_NOT_NULL(view.inbound);
    ASSERT_NOT_NULL(view.replication);
    ASSERT_NOT_NULL(view.session);
    ASSERT_NOT_NULL(view.spatial_index);
    ASSERT_EQ(view.objects[0].index, 1u);
    ASSERT_EQ(view.objects[0].generation, 1u);
    ASSERT_EQ(view.objects[1].index, 2u);
    ASSERT_EQ(view.objects[1].generation, 1u);
    for (u32 i = 0u; i < 2u; ++i) {
        ASSERT_EQ(break_aspect_object_identity(view.authoritative, view.objects[i]), 0u);
        ASSERT_EQ(break_aspect_object_identity(view.inbound, view.objects[i]), 0u);
    }
    ASSERT_NEQ(break_aspect_schema_hash(view.authoritative), 0u);
    ASSERT_EQ(break_aspect_schema_hash(view.authoritative),
              break_aspect_schema_hash(view.inbound));
    ASSERT_TRUE(aspect_fixture_open(&fixture, 0x1409u));
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    break_aspect_session_stats(view.session, &stats);
    ASSERT_EQ(stats.bridge.connections, 1u);
    ASSERT_EQ(break_aspect_replication_connection_count(view.replication), 1u);
    ASSERT_EQ(view.opened, 1u);
    ASSERT_EQ(view.closed, 0u);
    ASSERT_EQ(break_aspect_get_u32(view.authoritative, view.objects[0], 1u, &unsigned_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(unsigned_value, 7u);
    ASSERT_EQ(break_aspect_get_u32(view.authoritative, view.objects[0], 2u, &unsigned_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(unsigned_value, 3u);
    ASSERT_EQ(break_aspect_get_f32(view.authoritative, view.objects[0], 3u, &float_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(float_value, 1.5f);
    ASSERT_EQ(break_aspect_get_f32(view.authoritative, view.objects[1], 5u, &float_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(float_value, 6.0f);
    ASSERT_EQ(break_aspect_get_u32(view.authoritative, view.objects[1], 6u, &unsigned_value),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(unsigned_value, 22u);
    ASSERT_EQ(fixture.hooks.stop_admission(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.stop_producers(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.drain(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(aspect_transport_identity_binds_fixed_objects_and_preserves_atomic_inbound) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    BreakAspectSessionStats stats;
    ASSERT_TRUE(aspect_fixture_start_identity(&fixture,
        "core_app_aspect_identity.port", true));
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    for (u32 i = 0u; i < 2u; ++i) {
        ASSERT_EQ(break_aspect_object_identity(view.authoritative, view.objects[i]), i + 1u);
        ASSERT_EQ(break_aspect_object_identity(view.inbound, view.objects[i]), i + 1u);
    }
    ASSERT_TRUE(aspect_fixture_open(&fixture, 0x5411u));
    ASSERT_TRUE(aspect_queue_packet(&fixture, 0x5411u, 1u, 512u, false, true));
    aspect_fixture_tick(&fixture);
    break_aspect_session_stats(view.session, &stats);
    ASSERT_EQ(stats.applied_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(view.inbound, view.objects[0]), 0u);
    ASSERT_TRUE(aspect_queue_packet(&fixture, 0x5411u, 2u, 512u, false, false));
    aspect_fixture_tick(&fixture);
    break_aspect_session_stats(view.session, &stats);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.rejected_packets, 1u);
    ASSERT_EQ(break_aspect_object_record_epoch(view.inbound, view.objects[0]), 1u);
    ASSERT_EQ(fixture.hooks.stop_admission(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.stop_producers(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.drain(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(aspect_transport_tick_and_shutdown_drain_only_fill_diagnostic_store) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    BreakAspectSessionStats stats;
    u64 authoritative_revision;
    u32 index = 0u;
    ASSERT_TRUE(aspect_fixture_start(&fixture, "core_app_aspect_drain.port", true));
    ASSERT_TRUE(aspect_fixture_open(&fixture, 0x2409u));
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    authoritative_revision = break_aspect_object_revision(view.authoritative, view.objects[0]);
    ASSERT_TRUE(aspect_queue_packet(&fixture, 0x2409u, 1u, 512u, false, false));
    break_aspect_session_stats(view.session, &stats);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(stats.applied_packets, 0u);
    aspect_fixture_tick(&fixture);
    break_aspect_session_stats(view.session, &stats);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 1u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(break_aspect_get_u32(view.inbound, view.objects[0], 1u, &index),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(index, 7u);
    ASSERT_EQ(break_aspect_object_revision(view.authoritative, view.objects[0]),
              authoritative_revision);

    ASSERT_EQ(fixture.hooks.stop_admission(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.stop_producers(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(aspect_queue_packet(&fixture, 0x2409u, 2u, 512u, false, false));
    ASSERT_EQ(fixture.hooks.drain(fixture.hooks.user), BREAK_RUNTIME_OK);
    break_aspect_session_stats(view.session, &stats);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 2u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace,
        "event=network_aspect_stats opened=1 closed=1 applied=2 rejected=0 drained=2"
        " sent_fragments=0 queue_depth=0 dropped=0"));
    aspect_fixture_dispose(&fixture);
}

TEST(aspect_transport_tick_expires_partial_inbound) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    BreakAspectSessionStats stats;
    const struct timespec pause = {0, 60000000L};
    ASSERT_TRUE(aspect_fixture_start(&fixture, "core_app_aspect_tick.port", true));
    ASSERT_TRUE(aspect_fixture_open(&fixture, 0x3409u));
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_TRUE(aspect_queue_packet(&fixture, 0x3409u, 1u, 17u, true, false));
    break_aspect_session_stats(view.session, &stats);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_TRUE(stats.bridge.pending_bytes > 0u);
    nanosleep(&pause, NULL);
    aspect_fixture_tick(&fixture);
    break_aspect_session_stats(view.session, &stats);
    ASSERT_EQ(stats.bridge.expired_streams, 1u);
    ASSERT_EQ(stats.bridge.pending_bytes, 0u);
    ASSERT_EQ(fixture.hooks.stop_admission(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.stop_producers(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.drain(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(aspect_transport_sync_counts_sends_and_close_releases_connection) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    BreakAspectSessionStats stats;
    ASSERT_TRUE(aspect_fixture_start(&fixture, "core_app_aspect_sync.port", true));
    ASSERT_TRUE(aspect_fixture_open(&fixture, 0x4409u));
    ASSERT_EQ(core_app_net_transport_aspect_sync_for_test(fixture.transport, 0x4409u),
              BREAK_RUNTIME_OK);
    for (u32 i = 0u; i < 2u; ++i) {
        BreakConnectionKey outbound_key = 0u;
        BreakNetOwnedMessage outbound;
        BreakReplicationFragment decoded;
        ASSERT_EQ(break_net_reactor_poll_outbound_for_test(fixture.reactor, &outbound_key,
                                                           &outbound),
                  BREAK_NET_EVENT_OK);
        ASSERT_EQ(outbound_key, 0x4409u);
        ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT);
        ASSERT_EQ(outbound.protocol_version, BREAK_REPLICATION_WIRE_VERSION);
        ASSERT_EQ(break_replication_wire_decode(outbound.data, outbound.size, &decoded),
                  BREAK_REPLICATION_FRAGMENT_OK);
        ASSERT_EQ(decoded.fragment_count, 1u);
        ASSERT_TRUE(decoded.size > 4u);
        ASSERT_TRUE(memcmp(decoded.data, "BRA1", 4u) == 0);
        break_net_message_release(&outbound);
    }
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &(BreakConnectionKey){0u}, &(BreakNetOwnedMessage){0}),
              BREAK_NET_EVENT_EMPTY);
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_EQ(view.sent_fragments, 2u);
    ASSERT_EQ(view.scope_count, 2u);
    ASSERT_EQ(core_app_net_transport_aspect_sync_for_test(fixture.transport, 0x4409u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &(BreakConnectionKey){0u}, &(BreakNetOwnedMessage){0}),
              BREAK_NET_EVENT_EMPTY);
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_EQ(view.sent_fragments, 2u);

    ASSERT_EQ(fixture.hooks.stop_admission(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.stop_producers(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.drain(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    break_aspect_session_stats(view.session, &stats);
    ASSERT_EQ(stats.bridge.connections, 0u);
    ASSERT_EQ(break_aspect_replication_connection_count(view.replication), 0u);
    ASSERT_EQ(view.open_count, 0u);
    ASSERT_EQ(view.scope_count, 0u);
    ASSERT_EQ(view.closed, 1u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace,
        "event=network_aspect_stats opened=1 closed=1 applied=0 rejected=0 drained=0"
        " sent_fragments=2 queue_depth=0 dropped=0"));
    aspect_fixture_dispose(&fixture);
}

TEST(aspect_transport_level_advance_rebaselines_unchanged_values) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    BreakAspectStore *authoritative;
    BreakAspectStore *inbound;
    BreakOnlineHandle handles[2];
    u64 active_masks[2];
    u64 identities[2];
    u64 authority_revisions[2];
    ASSERT_TRUE(aspect_fixture_start(&fixture, "core_app_aspect_level.port", true));
    ASSERT_TRUE(aspect_fixture_open(&fixture, 0x7409u));
    ASSERT_EQ(core_app_net_transport_aspect_sync_for_test(fixture.transport, 0x7409u),
              BREAK_RUNTIME_OK);
    for (u32 i = 0u; i < 2u; ++i) {
        BreakConnectionKey outbound_key = 0u;
        BreakNetOwnedMessage outbound;
        BreakReplicationFragment decoded;
        ASSERT_EQ(break_net_reactor_poll_outbound_for_test(fixture.reactor, &outbound_key,
                                                           &outbound),
                  BREAK_NET_EVENT_OK);
        ASSERT_EQ(outbound_key, 0x7409u);
        ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT);
        ASSERT_EQ(outbound.protocol_version, BREAK_REPLICATION_WIRE_VERSION);
        ASSERT_EQ(break_replication_wire_decode(outbound.data, outbound.size, &decoded),
                  BREAK_REPLICATION_FRAGMENT_OK);
        ASSERT_EQ(decoded.fragment_count, 1u);
        ASSERT_TRUE(decoded.size > 4u);
        ASSERT_TRUE(memcmp(decoded.data, "BRA1", 4u) == 0);
        break_net_message_release(&outbound);
    }
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &(BreakConnectionKey){0u}, &(BreakNetOwnedMessage){0}),
              BREAK_NET_EVENT_EMPTY);
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_EQ(view.sent_fragments, 2u);
    authoritative = view.authoritative;
    inbound = view.inbound;
    for (u32 i = 0u; i < 2u; ++i) {
        handles[i] = view.objects[i];
        active_masks[i] = break_aspect_active_mask(view.authoritative, view.objects[i]);
        identities[i] = break_aspect_object_identity(view.authoritative, view.objects[i]);
        authority_revisions[i] = break_aspect_object_revision(view.authoritative, view.objects[i]);
    }
    ASSERT_EQ(core_app_net_transport_aspect_sync_for_test(fixture.transport, 0x7409u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &(BreakConnectionKey){0u}, &(BreakNetOwnedMessage){0}),
              BREAK_NET_EVENT_EMPTY);

    aspect_fixture_tick_at_generation(&fixture, 10u);
    ASSERT_EQ(core_app_net_transport_aspect_sync_for_test(fixture.transport, 0x7409u),
              BREAK_RUNTIME_OK);
    for (u32 i = 0u; i < 2u; ++i) {
        BreakConnectionKey outbound_key = 0u;
        BreakNetOwnedMessage outbound;
        BreakReplicationFragment decoded;
        ASSERT_EQ(break_net_reactor_poll_outbound_for_test(fixture.reactor, &outbound_key,
                                                           &outbound),
                  BREAK_NET_EVENT_OK);
        ASSERT_EQ(outbound_key, 0x7409u);
        ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT);
        ASSERT_EQ(outbound.protocol_version, BREAK_REPLICATION_WIRE_VERSION);
        ASSERT_EQ(break_replication_wire_decode(outbound.data, outbound.size, &decoded),
                  BREAK_REPLICATION_FRAGMENT_OK);
        ASSERT_EQ(decoded.fragment_count, 1u);
        ASSERT_TRUE(decoded.size > 4u);
        ASSERT_TRUE(memcmp(decoded.data, "BRA1", 4u) == 0);
        break_net_message_release(&outbound);
    }
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &(BreakConnectionKey){0u}, &(BreakNetOwnedMessage){0}),
              BREAK_NET_EVENT_EMPTY);
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_EQ(view.sent_fragments, 4u);
    ASSERT_TRUE(view.authoritative == authoritative);
    ASSERT_TRUE(view.inbound == inbound);
    for (u32 i = 0u; i < 2u; ++i) {
        ASSERT_EQ(view.objects[i].index, handles[i].index);
        ASSERT_EQ(view.objects[i].generation, handles[i].generation);
        ASSERT_EQ(break_aspect_active_mask(view.authoritative, view.objects[i]), active_masks[i]);
        ASSERT_EQ(break_aspect_object_identity(view.authoritative, view.objects[i]), identities[i]);
        ASSERT_EQ(break_aspect_object_revision(view.authoritative, view.objects[i]),
                  authority_revisions[i]);
    }
    ASSERT_EQ(core_app_net_transport_aspect_sync_for_test(fixture.transport, 0x7409u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &(BreakConnectionKey){0u}, &(BreakNetOwnedMessage){0}),
              BREAK_NET_EVENT_EMPTY);
    aspect_fixture_tick_at_generation(&fixture, 9u);
    ASSERT_EQ(core_app_net_transport_aspect_sync_for_test(fixture.transport, 0x7409u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &(BreakConnectionKey){0u}, &(BreakNetOwnedMessage){0}),
              BREAK_NET_EVENT_EMPTY);
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_EQ(view.sent_fragments, 4u);
    ASSERT_EQ(fixture.hooks.stop_admission(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.stop_producers(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.drain(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(aspect_transport_identity_sync_encodes_bra2) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    ASSERT_TRUE(aspect_fixture_start_identity(&fixture, "core_app_aspect_identity_sync.port", true));
    ASSERT_TRUE(aspect_fixture_open(&fixture, 0x6411u));
    ASSERT_EQ(core_app_net_transport_aspect_sync_for_test(fixture.transport, 0x6411u),
              BREAK_RUNTIME_OK);
    for (u32 i = 0u; i < 2u; ++i) {
        BreakConnectionKey outbound_key = 0u;
        BreakNetOwnedMessage outbound;
        BreakReplicationFragment decoded;
        ASSERT_EQ(break_net_reactor_poll_outbound_for_test(fixture.reactor, &outbound_key,
                                                           &outbound),
                  BREAK_NET_EVENT_OK);
        ASSERT_EQ(outbound_key, 0x6411u);
        ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT);
        ASSERT_EQ(outbound.protocol_version, BREAK_REPLICATION_WIRE_VERSION);
        ASSERT_EQ(break_replication_wire_decode(outbound.data, outbound.size, &decoded),
                  BREAK_REPLICATION_FRAGMENT_OK);
        ASSERT_EQ(decoded.fragment_count, 1u);
        ASSERT_TRUE(decoded.size > 4u);
        ASSERT_TRUE(memcmp(decoded.data, "BRA2", 4u) == 0);
        break_net_message_release(&outbound);
    }
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(
                  fixture.reactor, &(BreakConnectionKey){0u}, &(BreakNetOwnedMessage){0}),
              BREAK_NET_EVENT_EMPTY);
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_EQ(view.sent_fragments, 2u);
    ASSERT_EQ(fixture.hooks.stop_admission(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.stop_producers(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.drain(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

typedef struct AspectOutboundObservation {
    u32 welcomes;
    u32 snapshots;
    u32 fragments;
    u32 baselines;
    u32 full_baselines;
    u32 dirty;
    u64 last_snapshot_level;
    bool snapshot_seen;
    bool fragment_before_snapshot;
    bool malformed;
} AspectOutboundObservation;

static bool aspect_observation_varint(const u8 *data, usize size, usize *offset, u64 *value) {
    u64 result = 0u;
    for (u32 i = 0u; i < 10u; ++i) {
        u8 byte;
        if (*offset >= size) return false;
        byte = data[(*offset)++];
        if (i == 9u && byte > 1u) return false;
        result |= (u64)(byte & 0x7fu) << (i * 7u);
        if ((byte & 0x80u) == 0u) {
            *value = result;
            return true;
        }
    }
    return false;
}

static void aspect_observe_fragment(AspectOutboundObservation *observation,
                                    const BreakNetOwnedMessage *outbound) {
    BreakReplicationFragment decoded;
    usize offset;
    u64 epoch;
    u64 mask;
    u8 kind;
    observation->fragments++;
    if (!observation->snapshot_seen) observation->fragment_before_snapshot = true;
    if (break_replication_wire_decode(outbound->data, outbound->size, &decoded) !=
            BREAK_REPLICATION_FRAGMENT_OK ||
        decoded.fragment_count != 1u || decoded.fragment_index != 0u || decoded.size < 23u) {
        observation->malformed = true;
        return;
    }
    if (memcmp(decoded.data, "BRA1", 4u) == 0) {
        offset = 20u;
    } else if (memcmp(decoded.data, "BRA2", 4u) == 0 && decoded.size >= 31u) {
        offset = 28u;
    } else {
        observation->malformed = true;
        return;
    }
    if (!aspect_observation_varint(decoded.data, decoded.size, &offset, &epoch) ||
        offset >= decoded.size) {
        observation->malformed = true;
        return;
    }
    kind = decoded.data[offset++];
    if (!aspect_observation_varint(decoded.data, decoded.size, &offset, &mask)) {
        observation->malformed = true;
        return;
    }
    if (kind == BREAK_ASPECT_BASELINE) {
        observation->baselines++;
        if (mask == UINT64_C(0x3f)) observation->full_baselines++;
    } else if (kind == BREAK_ASPECT_DIRTY) {
        observation->dirty++;
    }
}

static void aspect_observe_outbound(AspectTransportFixture *fixture, BreakConnectionKey key,
                                    AspectOutboundObservation *observation,
                                    BreakConnectionKey other_key,
                                    AspectOutboundObservation *other_observation) {
    if (observation) memset(observation, 0, sizeof(*observation));
    if (other_observation) memset(other_observation, 0, sizeof(*other_observation));
    for (;;) {
        BreakConnectionKey outbound_key = 0u;
        BreakNetOwnedMessage outbound;
        AspectOutboundObservation *selected = NULL;
        if (break_net_reactor_poll_outbound_for_test(fixture->reactor, &outbound_key, &outbound) !=
            BREAK_NET_EVENT_OK) {
            break;
        }
        if (observation && outbound_key == key) selected = observation;
        if (other_observation && outbound_key == other_key) selected = other_observation;
        if (selected) {
            if (outbound.message_id == CORE_APP_SESSION_WELCOME_MESSAGE_ID) {
                selected->welcomes++;
            } else if (outbound.message_id == CORE_APP_SNAPSHOT_MESSAGE_ID) {
                CoreAppSnapshot snapshot;
                selected->snapshots++;
                selected->snapshot_seen = true;
                if (core_app_snapshot_decode(outbound.data, outbound.size, &snapshot) ==
                    CORE_APP_SNAPSHOT_OK) {
                    selected->last_snapshot_level = snapshot.level_generation;
                } else {
                    selected->malformed = true;
                }
            } else if (outbound.message_id == BREAK_NET_MESSAGE_ID_REPLICATION_FRAGMENT) {
                aspect_observe_fragment(selected, &outbound);
            }
        }
        break_net_message_release(&outbound);
    }
}

#define ASPECT_CASE_CHECK(condition) \
    do { \
        if (!(condition)) { \
            printf("  aspect fixture check failed: %s\n", #condition); \
            ok = false; \
            goto done; \
        } \
    } while (0)

static bool aspect_initial_snapshot_failure_case(const char *name, bool encode_failure) {
    AspectTransportFixture fixture;
    AspectOutboundObservation failed;
    AspectOutboundObservation recovered;
    AspectOutboundObservation opened;
    const BreakConnectionKey key = encode_failure ? 0x4511u : 0x4509u;
    usize queue_before = 0u;
    usize queue_after = 0u;
    bool ok = true;
    memset(&fixture, 0, sizeof(fixture));
    ASPECT_CASE_CHECK(aspect_fixture_start(&fixture, name, true));
    ASPECT_CASE_CHECK(aspect_fixture_open(&fixture, key));
    ASPECT_CASE_CHECK(core_app_net_transport_authenticate_for_test(fixture.transport, key));
    if (encode_failure) {
        core_app_net_transport_snapshot_fail_next_encode_for_test(fixture.transport);
    } else {
        core_app_net_transport_snapshot_overload_next_send_for_test(fixture.transport);
    }
    queue_before = break_net_reactor_outbound_count(fixture.reactor);
    aspect_fixture_tick(&fixture);
    queue_after = break_net_reactor_outbound_count(fixture.reactor);
    aspect_observe_outbound(&fixture, key, &failed, 0u, NULL);
    printf("  initial failure mode=%d queue=%zu->%zu welcome=%u snapshot=%u brfg=%u\n",
           encode_failure ? 1 : 0, queue_before, queue_after, failed.welcomes,
           failed.snapshots, failed.fragments);
    ASPECT_CASE_CHECK(failed.welcomes == 1u);
    ASPECT_CASE_CHECK(failed.snapshots == 0u);
    ASPECT_CASE_CHECK(failed.fragments == 0u);

    aspect_fixture_tick(&fixture);
    aspect_observe_outbound(&fixture, key, &recovered, 0u, NULL);
    printf("  initial recovery mode=%d snapshot=%u brfg=%u brfg_before_snapshot=%d\n",
           encode_failure ? 1 : 0, recovered.snapshots, recovered.fragments,
           recovered.fragment_before_snapshot ? 1 : 0);
    ASPECT_CASE_CHECK(recovered.snapshots == 1u);
    ASPECT_CASE_CHECK(!recovered.fragment_before_snapshot);
    ASPECT_CASE_CHECK(recovered.fragments == 0u);

    aspect_fixture_tick(&fixture);
    aspect_observe_outbound(&fixture, key, &opened, 0u, NULL);
    ASPECT_CASE_CHECK(opened.fragments == 2u);

done:
    if (fixture.reactor && !transport_fixture_destroy(&fixture)) ok = false;
    aspect_fixture_dispose(&fixture);
    return ok;
}

TEST(aspect_transport_initial_snapshot_overload_blocks_brfg_until_success) {
    ASSERT_TRUE(aspect_initial_snapshot_failure_case("core_app_aspect_initial_overload.port",
                                                     false));
}

TEST(aspect_transport_initial_snapshot_encode_failure_blocks_brfg_until_success) {
    ASSERT_TRUE(aspect_initial_snapshot_failure_case("core_app_aspect_initial_encode_failure.port",
                                                     true));
}

static bool aspect_second_welcome_case(void) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    AspectOutboundObservation first;
    AspectOutboundObservation second;
    const BreakConnectionKey first_key = 0x4521u;
    const BreakConnectionKey second_key = 0x4522u;
    u64 fragments_before = 0u;
    bool ok = true;
    memset(&fixture, 0, sizeof(fixture));
    ASPECT_CASE_CHECK(aspect_fixture_start(&fixture, "core_app_aspect_second_welcome.port", true));
    ASPECT_CASE_CHECK(aspect_fixture_open(&fixture, first_key));
    ASPECT_CASE_CHECK(core_app_net_transport_authenticate_for_test(fixture.transport, first_key));
    aspect_fixture_tick(&fixture);
    aspect_observe_outbound(&fixture, first_key, &first, 0u, NULL);
    ASPECT_CASE_CHECK(first.welcomes == 1u);
    ASPECT_CASE_CHECK(first.snapshots == 1u);
    ASPECT_CASE_CHECK(first.fragments == 0u);
    aspect_fixture_tick(&fixture);
    aspect_observe_outbound(&fixture, first_key, &first, 0u, NULL);
    ASPECT_CASE_CHECK(first.fragments == 2u);

    ASPECT_CASE_CHECK(break_net_reactor_enqueue_opened_for_test(fixture.reactor, second_key));
    aspect_fixture_tick(&fixture);
    aspect_observe_outbound(&fixture, first_key, &first, second_key, &second);
    ASPECT_CASE_CHECK(core_app_net_transport_authenticate_for_test(fixture.transport, second_key));
    ASPECT_CASE_CHECK(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    fragments_before = view.sent_fragments;
    ASPECT_CASE_CHECK(break_aspect_set_u32(view.authoritative, view.objects[0], 1u, 99u) ==
                      BREAK_RUNTIME_OK);

    aspect_fixture_tick(&fixture);
    aspect_observe_outbound(&fixture, first_key, &first, second_key, &second);
    printf("  second welcome first_brfg=%u second_brfg=%u second_welcome=%u\n",
           first.fragments, second.fragments, second.welcomes);
    ASPECT_CASE_CHECK(second.welcomes == 1u);
    ASPECT_CASE_CHECK(second.snapshots == 1u);
    ASPECT_CASE_CHECK(first.fragments == 1u);
    ASPECT_CASE_CHECK(second.fragments == 0u);
    ASPECT_CASE_CHECK(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASPECT_CASE_CHECK(view.sent_fragments == fragments_before + 1u);

    aspect_fixture_tick(&fixture);
    aspect_observe_outbound(&fixture, first_key, &first, second_key, &second);
    ASPECT_CASE_CHECK(second.fragments == 2u);

done:
    if (fixture.reactor && !transport_fixture_destroy(&fixture)) ok = false;
    aspect_fixture_dispose(&fixture);
    return ok;
}

TEST(aspect_transport_second_welcome_does_not_delay_established_peer) {
    ASSERT_TRUE(aspect_second_welcome_case());
}

static bool aspect_established_baseline(AspectTransportFixture *fixture, const char *name,
                                        BreakConnectionKey key) {
    AspectOutboundObservation welcomed;
    AspectOutboundObservation initial;
    if (!aspect_fixture_start(fixture, name, true) || !aspect_fixture_open(fixture, key) ||
        !core_app_net_transport_authenticate_for_test(fixture->transport, key)) {
        return false;
    }
    aspect_fixture_tick(fixture);
    aspect_observe_outbound(fixture, key, &welcomed, 0u, NULL);
    if (welcomed.welcomes != 1u || welcomed.snapshots != 1u || welcomed.fragments != 0u ||
        welcomed.malformed) {
        return false;
    }
    aspect_fixture_tick(fixture);
    aspect_observe_outbound(fixture, key, &initial, 0u, NULL);
    return initial.snapshots == 1u && initial.last_snapshot_level == 9u &&
           initial.fragments == 2u && initial.full_baselines == 2u && initial.dirty == 0u &&
           !initial.malformed;
}

static bool aspect_level_order_case(void) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    AspectOutboundObservation changed;
    AspectOutboundObservation quiet;
    const BreakConnectionKey key = 0x4531u;
    bool ok = true;
    memset(&fixture, 0, sizeof(fixture));
    ASPECT_CASE_CHECK(aspect_established_baseline(
        &fixture, "core_app_aspect_level_csnp_order.port", key));
    ASPECT_CASE_CHECK(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASPECT_CASE_CHECK(view.level_baselines == 0u);

    aspect_fixture_tick_at_generation(&fixture, 10u);
    aspect_observe_outbound(&fixture, key, &changed, 0u, NULL);
    printf("  level change snapshot=%u level=%llu full=%u dirty=%u before=%d\n",
           changed.snapshots, (unsigned long long)changed.last_snapshot_level,
           changed.full_baselines, changed.dirty, changed.fragment_before_snapshot ? 1 : 0);
    ASPECT_CASE_CHECK(changed.snapshots == 1u);
    ASPECT_CASE_CHECK(changed.last_snapshot_level == 10u);
    ASPECT_CASE_CHECK(changed.fragments == 2u);
    ASPECT_CASE_CHECK(changed.baselines == 2u);
    ASPECT_CASE_CHECK(changed.full_baselines == 2u);
    ASPECT_CASE_CHECK(changed.dirty == 0u);
    ASPECT_CASE_CHECK(!changed.malformed);
    ASPECT_CASE_CHECK(!changed.fragment_before_snapshot);
    ASPECT_CASE_CHECK(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASPECT_CASE_CHECK(view.level_baselines == 1u);
    ASPECT_CASE_CHECK(view.synced_levels[0] == 10u);
    ASPECT_CASE_CHECK(view.csnp_levels[0] == 10u);

    aspect_fixture_tick_at_generation(&fixture, 10u);
    aspect_observe_outbound(&fixture, key, &quiet, 0u, NULL);
    ASPECT_CASE_CHECK(quiet.snapshots == 1u);
    ASPECT_CASE_CHECK(quiet.fragments == 0u);
    ASPECT_CASE_CHECK(quiet.dirty == 0u);
    ASPECT_CASE_CHECK(!quiet.malformed);
    ASPECT_CASE_CHECK(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASPECT_CASE_CHECK(view.level_baselines == 1u);

done:
    if (fixture.reactor && !transport_fixture_destroy(&fixture)) ok = false;
    aspect_fixture_dispose(&fixture);
    return ok;
}

TEST(aspect_transport_level_csnp_precedes_full_baseline_without_dirty) {
    ASSERT_TRUE(aspect_level_order_case());
}

static bool aspect_level_snapshot_failure_case(const char *name, BreakConnectionKey key,
                                               bool encode_failure) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    AspectOutboundObservation failed;
    AspectOutboundObservation recovered;
    AspectOutboundObservation quiet;
    bool ok = true;
    memset(&fixture, 0, sizeof(fixture));
    ASPECT_CASE_CHECK(aspect_established_baseline(&fixture, name, key));
    if (encode_failure) {
        core_app_net_transport_snapshot_fail_next_encode_for_test(fixture.transport);
    } else {
        core_app_net_transport_snapshot_overload_next_send_for_test(fixture.transport);
    }

    aspect_fixture_tick_at_generation(&fixture, 10u);
    aspect_observe_outbound(&fixture, key, &failed, 0u, NULL);
    printf("  level failure mode=%d snapshot=%u full=%u before=%d\n",
           encode_failure ? 1 : 0, failed.snapshots, failed.full_baselines,
           failed.fragment_before_snapshot ? 1 : 0);
    ASPECT_CASE_CHECK(failed.snapshots == 0u);
    ASPECT_CASE_CHECK(failed.fragments == 0u);
    ASPECT_CASE_CHECK(failed.dirty == 0u);
    ASPECT_CASE_CHECK(!failed.malformed);
    ASPECT_CASE_CHECK(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASPECT_CASE_CHECK(view.level_baselines == 0u);
    ASPECT_CASE_CHECK(view.synced_levels[0] == 9u);
    ASPECT_CASE_CHECK(view.csnp_levels[0] == 9u);

    aspect_fixture_tick_at_generation(&fixture, 10u);
    aspect_observe_outbound(&fixture, key, &recovered, 0u, NULL);
    printf("  level recovery mode=%d snapshot=%u full=%u dirty=%u before=%d\n",
           encode_failure ? 1 : 0, recovered.snapshots, recovered.full_baselines,
           recovered.dirty, recovered.fragment_before_snapshot ? 1 : 0);
    ASPECT_CASE_CHECK(recovered.snapshots == 1u);
    ASPECT_CASE_CHECK(recovered.last_snapshot_level == 10u);
    ASPECT_CASE_CHECK(recovered.fragments == 2u);
    ASPECT_CASE_CHECK(recovered.full_baselines == 2u);
    ASPECT_CASE_CHECK(recovered.dirty == 0u);
    ASPECT_CASE_CHECK(!recovered.malformed);
    ASPECT_CASE_CHECK(!recovered.fragment_before_snapshot);
    ASPECT_CASE_CHECK(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASPECT_CASE_CHECK(view.level_baselines == 1u);
    ASPECT_CASE_CHECK(view.synced_levels[0] == 10u);
    ASPECT_CASE_CHECK(view.csnp_levels[0] == 10u);

    aspect_fixture_tick_at_generation(&fixture, 10u);
    aspect_observe_outbound(&fixture, key, &quiet, 0u, NULL);
    ASPECT_CASE_CHECK(quiet.snapshots == 1u);
    ASPECT_CASE_CHECK(quiet.fragments == 0u);
    ASPECT_CASE_CHECK(quiet.dirty == 0u);
    ASPECT_CASE_CHECK(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASPECT_CASE_CHECK(view.level_baselines == 1u);

done:
    if (fixture.reactor && !transport_fixture_destroy(&fixture)) ok = false;
    aspect_fixture_dispose(&fixture);
    return ok;
}

TEST(aspect_transport_level_snapshot_encode_failure_delays_full_baseline) {
    ASSERT_TRUE(aspect_level_snapshot_failure_case(
        "core_app_aspect_level_encode_failure.port", 0x4541u, true));
}

TEST(aspect_transport_level_snapshot_overload_delays_full_baseline) {
    ASSERT_TRUE(aspect_level_snapshot_failure_case(
        "core_app_aspect_level_overload.port", 0x4551u, false));
}

#undef ASPECT_CASE_CHECK

TEST(aspect_transport_open_failure_rolls_back_session) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    BreakAspectSessionStats stats;
    ASSERT_TRUE(aspect_fixture_start(&fixture, "core_app_aspect_rollback.port", true));
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_EQ(break_aspect_connection_open(view.replication, 0x5409u, 4096u, 512u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, 0x5409u));
    aspect_fixture_tick(&fixture);
    break_aspect_session_stats(view.session, &stats);
    ASSERT_EQ(stats.bridge.connections, 0u);
    ASSERT_EQ(break_aspect_replication_connection_count(view.replication), 1u);
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 0u);
    ASSERT_EQ(view.opened, 0u);
    ASSERT_EQ(view.closed, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_stats opened=0 closed=0 refused=1"));
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_aspect_stats opened=0 closed=0"));
    aspect_fixture_dispose(&fixture);
}

TEST(aspect_transport_destroy_releases_enabled_state) {
    AspectTransportFixture fixture;
    CoreAppNetAspectTestView view;
    ASSERT_TRUE(aspect_fixture_start(&fixture, "core_app_aspect_destroy.port", true));
    ASSERT_TRUE(aspect_fixture_open(&fixture, 0x6409u));
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &view));
    ASSERT_TRUE(view.enabled);
    ASSERT_FALSE(view.created);
    ASSERT_TRUE(view.authoritative == NULL);
    ASSERT_TRUE(view.inbound == NULL);
    ASSERT_TRUE(view.replication == NULL);
    ASSERT_TRUE(view.session == NULL);
    ASSERT_TRUE(view.spatial_index == NULL);
    ASSERT_EQ(view.open_count, 0u);
    ASSERT_EQ(view.scope_count, 0u);
    ASSERT_EQ(view.opened, 1u);
    ASSERT_EQ(view.closed, 1u);
    ASSERT_TRUE(core_app_net_transport_reactor_for_test(fixture.transport) == NULL);
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_aspect_stats opened=1 closed=1"));
    aspect_fixture_dispose(&fixture);
}

typedef struct WorldAttempt {
    u64 delta_id;
    BreakWorldDeltaWireKind kind;
    u64 base_snapshot_id;
    u64 target_snapshot_id;
    u64 target_tick;
    /* The u32 components 7, 8, 9, 11 and 12 of the prediction slot entities
     * (indices 3..10) that the packet carries, at [component - 7]; bit
     * (component - 7) of prediction_seen marks each. Component 10 (u64) is
     * not read, so a slot with every field present has WORLD_SLOT_SEEN_ALL. */
    u32 prediction_seen[CORE_APP_NET_MAX_CONNECTIONS];
    u32 prediction_values[CORE_APP_NET_MAX_CONNECTIONS][6];
    /* ENTITY_CREATE records of any entity, and bit `slot` for each slot
     * entity the packet creates or destroys. */
    u32 entities_created;
    u32 slots_created;
    u32 slots_destroyed;
} WorldAttempt;

#define WORLD_SLOT_SEEN_ALL 0x37u

static void world_attempt_read_prediction(WorldAttempt *out, const BreakWorldDeltaWire *decoded) {
    for (u32 i = 0u; i < decoded->record_count; ++i) {
        const BreakWorldDeltaRecord *record = &decoded->records[i];
        u32 slot;
        u32 field;
        if (record->kind == BREAK_DELTA_ENTITY_CREATE || record->kind == BREAK_DELTA_ENTITY_DESTROY) {
            const bool slot_entity = record->entity.index >= 3u &&
                                     record->entity.index < 3u + CORE_APP_NET_MAX_CONNECTIONS;
            const u32 bit = slot_entity ? 1u << (record->entity.index - 3u) : 0u;
            if (record->kind == BREAK_DELTA_ENTITY_CREATE) {
                out->entities_created++;
                out->slots_created |= bit;
            } else {
                out->slots_destroyed |= bit;
            }
            continue;
        }
        if ((record->kind != BREAK_DELTA_COMPONENT_ADD &&
             record->kind != BREAK_DELTA_COMPONENT_UPDATE) ||
            record->component < 7u || record->component > 12u || record->size != sizeof(u32) ||
            record->entity.index < 3u ||
            record->entity.index >= 3u + CORE_APP_NET_MAX_CONNECTIONS) {
            continue;
        }
        slot = record->entity.index - 3u;
        field = record->component - 7u;
        memcpy(&out->prediction_values[slot][field], record->bytes, sizeof(u32));
        out->prediction_seen[slot] |= 1u << field;
    }
}

static bool world_fixture_start_with(AspectTransportFixture *fixture, const char *name,
                                     bool world_enabled, bool aspect_enabled) {
    const char *fixtures = CORE_APP_TEST_STR(CORE_APP_TEST_SSL_FIXTURE_DIR);
    const bool legacy = fixture->config.world_use_legacy_publish;
    const bool reliable = fixture->config.world_reliable_publish;
    const bool prediction = fixture->config.prediction;
    const u32 interest_radius = fixture->config.prediction_interest_radius;
    const bool level_users = fixture->config.level_users;
    const bool prediction_anonymous = fixture->config.prediction_anonymous;
    const u32 level_user_interest_radius = fixture->config.level_user_interest_radius;
    const bool interest_cull_fixed_objects = fixture->config.interest_cull_fixed_objects;
    const bool prediction_interest_same_group = fixture->config.prediction_interest_same_group;
    const bool world_client_view = fixture->config.world_client_view;
    const bool world_identity = fixture->config.world_identity;
    memset(fixture, 0, sizeof(*fixture));
    fixture->config.world_client_view = world_client_view;
    fixture->config.world_identity = world_identity;
    fixture->config.world_use_legacy_publish = legacy;
    fixture->config.world_reliable_publish = reliable;
    fixture->config.prediction = prediction;
    fixture->config.prediction_interest_radius = interest_radius;
    fixture->config.level_users = level_users;
    fixture->config.prediction_anonymous = prediction_anonymous;
    fixture->config.level_user_interest_radius = level_user_interest_radius;
    fixture->config.interest_cull_fixed_objects = interest_cull_fixed_objects;
    fixture->config.prediction_interest_same_group = prediction_interest_same_group;
    snprintf(fixture->cert, sizeof(fixture->cert), "%s/snow_test_cert.pem", fixtures);
    snprintf(fixture->key, sizeof(fixture->key), "%s/snow_test_key.pem", fixtures);
    test_tmp(fixture->port_file, sizeof(fixture->port_file), name);
    (void)remove(fixture->port_file);
    fixture->trace = test_tmpfile();
    if (!fixture->trace || TEST_SETENV(k_psk_env, k_psk_hex) != 0) return false;
    fixture->config.bind = "127.0.0.1:0";
    fixture->config.tls_cert = fixture->cert;
    fixture->config.tls_key = fixture->key;
    fixture->config.psk_env = k_psk_env;
    fixture->config.port_file = fixture->port_file;
    fixture->config.world_replication = world_enabled;
    fixture->config.aspect_replication = aspect_enabled;
    fixture->transport = core_app_net_transport_create(&fixture->config);
    if (!fixture->transport) return false;
    if (break_runtime_bus_create(&fixture->world_bus) != BREAK_RUNTIME_OK ||
        core_app_net_transport_attach_bus(fixture->transport, fixture->world_bus) != BREAK_RUNTIME_OK) {
        return false;
    }
    {
        const BreakRuntimeCoordinatorConfig coordinator_config = {2u};
        if (break_runtime_coordinator_create(&coordinator_config, &fixture->world_coordinator) !=
            BREAK_RUNTIME_OK) {
            return false;
        }
    }
    core_app_net_transport_hooks(fixture->transport, &fixture->hooks);
    if (fixture->hooks.start(fixture->hooks.user, fixture->trace) != BREAK_RUNTIME_OK) return false;
    if (!fixture->hooks.world_adapter_register || !fixture->hooks.world_adapter ||
        fixture->hooks.world_adapter_register(fixture->hooks.user, fixture->world_bus,
                                              fixture->world_coordinator) != BREAK_RUNTIME_OK) {
        return false;
    }
    fixture->reactor = core_app_net_transport_reactor_for_test(fixture->transport);
    return fixture->reactor != NULL;
}

static bool world_fixture_start(AspectTransportFixture *fixture, const char *name,
                                bool world_enabled, bool aspect_enabled) {
    memset(fixture, 0, sizeof(*fixture));
    return world_fixture_start_with(fixture, name, world_enabled, aspect_enabled);
}

static bool transport_fixture_destroy(AspectTransportFixture *fixture) {
    BreakRuntimeState state;
    if (!fixture->world_coordinator) {
        return fixture->hooks.destroy(fixture->hooks.user) == BREAK_RUNTIME_OK;
    }
    state = break_runtime_coordinator_state(fixture->world_coordinator);
    if (state == BREAK_RUNTIME_CREATED &&
        break_runtime_coordinator_start(fixture->world_coordinator) != BREAK_RUNTIME_OK) {
        return false;
    }
    if (state != BREAK_RUNTIME_STOPPED &&
        break_runtime_coordinator_stop(fixture->world_coordinator) != BREAK_RUNTIME_OK) {
        return false;
    }
    if (core_app_net_transport_world_adapter(fixture->transport) != NULL) return false;
    if (fixture->reactor && fixture->hooks.destroy(fixture->hooks.user) != BREAK_RUNTIME_OK) return false;
    break_runtime_coordinator_destroy(fixture->world_coordinator);
    fixture->world_coordinator = NULL;
    break_runtime_bus_destroy(fixture->world_bus);
    fixture->world_bus = NULL;
    return true;
}

static void world_fixture_tick(AspectTransportFixture *fixture) {
    fixture->tick++;
    const CoreAppSnapshotEntity entities[2] = {
        {7u + fixture->tick - 1u, 3u, 1.5f, -2.0f, 3.25f, 11u},
        {8u + fixture->tick - 1u, 4u, -4.0f, 5.5f, 6.0f, 22u},
    };
    fixture->hooks.tick(fixture->hooks.user, fixture->tick, 9u, entities, 2u, 0u);
}

static bool world_fixture_open(AspectTransportFixture *fixture, BreakConnectionKey key) {
    CoreAppNetWorldTestView view;
    if (!break_net_reactor_enqueue_opened_for_test(fixture->reactor, key)) return false;
    world_fixture_tick(fixture);
    return core_app_net_transport_world_for_test(fixture->transport, &view) &&
           view.open_count == 1u;
}

static bool world_encode_full(const BreakWorldSnapshot *snapshot, u64 level_generation,
                              u8 **out_wire, usize *out_size) {
    BreakWorldDeltaWire message;
    usize count = 0u;
    usize slot = 0u;
    u8 *wire;
    usize size = 0u;
    memset(&message, 0, sizeof(message));
    for (usize i = 0u; i < break_world_snapshot_entity_count(snapshot); ++i) {
        Entity entity = break_world_snapshot_entity_at(snapshot, i);
        count++;
        for (u32 component = 0u; component < ECS_MAX_COMPONENTS; ++component) {
            const void *bytes = NULL;
            usize bytes_size = 0u;
            if (break_world_snapshot_component_bytes(snapshot, entity, component,
                                                      &bytes, &bytes_size)) {
                count++;
            }
        }
    }
    if (count > UINT32_MAX) return false;
    message.kind = BREAK_WORLD_DELTA_WIRE_FULL;
    message.schema_hash = break_world_snapshot_schema_hash(snapshot);
    message.level_generation = level_generation;
    message.target_snapshot_id = break_world_snapshot_id(snapshot);
    message.target_tick = break_world_snapshot_tick(snapshot);
    message.record_count = (u32)count;
    message.records = (BreakWorldDeltaRecord *)calloc(count, sizeof(*message.records));
    if (count != 0u && !message.records) return false;
    for (usize i = 0u; i < break_world_snapshot_entity_count(snapshot); ++i) {
        Entity entity = break_world_snapshot_entity_at(snapshot, i);
        message.records[slot].kind = BREAK_DELTA_ENTITY_CREATE;
        message.records[slot].entity = entity;
        slot++;
        for (u32 component = 0u; component < ECS_MAX_COMPONENTS; ++component) {
            const void *bytes = NULL;
            usize bytes_size = 0u;
            if (break_world_snapshot_component_bytes(snapshot, entity, component,
                                                      &bytes, &bytes_size)) {
                message.records[slot].kind = BREAK_DELTA_COMPONENT_ADD;
                message.records[slot].entity = entity;
                message.records[slot].component = component;
                message.records[slot].bytes = bytes;
                message.records[slot].size = bytes_size;
                slot++;
            }
        }
    }
    if (break_world_delta_wire_encoded_size(&message, &size) != BREAK_WORLD_DELTA_WIRE_OK) {
        free(message.records);
        return false;
    }
    wire = (u8 *)malloc(size);
    if (!wire) {
        free(message.records);
        return false;
    }
    bool ok = break_world_delta_wire_encode(&message, wire, size, &size) ==
              BREAK_WORLD_DELTA_WIRE_OK;
    free(message.records);
    if (!ok) {
        free(wire);
        return false;
    }
    *out_wire = wire;
    *out_size = size;
    return true;
}

static bool world_queue_full(AspectTransportFixture *fixture, BreakConnectionKey key,
                             const BreakWorldSnapshot *snapshot, u64 delta_id) {
    CoreAppNetWorldTestView view;
    BreakReplicationFragment *fragments = NULL;
    usize fragment_count = 0u;
    u8 *payload = NULL;
    usize payload_size = 0u;
    bool handled = true;
    if (!core_app_net_transport_world_for_test(fixture->transport, &view) || !view.created ||
        !world_encode_full(snapshot, view.level_generation, &payload, &payload_size)) {
        return false;
    }
    u64 epoch = break_world_session_stream_epoch(1u, break_schema_hash(view.schemas),
                                                 view.level_generation);
    if (break_replication_fragment_payload(delta_id, epoch, payload, payload_size, 64u,
                                           &fragments, &fragment_count) !=
        BREAK_REPLICATION_FRAGMENT_OK) {
        free(payload);
        return false;
    }
    for (usize i = 0u; i < fragment_count; ++i) {
        u8 wire[BREAK_REPLICATION_WIRE_HEADER_SIZE + 64u];
        usize wire_size = 0u;
        BreakNetOwnedMessage message;
        memset(&message, 0, sizeof(message));
        if (break_replication_wire_encode(&fragments[i], wire, sizeof(wire), &wire_size) !=
            BREAK_REPLICATION_FRAGMENT_OK) {
            handled = false;
            break;
        }
        message.message_id = BREAK_NET_MESSAGE_ID_WORLD_DELTA;
        message.protocol_version = BREAK_REPLICATION_WIRE_VERSION;
        message.sequence = (u32)i + 1u;
        message.data = wire;
        message.size = wire_size;
        if (!break_replication_session_handle_message(
                key, &message, break_world_session_bridge(view.session))) {
            handled = false;
            break;
        }
    }
    break_replication_fragments_free(fragments, fragment_count);
    free(payload);
    return handled;
}

static bool world_collect_attempt(AspectTransportFixture *fixture, BreakConnectionKey key,
                                  const u8 *first_wire, usize first_size, WorldAttempt *out) {
    CoreAppNetWorldTestView view;
    BreakReplicationReassembler *reassembler = NULL;
    u8 *payload = NULL;
    usize payload_size = 0u;
    bool complete = false;
    bool ok = core_app_net_transport_world_for_test(fixture->transport, &view) && view.created;
    memset(out, 0, sizeof(*out));
    if (ok) {
        u64 epoch = break_world_session_stream_epoch(1u, break_schema_hash(view.schemas),
                                                     view.level_generation);
        reassembler = break_replication_reassembler_create(epoch);
        ok = reassembler != NULL;
    }
    if (ok && first_size != 0u) {
        BreakReplicationFragment fragment;
        BreakReplicationReassemblyResult result;
        ok = break_replication_wire_decode(first_wire, first_size, &fragment) ==
             BREAK_REPLICATION_FRAGMENT_OK;
        if (ok) {
            out->delta_id = fragment.delta_id;
            result = break_replication_reassembler_push(reassembler, &fragment,
                                                        &payload, &payload_size);
            complete = result == BREAK_REPLICATION_REASSEMBLY_COMPLETE;
            ok = complete || result == BREAK_REPLICATION_REASSEMBLY_INCOMPLETE;
        }
    }
    while (ok) {
        BreakConnectionKey outbound_key = 0u;
        BreakNetOwnedMessage outbound;
        if (break_net_reactor_poll_outbound_for_test(fixture->reactor, &outbound_key,
                                                     &outbound) != BREAK_NET_EVENT_OK) {
            break;
        }
        if (outbound_key == key && outbound.message_id == BREAK_NET_MESSAGE_ID_WORLD_DELTA) {
            BreakReplicationFragment fragment;
            BreakReplicationReassemblyResult result;
            ok = break_replication_wire_decode(outbound.data, outbound.size, &fragment) ==
                 BREAK_REPLICATION_FRAGMENT_OK;
            if (ok) {
                out->delta_id = fragment.delta_id;
                result = break_replication_reassembler_push(reassembler, &fragment,
                                                            &payload, &payload_size);
                complete = result == BREAK_REPLICATION_REASSEMBLY_COMPLETE;
                ok = complete || result == BREAK_REPLICATION_REASSEMBLY_INCOMPLETE;
            }
        }
        break_net_message_release(&outbound);
    }
    if (ok && complete) {
        BreakWorldDeltaWire decoded;
        ok = break_world_delta_wire_decode(payload, payload_size, &decoded) ==
             BREAK_WORLD_DELTA_WIRE_OK;
        if (ok) {
            out->kind = decoded.kind;
            out->base_snapshot_id = decoded.base_snapshot_id;
            out->target_snapshot_id = decoded.target_snapshot_id;
            out->target_tick = decoded.target_tick;
            world_attempt_read_prediction(out, &decoded);
            break_world_delta_wire_clear(&decoded);
        }
    } else {
        ok = false;
    }
    break_replication_reassembly_free(payload);
    break_replication_reassembler_destroy(reassembler);
    return ok;
}

static void world_put16(u8 *out, u16 value) {
    out[0] = (u8)value;
    out[1] = (u8)(value >> 8u);
}

static void world_put64(u8 *out, u64 value) {
    for (u32 i = 0u; i < 8u; ++i) out[i] = (u8)(value >> (i * 8u));
}

static u64 world_get64(const u8 *bytes) {
    u64 value = 0u;
    for (u32 i = 0u; i < 8u; ++i) value |= (u64)bytes[i] << (i * 8u);
    return value;
}

static bool world_next_control(AspectTransportFixture *fixture, BreakConnectionKey *out_key,
                               BreakNetOwnedMessage *out_message) {
    for (;;) {
        if (break_net_reactor_poll_outbound_for_test(fixture->reactor, out_key, out_message) !=
            BREAK_NET_EVENT_OK) {
            return false;
        }
        if (out_message->message_id == BREAK_NET_MESSAGE_ID_WORLD_CONTROL) return true;
        break_net_message_release(out_message);
    }
}

static void world_clear_outbound(AspectTransportFixture *fixture) {
    BreakConnectionKey key = 0u;
    BreakNetOwnedMessage message;
    while (break_net_reactor_poll_outbound_for_test(fixture->reactor, &key, &message) ==
           BREAK_NET_EVENT_OK) {
        break_net_message_release(&message);
    }
}

static bool world_control_payload_matches(const BreakNetOwnedMessage *message,
                                          BreakWorldSessionControlKind kind, u64 delta_id,
                                          u64 target_id, u64 target_tick, u64 level) {
    const u8 *bytes = (const u8 *)message->data;
    usize expected_size = message->protocol_version == 2u
                              ? BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2
                              : BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE;
    if (message->size != expected_size || message->size < 32u ||
        memcmp(bytes, "BRWC", 4u) != 0 ||
        ((usize)bytes[4] | ((usize)bytes[5] << 8u)) != message->protocol_version) {
        return false;
    }
    return (u16)((u16)bytes[6] | ((u16)bytes[7] << 8u)) == (u16)kind &&
           world_get64(bytes + 8u) == delta_id && world_get64(bytes + 16u) == target_id &&
           world_get64(bytes + 24u) == target_tick &&
           (message->protocol_version == 1u ||
            (message->protocol_version == 2u && world_get64(bytes + 32u) == level));
}

static bool world_send_control(AspectTransportFixture *fixture, BreakConnectionKey key,
                               BreakWorldSessionControlKind kind, const WorldAttempt *attempt) {
    u8 payload[BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2];
    BreakNetOwnedMessage message;
    CoreAppNetWorldTestView view;
    if (!core_app_net_transport_world_for_test(fixture->transport, &view)) return false;
    memset(payload, 0, sizeof(payload));
    memcpy(payload, "BRWC", 4u);
    world_put16(payload + 4u, 2u);
    world_put16(payload + 6u, (u16)kind);
    if (attempt) {
        if (kind == BREAK_WORLD_SESSION_CONTROL_ACK) {
            world_put64(payload + 8u, attempt->delta_id);
        }
        world_put64(payload + 16u, attempt->target_snapshot_id);
        world_put64(payload + 24u, attempt->target_tick);
    }
    world_put64(payload + 32u, view.level_generation);
    memset(&message, 0, sizeof(message));
    message.message_id = BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
    message.protocol_version = 2u;
    message.sequence = 1u;
    message.data = payload;
    message.size = sizeof(payload);
    return core_app_net_transport_world_control_for_test(fixture->transport, key, &message);
}

TEST(world_transport_default_off_creates_no_state_or_trace) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView world;
    CoreAppNetAspectTestView aspect;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_default.port", false, false));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &world));
    ASSERT_FALSE(world.enabled);
    ASSERT_FALSE(world.created);
    ASSERT_TRUE(world.schemas == NULL);
    ASSERT_TRUE(world.authoritative == NULL);
    ASSERT_TRUE(world.diagnostic == NULL);
    ASSERT_TRUE(world.session == NULL);
    ASSERT_EQ(world.open_count, 0u);
    ASSERT_TRUE(core_app_net_transport_world_adapter(fixture.transport) == NULL);
    ASSERT_FALSE(break_runtime_bus_kind_accepts(
        fixture.world_bus, BREAK_RUNTIME_WORLD_SESSION_CONTROL_KIND, 1u,
        sizeof(BreakRuntimeWorldCommand)));
    world_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &aspect));
    ASSERT_FALSE(aspect.enabled);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_stats"));
    ASSERT_FALSE(trace_contains(fixture.trace, "event=network_world_stats"));
    ASSERT_FALSE(trace_contains(fixture.trace, "event=network_aspect_stats"));
    aspect_fixture_dispose(&fixture);
}

TEST(world_adapter_registration_rebaseline_and_reopen_epochs) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView before;
    CoreAppNetWorldTestView after;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    BreakRuntimeWorldCommand stale;
    BreakReplicationSessionBridgeStats bridge;
    const BreakConnectionKey key = UINT64_C(0x100000001);
    u64 old_epoch = 0u;
    u64 new_epoch = 0u;
    usize drained = 0u;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_adapter_epoch.port", true, false));
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_NOT_NULL(adapter);
    ASSERT_TRUE(fixture.hooks.world_adapter(fixture.hooks.user) == adapter);
    ASSERT_TRUE(break_runtime_bus_kind_accepts(
        fixture.world_bus, BREAK_RUNTIME_WORLD_SESSION_CONTROL_KIND, 1u,
        sizeof(BreakRuntimeWorldCommand)));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &before));
    ASSERT_NOT_NULL(before.session);
    ASSERT_EQ(before.level_generation, 0u);

    world_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &after));
    ASSERT_TRUE(after.session == before.session);
    ASSERT_EQ(after.level_generation, 9u);
    ASSERT_TRUE(core_app_net_transport_world_adapter(fixture.transport) == adapter);
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &old_epoch));
    ASSERT_NEQ(old_epoch, 0u);
    break_replication_session_bridge_stats(break_world_session_bridge(after.session), &bridge);
    ASSERT_EQ(bridge.connections, 1u);

    ASSERT_NOT_NULL(core_app_net_transport_world_reopen_for_test(fixture.transport, key));
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &new_epoch));
    ASSERT_NEQ(new_epoch, 0u);
    ASSERT_NEQ(new_epoch, old_epoch);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &after));
    ASSERT_TRUE(after.session == before.session);
    memset(&stale, 0, sizeof(stale));
    stale.kind = BREAK_RUNTIME_WORLD_COMMAND_ACK;
    stale.connection_key = key;
    stale.connection_epoch = old_epoch;
    stale.level_generation = 9u;
    stale.delta_id = UINT64_C(0x10000000A);
    stale.target_snapshot_id = UINT64_C(0x20000000B);
    stale.target_tick = 77u;
    ASSERT_EQ(core_app_net_transport_world_submit(fixture.transport, &stale,
                                                  UINT64_C(0xF123456789ABCDEF)),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_world_session_drain(adapter, 1u, &drained), BREAK_RUNTIME_STALE);
    ASSERT_EQ(drained, 1u);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.stale_rejected, 1u);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &new_epoch));
    ASSERT_NEQ(new_epoch, old_epoch);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_adapter_submit_defers_open_close_and_fifo_controls) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    BreakRuntimeWorldCommand item;
    BreakNetOwnedMessage outbound;
    const BreakConnectionKey key = UINT64_C(0x200000002);
    const u64 high_cid = UINT64_C(0xF123456789ABCDEF);
    BreakConnectionKey outbound_key = 0u;
    u64 epoch = 0u;
    usize drained = 0u;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_adapter_fifo.port", true, false));
    world_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_NOT_NULL(adapter);
    memset(&item, 0, sizeof(item));
    item.kind = BREAK_RUNTIME_WORLD_COMMAND_OPEN;
    item.connection_key = key;
    item.level_generation = 9u;
    ASSERT_EQ(core_app_net_transport_world_submit(fixture.transport, &item, high_cid),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(break_world_session_baseline(view.session, key, NULL, NULL));
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.submitted, 1u);
    ASSERT_EQ(stats.drained, 0u);
    ASSERT_EQ(stats.queued, 1u);
    ASSERT_EQ(break_runtime_world_session_drain(adapter, 1u, &drained), BREAK_RUNTIME_OK);
    ASSERT_EQ(drained, 1u);
    ASSERT_TRUE(break_world_session_baseline(view.session, key, NULL, NULL));
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &epoch));
    ASSERT_NEQ(epoch, 0u);

    memset(&item, 0, sizeof(item));
    item.kind = BREAK_RUNTIME_WORLD_COMMAND_ACK;
    item.connection_key = key;
    item.connection_epoch = epoch;
    item.level_generation = 9u;
    item.delta_id = UINT64_C(0x10000000A);
    item.target_snapshot_id = UINT64_C(0x20000000B);
    item.target_tick = UINT64_C(0x30000000C);
    ASSERT_EQ(core_app_net_transport_world_submit(fixture.transport, &item, high_cid),
              BREAK_RUNTIME_OK);
    item.kind = BREAK_RUNTIME_WORLD_COMMAND_NEED_FULL;
    item.delta_id = 0u;
    item.target_snapshot_id = UINT64_C(0x40000000D);
    item.target_tick = UINT64_C(0x50000000E);
    ASSERT_EQ(core_app_net_transport_world_submit(fixture.transport, &item, high_cid - 1u),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.queued, 2u);
    ASSERT_EQ(break_runtime_world_session_drain(adapter, 1u, &drained), BREAK_RUNTIME_OK);
    ASSERT_EQ(drained, 1u);
    ASSERT_TRUE(world_next_control(&fixture, &outbound_key, &outbound));
    ASSERT_EQ(outbound_key, key);
    ASSERT_EQ(outbound.correlation_id, high_cid);
    ASSERT_TRUE(world_control_payload_matches(&outbound, BREAK_WORLD_SESSION_CONTROL_ACK,
                                              UINT64_C(0x10000000A), UINT64_C(0x20000000B),
                                              UINT64_C(0x30000000C), 9u));
    break_net_message_release(&outbound);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    ASSERT_EQ(break_runtime_world_session_drain(adapter, 1u, &drained), BREAK_RUNTIME_OK);
    ASSERT_EQ(drained, 1u);
    ASSERT_TRUE(world_next_control(&fixture, &outbound_key, &outbound));
    ASSERT_EQ(outbound_key, key);
    ASSERT_EQ(outbound.correlation_id, high_cid - 1u);
    ASSERT_TRUE(world_control_payload_matches(&outbound, BREAK_WORLD_SESSION_CONTROL_NEED_FULL,
                                              0u, UINT64_C(0x40000000D),
                                              UINT64_C(0x50000000E), 9u));
    break_net_message_release(&outbound);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);

    memset(&item, 0, sizeof(item));
    item.kind = BREAK_RUNTIME_WORLD_COMMAND_CLOSE;
    item.connection_key = key;
    item.connection_epoch = epoch;
    item.level_generation = 9u;
    ASSERT_EQ(core_app_net_transport_world_submit(fixture.transport, &item, high_cid - 2u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_world_session_baseline(view.session, key, NULL, NULL));
    ASSERT_EQ(break_runtime_world_session_drain(adapter, 1u, &drained), BREAK_RUNTIME_OK);
    ASSERT_EQ(drained, 1u);
    ASSERT_FALSE(break_world_session_baseline(view.session, key, NULL, NULL));
    ASSERT_FALSE(break_runtime_world_session_connection_epoch(adapter, key, &epoch));
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

static bool world_make_control_pending(AspectTransportFixture *fixture,
                                       BreakConnectionKey key, u64 delta_id) {
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSessionStats stats;
    BreakWorldSnapshot *snapshot;
    bool ok = core_app_net_transport_world_for_test(fixture->transport, &view);
    snapshot = ok ? break_world_snapshot_build(view.authoritative, view.schemas, 20u) : NULL;
    if (!snapshot) return false;
    ok = world_queue_full(fixture, key, snapshot, delta_id);
    for (usize i = 0u; ok && i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ok = break_net_reactor_send(fixture->reactor, key, BREAK_NET_MESSAGE_ID_PING,
                                    1u, "x", 1u) == BREAK_NET_SEND_OK;
    }
    core_app_net_transport_world_drain_for_test(fixture->transport, 20u);
    break_runtime_world_session_stats(
        core_app_net_transport_world_adapter(fixture->transport), &stats);
    break_world_snapshot_release(snapshot);
    return ok && stats.control_pending && stats.queued == 0u;
}

TEST(world_adapter_open_pending_control_reconciles_epoch_slot_and_diagnostic) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    const BreakConnectionKey open_key = 0x140au;
    const BreakConnectionKey pending_key = UINT64_C(0x300000003);
    u64 epoch = 0u;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_open_pending.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, open_key));
    ASSERT_TRUE(world_make_control_pending(&fixture, open_key, 81u));
    adapter = core_app_net_transport_world_adapter(fixture.transport);

    (void)core_app_net_transport_world_open_for_test(fixture.transport, pending_key);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.queued, 1u);
    ASSERT_TRUE(stats.control_pending);
    ASSERT_FALSE(break_runtime_world_session_connection_epoch(adapter, pending_key, &epoch));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 1u);
    ASSERT_EQ(view.opened, 1u);
    ASSERT_NOT_NULL(view.diagnostic);

    world_clear_outbound(&fixture);
    core_app_net_transport_world_drain_for_test(fixture.transport, 21u);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, pending_key, &epoch));
    ASSERT_NEQ(epoch, 0u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 2u);
    ASSERT_EQ(view.opened, 2u);
    ASSERT_NOT_NULL(view.diagnostic);
    ASSERT_TRUE(break_world_session_baseline(view.session, pending_key, NULL, NULL));
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.queued, 0u);
    ASSERT_FALSE(stats.control_pending);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_adapter_reopen_pending_control_completes_second_open) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    const BreakConnectionKey key = 0x240bu;
    u64 old_epoch = 0u;
    u64 new_epoch = 0u;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_reopen_pending.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_make_control_pending(&fixture, key, 83u));
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &old_epoch));
    ASSERT_NEQ(old_epoch, 0u);

    ASSERT_TRUE(core_app_net_transport_world_reopen_for_test(fixture.transport, key) == NULL);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 1u);
    ASSERT_EQ(view.opened, 1u);
    ASSERT_EQ(view.closed, 0u);
    ASSERT_NOT_NULL(view.diagnostic);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &new_epoch));
    ASSERT_EQ(new_epoch, old_epoch);

    world_clear_outbound(&fixture);
    core_app_net_transport_world_drain_for_test(fixture.transport, 21u);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &new_epoch));
    ASSERT_NEQ(new_epoch, 0u);
    ASSERT_NEQ(new_epoch, old_epoch);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 1u);
    ASSERT_EQ(view.opened, 2u);
    ASSERT_EQ(view.closed, 1u);
    ASSERT_NOT_NULL(view.diagnostic);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.queued, 0u);
    ASSERT_FALSE(stats.control_pending);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_adapter_close_pending_control_reconciles_epoch_slot_and_diagnostic) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    const BreakConnectionKey key = 0x240au;
    u64 epoch = 0u;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_close_pending.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_make_control_pending(&fixture, key, 82u));
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &epoch));
    ASSERT_NEQ(epoch, 0u);

    core_app_net_transport_world_close_for_test(fixture.transport, key);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.queued, 1u);
    ASSERT_TRUE(stats.control_pending);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &epoch));
    ASSERT_NEQ(epoch, 0u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 1u);
    ASSERT_EQ(view.closed, 0u);
    ASSERT_NOT_NULL(view.diagnostic);

    world_clear_outbound(&fixture);
    core_app_net_transport_world_drain_for_test(fixture.transport, 21u);
    ASSERT_FALSE(break_runtime_world_session_connection_epoch(adapter, key, &epoch));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 0u);
    ASSERT_EQ(view.closed, 1u);
    ASSERT_TRUE(view.diagnostic == NULL);
    ASSERT_FALSE(break_world_session_baseline(view.session, key, NULL, NULL));
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.queued, 0u);
    ASSERT_FALSE(stats.control_pending);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_adapter_cancel_pending_open_after_disconnect_closes_original_key) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    const BreakConnectionKey open_key = 0x140bu;
    const BreakConnectionKey canceled_key = UINT64_C(0x300000004);
    u64 epoch = 0u;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_cancel_disconnect.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, open_key));
    ASSERT_TRUE(world_make_control_pending(&fixture, open_key, 84u));
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    (void)core_app_net_transport_world_open_for_test(fixture.transport, canceled_key);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.queued, 1u);
    ASSERT_TRUE(stats.control_pending);

    core_app_net_transport_world_disconnect_for_test(fixture.transport, canceled_key);
    world_clear_outbound(&fixture);
    core_app_net_transport_world_drain_for_test(fixture.transport, 21u);
    ASSERT_FALSE(break_runtime_world_session_connection_epoch(adapter, canceled_key, &epoch));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_FALSE(break_world_session_baseline(view.session, canceled_key, NULL, NULL));
    ASSERT_EQ(view.open_count, 1u);
    ASSERT_EQ(view.opened, 2u);
    ASSERT_EQ(view.closed, 1u);
    ASSERT_NOT_NULL(view.diagnostic);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.queued, 0u);
    ASSERT_FALSE(stats.control_pending);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_adapter_disconnect_does_not_commit_old_open_to_reused_slot) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    const BreakConnectionKey open_key = 0x140cu;
    const BreakConnectionKey canceled_key = UINT64_C(0x300000005);
    const BreakConnectionKey new_key = UINT64_C(0x400000006);
    u64 epoch = 0u;
    int old_slot;
    int new_slot;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_slot_reuse.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, open_key));
    ASSERT_TRUE(world_make_control_pending(&fixture, open_key, 86u));
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    (void)core_app_net_transport_world_open_for_test(fixture.transport, canceled_key);
    old_slot = core_app_net_transport_world_slot_for_test(fixture.transport, canceled_key);
    ASSERT_TRUE(old_slot >= 0);
    core_app_net_transport_world_disconnect_for_test(fixture.transport, canceled_key);

    (void)core_app_net_transport_world_open_for_test(fixture.transport, new_key);
    new_slot = core_app_net_transport_world_slot_for_test(fixture.transport, new_key);
    ASSERT_TRUE(new_slot >= 0);
    world_clear_outbound(&fixture);
    core_app_net_transport_world_drain_for_test(fixture.transport, 21u);
    ASSERT_FALSE(break_runtime_world_session_connection_epoch(adapter, canceled_key, &epoch));
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, new_key, &epoch));
    ASSERT_NEQ(epoch, 0u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_FALSE(break_world_session_baseline(view.session, canceled_key, NULL, NULL));
    ASSERT_TRUE(break_world_session_baseline(view.session, new_key, NULL, NULL));
    ASSERT_NEQ(new_slot, old_slot);
    ASSERT_EQ(view.open_count, 2u);
    ASSERT_EQ(view.opened, 3u);
    ASSERT_EQ(view.closed, 1u);
    ASSERT_NOT_NULL(view.diagnostic);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.queued, 0u);
    ASSERT_FALSE(stats.control_pending);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_adapter_close_failure_after_disconnect_is_not_misread_as_success) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    const BreakConnectionKey key = 0x240cu;
    u64 epoch = 0u;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_close_failure_disconnect.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_make_control_pending(&fixture, key, 85u));
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &epoch));
    ASSERT_NEQ(epoch, 0u);
    core_app_net_transport_world_close_for_test(fixture.transport, key);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_TRUE(break_world_session_close(view.session, key));

    core_app_net_transport_world_disconnect_for_test(fixture.transport, key);
    world_clear_outbound(&fixture);
    core_app_net_transport_world_drain_for_test(fixture.transport, 21u);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &epoch));
    ASSERT_NEQ(epoch, 0u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_FALSE(break_world_session_baseline(view.session, key, NULL, NULL));
    ASSERT_EQ(view.open_count, 1u);
    ASSERT_EQ(view.opened, 1u);
    ASSERT_EQ(view.closed, 0u);
    ASSERT_NOT_NULL(view.diagnostic);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.queued, 0u);
    ASSERT_FALSE(stats.control_pending);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_adapter_same_key_pending_close_defers_cross_slot_open) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    CoreAppNetConnectionTestView old_slot_view;
    CoreAppNetConnectionTestView new_slot_view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    const BreakConnectionKey control_key = UINT64_C(0x500000007);
    const BreakConnectionKey reused_key = UINT64_C(0x600000008);
    u64 old_epoch = 0u;
    u64 new_epoch = 0u;
    int old_slot;
    int new_slot;
    bool epoch_open;
    bool old_released;
    bool new_committed;
    bool counts_match;
    bool drained;
    bool destroyed;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_same_key_close.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, control_key));
    ASSERT_TRUE(core_app_net_transport_world_open_for_test(fixture.transport, reused_key));
    old_slot = core_app_net_transport_world_slot_for_test(fixture.transport, reused_key);
    ASSERT_TRUE(old_slot >= 0);
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, reused_key, &old_epoch));
    ASSERT_NEQ(old_epoch, 0u);
    ASSERT_TRUE(world_make_control_pending(&fixture, control_key, 87u));

    core_app_net_transport_world_disconnect_for_test(fixture.transport, reused_key);
    (void)core_app_net_transport_world_open_for_test(fixture.transport, reused_key);
    new_slot = core_app_net_transport_world_slot_for_test(fixture.transport, reused_key);
    ASSERT_TRUE(new_slot >= 0);
    ASSERT_NEQ(new_slot, old_slot);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_TRUE(stats.control_pending);

    world_clear_outbound(&fixture);
    core_app_net_transport_world_drain_for_test(fixture.transport, 21u);
    core_app_net_transport_world_drain_for_test(fixture.transport, 22u);
    epoch_open = break_runtime_world_session_connection_epoch(adapter, reused_key, &new_epoch);
    old_released = core_app_net_transport_connection_for_test(
                       fixture.transport, (u32)old_slot, &old_slot_view) &&
                   old_slot_view.key == 0u && !old_slot_view.world_open &&
                   old_slot_view.world_epoch == 0u && old_slot_view.world_transition_kind == 0u &&
                   old_slot_view.world_transition_key == 0u &&
                   old_slot_view.world_diagnostic == NULL &&
                   old_slot_view.world_pending_diagnostic == NULL;
    new_committed = core_app_net_transport_connection_for_test(
                        fixture.transport, (u32)new_slot, &new_slot_view) &&
                    new_slot_view.key == reused_key && new_slot_view.world_open &&
                    new_slot_view.world_epoch == new_epoch &&
                    new_slot_view.world_diagnostic != NULL &&
                    !new_slot_view.world_admission_pending;
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    counts_match = view.open_count == 2u && view.opened == 3u && view.closed == 1u;
    break_runtime_world_session_stats(adapter, &stats);
    drained = stats.queued == 0u && !stats.control_pending;
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);
    ASSERT_TRUE(destroyed);
    ASSERT_TRUE(epoch_open);
    ASSERT_NEQ(new_epoch, 0u);
    ASSERT_NEQ(new_epoch, old_epoch);
    ASSERT_TRUE(old_released);
    ASSERT_TRUE(new_committed);
    ASSERT_TRUE(counts_match);
    ASSERT_TRUE(drained);
}

TEST(world_adapter_canceled_open_defers_same_key_cross_slot_open) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    CoreAppNetConnectionTestView old_slot_view;
    CoreAppNetConnectionTestView new_slot_view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    const BreakConnectionKey control_key = UINT64_C(0x500000009);
    const BreakConnectionKey reused_key = UINT64_C(0x60000000a);
    u64 control_epoch = 0u;
    u64 new_epoch = 0u;
    int old_slot;
    int new_slot;
    bool epoch_open;
    bool old_released;
    bool new_committed;
    bool counts_match;
    bool drained;
    bool destroyed;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_same_key_cancel.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, control_key));
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, control_key, &control_epoch));
    ASSERT_TRUE(world_make_control_pending(&fixture, control_key, 88u));
    (void)core_app_net_transport_world_open_for_test(fixture.transport, reused_key);
    old_slot = core_app_net_transport_world_slot_for_test(fixture.transport, reused_key);
    ASSERT_TRUE(old_slot >= 0);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.queued, 1u);
    ASSERT_TRUE(stats.control_pending);

    core_app_net_transport_world_disconnect_for_test(fixture.transport, reused_key);
    (void)core_app_net_transport_world_open_for_test(fixture.transport, reused_key);
    new_slot = core_app_net_transport_world_slot_for_test(fixture.transport, reused_key);
    ASSERT_TRUE(new_slot >= 0);
    ASSERT_NEQ(new_slot, old_slot);
    world_clear_outbound(&fixture);
    core_app_net_transport_world_drain_for_test(fixture.transport, 21u);
    core_app_net_transport_world_drain_for_test(fixture.transport, 22u);

    epoch_open = break_runtime_world_session_connection_epoch(adapter, reused_key, &new_epoch);
    old_released = core_app_net_transport_connection_for_test(
                       fixture.transport, (u32)old_slot, &old_slot_view) &&
                   old_slot_view.key == 0u && !old_slot_view.world_open &&
                   old_slot_view.world_epoch == 0u && old_slot_view.world_transition_kind == 0u &&
                   old_slot_view.world_transition_key == 0u &&
                   old_slot_view.world_diagnostic == NULL &&
                   old_slot_view.world_pending_diagnostic == NULL;
    new_committed = core_app_net_transport_connection_for_test(
                        fixture.transport, (u32)new_slot, &new_slot_view) &&
                    new_slot_view.key == reused_key && new_slot_view.world_open &&
                    new_slot_view.world_epoch == new_epoch &&
                    new_slot_view.world_diagnostic != NULL &&
                    !new_slot_view.world_admission_pending;
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    counts_match = view.open_count == 2u && view.opened == 3u && view.closed == 1u;
    break_runtime_world_session_stats(adapter, &stats);
    drained = stats.queued == 0u && !stats.control_pending;
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);
    ASSERT_TRUE(destroyed);
    ASSERT_TRUE(epoch_open);
    ASSERT_NEQ(new_epoch, 0u);
    ASSERT_TRUE(new_epoch > control_epoch);
    ASSERT_TRUE(old_released);
    ASSERT_TRUE(new_committed);
    ASSERT_TRUE(counts_match);
    ASSERT_TRUE(drained);
}

TEST(world_adapter_rejected_pending_open_releases_connection_before_slot_reuse) {
    AspectTransportFixture fixture;
    CoreAppNetConnectionTestView old_view;
    CoreAppNetConnectionTestView reused_view;
    BreakRuntimeWorldSession *adapter;
    BreakVoiceFrame frame;
    CoreAppClockProbe clock_request = {CORE_APP_CLOCK_PROBE_REQUEST, 123u, 0u, 0u};
    u8 voice_wire[BREAK_VOICE_MAX_DATAGRAM_SIZE];
    u8 mute_wire[CORE_APP_VOICE_MUTE_BYTES];
    u8 clock_wire[CORE_APP_CLOCK_PROBE_BYTES];
    u32 voice_size = 0u;
    usize mute_size = 0u;
    usize clock_size = 0u;
    const BreakConnectionKey control_key = UINT64_C(0x50000000b);
    const BreakConnectionKey rejected_key = UINT64_C(0x60000000c);
    const BreakConnectionKey new_key = UINT64_C(0x60000000d);
    u64 epoch = 0u;
    int rejected_slot;
    int reused_slot;
    bool rejected_epoch_absent;
    bool rejected_cleaned;
    bool reused_open;
    bool reused_clean;
    bool fresh_voice;
    bool destroyed;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_reject_voice.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, control_key));
    ASSERT_TRUE(world_make_control_pending(&fixture, control_key, 89u));
    (void)core_app_net_transport_world_open_for_test(fixture.transport, rejected_key);
    rejected_slot = core_app_net_transport_world_slot_for_test(fixture.transport, rejected_key);
    ASSERT_TRUE(rejected_slot >= 0);
    ASSERT_TRUE(core_app_net_transport_authenticate_for_test(fixture.transport, rejected_key));
    ASSERT_TRUE(core_app_net_transport_seed_physics_for_test(fixture.transport, rejected_key));

    memset(&frame, 0, sizeof(frame));
    frame.sequence = 9u;
    frame.sample_rate = 48000u;
    frame.channels = 1u;
    frame.sample_count = BREAK_VOICE_MAX_SAMPLES;
    for (u32 i = 0u; i < frame.sample_count; ++i) frame.samples[i] = (i16)(i * 17u);
    ASSERT_EQ(break_voice_encode(&frame, voice_wire, sizeof(voice_wire), &voice_size),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_voice_mute_encode(77u, true, mute_wire, sizeof(mute_wire), &mute_size),
              CORE_APP_SNAPSHOT_OK);
    ASSERT_EQ(core_app_clock_probe_encode(&clock_request, clock_wire, sizeof(clock_wire),
                                          &clock_size),
              CORE_APP_SNAPSHOT_OK);
    ASSERT_TRUE(break_net_reactor_enqueue_message_for_test(
        fixture.reactor, rejected_key, BREAK_NET_MESSAGE_ID_CORE_VOICE, 1u,
        voice_wire, voice_size));
    ASSERT_TRUE(break_net_reactor_enqueue_message_for_test(
        fixture.reactor, rejected_key, CORE_APP_VOICE_MUTE_MESSAGE_ID, 1u,
        mute_wire, mute_size));
    ASSERT_TRUE(break_net_reactor_enqueue_message_for_test(
        fixture.reactor, rejected_key, CORE_APP_CLOCK_PROBE_MESSAGE_ID, 1u,
        clock_wire, clock_size));
    core_app_net_transport_pump_for_test(fixture.transport);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.transport,
                                                           (u32)rejected_slot, &old_view));
    ASSERT_TRUE(old_view.authenticated);
    ASSERT_NEQ(old_view.session_id, 0u);
    ASSERT_NOT_NULL(old_view.voice_receiver);
    ASSERT_EQ(old_view.voice_accepted, 1u);
    ASSERT_EQ(old_view.voice_played, 0u);
    ASSERT_TRUE(old_view.voice_rate_ready);
    ASSERT_EQ(old_view.voice_mute_count, 1u);
    ASSERT_TRUE(old_view.clock_probe_pending);
    ASSERT_TRUE(old_view.physics_baseline_owned);
    ASSERT_TRUE(old_view.correction_pending);
    ASSERT_TRUE(old_view.world_admission_pending);

    adapter = core_app_net_transport_world_adapter(fixture.transport);
    break_runtime_world_session_set_next_connection_epoch_for_test(adapter, 0u);
    world_clear_outbound(&fixture);
    core_app_net_transport_world_drain_for_test(fixture.transport, 21u);
    rejected_epoch_absent =
        !break_runtime_world_session_connection_epoch(adapter, rejected_key, &epoch);
    rejected_cleaned = core_app_net_transport_connection_for_test(
                           fixture.transport, (u32)rejected_slot, &old_view) &&
                       old_view.key == 0u && !old_view.authenticated &&
                       old_view.session_id == 0u &&
                       old_view.session_state != (int)BREAK_SESSION_AUTHENTICATED &&
                       !old_view.world_open && !old_view.world_admission_pending &&
                       old_view.world_transition_kind == 0u &&
                       old_view.world_diagnostic == NULL &&
                       old_view.world_pending_diagnostic == NULL &&
                       old_view.voice_receiver == NULL && !old_view.voice_rate_ready &&
                       old_view.voice_mute_count == 0u && !old_view.clock_probe_pending &&
                       !old_view.physics_baseline_owned && old_view.physics_baseline_size == 0u &&
                       !old_view.correction_pending;

    break_runtime_world_session_set_next_connection_epoch_for_test(adapter, 1000u);
    reused_open = core_app_net_transport_world_open_for_test(fixture.transport, new_key);
    reused_slot = core_app_net_transport_world_slot_for_test(fixture.transport, new_key);
    reused_clean = reused_open && reused_slot == rejected_slot &&
                   core_app_net_transport_connection_for_test(
                       fixture.transport, (u32)reused_slot, &reused_view) &&
                   reused_view.world_open && reused_view.world_epoch != 0u &&
                   reused_view.world_diagnostic != NULL && reused_view.voice_receiver == NULL &&
                   !reused_view.voice_rate_ready && reused_view.voice_mute_count == 0u &&
                   !reused_view.clock_probe_pending && reused_view.clock_samples == 0u &&
                   !reused_view.physics_baseline_owned && !reused_view.correction_pending;

    ASSERT_TRUE(core_app_net_transport_authenticate_for_test(fixture.transport, new_key));
    frame.sequence = 10u;
    ASSERT_EQ(break_voice_encode(&frame, voice_wire, sizeof(voice_wire), &voice_size),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_net_reactor_enqueue_message_for_test(
        fixture.reactor, new_key, BREAK_NET_MESSAGE_ID_CORE_VOICE, 1u,
        voice_wire, voice_size));
    core_app_net_transport_pump_for_test(fixture.transport);
    fresh_voice = core_app_net_transport_connection_for_test(
                      fixture.transport, (u32)reused_slot, &reused_view) &&
                  reused_view.authenticated && reused_view.voice_receiver != NULL &&
                  reused_view.voice_accepted == 1u && reused_view.voice_played == 0u &&
                  reused_view.voice_rate_ready && reused_view.voice_mute_count == 0u &&
                  !reused_view.clock_probe_pending;
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);
    ASSERT_TRUE(destroyed);
    ASSERT_TRUE(rejected_epoch_absent);
    ASSERT_TRUE(rejected_cleaned);
    ASSERT_TRUE(reused_open);
    ASSERT_TRUE(reused_clean);
    ASSERT_TRUE(fresh_voice);
}

TEST(world_transport_open_copies_fixed_pod_entities_independently) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    CoreAppNetAspectTestView aspect;
    BreakReplicationSessionBridgeStats bridge;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_open.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, 0x140au));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_TRUE(view.enabled);
    ASSERT_TRUE(view.created);
    ASSERT_NOT_NULL(view.schemas);
    ASSERT_NOT_NULL(view.authoritative);
    ASSERT_NOT_NULL(view.diagnostic);
    ASSERT_NOT_NULL(view.session);
    ASSERT_TRUE(view.authoritative != view.diagnostic);
    ASSERT_EQ(view.level_generation, 9u);
    ASSERT_EQ(view.objects[0].index, 1u);
    ASSERT_EQ(view.objects[0].generation, 1u);
    ASSERT_EQ(view.objects[1].index, 2u);
    ASSERT_EQ(view.objects[1].generation, 1u);
    ASSERT_NEQ(break_schema_hash(view.schemas), 0u);
    ASSERT_EQ(break_world_entity_count(view.authoritative), 2u);
    ASSERT_EQ(break_world_entity_count(view.diagnostic), 0u);
    ASSERT_EQ(*(const u32 *)world_get_component(view.authoritative, view.objects[0], 1u), 7u);
    ASSERT_EQ(*(const u32 *)world_get_component(view.authoritative, view.objects[0], 2u), 3u);
    ASSERT_EQ(*(const f32 *)world_get_component(view.authoritative, view.objects[0], 3u), 1.5f);
    ASSERT_EQ(*(const f32 *)world_get_component(view.authoritative, view.objects[1], 5u), 6.0f);
    ASSERT_EQ(*(const u32 *)world_get_component(view.authoritative, view.objects[1], 6u), 22u);
    break_replication_session_bridge_stats(break_world_session_bridge(view.session), &bridge);
    ASSERT_EQ(bridge.connections, 1u);
    ASSERT_EQ(view.opened, 1u);
    ASSERT_EQ(view.closed, 0u);
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &aspect));
    ASSERT_FALSE(aspect.enabled);
    ASSERT_FALSE(aspect.created);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_transport_bounded_tick_and_shutdown_drain_only_fill_diagnostic_world) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakWorldSessionStats stats;
    BreakWorldSnapshot *first;
    BreakWorldSnapshot *second;
    BreakWorldSnapshot *third;
    u32 *authoritative_index;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_drain.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, 0x240au));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    authoritative_index = (u32 *)world_get_component(view.authoritative, view.objects[0], 1u);
    ASSERT_NOT_NULL(authoritative_index);
    *authoritative_index = 70u;
    first = break_world_snapshot_build(view.authoritative, view.schemas, 20u);
    ASSERT_NOT_NULL(first);
    *authoritative_index = 71u;
    second = break_world_snapshot_build(view.authoritative, view.schemas, 30u);
    ASSERT_NOT_NULL(second);
    *authoritative_index = 7u;
    ASSERT_TRUE(world_queue_full(&fixture, 0x240au, first, 90u));
    ASSERT_TRUE(world_queue_full(&fixture, 0x240au, second, 91u));
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.bridge.completion_count, 2u);
    ASSERT_EQ(stats.applied_packets, 0u);
    ASSERT_EQ(break_world_entity_count(view.diagnostic), 0u);

    world_fixture_tick(&fixture);
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.applied_packets, 1u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.drained_packets, 1u);
    ASSERT_EQ(stats.bridge.completion_count, 1u);
    ASSERT_EQ(*(const u32 *)world_get_component(view.diagnostic, view.objects[0], 1u), 70u);
    ASSERT_EQ(*authoritative_index, 8u);

    world_fixture_tick(&fixture);
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_EQ(*(const u32 *)world_get_component(view.diagnostic, view.objects[0], 1u), 71u);
    ASSERT_EQ(*authoritative_index, 9u);

    *authoritative_index = 72u;
    third = break_world_snapshot_build(view.authoritative, view.schemas, 40u);
    ASSERT_NOT_NULL(third);
    *authoritative_index = 9u;
    ASSERT_TRUE(world_queue_full(&fixture, 0x240au, third, 92u));
    ASSERT_EQ(fixture.hooks.stop_admission(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.stop_producers(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.hooks.drain(fixture.hooks.user), BREAK_RUNTIME_OK);
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.applied_packets, 3u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_TRUE(view.diagnostic == NULL);
    ASSERT_EQ(*authoritative_index, 9u);
    break_world_snapshot_release(third);
    break_world_snapshot_release(second);
    break_world_snapshot_release(first);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace,
        "event=network_world_stats opened=1 closed=1 applied=3 need_full=0 rejected=0"
        " full_publishes=0 delta_publishes=0 sent_fragments=0 queue_depth=0 dropped=0"));
    aspect_fixture_dispose(&fixture);
}

TEST(world_transport_local_ack_uses_adapter_exactly_once) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    BreakWorldSnapshot *snapshot;
    BreakNetOwnedMessage outbound;
    BreakConnectionKey outbound_key = 0u;
    const BreakConnectionKey key = 0x340au;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_local_ack.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    snapshot = break_world_snapshot_build(view.authoritative, view.schemas, 20u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(world_queue_full(&fixture, key, snapshot, 70u));
    world_fixture_tick(&fixture);
    ASSERT_TRUE(world_next_control(&fixture, &outbound_key, &outbound));
    ASSERT_EQ(outbound_key, key);
    ASSERT_NEQ(outbound.correlation_id, 0u);
    ASSERT_TRUE(world_control_payload_matches(&outbound, BREAK_WORLD_SESSION_CONTROL_ACK,
                                              70u, break_world_snapshot_id(snapshot), 20u, 9u));
    break_net_message_release(&outbound);
    while (break_net_reactor_poll_outbound_for_test(fixture.reactor, &outbound_key, &outbound) ==
           BREAK_NET_EVENT_OK) {
        ASSERT_NEQ(outbound.message_id, BREAK_NET_MESSAGE_ID_WORLD_CONTROL);
        break_net_message_release(&outbound);
    }
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.submitted, 2u);
    ASSERT_EQ(stats.drained, 2u);
    ASSERT_EQ(stats.applied, 2u);
    ASSERT_EQ(stats.transport_overloads, 0u);
    ASSERT_EQ(stats.queued, 0u);
    ASSERT_FALSE(stats.control_pending);
    break_world_snapshot_release(snapshot);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_transport_local_control_retries_without_new_submit_or_duplicate) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    BreakWorldSnapshot *snapshot;
    BreakNetOwnedMessage outbound;
    BreakConnectionKey outbound_key = 0u;
    const BreakConnectionKey key = 0x340bu;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_local_retry.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    snapshot = break_world_snapshot_build(view.authoritative, view.schemas, 20u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(world_queue_full(&fixture, key, snapshot, 71u));
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, key, BREAK_NET_MESSAGE_ID_PING,
                                         1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    core_app_net_transport_world_drain_for_test(fixture.transport, 20u);
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.submitted, 2u);
    ASSERT_EQ(stats.transport_overloads, 1u);
    ASSERT_TRUE(stats.control_pending);
    world_clear_outbound(&fixture);

    core_app_net_transport_world_drain_for_test(fixture.transport, 21u);
    ASSERT_TRUE(world_next_control(&fixture, &outbound_key, &outbound));
    ASSERT_EQ(outbound_key, key);
    ASSERT_NEQ(outbound.correlation_id, 0u);
    ASSERT_TRUE(world_control_payload_matches(&outbound, BREAK_WORLD_SESSION_CONTROL_ACK,
                                              71u, break_world_snapshot_id(snapshot), 20u, 9u));
    break_net_message_release(&outbound);
    while (break_net_reactor_poll_outbound_for_test(fixture.reactor, &outbound_key, &outbound) ==
           BREAK_NET_EVENT_OK) {
        ASSERT_NEQ(outbound.message_id, BREAK_NET_MESSAGE_ID_WORLD_CONTROL);
        break_net_message_release(&outbound);
    }
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_EQ(stats.submitted, 2u);
    ASSERT_EQ(stats.transport_overloads, 1u);
    ASSERT_FALSE(stats.control_pending);
    ASSERT_EQ(stats.queued, 0u);
    break_world_snapshot_release(snapshot);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_transport_publishes_full_delta_and_need_full_from_confirmed_baseline) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakWorldSessionSenderState state;
    BreakWorldSessionStats stats;
    WorldAttempt initial;
    WorldAttempt delta;
    WorldAttempt recovered;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_publish.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, 0x440au));
    ASSERT_EQ(core_app_net_transport_world_publish_for_test(fixture.transport, 0x440au),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(world_collect_attempt(&fixture, 0x440au, NULL, 0u, &initial));
    ASSERT_EQ(initial.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(initial.delta_id, 1u);
    ASSERT_EQ(initial.base_snapshot_id, 0u);
    ASSERT_EQ(initial.target_tick, 1u);

    world_fixture_tick(&fixture);
    ASSERT_EQ(core_app_net_transport_world_publish_for_test(fixture.transport, 0x440au),
              BREAK_NET_SEND_OK);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    ASSERT_TRUE(world_send_control(&fixture, 0x440au, BREAK_WORLD_SESSION_CONTROL_ACK, &initial));
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    ASSERT_EQ(core_app_net_transport_world_publish_for_test(fixture.transport, 0x440au),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(world_collect_attempt(&fixture, 0x440au, NULL, 0u, &delta));
    ASSERT_EQ(delta.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(delta.delta_id, 2u);
    ASSERT_EQ(delta.base_snapshot_id, initial.target_snapshot_id);
    ASSERT_EQ(delta.target_tick, 2u);

    world_fixture_tick(&fixture);
    ASSERT_TRUE(world_send_control(&fixture, 0x440au, BREAK_WORLD_SESSION_CONTROL_NEED_FULL,
                                   &delta));
    ASSERT_EQ(core_app_net_transport_world_publish_for_test(fixture.transport, 0x440au),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(world_collect_attempt(&fixture, 0x440au, NULL, 0u, &recovered));
    ASSERT_EQ(recovered.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(recovered.delta_id, 3u);
    ASSERT_EQ(recovered.base_snapshot_id, 0u);
    ASSERT_EQ(recovered.target_tick, 3u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.published_full_packets, 2u);
    ASSERT_EQ(stats.published_delta_packets, 1u);
    ASSERT_TRUE(break_world_session_sender_state(view.session, 0x440au, &state));
    ASSERT_EQ(state.history_count, 1u);
    ASSERT_EQ(state.next_delta_id, 4u);
    ASSERT_TRUE(view.sent_fragments >= 3u);
    ASSERT_EQ(view.terminal_errors, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace,
        "full_publishes=2 delta_publishes=1"));
    aspect_fixture_dispose(&fixture);
}

TEST(world_transport_overload_resumes_the_same_immutable_attempt) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakWorldSnapshot *expected;
    BreakWorldSnapshot *changed;
    BreakWorldSessionSenderState state;
    BreakWorldSessionStats stats;
    WorldAttempt attempt;
    u8 first_wire[256];
    usize first_size = 0u;
    bool found_first = false;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_overload.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, 0x540au));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    expected = break_world_snapshot_build(view.authoritative, view.schemas, 1u);
    ASSERT_NOT_NULL(expected);
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY - 1u; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, 0x540au,
                                         BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(core_app_net_transport_world_publish_for_test(fixture.transport, 0x540au),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_world_session_sender_state(view.session, 0x540au, &state));
    ASSERT_TRUE(state.attempt_pending);
    ASSERT_EQ(state.next_delta_id, 2u);
    ASSERT_EQ(state.history_count, 0u);
    while (true) {
        BreakConnectionKey outbound_key = 0u;
        BreakNetOwnedMessage outbound;
        if (break_net_reactor_poll_outbound_for_test(fixture.reactor, &outbound_key,
                                                     &outbound) != BREAK_NET_EVENT_OK) {
            break;
        }
        if (outbound.message_id == BREAK_NET_MESSAGE_ID_WORLD_DELTA) {
            ASSERT_FALSE(found_first);
            ASSERT_TRUE(outbound.size <= sizeof(first_wire));
            memcpy(first_wire, outbound.data, outbound.size);
            first_size = outbound.size;
            found_first = true;
        }
        break_net_message_release(&outbound);
    }
    ASSERT_TRUE(found_first);
    world_fixture_tick(&fixture);
    changed = break_world_snapshot_build(view.authoritative, view.schemas, 2u);
    ASSERT_NOT_NULL(changed);
    ASSERT_NEQ(break_world_snapshot_id(changed), break_world_snapshot_id(expected));
    ASSERT_EQ(core_app_net_transport_world_publish_for_test(fixture.transport, 0x540au),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(world_collect_attempt(&fixture, 0x540au, first_wire, first_size, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.delta_id, 1u);
    ASSERT_EQ(attempt.target_snapshot_id, break_world_snapshot_id(expected));
    ASSERT_EQ(attempt.target_tick, 1u);
    ASSERT_NEQ(attempt.target_snapshot_id, break_world_snapshot_id(changed));
    ASSERT_TRUE(break_world_session_sender_state(view.session, 0x540au, &state));
    ASSERT_FALSE(state.attempt_pending);
    ASSERT_EQ(state.history_count, 1u);
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.published_full_packets, 1u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_TRUE(view.sent_fragments > 1u);
    ASSERT_EQ(view.terminal_errors, 0u);
    break_world_snapshot_release(changed);
    break_world_snapshot_release(expected);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_transport_terminal_error_releases_attempt_and_counts_drop) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakWorldSessionSenderState state;
    BreakWorldSessionStats stats;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_terminal.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, 0x640au));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY - 1u; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, 0x640au,
                                         BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(core_app_net_transport_world_publish_for_test(fixture.transport, 0x640au),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_world_session_sender_state(view.session, 0x640au, &state));
    ASSERT_TRUE(state.attempt_pending);
    while (true) {
        BreakConnectionKey outbound_key = 0u;
        BreakNetOwnedMessage outbound;
        if (break_net_reactor_poll_outbound_for_test(fixture.reactor, &outbound_key,
                                                     &outbound) != BREAK_NET_EVENT_OK) {
            break;
        }
        break_net_message_release(&outbound);
    }
    ASSERT_TRUE(break_net_reactor_stop(fixture.reactor, 1000u));
    ASSERT_EQ(core_app_net_transport_world_publish_for_test(fixture.transport, 0x640au),
              BREAK_NET_SEND_CLOSED);
    ASSERT_TRUE(break_world_session_sender_state(view.session, 0x640au, &state));
    ASSERT_FALSE(state.attempt_pending);
    ASSERT_EQ(state.history_count, 0u);
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.published_full_packets, 0u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.sent_fragments, 1u);
    ASSERT_EQ(view.terminal_errors, 1u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace,
        "full_publishes=0 delta_publishes=0 sent_fragments=1 queue_depth=0 dropped=1"));
    aspect_fixture_dispose(&fixture);
}

static BreakWorldSnapshot *world_snapshot_with_index(CoreAppNetWorldTestView *view,
                                                     u32 value, u64 tick) {
    u32 *index = (u32 *)world_get_component(view->authoritative, view->objects[0], 1u);
    if (!index) return NULL;
    *index = value;
    return break_world_snapshot_build(view->authoritative, view->schemas, tick);
}

TEST(world_transport_two_connections_isolate_diagnostic_world_and_reopen) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakWorldSessionStats stats;
    BreakWorldSnapshot *snapshot;
    World *diagnostic_a;
    World *diagnostic_b;
    const BreakConnectionKey key_a = 0x250au;
    const BreakConnectionKey key_b = 0x350au;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_isolation.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, key_a));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    diagnostic_a = view.diagnostic;
    ASSERT_NOT_NULL(diagnostic_a);
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, key_b));
    world_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 2u);
    diagnostic_b = view.diagnostic;
    ASSERT_NOT_NULL(diagnostic_b);

    snapshot = world_snapshot_with_index(&view, 70u, 20u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(world_queue_full(&fixture, key_a, snapshot, 70u));
    break_world_snapshot_release(snapshot);
    world_fixture_tick(&fixture);
    ASSERT_EQ(*(const u32 *)world_get_component(diagnostic_a, view.objects[0], 1u), 70u);

    snapshot = world_snapshot_with_index(&view, 71u, 21u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(world_queue_full(&fixture, key_b, snapshot, 71u));
    break_world_snapshot_release(snapshot);
    world_fixture_tick(&fixture);
    ASSERT_EQ(*(const u32 *)world_get_component(diagnostic_a, view.objects[0], 1u), 70u);
    ASSERT_EQ(*(const u32 *)world_get_component(diagnostic_b, view.objects[0], 1u), 71u);
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.applied_packets, 2u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.need_full_packets, 0u);

    snapshot = world_snapshot_with_index(&view, 72u, 22u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(world_queue_full(&fixture, key_a, snapshot, 72u));
    break_world_snapshot_release(snapshot);
    snapshot = world_snapshot_with_index(&view, 81u, 23u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(world_queue_full(&fixture, key_b, snapshot, 81u));
    break_world_snapshot_release(snapshot);
    world_fixture_tick(&fixture);
    ASSERT_EQ(*(const u32 *)world_get_component(diagnostic_a, view.objects[0], 1u), 72u);
    ASSERT_EQ(*(const u32 *)world_get_component(diagnostic_b, view.objects[0], 1u), 81u);
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.applied_packets, 4u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.need_full_packets, 0u);

    diagnostic_a = core_app_net_transport_world_reopen_for_test(fixture.transport, key_a);
    ASSERT_NOT_NULL(diagnostic_a);
    ASSERT_EQ(break_world_entity_count(diagnostic_a), 0u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 2u);
    ASSERT_EQ(view.opened, 3u);
    ASSERT_EQ(view.closed, 1u);
    ASSERT_TRUE(view.diagnostic == diagnostic_b);
    ASSERT_EQ(break_world_entity_count(diagnostic_a), 0u);
    ASSERT_EQ(*(const u32 *)world_get_component(diagnostic_b, view.objects[0], 1u), 81u);

    snapshot = world_snapshot_with_index(&view, 80u, 30u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(world_queue_full(&fixture, key_a, snapshot, 80u));
    break_world_snapshot_release(snapshot);
    snapshot = world_snapshot_with_index(&view, 91u, 31u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(world_queue_full(&fixture, key_b, snapshot, 91u));
    break_world_snapshot_release(snapshot);
    world_fixture_tick(&fixture);
    ASSERT_EQ(*(const u32 *)world_get_component(diagnostic_a, view.objects[0], 1u), 80u);
    ASSERT_EQ(*(const u32 *)world_get_component(diagnostic_b, view.objects[0], 1u), 91u);
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.applied_packets, 6u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_EQ(stats.need_full_packets, 0u);
    ASSERT_EQ(stats.bridge.completion_count, 0u);

    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 0u);
    ASSERT_EQ(view.closed, 3u);
    ASSERT_TRUE(view.diagnostic == NULL);
    ASSERT_TRUE(trace_contains(fixture.trace,
        "event=network_world_stats opened=3 closed=3 applied=6 need_full=0 rejected=0"));
    aspect_fixture_dispose(&fixture);
}

TEST(world_transport_open_failure_rolls_back_aspect_and_world) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView world;
    CoreAppNetAspectTestView aspect;
    BreakReplicationSessionBridgeStats bridge;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_rollback.port", true, true));
    world_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &world));
    ASSERT_TRUE(break_world_session_open(world.session, 0x740au));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, 0x740au));
    world_fixture_tick(&fixture);
    break_replication_session_bridge_stats(break_world_session_bridge(world.session), &bridge);
    ASSERT_EQ(bridge.connections, 1u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &world));
    ASSERT_EQ(world.open_count, 0u);
    ASSERT_EQ(world.opened, 0u);
    ASSERT_EQ(world.closed, 0u);
    ASSERT_TRUE(world.diagnostic == NULL);
    ASSERT_TRUE(core_app_net_transport_aspect_for_test(fixture.transport, &aspect));
    ASSERT_EQ(aspect.open_count, 0u);
    ASSERT_EQ(aspect.opened, 1u);
    ASSERT_EQ(aspect.closed, 1u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_stats opened=0 closed=0 refused=1"));
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_world_stats opened=0 closed=0"));
    aspect_fixture_dispose(&fixture);
}

TEST(world_adapter_created_rollback_drains_before_network_destroy) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    BreakWorldSnapshot *snapshot;
    const BreakConnectionKey key = 0x840du;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_created_rollback.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    snapshot = break_world_snapshot_build(view.authoritative, view.schemas, 20u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(world_queue_full(&fixture, key, snapshot, 73u));
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, key, BREAK_NET_MESSAGE_ID_PING,
                                         1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    core_app_net_transport_world_drain_for_test(fixture.transport, 20u);
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_TRUE(stats.control_pending);
    ASSERT_EQ(break_runtime_coordinator_state(fixture.world_coordinator), BREAK_RUNTIME_CREATED);

    ASSERT_EQ(fixture.hooks.destroy(fixture.hooks.user), BREAK_RUNTIME_TIMEOUT);
    ASSERT_TRUE(core_app_net_transport_world_adapter(fixture.transport) == adapter);
    ASSERT_TRUE(core_app_net_transport_reactor_for_test(fixture.transport) == fixture.reactor);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_TRUE(view.created);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_TRUE(stats.control_pending);
    ASSERT_TRUE(break_runtime_bus_kind_accepts(
        fixture.world_bus, BREAK_RUNTIME_WORLD_SESSION_CONTROL_KIND, 1u,
        sizeof(BreakRuntimeWorldCommand)));

    world_clear_outbound(&fixture);
    ASSERT_EQ(fixture.hooks.destroy(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(core_app_net_transport_world_adapter(fixture.transport) == NULL);
    ASSERT_TRUE(core_app_net_transport_reactor_for_test(fixture.transport) == NULL);
    break_world_snapshot_release(snapshot);
    break_runtime_coordinator_destroy(fixture.world_coordinator);
    fixture.world_coordinator = NULL;
    break_runtime_bus_destroy(fixture.world_bus);
    fixture.world_bus = NULL;
    aspect_fixture_dispose(&fixture);
}

TEST(world_adapter_failed_rollback_drains_before_network_destroy) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldSessionStats stats;
    BreakWorldSnapshot *snapshot;
    const BreakConnectionKey key = 0x840cu;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_failed_rollback.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    snapshot = break_world_snapshot_build(view.authoritative, view.schemas, 20u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(world_queue_full(&fixture, key, snapshot, 72u));
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_net_reactor_send(fixture.reactor, key, BREAK_NET_MESSAGE_ID_PING,
                                         1u, "x", 1u),
                  BREAK_NET_SEND_OK);
    }
    core_app_net_transport_world_drain_for_test(fixture.transport, 20u);
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_TRUE(stats.control_pending);
    ASSERT_EQ(break_runtime_coordinator_start(fixture.world_coordinator), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_coordinator_stop(fixture.world_coordinator), BREAK_RUNTIME_TIMEOUT);
    ASSERT_TRUE(core_app_net_transport_world_adapter(fixture.transport) == adapter);
    ASSERT_TRUE(core_app_net_transport_reactor_for_test(fixture.transport) == fixture.reactor);
    ASSERT_EQ(break_runtime_coordinator_fail(fixture.world_coordinator, BREAK_RUNTIME_FAILED),
              BREAK_RUNTIME_OK);

    ASSERT_EQ(fixture.hooks.destroy(fixture.hooks.user), BREAK_RUNTIME_TIMEOUT);
    ASSERT_TRUE(core_app_net_transport_world_adapter(fixture.transport) == adapter);
    ASSERT_TRUE(core_app_net_transport_reactor_for_test(fixture.transport) == fixture.reactor);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_TRUE(view.created);
    break_runtime_world_session_stats(adapter, &stats);
    ASSERT_TRUE(stats.control_pending);
    ASSERT_TRUE(break_runtime_bus_kind_accepts(
        fixture.world_bus, BREAK_RUNTIME_WORLD_SESSION_CONTROL_KIND, 1u,
        sizeof(BreakRuntimeWorldCommand)));
    world_clear_outbound(&fixture);
    ASSERT_EQ(fixture.hooks.destroy(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(core_app_net_transport_world_adapter(fixture.transport) == NULL);
    ASSERT_TRUE(core_app_net_transport_reactor_for_test(fixture.transport) == NULL);
    break_world_snapshot_release(snapshot);
    break_runtime_coordinator_destroy(fixture.world_coordinator);
    fixture.world_coordinator = NULL;
    break_runtime_bus_destroy(fixture.world_bus);
    fixture.world_bus = NULL;
    aspect_fixture_dispose(&fixture);
}

TEST(world_adapter_destroy_clears_pointer_before_network_timeout) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter_before_stop;
    BreakRuntimeWorldSession *adapter_after_stop;
    StepThreadArgs args;
    pthread_t thread;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_network_timeout.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, 0x840bu));
    adapter_before_stop = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_NOT_NULL(adapter_before_stop);
    ASSERT_EQ(break_runtime_coordinator_start(fixture.world_coordinator), BREAK_RUNTIME_OK);
    ASSERT_EQ(break_runtime_coordinator_stop(fixture.world_coordinator), BREAK_RUNTIME_OK);
    adapter_after_stop = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_TRUE(adapter_after_stop == NULL);
    ASSERT_TRUE(break_runtime_bus_kind_accepts(
        fixture.world_bus, BREAK_RUNTIME_WORLD_SESSION_CONTROL_KIND, 1u,
        sizeof(BreakRuntimeWorldCommand)));
    ASSERT_TRUE(break_net_reactor_step_delay_for_test(fixture.reactor, 1500u));
    memset(&args, 0, sizeof(args));
    args.reactor = fixture.reactor;
    ASSERT_EQ(pthread_create(&thread, NULL, step_thread_main, &args), 0);
    {
        const struct timespec pause = {0, 50000000L};
        nanosleep(&pause, NULL);
    }
    ASSERT_EQ(fixture.hooks.destroy(fixture.hooks.user), BREAK_RUNTIME_TIMEOUT);
    ASSERT_TRUE(core_app_net_transport_world_adapter(fixture.transport) == adapter_after_stop);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_FALSE(view.created);
    ASSERT_TRUE(view.session == NULL);
    ASSERT_TRUE(core_app_net_transport_reactor_for_test(fixture.transport) == fixture.reactor);
    ASSERT_EQ(fixture.hooks.destroy(fixture.hooks.user), BREAK_RUNTIME_TIMEOUT);
    core_app_net_transport_free(fixture.transport);
    ASSERT_EQ(pthread_join(thread, NULL), 0);
    ASSERT_TRUE(core_app_net_transport_reclaim_for_test(fixture.transport));
    fixture.transport = NULL;
    break_runtime_coordinator_destroy(fixture.world_coordinator);
    fixture.world_coordinator = NULL;
    break_runtime_bus_destroy(fixture.world_bus);
    fixture.world_bus = NULL;
    ASSERT_TRUE(adapter_after_stop == NULL);
    aspect_fixture_dispose(&fixture);
}

TEST(world_transport_destroy_releases_enabled_state) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_destroy.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, 0x840au));
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_TRUE(view.enabled);
    ASSERT_FALSE(view.created);
    ASSERT_TRUE(view.schemas == NULL);
    ASSERT_TRUE(view.authoritative == NULL);
    ASSERT_TRUE(view.diagnostic == NULL);
    ASSERT_TRUE(view.session == NULL);
    ASSERT_EQ(view.open_count, 0u);
    ASSERT_EQ(view.opened, 1u);
    ASSERT_EQ(view.closed, 1u);
    ASSERT_TRUE(core_app_net_transport_reactor_for_test(fixture.transport) == NULL);
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_world_stats opened=1 closed=1"));
    aspect_fixture_dispose(&fixture);
}

static void world_fixture_tick_with_index(AspectTransportFixture *fixture, u32 index) {
    const CoreAppSnapshotEntity entities[2] = {
        {index, 3u, 1.5f, -2.0f, 3.25f, 11u},
        {8u, 4u, -4.0f, 5.5f, 6.0f, 22u},
    };
    fixture->tick++;
    fixture->hooks.tick(fixture->hooks.user, fixture->tick, 9u, entities, 2u, 0u);
}

static void world_fixture_tick_level(AspectTransportFixture *fixture, u64 level, u32 index) {
    const CoreAppSnapshotEntity entities[2] = {
        {index, 3u, 1.5f, -2.0f, 3.25f, 11u},
        {8u, 4u, -4.0f, 5.5f, 6.0f, 22u},
    };
    fixture->tick++;
    fixture->hooks.tick(fixture->hooks.user, fixture->tick, level, entities, 2u, 0u);
}

static bool world_fixture_welcome(AspectTransportFixture *fixture, BreakConnectionKey key) {
    CoreAppNetConnectionTestView connection;
    int slot = core_app_net_transport_world_slot_for_test(fixture->transport, key);
    if (slot < 0 || !core_app_net_transport_authenticate_for_test(fixture->transport, key)) {
        return false;
    }
    world_fixture_tick(fixture);
    return core_app_net_transport_connection_for_test(fixture->transport, (u32)slot,
                                                      &connection) &&
           connection.authenticated;
}

static usize world_outbound_deltas_for(AspectTransportFixture *fixture, BreakConnectionKey key) {
    BreakConnectionKey outbound_key = 0u;
    BreakNetOwnedMessage message;
    usize count = 0u;
    while (break_net_reactor_poll_outbound_for_test(fixture->reactor, &outbound_key, &message) ==
           BREAK_NET_EVENT_OK) {
        if (outbound_key == key && message.message_id == BREAK_NET_MESSAGE_ID_WORLD_DELTA) {
            count++;
        }
        break_net_message_release(&message);
    }
    return count;
}

TEST(world_publication_default_off_creates_nothing) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView world;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_publication_off.port", false,
                                    false));
    ASSERT_TRUE(core_app_net_transport_world_publication(fixture.transport) == NULL);
    world_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_world_publication(fixture.transport) == NULL);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &world));
    ASSERT_EQ(world.snapshot_build_failures, 0u);
    ASSERT_EQ(world.publish_rejected, 0u);
    ASSERT_EQ(world.notice_overloads, 0u);
    ASSERT_TRUE(core_app_net_transport_world_publication(NULL) == NULL);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_publication_runtime_path_gates_on_auth_and_waits_for_ack) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakWorldSnapshotPublication *publication;
    BreakRuntimeWorldPublishProgress progress;
    BreakRuntimeWorldConnectionSnapshot snapshot;
    BreakWorldSessionStats stats;
    WorldAttempt initial;
    WorldAttempt delta;
    BreakWorldSnapshotLease lease;
    const BreakConnectionKey key = 0x940au;

    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_publication_on.port", true, false));
    publication = core_app_net_transport_world_publication(fixture.transport);
    ASSERT_NOT_NULL(publication);
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_NOT_NULL(adapter);
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_EQ(break_runtime_world_session_connection_snapshots(adapter, &snapshot, 1u), 1u);
    ASSERT_FALSE(snapshot.publish_ready);

    world_fixture_tick(&fixture);
    ASSERT_EQ(world_outbound_deltas_for(&fixture, key), 0u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.published_full_packets, 0u);

    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    world_fixture_tick(&fixture);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &initial));
    ASSERT_EQ(initial.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(initial.delta_id, 1u);
    ASSERT_EQ(break_runtime_world_session_connection_snapshots(adapter, &snapshot, 1u), 1u);
    ASSERT_TRUE(snapshot.publish_ready);
    ASSERT_NEQ(snapshot.completed_publication_epoch, 0u);
    ASSERT_EQ(break_world_snapshot_publication_acquire(publication, &lease),
              BREAK_WORLD_SNAPSHOT_ACQUIRE_OK);
    ASSERT_EQ(lease.publication_epoch, snapshot.completed_publication_epoch);
    ASSERT_EQ(lease.level_generation, 9u);
    ASSERT_EQ(break_world_snapshot_id(lease.snapshot), initial.target_snapshot_id);
    break_world_snapshot_lease_release(&lease);

    world_fixture_tick_with_index(&fixture, 99u);
    world_fixture_tick_with_index(&fixture, 100u);
    ASSERT_EQ(world_outbound_deltas_for(&fixture, key), 0u);
    ASSERT_TRUE(break_runtime_world_session_publish_progress(adapter, &progress));
    ASSERT_EQ(progress.dirty_connections, 0u);
    ASSERT_FALSE(progress.continuation_pending);

    ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, &initial));
    world_fixture_tick_with_index(&fixture, 101u);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &delta));
    ASSERT_EQ(delta.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(delta.delta_id, 2u);
    ASSERT_EQ(delta.base_snapshot_id, initial.target_snapshot_id);

    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    break_world_session_stats(view.session, &stats);
    ASSERT_EQ(stats.published_full_packets, 1u);
    ASSERT_EQ(stats.published_delta_packets, 1u);
    ASSERT_EQ(view.snapshot_build_failures, 0u);
    ASSERT_EQ(view.publish_rejected, 0u);
    ASSERT_EQ(view.notice_overloads, 0u);
    ASSERT_EQ(view.terminal_errors, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(core_app_net_transport_world_publication(fixture.transport) == NULL);
    aspect_fixture_dispose(&fixture);
}

TEST(world_publication_snapshot_build_failure_counts_and_recovers) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    WorldAttempt initial;
    const BreakConnectionKey key = 0x940bu;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_publication_fail.port", true,
                                    false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    core_app_net_transport_world_fail_next_build_for_test(fixture.transport);
    world_fixture_tick(&fixture);
    ASSERT_EQ(world_outbound_deltas_for(&fixture, key), 0u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.snapshot_build_failures, 1u);
    ASSERT_EQ(view.publish_rejected, 0u);
    world_fixture_tick(&fixture);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &initial));
    ASSERT_EQ(initial.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.snapshot_build_failures, 1u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_publication_restarted_tick_keeps_publishing) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    WorldAttempt initial;
    WorldAttempt next;
    const BreakConnectionKey key = 0x940cu;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_publication_tick.port", true,
                                    false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    fixture.tick = 40u;
    world_fixture_tick(&fixture);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &initial));
    ASSERT_EQ(initial.target_tick, 41u);
    ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, &initial));
    fixture.tick = 0u;
    world_fixture_tick_with_index(&fixture, 55u);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &next));
    ASSERT_EQ(next.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(next.target_tick, 42u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.publish_rejected, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_publication_legacy_switch_skips_runtime_notice) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldPublishProgress progress;
    BreakRuntimeWorldSessionStats stats;
    WorldAttempt initial;
    const BreakConnectionKey key = 0x940du;
    memset(&fixture, 0, sizeof(fixture));
    fixture.config.world_use_legacy_publish = true;
    ASSERT_TRUE(world_fixture_start_with(&fixture, "core_app_world_publication_legacy.port",
                                         true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    world_fixture_tick(&fixture);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &initial));
    ASSERT_EQ(initial.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(break_runtime_world_session_publish_progress(
        core_app_net_transport_world_adapter(fixture.transport), &progress));
    ASSERT_EQ(progress.observed_publication_epoch, 0u);
    break_runtime_world_session_stats(core_app_net_transport_world_adapter(fixture.transport),
                                      &stats);
    ASSERT_FALSE(stats.publish_pending);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.terminal_errors, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_publication_survives_adapter_destroy_timeout) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakWorldSnapshotPublication *publication;
    BreakWorldSnapshotLease lease;
    BreakWorldSnapshot *snapshot;
    const BreakConnectionKey key = 0x940eu;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_publication_timeout.port", true,
                                    false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_fixture_tick(&fixture);
    publication = core_app_net_transport_world_publication(fixture.transport);
    ASSERT_NOT_NULL(publication);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    snapshot = break_world_snapshot_build(view.authoritative, view.schemas, 20u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(world_queue_full(&fixture, key, snapshot, 74u));
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        (void)break_net_reactor_send(fixture.reactor, key, BREAK_NET_MESSAGE_ID_PING, 1u, "x",
                                     1u);
    }
    core_app_net_transport_world_drain_for_test(fixture.transport, 20u);
    ASSERT_EQ(fixture.hooks.destroy(fixture.hooks.user), BREAK_RUNTIME_TIMEOUT);
    ASSERT_TRUE(core_app_net_transport_world_publication(fixture.transport) == publication);
    ASSERT_EQ(break_world_snapshot_publication_acquire(publication, &lease),
              BREAK_WORLD_SNAPSHOT_ACQUIRE_OK);
    break_world_snapshot_lease_release(&lease);
    world_clear_outbound(&fixture);
    ASSERT_EQ(fixture.hooks.destroy(fixture.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(core_app_net_transport_world_publication(fixture.transport) == NULL);
    break_world_snapshot_release(snapshot);
    break_runtime_coordinator_destroy(fixture.world_coordinator);
    fixture.world_coordinator = NULL;
    break_runtime_bus_destroy(fixture.world_bus);
    fixture.world_bus = NULL;
    aspect_fixture_dispose(&fixture);
}

TEST(world_publication_reopen_starts_unready_with_new_epoch) {
    AspectTransportFixture fixture;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldConnectionSnapshot snapshot;
    WorldAttempt attempt;
    u64 old_epoch = 0u;
    const BreakConnectionKey key = 0x940fu;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_publication_reopen.port", true,
                                    false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    world_fixture_tick(&fixture);
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_TRUE(break_runtime_world_session_connection_snapshots(adapter, &snapshot, 1u) == 1u);
    ASSERT_TRUE(snapshot.publish_ready);
    ASSERT_TRUE(break_runtime_world_session_connection_epoch(adapter, key, &old_epoch));
    ASSERT_NOT_NULL(core_app_net_transport_world_reopen_for_test(fixture.transport, key));
    ASSERT_TRUE(break_runtime_world_session_connection_snapshots(adapter, &snapshot, 1u) == 1u);
    ASSERT_NEQ(snapshot.connection_epoch, old_epoch);
    ASSERT_FALSE(snapshot.publish_ready);
    world_clear_outbound(&fixture);
    world_fixture_tick(&fixture);
    ASSERT_TRUE(break_runtime_world_session_connection_snapshots(adapter, &snapshot, 1u) == 1u);
    ASSERT_TRUE(snapshot.publish_ready);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempt.delta_id, 1u);
    core_app_net_transport_world_disconnect_for_test(fixture.transport, key);
    ASSERT_EQ(break_runtime_world_session_connection_snapshots(adapter, NULL, 0u), 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_publication_notice_overload_recovers_next_tick) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldCommand stale;
    WorldAttempt initial;
    const BreakConnectionKey key = 0x9410u;
    u32 queued = 0u;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_publication_overload.port", true,
                                    false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    memset(&stale, 0, sizeof(stale));
    stale.kind = BREAK_RUNTIME_WORLD_COMMAND_ACK;
    stale.connection_key = key;
    stale.connection_epoch = UINT64_C(0xFFFF);
    stale.level_generation = 9u;
    stale.delta_id = 1u;
    stale.target_snapshot_id = 1u;
    stale.target_tick = 1u;
    while (core_app_net_transport_world_submit(fixture.transport, &stale, 0u) ==
           BREAK_RUNTIME_OK) {
        ASSERT_TRUE(++queued < 1024u);
    }
    ASSERT_TRUE(queued != 0u);
    world_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.notice_overloads, 1u);
    ASSERT_EQ(world_outbound_deltas_for(&fixture, key), 0u);
    world_fixture_tick(&fixture);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &initial));
    ASSERT_EQ(initial.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.notice_overloads, 1u);
    ASSERT_EQ(view.publish_rejected, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_publication_level_advance_rebaselines_and_republishes_full) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldConnectionSnapshot snapshot;
    BreakWorldSnapshotPublication *publication;
    BreakWorldSnapshotLease lease;
    WorldAttempt initial;
    WorldAttempt rebased;
    WorldAttempt next;
    const BreakConnectionKey key = 0x9411u;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_publication_level.port", true,
                                    false));
    publication = core_app_net_transport_world_publication(fixture.transport);
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_NOT_NULL(publication);
    ASSERT_NOT_NULL(adapter);
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    world_fixture_tick_level(&fixture, 9u, 7u);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &initial));
    ASSERT_EQ(initial.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, &initial));
    world_clear_outbound(&fixture);

    world_fixture_tick_level(&fixture, 10u, 7u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.level_generation, 10u);
    ASSERT_EQ(break_world_session_level_generation(view.session), 10u);
    ASSERT_EQ(view.level_rebaselines, 1u);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &rebased));
    ASSERT_EQ(rebased.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(rebased.delta_id, 1u);
    ASSERT_EQ(break_runtime_world_session_connection_snapshots(adapter, &snapshot, 1u), 1u);
    ASSERT_TRUE(snapshot.publish_ready);
    ASSERT_EQ(break_world_snapshot_publication_acquire(publication, &lease),
              BREAK_WORLD_SNAPSHOT_ACQUIRE_OK);
    ASSERT_EQ(lease.level_generation, 10u);
    ASSERT_EQ(break_world_snapshot_id(lease.snapshot), rebased.target_snapshot_id);
    break_world_snapshot_lease_release(&lease);

    ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, &rebased));
    world_fixture_tick_level(&fixture, 10u, 31u);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &next));
    ASSERT_EQ(next.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(next.base_snapshot_id, rebased.target_snapshot_id);
    ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, &next));

    world_fixture_tick_level(&fixture, 9u, 32u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.level_generation, 10u);
    ASSERT_EQ(view.level_rebaselines, 1u);
    ASSERT_EQ(view.publish_rejected, 0u);
    ASSERT_EQ(view.terminal_errors, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_publication_level_advance_resumes_after_submit_overload) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldCommand stale;
    WorldAttempt initial;
    WorldAttempt rebased;
    u32 queued = 0u;
    const BreakConnectionKey key = 0x9412u;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_level_overload.port", true,
                                    false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    world_fixture_tick_level(&fixture, 9u, 7u);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &initial));
    ASSERT_EQ(initial.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, &initial));
    world_clear_outbound(&fixture);

    /* Saturate the adapter queue so the rebaseline submit overloads this tick. */
    memset(&stale, 0, sizeof(stale));
    stale.kind = BREAK_RUNTIME_WORLD_COMMAND_ACK;
    stale.connection_key = key;
    stale.connection_epoch = UINT64_C(0xFFFF);
    stale.level_generation = 9u;
    stale.delta_id = 1u;
    stale.target_snapshot_id = 1u;
    stale.target_tick = 1u;
    while (core_app_net_transport_world_submit(fixture.transport, &stale, 0u) ==
           BREAK_RUNTIME_OK) {
        ASSERT_TRUE(++queued < 1024u);
    }
    ASSERT_TRUE(queued != 0u);

    world_fixture_tick_level(&fixture, 10u, 7u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.level_generation, 9u);
    ASSERT_EQ(view.level_rebaselines, 0u);

    world_fixture_tick_level(&fixture, 10u, 7u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.level_generation, 10u);
    ASSERT_EQ(view.level_rebaselines, 1u);
    ASSERT_EQ(break_world_session_level_generation(view.session), 10u);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &rebased));
    ASSERT_EQ(rebased.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(rebased.delta_id, 1u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* A rebaseline can reach the Session from a drain the transport did not make
 * itself (a queued command completed by tick drain or publish). The transport
 * must resync its level from the Session instead of keeping the old one for the
 * rest of the tick, or OPEN/CLOSE and the publish notice go out stale. */
TEST(world_publication_level_resyncs_from_session_after_foreign_rebaseline) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldCommand rebase;
    WorldAttempt initial;
    WorldAttempt rebased;
    const BreakConnectionKey key = 0x9413u;
    const BreakConnectionKey late = 0x9414u;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_level_resync.port", true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    world_fixture_tick_level(&fixture, 9u, 7u);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &initial));
    ASSERT_EQ(initial.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, &initial));
    world_clear_outbound(&fixture);

    /* Queue a rebaseline the transport did not originate, then tick at the old
     * level: a drain inside this tick applies it to the Session. */
    memset(&rebase, 0, sizeof(rebase));
    rebase.kind = BREAK_RUNTIME_WORLD_COMMAND_REBASELINE;
    rebase.level_generation = 11u;
    ASSERT_EQ(core_app_net_transport_world_submit(fixture.transport, &rebase, 0u),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, late));
    world_fixture_tick_level(&fixture, 9u, 7u);

    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(break_world_session_level_generation(view.session), 11u);
    ASSERT_EQ(view.level_generation, 11u);
    ASSERT_EQ(view.level_rebaselines, 1u);
    /* The connection that arrived in the stale window must not be refused. */
    ASSERT_EQ(view.open_count, 2u);
    ASSERT_EQ(view.terminal_errors, 0u);

    /* The rebaselined full for the welcomed connection goes out in this same
     * tick (publish runs after the drain that applied the rebaseline). */
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &rebased));
    ASSERT_EQ(rebased.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(rebased.delta_id, 1u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.level_generation, 11u);
    ASSERT_EQ(view.level_rebaselines, 1u);
    ASSERT_EQ(view.publish_rejected, 0u);
    ASSERT_EQ(view.terminal_errors, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* Collects every complete World attempt queued for `key`, in send order.
 * Fragments of one attempt are queued back to back, so a new delta_id
 * starts a new reassembly. Messages for other keys or ids are dropped. */
static usize world_collect_attempts(AspectTransportFixture *fixture, BreakConnectionKey key,
                                    WorldAttempt *out, usize capacity) {
    CoreAppNetWorldTestView view;
    BreakReplicationReassembler *reassembler = NULL;
    u64 stream_epoch;
    u64 current = 0u;
    usize count = 0u;
    if (!core_app_net_transport_world_for_test(fixture->transport, &view) || !view.created) return 0u;
    stream_epoch = break_world_session_stream_epoch(1u, break_schema_hash(view.schemas),
                                                    view.level_generation);
    for (;;) {
        BreakConnectionKey outbound_key = 0u;
        BreakNetOwnedMessage outbound;
        BreakReplicationFragment fragment;
        u8 *payload = NULL;
        usize payload_size = 0u;
        if (break_net_reactor_poll_outbound_for_test(fixture->reactor, &outbound_key,
                                                     &outbound) != BREAK_NET_EVENT_OK) {
            break;
        }
        if (outbound_key != key || outbound.message_id != BREAK_NET_MESSAGE_ID_WORLD_DELTA ||
            break_replication_wire_decode(outbound.data, outbound.size, &fragment) !=
                BREAK_REPLICATION_FRAGMENT_OK) {
            break_net_message_release(&outbound);
            continue;
        }
        if (!reassembler || fragment.delta_id != current) {
            break_replication_reassembler_destroy(reassembler);
            reassembler = break_replication_reassembler_create(stream_epoch);
            current = fragment.delta_id;
        }
        if (reassembler &&
            break_replication_reassembler_push(reassembler, &fragment, &payload, &payload_size) ==
                BREAK_REPLICATION_REASSEMBLY_COMPLETE) {
            BreakWorldDeltaWire decoded;
            if (count < capacity &&
                break_world_delta_wire_decode(payload, payload_size, &decoded) ==
                    BREAK_WORLD_DELTA_WIRE_OK) {
                memset(&out[count], 0, sizeof(out[count]));
                out[count].delta_id = fragment.delta_id;
                out[count].kind = decoded.kind;
                out[count].base_snapshot_id = decoded.base_snapshot_id;
                out[count].target_snapshot_id = decoded.target_snapshot_id;
                out[count].target_tick = decoded.target_tick;
                world_attempt_read_prediction(&out[count], &decoded);
                count++;
                break_world_delta_wire_clear(&decoded);
            }
            break_replication_reassembly_free(payload);
        }
        break_net_message_release(&outbound);
    }
    break_replication_reassembler_destroy(reassembler);
    return count;
}

static bool world_prediction_start(AspectTransportFixture *fixture, const char *name,
                                   bool world_enabled, bool prediction_enabled) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->config.prediction = prediction_enabled;
    return world_fixture_start_with(fixture, name, world_enabled, false);
}

static bool world_prediction_read(World *world, Entity slot, i32 *out_position,
                                  i32 *out_velocity, u32 *out_flags) {
    const i32 *position = (const i32 *)world_get_component(world, slot, 7u);
    const i32 *velocity = (const i32 *)world_get_component(world, slot, 8u);
    const u32 *flags = (const u32 *)world_get_component(world, slot, 9u);
    if (!position || !velocity || !flags) return false;
    *out_position = *position;
    *out_velocity = *velocity;
    *out_flags = *flags;
    return true;
}

/* Component 10 of a slot entity; false when the entity does not carry it. */
static bool world_prediction_read_identity(World *world, Entity slot, u64 *out_identity) {
    const void *identity = world_get_component(world, slot, 10u);
    if (!identity) return false;
    memcpy(out_identity, identity, sizeof(*out_identity));
    return true;
}

/* Components 11 (y) and 12 (vy) of a slot entity; false when it lacks them. */
static bool world_prediction_read_y(World *world, Entity slot, i32 *out_y, i32 *out_vy) {
    const i32 *y = (const i32 *)world_get_component(world, slot, 11u);
    const i32 *vy = (const i32 *)world_get_component(world, slot, 12u);
    if (!y || !vy) return false;
    *out_y = *y;
    *out_vy = *vy;
    return true;
}

static bool world_prediction_slot_is_zero(World *world, Entity slot) {
    i32 position = 1;
    i32 velocity = 1;
    i32 y = 1;
    i32 vy = 1;
    u32 flags = 1u;
    u64 identity = 1u;
    return world_prediction_read(world, slot, &position, &velocity, &flags) && position == 0 &&
           velocity == 0 && flags == 0u && world_prediction_read_identity(world, slot, &identity) &&
           identity == 0u && world_prediction_read_y(world, slot, &y, &vy) && y == 0 && vy == 0;
}

static i32 world_prediction_state_i32(const u8 *bytes) {
    return (i32)((u32)bytes[0] | ((u32)bytes[1] << 8u) | ((u32)bytes[2] << 16u) |
                 ((u32)bytes[3] << 24u));
}

/* The body after `count` inputs from rest, computed with
 * core_app_prediction_step: out_state is x, vx, y, vy. accels_y may be NULL
 * (ay = 0). */
static bool world_prediction_expect_xy(const i32 *accels_x, const i32 *accels_y, u32 count,
                                       i32 out_state[4]) {
    u8 state[CORE_APP_PREDICTION_STATE_BYTES] = {0};
    for (u32 i = 0u; i < count; ++i) {
        const u32 bits = (u32)accels_x[i];
        const u32 bits_y = accels_y ? (u32)accels_y[i] : 0u;
        const u8 input[CORE_APP_PREDICTION_INPUT_BYTES] = {
            (u8)bits,   (u8)(bits >> 8u),   (u8)(bits >> 16u),   (u8)(bits >> 24u),
            (u8)bits_y, (u8)(bits_y >> 8u), (u8)(bits_y >> 16u), (u8)(bits_y >> 24u)};
        if (!core_app_prediction_step(NULL, state, input, state)) return false;
    }
    for (u32 i = 0u; i < 4u; ++i) out_state[i] = world_prediction_state_i32(state + 4u * i);
    return true;
}

static bool world_prediction_expect(const i32 *accels, u32 count, i32 *out_position,
                                    i32 *out_velocity) {
    i32 state[4] = {0, 0, 0, 0};
    if (!world_prediction_expect_xy(accels, NULL, count, state)) return false;
    *out_position = state[0];
    *out_velocity = state[1];
    return true;
}

static u64 world_prediction_base_schema_hash(void) {
    const u32 flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES;
    const BreakComponentSchema schemas[] = {
        {1u, 1u, sizeof(u32), _Alignof(u32), flags, NULL, NULL},
        {2u, 1u, sizeof(u32), _Alignof(u32), flags, NULL, NULL},
        {3u, 1u, sizeof(f32), _Alignof(f32), flags, NULL, NULL},
        {4u, 1u, sizeof(f32), _Alignof(f32), flags, NULL, NULL},
        {5u, 1u, sizeof(f32), _Alignof(f32), flags, NULL, NULL},
        {6u, 1u, sizeof(u32), _Alignof(u32), flags, NULL, NULL},
    };
    BreakComponentSchemaRegistry *registry = break_schema_registry_create();
    u64 hash = 0u;
    bool ok = registry != NULL;
    for (u32 i = 0u; ok && i < sizeof(schemas) / sizeof(schemas[0]); ++i) {
        ok = break_schema_register(registry, &schemas[i]) == BREAK_SCHEMA_OK;
    }
    if (ok) hash = break_schema_hash(registry);
    break_schema_registry_destroy(registry);
    return hash;
}

TEST(world_prediction_slots_exist_only_in_combined_mode) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    bool started, viewed, layout = true, components = true, objects_clean = true;
    usize entity_count = 0u;
    u32 slot_count = 0u;
    bool schemas_present = false;
    bool destroyed;
    bool world_started, world_viewed, world_schema_absent = false, world_destroyed;
    usize world_entity_count = 0u;
    u32 world_slot_count = 1u;
    u64 world_hash = 0u;
    bool prediction_started, prediction_viewed, prediction_destroyed;
    bool prediction_no_world = false;
    u32 prediction_slot_count = 1u;
    const u64 base_hash = world_prediction_base_schema_hash();

    started = world_prediction_start(&fixture, "core_app_world_prediction_combined.port", true,
                                     true);
    viewed = started && core_app_net_transport_world_for_test(fixture.transport, &view) &&
             view.created;
    if (viewed) {
        slot_count = view.prediction_slot_count;
        entity_count = break_world_entity_count(view.authoritative);
        schemas_present = break_schema_lookup(view.schemas, 7u) &&
                          break_schema_lookup(view.schemas, 8u) &&
                          break_schema_lookup(view.schemas, 9u) &&
                          break_schema_lookup(view.schemas, 7u)->size == sizeof(i32) &&
                          break_schema_lookup(view.schemas, 8u)->size == sizeof(i32) &&
                          break_schema_lookup(view.schemas, 9u)->size == sizeof(u32) &&
                          break_schema_lookup(view.schemas, 10u) &&
                          break_schema_lookup(view.schemas, 10u)->size == sizeof(u64) &&
                          break_schema_lookup(view.schemas, 11u) &&
                          break_schema_lookup(view.schemas, 11u)->size == sizeof(i32) &&
                          break_schema_lookup(view.schemas, 12u) &&
                          break_schema_lookup(view.schemas, 12u)->size == sizeof(i32);
        for (u32 i = 0u; i < 8u; ++i) {
            Entity slot = view.prediction_slots[i];
            layout = layout && slot.index == 3u + i && slot.generation == 1u;
            components = components && world_prediction_slot_is_zero(view.authoritative, slot);
            for (ComponentType component = 1u; component <= 6u; ++component) {
                components = components &&
                             world_get_component(view.authoritative, slot, component) == NULL;
            }
        }
        for (u32 i = 0u; i < 2u; ++i) {
            for (ComponentType component = 7u; component <= 12u; ++component) {
                objects_clean = objects_clean && world_get_component(view.authoritative,
                                                                     view.objects[i],
                                                                     component) == NULL;
            }
        }
    }
    destroyed = started && transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    world_started = world_prediction_start(&fixture, "core_app_world_prediction_world_only.port",
                                           true, false);
    world_viewed = world_started &&
                   core_app_net_transport_world_for_test(fixture.transport, &view) &&
                   view.created;
    if (world_viewed) {
        world_slot_count = view.prediction_slot_count;
        world_entity_count = break_world_entity_count(view.authoritative);
        world_schema_absent = break_schema_lookup(view.schemas, 7u) == NULL &&
                              break_schema_lookup(view.schemas, 8u) == NULL &&
                              break_schema_lookup(view.schemas, 9u) == NULL &&
                              break_schema_lookup(view.schemas, 10u) == NULL &&
                              break_schema_lookup(view.schemas, 11u) == NULL &&
                              break_schema_lookup(view.schemas, 12u) == NULL &&
                              view.authoritative->component_sizes[7] == 0u &&
                              view.authoritative->component_sizes[10] == 0u &&
                              view.authoritative->component_sizes[11] == 0u &&
                              view.authoritative->component_sizes[12] == 0u;
        world_hash = break_schema_hash(view.schemas);
    }
    world_destroyed = world_started && transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    prediction_started = world_prediction_start(
        &fixture, "core_app_world_prediction_prediction_only.port", false, true);
    prediction_viewed = prediction_started &&
                        core_app_net_transport_world_for_test(fixture.transport, &view);
    if (prediction_viewed) {
        prediction_slot_count = view.prediction_slot_count;
        prediction_no_world = view.authoritative == NULL && view.schemas == NULL;
    }
    prediction_destroyed = prediction_started && transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(started);
    ASSERT_TRUE(viewed);
    ASSERT_EQ(slot_count, 8u);
    ASSERT_EQ(entity_count, 10u);
    ASSERT_TRUE(schemas_present);
    ASSERT_TRUE(layout);
    ASSERT_TRUE(components);
    ASSERT_TRUE(objects_clean);
    ASSERT_TRUE(destroyed);
    ASSERT_TRUE(world_started);
    ASSERT_TRUE(world_viewed);
    ASSERT_EQ(world_slot_count, 0u);
    ASSERT_EQ(world_entity_count, 2u);
    ASSERT_TRUE(world_schema_absent);
    ASSERT_NEQ(base_hash, 0u);
    ASSERT_EQ(world_hash, base_hash);
    ASSERT_TRUE(world_destroyed);
    ASSERT_TRUE(prediction_started);
    ASSERT_TRUE(prediction_viewed);
    ASSERT_EQ(prediction_slot_count, 0u);
    ASSERT_TRUE(prediction_no_world);
    ASSERT_TRUE(prediction_destroyed);
}

/* Opens two authenticated connections with prediction open on both, applies
 * (ax, ay) = (3, -2), (3, -2) on the first and (-2, 5) on the second, and
 * syncs the World. */
static bool world_prediction_two_bodies(AspectTransportFixture *fixture, const char *name,
                                        BreakConnectionKey key_a, BreakConnectionKey key_b,
                                        int *out_slot_a, int *out_slot_b) {
    if (!world_prediction_start(fixture, name, true, true) || !world_fixture_open(fixture, key_a) ||
        !break_net_reactor_enqueue_opened_for_test(fixture->reactor, key_b)) {
        return false;
    }
    world_fixture_tick(fixture);
    if (!world_fixture_welcome(fixture, key_a) || !world_fixture_welcome(fixture, key_b)) {
        return false;
    }
    *out_slot_a = core_app_net_transport_world_slot_for_test(fixture->transport, key_a);
    *out_slot_b = core_app_net_transport_world_slot_for_test(fixture->transport, key_b);
    if (*out_slot_a < 0 || *out_slot_b < 0 || *out_slot_a == *out_slot_b ||
        !core_app_net_transport_prediction_open_for_test(fixture->transport, key_a) ||
        !core_app_net_transport_prediction_open_for_test(fixture->transport, key_b) ||
        !core_app_net_transport_prediction_apply_for_test(fixture->transport, key_a, 3, -2, 0) ||
        !core_app_net_transport_prediction_apply_for_test(fixture->transport, key_a, 3, -2, 0) ||
        !core_app_net_transport_prediction_apply_for_test(fixture->transport, key_b, -2, 5, 0)) {
        return false;
    }
    core_app_net_transport_world_prediction_sync_for_test(fixture->transport);
    return true;
}

TEST(world_prediction_slots_mirror_each_connection_state) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    static const i32 accels_a[] = {3, 3};
    static const i32 accels_a_y[] = {-2, -2};
    static const i32 accels_b[] = {-2};
    static const i32 accels_b_y[] = {5};
    const BreakConnectionKey key_a = 0x2b0au;
    const BreakConnectionKey key_b = 0x3b0au;
    int slot_a = -1;
    int slot_b = -1;
    i32 expect_a[4] = {0, 0, 0, 0};
    i32 expect_b[4] = {0, 0, 0, 0};
    i32 position_a = 0, velocity_a = 0, position_b = 0, velocity_b = 0;
    i32 y_a = 0, vy_a = 0, y_b = 0, vy_b = 0;
    u32 flags_a = 0u, flags_b = 0u;
    bool ready, read_a = false, read_b = false, others_zero = true;
    bool out_of_range_refused = false, unknown_refused = false;
    usize full_size = 0u;
    bool encoded = false;
    bool destroyed;
    const bool expected = world_prediction_expect_xy(accels_a, accels_a_y, 2u, expect_a) &&
                          world_prediction_expect_xy(accels_b, accels_b_y, 1u, expect_b);

    ready = world_prediction_two_bodies(&fixture, "core_app_world_prediction_mirror.port", key_a,
                                        key_b, &slot_a, &slot_b) &&
            core_app_net_transport_world_for_test(fixture.transport, &view) && view.created &&
            view.prediction_slot_count == 8u;
    if (ready) {
        BreakWorldSnapshot *snapshot;
        u8 *wire = NULL;
        read_a = world_prediction_read(view.authoritative, view.prediction_slots[slot_a],
                                       &position_a, &velocity_a, &flags_a) &&
                 world_prediction_read_y(view.authoritative, view.prediction_slots[slot_a], &y_a,
                                         &vy_a);
        read_b = world_prediction_read(view.authoritative, view.prediction_slots[slot_b],
                                       &position_b, &velocity_b, &flags_b) &&
                 world_prediction_read_y(view.authoritative, view.prediction_slots[slot_b], &y_b,
                                         &vy_b);
        for (int i = 0; i < 8; ++i) {
            if (i == slot_a || i == slot_b) continue;
            others_zero = others_zero &&
                          world_prediction_slot_is_zero(view.authoritative,
                                                        view.prediction_slots[i]);
        }
        unknown_refused =
            !core_app_net_transport_prediction_apply_for_test(fixture.transport, 0x4b0au, 1, 0, 0) &&
            !core_app_net_transport_prediction_open_for_test(fixture.transport, 0x4b0au);
        out_of_range_refused =
            !core_app_net_transport_prediction_apply_for_test(fixture.transport, key_a, 9, 0, 0);
        snapshot = break_world_snapshot_build(view.authoritative, view.schemas, 1u);
        encoded = snapshot != NULL && world_encode_full(snapshot, view.level_generation, &wire,
                                                        &full_size);
        break_world_snapshot_release(snapshot);
        free(wire);
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(expected);
    ASSERT_EQ(expect_a[0], 9);
    ASSERT_EQ(expect_a[1], 6);
    ASSERT_EQ(expect_a[2], -6);
    ASSERT_EQ(expect_a[3], -4);
    ASSERT_EQ(expect_b[0], -2);
    ASSERT_EQ(expect_b[1], -2);
    ASSERT_EQ(expect_b[2], 5);
    ASSERT_EQ(expect_b[3], 5);
    ASSERT_TRUE(ready);
    ASSERT_TRUE(read_a);
    ASSERT_TRUE(read_b);
    ASSERT_EQ(position_a, expect_a[0]);
    ASSERT_EQ(velocity_a, expect_a[1]);
    ASSERT_EQ(y_a, expect_a[2]);
    ASSERT_EQ(vy_a, expect_a[3]);
    ASSERT_EQ(flags_a, 1u);
    ASSERT_EQ(position_b, expect_b[0]);
    ASSERT_EQ(velocity_b, expect_b[1]);
    ASSERT_EQ(y_b, expect_b[2]);
    ASSERT_EQ(vy_b, expect_b[3]);
    ASSERT_EQ(flags_b, 1u);
    ASSERT_TRUE(others_zero);
    ASSERT_TRUE(unknown_refused);
    ASSERT_TRUE(out_of_range_refused);
    ASSERT_TRUE(encoded);
    ASSERT_TRUE(full_size <= 64u * 64u);
    ASSERT_TRUE(destroyed);
}

TEST(world_prediction_slot_resets_on_close_and_keeps_its_handle) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView before;
    CoreAppNetWorldTestView after;
    static const i32 accels_b[] = {-2};
    static const i32 accels_b_y[] = {5};
    static const u8 unknown[1] = {0u};
    const BreakConnectionKey key_a = 0x2c0au;
    const BreakConnectionKey key_b = 0x3c0au;
    int slot_a = -1;
    int slot_b = -1;
    i32 expect_b[4] = {0, 0, 0, 0};
    i32 position_b = 0, velocity_b = 0, y_b = 0, vy_b = 0;
    u32 flags_b = 0u;
    bool ready, closed = false, viewed = false, a_zero = false, read_b = false;
    bool same_handles = false, same_count = false;
    bool destroyed;
    const bool expected = world_prediction_expect_xy(accels_b, accels_b_y, 1u, expect_b);
    memset(&before, 0, sizeof(before));
    memset(&after, 0, sizeof(after));

    ready = world_prediction_two_bodies(&fixture, "core_app_world_prediction_close.port", key_a,
                                        key_b, &slot_a, &slot_b) &&
            core_app_net_transport_world_for_test(fixture.transport, &before) && before.created;
    if (ready) {
        CoreAppNetConnectionTestView connection;
        closed = break_net_reactor_enqueue_message_for_test(fixture.reactor, key_a, 0x7f00u, 1u,
                                                            unknown, sizeof(unknown));
        if (closed) world_fixture_tick(&fixture);
        closed = closed &&
                 core_app_net_transport_connection_for_test(fixture.transport, (u32)slot_a,
                                                            &connection) &&
                 !connection.authenticated;
        viewed = core_app_net_transport_world_for_test(fixture.transport, &after);
        if (viewed) {
            a_zero = world_prediction_slot_is_zero(after.authoritative,
                                                   after.prediction_slots[slot_a]);
            read_b = world_prediction_read(after.authoritative, after.prediction_slots[slot_b],
                                           &position_b, &velocity_b, &flags_b) &&
                     world_prediction_read_y(after.authoritative, after.prediction_slots[slot_b],
                                             &y_b, &vy_b);
            same_handles = memcmp(before.prediction_slots, after.prediction_slots,
                                  sizeof(before.prediction_slots)) == 0;
            same_count = break_world_entity_count(after.authoritative) == 10u;
        }
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(expected);
    ASSERT_TRUE(ready);
    ASSERT_TRUE(closed);
    ASSERT_TRUE(viewed);
    ASSERT_TRUE(a_zero);
    ASSERT_TRUE(read_b);
    ASSERT_EQ(position_b, expect_b[0]);
    ASSERT_EQ(velocity_b, expect_b[1]);
    ASSERT_EQ(y_b, expect_b[2]);
    ASSERT_EQ(vy_b, expect_b[3]);
    ASSERT_EQ(flags_b, 1u);
    ASSERT_TRUE(same_handles);
    ASSERT_EQ(after.prediction_slots[slot_a].index, before.prediction_slots[slot_a].index);
    ASSERT_EQ(after.prediction_slots[slot_a].generation,
              before.prediction_slots[slot_a].generation);
    ASSERT_TRUE(same_count);
    ASSERT_TRUE(destroyed);
}

/* Inputs applied before a tick reach the full published in that tick without
 * the sync seam: the tick itself copies the bodies in before publishing. */
TEST(world_prediction_tick_publishes_inputs_applied_before_it) {
    AspectTransportFixture fixture;
    WorldAttempt full;
    static const i32 accels[] = {2, 2, -1};
    const BreakConnectionKey key = 0x2d0au;
    int slot = -1;
    i32 expect_position = 0, expect_velocity = 0;
    bool ready, collected = false, others_zero = true;
    bool destroyed;
    const bool expected = world_prediction_expect(accels, 3u, &expect_position, &expect_velocity);
    memset(&full, 0, sizeof(full));

    ready = world_prediction_start(&fixture, "core_app_world_prediction_order.port", true, true) &&
            world_fixture_open(&fixture, key) && world_fixture_welcome(&fixture, key);
    if (ready) {
        slot = core_app_net_transport_world_slot_for_test(fixture.transport, key);
        ready = slot >= 0 &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key);
        for (u32 i = 0u; ready && i < 3u; ++i) {
            ready = core_app_net_transport_prediction_apply_for_test(fixture.transport, key,
                                                                     accels[i], 0, 0);
        }
    }
    if (ready) {
        world_clear_outbound(&fixture);
        world_fixture_tick(&fixture);
        collected = world_collect_attempt(&fixture, key, NULL, 0u, &full);
        for (int i = 0; i < 8; ++i) {
            if (i == slot) continue;
            others_zero = others_zero && full.prediction_seen[i] == WORLD_SLOT_SEEN_ALL &&
                          full.prediction_values[i][0] == 0u &&
                          full.prediction_values[i][1] == 0u &&
                          full.prediction_values[i][2] == 0u &&
                          full.prediction_values[i][4] == 0u &&
                          full.prediction_values[i][5] == 0u;
        }
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(expected);
    ASSERT_EQ(expect_position, 9);
    ASSERT_EQ(expect_velocity, 3);
    ASSERT_TRUE(ready);
    ASSERT_TRUE(collected);
    ASSERT_EQ(full.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(full.prediction_seen[slot], WORLD_SLOT_SEEN_ALL);
    ASSERT_EQ((i32)full.prediction_values[slot][0], expect_position);
    ASSERT_EQ((i32)full.prediction_values[slot][1], expect_velocity);
    ASSERT_EQ(full.prediction_values[slot][2], 1u);
    ASSERT_EQ(full.prediction_values[slot][4], 0u);
    ASSERT_EQ(full.prediction_values[slot][5], 0u);
    ASSERT_TRUE(others_zero);
    ASSERT_TRUE(destroyed);
}

/* A body driven on both axes reaches the full of that tick with y in
 * component 11 and vy in component 12; every unopened slot carries 0 there. */
TEST(world_prediction_full_carries_the_y_axis_of_each_slot) {
    AspectTransportFixture fixture;
    WorldAttempt full;
    static const i32 accels_x[] = {2, 2, -1};
    static const i32 accels_y[] = {-3, 1, -4};
    const BreakConnectionKey key = 0x2e0au;
    int slot = -1;
    i32 expect[4] = {0, 0, 0, 0};
    bool ready, collected = false, others_zero = true;
    bool destroyed;
    const bool expected = world_prediction_expect_xy(accels_x, accels_y, 3u, expect);
    memset(&full, 0, sizeof(full));

    ready = world_prediction_start(&fixture, "core_app_world_prediction_y.port", true, true) &&
            world_fixture_open(&fixture, key) && world_fixture_welcome(&fixture, key);
    if (ready) {
        slot = core_app_net_transport_world_slot_for_test(fixture.transport, key);
        ready = slot >= 0 &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key);
        for (u32 i = 0u; ready && i < 3u; ++i) {
            ready = core_app_net_transport_prediction_apply_for_test(fixture.transport, key,
                                                                     accels_x[i], accels_y[i], 0);
        }
    }
    if (ready) {
        world_clear_outbound(&fixture);
        world_fixture_tick(&fixture);
        collected = world_collect_attempt(&fixture, key, NULL, 0u, &full);
        for (int i = 0; i < 8; ++i) {
            if (i == slot) continue;
            others_zero = others_zero && full.prediction_seen[i] == WORLD_SLOT_SEEN_ALL &&
                          full.prediction_values[i][4] == 0u &&
                          full.prediction_values[i][5] == 0u;
        }
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(expected);
    ASSERT_EQ(expect[0], 9);
    ASSERT_EQ(expect[1], 3);
    ASSERT_EQ(expect[2], -11);
    ASSERT_EQ(expect[3], -6);
    ASSERT_TRUE(ready);
    ASSERT_TRUE(collected);
    ASSERT_EQ(full.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(full.prediction_seen[slot], WORLD_SLOT_SEEN_ALL);
    ASSERT_EQ((i32)full.prediction_values[slot][0], expect[0]);
    ASSERT_EQ((i32)full.prediction_values[slot][1], expect[1]);
    ASSERT_EQ(full.prediction_values[slot][2], 1u);
    ASSERT_EQ((i32)full.prediction_values[slot][4], expect[2]);
    ASSERT_EQ((i32)full.prediction_values[slot][5], expect[3]);
    ASSERT_TRUE(others_zero);
    ASSERT_TRUE(destroyed);
}

/* Prediction opens with the TLS connection, before AUTH. Until the slot's
 * connection authenticates it syncs as 0 in components 7..12, even if its
 * body moved on both axes, and
 * reports its body with flag 1 only afterwards. */
TEST(world_prediction_unauthenticated_slot_syncs_as_empty) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    CoreAppNetConnectionTestView connection;
    static const i32 accels[] = {3};
    static const i32 accels_y[] = {-2};
    const BreakConnectionKey key = 0x2f0au;
    int slot = -1;
    i32 expect[4] = {0, 0, 0, 0};
    i32 position = 1, velocity = 1, y = 1, vy = 1;
    u32 flags = 1u;
    bool ready, unauthenticated = false, before_zero = false;
    bool welcomed = false, read_after = false;
    bool destroyed;
    const bool expected = world_prediction_expect_xy(accels, accels_y, 1u, expect);

    ready = world_prediction_start(&fixture, "core_app_world_prediction_unauth.port", true,
                                   true) &&
            world_fixture_open(&fixture, key);
    if (ready) {
        slot = core_app_net_transport_world_slot_for_test(fixture.transport, key);
        ready = slot >= 0 &&
                core_app_net_transport_prediction_apply_for_test(fixture.transport, key, 3, -2, 0);
    }
    if (ready) {
        unauthenticated = core_app_net_transport_connection_for_test(
                              fixture.transport, (u32)slot, &connection) &&
                          !connection.authenticated;
        core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
        before_zero = core_app_net_transport_world_for_test(fixture.transport, &view) &&
                      world_prediction_slot_is_zero(view.authoritative,
                                                    view.prediction_slots[slot]);
        welcomed = world_fixture_welcome(&fixture, key);
        core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
        read_after = core_app_net_transport_world_for_test(fixture.transport, &view) &&
                     world_prediction_read(view.authoritative, view.prediction_slots[slot],
                                           &position, &velocity, &flags) &&
                     world_prediction_read_y(view.authoritative, view.prediction_slots[slot], &y,
                                             &vy);
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(expected);
    ASSERT_TRUE(ready);
    ASSERT_TRUE(unauthenticated);
    ASSERT_TRUE(before_zero);
    ASSERT_TRUE(welcomed);
    ASSERT_TRUE(read_after);
    ASSERT_EQ(expect[2], -2);
    ASSERT_EQ(position, expect[0]);
    ASSERT_EQ(velocity, expect[1]);
    ASSERT_EQ(y, expect[2]);
    ASSERT_EQ(vy, expect[3]);
    ASSERT_EQ(flags, 1u);
    ASSERT_TRUE(destroyed);
}

/* A pending World open that the adapter rejects inside the tick's drain runs
 * after that tick's sync. The observer asked for a full, so the same tick
 * publishes one, and it must already show the released slot as 0 in
 * components 7..12, although its body had moved on both axes. */
TEST(world_prediction_rejected_pending_open_publishes_a_cleared_slot) {
    AspectTransportFixture fixture;
    CoreAppNetConnectionTestView connection;
    WorldAttempt full;
    const BreakConnectionKey observer_key = UINT64_C(0x50000002e);
    const BreakConnectionKey rejected_key = UINT64_C(0x60000002e);
    int rejected_slot = -1;
    bool ready, pending = false, released = false, collected = false;
    bool destroyed;
    memset(&full, 0, sizeof(full));

    ready = world_prediction_start(&fixture, "core_app_world_prediction_reject.port", true,
                                   true) &&
            world_fixture_open(&fixture, observer_key) &&
            world_fixture_welcome(&fixture, observer_key);
    if (ready) {
        WorldAttempt first;
        world_clear_outbound(&fixture);
        world_fixture_tick(&fixture);
        ready = world_collect_attempt(&fixture, observer_key, NULL, 0u, &first) &&
                first.kind == BREAK_WORLD_DELTA_WIRE_FULL &&
                world_send_control(&fixture, observer_key, BREAK_WORLD_SESSION_CONTROL_NEED_FULL,
                                   NULL);
        world_clear_outbound(&fixture);
        ready = ready && world_make_control_pending(&fixture, observer_key, 90u);
    }
    if (ready) {
        (void)core_app_net_transport_world_open_for_test(fixture.transport, rejected_key);
        rejected_slot = core_app_net_transport_world_slot_for_test(fixture.transport,
                                                                   rejected_key);
        ready = rejected_slot >= 0 &&
                core_app_net_transport_authenticate_for_test(fixture.transport, rejected_key) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport,
                                                                rejected_key) &&
                core_app_net_transport_prediction_apply_for_test(fixture.transport,
                                                                 rejected_key, 3, -2, 0);
        pending = ready &&
                  core_app_net_transport_connection_for_test(fixture.transport,
                                                             (u32)rejected_slot, &connection) &&
                  connection.world_admission_pending;
    }
    if (pending) {
        break_runtime_world_session_set_next_connection_epoch_for_test(
            core_app_net_transport_world_adapter(fixture.transport), 0u);
        world_clear_outbound(&fixture);
        world_fixture_tick(&fixture);
        released = core_app_net_transport_connection_for_test(fixture.transport,
                                                              (u32)rejected_slot, &connection) &&
                   connection.key == 0u && !connection.world_admission_pending;
        collected = world_collect_attempt(&fixture, observer_key, NULL, 0u, &full);
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(ready);
    ASSERT_TRUE(pending);
    ASSERT_TRUE(released);
    ASSERT_TRUE(collected);
    ASSERT_EQ(full.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(full.prediction_seen[rejected_slot], WORLD_SLOT_SEEN_ALL);
    ASSERT_EQ(full.prediction_values[rejected_slot][0], 0u);
    ASSERT_EQ(full.prediction_values[rejected_slot][1], 0u);
    ASSERT_EQ(full.prediction_values[rejected_slot][2], 0u);
    ASSERT_EQ(full.prediction_values[rejected_slot][4], 0u);
    ASSERT_EQ(full.prediction_values[rejected_slot][5], 0u);
    ASSERT_TRUE(destroyed);
}

static i32 world_interest_step_toward(i32 at, i32 to) {
    i32 step = to - at;
    if (step > CORE_APP_PREDICTION_MAX_ACCEL) step = CORE_APP_PREDICTION_MAX_ACCEL;
    if (step < -CORE_APP_PREDICTION_MAX_ACCEL) step = -CORE_APP_PREDICTION_MAX_ACCEL;
    return step;
}

/* Moves the body of `key` from rest at (from_x, from_y) to rest at
 * (to_x, to_y) through the prediction apply seam: every input (ax, ay) is
 * followed by (-ax, -ay), and both axes move in the same inputs. */
static bool world_interest_move_xyz(CoreAppNetTransport *transport, BreakConnectionKey key,
                                    i32 from_x, i32 from_y, i32 from_z, i32 to_x, i32 to_y,
                                    i32 to_z) {
    i32 at_x = from_x;
    i32 at_y = from_y;
    i32 at_z = from_z;
    while (at_x != to_x || at_y != to_y || at_z != to_z) {
        const i32 step_x = world_interest_step_toward(at_x, to_x);
        const i32 step_y = world_interest_step_toward(at_y, to_y);
        const i32 step_z = world_interest_step_toward(at_z, to_z);
        if (!core_app_net_transport_prediction_apply_for_test(transport, key, step_x, step_y,
                                                              step_z) ||
            !core_app_net_transport_prediction_apply_for_test(transport, key, -step_x,
                                                              -step_y, -step_z)) {
            return false;
        }
        at_x += step_x;
        at_y += step_y;
        at_z += step_z;
    }
    return true;
}

/* world_interest_move_xyz with z at 0. */
static bool world_interest_move_xy(CoreAppNetTransport *transport, BreakConnectionKey key,
                                   i32 from_x, i32 from_y, i32 to_x, i32 to_y) {
    return world_interest_move_xyz(transport, key, from_x, from_y, 0, to_x, to_y, 0);
}

/* world_interest_move_xy along x with y at 0. */
static bool world_interest_move(CoreAppNetTransport *transport, BreakConnectionKey key, i32 from,
                                i32 to) {
    return world_interest_move_xy(transport, key, from, 0, to, 0);
}

static bool world_interest_expect_keep(void *user, const BreakWorldSnapshot *snapshot,
                                       Entity entity) {
    const u32 slots = *(const u32 *)user;
    (void)snapshot;
    if (entity.index < 3u || entity.index >= 3u + CORE_APP_NET_MAX_CONNECTIONS) return true;
    return ((slots >> (entity.index - 3u)) & 1u) != 0u;
}

/* Id of `snapshot` reduced to the fixed objects and the slot entities in the
 * `slots` mask; 0 when the view cannot be built. */
static u64 world_interest_expected_id(const BreakWorldSnapshot *snapshot, u32 slots) {
    BreakWorldSnapshot *view = break_world_snapshot_filter(snapshot, world_interest_expect_keep,
                                                           &slots);
    u64 id = view ? break_world_snapshot_id(view) : 0u;
    break_world_snapshot_release(view);
    return id;
}

typedef struct WorldInterestExpectedView {
    u32 slots;
    u32 self_slot;
} WorldInterestExpectedView;

static bool world_interest_expected_keep_view(void *user, const BreakWorldSnapshot *snapshot,
                                              Entity entity) {
    WorldInterestExpectedView *expected = (WorldInterestExpectedView *)user;
    return world_interest_expect_keep(&expected->slots, snapshot, entity);
}

static bool world_interest_expected_keep_component(void *user,
                                                   const BreakWorldSnapshot *snapshot,
                                                   Entity entity, ComponentType component) {
    const WorldInterestExpectedView *expected = (const WorldInterestExpectedView *)user;
    (void)snapshot;
    if (component != 10u) return true;
    if (expected->self_slot >= CORE_APP_NET_MAX_CONNECTIONS) return false;
    return entity.index == 3u + expected->self_slot && entity.generation == 1u;
}

static u64 world_interest_expected_identity_id(const BreakWorldSnapshot *snapshot, u32 slots,
                                               u32 self_slot) {
    WorldInterestExpectedView expected = {slots, self_slot};
    BreakWorldSnapshotViewFilter filter = {0};
    BreakWorldSnapshot *view;
    u64 id;
    filter.keep_entity = world_interest_expected_keep_view;
    filter.keep_component = world_interest_expected_keep_component;
    filter.user = &expected;
    view = break_world_snapshot_filter_view(snapshot, &filter);
    id = view ? break_world_snapshot_id(view) : 0u;
    break_world_snapshot_release(view);
    return id;
}

static u32 self_only_snapshot_mismatches(const BreakWorldSnapshot *snapshot,
                                         const CoreAppNetWorldTestView *server,
                                         int own_slot, u64 own_id) {
    u32 mismatches = 0u;
    for (u32 i = 0u; i < server->prediction_slot_count; ++i) {
        const void *bytes = NULL;
        usize size = 0u;
        const bool present = break_world_snapshot_component_bytes(
            snapshot, server->prediction_slots[i], 10u, &bytes, &size);
        if ((int)i == own_slot) {
            if (!present || size != sizeof(own_id)) {
                mismatches++;
            } else {
                u64 actual = 0u;
                memcpy(&actual, bytes, sizeof(actual));
                if (actual != own_id) mismatches++;
            }
        } else if (present) {
            mismatches++;
        }
    }
    return mismatches;
}

static u32 self_only_world_mismatches(World *world, u32 own_slot, u64 own_id) {
    u32 mismatches = 0u;
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        const Entity entity = {3u + i, 1u};
        const u64 *identity = (const u64 *)world_get_component(world, entity, 10u);
        if (i == own_slot) {
            if (!identity || *identity != own_id) mismatches++;
        } else if (identity) {
            mismatches++;
        }
    }
    return mismatches;
}

/* Collects the last complete World attempt queued for each of `keys`; every
 * other outbound message is dropped. complete[i] tells whether keys[i] got one. */
static void world_interest_collect(AspectTransportFixture *fixture, const BreakConnectionKey *keys,
                                   usize count, WorldAttempt *out, bool *complete) {
    CoreAppNetWorldTestView view;
    BreakReplicationReassembler *reassemblers[CORE_APP_NET_MAX_CONNECTIONS] = {NULL};
    u64 current[CORE_APP_NET_MAX_CONNECTIONS] = {0u};
    u64 stream_epoch;
    for (usize i = 0u; i < count; ++i) complete[i] = false;
    if (count > CORE_APP_NET_MAX_CONNECTIONS ||
        !core_app_net_transport_world_for_test(fixture->transport, &view) || !view.created) {
        return;
    }
    stream_epoch = break_world_session_stream_epoch(1u, break_schema_hash(view.schemas),
                                                    view.level_generation);
    for (;;) {
        BreakConnectionKey outbound_key = 0u;
        BreakNetOwnedMessage outbound;
        BreakReplicationFragment fragment;
        u8 *payload = NULL;
        usize payload_size = 0u;
        usize k = count;
        if (break_net_reactor_poll_outbound_for_test(fixture->reactor, &outbound_key,
                                                     &outbound) != BREAK_NET_EVENT_OK) {
            break;
        }
        for (usize i = 0u; i < count; ++i) {
            if (keys[i] == outbound_key) k = i;
        }
        if (k == count || outbound.message_id != BREAK_NET_MESSAGE_ID_WORLD_DELTA ||
            break_replication_wire_decode(outbound.data, outbound.size, &fragment) !=
                BREAK_REPLICATION_FRAGMENT_OK) {
            break_net_message_release(&outbound);
            continue;
        }
        if (!reassemblers[k] || fragment.delta_id != current[k]) {
            break_replication_reassembler_destroy(reassemblers[k]);
            reassemblers[k] = break_replication_reassembler_create(stream_epoch);
            current[k] = fragment.delta_id;
        }
        if (reassemblers[k] &&
            break_replication_reassembler_push(reassemblers[k], &fragment, &payload,
                                               &payload_size) ==
                BREAK_REPLICATION_REASSEMBLY_COMPLETE) {
            BreakWorldDeltaWire decoded;
            if (break_world_delta_wire_decode(payload, payload_size, &decoded) ==
                BREAK_WORLD_DELTA_WIRE_OK) {
                memset(&out[k], 0, sizeof(out[k]));
                out[k].delta_id = fragment.delta_id;
                out[k].kind = decoded.kind;
                out[k].base_snapshot_id = decoded.base_snapshot_id;
                out[k].target_snapshot_id = decoded.target_snapshot_id;
                out[k].target_tick = decoded.target_tick;
                world_attempt_read_prediction(&out[k], &decoded);
                complete[k] = true;
                break_world_delta_wire_clear(&decoded);
            }
            break_replication_reassembly_free(payload);
        }
        break_net_message_release(&outbound);
    }
    for (usize i = 0u; i < count; ++i) break_replication_reassembler_destroy(reassemblers[i]);
}

/* Starts a combined World + prediction transport with `radius`, opens
 * `count` connections, authenticates them, moves their bodies to
 * (xs[i], ys[i], zs[i]) (z 0 when zs is NULL) and clears the outbound
 * queue. The next tick publishes a full to each. */
static bool world_interest_bodies_xyz(AspectTransportFixture *fixture, const char *name,
                                      bool reliable, u32 radius, u32 count,
                                      const BreakConnectionKey *keys, const i32 *xs,
                                      const i32 *ys, const i32 *zs, int *slots) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->config.prediction = true;
    fixture->config.world_reliable_publish = reliable;
    fixture->config.prediction_interest_radius = radius;
    if (count > CORE_APP_NET_MAX_CONNECTIONS ||
        !world_fixture_start_with(fixture, name, true, false)) {
        return false;
    }
    for (u32 i = 0u; i < count; ++i) {
        if (!break_net_reactor_enqueue_opened_for_test(fixture->reactor, keys[i])) return false;
    }
    world_fixture_tick(fixture);
    for (u32 i = 0u; i < count; ++i) {
        slots[i] = core_app_net_transport_world_slot_for_test(fixture->transport, keys[i]);
        if (slots[i] < 0 ||
            !core_app_net_transport_authenticate_for_test(fixture->transport, keys[i]) ||
            !core_app_net_transport_prediction_open_for_test(fixture->transport, keys[i])) {
            return false;
        }
    }
    world_fixture_tick(fixture);
    for (u32 i = 0u; i < count; ++i) {
        CoreAppNetConnectionTestView connection;
        if (!core_app_net_transport_connection_for_test(fixture->transport, (u32)slots[i],
                                                        &connection) ||
            !connection.authenticated ||
            !world_interest_move_xyz(fixture->transport, keys[i], 0, 0, 0, xs[i], ys[i],
                                     zs ? zs[i] : 0)) {
            return false;
        }
    }
    world_clear_outbound(fixture);
    return true;
}

static bool world_interest_bodies_xy(AspectTransportFixture *fixture, const char *name,
                                     bool reliable, u32 radius, u32 count,
                                     const BreakConnectionKey *keys, const i32 *xs,
                                     const i32 *ys, int *slots) {
    return world_interest_bodies_xyz(fixture, name, reliable, radius, count, keys, xs, ys, NULL,
                                     slots);
}

/* world_interest_bodies_xy with three bodies, every one at y 0. */
static bool world_interest_three_bodies(AspectTransportFixture *fixture, const char *name,
                                        bool reliable, u32 radius,
                                        const BreakConnectionKey keys[3], const i32 positions[3],
                                        int slots[3]) {
    static const i32 ys[3] = {0, 0, 0};
    return world_interest_bodies_xy(fixture, name, reliable, radius, 3u, keys, positions, ys,
                                    slots);
}

/* With radius 10 and bodies at 0, 5 and 100, each connection's full holds
 * the 2 fixed objects, its own slot and the occupied slots within 10 of it. */
TEST(world_prediction_interest_full_keeps_fixed_objects_own_and_near_slots) {
    AspectTransportFixture fixture;
    WorldAttempt fulls[3];
    bool complete[3] = {false, false, false};
    const BreakConnectionKey keys[3] = {0x7a01u, 0x7a02u, 0x7a03u};
    const i32 positions[3] = {0, 5, 100};
    int slots[3] = {-1, -1, -1};
    u32 bits[3] = {0u, 0u, 0u};
    bool ready, destroyed;
    memset(fulls, 0, sizeof(fulls));

    ready = world_interest_three_bodies(&fixture, "core_app_world_interest_full.port", false,
                                        10u, keys, positions, slots);
    if (ready) {
        world_fixture_tick(&fixture);
        world_interest_collect(&fixture, keys, 3u, fulls, complete);
        for (u32 i = 0u; i < 3u; ++i) bits[i] = 1u << (u32)slots[i];
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(ready);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_TRUE(complete[i]);
        ASSERT_EQ(fulls[i].kind, BREAK_WORLD_DELTA_WIRE_FULL);
    }
    ASSERT_EQ(fulls[0].entities_created, 4u);
    ASSERT_EQ(fulls[0].slots_created, bits[0] | bits[1]);
    ASSERT_EQ(fulls[1].entities_created, 4u);
    ASSERT_EQ(fulls[1].slots_created, bits[0] | bits[1]);
    ASSERT_EQ(fulls[2].entities_created, 3u);
    ASSERT_EQ(fulls[2].slots_created, bits[2]);
    ASSERT_EQ((i32)fulls[0].prediction_values[slots[1]][0], 5);
    ASSERT_EQ(fulls[0].prediction_values[slots[1]][2], 1u);
    ASSERT_TRUE(destroyed);
}

/* Radius 5 with A at (0,0), B at (3,4), C at (4,4) and D at (5,0). B and D
 * are exactly 5 from A and C is sqrt(32) away, so A's full holds B and D and
 * not C. B and D see every slot; C sees B (1 away) and D (sqrt(17)) but not
 * A. D also catches y read from x: at (5,5) it would leave A's view. */
static const i32 k_interest_2d_xs[4] = {0, 3, 4, 5};
static const i32 k_interest_2d_ys[4] = {0, 4, 4, 0};

/* The slot mask each of the four bodies above should see, by index. */
static u32 world_interest_2d_mask(const int slots[4], u32 viewer) {
    static const u32 visible[4] = {0xbu, 0xfu, 0xeu, 0xfu};
    u32 mask = 0u;
    for (u32 other = 0u; other < 4u; ++other) {
        if ((visible[viewer] >> other) & 1u) mask |= 1u << (u32)slots[other];
    }
    return mask;
}

TEST(world_prediction_interest_full_culls_by_the_2d_distance) {
    AspectTransportFixture fixture;
    WorldAttempt fulls[4];
    bool complete[4] = {false, false, false, false};
    const BreakConnectionKey keys[4] = {0x7c01u, 0x7c02u, 0x7c03u, 0x7c04u};
    int slots[4] = {-1, -1, -1, -1};
    u32 masks[4] = {0u, 0u, 0u, 0u};
    bool ready, destroyed;
    memset(fulls, 0, sizeof(fulls));

    ready = world_interest_bodies_xy(&fixture, "core_app_world_interest_2d.port", false, 5u, 4u,
                                     keys, k_interest_2d_xs, k_interest_2d_ys, slots);
    if (ready) {
        world_fixture_tick(&fixture);
        world_interest_collect(&fixture, keys, 4u, fulls, complete);
        for (u32 i = 0u; i < 4u; ++i) masks[i] = world_interest_2d_mask(slots, i);
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(ready);
    for (u32 i = 0u; i < 4u; ++i) {
        ASSERT_TRUE(complete[i]);
        ASSERT_EQ(fulls[i].kind, BREAK_WORLD_DELTA_WIRE_FULL);
        ASSERT_EQ(fulls[i].slots_created, masks[i]);
    }
    ASSERT_EQ((i32)fulls[0].prediction_values[slots[1]][0], 3);
    ASSERT_EQ((i32)fulls[0].prediction_values[slots[1]][4], 4);
    ASSERT_EQ((i32)fulls[0].prediction_values[slots[3]][0], 5);
    ASSERT_EQ((i32)fulls[0].prediction_values[slots[3]][4], 0);
    ASSERT_EQ((i32)fulls[2].prediction_values[slots[2]][0], 4);
    ASSERT_EQ((i32)fulls[2].prediction_values[slots[2]][4], 4);
    ASSERT_TRUE(destroyed);
}

/* Radius 3 with A at (0,0,0), B at (1,2,2) and C at (2,2,2). B is exactly 3
 * from A and C is sqrt(12) away, so A sees B and not C; B sees both and C
 * sees only B. A two-axis distance would put C sqrt(8) from A, inside. */
TEST(world_prediction_interest_full_culls_by_the_3d_distance) {
    static const i32 xs[3] = {0, 1, 2};
    static const i32 ys[3] = {0, 2, 2};
    static const i32 zs[3] = {0, 2, 2};
    static const u32 visible[3] = {0x3u, 0x7u, 0x6u};
    AspectTransportFixture fixture;
    WorldAttempt fulls[3];
    bool complete[3] = {false, false, false};
    const BreakConnectionKey keys[3] = {0x7d01u, 0x7d02u, 0x7d03u};
    int slots[3] = {-1, -1, -1};
    u32 masks[3] = {0u, 0u, 0u};
    bool ready, destroyed;
    memset(fulls, 0, sizeof(fulls));

    ready = world_interest_bodies_xyz(&fixture, "core_app_world_interest_3d.port", false, 3u, 3u,
                                      keys, xs, ys, zs, slots);
    if (ready) {
        world_fixture_tick(&fixture);
        world_interest_collect(&fixture, keys, 3u, fulls, complete);
        for (u32 i = 0u; i < 3u; ++i) {
            for (u32 other = 0u; other < 3u; ++other) {
                if ((visible[i] >> other) & 1u) masks[i] |= 1u << (u32)slots[other];
            }
        }
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(ready);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_TRUE(complete[i]);
        ASSERT_EQ(fulls[i].kind, BREAK_WORLD_DELTA_WIRE_FULL);
        ASSERT_EQ(fulls[i].slots_created, masks[i]);
    }
    ASSERT_TRUE(destroyed);
}

/* Without a radius (the default 0) every connection still receives all 2 + 8
 * entities, however far apart the bodies are. */
TEST(world_prediction_interest_unset_publishes_every_slot) {
    AspectTransportFixture fixture;
    WorldAttempt fulls[3];
    bool complete[3] = {false, false, false};
    const BreakConnectionKey keys[3] = {0x7b01u, 0x7b02u, 0x7b03u};
    const i32 positions[3] = {0, 5, 100};
    int slots[3] = {-1, -1, -1};
    bool ready, destroyed;
    memset(fulls, 0, sizeof(fulls));

    ready = world_interest_three_bodies(&fixture, "core_app_world_interest_unset.port", false, 0u,
                                        keys, positions, slots);
    if (ready) {
        world_fixture_tick(&fixture);
        world_interest_collect(&fixture, keys, 3u, fulls, complete);
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(ready);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_TRUE(complete[i]);
        ASSERT_EQ(fulls[i].kind, BREAK_WORLD_DELTA_WIRE_FULL);
        ASSERT_EQ(fulls[i].entities_created, 10u);
        ASSERT_EQ(fulls[i].slots_created, 0xffu);
    }
    ASSERT_TRUE(destroyed);
}

/* Without a radius the reliable log path does not cull: every connection
 * receives all 2 + 8 entities. */
TEST(world_prediction_interest_unset_leaves_the_reliable_path_unfiltered) {
    AspectTransportFixture fixture;
    WorldAttempt fulls[3];
    bool complete[3] = {false, false, false};
    const BreakConnectionKey keys[3] = {0x7c01u, 0x7c02u, 0x7c03u};
    const i32 positions[3] = {0, 5, 100};
    int slots[3] = {-1, -1, -1};
    bool ready, reliable = false, destroyed;
    memset(fulls, 0, sizeof(fulls));

    ready = world_interest_three_bodies(&fixture, "core_app_world_interest_reliable.port", true,
                                        0u, keys, positions, slots);
    if (ready) {
        CoreAppNetWorldTestView view;
        reliable = core_app_net_transport_world_for_test(fixture.transport, &view) &&
                   view.reliable;
        world_fixture_tick(&fixture);
        world_interest_collect(&fixture, keys, 3u, fulls, complete);
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(ready);
    ASSERT_TRUE(reliable);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_TRUE(complete[i]);
        ASSERT_EQ(fulls[i].kind, BREAK_WORLD_DELTA_WIRE_FULL);
        ASSERT_EQ(fulls[i].entities_created, 10u);
        ASSERT_EQ(fulls[i].slots_created, 0xffu);
    }
    ASSERT_TRUE(destroyed);
}

static void world_interest_refusal_config(CoreAppNetTransportConfig *config) {
    memset(config, 0, sizeof(*config));
    config->bind = "127.0.0.1:0";
    config->tls_cert = "c";
    config->tls_key = "k";
    config->psk_env = k_psk_env;
    config->port_file = "p";
    config->world_replication = true;
    config->prediction = true;
}

/* The legacy per-slot publish has no cull either; create refuses a radius
 * together with it. */
TEST(world_prediction_interest_refuses_the_legacy_publish) {
    CoreAppNetTransportConfig config;
    CoreAppNetTransport *legacy_radius, *legacy_only, *radius_only;
    world_interest_refusal_config(&config);
    config.world_use_legacy_publish = true;
    config.prediction_interest_radius = 10u;
    legacy_radius = core_app_net_transport_create(&config);
    config.prediction_interest_radius = 0u;
    legacy_only = core_app_net_transport_create(&config);
    config.world_use_legacy_publish = false;
    config.prediction_interest_radius = 10u;
    radius_only = core_app_net_transport_create(&config);
    core_app_net_transport_free(legacy_radius);
    core_app_net_transport_free(legacy_only);
    core_app_net_transport_free(radius_only);
    ASSERT_TRUE(legacy_radius == NULL);
    ASSERT_NOT_NULL(legacy_only);
    ASSERT_NOT_NULL(radius_only);
}

/* The physical radius and the same-group filter cull in the same place as
 * prediction_interest_radius, so the legacy publish refuses them as well. */
TEST(interest_culls_refuse_the_legacy_publish) {
    CoreAppNetTransportConfig config;
    CoreAppNetTransport *level_radius, *same_group, *level_reliable, *group_reliable;
    world_interest_refusal_config(&config);
    config.world_use_legacy_publish = true;
    config.level_users = true;
    config.level_user_interest_radius = 5u;
    level_radius = core_app_net_transport_create(&config);
    config.world_use_legacy_publish = false;
    level_reliable = core_app_net_transport_create(&config);
    world_interest_refusal_config(&config);
    config.world_use_legacy_publish = true;
    config.prediction_interest_same_group = true;
    same_group = core_app_net_transport_create(&config);
    config.world_use_legacy_publish = false;
    group_reliable = core_app_net_transport_create(&config);
    core_app_net_transport_free(level_radius);
    core_app_net_transport_free(same_group);
    core_app_net_transport_free(level_reliable);
    core_app_net_transport_free(group_reliable);
    ASSERT_TRUE(level_radius == NULL);
    ASSERT_TRUE(same_group == NULL);
    ASSERT_NOT_NULL(level_reliable);
    ASSERT_NOT_NULL(group_reliable);
}

/* The reliable log path culls each connection's epochs, so create accepts a
 * radius together with the reliable publish, up to the maximum, and still
 * accepts reliable without a radius. The radius keeps its prerequisites and
 * the legacy refusal on the reliable path too. */
TEST(world_prediction_interest_accepts_the_reliable_publish) {
    CoreAppNetTransportConfig config;
    CoreAppNetTransport *reliable_radius, *reliable_max_radius, *reliable_only;
    CoreAppNetTransport *reliable_over_max, *reliable_without_prediction, *reliable_legacy;
    world_interest_refusal_config(&config);
    config.world_reliable_publish = true;
    config.prediction_interest_radius = 10u;
    reliable_radius = core_app_net_transport_create(&config);
    config.prediction_interest_radius = CORE_APP_NET_PREDICTION_INTEREST_RADIUS_MAX;
    reliable_max_radius = core_app_net_transport_create(&config);
    config.prediction_interest_radius = CORE_APP_NET_PREDICTION_INTEREST_RADIUS_MAX + 1u;
    reliable_over_max = core_app_net_transport_create(&config);
    config.prediction_interest_radius = 0u;
    reliable_only = core_app_net_transport_create(&config);
    config.prediction_interest_radius = 10u;
    config.prediction = false;
    reliable_without_prediction = core_app_net_transport_create(&config);
    config.prediction = true;
    config.world_use_legacy_publish = true;
    reliable_legacy = core_app_net_transport_create(&config);
    core_app_net_transport_free(reliable_radius);
    core_app_net_transport_free(reliable_max_radius);
    core_app_net_transport_free(reliable_over_max);
    core_app_net_transport_free(reliable_only);
    core_app_net_transport_free(reliable_without_prediction);
    core_app_net_transport_free(reliable_legacy);
    ASSERT_NOT_NULL(reliable_radius);
    ASSERT_NOT_NULL(reliable_max_radius);
    ASSERT_TRUE(reliable_over_max == NULL);
    ASSERT_NOT_NULL(reliable_only);
    ASSERT_TRUE(reliable_without_prediction == NULL);
    ASSERT_TRUE(reliable_legacy == NULL);
}

TEST(prediction_ids_exist_without_client_view) {
    AspectTransportFixture fixture;
    const BreakConnectionKey keys[3] = {0x7e01u, 0x7e02u, 0x7e03u};
    const i32 positions[3] = {0, 5, 100};
    int slots[3] = {-1, -1, -1};
    ASSERT_TRUE(world_interest_three_bodies(&fixture, "core_app_prediction_ids.port", false,
                                            10u, keys, positions, slots));
    CoreAppNetWorldTestView view;
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_NOT_NULL(view.prediction_ids);
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        BreakNetEntityId id = 0u;
        u32 world_key = 0u;
        Entity entity = ENTITY_NULL;
        ASSERT_EQ(break_net_entity_map_id(view.prediction_ids, 1u,
                                          view.prediction_slots[i], &id),
                  BREAK_NET_ENTITY_OK);
        ASSERT_TRUE(id != 0u);
        ASSERT_EQ(break_net_entity_map_entity(view.prediction_ids, id, &world_key, &entity),
                  BREAK_NET_ENTITY_OK);
        ASSERT_EQ(world_key, 1u);
        ASSERT_EQ(entity.index, view.prediction_slots[i].index);
        ASSERT_EQ(entity.generation, view.prediction_slots[i].generation);
    }
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

static void prediction_scope_unbound_slot_culls(bool reliable) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view = {0};
    const BreakConnectionKey keys[3] = {0x7e01u, 0x7e02u, 0x7e03u};
    const i32 positions[3] = {0, 5, 100};
    int slots[3] = {-1, -1, -1};
    bool ready = world_interest_three_bodies(&fixture,
        reliable ? "core_app_scope_unbound_reliable.port" : "core_app_scope_unbound_legacy.port",
        reliable, 10u, keys, positions, slots);
    bool before_has = false, after_own = false, after_released = false, after_far = false;
    bool mapped = false, released_ok = false, destroyed;
    BreakWorldSnapshot *snapshot = NULL;
    BreakWorldSnapshot *before = NULL;
    BreakWorldSnapshot *after = NULL;
    BreakNetEntityId released = 0u;
    if (ready) {
        core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
        if (core_app_net_transport_world_for_test(fixture.transport, &view)) {
            snapshot = break_world_snapshot_build(view.authoritative, view.schemas, fixture.tick + 1u);
        }
        if (snapshot) {
            before = core_app_net_transport_world_prediction_view_for_test(
                fixture.transport, keys[1], snapshot);
            before_has = before && break_world_snapshot_has_entity(before,
                view.prediction_slots[slots[1]]);
            mapped = break_net_entity_map_id(view.prediction_ids, 1u,
                view.prediction_slots[slots[1]], &released) == BREAK_NET_ENTITY_OK;
            released_ok = mapped &&
                break_net_entity_map_release(view.prediction_ids, released) == BREAK_NET_ENTITY_OK;
            after = core_app_net_transport_world_prediction_view_for_test(
                fixture.transport, keys[1], snapshot);
            if (after) {
                after_own = break_world_snapshot_has_entity(after, view.prediction_slots[slots[0]]);
                after_released = break_world_snapshot_has_entity(after,
                    view.prediction_slots[slots[1]]);
                after_far = break_world_snapshot_has_entity(after, view.prediction_slots[slots[2]]);
            }
        }
    }
    break_world_snapshot_release(before);
    break_world_snapshot_release(after);
    break_world_snapshot_release(snapshot);
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);
    ASSERT_TRUE(ready);
    ASSERT_NOT_NULL(view.prediction_ids);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_NOT_NULL(before);
    ASSERT_TRUE(before_has);
    ASSERT_TRUE(mapped);
    ASSERT_TRUE(released_ok);
    ASSERT_NOT_NULL(after);
    ASSERT_TRUE(after_own);
    ASSERT_FALSE(after_released);
    ASSERT_FALSE(after_far);
    ASSERT_TRUE(destroyed);
}

TEST(prediction_scope_unbound_slot_is_culled) {
    prediction_scope_unbound_slot_culls(false);
}

TEST(prediction_scope_unbound_slot_is_culled_reliable) {
    prediction_scope_unbound_slot_culls(true);
}

static bool world_interest_fixed_objects_only(const BreakWorldSnapshot *view_snapshot,
                                              const CoreAppNetWorldTestView *view) {
    if (!view_snapshot || break_world_snapshot_entity_count(view_snapshot) != 2u) return false;
    return break_world_snapshot_has_entity(view_snapshot, view->objects[0]) &&
           break_world_snapshot_has_entity(view_snapshot, view->objects[1]);
}

/* A connection key that holds no transport slot gets the fallback context
 * of publish_keep_user_for: its view of the published snapshot is exactly
 * the 2 fixed objects. A key with a slot, filtered the same way, keeps its
 * own and its near slot. */
TEST(world_prediction_interest_unslotted_key_sees_only_the_fixed_objects) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey keys[3] = {0x7e01u, 0x7e02u, 0x7e03u};
    const BreakConnectionKey unslotted = 0x7e99u;
    const i32 positions[3] = {0, 5, 100};
    int slots[3] = {-1, -1, -1};
    int unslotted_slot = 0;
    usize slotted_count = 0u;
    bool ready, viewed = false, fixed_only = false, slotted_own = false, destroyed;

    ready = world_interest_three_bodies(&fixture, "core_app_world_interest_unslotted.port",
                                        false, 10u, keys, positions, slots);
    if (ready) core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    if (ready && core_app_net_transport_world_for_test(fixture.transport, &view)) {
        BreakWorldSnapshot *snapshot =
            break_world_snapshot_build(view.authoritative, view.schemas, fixture.tick + 1u);
        BreakWorldSnapshot *unslotted_view =
            snapshot ? core_app_net_transport_world_prediction_view_for_test(fixture.transport,
                                                                             unslotted, snapshot)
                     : NULL;
        BreakWorldSnapshot *slotted_view =
            snapshot ? core_app_net_transport_world_prediction_view_for_test(fixture.transport,
                                                                             keys[0], snapshot)
                     : NULL;
        unslotted_slot = core_app_net_transport_world_slot_for_test(fixture.transport, unslotted);
        viewed = unslotted_view != NULL && slotted_view != NULL;
        fixed_only = world_interest_fixed_objects_only(unslotted_view, &view);
        slotted_count = slotted_view ? break_world_snapshot_entity_count(slotted_view) : 0u;
        slotted_own = slotted_view != NULL &&
                      break_world_snapshot_has_entity(slotted_view,
                                                      view.prediction_slots[slots[0]]) &&
                      break_world_snapshot_has_entity(slotted_view,
                                                      view.prediction_slots[slots[1]]);
        break_world_snapshot_release(unslotted_view);
        break_world_snapshot_release(slotted_view);
        break_world_snapshot_release(snapshot);
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(ready);
    ASSERT_EQ(unslotted_slot, -1);
    ASSERT_TRUE(viewed);
    ASSERT_TRUE(fixed_only);
    ASSERT_EQ(slotted_count, 4u);
    ASSERT_TRUE(slotted_own);
    ASSERT_TRUE(destroyed);
}

/* The cull reads the viewer's position from the snapshot it filters. Here
 * the published snapshot has the viewer at 0 and the other body at 5, and
 * the viewer's live body moves to 100 before the adapter fans the snapshot
 * out: the view still keeps the other slot. */
TEST(world_prediction_interest_reads_the_viewer_from_the_snapshot) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    WorldAttempt fulls[3];
    WorldAttempt delta;
    bool complete[3] = {false, false, false};
    const BreakConnectionKey keys[3] = {0x7d01u, 0x7d02u, 0x7d03u};
    const i32 positions[3] = {0, 5, 100};
    int slots[3] = {-1, -1, -1};
    u64 expected_id = 0u;
    bool ready, acked = false, published = false, collected = false, destroyed;
    memset(fulls, 0, sizeof(fulls));
    memset(&delta, 0, sizeof(delta));

    ready = world_interest_three_bodies(&fixture, "core_app_world_interest_snapshot.port", false,
                                        10u, keys, positions, slots);
    if (ready) {
        world_fixture_tick(&fixture);
        world_interest_collect(&fixture, keys, 3u, fulls, complete);
        acked = complete[0] &&
                world_send_control(&fixture, keys[0], BREAK_WORLD_SESSION_CONTROL_ACK, &fulls[0]);
    }
    if (acked && core_app_net_transport_world_for_test(fixture.transport, &view)) {
        BreakRuntimeWorldSession *adapter = core_app_net_transport_world_adapter(fixture.transport);
        BreakRuntimeWorldPublishCurrentNotice notice;
        BreakWorldSnapshot *snapshot =
            break_world_snapshot_build(view.authoritative, view.schemas, fixture.tick + 1u);
        expected_id = snapshot ? world_interest_expected_id(
                                     snapshot, (1u << (u32)slots[0]) | (1u << (u32)slots[1]))
                               : 0u;
        memset(&notice, 0, sizeof(notice));
        notice.level_generation = view.level_generation;
        published = snapshot != NULL &&
                    break_world_snapshot_publication_publish(
                        core_app_net_transport_world_publication(fixture.transport), snapshot,
                        view.level_generation) &&
                    world_interest_move(fixture.transport, keys[0], 0, 100);
        if (published) core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
        published = published &&
                    break_runtime_world_session_submit_publish_current(adapter, &notice, 0u) ==
                        BREAK_RUNTIME_OK &&
                    break_runtime_world_session_drain(adapter, 256u, NULL) == BREAK_RUNTIME_OK;
        break_world_snapshot_release(snapshot);
        collected = published && world_collect_attempt(&fixture, keys[0], NULL, 0u, &delta);
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);

    ASSERT_TRUE(ready);
    ASSERT_TRUE(acked);
    ASSERT_TRUE(published);
    ASSERT_TRUE(collected);
    ASSERT_EQ(delta.kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    ASSERT_EQ(delta.base_snapshot_id, fulls[0].target_snapshot_id);
    ASSERT_NEQ(expected_id, 0u);
    ASSERT_EQ(delta.target_snapshot_id, expected_id);
    ASSERT_EQ(delta.slots_created, 0u);
    ASSERT_EQ(delta.slots_destroyed, 0u);
    ASSERT_TRUE(destroyed);
}

static void world_fill_queue(AspectTransportFixture *fixture, BreakConnectionKey key) {
    for (usize i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        if (break_net_reactor_send(fixture->reactor, key, BREAK_NET_MESSAGE_ID_PING, 1u, "x", 1u) !=
            BREAK_NET_SEND_OK) {
            break;
        }
    }
}

static bool world_reliable_start_with_world(AspectTransportFixture *fixture, const char *name,
                                            bool world_enabled) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->config.world_reliable_publish = true;
    return world_fixture_start_with(fixture, name, world_enabled, false);
}

static bool world_reliable_start(AspectTransportFixture *fixture, const char *name) {
    return world_reliable_start_with_world(fixture, name, true);
}

/* Brings a fresh reliable connection to a confirmed baseline with nothing
 * waiting in the log: the full of the earliest tick, ACKed, then the deltas
 * that waited behind it, ACKed. `out_last` is the last packet sent. */
static bool world_reliable_sync(AspectTransportFixture *fixture, BreakConnectionKey key,
                                u32 index, WorldAttempt *out_last) {
    WorldAttempt attempts[16];
    usize got;
    world_fixture_tick_with_index(fixture, index);
    got = world_collect_attempts(fixture, key, attempts, 16u);
    if (got != 1u || attempts[0].kind != BREAK_WORLD_DELTA_WIRE_FULL) return false;
    if (!world_send_control(fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, &attempts[0]))
        return false;
    world_fixture_tick_with_index(fixture, index + 1u);
    got = world_collect_attempts(fixture, key, attempts, 16u);
    if (got == 0u || attempts[got - 1u].target_tick != (u64)fixture->tick) return false;
    *out_last = attempts[got - 1u];
    return world_send_control(fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, out_last);
}

/* With --world-reliable every tick's World state reaches the peer. The
 * adapter adds the log reader when the connection opens, so the ticks before
 * it was ready wait in the log: the first packet is a full of the earliest of
 * them, the rest follow as one delta chain once that full is ACKed, and after
 * that each tick sends exactly one delta, in tick order, none coalesced. */
TEST(world_reliable_publish_sends_every_tick_in_order) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    WorldAttempt attempts[16];
    WorldAttempt last;
    const BreakConnectionKey key = 0x9501u;
    usize got;
    ASSERT_TRUE(world_reliable_start(&fixture, "core_app_world_reliable_order.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    world_fixture_tick_with_index(&fixture, 50u);
    got = world_collect_attempts(&fixture, key, attempts, 16u);
    ASSERT_EQ(got, 1u); /* the full waits for its ACK before anything else */
    ASSERT_EQ(attempts[0].kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(attempts[0].target_tick, 1u);
    last = attempts[0];
    ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, &last));
    world_fixture_tick_with_index(&fixture, 51u);
    got = world_collect_attempts(&fixture, key, attempts, 16u);
    ASSERT_EQ(got, 3u); /* the two that waited behind the full, then this tick */
    for (u32 round = 0u;; ++round) {
        for (usize k = 0u; k < got; ++k) {
            ASSERT_EQ(attempts[k].kind, BREAK_WORLD_DELTA_WIRE_DELTA);
            ASSERT_EQ(attempts[k].base_snapshot_id, last.target_snapshot_id);
            ASSERT_EQ(attempts[k].target_tick, last.target_tick + 1u);
            last = attempts[k];
        }
        ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, &last));
        if (round == 4u) break;
        world_fixture_tick_with_index(&fixture, 52u + round);
        got = world_collect_attempts(&fixture, key, attempts, 16u);
        ASSERT_EQ(got, 1u);
    }
    ASSERT_EQ(last.target_tick, (u64)fixture.tick);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    /* measured before sending: ticks 2..4 waited while the full was unACKed */
    ASSERT_EQ(view.reliable_backlog_max, 3u);
    /* every tick since the level started, including those before the peer was ready */
    ASSERT_EQ(view.reliable_published, (u64)fixture.tick);
    ASSERT_EQ(view.terminal_errors, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace, "event=network_world_stats"));
    ASSERT_TRUE(trace_contains(fixture.trace, " reliable=1 "));
    aspect_fixture_dispose(&fixture);
}

/* While the transport is full, ticks queue in the log instead of being
 * coalesced; once it drains the peer receives each of them, in tick order
 * and without a gap, before newer ones. */
TEST(world_reliable_publish_catches_up_after_overload_without_skipping) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    WorldAttempt attempts[32];
    WorldAttempt first;
    const BreakConnectionKey key = 0x9502u;
    u64 last_tick;
    usize received = 0u;
    ASSERT_TRUE(world_reliable_start(&fixture, "core_app_world_reliable_overload.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    ASSERT_TRUE(world_reliable_sync(&fixture, key, 60u, &first));
    last_tick = first.target_tick;
    world_fill_queue(&fixture, key);
    /* five ticks, so the backlog passes the three the sync left as its maximum */
    for (u32 i = 1u; i <= 5u; ++i) {
        fixture.tick++;
        core_app_net_transport_world_reliable_tick_for_test(fixture.transport, fixture.tick);
    }
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    /* the first of the five is an attempt stuck behind the pings; four wait in the log */
    ASSERT_EQ(view.reliable_backlog_max, 4u);
    world_clear_outbound(&fixture); /* only pings were queued: nothing of the World is lost */
    for (u32 round = 0u; round < 4u; ++round) {
        usize got;
        world_fixture_tick_with_index(&fixture, 70u + round);
        got = world_collect_attempts(&fixture, key, attempts + received,
                                     sizeof(attempts) / sizeof(attempts[0]) - received);
        ASSERT_TRUE(got <= CORE_APP_NET_WORLD_RELIABLE_IN_FLIGHT);
        for (usize i = 0u; i < got; ++i) {
            ASSERT_EQ(attempts[received + i].kind, BREAK_WORLD_DELTA_WIRE_DELTA);
            ASSERT_EQ(attempts[received + i].target_tick, last_tick + 1u);
            last_tick = attempts[received + i].target_tick;
        }
        received += got;
        /* ACKing the newest one confirms everything before it */
        if (got != 0u) {
            ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK,
                                           &attempts[received - 1u]));
        }
    }
    /* five stalled ticks and four round ticks, one epoch each, none skipped */
    ASSERT_EQ(received, 9u);
    ASSERT_EQ(last_tick, first.target_tick + 9u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.terminal_errors, 0u);
    ASSERT_EQ(view.reliable_evictions, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* A connection that falls further behind than the log holds is evicted, so
 * it never blocks publishing. Its next packet after the pending one is full
 * (the chain broke), and deltas resume after that. */
TEST(world_reliable_publish_evicts_a_stalled_connection_and_resends_full) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    WorldAttempt attempts[64];
    WorldAttempt first;
    const BreakConnectionKey key = 0x9503u;
    usize got;
    usize full_at = 0u;
    ASSERT_TRUE(world_reliable_start(&fixture, "core_app_world_reliable_evict.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    ASSERT_TRUE(world_reliable_sync(&fixture, key, 80u, &first));
    world_fill_queue(&fixture, key);
    for (u32 i = 0u; i < CORE_APP_NET_WORLD_LOG_CAPACITY + 4u; ++i) {
        fixture.tick++;
        core_app_net_transport_world_reliable_tick_for_test(fixture.transport, fixture.tick);
    }
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.reliable_evictions, 1u);
    world_clear_outbound(&fixture);
    world_fixture_tick_with_index(&fixture, 200u);
    got = world_collect_attempts(&fixture, key, attempts, sizeof(attempts) / sizeof(attempts[0]));
    /* the pending delta is resumed, then one full; nothing more until it is ACKed */
    ASSERT_EQ(got, 2u);
    ASSERT_EQ(attempts[0].kind, BREAK_WORLD_DELTA_WIRE_DELTA);
    for (usize i = 1u; i < got; ++i) {
        if (attempts[i].kind == BREAK_WORLD_DELTA_WIRE_FULL) {
            full_at = i;
            break;
        }
    }
    ASSERT_EQ(full_at, 1u);
    world_fixture_tick_with_index(&fixture, 199u);
    ASSERT_EQ(world_outbound_deltas_for(&fixture, key), 0u); /* waiting for the full's ACK */
    ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK,
                                   &attempts[got - 1u]));
    {
        WorldAttempt after[8];
        usize more;
        world_fixture_tick_with_index(&fixture, 201u);
        more = world_collect_attempts(&fixture, key, after, sizeof(after) / sizeof(after[0]));
        ASSERT_TRUE(more >= 1u);
        /* a delta chain on the ACKed full, still without a gap */
        for (usize k = 0u; k < more; ++k) {
            const WorldAttempt *prev = k == 0u ? &attempts[got - 1u] : &after[k - 1u];
            ASSERT_EQ(after[k].kind, BREAK_WORLD_DELTA_WIRE_DELTA);
            ASSERT_EQ(after[k].base_snapshot_id, prev->target_snapshot_id);
            ASSERT_EQ(after[k].target_tick, prev->target_tick + 1u);
        }
    }
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.reliable_evictions, 1u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* Before any ACK only the first full is in flight: further ticks wait in the
 * log, because a second full would replace the history the ACK refers to. */
TEST(world_reliable_publish_holds_after_an_unacked_full) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    WorldAttempt attempts[8];
    const BreakConnectionKey key = 0x9504u;
    usize got;
    ASSERT_TRUE(world_reliable_start(&fixture, "core_app_world_reliable_hold.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    /* each tick steps the reactor, which drops what is queued here, so
     * collect after every tick */
    world_fixture_tick_with_index(&fixture, 90u);
    got = world_collect_attempts(&fixture, key, attempts, 8u);
    ASSERT_EQ(got, 1u);
    ASSERT_EQ(attempts[0].kind, BREAK_WORLD_DELTA_WIRE_FULL);
    world_fixture_tick_with_index(&fixture, 91u);
    ASSERT_EQ(world_collect_attempts(&fixture, key, attempts + 1, 7u), 0u);
    world_fixture_tick_with_index(&fixture, 92u);
    ASSERT_EQ(world_collect_attempts(&fixture, key, attempts + 1, 7u), 0u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    /* the full carried tick 1; ticks 2..5 wait behind it, measured before tick 92's drain */
    ASSERT_EQ(view.reliable_backlog_max, 4u);
    ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK, &attempts[0]));
    world_fixture_tick_with_index(&fixture, 93u);
    got = world_collect_attempts(&fixture, key, attempts + 1, 7u);
    /* the ones that waited, as one delta chain on the ACKed full, up to the unACKed cap */
    ASSERT_EQ(got, (usize)CORE_APP_NET_WORLD_RELIABLE_IN_FLIGHT);
    for (usize i = 1u; i <= got; ++i) {
        ASSERT_EQ(attempts[i].kind, BREAK_WORLD_DELTA_WIRE_DELTA);
        ASSERT_EQ(attempts[i].base_snapshot_id, attempts[i - 1u].target_snapshot_id);
        ASSERT_EQ(attempts[i].target_tick, attempts[i - 1u].target_tick + 1u);
    }
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* With a baseline, at most CORE_APP_NET_WORLD_RELIABLE_IN_FLIGHT deltas are
 * unACKed at once; the rest wait in the log, and one ACK releases them. */
TEST(world_reliable_publish_caps_unacked_deltas) {
    AspectTransportFixture fixture;
    WorldAttempt attempts[16];
    WorldAttempt first;
    const BreakConnectionKey key = 0x9505u;
    usize got;
    ASSERT_TRUE(world_reliable_start(&fixture, "core_app_world_reliable_cap.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    ASSERT_TRUE(world_reliable_sync(&fixture, key, 100u, &first));
    got = 0u;
    for (u32 i = 0u; i < CORE_APP_NET_WORLD_RELIABLE_IN_FLIGHT + 3u; ++i) {
        world_fixture_tick_with_index(&fixture, 101u + i);
        got += world_collect_attempts(&fixture, key, attempts + got, 16u - got);
    }
    ASSERT_EQ(got, (usize)CORE_APP_NET_WORLD_RELIABLE_IN_FLIGHT);
    ASSERT_TRUE(world_send_control(&fixture, key, BREAK_WORLD_SESSION_CONTROL_ACK,
                                   &attempts[got - 1u]));
    world_fixture_tick_with_index(&fixture, 120u);
    got = world_collect_attempts(&fixture, key, attempts, 16u);
    ASSERT_EQ(got, 4u); /* the three that waited and the new tick */
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* A closed connection releases its log reader, so a new connection in the
 * same slot starts fresh and the counters reflect real publishes. */
TEST(world_reliable_publish_releases_the_reader_on_close) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    WorldAttempt attempt;
    const BreakConnectionKey key = 0x9506u;
    const BreakConnectionKey next = 0x9507u;
    ASSERT_TRUE(world_reliable_start(&fixture, "core_app_world_reliable_close.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    world_fixture_tick_with_index(&fixture, 130u);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &attempt));
    core_app_net_transport_world_disconnect_for_test(fixture.transport, key);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.reliable_readers, 0u);
    ASSERT_TRUE(world_fixture_open(&fixture, next));
    ASSERT_TRUE(world_fixture_welcome(&fixture, next));
    world_clear_outbound(&fixture);
    world_fixture_tick_with_index(&fixture, 131u);
    ASSERT_TRUE(world_collect_attempt(&fixture, next, NULL, 0u, &attempt));
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.reliable_readers, 1u);
    ASSERT_TRUE(view.reliable_published >= 2u);
    ASSERT_EQ(view.reliable_published, (u64)fixture.tick);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* The reliable path runs through the Runtime World adapter: the transport only
 * marks connections ready and submits publish-current notices, and the adapter
 * owns the log reader and sends the epochs. */
TEST(world_reliable_publish_goes_through_the_runtime_adapter) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    BreakRuntimeWorldSession *adapter;
    BreakRuntimeWorldConnectionSnapshot snapshot;
    WorldAttempt attempt;
    const BreakConnectionKey key = 0x9509u;
    ASSERT_TRUE(world_reliable_start(&fixture, "core_app_world_reliable_adapter.port"));
    adapter = core_app_net_transport_world_adapter(fixture.transport);
    ASSERT_NOT_NULL(adapter);
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    world_clear_outbound(&fixture);
    world_fixture_tick_with_index(&fixture, 150u);
    ASSERT_TRUE(world_collect_attempt(&fixture, key, NULL, 0u, &attempt));
    memset(&snapshot, 0, sizeof(snapshot));
    ASSERT_EQ(break_runtime_world_session_connection_snapshots(adapter, &snapshot, 1u), 1u);
    ASSERT_EQ(snapshot.connection_key, key);
    ASSERT_TRUE(snapshot.publish_ready);
    /* the full carried the earliest tick; the adapter's reader holds the two after it */
    ASSERT_EQ(attempt.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(snapshot.log_backlog, 2u);
    {
        BreakRuntimeWorldSessionStats before;
        BreakRuntimeWorldSessionStats after;
        break_runtime_world_session_stats(adapter, &before);
        world_fixture_tick_with_index(&fixture, 151u);
        break_runtime_world_session_stats(adapter, &after);
        /* a tick with no inbound control submits exactly one publish-current notice */
        ASSERT_EQ(after.submitted, before.submitted + 1u);
        ASSERT_EQ(after.publish_terminal, 0u);
        world_clear_outbound(&fixture);
    }
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.reliable_readers, 1u);
    ASSERT_EQ(view.terminal_errors, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* --world-reliable without World replication enables nothing. */
TEST(world_identity_option_is_explicit_and_uses_a_distinct_namespace) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    CoreAppNetTransportConfig config;
    CoreAppNetTransport *invalid;
    BreakNetEntityMapStats stats;
    Entity entity;
    BreakNetEntityId id;
    u32 world_key = 0u;

    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = "c";
    config.tls_key = "k";
    config.psk_env = k_psk_env;
    config.port_file = "p";
    config.world_identity = true;
    invalid = core_app_net_transport_create(&config);
    core_app_net_transport_free(invalid);
    ASSERT_TRUE(invalid == NULL);

    ASSERT_TRUE(world_prediction_start(&fixture, "core_app_world_identity_default.port", true, true));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_TRUE(view.identity_publisher == NULL);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);

    memset(&fixture, 0, sizeof(fixture));
    fixture.config.prediction = true;
    fixture.config.world_identity = true;
    ASSERT_TRUE(world_fixture_start_with(&fixture, "core_app_world_identity_enabled.port", true,
                                         false));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_NOT_NULL(view.identity_publisher);
    ASSERT_TRUE(view.identity_publisher != view.prediction_ids);
    ASSERT_EQ(break_net_entity_map_stats(view.identity_publisher, &stats), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(stats.bound, CORE_APP_NET_MAX_CONNECTIONS + 2u);
    for (u32 i = 0u; i < sizeof(view.objects) / sizeof(view.objects[0]); ++i) {
        ASSERT_EQ(break_net_entity_map_entity(view.identity_publisher, i + 1u, &world_key,
                                              &entity),
                  BREAK_NET_ENTITY_OK);
        ASSERT_EQ(world_key, 1u);
        ASSERT_EQ(entity.index, view.objects[i].index);
        ASSERT_EQ(entity.generation, view.objects[i].generation);
    }
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        ASSERT_EQ(break_net_entity_map_entity(view.identity_publisher, i + 3u, &world_key,
                                              &entity),
                  BREAK_NET_ENTITY_OK);
        ASSERT_EQ(world_key, 1u);
        ASSERT_EQ(entity.index, view.prediction_slots[i].index);
        ASSERT_EQ(entity.generation, view.prediction_slots[i].generation);
        ASSERT_EQ(break_net_entity_map_id(view.prediction_ids, 1u, view.prediction_slots[i], &id),
                  BREAK_NET_ENTITY_OK);
        ASSERT_EQ(id, i + 1u);
    }
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(world_reliable_publish_needs_world_replication) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    ASSERT_TRUE(world_reliable_start_with_world(&fixture, "core_app_world_reliable_nowr.port",
                                                false));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_FALSE(view.reliable);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_FALSE(trace_contains(fixture.trace, "event=network_world_stats"));
    aspect_fixture_dispose(&fixture);
}

/* A level reload restarts core ticks; the log needs increasing ticks, so the
 * reliable path keeps its own tick strictly increasing and keeps publishing. */
TEST(world_reliable_publish_survives_a_restarted_tick) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey key = 0x9508u;
    u64 before;
    ASSERT_TRUE(world_reliable_start(&fixture, "core_app_world_reliable_restart.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    fixture.tick = 40u;
    world_fixture_tick_with_index(&fixture, 140u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    before = view.reliable_published;
    fixture.tick = 0u;
    world_fixture_tick_with_index(&fixture, 141u);
    world_fixture_tick_with_index(&fixture, 142u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.reliable_published, before + 2u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* The default path is unchanged: no log, and the trace says reliable=0. */
TEST(world_reliable_publish_is_off_by_default) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    ASSERT_TRUE(world_fixture_start(&fixture, "core_app_world_reliable_off.port", true, false));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_FALSE(view.reliable);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    ASSERT_TRUE(trace_contains(fixture.trace, " reliable=0 "));
    aspect_fixture_dispose(&fixture);
}

/* Per-device keyring (keyring_file). RingClient is a real TLS + AUTH v2
 * peer in this process: before every read it ticks the transport once, so
 * server and client make progress on one thread. */
static const u8 k_ring_id_a[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', 'a'};
static const u8 k_ring_id_b[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', 'b'};

static void ring_psk(u8 out[32], u8 base) {
    for (u32 i = 0u; i < 32u; ++i) out[i] = (u8)(base + i);
}

static bool ring_write_text(const char *path, const char *text) {
    FILE *f = fopen(path, "wb");
    usize length = strlen(text);
    if (!f) return false;
    usize written = fwrite(text, 1u, length, f);
    return fclose(f) == 0 && written == length;
}

/* Writes `count` distinct key lines (ids 0..count-1, psk bytes = low id byte). */
static bool ring_write_many(const char *path, u32 count) {
    FILE *f = fopen(path, "wb");
    bool ok = f != NULL;
    for (u32 k = 0u; ok && k < count; ++k) {
        ok = fprintf(f, "%016x ", (unsigned)k) == 17;
        for (u32 j = 0u; ok && j < 32u; ++j) ok = fprintf(f, "%02x", (unsigned)(k & 0xffu)) == 2;
        ok = ok && fputc('\n', f) != EOF;
    }
    if (f && fclose(f) != 0) ok = false;
    return ok;
}

/* Writes "<id hex> <psk hex>" lines for A (psk base 0x10) and/or B (0x50). */
static bool ring_write(const char *path, bool with_a, bool with_b) {
    char text[512];
    usize at = 0u;
    const u8 *ids[2] = {k_ring_id_a, k_ring_id_b};
    const bool use[2] = {with_a, with_b};
    const u8 bases[2] = {0x10u, 0x50u};
    text[0] = '\0';
    at += (usize)snprintf(text + at, sizeof(text) - at, "# core_app test keyring\n");
    for (u32 k = 0u; k < 2u; ++k) {
        u8 psk[32];
        if (!use[k]) continue;
        ring_psk(psk, bases[k]);
        for (u32 i = 0u; i < 8u; ++i)
            at += (usize)snprintf(text + at, sizeof(text) - at, "%02x", ids[k][i]);
        text[at++] = ' ';
        for (u32 i = 0u; i < 32u; ++i)
            at += (usize)snprintf(text + at, sizeof(text) - at, "%02x", psk[i]);
        text[at++] = '\n';
        text[at] = '\0';
    }
    return ring_write_text(path, text);
}

typedef struct RingFixture {
    CoreAppNetTransportConfig config;
    CoreAppNetTransport *transport;
    CoreAppNetworkHooks hooks;
    FILE *trace;
    char cert[512];
    char key[512];
    char port_file[256];
    char ring[256];
    char codes[256];
    u16 port;
    u32 tick;
    bool started;
    BreakRuntimeBus *world_bus;
    BreakRuntimeCoordinator *world_coordinator;
    BreakIdentityDirectoryClockMsFn remote_clock;
    void *remote_clock_user;
} RingFixture;

typedef struct RingClient {
    RingFixture *server;
    int fd;
    SnowSslCtx *ctx;
    SnowSsl *ssl;
    SnowNetworkBuffer *plain;
    u32 next_seq;
    u8 server_nonce[16];
} RingClient;

static u64 ring_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (u64)ts.tv_sec * 1000u + (u64)ts.tv_nsec / 1000000u;
}

static void ring_tick(RingFixture *f) {
    f->hooks.tick(f->hooks.user, ++f->tick, 1u, NULL, 0u, 0u);
}

static void ring_aspect_tick(RingFixture *f, u64 level_generation) {
    const CoreAppSnapshotEntity entities[2] = {
        {7u, 3u, 1.5f, -2.0f, 3.25f, 11u},
        {8u, 4u, -4.0f, 5.5f, 6.0f, 22u},
    };
    f->hooks.tick(f->hooks.user, ++f->tick, level_generation, entities, 2u, 0u);
}

static void ring_fixture_paths(RingFixture *f, const char *name) {
    const char *fixtures = CORE_APP_TEST_STR(CORE_APP_TEST_SSL_FIXTURE_DIR);
    char file[128];
    memset(f, 0, sizeof(*f));
    snprintf(f->cert, sizeof(f->cert), "%s/snow_test_cert.pem", fixtures);
    snprintf(f->key, sizeof(f->key), "%s/snow_test_key.pem", fixtures);
    snprintf(file, sizeof(file), "%s.port", name);
    test_tmp(f->port_file, sizeof(f->port_file), file);
    snprintf(file, sizeof(file), "%s.keyring", name);
    test_tmp(f->ring, sizeof(f->ring), file);
    snprintf(file, sizeof(file), "%s.codes", name);
    test_tmp(f->codes, sizeof(f->codes), file);
    (void)remove(f->port_file);
    f->config.bind = "127.0.0.1:0";
    f->config.tls_cert = f->cert;
    f->config.tls_key = f->key;
    f->config.keyring_file = f->ring;
    f->config.port_file = f->port_file;
}

/* Starts the transport on f->ring (written by the caller). */
static bool ring_fixture_start(RingFixture *f) {
    FILE *port = NULL;
    unsigned value = 0u;
    f->trace = test_tmpfile();
    f->transport = f->trace ? core_app_net_transport_create(&f->config) : NULL;
    if (!f->transport) return false;
    if (f->remote_clock) {
        core_app_net_transport_identity_remote_clock_for_test(
            f->transport, f->remote_clock, f->remote_clock_user);
    }
    core_app_net_transport_hooks(f->transport, &f->hooks);
    if (f->hooks.start(f->hooks.user, f->trace) != BREAK_RUNTIME_OK) return false;
    f->started = true;
    port = fopen(f->port_file, "rb");
    if (!port) return false;
    if (fscanf(port, "%u", &value) != 1) value = 0u;
    fclose(port);
    f->port = (u16)value;
    return value > 0u && value <= 65535u;
}

/* Drains and destroys; true when the destroy cleared the auth hook. */
static bool ring_fixture_stop(RingFixture *f) {
    bool ok = true;
    if (f->transport && f->started) {
        ok = f->hooks.stop_admission(f->hooks.user) == BREAK_RUNTIME_OK &&
             f->hooks.stop_producers(f->hooks.user) == BREAK_RUNTIME_OK &&
             f->hooks.drain(f->hooks.user) == BREAK_RUNTIME_OK;
        ok = f->hooks.destroy(f->hooks.user) == BREAK_RUNTIME_OK && ok;
    }
    f->started = false;
    return ok;
}

/* Starts the transport on f->ring with World replication and prediction on,
 * the World adapter registered on a coordinator that is never started. */
static bool ring_world_prediction_start(RingFixture *f) {
    const BreakRuntimeCoordinatorConfig coordinator_config = {2u};
    FILE *port = NULL;
    unsigned value = 0u;
    f->config.world_replication = true;
    f->config.prediction = true;
    f->trace = test_tmpfile();
    f->transport = f->trace ? core_app_net_transport_create(&f->config) : NULL;
    if (!f->transport || break_runtime_bus_create(&f->world_bus) != BREAK_RUNTIME_OK ||
        core_app_net_transport_attach_bus(f->transport, f->world_bus) != BREAK_RUNTIME_OK ||
        break_runtime_coordinator_create(&coordinator_config, &f->world_coordinator) !=
            BREAK_RUNTIME_OK) {
        return false;
    }
    if (f->remote_clock) {
        core_app_net_transport_identity_remote_clock_for_test(
            f->transport, f->remote_clock, f->remote_clock_user);
    }
    core_app_net_transport_hooks(f->transport, &f->hooks);
    if (f->hooks.start(f->hooks.user, f->trace) != BREAK_RUNTIME_OK) return false;
    f->started = true;
    if (!f->hooks.world_adapter_register ||
        f->hooks.world_adapter_register(f->hooks.user, f->world_bus, f->world_coordinator) !=
            BREAK_RUNTIME_OK) {
        return false;
    }
    port = fopen(f->port_file, "rb");
    if (!port) return false;
    if (fscanf(port, "%u", &value) != 1) value = 0u;
    fclose(port);
    f->port = (u16)value;
    return value > 0u && value <= 65535u;
}

/* Runs the coordinator through start and stop, which destroys the World
 * adapter, then stops the transport as ring_fixture_stop does. */
static bool ring_world_prediction_stop(RingFixture *f) {
    bool ok = true;
    if (f->world_coordinator) {
        ok = break_runtime_coordinator_start(f->world_coordinator) == BREAK_RUNTIME_OK &&
             break_runtime_coordinator_stop(f->world_coordinator) == BREAK_RUNTIME_OK &&
             core_app_net_transport_world_adapter(f->transport) == NULL;
    }
    ok = ring_fixture_stop(f) && ok;
    break_runtime_coordinator_destroy(f->world_coordinator);
    f->world_coordinator = NULL;
    break_runtime_bus_destroy(f->world_bus);
    f->world_bus = NULL;
    return ok;
}

static u64 ring_key_id_u64(const u8 key_id[8]) {
    u64 value = 0u;
    for (u32 i = 0u; i < 8u; ++i) value |= (u64)key_id[i] << (8u * i);
    return value;
}

/* Slot whose component 10 equals identity; -1 when none or more than one. */
static int ring_world_slot_with_identity(const CoreAppNetWorldTestView *view, u64 identity) {
    int found = -1;
    for (u32 i = 0u; i < view->prediction_slot_count; ++i) {
        u64 value = 0u;
        if (!world_prediction_read_identity(view->authoritative, view->prediction_slots[i],
                                            &value) ||
            value != identity) {
            continue;
        }
        if (found >= 0) return -1;
        found = (int)i;
    }
    return found;
}

static bool ring_fixture_restart(RingFixture *f) {
    core_app_net_transport_free(f->transport);
    f->transport = NULL;
    if (f->trace) fclose(f->trace);
    f->trace = NULL;
    return ring_fixture_start(f);
}

static void ring_fixture_dispose(RingFixture *f) {
    core_app_net_transport_free(f->transport);
    f->transport = NULL;
    if (f->trace) fclose(f->trace);
    f->trace = NULL;
    (void)remove(f->port_file);
    (void)remove(f->ring);
    (void)remove(f->codes);
}

/* Copies the whole trace into text (NUL-terminated). */
static void ring_trace_text(FILE *trace, char *text, usize capacity) {
    usize length = 0u;
    if (trace) {
        fflush(trace);
        rewind(trace);
        length = fread(text, 1u, capacity - 1u, trace);
        fseek(trace, 0, SEEK_END);
    }
    text[length] = '\0';
}

static u32 ring_trace_count(FILE *trace, const char *needle) {
    static char text[65536];
    u32 count = 0u;
    ring_trace_text(trace, text, sizeof(text));
    for (const char *at = strstr(text, needle); at; at = strstr(at + 1, needle)) count++;
    return count;
}

/* Value of `field=` on the network_stats trace line; UINT64_MAX when absent. */
static u64 ring_stats_field(FILE *trace, const char *field) {
    static char text[65536];
    char key[48];
    const char *line, *at;
    ring_trace_text(trace, text, sizeof(text));
    line = strstr(text, "event=network_stats ");
    if (!line) return UINT64_MAX;
    snprintf(key, sizeof(key), " %s=", field);
    at = strstr(line, key);
    if (!at) return UINT64_MAX;
    return (u64)strtoull(at + strlen(key), NULL, 10);
}

static u32 ring_authenticated_slots(RingFixture *f) {
    CoreAppNetConnectionTestView view;
    u32 count = 0u;
    for (u32 i = 0u; i < 8u; ++i) {
        if (core_app_net_transport_connection_for_test(f->transport, i, &view) &&
            view.key != 0u && view.authenticated) {
            count++;
        }
    }
    return count;
}

static int ring_single_authenticated_slot(RingFixture *f) {
    CoreAppNetConnectionTestView view;
    int found = -1;
    for (u32 i = 0u; i < 8u; ++i) {
        if (!core_app_net_transport_connection_for_test(f->transport, i, &view) ||
            view.key == 0u || !view.authenticated) {
            continue;
        }
        if (found >= 0) return -2;
        found = (int)i;
    }
    return found;
}

static u64 ring_identity_shared_stats_field(FILE *trace, const char *field) {
    static char text[65536];
    char key[48];
    const char *line;
    const char *at;
    ring_trace_text(trace, text, sizeof(text));
    line = strstr(text, "event=network_identity_shared_stats ");
    if (!line) return UINT64_MAX;
    snprintf(key, sizeof(key), " %s=", field);
    at = strstr(line, key);
    if (!at) return UINT64_MAX;
    return (u64)strtoull(at + strlen(key), NULL, 10);
}

/* Slots holding a connection; a slot is released by the CONNECTION_CLOSED
 * event that also counts the transport's closed statistic. */
static u32 ring_open_slots(RingFixture *f) {
    CoreAppNetConnectionTestView view;
    u32 count = 0u;
    for (u32 i = 0u; i < 8u; ++i) {
        if (core_app_net_transport_connection_for_test(f->transport, i, &view) && view.key != 0u)
            count++;
    }
    return count;
}

static bool ring_client_flush(RingClient *c, SnowNetworkBuffer *out) {
    usize size = SnowNetworkBufferLength(out);
    usize copied = 0u, off = 0u;
    u8 *flat;
    if (size == 0u) return true;
    flat = (u8 *)malloc(size);
    if (!flat || SnowNetworkBufferCopyTo(out, flat, size, &copied) != SNOW_OK || copied != size) {
        free(flat);
        return false;
    }
    SnowNetworkBufferClear(out);
    while (off < size) {
        ssize_t n = write(c->fd, flat + off, size - off);
        if (n <= 0) break;
        off += (usize)n;
    }
    free(flat);
    return off == size;
}

/* 1 = bytes consumed, 0 = nothing within 2 ms, -1 = closed or TLS error. */
static int ring_client_read_burst(RingClient *c, SnowNetworkBuffer *out, bool handshake) {
    u8 buf[4096];
    struct pollfd pfd = {c->fd, POLLIN, 0};
    ssize_t got;
    ring_tick(c->server);
    if (poll(&pfd, 1, 2) <= 0) return 0;
    got = read(c->fd, buf, sizeof(buf));
    if (got <= 0) return -1;
    if (handshake) return SnowSslDoHandshake(c->ssl, out, buf, (usize)got) == 0 ? 1 : -1;
    return SnowSslRead(c->ssl, buf, (usize)got, c->plain) == 0 ? 1 : -1;
}

/* 1 = one envelope (payload in a static frame), 0 = timeout, -1 = closed. */
static int ring_client_recv(RingClient *c, BreakNetEnvelope *env, u32 timeout_ms) {
    static u8 frame[BREAK_NET_ENVELOPE_HEADER_SIZE + BREAK_NET_MAX_PAYLOAD_SIZE];
    u64 deadline = ring_now_ms() + timeout_ms;
    while (ring_now_ms() < deadline) {
        usize have = SnowNetworkBufferLength(c->plain);
        if (have >= BREAK_NET_ENVELOPE_HEADER_SIZE) {
            usize n = 0u;
            if (SnowNetworkBufferGetHeader(c->plain, BREAK_NET_ENVELOPE_HEADER_SIZE, frame,
                                           sizeof(frame), &n) != SNOW_OK) {
                return -1;
            }
            u32 payload = (u32)frame[14] | ((u32)frame[15] << 8u) | ((u32)frame[16] << 16u) |
                          ((u32)frame[17] << 24u);
            usize need = BREAK_NET_ENVELOPE_HEADER_SIZE + (usize)payload;
            if (need > sizeof(frame)) return -1;
            if (have >= need) {
                if (SnowNetworkBufferGetHeader(c->plain, need, frame, sizeof(frame), &n) !=
                        SNOW_OK ||
                    n != need || SnowNetworkBufferMoveHeader(c->plain, need) != SNOW_OK ||
                    break_net_envelope_decode(frame, need, env) != BREAK_NET_ENVELOPE_OK) {
                    return -1;
                }
                return 1;
            }
        }
        if (ring_client_read_burst(c, NULL, false) < 0) return -1;
    }
    return 0;
}

static void ring_client_init(RingClient *c) {
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

static void ring_client_close(RingClient *c) {
    if (c->plain) SnowNetworkBufferDestroy(c->plain);
    if (c->ssl) SnowSslFree(c->ssl);
    if (c->ctx) SnowSslCtxFree(c->ctx);
    if (c->fd >= 0) close(c->fd);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

/* TCP connect, TLS handshake, then the server CHALLENGE (nonce kept). */
static bool ring_client_open(RingClient *c, RingFixture *server) {
    struct sockaddr_in address;
    SnowSslCtxOpts opts;
    SnowNetworkBuffer *out = NULL;
    BreakNetEnvelope challenge;
    bool ok = false;
    memset(c, 0, sizeof(*c));
    c->server = server;
    c->next_seq = 1u;
    c->fd = socket(AF_INET, SOCK_STREAM, 0);
    if (c->fd < 0) return false;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    address.sin_port = htons(server->port);
    if (connect(c->fd, (const struct sockaddr *)&address, sizeof(address)) != 0) return false;
    memset(&opts, 0, sizeof(opts));
    c->ctx = SnowSslCtxNew(&opts, NULL);
    c->ssl = c->ctx ? SnowSslNew(c->ctx) : NULL;
    if (!c->ssl || SnowSslInit(c->ssl, false) != SNOW_OK ||
        SnowNetworkBufferCreate(&c->plain) != SNOW_OK ||
        SnowNetworkBufferCreate(&out) != SNOW_OK) {
        goto done;
    }
    if (SnowSslDoHandshake(c->ssl, out, NULL, 0u) != 0 || !ring_client_flush(c, out)) goto done;
    u64 deadline = ring_now_ms() + 5000u;
    while (!SnowSslIsHandshaked(c->ssl) && ring_now_ms() < deadline) {
        if (ring_client_read_burst(c, out, true) < 0 || !ring_client_flush(c, out)) goto done;
    }
    if (!SnowSslIsHandshaked(c->ssl) || ring_client_recv(c, &challenge, 5000u) != 1 ||
        challenge.message_id != BREAK_NET_MESSAGE_ID_CHALLENGE ||
        challenge.protocol_version != 1u || challenge.payload_size != 16u) {
        goto done;
    }
    memcpy(c->server_nonce, challenge.payload, 16u);
    ok = true;
done:
    if (out) SnowNetworkBufferDestroy(out);
    return ok;
}

static bool ring_client_auth(RingClient *c, const u8 key_id[8], const u8 psk[32]) {
    BreakNetEnvelope env;
    SnowNetworkBuffer *out = NULL;
    u8 payload[56];
    u8 context[40];
    u8 wire[BREAK_NET_ENVELOPE_HEADER_SIZE + sizeof(payload)];
    usize wire_size = 0u;
    bool ok;
    memcpy(payload, key_id, 8u);
    for (u32 i = 0u; i < 16u; ++i) payload[8u + i] = (u8)(0x3cu + i);
    memcpy(context, "BRKAUTH2", 8u);
    memcpy(context + 8u, c->server_nonce, 16u);
    memcpy(context + 24u, payload + 8u, 16u);
    if (!break_crypto_hmac_sha256(psk, 32u, context, sizeof(context), payload + 24u)) return false;
    memset(&env, 0, sizeof(env));
    env.protocol_version = 2u;
    env.message_id = BREAK_NET_MESSAGE_ID_AUTH;
    env.sequence = c->next_seq++;
    env.payload = payload;
    env.payload_size = sizeof(payload);
    if (break_net_envelope_encode(&env, wire, sizeof(wire), &wire_size) != BREAK_NET_ENVELOPE_OK ||
        SnowNetworkBufferCreate(&out) != SNOW_OK) {
        return false;
    }
    ok = SnowSslWrite(c->ssl, (const char *)wire, wire_size, out) == 0 && ring_client_flush(c, out);
    SnowNetworkBufferDestroy(out);
    return ok;
}

/* 1 = the server welcomed the session (it authenticated), -1 = the server
 * closed the connection first, 0 = neither within timeout_ms. */
static int ring_client_wait_welcome(RingClient *c, u32 timeout_ms) {
    u64 deadline = ring_now_ms() + timeout_ms;
    while (ring_now_ms() < deadline) {
        BreakNetEnvelope env;
        int got = ring_client_recv(c, &env, (u32)(deadline - ring_now_ms()) + 1u);
        if (got != 1) return got;
        if (env.message_id == CORE_APP_SESSION_WELCOME_MESSAGE_ID) return 1;
    }
    return 0;
}

/* True when the server closes the connection within timeout_ms. */
static bool ring_client_wait_closed(RingClient *c, u32 timeout_ms) {
    u64 deadline = ring_now_ms() + timeout_ms;
    while (ring_now_ms() < deadline) {
        if (ring_client_read_burst(c, NULL, false) < 0) return true;
        SnowNetworkBufferClear(c->plain);
    }
    return false;
}

/* Opens a connection and authenticates as key_id/psk: 1 welcomed, -1
 * closed by the server, 0 open/auth/timeout failure. */
static int ring_connect(RingClient *c, RingFixture *server, const u8 key_id[8], u8 psk_base) {
    u8 psk[32];
    ring_psk(psk, psk_base);
    if (!ring_client_open(c, server) || !ring_client_auth(c, key_id, psk)) return 0;
    return ring_client_wait_welcome(c, 5000u);
}

static void enroll_test_code(u8 out[16], u8 seed) {
    for (u32 i = 0u; i < 16u; ++i) out[i] = (u8)(seed + i * 7u);
}

static bool ring_codes_write(const char *path, unsigned mask) {
    static const char hex[] = "0123456789abcdef";
    FILE *f = fopen(path, "wb");
    bool ok = f != NULL;
    for (u32 k = 0u; ok && k < 3u; ++k) {
        u8 code[16];
        if ((mask & (1u << k)) == 0u) continue;
        enroll_test_code(code, (u8)(0x20u + k * 0x30u));
        for (u32 i = 0u; i < 16u; ++i) {
            ok = fputc(hex[code[i] >> 4], f) != EOF && fputc(hex[code[i] & 0x0fu], f) != EOF;
        }
        ok = ok && fprintf(f, " 4102444800000\n") == 15;
    }
    if (f && fclose(f) != 0) ok = false;
    return ok;
}

static bool ring_client_enroll(RingClient *c, const u8 code[16], u8 result[41]) {
    BreakNetEnvelope env;
    SnowNetworkBuffer *out = NULL;
    u8 wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 16u];
    usize wire_size = 0u;
    u64 deadline;
    memset(&env, 0, sizeof(env));
    env.protocol_version = 1u;
    env.message_id = BREAK_NET_MESSAGE_ID_ENROLL;
    env.sequence = c->next_seq++;
    env.payload = code;
    env.payload_size = 16u;
    if (break_net_envelope_encode(&env, wire, sizeof(wire), &wire_size) != BREAK_NET_ENVELOPE_OK ||
        SnowNetworkBufferCreate(&out) != SNOW_OK) {
        return false;
    }
    bool sent = SnowSslWrite(c->ssl, (const char *)wire, wire_size, out) == 0 &&
                ring_client_flush(c, out);
    SnowNetworkBufferDestroy(out);
    if (!sent) return false;
    deadline = ring_now_ms() + 5000u;
    while (ring_now_ms() < deadline) {
        int got = ring_client_recv(c, &env, (u32)(deadline - ring_now_ms()) + 1u);
        if (got != 1) return false;
        if (env.message_id != BREAK_NET_MESSAGE_ID_ENROLL_RESULT) continue;
        if (env.protocol_version != 1u || env.payload_size != 41u) return false;
        memcpy(result, env.payload, 41u);
        return true;
    }
    return false;
}

static bool ring_enroll_once(RingClient *c, RingFixture *server, const u8 code[16],
                             u8 result[41]) {
    bool ok = ring_client_open(c, server) && ring_client_enroll(c, code, result);
    bool closed = ok && ring_client_wait_closed(c, 3000u);
    ring_client_close(c);
    return ok && closed;
}

static int ring_connect_issued(RingClient *c, RingFixture *server, const u8 key_id[8],
                               const u8 psk[32]) {
    if (!ring_client_open(c, server) || !ring_client_auth(c, key_id, psk)) return 0;
    return ring_client_wait_welcome(c, 5000u);
}

static bool ring_file_contains(const char *path, const char *needle) {
    char text[BREAK_KEYRING_MAX_FILE_BYTES + 1u];
    FILE *f = fopen(path, "rb");
    usize n = 0u;
    if (!f) return false;
    n = fread(text, 1u, BREAK_KEYRING_MAX_FILE_BYTES, f);
    fclose(f);
    text[n] = '\0';
    return strstr(text, needle) != NULL;
}

static bool ring_file_has_key(const char *path, const u8 key_id[8], const u8 psk[32]) {
    char line[83];
    char *at = line;
    for (u32 i = 0u; i < 8u; ++i) at += snprintf(at, 3u, "%02x", key_id[i]);
    *at++ = ' ';
    for (u32 i = 0u; i < 32u; ++i) at += snprintf(at, 3u, "%02x", psk[i]);
    *at++ = '\n';
    *at = '\0';
    return ring_file_contains(path, line);
}

static bool ring_append_key(const char *path, const u8 key_id[8], u8 psk_base) {
    static const char hex[] = "0123456789abcdef";
    char line[84];
    char last = '\n';
    u8 psk[32];
    usize add = 0u;
    struct stat fst, pst;
    int fd = open(path, O_RDWR | O_APPEND | O_NOFOLLOW);
    bool ok = fd >= 0;
    ring_psk(psk, psk_base);
    if (ok) ok = flock(fd, LOCK_EX) == 0 && fstat(fd, &fst) == 0 && S_ISREG(fst.st_mode) &&
                lstat(path, &pst) == 0 && pst.st_dev == fst.st_dev && pst.st_ino == fst.st_ino;
    if (ok) {
        off_t size = lseek(fd, 0, SEEK_END);
        ok = size >= 0;
        if (ok && size > 0) {
            ok = lseek(fd, size - 1, SEEK_SET) == size - 1 && read(fd, &last, 1u) == 1;
        }
    }
    if (ok && last != '\n') line[add++] = '\n';
    for (u32 i = 0u; ok && i < 8u; ++i) {
        line[add + 2u * i] = hex[key_id[i] >> 4];
        line[add + 2u * i + 1u] = hex[key_id[i] & 0x0fu];
    }
    if (ok) line[add + 16u] = ' ';
    for (u32 i = 0u; ok && i < 32u; ++i) {
        line[add + 17u + 2u * i] = hex[psk[i] >> 4];
        line[add + 18u + 2u * i] = hex[psk[i] & 0x0fu];
    }
    if (ok) {
        ssize_t written;
        line[add + 81u] = '\n';
        do {
            written = write(fd, line, add + 82u);
        } while (written < 0 && errno == EINTR);
        ok = written == (ssize_t)(add + 82u) && fsync(fd) == 0;
    }
    if (fd >= 0 && close(fd) != 0) ok = false;
    return ok;
}

static long ring_file_size(const char *path) {
    struct stat st;
    return stat(path, &st) == 0 ? (long)st.st_size : -1;
}

static u32 ring_file_key_count(const char *path) {
    BreakKeyring *ring = break_keyring_create(CORE_APP_NET_KEYRING_CAPACITY);
    u32 count = 0u;
    if (ring && break_keyring_load_file(ring, path, NULL, NULL) == BREAK_KEYRING_LOAD_OK) {
        count = break_keyring_count(ring);
    }
    break_keyring_destroy(ring);
    return count;
}

static int ring_file_key_line_index(const char *path, const u8 key_id[8]) {
    char id[17];
    char line[256];
    FILE *f = fopen(path, "rb");
    int index = 0;
    if (!f) return -1;
    for (u32 i = 0u; i < 8u; ++i) snprintf(id + 2u * i, 3u, "%02x", key_id[i]);
    id[16] = '\0';
    while (fgets(line, sizeof(line), f)) {
        if (line[0] == '#' || line[0] == '\n' || line[0] == '\r') continue;
        if (strncmp(line, id, 16u) == 0 && line[16] == ' ') {
            fclose(f);
            return index;
        }
        index++;
    }
    fclose(f);
    return -1;
}

typedef struct RingExternalAppendHook {
    const char *path;
    const u8 *key_id;
    u8 psk_base;
    u32 calls;
    bool ok;
} RingExternalAppendHook;

static bool ring_append_unlocked_key(const char *path, const u8 key_id[8], u8 psk_base) {
    static const char hex[] = "0123456789abcdef";
    char line[82];
    u8 psk[32];
    int fd = open(path, O_RDWR | O_APPEND);
    bool ok = fd >= 0;
    ring_psk(psk, psk_base);
    for (u32 i = 0u; i < 8u; ++i) {
        line[2u * i] = hex[key_id[i] >> 4];
        line[2u * i + 1u] = hex[key_id[i] & 0x0fu];
    }
    line[16] = ' ';
    for (u32 i = 0u; i < 32u; ++i) {
        line[17u + 2u * i] = hex[psk[i] >> 4];
        line[18u + 2u * i] = hex[psk[i] & 0x0fu];
    }
    line[81] = '\n';
    if (ok) {
        ssize_t written;
        do {
            written = write(fd, line, sizeof(line));
        } while (written < 0 && errno == EINTR);
        ok = written == (ssize_t)sizeof(line) && fsync(fd) == 0;
    }
    if (fd >= 0 && close(fd) != 0) ok = false;
    return ok;
}

static void ring_external_append_hook(void *user) {
    RingExternalAppendHook *hook = (RingExternalAppendHook *)user;
    hook->calls++;
    hook->ok = ring_append_unlocked_key(hook->path, hook->key_id, hook->psk_base);
}

typedef struct RingExternalWriter {
    const char *path;
    u32 first_id;
    u32 count;
    u8 psk_base;
    atomic_uint appended;
    bool ok;
} RingExternalWriter;

static void ring_writer_id(u8 out[8], u32 value) {
    memset(out, 0, 8u);
    out[4] = (u8)(value >> 24);
    out[5] = (u8)(value >> 16);
    out[6] = (u8)(value >> 8);
    out[7] = (u8)value;
}

static void *ring_external_writer_main(void *user) {
    RingExternalWriter *writer = (RingExternalWriter *)user;
    struct timespec pause = {0, 1000000L};
    writer->ok = true;
    for (u32 i = 0u; i < writer->count; ++i) {
        u8 id[8];
        ring_writer_id(id, writer->first_id + i);
        if (!ring_append_key(writer->path, id, writer->psk_base)) {
            writer->ok = false;
            break;
        }
        atomic_fetch_add_explicit(&writer->appended, 1u, memory_order_release);
        (void)nanosleep(&pause, NULL);
    }
    return NULL;
}

static bool enroll_reply_rejected(const u8 result[41]) {
    if (result[0] != 1u) return false;
    for (u32 i = 1u; i < 41u; ++i) {
        if (result[i] != 0u) return false;
    }
    return true;
}

static bool ring_enrollment_start(RingFixture *f, const char *name, unsigned codes_mask) {
    ring_fixture_paths(f, name);
    f->config.enroll_codes_file = f->codes;
    return ring_write(f->ring, true, false) && ring_codes_write(f->codes, codes_mask) &&
           ring_fixture_start(f);
}

TEST(keyring_file_authenticates_listed_devices) {
    RingFixture f;
    RingClient a, b;
    bool written, started = false, stopped;
    int a_auth = 0, b_auth = 0;
    u32 slots = 0u, authenticated = 0u, listening = 0u;
    ring_fixture_paths(&f, "core_app_keyring_listed");
    ring_client_init(&a);
    ring_client_init(&b);
    written = ring_write(f.ring, true, true);
    if (written) started = ring_fixture_start(&f);
    if (started) {
        a_auth = ring_connect(&a, &f, k_ring_id_a, 0x10u);
        b_auth = ring_connect(&b, &f, k_ring_id_b, 0x50u);
        ring_tick(&f);
        slots = ring_authenticated_slots(&f);
    }
    ring_client_close(&a);
    ring_client_close(&b);
    stopped = ring_fixture_stop(&f);
    listening = ring_trace_count(f.trace, "event=network result=listening tls=1 auth=v2\n");
    authenticated = ring_trace_count(f.trace, " authenticated=2 ");
    u32 secrets = ring_trace_count(f.trace, "101112131415");
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(started);
    ASSERT_EQ(a_auth, 1);
    ASSERT_EQ(b_auth, 1);
    ASSERT_EQ(slots, 2u);
    ASSERT_TRUE(stopped);
    ASSERT_EQ(listening, 1u);
    ASSERT_EQ(authenticated, 1u);
    ASSERT_EQ(secrets, 0u);
}

/* Two devices authenticate with their own keyring key_id and a third
 * connection never sends AUTH. Each authenticated slot carries its device's
 * key_id in component 10 and flag 1; the unauthenticated slot reads 0. When A
 * disconnects its slot goes back to 0 with the same handle, and A
 * reconnecting shows id A again on whichever slot it gets. */
TEST(world_prediction_slot_identity_is_the_device_key_id) {
    RingFixture f;
    RingClient a, b, c, a2;
    CoreAppNetWorldTestView before;
    CoreAppNetWorldTestView after;
    CoreAppNetWorldTestView again;
    const u64 id_a = ring_key_id_u64(k_ring_id_a);
    const u64 id_b = ring_key_id_u64(k_ring_id_b);
    bool written, started = false, stopped;
    bool c_open = false, viewed = false, viewed_after = false, viewed_again = false;
    bool flags_set = false, c_zero = false, a_zero_after = false, same_handles = false;
    bool b_kept = false, others_zero = true;
    int a_auth = 0, b_auth = 0, a2_auth = 0;
    int slot_a = -1, slot_b = -1, slot_c = -1, slot_a2 = -1;
    u64 c_identity = 1u;
    memset(&before, 0, sizeof(before));
    memset(&after, 0, sizeof(after));
    memset(&again, 0, sizeof(again));
    ring_fixture_paths(&f, "core_app_world_prediction_identity");
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&c);
    ring_client_init(&a2);
    written = ring_write(f.ring, true, true);
    if (written) started = ring_world_prediction_start(&f);
    if (started) {
        a_auth = ring_connect(&a, &f, k_ring_id_a, 0x10u);
        b_auth = ring_connect(&b, &f, k_ring_id_b, 0x50u);
        c_open = ring_client_open(&c, &f);
        ring_tick(&f);
        viewed = core_app_net_transport_world_for_test(f.transport, &before) &&
                 before.prediction_slot_count == 8u;
    }
    if (viewed) {
        CoreAppNetConnectionTestView connection;
        i32 position = 0, velocity = 0;
        u32 flags_a = 0u, flags_b = 0u;
        slot_a = ring_world_slot_with_identity(&before, id_a);
        slot_b = ring_world_slot_with_identity(&before, id_b);
        flags_set = slot_a >= 0 && slot_b >= 0 && slot_a != slot_b &&
                    world_prediction_read(before.authoritative, before.prediction_slots[slot_a],
                                          &position, &velocity, &flags_a) &&
                    world_prediction_read(before.authoritative, before.prediction_slots[slot_b],
                                          &position, &velocity, &flags_b) &&
                    flags_a == 1u && flags_b == 1u;
        for (u32 i = 0u; i < 8u; ++i) {
            if (core_app_net_transport_connection_for_test(f.transport, i, &connection) &&
                connection.key != 0u && !connection.authenticated) {
                slot_c = (int)i;
            }
        }
        c_zero = slot_c >= 0 && slot_c != slot_a && slot_c != slot_b &&
                 world_prediction_read_identity(before.authoritative,
                                                before.prediction_slots[slot_c], &c_identity) &&
                 world_prediction_slot_is_zero(before.authoritative,
                                               before.prediction_slots[slot_c]);
        for (int i = 0; i < 8; ++i) {
            if (i == slot_a || i == slot_b || i == slot_c) continue;
            others_zero = others_zero && world_prediction_slot_is_zero(
                                             before.authoritative, before.prediction_slots[i]);
        }
        ring_client_close(&a);
        for (u32 i = 0u; i < 200u && ring_open_slots(&f) != 2u; ++i) ring_tick(&f);
        ring_tick(&f);
        viewed_after = core_app_net_transport_world_for_test(f.transport, &after);
    }
    if (viewed_after && slot_a >= 0 && slot_b >= 0) {
        u64 b_identity = 0u;
        a_zero_after = world_prediction_slot_is_zero(after.authoritative,
                                                     after.prediction_slots[slot_a]);
        same_handles = memcmp(before.prediction_slots, after.prediction_slots,
                              sizeof(before.prediction_slots)) == 0;
        b_kept = world_prediction_read_identity(after.authoritative,
                                                after.prediction_slots[slot_b], &b_identity) &&
                 b_identity == id_b;
        a2_auth = ring_connect(&a2, &f, k_ring_id_a, 0x10u);
        ring_tick(&f);
        viewed_again = core_app_net_transport_world_for_test(f.transport, &again);
        if (viewed_again) slot_a2 = ring_world_slot_with_identity(&again, id_a);
    }
    ring_client_close(&a);
    ring_client_close(&b);
    ring_client_close(&c);
    ring_client_close(&a2);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(started);
    ASSERT_EQ(a_auth, 1);
    ASSERT_EQ(b_auth, 1);
    ASSERT_TRUE(c_open);
    ASSERT_TRUE(viewed);
    ASSERT_NEQ(id_a, id_b);
    ASSERT_TRUE(slot_a >= 0);
    ASSERT_TRUE(slot_b >= 0);
    ASSERT_TRUE(flags_set);
    ASSERT_TRUE(c_zero);
    ASSERT_EQ(c_identity, 0u);
    ASSERT_TRUE(others_zero);
    ASSERT_TRUE(viewed_after);
    ASSERT_TRUE(a_zero_after);
    ASSERT_TRUE(same_handles);
    ASSERT_TRUE(b_kept);
    ASSERT_EQ(a2_auth, 1);
    ASSERT_TRUE(viewed_again);
    ASSERT_TRUE(slot_a2 >= 0);
    ASSERT_NEQ(slot_a2, slot_b);
    ASSERT_TRUE(stopped);
}

static const u8 k_ring_id_c[8] = {'d', 'e', 'v', 'i', 'c', 'e', '0', 'c'};

static bool ring_client_send(RingClient *c, u16 message_id, u16 version, const void *payload,
                             usize size) {
    u8 wire[BREAK_NET_ENVELOPE_HEADER_SIZE + 64u];
    BreakNetEnvelope env;
    SnowNetworkBuffer *out = NULL;
    usize wire_size = 0u;
    bool ok;
    memset(&env, 0, sizeof(env));
    env.protocol_version = version;
    env.message_id = message_id;
    env.sequence = c->next_seq++;
    env.payload = payload;
    env.payload_size = size;
    if (size > 64u ||
        break_net_envelope_encode(&env, wire, sizeof(wire), &wire_size) != BREAK_NET_ENVELOPE_OK ||
        SnowNetworkBufferCreate(&out) != SNOW_OK) {
        return false;
    }
    ok = SnowSslWrite(c->ssl, (const char *)wire, wire_size, out) == 0 && ring_client_flush(c, out);
    SnowNetworkBufferDestroy(out);
    return ok;
}

/* A's side of the World stream: every World fragment from the server goes
 * into a receiving BreakWorldSession and, in parallel, into an inspector that
 * decodes the packet header and slot records. Each completed packet is
 * drained into `world` at once and the queued ACK is sent back over TLS. */
typedef struct InterestPeer {
    const BreakComponentSchemaRegistry *schemas;
    BreakWorldSession *session;
    World *world;
    BreakReplicationReassembler *inspector;
    u64 inspected_id;
    u64 stream_epoch;
    u32 own_slot;
    u32 watch_bit;
    WorldAttempt last;
    u32 applied;
    u32 fulls;
    u32 watch_leaves_as_delta;
    u32 watch_enters_as_delta;
    u32 mismatches;
    u32 missing_fixed_or_own;
    u32 need_full_controls;
    u32 send_failures;
} InterestPeer;

static u64 interest_peer_clock(void *user) {
    (void)user;
    return ring_now_ms();
}

static bool interest_peer_create(InterestPeer *p, const CoreAppNetWorldTestView *server,
                                 int own_slot, int watch_slot) {
    BreakWorldSessionConfig config;
    memset(p, 0, sizeof(*p));
    p->schemas = server->schemas;
    p->own_slot = (u32)own_slot;
    p->watch_bit = 1u << (u32)watch_slot;
    p->world = world_create();
    if (!p->world) return false;
    for (ComponentType component = 1u; component <= 12u; ++component) {
        const BreakComponentSchema *schema = break_schema_lookup(server->schemas, component);
        if (!schema) return false;
        world_register_component(p->world, component, (u32)schema->size);
    }
    memset(&config, 0, sizeof(config));
    config.schemas = server->schemas;
    config.protocol_version = 1u;
    config.level_generation = server->level_generation;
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
    config.bridge.clock = interest_peer_clock;
    config.packet_byte_limit = 16384u;
    p->session = break_world_session_create(&config);
    p->stream_epoch = break_world_session_stream_epoch(1u, break_schema_hash(server->schemas),
                                                       server->level_generation);
    return p->session && break_world_session_open(p->session, 1u);
}

static void interest_peer_dispose(InterestPeer *p) {
    break_replication_reassembler_destroy(p->inspector);
    break_world_session_destroy(p->session);
    world_destroy(p->world);
    memset(p, 0, sizeof(*p));
}

static bool interest_peer_has_slot(const InterestPeer *p, u32 slot) {
    return world_entity_exists(p->world, (Entity){3u + slot, 1u});
}

/* Polls the next control the receiving session queued and encodes it as a
 * v2 BRWC payload; counts NEED_FULL. False when none is queued. */
static bool interest_peer_next_control(InterestPeer *p,
                                       u8 payload[BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2]) {
    BreakWorldSessionControl control;
    if (!break_world_session_poll_control(p->session, 1u, &control)) return false;
    memset(payload, 0, BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2);
    memcpy(payload, "BRWC", 4u);
    world_put16(payload + 4u, 2u);
    world_put16(payload + 6u, (u16)control.kind);
    world_put64(payload + 8u, control.delta_id);
    world_put64(payload + 16u, control.target_snapshot_id);
    world_put64(payload + 24u, control.target_tick);
    world_put64(payload + 32u, control.level_generation);
    if (control.kind == BREAK_WORLD_SESSION_CONTROL_NEED_FULL) p->need_full_controls++;
    return true;
}

static void interest_peer_send_controls(InterestPeer *p, RingClient *c) {
    u8 payload[BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2];
    while (interest_peer_next_control(p, payload)) {
        if (!ring_client_send(c, BREAK_NET_MESSAGE_ID_WORLD_CONTROL, 2u, payload,
                              sizeof(payload))) {
            p->send_failures++;
        }
    }
}

static void interest_peer_apply(InterestPeer *p, const WorldAttempt *attempt) {
    BreakWorldSnapshot *rebuilt;
    u64 baseline_id = 0u;
    if (break_world_session_drain(p->session, 1u, p->world, 1u) != 1u) {
        p->mismatches++;
        return;
    }
    rebuilt = break_world_snapshot_build(p->world, p->schemas, attempt->target_tick);
    if (!rebuilt || break_world_snapshot_id(rebuilt) != attempt->target_snapshot_id ||
        !break_world_session_baseline(p->session, 1u, &baseline_id, NULL) ||
        baseline_id != attempt->target_snapshot_id) {
        p->mismatches++;
    }
    break_world_snapshot_release(rebuilt);
    if (!world_entity_exists(p->world, (Entity){1u, 1u}) ||
        !world_entity_exists(p->world, (Entity){2u, 1u}) ||
        !interest_peer_has_slot(p, p->own_slot)) {
        p->missing_fixed_or_own++;
    }
    if (attempt->kind == BREAK_WORLD_DELTA_WIRE_FULL) {
        p->fulls++;
    } else {
        if (attempt->slots_destroyed & p->watch_bit) p->watch_leaves_as_delta++;
        if (attempt->slots_created & p->watch_bit) p->watch_enters_as_delta++;
    }
    p->last = *attempt;
    p->applied++;
}

/* Feeds one World fragment to the session and the inspector; true when it
 * completed a packet, which is then applied. */
static bool interest_peer_feed(InterestPeer *p, const BreakNetOwnedMessage *message) {
    BreakReplicationFragment fragment;
    u8 *payload = NULL;
    usize payload_size = 0u;
    bool applied = false;
    if (!break_replication_session_handle_message(1u, message,
                                                  break_world_session_bridge(p->session)) ||
        break_replication_wire_decode(message->data, message->size, &fragment) !=
            BREAK_REPLICATION_FRAGMENT_OK) {
        p->mismatches++;
        return false;
    }
    if (!p->inspector || fragment.delta_id != p->inspected_id) {
        break_replication_reassembler_destroy(p->inspector);
        p->inspector = break_replication_reassembler_create(p->stream_epoch);
        p->inspected_id = fragment.delta_id;
    }
    if (p->inspector &&
        break_replication_reassembler_push(p->inspector, &fragment, &payload, &payload_size) ==
            BREAK_REPLICATION_REASSEMBLY_COMPLETE) {
        BreakWorldDeltaWire decoded;
        WorldAttempt attempt;
        memset(&attempt, 0, sizeof(attempt));
        if (break_world_delta_wire_decode(payload, payload_size, &decoded) ==
            BREAK_WORLD_DELTA_WIRE_OK) {
            attempt.delta_id = fragment.delta_id;
            attempt.kind = decoded.kind;
            attempt.base_snapshot_id = decoded.base_snapshot_id;
            attempt.target_snapshot_id = decoded.target_snapshot_id;
            attempt.target_tick = decoded.target_tick;
            world_attempt_read_prediction(&attempt, &decoded);
            break_world_delta_wire_clear(&decoded);
            interest_peer_apply(p, &attempt);
            applied = true;
        } else {
            p->mismatches++;
        }
        break_replication_reassembly_free(payload);
    }
    return applied;
}

/* Feeds one World fragment received over TLS; ACKs the packet it completes. */
static void interest_peer_accept(InterestPeer *p, RingClient *c, const BreakNetEnvelope *env) {
    BreakNetOwnedMessage message;
    memset(&message, 0, sizeof(message));
    message.message_id = env->message_id;
    message.protocol_version = env->protocol_version;
    message.sequence = env->sequence;
    message.data = (void *)env->payload;
    message.size = env->payload_size;
    if (interest_peer_feed(p, &message)) interest_peer_send_controls(p, c);
}

/* Receives A's World packets until the last one applied equals the server's
 * authoritative snapshot at that tick reduced to the fixed objects and the
 * `slots` mask. */
static bool interest_peer_wait_view(InterestPeer *p, RingClient *c, RingFixture *f, u32 slots,
                                    u32 timeout_ms) {
    u64 deadline = ring_now_ms() + timeout_ms;
    while (ring_now_ms() < deadline) {
        BreakNetEnvelope env;
        u32 applied = p->applied;
        int got = ring_client_recv(c, &env, 50u);
        if (got < 0) return false;
        if (got == 0 || env.message_id != BREAK_NET_MESSAGE_ID_WORLD_DELTA) continue;
        interest_peer_accept(p, c, &env);
        if (p->applied != applied) {
            CoreAppNetWorldTestView view;
            BreakWorldSnapshot *server;
            u64 expected = 0u;
            if (!core_app_net_transport_world_for_test(f->transport, &view)) return false;
            server = break_world_snapshot_build(view.authoritative, view.schemas,
                                                p->last.target_tick);
            if (server) expected = world_interest_expected_id(server, slots);
            break_world_snapshot_release(server);
            if (expected != 0u && expected == p->last.target_snapshot_id) return true;
        }
    }
    return false;
}

static bool interest_peer_wait_identity_view(InterestPeer *p, RingClient *c, RingFixture *f,
                                             u32 self_slot, u32 timeout_ms) {
    const u32 all_slots = (1u << CORE_APP_NET_MAX_CONNECTIONS) - 1u;
    u64 deadline = ring_now_ms() + timeout_ms;
    while (ring_now_ms() < deadline) {
        BreakNetEnvelope env;
        u32 applied = p->applied;
        int got = ring_client_recv(c, &env, 50u);
        if (got < 0) return false;
        if (got == 0 || env.message_id != BREAK_NET_MESSAGE_ID_WORLD_DELTA) continue;
        interest_peer_accept(p, c, &env);
        if (p->applied != applied) {
            CoreAppNetWorldTestView view;
            BreakWorldSnapshot *server;
            u64 expected = 0u;
            if (!core_app_net_transport_world_for_test(f->transport, &view)) return false;
            server = break_world_snapshot_build(view.authoritative, view.schemas,
                                                p->last.target_tick);
            if (server) expected = world_interest_expected_identity_id(server, all_slots, self_slot);
            break_world_snapshot_release(server);
            if (expected != 0u && expected == p->last.target_snapshot_id) return true;
        }
    }
    return false;
}

/* Three devices authenticate over TLS against a keyring and the server runs
 * with radius 10. A stays at 0 and B at 5; C starts at 100, moves to 10
 * (exactly the radius), back to 100 and to 10 again. A applies every World
 * packet it receives in a receiving World session: after each move its World
 * equals its view (fixed objects, A, B, and C only when within 10), C leaves
 * and re-enters as deltas, and A never needs a full. */
TEST(world_prediction_interest_enter_leave_reenter_travel_as_deltas) {
    RingFixture f;
    RingClient a, b, c;
    InterestPeer peer;
    InterestPeer counts;
    CoreAppNetWorldTestView view;
    BreakWorldSessionStats stats;
    u64 server_key[3] = {0u, 0u, 0u};
    int slot[3] = {-1, -1, -1};
    int auth[3] = {0, 0, 0};
    bool written, started = false, viewed = false, peer_ready = false, stopped;
    bool moved_out = false, moved_in = false, moved_out_again = false, moved_in_again = false;
    bool far_view = false, near_view = false, far_again_view = false, near_again_view = false;
    bool far_absent = false, near_present = false, far_again_absent = false;
    bool near_again_present = false;
    i32 near_position = 0, near_again_position = 0;
    u32 ab = 0u, abc = 0u;
    memset(&peer, 0, sizeof(peer));
    memset(&stats, 0, sizeof(stats));
    ring_fixture_paths(&f, "core_app_world_prediction_interest");
    f.config.prediction_interest_radius = 10u;
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&c);
    written = ring_write(f.ring, true, true) && ring_append_key(f.ring, k_ring_id_c, 0x90u);
    if (written) started = ring_world_prediction_start(&f);
    if (started) {
        const u8 *ids[3] = {k_ring_id_a, k_ring_id_b, k_ring_id_c};
        auth[0] = ring_connect(&a, &f, k_ring_id_a, 0x10u);
        auth[1] = ring_connect(&b, &f, k_ring_id_b, 0x50u);
        auth[2] = ring_connect(&c, &f, k_ring_id_c, 0x90u);
        ring_tick(&f);
        viewed = core_app_net_transport_world_for_test(f.transport, &view);
        for (u32 i = 0u; viewed && i < 3u; ++i) {
            CoreAppNetConnectionTestView connection;
            slot[i] = ring_world_slot_with_identity(&view, ring_key_id_u64(ids[i]));
            viewed = slot[i] >= 0 &&
                     core_app_net_transport_connection_for_test(f.transport, (u32)slot[i],
                                                                &connection) &&
                     connection.authenticated;
            server_key[i] = viewed ? connection.key : 0u;
        }
    }
    if (viewed) {
        ab = (1u << (u32)slot[0]) | (1u << (u32)slot[1]);
        abc = ab | (1u << (u32)slot[2]);
        peer_ready = interest_peer_create(&peer, &view, slot[0], slot[2]);
    }
    if (peer_ready) {
        moved_out = world_interest_move(f.transport, server_key[1], 0, 5) &&
                    world_interest_move(f.transport, server_key[2], 0, 100);
        far_view = moved_out && interest_peer_wait_view(&peer, &a, &f, ab, 5000u);
        far_absent = far_view && interest_peer_has_slot(&peer, (u32)slot[1]) &&
                     !interest_peer_has_slot(&peer, (u32)slot[2]);
    }
    if (far_view) {
        moved_in = world_interest_move(f.transport, server_key[2], 100, 10);
        near_view = moved_in && interest_peer_wait_view(&peer, &a, &f, abc, 5000u);
        near_present = near_view && interest_peer_has_slot(&peer, (u32)slot[2]);
        if (near_present) {
            near_position = *(const i32 *)world_get_component(
                peer.world, (Entity){3u + (u32)slot[2], 1u}, 7u);
        }
    }
    if (near_view) {
        moved_out_again = world_interest_move(f.transport, server_key[2], 10, 100);
        far_again_view = moved_out_again && interest_peer_wait_view(&peer, &a, &f, ab, 5000u);
        far_again_absent = far_again_view && !interest_peer_has_slot(&peer, (u32)slot[2]);
    }
    if (far_again_view) {
        moved_in_again = world_interest_move(f.transport, server_key[2], 100, 10);
        near_again_view = moved_in_again && interest_peer_wait_view(&peer, &a, &f, abc, 5000u);
        near_again_present = near_again_view && interest_peer_has_slot(&peer, (u32)slot[2]);
        if (near_again_present) {
            near_again_position = *(const i32 *)world_get_component(
                peer.world, (Entity){3u + (u32)slot[2], 1u}, 7u);
        }
    }
    if (peer.session) break_world_session_stats(peer.session, &stats);
    counts = peer;
    interest_peer_dispose(&peer);
    ring_client_close(&a);
    ring_client_close(&b);
    ring_client_close(&c);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);

    ASSERT_TRUE(written);
    ASSERT_TRUE(started);
    ASSERT_EQ(auth[0], 1);
    ASSERT_EQ(auth[1], 1);
    ASSERT_EQ(auth[2], 1);
    ASSERT_TRUE(viewed);
    ASSERT_TRUE(peer_ready);
    ASSERT_TRUE(moved_out);
    ASSERT_TRUE(far_view);
    ASSERT_TRUE(far_absent);
    ASSERT_TRUE(moved_in);
    ASSERT_TRUE(near_view);
    ASSERT_TRUE(near_present);
    ASSERT_EQ(near_position, 10);
    ASSERT_TRUE(moved_out_again);
    ASSERT_TRUE(far_again_view);
    ASSERT_TRUE(far_again_absent);
    ASSERT_TRUE(moved_in_again);
    ASSERT_TRUE(near_again_view);
    ASSERT_TRUE(near_again_present);
    ASSERT_EQ(near_again_position, 10);
    ASSERT_EQ(counts.fulls, 1u);
    ASSERT_TRUE(counts.watch_leaves_as_delta >= 1u);
    ASSERT_TRUE(counts.watch_enters_as_delta >= 2u);
    ASSERT_EQ(counts.mismatches, 0u);
    ASSERT_EQ(counts.missing_fixed_or_own, 0u);
    ASSERT_EQ(counts.need_full_controls, 0u);
    ASSERT_EQ(counts.send_failures, 0u);
    ASSERT_EQ(stats.need_full_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_TRUE(stats.applied_packets >= 4u);
    ASSERT_TRUE(stopped);
}

/* Three devices authenticate over TLS against a keyring and the server runs
 * with radius 5. A stays at (0,0) and B moves to (3,4), exactly 5 away; C
 * moves to (4,4), outside. A's World holds B and not C. C then moves to
 * (3,4): it enters A's view as a delta, at x 3 and y 4, and A never needs a
 * full. */
TEST(world_prediction_interest_diagonal_enter_travels_as_a_delta) {
    RingFixture f;
    RingClient a, b, c;
    InterestPeer peer;
    InterestPeer counts;
    CoreAppNetWorldTestView view;
    BreakWorldSessionStats stats;
    u64 server_key[3] = {0u, 0u, 0u};
    int slot[3] = {-1, -1, -1};
    int auth[3] = {0, 0, 0};
    bool written, started = false, viewed = false, peer_ready = false, stopped;
    bool moved_out = false, moved_in = false;
    bool far_view = false, near_view = false, far_absent = false, near_present = false;
    i32 near_x = 0, near_y = 0;
    u32 ab = 0u, abc = 0u;
    memset(&peer, 0, sizeof(peer));
    memset(&stats, 0, sizeof(stats));
    ring_fixture_paths(&f, "core_app_world_prediction_interest_2d");
    f.config.prediction_interest_radius = 5u;
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&c);
    written = ring_write(f.ring, true, true) && ring_append_key(f.ring, k_ring_id_c, 0x90u);
    if (written) started = ring_world_prediction_start(&f);
    if (started) {
        const u8 *ids[3] = {k_ring_id_a, k_ring_id_b, k_ring_id_c};
        auth[0] = ring_connect(&a, &f, k_ring_id_a, 0x10u);
        auth[1] = ring_connect(&b, &f, k_ring_id_b, 0x50u);
        auth[2] = ring_connect(&c, &f, k_ring_id_c, 0x90u);
        ring_tick(&f);
        viewed = core_app_net_transport_world_for_test(f.transport, &view);
        for (u32 i = 0u; viewed && i < 3u; ++i) {
            CoreAppNetConnectionTestView connection;
            slot[i] = ring_world_slot_with_identity(&view, ring_key_id_u64(ids[i]));
            viewed = slot[i] >= 0 &&
                     core_app_net_transport_connection_for_test(f.transport, (u32)slot[i],
                                                                &connection) &&
                     connection.authenticated;
            server_key[i] = viewed ? connection.key : 0u;
        }
    }
    if (viewed) {
        ab = (1u << (u32)slot[0]) | (1u << (u32)slot[1]);
        abc = ab | (1u << (u32)slot[2]);
        peer_ready = interest_peer_create(&peer, &view, slot[0], slot[2]);
    }
    if (peer_ready) {
        moved_out = world_interest_move_xy(f.transport, server_key[1], 0, 0, 3, 4) &&
                    world_interest_move_xy(f.transport, server_key[2], 0, 0, 4, 4);
        far_view = moved_out && interest_peer_wait_view(&peer, &a, &f, ab, 5000u);
        far_absent = far_view && interest_peer_has_slot(&peer, (u32)slot[1]) &&
                     !interest_peer_has_slot(&peer, (u32)slot[2]);
    }
    if (far_view) {
        moved_in = world_interest_move_xy(f.transport, server_key[2], 4, 4, 3, 4);
        near_view = moved_in && interest_peer_wait_view(&peer, &a, &f, abc, 5000u);
        near_present = near_view && interest_peer_has_slot(&peer, (u32)slot[2]);
        if (near_present) {
            const Entity entity = {3u + (u32)slot[2], 1u};
            const i32 *x = (const i32 *)world_get_component(peer.world, entity, 7u);
            const i32 *y = (const i32 *)world_get_component(peer.world, entity, 11u);
            near_x = x ? *x : -1;
            near_y = y ? *y : -1;
        }
    }
    if (peer.session) break_world_session_stats(peer.session, &stats);
    counts = peer;
    interest_peer_dispose(&peer);
    ring_client_close(&a);
    ring_client_close(&b);
    ring_client_close(&c);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);

    ASSERT_TRUE(written);
    ASSERT_TRUE(started);
    ASSERT_EQ(auth[0], 1);
    ASSERT_EQ(auth[1], 1);
    ASSERT_EQ(auth[2], 1);
    ASSERT_TRUE(viewed);
    ASSERT_TRUE(peer_ready);
    ASSERT_TRUE(moved_out);
    ASSERT_TRUE(far_view);
    ASSERT_TRUE(far_absent);
    ASSERT_TRUE(moved_in);
    ASSERT_TRUE(near_view);
    ASSERT_TRUE(near_present);
    ASSERT_EQ(near_x, 3);
    ASSERT_EQ(near_y, 4);
    ASSERT_EQ(counts.fulls, 1u);
    ASSERT_TRUE(counts.watch_enters_as_delta >= 1u);
    ASSERT_EQ(counts.mismatches, 0u);
    ASSERT_EQ(counts.missing_fixed_or_own, 0u);
    ASSERT_EQ(counts.need_full_controls, 0u);
    ASSERT_EQ(counts.send_failures, 0u);
    ASSERT_EQ(stats.need_full_packets, 0u);
    ASSERT_EQ(stats.rejected_packets, 0u);
    ASSERT_TRUE(stopped);
}

/* Hands every queued World fragment to the receiving session of its
 * connection and returns that session's controls to the transport. */
static void world_interest_2d_pump(AspectTransportFixture *fixture,
                                   const BreakConnectionKey keys[4], InterestPeer peers[4],
                                   u32 *control_failures) {
    for (;;) {
        BreakConnectionKey key = 0u;
        BreakNetOwnedMessage outbound;
        u32 k = 4u;
        if (break_net_reactor_poll_outbound_for_test(fixture->reactor, &key, &outbound) !=
            BREAK_NET_EVENT_OK) {
            break;
        }
        for (u32 i = 0u; i < 4u; ++i) {
            if (keys[i] == key) k = i;
        }
        if (k < 4u && outbound.message_id == BREAK_NET_MESSAGE_ID_WORLD_DELTA &&
            interest_peer_feed(&peers[k], &outbound)) {
            u8 payload[BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2];
            while (interest_peer_next_control(&peers[k], payload)) {
                BreakNetOwnedMessage control;
                memset(&control, 0, sizeof(control));
                control.message_id = BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
                control.protocol_version = 2u;
                control.sequence = 1u;
                control.data = payload;
                control.size = sizeof(payload);
                if (!core_app_net_transport_world_control_for_test(fixture->transport, key,
                                                                   &control)) {
                    (*control_failures)++;
                }
            }
        }
        break_net_message_release(&outbound);
    }
}

/* The four bodies of world_prediction_interest_full_culls_by_the_2d_distance
 * on the reliable log path. Each connection's first full is the epoch of the
 * tick it opened, before the bodies moved, so every connection ACKs and
 * applies its packets in a receiving World session until it reaches the
 * current tick. Its World must then equal the server's snapshot of that tick
 * culled to the 2D view, with D at x 5, y 0 in A's World. */
TEST(world_prediction_interest_reliable_path_culls_by_the_2d_distance) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    InterestPeer peers[4];
    BreakWorldSessionStats stats[4];
    const BreakConnectionKey keys[4] = {0x7c11u, 0x7c12u, 0x7c13u, 0x7c14u};
    int slots[4] = {-1, -1, -1, -1};
    u32 masks[4] = {0u, 0u, 0u, 0u};
    u64 expected[4] = {0u, 0u, 0u, 0u};
    u64 reached[4] = {0u, 0u, 0u, 0u};
    u32 presence_mismatches[4] = {0u, 0u, 0u, 0u};
    u32 control_failures = 0u;
    i32 d_x = -1, d_y = -1;
    bool ready, reliable = false, peers_ready = false, caught_up = false, destroyed;
    memset(peers, 0, sizeof(peers));
    memset(stats, 0, sizeof(stats));

    ready = world_interest_bodies_xy(&fixture, "core_app_world_interest_2d_reliable.port", true,
                                     5u, 4u, keys, k_interest_2d_xs, k_interest_2d_ys, slots) &&
            core_app_net_transport_world_for_test(fixture.transport, &view);
    if (ready) {
        reliable = view.reliable;
        peers_ready = true;
        for (u32 i = 0u; i < 4u; ++i) {
            masks[i] = world_interest_2d_mask(slots, i);
            peers_ready = peers_ready &&
                          interest_peer_create(&peers[i], &view, slots[i], slots[(i + 2u) % 4u]);
        }
    }
    for (u32 round = 0u; peers_ready && !caught_up && round < 16u; ++round) {
        world_fixture_tick(&fixture);
        world_interest_2d_pump(&fixture, keys, peers, &control_failures);
        caught_up = true;
        for (u32 i = 0u; i < 4u; ++i) {
            caught_up = caught_up && peers[i].applied > 0u &&
                        peers[i].last.target_tick == (u64)fixture.tick;
        }
    }
    if (caught_up && core_app_net_transport_world_for_test(fixture.transport, &view)) {
        BreakWorldSnapshot *server =
            break_world_snapshot_build(view.authoritative, view.schemas, fixture.tick);
        for (u32 i = 0u; server && i < 4u; ++i) {
            expected[i] = world_interest_expected_id(server, masks[i]);
            reached[i] = peers[i].last.target_snapshot_id;
            for (u32 other = 0u; other < 4u; ++other) {
                const u32 bit = 1u << (u32)slots[other];
                if (interest_peer_has_slot(&peers[i], (u32)slots[other]) !=
                    ((masks[i] & bit) != 0u)) {
                    presence_mismatches[i]++;
                }
            }
        }
        break_world_snapshot_release(server);
        if (interest_peer_has_slot(&peers[0], (u32)slots[3])) {
            const Entity entity = {3u + (u32)slots[3], 1u};
            const i32 *x = (const i32 *)world_get_component(peers[0].world, entity, 7u);
            const i32 *y = (const i32 *)world_get_component(peers[0].world, entity, 11u);
            d_x = x ? *x : -1;
            d_y = y ? *y : -1;
        }
    }
    for (u32 i = 0u; i < 4u; ++i) {
        if (peers[i].session) break_world_session_stats(peers[i].session, &stats[i]);
    }
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);
    for (u32 i = 0u; i < 4u; ++i) interest_peer_dispose(&peers[i]);

    ASSERT_TRUE(ready);
    ASSERT_TRUE(reliable);
    ASSERT_TRUE(peers_ready);
    ASSERT_TRUE(caught_up);
    for (u32 i = 0u; i < 4u; ++i) {
        ASSERT_NEQ(expected[i], 0u);
        ASSERT_EQ(reached[i], expected[i]);
        ASSERT_EQ(presence_mismatches[i], 0u);
        ASSERT_EQ(stats[i].need_full_packets, 0u);
        ASSERT_EQ(stats[i].rejected_packets, 0u);
    }
    ASSERT_EQ(control_failures, 0u);
    ASSERT_EQ(d_x, 5);
    ASSERT_EQ(d_y, 0);
    ASSERT_TRUE(destroyed);
}

#define WORLD_INTEREST_RUN_TICKS 16u

/* One run of world_interest_run: three receiving sessions, the view each
 * connection should hold at every recorded tick, and what arrived. */
typedef struct WorldInterestRun {
    bool ready;
    bool peers_ready;
    bool moved;
    bool destroyed;
    InterestPeer peers[3];
    BreakWorldSessionStats stats[3];
    u64 expected[WORLD_INTEREST_RUN_TICKS + 1u][3];
    u32 first_recorded_tick;
    u32 last_tick;
    u32 checked[3];
    u32 view_mismatches[3];
    u32 gaps[3];
    u32 control_failures;
    u32 slot_presence_mismatches[3];
    CoreAppNetWorldTestView end;
} WorldInterestRun;

/* Which slots `viewer` may see when the bodies sit at positions[0..2]. */
static u32 world_interest_mask(const int slots[3], const i32 positions[3], u32 viewer,
                               u32 radius) {
    u32 mask = 0u;
    for (u32 other = 0u; other < 3u; ++other) {
        const i32 viewer_position[3] = {positions[viewer], 0, 0};
        const i32 other_position[3] = {positions[other], 0, 0};
        if (core_app_prediction_slot_in_interest((u32)slots[viewer], viewer_position, true,
                                                 (u32)slots[other], other_position, true,
                                                 radius)) {
            mask |= 1u << (u32)slots[other];
        }
    }
    return mask;
}

/* Hands every queued World fragment to the peer of its connection; each
 * packet a peer completes is checked against the view recorded for its
 * target tick and against the previous packet's tick, then ACKed back. */
static void world_interest_pump(AspectTransportFixture *fixture, const BreakConnectionKey keys[3],
                                const int slots[3], const u32 masks[3], WorldInterestRun *run) {
    for (;;) {
        BreakConnectionKey key = 0u;
        BreakNetOwnedMessage outbound;
        u32 k = 3u;
        if (break_net_reactor_poll_outbound_for_test(fixture->reactor, &key, &outbound) !=
            BREAK_NET_EVENT_OK) {
            break;
        }
        for (u32 i = 0u; i < 3u; ++i) {
            if (keys[i] == key) k = i;
        }
        if (k < 3u && outbound.message_id == BREAK_NET_MESSAGE_ID_WORLD_DELTA) {
            InterestPeer *p = &run->peers[k];
            const u64 previous_tick = p->applied != 0u ? p->last.target_tick : 0u;
            if (interest_peer_feed(p, &outbound)) {
                const u64 tick = p->last.target_tick;
                u8 payload[BREAK_WORLD_SESSION_CONTROL_WIRE_SIZE_V2];
                if (p->applied > 1u && tick != previous_tick + 1u) run->gaps[k]++;
                if (tick >= run->first_recorded_tick && tick <= WORLD_INTEREST_RUN_TICKS &&
                    run->expected[tick][k] != 0u) {
                    run->checked[k]++;
                    if (p->last.target_snapshot_id != run->expected[tick][k]) {
                        run->view_mismatches[k]++;
                    }
                    if (tick == (u64)fixture->tick) {
                        for (u32 other = 0u; other < 3u; ++other) {
                            const u32 bit = 1u << (u32)slots[other];
                            if (interest_peer_has_slot(p, (u32)slots[other]) !=
                                ((masks[k] & bit) != 0u)) {
                                run->slot_presence_mismatches[k]++;
                            }
                        }
                    }
                }
                while (interest_peer_next_control(p, payload)) {
                    BreakNetOwnedMessage control;
                    memset(&control, 0, sizeof(control));
                    control.message_id = BREAK_NET_MESSAGE_ID_WORLD_CONTROL;
                    control.protocol_version = 2u;
                    control.sequence = 1u;
                    control.data = payload;
                    control.size = sizeof(payload);
                    if (!core_app_net_transport_world_control_for_test(fixture->transport, key,
                                                                       &control)) {
                        run->control_failures++;
                    }
                }
            }
        }
        break_net_message_release(&outbound);
    }
}

/* Three devices at 0, 5 and 100 with radius 10. Two ticks bring every
 * connection to the current tick; from then on C moves to 10 (exactly the
 * radius from A), back to 100 and to 10 again, three ticks each, while every
 * connection's packets are applied and ACKed at once. expected[tick][i] is
 * the server's snapshot of that tick reduced to connection i's view. */
static void world_interest_run(WorldInterestRun *run, const char *name, bool reliable) {
    AspectTransportFixture fixture;
    const BreakConnectionKey keys[3] = {0x7f01u, 0x7f02u, 0x7f03u};
    i32 positions[3] = {0, 5, 100};
    static const i32 c_positions[4] = {100, 10, 100, 10};
    int slots[3] = {-1, -1, -1};
    u32 masks[3] = {0u, 0u, 0u};
    memset(run, 0, sizeof(*run));
    run->ready = world_interest_three_bodies(&fixture, name, reliable, 10u, keys, positions, slots);
    if (run->ready && core_app_net_transport_world_for_test(fixture.transport, &run->end)) {
        run->peers_ready = true;
        for (u32 i = 0u; i < 3u; ++i) {
            run->peers_ready = run->peers_ready &&
                               interest_peer_create(&run->peers[i], &run->end, slots[i],
                                                    slots[(i + 2u) % 3u]);
        }
    }
    run->moved = run->peers_ready;
    run->first_recorded_tick = fixture.tick + 1u;
    for (u32 phase = 0u; run->moved && phase < 4u; ++phase) {
        if (positions[2] != c_positions[phase]) {
            run->moved = world_interest_move(fixture.transport, keys[2], positions[2],
                                             c_positions[phase]);
            positions[2] = c_positions[phase];
        }
        for (u32 i = 0u; i < 3u; ++i) masks[i] = world_interest_mask(slots, positions, i, 10u);
        for (u32 round = 0u; run->moved && round < (phase == 0u ? 5u : 3u); ++round) {
            BreakWorldSnapshot *server;
            world_fixture_tick(&fixture);
            if (fixture.tick > WORLD_INTEREST_RUN_TICKS ||
                !core_app_net_transport_world_for_test(fixture.transport, &run->end)) {
                run->moved = false;
                break;
            }
            server = break_world_snapshot_build(run->end.authoritative, run->end.schemas,
                                                fixture.tick);
            for (u32 i = 0u; server && i < 3u; ++i) {
                run->expected[fixture.tick][i] = world_interest_expected_id(server, masks[i]);
            }
            break_world_snapshot_release(server);
            world_interest_pump(&fixture, keys, slots, masks, run);
        }
    }
    run->last_tick = fixture.tick;
    (void)core_app_net_transport_world_for_test(fixture.transport, &run->end);
    for (u32 i = 0u; i < 3u; ++i) {
        if (run->peers[i].session) break_world_session_stats(run->peers[i].session, &run->stats[i]);
    }
    run->destroyed = fixture.transport && transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);
}

static void world_interest_run_dispose(WorldInterestRun *run) {
    for (u32 i = 0u; i < 3u; ++i) interest_peer_dispose(&run->peers[i]);
}

/* With --world-reliable and radius 10, every epoch reaches each of three
 * connections culled to that connection's view, which is the view the
 * publication path sends for the same tick: one full, then deltas for every
 * tick in order with no gap, C leaving and re-entering A's view as deltas,
 * and no NEED_FULL. The publication path, run on the same schedule, matches
 * the same culled views and slot presence on the ticks it sends, without a
 * gap, and ends on the same views. */
TEST(world_prediction_interest_reliable_culls_every_epoch_per_connection) {
    WorldInterestRun reliable;
    WorldInterestRun publication;
    InterestPeer counts[3];
    u64 reliable_last[3], publication_last[3];
    world_interest_run(&reliable, "core_app_world_interest_reliable_epochs.port", true);
    world_interest_run(&publication, "core_app_world_interest_publication_epochs.port", false);
    for (u32 i = 0u; i < 3u; ++i) {
        counts[i] = reliable.peers[i];
        reliable_last[i] = reliable.peers[i].last.target_snapshot_id;
        publication_last[i] = publication.peers[i].last.target_snapshot_id;
    }
    world_interest_run_dispose(&reliable);
    world_interest_run_dispose(&publication);

    ASSERT_TRUE(reliable.ready);
    ASSERT_TRUE(reliable.peers_ready);
    ASSERT_TRUE(reliable.moved);
    ASSERT_TRUE(reliable.destroyed);
    ASSERT_TRUE(reliable.end.reliable);
    ASSERT_EQ(reliable.last_tick, WORLD_INTEREST_RUN_TICKS);
    ASSERT_EQ(reliable.control_failures, 0u);
    ASSERT_EQ(reliable.end.reliable_evictions, 0u);
    ASSERT_EQ(reliable.end.terminal_errors, 0u);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(counts[i].last.target_tick, (u64)WORLD_INTEREST_RUN_TICKS);
        /* one packet per tick since the level started: none skipped or coalesced */
        ASSERT_EQ(counts[i].applied, WORLD_INTEREST_RUN_TICKS);
        /* every tick from the first recorded one on, each its own view */
        ASSERT_EQ(reliable.checked[i],
                  WORLD_INTEREST_RUN_TICKS - reliable.first_recorded_tick + 1u);
        ASSERT_EQ(reliable.view_mismatches[i], 0u);
        ASSERT_EQ(reliable.slot_presence_mismatches[i], 0u);
        ASSERT_EQ(reliable.gaps[i], 0u);
        ASSERT_EQ(counts[i].fulls, 1u);
        ASSERT_EQ(counts[i].mismatches, 0u);
        ASSERT_EQ(counts[i].missing_fixed_or_own, 0u);
        ASSERT_EQ(counts[i].need_full_controls, 0u);
        ASSERT_EQ(reliable.stats[i].need_full_packets, 0u);
        ASSERT_EQ(reliable.stats[i].rejected_packets, 0u);
    }
    /* A watches C. The log also carries the setup epochs, and at tick 2 every
     * body still sits at 0, so C enters there, then leaves (100), enters (10),
     * leaves (100) and enters (10) again, each time as a delta. */
    ASSERT_EQ(counts[0].watch_leaves_as_delta, 2u);
    ASSERT_EQ(counts[0].watch_enters_as_delta, 3u);
    ASSERT_TRUE(publication.ready);
    ASSERT_TRUE(publication.moved);
    ASSERT_TRUE(publication.destroyed);
    ASSERT_TRUE(!publication.end.reliable);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(publication.view_mismatches[i], 0u);
        ASSERT_EQ(publication.slot_presence_mismatches[i], 0u);
        ASSERT_EQ(publication.gaps[i], 0u);
        ASSERT_TRUE(publication.checked[i] >= 1u);
        ASSERT_EQ(publication.stats[i].need_full_packets, 0u);
        ASSERT_NEQ(reliable_last[i], 0u);
        ASSERT_EQ(reliable_last[i], publication_last[i]);
    }
}

/* Removing A from the file and reloading closes A's live session; A can no
 * longer authenticate, and B (live and new) is unaffected. */
TEST(keyring_reload_revokes_removed_device) {
    RingFixture f;
    RingClient a, b, a2, b2;
    bool written, started = false, rewritten = false, a_closed = false, stopped;
    int a_auth = 0, b_auth = 0, a2_auth = 0, b2_auth = 0;
    u32 before = 0u, after = 0u, open_after = 0u, keys = 0u;
    ring_fixture_paths(&f, "core_app_keyring_revoke");
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&a2);
    ring_client_init(&b2);
    written = ring_write(f.ring, true, true);
    if (written) started = ring_fixture_start(&f);
    if (started) {
        a_auth = ring_connect(&a, &f, k_ring_id_a, 0x10u);
        b_auth = ring_connect(&b, &f, k_ring_id_b, 0x50u);
        before = ring_authenticated_slots(&f);
        rewritten = ring_write(f.ring, false, true);
        core_app_net_transport_keyring_reload_for_test(f.transport);
        keys = core_app_net_transport_keyring_count_for_test(f.transport);
        a_closed = ring_client_wait_closed(&a, 3000u);
        for (u32 i = 0u; i < 50u && ring_open_slots(&f) != 1u; ++i) ring_tick(&f);
        after = ring_authenticated_slots(&f);
        open_after = ring_open_slots(&f);
        a2_auth = ring_connect(&a2, &f, k_ring_id_a, 0x10u);
        b2_auth = ring_connect(&b2, &f, k_ring_id_b, 0x50u);
    }
    ring_client_close(&a);
    ring_client_close(&b);
    ring_client_close(&a2);
    ring_client_close(&b2);
    stopped = ring_fixture_stop(&f);
    u32 authenticated = ring_trace_count(f.trace, " authenticated=3 ");
    /* the revoked session and the refused retry close before stop; B and B2
     * close at stop: every opened connection is counted as closed */
    u64 opened = ring_stats_field(f.trace, "opened");
    u64 closed = ring_stats_field(f.trace, "closed");
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(started);
    ASSERT_EQ(a_auth, 1);
    ASSERT_EQ(b_auth, 1);
    ASSERT_EQ(before, 2u);
    ASSERT_TRUE(rewritten);
    ASSERT_EQ(keys, 1u);
    ASSERT_TRUE(a_closed);
    ASSERT_EQ(after, 1u);
    ASSERT_EQ(open_after, 1u);
    ASSERT_EQ(a2_auth, -1);
    ASSERT_EQ(b2_auth, 1);
    ASSERT_TRUE(stopped);
    ASSERT_EQ(authenticated, 1u);
    ASSERT_EQ(opened, (u64)4u);
    ASSERT_EQ(closed, opened);
}

/* A file that does not load keeps the ring and is traced once, however
 * often it is retried; the next accepted load says how many keys it has. */
TEST(keyring_reload_rejects_a_bad_file_and_keeps_the_ring) {
    RingFixture f;
    RingClient a, a2;
    bool written, started = false, broken = false, fixed = false, stopped;
    int a_auth = 0, a2_auth = 0;
    u32 kept = 0u, live = 0u, rejected = 0u, rejected_after = 0u, reloaded = 0u, keys = 0u;
    ring_fixture_paths(&f, "core_app_keyring_bad");
    ring_client_init(&a);
    ring_client_init(&a2);
    written = ring_write(f.ring, true, false);
    if (written) started = ring_fixture_start(&f);
    if (started) {
        a_auth = ring_connect(&a, &f, k_ring_id_a, 0x10u);
        broken = ring_write_text(f.ring, "this is not a keyring line\n");
        core_app_net_transport_keyring_reload_for_test(f.transport);
        core_app_net_transport_keyring_reload_for_test(f.transport);
        rejected = ring_trace_count(f.trace, "event=keyring result=rejected\n");
        kept = core_app_net_transport_keyring_count_for_test(f.transport);
        a2_auth = ring_connect(&a2, &f, k_ring_id_a, 0x10u);
        live = ring_authenticated_slots(&f);
        fixed = ring_write(f.ring, true, true);
        core_app_net_transport_keyring_reload_for_test(f.transport);
        reloaded = ring_trace_count(f.trace, "event=keyring result=reloaded keys=2\n");
        keys = core_app_net_transport_keyring_count_for_test(f.transport);
        core_app_net_transport_keyring_reload_for_test(f.transport);
        rejected_after = ring_trace_count(f.trace, "event=keyring result=");
    }
    ring_client_close(&a);
    ring_client_close(&a2);
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(started);
    ASSERT_EQ(a_auth, 1);
    ASSERT_TRUE(broken);
    ASSERT_EQ(rejected, 1u);
    ASSERT_EQ(kept, 1u);
    ASSERT_EQ(a2_auth, 1);
    ASSERT_EQ(live, 2u);
    ASSERT_TRUE(fixed);
    ASSERT_EQ(reloaded, 1u);
    ASSERT_EQ(keys, 2u);
    ASSERT_EQ(rejected_after, 2u);
    ASSERT_TRUE(stopped);
}

/* The tick re-reads the file every CORE_APP_NET_KEYRING_RELOAD_TICKS
 * ticks, and not before. */
TEST(keyring_tick_reloads_the_file_on_its_cadence) {
    RingFixture f;
    bool written, started = false, rewritten = false, stopped;
    u32 early = 0u, due = 0u;
    ring_fixture_paths(&f, "core_app_keyring_cadence");
    written = ring_write(f.ring, true, true);
    if (written) started = ring_fixture_start(&f);
    if (started) {
        core_app_net_transport_keyring_reload_for_test(f.transport);
        rewritten = ring_write(f.ring, false, true);
        for (u32 i = 0u; i + 1u < CORE_APP_NET_KEYRING_RELOAD_TICKS; ++i) ring_tick(&f);
        early = core_app_net_transport_keyring_count_for_test(f.transport);
        ring_tick(&f);
        due = core_app_net_transport_keyring_count_for_test(f.transport);
    }
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(started);
    ASSERT_TRUE(rewritten);
    ASSERT_EQ(early, 2u);
    ASSERT_EQ(due, 1u);
    ASSERT_TRUE(stopped);
}

TEST(enrollment_appends_and_reloads_issued_key_without_losing_external_lines) {
    RingFixture f;
    RingClient enrollee, device, again, external;
    u8 code[16], issued[41] = {0}, reused[41] = {0};
    bool written, codes_written, started = false, external_added = false;
    bool enrolled = false, persisted = false, reused_ok = false, stopped;
    int device_auth = 0, external_auth = 0;
    u32 keys = 0u;
    enroll_test_code(code, 0x20u);
    ring_fixture_paths(&f, "core_app_enroll_persist");
    f.config.enroll_codes_file = f.codes;
    written = ring_write(f.ring, true, false);
    codes_written = ring_codes_write(f.codes, 1u);
    if (written && codes_written) started = ring_fixture_start(&f);
    if (started) {
        external_added = ring_append_key(f.ring, k_ring_id_b, 0x50u);
        enrolled = ring_enroll_once(&enrollee, &f, code, issued);
        persisted = enrolled && issued[0] == 0u &&
                    ring_file_has_key(f.ring, issued + 1u, issued + 9u);
        core_app_net_transport_keyring_reload_for_test(f.transport);
        keys = core_app_net_transport_keyring_count_for_test(f.transport);
        if (persisted) device_auth = ring_connect_issued(&device, &f, issued + 1u, issued + 9u);
        external_auth = ring_connect(&external, &f, k_ring_id_b, 0x50u);
        reused_ok = ring_enroll_once(&again, &f, code, reused);
    }
    ring_client_close(&device);
    ring_client_close(&external);
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(codes_written);
    ASSERT_TRUE(started);
    ASSERT_TRUE(external_added);
    ASSERT_TRUE(enrolled);
    ASSERT_TRUE(persisted);
    ASSERT_EQ(keys, 3u);
    ASSERT_EQ(device_auth, 1);
    ASSERT_EQ(external_auth, 1);
    ASSERT_TRUE(reused_ok);
    ASSERT_TRUE(enroll_reply_rejected(reused));
    ASSERT_TRUE(stopped);
}

TEST(enrollment_interleaves_with_two_protocol_writers_without_losing_lines) {
    RingFixture f;
    RingClient enrollee;
    RingExternalWriter a = {0}, b = {0};
    pthread_t thread_a, thread_b;
    u8 code[16], issued[41] = {0};
    bool written, codes_written, started = false, enrolled = false;
    bool thread_a_started = false, thread_b_started = false, joined = false, stopped;
    u32 file_keys = 0u;
    int issued_index = -1;
    bool all_lines = true;
    enroll_test_code(code, 0x20u);
    ring_fixture_paths(&f, "core_app_enroll_concurrent_writers");
    f.config.enroll_codes_file = f.codes;
    written = ring_write(f.ring, true, false);
    codes_written = ring_codes_write(f.codes, 1u);
    if (written && codes_written) started = ring_fixture_start(&f);
    if (started) {
        a.path = f.ring;
        a.first_id = 0x1000u;
        a.count = 16u;
        a.psk_base = 0x60u;
        b.path = f.ring;
        b.first_id = 0x2000u;
        b.count = 16u;
        b.psk_base = 0x90u;
        atomic_init(&a.appended, 0u);
        atomic_init(&b.appended, 0u);
        thread_a_started = pthread_create(&thread_a, NULL, ring_external_writer_main, &a) == 0;
        thread_b_started = pthread_create(&thread_b, NULL, ring_external_writer_main, &b) == 0;
        u64 deadline = ring_now_ms() + 5000u;
        while (atomic_load_explicit(&a.appended, memory_order_acquire) +
                       atomic_load_explicit(&b.appended, memory_order_acquire) <
                   1u &&
               ring_now_ms() < deadline) {
            struct timespec pause = {0, 100000L};
            (void)nanosleep(&pause, NULL);
        }
        enrolled = ring_enroll_once(&enrollee, &f, code, issued);
        joined = (!thread_a_started || pthread_join(thread_a, NULL) == 0) &&
                 (!thread_b_started || pthread_join(thread_b, NULL) == 0);
        file_keys = ring_file_key_count(f.ring);
        issued_index = ring_file_key_line_index(f.ring, issued + 1u);
        for (u32 i = 0u; i < 16u; ++i) {
            u8 id[8];
            u8 psk[32];
            ring_writer_id(id, a.first_id + i);
            ring_psk(psk, a.psk_base);
            all_lines = all_lines && ring_file_has_key(f.ring, id, psk);
            ring_writer_id(id, b.first_id + i);
            ring_psk(psk, b.psk_base);
            all_lines = all_lines && ring_file_has_key(f.ring, id, psk);
        }
    }
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(codes_written);
    ASSERT_TRUE(started);
    ASSERT_TRUE(thread_a_started);
    ASSERT_TRUE(thread_b_started);
    ASSERT_TRUE(enrolled);
    ASSERT_EQ(issued[0], 0u);
    ASSERT_TRUE(joined);
    ASSERT_TRUE(a.ok);
    ASSERT_TRUE(b.ok);
    ASSERT_EQ(atomic_load(&a.appended), 16u);
    ASSERT_EQ(atomic_load(&b.appended), 16u);
    ASSERT_EQ(file_keys, 34u);
    ASSERT_TRUE(issued_index > 0 && issued_index < 33);
    ASSERT_TRUE(all_lines);
    ASSERT_TRUE(stopped);
}

TEST(enrollment_rejects_disk_full_after_external_append_and_allows_retry) {
    RingFixture f;
    RingClient rejected, retry;
    u8 code[16], denied[41] = {0}, issued[41] = {0};
    bool written, codes_written, started = false, external_added = false;
    bool denied_ok = false, stopped_first = false, restarted_first = false;
    bool stopped_second = false, rewritten = false, restarted_second = false;
    bool retried = false, stopped_third = false, restarted_third = false, stopped_last = false;
    u32 file_before_retry = 0u, ring_after_reload = 0u, codes_after_reject = 0u;
    u32 codes_after_restart = 0u, file_after_retry = 0u;
    enroll_test_code(code, 0x20u);
    ring_fixture_paths(&f, "core_app_enroll_disk_full");
    f.config.enroll_codes_file = f.codes;
    written = ring_write_many(f.ring, CORE_APP_NET_KEYRING_CAPACITY - 1u);
    codes_written = ring_codes_write(f.codes, 1u);
    if (written && codes_written) started = ring_fixture_start(&f);
    if (started) {
        external_added = ring_append_key(f.ring, k_ring_id_b, 0x50u);
        denied_ok = ring_enroll_once(&rejected, &f, code, denied);
        file_before_retry = ring_file_key_count(f.ring);
        codes_after_reject = core_app_net_transport_enroll_code_count_for_test(f.transport);
        core_app_net_transport_keyring_reload_for_test(f.transport);
        ring_after_reload = core_app_net_transport_keyring_count_for_test(f.transport);
        stopped_first = ring_fixture_stop(&f);
        restarted_first = stopped_first && ring_fixture_restart(&f);
        if (restarted_first) {
            codes_after_restart = core_app_net_transport_enroll_code_count_for_test(f.transport);
            stopped_second = ring_fixture_stop(&f);
        }
        rewritten = ring_write_many(f.ring, CORE_APP_NET_KEYRING_CAPACITY - 1u);
        restarted_second = stopped_second && rewritten && ring_fixture_restart(&f);
        if (restarted_second) {
            retried = ring_enroll_once(&retry, &f, code, issued);
            file_after_retry = ring_file_key_count(f.ring);
            stopped_third = ring_fixture_stop(&f);
            restarted_third = stopped_third && ring_fixture_restart(&f);
            if (restarted_third) stopped_last = ring_fixture_stop(&f);
        }
    }
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(codes_written);
    ASSERT_TRUE(started);
    ASSERT_TRUE(external_added);
    ASSERT_TRUE(denied_ok);
    ASSERT_TRUE(enroll_reply_rejected(denied));
    ASSERT_EQ(file_before_retry, CORE_APP_NET_KEYRING_CAPACITY);
    ASSERT_EQ(codes_after_reject, 1u);
    ASSERT_EQ(ring_after_reload, CORE_APP_NET_KEYRING_CAPACITY);
    ASSERT_TRUE(stopped_first);
    ASSERT_TRUE(restarted_first);
    ASSERT_EQ(codes_after_restart, 1u);
    ASSERT_TRUE(stopped_second);
    ASSERT_TRUE(rewritten);
    ASSERT_TRUE(restarted_second);
    ASSERT_TRUE(retried);
    ASSERT_EQ(issued[0], 0u);
    ASSERT_EQ(file_after_retry, CORE_APP_NET_KEYRING_CAPACITY);
    ASSERT_TRUE(stopped_third);
    ASSERT_TRUE(restarted_third);
    ASSERT_TRUE(stopped_last);
}

TEST(enrollment_short_write_rolls_back_and_allows_later_issues) {
    RingFixture f;
    RingClient first, second, retry;
    CoreAppNetEnrollIoTestView io;
    u8 code_a[16], code_b[16], first_reply[41] = {0}, second_reply[41] = {0};
    u8 retry_reply[41] = {0};
    bool started, first_ok = false, second_ok = false, retry_ok = false, stopped;
    long initial_size, size_after_first = -2;
    u32 codes_after_first = 0u, final_keys = 0u;
    enroll_test_code(code_a, 0x20u);
    enroll_test_code(code_b, 0x50u);
    started = ring_enrollment_start(&f, "core_app_enroll_short_write", 3u);
    initial_size = started ? ring_file_size(f.ring) : -1;
    memset(&io, 0, sizeof(io));
    if (started) {
        core_app_net_transport_enroll_io_fault_for_test(
            f.transport, CORE_APP_NET_ENROLL_IO_FAULT_SHORT_WRITE);
        first_ok = ring_enroll_once(&first, &f, code_a, first_reply);
        core_app_net_transport_enroll_io_view_for_test(f.transport, &io);
        codes_after_first = core_app_net_transport_enroll_code_count_for_test(f.transport);
        size_after_first = ring_file_size(f.ring);
        second_ok = ring_enroll_once(&second, &f, code_b, second_reply);
        retry_ok = ring_enroll_once(&retry, &f, code_a, retry_reply);
        final_keys = ring_file_key_count(f.ring);
    }
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(started);
    ASSERT_TRUE(first_ok);
    ASSERT_TRUE(enroll_reply_rejected(first_reply));
    ASSERT_EQ(codes_after_first, 2u);
    ASSERT_EQ(io.writes, 1u);
    ASSERT_EQ(io.syncs, 1u);
    ASSERT_EQ(io.truncates, 1u);
    ASSERT_FALSE(io.unknown);
    ASSERT_EQ(size_after_first, initial_size);
    ASSERT_TRUE(second_ok);
    ASSERT_EQ(second_reply[0], 0u);
    ASSERT_TRUE(retry_ok);
    ASSERT_EQ(retry_reply[0], 0u);
    ASSERT_EQ(final_keys, 3u);
    ASSERT_TRUE(stopped);
}

TEST(enrollment_eintr_retries_the_single_append_write) {
    RingFixture f;
    RingClient enrollee;
    CoreAppNetEnrollIoTestView io;
    u8 code[16], issued[41] = {0};
    bool started, enrolled = false, stopped;
    enroll_test_code(code, 0x20u);
    started = ring_enrollment_start(&f, "core_app_enroll_eintr", 1u);
    memset(&io, 0, sizeof(io));
    if (started) {
        core_app_net_transport_enroll_io_fault_for_test(
            f.transport, CORE_APP_NET_ENROLL_IO_FAULT_EINTR_ONCE);
        enrolled = ring_enroll_once(&enrollee, &f, code, issued);
        core_app_net_transport_enroll_io_view_for_test(f.transport, &io);
    }
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(started);
    ASSERT_TRUE(enrolled);
    ASSERT_EQ(issued[0], 0u);
    ASSERT_EQ(io.writes, 2u);
    ASSERT_EQ(io.syncs, 1u);
    ASSERT_EQ(io.truncates, 0u);
    ASSERT_FALSE(io.unknown);
    ASSERT_TRUE(stopped);
}

TEST(enrollment_first_sync_failure_rolls_back_and_allows_retry) {
    RingFixture f;
    RingClient failed, retry;
    CoreAppNetEnrollIoTestView io;
    u8 code[16], rejected[41] = {0}, issued[41] = {0};
    bool started, failed_ok = false, retried = false, stopped;
    u32 codes_after = 0u, file_keys = 0u;
    enroll_test_code(code, 0x20u);
    started = ring_enrollment_start(&f, "core_app_enroll_first_sync", 1u);
    memset(&io, 0, sizeof(io));
    if (started) {
        core_app_net_transport_enroll_io_fault_for_test(
            f.transport, CORE_APP_NET_ENROLL_IO_FAULT_FSYNC_FIRST);
        failed_ok = ring_enroll_once(&failed, &f, code, rejected);
        core_app_net_transport_enroll_io_view_for_test(f.transport, &io);
        codes_after = core_app_net_transport_enroll_code_count_for_test(f.transport);
        file_keys = ring_file_key_count(f.ring);
        retried = ring_enroll_once(&retry, &f, code, issued);
    }
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(started);
    ASSERT_TRUE(failed_ok);
    ASSERT_TRUE(enroll_reply_rejected(rejected));
    ASSERT_EQ(codes_after, 1u);
    ASSERT_EQ(file_keys, 1u);
    ASSERT_EQ(io.writes, 1u);
    ASSERT_EQ(io.syncs, 2u);
    ASSERT_EQ(io.truncates, 1u);
    ASSERT_FALSE(io.unknown);
    ASSERT_TRUE(retried);
    ASSERT_EQ(issued[0], 0u);
    ASSERT_TRUE(stopped);
}

TEST(enrollment_second_sync_failure_keeps_issue_and_disables_later_enrollment) {
    RingFixture f;
    RingClient failed, later;
    CoreAppNetEnrollIoTestView io;
    u8 code_a[16], code_b[16], rejected[41] = {0}, later_reply[41] = {0};
    bool started, failed_ok = false, later_ok = false, stopped;
    u32 codes_after_first = 0u, codes_after_later = 0u, ring_after = 0u, file_keys = 0u;
    u32 unknown_traces = 0u, disabled_traces = 0u;
    enroll_test_code(code_a, 0x20u);
    enroll_test_code(code_b, 0x50u);
    started = ring_enrollment_start(&f, "core_app_enroll_second_sync", 3u);
    memset(&io, 0, sizeof(io));
    if (started) {
        core_app_net_transport_enroll_io_fault_for_test(
            f.transport, CORE_APP_NET_ENROLL_IO_FAULT_FSYNC_FIRST |
                             CORE_APP_NET_ENROLL_IO_FAULT_FSYNC_SECOND);
        failed_ok = ring_enroll_once(&failed, &f, code_a, rejected);
        core_app_net_transport_enroll_io_view_for_test(f.transport, &io);
        codes_after_first = core_app_net_transport_enroll_code_count_for_test(f.transport);
        ring_after = core_app_net_transport_keyring_count_for_test(f.transport);
        file_keys = ring_file_key_count(f.ring);
        later_ok = ring_enroll_once(&later, &f, code_b, later_reply);
        codes_after_later = core_app_net_transport_enroll_code_count_for_test(f.transport);
    }
    stopped = ring_fixture_stop(&f);
    unknown_traces = ring_trace_count(f.trace, " persist_unknown=1 ");
    disabled_traces = ring_trace_count(f.trace, " disabled=1 ");
    ring_fixture_dispose(&f);
    ASSERT_TRUE(started);
    ASSERT_TRUE(failed_ok);
    ASSERT_TRUE(enroll_reply_rejected(rejected));
    ASSERT_EQ(codes_after_first, 1u);
    ASSERT_EQ(ring_after, 2u);
    ASSERT_EQ(file_keys, 1u);
    ASSERT_EQ(io.writes, 1u);
    ASSERT_EQ(io.syncs, 2u);
    ASSERT_EQ(io.truncates, 1u);
    ASSERT_TRUE(io.unknown);
    ASSERT_TRUE(later_ok);
    ASSERT_TRUE(enroll_reply_rejected(later_reply));
    ASSERT_EQ(codes_after_later, 1u);
    ASSERT_EQ(unknown_traces, 1u);
    ASSERT_EQ(disabled_traces, 1u);
    ASSERT_TRUE(stopped);
}

TEST(enrollment_truncate_failure_keeps_partial_record_until_repair_and_restart) {
    RingFixture f;
    RingClient failed, later, recovered;
    CoreAppNetEnrollIoTestView io;
    u8 code_a[16], code_b[16], rejected[41] = {0}, later_reply[41] = {0};
    u8 recovered_reply[41] = {0};
    bool started, failed_ok = false, later_ok = false, stopped = false;
    bool repaired = false, restarted = false, recovered_ok = false, stopped_last = false;
    long initial_size, partial_size = -1;
    u32 codes_after_first = 0u, codes_after_later = 0u;
    enroll_test_code(code_a, 0x20u);
    enroll_test_code(code_b, 0x50u);
    started = ring_enrollment_start(&f, "core_app_enroll_truncate_failure", 3u);
    initial_size = started ? ring_file_size(f.ring) : -1;
    memset(&io, 0, sizeof(io));
    if (started) {
        core_app_net_transport_enroll_io_fault_for_test(
            f.transport, CORE_APP_NET_ENROLL_IO_FAULT_SHORT_WRITE |
                             CORE_APP_NET_ENROLL_IO_FAULT_TRUNCATE);
        failed_ok = ring_enroll_once(&failed, &f, code_a, rejected);
        core_app_net_transport_enroll_io_view_for_test(f.transport, &io);
        codes_after_first = core_app_net_transport_enroll_code_count_for_test(f.transport);
        partial_size = ring_file_size(f.ring);
        later_ok = ring_enroll_once(&later, &f, code_b, later_reply);
        codes_after_later = core_app_net_transport_enroll_code_count_for_test(f.transport);
        stopped = ring_fixture_stop(&f);
        repaired = stopped && ring_write(f.ring, true, false);
        restarted = repaired && ring_fixture_restart(&f);
        if (restarted) {
            recovered_ok = ring_enroll_once(&recovered, &f, code_b, recovered_reply);
            stopped_last = ring_fixture_stop(&f);
        }
    }
    ring_fixture_dispose(&f);
    ASSERT_TRUE(started);
    ASSERT_TRUE(failed_ok);
    ASSERT_TRUE(enroll_reply_rejected(rejected));
    ASSERT_EQ(codes_after_first, 1u);
    ASSERT_EQ(partial_size, initial_size + 81);
    ASSERT_EQ(io.writes, 1u);
    ASSERT_EQ(io.truncates, 1u);
    ASSERT_TRUE(io.unknown);
    ASSERT_TRUE(later_ok);
    ASSERT_TRUE(enroll_reply_rejected(later_reply));
    ASSERT_EQ(codes_after_later, 1u);
    ASSERT_TRUE(stopped);
    ASSERT_TRUE(repaired);
    ASSERT_TRUE(restarted);
    ASSERT_TRUE(recovered_ok);
    ASSERT_EQ(recovered_reply[0], 0u);
    ASSERT_TRUE(stopped_last);
}

TEST(enrollment_external_append_before_truncate_is_unknown_and_preserves_the_line) {
    RingFixture f;
    RingClient enrollee, later;
    RingExternalAppendHook hook;
    CoreAppNetEnrollIoTestView io;
    u8 code_a[16], code_b[16], external_id[8], external_psk[32];
    u8 issued[41] = {0}, later_reply[41] = {0};
    bool started, enrolled = false, cancelled = true, later_ok = false, stopped;
    bool external_preserved = false;
    u32 codes_after = 0u, file_keys = 0u;
    enroll_test_code(code_a, 0x20u);
    enroll_test_code(code_b, 0x50u);
    ring_writer_id(external_id, 0x7654u);
    ring_psk(external_psk, 0x65u);
    memset(&hook, 0, sizeof(hook));
    memset(&io, 0, sizeof(io));
    started = ring_enrollment_start(&f, "core_app_enroll_truncate_interleave", 3u);
    if (started) {
        enrolled = ring_enroll_once(&enrollee, &f, code_a, issued);
        hook.path = f.ring;
        hook.key_id = external_id;
        hook.psk_base = 0x65u;
        core_app_net_transport_enroll_io_hook_for_test(f.transport,
                                                        ring_external_append_hook, &hook);
        core_app_net_transport_enroll_io_fault_for_test(
            f.transport, CORE_APP_NET_ENROLL_IO_FAULT_EXTERNAL_APPEND_BEFORE_TRUNCATE);
        cancelled = core_app_net_transport_enroll_cancel_for_test(f.transport, code_a, issued + 1u);
        core_app_net_transport_enroll_io_view_for_test(f.transport, &io);
        codes_after = core_app_net_transport_enroll_code_count_for_test(f.transport);
        file_keys = ring_file_key_count(f.ring);
        external_preserved = ring_file_has_key(f.ring, external_id, external_psk);
        later_ok = ring_enroll_once(&later, &f, code_b, later_reply);
    }
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(started);
    ASSERT_TRUE(enrolled);
    ASSERT_EQ(issued[0], 0u);
    ASSERT_FALSE(cancelled);
    ASSERT_EQ(hook.calls, 1u);
    ASSERT_TRUE(hook.ok);
    ASSERT_TRUE(external_preserved);
    ASSERT_EQ(file_keys, 3u);
    ASSERT_TRUE(io.unknown);
    ASSERT_TRUE(io.lock_held);
    ASSERT_EQ(codes_after, 1u);
    ASSERT_TRUE(later_ok);
    ASSERT_TRUE(enroll_reply_rejected(later_reply));
    ASSERT_TRUE(stopped);
}

TEST(enrollment_rollback_failure_is_visible_and_disables_later_enrollment) {
    RingFixture f;
    RingClient enrollee, later;
    CoreAppNetEnrollIoTestView io;
    u8 code_a[16], code_b[16], issued[41] = {0}, later_reply[41] = {0};
    bool started, enrolled = false, cancelled = true, later_ok = false, stopped;
    u32 codes_after = 0u, ring_after = 0u, file_keys = 0u, failure_traces = 0u;
    enroll_test_code(code_a, 0x20u);
    enroll_test_code(code_b, 0x50u);
    started = ring_enrollment_start(&f, "core_app_enroll_rollback_failure", 3u);
    memset(&io, 0, sizeof(io));
    if (started) {
        enrolled = ring_enroll_once(&enrollee, &f, code_a, issued);
        core_app_net_transport_enroll_io_fault_for_test(
            f.transport, CORE_APP_NET_ENROLL_IO_FAULT_TRUNCATE);
        cancelled = core_app_net_transport_enroll_cancel_for_test(f.transport, code_a, issued + 1u);
        core_app_net_transport_enroll_io_view_for_test(f.transport, &io);
        codes_after = core_app_net_transport_enroll_code_count_for_test(f.transport);
        ring_after = core_app_net_transport_keyring_count_for_test(f.transport);
        file_keys = ring_file_key_count(f.ring);
        later_ok = ring_enroll_once(&later, &f, code_b, later_reply);
    }
    stopped = ring_fixture_stop(&f);
    failure_traces = ring_trace_count(f.trace, " rollback_failed=1 ");
    ring_fixture_dispose(&f);
    ASSERT_TRUE(started);
    ASSERT_TRUE(enrolled);
    ASSERT_EQ(issued[0], 0u);
    ASSERT_FALSE(cancelled);
    ASSERT_TRUE(io.unknown);
    ASSERT_EQ(io.truncates, 1u);
    ASSERT_EQ(codes_after, 1u);
    ASSERT_EQ(ring_after, 2u);
    ASSERT_EQ(file_keys, 2u);
    ASSERT_TRUE(later_ok);
    ASSERT_TRUE(enroll_reply_rejected(later_reply));
    ASSERT_EQ(failure_traces, 1u);
    ASSERT_TRUE(stopped);
}

TEST(enrollment_append_failure_is_visible_and_does_not_consume_the_code) {
    RingFixture f;
    RingClient failed, retry;
    u8 code[16], rejected[41] = {0}, issued[41] = {0};
    bool written, codes_written, started = false, removed = false, made_dir = false;
    bool failed_reply = false, restored = false, retried = false, stopped;
    u32 trace_failures = 0u;
    u64 counted_failures = 0u;
    enroll_test_code(code, 0x20u);
    ring_fixture_paths(&f, "core_app_enroll_append_failure");
    f.config.enroll_codes_file = f.codes;
    written = ring_write(f.ring, true, false);
    codes_written = ring_codes_write(f.codes, 1u);
    if (written && codes_written) started = ring_fixture_start(&f);
    if (started) {
        removed = remove(f.ring) == 0;
        made_dir = removed && mkdir(f.ring, 0700) == 0;
        if (made_dir) failed_reply = ring_enroll_once(&failed, &f, code, rejected);
        trace_failures = ring_trace_count(f.trace, "event=enroll_persist result=failed\n");
        if (made_dir) restored = rmdir(f.ring) == 0 && ring_write(f.ring, true, false);
        if (restored) {
            core_app_net_transport_keyring_reload_for_test(f.transport);
            retried = ring_enroll_once(&retry, &f, code, issued);
        }
    }
    stopped = ring_fixture_stop(&f);
    counted_failures = ring_trace_count(f.trace, " persist_failed=1 ");
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(codes_written);
    ASSERT_TRUE(started);
    ASSERT_TRUE(removed);
    ASSERT_TRUE(made_dir);
    ASSERT_TRUE(failed_reply);
    ASSERT_TRUE(enroll_reply_rejected(rejected));
    ASSERT_EQ(trace_failures, 1u);
    ASSERT_TRUE(restored);
    ASSERT_TRUE(retried);
    ASSERT_EQ(issued[0], 0u);
    ASSERT_EQ(counted_failures, 1u);
    ASSERT_TRUE(stopped);
}

TEST(enrollment_clock_failure_rejects_every_code) {
    /* A failed UTC read must count as "every code has expired", including a
     * code whose expiry is the largest value the file can hold; reading it
     * as time 0 would issue already expired codes. */
    static const char hex[] = "0123456789abcdef";
    RingFixture f;
    RingClient past, never, after;
    CoreAppNetEnrollIoTestView io;
    u8 code_past[16], code_never[16];
    u8 past_reply[41] = {0}, never_reply[41] = {0}, after_reply[41] = {0};
    char text[160];
    usize at = 0u;
    bool written, codes_written = false, started = false, stopped;
    bool past_ok = false, never_ok = false, after_ok = false;
    long initial_size = -1, size_after = -2;
    u32 keys_in_ring = 99u, codes_left = 0u;
    u32 expired_trace = 0u, persisted_trace = 0u;
    enroll_test_code(code_past, 0x20u);
    enroll_test_code(code_never, 0x50u);
    for (u32 i = 0u; i < 16u; ++i) {
        text[at++] = hex[code_past[i] >> 4];
        text[at++] = hex[code_past[i] & 0x0fu];
    }
    at += (usize)snprintf(text + at, sizeof(text) - at, " 1000\n");
    for (u32 i = 0u; i < 16u; ++i) {
        text[at++] = hex[code_never[i] >> 4];
        text[at++] = hex[code_never[i] & 0x0fu];
    }
    at += (usize)snprintf(text + at, sizeof(text) - at, " 18446744073709551615\n");
    ring_fixture_paths(&f, "core_app_enroll_clock_failure");
    f.config.enroll_codes_file = f.codes;
    written = ring_write(f.ring, true, false);
    if (written) {
        FILE *codes = fopen(f.codes, "wb");
        codes_written = codes != NULL && fwrite(text, 1u, at, codes) == at;
        if (codes && fclose(codes) != 0) codes_written = false;
    }
    if (written && codes_written) started = ring_fixture_start(&f);
    memset(&io, 0, sizeof(io));
    if (started) {
        initial_size = ring_file_size(f.ring);
        core_app_net_transport_enroll_clock_fault_for_test(f.transport, true);
        past_ok = ring_enroll_once(&past, &f, code_past, past_reply);
        never_ok = ring_enroll_once(&never, &f, code_never, never_reply);
        core_app_net_transport_enroll_io_view_for_test(f.transport, &io);
        keys_in_ring = core_app_net_transport_keyring_count_for_test(f.transport);
        codes_left = core_app_net_transport_enroll_code_count_for_test(f.transport);
        size_after = ring_file_size(f.ring);
        core_app_net_transport_enroll_clock_fault_for_test(f.transport, false);
        after_ok = ring_enroll_once(&after, &f, code_never, after_reply);
    }
    stopped = ring_fixture_stop(&f);
    expired_trace = ring_trace_count(f.trace, " expired=2 ");
    persisted_trace = ring_trace_count(f.trace, " persisted=1 ");
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(codes_written);
    ASSERT_TRUE(started);
    ASSERT_TRUE(past_ok);
    ASSERT_TRUE(enroll_reply_rejected(past_reply));
    ASSERT_TRUE(never_ok);
    ASSERT_TRUE(enroll_reply_rejected(never_reply));
    ASSERT_EQ(io.writes, 0u);
    ASSERT_EQ(io.syncs, 0u);
    ASSERT_EQ(io.truncates, 0u);
    ASSERT_FALSE(io.unknown);
    ASSERT_EQ(keys_in_ring, 1u);
    ASSERT_EQ(codes_left, 2u);
    ASSERT_EQ(size_after, initial_size);
    ASSERT_TRUE(after_ok);
    ASSERT_EQ(after_reply[0], 0u);
    ASSERT_EQ(expired_trace, 1u);
    ASSERT_EQ(persisted_trace, 1u);
    ASSERT_TRUE(stopped);
}

TEST(enrollment_codes_reload_is_atomic_and_keeps_redeemed_state) {
    RingFixture f;
    RingClient a, b, c_rejected, b_rejected, a_rejected, c;
    u8 code_a[16], code_b[16], code_c[16];
    u8 issued_a[41] = {0}, issued_b[41] = {0}, rejected_c[41] = {0};
    u8 rejected_b[41] = {0}, rejected_a[41] = {0}, issued_c[41] = {0};
    bool written, codes_written, started = false, rewritten = false, broken = false;
    bool restored = false, a_ok = false, b_ok = false, c_rejected_ok = false;
    bool b_rejected_ok = false, a_rejected_ok = false, c_ok = false, stopped;
    enroll_test_code(code_a, 0x20u);
    enroll_test_code(code_b, 0x50u);
    enroll_test_code(code_c, 0x80u);
    ring_fixture_paths(&f, "core_app_enroll_reload");
    f.config.enroll_codes_file = f.codes;
    written = ring_write(f.ring, true, false);
    codes_written = ring_codes_write(f.codes, 3u);
    if (written && codes_written) started = ring_fixture_start(&f);
    if (started) {
        a_ok = ring_enroll_once(&a, &f, code_a, issued_a);
        rewritten = ring_codes_write(f.codes, 2u);
        core_app_net_transport_keyring_reload_for_test(f.transport);
        b_ok = ring_enroll_once(&b, &f, code_b, issued_b);
        broken = ring_write_text(f.codes, "not a codes line\n");
        core_app_net_transport_keyring_reload_for_test(f.transport);
        c_rejected_ok = ring_enroll_once(&c_rejected, &f, code_c, rejected_c);
        b_rejected_ok = ring_enroll_once(&b_rejected, &f, code_b, rejected_b);
        restored = ring_codes_write(f.codes, 7u);
        core_app_net_transport_keyring_reload_for_test(f.transport);
        a_rejected_ok = ring_enroll_once(&a_rejected, &f, code_a, rejected_a);
        c_ok = ring_enroll_once(&c, &f, code_c, issued_c);
    }
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(codes_written);
    ASSERT_TRUE(started);
    ASSERT_TRUE(a_ok);
    ASSERT_EQ(issued_a[0], 0u);
    ASSERT_TRUE(rewritten);
    ASSERT_TRUE(b_ok);
    ASSERT_EQ(issued_b[0], 0u);
    ASSERT_TRUE(broken);
    ASSERT_TRUE(c_rejected_ok);
    ASSERT_TRUE(enroll_reply_rejected(rejected_c));
    ASSERT_TRUE(b_rejected_ok);
    ASSERT_TRUE(enroll_reply_rejected(rejected_b));
    ASSERT_TRUE(restored);
    ASSERT_TRUE(a_rejected_ok);
    ASSERT_TRUE(enroll_reply_rejected(rejected_a));
    ASSERT_TRUE(c_ok);
    ASSERT_EQ(issued_c[0], 0u);
    ASSERT_TRUE(stopped);
}

TEST(enrollment_codes_use_the_keyring_reload_cadence) {
    RingFixture f;
    RingClient b;
    u8 code_b[16], issued[41] = {0};
    bool written, codes_written, started = false, rewritten = false;
    bool enrolled = false, stopped;
    u32 early = 0u, due = 0u;
    enroll_test_code(code_b, 0x50u);
    ring_fixture_paths(&f, "core_app_enroll_cadence");
    f.config.enroll_codes_file = f.codes;
    written = ring_write(f.ring, true, false);
    codes_written = ring_codes_write(f.codes, 3u);
    if (written && codes_written) started = ring_fixture_start(&f);
    if (started) {
        core_app_net_transport_keyring_reload_for_test(f.transport);
        rewritten = ring_codes_write(f.codes, 2u);
        for (u32 i = 0u; i + 1u < CORE_APP_NET_KEYRING_RELOAD_TICKS; ++i) ring_tick(&f);
        early = core_app_net_transport_enroll_code_count_for_test(f.transport);
        ring_tick(&f);
        due = core_app_net_transport_enroll_code_count_for_test(f.transport);
        enrolled = ring_enroll_once(&b, &f, code_b, issued);
    }
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(codes_written);
    ASSERT_TRUE(started);
    ASSERT_TRUE(rewritten);
    ASSERT_EQ(early, 2u);
    ASSERT_EQ(due, 1u);
    ASSERT_TRUE(enrolled);
    ASSERT_EQ(issued[0], 0u);
    ASSERT_TRUE(stopped);
}

TEST(enrollment_per_ip_limit_rejects_real_connections) {
    RingFixture f;
    RingClient first, limited;
    bool written, codes_written, started = false, first_open = false, limited_open = true;
    bool stopped;
    u64 denied = 0u;
    ring_fixture_paths(&f, "core_app_enroll_rate");
    f.config.enroll_codes_file = f.codes;
    f.config.enroll_per_ip_per_minute = 1u;
    written = ring_write(f.ring, true, false);
    codes_written = ring_codes_write(f.codes, 1u);
    if (written && codes_written) started = ring_fixture_start(&f);
    if (started) {
        first_open = ring_client_open(&first, &f);
        ring_client_close(&first);
        limited_open = ring_client_open(&limited, &f);
        denied = break_net_reactor_admission_denied(
            core_app_net_transport_reactor_for_test(f.transport));
        ring_client_close(&limited);
    }
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(codes_written);
    ASSERT_TRUE(started);
    ASSERT_TRUE(first_open);
    ASSERT_FALSE(limited_open);
    ASSERT_EQ(denied, 1u);
    ASSERT_TRUE(stopped);
}

TEST(keyring_successor_open_reclaims_a_closing_slot) {
    static const u8 old_nonce[16] = {0x31u, 0x32u, 0x33u};
    static const u8 new_nonce[16] = {0xa1u, 0xa2u, 0xa3u};
    const BreakConnectionKey key = 0xa01u;
    RingFixture f;
    CoreAppNetConnectionTestView before;
    CoreAppNetConnectionTestView after;
    BreakNetReactor *reactor;
    u8 code[BREAK_NET_ENROLL_PAYLOAD] = {0};
    bool written, started = false, opened = false, rejected = false;
    bool successor = false, enqueued = false, close_requested = true, stopped;
    memset(&before, 0, sizeof(before));
    memset(&after, 0, sizeof(after));
    ring_fixture_paths(&f, "core_app_keyring_successor");
    written = ring_write(f.ring, true, false);
    if (written) started = ring_fixture_start(&f);
    reactor = started ? core_app_net_transport_reactor_for_test(f.transport) : NULL;
    if (reactor != NULL &&
        break_net_reactor_add_identity_for_test(reactor, key, old_nonce) &&
        break_net_reactor_enqueue_opened_for_test(reactor, key)) {
        ring_tick(&f);
        opened = core_app_net_transport_connection_for_test(f.transport, 0u, &before) &&
                 before.key == key && before.session_state == BREAK_SESSION_NEW;
        rejected = break_net_reactor_enqueue_message_for_test(
            reactor, key, BREAK_NET_MESSAGE_ID_ENROLL, 1u, code, sizeof(code));
        break_net_reactor_retire_key_for_test(reactor, key);
        successor = break_net_reactor_add_identity_for_test(reactor, key, new_nonce);
        enqueued = break_net_reactor_enqueue_opened_for_test(reactor, key);
        if (rejected && enqueued) ring_tick(&f);
        (void)core_app_net_transport_connection_for_test(f.transport, 0u, &after);
        close_requested = break_net_reactor_close_requested_for_test(reactor, key);
        break_net_reactor_retire_key_for_test(reactor, key);
    }
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(started);
    ASSERT_TRUE(opened);
    ASSERT_TRUE(rejected);
    ASSERT_EQ(before.session_state, BREAK_SESSION_NEW);
    ASSERT_TRUE(successor);
    ASSERT_TRUE(enqueued);
    ASSERT_EQ(after.key, key);
    ASSERT_EQ(after.session_state, BREAK_SESSION_NEW);
    ASSERT_FALSE(close_requested);
    ASSERT_TRUE(stopped);
}

TEST(keyring_same_nonce_open_is_stale_and_closes_only_the_old_slot) {
    static const u8 nonce[16] = {0x41u, 0x42u, 0x43u};
    const BreakConnectionKey key = 0xa02u;
    RingFixture f;
    CoreAppNetConnectionTestView before;
    CoreAppNetConnectionTestView after;
    BreakNetReactor *reactor;
    u8 code[BREAK_NET_ENROLL_PAYLOAD] = {0};
    bool written, started = false, opened = false, rejected = false;
    bool enqueued = false, close_requested = false, stopped;
    u64 opened_count = 0u, closed_count = 0u, refused_count = 0u;
    memset(&before, 0, sizeof(before));
    memset(&after, 0, sizeof(after));
    ring_fixture_paths(&f, "core_app_keyring_same_nonce");
    written = ring_write(f.ring, true, false);
    if (written) started = ring_fixture_start(&f);
    reactor = started ? core_app_net_transport_reactor_for_test(f.transport) : NULL;
    if (reactor != NULL &&
        break_net_reactor_add_identity_for_test(reactor, key, nonce) &&
        break_net_reactor_enqueue_opened_for_test(reactor, key)) {
        ring_tick(&f);
        opened = core_app_net_transport_connection_for_test(f.transport, 0u, &before) &&
                 before.key == key && before.session_state == BREAK_SESSION_NEW;
        rejected = break_net_reactor_enqueue_message_for_test(
            reactor, key, BREAK_NET_MESSAGE_ID_ENROLL, 1u, code, sizeof(code));
        enqueued = break_net_reactor_enqueue_opened_for_test(reactor, key);
        if (rejected && enqueued) ring_tick(&f);
        (void)core_app_net_transport_connection_for_test(f.transport, 0u, &after);
        close_requested = break_net_reactor_close_requested_for_test(reactor, key);
        break_net_reactor_retire_key_for_test(reactor, key);
    }
    stopped = ring_fixture_stop(&f);
    opened_count = ring_stats_field(f.trace, "opened");
    closed_count = ring_stats_field(f.trace, "closed");
    refused_count = ring_stats_field(f.trace, "refused");
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(started);
    ASSERT_TRUE(opened);
    ASSERT_TRUE(rejected);
    ASSERT_TRUE(enqueued);
    ASSERT_EQ(after.key, key);
    ASSERT_EQ(after.session_state, BREAK_SESSION_CLOSED);
    ASSERT_TRUE(close_requested);
    ASSERT_TRUE(stopped);
    ASSERT_EQ(opened_count, 1u);
    ASSERT_EQ(closed_count, 0u);
    ASSERT_EQ(refused_count, 1u);
}

/* Not in a public header: break_session.c defines it for break_net_adapter.c,
 * which declares it the same way. True while a process-wide auth hook is
 * installed. */
bool break_session_auth_configured_internal(void);

TEST(keyring_start_fails_on_a_bad_file) {
    RingFixture f;
    bool written;
    BreakRuntimeError bad = BREAK_RUNTIME_OK, missing = BREAK_RUNTIME_OK;
    bool bad_port = true, missing_port = true;
    u32 bad_stage = 0u, missing_stage = 0u, listening = 1u;
    bool hook_before = true, hook_after_bad = true, hook_after_missing = true;
    bool empty_written = false, over_written = false, empty_port = true, over_port = true;
    bool hook_after_all = true;
    BreakRuntimeError empty = BREAK_RUNTIME_OK, over = BREAK_RUNTIME_OK;
    u32 all_stage = 0u;
    ring_fixture_paths(&f, "core_app_keyring_start_bad");
    hook_before = break_session_auth_configured_internal();
    written = ring_write_text(f.ring, "0102030405060708 not-hex\n");
    f.trace = test_tmpfile();
    f.transport = f.trace ? core_app_net_transport_create(&f.config) : NULL;
    if (written && f.transport) {
        core_app_net_transport_hooks(f.transport, &f.hooks);
        bad = f.hooks.start(f.hooks.user, f.trace);
        bad_port = file_exists(f.port_file);
        bad_stage = ring_trace_count(f.trace, "event=network result=rejected stage=keyring\n");
        hook_after_bad = break_session_auth_configured_internal();
        (void)remove(f.ring);
        missing = f.hooks.start(f.hooks.user, f.trace);
        missing_port = file_exists(f.port_file);
        missing_stage = ring_trace_count(f.trace, "event=network result=rejected stage=keyring\n");
        hook_after_missing = break_session_auth_configured_internal();
        /* a file with only comments has no key */
        empty_written = ring_write_text(f.ring, "# no keys yet\n\n");
        empty = f.hooks.start(f.hooks.user, f.trace);
        empty_port = file_exists(f.port_file);
        /* one more key than CORE_APP_NET_KEYRING_CAPACITY */
        over_written = ring_write_many(f.ring, CORE_APP_NET_KEYRING_CAPACITY + 1u);
        over = f.hooks.start(f.hooks.user, f.trace);
        over_port = file_exists(f.port_file);
        all_stage = ring_trace_count(f.trace, "event=network result=rejected stage=keyring\n");
        listening = ring_trace_count(f.trace, "result=listening");
        hook_after_all = break_session_auth_configured_internal();
    }
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_EQ(bad, BREAK_RUNTIME_FAILED);
    ASSERT_FALSE(bad_port);
    ASSERT_EQ(bad_stage, 1u);
    ASSERT_EQ(missing, BREAK_RUNTIME_FAILED);
    ASSERT_FALSE(missing_port);
    ASSERT_EQ(missing_stage, 2u);
    ASSERT_EQ(listening, 0u);
    ASSERT_FALSE(hook_before);
    ASSERT_FALSE(hook_after_bad);
    ASSERT_FALSE(hook_after_missing);
    ASSERT_TRUE(empty_written);
    ASSERT_EQ(empty, BREAK_RUNTIME_FAILED);
    ASSERT_FALSE(empty_port);
    ASSERT_TRUE(over_written);
    ASSERT_EQ(over, BREAK_RUNTIME_FAILED);
    ASSERT_FALSE(over_port);
    ASSERT_EQ(all_stage, 4u);
    ASSERT_FALSE(hook_after_all);
}

/* While the process-wide auth cannot be cleared (another manager holds a
 * session that is not NEW), destroy fails and keeps the ring the hook still
 * points at; once it can be cleared, destroy frees it. */
TEST(keyring_destroy_keeps_the_ring_while_auth_cannot_be_cleared) {
    RingFixture f;
    BreakSessionConfig session_config;
    BreakSessionManager *other = NULL;
    bool written, started = false, pinned = false, stopped_ok = false;
    BreakRuntimeError held = BREAK_RUNTIME_OK, released = BREAK_RUNTIME_FAILED;
    u32 kept = 0u, freed = 1u;
    ring_fixture_paths(&f, "core_app_keyring_destroy");
    written = ring_write(f.ring, true, true);
    if (written) started = ring_fixture_start(&f);
    memset(&session_config, 0, sizeof(session_config));
    session_config.max_sessions = 1u;
    session_config.first_session_id = 1u;
    if (started) other = break_session_manager_create(&session_config);
    if (other) {
        pinned = break_session_manager_bind(other, 0x51u) &&
                 break_session_manager_begin_auth(other, 0x51u);
        stopped_ok = f.hooks.stop_admission(f.hooks.user) == BREAK_RUNTIME_OK &&
                     f.hooks.stop_producers(f.hooks.user) == BREAK_RUNTIME_OK &&
                     f.hooks.drain(f.hooks.user) == BREAK_RUNTIME_OK;
        held = f.hooks.destroy(f.hooks.user);
        kept = core_app_net_transport_keyring_count_for_test(f.transport);
        break_session_manager_destroy(other);
        released = f.hooks.destroy(f.hooks.user);
        freed = core_app_net_transport_keyring_count_for_test(f.transport);
        f.started = false;
    }
    (void)ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(written);
    ASSERT_TRUE(started);
    ASSERT_NOT_NULL(other);
    ASSERT_TRUE(pinned);
    ASSERT_TRUE(stopped_ok);
    ASSERT_EQ(held, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(kept, 2u);
    ASSERT_EQ(released, BREAK_RUNTIME_OK);
    ASSERT_EQ(freed, 0u);
}

/* Exactly one of psk_env and keyring_file. */
TEST(keyring_config_needs_exactly_one_key_source) {
    CoreAppNetTransportConfig config;
    CoreAppNetTransport *both, *neither, *ring_only, *psk_only;
    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = "c";
    config.tls_key = "k";
    config.port_file = "p";
    config.psk_env = k_psk_env;
    config.keyring_file = "ring";
    both = core_app_net_transport_create(&config);
    config.psk_env = NULL;
    config.keyring_file = NULL;
    neither = core_app_net_transport_create(&config);
    config.keyring_file = "ring";
    ring_only = core_app_net_transport_create(&config);
    config.keyring_file = NULL;
    config.psk_env = k_psk_env;
    psk_only = core_app_net_transport_create(&config);
    core_app_net_transport_free(both);
    core_app_net_transport_free(neither);
    core_app_net_transport_free(ring_only);
    core_app_net_transport_free(psk_only);
    ASSERT_TRUE(both == NULL);
    ASSERT_TRUE(neither == NULL);
    ASSERT_NOT_NULL(ring_only);
    ASSERT_NOT_NULL(psk_only);
}


/* ---- Client view: the one client-written component (authority merge) ---- */

static bool client_view_start(AspectTransportFixture *fixture, const char *name) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->config.prediction = true;
    fixture->config.world_client_view = true;
    return world_fixture_start_with(fixture, name, true, false);
}

static u32 client_view_at(World *world, Entity slot) {
    const u32 *yaw = (const u32 *)world_get_component(world, slot, 19u);
    return yaw ? *yaw : 0xffffffffu;
}

static bool client_view_queue_full(AspectTransportFixture *fixture, BreakConnectionKey key,
                                   World *world) {
    CoreAppNetWorldTestView view;
    BreakWorldSnapshot *snapshot;
    bool ok;
    if (!core_app_net_transport_world_for_test(fixture->transport, &view)) return false;
    snapshot = break_world_snapshot_build(world, view.schemas, 1000u + fixture->tick + 1u);
    if (!snapshot) return false;
    ok = world_queue_full(fixture, key, snapshot, 5000u + fixture->tick + 1u);
    break_world_snapshot_release(snapshot);
    return ok;
}

static bool client_view_apply_staged_full(AspectTransportFixture *fixture,
                                          BreakConnectionKey key) {
    World *inbound = core_app_net_transport_world_inbound_for_test(fixture->transport, key);
    if (!inbound || !client_view_queue_full(fixture, key, inbound)) return false;
    world_fixture_tick(fixture);
    return true;
}

static void client_view_assert_snapshot_zero(const CoreAppNetClientViewSnapshot *snapshot);

TEST(client_view_snapshot_requires_a_fresh_complete_applied_full) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    CoreAppNetClientViewSnapshot snapshot;
    BreakWorldSessionStats before;
    BreakWorldSessionStats after;
    const BreakConnectionKey key = 0x7e02u;
    int slot;
    ASSERT_TRUE(client_view_start(&fixture, "core_app_client_view_snapshot_fresh.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    slot = core_app_net_transport_world_slot_for_test(fixture.transport, key);
    ASSERT_TRUE(slot >= 0);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    break_world_session_stats(view.session, &before);

    /* A fresh full whose owned components already equal the authoritative zero
     * values still publishes the valid initial +Z view. */
    ASSERT_TRUE(client_view_queue_full(&fixture, key, view.authoritative));
    world_fixture_tick(&fixture);
    break_world_session_stats(view.session, &after);
    ASSERT_EQ(after.applied_packets, before.applied_packets + 1u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.client_view_merged, 1u);
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.yaw, 0u);
    ASSERT_EQ(snapshot.pitch, 0);
    ASSERT_EQ(snapshot.direction[0], 0.0f);
    ASSERT_EQ(snapshot.direction[1], 0.0f);
    ASSERT_EQ(snapshot.direction[2], 1.0f);

    /* A second fresh full is also a merge even though neither value changes. */
    before = after;
    ASSERT_TRUE(client_view_queue_full(&fixture, key, view.authoritative));
    world_fixture_tick(&fixture);
    break_world_session_stats(view.session, &after);
    ASSERT_EQ(after.applied_packets, before.applied_packets + 1u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.client_view_merged, 2u);

    /* Neither an idle drain nor a diagnostic-only mutation is a fresh merge. */
    world_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key, (u32)slot, 19u, 0x4000u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key, (u32)slot, 20u, 0u));
    world_fixture_tick(&fixture);
    break_world_session_stats(view.session, &before);
    ASSERT_EQ(before.applied_packets, after.applied_packets);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.client_view_merged, 2u);
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.yaw, 0u);
    ASSERT_EQ(snapshot.direction[2], 1.0f);

    /* Rebaseline invalidates the old snapshot. Neither malformed input nor a
     * rejected fresh full may resurrect it; only a complete fresh full of the
     * same zero values establishes the snapshot for the new level. */
    world_fixture_tick_level(&fixture, 10u, 7u);
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot, &snapshot), BREAK_RUNTIME_OK);
    client_view_assert_snapshot_zero(&snapshot);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    break_world_session_stats(view.session, &before);
    {
        u8 byte = 0u;
        BreakNetOwnedMessage malformed;
        memset(&malformed, 0, sizeof(malformed));
        malformed.message_id = BREAK_NET_MESSAGE_ID_WORLD_DELTA;
        malformed.protocol_version = BREAK_REPLICATION_WIRE_VERSION;
        malformed.data = &byte;
        malformed.size = sizeof(byte);
        ASSERT_FALSE(break_replication_session_handle_message(
            key, &malformed, break_world_session_bridge(view.session)));
    }
    world_fixture_tick_level(&fixture, 10u, 7u);
    break_world_session_stats(view.session, &after);
    ASSERT_EQ(after.applied_packets, before.applied_packets);
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot, &snapshot), BREAK_RUNTIME_OK);
    client_view_assert_snapshot_zero(&snapshot);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key, (u32)slot, 19u, 0u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key, (u32)slot, 20u, 14565u));
    ASSERT_TRUE(client_view_queue_full(
        &fixture, key,
        core_app_net_transport_world_inbound_for_test(fixture.transport, key)));
    world_fixture_tick_level(&fixture, 10u, 7u);
    break_world_session_stats(view.session, &after);
    ASSERT_EQ(after.applied_packets, before.applied_packets + 1u);
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot, &snapshot), BREAK_RUNTIME_OK);
    client_view_assert_snapshot_zero(&snapshot);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.client_view_rejected, 1u);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key, (u32)slot, 20u, 0u));
    before = after;
    ASSERT_TRUE(client_view_queue_full(
        &fixture, key,
        core_app_net_transport_world_inbound_for_test(fixture.transport, key)));
    world_fixture_tick_level(&fixture, 10u, 7u);
    break_world_session_stats(view.session, &after);
    ASSERT_EQ(after.applied_packets, before.applied_packets + 1u);
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.level_generation, 10u);
    ASSERT_EQ(snapshot.yaw, 0u);
    ASSERT_EQ(snapshot.pitch, 0);
    ASSERT_EQ(snapshot.direction[2], 1.0f);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(client_view_anonymous_full_needs_no_identity_component) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    CoreAppNetClientViewSnapshot snapshot;
    const BreakConnectionKey key = 0x7e03u;
    int slot;
    memset(&fixture, 0, sizeof(fixture));
    fixture.config.prediction = true;
    fixture.config.prediction_anonymous = true;
    fixture.config.level_users = true;
    fixture.config.world_client_view = true;
    ASSERT_TRUE(world_fixture_start_with(&fixture, "core_app_client_view_anonymous.port",
                                         true, false));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    slot = core_app_net_transport_world_slot_for_test(fixture.transport, key);
    ASSERT_TRUE(slot >= 0);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_TRUE(break_schema_lookup(view.schemas, 10u) == NULL);
    ASSERT_TRUE(world_get_component(view.authoritative, view.prediction_slots[slot], 10u) == NULL);
    ASSERT_NOT_NULL(world_get_component(view.authoritative, view.prediction_slots[slot], 19u));
    ASSERT_NOT_NULL(world_get_component(view.authoritative, view.prediction_slots[slot], 20u));

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key, (u32)slot, 19u, 0x4000u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key, (u32)slot, 20u, 0u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(client_view_at(view.authoritative, view.prediction_slots[slot]), 0x4000u);
    ASSERT_TRUE(world_get_component(view.diagnostic, view.prediction_slots[slot], 10u) == NULL);
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.yaw, 0x4000u);
    ASSERT_EQ(snapshot.direction[0], 1.0f);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* Like the reference's DelegateAuthority to the connection's own actor: an
 * open connection may write component 19 of its own prediction slot and
 * nothing else; a close revokes it and a level rebaseline re-grants it. */
TEST(client_view_merges_only_the_connections_own_slot) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey key_a = 0x7a01u;
    const BreakConnectionKey key_b = 0x7b01u;
    World *inbound_a;
    int slot_a, slot_b;
    ASSERT_TRUE(client_view_start(&fixture, "core_app_client_view.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key_a));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, key_b));
    world_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 2u);
    ASSERT_NOT_NULL(break_schema_lookup(view.schemas, 19u));
    ASSERT_EQ(break_schema_lookup(view.schemas, 19u)->size, (usize)sizeof(u32));
    slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
    slot_b = core_app_net_transport_world_slot_for_test(fixture.transport, key_b);
    ASSERT_TRUE(slot_a >= 0 && slot_b >= 0 && slot_a != slot_b);
    ASSERT_EQ(client_view_at(view.authoritative, view.prediction_slots[slot_a]), 0u);
    inbound_a = core_app_net_transport_world_inbound_for_test(fixture.transport, key_a);
    ASSERT_NOT_NULL(inbound_a);

    /* The connection's own slot merges from a real applied full. */
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(fixture.transport, key_a,
                                                                  (u32)slot_a, 19u, 0x4000u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(client_view_at(view.authoritative, view.prediction_slots[slot_a]), 0x4000u);
    ASSERT_EQ(view.client_view_merged, 1u);

    /* Another connection's slot is read-only to it. */
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(fixture.transport, key_a,
                                                                  (u32)slot_b, 19u, 0x1234u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(client_view_at(view.authoritative, view.prediction_slots[slot_b]), 0u);
    ASSERT_EQ(client_view_at(view.authoritative, view.prediction_slots[slot_a]), 0x4000u);
    /* b's own write lands, and a still cannot touch b's slot. */
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(fixture.transport, key_b,
                                                                  (u32)slot_b, 19u, 0x2222u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_b));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(client_view_at(view.authoritative, view.prediction_slots[slot_b]), 0x2222u);

    /* A level rebaseline drops the grant and gives it back to open connections. */
    world_fixture_tick_level(&fixture, 10u, 7u);
    world_fixture_tick_level(&fixture, 10u, 7u);
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(fixture.transport, key_a,
                                                                  (u32)slot_a, 19u, 0x5000u));
    ASSERT_TRUE(client_view_queue_full(
        &fixture, key_a,
        core_app_net_transport_world_inbound_for_test(fixture.transport, key_a)));
    world_fixture_tick_level(&fixture, 10u, 7u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.level_generation, 10u);
    ASSERT_TRUE(view.level_rebaselines >= 1u);
    /* both open connections got their slot back on each rebaseline */
    ASSERT_EQ(view.client_view_regranted, 2u * view.level_rebaselines);
    ASSERT_EQ(client_view_at(view.authoritative, view.prediction_slots[slot_a]), 0x5000u);

    /* After a close the slot is no longer writable by that connection. */
    core_app_net_transport_world_close_for_test(fixture.transport, key_a);
    world_fixture_tick_level(&fixture, 10u, 7u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.open_count, 1u);
    ASSERT_EQ(core_app_net_transport_world_inbound_for_test(fixture.transport, key_a), NULL);
    ASSERT_EQ(view.client_view_rejected, 0u);
    /* The close revoked the grant, so the next connection to take the slot
     * cannot be shadowed by a stale owner: b owns only its own slot. */
    ASSERT_FALSE(core_app_net_transport_world_owns_for_test(fixture.transport, (u32)slot_a));
    ASSERT_TRUE(core_app_net_transport_world_owns_for_test(fixture.transport, (u32)slot_b));
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* The view pitch (component 20, i32 in 1/65536 turns, positive up) merges
 * for the connection's own slot like the yaw; the server rejects a pitch
 * past the reference standing limit, +-80 degrees = +-14564. */
TEST(client_view_pitch_merges_within_the_standing_limits) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey key_a = 0x7c01u;
    const BreakConnectionKey key_b = 0x7d01u;
    const i32 *pitch;
    int slot_a, slot_b;
    ASSERT_TRUE(client_view_start(&fixture, "core_app_client_view_pitch.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key_a));
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, key_b));
    world_fixture_tick(&fixture);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_NOT_NULL(break_schema_lookup(view.schemas, 20u));
    ASSERT_EQ(break_schema_lookup(view.schemas, 20u)->size, (usize)sizeof(i32));
    slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
    slot_b = core_app_net_transport_world_slot_for_test(fixture.transport, key_b);
    ASSERT_TRUE(slot_a >= 0 && slot_b >= 0 && slot_a != slot_b);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, (u32)(i32)-14564));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    pitch = (const i32 *)world_get_component(view.authoritative, view.prediction_slots[slot_a], 20u);
    ASSERT_NOT_NULL(pitch);
    ASSERT_EQ(*pitch, -14564);
    ASSERT_EQ(view.client_view_rejected, 0u);

    /* Past the limit: rejected, the value stays. */
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, 14565u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    pitch = (const i32 *)world_get_component(view.authoritative, view.prediction_slots[slot_a], 20u);
    ASSERT_EQ(*pitch, -14564);
    ASSERT_TRUE(view.client_view_rejected >= 1u);

    /* Another connection's slot stays read-only. */
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_b, (u32)slot_a, 20u, 100u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_b));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    pitch = (const i32 *)world_get_component(view.authoritative, view.prediction_slots[slot_a], 20u);
    ASSERT_EQ(*pitch, -14564);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

static void client_view_assert_snapshot_zero(const CoreAppNetClientViewSnapshot *snapshot) {
    ASSERT_FALSE(snapshot->valid);
    ASSERT_EQ(snapshot->slot, 0u);
    ASSERT_EQ(snapshot->session_id, 0u);
    ASSERT_EQ(snapshot->level_generation, 0u);
    ASSERT_EQ(snapshot->yaw, 0u);
    ASSERT_EQ(snapshot->pitch, 0);
    ASSERT_EQ(snapshot->direction[0], 0.0f);
    ASSERT_EQ(snapshot->direction[1], 0.0f);
    ASSERT_EQ(snapshot->direction[2], 0.0f);
}

TEST(client_view_snapshot_reads_only_current_authoritative_merge) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    CoreAppNetConnectionTestView connection;
    CoreAppNetClientViewSnapshot snapshot;
    const BreakConnectionKey key_a = 0x7e01u;
    int slot_a;
    int slot_b;
    float length;
    ASSERT_TRUE(client_view_start(&fixture, "core_app_client_view_snapshot_merge.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key_a));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key_a));
    slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
    ASSERT_TRUE(slot_a >= 0);
    slot_b = ((u32)slot_a + 1u) % CORE_APP_NET_MAX_CONNECTIONS;
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.transport, (u32)slot_a,
                                                           &connection));
    ASSERT_TRUE(connection.session_id != 0u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));

    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    client_view_assert_snapshot_zero(&snapshot);

    /* An unchanged but incomplete owned slot is not a client-view snapshot. */
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 0u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    client_view_assert_snapshot_zero(&snapshot);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.client_view_merged, 0u);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 0x4000u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, 0u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.slot, (u32)slot_a);
    ASSERT_EQ(snapshot.session_id, connection.session_id);
    ASSERT_EQ(snapshot.level_generation, view.level_generation);
    ASSERT_EQ(snapshot.yaw, 0x4000u);
    ASSERT_EQ(snapshot.pitch, 0);
    ASSERT_TRUE(fabsf(snapshot.direction[0] - 1.0f) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[1]) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[2]) < 2e-6f);
    length = sqrtf(snapshot.direction[0] * snapshot.direction[0] +
                   snapshot.direction[1] * snapshot.direction[1] +
                   snapshot.direction[2] * snapshot.direction[2]);
    ASSERT_TRUE(fabsf(length - 1.0f) < 2e-6f);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 0u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, 0u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.yaw, 0u);
    ASSERT_EQ(snapshot.pitch, 0);
    ASSERT_TRUE(fabsf(snapshot.direction[0]) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[1]) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[2] - 1.0f) < 2e-6f);

    /* Staging alone is not an applied packet and cannot update the query. */
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 0x4000u));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.yaw, 0u);
    ASSERT_EQ(snapshot.pitch, 0);
    ASSERT_TRUE(fabsf(snapshot.direction[0]) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[2] - 1.0f) < 2e-6f);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, 14565u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.yaw, 0u);
    ASSERT_EQ(snapshot.pitch, 0);
    ASSERT_TRUE(fabsf(snapshot.direction[0]) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[2] - 1.0f) < 2e-6f);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 0u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, 0u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_b, 19u, 0x2222u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.yaw, 0u);
    ASSERT_EQ(snapshot.pitch, 0);
    ASSERT_TRUE(fabsf(snapshot.direction[2] - 1.0f) < 2e-6f);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_b, 19u, 0u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 1u, 0x1234u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.session_id, connection.session_id);
    ASSERT_EQ(snapshot.level_generation, view.level_generation);
    ASSERT_EQ(snapshot.yaw, 0u);
    ASSERT_EQ(snapshot.pitch, 0);
    ASSERT_TRUE(fabsf(snapshot.direction[0]) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[1]) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[2] - 1.0f) < 2e-6f);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 49152u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, 0u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.yaw, 49152u);
    ASSERT_EQ(snapshot.pitch, 0);
    ASSERT_TRUE(fabsf(snapshot.direction[0] + 1.0f) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[1]) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[2]) < 2e-6f);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 32768u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, 0u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.yaw, 32768u);
    ASSERT_EQ(snapshot.pitch, 0);
    ASSERT_TRUE(fabsf(snapshot.direction[0]) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[1]) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[2] + 1.0f) < 2e-6f);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 0u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, (u32)(i32)-8192));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.yaw, 0u);
    ASSERT_EQ(snapshot.pitch, -8192);
    ASSERT_TRUE(fabsf(snapshot.direction[0]) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[1] + 0.707106781f) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[2] - 0.707106781f) < 2e-6f);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(client_view_snapshot_invalidates_on_close_reconnect_and_rebaseline) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    CoreAppNetConnectionTestView connection;
    CoreAppNetClientViewSnapshot snapshot;
    const BreakConnectionKey key_a = 0x7e11u;
    const BreakConnectionKey key_b = 0x7e12u;
    u64 old_session;
    int slot_a;
    int slot_b;
    ASSERT_TRUE(client_view_start(&fixture, "core_app_client_view_snapshot_lifetime.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key_a));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key_a));
    slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
    ASSERT_TRUE(slot_a >= 0);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.transport, (u32)slot_a,
                                                           &connection));
    old_session = connection.session_id;
    ASSERT_TRUE(old_session != 0u);
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 0x4000u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, 0u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.session_id, old_session);

    core_app_net_transport_world_close_for_test(fixture.transport, key_a);
    world_fixture_tick(&fixture);
    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot),
              BREAK_RUNTIME_OK);
    client_view_assert_snapshot_zero(&snapshot);

    core_app_net_transport_world_disconnect_for_test(fixture.transport, key_a);
    ASSERT_TRUE(world_fixture_open(&fixture, key_b));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key_b));
    slot_b = core_app_net_transport_world_slot_for_test(fixture.transport, key_b);
    ASSERT_EQ(slot_b, slot_a);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.transport, (u32)slot_b,
                                                           &connection));
    ASSERT_TRUE(connection.session_id != 0u);
    ASSERT_NEQ(connection.session_id, old_session);
    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_b, &snapshot),
              BREAK_RUNTIME_OK);
    client_view_assert_snapshot_zero(&snapshot);

    /* The new session must publish even when its view equals the previous
     * session's value still stored in the authoritative World. */
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_b, (u32)slot_b, 19u, 0x4000u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_b, (u32)slot_b, 20u, 0u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_b));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_b, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.session_id, connection.session_id);
    ASSERT_NEQ(snapshot.session_id, old_session);
    ASSERT_EQ(snapshot.yaw, 0x4000u);

    world_fixture_tick_level(&fixture, 10u, 7u);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_EQ(view.level_generation, 10u);
    ASSERT_NOT_NULL(world_get_component(view.authoritative, view.prediction_slots[slot_b], 19u));
    ASSERT_NOT_NULL(world_get_component(view.authoritative, view.prediction_slots[slot_b], 20u));
    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_b, &snapshot),
              BREAK_RUNTIME_OK);
    client_view_assert_snapshot_zero(&snapshot);

    /* The same value must also establish a fresh snapshot after rebaseline. */
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_b, (u32)slot_b, 19u, 0x4000u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_b, (u32)slot_b, 20u, 0u));
    ASSERT_TRUE(client_view_queue_full(
        &fixture, key_b,
        core_app_net_transport_world_inbound_for_test(fixture.transport, key_b)));
    world_fixture_tick_level(&fixture, 10u, 7u);
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_b, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.slot, (u32)slot_b);
    ASSERT_EQ(snapshot.session_id, connection.session_id);
    ASSERT_EQ(snapshot.level_generation, 10u);
    ASSERT_EQ(snapshot.level_generation, view.level_generation);
    ASSERT_EQ(snapshot.yaw, 0x4000u);
    ASSERT_EQ(snapshot.pitch, 0);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(client_view_snapshot_rejects_invalid_arguments_and_disabled_view) {
    AspectTransportFixture fixture;
    AspectTransportFixture disabled;
    CoreAppNetWorldTestView view;
    CoreAppNetConnectionTestView connection;
    CoreAppNetClientViewSnapshot snapshot;
    const BreakConnectionKey key = 0x7e21u;
    int slot;
    ASSERT_TRUE(client_view_start(&fixture, "core_app_client_view_snapshot_arguments.port"));

    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(NULL, 0u, &snapshot),
              BREAK_RUNTIME_INVALID);
    client_view_assert_snapshot_zero(&snapshot);
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(fixture.transport, 0u, NULL),
              BREAK_RUNTIME_INVALID);
    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, CORE_APP_NET_MAX_CONNECTIONS, &snapshot),
              BREAK_RUNTIME_INVALID);
    client_view_assert_snapshot_zero(&snapshot);
    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(fixture.transport, 0u, &snapshot),
              BREAK_RUNTIME_OK);
    client_view_assert_snapshot_zero(&snapshot);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);

    memset(&disabled, 0, sizeof(disabled));
    disabled.config.prediction = true;
    ASSERT_TRUE(world_fixture_start_with(&disabled, "core_app_client_view_snapshot_disabled.port",
                                         true, false));
    ASSERT_TRUE(world_fixture_open(&disabled, key));
    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(disabled.transport, 0u, &snapshot),
              BREAK_RUNTIME_OK);
    client_view_assert_snapshot_zero(&snapshot);
    ASSERT_TRUE(transport_fixture_destroy(&disabled));
    aspect_fixture_dispose(&disabled);

    ASSERT_TRUE(client_view_start(&fixture, "core_app_client_view_snapshot_wrapping.port"));
    ASSERT_TRUE(world_fixture_open(&fixture, key));
    ASSERT_TRUE(world_fixture_welcome(&fixture, key));
    slot = core_app_net_transport_world_slot_for_test(fixture.transport, key);
    ASSERT_TRUE(slot >= 0);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.transport, (u32)slot,
                                                           &connection));
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key, (u32)slot, 19u, 4294904776u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key, (u32)slot, 20u, 3126u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key));
    memset(&snapshot, 0xa5, sizeof(snapshot));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot, &snapshot),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.slot, (u32)slot);
    ASSERT_EQ(snapshot.session_id, connection.session_id);
    ASSERT_EQ(snapshot.level_generation, view.level_generation);
    ASSERT_EQ(snapshot.yaw, 4294904776u);
    ASSERT_EQ(snapshot.pitch, 3126);
    ASSERT_TRUE(fabsf(snapshot.direction[0] - 0.272432434f) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[1] - 0.295235022f) < 2e-6f);
    ASSERT_TRUE(fabsf(snapshot.direction[2] - 0.915760258f) < 2e-6f);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* ---- Level users on the transport (Task 3) ---- */

static bool level_users_start(AspectTransportFixture *fixture, const char *name) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->config.prediction = true;
    fixture->config.level_users = true;
    return world_fixture_start_with(fixture, name, true, false);
}

TEST(level_users_intents_follow_prediction_inputs) {
    AspectTransportFixture fixture;
    const BreakConnectionKey key_a = 0x6a01u;
    const BreakConnectionKey key_b = 0x6b01u;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    u32 count = 0u;
    int slot_a = -1;
    int slot_b = -1;
    bool ready = level_users_start(&fixture, "core_app_level_users_intents.port") &&
                 world_fixture_open(&fixture, key_a) &&
                 break_net_reactor_enqueue_opened_for_test(fixture.reactor, key_b);
    if (ready) {
        world_fixture_tick(&fixture);
        ready = world_fixture_welcome(&fixture, key_a) &&
                world_fixture_welcome(&fixture, key_b) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key_a) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key_b);
        slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
        slot_b = core_app_net_transport_world_slot_for_test(fixture.transport, key_b);
    }
    ASSERT_TRUE(ready);
    ASSERT_TRUE(slot_a >= 0 && slot_b >= 0);
    ASSERT_NOT_NULL(fixture.hooks.level_user_intents);
    ASSERT_NOT_NULL(fixture.hooks.level_user_states);
    /* two applied inputs on A, one on B: ascending slots, FIFO per slot. */
    ASSERT_TRUE(core_app_net_transport_prediction_apply_for_test(fixture.transport, key_a, 3, -2, 0));
    ASSERT_TRUE(core_app_net_transport_prediction_apply_for_test(fixture.transport, key_a, 4, 6, 0));
    ASSERT_TRUE(core_app_net_transport_prediction_apply_for_test(fixture.transport, key_b, -1, 5, 0));
    {
        CoreAppNetWorldTestView view;
        ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view));
        core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
        for (u32 i = 0u; i < 2u; ++i) {
            int slot = i == 0u ? slot_a : slot_b;
            const u32 *legacy_position = (const u32 *)world_get_component(
                view.authoritative, view.prediction_slots[slot], 7u);
            ASSERT_NOT_NULL(legacy_position);
            ASSERT_EQ(*legacy_position, 0u);
        }
    }
    memset(intents, 0, sizeof(intents));
    count = fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                             CORE_APP_LEVEL_USERS_MAX);
    ASSERT_EQ(count, 2u);
    ASSERT_EQ(intents[0].slot, (u32)(slot_a < slot_b ? slot_a : slot_b));
    ASSERT_EQ(intents[1].slot, (u32)(slot_a < slot_b ? slot_b : slot_a));
    ASSERT_TRUE(intents[0].session != 0u);
    ASSERT_TRUE(intents[1].session != 0u);
    ASSERT_TRUE(intents[0].session != intents[1].session);
    {
        u32 first = slot_a < slot_b ? 0u : 1u;
        u32 second = 1u - first;
        ASSERT_EQ(intents[first].ax, 3);
        ASSERT_EQ(intents[first].ay, -2);
        ASSERT_EQ(intents[second].ax, -1);
        ASSERT_EQ(intents[second].ay, 5);
        ASSERT_EQ(intents[first].flags,
                  CORE_APP_LEVEL_USER_PRESENT | CORE_APP_LEVEL_USER_HAS_INPUT);
    }
    /* second call: A's remaining input only, B has none. */
    memset(intents, 0, sizeof(intents));
    count = fixture.hooks.level_user_intents(fixture.hooks.user, 2u, intents,
                                             CORE_APP_LEVEL_USERS_MAX);
    ASSERT_EQ(count, 2u);
    {
        u32 a_index = slot_a < slot_b ? 0u : 1u;
        u32 b_index = 1u - a_index;
        ASSERT_EQ(intents[a_index].ax, 4);
        ASSERT_EQ(intents[a_index].ay, 6);
        ASSERT_EQ(intents[b_index].flags, CORE_APP_LEVEL_USER_PRESENT);
        ASSERT_EQ(intents[b_index].ax, 0);
        ASSERT_EQ(intents[b_index].ay, 0);
    }
    /* third call: nobody has input left. */
    memset(intents, 0, sizeof(intents));
    count = fixture.hooks.level_user_intents(fixture.hooks.user, 3u, intents,
                                             CORE_APP_LEVEL_USERS_MAX);
    ASSERT_EQ(count, 2u);
    ASSERT_EQ(intents[0].flags, CORE_APP_LEVEL_USER_PRESENT);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(level_users_intents_absent_before_authentication) {
    AspectTransportFixture fixture;
    const BreakConnectionKey key_a = 0x6c01u;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    u32 count = 0u;
    bool ready = level_users_start(&fixture, "core_app_level_users_unauth.port") &&
                 world_fixture_open(&fixture, key_a);
    ASSERT_TRUE(ready);
    memset(intents, 0, sizeof(intents));
    count = fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                             CORE_APP_LEVEL_USERS_MAX);
    ASSERT_EQ(count, 0u);
    ASSERT_TRUE(world_fixture_welcome(&fixture, key_a) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key_a));
    memset(intents, 0, sizeof(intents));
    count = fixture.hooks.level_user_intents(fixture.hooks.user, 2u, intents,
                                             CORE_APP_LEVEL_USERS_MAX);
    ASSERT_EQ(count, 1u);
    ASSERT_TRUE(intents[0].session != 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(level_users_states_fill_the_slot_components) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey key_a = 0x6d01u;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    CoreAppLevelUserState state;
    Entity slot_entity;
    int slot_a = -1;
    u32 count = 0u;
    bool ready = level_users_start(&fixture, "core_app_level_users_states.port") &&
                 world_fixture_open(&fixture, key_a) &&
                 world_fixture_welcome(&fixture, key_a) &&
                 core_app_net_transport_prediction_open_for_test(fixture.transport, key_a);
    ASSERT_TRUE(ready);
    slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
    ASSERT_TRUE(slot_a >= 0);
    count = fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                             CORE_APP_LEVEL_USERS_MAX);
    ASSERT_EQ(count, 1u);
    memset(&state, 0, sizeof(state));
    state.slot = (u32)slot_a;
    state.session = intents[0].session;
    state.x = 1.5f;
    state.y = 0.25f;
    state.z = -2.5f;
    state.flags = CORE_APP_LEVEL_USER_LIVE | CORE_APP_LEVEL_USER_GROUNDED;
    fixture.hooks.level_user_states(fixture.hooks.user, 1u, 1u, &state, 1u);
    core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view) && view.created);
    slot_entity = view.prediction_slots[slot_a];
    {
        const f32 *x = (const f32 *)world_get_component(view.authoritative, slot_entity, 13u);
        const f32 *y = (const f32 *)world_get_component(view.authoritative, slot_entity, 14u);
        const f32 *z = (const f32 *)world_get_component(view.authoritative, slot_entity, 15u);
        const u32 *flags = (const u32 *)world_get_component(view.authoritative, slot_entity, 16u);
        ASSERT_NOT_NULL(x);
        ASSERT_NOT_NULL(y);
        ASSERT_NOT_NULL(z);
        ASSERT_NOT_NULL(flags);
        ASSERT_TRUE(*x == 1.5f);
        ASSERT_TRUE(*y == 0.25f);
        ASSERT_TRUE(*z == -2.5f);
        ASSERT_EQ(*flags, CORE_APP_LEVEL_USER_LIVE | CORE_APP_LEVEL_USER_GROUNDED);
    }
    /* a state from another session clears the components. */
    state.session = intents[0].session + 1u;
    fixture.hooks.level_user_states(fixture.hooks.user, 2u, 1u, &state, 1u);
    core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    {
        const f32 *x = (const f32 *)world_get_component(view.authoritative, slot_entity, 13u);
        const u32 *flags = (const u32 *)world_get_component(view.authoritative, slot_entity, 16u);
        ASSERT_NOT_NULL(x);
        ASSERT_NOT_NULL(flags);
        ASSERT_TRUE(*x == 0.0f);
        ASSERT_EQ(*flags, 0u);
    }
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(level_users_disabled_keeps_the_slot_schema) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    CoreAppNetTransportConfig config;
    const BreakConnectionKey key_a = 0x6e01u;
    bool ready = world_prediction_start(&fixture, "core_app_level_users_off.port", true, true) &&
                 world_fixture_open(&fixture, key_a) &&
                 world_fixture_welcome(&fixture, key_a) &&
                 core_app_net_transport_world_for_test(fixture.transport, &view) && view.created;
    ASSERT_TRUE(ready);
    ASSERT_TRUE(world_get_component(view.authoritative, view.prediction_slots[0], 13u) == NULL);
    ASSERT_TRUE(world_get_component(view.authoritative, view.prediction_slots[0], 16u) == NULL);
    ASSERT_TRUE(fixture.hooks.level_user_intents == NULL);
    ASSERT_TRUE(fixture.hooks.level_user_states == NULL);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
    memset(&config, 0, sizeof(config));
    config.level_users = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.prediction = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    /* with both prerequisites the shape is accepted: create reads no secret
     * and opens no socket, so the missing certificate is not consulted. */
    config.world_replication = true;
    config.bind = "127.0.0.1:0";
    config.tls_cert = "unused-cert.pem";
    config.tls_key = "unused-key.pem";
    config.psk_env = k_psk_env;
    config.port_file = "unused-port.txt";
    {
        CoreAppNetTransport *transport = core_app_net_transport_create(&config);
        ASSERT_NOT_NULL(transport);
        ASSERT_TRUE(core_app_net_transport_reclaim_for_test(transport));
    }
}


static bool deliver_level_user_input(AspectTransportFixture *fixture, BreakConnectionKey key,
                                     u64 tick, u64 sequence);

static usize prediction_snapshot_count(AspectTransportFixture *fixture, BreakConnectionKey key) {
    BreakConnectionKey to = 0u;
    BreakNetOwnedMessage message;
    usize count = 0u;
    memset(&message, 0, sizeof(message));
    while (break_net_reactor_poll_outbound_for_test(fixture->reactor, &to, &message) ==
           BREAK_NET_EVENT_OK) {
        if (to == key && message.message_id == BREAK_NET_MESSAGE_ID_PREDICTION_SNAPSHOT) count++;
        break_net_message_release(&message);
    }
    return count;
}

static bool expect_character_snapshot(AspectTransportFixture *fixture, BreakConnectionKey key,
                                      u64 expected_tick, u32 slot,
                                      const CoreAppLevelUsers *users,
                                      const PhysicsWorld *physics) {
    BreakConnectionKey to = 0u;
    BreakNetOwnedMessage message;
    BreakPredictionSnapshot snapshot;
    CoreAppCharacterPredictionState expected;
    u8 expected_bytes[CORE_APP_CHARACTER_PREDICTION_STATE_BYTES];
    bool ok = false;
    memset(&message, 0, sizeof(message));
    if (break_net_reactor_poll_outbound_for_test(fixture->reactor, &to, &message) !=
        BREAK_NET_EVENT_OK) {
        return false;
    }
    if (to == key && message.message_id == BREAK_NET_MESSAGE_ID_PREDICTION_SNAPSHOT &&
        break_prediction_wire_decode_snapshot(message.data, message.size,
                                              CORE_APP_CHARACTER_PREDICTION_STATE_BYTES,
                                              &snapshot) == BREAK_PREDICTION_OK &&
        snapshot.tick == expected_tick && snapshot.sim_step == users->slots[slot].steps &&
        message.size == BREAK_PREDICTION_WIRE_STEPPED_SNAPSHOT_SIZE(
                            CORE_APP_CHARACTER_PREDICTION_STATE_BYTES) &&
        physics_replay_context_fingerprint(physics, &expected.collision_context_fingerprint)) {
        expected.character = users->slots[slot].character;
        ok = core_app_character_prediction_encode(&expected, expected_bytes,
                                                  sizeof(expected_bytes)) &&
             memcmp(snapshot.state, expected_bytes, sizeof(expected_bytes)) == 0;
    }
    break_net_message_release(&message);
    return ok;
}

TEST(level_users_character_snapshots_follow_committed_ticks) {
    AspectTransportFixture fixture;
    const BreakConnectionKey key = 0x6e81u;
    PhysicsWorld *physics = physics_world_create(1u);
    CoreAppLevelUsers users;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    CoreAppLevelUserEvents events;
    usize sent;
    int slot = -1;
    ASSERT_NOT_NULL(physics);
    ASSERT_TRUE(physics_body_handle_is_valid(physics_body_create(
        physics, vec3(0,-1,0), vec3(16,1,16), 0.0f, true, 0u)));
    ASSERT_EQ(core_app_level_users_reset(&users, vec3(0,0.5f,0)), BREAK_RUNTIME_OK);
    ASSERT_TRUE(level_users_start(&fixture, "core_app_character_snapshot.port") &&
                world_fixture_open(&fixture, key) && world_fixture_welcome(&fixture, key) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key));
    slot = core_app_net_transport_world_slot_for_test(fixture.transport, key);
    ASSERT_TRUE(slot >= 0);
    ASSERT_NOT_NULL(fixture.hooks.character_prediction);
    world_clear_outbound(&fixture);
    fixture.hooks.character_prediction(fixture.hooks.user, 9u, &users, physics);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);

    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                               CORE_APP_LEVEL_USERS_MAX), 1u);
    ASSERT_EQ(core_app_level_users_apply(&users, physics, intents, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(users.slots[slot].live);
    fixture.hooks.character_prediction(fixture.hooks.user, 9u, &users, physics);
    ASSERT_TRUE(expect_character_snapshot(&fixture, key, 0u, (u32)slot, &users, physics));

    ASSERT_TRUE(deliver_level_user_input(&fixture, key, 1u, 1u));
    sent = break_net_reactor_outbound_count(fixture.reactor);
    ASSERT_EQ(sent, 0u);
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 2u, intents,
                                               CORE_APP_LEVEL_USERS_MAX), 1u);
    ASSERT_EQ(core_app_level_users_apply(&users, physics, intents, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(events.applied_count, 1u);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), sent);
    fixture.hooks.character_prediction(fixture.hooks.user, 9u, &users, physics);
    ASSERT_TRUE(expect_character_snapshot(&fixture, key, 1u,
                                          (u32)slot, &users, physics));

    ASSERT_TRUE(deliver_level_user_input(&fixture, key, 2u, 2u));
    fixture.hooks.character_prediction(fixture.hooks.user, 9u, &users, physics);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 3u, intents,
                                               CORE_APP_LEVEL_USERS_MAX), 1u);
    ASSERT_EQ(core_app_level_users_apply(&users, physics, intents, 1u, &events),
              BREAK_RUNTIME_OK);
    fixture.hooks.character_prediction(fixture.hooks.user, 9u, &users, physics);
    ASSERT_TRUE(expect_character_snapshot(&fixture, key, 2u,
                                          (u32)slot, &users, physics));
    /* An idle frame steps the character again at the same committed tick:
     * the resend carries the new step count. */
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 4u, intents,
                                               CORE_APP_LEVEL_USERS_MAX), 1u);
    ASSERT_EQ(core_app_level_users_apply(&users, physics, intents, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_EQ(users.slots[slot].steps, 4u);
    fixture.hooks.character_prediction(fixture.hooks.user, 9u, &users, physics);
    ASSERT_TRUE(expect_character_snapshot(&fixture, key, 2u,
                                          (u32)slot, &users, physics));
    fixture.hooks.prediction_context_unbind(fixture.hooks.user, 9u);
    fixture.hooks.character_prediction(fixture.hooks.user, 9u, &users, physics);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    const BreakConnectionKey reconnected = key + 1u;
    core_app_net_transport_prediction_close_for_test(fixture.transport, key);
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, reconnected));
    ASSERT_TRUE(world_fixture_open(&fixture, reconnected));
    ASSERT_TRUE(world_fixture_welcome(&fixture, reconnected));
    ASSERT_TRUE(core_app_net_transport_prediction_open_for_test(fixture.transport, reconnected));
    ASSERT_EQ(core_app_level_users_reset(&users, vec3(0,0.5f,0)), BREAK_RUNTIME_OK);
    fixture.hooks.character_prediction(fixture.hooks.user, 9u, &users, physics);
    ASSERT_EQ(prediction_snapshot_count(&fixture, reconnected), 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
    physics_world_destroy(physics);
}

static bool deliver_level_user_input_axes(AspectTransportFixture *fixture,
                                          BreakConnectionKey key, u64 tick, u64 sequence,
                                          i32 ax, i32 ay, i32 az) {
    u8 batch[BREAK_PREDICTION_WIRE_INPUT_HEADER + CORE_APP_PREDICTION_INPUT_BYTES] = {0};
    const i32 axes[3] = {ax, ay, az};
    memcpy(batch, "BRPI", 4u);
    batch[4] = BREAK_PREDICTION_WIRE_VERSION;
    batch[5] = 1u;
    batch[6] = CORE_APP_PREDICTION_INPUT_BYTES;
    world_put64(batch + 8u, tick);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        const u32 bits = (u32)axes[axis];
        for (u32 i = 0u; i < 4u; ++i) {
            batch[16u + axis * 4u + i] = (u8)(bits >> (8u * i));
        }
    }
    return core_app_net_transport_prediction_deliver_for_test(fixture->transport, key, batch,
                                                              sizeof(batch), sequence);
}

static bool deliver_level_user_input(AspectTransportFixture *fixture, BreakConnectionKey key,
                                     u64 tick, u64 sequence) {
    return deliver_level_user_input_axes(fixture, key, tick, sequence, 1, 0, 0);
}

TEST(level_user_intents_carry_current_authoritative_view) {
    AspectTransportFixture disabled;
    AspectTransportFixture fixture;
    CoreAppLevelUserIntent intent;
    CoreAppNetClientViewSnapshot snapshot;
    const BreakConnectionKey key_a = 0x6e91u;
    const BreakConnectionKey key_b = 0x6e92u;
    f32 previous[3];
    int slot_a;
    int slot_b;

    ASSERT_TRUE(level_users_start(&disabled, "core_app_level_user_view_disabled.port") &&
                world_fixture_open(&disabled, key_a) && world_fixture_welcome(&disabled, key_a) &&
                core_app_net_transport_prediction_open_for_test(disabled.transport, key_a));
    memset(&intent, 0xa5, sizeof(intent));
    ASSERT_EQ(disabled.hooks.level_user_intents(disabled.hooks.user, 1u, &intent, 1u), 1u);
    ASSERT_EQ(intent.view_flags, 0u);
    ASSERT_EQ(intent.view_direction[0], 0.0f);
    ASSERT_EQ(intent.view_direction[1], 0.0f);
    ASSERT_EQ(intent.view_direction[2], 0.0f);
    ASSERT_TRUE(transport_fixture_destroy(&disabled));
    aspect_fixture_dispose(&disabled);

    memset(&fixture, 0, sizeof(fixture));
    fixture.config.prediction = true;
    fixture.config.level_users = true;
    fixture.config.world_client_view = true;
    ASSERT_TRUE(world_fixture_start_with(&fixture, "core_app_level_user_view.port", true, false) &&
                world_fixture_open(&fixture, key_a) && world_fixture_welcome(&fixture, key_a) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key_a));
    slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
    ASSERT_TRUE(slot_a >= 0);

    memset(&intent, 0xa5, sizeof(intent));
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 1u, &intent, 1u), 1u);
    ASSERT_EQ(intent.view_flags, CORE_APP_LEVEL_USER_VIEW_REQUIRED);
    ASSERT_EQ(intent.view_direction[0], 0.0f);
    ASSERT_EQ(intent.view_direction[1], 0.0f);
    ASSERT_EQ(intent.view_direction[2], 0.0f);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 0x4000u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, 0u));
    memset(&intent, 0xa5, sizeof(intent));
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 2u, &intent, 1u), 1u);
    ASSERT_EQ(intent.view_flags, CORE_APP_LEVEL_USER_VIEW_REQUIRED);
    ASSERT_EQ(intent.view_direction[0], 0.0f);
    ASSERT_EQ(intent.view_direction[1], 0.0f);
    ASSERT_EQ(intent.view_direction[2], 0.0f);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 0u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, (u32)(i32)-8192));
    ASSERT_TRUE(deliver_level_user_input_axes(&fixture, key_a, 1u, 1u, 3, -2, 0));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_a, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    memset(&intent, 0xa5, sizeof(intent));
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 3u, &intent, 1u), 1u);
    ASSERT_EQ(intent.flags, CORE_APP_LEVEL_USER_PRESENT | CORE_APP_LEVEL_USER_HAS_INPUT);
    ASSERT_EQ(intent.ax, 3);
    ASSERT_EQ(intent.ay, -2);
    ASSERT_EQ(intent.view_flags,
              CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID);
    ASSERT_EQ(intent.view_direction[0], snapshot.direction[0]);
    ASSERT_EQ(intent.view_direction[1], snapshot.direction[1]);
    ASSERT_EQ(intent.view_direction[2], snapshot.direction[2]);
    memcpy(previous, intent.view_direction, sizeof(previous));

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 19u, 0x4000u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_a, (u32)slot_a, 20u, 14565u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_a));
    memset(&intent, 0xa5, sizeof(intent));
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 4u, &intent, 1u), 1u);
    ASSERT_EQ(intent.view_flags,
              CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID);
    ASSERT_EQ(intent.view_direction[0], previous[0]);
    ASSERT_EQ(intent.view_direction[1], previous[1]);
    ASSERT_EQ(intent.view_direction[2], previous[2]);

    core_app_net_transport_world_close_for_test(fixture.transport, key_a);
    world_fixture_tick(&fixture);
    core_app_net_transport_world_disconnect_for_test(fixture.transport, key_a);
    ASSERT_TRUE(world_fixture_open(&fixture, key_b) && world_fixture_welcome(&fixture, key_b) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key_b));
    slot_b = core_app_net_transport_world_slot_for_test(fixture.transport, key_b);
    ASSERT_EQ(slot_b, slot_a);
    memset(&intent, 0xa5, sizeof(intent));
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 5u, &intent, 1u), 1u);
    ASSERT_EQ(intent.view_flags, CORE_APP_LEVEL_USER_VIEW_REQUIRED);
    ASSERT_EQ(intent.view_direction[0], 0.0f);
    ASSERT_EQ(intent.view_direction[1], 0.0f);
    ASSERT_EQ(intent.view_direction[2], 0.0f);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_b, (u32)slot_b, 19u, 49152u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_b, (u32)slot_b, 20u, 0u));
    ASSERT_TRUE(client_view_apply_staged_full(&fixture, key_b));
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_b, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    memset(&intent, 0xa5, sizeof(intent));
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 6u, &intent, 1u), 1u);
    ASSERT_EQ(intent.view_flags,
              CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID);
    ASSERT_EQ(intent.view_direction[0], snapshot.direction[0]);
    ASSERT_EQ(intent.view_direction[1], snapshot.direction[1]);
    ASSERT_EQ(intent.view_direction[2], snapshot.direction[2]);

    world_fixture_tick_level(&fixture, 10u, 7u);
    memset(&intent, 0xa5, sizeof(intent));
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 7u, &intent, 1u), 1u);
    ASSERT_EQ(intent.view_flags, CORE_APP_LEVEL_USER_VIEW_REQUIRED);
    ASSERT_EQ(intent.view_direction[0], 0.0f);
    ASSERT_EQ(intent.view_direction[1], 0.0f);
    ASSERT_EQ(intent.view_direction[2], 0.0f);

    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_b, (u32)slot_b, 19u, 0u));
    ASSERT_TRUE(core_app_net_transport_world_inbound_set_for_test(
        fixture.transport, key_b, (u32)slot_b, 20u, (u32)(i32)-8192));
    ASSERT_TRUE(client_view_queue_full(
        &fixture, key_b,
        core_app_net_transport_world_inbound_for_test(fixture.transport, key_b)));
    world_fixture_tick_level(&fixture, 10u, 7u);
    ASSERT_EQ(core_app_net_transport_client_view_snapshot(
                  fixture.transport, (u32)slot_b, &snapshot), BREAK_RUNTIME_OK);
    ASSERT_TRUE(snapshot.valid);
    ASSERT_EQ(snapshot.level_generation, 10u);
    memset(&intent, 0xa5, sizeof(intent));
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 8u, &intent, 1u), 1u);
    ASSERT_EQ(intent.view_flags,
              CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID);
    ASSERT_EQ(intent.view_direction[0], snapshot.direction[0]);
    ASSERT_EQ(intent.view_direction[1], snapshot.direction[1]);
    ASSERT_EQ(intent.view_direction[2], snapshot.direction[2]);

    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(level_users_queue_drops_the_newest_input) {
    AspectTransportFixture fixture;
    const BreakConnectionKey key_a = 0x6f01u;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    bool ready = level_users_start(&fixture, "core_app_level_users_queue.port") &&
                 world_fixture_open(&fixture, key_a) &&
                 world_fixture_welcome(&fixture, key_a) &&
                 core_app_net_transport_prediction_open_for_test(fixture.transport, key_a);
    u64 last = 0u;
    ASSERT_TRUE(ready);
    world_clear_outbound(&fixture);
    for (u64 tick = 1u; tick <= 8u; ++tick) {
        ASSERT_TRUE(deliver_level_user_input(&fixture, key_a, tick, tick));
    }
    ASSERT_TRUE(core_app_net_transport_prediction_last_tick_for_test(fixture.transport, key_a,
                                                                     &last));
    ASSERT_EQ(last, 8u);
    ASSERT_FALSE(deliver_level_user_input(&fixture, key_a, 9u, 9u));
    ASSERT_TRUE(core_app_net_transport_prediction_last_tick_for_test(fixture.transport, key_a,
                                                                     &last));
    ASSERT_EQ(last, 8u);
    for (u64 tick = 1u; tick <= 9u; ++tick) {
        memset(intents, 0, sizeof(intents));
        ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, (u32)tick, intents,
                                                   CORE_APP_LEVEL_USERS_MAX), 1u);
        ASSERT_EQ(intents[0].flags,
                  CORE_APP_LEVEL_USER_PRESENT | CORE_APP_LEVEL_USER_HAS_INPUT);
        ASSERT_EQ(intents[0].ax, 1);
        if (tick == 1u) {
            ASSERT_TRUE(deliver_level_user_input(&fixture, key_a, 9u, 10u));
            ASSERT_TRUE(core_app_net_transport_prediction_last_tick_for_test(
                fixture.transport, key_a, &last));
            ASSERT_EQ(last, 9u);
            ASSERT_FALSE(deliver_level_user_input(&fixture, key_a, 10u, 11u));
            ASSERT_TRUE(core_app_net_transport_prediction_last_tick_for_test(
                fixture.transport, key_a, &last));
            ASSERT_EQ(last, 9u);
        }
    }
    memset(intents, 0, sizeof(intents));
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 10u, intents,
                                               CORE_APP_LEVEL_USERS_MAX), 1u);
    ASSERT_EQ(intents[0].flags, CORE_APP_LEVEL_USER_PRESENT);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    {
        char line[512];
        bool found = false;
        rewind(fixture.trace);
        while (fgets(line, (int)sizeof(line), fixture.trace)) {
            if (strstr(line, "event=network_level_user_stats accepted=9 queue_dropped=2")) {
                found = true;
            }
        }
        ASSERT_TRUE(found);
    }
    aspect_fixture_dispose(&fixture);
}


TEST(level_users_third_axis_carries_the_interact_button) {
    AspectTransportFixture fixture;
    const BreakConnectionKey key = 0x6f92u;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    u64 last = 99u;
    ASSERT_TRUE(level_users_start(&fixture, "core_app_level_user_buttons.port") &&
                world_fixture_open(&fixture, key) && world_fixture_welcome(&fixture, key) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key));
    world_clear_outbound(&fixture);
    /* only 0 and 1 are buttons; any other in-range value is refused */
    ASSERT_FALSE(deliver_level_user_input_axes(&fixture, key, 1u, 1u, 0, 0, 2));
    ASSERT_FALSE(deliver_level_user_input_axes(&fixture, key, 1u, 2u, 0, 0, -1));
    ASSERT_TRUE(core_app_net_transport_prediction_last_tick_for_test(fixture.transport, key,
                                                                     &last));
    ASSERT_EQ(last, 0u);
    ASSERT_TRUE(deliver_level_user_input_axes(&fixture, key, 1u, 3u, 2, 0, 1));
    ASSERT_TRUE(deliver_level_user_input_axes(&fixture, key, 2u, 4u, 2, 0, 0));
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                               CORE_APP_LEVEL_USERS_MAX), 1u);
    ASSERT_EQ(intents[0].ax, 2);
    ASSERT_EQ(intents[0].buttons, CORE_APP_LEVEL_USER_BUTTON_INTERACT);
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 2u, intents,
                                               CORE_APP_LEVEL_USERS_MAX), 1u);
    ASSERT_EQ(intents[0].buttons, 0u);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(level_users_invalid_input_cannot_be_committed) {
    AspectTransportFixture fixture;
    const BreakConnectionKey key = 0x6f91u;
    PhysicsWorld *physics = physics_world_create(1u);
    CoreAppLevelUsers users;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    CoreAppLevelUserEvents events;
    u64 last = 99u;
    ASSERT_NOT_NULL(physics);
    ASSERT_TRUE(physics_body_handle_is_valid(physics_body_create(
        physics, vec3(0,-1,0), vec3(16,1,16), 0.0f, true, 0u)));
    ASSERT_EQ(core_app_level_users_reset(&users, vec3(0,0.5f,0)), BREAK_RUNTIME_OK);
    ASSERT_TRUE(level_users_start(&fixture, "core_app_invalid_prediction_input.port") &&
                world_fixture_open(&fixture, key) && world_fixture_welcome(&fixture, key) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key));
    int slot = core_app_net_transport_world_slot_for_test(fixture.transport, key);
    ASSERT_TRUE(slot >= 0);
    world_clear_outbound(&fixture);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        i32 values[3] = {0, 0, 0};
        values[axis] = CORE_APP_PREDICTION_MAX_ACCEL + 1;
        ASSERT_FALSE(deliver_level_user_input_axes(&fixture, key, 1u, axis + 1u,
                                                   values[0], values[1], values[2]));
        ASSERT_TRUE(core_app_net_transport_prediction_last_tick_for_test(fixture.transport, key,
                                                                         &last));
        ASSERT_EQ(last, 0u);
    }
    fixture.hooks.character_prediction(fixture.hooks.user, 9u, &users, physics);
    ASSERT_EQ(break_net_reactor_outbound_count(fixture.reactor), 0u);
    ASSERT_TRUE(deliver_level_user_input_axes(&fixture, key, 1u, 4u, 8, 0, 0));
    ASSERT_TRUE(core_app_net_transport_prediction_last_tick_for_test(fixture.transport, key,
                                                                     &last));
    ASSERT_EQ(last, 1u);
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                               CORE_APP_LEVEL_USERS_MAX), 1u);
    ASSERT_EQ(core_app_level_users_apply(&users, physics, intents, 1u, &events),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(users.slots[slot].live);
    fixture.hooks.character_prediction(fixture.hooks.user, 9u, &users, physics);
    ASSERT_TRUE(expect_character_snapshot(&fixture, key, 1u, (u32)slot, &users, physics));
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
    physics_world_destroy(physics);
}

TEST(level_users_level_unbind_requires_a_new_prediction_epoch) {
    AspectTransportFixture fixture;
    const BreakConnectionKey key = 0x6fa1u;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    u64 last = 0u;
    ASSERT_TRUE(level_users_start(&fixture, "core_app_prediction_level_epoch.port") &&
                world_fixture_open(&fixture, key) && world_fixture_welcome(&fixture, key) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key));
    ASSERT_TRUE(deliver_level_user_input(&fixture, key, 1u, 1u));
    ASSERT_TRUE(core_app_net_transport_prediction_last_tick_for_test(fixture.transport, key,
                                                                     &last));
    ASSERT_EQ(last, 1u);
    fixture.hooks.prediction_context_unbind(fixture.hooks.user, 9u);
    ASSERT_FALSE(core_app_net_transport_prediction_last_tick_for_test(fixture.transport, key,
                                                                      &last));
    const BreakConnectionKey reconnected = key + 1u;
    ASSERT_TRUE(break_net_reactor_enqueue_opened_for_test(fixture.reactor, reconnected));
    ASSERT_TRUE(world_fixture_open(&fixture, reconnected));
    ASSERT_TRUE(world_fixture_welcome(&fixture, reconnected));
    ASSERT_TRUE(core_app_net_transport_prediction_open_for_test(fixture.transport, reconnected));
    ASSERT_TRUE(deliver_level_user_input(&fixture, reconnected, 1u, 2u));
    ASSERT_TRUE(core_app_net_transport_prediction_last_tick_for_test(fixture.transport, reconnected,
                                                                     &last));
    ASSERT_EQ(last, 1u);
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                               CORE_APP_LEVEL_USERS_MAX), 1u);
    ASSERT_EQ(intents[0].flags,
              CORE_APP_LEVEL_USER_PRESENT | CORE_APP_LEVEL_USER_HAS_INPUT);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(level_users_context_tick_follows_actual_commit) {
    AspectTransportFixture fixture;
    const BreakConnectionKey key = 0x6fb1u;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    PhysicsWorld *physics = physics_world_create(2u);
    ASSERT_NOT_NULL(physics);
    ASSERT_TRUE(level_users_start(&fixture, "core_app_prediction_commit_context.port") &&
                world_fixture_open(&fixture, key) && world_fixture_welcome(&fixture, key) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key));
    ASSERT_TRUE(physics_body_handle_is_valid(physics_body_create(
        physics, vec3(0,-1,0), vec3(16,1,16), 0.0f, true, 0u)));
    ASSERT_TRUE(deliver_level_user_input(&fixture, key, 1u, 1u));
    ASSERT_TRUE(deliver_level_user_input(&fixture, key, 2u, 2u));
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                               CORE_APP_LEVEL_USERS_MAX), 1u);
    ASSERT_TRUE(intents[0].flags & CORE_APP_LEVEL_USER_HAS_INPUT);
    ASSERT_TRUE(physics_body_handle_is_valid(physics_body_create(
        physics, vec3(2.5f,1,1.5f), vec3(1.5f,1,0.5f), 0.0f, true, 0u)));
    world_clear_outbound(&fixture);
    fixture.hooks.prediction_context(fixture.hooks.user, 1u, 9u, physics);
    BreakConnectionKey to = 0u;
    BreakNetOwnedMessage message;
    memset(&message, 0, sizeof(message));
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(fixture.reactor, &to, &message),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(message.message_id, BREAK_NET_MESSAGE_ID_PREDICTION_CONTEXT);
    PhysicsReplayContextFrame frame;
    ASSERT_TRUE(physics_replay_context_decode(message.data, message.size, &frame));
    ASSERT_EQ(frame.header.effective_input_tick, 2u);
    break_net_message_release(&message);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
    physics_world_destroy(physics);
}

TEST(level_users_two_slots_publish_and_close_clears_state) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey key_a = 0x7a01u;
    const BreakConnectionKey key_b = 0x7b01u;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    CoreAppLevelUserState states[2];
    int slot_a = -1;
    int slot_b = -1;
    u32 count = 0u;
    bool ready = level_users_start(&fixture, "core_app_level_users_two.port") &&
                 world_fixture_open(&fixture, key_a) &&
                 break_net_reactor_enqueue_opened_for_test(fixture.reactor, key_b);
    if (ready) {
        world_fixture_tick(&fixture);
        ready = world_fixture_welcome(&fixture, key_a) &&
                world_fixture_welcome(&fixture, key_b) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key_a) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key_b);
    }
    ASSERT_TRUE(ready);
    slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
    slot_b = core_app_net_transport_world_slot_for_test(fixture.transport, key_b);
    ASSERT_TRUE(slot_a >= 0 && slot_b >= 0);
    count = fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                             CORE_APP_LEVEL_USERS_MAX);
    ASSERT_EQ(count, 2u);
    memset(states, 0, sizeof(states));
    for (u32 i = 0u; i < 2u; ++i) {
        states[i].slot = intents[i].slot;
        states[i].session = intents[i].session;
        states[i].x = 1.0f + (f32)i;
        states[i].z = -1.0f;
        states[i].flags = CORE_APP_LEVEL_USER_LIVE | CORE_APP_LEVEL_USER_GROUNDED;
    }
    fixture.hooks.level_user_states(fixture.hooks.user, 1u, 1u, states, 2u);
    core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view) && view.created);
    /* both slots carry their own state, not the other slot's. */
    for (u32 i = 0u; i < 2u; ++i) {
        int slot = i == 0u ? slot_a : slot_b;
        const f32 *x = (const f32 *)world_get_component(view.authoritative,
                                                        view.prediction_slots[slot], 13u);
        const u32 *flags = (const u32 *)world_get_component(view.authoritative,
                                                            view.prediction_slots[slot], 16u);
        u32 index = intents[0].slot == (u32)slot ? 0u : 1u;
        ASSERT_NOT_NULL(x);
        ASSERT_NOT_NULL(flags);
        ASSERT_TRUE(*x == states[index].x);
        ASSERT_EQ(*flags, states[index].flags);
    }
    /* closing one slot clears only that slot and drops it from the intents. */
    core_app_net_transport_prediction_close_for_test(fixture.transport, key_a);
    core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    {
        const f32 *x = (const f32 *)world_get_component(view.authoritative,
                                                        view.prediction_slots[slot_a], 13u);
        const u32 *flags = (const u32 *)world_get_component(view.authoritative,
                                                            view.prediction_slots[slot_a], 16u);
        ASSERT_NOT_NULL(x);
        ASSERT_NOT_NULL(flags);
        ASSERT_TRUE(*x == 0.0f);
        ASSERT_EQ(*flags, 0u);
    }
    count = fixture.hooks.level_user_intents(fixture.hooks.user, 2u, intents,
                                             CORE_APP_LEVEL_USERS_MAX);
    ASSERT_EQ(count, 1u);
    ASSERT_EQ(intents[0].slot, (u32)slot_b);
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}


TEST(prediction_anonymous_omits_the_key_id_component) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey key_a = 0x8a01u;
    int slot_a = -1;
    bool ready;
    memset(&fixture, 0, sizeof(fixture));
    fixture.config.prediction = true;
    fixture.config.prediction_anonymous = true;
    ready = world_fixture_start_with(&fixture, "core_app_prediction_anonymous.port", true, false) &&
            world_fixture_open(&fixture, key_a) && world_fixture_welcome(&fixture, key_a) &&
            core_app_net_transport_prediction_open_for_test(fixture.transport, key_a) &&
            core_app_net_transport_prediction_apply_for_test(fixture.transport, key_a, 3, -2, 0) &&
            core_app_net_transport_prediction_apply_for_test(fixture.transport, key_a, 3, -2, 0);
    ASSERT_TRUE(ready);
    slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
    ASSERT_TRUE(slot_a >= 0);
    core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view) && view.created);
    /* no device key_id anywhere, while the motion components still work */
    ASSERT_TRUE(world_get_component(view.authoritative, view.prediction_slots[slot_a], 10u) == NULL);
    for (int i = 0; i < 8; ++i) {
        ASSERT_TRUE(world_get_component(view.authoritative, view.prediction_slots[i], 10u) == NULL);
    }
    {
        i32 position = 0;
        i32 velocity = 0;
        u32 flags = 0u;
        ASSERT_TRUE(world_prediction_read(view.authoritative, view.prediction_slots[slot_a],
                                          &position, &velocity, &flags));
        ASSERT_EQ(position, 9);
        ASSERT_EQ(velocity, 6);
        ASSERT_EQ(flags, 1u);
        i32 y = 0;
        i32 vy = 0;
        ASSERT_TRUE(world_prediction_read_y(view.authoritative, view.prediction_slots[slot_a], &y,
                                            &vy));
        ASSERT_EQ(y, -6);
        ASSERT_EQ(vy, -4);
    }
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(prediction_anonymous_off_keeps_the_key_id_component) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey key_a = 0x8b01u;
    int slot_a = -1;
    bool ready = world_prediction_start(&fixture, "core_app_prediction_named.port", true, true) &&
                 world_fixture_open(&fixture, key_a) && world_fixture_welcome(&fixture, key_a) &&
                 core_app_net_transport_prediction_open_for_test(fixture.transport, key_a);
    ASSERT_TRUE(ready);
    slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
    ASSERT_TRUE(slot_a >= 0);
    core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view) && view.created);
    {
        const u64 *identity = (const u64 *)world_get_component(view.authoritative,
                                                              view.prediction_slots[slot_a], 10u);
        ASSERT_NOT_NULL(identity);
    }
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(prediction_anonymous_requires_world_replication_and_prediction) {
    CoreAppNetTransportConfig config;
    memset(&config, 0, sizeof(config));
    config.prediction_anonymous = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.prediction = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
}


/* Without --level-user-interest-radius the physics position never culls:
 * only the integer prediction radius applies, even for far or dead users. */
TEST(level_user_interest_zero_radius_does_not_cull_by_physics) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey keys[3] = {0x9b01u, 0x9b02u, 0x9b03u};
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    CoreAppLevelUserState states[3];
    int slots[3] = {-1, -1, -1};
    bool ready;
    u32 count = 0u;
    memset(&fixture, 0, sizeof(fixture));
    fixture.config.prediction = true;
    fixture.config.level_users = true;
    fixture.config.prediction_interest_radius = 10u;
    fixture.config.level_user_interest_radius = 0u;
    ready = world_fixture_start_with(&fixture, "core_app_level_interest_zero.port", true, false) &&
            world_fixture_open(&fixture, keys[0]) &&
            break_net_reactor_enqueue_opened_for_test(fixture.reactor, keys[1]) &&
            break_net_reactor_enqueue_opened_for_test(fixture.reactor, keys[2]);
    if (ready) {
        world_fixture_tick(&fixture);
        for (u32 i = 0u; ready && i < 3u; ++i) {
            ready = world_fixture_welcome(&fixture, keys[i]) &&
                    core_app_net_transport_prediction_open_for_test(fixture.transport, keys[i]);
            slots[i] = core_app_net_transport_world_slot_for_test(fixture.transport, keys[i]);
        }
    }
    ASSERT_TRUE(ready);
    count = fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                             CORE_APP_LEVEL_USERS_MAX);
    ASSERT_EQ(count, 3u);
    memset(states, 0, sizeof(states));
    for (u32 i = 0u; i < 3u; ++i) {
        states[i].slot = intents[i].slot;
        states[i].session = intents[i].session;
        states[i].flags = CORE_APP_LEVEL_USER_LIVE | CORE_APP_LEVEL_USER_GROUNDED;
    }
    states[1].flags = 0u;
    states[2].x = 100.0f;
    fixture.hooks.level_user_states(fixture.hooks.user, 1u, 1u, states, 3u);
    core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view) && view.created);
    {
        BreakWorldSnapshot *snapshot =
            break_world_snapshot_build(view.authoritative, view.schemas, fixture.tick + 1u);
        BreakWorldSnapshot *view_a =
            snapshot ? core_app_net_transport_world_prediction_view_for_test(fixture.transport,
                                                                            keys[0], snapshot)
                     : NULL;
        ASSERT_NOT_NULL(view_a);
        ASSERT_TRUE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slots[0]]));
        ASSERT_TRUE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slots[1]]));
        ASSERT_TRUE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slots[2]]));
        break_world_snapshot_release(view_a);
        break_world_snapshot_release(snapshot);
    }
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

/* --level-user-interest-radius: cull by the physics position, not the
 * integer prediction body. */
TEST(level_user_interest_culls_by_physics_distance) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey keys[3] = {0x9a01u, 0x9a02u, 0x9a03u};
    const f32 xs[3] = {0.0f, 3.0f, 10.0f};
    const f32 zs[3] = {0.0f, 4.0f, 0.0f};
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    CoreAppLevelUserState states[3];
    int slots[3] = {-1, -1, -1};
    bool ready;
    u32 count = 0u;
    memset(&fixture, 0, sizeof(fixture));
    fixture.config.prediction = true;
    fixture.config.level_users = true;
    fixture.config.level_user_interest_radius = 5u;
    ready = world_fixture_start_with(&fixture, "core_app_level_interest.port", true, false) &&
            world_fixture_open(&fixture, keys[0]) &&
            break_net_reactor_enqueue_opened_for_test(fixture.reactor, keys[1]) &&
            break_net_reactor_enqueue_opened_for_test(fixture.reactor, keys[2]);
    if (ready) {
        world_fixture_tick(&fixture);
        for (u32 i = 0u; ready && i < 3u; ++i) {
            ready = world_fixture_welcome(&fixture, keys[i]) &&
                    core_app_net_transport_prediction_open_for_test(fixture.transport, keys[i]);
            slots[i] = core_app_net_transport_world_slot_for_test(fixture.transport, keys[i]);
        }
    }
    ASSERT_TRUE(ready);
    count = fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                             CORE_APP_LEVEL_USERS_MAX);
    ASSERT_EQ(count, 3u);
    memset(states, 0, sizeof(states));
    for (u32 i = 0u; i < 3u; ++i) {
        states[i].slot = intents[i].slot;
        states[i].session = intents[i].session;
        states[i].x = xs[i];
        states[i].z = zs[i];
        states[i].flags = CORE_APP_LEVEL_USER_LIVE | CORE_APP_LEVEL_USER_GROUNDED;
    }
    fixture.hooks.level_user_states(fixture.hooks.user, 1u, 1u, states, 3u);
    core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view) && view.created);
    {
        BreakWorldSnapshot *snapshot =
            break_world_snapshot_build(view.authoritative, view.schemas, fixture.tick + 1u);
        /* A at (0,0) sees B at (3,4) (distance 5) but not C at (10,0). */
        BreakWorldSnapshot *view_a =
            snapshot ? core_app_net_transport_world_prediction_view_for_test(fixture.transport,
                                                                            keys[0], snapshot)
                     : NULL;
        BreakWorldSnapshot *view_c =
            snapshot ? core_app_net_transport_world_prediction_view_for_test(fixture.transport,
                                                                            keys[2], snapshot)
                     : NULL;
        ASSERT_NOT_NULL(view_a);
        ASSERT_NOT_NULL(view_c);
        ASSERT_TRUE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slots[0]]));
        ASSERT_TRUE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slots[1]]));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slots[2]]));
        ASSERT_TRUE(break_world_snapshot_has_entity(view_c, view.prediction_slots[slots[2]]));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_c, view.prediction_slots[slots[0]]));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_c, view.prediction_slots[slots[1]]));
        break_world_snapshot_release(view_a);
        break_world_snapshot_release(view_c);
        break_world_snapshot_release(snapshot);
    }
    /* B stops being live: it disappears from A's view, A stays visible. */
    states[1].flags = 0u;
    fixture.hooks.level_user_states(fixture.hooks.user, 2u, 1u, states, 3u);
    core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    {
        BreakWorldSnapshot *snapshot =
            break_world_snapshot_build(view.authoritative, view.schemas, fixture.tick + 2u);
        BreakWorldSnapshot *view_a =
            snapshot ? core_app_net_transport_world_prediction_view_for_test(fixture.transport,
                                                                            keys[0], snapshot)
                     : NULL;
        ASSERT_NOT_NULL(view_a);
        ASSERT_TRUE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slots[0]]));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slots[1]]));
        break_world_snapshot_release(view_a);
        break_world_snapshot_release(snapshot);
    }
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

static void level_user_interest_scope_unbound_slot_culls(bool reliable) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view = {0};
    const BreakConnectionKey keys[2] = {0x9c01u, 0x9c02u};
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    CoreAppLevelUserState states[2];
    int slots[2] = {-1, -1};
    u32 count = 0u;
    bool ready, mapped = false, released_ok = false, destroyed;
    bool before_own = false, before_other = false, after_own = false, after_other = false;
    BreakWorldSnapshot *snapshot = NULL;
    BreakWorldSnapshot *before = NULL;
    BreakWorldSnapshot *after = NULL;
    BreakNetEntityId released = 0u;
    memset(&fixture, 0, sizeof(fixture));
    fixture.config.prediction = true;
    fixture.config.level_users = true;
    fixture.config.level_user_interest_radius = 5u;
    fixture.config.world_reliable_publish = reliable;
    ready = world_fixture_start_with(&fixture,
                                     reliable ? "core_app_level_scope_unbound_reliable.port"
                                              : "core_app_level_scope_unbound_runtime.port",
                                     true, false) &&
            world_fixture_open(&fixture, keys[0]) &&
            break_net_reactor_enqueue_opened_for_test(fixture.reactor, keys[1]);
    if (ready) {
        world_fixture_tick(&fixture);
        for (u32 i = 0u; ready && i < 2u; ++i) {
            ready = world_fixture_welcome(&fixture, keys[i]) &&
                    core_app_net_transport_prediction_open_for_test(fixture.transport, keys[i]);
            slots[i] = core_app_net_transport_world_slot_for_test(fixture.transport, keys[i]);
            if (slots[i] < 0) ready = false;
        }
    }
    if (ready) {
        count = fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                                 CORE_APP_LEVEL_USERS_MAX);
        ready = count == 2u;
    }
    if (ready) {
        memset(states, 0, sizeof(states));
        for (u32 i = 0u; i < 2u; ++i) {
            states[i].slot = intents[i].slot;
            states[i].session = intents[i].session;
            states[i].flags = CORE_APP_LEVEL_USER_LIVE | CORE_APP_LEVEL_USER_GROUNDED;
        }
        states[1].x = 3.0f;
        states[1].z = 4.0f;
        fixture.hooks.level_user_states(fixture.hooks.user, 1u, 1u, states, 2u);
        core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
        ready = core_app_net_transport_world_for_test(fixture.transport, &view) && view.created &&
                view.reliable == reliable;
    }
    if (ready) {
        snapshot = break_world_snapshot_build(view.authoritative, view.schemas, fixture.tick + 1u);
    }
    if (snapshot) {
        before = core_app_net_transport_world_prediction_view_for_test(fixture.transport, keys[0],
                                                                       snapshot);
        if (before) {
            before_own = break_world_snapshot_has_entity(before, view.prediction_slots[slots[0]]);
            before_other = break_world_snapshot_has_entity(before,
                view.prediction_slots[slots[1]]);
        }
        mapped = break_net_entity_map_id(view.prediction_ids, 1u,
                                         view.prediction_slots[slots[1]],
                                         &released) == BREAK_NET_ENTITY_OK;
        released_ok = mapped &&
            break_net_entity_map_release(view.prediction_ids, released) == BREAK_NET_ENTITY_OK;
        after = core_app_net_transport_world_prediction_view_for_test(fixture.transport, keys[0],
                                                                      snapshot);
        if (after) {
            after_own = break_world_snapshot_has_entity(after, view.prediction_slots[slots[0]]);
            after_other = break_world_snapshot_has_entity(after, view.prediction_slots[slots[1]]);
        }
    }
    break_world_snapshot_release(before);
    break_world_snapshot_release(after);
    break_world_snapshot_release(snapshot);
    destroyed = transport_fixture_destroy(&fixture);
    aspect_fixture_dispose(&fixture);
    ASSERT_TRUE(ready);
    ASSERT_EQ(count, 2u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_NOT_NULL(before);
    ASSERT_TRUE(before_own);
    ASSERT_TRUE(before_other);
    ASSERT_TRUE(mapped);
    ASSERT_TRUE(released_ok);
    ASSERT_NOT_NULL(after);
    ASSERT_TRUE(after_own);
    ASSERT_FALSE(after_other);
    ASSERT_TRUE(destroyed);
}

TEST(level_user_interest_scope_unbound_slot_is_culled) {
    level_user_interest_scope_unbound_slot_culls(false);
}

TEST(level_user_interest_scope_unbound_slot_is_culled_reliable) {
    level_user_interest_scope_unbound_slot_culls(true);
}

TEST(level_user_interest_requires_level_users) {
    CoreAppNetTransportConfig config;
    memset(&config, 0, sizeof(config));
    config.level_user_interest_radius = 5u;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.prediction = true;
    config.world_replication = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
}


TEST(identity_directory_defers_reclaim_until_pending_close_finishes) {
    RingFixture f;
    RingClient a;
    RingClient a2;
    AspectTransportFixture world_seam;
    CoreAppNetWorldTestView world;
    CoreAppNetConnectionTestView old_before;
    CoreAppNetConnectionTestView old_pending;
    CoreAppNetConnectionTestView old_after;
    CoreAppNetConnectionTestView new_after;
    World *pending_diagnostic = NULL;
    const u64 pending_key = UINT64_C(0x70000000a);
    const u64 control_key = UINT64_C(0x70000000b);
    u64 key_a = 0u;
    u64 key_a2 = 0u;
    int slot_a = -1;
    int slot_a2 = -1;
    int reclaimed_slot = -1;
    bool started;
    bool control_pending;
    bool close_pending = false;
    bool authenticated = false;
    bool reclaim_deferred = false;
    bool stopped;
    ring_fixture_paths(&f, "core_app_identity_pending_close");
    ring_client_init(&a);
    ring_client_init(&a2);
    ASSERT_TRUE(ring_write(f.ring, true, false));
    started = ring_world_prediction_start(&f);
    ASSERT_TRUE(started);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &world) && world.created);
    slot_a = ring_world_slot_with_identity(&world, ring_key_id_u64(k_ring_id_a));
    ASSERT_TRUE(slot_a >= 0);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a, &old_before));
    key_a = old_before.key;

    ASSERT_TRUE(ring_client_open(&a2, &f));
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        CoreAppNetConnectionTestView candidate;
        ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, i, &candidate));
        if (candidate.key != 0u && candidate.key != key_a) {
            slot_a2 = (int)i;
            key_a2 = candidate.key;
            break;
        }
    }
    ASSERT_TRUE(slot_a2 >= 0 && key_a2 != 0u);

    /* Establish A's directory entry through a real disconnect, then use the
     * existing World seam to hold a later close in the same slot. */
    ring_client_close(&a);
    for (u32 i = 0u; i < 100u; ++i) {
        ring_tick(&f);
        ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a,
                                                               &old_pending));
        if (old_pending.key == 0u && !old_pending.world_open &&
            old_pending.world_transition_kind == 0u &&
            old_pending.world_diagnostic == NULL) {
            break;
        }
    }
    ASSERT_TRUE(old_pending.key == 0u && !old_pending.world_open &&
                old_pending.world_transition_kind == 0u &&
                old_pending.world_diagnostic == NULL);
    ASSERT_TRUE(core_app_net_transport_world_open_for_test(f.transport, pending_key));
    ASSERT_EQ(core_app_net_transport_world_slot_for_test(f.transport, pending_key), slot_a);
    ASSERT_TRUE(core_app_net_transport_world_open_for_test(f.transport, control_key));
    memset(&world_seam, 0, sizeof(world_seam));
    world_seam.transport = f.transport;
    world_seam.reactor = core_app_net_transport_reactor_for_test(f.transport);
    world_clear_outbound(&world_seam);
    control_pending = world_make_control_pending(&world_seam, control_key, 91u);
    ASSERT_TRUE(control_pending);
    core_app_net_transport_world_disconnect_for_test(f.transport, pending_key);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a,
                                                           &old_pending));
    pending_diagnostic = old_pending.world_diagnostic;
    close_pending = old_pending.key == 0u &&
                    (old_pending.world_open || old_pending.world_transition_kind != 0u) &&
                    pending_diagnostic != NULL;
    ASSERT_TRUE(close_pending);

    {
        u8 psk[32];
        ring_psk(psk, 0x10u);
        ASSERT_TRUE(ring_client_auth(&a2, k_ring_id_a, psk));
    }
    core_app_net_transport_pump_for_test(f.transport);
    reclaimed_slot = core_app_net_transport_world_slot_for_test(f.transport, key_a2);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a, &old_after));
    ASSERT_TRUE(reclaimed_slot >= 0);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)reclaimed_slot,
                                                           &new_after));
    authenticated = new_after.authenticated;
    reclaim_deferred = reclaimed_slot == slot_a2 && old_after.key == 0u &&
                       old_after.world_diagnostic == pending_diagnostic &&
                       (old_after.world_open || old_after.world_transition_kind != 0u);

    world_clear_outbound(&world_seam);
    core_app_net_transport_world_drain_for_test(f.transport, 21u);
    core_app_net_transport_world_drain_for_test(f.transport, 22u);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a, &old_after));
    const bool close_finished = old_after.key == 0u && !old_after.world_open &&
                                old_after.world_transition_kind == 0u &&
                                old_after.world_transition_key == 0u &&
                                !old_after.world_admission_pending &&
                                old_after.world_diagnostic == NULL &&
                                old_after.world_pending_diagnostic == NULL;
    core_app_net_transport_pump_for_test(f.transport);
    reclaimed_slot = core_app_net_transport_world_slot_for_test(f.transport, key_a2);
    ASSERT_EQ(reclaimed_slot, slot_a);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a, &new_after));
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a2,
                                                           &old_pending));
    const bool reclaim_finished = new_after.key == key_a2 && new_after.authenticated &&
                                  new_after.world_open && new_after.world_diagnostic != NULL &&
                                  new_after.world_diagnostic != pending_diagnostic &&
                                  old_pending.key == 0u && old_pending.world_diagnostic == NULL &&
                                  old_pending.world_pending_diagnostic == NULL;
    ring_client_close(&a2);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(authenticated);
    ASSERT_TRUE(reclaim_deferred);
    ASSERT_TRUE(close_finished);
    ASSERT_TRUE(reclaim_finished);
    ASSERT_TRUE(stopped);
}


TEST(identity_reclaim_moves_aspect_level_watermarks_before_full_baseline) {
#define ASPECT_MOVE_CHECK(condition) \
    do { \
        if (!(condition)) { \
            printf("  aspect move check failed: %s\n", #condition); \
            ok = false; \
            goto done; \
        } \
    } while (0)
    RingFixture f;
    RingClient a;
    RingClient blocker;
    RingClient a2;
    RingClient b;
    CoreAppNetConnectionTestView moving;
    CoreAppNetConnectionTestView released;
    CoreAppNetAspectTestView view;
    BreakConnectionKey moving_key = 0u;
    BreakConnectionKey blocker_key = 0u;
    u64 fragments_before = 0u;
    bool ok = true;
    bool stopped;
    ring_fixture_paths(&f, "core_app_aspect_identity_level_move");
    ring_client_init(&a);
    ring_client_init(&blocker);
    ring_client_init(&a2);
    ring_client_init(&b);
    f.config.aspect_replication = true;
    ASPECT_MOVE_CHECK(ring_write(f.ring, true, true));
    ASPECT_MOVE_CHECK(ring_fixture_start(&f));

    ASPECT_MOVE_CHECK(ring_connect(&a, &f, k_ring_id_a, 0x10u) == 1);
    ASPECT_MOVE_CHECK(ring_single_authenticated_slot(&f) == 0);
    ring_client_close(&a);
    for (u32 i = 0u; i < 400u && ring_open_slots(&f) != 0u; ++i) ring_tick(&f);
    ASPECT_MOVE_CHECK(ring_open_slots(&f) == 0u);

    /* The unauthenticated blocker holds A's preferred slot without replacing
     * its directory entry, so A completes a real baseline in temporary slot 1. */
    ASPECT_MOVE_CHECK(ring_client_open(&blocker, &f));
    ASPECT_MOVE_CHECK(core_app_net_transport_connection_for_test(f.transport, 0u, &released));
    blocker_key = released.key;
    ASPECT_MOVE_CHECK(blocker_key != 0u);
    ASPECT_MOVE_CHECK(ring_connect(&a2, &f, k_ring_id_a, 0x10u) == 1);
    ASPECT_MOVE_CHECK(ring_single_authenticated_slot(&f) == 1);
    ASPECT_MOVE_CHECK(core_app_net_transport_connection_for_test(f.transport, 1u, &moving));
    moving_key = moving.key;
    ring_aspect_tick(&f, 1u);
    ASPECT_MOVE_CHECK(core_app_net_transport_aspect_for_test(f.transport, &view));
    printf("  temporary baseline fragments=%llu level_baselines=%llu synced=%llu csnp=%llu\n",
           (unsigned long long)view.sent_fragments,
           (unsigned long long)view.level_baselines,
           (unsigned long long)view.synced_levels[1],
           (unsigned long long)view.csnp_levels[1]);
    ASPECT_MOVE_CHECK(view.sent_fragments == 6u);
    ASPECT_MOVE_CHECK(view.level_baselines == 0u);
    ASPECT_MOVE_CHECK(view.synced_levels[1] == 1u);

    /* Releasing the blocker immediately before the level tick lets reclaim
     * perform the actual net_slot_move before that tick's outbound drain. */
    fragments_before = view.sent_fragments;
    core_app_net_transport_identity_close_for_test(f.transport, blocker_key, true);
    ring_client_close(&blocker);
    ring_aspect_tick(&f, 2u);
    ASPECT_MOVE_CHECK(ring_single_authenticated_slot(&f) == 0);
    ASPECT_MOVE_CHECK(core_app_net_transport_connection_for_test(f.transport, 0u, &moving));
    ASPECT_MOVE_CHECK(core_app_net_transport_connection_for_test(f.transport, 1u, &released));
    ASPECT_MOVE_CHECK(moving.key == moving_key);
    ASPECT_MOVE_CHECK(released.key == 0u);
    ASPECT_MOVE_CHECK(core_app_net_transport_aspect_for_test(f.transport, &view));
    printf("  aspect slot move fragments=%llu level_baselines=%llu source_level=%llu\n",
           (unsigned long long)(view.sent_fragments - fragments_before),
           (unsigned long long)view.level_baselines,
           (unsigned long long)view.synced_levels[1]);
    ASPECT_MOVE_CHECK(view.sent_fragments == fragments_before + 2u);
    ASPECT_MOVE_CHECK(view.level_baselines == 1u);
    ASPECT_MOVE_CHECK(view.synced_levels[0] == 2u);
    ASPECT_MOVE_CHECK(view.synced_levels[1] == 0u);
    ASPECT_MOVE_CHECK(view.csnp_levels[0] == 2u);
    ASPECT_MOVE_CHECK(view.csnp_levels[1] == 0u);

    ring_aspect_tick(&f, 2u);
    ASPECT_MOVE_CHECK(core_app_net_transport_aspect_for_test(f.transport, &view));
    ASPECT_MOVE_CHECK(view.sent_fragments == fragments_before + 2u);
    ASPECT_MOVE_CHECK(view.level_baselines == 1u);

    /* A different authenticated connection reuses the source slot at the same
     * level: it gets only its initial baseline, not a second level force. */
    ASPECT_MOVE_CHECK(ring_connect(&b, &f, k_ring_id_b, 0x50u) == 1);
    ASPECT_MOVE_CHECK(core_app_net_transport_connection_for_test(f.transport, 1u, &moving));
    ASPECT_MOVE_CHECK(moving.authenticated);
    fragments_before = view.sent_fragments;
    ring_aspect_tick(&f, 2u);
    ring_aspect_tick(&f, 2u);
    ASPECT_MOVE_CHECK(core_app_net_transport_aspect_for_test(f.transport, &view));
    ASPECT_MOVE_CHECK(view.sent_fragments == fragments_before + 2u);
    ASPECT_MOVE_CHECK(view.level_baselines == 1u);
    ASPECT_MOVE_CHECK(view.synced_levels[1] == 2u);
    ASPECT_MOVE_CHECK(view.csnp_levels[1] == 2u);

done:
    ring_client_close(&a2);
    ring_client_close(&b);
    ring_client_close(&blocker);
    ring_client_close(&a);
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(ok);
    ASSERT_TRUE(stopped);
#undef ASPECT_MOVE_CHECK
}

TEST(identity_directory_returns_a_reconnecting_device_to_its_slot) {
    RingFixture f;
    RingClient a;
    RingClient b;
    RingClient a2;
    RingClient b2;
    CoreAppNetWorldTestView view;
    const u64 id_a = ring_key_id_u64(k_ring_id_a);
    const u64 id_b = ring_key_id_u64(k_ring_id_b);
    int slot_a1 = -1;
    int slot_b1 = -1;
    int slot_a2 = -1;
    int slot_b2 = -1;
    bool written;
    bool started;
    bool stopped;
    ring_fixture_paths(&f, "core_app_identity_directory");
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&a2);
    ring_client_init(&b2);
    written = ring_write(f.ring, true, true);
    started = written && ring_world_prediction_start(&f);
    ASSERT_TRUE(started);
    /* B takes slot 0 first, so A's own slot is not the lowest free one:
     * without the directory a reconnect would move A to slot 0. */
    ASSERT_EQ(ring_connect(&b, &f, k_ring_id_b, 0x50u), 1);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_a1 = ring_world_slot_with_identity(&view, id_a);
    slot_b1 = ring_world_slot_with_identity(&view, id_b);
    ASSERT_TRUE(slot_a1 >= 0);
    ASSERT_TRUE(slot_b1 >= 0);
    ASSERT_TRUE(slot_a1 != slot_b1);
    /* both disconnect: the free-slot order now favours B's old slot, so a
     * plain reconnect would not put A back on its own slot */
    ring_client_close(&a);
    ring_client_close(&b);
    for (u32 i = 0u; i < 400u && ring_open_slots(&f) != 0u; ++i) ring_tick(&f);
    ASSERT_EQ(ring_open_slots(&f), 0u);
    ASSERT_EQ(ring_connect(&a2, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_a2 = ring_world_slot_with_identity(&view, id_a);
    ASSERT_EQ(slot_a2, slot_a1);
    ASSERT_EQ(ring_connect(&b2, &f, k_ring_id_b, 0x50u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_b2 = ring_world_slot_with_identity(&view, id_b);
    ASSERT_EQ(slot_b2, slot_b1);
    ASSERT_EQ(ring_world_slot_with_identity(&view, id_a), slot_a1);
    ring_client_close(&a2);
    ring_client_close(&b2);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(stopped);
}

/* A reclaim moves the client view with the slot: the connection keeps its
 * inbound map and owns its new slot, and the slot it left holds no grant. */
TEST(identity_directory_reclaim_moves_the_client_view_grant) {
    RingFixture f;
    RingClient a;
    RingClient b;
    RingClient a2;
    CoreAppNetWorldTestView view;
    CoreAppNetConnectionTestView moved;
    const u64 id_a = ring_key_id_u64(k_ring_id_a);
    const u64 id_b = ring_key_id_u64(k_ring_id_b);
    int slot_a1 = -1;
    int slot_b1 = -1;
    bool written;
    bool started;
    bool stopped;
    bool inbound_set = false;
    bool owns_home = false;
    bool owns_left = true;
    ring_fixture_paths(&f, "core_app_identity_client_view");
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&a2);
    f.config.world_client_view = true;
    written = ring_write(f.ring, true, true);
    started = written && ring_world_prediction_start(&f);
    ASSERT_TRUE(started);
    ASSERT_EQ(ring_connect(&b, &f, k_ring_id_b, 0x50u), 1);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_a1 = ring_world_slot_with_identity(&view, id_a);
    slot_b1 = ring_world_slot_with_identity(&view, id_b);
    ASSERT_TRUE(slot_a1 >= 0 && slot_b1 >= 0 && slot_a1 != slot_b1);
    ring_client_close(&a);
    ring_client_close(&b);
    for (u32 i = 0u; i < 400u && ring_open_slots(&f) != 0u; ++i) ring_tick(&f);
    ASSERT_EQ(ring_open_slots(&f), 0u);
    ASSERT_EQ(ring_connect(&a2, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    ASSERT_EQ(ring_world_slot_with_identity(&view, id_a), slot_a1);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a1, &moved));
    ASSERT_TRUE(moved.key != 0u && moved.world_open);
    inbound_set = core_app_net_transport_world_inbound_set_for_test(f.transport, moved.key,
                                                                    (u32)slot_a1, 19u, 0x4000u);
    owns_home = core_app_net_transport_world_owns_for_test(f.transport, (u32)slot_a1);
    owns_left = core_app_net_transport_world_owns_for_test(f.transport, (u32)slot_b1);
    ring_client_close(&a2);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(inbound_set);
    ASSERT_TRUE(owns_home);
    ASSERT_FALSE(owns_left);
    ASSERT_TRUE(stopped);
}


/* A, B and C on one keyring, psk bases 0x10, 0x50 and 0x90. */
static bool ring_write_three(const char *path) {
    char text[768];
    usize at = 0u;
    const u8 *ids[3] = {k_ring_id_a, k_ring_id_b, k_ring_id_c};
    const u8 bases[3] = {0x10u, 0x50u, 0x90u};
    text[0] = '\0';
    at += (usize)snprintf(text + at, sizeof(text) - at, "# core_app test keyring\n");
    for (u32 k = 0u; k < 3u; ++k) {
        u8 psk[32];
        ring_psk(psk, bases[k]);
        for (u32 i = 0u; i < 8u; ++i)
            at += (usize)snprintf(text + at, sizeof(text) - at, "%02x", ids[k][i]);
        text[at++] = ' ';
        for (u32 i = 0u; i < 32u; ++i)
            at += (usize)snprintf(text + at, sizeof(text) - at, "%02x", psk[i]);
        text[at++] = '\n';
        text[at] = '\0';
    }
    return ring_write_text(path, text);
}

/* A passes through B's old slot on the way back to its own: B's directory
 * entry must survive that, so B can still migrate home once it is free. */
TEST(identity_directory_survives_another_device_passing_through) {
    RingFixture f;
    RingClient a;
    RingClient b;
    RingClient c;
    RingClient a2;
    RingClient b2;
    CoreAppNetWorldTestView view;
    const u64 id_a = ring_key_id_u64(k_ring_id_a);
    const u64 id_b = ring_key_id_u64(k_ring_id_b);
    int slot_a1 = -1;
    int slot_b1 = -1;
    int slot_b2 = -1;
    int slot_b3 = -1;
    bool started;
    bool stopped;
    ring_fixture_paths(&f, "core_app_identity_passing");
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&c);
    ring_client_init(&a2);
    ring_client_init(&b2);
    ASSERT_TRUE(ring_write_three(f.ring));
    started = ring_world_prediction_start(&f);
    ASSERT_TRUE(started);
    ASSERT_EQ(ring_connect(&b, &f, k_ring_id_b, 0x50u), 1);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_b1 = ring_world_slot_with_identity(&view, id_b);
    slot_a1 = ring_world_slot_with_identity(&view, id_a);
    ASSERT_TRUE(slot_a1 >= 0 && slot_b1 >= 0 && slot_a1 != slot_b1);
    ring_client_close(&a);
    ring_client_close(&b);
    for (u32 i = 0u; i < 400u && ring_open_slots(&f) != 0u; ++i) ring_tick(&f);
    ASSERT_EQ(ring_open_slots(&f), 0u);
    /* A is assigned B's old slot, then moved to its own. */
    ASSERT_EQ(ring_connect(&a2, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    ASSERT_EQ(ring_world_slot_with_identity(&view, id_a), slot_a1);
    /* An unauthenticated connection occupies B's old slot, so B has to take
     * a third slot for now. Since it never authenticates, releasing it does
     * not overwrite the directory either. */
    ASSERT_TRUE(ring_client_open(&c, &f));
    ring_tick(&f);
    ASSERT_EQ(ring_connect(&b2, &f, k_ring_id_b, 0x50u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_b2 = ring_world_slot_with_identity(&view, id_b);
    ASSERT_TRUE(slot_b2 >= 0);
    ASSERT_TRUE(slot_b2 != slot_b1);
    /* once the unauthenticated connection leaves, B migrates back home */
    ring_client_close(&c);
    for (u32 i = 0u; i < 400u && slot_b3 != slot_b1; ++i) {
        ring_tick(&f);
        if (core_app_net_transport_world_for_test(f.transport, &view) && view.created) {
            slot_b3 = ring_world_slot_with_identity(&view, id_b);
        }
    }
    ASSERT_EQ(slot_b3, slot_b1);
    ring_client_close(&a2);
    ring_client_close(&b2);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(stopped);
}


TEST(interest_cull_fixed_objects_drops_distant_diagnostic_objects) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey key_a = 0x9b01u;
    CoreAppLevelUserIntent intents[CORE_APP_LEVEL_USERS_MAX];
    CoreAppLevelUserState state;
    int slot_a = -1;
    bool ready;
    memset(&fixture, 0, sizeof(fixture));
    fixture.config.prediction = true;
    fixture.config.level_users = true;
    fixture.config.level_user_interest_radius = 5u;
    fixture.config.interest_cull_fixed_objects = true;
    ready = world_fixture_start_with(&fixture, "core_app_interest_fixed.port", true, false) &&
            world_fixture_open(&fixture, key_a) && world_fixture_welcome(&fixture, key_a) &&
            core_app_net_transport_prediction_open_for_test(fixture.transport, key_a);
    ASSERT_TRUE(ready);
    slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
    ASSERT_TRUE(slot_a >= 0);
    ASSERT_EQ(fixture.hooks.level_user_intents(fixture.hooks.user, 1u, intents,
                                               CORE_APP_LEVEL_USERS_MAX), 1u);
    memset(&state, 0, sizeof(state));
    state.slot = (u32)slot_a;
    state.session = intents[0].session;
    state.x = 0.0f;
    state.z = 0.0f;
    state.flags = CORE_APP_LEVEL_USER_LIVE | CORE_APP_LEVEL_USER_GROUNDED;
    fixture.hooks.level_user_states(fixture.hooks.user, 1u, 1u, &state, 1u);
    core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view) && view.created);
    {
        BreakWorldSnapshot *snapshot =
            break_world_snapshot_build(view.authoritative, view.schemas, fixture.tick + 1u);
        BreakWorldSnapshot *view_a =
            snapshot ? core_app_net_transport_world_prediction_view_for_test(fixture.transport,
                                                                            key_a, snapshot)
                     : NULL;
        const Entity near_object = {1u, 1u};
        const Entity far_object = {2u, 1u};
        ASSERT_NOT_NULL(view_a);
        /* (1.5, 3.25) is about 3.58 away, (-4, 6) about 7.21: radius 5 */
        ASSERT_TRUE(break_world_snapshot_has_entity(view_a, near_object));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_a, far_object));
        break_world_snapshot_release(view_a);
        break_world_snapshot_release(snapshot);
    }
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(interest_cull_fixed_objects_requires_a_physical_radius) {
    CoreAppNetTransportConfig config;
    memset(&config, 0, sizeof(config));
    config.interest_cull_fixed_objects = true;
    config.level_users = true;
    config.prediction = true;
    config.world_replication = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
}


TEST(prediction_interest_same_group_hides_slots_without_identity) {
    AspectTransportFixture fixture;
    CoreAppNetWorldTestView view;
    const BreakConnectionKey key_a = 0x9c01u;
    const BreakConnectionKey key_b = 0x9c02u;
    int slot_a = -1;
    int slot_b = -1;
    bool ready;
    memset(&fixture, 0, sizeof(fixture));
    fixture.config.prediction = true;
    fixture.config.prediction_interest_same_group = true;
    ready = world_fixture_start_with(&fixture, "core_app_interest_group.port", true, false) &&
            world_fixture_open(&fixture, key_a) &&
            break_net_reactor_enqueue_opened_for_test(fixture.reactor, key_b);
    if (ready) {
        world_fixture_tick(&fixture);
        ready = world_fixture_welcome(&fixture, key_a) &&
                world_fixture_welcome(&fixture, key_b) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key_a) &&
                core_app_net_transport_prediction_open_for_test(fixture.transport, key_b);
    }
    ASSERT_TRUE(ready);
    slot_a = core_app_net_transport_world_slot_for_test(fixture.transport, key_a);
    slot_b = core_app_net_transport_world_slot_for_test(fixture.transport, key_b);
    ASSERT_TRUE(slot_a >= 0 && slot_b >= 0);
    core_app_net_transport_world_prediction_sync_for_test(fixture.transport);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &view) && view.created);
    {
        BreakWorldSnapshot *snapshot =
            break_world_snapshot_build(view.authoritative, view.schemas, fixture.tick + 1u);
        BreakWorldSnapshot *view_a =
            snapshot ? core_app_net_transport_world_prediction_view_for_test(fixture.transport,
                                                                            key_a, snapshot)
                     : NULL;
        ASSERT_NOT_NULL(view_a);
        /* authenticate_for_test sets no key_id, so neither slot has an identity
         * and nothing is shared. Under a real psk-env every device authenticates
         * with the same key_id and so lands in one group. */
        ASSERT_TRUE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slot_a]));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slot_b]));
        break_world_snapshot_release(view_a);
        break_world_snapshot_release(snapshot);
    }
    ASSERT_TRUE(transport_fixture_destroy(&fixture));
    aspect_fixture_dispose(&fixture);
}

TEST(prediction_interest_same_group_requires_identity_and_no_anonymous_mode) {
    CoreAppNetTransportConfig config;
    memset(&config, 0, sizeof(config));
    config.prediction_interest_same_group = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.world_replication = true;
    config.prediction = true;
    config.prediction_anonymous = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
}


TEST(prediction_interest_same_group_refuses_the_legacy_publish) {
    CoreAppNetTransportConfig config;
    CoreAppNetTransport *legacy;
    CoreAppNetTransport *reliable_legacy;
    CoreAppNetTransport *runtime;
    world_interest_refusal_config(&config);
    config.prediction_interest_same_group = true;
    config.world_use_legacy_publish = true;
    legacy = core_app_net_transport_create(&config);
    config.world_reliable_publish = true;
    reliable_legacy = core_app_net_transport_create(&config);
    config.world_use_legacy_publish = false;
    runtime = core_app_net_transport_create(&config);
    core_app_net_transport_free(legacy);
    core_app_net_transport_free(reliable_legacy);
    core_app_net_transport_free(runtime);
    ASSERT_TRUE(legacy == NULL);
    ASSERT_TRUE(reliable_legacy == NULL);
    ASSERT_NOT_NULL(runtime);
}


/* A and B share the first four bytes (the low u32) of their key_id, C does
 * not. */
TEST(prediction_interest_same_group_shares_only_within_the_group) {
    static const u8 other_group_id[8] = {'a', 'a', 'a', 'a', '0', '0', '0', 'c'};
    RingFixture f;
    RingClient a;
    RingClient b;
    RingClient c;
    CoreAppNetWorldTestView view;
    const u64 id_a = ring_key_id_u64(k_ring_id_a);
    const u64 id_b = ring_key_id_u64(k_ring_id_b);
    const u64 id_c = ring_key_id_u64(other_group_id);
    u64 key_a = 0u;
    u64 key_c = 0u;
    int slot_a = -1;
    int slot_b = -1;
    int slot_c = -1;
    bool started;
    bool stopped;
    ring_fixture_paths(&f, "core_app_interest_same_group");
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&c);
    ASSERT_TRUE(ring_write(f.ring, true, true) &&
                ring_append_key(f.ring, other_group_id, 0x90u));
    f.config.prediction_interest_same_group = true;
    started = ring_world_prediction_start(&f);
    ASSERT_TRUE(started);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ASSERT_EQ(ring_connect(&b, &f, k_ring_id_b, 0x50u), 1);
    ASSERT_EQ(ring_connect(&c, &f, other_group_id, 0x90u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_a = ring_world_slot_with_identity(&view, id_a);
    slot_b = ring_world_slot_with_identity(&view, id_b);
    slot_c = ring_world_slot_with_identity(&view, id_c);
    ASSERT_TRUE(slot_a >= 0 && slot_b >= 0 && slot_c >= 0);
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        CoreAppNetConnectionTestView connection;
        if (!core_app_net_transport_connection_for_test(f.transport, i, &connection)) continue;
        if ((int)i == slot_a) key_a = connection.key;
        if ((int)i == slot_c) key_c = connection.key;
    }
    {
        BreakWorldSnapshot *snapshot =
            break_world_snapshot_build(view.authoritative, view.schemas, f.tick + 1u);
        BreakWorldSnapshot *view_a =
            snapshot ? core_app_net_transport_world_prediction_view_for_test(f.transport, key_a,
                                                                            snapshot)
                     : NULL;
        BreakWorldSnapshot *view_c =
            snapshot ? core_app_net_transport_world_prediction_view_for_test(f.transport, key_c,
                                                                            snapshot)
                     : NULL;
        ASSERT_NOT_NULL(view_a);
        ASSERT_NOT_NULL(view_c);
        ASSERT_TRUE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slot_a]));
        ASSERT_TRUE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slot_b]));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slot_c]));
        ASSERT_TRUE(break_world_snapshot_has_entity(view_c, view.prediction_slots[slot_c]));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_c, view.prediction_slots[slot_a]));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_c, view.prediction_slots[slot_b]));
        break_world_snapshot_release(view_a);
        break_world_snapshot_release(view_c);
        break_world_snapshot_release(snapshot);
    }
    ring_client_close(&a);
    ring_client_close(&b);
    ring_client_close(&c);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(stopped);
}


TEST(identity_directory_save_commit_failure_is_visible) {
    RingFixture f;
    char directory[256];
    struct stat status;
    u32 early;
    u32 failed;
    bool started;
    bool stopped;
    bool target_unchanged;
    test_tmp(directory, sizeof(directory), "core_app_identity_commit_target");
    (void)remove(directory);
    (void)rmdir(directory);
    ring_fixture_paths(&f, "core_app_identity_commit_failure");
    f.config.identity_directory_file = directory;
    ASSERT_TRUE(ring_write(f.ring, true, false));
    started = ring_fixture_start(&f);
    ASSERT_TRUE(started);
    ASSERT_EQ(mkdir(directory, 0700), 0);
    for (u32 i = 0u; i < 59u; ++i) ring_tick(&f);
    early = ring_trace_count(f.trace, "event=identity_directory_save");
    ring_tick(&f);
    failed = ring_trace_count(
        f.trace, "event=identity_directory_save result=failed stage=commit\n");
    target_unchanged = stat(directory, &status) == 0 && S_ISDIR(status.st_mode);
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_EQ(rmdir(directory), 0);
    ASSERT_EQ(early, 0u);
    ASSERT_EQ(failed, 1u);
    ASSERT_TRUE(target_unchanged);
    ASSERT_TRUE(stopped);
}


TEST(identity_directory_open_error_is_not_first_run) {
    RingFixture f;
    char blocker[256];
    char directory[320];
    BreakRuntimeError started;
    u32 rejected;
    bool stopped;
    test_tmp(blocker, sizeof(blocker), "core_app_identity_not_a_directory");
    snprintf(directory, sizeof(directory), "%s/entries", blocker);
    ASSERT_TRUE(ring_write_text(blocker, "regular file\n"));
    ring_fixture_paths(&f, "core_app_identity_open_error");
    f.config.identity_directory_file = directory;
    ASSERT_TRUE(ring_write(f.ring, true, false));
    f.trace = test_tmpfile();
    f.transport = f.trace ? core_app_net_transport_create(&f.config) : NULL;
    ASSERT_NOT_NULL(f.transport);
    core_app_net_transport_hooks(f.transport, &f.hooks);
    started = f.hooks.start(f.hooks.user, f.trace);
    f.started = started == BREAK_RUNTIME_OK;
    rejected = ring_trace_count(f.trace,
                                "event=network result=rejected stage=identity_directory\n");
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    (void)remove(blocker);
    ASSERT_EQ(started, BREAK_RUNTIME_FAILED);
    ASSERT_EQ(rejected, 1u);
    ASSERT_TRUE(stopped);
}


TEST(identity_directory_rejects_malformed_files_and_recovers) {
    static const char *const bad_files[] = {
        "# core_app identity directory 1\n"
        "0 6465766963653061\ngarbage\n",
        "# core_app identity directory 1\n"
        "0 646576696365306g\n",
        "# core_app identity directory 1\n"
        "0 6465766963653061 extra\n",
        "# core_app identity directory 1\n"
        "0 6465766963653061\n0 6465766963653062\n",
        "# core_app identity directory 1 trailing\n",
        "# core_app identity directory 1\n"
        "0 6465766963653061xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
        "xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx"
    };
    RingFixture f;
    char directory[256];
    bool written;
    bool all_rejected = true;
    bool stopped;
    BreakRuntimeError missing = BREAK_RUNTIME_INVALID;
    test_tmp(directory, sizeof(directory), "core_app_identity_bad_file");
    (void)remove(directory);
    ring_fixture_paths(&f, "core_app_identity_bad");
    f.config.identity_directory_file = directory;
    written = ring_write(f.ring, true, false);
    f.trace = test_tmpfile();
    f.transport = f.trace ? core_app_net_transport_create(&f.config) : NULL;
    ASSERT_TRUE(written);
    ASSERT_NOT_NULL(f.transport);
    core_app_net_transport_hooks(f.transport, &f.hooks);
    for (usize i = 0u; i < sizeof(bad_files) / sizeof(bad_files[0]); ++i) {
        BreakRuntimeError result;
        ASSERT_TRUE(ring_write_text(directory, bad_files[i]));
        result = f.hooks.start(f.hooks.user, f.trace);
        if (result != BREAK_RUNTIME_FAILED) all_rejected = false;
        if (result == BREAK_RUNTIME_OK) {
            f.started = true;
            break;
        }
    }
    if (!f.started && all_rejected) {
        (void)remove(directory);
        missing = f.hooks.start(f.hooks.user, f.trace);
        if (missing == BREAK_RUNTIME_OK) f.started = true;
    }
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    (void)remove(directory);
    ASSERT_TRUE(all_rejected);
    ASSERT_EQ(missing, BREAK_RUNTIME_OK);
    ASSERT_TRUE(stopped);
}


TEST(identity_directory_persists_across_a_restart) {
    RingFixture f;
    RingClient a;
    RingClient b;
    RingClient a2;
    RingClient b2;
    CoreAppNetWorldTestView view;
    const u64 id_a = ring_key_id_u64(k_ring_id_a);
    const u64 id_b = ring_key_id_u64(k_ring_id_b);
    char directory[256];
    int slot_a1 = -1;
    int slot_b1 = -1;
    int slot_a2 = -1;
    int slot_b2 = -1;
    bool started;
    bool stopped;
    bool has_a = false;
    bool has_b = false;
    test_tmp(directory, sizeof(directory), "core_app_identity_directory_file");
    (void)remove(directory);
    ring_fixture_paths(&f, "core_app_identity_persist");
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&a2);
    ring_client_init(&b2);
    f.config.identity_directory_file = directory;
    ASSERT_TRUE(ring_write(f.ring, true, true));
    started = ring_world_prediction_start(&f);
    ASSERT_TRUE(started);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ASSERT_EQ(ring_connect(&b, &f, k_ring_id_b, 0x50u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_a1 = ring_world_slot_with_identity(&view, id_a);
    slot_b1 = ring_world_slot_with_identity(&view, id_b);
    ASSERT_TRUE(slot_a1 >= 0 && slot_b1 >= 0 && slot_a1 != slot_b1);
    for (u32 i = 0u; i < 60u; ++i) ring_tick(&f);
    {
        FILE *file = fopen(directory, "rb");
        char line[128];
        char want_a[64];
        char want_b[64];
        snprintf(want_a, sizeof(want_a), "%d ", slot_a1);
        snprintf(want_b, sizeof(want_b), "%d ", slot_b1);
        ASSERT_NOT_NULL(file);
        while (fgets(line, (int)sizeof(line), file)) {
            char hex[17];
            u32 slot = 0u;
            if (sscanf(line, "%u %16s", &slot, hex) != 2) continue;
            if (strcmp(hex, "6465766963653061") == 0 && slot == (u32)slot_a1) has_a = true;
            if (strcmp(hex, "6465766963653062") == 0 && slot == (u32)slot_b1) has_b = true;
        }
        fclose(file);
    }
    ASSERT_TRUE(has_a);
    ASSERT_TRUE(has_b);
    /* a full restart: the directory is read back from disk */
    ring_client_close(&a);
    ring_client_close(&b);
    stopped = ring_world_prediction_stop(&f);
    ASSERT_TRUE(stopped);
    core_app_net_transport_free(f.transport);
    f.transport = NULL;
    started = ring_world_prediction_start(&f);
    ASSERT_TRUE(started);
    /* B connects first this time, so lowest-free assignment alone would give
     * B A's old slot: only the loaded directory puts both back. */
    ASSERT_EQ(ring_connect(&b2, &f, k_ring_id_b, 0x50u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    ASSERT_EQ(ring_world_slot_with_identity(&view, id_b), slot_b1);
    ASSERT_EQ(ring_connect(&a2, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_a2 = ring_world_slot_with_identity(&view, id_a);
    slot_b2 = ring_world_slot_with_identity(&view, id_b);
    ASSERT_EQ(slot_a2, slot_a1);
    ASSERT_EQ(slot_b2, slot_b1);
    ring_client_close(&a2);
    ring_client_close(&b2);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(stopped);
    (void)remove(directory);
}

TEST(shared_identity_requires_keyring_and_rejects_local_directory) {
    CoreAppNetTransportConfig config;
    CoreAppNetTransport *transport;
    memset(&config, 0, sizeof(config));
    config.bind = "127.0.0.1:0";
    config.tls_cert = "c.pem";
    config.tls_key = "k.pem";
    config.port_file = "port.txt";
    config.psk_env = k_psk_env;
    config.identity_directory_shared_file = "shared.dir";
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.psk_env = NULL;
    config.keyring_file = "ring.txt";
    config.identity_directory_file = "local.dir";
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.identity_directory_file = NULL;
    transport = core_app_net_transport_create(&config);
    ASSERT_NOT_NULL(transport);
    core_app_net_transport_free(transport);
}

TEST(shared_identity_reconnect_uses_recorded_slot_after_restart) {
    RingFixture f;
    RingClient a;
    RingClient b;
    RingClient a2;
    CoreAppNetConnectionTestView view;
    char shared[256];
    char lock[320];
    u8 psk[32];
    u64 key_a2;
    bool stopped;
    test_tmp(shared, sizeof(shared), "core_app_shared_identity_restart");
    snprintf(lock, sizeof(lock), "%s.lock", shared);
    (void)remove(shared);
    (void)remove(lock);
    ring_fixture_paths(&f, "core_app_shared_identity_restart");
    f.config.identity_directory_shared_file = shared;
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&a2);
    ASSERT_TRUE(ring_write(f.ring, true, true));
    ASSERT_TRUE(ring_fixture_start(&f));
    ASSERT_EQ(ring_connect(&b, &f, k_ring_id_b, 0x50u), 1);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, 0u, &view));
    ASSERT_TRUE(view.key != 0u && view.authenticated);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, 1u, &view));
    ASSERT_TRUE(view.key != 0u && view.authenticated);
    ASSERT_TRUE(file_exists(shared));
    ring_client_close(&a);
    ring_client_close(&b);
    for (u32 i = 0u; i < 400u && ring_open_slots(&f) != 0u; ++i) ring_tick(&f);
    ASSERT_EQ(ring_open_slots(&f), 0u);
    stopped = ring_fixture_stop(&f);
    ASSERT_TRUE(stopped);
    ASSERT_TRUE(ring_fixture_restart(&f));

    ASSERT_TRUE(ring_client_open(&a2, &f));
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, 0u, &view));
    key_a2 = view.key;
    ASSERT_TRUE(key_a2 != 0u);
    ASSERT_FALSE(view.authenticated);
    ASSERT_EQ(core_app_net_transport_world_slot_for_test(f.transport, key_a2), 0);
    ring_psk(psk, 0x10u);
    ASSERT_TRUE(ring_client_auth(&a2, k_ring_id_a, psk));
    ASSERT_EQ(ring_client_wait_welcome(&a2, 5000u), 1);
    ASSERT_EQ(core_app_net_transport_world_slot_for_test(f.transport, key_a2), 1);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, 1u, &view));
    ASSERT_TRUE(view.key == key_a2 && view.authenticated);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, 0u, &view));
    ASSERT_EQ(view.key, 0u);
    ring_client_close(&a2);
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    (void)remove(shared);
    (void)remove(lock);
    ASSERT_TRUE(stopped);
}

TEST(shared_identity_reclaim_waits_for_pending_close) {
    RingFixture f;
    RingClient a;
    RingClient a2;
    AspectTransportFixture world_seam;
    CoreAppNetWorldTestView world;
    CoreAppNetConnectionTestView old_before;
    CoreAppNetConnectionTestView old_pending;
    CoreAppNetConnectionTestView old_after;
    CoreAppNetConnectionTestView new_after;
    World *pending_diagnostic = NULL;
    const u64 pending_key = UINT64_C(0x70000010a);
    const u64 control_key = UINT64_C(0x70000010b);
    char shared[256];
    char lock[320];
    u64 key_a = 0u;
    u64 key_a2 = 0u;
    int slot_a = -1;
    int slot_a2 = -1;
    int reclaimed_slot = -1;
    bool started;
    bool control_pending;
    bool close_pending = false;
    bool authenticated = false;
    bool reclaim_deferred = false;
    bool stopped;
    test_tmp(shared, sizeof(shared), "core_app_shared_identity_pending_close");
    snprintf(lock, sizeof(lock), "%s.lock", shared);
    (void)remove(shared);
    (void)remove(lock);
    ring_fixture_paths(&f, "core_app_shared_identity_pending_close");
    f.config.identity_directory_shared_file = shared;
    ring_client_init(&a);
    ring_client_init(&a2);
    ASSERT_TRUE(ring_write(f.ring, true, false));
    started = ring_world_prediction_start(&f);
    ASSERT_TRUE(started);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &world) && world.created);
    slot_a = ring_world_slot_with_identity(&world, ring_key_id_u64(k_ring_id_a));
    ASSERT_TRUE(slot_a >= 0);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a, &old_before));
    key_a = old_before.key;

    ASSERT_TRUE(ring_client_open(&a2, &f));
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        CoreAppNetConnectionTestView candidate;
        ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, i, &candidate));
        if (candidate.key != 0u && candidate.key != key_a) {
            slot_a2 = (int)i;
            key_a2 = candidate.key;
            break;
        }
    }
    ASSERT_TRUE(slot_a2 >= 0 && key_a2 != 0u);

    ring_client_close(&a);
    for (u32 i = 0u; i < 100u; ++i) {
        ring_tick(&f);
        ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a,
                                                               &old_pending));
        if (old_pending.key == 0u && !old_pending.world_open &&
            old_pending.world_transition_kind == 0u &&
            old_pending.world_diagnostic == NULL) {
            break;
        }
    }
    ASSERT_TRUE(old_pending.key == 0u && !old_pending.world_open &&
                old_pending.world_transition_kind == 0u &&
                old_pending.world_diagnostic == NULL);
    ASSERT_TRUE(core_app_net_transport_world_open_for_test(f.transport, pending_key));
    ASSERT_EQ(core_app_net_transport_world_slot_for_test(f.transport, pending_key), slot_a);
    ASSERT_TRUE(core_app_net_transport_world_open_for_test(f.transport, control_key));
    memset(&world_seam, 0, sizeof(world_seam));
    world_seam.transport = f.transport;
    world_seam.reactor = core_app_net_transport_reactor_for_test(f.transport);
    world_clear_outbound(&world_seam);
    control_pending = world_make_control_pending(&world_seam, control_key, 92u);
    ASSERT_TRUE(control_pending);
    core_app_net_transport_world_disconnect_for_test(f.transport, pending_key);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a,
                                                           &old_pending));
    pending_diagnostic = old_pending.world_diagnostic;
    close_pending = old_pending.key == 0u &&
                    (old_pending.world_open || old_pending.world_transition_kind != 0u) &&
                    pending_diagnostic != NULL;
    ASSERT_TRUE(close_pending);

    {
        u8 psk[32];
        ring_psk(psk, 0x10u);
        ASSERT_TRUE(ring_client_auth(&a2, k_ring_id_a, psk));
    }
    core_app_net_transport_pump_for_test(f.transport);
    reclaimed_slot = core_app_net_transport_world_slot_for_test(f.transport, key_a2);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a, &old_after));
    ASSERT_TRUE(reclaimed_slot >= 0);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)reclaimed_slot,
                                                           &new_after));
    authenticated = new_after.authenticated;
    reclaim_deferred = reclaimed_slot == slot_a2 && old_after.key == 0u &&
                       old_after.world_diagnostic == pending_diagnostic &&
                       (old_after.world_open || old_after.world_transition_kind != 0u);

    world_clear_outbound(&world_seam);
    core_app_net_transport_world_drain_for_test(f.transport, 21u);
    core_app_net_transport_world_drain_for_test(f.transport, 22u);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a, &old_after));
    const bool close_finished = old_after.key == 0u && !old_after.world_open &&
                                old_after.world_transition_kind == 0u &&
                                old_after.world_transition_key == 0u &&
                                !old_after.world_admission_pending &&
                                old_after.world_diagnostic == NULL &&
                                old_after.world_pending_diagnostic == NULL;
    core_app_net_transport_pump_for_test(f.transport);
    reclaimed_slot = core_app_net_transport_world_slot_for_test(f.transport, key_a2);
    ASSERT_EQ(reclaimed_slot, slot_a);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a, &new_after));
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a2,
                                                           &old_pending));
    const bool reclaim_finished = new_after.key == key_a2 && new_after.authenticated &&
                                  new_after.world_open && new_after.world_diagnostic != NULL &&
                                  new_after.world_diagnostic != pending_diagnostic &&
                                  old_pending.key == 0u && old_pending.world_diagnostic == NULL &&
                                  old_pending.world_pending_diagnostic == NULL;
    ring_client_close(&a2);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    (void)remove(shared);
    (void)remove(lock);
    ASSERT_TRUE(authenticated);
    ASSERT_TRUE(reclaim_deferred);
    ASSERT_TRUE(close_finished);
    ASSERT_TRUE(reclaim_finished);
    ASSERT_TRUE(stopped);
}

TEST(shared_identity_default_off_preserves_local_directory_behavior) {
    RingFixture f;
    RingClient a;
    RingClient b;
    RingClient a2;
    CoreAppNetConnectionTestView view;
    char directory[256];
    char lock[320];
    char text[1024];
    usize size;
    FILE *file;
    u8 psk[32];
    u64 key_a2;
    bool stopped;
    test_tmp(directory, sizeof(directory), "core_app_shared_identity_default_off");
    snprintf(lock, sizeof(lock), "%s.lock", directory);
    (void)remove(directory);
    (void)remove(lock);
    ring_fixture_paths(&f, "core_app_shared_identity_default_off");
    f.config.identity_directory_file = directory;
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&a2);
    ASSERT_TRUE(ring_write(f.ring, true, true));
    ASSERT_TRUE(ring_fixture_start(&f));
    ASSERT_EQ(ring_connect(&b, &f, k_ring_id_b, 0x50u), 1);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    for (u32 i = 0u; i < 60u; ++i) ring_tick(&f);
    file = fopen(directory, "rb");
    ASSERT_NOT_NULL(file);
    size = fread(text, 1u, sizeof(text) - 1u, file);
    ASSERT_EQ(fclose(file), 0);
    text[size] = '\0';
    ASSERT_STR_EQ(text, "# core_app identity directory 1\n"
                        "0 6465766963653062\n"
                        "1 6465766963653061\n");
    ASSERT_EQ(ring_trace_count(f.trace,
                               "event=identity_directory_save result=saved stage=commit\n"), 1u);
    ASSERT_EQ(ring_trace_count(f.trace, "identity_directory_shared"), 0u);
    ASSERT_FALSE(file_exists(lock));
    ring_client_close(&a);
    ring_client_close(&b);
    for (u32 i = 0u; i < 400u && ring_open_slots(&f) != 0u; ++i) ring_tick(&f);
    ASSERT_EQ(ring_open_slots(&f), 0u);

    ASSERT_TRUE(ring_client_open(&a2, &f));
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, 0u, &view));
    key_a2 = view.key;
    ASSERT_TRUE(key_a2 != 0u);
    ASSERT_EQ(core_app_net_transport_world_slot_for_test(f.transport, key_a2), 0);
    ring_psk(psk, 0x10u);
    ASSERT_TRUE(ring_client_auth(&a2, k_ring_id_a, psk));
    ASSERT_EQ(ring_client_wait_welcome(&a2, 5000u), 1);
    ASSERT_EQ(core_app_net_transport_world_slot_for_test(f.transport, key_a2), 1);
    ring_client_close(&a2);
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    (void)remove(directory);
    (void)remove(lock);
    ASSERT_TRUE(stopped);
}

static bool ring_shared_write_empty(const char *path) {
    return ring_write_text(path, "# core_app shared identity directory 1\n");
}

static bool ring_shared_write_a(const char *path, u32 slot) {
    char text[128];
    int size = snprintf(text, sizeof(text),
                        "# core_app shared identity directory 1\n"
                        "6465766963653061 %u\n", slot);
    return size > 0 && (usize)size < sizeof(text) && ring_write_text(path, text);
}

TEST(shared_identity_busy_retry_is_cadenced_and_recovers) {
    RingFixture f;
    RingClient a;
    char shared[256];
    char lock_path[320];
    int lock_fd = -1;
    int authenticated = 0;
    u32 busy_trace = 0u;
    u32 saved_trace = 0u;
    bool lock_held = false;
    bool aligned = false;
    bool retried_early = false;
    bool saved = false;
    bool stopped;
    test_tmp(shared, sizeof(shared), "core_app_shared_identity_busy_cadence");
    snprintf(lock_path, sizeof(lock_path), "%s.lock", shared);
    (void)remove(shared);
    (void)remove(lock_path);
    ring_fixture_paths(&f, "core_app_shared_identity_busy_cadence");
    f.config.identity_directory_shared_file = shared;
    ring_client_init(&a);
    if (ring_write(f.ring, true, false) && ring_shared_write_empty(shared) &&
        ring_fixture_start(&f)) {
        lock_fd = open(lock_path, O_RDWR | O_CREAT, 0600);
        lock_held = lock_fd >= 0 && flock(lock_fd, LOCK_EX) == 0;
    }
    if (lock_held) authenticated = ring_connect(&a, &f, k_ring_id_a, 0x10u);
    if (authenticated == 1) {
        busy_trace = ring_trace_count(
            f.trace, "event=identity_directory_shared result=busy stage=lock operation=register");
        for (u32 i = 0u; i < 120u; ++i) {
            if (ring_trace_count(
                    f.trace,
                    "event=identity_directory_shared result=busy stage=lock operation=refresh") != 0u) {
                aligned = true;
                break;
            }
            ring_tick(&f);
        }
    }
    if (lock_fd >= 0) {
        if (lock_held && flock(lock_fd, LOCK_UN) != 0) lock_held = false;
        if (close(lock_fd) == 0) lock_held = false;
        lock_fd = -1;
    }
    if (aligned) {
        for (u32 i = 0u; i < 59u; ++i) {
            ring_tick(&f);
            if (ring_file_contains(shared, "6465766963653061 0\n")) retried_early = true;
        }
        ring_tick(&f);
        saved = ring_file_contains(shared, "6465766963653061 0\n");
        saved_trace = ring_trace_count(
            f.trace, "event=identity_directory_shared result=saved stage=none operation=register");
    }
    ring_client_close(&a);
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    (void)remove(shared);
    (void)remove(lock_path);
    ASSERT_EQ(authenticated, 1);
    ASSERT_EQ(busy_trace, 1u);
    ASSERT_TRUE(aligned);
    ASSERT_FALSE(retried_early);
    ASSERT_TRUE(saved);
    ASSERT_EQ(saved_trace, 1u);
    ASSERT_TRUE(stopped);
}

void core_app_net_transport_identity_shared_fault_for_test(CoreAppNetTransport *transport,
                                                            u32 fault_mask);

TEST(shared_identity_first_use_busy_recovers_after_lock_release) {
    RingFixture f;
    RingClient a;
    char shared[256];
    char lock_path[320];
    int lock_fd = -1;
    int authenticated = 0;
    u32 busy_trace = 0u;
    u32 saved_trace = 0u;
    bool lock_held = false;
    bool aligned = false;
    bool missing_after_busy = false;
    bool retried_early = false;
    bool saved = false;
    bool stopped;
    test_tmp(shared, sizeof(shared), "core_app_shared_identity_first_busy");
    snprintf(lock_path, sizeof(lock_path), "%s.lock", shared);
    (void)remove(shared);
    (void)remove(lock_path);
    ring_fixture_paths(&f, "core_app_shared_identity_first_busy");
    f.config.identity_directory_shared_file = shared;
    ring_client_init(&a);
    if (ring_write(f.ring, true, false) && ring_fixture_start(&f)) {
        lock_fd = open(lock_path, O_RDWR | O_CREAT, 0600);
        lock_held = lock_fd >= 0 && flock(lock_fd, LOCK_EX) == 0;
    }
    if (lock_held) authenticated = ring_connect(&a, &f, k_ring_id_a, 0x10u);
    if (authenticated == 1) {
        busy_trace = ring_trace_count(
            f.trace, "event=identity_directory_shared result=busy stage=lock operation=register");
        missing_after_busy = !file_exists(shared);
        for (u32 i = 0u; i < 120u; ++i) {
            if (ring_trace_count(
                    f.trace,
                    "event=identity_directory_shared result=busy stage=lock operation=refresh") != 0u) {
                aligned = true;
                break;
            }
            ring_tick(&f);
        }
    }
    if (lock_fd >= 0) {
        if (lock_held && flock(lock_fd, LOCK_UN) != 0) lock_held = false;
        if (close(lock_fd) == 0) lock_held = false;
        lock_fd = -1;
    }
    if (aligned) {
        for (u32 i = 0u; i < 59u; ++i) {
            ring_tick(&f);
            if (file_exists(shared)) retried_early = true;
        }
        ring_tick(&f);
        saved = ring_file_contains(shared, "6465766963653061 0\n");
        saved_trace = ring_trace_count(
            f.trace, "event=identity_directory_shared result=saved stage=none operation=register");
    }
    ring_client_close(&a);
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    (void)remove(shared);
    (void)remove(lock_path);
    ASSERT_EQ(authenticated, 1);
    ASSERT_EQ(busy_trace, 1u);
    ASSERT_TRUE(missing_after_busy);
    ASSERT_TRUE(aligned);
    ASSERT_FALSE(retried_early);
    ASSERT_TRUE(saved);
    ASSERT_EQ(saved_trace, 1u);
    ASSERT_TRUE(stopped);
}

TEST(shared_identity_first_use_write_fault_recovers) {
    RingFixture f;
    RingClient a;
    char shared[256];
    char lock_path[320];
    int authenticated = 0;
    u32 failed_write = 0u;
    u32 saved_trace = 0u;
    u32 until_due = 0u;
    bool missing_after_failure = false;
    bool retried_early = false;
    bool saved = false;
    bool stopped;
    test_tmp(shared, sizeof(shared), "core_app_shared_identity_first_write");
    snprintf(lock_path, sizeof(lock_path), "%s.lock", shared);
    (void)remove(shared);
    (void)remove(lock_path);
    ring_fixture_paths(&f, "core_app_shared_identity_first_write");
    f.config.identity_directory_shared_file = shared;
    ring_client_init(&a);
    if (ring_write(f.ring, true, false) && ring_fixture_start(&f)) {
        core_app_net_transport_identity_shared_fault_for_test(f.transport, 1u << 4);
        authenticated = ring_connect(&a, &f, k_ring_id_a, 0x10u);
    }
    if (authenticated == 1) {
        failed_write = ring_trace_count(
            f.trace, "event=identity_directory_shared result=failed stage=write operation=register");
        missing_after_failure = !file_exists(shared);
        until_due = 60u - f.tick % 60u;
    }
    core_app_net_transport_identity_shared_fault_for_test(f.transport, 0u);
    if (until_due != 0u) {
        for (u32 i = 0u; i + 1u < until_due; ++i) {
            ring_tick(&f);
            if (file_exists(shared)) retried_early = true;
        }
        ring_tick(&f);
        saved = ring_file_contains(shared, "6465766963653061 0\n");
        saved_trace = ring_trace_count(
            f.trace, "event=identity_directory_shared result=saved stage=none operation=register");
        saved_trace += ring_trace_count(
            f.trace, "event=identity_directory_shared result=recovered stage=none"
                     " operation=register outcome=saved");
    }
    ring_client_close(&a);
    stopped = ring_fixture_stop(&f);
    ring_fixture_dispose(&f);
    (void)remove(shared);
    (void)remove(lock_path);
    ASSERT_EQ(authenticated, 1);
    ASSERT_EQ(failed_write, 1u);
    ASSERT_TRUE(missing_after_failure);
    ASSERT_FALSE(retried_early);
    ASSERT_TRUE(saved);
    ASSERT_EQ(saved_trace, 1u);
    ASSERT_TRUE(stopped);
}

TEST(shared_identity_conflict_does_not_replace_last_good) {
    RingFixture f;
    RingClient a;
    RingClient a2;
    char shared[256];
    char lock_path[320];
    int first_slot = -1;
    int second_slot = -1;
    int authenticated = 0;
    int reauthenticated = 0;
    u32 conflict_trace = 0u;
    u32 recovered_trace = 0u;
    bool conflict_seen = false;
    bool conflict_file_preserved = false;
    bool resolved = false;
    bool stopped;
    test_tmp(shared, sizeof(shared), "core_app_shared_identity_conflict_transport");
    snprintf(lock_path, sizeof(lock_path), "%s.lock", shared);
    (void)remove(shared);
    (void)remove(lock_path);
    ring_fixture_paths(&f, "core_app_shared_identity_conflict_transport");
    f.config.identity_directory_shared_file = shared;
    ring_client_init(&a);
    ring_client_init(&a2);
    if (ring_write(f.ring, true, false) && ring_shared_write_a(shared, 2u) &&
        ring_fixture_start(&f)) {
        authenticated = ring_connect(&a, &f, k_ring_id_a, 0x10u);
    }
    if (authenticated == 1) {
        first_slot = ring_single_authenticated_slot(&f);
        ring_client_close(&a);
        for (u32 i = 0u; i < 400u && ring_open_slots(&f) != 0u; ++i) ring_tick(&f);
        if (ring_open_slots(&f) == 0u && ring_shared_write_a(shared, 1u)) {
            for (u32 i = 0u; i < 120u; ++i) {
                conflict_trace = ring_trace_count(
                    f.trace,
                    "event=identity_directory_shared result=conflict stage=parse operation=refresh");
                if (conflict_trace != 0u) {
                    conflict_seen = true;
                    break;
                }
                ring_tick(&f);
            }
        }
    }
    if (conflict_seen) {
        conflict_file_preserved = ring_file_contains(shared, "6465766963653061 1\n");
        reauthenticated = ring_connect(&a2, &f, k_ring_id_a, 0x10u);
        second_slot = ring_single_authenticated_slot(&f);
        if (ring_shared_write_a(shared, 2u)) {
            for (u32 i = 0u; i < 60u; ++i) {
                ring_tick(&f);
                recovered_trace = ring_trace_count(
                    f.trace,
                    "event=identity_directory_shared result=recovered stage=none operation=register"
                    " outcome=unchanged");
                resolved = recovered_trace != 0u;
                if (resolved) break;
            }
        }
    }
    ring_client_close(&a);
    ring_client_close(&a2);
    stopped = ring_fixture_stop(&f);
    {
        u64 conflicts = ring_identity_shared_stats_field(f.trace, "conflict");
        ring_fixture_dispose(&f);
        (void)remove(shared);
        (void)remove(lock_path);
        ASSERT_EQ(authenticated, 1);
        ASSERT_EQ(first_slot, 2);
        ASSERT_TRUE(conflict_seen);
        ASSERT_TRUE(conflict_file_preserved);
        ASSERT_EQ(reauthenticated, 1);
        ASSERT_EQ(second_slot, 2);
        ASSERT_EQ(recovered_trace, 1u);
        ASSERT_TRUE(resolved);
        ASSERT_TRUE(conflicts >= 1u && conflicts != UINT64_MAX);
        ASSERT_TRUE(stopped);
    }
}

TEST(shared_identity_trace_is_rate_limited_and_records_recovery) {
    RingFixture f;
    RingClient a;
    char live[256];
    char offline[256];
    char shared[320];
    char lock_path[360];
    int authenticated = 0;
    u32 failed_register = 0u;
    u32 failed_refresh = 0u;
    u32 sustained_register = 0u;
    u32 sustained_refresh = 0u;
    u32 recovered = 0u;
    u32 recovered_later = 0u;
    bool aligned = false;
    bool renamed = false;
    bool saved = false;
    bool stopped;
    test_tmp(live, sizeof(live), "core_app_shared_identity_trace_live");
    test_tmp(offline, sizeof(offline), "core_app_shared_identity_trace_offline");
    snprintf(shared, sizeof(shared), "%s/shared.identity", live);
    snprintf(lock_path, sizeof(lock_path), "%s.lock", shared);
    (void)remove(shared);
    (void)remove(lock_path);
    (void)TEST_RMDIR(live);
    (void)TEST_RMDIR(offline);
    ring_fixture_paths(&f, "core_app_shared_identity_trace_recovery");
    f.config.identity_directory_shared_file = shared;
    ring_client_init(&a);
    if (TEST_MKDIR(live) == 0 && ring_write(f.ring, true, false) &&
        ring_shared_write_empty(shared) && ring_fixture_start(&f)) {
        renamed = rename(live, offline) == 0;
    }
    if (renamed) authenticated = ring_connect(&a, &f, k_ring_id_a, 0x10u);
    if (authenticated == 1) {
        failed_register = ring_trace_count(
            f.trace, "event=identity_directory_shared result=failed stage=open operation=register");
        for (u32 i = 0u; i < 120u; ++i) {
            failed_refresh = ring_trace_count(
                f.trace,
                "event=identity_directory_shared result=failed stage=open operation=refresh");
            if (failed_refresh != 0u) {
                aligned = true;
                break;
            }
            ring_tick(&f);
        }
        for (u32 i = 0u; i < 120u; ++i) ring_tick(&f);
        sustained_register = ring_trace_count(
            f.trace, "event=identity_directory_shared result=failed stage=open operation=register");
        sustained_refresh = ring_trace_count(
            f.trace, "event=identity_directory_shared result=failed stage=open operation=refresh");
        if (rename(offline, live) == 0) renamed = false;
        for (u32 i = 0u; i < 60u; ++i) {
            ring_tick(&f);
            saved = ring_file_contains(shared, "6465766963653061 0\n");
            if (saved) break;
        }
        recovered = ring_trace_count(
            f.trace, "event=identity_directory_shared result=recovered stage=none operation=refresh");
        for (u32 i = 0u; i < 120u; ++i) ring_tick(&f);
        recovered_later = ring_trace_count(
            f.trace, "event=identity_directory_shared result=recovered stage=none operation=refresh");
    }
    ring_client_close(&a);
    stopped = ring_fixture_stop(&f);
    {
        u64 failed_count = ring_identity_shared_stats_field(f.trace, "failed");
        u64 saved_count = ring_identity_shared_stats_field(f.trace, "saved");
        u64 recovered_count = ring_identity_shared_stats_field(f.trace, "recovered");
        ring_fixture_dispose(&f);
        (void)remove(shared);
        (void)remove(lock_path);
        (void)TEST_RMDIR(live);
        (void)TEST_RMDIR(offline);
        ASSERT_EQ(authenticated, 1);
        ASSERT_EQ(failed_register, 1u);
        ASSERT_TRUE(aligned);
        ASSERT_EQ(sustained_register, 1u);
        ASSERT_EQ(sustained_refresh, 1u);
        ASSERT_TRUE(saved);
        ASSERT_EQ(recovered, 1u);
        ASSERT_EQ(recovered_later, 1u);
        ASSERT_TRUE(failed_count >= 3u && failed_count != UINT64_MAX);
        ASSERT_EQ(saved_count, 1u);
        ASSERT_EQ(recovered_count, 1u);
        ASSERT_TRUE(stopped);
    }
}

static bool ring_shared_write_full(const char *path) {
    FILE *file = fopen(path, "wb");
    bool ok = file != NULL;
    if (ok) ok = fprintf(file, "# core_app shared identity directory 1\n") > 0;
    for (u32 i = 1u; ok && i <= CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES; ++i) {
        ok = fprintf(file, "00000000%08x 0\n", i) == 19;
    }
    if (file && fclose(file) != 0) ok = false;
    return ok;
}

TEST(shared_identity_pending_outcomes_are_retried_or_cleared) {
    {
        RingFixture f;
        RingClient a;
        char shared[256];
        char lock_path[320];
        int authenticated = 0;
        int slot = -1;
        long size_before = -1;
        long size_after = -1;
        u32 overload_trace = 0u;
        bool has_a = true;
        bool stopped;
        test_tmp(shared, sizeof(shared), "core_app_shared_identity_overload_pending");
        snprintf(lock_path, sizeof(lock_path), "%s.lock", shared);
        (void)remove(shared);
        (void)remove(lock_path);
        ring_fixture_paths(&f, "core_app_shared_identity_overload_pending");
        f.config.identity_directory_shared_file = shared;
        ring_client_init(&a);
        if (ring_write(f.ring, true, false) && ring_shared_write_full(shared) &&
            ring_fixture_start(&f)) {
            size_before = ring_file_size(shared);
            authenticated = ring_connect(&a, &f, k_ring_id_a, 0x10u);
        }
        if (authenticated == 1) {
            slot = ring_single_authenticated_slot(&f);
            overload_trace = ring_trace_count(
                f.trace,
                "event=identity_directory_shared result=overload stage=write operation=register");
            for (u32 i = 0u; i < 120u; ++i) ring_tick(&f);
            size_after = ring_file_size(shared);
            has_a = ring_file_contains(shared, "6465766963653061");
        }
        ring_client_close(&a);
        stopped = ring_fixture_stop(&f);
        {
            u64 overload = ring_identity_shared_stats_field(f.trace, "overload");
            u64 recovered = ring_identity_shared_stats_field(f.trace, "recovered");
            ring_fixture_dispose(&f);
            (void)remove(shared);
            (void)remove(lock_path);
            ASSERT_EQ(authenticated, 1);
            ASSERT_EQ(slot, 0);
            ASSERT_EQ(overload_trace, 1u);
            ASSERT_EQ(size_before, 19495);
            ASSERT_EQ(size_after, size_before);
            ASSERT_FALSE(has_a);
            ASSERT_TRUE(overload >= 2u && overload != UINT64_MAX);
            ASSERT_EQ(recovered, 0u);
            ASSERT_TRUE(stopped);
        }
    }
    {
        RingFixture f;
        RingClient a;
        char shared[256];
        char lock_path[320];
        int authenticated = 0;
        u32 unknown_trace = 0u;
        u32 recovered_register = 0u;
        bool saved = false;
        bool stopped;
        test_tmp(shared, sizeof(shared), "core_app_shared_identity_unknown_pending");
        snprintf(lock_path, sizeof(lock_path), "%s.lock", shared);
        (void)remove(shared);
        (void)remove(lock_path);
        ring_fixture_paths(&f, "core_app_shared_identity_unknown_pending");
        f.config.identity_directory_shared_file = shared;
        ring_client_init(&a);
        if (ring_write(f.ring, true, false) && ring_shared_write_empty(shared) &&
            ring_fixture_start(&f)) {
            core_app_net_transport_identity_shared_fault_for_test(f.transport, 1u << 6);
            authenticated = ring_connect(&a, &f, k_ring_id_a, 0x10u);
        }
        if (authenticated == 1) {
            saved = ring_file_contains(shared, "6465766963653061 0\n");
            unknown_trace = ring_trace_count(
                f.trace,
                "event=identity_directory_shared result=durability_unknown stage=commit"
                " operation=register");
            for (u32 i = 0u; i < 120u; ++i) ring_tick(&f);
            recovered_register = ring_trace_count(
                f.trace, "result=recovered stage=none operation=register");
        }
        core_app_net_transport_identity_shared_fault_for_test(f.transport, 0u);
        ring_client_close(&a);
        stopped = ring_fixture_stop(&f);
        {
            u64 unknown = ring_identity_shared_stats_field(f.trace, "durability_unknown");
            u64 saved_count = ring_identity_shared_stats_field(f.trace, "saved");
            u64 recovered = ring_identity_shared_stats_field(f.trace, "recovered");
            ring_fixture_dispose(&f);
            (void)remove(shared);
            (void)remove(lock_path);
            ASSERT_EQ(authenticated, 1);
            ASSERT_TRUE(saved);
            ASSERT_EQ(unknown_trace, 1u);
            ASSERT_EQ(recovered_register, 0u);
            ASSERT_EQ(unknown, 1u);
            ASSERT_EQ(saved_count, 0u);
            ASSERT_EQ(recovered, 0u);
            ASSERT_TRUE(stopped);
        }
    }
    {
        RingFixture f;
        char shared[256];
        char lock_path[320];
        const BreakConnectionKey key = UINT64_C(0x70000060);
        bool authenticated = false;
        int slot = -1;
        u32 failed_trace = 0u;
        bool stopped;
        test_tmp(shared, sizeof(shared), "core_app_shared_identity_zero_key");
        snprintf(lock_path, sizeof(lock_path), "%s.lock", shared);
        (void)remove(shared);
        (void)remove(lock_path);
        ring_fixture_paths(&f, "core_app_shared_identity_zero_key");
        f.config.identity_directory_shared_file = shared;
        if (ring_write(f.ring, true, false) && ring_shared_write_empty(shared) &&
            ring_fixture_start(&f) &&
            break_net_reactor_enqueue_opened_for_test(
                core_app_net_transport_reactor_for_test(f.transport), key)) {
            ring_tick(&f);
            authenticated = core_app_net_transport_authenticate_for_test(f.transport, key);
            core_app_net_transport_pump_for_test(f.transport);
            slot = ring_single_authenticated_slot(&f);
            failed_trace = ring_trace_count(
                f.trace,
                "event=identity_directory_shared result=failed stage=write operation=register");
            for (u32 i = 0u; i < 120u; ++i) ring_tick(&f);
        }
        stopped = ring_fixture_stop(&f);
        {
            u64 failed = ring_identity_shared_stats_field(f.trace, "failed");
            ring_fixture_dispose(&f);
            (void)remove(shared);
            (void)remove(lock_path);
            ASSERT_TRUE(authenticated);
            ASSERT_TRUE(slot >= 0);
            ASSERT_EQ(failed_trace, 1u);
            ASSERT_EQ(failed, 1u);
            ASSERT_TRUE(stopped);
        }
    }
}

/* Writes `text` as the identity directory and reports whether the transport
 * starts on it. */
static bool identity_directory_starts_on(const char *name, const char *text) {
    RingFixture f;
    char directory[256];
    char file[128];
    bool started;
    snprintf(file, sizeof(file), "%s.directory", name);
    test_tmp(directory, sizeof(directory), file);
    ring_fixture_paths(&f, name);
    f.config.identity_directory_file = directory;
    started = ring_write(f.ring, true, true) && ring_write_text(directory, text) &&
              ring_world_prediction_start(&f);
    if (started) {
        started = ring_world_prediction_stop(&f);
    } else {
        (void)ring_fixture_stop(&f);
        break_runtime_coordinator_destroy(f.world_coordinator);
        break_runtime_bus_destroy(f.world_bus);
    }
    ring_fixture_dispose(&f);
    (void)remove(directory);
    return started;
}

TEST(identity_directory_refuses_bad_slots_prefixes_and_hex) {
    static const char header[] = "# core_app identity directory 1\n";
    char text[256];
    ASSERT_TRUE(identity_directory_starts_on("core_app_identity_good", header));
    snprintf(text, sizeof(text), "%s3 6465766963653061\n", header);
    ASSERT_TRUE(identity_directory_starts_on("core_app_identity_good_entry", text));
    ASSERT_FALSE(identity_directory_starts_on("core_app_identity_no_header",
                                              "3 6465766963653061\n"));
    snprintf(text, sizeof(text), "%s9 6465766963653061\n", header);
    ASSERT_FALSE(identity_directory_starts_on("core_app_identity_slot_range", text));
    snprintf(text, sizeof(text), "%s\n", header);
    ASSERT_FALSE(identity_directory_starts_on("core_app_identity_blank", text));
    snprintf(text, sizeof(text), "%s-1 6465766963653061\n", header);
    ASSERT_FALSE(identity_directory_starts_on("core_app_identity_negative", text));
    snprintf(text, sizeof(text), "%s 3 6465766963653061\n", header);
    ASSERT_FALSE(identity_directory_starts_on("core_app_identity_leading_space", text));
    snprintf(text, sizeof(text), "%s+3 6465766963653061\n", header);
    ASSERT_FALSE(identity_directory_starts_on("core_app_identity_plus", text));
    snprintf(text, sizeof(text), "%s3 64657669636530\n", header);
    ASSERT_FALSE(identity_directory_starts_on("core_app_identity_short_hex", text));
    snprintf(text, sizeof(text), "%s3 64657669636530zz\n", header);
    ASSERT_FALSE(identity_directory_starts_on("core_app_identity_bad_hex", text));
}

/* A session shorter than the 60-tick save period is still recorded: the
 * destroy saves the directory once more. */
TEST(identity_directory_is_saved_on_destroy) {
    RingFixture f;
    RingClient a;
    CoreAppNetWorldTestView view;
    char directory[256];
    char line[128];
    int slot_a = -1;
    bool started;
    bool stopped;
    bool has_a = false;
    FILE *file;
    test_tmp(directory, sizeof(directory), "core_app_identity_destroy_file");
    (void)remove(directory);
    ring_fixture_paths(&f, "core_app_identity_destroy");
    ring_client_init(&a);
    f.config.identity_directory_file = directory;
    ASSERT_TRUE(ring_write(f.ring, true, true));
    started = ring_world_prediction_start(&f);
    ASSERT_TRUE(started);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_a = ring_world_slot_with_identity(&view, ring_key_id_u64(k_ring_id_a));
    ASSERT_TRUE(slot_a >= 0);
    ring_client_close(&a);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(stopped);
    file = fopen(directory, "rb");
    ASSERT_NOT_NULL(file);
    while (fgets(line, (int)sizeof(line), file)) {
        char hex[17];
        u32 slot = 0u;
        if (sscanf(line, "%u %16s", &slot, hex) != 2) continue;
        if (strcmp(hex, "6465766963653061") == 0 && slot == (u32)slot_a) has_a = true;
    }
    fclose(file);
    (void)remove(directory);
    ASSERT_TRUE(has_a);
}

/* An unchanged directory is not written again: two 60-tick periods with the
 * same connected device commit once. */
TEST(identity_directory_skips_an_unchanged_save) {
    RingFixture f;
    RingClient a;
    char directory[256];
    u32 saved;
    bool started;
    bool stopped;
    test_tmp(directory, sizeof(directory), "core_app_identity_unchanged_file");
    (void)remove(directory);
    ring_fixture_paths(&f, "core_app_identity_unchanged");
    ring_client_init(&a);
    f.config.identity_directory_file = directory;
    ASSERT_TRUE(ring_write(f.ring, true, true));
    started = ring_world_prediction_start(&f);
    ASSERT_TRUE(started);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    for (u32 i = 0u; i < 125u; ++i) ring_tick(&f);
    saved = ring_trace_count(f.trace, "event=identity_directory_save result=saved");
    ring_client_close(&a);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    (void)remove(directory);
    ASSERT_EQ(saved, 1u);
    ASSERT_TRUE(stopped);
}

/* Two connections authenticate with the same key_id, as every device does
 * under a shared psk-env. When one leaves, the other stays where it is: a
 * connection only moves right after its own authentication. Later the key
 * is recorded in both slots, and a reconnect that lands on one of them
 * stays there instead of moving to the other. */
TEST(identity_directory_moves_only_after_authentication) {
    RingFixture f;
    RingClient a;
    RingClient twin;
    RingClient a3;
    CoreAppNetConnectionTestView connection;
    const u64 id_a = ring_key_id_u64(k_ring_id_a);
    u64 key_twin = 0u;
    int slot_a = -1;
    int slot_twin = -1;
    int slot_twin_after = -1;
    int slot_a3 = -1;
    bool started;
    bool stopped;
    ring_fixture_paths(&f, "core_app_identity_twin");
    ring_client_init(&a);
    ring_client_init(&twin);
    ring_client_init(&a3);
    ASSERT_TRUE(ring_write(f.ring, true, true));
    started = ring_world_prediction_start(&f);
    ASSERT_TRUE(started);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_EQ(ring_open_slots(&f), 1u);
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if (core_app_net_transport_connection_for_test(f.transport, i, &connection) &&
            connection.key != 0u) {
            slot_a = (int)i;
        }
    }
    ASSERT_EQ(ring_connect(&twin, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_EQ(ring_open_slots(&f), 2u);
    for (u32 i = 0u; i < CORE_APP_NET_MAX_CONNECTIONS; ++i) {
        if ((int)i != slot_a &&
            core_app_net_transport_connection_for_test(f.transport, i, &connection) &&
            connection.key != 0u) {
            slot_twin = (int)i;
            key_twin = connection.key;
        }
    }
    ASSERT_TRUE(slot_a >= 0 && slot_twin >= 0 && slot_a < slot_twin);
    ring_client_close(&a);
    for (u32 i = 0u; i < 400u && ring_open_slots(&f) != 1u; ++i) ring_tick(&f);
    for (u32 i = 0u; i < 20u; ++i) ring_tick(&f);
    slot_twin_after = core_app_net_transport_world_slot_for_test(f.transport, key_twin);
    ring_client_close(&twin);
    for (u32 i = 0u; i < 400u && ring_open_slots(&f) != 0u; ++i) ring_tick(&f);
    ASSERT_EQ(ring_open_slots(&f), 0u);
    ASSERT_EQ(ring_connect(&a3, &f, k_ring_id_a, 0x10u), 1);
    for (u32 i = 0u; i < 5u; ++i) ring_tick(&f);
    {
        CoreAppNetWorldTestView view;
        ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
        slot_a3 = ring_world_slot_with_identity(&view, id_a);
    }
    ring_client_close(&a3);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_EQ(slot_twin_after, slot_twin);
    ASSERT_EQ(slot_a3, slot_a);
    ASSERT_TRUE(stopped);
}

typedef enum RemoteCoreStartMode {
    REMOTE_CORE_START_NORMAL = 0,
    REMOTE_CORE_START_PROBE,
    REMOTE_CORE_START_LISTENER_FAILURE
} RemoteCoreStartMode;

typedef struct RemoteCoreFixture {
    RingFixture core;
    pid_t directory_pid;
    char storage[256];
    char lock_path[288];
    char directory_port_file[256];
    char directory_cert[256];
    char directory_key[256];
    char client_cert[256];
    char client_key[256];
    char ca[256];
    char core_bind[64];
    u16 directory_port;
    u16 core_port;
    u64 now_ms;
    u32 held_calls;
    bool hold_bootstrap;
    bool bootstrap_probe_done;
    bool bootstrap_probe_connected;
    bool bootstrap_port_file_existed;
    bool bootstrap_late_probe_done;
    bool bootstrap_late_probe_connected;
    bool bootstrap_late_port_file_existed;
    bool use_real_clock;
    bool world;
} RemoteCoreFixture;

static void remote_core_cert_path(char *out, usize capacity, const char *name) {
    int written = snprintf(out, capacity, "%s/%s", CORE_APP_IDENTITY_DIRECTORY_TEST_CERT_DIR,
                           name);
    if (written <= 0 || (usize)written >= capacity) abort();
}

static int remote_core_read_port(const char *path) {
    FILE *file = fopen(path, "rb");
    unsigned port = 0u;
    int result;
    if (!file) return -1;
    result = fscanf(file, "%u", &port);
    fclose(file);
    return result == 1 && port > 0u && port <= 65535u ? (int)port : -1;
}

static u16 remote_core_unused_port(void) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address;
    socklen_t size = sizeof(address);
    u16 port = 0u;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (fd >= 0 && bind(fd, (struct sockaddr *)&address, sizeof(address)) == 0 &&
        getsockname(fd, (struct sockaddr *)&address, &size) == 0) {
        port = ntohs(address.sin_port);
    }
    if (fd >= 0) close(fd);
    return port;
}

static bool remote_core_tcp_connect(u16 port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address;
    int result;
    if (fd < 0) return false;
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_port = htons(port);
    address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    result = connect(fd, (struct sockaddr *)&address, sizeof(address));
    close(fd);
    return result == 0;
}

static bool remote_core_clock(void *user, u64 *out_ms) {
    RemoteCoreFixture *fixture = (RemoteCoreFixture *)user;
    if (fixture->use_real_clock) {
        *out_ms = ring_now_ms();
        return true;
    }
    if (fixture->hold_bootstrap) {
        if (!fixture->bootstrap_probe_done) {
            fixture->bootstrap_probe_done = true;
            fixture->bootstrap_probe_connected = remote_core_tcp_connect(fixture->core_port);
            fixture->bootstrap_port_file_existed = file_exists(fixture->core.port_file);
        }
        ++fixture->held_calls;
        if (fixture->held_calls == 2001u) {
            fixture->bootstrap_late_probe_done = true;
            fixture->bootstrap_late_probe_connected = remote_core_tcp_connect(fixture->core_port);
            fixture->bootstrap_late_port_file_existed = file_exists(fixture->core.port_file);
        }
        if (fixture->held_calls >= 2500u) {
            fixture->hold_bootstrap = false;
            if (kill(fixture->directory_pid, SIGCONT) != 0) fixture->hold_bootstrap = true;
        }
    }
    *out_ms = ++fixture->now_ms;
    return true;
}

static pid_t remote_core_active_pid = -1;

static void remote_core_reap_active(void) {
    int status;
    if (remote_core_active_pid <= 0) return;
    (void)kill(remote_core_active_pid, SIGKILL);
    while (waitpid(remote_core_active_pid, &status, 0) < 0 && errno == EINTR) {
    }
    remote_core_active_pid = -1;
}

static void remote_core_reap_active_at_exit(void) {
    remote_core_reap_active();
}

static bool remote_core_start_directory(RemoteCoreFixture *fixture) {
    static bool registered;
    char bind[64];
    const char *bind_value = "127.0.0.1:0";
    remote_core_reap_active();
    if (!registered) {
        if (atexit(remote_core_reap_active_at_exit) != 0) return false;
        registered = true;
    }
    if (fixture->directory_port != 0u) {
        if (snprintf(bind, sizeof(bind), "127.0.0.1:%u",
                     (unsigned)fixture->directory_port) <= 0) {
            return false;
        }
        bind_value = bind;
    }
    (void)remove(fixture->directory_port_file);
    fixture->directory_pid = fork();
    if (fixture->directory_pid == 0) {
        execl(CORE_APP_IDENTITY_DIRECTORY_EXECUTABLE, CORE_APP_IDENTITY_DIRECTORY_EXECUTABLE,
              "--bind", bind_value, "--tls-cert", fixture->directory_cert,
              "--tls-key", fixture->directory_key, "--tls-client-ca", fixture->ca,
              "--storage", fixture->storage, "--port-file", fixture->directory_port_file,
              fixture->directory_port == 0u ? "--initialize" : NULL, (char *)NULL);
        _exit(127);
    }
    if (fixture->directory_pid < 0) return false;
    remote_core_active_pid = fixture->directory_pid;
    for (u32 i = 0u; i < 1000u; ++i) {
        int status;
        int port = remote_core_read_port(fixture->directory_port_file);
        if (port > 0) {
            fixture->directory_port = (u16)port;
            return true;
        }
        if (waitpid(fixture->directory_pid, &status, WNOHANG) == fixture->directory_pid) {
            fixture->directory_pid = -1;
            remote_core_active_pid = -1;
            return false;
        }
        {
            struct timespec pause = {0, 10000000L};
            (void)nanosleep(&pause, NULL);
        }
    }
    return false;
}

static bool remote_core_stop_directory(RemoteCoreFixture *fixture) {
    int status = 0;
    bool ok = true;
    if (fixture->directory_pid <= 0) return true;
    if (kill(fixture->directory_pid, SIGTERM) != 0 && errno != ESRCH) ok = false;
    (void)kill(fixture->directory_pid, SIGCONT);
    for (u32 i = 0u; i < 500u; ++i) {
        pid_t result = waitpid(fixture->directory_pid, &status, WNOHANG);
        if (result == fixture->directory_pid) {
            fixture->directory_pid = -1;
            remote_core_active_pid = -1;
            return ok && WIFEXITED(status) && WEXITSTATUS(status) == 0;
        }
        if (result < 0) {
            fixture->directory_pid = -1;
            remote_core_active_pid = -1;
            return false;
        }
        {
            struct timespec pause = {0, 2000000L};
            (void)nanosleep(&pause, NULL);
        }
    }
    ok = kill(fixture->directory_pid, SIGKILL) == 0;
    ok = waitpid(fixture->directory_pid, &status, 0) == fixture->directory_pid && ok;
    fixture->directory_pid = -1;
    remote_core_active_pid = -1;
    return ok;
}

static bool remote_core_prepare(RemoteCoreFixture *fixture, const char *name, bool world,
                                RemoteCoreStartMode mode) {
    char base[192];
    memset(fixture, 0, sizeof(*fixture));
    fixture->world = world;
    (void)test_tmp(base, sizeof(base), name);
    if (snprintf(fixture->storage, sizeof(fixture->storage), "%s.directory", base) <= 0 ||
        snprintf(fixture->lock_path, sizeof(fixture->lock_path), "%s.lock", fixture->storage) <= 0 ||
        snprintf(fixture->directory_port_file, sizeof(fixture->directory_port_file), "%s.port",
                 base) <= 0) {
        abort();
    }
    remote_core_cert_path(fixture->directory_cert, sizeof(fixture->directory_cert), "server.pem");
    remote_core_cert_path(fixture->directory_key, sizeof(fixture->directory_key), "server.key");
    remote_core_cert_path(fixture->client_cert, sizeof(fixture->client_cert), "client.pem");
    remote_core_cert_path(fixture->client_key, sizeof(fixture->client_key), "client.key");
    remote_core_cert_path(fixture->ca, sizeof(fixture->ca), "ca.pem");
    (void)remove(fixture->storage);
    (void)remove(fixture->lock_path);
    (void)remove(fixture->directory_port_file);
    if (!remote_core_start_directory(fixture)) return false;

    ring_fixture_paths(&fixture->core, name);
    if (!ring_write(fixture->core.ring, true, true)) return false;
    fixture->core.config.identity_directory_address = "127.0.0.1";
    fixture->core.config.identity_directory_port = fixture->directory_port;
    fixture->core.config.identity_directory_ca = fixture->ca;
    fixture->core.config.identity_directory_cert = fixture->client_cert;
    fixture->core.config.identity_directory_key = fixture->client_key;
    fixture->core.remote_clock = remote_core_clock;
    fixture->core.remote_clock_user = fixture;
    if (mode != REMOTE_CORE_START_NORMAL) {
        fixture->core_port = remote_core_unused_port();
        if (fixture->core_port == 0u ||
            snprintf(fixture->core_bind, sizeof(fixture->core_bind), "127.0.0.1:%u",
                     (unsigned)fixture->core_port) <= 0) {
            return false;
        }
        fixture->core.config.bind = fixture->core_bind;
        fixture->hold_bootstrap = mode == REMOTE_CORE_START_PROBE;
        if (fixture->hold_bootstrap && kill(fixture->directory_pid, SIGSTOP) != 0) return false;
        if (mode == REMOTE_CORE_START_LISTENER_FAILURE) {
            fixture->core.config.tls_cert = fixture->storage;
        }
    }
    return world ? ring_world_prediction_start(&fixture->core)
                 : ring_fixture_start(&fixture->core);
}

static bool remote_core_dispose(RemoteCoreFixture *fixture) {
    bool ok = true;
    if (fixture->core.started) {
        ok = fixture->world ? ring_world_prediction_stop(&fixture->core)
                            : ring_fixture_stop(&fixture->core);
    }
    ring_fixture_dispose(&fixture->core);
    break_runtime_coordinator_destroy(fixture->core.world_coordinator);
    fixture->core.world_coordinator = NULL;
    break_runtime_bus_destroy(fixture->core.world_bus);
    fixture->core.world_bus = NULL;
    ok = remote_core_stop_directory(fixture) && ok;
    if (remove(fixture->storage) != 0 && errno != ENOENT) ok = false;
    if (remove(fixture->lock_path) != 0 && errno != ENOENT) ok = false;
    if (remove(fixture->directory_port_file) != 0 && errno != ENOENT) ok = false;
    return ok;
}

static bool remote_core_watch_exists(const CoreAppIdentityRemoteTestView *view,
                                     const u8 key_id[8], u64 session_id) {
    for (u32 i = 0u; i < 8u; ++i) {
        if (view->watches[i].used && view->watches[i].session_id == session_id &&
            memcmp(view->watches[i].key_id, key_id, 8u) == 0) {
            return true;
        }
    }
    return false;
}

static const CoreAppIdentityRemoteTestOperation *remote_core_operation(
    const CoreAppIdentityRemoteTestView *view, const u8 key_id[8]) {
    for (u32 i = 0u; i < 8u; ++i) {
        if (view->operations[i].used &&
            memcmp(view->operations[i].key_id, key_id, 8u) == 0) {
            return &view->operations[i];
        }
    }
    return NULL;
}

static BreakIdentityDirectoryResolveResult remote_core_resolve_result(
    const RemoteCoreFixture *fixture, const u8 key_id[8], u32 preferred_slot, u64 revision,
    BreakIdentityDirectoryStatus status) {
    CoreAppIdentityRemote *remote =
        core_app_net_transport_identity_remote_for_test(fixture->core.transport);
    const BreakIdentityDirectoryCache *cache = core_app_identity_remote_cache_for_test(remote);
    BreakIdentityDirectoryResolveResult result;
    memset(&result, 0, sizeof(result));
    result.status = status;
    result.preferred_slot = preferred_slot;
    result.revision = revision;
    memcpy(result.key_id, key_id, 8u);
    result.epoch = cache->base.epoch;
    return result;
}

static bool remote_core_inject_resolve_result(
    RemoteCoreFixture *fixture, u64 generation, u64 correlation,
    const BreakIdentityDirectoryResolveResult *result) {
    CoreAppIdentityRemote *remote =
        core_app_net_transport_identity_remote_for_test(fixture->core.transport);
    BreakNetMessageRegistry registry;
    BreakNetEnvelope envelope;
    u8 payload[BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE];
    u8 encoded[128];
    usize encoded_size = 0u;
    static u32 next_sequence = 500u;
    break_identity_directory_message_registry(&registry);
    memset(&envelope, 0, sizeof(envelope));
    envelope.protocol_version = BREAK_NET_PROTOCOL_VERSION;
    envelope.message_id = BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT;
    envelope.sequence = next_sequence++;
    envelope.correlation_id = correlation;
    envelope.payload = payload;
    envelope.payload_size = sizeof(payload);
    return break_identity_directory_encode_resolve_result(result, payload, sizeof(payload)) &&
           break_net_envelope_encode_with_registry(&registry, &envelope, encoded, sizeof(encoded),
                                                   &encoded_size) == BREAK_NET_ENVELOPE_OK &&
           break_identity_directory_client_process_envelope_for_test(
               core_app_identity_remote_client_for_test(remote), generation, encoded,
               encoded_size);
}

static bool remote_core_inject_resolve(RemoteCoreFixture *fixture, u64 generation,
                                       u64 correlation, u32 preferred_slot) {
    const BreakIdentityDirectoryCache *cache = core_app_identity_remote_cache_for_test(
        core_app_net_transport_identity_remote_for_test(fixture->core.transport));
    BreakIdentityDirectoryResolveResult result = remote_core_resolve_result(
        fixture, k_ring_id_a, preferred_slot, cache->base.revision + 1u,
        BREAK_IDENTITY_DIRECTORY_OK);
    return remote_core_inject_resolve_result(fixture, generation, correlation, &result);
}

static bool remote_core_wait_cached(RemoteCoreFixture *fixture, const u8 key_id[8]) {
    CoreAppIdentityRemote *remote =
        core_app_net_transport_identity_remote_for_test(fixture->core.transport);
    u64 deadline = ring_now_ms() + 5000u;
    while (ring_now_ms() < deadline) {
        if (core_app_identity_remote_lookup(remote, key_id, NULL)) return true;
        ring_tick(&fixture->core);
        {
            struct timespec pause = {0, 1000000L};
            (void)nanosleep(&pause, NULL);
        }
    }
    return core_app_identity_remote_lookup(remote, key_id, NULL);
}

static bool remote_core_pending_response(RemoteCoreFixture *fixture, RingClient *client,
                                         const char *name, u64 *out_generation,
                                         u64 *out_correlation) {
    CoreAppIdentityRemote *remote;
    const CoreAppIdentityRemoteTestOperation *operation;
    bool sent = false;
    ring_client_init(client);
    if (!remote_core_prepare(fixture, name, false, REMOTE_CORE_START_NORMAL) ||
        kill(fixture->directory_pid, SIGSTOP) != 0 ||
        ring_connect(client, &fixture->core, k_ring_id_a, 0x10u) != 1) {
        return false;
    }
    remote = core_app_net_transport_identity_remote_for_test(fixture->core.transport);
    for (u32 i = 0u; i < 20u && !sent; ++i) {
        CoreAppIdentityRemoteTestView view;
        core_app_identity_remote_view_for_test(remote, &view);
        operation = remote_core_operation(&view, k_ring_id_a);
        sent = operation != NULL && operation->in_flight;
        if (sent) {
            *out_generation = operation->generation;
            *out_correlation = operation->correlation;
        } else {
            ring_tick(&fixture->core);
        }
    }
    return sent;
}

static bool remote_core_wait_reusable(RemoteCoreFixture *fixture, u32 slot) {
    for (u32 i = 0u; i < 400u; ++i) {
        CoreAppNetConnectionTestView view;
        if (!core_app_net_transport_connection_for_test(fixture->core.transport, slot, &view)) {
            return false;
        }
        if (view.key == 0u && !view.world_open && view.world_transition_kind == 0u &&
            view.world_transition_key == 0u && !view.world_admission_pending) {
            return true;
        }
        ring_tick(&fixture->core);
    }
    {
        CoreAppNetConnectionTestView view;
        if (core_app_net_transport_connection_for_test(fixture->core.transport, slot, &view)) {
            fprintf(stderr,
                    "remote slot wait timeout: slot=%u occupied=%d state=%d close_requested=%d"
                    " world_open=%d desired=%d transition=%u transition_pending=%d"
                    " admission_pending=%d\n",
                    slot, view.key != 0u, view.session_state,
                    break_net_reactor_close_requested_for_test(
                        core_app_net_transport_reactor_for_test(fixture->core.transport), view.key),
                    view.world_open, view.world_desired_open, view.world_transition_kind,
                    view.world_transition_key != 0u, view.world_admission_pending);
        }
    }
    return false;
}

static u64 remote_core_final_stats_field(FILE *trace, const char *field) {
    static char text[65536];
    char key[48];
    const char *line;
    const char *at;
    ring_trace_text(trace, text, sizeof(text));
    line = strstr(text, "event=network_identity_remote_stats ");
    if (!line) return UINT64_MAX;
    snprintf(key, sizeof(key), " %s=", field);
    at = strstr(line, key);
    return at ? (u64)strtoull(at + strlen(key), NULL, 10) : UINT64_MAX;
}

TEST(remote_directory_requires_complete_explicit_configuration) {
    CoreAppNetTransportConfig config = {0};
    CoreAppNetTransport *transport;
    config.bind = "127.0.0.1:0";
    config.tls_cert = "listener.pem";
    config.tls_key = "listener.key";
    config.keyring_file = "devices.keyring";
    config.port_file = "core.port";
    config.identity_directory_address = "127.0.0.1";
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.identity_directory_port = 7443u;
    config.identity_directory_ca = "ca.pem";
    config.identity_directory_cert = "client.pem";
    config.identity_directory_key = "client.key";
    config.identity_directory_file = "local.identity";
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.identity_directory_file = NULL;
    config.psk_env = "CORE_APP_TEST_PSK";
    config.keyring_file = NULL;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);

    config.psk_env = NULL;
    config.keyring_file = "devices.keyring";
    transport = core_app_net_transport_create(&config);
    ASSERT_NOT_NULL(transport);
    ASSERT_TRUE(core_app_net_transport_identity_remote_for_test(transport) == NULL);
    core_app_net_transport_free(transport);
    config.identity_directory_port = 65536u;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.identity_directory_port = 7443u;
    config.identity_directory_shared_file = "shared.identity";
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
}

TEST(remote_directory_default_off_preserves_trace_and_lifecycle) {
    static const char expected_trace[] =
        "COREAPPTRACE version=1 event=network result=listening tls=1 auth=v2\n"
        "COREAPPTRACE version=1 event=network_stats opened=0 closed=0 refused=0"
        " authenticated=0 snapshots_sent=0 send_overloads=0 send_closed=0 outbox_overloads=0"
        " auth_timeouts=0 decode_failed=0 admitted=0 rejected_unknown=0"
        " rejected_unauthenticated=0 rejected_schema=0 rejected_stale=0 session_applied=0"
        " session_phase_rejected=0 session_invalid=0 session_handler_failed=0"
        " physics_reports_sent=0 physics_matched=0 physics_desynced=0 physics_unknown=0"
        " physics_decode_failed=0 physics_corrections_sent=0 clock_probes_answered=0"
        " clock_probe_decode_failed=0 clock_probes_sent=0 clock_replies_matched=0"
        " clock_replies_unmatched=0 clock_probes_lost=0 clock_samples_rejected=0"
        " physics_delta_corrections_sent=0 session_welcomes_sent=0 voice_frames_sent=0"
        " voice_frames_skipped=0 voice_frames_invalid=0 voice_frames_received=0"
        " voice_frames_played=0 voice_frames_concealed=0 voice_frames_dropped=0 voice_peak=0"
        " voice_frames_relayed=0 voice_relay_dropped=0 voice_mute_requests=0"
        " voice_mute_rejected=0 voice_frames_muted=0 voice_frames_rate_limited=0\n";
    RingFixture fixture;
    CoreAppNetWorldTestView world;
    const BreakNetMessageRegistry *registry;
    const BreakNetMessageDefinition *snapshot;
    const BreakNetMessageDefinition *world_control;
    char trace[4096];
    ring_fixture_paths(&fixture, "core_app_remote_default_off");
    ASSERT_TRUE(ring_write(fixture.ring, true, false));
    ASSERT_TRUE(ring_fixture_start(&fixture));
    ASSERT_TRUE(core_app_net_transport_identity_remote_for_test(fixture.transport) == NULL);
    registry = break_net_reactor_selected_registry_for_test(
        core_app_net_transport_reactor_for_test(fixture.transport));
    ASSERT_TRUE(registry == break_net_message_registry_default());
#ifdef BREAK_ENABLE_CRYPTO
    ASSERT_EQ(registry->count, 40u);
#else
    ASSERT_EQ(registry->count, 37u);
#endif
    snapshot = break_net_message_registry_lookup(registry, BREAK_NET_MESSAGE_ID_CORE_SNAPSHOT);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(snapshot->minimum_version == 1u && snapshot->maximum_version == 1u &&
                snapshot->payload_limit == BREAK_NET_CORE_SNAPSHOT_MAX_PAYLOAD &&
                snapshot->phase == BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
    world_control = break_net_message_registry_lookup(registry, BREAK_NET_MESSAGE_ID_WORLD_CONTROL);
    ASSERT_NOT_NULL(world_control);
    ASSERT_TRUE(world_control->minimum_version == 1u && world_control->maximum_version == 2u);
    ASSERT_TRUE(break_net_message_registry_lookup(
                    registry, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE) == NULL);
    ASSERT_TRUE(break_net_message_registry_lookup(
                    registry, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT) == NULL);
    ASSERT_TRUE(break_net_message_registry_lookup(
                    registry, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT) == NULL);
    ASSERT_TRUE(break_net_message_registry_lookup(
                    registry, BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT_RESULT) == NULL);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.transport, &world));
    ASSERT_TRUE(!world.enabled && !world.created && world.schemas == NULL);
    ring_tick(&fixture);
    ASSERT_TRUE(ring_fixture_stop(&fixture));
    ASSERT_FALSE(trace_contains(fixture.trace, "event=identity_directory_remote"));
    ASSERT_FALSE(trace_contains(fixture.trace, "event=network_identity_remote_stats"));
    ASSERT_EQ(ring_trace_count(fixture.trace,
                              "event=network result=listening tls=1 auth=v2\n"), 1u);
    ring_trace_text(fixture.trace, trace, sizeof(trace));
    ASSERT_STR_EQ(trace, expected_trace);
    ring_fixture_dispose(&fixture);
}

TEST(remote_directory_initial_full_precedes_core_listener) {
    RemoteCoreFixture fixture;
    CoreAppIdentityRemoteStats stats;
    ASSERT_TRUE(remote_core_prepare(&fixture, "core_app_remote_bootstrap_order", false,
                                    REMOTE_CORE_START_PROBE));
    ASSERT_TRUE(fixture.bootstrap_probe_done);
    ASSERT_FALSE(fixture.bootstrap_probe_connected);
    ASSERT_FALSE(fixture.bootstrap_port_file_existed);
    ASSERT_TRUE(fixture.bootstrap_late_probe_done);
    ASSERT_FALSE(fixture.bootstrap_late_probe_connected);
    ASSERT_FALSE(fixture.bootstrap_late_port_file_existed);
    ASSERT_TRUE(fixture.held_calls >= 2001u);
    ASSERT_TRUE(file_exists(fixture.core.port_file));
    stats = core_app_identity_remote_stats(
        core_app_net_transport_identity_remote_for_test(fixture.core.transport));
    ASSERT_TRUE(stats.snapshots >= 1u);
    ASSERT_EQ(stats.client.connections, 1u);
    ASSERT_EQ(stats.client.timeouts, 0u);
    ASSERT_TRUE(trace_contains(fixture.core.trace,
                               "event=identity_directory_remote result=bootstrap_started"));
    ASSERT_TRUE(trace_contains(fixture.core.trace,
                               "event=identity_directory_remote result=listener_deferred"));
    ASSERT_TRUE(trace_contains(fixture.core.trace,
                               "event=identity_directory_remote result=synced"));
    ASSERT_TRUE(ring_fixture_stop(&fixture.core));
    ASSERT_TRUE(trace_contains(fixture.core.trace, "event=network_identity_remote_stats"));
    ASSERT_FALSE(trace_contains(fixture.core.trace, fixture.ca));
    ASSERT_FALSE(trace_contains(fixture.core.trace, fixture.client_key));
    ASSERT_TRUE(remote_core_dispose(&fixture));
}

TEST(remote_directory_listener_failure_cleans_partial_start) {
    RemoteCoreFixture fixture;
    CoreAppNetWorldTestView world;
    ASSERT_FALSE(remote_core_prepare(&fixture, "core_app_remote_listener_failure", true,
                                     REMOTE_CORE_START_LISTENER_FAILURE));
    ASSERT_FALSE(file_exists(fixture.core.port_file));
    ASSERT_FALSE(remote_core_tcp_connect(fixture.core_port));
    ASSERT_TRUE(core_app_net_transport_identity_remote_for_test(fixture.core.transport) == NULL);
    ASSERT_TRUE(core_app_net_transport_reactor_for_test(fixture.core.transport) == NULL);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.core.transport, &world));
    ASSERT_FALSE(world.created);
    ASSERT_TRUE(trace_contains(fixture.core.trace,
                               "event=network result=rejected stage=tls"));
    ASSERT_TRUE(trace_contains(fixture.core.trace, "event=network_identity_remote_stats"));
    ASSERT_EQ(fixture.core.hooks.stop_admission(fixture.core.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.core.hooks.drain(fixture.core.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_EQ(fixture.core.hooks.destroy(fixture.core.hooks.user), BREAK_RUNTIME_OK);
    ASSERT_TRUE(remote_core_dispose(&fixture));
}

TEST(unauthenticated_device_never_queues_remote_resolve) {
    RemoteCoreFixture fixture;
    RingClient client;
    CoreAppIdentityRemoteTestView view;
    ring_client_init(&client);
    ASSERT_TRUE(remote_core_prepare(&fixture, "core_app_remote_unauthenticated", false,
                                    REMOTE_CORE_START_NORMAL));
    ASSERT_TRUE(ring_client_open(&client, &fixture.core));
    for (u32 i = 0u; i < 8u; ++i) ring_tick(&fixture.core);
    core_app_identity_remote_view_for_test(
        core_app_net_transport_identity_remote_for_test(fixture.core.transport), &view);
    ASSERT_EQ(view.watch_count, 0u);
    ASSERT_EQ(view.operation_count, 0u);
    ASSERT_EQ(core_app_identity_remote_stats(
                  core_app_net_transport_identity_remote_for_test(fixture.core.transport))
                  .resolve_ok, 0u);
    ring_client_close(&client);
    ASSERT_TRUE(ring_fixture_stop(&fixture.core));
    ASSERT_TRUE(remote_core_dispose(&fixture));
}

TEST(remote_directory_disconnect_keeps_device_simulation_running) {
    RemoteCoreFixture fixture;
    RingClient client;
    CoreAppNetConnectionTestView before;
    CoreAppNetConnectionTestView after;
    CoreAppNetWorldTestView world;
    CoreAppIdentityRemoteStats stats;
    int slot;
    i32 position = 0;
    i32 velocity = 0;
    u32 flags = 0u;
    ring_client_init(&client);
    ASSERT_TRUE(remote_core_prepare(&fixture, "core_app_remote_disconnect", true,
                                    REMOTE_CORE_START_NORMAL));
    ASSERT_EQ(ring_connect(&client, &fixture.core, k_ring_id_a, 0x10u), 1);
    ASSERT_TRUE(remote_core_wait_cached(&fixture, k_ring_id_a));
    slot = ring_single_authenticated_slot(&fixture.core);
    ASSERT_TRUE(slot >= 0);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, (u32)slot,
                                                           &before));
    ASSERT_TRUE(core_app_net_transport_prediction_apply_for_test(fixture.core.transport,
                                                                 before.key, 3, 0, 0));
    ASSERT_TRUE(remote_core_stop_directory(&fixture));
    fixture.now_ms += 10000u;
    for (u32 i = 0u; i < 80u; ++i) {
        fixture.now_ms += 1000u;
        ring_tick(&fixture.core);
    }
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, (u32)slot,
                                                           &after));
    ASSERT_TRUE(after.key == before.key && after.authenticated &&
                after.session_id == before.session_id);
    ASSERT_TRUE(core_app_net_transport_prediction_apply_for_test(fixture.core.transport,
                                                                 before.key, 3, 0, 0));
    ring_tick(&fixture.core);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.core.transport, &world));
    ASSERT_TRUE(world_prediction_read(world.authoritative, world.prediction_slots[slot],
                                      &position, &velocity, &flags));
    ASSERT_TRUE(position > 0);
    stats = core_app_identity_remote_stats(
        core_app_net_transport_identity_remote_for_test(fixture.core.transport));
    ASSERT_EQ(stats.resolve_ok, 1u);
    ring_client_close(&client);
    ASSERT_TRUE(ring_world_prediction_stop(&fixture.core));
    ASSERT_TRUE(trace_contains(fixture.core.trace,
                               "event=identity_directory_remote result=degraded") ||
                trace_contains(fixture.core.trace,
                               "event=identity_directory_remote result=reconnect"));
    ASSERT_FALSE(trace_contains(fixture.core.trace, "6465766963653061"));
    ASSERT_TRUE(remote_core_dispose(&fixture));
}

static void remote_core_assert_terminal_resolve(BreakIdentityDirectoryStatus status) {
    RemoteCoreFixture fixture;
    RingClient client;
    CoreAppIdentityRemote *remote;
    CoreAppIdentityRemoteTestView view;
    CoreAppIdentityRemoteStats before;
    CoreAppIdentityRemoteStats after;
    CoreAppNetConnectionTestView connection;
    BreakIdentityDirectoryResolveResult result;
    u64 generation = 0u;
    u64 correlation = 0u;
    ASSERT_TRUE(remote_core_pending_response(&fixture, &client,
                                             status == BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL
                                                 ? "core_app_remote_capacity_terminal"
                                                 : "core_app_remote_content_conflict",
                                             &generation, &correlation));
    remote = core_app_net_transport_identity_remote_for_test(fixture.core.transport);
    before = core_app_identity_remote_stats(remote);
    ASSERT_TRUE(before.pending > 0u);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 0u,
                                                           &connection));
    ASSERT_TRUE(connection.reclaim_pending);
    ASSERT_EQ(ring_trace_count(fixture.core.trace,
                              "event=identity_directory_remote result=pending stage=resolve\n"),
              1u);
    result = remote_core_resolve_result(
        &fixture, k_ring_id_a, 0u,
        core_app_identity_remote_cache_for_test(remote)->base.revision, status);
    ASSERT_TRUE(remote_core_inject_resolve_result(&fixture, generation, correlation, &result));
    core_app_identity_remote_step(remote);
    ring_tick(&fixture.core);
    core_app_identity_remote_view_for_test(remote, &view);
    ASSERT_EQ(view.operation_count, 0u);
    ASSERT_EQ(view.terminal_count,
              status == BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL ? 1u : 0u);
    ASSERT_EQ(view.watch_count, status == BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL ? 0u : 1u);
    ASSERT_TRUE(view.content_conflict == (status == BREAK_IDENTITY_DIRECTORY_INVALID));
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 0u,
                                                           &connection));
    ASSERT_FALSE(connection.reclaim_pending);
    for (u32 i = 0u; i < 4u; ++i) {
        ring_tick(&fixture.core);
        ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 0u,
                                                               &connection));
        ASSERT_FALSE(connection.reclaim_pending);
    }
    after = core_app_identity_remote_stats(remote);
    ASSERT_EQ(after.pending, before.pending);
    ASSERT_EQ(after.resolve_ok, 0u);
    ASSERT_EQ(after.capacity_terminal,
              status == BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL ? 1u : 0u);
    ASSERT_EQ(after.content_conflicts, status == BREAK_IDENTITY_DIRECTORY_INVALID ? 1u : 0u);
    ASSERT_EQ(ring_trace_count(fixture.core.trace,
                              "event=identity_directory_remote result=pending stage=resolve\n"),
              1u);
    ASSERT_EQ(ring_trace_count(
                  fixture.core.trace,
                  "event=identity_directory_remote result=capacity_terminal stage=resolve\n"),
              status == BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL ? 1u : 0u);
    ASSERT_EQ(ring_trace_count(fixture.core.trace,
                              "event=identity_directory_remote result=content_conflict stage=sync\n"),
              status == BREAK_IDENTITY_DIRECTORY_INVALID ? 1u : 0u);
    ASSERT_EQ(ring_trace_count(
                  fixture.core.trace,
                  "event=identity_directory_remote result=content_conflict stage=resolve\n"),
              0u);
    ASSERT_EQ(ring_single_authenticated_slot(&fixture.core), 0);
    ring_client_close(&client);
    ASSERT_TRUE(ring_fixture_stop(&fixture.core));
    ASSERT_TRUE(remote_core_dispose(&fixture));
}

TEST(remote_directory_core_capacity_full_clears_pending_without_retry) {
    remote_core_assert_terminal_resolve(BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL);
}

TEST(remote_directory_core_content_conflict_clears_pending_without_retry) {
    remote_core_assert_terminal_resolve(BREAK_IDENTITY_DIRECTORY_INVALID);
}

TEST(remote_directory_core_temporary_overload_remains_pending_and_retries) {
    RemoteCoreFixture fixture;
    RingClient client;
    CoreAppIdentityRemote *remote;
    CoreAppIdentityRemoteTestView view;
    CoreAppIdentityRemoteStats before;
    CoreAppIdentityRemoteStats after;
    CoreAppNetConnectionTestView connection;
    ring_client_init(&client);
    ASSERT_TRUE(remote_core_prepare(&fixture, "core_app_remote_temporary_overload", false,
                                    REMOTE_CORE_START_NORMAL));
    ASSERT_EQ(kill(fixture.directory_pid, SIGSTOP), 0);
    remote = core_app_net_transport_identity_remote_for_test(fixture.core.transport);
    for (u32 i = 0u; i < 8u; ++i) {
        ASSERT_EQ(core_app_identity_remote_resolve(remote, k_ring_id_b, i, 100u + i, NULL),
                  CORE_APP_IDENTITY_REMOTE_PENDING);
    }
    core_app_identity_remote_view_for_test(remote, &view);
    ASSERT_EQ(view.watch_count, 8u);
    ASSERT_EQ(view.operation_count, 1u);
    before = core_app_identity_remote_stats(remote);
    ASSERT_EQ(before.pending, 8u);

    ASSERT_EQ(ring_connect(&client, &fixture.core, k_ring_id_a, 0x10u), 1);
    for (u32 i = 0u; i < 4u; ++i) {
        ring_tick(&fixture.core);
        core_app_identity_remote_view_for_test(remote, &view);
        ASSERT_EQ(view.watch_count, 8u);
        ASSERT_EQ(view.operation_count, 1u);
        ASSERT_TRUE(remote_core_operation(&view, k_ring_id_a) == NULL);
        ASSERT_EQ(core_app_identity_remote_stats(remote).pending, before.pending);
        ASSERT_EQ(ring_single_authenticated_slot(&fixture.core), 0);
    }
    ASSERT_EQ(ring_trace_count(fixture.core.trace,
                              "event=identity_directory_remote result=pending stage=resolve\n"),
              1u);
    ASSERT_EQ(ring_trace_count(
                  fixture.core.trace,
                  "event=identity_directory_remote result=capacity_terminal stage=resolve\n"),
              0u);
    ASSERT_FALSE(trace_contains(fixture.core.trace,
                                "event=identity_directory_remote result=content_conflict"));

    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 0u,
                                                           &connection));
    core_app_identity_remote_cancel(remote, k_ring_id_b, 100u);
    ring_tick(&fixture.core);
    core_app_identity_remote_view_for_test(remote, &view);
    ASSERT_EQ(view.watch_count, 8u);
    ASSERT_EQ(view.operation_count, 2u);
    ASSERT_NOT_NULL(remote_core_operation(&view, k_ring_id_a));
    ASSERT_TRUE(remote_core_watch_exists(&view, k_ring_id_a, connection.session_id));
    after = core_app_identity_remote_stats(remote);
    ASSERT_EQ(after.pending, before.pending + 1u);
    ASSERT_EQ(after.resolve_ok, 0u);
    ASSERT_EQ(after.capacity_terminal, 0u);
    ASSERT_EQ(after.content_conflicts, 0u);
    ASSERT_EQ(ring_trace_count(fixture.core.trace,
                              "event=identity_directory_remote result=pending stage=resolve\n"),
              1u);
    ring_client_close(&client);
    ASSERT_TRUE(ring_fixture_stop(&fixture.core));
    ASSERT_TRUE(remote_core_dispose(&fixture));
}

TEST(remote_directory_reclaims_preferred_slot_after_async_close) {
    RemoteCoreFixture fixture;
    RingClient a;
    RingClient b;
    RingClient a2;
    AspectTransportFixture world_seam;
    CoreAppNetWorldTestView world;
    CoreAppNetConnectionTestView moving;
    CoreAppNetConnectionTestView preferred;
    BreakRuntimeWorldSessionStats world_stats;
    u64 moving_key;
    int slot_a = -1;
    int slot_b = -1;
    int slot_a2 = -1;
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&a2);
    ASSERT_TRUE(remote_core_prepare(&fixture, "core_app_remote_reclaim", true,
                                    REMOTE_CORE_START_NORMAL));
    ASSERT_EQ(ring_connect(&a, &fixture.core, k_ring_id_a, 0x10u), 1);
    ASSERT_TRUE(remote_core_wait_cached(&fixture, k_ring_id_a));
    slot_a = ring_single_authenticated_slot(&fixture.core);
    ASSERT_EQ(slot_a, 0);
    ring_client_close(&a);
    ASSERT_TRUE(remote_core_wait_reusable(&fixture, 0u));

    ASSERT_EQ(ring_connect(&b, &fixture.core, k_ring_id_b, 0x50u), 1);
    ASSERT_TRUE(remote_core_wait_cached(&fixture, k_ring_id_b));
    slot_b = ring_single_authenticated_slot(&fixture.core);
    ASSERT_EQ(slot_b, 0);
    ASSERT_EQ(ring_connect(&a2, &fixture.core, k_ring_id_a, 0x10u), 1);
    ring_tick(&fixture.core);
    ASSERT_TRUE(core_app_net_transport_world_for_test(fixture.core.transport, &world));
    slot_a2 = ring_world_slot_with_identity(&world, ring_key_id_u64(k_ring_id_a));
    ASSERT_EQ(slot_a2, 1);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 1u, &moving));
    moving_key = moving.key;
    ASSERT_EQ(core_app_identity_remote_stats(
                  core_app_net_transport_identity_remote_for_test(fixture.core.transport))
                  .resolve_ok, 2u);

    memset(&world_seam, 0, sizeof(world_seam));
    world_seam.transport = fixture.core.transport;
    world_seam.reactor = core_app_net_transport_reactor_for_test(fixture.core.transport);
    world_clear_outbound(&world_seam);
    ASSERT_TRUE(world_make_control_pending(&world_seam, moving_key, 93u));
    break_runtime_world_session_stats(
        core_app_net_transport_world_adapter(fixture.core.transport), &world_stats);
    ASSERT_TRUE(world_stats.control_pending);

    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 0u,
                                                           &preferred));
    core_app_net_transport_identity_close_for_test(fixture.core.transport, preferred.key, true);
    ring_client_close(&b);
    for (u32 i = 0u; i < 4u; ++i) {
        ++fixture.core.tick;
        core_app_net_transport_pump_for_test(fixture.core.transport);
        ASSERT_EQ(core_app_net_transport_world_slot_for_test(fixture.core.transport, moving_key), 1);
        ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 1u, &moving));
        ASSERT_TRUE(moving.key == moving_key && moving.authenticated && moving.world_open);
        ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 0u,
                                                               &preferred));
        ASSERT_EQ(preferred.key, 0u);
        ASSERT_TRUE(preferred.world_transition_kind != 0u || preferred.world_admission_pending);
    }

    world_clear_outbound(&world_seam);
    core_app_net_transport_world_drain_for_test(fixture.core.transport, 21u);
    core_app_net_transport_world_drain_for_test(fixture.core.transport, 22u);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 0u,
                                                           &preferred));
    ASSERT_TRUE(preferred.key == 0u && !preferred.world_open &&
                preferred.world_transition_kind == 0u && preferred.world_transition_key == 0u &&
                !preferred.world_admission_pending);
    for (u32 i = 0u; i < 20u &&
                core_app_net_transport_world_slot_for_test(fixture.core.transport, moving_key) != 0;
         ++i) {
        ring_tick(&fixture.core);
    }
    ASSERT_EQ(core_app_net_transport_world_slot_for_test(fixture.core.transport, moving_key), 0);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 0u, &moving));
    ASSERT_TRUE(moving.authenticated);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 1u, &moving));
    ASSERT_EQ(moving.key, 0u);
    ring_client_close(&a2);
    ASSERT_TRUE(ring_world_prediction_stop(&fixture.core));
    ASSERT_TRUE(remote_core_dispose(&fixture));
}

TEST(remote_directory_old_response_cannot_complete_different_session) {
    RemoteCoreFixture fixture;
    RingClient old_client;
    RingClient new_client;
    CoreAppIdentityRemote *remote;
    CoreAppIdentityRemoteTestView view;
    CoreAppNetConnectionTestView old_view;
    CoreAppNetConnectionTestView new_view;
    const CoreAppIdentityRemoteTestOperation *operation;
    u64 response_generation = 0u;
    u64 response_correlation = 0u;
    bool sent = false;
    ring_client_init(&old_client);
    ring_client_init(&new_client);
    ASSERT_TRUE(remote_core_prepare(&fixture, "core_app_remote_old_session", false,
                                    REMOTE_CORE_START_NORMAL));
    ASSERT_EQ(kill(fixture.directory_pid, SIGSTOP), 0);
    ASSERT_EQ(ring_connect(&old_client, &fixture.core, k_ring_id_a, 0x10u), 1);
    remote = core_app_net_transport_identity_remote_for_test(fixture.core.transport);
    for (u32 i = 0u; i < 20u && !sent; ++i) {
        core_app_identity_remote_view_for_test(remote, &view);
        operation = remote_core_operation(&view, k_ring_id_a);
        sent = operation && operation->in_flight;
        if (!sent) ring_tick(&fixture.core);
    }
    ASSERT_TRUE(sent);
    response_generation = operation->generation;
    response_correlation = operation->correlation;
    ASSERT_EQ(ring_connect(&new_client, &fixture.core, k_ring_id_a, 0x10u), 1);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 0u, &old_view));
    ASSERT_TRUE(core_app_net_transport_connection_for_test(fixture.core.transport, 1u, &new_view));
    ASSERT_NEQ(old_view.session_id, new_view.session_id);
    core_app_identity_remote_view_for_test(remote, &view);
    ASSERT_TRUE(remote_core_watch_exists(&view, k_ring_id_a, old_view.session_id));
    ASSERT_TRUE(remote_core_watch_exists(&view, k_ring_id_a, new_view.session_id));

    core_app_net_transport_identity_close_for_test(fixture.core.transport, old_view.key, false);
    core_app_identity_remote_view_for_test(remote, &view);
    ASSERT_FALSE(remote_core_watch_exists(&view, k_ring_id_a, old_view.session_id));
    ASSERT_TRUE(remote_core_watch_exists(&view, k_ring_id_a, new_view.session_id));
    core_app_net_transport_identity_close_for_test(fixture.core.transport, old_view.key, true);
    core_app_identity_remote_view_for_test(remote, &view);
    ASSERT_TRUE(remote_core_watch_exists(&view, k_ring_id_a, new_view.session_id));

    ASSERT_TRUE(remote_core_inject_resolve(&fixture, response_generation, response_correlation,
                                           0u));
    core_app_identity_remote_step(remote);
    ASSERT_TRUE(core_app_identity_remote_lookup(remote, k_ring_id_a, NULL));
    core_app_identity_remote_view_for_test(remote, &view);
    ASSERT_FALSE(remote_core_watch_exists(&view, k_ring_id_a, old_view.session_id));
    ASSERT_TRUE(remote_core_watch_exists(&view, k_ring_id_a, new_view.session_id));
    ring_client_close(&old_client);
    ring_client_close(&new_client);
    ASSERT_TRUE(ring_fixture_stop(&fixture.core));
    ASSERT_TRUE(remote_core_dispose(&fixture));
}

TEST(remote_directory_runtime_tls_failure_is_visible_and_counted) {
    RemoteCoreFixture fixture;
    CoreAppIdentityRemoteStats initial_stats;
    CoreAppIdentityRemoteStats runtime_stats = {0};
    bool prepared = remote_core_prepare(&fixture, "core_app_remote_runtime_tls", false,
                                        REMOTE_CORE_START_NORMAL);
    bool initial_full = false;
    bool directory_stopped = false;
    bool restarted = false;
    bool invalid_stopped = false;
    bool core_stopped = false;
    bool disposed;
    bool private_trace = false;
    u32 tls_events = 0u;
    u64 final_tls = UINT64_MAX;
    if (prepared) {
        initial_stats = core_app_identity_remote_stats(
            core_app_net_transport_identity_remote_for_test(fixture.core.transport));
        initial_full = initial_stats.snapshots == 1u && initial_stats.client.connections == 1u &&
                       initial_stats.client.reconnects == 0u;
    }
    if (initial_full) directory_stopped = remote_core_stop_directory(&fixture);
    if (directory_stopped) {
        remote_core_cert_path(fixture.directory_cert, sizeof(fixture.directory_cert),
                              "no-ip-server.pem");
        remote_core_cert_path(fixture.directory_key, sizeof(fixture.directory_key),
                              "no-ip-server.key");
        restarted = remote_core_start_directory(&fixture);
        fixture.use_real_clock = restarted;
    }
    if (restarted) {
        struct timespec pause = {0, 1000000L};
        for (u32 i = 0u; i < 5000u; ++i) {
            ring_tick(&fixture.core);
            (void)nanosleep(&pause, NULL);
            tls_events = ring_trace_count(
                fixture.core.trace,
                "event=identity_directory_remote result=tls_failed stage=sync\n");
            if (tls_events != 0u) break;
        }
        runtime_stats = core_app_identity_remote_stats(
            core_app_net_transport_identity_remote_for_test(fixture.core.transport));
        invalid_stopped = remote_core_stop_directory(&fixture);
    }
    if (fixture.core.started) core_stopped = ring_fixture_stop(&fixture.core);
    if (fixture.core.trace) {
        tls_events = ring_trace_count(
            fixture.core.trace, "event=identity_directory_remote result=tls_failed stage=sync\n");
        final_tls = remote_core_final_stats_field(fixture.core.trace, "tls_failed");
        private_trace = !trace_contains(fixture.core.trace, "no-ip-server") &&
                        !trace_contains(fixture.core.trace, "6465766963653061");
    }
    disposed = remote_core_dispose(&fixture);
    if (tls_events == 0u || final_tls != 1u) {
        fprintf(stderr,
                "runtime TLS accounting mismatch: initial_full=%d restarted=%d events=%u"
                " shutdown_count=%llu connections=%llu reconnects=%llu client_tls=%llu"
                " timeout=%llu protocol=%llu clock=%llu overload=%llu\n",
                initial_full, restarted, tls_events, (unsigned long long)final_tls,
                (unsigned long long)runtime_stats.client.connections,
                (unsigned long long)runtime_stats.client.reconnects,
                (unsigned long long)runtime_stats.client.tls_failures,
                (unsigned long long)runtime_stats.client.timeouts,
                (unsigned long long)runtime_stats.client.protocol_failures,
                (unsigned long long)runtime_stats.client.clock_failures,
                (unsigned long long)runtime_stats.client.overloads);
    }
    ASSERT_TRUE(prepared);
    ASSERT_TRUE(initial_full);
    ASSERT_TRUE(directory_stopped);
    ASSERT_TRUE(restarted);
    ASSERT_TRUE(invalid_stopped);
    ASSERT_TRUE(core_stopped);
    ASSERT_TRUE(private_trace);
    ASSERT_TRUE(tls_events > 0u);
    ASSERT_EQ(final_tls, 1u);
    ASSERT_TRUE(disposed);
}

TEST(prediction_identity_self_only_scopes_each_connection) {
    RingFixture f;
    RingClient a;
    RingClient b;
    CoreAppNetWorldTestView view;
    CoreAppNetConnectionTestView connection;
    const u64 id_a = ring_key_id_u64(k_ring_id_a);
    const u64 id_b = ring_key_id_u64(k_ring_id_b);
    u64 key_a = 0u;
    u64 key_b = 0u;
    int slot_a = -1;
    int slot_b = -1;
    bool stopped;
    ring_fixture_paths(&f, "core_app_prediction_identity_self_only");
    ring_client_init(&a);
    ring_client_init(&b);
    f.config.prediction_identity_self_only = true;
    ASSERT_TRUE(ring_write(f.ring, true, true));
    ASSERT_TRUE(ring_world_prediction_start(&f));
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ASSERT_EQ(ring_connect(&b, &f, k_ring_id_b, 0x50u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_a = ring_world_slot_with_identity(&view, id_a);
    slot_b = ring_world_slot_with_identity(&view, id_b);
    ASSERT_TRUE(slot_a >= 0 && slot_b >= 0 && slot_a != slot_b);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a, &connection));
    key_a = connection.key;
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_b, &connection));
    key_b = connection.key;
    {
        BreakWorldSnapshot *snapshot = break_world_snapshot_build(view.authoritative, view.schemas,
                                                                  f.tick + 1u);
        BreakWorldSnapshot *view_a = snapshot
            ? core_app_net_transport_world_prediction_view_for_test(f.transport, key_a, snapshot)
            : NULL;
        BreakWorldSnapshot *view_b = snapshot
            ? core_app_net_transport_world_prediction_view_for_test(f.transport, key_b, snapshot)
            : NULL;
        BreakWorldSnapshot *unslotted = snapshot
            ? core_app_net_transport_world_prediction_view_for_test(f.transport, UINT64_MAX,
                                                                    snapshot)
            : NULL;
        ASSERT_NOT_NULL(view_a);
        ASSERT_NOT_NULL(view_b);
        ASSERT_NOT_NULL(unslotted);
        ASSERT_EQ(self_only_snapshot_mismatches(view_a, &view, slot_a, id_a), 0u);
        ASSERT_EQ(self_only_snapshot_mismatches(view_b, &view, slot_b, id_b), 0u);
        ASSERT_EQ(self_only_snapshot_mismatches(unslotted, &view, -1, 0u), 0u);
        ASSERT_NOT_NULL(world_get_component(view.authoritative, view.prediction_slots[slot_a], 10u));
        ASSERT_NOT_NULL(world_get_component(view.authoritative, view.prediction_slots[slot_b], 10u));
        break_world_snapshot_release(unslotted);
        break_world_snapshot_release(view_b);
        break_world_snapshot_release(view_a);
        break_world_snapshot_release(snapshot);
    }
    ring_client_close(&a);
    ring_client_close(&b);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(stopped);
}

TEST(prediction_identity_self_only_composes_with_same_group) {
    static const u8 other_group_id[8] = {'a', 'a', 'a', 'a', '0', '0', '0', 'c'};
    RingFixture f;
    RingClient a;
    RingClient b;
    RingClient c;
    CoreAppNetWorldTestView view;
    CoreAppNetConnectionTestView connection;
    const u64 id_a = ring_key_id_u64(k_ring_id_a);
    const u64 id_b = ring_key_id_u64(k_ring_id_b);
    const u64 id_c = ring_key_id_u64(other_group_id);
    u64 key_a = 0u;
    u64 key_c = 0u;
    int slot_a = -1;
    int slot_b = -1;
    int slot_c = -1;
    bool stopped;
    ring_fixture_paths(&f, "core_app_identity_self_only_group");
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&c);
    ASSERT_TRUE(ring_write(f.ring, true, true) && ring_append_key(f.ring, other_group_id, 0x90u));
    f.config.prediction_interest_same_group = true;
    f.config.prediction_identity_self_only = true;
    ASSERT_TRUE(ring_world_prediction_start(&f));
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ASSERT_EQ(ring_connect(&b, &f, k_ring_id_b, 0x50u), 1);
    ASSERT_EQ(ring_connect(&c, &f, other_group_id, 0x90u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_a = ring_world_slot_with_identity(&view, id_a);
    slot_b = ring_world_slot_with_identity(&view, id_b);
    slot_c = ring_world_slot_with_identity(&view, id_c);
    ASSERT_TRUE(slot_a >= 0 && slot_b >= 0 && slot_c >= 0);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a, &connection));
    key_a = connection.key;
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_c, &connection));
    key_c = connection.key;
    {
        BreakWorldSnapshot *snapshot = break_world_snapshot_build(view.authoritative, view.schemas,
                                                                  f.tick + 1u);
        BreakWorldSnapshot *view_a = snapshot
            ? core_app_net_transport_world_prediction_view_for_test(f.transport, key_a, snapshot)
            : NULL;
        BreakWorldSnapshot *view_c = snapshot
            ? core_app_net_transport_world_prediction_view_for_test(f.transport, key_c, snapshot)
            : NULL;
        ASSERT_NOT_NULL(view_a);
        ASSERT_NOT_NULL(view_c);
        ASSERT_TRUE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slot_b]));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_a, view.prediction_slots[slot_c]));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_c, view.prediction_slots[slot_a]));
        ASSERT_FALSE(break_world_snapshot_has_entity(view_c, view.prediction_slots[slot_b]));
        ASSERT_EQ(self_only_snapshot_mismatches(view_a, &view, slot_a, id_a), 0u);
        ASSERT_EQ(self_only_snapshot_mismatches(view_c, &view, slot_c, id_c), 0u);
        break_world_snapshot_release(view_c);
        break_world_snapshot_release(view_a);
        break_world_snapshot_release(snapshot);
    }
    ring_client_close(&a);
    ring_client_close(&b);
    ring_client_close(&c);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(stopped);
}

static bool world_identity_run(const char *name, bool reliable) {
    RingFixture f;
    RingClient clients[2];
    InterestPeer peers[2];
    CoreAppNetWorldTestView view;
    const u8 *ids[2] = {k_ring_id_a, k_ring_id_b};
    const u8 bases[2] = {0x10u, 0x50u};
    int slots[2] = {-1, -1};
    bool ok = true;
    bool stopped;
    memset(peers, 0, sizeof(peers));
    ring_fixture_paths(&f, name);
    ring_client_init(&clients[0]);
    ring_client_init(&clients[1]);
    f.config.prediction_identity_self_only = true;
    f.config.world_reliable_publish = reliable;
    ok = ring_write(f.ring, true, true) && ring_world_prediction_start(&f);
    for (u32 i = 0u; ok && i < 2u; ++i) {
        ok = ring_connect(&clients[i], &f, ids[i], bases[i]) == 1;
    }
    if (ok) {
        ring_tick(&f);
        ok = core_app_net_transport_world_for_test(f.transport, &view) && view.created;
    }
    for (u32 i = 0u; ok && i < 2u; ++i) {
        slots[i] = ring_world_slot_with_identity(&view, ring_key_id_u64(ids[i]));
        ok = slots[i] >= 0;
    }
    for (u32 i = 0u; ok && i < 2u; ++i) {
        ok = interest_peer_create(&peers[i], &view, slots[i], slots[1u - i]);
    }
    for (u32 round = 0u; ok && round < 4u; ++round) {
        u64 previous[2];
        for (u32 i = 0u; i < 2u; ++i) previous[i] = peers[i].last.target_tick;
        ring_tick(&f);
        for (u32 i = 0u; i < 2u; ++i) {
            ok = interest_peer_wait_identity_view(&peers[i], &clients[i], &f, (u32)slots[i],
                                                  5000u);
            if (!ok) break;
            if (reliable && previous[i] != 0u &&
                peers[i].last.target_tick != previous[i] + 1u) {
                ok = false;
                break;
            }
            if (self_only_world_mismatches(peers[i].world, (u32)slots[i],
                                           ring_key_id_u64(ids[i])) != 0u) {
                ok = false;
                break;
            }
        }
    }
    for (u32 i = 0u; i < 2u; ++i) {
        BreakWorldSessionStats stats;
        memset(&stats, 0, sizeof(stats));
        if (peers[i].session) break_world_session_stats(peers[i].session, &stats);
        ok = ok && peers[i].mismatches == 0u && peers[i].missing_fixed_or_own == 0u &&
             peers[i].need_full_controls == 0u && peers[i].send_failures == 0u &&
             peers[i].fulls == 1u && stats.need_full_packets == 0u && stats.rejected_packets == 0u;
        interest_peer_dispose(&peers[i]);
        ring_client_close(&clients[i]);
    }
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    return ok && stopped;
}

TEST(prediction_identity_self_only_reliable_culls_every_epoch_per_connection) {
    ASSERT_TRUE(world_identity_run("core_app_identity_self_only_reliable", true));
    ASSERT_TRUE(world_identity_run("core_app_identity_self_only_publication", false));
}

TEST(prediction_identity_self_only_reliable_reconnect_uses_reclaimed_slot) {
    RingFixture f;
    RingClient a;
    RingClient b;
    RingClient a2;
    CoreAppNetWorldTestView view;
    CoreAppNetConnectionTestView moved;
    const u64 id_a = ring_key_id_u64(k_ring_id_a);
    const u64 id_b = ring_key_id_u64(k_ring_id_b);
    int slot_a = -1;
    int slot_b = -1;
    bool stopped;
    ring_fixture_paths(&f, "core_app_identity_self_only_reclaim");
    ring_client_init(&a);
    ring_client_init(&b);
    ring_client_init(&a2);
    f.config.prediction_identity_self_only = true;
    f.config.world_reliable_publish = true;
    ASSERT_TRUE(ring_write(f.ring, true, true));
    ASSERT_TRUE(ring_world_prediction_start(&f));
    ASSERT_EQ(ring_connect(&b, &f, k_ring_id_b, 0x50u), 1);
    ASSERT_EQ(ring_connect(&a, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    slot_a = ring_world_slot_with_identity(&view, id_a);
    slot_b = ring_world_slot_with_identity(&view, id_b);
    ASSERT_TRUE(slot_a >= 0 && slot_b >= 0 && slot_a != slot_b);
    ring_client_close(&a);
    ring_client_close(&b);
    for (u32 i = 0u; i < 400u && ring_open_slots(&f) != 0u; ++i) ring_tick(&f);
    ASSERT_EQ(ring_open_slots(&f), 0u);
    ASSERT_EQ(ring_connect(&a2, &f, k_ring_id_a, 0x10u), 1);
    ring_tick(&f);
    ASSERT_TRUE(core_app_net_transport_world_for_test(f.transport, &view) && view.created);
    ASSERT_EQ(ring_world_slot_with_identity(&view, id_a), slot_a);
    ASSERT_TRUE(core_app_net_transport_connection_for_test(f.transport, (u32)slot_a, &moved));
    ASSERT_TRUE(moved.key != 0u && moved.world_open);
    {
        BreakWorldSnapshot *snapshot = break_world_snapshot_build(view.authoritative, view.schemas,
                                                                  f.tick + 1u);
        BreakWorldSnapshot *private_view = snapshot
            ? core_app_net_transport_world_prediction_view_for_test(f.transport, moved.key,
                                                                    snapshot)
            : NULL;
        ASSERT_NOT_NULL(private_view);
        ASSERT_EQ(self_only_snapshot_mismatches(private_view, &view, slot_a, id_a), 0u);
        break_world_snapshot_release(private_view);
        break_world_snapshot_release(snapshot);
    }
    ring_client_close(&a2);
    stopped = ring_world_prediction_stop(&f);
    ring_fixture_dispose(&f);
    ASSERT_TRUE(stopped);
}

TEST(prediction_identity_self_only_rejects_invalid_configs) {
    CoreAppNetTransportConfig config;
    CoreAppNetTransport *anonymous;
    CoreAppNetTransport *legacy;
    CoreAppNetTransport *reliable_legacy;
    CoreAppNetTransport *runtime;
    CoreAppNetTransport *reliable;
    memset(&config, 0, sizeof(config));
    config.prediction_identity_self_only = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);
    config.prediction = true;
    ASSERT_TRUE(core_app_net_transport_create(&config) == NULL);

    world_interest_refusal_config(&config);
    config.prediction_identity_self_only = true;
    config.prediction_anonymous = true;
    anonymous = core_app_net_transport_create(&config);
    config.prediction_anonymous = false;
    config.world_use_legacy_publish = true;
    legacy = core_app_net_transport_create(&config);
    config.world_reliable_publish = true;
    reliable_legacy = core_app_net_transport_create(&config);
    config.world_use_legacy_publish = false;
    config.world_reliable_publish = false;
    runtime = core_app_net_transport_create(&config);
    config.world_reliable_publish = true;
    reliable = core_app_net_transport_create(&config);
    core_app_net_transport_free(anonymous);
    core_app_net_transport_free(legacy);
    core_app_net_transport_free(reliable_legacy);
    core_app_net_transport_free(runtime);
    core_app_net_transport_free(reliable);
    ASSERT_TRUE(anonymous == NULL);
    ASSERT_TRUE(legacy == NULL);
    ASSERT_TRUE(reliable_legacy == NULL);
    ASSERT_NOT_NULL(runtime);
    ASSERT_NOT_NULL(reliable);
}

TEST_MAIN_BEGIN()
    RUN_TEST(destroy_reports_stop_timeout_and_keeps_the_reactor);
    RUN_TEST(voice_frame_counts_invalid_and_skipped_frames);
    RUN_TEST(reactor_events_are_published_on_the_bus);
    RUN_TEST(attach_bus_rejects_a_conflicting_kind);
    RUN_TEST(noncombat_authenticated_connection_remains_live);
    RUN_TEST(prediction_context_hooks_are_default_off);
    RUN_TEST(level_user_prediction_context_uses_real_physics_and_reactor);
    RUN_TEST(combat_configuration_requires_aspect_replication);
    RUN_TEST(aspect_identity_configuration_requires_aspect_replication);
    RUN_TEST(combat_projectile_configuration_requires_combat);
    RUN_TEST(combat_projectile_damage_drop_fields_append_to_net_transport_config);
    RUN_TEST(combat_projectile_damage_drop_configuration);
    RUN_TEST(combat_weapon_spread_configuration_requires_combat_and_spread);
    RUN_TEST(combat_projectile_damage_drop_reaches_weapon);
    RUN_TEST(combat_transport_authenticates_one_actor_and_emits_real_events);
    RUN_TEST(combat_projectile_launch_trace_is_incremental_across_levels);
    RUN_TEST(aspect_transport_default_off_creates_no_state_or_trace);
    RUN_TEST(aspect_transport_open_copies_fixed_pod_objects);
    RUN_TEST(aspect_transport_identity_binds_fixed_objects_and_preserves_atomic_inbound);
    RUN_TEST(aspect_transport_tick_and_shutdown_drain_only_fill_diagnostic_store);
    RUN_TEST(aspect_transport_tick_expires_partial_inbound);
    RUN_TEST(aspect_transport_sync_counts_sends_and_close_releases_connection);
    RUN_TEST(aspect_transport_level_advance_rebaselines_unchanged_values);
    RUN_TEST(aspect_transport_identity_sync_encodes_bra2);
    RUN_TEST(aspect_transport_initial_snapshot_overload_blocks_brfg_until_success);
    RUN_TEST(aspect_transport_initial_snapshot_encode_failure_blocks_brfg_until_success);
    RUN_TEST(aspect_transport_second_welcome_does_not_delay_established_peer);
    RUN_TEST(aspect_transport_level_csnp_precedes_full_baseline_without_dirty);
    RUN_TEST(aspect_transport_level_snapshot_encode_failure_delays_full_baseline);
    RUN_TEST(aspect_transport_level_snapshot_overload_delays_full_baseline);
    RUN_TEST(aspect_transport_open_failure_rolls_back_session);
    RUN_TEST(aspect_transport_destroy_releases_enabled_state);
    RUN_TEST(world_transport_default_off_creates_no_state_or_trace);
    RUN_TEST(world_adapter_registration_rebaseline_and_reopen_epochs);
    RUN_TEST(world_adapter_submit_defers_open_close_and_fifo_controls);
    RUN_TEST(world_adapter_open_pending_control_reconciles_epoch_slot_and_diagnostic);
    RUN_TEST(world_adapter_reopen_pending_control_completes_second_open);
    RUN_TEST(world_adapter_close_pending_control_reconciles_epoch_slot_and_diagnostic);
    RUN_TEST(world_adapter_cancel_pending_open_after_disconnect_closes_original_key);
    RUN_TEST(world_adapter_disconnect_does_not_commit_old_open_to_reused_slot);
    RUN_TEST(world_adapter_close_failure_after_disconnect_is_not_misread_as_success);
    RUN_TEST(world_adapter_same_key_pending_close_defers_cross_slot_open);
    RUN_TEST(world_adapter_canceled_open_defers_same_key_cross_slot_open);
    RUN_TEST(world_adapter_rejected_pending_open_releases_connection_before_slot_reuse);
    RUN_TEST(world_transport_open_copies_fixed_pod_entities_independently);
    RUN_TEST(world_transport_bounded_tick_and_shutdown_drain_only_fill_diagnostic_world);
    RUN_TEST(world_transport_local_ack_uses_adapter_exactly_once);
    RUN_TEST(world_transport_local_control_retries_without_new_submit_or_duplicate);
    RUN_TEST(world_transport_publishes_full_delta_and_need_full_from_confirmed_baseline);
    RUN_TEST(world_transport_overload_resumes_the_same_immutable_attempt);
    RUN_TEST(world_transport_terminal_error_releases_attempt_and_counts_drop);
    RUN_TEST(world_transport_two_connections_isolate_diagnostic_world_and_reopen);
    RUN_TEST(world_transport_open_failure_rolls_back_aspect_and_world);
    RUN_TEST(world_adapter_created_rollback_drains_before_network_destroy);
    RUN_TEST(world_adapter_failed_rollback_drains_before_network_destroy);
    RUN_TEST(world_adapter_destroy_clears_pointer_before_network_timeout);
    RUN_TEST(world_transport_destroy_releases_enabled_state);
    RUN_TEST(world_publication_default_off_creates_nothing);
    RUN_TEST(world_publication_runtime_path_gates_on_auth_and_waits_for_ack);
    RUN_TEST(world_publication_snapshot_build_failure_counts_and_recovers);
    RUN_TEST(world_publication_restarted_tick_keeps_publishing);
    RUN_TEST(world_publication_legacy_switch_skips_runtime_notice);
    RUN_TEST(world_publication_survives_adapter_destroy_timeout);
    RUN_TEST(world_publication_reopen_starts_unready_with_new_epoch);
    RUN_TEST(world_publication_notice_overload_recovers_next_tick);
    RUN_TEST(world_publication_level_advance_rebaselines_and_republishes_full);
    RUN_TEST(world_publication_level_advance_resumes_after_submit_overload);
    RUN_TEST(world_publication_level_resyncs_from_session_after_foreign_rebaseline);
    RUN_TEST(world_prediction_slots_exist_only_in_combined_mode);
    RUN_TEST(world_prediction_slots_mirror_each_connection_state);
    RUN_TEST(world_prediction_slot_resets_on_close_and_keeps_its_handle);
    RUN_TEST(world_prediction_tick_publishes_inputs_applied_before_it);
    RUN_TEST(world_prediction_full_carries_the_y_axis_of_each_slot);
    RUN_TEST(world_prediction_unauthenticated_slot_syncs_as_empty);
    RUN_TEST(world_prediction_rejected_pending_open_publishes_a_cleared_slot);
    RUN_TEST(world_prediction_interest_full_keeps_fixed_objects_own_and_near_slots);
    RUN_TEST(world_prediction_interest_full_culls_by_the_2d_distance);
    RUN_TEST(world_prediction_interest_full_culls_by_the_3d_distance);
    RUN_TEST(world_prediction_interest_unset_publishes_every_slot);
    RUN_TEST(world_prediction_interest_unset_leaves_the_reliable_path_unfiltered);
    RUN_TEST(world_prediction_interest_refuses_the_legacy_publish);
    RUN_TEST(interest_culls_refuse_the_legacy_publish);
    RUN_TEST(world_prediction_interest_accepts_the_reliable_publish);
    RUN_TEST(prediction_ids_exist_without_client_view);
    RUN_TEST(prediction_scope_unbound_slot_is_culled);
    RUN_TEST(prediction_scope_unbound_slot_is_culled_reliable);
    RUN_TEST(world_prediction_interest_unslotted_key_sees_only_the_fixed_objects);
    RUN_TEST(world_prediction_interest_reads_the_viewer_from_the_snapshot);
    RUN_TEST(world_reliable_publish_sends_every_tick_in_order);
    RUN_TEST(world_reliable_publish_catches_up_after_overload_without_skipping);
    RUN_TEST(world_reliable_publish_evicts_a_stalled_connection_and_resends_full);
    RUN_TEST(world_reliable_publish_holds_after_an_unacked_full);
    RUN_TEST(world_reliable_publish_caps_unacked_deltas);
    RUN_TEST(world_reliable_publish_releases_the_reader_on_close);
    RUN_TEST(world_reliable_publish_goes_through_the_runtime_adapter);
    RUN_TEST(world_identity_option_is_explicit_and_uses_a_distinct_namespace);
    RUN_TEST(world_reliable_publish_needs_world_replication);
    RUN_TEST(world_reliable_publish_survives_a_restarted_tick);
    RUN_TEST(world_reliable_publish_is_off_by_default);
    RUN_TEST(keyring_file_authenticates_listed_devices);
    RUN_TEST(keyring_reload_revokes_removed_device);
    RUN_TEST(world_prediction_slot_identity_is_the_device_key_id);
    RUN_TEST(world_prediction_interest_enter_leave_reenter_travel_as_deltas);
    RUN_TEST(world_prediction_interest_diagonal_enter_travels_as_a_delta);
    RUN_TEST(world_prediction_interest_reliable_path_culls_by_the_2d_distance);
    RUN_TEST(world_prediction_interest_reliable_culls_every_epoch_per_connection);
    RUN_TEST(keyring_reload_rejects_a_bad_file_and_keeps_the_ring);
    RUN_TEST(keyring_tick_reloads_the_file_on_its_cadence);
    RUN_TEST(enrollment_appends_and_reloads_issued_key_without_losing_external_lines);
    RUN_TEST(enrollment_interleaves_with_two_protocol_writers_without_losing_lines);
    RUN_TEST(enrollment_rejects_disk_full_after_external_append_and_allows_retry);
    RUN_TEST(enrollment_short_write_rolls_back_and_allows_later_issues);
    RUN_TEST(enrollment_eintr_retries_the_single_append_write);
    RUN_TEST(enrollment_first_sync_failure_rolls_back_and_allows_retry);
    RUN_TEST(enrollment_second_sync_failure_keeps_issue_and_disables_later_enrollment);
    RUN_TEST(enrollment_truncate_failure_keeps_partial_record_until_repair_and_restart);
    RUN_TEST(enrollment_external_append_before_truncate_is_unknown_and_preserves_the_line);
    RUN_TEST(enrollment_rollback_failure_is_visible_and_disables_later_enrollment);
    RUN_TEST(enrollment_append_failure_is_visible_and_does_not_consume_the_code);
    RUN_TEST(enrollment_clock_failure_rejects_every_code);
    RUN_TEST(enrollment_codes_reload_is_atomic_and_keeps_redeemed_state);
    RUN_TEST(enrollment_codes_use_the_keyring_reload_cadence);
    RUN_TEST(enrollment_per_ip_limit_rejects_real_connections);
    RUN_TEST(keyring_successor_open_reclaims_a_closing_slot);
    RUN_TEST(keyring_same_nonce_open_is_stale_and_closes_only_the_old_slot);
    RUN_TEST(keyring_start_fails_on_a_bad_file);
    RUN_TEST(keyring_destroy_keeps_the_ring_while_auth_cannot_be_cleared);
    RUN_TEST(keyring_config_needs_exactly_one_key_source);
    RUN_TEST(client_view_snapshot_requires_a_fresh_complete_applied_full);
    RUN_TEST(client_view_anonymous_full_needs_no_identity_component);
    RUN_TEST(client_view_merges_only_the_connections_own_slot);
    RUN_TEST(client_view_pitch_merges_within_the_standing_limits);
    RUN_TEST(client_view_snapshot_reads_only_current_authoritative_merge);
    RUN_TEST(client_view_snapshot_invalidates_on_close_reconnect_and_rebaseline);
    RUN_TEST(client_view_snapshot_rejects_invalid_arguments_and_disabled_view);
    RUN_TEST(level_users_intents_follow_prediction_inputs);
    RUN_TEST(level_users_intents_absent_before_authentication);
    RUN_TEST(level_users_states_fill_the_slot_components);
    RUN_TEST(level_users_disabled_keeps_the_slot_schema);
    RUN_TEST(level_users_character_snapshots_follow_committed_ticks);
    RUN_TEST(level_user_intents_carry_current_authoritative_view);
    RUN_TEST(level_users_queue_drops_the_newest_input);
    RUN_TEST(level_users_invalid_input_cannot_be_committed);
    RUN_TEST(level_users_third_axis_carries_the_interact_button);
    RUN_TEST(level_users_level_unbind_requires_a_new_prediction_epoch);
    RUN_TEST(level_users_context_tick_follows_actual_commit);
    RUN_TEST(level_users_two_slots_publish_and_close_clears_state);
    RUN_TEST(prediction_anonymous_omits_the_key_id_component);
    RUN_TEST(prediction_anonymous_off_keeps_the_key_id_component);
    RUN_TEST(prediction_anonymous_requires_world_replication_and_prediction);
    RUN_TEST(level_user_interest_culls_by_physics_distance);
    RUN_TEST(level_user_interest_zero_radius_does_not_cull_by_physics);
    RUN_TEST(level_user_interest_scope_unbound_slot_is_culled);
    RUN_TEST(level_user_interest_scope_unbound_slot_is_culled_reliable);
    RUN_TEST(level_user_interest_requires_level_users);
    RUN_TEST(interest_cull_fixed_objects_drops_distant_diagnostic_objects);
    RUN_TEST(interest_cull_fixed_objects_requires_a_physical_radius);
    RUN_TEST(prediction_interest_same_group_hides_slots_without_identity);
    RUN_TEST(prediction_interest_same_group_requires_identity_and_no_anonymous_mode);
    RUN_TEST(prediction_interest_same_group_refuses_the_legacy_publish);
    RUN_TEST(prediction_interest_same_group_shares_only_within_the_group);
    RUN_TEST(identity_directory_defers_reclaim_until_pending_close_finishes);
    RUN_TEST(identity_reclaim_moves_aspect_level_watermarks_before_full_baseline);
    RUN_TEST(identity_directory_returns_a_reconnecting_device_to_its_slot);
    RUN_TEST(identity_directory_reclaim_moves_the_client_view_grant);
    RUN_TEST(identity_directory_survives_another_device_passing_through);
    RUN_TEST(identity_directory_save_commit_failure_is_visible);
    RUN_TEST(identity_directory_open_error_is_not_first_run);
    RUN_TEST(identity_directory_rejects_malformed_files_and_recovers);
    RUN_TEST(identity_directory_persists_across_a_restart);
    RUN_TEST(shared_identity_requires_keyring_and_rejects_local_directory);
    RUN_TEST(shared_identity_reconnect_uses_recorded_slot_after_restart);
    RUN_TEST(shared_identity_reclaim_waits_for_pending_close);
    RUN_TEST(shared_identity_default_off_preserves_local_directory_behavior);
    RUN_TEST(shared_identity_busy_retry_is_cadenced_and_recovers);
    RUN_TEST(shared_identity_first_use_busy_recovers_after_lock_release);
    RUN_TEST(shared_identity_first_use_write_fault_recovers);
    RUN_TEST(shared_identity_conflict_does_not_replace_last_good);
    RUN_TEST(shared_identity_trace_is_rate_limited_and_records_recovery);
    RUN_TEST(shared_identity_pending_outcomes_are_retried_or_cleared);
    RUN_TEST(identity_directory_refuses_bad_slots_prefixes_and_hex);
    RUN_TEST(identity_directory_is_saved_on_destroy);
    RUN_TEST(identity_directory_skips_an_unchanged_save);
    RUN_TEST(identity_directory_moves_only_after_authentication);
    RUN_TEST(remote_directory_requires_complete_explicit_configuration);
    RUN_TEST(remote_directory_default_off_preserves_trace_and_lifecycle);
    RUN_TEST(remote_directory_initial_full_precedes_core_listener);
    RUN_TEST(remote_directory_listener_failure_cleans_partial_start);
    RUN_TEST(unauthenticated_device_never_queues_remote_resolve);
    RUN_TEST(remote_directory_disconnect_keeps_device_simulation_running);
    RUN_TEST(remote_directory_core_capacity_full_clears_pending_without_retry);
    RUN_TEST(remote_directory_core_content_conflict_clears_pending_without_retry);
    RUN_TEST(remote_directory_core_temporary_overload_remains_pending_and_retries);
    RUN_TEST(remote_directory_reclaims_preferred_slot_after_async_close);
    RUN_TEST(remote_directory_old_response_cannot_complete_different_session);
    RUN_TEST(remote_directory_runtime_tls_failure_is_visible_and_counted);
    RUN_TEST(prediction_identity_self_only_scopes_each_connection);
    RUN_TEST(prediction_identity_self_only_composes_with_same_group);
    RUN_TEST(prediction_identity_self_only_reliable_culls_every_epoch_per_connection);
    RUN_TEST(prediction_identity_self_only_reliable_reconnect_uses_reclaimed_slot);
    RUN_TEST(prediction_identity_self_only_rejects_invalid_configs);
TEST_MAIN_END()
