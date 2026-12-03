#pragma once

#include <network/break_identity_directory_cache.h>
#include <network/break_identity_directory_client.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CoreAppIdentityRemote CoreAppIdentityRemote;
typedef enum CoreAppIdentityRemoteResolution {
    CORE_APP_IDENTITY_REMOTE_OK = 0,
    CORE_APP_IDENTITY_REMOTE_PENDING,
    CORE_APP_IDENTITY_REMOTE_CAPACITY_FULL,
    CORE_APP_IDENTITY_REMOTE_CONTENT_CONFLICT,
    CORE_APP_IDENTITY_REMOTE_OVERLOAD
} CoreAppIdentityRemoteResolution;

CoreAppIdentityRemote *core_app_identity_remote_create(
    const BreakIdentityDirectoryClientConfig *config);
void core_app_identity_remote_destroy(CoreAppIdentityRemote *remote);
BreakIdentityDirectoryClientResult core_app_identity_remote_bootstrap(
    CoreAppIdentityRemote *remote);
void core_app_identity_remote_step(CoreAppIdentityRemote *remote);
CoreAppIdentityRemoteResolution core_app_identity_remote_resolve(
    CoreAppIdentityRemote *remote, const u8 key_id[8], u32 candidate_slot,
    u64 session_id, u32 *out_preferred_slot);
void core_app_identity_remote_cancel(
    CoreAppIdentityRemote *remote, const u8 key_id[8], u64 session_id);
bool core_app_identity_remote_lookup(
    const CoreAppIdentityRemote *remote, const u8 key_id[8], u32 *out_preferred_slot);

typedef struct CoreAppIdentityRemoteStats {
    u64 resolve_ok;
    u64 snapshots;
    u64 unchanged;
    u64 pending;
    u64 capacity_terminal;
    u64 content_conflicts;
    u64 cache_stale_dropped;
    BreakIdentityDirectoryClientStats client;
} CoreAppIdentityRemoteStats;
CoreAppIdentityRemoteStats core_app_identity_remote_stats(
    const CoreAppIdentityRemote *remote);

#ifdef CORE_APP_IDENTITY_REMOTE_TESTING
typedef struct CoreAppIdentityRemoteTestOperation {
    bool used;
    bool in_flight;
    u8 key_id[8];
    u32 candidate_slot;
    u64 session_id;
    u64 generation;
    u64 correlation;
} CoreAppIdentityRemoteTestOperation;
typedef struct CoreAppIdentityRemoteTestView {
    CoreAppIdentityRemoteTestOperation watches[8];
    CoreAppIdentityRemoteTestOperation operations[8];
    u32 watch_count;
    u32 operation_count;
    u32 terminal_count;
    u64 tick;
    u32 consecutive_resolves;
    bool snapshot_due;
    bool snapshot_in_flight;
    bool snapshot_force_full;
    u64 snapshot_generation;
    u64 snapshot_correlation;
    bool content_conflict;
    bool overloaded;
    bool backoff_active;
    u64 retry_not_before_ms;
} CoreAppIdentityRemoteTestView;
void core_app_identity_remote_view_for_test(
    const CoreAppIdentityRemote *remote, CoreAppIdentityRemoteTestView *out_view);
BreakIdentityDirectoryClient *core_app_identity_remote_client_for_test(
    CoreAppIdentityRemote *remote);
BreakIdentityDirectoryCache *core_app_identity_remote_cache_for_test(
    CoreAppIdentityRemote *remote);
#endif

#ifdef __cplusplus
}
#endif
