#pragma once

#include <network/break_identity_directory_wire.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum BreakIdentityDirectoryCacheResult {
    BREAK_IDENTITY_DIRECTORY_CACHE_OK = 0,
    BREAK_IDENTITY_DIRECTORY_CACHE_STALE,
    BREAK_IDENTITY_DIRECTORY_CACHE_INVALID,
    BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT
} BreakIdentityDirectoryCacheResult;

#define BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS 8u
typedef struct {
    bool used;
    BreakIdentityDirectoryEpoch epoch;
    u64 revision;
    u8 key_id[8];
    u32 preferred_slot;
} BreakIdentityDirectoryOverlay;
typedef struct BreakIdentityDirectoryCache {
    bool base_valid;
    BreakIdentityDirectorySnapshot base;
    BreakIdentityDirectoryOverlay overlays[BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS];
} BreakIdentityDirectoryCache;

void break_identity_directory_cache_init(BreakIdentityDirectoryCache *cache);
BreakIdentityDirectoryCacheResult break_identity_directory_cache_bootstrap(
    BreakIdentityDirectoryCache *cache,
    const BreakIdentityDirectorySnapshot *snapshot);
BreakIdentityDirectoryCacheResult break_identity_directory_cache_apply_resolve(
    BreakIdentityDirectoryCache *cache,
    const BreakIdentityDirectoryResolveResult *result);
BreakIdentityDirectoryCacheResult break_identity_directory_cache_apply_snapshot(
    BreakIdentityDirectoryCache *cache, BreakIdentityDirectoryStatus status,
    const BreakIdentityDirectorySnapshot *snapshot, bool requested_force_full);
void break_identity_directory_cache_make_snapshot_request(
    const BreakIdentityDirectoryCache *cache,
    BreakIdentityDirectorySnapshotRequest *out_request);
bool break_identity_directory_cache_lookup(
    const BreakIdentityDirectoryCache *cache, const u8 key_id[8],
    u32 *out_preferred_slot);
u32 break_identity_directory_cache_overlay_count(
    const BreakIdentityDirectoryCache *cache);

#ifdef __cplusplus
}
#endif
