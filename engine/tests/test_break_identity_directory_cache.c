#include "test_framework.h"

#include <network/break_identity_directory_cache.h>

#include <string.h>

static void fill_test_epoch(BreakIdentityDirectoryEpoch *epoch)
{
    for (u32 i = 0u; i < 16u; ++i) epoch->bytes[i] = (u8)i;
}

static BreakIdentityDirectorySnapshot make_full(u64 revision, u32 count)
{
    BreakIdentityDirectorySnapshot full;
    memset(&full, 0, sizeof(full));
    if (revision != count || count > 1024u) abort();
    fill_test_epoch(&full.epoch);
    full.revision = revision;
    full.count = count;
    for (u32 i = 0u; i < count; ++i) {
        memcpy(full.records[i].key_id, "device0a", 8u);
        full.records[i].key_id[7] = (u8)('a' + i);
        full.records[i].preferred_slot = i % 8u;
    }
    if (!break_identity_directory_compute_hash(
            &full.epoch, full.revision, full.records, full.count, &full.hash)) {
        abort();
    }
    return full;
}

static BreakIdentityDirectoryResolveResult make_resolve(
    u64 revision, const u8 key_id[8], u32 preferred_slot)
{
    BreakIdentityDirectoryResolveResult result;
    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    result.preferred_slot = preferred_slot;
    result.revision = revision;
    memcpy(result.key_id, key_id, 8u);
    fill_test_epoch(&result.epoch);
    return result;
}

static bool refresh_hash(BreakIdentityDirectorySnapshot *snapshot)
{
    return break_identity_directory_compute_hash(
        &snapshot->epoch, snapshot->revision, snapshot->records, snapshot->count,
        &snapshot->hash);
}

static void assert_cache_unchanged(const BreakIdentityDirectoryCache *cache,
                                   const BreakIdentityDirectoryCache *before)
{
    ASSERT_TRUE(memcmp(cache, before, sizeof(*cache)) == 0);
}

TEST(delayed_full_preserves_newer_overlay)
{
    BreakIdentityDirectoryCache cache;
    break_identity_directory_cache_init(&cache);
    BreakIdentityDirectorySnapshot full5 = make_full(5u, 5u);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full5),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    BreakIdentityDirectoryResolveResult resolve_f =
        make_resolve(6u, (const u8 *)"device0f", 5u);
    BreakIdentityDirectoryResolveResult resolve_g =
        make_resolve(7u, (const u8 *)"device0g", 6u);
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &resolve_f),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &resolve_g),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    BreakIdentityDirectorySnapshot full6 = make_full(6u, 6u);
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &full6, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(&cache), 1u);
    u32 preferred = 99u;
    ASSERT_TRUE(break_identity_directory_cache_lookup(
        &cache, (const u8 *)"device0g", &preferred));
    ASSERT_EQ(preferred, 6u);
    BreakIdentityDirectorySnapshot full7 = make_full(7u, 7u);
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &full7, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(&cache), 0u);
    ASSERT_TRUE(break_identity_directory_cache_lookup(
        &cache, (const u8 *)"device0g", &preferred));
    ASSERT_EQ(preferred, 6u);
}

TEST(snapshot_request_uses_base_identity_and_forces_for_overlays)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectorySnapshotRequest request;
    BreakIdentityDirectorySnapshot full2 = make_full(2u, 2u);
    BreakIdentityDirectoryResolveResult resolve_c =
        make_resolve(3u, (const u8 *)"device0c", 2u);
    memset(&request, 0xa5, sizeof(request));
    break_identity_directory_cache_make_snapshot_request(NULL, &request);
    ASSERT_TRUE(request.force_full);
    ASSERT_EQ(request.known_revision, 0u);
    break_identity_directory_cache_init(&cache);
    break_identity_directory_cache_make_snapshot_request(&cache, &request);
    ASSERT_TRUE(request.force_full);
    ASSERT_EQ(request.known_revision, 0u);
    for (u32 i = 0u; i < 16u; ++i) ASSERT_EQ(request.epoch.bytes[i], 0u);
    for (u32 i = 0u; i < 32u; ++i) ASSERT_EQ(request.known_hash.bytes[i], 0u);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full2),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    break_identity_directory_cache_make_snapshot_request(&cache, &request);
    ASSERT_FALSE(request.force_full);
    ASSERT_EQ(request.known_revision, 2u);
    ASSERT_TRUE(memcmp(request.epoch.bytes, full2.epoch.bytes, 16u) == 0);
    ASSERT_TRUE(memcmp(request.known_hash.bytes, full2.hash.bytes, 32u) == 0);
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &resolve_c),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    break_identity_directory_cache_make_snapshot_request(&cache, &request);
    ASSERT_TRUE(request.force_full);
    ASSERT_EQ(request.known_revision, 2u);
}

TEST(bootstrap_rejects_zero_epoch_on_empty_cache)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot valid = make_full(0u, 0u);
    BreakIdentityDirectorySnapshot invalid = valid;
    break_identity_directory_cache_init(&cache);
    memset(invalid.epoch.bytes, 0, sizeof(invalid.epoch.bytes));
    ASSERT_TRUE(refresh_hash(&invalid));
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &invalid),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &valid),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
}

TEST(bootstrap_rejects_zero_epoch_on_populated_cache)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot valid = make_full(1u, 1u);
    BreakIdentityDirectorySnapshot invalid = valid;
    break_identity_directory_cache_init(&cache);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &valid),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    memset(invalid.epoch.bytes, 0, sizeof(invalid.epoch.bytes));
    ASSERT_TRUE(refresh_hash(&invalid));
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &invalid),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);
}

TEST(snapshot_result_rejects_zero_epoch)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot full0 = make_full(0u, 0u);
    break_identity_directory_cache_init(&cache);
    memset(full0.epoch.bytes, 0, sizeof(full0.epoch.bytes));
    ASSERT_TRUE(refresh_hash(&full0));
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &full0, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);
}

TEST(full_revision_regression_is_stale_and_transactional)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot full5 = make_full(5u, 5u);
    BreakIdentityDirectorySnapshot full4 = make_full(4u, 4u);
    break_identity_directory_cache_init(&cache);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full5),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &full4, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_STALE);
    assert_cache_unchanged(&cache, &before);
}

TEST(full_epoch_change_is_conflict_and_transactional)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot full5 = make_full(5u, 5u);
    BreakIdentityDirectorySnapshot changed = make_full(6u, 6u);
    break_identity_directory_cache_init(&cache);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full5),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    changed.epoch.bytes[0] ^= 0x80u;
    ASSERT_TRUE(refresh_hash(&changed));
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &changed, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT);
    assert_cache_unchanged(&cache, &before);
}

TEST(full_same_revision_different_content_is_conflict_and_transactional)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot full5 = make_full(5u, 5u);
    BreakIdentityDirectorySnapshot changed = full5;
    break_identity_directory_cache_init(&cache);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full5),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    changed.records[2].preferred_slot = 7u;
    ASSERT_TRUE(refresh_hash(&changed));
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &changed, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT);
    assert_cache_unchanged(&cache, &before);
    changed = full5;
    changed.hash.bytes[0] ^= 1u;
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &changed, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);
}

TEST(full_must_cover_old_base_and_due_overlays)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot full5 = make_full(5u, 5u);
    BreakIdentityDirectorySnapshot missing_base = make_full(6u, 6u);
    BreakIdentityDirectorySnapshot missing_overlay;
    BreakIdentityDirectoryResolveResult resolve_f =
        make_resolve(6u, (const u8 *)"device0f", 5u);
    break_identity_directory_cache_init(&cache);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full5),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    memmove(&missing_base.records[0], &missing_base.records[1],
            5u * sizeof(missing_base.records[0]));
    memcpy(missing_base.records[5].key_id, "device0g", 8u);
    missing_base.records[5].preferred_slot = 6u;
    ASSERT_TRUE(refresh_hash(&missing_base));
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &missing_base, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT);
    assert_cache_unchanged(&cache, &before);

    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &resolve_f),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    missing_overlay = make_full(6u, 6u);
    memcpy(missing_overlay.records[5].key_id, "device0g", 8u);
    missing_overlay.records[5].preferred_slot = 6u;
    ASSERT_TRUE(refresh_hash(&missing_overlay));
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &missing_overlay, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT);
    assert_cache_unchanged(&cache, &before);
}

TEST(full_rejects_noncanonical_records_and_bad_hash_without_mutation)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot full2 = make_full(2u, 2u);
    BreakIdentityDirectorySnapshot invalid;
    break_identity_directory_cache_init(&cache);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full2),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);

    invalid = full2;
    invalid.revision = 1u;
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &invalid),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);

    invalid = full2;
    invalid.records[1] = invalid.records[0];
    ASSERT_TRUE(refresh_hash(&invalid));
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &invalid, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);

    invalid = full2;
    memset(invalid.records[0].key_id, 0, 8u);
    ASSERT_TRUE(refresh_hash(&invalid));
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &invalid, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);

    invalid = full2;
    invalid.records[0].preferred_slot = 8u;
    ASSERT_TRUE(refresh_hash(&invalid));
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &invalid, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);

    invalid = full2;
    invalid.count = BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES + 1u;
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_OK, &invalid, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);
}

TEST(resolve_merges_only_its_key_and_preserves_immutable_values)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot full2 = make_full(2u, 2u);
    BreakIdentityDirectoryResolveResult result;
    u32 preferred = 99u;
    break_identity_directory_cache_init(&cache);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full2),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);

    result = make_resolve(2u, (const u8 *)"device0a", 0u);
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(&cache), 0u);

    result = make_resolve(3u, (const u8 *)"device0c", 2u);
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(&cache), 1u);
    ASSERT_TRUE(break_identity_directory_cache_lookup(
        &cache, (const u8 *)"device0c", &preferred));
    ASSERT_EQ(preferred, 2u);
    ASSERT_TRUE(break_identity_directory_cache_lookup(
        &cache, (const u8 *)"device0a", &preferred));
    ASSERT_EQ(preferred, 0u);
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(&cache), 1u);

    result = make_resolve(2u, (const u8 *)"device0c", 2u);
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_STALE);
    assert_cache_unchanged(&cache, &before);

    result = make_resolve(4u, (const u8 *)"device0c", 7u);
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT);
    assert_cache_unchanged(&cache, &before);

    result = make_resolve(3u, (const u8 *)"device0a", 7u);
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT);
    assert_cache_unchanged(&cache, &before);
}

TEST(resolve_epoch_revision_shape_and_overlay_capacity_are_checked)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot full0 = make_full(0u, 0u);
    BreakIdentityDirectoryResolveResult result;
    break_identity_directory_cache_init(&cache);
    result = make_resolve(1u, (const u8 *)"device0a", 0u);
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full0),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);

    for (u32 i = 0u; i < BREAK_IDENTITY_DIRECTORY_MAX_OVERLAYS; ++i) {
        u8 key[8];
        memcpy(key, "device0a", 8u);
        key[7] = (u8)('a' + i);
        result = make_resolve(i + 1u, key, i);
        ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
                  BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    }
    ASSERT_EQ(break_identity_directory_cache_overlay_count(&cache), 8u);
    result = make_resolve(9u, (const u8 *)"device0z", 7u);
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);

    result = make_resolve(9u, (const u8 *)"device0z", 8u);
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);

    result = make_resolve(9u, (const u8 *)"device0z", 7u);
    result.epoch.bytes[0] ^= 1u;
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT);
    assert_cache_unchanged(&cache, &before);
}

TEST(error_resolve_responses_never_mutate_cache)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot full1 = make_full(1u, 1u);
    BreakIdentityDirectoryResolveResult result;
    break_identity_directory_cache_init(&cache);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full1),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    for (u32 status = BREAK_IDENTITY_DIRECTORY_UNCHANGED;
         status <= BREAK_IDENTITY_DIRECTORY_RETRY_LATER; ++status) {
        result = make_resolve(1u, (const u8 *)"device0z", 0u);
        result.status = (BreakIdentityDirectoryStatus)status;
        if (status == BREAK_IDENTITY_DIRECTORY_INVALID) memset(result.key_id, 0, 8u);
        before = cache;
        ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
                  BREAK_IDENTITY_DIRECTORY_CACHE_OK);
        assert_cache_unchanged(&cache, &before);
    }
    result = make_resolve(2u, (const u8 *)"device0z", 7u);
    result.status = (BreakIdentityDirectoryStatus)99u;
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &result),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);
}

TEST(unchanged_requires_no_force_no_overlay_and_exact_identity)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot full2 = make_full(2u, 2u);
    BreakIdentityDirectorySnapshot header;
    BreakIdentityDirectoryResolveResult overlay =
        make_resolve(3u, (const u8 *)"device0c", 2u);
    break_identity_directory_cache_init(&cache);
    memset(&header, 0, sizeof(header));
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_UNCHANGED, &header, false),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full2),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    memset(&header, 0, sizeof(header));
    header.epoch = full2.epoch;
    header.revision = full2.revision;
    header.hash = full2.hash;
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_UNCHANGED, &header, false),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    assert_cache_unchanged(&cache, &before);

    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_UNCHANGED, &header, true),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);

    header.count = 1u;
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_UNCHANGED, &header, false),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);
    header.count = 0u;

    header.revision = 1u;
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_UNCHANGED, &header, false),
              BREAK_IDENTITY_DIRECTORY_CACHE_STALE);
    assert_cache_unchanged(&cache, &before);
    header.revision = 3u;
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_UNCHANGED, &header, false),
              BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT);
    assert_cache_unchanged(&cache, &before);
    header.revision = 2u;

    header.hash.bytes[0] ^= 1u;
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_UNCHANGED, &header, false),
              BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT);
    assert_cache_unchanged(&cache, &before);
    header.hash = full2.hash;

    header.epoch.bytes[0] ^= 1u;
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_UNCHANGED, &header, false),
              BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT);
    assert_cache_unchanged(&cache, &before);
    header.epoch = full2.epoch;

    ASSERT_EQ(break_identity_directory_cache_apply_resolve(&cache, &overlay),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_UNCHANGED, &header, false),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);
}

TEST(snapshot_only_retry_later_is_transient)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot header = make_full(0u, 0u);
    break_identity_directory_cache_init(&cache);

    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_INVALID, &header, false),
              BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
    assert_cache_unchanged(&cache, &before);

    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL, &header, false),
              BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT);
    assert_cache_unchanged(&cache, &before);

    before = cache;
    ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                  &cache, BREAK_IDENTITY_DIRECTORY_RETRY_LATER, &header, false),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    assert_cache_unchanged(&cache, &before);
}

TEST(snapshot_error_statuses_require_empty_records_and_never_mutate)
{
    BreakIdentityDirectoryCache cache;
    BreakIdentityDirectoryCache before;
    BreakIdentityDirectorySnapshot full1 = make_full(1u, 1u);
    break_identity_directory_cache_init(&cache);
    ASSERT_EQ(break_identity_directory_cache_bootstrap(&cache, &full1),
              BREAK_IDENTITY_DIRECTORY_CACHE_OK);
    for (u32 status = BREAK_IDENTITY_DIRECTORY_INVALID;
         status <= BREAK_IDENTITY_DIRECTORY_RETRY_LATER; ++status) {
        before = cache;
        ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                      &cache, (BreakIdentityDirectoryStatus)status, &full1, false),
                  BREAK_IDENTITY_DIRECTORY_CACHE_INVALID);
        assert_cache_unchanged(&cache, &before);
        full1.count = 0u;
        before = cache;
        BreakIdentityDirectoryCacheResult expected = BREAK_IDENTITY_DIRECTORY_CACHE_OK;
        if (status == BREAK_IDENTITY_DIRECTORY_INVALID) {
            expected = BREAK_IDENTITY_DIRECTORY_CACHE_INVALID;
        } else if (status == BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL) {
            expected = BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT;
        }
        ASSERT_EQ(break_identity_directory_cache_apply_snapshot(
                      &cache, (BreakIdentityDirectoryStatus)status, &full1, false),
                  expected);
        assert_cache_unchanged(&cache, &before);
        full1.count = 1u;
    }
}

TEST(lookup_and_count_handle_empty_and_null_without_false_success)
{
    BreakIdentityDirectoryCache cache;
    u32 preferred = 77u;
    break_identity_directory_cache_init(&cache);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(NULL), 0u);
    ASSERT_EQ(break_identity_directory_cache_overlay_count(&cache), 0u);
    ASSERT_FALSE(break_identity_directory_cache_lookup(
        &cache, (const u8 *)"device0a", &preferred));
    ASSERT_EQ(preferred, 77u);
    ASSERT_FALSE(break_identity_directory_cache_lookup(NULL, (const u8 *)"device0a", NULL));
    ASSERT_FALSE(break_identity_directory_cache_lookup(&cache, NULL, NULL));
    break_identity_directory_cache_init(NULL);
}

TEST_MAIN_BEGIN()
    RUN_TEST(delayed_full_preserves_newer_overlay);
    RUN_TEST(snapshot_request_uses_base_identity_and_forces_for_overlays);
    RUN_TEST(bootstrap_rejects_zero_epoch_on_empty_cache);
    RUN_TEST(bootstrap_rejects_zero_epoch_on_populated_cache);
    RUN_TEST(snapshot_result_rejects_zero_epoch);
    RUN_TEST(full_revision_regression_is_stale_and_transactional);
    RUN_TEST(full_epoch_change_is_conflict_and_transactional);
    RUN_TEST(full_same_revision_different_content_is_conflict_and_transactional);
    RUN_TEST(full_must_cover_old_base_and_due_overlays);
    RUN_TEST(full_rejects_noncanonical_records_and_bad_hash_without_mutation);
    RUN_TEST(resolve_merges_only_its_key_and_preserves_immutable_values);
    RUN_TEST(resolve_epoch_revision_shape_and_overlay_capacity_are_checked);
    RUN_TEST(error_resolve_responses_never_mutate_cache);
    RUN_TEST(unchanged_requires_no_force_no_overlay_and_exact_identity);
    RUN_TEST(snapshot_only_retry_later_is_transient);
    RUN_TEST(snapshot_error_statuses_require_empty_records_and_never_mutate);
    RUN_TEST(lookup_and_count_handle_empty_and_null_without_false_success);
TEST_MAIN_END()
