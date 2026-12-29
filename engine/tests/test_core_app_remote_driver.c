#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif

#include "core_app_remote.h"
#include "core_app_network.h"
#include "core_app_remote_voice.h"

#include <audio/audio_extended.h>
#include <ecs/world_delta.h>
#include <ecs/world_snapshot.h>
#include <network/break_net_envelope.h>
#include <network/break_online_aspect.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>

#define DRIVER_SOURCE_IDENTITY UINT64_C(0x1122334455667788)
#define DRIVER_TARGET_IDENTITY UINT64_C(0x2233445566778899)

static u64 driver_now_ms(void) {
    struct timespec now;
    (void)clock_gettime(CLOCK_MONOTONIC, &now);
    return (u64)now.tv_sec * 1000u + (u64)now.tv_nsec / 1000000u;
}

typedef struct VoiceSendFailure {
    u32 calls;
    CoreAppVoice *capture;
    bool lose_on_third;
} VoiceSendFailure;

static bool driver_fail_third_voice(u16 message_id, const void *payload, usize size,
                                    void *user) {
    VoiceSendFailure *state = (VoiceSendFailure *)user;
    (void)payload;
    (void)size;
    if (message_id == BREAK_NET_MESSAGE_ID_CORE_VOICE) {
        state->calls++;
        if (state->lose_on_third && state->calls == 3u) {
            if (core_app_voice_simulate_capture_event(
                    state->capture, AUDIO_CAPTURE_EVENT_DEVICE_LOST) != BREAK_RUNTIME_OK) {
                return false;
            }
            for (u32 i = 0u; i < 1000u; ++i) {
                if (core_app_voice_worker_error(state->capture) == BREAK_RUNTIME_UNAVAILABLE) {
                    return true;
                }
                struct timespec pause = {0, 1000000L};
                (void)nanosleep(&pause, NULL);
            }
            return false;
        }
    }
    return state->calls != 3u;
}

typedef struct RemoteSendReset {
    const char *ready_path;
    u32 calls;
    bool terminal;
    SnowStatus peek_status;
    SnowStatus send_status;
} RemoteSendReset;

static SnowStatus driver_send_after_reset(SnowSocket *socket, const void *data, usize size,
                                          int flags, usize *sent, void *user) {
    RemoteSendReset *state = (RemoteSendReset *)user;
    state->calls++;
    FILE *ready = fopen(state->ready_path, "wb");
    if (!ready || fclose(ready) != 0) return SNOW_ERR_IO;
    u64 deadline = driver_now_ms() + 3000u;
    for (;;) {
        u8 byte = 0u;
        usize received = 0u;
        state->peek_status = SnowSocketRecv(socket, &byte, 1u, MSG_PEEK, &received);
        if (state->peek_status == SNOW_ERR_IO ||
            state->peek_status == SNOW_ERR_CONN_CLOSED ||
            (state->peek_status == SNOW_OK && received == 0u)) {
            state->terminal = true;
            break;
        }
        if (state->peek_status != SNOW_ERR_AGAIN || driver_now_ms() >= deadline) break;
        struct timespec pause = {0, 1000000L};
        (void)nanosleep(&pause, NULL);
    }
    if (!state->terminal) return SNOW_ERR_IO;
    state->send_status = SnowSocketSend(socket, data, size, flags, sent);
    return state->send_status;
}

typedef struct RemoteTraceAfterFire {
    FILE *trace;
    const char *path;
    bool switched;
} RemoteTraceAfterFire;

static bool driver_trace_contains(RemoteTraceAfterFire *state, const char *needle) {
    char text[65536];
    usize size;
    FILE *file;
    if (fflush(state->trace) != 0) return false;
    file = fopen(state->path, "rb");
    if (!file) return false;
    size = fread(text, 1u, sizeof(text) - 1u, file);
    fclose(file);
    text[size] = '\0';
    return strstr(text, needle) != NULL;
}

static SnowStatus driver_send_then_fail_trace(SnowSocket *socket, const void *data,
                                              usize size, int flags, usize *sent,
                                              void *user) {
    RemoteTraceAfterFire *state = (RemoteTraceAfterFire *)user;
    SnowStatus status = SnowSocketSend(socket, data, size, flags, sent);
    if (status == SNOW_OK && !state->switched &&
        driver_trace_contains(state, "event=network_client_fire phase=send")) {
        state->switched = freopen(state->path, "rb", state->trace) != NULL;
    }
    return status;
}

static SnowStatus driver_fail_poller_mod(SnowPoller *poller, SnowSocketFd fd, u32 events,
                                         u64 user_data, void *user) {
    (void)poller;
    (void)fd;
    (void)events;
    (void)user_data;
    u32 *calls = (u32 *)user;
    (*calls)++;
    return SNOW_ERR_INVAL;
}

static int report_check(FILE *report, bool condition, const char *name) {
    fprintf(report, "check %s %s\n", name, condition ? "pass" : "FAIL");
    return condition ? 0 : 1;
}

static bool driver_write_text(const char *path, const char *text) {
    FILE *file = fopen(path, "wb");
    usize length = strlen(text);
    bool ok = file != NULL;
    if (ok) ok = fwrite(text, 1u, length, file) == length;
    if (file && fclose(file) != 0) ok = false;
    return ok;
}

static CoreAppRemoteConfig valid_config(const char *host, u16 port, const char *ca_file) {
    CoreAppRemoteConfig config;
    memset(&config, 0, sizeof(config));
    config.host = host;
    config.port = port;
    config.ca_file = ca_file;
    config.io_timeout_ms = 3000u;
    memcpy(config.key_id, "coreapp1", 8u);
    config.psk[0] = 1u;
    return config;
}

static int self_test(const char *report_path) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    int failures = 0;
    CoreAppRemoteConfig valid = valid_config("localhost", 1u, "ca.pem");
    CoreAppRemoteConfig config;
    CoreAppRemoteClient *client = NULL;
    CoreAppRemoteStats stats;
    CoreAppRemoteCombatState state;
    CoreAppRemoteCombatState zero_state;
    CoreAppRemoteAspectState aspect_state;
    CoreAppRemoteAspectState zero_aspect_state;
    BreakOnlineHandle target_handle = {2u, 1u};
    BreakNetEntityId target = break_aspect_aoi_id(target_handle);
    char host[32];
    char unknown_bindings[1024];
    char level_scenario[1024];
    u16 port;

    failures += report_check(report, core_app_remote_create(NULL) == NULL,
                             "create_null_config");
    config = valid;
    config.host = NULL;
    failures += report_check(report, core_app_remote_create(&config) == NULL,
                             "create_null_host");
    config.host = "";
    failures += report_check(report, core_app_remote_create(&config) == NULL,
                             "create_empty_host");
    config = valid;
    config.port = 0u;
    failures += report_check(report, core_app_remote_create(&config) == NULL,
                             "create_zero_port");
    config = valid;
    config.ca_file = NULL;
    failures += report_check(report, core_app_remote_create(&config) == NULL,
                             "create_null_ca");
    config.ca_file = "";
    failures += report_check(report, core_app_remote_create(&config) == NULL,
                             "create_empty_ca");
    config = valid;
    config.io_timeout_ms = 0u;
    failures += report_check(report, core_app_remote_create(&config) == NULL,
                             "create_zero_timeout");
    config = valid;
    config.cert_file = "client.pem";
    failures += report_check(report, core_app_remote_create(&config) == NULL,
                             "create_cert_without_key");
    config = valid;
    config.key_file = "client.key";
    failures += report_check(report, core_app_remote_create(&config) == NULL,
                             "create_key_without_cert");
    config = valid;
    memset(config.psk, 0, sizeof(config.psk));
    failures += report_check(report, core_app_remote_create(&config) == NULL,
                             "create_zero_psk");
    config = valid;
    config.scenario_path = CORE_APP_TEST_DATA_DIR "/missing-remote.scenario";
    failures += report_check(report, core_app_remote_create(&config) == NULL,
                             "create_missing_scenario_without_io");
    int unknown_path_size = snprintf(unknown_bindings, sizeof(unknown_bindings),
                                     "%s.unknown.bindings", report_path);
    int level_path_size = snprintf(level_scenario, sizeof(level_scenario),
                                   "%s.level.scenario", report_path);
    bool input_fixtures_ok = unknown_path_size > 0 &&
                             (usize)unknown_path_size < sizeof(unknown_bindings) &&
                             level_path_size > 0 &&
                             (usize)level_path_size < sizeof(level_scenario) &&
                             driver_write_text(unknown_bindings,
                                               "version 1\nfrowrad key w 0 1\n") &&
                             driver_write_text(level_scenario,
                                               "core-app-scenario 1\nseed 1\n"
                                               "fixed-dt-ns 16666667\n1 level\n2 quit\n");
    failures += report_check(report, input_fixtures_ok, "create_input_negative_fixtures");
    if (input_fixtures_ok) {
        config = valid;
        config.scenario_path = CORE_APP_TEST_DATA_DIR "/core_app_remote_fire_single.scenario";
        config.input_bindings_path = unknown_bindings;
        failures += report_check(report, core_app_remote_create(&config) == NULL,
                                 "create_unknown_bindings_without_io");
        client = (CoreAppRemoteClient *)&client;
        failures += report_check(report,
                                 core_app_remote_open(&config, &client) ==
                                         BREAK_RUNTIME_INVALID &&
                                     client == NULL,
                                 "open_unknown_bindings_invalid");
        config.input_bindings_path = NULL;
        config.scenario_path = level_scenario;
        failures += report_check(report, core_app_remote_create(&config) == NULL,
                                 "create_remote_level_without_io");
        client = (CoreAppRemoteClient *)&client;
        failures += report_check(report,
                                 core_app_remote_open(&config, &client) ==
                                         BREAK_RUNTIME_INVALID &&
                                     client == NULL,
                                 "open_remote_level_invalid");
        if (driver_write_text(level_scenario,
                              "core-app-scenario 1\nseed 1\n"
                              "fixed-dt-ns 1000000\n2 quit\n")) {
            client = (CoreAppRemoteClient *)&client;
            failures += report_check(report,
                                     core_app_remote_open(&config, &client) ==
                                             BREAK_RUNTIME_INVALID &&
                                         client == NULL,
                                     "open_fixed_dt_mismatch_invalid");
        } else {
            failures += report_check(report, false, "open_fixed_dt_fixture");
        }
        config.scenario_path = CORE_APP_TEST_DATA_DIR "/missing-remote.scenario";
        client = (CoreAppRemoteClient *)&client;
        failures += report_check(report,
                                 core_app_remote_open(&config, &client) ==
                                         BREAK_RUNTIME_INVALID &&
                                     client == NULL,
                                 "open_missing_scenario_invalid");
        config = valid;
        config.port = 0u;
        client = (CoreAppRemoteClient *)&client;
        failures += report_check(report,
                                 core_app_remote_open(&config, &client) ==
                                         BREAK_RUNTIME_INVALID &&
                                     client == NULL,
                                 "open_bad_config_invalid");
        failures += report_check(report,
                                 core_app_remote_open(&valid, NULL) == BREAK_RUNTIME_INVALID,
                                 "open_null_out_invalid");
        client = NULL;
    }
    remove(unknown_bindings);
    remove(level_scenario);

    client = core_app_remote_create(&valid);
    failures += report_check(report, client != NULL, "create_valid_without_io");
    memset(&stats, 0xa5, sizeof(stats));
    core_app_remote_stats(client, &stats);
    for (usize i = 0u; i < sizeof(stats); ++i) {
        if (((const u8 *)&stats)[i] != 0u) {
            failures++;
            fprintf(report, "check initial_stats_zero FAIL\n");
            break;
        }
    }
    failures += report_check(report, core_app_remote_world(client) == NULL,
                             "initial_world_absent");
    memset(&zero_state, 0, sizeof(zero_state));
    memset(&state, 0xa5, sizeof(state));
    failures += report_check(report,
                             !core_app_remote_combat_state(NULL, target, &state) &&
                                 memcmp(&state, &zero_state, sizeof(state)) == 0,
                             "combat_state_null_client_atomic");
    failures += report_check(report,
                             !core_app_remote_combat_state(client, target, NULL) &&
                                 !core_app_remote_combat_state(NULL, target, NULL),
                             "combat_state_null_output");
    memset(&state, 0xa5, sizeof(state));
    failures += report_check(report,
                             !core_app_remote_combat_state(client, target + 1u, &state) &&
                                 memcmp(&state, &zero_state, sizeof(state)) == 0,
                             "combat_state_unknown_target_atomic");
    memset(&state, 0xa5, sizeof(state));
    failures += report_check(report,
                             core_app_remote_combat_state(client, target, &state) &&
                                 state.target == target && state.level == 0u &&
                                 state.transaction == 0u && state.health == 0 &&
                                 state.dead == 0u && state.valid == 0u,
                             "combat_state_known_target_invalid");
    memset(&zero_aspect_state, 0, sizeof(zero_aspect_state));
    memset(&aspect_state, 0xa5, sizeof(aspect_state));
    failures += report_check(report,
                             !core_app_remote_aspect_state(NULL, target, &aspect_state) &&
                                 memcmp(&aspect_state, &zero_aspect_state,
                                        sizeof(aspect_state)) == 0,
                             "aspect_state_null_client_atomic");
    failures += report_check(report,
                             !core_app_remote_aspect_state(client, target, NULL) &&
                                 !core_app_remote_aspect_state(NULL, target, NULL),
                             "aspect_state_null_output");
    memset(&aspect_state, 0xa5, sizeof(aspect_state));
    failures += report_check(report,
                             !core_app_remote_aspect_state(client, target + 1u, &aspect_state) &&
                                 memcmp(&aspect_state, &zero_aspect_state,
                                        sizeof(aspect_state)) == 0,
                             "aspect_state_unknown_target_atomic");
    memset(&aspect_state, 0xa5, sizeof(aspect_state));
    failures += report_check(report,
                             !core_app_remote_aspect_state(client, target, &aspect_state) &&
                                 memcmp(&aspect_state, &zero_aspect_state,
                                        sizeof(aspect_state)) == 0,
                             "aspect_state_without_receiver");
    failures += report_check(report, core_app_remote_connect(NULL) == BREAK_RUNTIME_INVALID,
                             "connect_null");
    failures += report_check(report, core_app_remote_step(NULL) == BREAK_RUNTIME_INVALID,
                             "step_null");
    core_app_remote_stats(client, NULL);
    core_app_remote_destroy(client);
    core_app_remote_destroy(NULL);

    static const struct {
        const char *text;
        const char *host;
        u16 port;
    } valid_endpoints[] = {
        {"localhost:1", "localhost", 1u},
        {"127.0.0.1:65535", "127.0.0.1", 65535u},
        {"[::1]:443", "::1", 443u},
        {"[2001:db8::1]:65534", "2001:db8::1", 65534u},
    };
    for (usize i = 0u; i < sizeof(valid_endpoints) / sizeof(valid_endpoints[0]); ++i) {
        memset(host, 0xa5, sizeof(host));
        port = 0u;
        bool ok = core_app_remote_parse_endpoint(valid_endpoints[i].text, host,
                                                 sizeof(host), &port);
        failures += report_check(report,
                                 ok && strcmp(host, valid_endpoints[i].host) == 0 &&
                                     port == valid_endpoints[i].port,
                                 "endpoint_valid");
    }
    static const char *invalid_endpoints[] = {
        "", "localhost", ":1", "localhost:", "localhost:0", "localhost:65536",
        "localhost:x", "localhost:1x", "localhost:-1", "localhost: 1", "[::1:443",
        "[::1]443", "[::1]:1:2", "::1:443", "[]:1", "[::1]:0", NULL,
    };
    for (usize i = 0u; i < sizeof(invalid_endpoints) / sizeof(invalid_endpoints[0]); ++i) {
        memset(host, 0xa5, sizeof(host));
        port = 77u;
        bool ok = core_app_remote_parse_endpoint(invalid_endpoints[i], host,
                                                 sizeof(host), &port);
        failures += report_check(report, !ok && port == 77u &&
                                     (u8)host[0] == 0xa5u,
                                 "endpoint_invalid_atomic");
    }
    memset(host, 0xa5, sizeof(host));
    port = 77u;
    failures += report_check(report,
                             !core_app_remote_parse_endpoint("localhost:1", host, 5u, &port) &&
                                 port == 77u && (u8)host[0] == 0xa5u,
                             "endpoint_short_output_atomic");
    failures += report_check(report,
                             !core_app_remote_parse_endpoint("localhost:1", NULL, 0u, &port) &&
                                 port == 77u,
                             "endpoint_null_host_atomic");
    fprintf(report, "self_test failures=%d\n", failures);
    fclose(report);
    return failures == 0 ? 0 : 1;
}

static bool wait_port(const char *path, u16 *out_port) {
    u64 deadline = driver_now_ms() + 30000u;
    while (driver_now_ms() < deadline) {
        FILE *file = fopen(path, "rb");
        if (file) {
            unsigned value = 0u;
            int read = fscanf(file, "%u", &value);
            fclose(file);
            if (read == 1 && value > 0u && value <= 65535u) {
                *out_port = (u16)value;
                return true;
            }
        }
        struct timespec pause = {0, 20000000L};
        (void)nanosleep(&pause, NULL);
    }
    return false;
}

static bool report_lacks_combat_business(FILE *report, const char *report_path) {
    if (fflush(report) != 0) return false;
    FILE *input = fopen(report_path, "rb");
    if (!input) return false;
    bool clear = true;
    char line[2048];
    while (fgets(line, sizeof(line), input)) {
        if (strstr(line, "event=network_client_combat ")) {
            clear = false;
            break;
        }
    }
    if (ferror(input) != 0) clear = false;
    if (fclose(input) != 0) clear = false;
    return clear;
}

static bool report_lacks_aspect_business(FILE *report, const char *report_path) {
    if (fflush(report) != 0) return false;
    FILE *input = fopen(report_path, "rb");
    if (!input) return false;
    bool clear = true;
    char line[2048];
    while (fgets(line, sizeof(line), input)) {
        if (strstr(line, "event=network_client_aspect ") ||
            strstr(line, "event=network_client_combat_convergence ") ||
            strstr(line, "event=network_client_combat_aspect_rebaseline ")) {
            clear = false;
            break;
        }
    }
    if (ferror(input) != 0) clear = false;
    if (fclose(input) != 0) clear = false;
    return clear;
}

static int run_auth(const char *port_path, const char *report_path, const char *ca_file) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_auth error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fprintf(report, "remote_auth error=missing_psk\n");
        fclose(report);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError result = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    bool ok = result == BREAK_RUNTIME_OK && stats.welcomes == 1u &&
              stats.session_id != 0u && stats.protocol_errors == 0u &&
              stats.applied_packets == 0u;
    fprintf(report,
            "remote_auth result=%d welcomes=%llu session=%llu protocol_errors=%llu"
            " applied_packets=%llu\n",
            (int)result, (unsigned long long)stats.welcomes,
            (unsigned long long)stats.session_id,
            (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.applied_packets);
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static int run_handshake_failure(const char *port_path, const char *report_path,
                                 const char *ca_file, BreakRuntimeError expected) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_handshake_failure error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError connected = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    BreakRuntimeError rerun = core_app_remote_run(client, 0u, report);
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    bool ok = connected == expected && rerun == BREAK_RUNTIME_FAILED &&
              stats.welcomes == 0u && stats.session_id == 0u &&
              stats.applied_packets == 0u && stats.protocol_errors == 1u;
    fprintf(report,
            "remote_handshake_failure connect=%d rerun=%d welcomes=%llu"
            " session=%llu applied=%llu errors=%llu\n",
            (int)connected, (int)rerun, (unsigned long long)stats.welcomes,
            (unsigned long long)stats.session_id,
            (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.protocol_errors);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static bool parse_target(const char *text, u64 *out) {
    char *end = NULL;
    unsigned long long value;
    if (!text || text[0] == '\0') return false;
    for (const char *p = text; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') return false;
    }
    errno = 0;
    value = strtoull(text, &end, 10);
    if (errno != 0 || !end || *end != '\0' || value == 0u) return false;
    *out = (u64)value;
    return true;
}

static BreakComponentSchemaRegistry *driver_world_schemas(void) {
    static const struct {
        u32 id;
        u32 size;
        u32 alignment;
    } definitions[] = {
        {1u, (u32)sizeof(u32), (u32)_Alignof(u32)},
        {2u, (u32)sizeof(u32), (u32)_Alignof(u32)},
        {3u, (u32)sizeof(f32), (u32)_Alignof(f32)},
        {4u, (u32)sizeof(f32), (u32)_Alignof(f32)},
        {5u, (u32)sizeof(f32), (u32)_Alignof(f32)},
        {6u, (u32)sizeof(u32), (u32)_Alignof(u32)},
    };
    BreakComponentSchemaRegistry *registry = break_schema_registry_create();
    if (!registry) return NULL;
    for (usize i = 0u; i < sizeof(definitions) / sizeof(definitions[0]); ++i) {
        BreakComponentSchema schema;
        memset(&schema, 0, sizeof(schema));
        schema.component_id = definitions[i].id;
        schema.version = 1u;
        schema.size = definitions[i].size;
        schema.alignment = definitions[i].alignment;
        schema.flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES;
        if (break_schema_register(registry, &schema) != BREAK_SCHEMA_OK) {
            break_schema_registry_destroy(registry);
            return NULL;
        }
    }
    return registry;
}

static bool driver_check_world_packet(CoreAppRemoteClient *client,
                                      const BreakComponentSchemaRegistry *registry,
                                      u64 target, FILE *report) {
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    const World *world = core_app_remote_world(client);
    BreakWorldSnapshot *snapshot = world && registry
                                       ? break_world_snapshot_build((World *)world, registry,
                                                                    stats.snapshot_tick)
                                       : NULL;
    bool ok = snapshot && stats.applied_packets == target &&
              break_world_snapshot_id(snapshot) == stats.snapshot_id &&
              break_world_snapshot_tick(snapshot) == stats.snapshot_tick &&
              break_world_snapshot_schema_hash(snapshot) == break_schema_hash(registry) &&
              break_world_snapshot_entity_count(snapshot) == stats.entity_count &&
              break_world_entity_count(world) == stats.entity_count;
    fprintf(report,
            "remote_world_packet target=%llu snapshot_ok=%d applied=%llu"
            " expected_id=%llu actual_id=%llu expected_tick=%llu actual_tick=%llu"
            " entities=%llu\n",
            (unsigned long long)target, ok ? 1 : 0,
            (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.snapshot_id,
            (unsigned long long)(snapshot ? break_world_snapshot_id(snapshot) : 0u),
            (unsigned long long)stats.snapshot_tick,
            (unsigned long long)(snapshot ? break_world_snapshot_tick(snapshot) : 0u),
            (unsigned long long)stats.entity_count);
    break_world_snapshot_release(snapshot);
    return ok;
}

static int run_world(const char *port_path, const char *report_path,
                     const char *ca_file, u64 target, bool reload) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_world error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fprintf(report, "remote_world error=missing_psk\n");
        fclose(report);
        return 2;
    }
    BreakComponentSchemaRegistry *registry = driver_world_schemas();
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError result = client && registry ? core_app_remote_connect(client)
                                                  : BREAK_RUNTIME_OOM;
    CoreAppRemoteStats stats;
    bool packets_ok = registry != NULL;
    memset(&stats, 0, sizeof(stats));
    for (u64 next = 1u; result == BREAK_RUNTIME_OK && next <= target; ++next) {
        result = core_app_remote_run(client, next, report);
        if (result == BREAK_RUNTIME_OK &&
            !driver_check_world_packet(client, registry, next, report)) {
            packets_ok = false;
        }
    }
    if (result == BREAK_RUNTIME_OK && reload) {
        result = core_app_remote_run(client, 0u, report);
    }
    core_app_remote_stats(client, &stats);
    if (reload && result == BREAK_RUNTIME_OK &&
        !driver_check_world_packet(client, registry, stats.applied_packets, report)) {
        packets_ok = false;
    }
    const World *world = core_app_remote_world(client);
    usize world_entities = world ? break_world_entity_count(world) : 0u;
    bool ok = result == BREAK_RUNTIME_OK && packets_ok && stats.welcomes == 1u &&
              stats.session_id != 0u && stats.core_snapshots >= 1u &&
              stats.applied_packets >= target &&
              stats.acks_sent == stats.applied_packets &&
              stats.protocol_errors == 0u && stats.level_generation != 0u &&
              stats.snapshot_id != 0u && stats.snapshot_tick != 0u &&
              stats.entity_count != 0u && world && world_entities == stats.entity_count &&
              stats.tls_mirror_bytes == 0u &&
              stats.plaintext_bytes <= BREAK_NET_ENVELOPE_MAX_SIZE + 4096u &&
              (!reload || (target == 3u && stats.level_rebaselines == 1u &&
                           stats.level_generation == 2u));
    fprintf(report,
            "remote_world result=%d welcomes=%llu session=%llu snapshots=%llu"
            " applied=%llu rebased=%llu acks=%llu need_full=%llu errors=%llu"
            " level=%llu snapshot=%llu tick=%llu entities=%llu world_entities=%lu"
            " tls_mirror=%lu plain=%lu\n",
            (int)result, (unsigned long long)stats.welcomes,
            (unsigned long long)stats.session_id,
            (unsigned long long)stats.core_snapshots,
            (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.level_rebaselines,
            (unsigned long long)stats.acks_sent,
            (unsigned long long)stats.need_full_sent,
            (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.level_generation,
            (unsigned long long)stats.snapshot_id,
            (unsigned long long)stats.snapshot_tick,
            (unsigned long long)stats.entity_count, (unsigned long)world_entities,
            (unsigned long)stats.tls_mirror_bytes, (unsigned long)stats.plaintext_bytes);
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    fclose(report);
    core_app_remote_destroy(client);
    break_schema_registry_destroy(registry);
    return ok ? 0 : 1;
}

static int run_voice_world(const char *port_path, const char *report_path,
                           const char *ca_file, bool threaded) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_voice_world error=port_timeout\n");
        fclose(report);
        return 1;
    }
    AudioSystem *reference = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    CoreAppVoiceConfig voice_config = core_app_voice_default_config(reference,
                                                                     AUDIO_BACKEND_FAKE);
    CoreAppVoice *capture = NULL;
    BreakRuntimeError result = reference
                                   ? core_app_voice_create(&voice_config, &capture)
                                   : BREAK_RUNTIME_OOM;
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    config.voice_capture = capture;
    config.voice_reference = reference;
    config.voice_capture_threaded = threaded;
    if (result == BREAK_RUNTIME_OK &&
        !core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        result = BREAK_RUNTIME_INVALID;
        fprintf(report, "remote_voice_world error=missing_psk\n");
    }
    BreakComponentSchemaRegistry *registry = result == BREAK_RUNTIME_OK
                                                 ? driver_world_schemas()
                                                 : NULL;
    CoreAppRemoteClient *client = result == BREAK_RUNTIME_OK && registry
                                      ? core_app_remote_create(&config)
                                      : NULL;
    if (result == BREAK_RUNTIME_OK) {
        result = client && registry ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    }
    const BreakRuntimeError first = result == BREAK_RUNTIME_OK
                                        ? core_app_remote_run(client, 1u, report)
                                        : result;
    bool packets_ok = registry != NULL;
    if (first == BREAK_RUNTIME_OK &&
        !driver_check_world_packet(client, registry, 1u, report)) {
        packets_ok = false;
    }
    CoreAppRemoteStats after_first;
    memset(&after_first, 0, sizeof(after_first));
    core_app_remote_stats(client, &after_first);
    const BreakRuntimeError second = first == BREAK_RUNTIME_OK
                                         ? core_app_remote_run(client, 2u, report)
                                         : first;
    if (second == BREAK_RUNTIME_OK &&
        !driver_check_world_packet(client, registry, 2u, report)) {
        packets_ok = false;
    }
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    const World *world = core_app_remote_world(client);
    const bool ok = first == BREAK_RUNTIME_OK && second == BREAK_RUNTIME_OK && packets_ok &&
                    stats.welcomes == 1u && stats.applied_packets == 2u &&
                    stats.acks_sent == 2u && stats.protocol_errors == 0u && world &&
                    break_world_entity_count(world) == stats.entity_count &&
                    after_first.voice_frames_sent != 0u &&
                    stats.voice_frames_sent > after_first.voice_frames_sent &&
                    stats.voice_sequence_gaps == 0u && stats.voice_send_failures == 0u;
    fprintf(report,
            "remote_voice_world threaded=%d first=%d second=%d first_sent=%llu sent=%llu"
            " capture=%llu gaps=%llu send_failures=%llu applied=%llu errors=%llu\n",
            threaded ? 1 : 0, (int)first, (int)second,
            (unsigned long long)after_first.voice_frames_sent,
            (unsigned long long)stats.voice_frames_sent,
            (unsigned long long)stats.voice_capture_frames,
            (unsigned long long)stats.voice_sequence_gaps,
            (unsigned long long)stats.voice_send_failures,
            (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.protocol_errors);
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    fclose(report);
    core_app_remote_destroy(client);
    break_schema_registry_destroy(registry);
    core_app_voice_destroy(capture);
    audio_system_destroy(reference);
    return ok ? 0 : 1;
}

static int run_fire(const char *port_path, const char *report_path,
                    const char *ca_file, const char *scenario,
                    const char *bindings, const char *mode) {
    bool reload = strcmp(mode, "fire_reload") == 0;
    bool timeout = strcmp(mode, "fire_timeout") == 0;
    bool eof = strcmp(mode, "fire_eof") == 0;
    bool trace_sent = strcmp(mode, "fire_trace_sent") == 0;
    bool stale = strcmp(mode, "fire_stale") == 0;
    bool zero_frame = strcmp(mode, "fire_zero_frame") == 0;
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_fire error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    config.scenario_path = scenario;
    config.input_bindings_path = bindings;
    if (timeout || eof || trace_sent || stale || zero_frame) config.io_timeout_ms = 1000u;
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fprintf(report, "remote_fire error=missing_psk\n");
        fclose(report);
        return 2;
    }
    char trace_path[1024];
    RemoteTraceAfterFire trace_state;
    memset(&trace_state, 0, sizeof(trace_state));
    FILE *trace = report;
    if (trace_sent) {
        int written = snprintf(trace_path, sizeof(trace_path), "%s.trace", report_path);
        trace = written > 0 && (usize)written < sizeof(trace_path)
                    ? fopen(trace_path, "wb")
                    : NULL;
        trace_state.trace = trace;
        trace_state.path = trace_path;
    }
    CoreAppRemoteClient *client = trace ? core_app_remote_create(&config) : NULL;
    if (trace_sent && client) {
        core_app_remote_set_socket_send_for_test(driver_send_then_fail_trace, &trace_state);
    }
    BreakRuntimeError result = client ? core_app_remote_run(client, 0u, trace)
                                      : BREAK_RUNTIME_OOM;
    if (trace_sent) {
        core_app_remote_set_socket_send_for_test(NULL, NULL);
        if (trace) fclose(trace);
        remove(trace_path);
    }
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    u64 expected = reload ? 2u : 1u;
    bool ok;
    if (trace_sent || stale || zero_frame) {
        ok = (trace_sent ? result == BREAK_RUNTIME_FAILED && trace_state.switched
                         : result == (stale ? BREAK_RUNTIME_STALE : BREAK_RUNTIME_INVALID)) &&
             stats.welcomes == 1u && stats.session_id != 0u &&
             stats.protocol_errors == (trace_sent ? 0u : 1u) &&
             stats.core_snapshots == (trace_sent ? 1u : 2u) &&
             stats.level_generation == 1u && stats.snapshot_tick == 1u &&
             stats.applied_packets == 1u && stats.acks_sent == 1u &&
             stats.fire_edges == 1u && stats.fire_requests_sent == 1u &&
             stats.fire_shot_acks == 0u && stats.fire_pending == 1u &&
             stats.fire_timeouts == 0u && stats.combat_shots == 0u;
    } else if (timeout || eof) {
        ok = (timeout ? result == BREAK_RUNTIME_TIMEOUT
                      : (result == BREAK_RUNTIME_CLOSED || result == BREAK_RUNTIME_FAILED)) &&
             stats.welcomes == 1u && stats.session_id != 0u &&
             stats.protocol_errors == 0u && stats.core_snapshots == 2u &&
             stats.level_generation == 1u && stats.snapshot_tick == 1u &&
             stats.applied_packets == 1u && stats.acks_sent == 1u &&
             stats.fire_edges == 1u && stats.fire_requests_sent == 1u &&
             stats.fire_shot_acks == 0u && stats.fire_pending == 1u &&
             stats.fire_quit_requested == 1u &&
             stats.fire_timeouts == (timeout ? 1u : 0u) &&
             stats.combat_shots == 0u;
    } else {
        ok = result == BREAK_RUNTIME_OK && stats.welcomes == 1u &&
             stats.session_id != 0u && stats.protocol_errors == 0u &&
             stats.core_snapshots == expected + 1u &&
             stats.level_generation == expected && stats.snapshot_tick == expected &&
             stats.applied_packets == expected && stats.acks_sent == expected &&
             stats.level_rebaselines == (reload ? 1u : 0u) &&
             stats.fire_edges == expected && stats.fire_requests_sent == expected &&
             stats.fire_shot_acks == expected && stats.fire_pending == 0u &&
             stats.fire_quit_requested == 1u && stats.fire_timeouts == 0u &&
             stats.combat_duplicates == (reload ? 0u : 1u) &&
             stats.combat_shots == 2u && stats.combat_event_highwater == 2u;
    }
    fprintf(report,
            "remote_fire mode=%s result=%d welcomes=%llu snapshots=%llu level=%llu"
            " tick=%llu applied=%llu rebased=%llu acks=%llu errors=%llu edges=%llu"
            " sent=%llu shot_acks=%llu view_waits=%llu timeouts=%llu pending=%llu quit=%u"
            " duplicates=%llu shots=%llu highwater=%llu\n",
            mode, (int)result,
            (unsigned long long)stats.welcomes,
            (unsigned long long)stats.core_snapshots,
            (unsigned long long)stats.level_generation,
            (unsigned long long)stats.snapshot_tick,
            (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.level_rebaselines,
            (unsigned long long)stats.acks_sent,
            (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.fire_edges,
            (unsigned long long)stats.fire_requests_sent,
            (unsigned long long)stats.fire_shot_acks,
            (unsigned long long)stats.fire_view_waits,
            (unsigned long long)stats.fire_timeouts,
            (unsigned long long)stats.fire_pending,
            (unsigned int)stats.fire_quit_requested,
            (unsigned long long)stats.combat_duplicates,
            (unsigned long long)stats.combat_shots,
            (unsigned long long)stats.combat_event_highwater);
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static int run_failure(const char *port_path, const char *report_path,
                       const char *ca_file) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_failure error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError result = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    BreakRuntimeError first = result;
    BreakRuntimeError second = result;
    if (result == BREAK_RUNTIME_OK) {
        first = core_app_remote_run(client, 0u, report);
        second = core_app_remote_run(client, 1u, report);
    }
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    bool ok = first == BREAK_RUNTIME_INVALID && second == BREAK_RUNTIME_FAILED &&
              stats.applied_packets == 1u && stats.acks_sent == 1u &&
              stats.protocol_errors == 1u && stats.tls_mirror_bytes == 0u &&
              stats.plaintext_bytes == BREAK_NET_ENVELOPE_HEADER_SIZE + 2u;
    fprintf(report,
            "remote_failure first=%d second=%d applied=%llu acks=%llu errors=%llu"
            " mirror=%lu plain=%lu\n",
            (int)first, (int)second, (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.acks_sent,
            (unsigned long long)stats.protocol_errors,
            (unsigned long)stats.tls_mirror_bytes,
            (unsigned long)stats.plaintext_bytes);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static int run_trace_failure(const char *port_path, const char *report_path,
                             const char *ca_file) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_trace_failure error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    FILE *bad_trace = fopen(ca_file, "rb");
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError result = client && bad_trace ? core_app_remote_connect(client)
                                                   : BREAK_RUNTIME_OOM;
    BreakRuntimeError first = result;
    BreakRuntimeError second = result;
    if (result == BREAK_RUNTIME_OK) {
        first = core_app_remote_run(client, 0u, bad_trace);
        second = core_app_remote_run(client, 1u, report);
    }
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    const World *world = core_app_remote_world(client);
    usize world_entities = world ? break_world_entity_count(world) : 0u;
    bool ok = first == BREAK_RUNTIME_FAILED && second == BREAK_RUNTIME_FAILED &&
              stats.applied_packets == 1u && stats.acks_sent == 0u &&
              stats.protocol_errors == 0u && stats.snapshot_id != 0u &&
              stats.snapshot_tick == 1u && stats.entity_count == 1u &&
              world_entities == 1u && stats.tls_mirror_bytes == 0u &&
              stats.plaintext_bytes == 0u;
    fprintf(report,
            "remote_trace_failure first=%d second=%d applied=%llu acks=%llu errors=%llu"
            " snapshot=%llu entities=%llu world_entities=%lu\n",
            (int)first, (int)second, (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.acks_sent,
            (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.snapshot_id,
            (unsigned long long)stats.entity_count, (unsigned long)world_entities);
    if (bad_trace) fclose(bad_trace);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static int run_combat_invalid(const char *port_path, const char *report_path,
                              const char *ca_file) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_combat_invalid error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError connected = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    BreakRuntimeError first = connected;
    BreakRuntimeError second = connected;
    if (connected == BREAK_RUNTIME_OK) {
        first = core_app_remote_run(client, 0u, report);
        second = core_app_remote_run(client, 0u, report);
    }
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    BreakOnlineHandle target_handle = {2u, 1u};
    BreakNetEntityId target = break_aspect_aoi_id(target_handle);
    CoreAppRemoteCombatState state;
    bool state_ok = core_app_remote_combat_state(client, target, &state);
    bool trace_clear = report_lacks_combat_business(report, report_path);
    bool ok = connected == BREAK_RUNTIME_OK && first == BREAK_RUNTIME_INVALID &&
              second == BREAK_RUNTIME_FAILED && stats.welcomes == 1u &&
              stats.core_snapshots == 1u && stats.applied_packets == 0u &&
              stats.protocol_errors == 1u && stats.combat_shots == 0u &&
              stats.combat_damage_events == 0u && stats.combat_death_events == 0u &&
              stats.combat_revive_events == 0u && stats.combat_duplicates == 0u &&
              stats.combat_event_highwater == 0u && stats.combat_target == 0u &&
              stats.combat_health_level == 0u && stats.combat_health == 0 &&
              stats.combat_dead == 0u && stats.combat_health_valid == 0u && state_ok &&
              state.target == target && state.level == 0u && state.transaction == 0u &&
              state.health == 0 && state.valid == 0u && state.dead == 0u && trace_clear;
    fprintf(report,
            "remote_combat_invalid first=%d second=%d applied=%llu errors=%llu"
            " shots=%llu damage=%llu death=%llu revive=%llu duplicates=%llu highwater=%llu"
            " target=%llu health_level=%llu health=%d dead=%u valid=%u state_ok=%d"
            " state_target=%llu state_level=%llu state_transaction=%llu state_health=%d"
            " state_valid=%u state_dead=%u trace_clear=%d\n",
            (int)first, (int)second, (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.combat_shots,
            (unsigned long long)stats.combat_damage_events,
            (unsigned long long)stats.combat_death_events,
            (unsigned long long)stats.combat_revive_events,
            (unsigned long long)stats.combat_duplicates,
            (unsigned long long)stats.combat_event_highwater,
            (unsigned long long)stats.combat_target,
            (unsigned long long)stats.combat_health_level, (int)stats.combat_health,
            (unsigned int)stats.combat_dead, (unsigned int)stats.combat_health_valid,
            (int)state_ok, (unsigned long long)state.target,
            (unsigned long long)state.level, (unsigned long long)state.transaction,
            (int)state.health, (unsigned int)state.valid, (unsigned int)state.dead,
            (int)trace_clear);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static int run_combat_trace_failure(const char *port_path, const char *report_path,
                                    const char *ca_file) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_combat_trace_failure error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    FILE *bad_trace = fopen(ca_file, "rb");
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError connected = client && bad_trace ? core_app_remote_connect(client)
                                                      : BREAK_RUNTIME_OOM;
    BreakRuntimeError first = connected;
    BreakRuntimeError second = connected;
    if (connected == BREAK_RUNTIME_OK) {
        first = core_app_remote_run(client, 0u, bad_trace);
        second = core_app_remote_run(client, 0u, bad_trace);
    }
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    BreakOnlineHandle target_handle = {2u, 1u};
    BreakNetEntityId target = break_aspect_aoi_id(target_handle);
    CoreAppRemoteCombatState state;
    bool state_ok = core_app_remote_combat_state(client, target, &state);
    bool ok = first == BREAK_RUNTIME_FAILED && second == BREAK_RUNTIME_FAILED &&
              stats.applied_packets == 0u && stats.protocol_errors == 0u &&
              stats.combat_damage_events == 1u && stats.combat_event_highwater == 1u &&
              stats.combat_target == target && stats.combat_health == 93 &&
              stats.combat_health_valid == 1u && state_ok && state.valid == 1u &&
              state.level == 1u && state.transaction == 1u && state.health == 93 &&
              state.dead == 0u;
    fprintf(report,
            "remote_combat_trace_failure first=%d second=%d applied=%llu errors=%llu"
            " damage=%llu highwater=%llu target=%llu health=%d valid=%u state_ok=%d"
            " state_level=%llu state_transaction=%llu state_health=%d state_dead=%u\n",
            (int)first, (int)second, (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.combat_damage_events,
            (unsigned long long)stats.combat_event_highwater,
            (unsigned long long)stats.combat_target, (int)stats.combat_health,
            (unsigned int)stats.combat_health_valid, (int)(state_ok ? 1 : 0),
            (unsigned long long)state.level, (unsigned long long)state.transaction,
            (int)state.health, (unsigned int)state.dead);
    if (bad_trace) fclose(bad_trace);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static bool driver_aspect_stats_zero(const CoreAppRemoteStats *stats) {
    return stats->aspect_initializations == 0u && stats->aspect_applied_packets == 0u &&
           stats->aspect_rejected_packets == 0u && stats->aspect_drained_packets == 0u &&
           stats->aspect_duplicate_fragments == 0u && stats->aspect_pending_bytes == 0u &&
           stats->aspect_pending_completions == 0u && stats->aspect_target == 0u &&
           stats->aspect_record_epoch == 0u && stats->aspect_observed_sequence == 0u &&
           stats->aspect_health == 0 && stats->aspect_flags == 0u &&
           stats->aspect_health_valid == 0u && stats->combat_health_sequence == 0u &&
           stats->combat_aspect_converged == 0u && stats->combat_aspect_convergences == 0u &&
           stats->aspect_source_identity == 0u && stats->aspect_target_identity == 0u;
}

static int run_aspect_identity(const char *port_path, const char *report_path,
                               const char *ca_file) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_aspect_identity error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    config.aspect_identity = true;
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError connected = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    BreakRuntimeError first = connected;
    if (connected == BREAK_RUNTIME_OK) first = core_app_remote_run(client, 0u, report);
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    CoreAppRemoteAspectState state;
    CoreAppRemoteAspectState wrong_aspect_state;
    CoreAppRemoteCombatState combat_state;
    CoreAppRemoteCombatState wrong_combat_state;
    bool state_ok = core_app_remote_aspect_state(client, 4294967298u, &state);
    bool wrong_aspect_state_ok =
        core_app_remote_aspect_state(client, DRIVER_TARGET_IDENTITY, &wrong_aspect_state);
    bool combat_state_ok = core_app_remote_combat_state(client, 4294967298u, &combat_state);
    bool wrong_combat_state_ok =
        core_app_remote_combat_state(client, DRIVER_TARGET_IDENTITY, &wrong_combat_state);
    bool ok = connected == BREAK_RUNTIME_OK && first == BREAK_RUNTIME_OK &&
              stats.welcomes == 1u && stats.core_snapshots == 1u &&
              stats.applied_packets == 1u && stats.protocol_errors == 0u &&
              stats.aspect_initializations == 1u && stats.aspect_applied_packets == 3u &&
              stats.aspect_rejected_packets == 0u && stats.aspect_drained_packets == 3u &&
              stats.aspect_duplicate_fragments == 1u && stats.aspect_pending_bytes == 0u &&
              stats.aspect_pending_completions == 0u && stats.aspect_target == 4294967298u &&
              stats.aspect_record_epoch == 2u && stats.aspect_observed_sequence != 0u &&
              stats.aspect_health == 92 && stats.aspect_flags == 0u &&
              stats.aspect_health_valid == 1u &&
              stats.aspect_source_identity == DRIVER_SOURCE_IDENTITY &&
              stats.aspect_target_identity == DRIVER_TARGET_IDENTITY &&
              stats.combat_shots == 1u && stats.combat_damage_events == 2u &&
              stats.combat_death_events == 0u && stats.combat_revive_events == 0u &&
              stats.combat_duplicates == 0u && stats.combat_event_highwater == 3u &&
              stats.combat_target == 4294967298u && stats.combat_health == 92 &&
              stats.combat_health_valid == 1u && stats.combat_health_sequence != 0u &&
              stats.aspect_observed_sequence > stats.combat_health_sequence &&
              stats.combat_aspect_converged == 1u && stats.combat_aspect_convergences == 1u &&
              state_ok && state.target == 4294967298u && state.record_epoch == 2u &&
              state.observed_sequence == stats.aspect_observed_sequence && state.health == 92 &&
              state.flags == 0u && state.valid == 1u &&
              state.source_identity == DRIVER_SOURCE_IDENTITY &&
              state.target_identity == DRIVER_TARGET_IDENTITY && !wrong_aspect_state_ok &&
              combat_state_ok && combat_state.target == 4294967298u &&
              combat_state.health == 92 && combat_state.valid == 1u && !wrong_combat_state_ok;
    fprintf(report,
            "remote_aspect_identity first=%d errors=%llu snapshots=%llu applied=%llu"
            " aspect_initializations=%llu aspect_applied=%llu aspect_rejected=%llu"
            " aspect_drained=%llu duplicates=%llu aspect_target=%llu aspect_record_epoch=%llu"
            " aspect_observed_sequence=%llu aspect_health=%d aspect_flags=%u aspect_valid=%u"
            " source_identity=%llu target_identity=%llu combat_target=%llu combat_health=%d"
            " converged=%llu convergences=%llu state_ok=%d wrong_aspect_state=%d"
            " wrong_combat_state=%d\n",
            (int)first, (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.core_snapshots,
            (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.aspect_initializations,
            (unsigned long long)stats.aspect_applied_packets,
            (unsigned long long)stats.aspect_rejected_packets,
            (unsigned long long)stats.aspect_drained_packets,
            (unsigned long long)stats.aspect_duplicate_fragments,
            (unsigned long long)stats.aspect_target,
            (unsigned long long)stats.aspect_record_epoch,
            (unsigned long long)stats.aspect_observed_sequence,
            (int)stats.aspect_health, (unsigned int)stats.aspect_flags,
            (unsigned int)stats.aspect_health_valid,
            (unsigned long long)stats.aspect_source_identity,
            (unsigned long long)stats.aspect_target_identity,
            (unsigned long long)stats.combat_target, (int)stats.combat_health,
            (unsigned long long)stats.combat_aspect_converged,
            (unsigned long long)stats.combat_aspect_convergences, state_ok ? 1 : 0,
            wrong_aspect_state_ok ? 1 : 0, wrong_combat_state_ok ? 1 : 0);
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static int run_aspect_protocol(const char *port_path, const char *report_path,
                               const char *ca_file, bool early) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_aspect_protocol error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError connected = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    BreakRuntimeError first = connected;
    BreakRuntimeError rerun = connected;
    if (connected == BREAK_RUNTIME_OK) {
        first = core_app_remote_run(client, 0u, report);
        rerun = core_app_remote_run(client, 0u, report);
    }
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    bool trace_clear = report_lacks_combat_business(report, report_path) &&
                       report_lacks_aspect_business(report, report_path);
    bool ok = connected == BREAK_RUNTIME_OK &&
              first == (early ? BREAK_RUNTIME_REJECTED : BREAK_RUNTIME_INVALID) &&
              rerun == BREAK_RUNTIME_FAILED && stats.welcomes == 1u &&
              stats.core_snapshots == (early ? 0u : 1u) && stats.applied_packets == 0u &&
              stats.protocol_errors == 1u && stats.combat_shots == 0u &&
              stats.combat_damage_events == 0u && stats.combat_death_events == 0u &&
              stats.combat_revive_events == 0u && stats.combat_event_highwater == 0u &&
              stats.combat_target == 0u && stats.combat_health_valid == 0u &&
              driver_aspect_stats_zero(&stats) && trace_clear;
    fprintf(report,
            "remote_aspect_protocol mode=%s first=%d rerun=%d errors=%llu snapshots=%llu"
            " applied=%llu aspect_initializations=%llu aspect_applied=%llu aspect_rejected=%llu"
            " aspect_drained=%llu aspect_target=%llu aspect_record_epoch=%llu"
            " aspect_observed_sequence=%llu aspect_health=%d aspect_flags=%u aspect_valid=%u"
            " combat_health_sequence=%llu converged=%llu convergences=%llu trace_clear=%d\n",
            early ? "aspect_early" : "aspect_schema", (int)first, (int)rerun,
            (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.core_snapshots,
            (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.aspect_initializations,
            (unsigned long long)stats.aspect_applied_packets,
            (unsigned long long)stats.aspect_rejected_packets,
            (unsigned long long)stats.aspect_drained_packets,
            (unsigned long long)stats.aspect_target,
            (unsigned long long)stats.aspect_record_epoch,
            (unsigned long long)stats.aspect_observed_sequence,
            (int)stats.aspect_health, (unsigned int)stats.aspect_flags,
            (unsigned int)stats.aspect_health_valid,
            (unsigned long long)stats.combat_health_sequence,
            (unsigned long long)stats.combat_aspect_converged,
            (unsigned long long)stats.combat_aspect_convergences, trace_clear ? 1 : 0);
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static int run_aspect_open_local(const char *port_path, const char *report_path,
                                 const char *ca_file, BreakRuntimeError injected) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_aspect_open_local error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError connected = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    BreakRuntimeError first = connected;
    BreakRuntimeError rerun = connected;
    if (connected == BREAK_RUNTIME_OK) {
        core_app_remote_aspect_open_local_result_for_test(injected);
        first = core_app_remote_run(client, 0u, report);
        rerun = core_app_remote_run(client, 0u, report);
        core_app_remote_aspect_open_local_result_for_test(BREAK_RUNTIME_OK);
    }
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    CoreAppRemoteAspectState state;
    CoreAppRemoteAspectState zero_state;
    memset(&state, 0xa5, sizeof(state));
    memset(&zero_state, 0, sizeof(zero_state));
    bool state_ok = core_app_remote_aspect_state(client, 4294967298u, &state);
    bool trace_clear = report_lacks_combat_business(report, report_path) &&
                       report_lacks_aspect_business(report, report_path);
    bool ok = connected == BREAK_RUNTIME_OK && first == injected &&
              rerun == BREAK_RUNTIME_FAILED && stats.welcomes == 1u &&
              stats.core_snapshots == 1u && stats.applied_packets == 0u &&
              stats.protocol_errors == 0u && stats.combat_shots == 0u &&
              stats.combat_damage_events == 0u && stats.combat_death_events == 0u &&
              stats.combat_revive_events == 0u && stats.combat_event_highwater == 0u &&
              stats.combat_target == 0u && stats.combat_health_valid == 0u &&
              driver_aspect_stats_zero(&stats) && !state_ok &&
              memcmp(&state, &zero_state, sizeof(state)) == 0 && trace_clear;
    fprintf(report,
            "remote_aspect_open_local mode=%s first=%d rerun=%d errors=%llu snapshots=%llu"
            " applied=%llu aspect_initializations=%llu aspect_applied=%llu aspect_rejected=%llu"
            " aspect_drained=%llu aspect_target=%llu aspect_record_epoch=%llu"
            " aspect_observed_sequence=%llu aspect_health=%d aspect_flags=%u aspect_valid=%u"
            " combat_health_sequence=%llu converged=%llu convergences=%llu state_ok=%d"
            " trace_clear=%d\n",
            injected == BREAK_RUNTIME_OOM ? "aspect_open_oom" : "aspect_open_failed",
            (int)first, (int)rerun, (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.core_snapshots,
            (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.aspect_initializations,
            (unsigned long long)stats.aspect_applied_packets,
            (unsigned long long)stats.aspect_rejected_packets,
            (unsigned long long)stats.aspect_drained_packets,
            (unsigned long long)stats.aspect_target,
            (unsigned long long)stats.aspect_record_epoch,
            (unsigned long long)stats.aspect_observed_sequence,
            (int)stats.aspect_health, (unsigned int)stats.aspect_flags,
            (unsigned int)stats.aspect_health_valid,
            (unsigned long long)stats.combat_health_sequence,
            (unsigned long long)stats.combat_aspect_converged,
            (unsigned long long)stats.combat_aspect_convergences, state_ok ? 1 : 0,
            trace_clear ? 1 : 0);
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static int run_aspect_trace_failure(const char *port_path, const char *report_path,
                                    const char *ca_file) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_aspect_trace_failure error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    FILE *bad_trace = fopen(ca_file, "rb");
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError connected = client && bad_trace ? core_app_remote_connect(client)
                                                      : BREAK_RUNTIME_OOM;
    BreakRuntimeError first = connected;
    BreakRuntimeError rerun = connected;
    if (connected == BREAK_RUNTIME_OK) {
        first = core_app_remote_run(client, 0u, bad_trace);
        rerun = core_app_remote_run(client, 0u, bad_trace);
    }
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    CoreAppRemoteAspectState aspect_state;
    memset(&aspect_state, 0, sizeof(aspect_state));
    bool aspect_state_ok = core_app_remote_aspect_state(client, 4294967298u, &aspect_state);
    bool ok = connected == BREAK_RUNTIME_OK && first == BREAK_RUNTIME_FAILED &&
              rerun == BREAK_RUNTIME_FAILED && stats.welcomes == 1u &&
              stats.core_snapshots == 1u && stats.applied_packets == 0u &&
              stats.protocol_errors == 0u && stats.combat_health_valid == 0u &&
              stats.aspect_initializations == 1u && stats.aspect_applied_packets == 1u &&
              stats.aspect_rejected_packets == 0u && stats.aspect_drained_packets == 1u &&
              stats.aspect_pending_bytes == 0u && stats.aspect_pending_completions == 0u &&
              stats.aspect_target == 4294967298u && stats.aspect_record_epoch == 1u &&
              stats.aspect_observed_sequence != 0u && stats.aspect_health == 93 &&
              stats.aspect_flags == 0u && stats.aspect_health_valid == 1u &&
              stats.combat_health_sequence == 0u && stats.combat_aspect_converged == 0u &&
              stats.combat_aspect_convergences == 0u && aspect_state_ok &&
              aspect_state.target == 4294967298u && aspect_state.record_epoch == 1u &&
              aspect_state.observed_sequence == stats.aspect_observed_sequence &&
              aspect_state.health == 93 && aspect_state.flags == 0u &&
              aspect_state.valid == 1u;
    fprintf(report,
            "remote_aspect_trace_failure first=%d rerun=%d errors=%llu applied=%llu"
            " aspect_initializations=%llu aspect_applied=%llu aspect_rejected=%llu"
            " aspect_drained=%llu aspect_target=%llu aspect_record_epoch=%llu"
            " aspect_observed_sequence=%llu aspect_health=%d aspect_flags=%u aspect_valid=%u"
            " combat_health_sequence=%llu converged=%llu convergences=%llu state_ok=%d"
            " state_target=%llu state_epoch=%llu state_sequence=%llu state_health=%d"
            " state_flags=%u state_valid=%u\n",
            (int)first, (int)rerun, (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.aspect_initializations,
            (unsigned long long)stats.aspect_applied_packets,
            (unsigned long long)stats.aspect_rejected_packets,
            (unsigned long long)stats.aspect_drained_packets,
            (unsigned long long)stats.aspect_target,
            (unsigned long long)stats.aspect_record_epoch,
            (unsigned long long)stats.aspect_observed_sequence,
            (int)stats.aspect_health, (unsigned int)stats.aspect_flags,
            (unsigned int)stats.aspect_health_valid,
            (unsigned long long)stats.combat_health_sequence,
            (unsigned long long)stats.combat_aspect_converged,
            (unsigned long long)stats.combat_aspect_convergences, aspect_state_ok ? 1 : 0,
            (unsigned long long)aspect_state.target,
            (unsigned long long)aspect_state.record_epoch,
            (unsigned long long)aspect_state.observed_sequence,
            (int)aspect_state.health, (unsigned int)aspect_state.flags,
            (unsigned int)aspect_state.valid);
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    if (bad_trace) fclose(bad_trace);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static int run_send_failure(const char *port_path, const char *report_path,
                            const char *ca_file) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_send_failure error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    usize ready_size = strlen(port_path) + sizeof(".ready");
    char *ready_path = (char *)malloc(ready_size);
    if (!ready_path) {
        fclose(report);
        return 2;
    }
    snprintf(ready_path, ready_size, "%s.ready", port_path);
    RemoteSendReset reset;
    memset(&reset, 0, sizeof(reset));
    reset.ready_path = ready_path;
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError result = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    BreakRuntimeError first = result;
    BreakRuntimeError second = result;
    if (result == BREAK_RUNTIME_OK) {
        core_app_remote_set_socket_send_for_test(driver_send_after_reset, &reset);
        first = core_app_remote_run(client, 0u, report);
        second = core_app_remote_run(client, 1u, report);
        core_app_remote_set_socket_send_for_test(NULL, NULL);
    }
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    bool ok = first == BREAK_RUNTIME_FAILED && second == BREAK_RUNTIME_FAILED &&
              stats.applied_packets == 1u && stats.acks_sent == 0u &&
              stats.protocol_errors == 0u && stats.tls_mirror_bytes == 0u &&
              stats.plaintext_bytes == 0u && reset.calls == 1u && reset.terminal &&
              reset.send_status != SNOW_OK && reset.send_status != SNOW_ERR_AGAIN;
    fprintf(report,
            "remote_send_failure first=%d second=%d applied=%llu acks=%llu errors=%llu"
            " calls=%u terminal=%d peek=%d send=%d\n",
            (int)first, (int)second, (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.acks_sent,
            (unsigned long long)stats.protocol_errors, reset.calls, reset.terminal ? 1 : 0,
            reset.peek_status, reset.send_status);
    remove(ready_path);
    free(ready_path);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static int run_poller_failure(const char *port_path, const char *report_path,
                              const char *ca_file) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_poller_failure error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    u32 calls = 0u;
    core_app_remote_set_poller_mod_for_test(driver_fail_poller_mod, &calls);
    BreakRuntimeError connected = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    core_app_remote_set_poller_mod_for_test(NULL, NULL);
    BreakRuntimeError rerun = connected == BREAK_RUNTIME_OK
                                  ? BREAK_RUNTIME_OK
                                  : core_app_remote_run(client, 0u, NULL);
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    bool ok = connected == BREAK_RUNTIME_FAILED && rerun == BREAK_RUNTIME_FAILED &&
              calls == 1u && stats.welcomes == 0u && stats.session_id == 0u &&
              stats.applied_packets == 0u && stats.protocol_errors == 0u;
    fprintf(report,
            "remote_poller_failure connect=%d rerun=%d calls=%u welcomes=%llu"
            " applied=%llu errors=%llu\n",
            (int)connected, (int)rerun, calls, (unsigned long long)stats.welcomes,
            (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.protocol_errors);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static BreakRuntimeError driver_voice_frame(CoreAppVoice *capture, AudioSystem *reference) {
    f32 samples[CORE_APP_VOICE_FRAME_FRAMES];
    f32 rendered[CORE_APP_VOICE_FRAME_FRAMES * 2u];
    for (u32 i = 0u; i < CORE_APP_VOICE_FRAME_FRAMES; ++i) samples[i] = 0.25f;
    BreakRuntimeError result = core_app_voice_inject(capture, samples,
                                                     CORE_APP_VOICE_FRAME_FRAMES);
    if (result != BREAK_RUNTIME_OK) return result;
    if (audio_system_render(reference, rendered, CORE_APP_VOICE_FRAME_FRAMES) != AUDIO_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    return core_app_voice_pump(capture, 1u);
}

static int run_voice_drain(const char *port_path, const char *report_path,
                           const char *ca_file) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "voice_drain error=port_timeout\n");
        fclose(report);
        return 1;
    }
    AudioSystem *reference = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    if (!reference) {
        fprintf(report, "voice_drain error=audio_create\n");
        fclose(report);
        return 2;
    }
    CoreAppVoiceConfig voice_config = core_app_voice_default_config(reference,
                                                                     AUDIO_BACKEND_FAKE);
    CoreAppVoice *capture = NULL;
    BreakRuntimeError result = core_app_voice_create(&voice_config, &capture);
    if (result != BREAK_RUNTIME_OK) {
        fprintf(report, "voice_drain error=capture_create result=%d\n", (int)result);
        fclose(report);
        audio_system_destroy(reference);
        return 2;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fprintf(report, "voice_drain error=missing_psk\n");
        fclose(report);
        core_app_voice_destroy(capture);
        audio_system_destroy(reference);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    const BreakRuntimeError first = client ? core_app_remote_run(client, 1u, report)
                                           : BREAK_RUNTIME_OOM;
    if (first == BREAK_RUNTIME_OK) result = core_app_voice_start(capture);
    for (u32 i = 0u; result == BREAK_RUNTIME_OK && i < 8u; ++i) {
        result = driver_voice_frame(capture, reference);
    }
    core_app_remote_set_voice_capture_for_test(client, capture, reference, false);
    const BreakRuntimeError second = result == BREAK_RUNTIME_OK
                                         ? core_app_remote_run(client, 1u, report)
                                         : result;
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    const bool ok = first == BREAK_RUNTIME_OK && second == BREAK_RUNTIME_OK &&
                    stats.protocol_errors == 0u && stats.voice_capture_frames == 8u &&
                    stats.voice_frames_sent == 8u && stats.voice_sequence_gaps == 0u &&
                    stats.voice_send_failures == 0u && stats.voice_relays == 0u;
    fprintf(report,
            "voice_drain first=%d second=%d errors=%llu capture=%llu sent=%llu"
            " gaps=%llu send_failures=%llu relays=%llu\n",
            (int)first, (int)second, (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.voice_capture_frames,
            (unsigned long long)stats.voice_frames_sent,
            (unsigned long long)stats.voice_sequence_gaps,
            (unsigned long long)stats.voice_send_failures,
            (unsigned long long)stats.voice_relays);
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    fclose(report);
    core_app_remote_destroy(client);
    core_app_voice_destroy(capture);
    audio_system_destroy(reference);
    return ok ? 0 : 1;
}

static int run_voice_upload(const char *port_path, const char *report_path,
                            const char *ca_file, bool fail_third_voice,
                            bool lose_capture) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "voice_upload error=port_timeout\n");
        fclose(report);
        return 1;
    }
    AudioSystem *reference = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    if (!reference) {
        fprintf(report, "voice_upload error=audio_create\n");
        fclose(report);
        return 2;
    }
    CoreAppVoiceConfig voice_config = core_app_voice_default_config(reference,
                                                                     AUDIO_BACKEND_FAKE);
    CoreAppVoice *capture = NULL;
    BreakRuntimeError result = core_app_voice_create(&voice_config, &capture);
    if (result != BREAK_RUNTIME_OK) {
        fprintf(report, "voice_upload error=capture_create result=%d\n", (int)result);
        fclose(report);
        audio_system_destroy(reference);
        return 2;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    config.voice_capture = capture;
    config.voice_reference = reference;
    config.voice_capture_threaded = true;
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fprintf(report, "voice_upload error=missing_psk\n");
        fclose(report);
        core_app_voice_destroy(capture);
        audio_system_destroy(reference);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    result = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    VoiceSendFailure send_failure = {0u};
    send_failure.capture = capture;
    send_failure.lose_on_third = lose_capture;
    if (result == BREAK_RUNTIME_OK && (fail_third_voice || lose_capture)) {
        core_app_remote_set_message_send_for_test(driver_fail_third_voice, &send_failure);
    }
    if (result == BREAK_RUNTIME_OK) result = core_app_remote_run(client, 0u, report);
    core_app_remote_set_message_send_for_test(NULL, NULL);
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    const bool normal_ok = result == BREAK_RUNTIME_OK && stats.protocol_errors == 0u &&
                           stats.voice_capture_frames >= 20u &&
                           stats.voice_frames_sent >= 20u &&
                           stats.voice_capture_frames >= stats.voice_frames_sent &&
                           stats.voice_capture_frames - stats.voice_frames_sent <=
                               CORE_APP_VOICE_QUEUE_CAPACITY + 1u &&
                           stats.voice_sequence_gaps == 0u &&
                           stats.voice_send_failures == 0u && stats.voice_relays == 0u;
    const bool failure_ok = result == BREAK_RUNTIME_FAILED && stats.protocol_errors == 0u &&
                            stats.voice_capture_frames >= 3u && stats.voice_frames_sent == 2u &&
                            stats.voice_send_failures == 1u;
    const bool loss_ok = result == BREAK_RUNTIME_UNAVAILABLE && stats.protocol_errors == 0u &&
                         stats.voice_capture_frames >= 3u && stats.voice_frames_sent >= 3u &&
                         stats.voice_capture_frames >= stats.voice_frames_sent &&
                         stats.voice_send_failures == 0u;
    const bool ok = fail_third_voice ? failure_ok : lose_capture ? loss_ok : normal_ok;
    fprintf(report,
            "voice_upload result=%d errors=%llu capture=%llu sent=%llu"
            " gaps=%llu send_failures=%llu relays=%llu worker=%d\n",
            (int)result, (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.voice_capture_frames,
            (unsigned long long)stats.voice_frames_sent,
            (unsigned long long)stats.voice_sequence_gaps,
            (unsigned long long)stats.voice_send_failures,
            (unsigned long long)stats.voice_relays,
            (int)core_app_voice_worker_error(capture));
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    fclose(report);
    core_app_remote_destroy(client);
    core_app_voice_destroy(capture);
    audio_system_destroy(reference);
    return ok ? 0 : 1;
}

static int run_voice_server_stats(const char *port_path, const char *report_path,
                                  const char *ca_file, bool enable_native) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "voice_server error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    config.voice_server_receive = enable_native;
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fprintf(report, "voice_server error=missing_psk\n");
        fclose(report);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError result = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    if (result == BREAK_RUNTIME_OK) result = core_app_remote_run(client, 0u, report);
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    const bool native_ok = enable_native
                               ? stats.voice_server_accepted == 20u &&
                                     stats.voice_server_invalid == 2u &&
                                     stats.voice_server_frames == 20u &&
                                     stats.voice_server_concealed >= 1u &&
                                     stats.voice_server_peak > 5000u
                               : stats.voice_server_accepted == 0u &&
                                     stats.voice_server_invalid == 0u &&
                                     stats.voice_server_frames == 0u &&
                                     stats.voice_server_concealed == 0u &&
                                     stats.voice_server_peak == 0u;
    const bool ok = result == BREAK_RUNTIME_OK && stats.protocol_errors == 0u && native_ok &&
                    stats.voice_relays == 42u && stats.voice_relay_invalid == 1u &&
                    stats.voice_playback_frames == 0u && stats.voice_playback_samples == 0u &&
                    stats.voice_playback_write_failures == 0u;
    fprintf(report,
            "voice_server result=%d errors=%llu relays=%llu relay_invalid=%llu"
            " accepted=%llu invalid=%llu frames=%llu concealed=%llu peak=%llu"
            " playback_frames=%llu playback_samples=%llu write_failures=%llu native_enabled=%d\n",
            (int)result, (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.voice_relays,
            (unsigned long long)stats.voice_relay_invalid,
            (unsigned long long)stats.voice_server_accepted,
            (unsigned long long)stats.voice_server_invalid,
            (unsigned long long)stats.voice_server_frames,
            (unsigned long long)stats.voice_server_concealed,
            (unsigned long long)stats.voice_server_peak,
            (unsigned long long)stats.voice_playback_frames,
            (unsigned long long)stats.voice_playback_samples,
            (unsigned long long)stats.voice_playback_write_failures, enable_native ? 1 : 0);
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static int run_voice_playback(const char *port_path, const char *report_path,
                              const char *ca_file, bool expect_server) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "voice_playback error=port_timeout\n");
        fclose(report);
        return 1;
    }
    AudioSystem *playback = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    if (!playback) {
        fprintf(report, "voice_playback error=audio_create\n");
        fclose(report);
        return 2;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    config.voice_playback = playback;
    config.voice_server_receive = expect_server;
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fprintf(report, "voice_playback error=missing_psk\n");
        fclose(report);
        audio_system_destroy(playback);
        return 2;
    }
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError result = client ? core_app_remote_connect(client) : BREAK_RUNTIME_OOM;
    if (result == BREAK_RUNTIME_OK) result = core_app_remote_run(client, 0u, report);
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    f32 render_peak = 0.0f;
    bool render_ok = true;
    for (u32 chunk = 0u; chunk < 32u; ++chunk) {
        f32 rendered[960];
        if (audio_system_render(playback, rendered, 480u) != AUDIO_OK) {
            render_ok = false;
            break;
        }
        for (u32 i = 0u; i < 960u; ++i) {
            const f32 sample = rendered[i];
            const f32 magnitude = sample < 0.0f ? -sample : sample;
            if (magnitude > render_peak) render_peak = magnitude;
        }
    }
    const bool server_ok = !expect_server ||
                           (stats.voice_server_accepted == 20u &&
                            stats.voice_server_invalid == 2u &&
                            stats.voice_server_frames == 20u &&
                            stats.voice_server_concealed >= 1u &&
                            stats.voice_server_peak > 5000u);
    const bool ok = result == BREAK_RUNTIME_OK && render_ok && server_ok &&
                    stats.protocol_errors == 0u && stats.voice_relays == 42u &&
                    stats.voice_relay_invalid == 1u &&
                    stats.voice_playback_frames >= (expect_server ? 41u : 20u) &&
                    stats.voice_playback_samples == stats.voice_playback_frames * 480u &&
                    stats.voice_playback_write_failures == 0u &&
                    render_peak > (expect_server ? 11000.0f : 5000.0f) / 32768.0f;
    fprintf(report,
            "voice_playback result=%d errors=%llu relays=%llu relay_invalid=%llu"
            " playback_frames=%llu"
            " playback_samples=%llu write_failures=%llu render_peak=%.9g"
            " server_accepted=%llu server_invalid=%llu server_frames=%llu"
            " server_concealed=%llu server_peak=%llu\n",
            (int)result, (unsigned long long)stats.protocol_errors,
            (unsigned long long)stats.voice_relays,
            (unsigned long long)stats.voice_relay_invalid,
            (unsigned long long)stats.voice_playback_frames,
            (unsigned long long)stats.voice_playback_samples,
            (unsigned long long)stats.voice_playback_write_failures, render_peak,
            (unsigned long long)stats.voice_server_accepted,
            (unsigned long long)stats.voice_server_invalid,
            (unsigned long long)stats.voice_server_frames,
            (unsigned long long)stats.voice_server_concealed,
            (unsigned long long)stats.voice_server_peak);
    fprintf(report, "client failures=%d\n", ok ? 0 : 1);
    fclose(report);
    core_app_remote_destroy(client);
    audio_system_destroy(playback);
    return ok ? 0 : 1;
}

static int run_stats_failure(const char *port_path, const char *report_path,
                             const char *ca_file) {
    FILE *report = fopen(report_path, "wb");
    if (!report) return 2;
    u16 port = 0u;
    if (!wait_port(port_path, &port)) {
        fprintf(report, "remote_stats_failure error=port_timeout\n");
        fclose(report);
        return 1;
    }
    CoreAppRemoteConfig config = valid_config("127.0.0.1", port, ca_file);
    if (!core_app_net_take_secret_env("CORE_APP_TEST_PSK", config.psk,
                                      sizeof(config.psk))) {
        fclose(report);
        return 2;
    }
    FILE *bad_trace = fopen(ca_file, "rb");
    CoreAppRemoteClient *client = core_app_remote_create(&config);
    BreakRuntimeError result = client && bad_trace ? core_app_remote_connect(client)
                                                   : BREAK_RUNTIME_OOM;
    BreakRuntimeError first = result;
    BreakRuntimeError second = result;
    BreakRuntimeError third = result;
    if (result == BREAK_RUNTIME_OK) {
        first = core_app_remote_run(client, 1u, NULL);
        if (first == BREAK_RUNTIME_OK) second = core_app_remote_run(client, 1u, bad_trace);
        third = core_app_remote_run(client, 1u, NULL);
    }
    CoreAppRemoteStats stats;
    memset(&stats, 0, sizeof(stats));
    core_app_remote_stats(client, &stats);
    const World *world = core_app_remote_world(client);
    bool ok = first == BREAK_RUNTIME_OK && second == BREAK_RUNTIME_FAILED &&
              third == BREAK_RUNTIME_FAILED && stats.applied_packets == 1u &&
              stats.acks_sent == 1u && stats.protocol_errors == 0u && world &&
              break_world_entity_count(world) == 1u;
    fprintf(report,
            "remote_stats_failure first=%d second=%d third=%d applied=%llu"
            " acks=%llu errors=%llu\n",
            (int)first, (int)second, (int)third,
            (unsigned long long)stats.applied_packets,
            (unsigned long long)stats.acks_sent,
            (unsigned long long)stats.protocol_errors);
    if (bad_trace) fclose(bad_trace);
    fclose(report);
    core_app_remote_destroy(client);
    return ok ? 0 : 1;
}

static bool voice_capture_options_self_test(void) {
    AudioSystem *reference = audio_system_create_ex(AUDIO_BACKEND_FAKE);
    if (!reference) return false;
    CoreAppConfig app_config;
    memset(&app_config, 0, sizeof(app_config));
    app_config.voice_mode = CORE_APP_VOICE_DEVICE;
    app_config.voice_capture_device_name = "break-no-such-input";
    CoreAppVoice *capture = NULL;
    bool ok = core_app_remote_capture_create(&app_config, reference, &capture) ==
                  BREAK_RUNTIME_REJECTED &&
              capture == NULL;
    app_config.voice_capture_device_name = NULL;
    app_config.voice_null_capture = true;
    const BreakRuntimeError result = core_app_remote_capture_create(&app_config, reference,
                                                                     &capture);
    ok = result == BREAK_RUNTIME_OK && capture &&
         strcmp(core_app_voice_capture_backend(capture), "Null") == 0 && ok;
    core_app_voice_destroy(capture);
    app_config.voice_null_capture = false;
    core_app_voice_set_capture_backend_for_test(AUDIO_BACKEND_NULL);
    const BreakRuntimeError fallback = core_app_remote_capture_create(&app_config, reference,
                                                                       &capture);
    core_app_voice_set_capture_backend_for_test(AUDIO_BACKEND_DEFAULT);
    ok = fallback == BREAK_RUNTIME_UNAVAILABLE && capture == NULL && ok;
    audio_system_destroy(reference);
    return ok;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "--voice-playback-self-test") == 0) {
        return core_app_remote_voice_playback_self_test() &&
                       core_app_remote_voice_close_boundary_self_test() &&
                       voice_capture_options_self_test()
                   ? 0
                   : 1;
    }
    if (argc == 2 && strcmp(argv[1], "--prediction-view-self-test") == 0) {
        if (core_app_remote_prediction_view_self_test()) return 0;
        fprintf(stderr,
                "prediction view self-test failed: projection, snapshot invariance, "
                "refresh, or identity fallback fixture mismatch\n");
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "--client-view-self-test") == 0) {
        if (core_app_remote_client_view_self_test()) return 0;
        fprintf(stderr, "client view self-test failed: shared-key or anonymous full mismatch\n");
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "--prediction-context-self-test") == 0) {
        if (core_app_remote_prediction_context_self_test()) return 0;
        fprintf(stderr,
                "prediction context self-test failed: exact-context, rollback/retry, "
                "or first-pending reset fixture mismatch\n");
        return 1;
    }
    if (argc == 3 && strcmp(argv[1], "--self-test") == 0) return self_test(argv[2]);
    if (argc == 6 && strcmp(argv[3], "auth") == 0 && strcmp(argv[4], "--ca") == 0) {
        return run_auth(argv[1], argv[2], argv[5]);
    }
    if (argc == 6 && strcmp(argv[3], "failure") == 0 && strcmp(argv[4], "--ca") == 0) {
        return run_failure(argv[1], argv[2], argv[5]);
    }
    if (argc == 6 && strcmp(argv[3], "trace_failure") == 0 && strcmp(argv[4], "--ca") == 0) {
        return run_trace_failure(argv[1], argv[2], argv[5]);
    }
    if (argc == 6 && strcmp(argv[3], "combat_invalid") == 0 && strcmp(argv[4], "--ca") == 0) {
        return run_combat_invalid(argv[1], argv[2], argv[5]);
    }
    if (argc == 6 && strcmp(argv[3], "combat_trace_failure") == 0 &&
        strcmp(argv[4], "--ca") == 0) {
        return run_combat_trace_failure(argv[1], argv[2], argv[5]);
    }
    if (argc == 6 && strcmp(argv[3], "aspect_identity") == 0 &&
        strcmp(argv[4], "--ca") == 0) {
        return run_aspect_identity(argv[1], argv[2], argv[5]);
    }
    if (argc == 6 && (strcmp(argv[3], "aspect_early") == 0 ||
                      strcmp(argv[3], "aspect_schema") == 0) &&
        strcmp(argv[4], "--ca") == 0) {
        return run_aspect_protocol(argv[1], argv[2], argv[5],
                                   strcmp(argv[3], "aspect_early") == 0);
    }
    if (argc == 6 && (strcmp(argv[3], "aspect_open_oom") == 0 ||
                      strcmp(argv[3], "aspect_open_failed") == 0) &&
        strcmp(argv[4], "--ca") == 0) {
        return run_aspect_open_local(argv[1], argv[2], argv[5],
                                     strcmp(argv[3], "aspect_open_oom") == 0
                                         ? BREAK_RUNTIME_OOM
                                         : BREAK_RUNTIME_FAILED);
    }
    if (argc == 6 && strcmp(argv[3], "aspect_trace_failure") == 0 &&
        strcmp(argv[4], "--ca") == 0) {
        return run_aspect_trace_failure(argv[1], argv[2], argv[5]);
    }
    if (argc == 6 && strcmp(argv[3], "send_failure") == 0 && strcmp(argv[4], "--ca") == 0) {
        return run_send_failure(argv[1], argv[2], argv[5]);
    }
    if (argc == 6 && strcmp(argv[3], "poller_mod") == 0 && strcmp(argv[4], "--ca") == 0) {
        return run_poller_failure(argv[1], argv[2], argv[5]);
    }
    if (argc == 6 && strcmp(argv[3], "stats_failure") == 0 && strcmp(argv[4], "--ca") == 0) {
        return run_stats_failure(argv[1], argv[2], argv[5]);
    }
    if (argc == 6 && strcmp(argv[3], "voice_drain") == 0 && strcmp(argv[4], "--ca") == 0) {
        return run_voice_drain(argv[1], argv[2], argv[5]);
    }
    if (argc == 6 && strcmp(argv[4], "--ca") == 0 &&
        (strcmp(argv[3], "voice_world") == 0 ||
         strcmp(argv[3], "voice_world_threaded") == 0)) {
        return run_voice_world(argv[1], argv[2], argv[5],
                               strcmp(argv[3], "voice_world_threaded") == 0);
    }
    if (argc == 6 && strcmp(argv[4], "--ca") == 0 &&
        (strcmp(argv[3], "voice_upload") == 0 ||
         strcmp(argv[3], "voice_upload_send_failure") == 0 ||
         strcmp(argv[3], "voice_upload_device_lost") == 0)) {
        return run_voice_upload(argv[1], argv[2], argv[5],
                                strcmp(argv[3], "voice_upload_send_failure") == 0,
                                strcmp(argv[3], "voice_upload_device_lost") == 0);
    }
    if (argc == 6 && strcmp(argv[4], "--ca") == 0 &&
        (strcmp(argv[3], "voice_server") == 0 || strcmp(argv[3], "voice_server_off") == 0)) {
        return run_voice_server_stats(argv[1], argv[2], argv[5],
                                      strcmp(argv[3], "voice_server") == 0);
    }
    if (argc == 6 && strcmp(argv[4], "--ca") == 0 &&
        (strcmp(argv[3], "voice_playback") == 0 ||
         strcmp(argv[3], "voice_server_playback") == 0)) {
        return run_voice_playback(argv[1], argv[2], argv[5],
                                  strcmp(argv[3], "voice_server_playback") == 0);
    }
    if (argc == 6 && strcmp(argv[4], "--ca") == 0 &&
        (strcmp(argv[3], "welcome_rejected") == 0 ||
         strcmp(argv[3], "welcome_invalid") == 0)) {
        return run_handshake_failure(argv[1], argv[2], argv[5],
                                     strcmp(argv[3], "welcome_rejected") == 0
                                         ? BREAK_RUNTIME_REJECTED
                                         : BREAK_RUNTIME_INVALID);
    }
    if (argc == 10 && (strcmp(argv[3], "fire") == 0 ||
                       strcmp(argv[3], "fire_reload") == 0 ||
                       strcmp(argv[3], "fire_timeout") == 0 ||
                       strcmp(argv[3], "fire_eof") == 0 ||
                       strcmp(argv[3], "fire_trace_sent") == 0 ||
                       strcmp(argv[3], "fire_stale") == 0 ||
                       strcmp(argv[3], "fire_zero_frame") == 0) &&
        strcmp(argv[4], "--ca") == 0 && strcmp(argv[6], "--scenario") == 0 &&
        strcmp(argv[8], "--input-bindings") == 0) {
        return run_fire(argv[1], argv[2], argv[5], argv[7], argv[9], argv[3]);
    }
    if (argc == 8 && (strcmp(argv[3], "world") == 0 || strcmp(argv[3], "reload") == 0) &&
        strcmp(argv[4], "--ca") == 0 && strcmp(argv[6], "--target") == 0) {
        u64 target = 0u;
        if (!parse_target(argv[7], &target)) return 2;
        return run_world(argv[1], argv[2], argv[5], target,
                         strcmp(argv[3], "reload") == 0);
    }
    fprintf(stderr,
            "usage: test_core_app_remote_driver --self-test REPORT\n"
            "       test_core_app_remote_driver --prediction-view-self-test\n"
            "       test_core_app_remote_driver --client-view-self-test\n"
            "       test_core_app_remote_driver --prediction-context-self-test\n"
            "       test_core_app_remote_driver PORT_FILE REPORT auth --ca PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT world|reload --ca PATH --target N\n"
            "       test_core_app_remote_driver PORT_FILE REPORT"
            " fire|fire_reload|fire_timeout|fire_eof|fire_trace_sent|fire_stale|fire_zero_frame"
            " --ca PATH"
            " --scenario PATH --input-bindings PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT failure --ca PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT trace_failure --ca PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT combat_invalid --ca PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT combat_trace_failure --ca PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT aspect_identity --ca PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT aspect_early|aspect_schema --ca PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT aspect_open_oom|aspect_open_failed --ca PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT aspect_trace_failure --ca PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT send_failure|poller_mod|stats_failure --ca PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT voice_drain|voice_world|voice_world_threaded|voice_upload|voice_upload_send_failure|voice_upload_device_lost|voice_server|voice_playback|voice_server_playback --ca PATH\n"
            "       test_core_app_remote_driver PORT_FILE REPORT welcome_rejected|welcome_invalid --ca PATH\n");
    return 2;
}
