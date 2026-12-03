#pragma once

#include <core/types.h>

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CoreAppIdentityDirectoryServer CoreAppIdentityDirectoryServer;

typedef enum CoreAppIdentityDirectoryServerStage {
    CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_NONE = 0,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_INITIALIZATION,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_LOCK,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_READ,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COMMIT,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RECOVERY,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_RESPONSE_SEND,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_STOP,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_STAGE_COUNT
} CoreAppIdentityDirectoryServerStage;

typedef enum CoreAppIdentityDirectoryServerResult {
    CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_NONE = 0,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OK,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_FAILED,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_BUSY,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_CONFLICT,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_RETRY_LATER,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_TIMEOUT,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_OVERLOADED,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_STALE,
    CORE_APP_IDENTITY_DIRECTORY_SERVER_RESULT_COUNT
} CoreAppIdentityDirectoryServerResult;

typedef struct CoreAppIdentityDirectoryServerStageStats {
    u64 ok;
    u64 failed;
    u64 busy;
    u64 conflict;
    u64 retry_later;
    u64 timeout;
    u64 overloaded;
    u64 stale;
} CoreAppIdentityDirectoryServerStageStats;

typedef void (*CoreAppIdentityDirectoryServerDiagnosticFn)(
    void *user, CoreAppIdentityDirectoryServerStage stage,
    CoreAppIdentityDirectoryServerResult result, u64 revision);

typedef struct CoreAppIdentityDirectoryServerConfig {
    const char *bind;
    const char *tls_cert;
    const char *tls_key;
    const char *tls_client_ca;
    const char *storage;
    const char *port_file;
    bool initialize;
    CoreAppIdentityDirectoryServerDiagnosticFn diagnostic;
    void *diagnostic_user;
} CoreAppIdentityDirectoryServerConfig;

typedef struct CoreAppIdentityDirectoryServerStats {
    u64 authenticated;
    u64 resolve_ok;
    u64 snapshots;
    u64 stale_dropped;
    u64 overloaded;
    u64 protocol_errors;
    u64 storage_retries;
    CoreAppIdentityDirectoryServerStageStats initialization;
    CoreAppIdentityDirectoryServerStageStats lock;
    CoreAppIdentityDirectoryServerStageStats read;
    CoreAppIdentityDirectoryServerStageStats commit;
    CoreAppIdentityDirectoryServerStageStats recovery;
    CoreAppIdentityDirectoryServerStageStats response_send;
    CoreAppIdentityDirectoryServerStageStats stop;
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
void core_app_identity_directory_server_set_cleanup_failure_for_test(
    CoreAppIdentityDirectoryServer *server, bool enabled);
bool core_app_identity_directory_server_set_request_journal_for_test(
    CoreAppIdentityDirectoryServer *server, const char *path);
void core_app_identity_directory_server_inject_port_commit_for_test(
    CoreAppIdentityDirectoryServer *server, PlatformAtomicCommitResult result);
#endif

#ifdef __cplusplus
}
#endif
