#include "network/break_identity_directory_cache.h"

#include <string.h>

static bool directory_bytes_are_zero(const u8 *bytes, usize size)
{
    for (usize i = 0u; i < size; ++i) {
        if (bytes[i] != 0u) return false;
    }
    return true;
}

static bool directory_valid_status(BreakIdentityDirectoryStatus status)
{
    return (u32)status <= (u32)BREAK_IDENTITY_DIRECTORY_RETRY_LATER;
}

static const BreakIdentityDirectoryRecord *directory_base_record(
    const BreakIdentityDirectorySnapshot *snapshot, const u8 key_id[8])
{
    u32 low = 0u;
    u32 high = snapshot->count;
    while (low < high) {
        u32 middle = low + (high - low) / 2u;
        int comparison = memcmp(snapshot->records[middle].key_id, key_id, 8u);
        if (comparison == 0) return &snapshot->records[middle];
        if (comparison < 0) {
            low = middle + 1u;
        } else {
            high = middle;
        }
    }
    return NULL;
}

static BreakIdentityDirectoryOverlay *directory_overlay(
    BreakIdentityDirectoryCache *cache, const u8 key_id[8])
{
    for (u32 i = 0u; i < BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS; ++i) {
        if (cache->overlays[i].used &&
            memcmp(cache->overlays[i].key_id, key_id, 8u) == 0) {
            return &cache->overlays[i];
        }
    }
    return NULL;
}

static bool directory_valid_full(const BreakIdentityDirectorySnapshot *snapshot)
{
    BreakIdentityDirectoryHash expected_hash;
    if (snapshot == NULL || directory_bytes_are_zero(snapshot->epoch.bytes, 16u) ||
        snapshot->count > BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES ||
        snapshot->revision != snapshot->count) {
        return false;
    }
    for (u32 i = 0u; i < snapshot->count; ++i) {
        const BreakIdentityDirectoryRecord *record = &snapshot->records[i];
        if (directory_bytes_are_zero(record->key_id, 8u) || record->preferred_slot >= 8u ||
            (i != 0u && memcmp(snapshot->records[i - 1u].key_id, record->key_id, 8u) >= 0)) {
            return false;
        }
    }
    return break_identity_directory_compute_hash(
               &snapshot->epoch, snapshot->revision, snapshot->records, snapshot->count,
               &expected_hash) &&
           memcmp(expected_hash.bytes, snapshot->hash.bytes, 32u) == 0;
}

static BreakIdentityDirectoryCacheResult directory_apply_full(
    BreakIdentityDirectoryCache *cache, const BreakIdentityDirectorySnapshot *snapshot)
{
    if (!directory_valid_full(snapshot)) return BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
    if (cache->base_valid) {
        if (memcmp(cache->base.epoch.bytes, snapshot->epoch.bytes, 16u) != 0) {
            return BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
        }
        if (snapshot->revision < cache->base.revision) {
            return BREAK_IDENTITY_DIRECTORY_CACHE_STALE;
        }
        if (snapshot->revision == cache->base.revision &&
            (memcmp(cache->base.hash.bytes, snapshot->hash.bytes, 32u) != 0 ||
             memcmp(cache->base.records, snapshot->records,
                    snapshot->count * sizeof(snapshot->records[0])) != 0)) {
            return BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
        }
        if (snapshot->revision > cache->base.revision) {
            for (u32 i = 0u; i < cache->base.count; ++i) {
                const BreakIdentityDirectoryRecord *record =
                    directory_base_record(snapshot, cache->base.records[i].key_id);
                if (record == NULL ||
                    record->preferred_slot != cache->base.records[i].preferred_slot) {
                    return BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
                }
            }
        }
    }
    for (u32 i = 0u; i < BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS; ++i) {
        const BreakIdentityDirectoryOverlay *overlay = &cache->overlays[i];
        if (overlay->used && overlay->revision <= snapshot->revision) {
            const BreakIdentityDirectoryRecord *record =
                directory_base_record(snapshot, overlay->key_id);
            if (record == NULL || record->preferred_slot != overlay->preferred_slot) {
                return BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
            }
        }
    }
    cache->base = *snapshot;
    cache->base_valid = true;
    for (u32 i = 0u; i < BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS; ++i) {
        BreakIdentityDirectoryOverlay *overlay = &cache->overlays[i];
        if (overlay->used && overlay->revision <= snapshot->revision) {
            memset(overlay, 0, sizeof(*overlay));
        }
    }
    return BREAK_IDENTITY_DIRECTORY_CACHE_OK;
}

void break_identity_directory_cache_init(BreakIdentityDirectoryCache *cache)
{
    if (cache != NULL) memset(cache, 0, sizeof(*cache));
}

BreakIdentityDirectoryCacheResult break_identity_directory_cache_bootstrap(
    BreakIdentityDirectoryCache *cache, const BreakIdentityDirectorySnapshot *snapshot)
{
    if (cache == NULL || snapshot == NULL) return BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
    return directory_apply_full(cache, snapshot);
}

BreakIdentityDirectoryCacheResult break_identity_directory_cache_apply_resolve(
    BreakIdentityDirectoryCache *cache, const BreakIdentityDirectoryResolveResult *result)
{
    const BreakIdentityDirectoryRecord *base_record;
    BreakIdentityDirectoryOverlay *overlay;
    BreakIdentityDirectoryOverlay candidate;
    u32 free_index = BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS;
    if (cache == NULL || result == NULL || !directory_valid_status(result->status)) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
    }
    if (result->status != BREAK_IDENTITY_DIRECTORY_OK) {
        if (result->preferred_slot != 0u ||
            (result->status != BREAK_IDENTITY_DIRECTORY_INVALID &&
             directory_bytes_are_zero(result->key_id, 8u))) {
            return BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
        }
        return BREAK_IDENTITY_DIRECTORY_CACHE_OK;
    }
    if (!cache->base_valid || directory_bytes_are_zero(result->key_id, 8u) ||
        result->preferred_slot >= 8u ||
        result->revision > BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
    }
    if (memcmp(cache->base.epoch.bytes, result->epoch.bytes, 16u) != 0) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
    }
    if (result->revision < cache->base.revision) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_STALE;
    }
    base_record = directory_base_record(&cache->base, result->key_id);
    if (base_record != NULL) {
        return base_record->preferred_slot == result->preferred_slot
                   ? BREAK_IDENTITY_DIRECTORY_CACHE_OK
                   : BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
    }
    overlay = directory_overlay(cache, result->key_id);
    if (overlay != NULL) {
        if (result->revision < overlay->revision) {
            return BREAK_IDENTITY_DIRECTORY_CACHE_STALE;
        }
        if (overlay->preferred_slot != result->preferred_slot) {
            return BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
        }
        if (result->revision > overlay->revision) overlay->revision = result->revision;
        return BREAK_IDENTITY_DIRECTORY_CACHE_OK;
    }
    if (result->revision == cache->base.revision) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
    }
    for (u32 i = 0u; i < BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS; ++i) {
        if (!cache->overlays[i].used) {
            free_index = i;
            break;
        }
    }
    if (free_index == BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
    }
    memset(&candidate, 0, sizeof(candidate));
    candidate.used = true;
    candidate.epoch = result->epoch;
    candidate.revision = result->revision;
    memcpy(candidate.key_id, result->key_id, 8u);
    candidate.preferred_slot = result->preferred_slot;
    cache->overlays[free_index] = candidate;
    return BREAK_IDENTITY_DIRECTORY_CACHE_OK;
}

BreakIdentityDirectoryCacheResult break_identity_directory_cache_apply_snapshot(
    BreakIdentityDirectoryCache *cache, BreakIdentityDirectoryStatus status,
    const BreakIdentityDirectorySnapshot *snapshot, bool requested_force_full)
{
    if (cache == NULL || snapshot == NULL || !directory_valid_status(status) ||
        (status != BREAK_IDENTITY_DIRECTORY_OK &&
         directory_bytes_are_zero(snapshot->epoch.bytes, 16u))) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
    }
    if (status == BREAK_IDENTITY_DIRECTORY_OK) return directory_apply_full(cache, snapshot);
    if (snapshot->count != 0u) return BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
    if (status == BREAK_IDENTITY_DIRECTORY_INVALID) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
    }
    if (status == BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
    }
    if (status == BREAK_IDENTITY_DIRECTORY_RETRY_LATER) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_OK;
    }
    if (!cache->base_valid || requested_force_full ||
        break_identity_directory_cache_overlay_count(cache) != 0u) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
    }
    if (memcmp(cache->base.epoch.bytes, snapshot->epoch.bytes, 16u) != 0) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
    }
    if (snapshot->revision < cache->base.revision) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_STALE;
    }
    if (snapshot->revision != cache->base.revision ||
        memcmp(cache->base.hash.bytes, snapshot->hash.bytes, 32u) != 0) {
        return BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
    }
    return BREAK_IDENTITY_DIRECTORY_CACHE_OK;
}

void break_identity_directory_cache_make_snapshot_request(
    const BreakIdentityDirectoryCache *cache,
    BreakIdentityDirectorySnapshotRequest *out_request)
{
    if (out_request == NULL) return;
    memset(out_request, 0, sizeof(*out_request));
    out_request->force_full = true;
    if (cache == NULL || !cache->base_valid) return;
    out_request->epoch = cache->base.epoch;
    out_request->known_revision = cache->base.revision;
    out_request->known_hash = cache->base.hash;
    out_request->force_full = break_identity_directory_cache_overlay_count(cache) != 0u;
}

bool break_identity_directory_cache_lookup(
    const BreakIdentityDirectoryCache *cache, const u8 key_id[8],
    u32 *out_preferred_slot)
{
    const BreakIdentityDirectoryRecord *record;
    if (cache == NULL || key_id == NULL || !cache->base_valid) return false;
    for (u32 i = 0u; i < BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS; ++i) {
        if (cache->overlays[i].used &&
            memcmp(cache->overlays[i].key_id, key_id, 8u) == 0) {
            if (out_preferred_slot != NULL) {
                *out_preferred_slot = cache->overlays[i].preferred_slot;
            }
            return true;
        }
    }
    record = directory_base_record(&cache->base, key_id);
    if (record == NULL) return false;
    if (out_preferred_slot != NULL) *out_preferred_slot = record->preferred_slot;
    return true;
}

u32 break_identity_directory_cache_overlay_count(const BreakIdentityDirectoryCache *cache)
{
    u32 count = 0u;
    if (cache == NULL) return 0u;
    for (u32 i = 0u; i < BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS; ++i) {
        if (cache->overlays[i].used) ++count;
    }
    return count;
}
