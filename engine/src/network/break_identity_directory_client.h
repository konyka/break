#pragma once

#include <network/break_identity_directory_wire.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BreakIdentityDirectoryClient BreakIdentityDirectoryClient;
typedef bool (*BreakIdentityDirectoryClockMsFn)(void *user, u64 *out_ms);
typedef bool (*BreakIdentityDirectoryRandomFn)(void *user, u8 *out, usize size);
typedef struct BreakIdentityDirectoryClientConfig {
    const char *address;
    u16 port;
    const char *ca_file;
    const char *cert_file;
    const char *key_file;
    const char *server_name;
    BreakIdentityDirectoryClockMsFn clock_ms;
    void *clock_user;
    BreakIdentityDirectoryRandomFn random;
    void *random_user;
} BreakIdentityDirectoryClientConfig;

typedef enum BreakIdentityDirectoryClientResult {
    BREAK_IDENTITY_DIRECTORY_CLIENT_OK = 0,
    BREAK_IDENTITY_DIRECTORY_CLIENT_INVALID,
    BREAK_IDENTITY_DIRECTORY_CLIENT_CONNECT_FAILED,
    BREAK_IDENTITY_DIRECTORY_CLIENT_TLS_FAILED,
    BREAK_IDENTITY_DIRECTORY_CLIENT_TIMEOUT,
    BREAK_IDENTITY_DIRECTORY_CLIENT_PROTOCOL_FAILED,
    BREAK_IDENTITY_DIRECTORY_CLIENT_CLOCK_FAILED,
    BREAK_IDENTITY_DIRECTORY_CLIENT_OVERLOAD
} BreakIdentityDirectoryClientResult;

typedef enum BreakIdentityDirectoryClientEventType {
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_NONE = 0,
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_READY,
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_RESOLVE,
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_SNAPSHOT,
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_DISCONNECTED,
    BREAK_IDENTITY_DIRECTORY_CLIENT_EVENT_FAULT
} BreakIdentityDirectoryClientEventType;

typedef struct BreakIdentityDirectoryClientEvent {
    BreakIdentityDirectoryClientEventType type;
    u64 generation;
    u64 correlation;
    BreakIdentityDirectoryClientResult result;
    union {
        BreakIdentityDirectoryResolveResult resolve;
        BreakIdentityDirectorySnapshotResult snapshot;
    } value;
} BreakIdentityDirectoryClientEvent;

BreakIdentityDirectoryClient *break_identity_directory_client_create(
    const BreakIdentityDirectoryClientConfig *config);
void break_identity_directory_client_destroy(BreakIdentityDirectoryClient *client);
BreakIdentityDirectoryClientResult break_identity_directory_client_bootstrap(
    BreakIdentityDirectoryClient *client, BreakIdentityDirectorySnapshot *out_snapshot);
BreakIdentityDirectoryClientResult break_identity_directory_client_step(
    BreakIdentityDirectoryClient *client);
bool break_identity_directory_client_send_resolve(
    BreakIdentityDirectoryClient *client, const u8 key_id[8],
    u32 candidate_slot, u64 *out_correlation);
bool break_identity_directory_client_send_snapshot(
    BreakIdentityDirectoryClient *client,
    const BreakIdentityDirectorySnapshotRequest *request, u64 *out_correlation);
bool break_identity_directory_client_poll_event(
    BreakIdentityDirectoryClient *client, BreakIdentityDirectoryClientEvent *event);

typedef struct BreakIdentityDirectoryClientStats {
    u64 connections;
    u64 reconnects;
    u64 timeouts;
    u64 stale_dropped;
    u64 generation_dropped;
    u64 clock_failures;
    u64 protocol_failures;
    u64 overloads;
    u64 tls_failures;
} BreakIdentityDirectoryClientStats;
BreakIdentityDirectoryClientStats break_identity_directory_client_stats(
    const BreakIdentityDirectoryClient *client);

#ifdef BREAK_NET_TESTING
typedef enum BreakIdentityDirectoryClientStageForTest {
    BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_DISCONNECTED = 0,
    BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_TCP,
    BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_TLS,
    BREAK_IDENTITY_DIRECTORY_CLIENT_STAGE_READY
} BreakIdentityDirectoryClientStageForTest;
BreakIdentityDirectoryClientStageForTest break_identity_directory_client_stage_for_test(
    const BreakIdentityDirectoryClient *client);
int break_identity_directory_client_tls_version_for_test(
    const BreakIdentityDirectoryClient *client);
u64 break_identity_directory_client_generation_for_test(
    const BreakIdentityDirectoryClient *client);
void break_identity_directory_client_exhaust_correlations_for_test(
    BreakIdentityDirectoryClient *client);
void break_identity_directory_client_inject_write_want_for_test(
    BreakIdentityDirectoryClient *client, const int *errors, usize count);
void break_identity_directory_client_inject_read_error_for_test(
    BreakIdentityDirectoryClient *client, int error);
usize break_identity_directory_client_write_count_for_test(
    const BreakIdentityDirectoryClient *client);
const void *break_identity_directory_client_write_buffer_for_test(
    const BreakIdentityDirectoryClient *client, usize index);
usize break_identity_directory_client_write_size_for_test(
    const BreakIdentityDirectoryClient *client, usize index);
const u8 *break_identity_directory_client_write_data_for_test(
    const BreakIdentityDirectoryClient *client, usize index);
void break_identity_directory_client_override_verify_result_for_test(
    BreakIdentityDirectoryClient *client, long result);
bool break_identity_directory_client_process_envelope_for_test(
    BreakIdentityDirectoryClient *client, u64 generation, const void *data, usize size);
bool break_identity_directory_client_queue_event_for_test(
    BreakIdentityDirectoryClient *client, const BreakIdentityDirectoryClientEvent *event);
#endif

#ifdef __cplusplus
}
#endif
