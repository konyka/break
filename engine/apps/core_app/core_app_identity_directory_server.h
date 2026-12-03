#pragma once

#include <core/types.h>

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CoreAppIdentityDirectoryServer CoreAppIdentityDirectoryServer;
typedef struct CoreAppIdentityDirectoryServerConfig {
    const char *bind;
    const char *tls_cert;
    const char *tls_key;
    const char *tls_client_ca;
    const char *storage;
    const char *port_file;
    bool initialize;
} CoreAppIdentityDirectoryServerConfig;

typedef struct CoreAppIdentityDirectoryServerStats {
    u64 authenticated;
    u64 resolve_ok;
    u64 snapshots;
    u64 stale_dropped;
    u64 overloaded;
    u64 protocol_errors;
    u64 storage_retries;
} CoreAppIdentityDirectoryServerStats;

CoreAppIdentityDirectoryServer *core_app_identity_directory_server_create(
    const CoreAppIdentityDirectoryServerConfig *config);
bool core_app_identity_directory_server_start(CoreAppIdentityDirectoryServer *server);
bool core_app_identity_directory_server_step(CoreAppIdentityDirectoryServer *server,
                                             int timeout_ms);
void core_app_identity_directory_server_request_stop(CoreAppIdentityDirectoryServer *server);
CoreAppIdentityDirectoryServerStats core_app_identity_directory_server_stats(
    const CoreAppIdentityDirectoryServer *server);
bool core_app_identity_directory_server_destroy(CoreAppIdentityDirectoryServer *server);

#ifdef CORE_APP_IDENTITY_DIRECTORY_SERVER_TESTING
#include <network/break_net_adapter.h>
#include "core_app_identity_directory_store.h"
BreakNetReactor *core_app_identity_directory_server_reactor_for_test(
    CoreAppIdentityDirectoryServer *server);
CoreAppIdentityDirectoryStore *core_app_identity_directory_server_store_for_test(
    CoreAppIdentityDirectoryServer *server);
void core_app_identity_directory_server_opened_for_test(
    CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch);
void core_app_identity_directory_server_drained_for_test(
    CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch);
void core_app_identity_directory_server_process_events_for_test(
    CoreAppIdentityDirectoryServer *server);
bool core_app_identity_directory_server_message_for_test(
    CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch, u16 message_id,
    u32 sequence, u64 correlation, const void *data, usize size);
BreakNetSendResult core_app_identity_directory_server_send_stale_resolve_for_test(
    CoreAppIdentityDirectoryServer *server, u64 key, u64 epoch, u64 correlation);
void core_app_identity_directory_server_set_crash_after_commit_for_test(
    CoreAppIdentityDirectoryServer *server, bool enabled);
bool core_app_identity_directory_server_set_request_journal_for_test(
    CoreAppIdentityDirectoryServer *server, const char *path);
void core_app_identity_directory_server_inject_port_commit_for_test(
    CoreAppIdentityDirectoryServer *server, PlatformAtomicCommitResult result);
#endif

#ifdef __cplusplus
}
#endif
