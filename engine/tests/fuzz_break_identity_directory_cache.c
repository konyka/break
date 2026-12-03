#include <network/break_identity_directory_cache.h>

#include <crypto/break_crypto.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define REFERENCE_CAPACITY (BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES + 8u)

typedef struct ReferenceRecord {
    u8 key_id[8];
    u32 preferred_slot;
    u64 revision;
    bool in_base;
} ReferenceRecord;

typedef struct Reference {
    BreakIdentityDirectoryEpoch epoch;
    ReferenceRecord records[REFERENCE_CAPACITY];
    u32 count;
    u32 base_count;
} Reference;

typedef struct FuzzStats {
    unsigned long valid_full;
    unsigned long valid_resolve;
    unsigned long post_base_resolve;
    unsigned long changed_preference;
    unsigned long truncation;
    unsigned long wrong_epoch;
    unsigned long wrong_revision;
    unsigned long wrong_hash;
    unsigned long missing_record;
    unsigned long overlays_reduced;
} FuzzStats;

static u64 rng_state;
static unsigned long current_seed;
static unsigned long current_iteration;

static u32 rnd(void)
{
    rng_state = rng_state * UINT64_C(6364136223846793005) +
                UINT64_C(1442695040888963407);
    return (u32)(rng_state >> 32u);
}

static void write32(u8 *out, u32 value)
{
    for (u32 i = 0u; i < 4u; ++i) out[i] = (u8)(value >> (8u * i));
}

static void write64(u8 *out, u64 value)
{
    write32(out, (u32)value);
    write32(out + 4u, (u32)(value >> 32u));
}

static bool reference_hash(const BreakIdentityDirectoryEpoch *epoch, u64 revision,
                           const BreakIdentityDirectoryRecord *records, u32 count,
                           BreakIdentityDirectoryHash *out_hash)
{
    u8 input[7u + 16u + 8u + 4u + BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES * 12u];
    usize size = 0u;
    if (!epoch || !out_hash || count > BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES ||
        (count != 0u && !records)) {
        return false;
    }
    memcpy(input + size, "BRIDIR1", 7u);
    size += 7u;
    memcpy(input + size, epoch->bytes, 16u);
    size += 16u;
    write64(input + size, revision);
    size += 8u;
    write32(input + size, count);
    size += 4u;
    for (u32 i = 0u; i < count; ++i) {
        memcpy(input + size, records[i].key_id, 8u);
        size += 8u;
        write32(input + size, records[i].preferred_slot);
        size += 4u;
    }
    return break_crypto_sha256(input, size, out_hash->bytes);
}

static void make_key(u8 key_id[8], u32 index)
{
    memcpy(key_id, "key\0", 4u);
    key_id[4] = (u8)(index >> 24u);
    key_id[5] = (u8)(index >> 16u);
    key_id[6] = (u8)(index >> 8u);
    key_id[7] = (u8)index;
}

static bool fail(const char *reason)
{
    fprintf(stderr, "identity directory cache fuzz: %s seed=%lu iteration=%lu\n",
            reason, current_seed, current_iteration);
    return false;
}

static int reference_find(const Reference *reference, const u8 key_id[8])
{
    for (u32 i = 0u; i < reference->count; ++i) {
        int comparison = memcmp(reference->records[i].key_id, key_id, 8u);
        if (comparison == 0) return (int)i;
        if (comparison > 0) return -1;
    }
    return -1;
}

static bool reference_insert(Reference *reference, const u8 key_id[8], u32 preferred_slot)
{
    u32 insertion = 0u;
    ReferenceRecord *record;
    if (reference->count >= REFERENCE_CAPACITY || reference_find(reference, key_id) >= 0) {
        return false;
    }
    while (insertion < reference->count &&
           memcmp(reference->records[insertion].key_id, key_id, 8u) < 0) {
        ++insertion;
    }
    memmove(&reference->records[insertion + 1u], &reference->records[insertion],
            (reference->count - insertion) * sizeof(reference->records[0]));
    record = &reference->records[insertion];
    memset(record, 0, sizeof(*record));
    memcpy(record->key_id, key_id, 8u);
    record->preferred_slot = preferred_slot;
    record->revision = (u64)reference->count + 1u;
    record->in_base = false;
    ++reference->count;
    return true;
}

static bool reference_full(const Reference *reference, u64 covered_revision,
                           BreakIdentityDirectorySnapshot *out_full)
{
    memset(out_full, 0, sizeof(*out_full));
    out_full->epoch = reference->epoch;
    for (u32 i = 0u; i < reference->count; ++i) {
        const ReferenceRecord *source = &reference->records[i];
        BreakIdentityDirectoryRecord *record;
        if (!source->in_base && source->revision > covered_revision) continue;
        if (out_full->count >= BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES) return false;
        record = &out_full->records[out_full->count++];
        memcpy(record->key_id, source->key_id, 8u);
        record->preferred_slot = source->preferred_slot;
    }
    out_full->revision = out_full->count;
    return reference_hash(&out_full->epoch, out_full->revision, out_full->records,
                          out_full->count, &out_full->hash);
}

static bool check_cache(const BreakIdentityDirectoryCache *cache, const Reference *reference)
{
    BreakIdentityDirectoryHash expected_hash;
    u32 base_index = 0u;
    u32 expected_overlays = reference->count - reference->base_count;
    u8 unknown_key[8];
    u32 preferred = 99u;
    if (!cache->base_valid || cache->base.count != reference->base_count ||
        cache->base.revision != reference->base_count ||
        memcmp(cache->base.epoch.bytes, reference->epoch.bytes, 16u) != 0 ||
        break_identity_directory_cache_overlay_count(cache) != expected_overlays) {
        return fail("base shape or overlay count disagrees with the reference");
    }
    if (!reference_hash(&cache->base.epoch, cache->base.revision, cache->base.records,
                        cache->base.count, &expected_hash) ||
        memcmp(cache->base.hash.bytes, expected_hash.bytes, 32u) != 0) {
        return fail("base hash disagrees with the independent reference hash");
    }
    for (u32 i = 0u; i < reference->count; ++i) {
        const ReferenceRecord *record = &reference->records[i];
        if (record->in_base) {
            const BreakIdentityDirectoryRecord *actual;
            if (base_index >= cache->base.count) return fail("base record is missing");
            actual = &cache->base.records[base_index++];
            if (memcmp(actual->key_id, record->key_id, 8u) != 0 ||
                actual->preferred_slot != record->preferred_slot) {
                return fail("a confirmed base identity was deleted or modified");
            }
        }
        preferred = 99u;
        if (!break_identity_directory_cache_lookup(cache, record->key_id, &preferred) ||
            preferred != record->preferred_slot) {
            return fail("lookup disagrees with the immutable reference map");
        }
    }
    if (base_index != reference->base_count) return fail("base iteration count mismatch");
    make_key(unknown_key, 9000u);
    if (reference_find(reference, unknown_key) < 0 &&
        break_identity_directory_cache_lookup(cache, unknown_key, &preferred)) {
        return fail("lookup invented an unknown identity");
    }
    return true;
}

static bool apply_valid_resolve(BreakIdentityDirectoryCache *cache, Reference *reference,
                                u32 key_index, FuzzStats *stats)
{
    BreakIdentityDirectoryResolveResult result;
    u8 key_id[8];
    make_key(key_id, key_index);
    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    result.preferred_slot = rnd() % 8u;
    result.revision = (u64)reference->count + 1u;
    memcpy(result.key_id, key_id, 8u);
    result.epoch = reference->epoch;
    if (break_identity_directory_cache_apply_resolve(cache, &result) !=
        BREAK_IDENTITY_DIRECTORY_CACHE_OK) {
        return fail("valid RESOLVE was rejected");
    }
    if (!reference_insert(reference, key_id, result.preferred_slot)) {
        return fail("could not extend the independent reference map");
    }
    ++stats->valid_resolve;
    return check_cache(cache, reference);
}

static bool apply_valid_full(BreakIdentityDirectoryCache *cache, Reference *reference,
                             u64 covered_revision, FuzzStats *stats)
{
    BreakIdentityDirectorySnapshot full;
    u32 before = break_identity_directory_cache_overlay_count(cache);
    u32 after;
    if (!reference_full(reference, covered_revision, &full)) {
        return fail("could not construct a valid FULL");
    }
    if (break_identity_directory_cache_apply_snapshot(
            cache, BREAK_IDENTITY_DIRECTORY_OK, &full, true) !=
        BREAK_IDENTITY_DIRECTORY_CACHE_OK) {
        return fail("valid FULL was rejected");
    }
    for (u32 i = 0u; i < reference->count; ++i) {
        if (reference->records[i].revision <= full.revision) {
            reference->records[i].in_base = true;
        }
    }
    reference->base_count = full.count;
    after = break_identity_directory_cache_overlay_count(cache);
    if (after > before) return fail("a FULL increased the overlay count");
    stats->overlays_reduced += before - after;
    ++stats->valid_full;
    return check_cache(cache, reference);
}

static bool reject_snapshot(BreakIdentityDirectoryCache *cache,
                            const BreakIdentityDirectorySnapshot *snapshot,
                            BreakIdentityDirectoryCacheResult expected,
                            const char *reason)
{
    BreakIdentityDirectoryCache before = *cache;
    BreakIdentityDirectoryCacheResult actual = break_identity_directory_cache_apply_snapshot(
        cache, BREAK_IDENTITY_DIRECTORY_OK, snapshot, true);
    if (actual != expected) return fail(reason);
    if (memcmp(cache, &before, sizeof(*cache)) != 0) {
        return fail("rejected FULL mutated the cache");
    }
    return true;
}

static int snapshot_record_compare(const void *left, const void *right)
{
    const BreakIdentityDirectoryRecord *a = left;
    const BreakIdentityDirectoryRecord *b = right;
    return memcmp(a->key_id, b->key_id, 8u);
}

static bool mutate_missing_record(BreakIdentityDirectoryCache *cache,
                                  const Reference *reference)
{
    BreakIdentityDirectorySnapshot full;
    u32 removed;
    if (!reference_full(reference, UINT64_MAX, &full) || full.count == 0u) {
        return fail("could not prepare the missing-record mutation");
    }
    removed = rnd() % full.count;
    memmove(&full.records[removed], &full.records[removed + 1u],
            (full.count - removed - 1u) * sizeof(full.records[0]));
    --full.count;
    for (u32 i = 0u; i < 2u; ++i) {
        make_key(full.records[full.count].key_id, 1000u + i);
        full.records[full.count].preferred_slot = rnd() % 8u;
        ++full.count;
    }
    qsort(full.records, full.count, sizeof(full.records[0]), snapshot_record_compare);
    full.revision = full.count;
    if (!reference_hash(&full.epoch, full.revision, full.records, full.count, &full.hash)) {
        return fail("could not hash the missing-record mutation");
    }
    return reject_snapshot(cache, &full, BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT,
                           "FULL without a confirmed record was not a conflict");
}

static bool mutate_confirmed_preference(BreakIdentityDirectoryCache *cache,
                                        const Reference *reference, FuzzStats *stats)
{
    BreakIdentityDirectoryCache before = *cache;
    BreakIdentityDirectoryResolveResult result;
    const ReferenceRecord *record = NULL;
    u32 start;
    if (reference->base_count == 0u) return fail("changed-preference mutation needs a base");
    start = rnd() % reference->count;
    for (u32 i = 0u; i < reference->count; ++i) {
        const ReferenceRecord *candidate =
            &reference->records[(start + i) % reference->count];
        if (candidate->in_base) {
            record = candidate;
            break;
        }
    }
    if (record == NULL) return fail("changed-preference mutation found no confirmed key");
    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    result.preferred_slot = (record->preferred_slot + 1u + rnd() % 7u) % 8u;
    result.revision = reference->base_count;
    memcpy(result.key_id, record->key_id, 8u);
    result.epoch = reference->epoch;
    if (break_identity_directory_cache_apply_resolve(cache, &result) !=
        BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT) {
        return fail("changed preference for a confirmed key was not a conflict");
    }
    if (memcmp(cache, &before, sizeof(*cache)) != 0) {
        return fail("changed-preference RESOLVE mutated the cache");
    }
    ++stats->changed_preference;
    return check_cache(cache, reference);
}

static bool apply_mutation(BreakIdentityDirectoryCache *cache, const Reference *reference,
                           u32 kind, FuzzStats *stats)
{
    BreakIdentityDirectorySnapshot full;
    BreakIdentityDirectoryCache before = *cache;
    if (!reference_full(reference, UINT64_MAX, &full)) {
        return fail("could not prepare a mutation");
    }
    if (kind == 0u) {
        u8 wire[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE];
        BreakIdentityDirectorySnapshotResult decoded;
        usize size = 0u;
        usize truncated;
        memset(&decoded, 0xa5, sizeof(decoded));
        if (!break_identity_directory_encode_snapshot_result(
                &(BreakIdentityDirectorySnapshotResult){BREAK_IDENTITY_DIRECTORY_OK, full},
                wire, sizeof(wire), &size)) {
            return fail("could not encode the truncation seed");
        }
        truncated = size == 0u ? 0u : rnd() % size;
        if (break_identity_directory_decode_snapshot_result(wire, truncated, &decoded)) {
            return fail("truncated FULL decoded successfully");
        }
        if (memcmp(cache, &before, sizeof(*cache)) != 0) {
            return fail("truncated FULL mutated the cache");
        }
        ++stats->truncation;
        return true;
    }
    if (kind == 1u) {
        full.epoch.bytes[0] ^= 0x80u;
        if (!reference_hash(&full.epoch, full.revision, full.records, full.count, &full.hash)) {
            return fail("could not hash the wrong-epoch mutation");
        }
        ++stats->wrong_epoch;
        return reject_snapshot(cache, &full, BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT,
                               "wrong-epoch FULL was not a conflict");
    }
    if (kind == 2u) {
        full.revision = (u64)full.count + 1u;
        if (!reference_hash(&full.epoch, full.revision, full.records, full.count, &full.hash)) {
            return fail("could not hash the wrong-revision mutation");
        }
        ++stats->wrong_revision;
        return reject_snapshot(cache, &full, BREAK_IDENTITY_DIRECTORY_CACHE_INVALID,
                               "wrong-revision FULL was not invalid");
    }
    if (kind == 3u) {
        full.hash.bytes[rnd() % 32u] ^= 1u;
        ++stats->wrong_hash;
        return reject_snapshot(cache, &full, BREAK_IDENTITY_DIRECTORY_CACHE_INVALID,
                               "wrong-hash FULL was not invalid");
    }
    if (kind == 4u) {
        ++stats->missing_record;
        return mutate_missing_record(cache, reference);
    }
    {
        BreakIdentityDirectoryResolveResult result;
        u8 key_id[8];
        make_key(key_id, 2000u);
        memset(&result, 0, sizeof(result));
        result.status = BREAK_IDENTITY_DIRECTORY_OK;
        result.preferred_slot = rnd() % 8u;
        result.revision = (u64)reference->count + 1u;
        memcpy(result.key_id, key_id, 8u);
        result.epoch = reference->epoch;
        result.epoch.bytes[0] ^= 1u;
        ++stats->wrong_epoch;
        if (break_identity_directory_cache_apply_resolve(cache, &result) !=
            BREAK_IDENTITY_DIRECTORY_CACHE_CONFLICT) {
            return fail("wrong-epoch RESOLVE was not a conflict");
        }
        if (memcmp(cache, &before, sizeof(*cache)) != 0) {
            return fail("wrong-epoch RESOLVE mutated the cache");
        }
    }
    return true;
}

static bool run_iteration(FuzzStats *stats)
{
    BreakIdentityDirectoryCache cache;
    Reference reference;
    BreakIdentityDirectorySnapshot empty;
    u32 resolves = 1u + rnd() % 4u;
    u32 overlay_count;
    memset(&reference, 0, sizeof(reference));
    for (u32 i = 0u; i < 16u; ++i) {
        reference.epoch.bytes[i] = (u8)(1u + i + (current_iteration & 0x7fu));
    }
    break_identity_directory_cache_init(&cache);
    if (!reference_full(&reference, 0u, &empty) ||
        break_identity_directory_cache_bootstrap(&cache, &empty) !=
            BREAK_IDENTITY_DIRECTORY_CACHE_OK) {
        return fail("empty FULL bootstrap failed");
    }
    ++stats->valid_full;
    if (!check_cache(&cache, &reference)) return false;
    for (u32 i = 0u; i < resolves; ++i) {
        if (!apply_valid_resolve(&cache, &reference, i, stats)) return false;
    }
    overlay_count = break_identity_directory_cache_overlay_count(&cache);
    if (!apply_valid_full(&cache, &reference,
                          (current_iteration & 1ul) != 0ul
                              ? reference.base_count + rnd() % (overlay_count + 1u)
                              : UINT64_MAX,
                          stats)) {
        return false;
    }
    if (reference.base_count == 0u &&
        !apply_valid_full(&cache, &reference, UINT64_MAX, stats)) {
        return false;
    }
    if (!apply_valid_resolve(&cache, &reference, reference.count, stats)) return false;
    ++stats->post_base_resolve;
    if (!mutate_confirmed_preference(&cache, &reference, stats)) return false;
    if (!apply_mutation(&cache, &reference, (u32)(current_iteration % 6ul), stats)) {
        return false;
    }
    if (!check_cache(&cache, &reference) ||
        !apply_valid_full(&cache, &reference, UINT64_MAX, stats)) {
        return false;
    }
    return break_identity_directory_cache_overlay_count(&cache) == 0u ||
           fail("final covering FULL did not reduce every overlay");
}

static bool parse_number(const char *text, unsigned long *out)
{
    char *end = NULL;
    unsigned long value;
    if (!text || text[0] == '\0') return false;
    value = strtoul(text, &end, 10);
    if (!end || *end != '\0') return false;
    *out = value;
    return true;
}

int main(int argc, char **argv)
{
    FuzzStats stats;
    unsigned long iterations = 20000ul;
    memset(&stats, 0, sizeof(stats));
    current_seed = 97ul;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            if (!parse_number(argv[++i], &current_seed)) return 2;
        } else if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc) {
            if (!parse_number(argv[++i], &iterations) || iterations == 0ul) return 2;
        } else {
            fprintf(stderr, "usage: %s [--seed N] [--iterations N]\n", argv[0]);
            return 2;
        }
    }
    rng_state = (u64)current_seed ^ UINT64_C(0x9e3779b97f4a7c15);
    for (current_iteration = 0ul; current_iteration < iterations; ++current_iteration) {
        if (!run_iteration(&stats)) return 1;
    }
    if (iterations >= 6ul &&
        (stats.post_base_resolve == 0ul || stats.changed_preference == 0ul ||
         stats.truncation == 0ul || stats.wrong_epoch == 0ul ||
         stats.wrong_revision == 0ul || stats.wrong_hash == 0ul ||
         stats.missing_record == 0ul || stats.overlays_reduced == 0ul)) {
        fail("mutation or overlay coverage was empty");
        return 1;
    }
    printf("fuzz_break_identity_directory_cache: seed=%lu iterations=%lu "
           "valid_full=%lu valid_resolve=%lu post_base_resolve=%lu changed_preference=%lu "
           "truncation=%lu wrong_epoch=%lu wrong_revision=%lu wrong_hash=%lu "
           "missing_record=%lu overlays_reduced=%lu\n",
           current_seed, iterations, stats.valid_full, stats.valid_resolve,
           stats.post_base_resolve, stats.changed_preference, stats.truncation,
           stats.wrong_epoch, stats.wrong_revision, stats.wrong_hash, stats.missing_record,
           stats.overlays_reduced);
    return 0;
}
