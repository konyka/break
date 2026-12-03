#include "network/break_identity_directory_wire.h"

#include "crypto/break_crypto.h"

#include <string.h>

_Static_assert(BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE <= BREAK_NET_MAX_PAYLOAD_SIZE,
               "directory snapshot exceeds envelope");

static void put32(u8 *out, u32 value)
{
    for (u32 i = 0u; i < 4u; ++i) out[i] = (u8)(value >> (8u * i));
}

static void put64(u8 *out, u64 value)
{
    put32(out, (u32)value);
    put32(out + 4u, (u32)(value >> 32u));
}

static u32 get32(const u8 *input)
{
    return (u32)input[0] | ((u32)input[1] << 8u) |
           ((u32)input[2] << 16u) | ((u32)input[3] << 24u);
}

static u64 get64(const u8 *input)
{
    return (u64)get32(input) | ((u64)get32(input + 4u) << 32u);
}

static bool bytes_are_zero(const u8 *bytes, usize size)
{
    for (usize i = 0u; i < size; ++i) {
        if (bytes[i] != 0u) return false;
    }
    return true;
}

static bool valid_status(u32 status)
{
    return status <= BREAK_IDENTITY_DIRECTORY_RETRY_LATER;
}

static bool valid_resolve_request(const BreakIdentityDirectoryResolveRequest *request)
{
    return request && !bytes_are_zero(request->key_id, 8u) && request->candidate_slot < 8u;
}

static bool valid_resolve_result(const BreakIdentityDirectoryResolveResult *result)
{
    if (!result || !valid_status((u32)result->status) ||
        (result->status != BREAK_IDENTITY_DIRECTORY_INVALID &&
         bytes_are_zero(result->key_id, 8u))) {
        return false;
    }
    if (result->status == BREAK_IDENTITY_DIRECTORY_OK) return result->preferred_slot < 8u;
    return result->preferred_slot == 0u;
}

static bool valid_snapshot_request(const BreakIdentityDirectorySnapshotRequest *request)
{
    if (!request) return false;
    if (bytes_are_zero(request->epoch.bytes, 16u)) {
        return request->known_revision == 0u &&
               bytes_are_zero(request->known_hash.bytes, 32u) && request->force_full;
    }
    return true;
}

static bool valid_snapshot_result(const BreakIdentityDirectorySnapshotResult *result)
{
    BreakIdentityDirectoryHash expected_hash;
    if (!result || bytes_are_zero(result->snapshot.epoch.bytes, 16u) ||
        !valid_status((u32)result->status) ||
        result->snapshot.count > BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES) {
        return false;
    }
    if (result->status != BREAK_IDENTITY_DIRECTORY_OK) return result->snapshot.count == 0u;
    if (result->snapshot.revision != result->snapshot.count) return false;
    for (u32 i = 0u; i < result->snapshot.count; ++i) {
        const BreakIdentityDirectoryRecord *record = &result->snapshot.records[i];
        if (bytes_are_zero(record->key_id, 8u) || record->preferred_slot >= 8u ||
            (i != 0u && memcmp(result->snapshot.records[i - 1u].key_id,
                               record->key_id, 8u) >= 0)) {
            return false;
        }
    }
    if (!break_identity_directory_compute_hash(
            &result->snapshot.epoch, result->snapshot.revision,
            result->snapshot.records, result->snapshot.count, &expected_hash) ||
        memcmp(expected_hash.bytes, result->snapshot.hash.bytes, 32u) != 0) {
        return false;
    }
    return true;
}

bool break_identity_directory_encode_resolve_request(
    const BreakIdentityDirectoryResolveRequest *request, u8 *out, usize capacity)
{
    if (!out || capacity < BREAK_IDENTITY_DIRECTORY_RESOLVE_REQUEST_SIZE ||
        !valid_resolve_request(request)) {
        return false;
    }
    memcpy(out, request->key_id, 8u);
    put32(out + 8u, request->candidate_slot);
    return true;
}

bool break_identity_directory_decode_resolve_request(
    const void *data, usize size, BreakIdentityDirectoryResolveRequest *out)
{
    const u8 *bytes = (const u8 *)data;
    BreakIdentityDirectoryResolveRequest decoded;
    if (!data || !out || size != BREAK_IDENTITY_DIRECTORY_RESOLVE_REQUEST_SIZE) return false;
    memset(&decoded, 0, sizeof(decoded));
    memcpy(decoded.key_id, bytes, 8u);
    decoded.candidate_slot = get32(bytes + 8u);
    if (!valid_resolve_request(&decoded)) return false;
    *out = decoded;
    return true;
}

bool break_identity_directory_encode_resolve_result(
    const BreakIdentityDirectoryResolveResult *result, u8 *out, usize capacity)
{
    if (!out || capacity < BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE ||
        !valid_resolve_result(result)) {
        return false;
    }
    put32(out, (u32)result->status);
    put32(out + 4u, result->preferred_slot);
    put64(out + 8u, result->revision);
    memcpy(out + 16u, result->key_id, 8u);
    memcpy(out + 24u, result->epoch.bytes, 16u);
    return true;
}

bool break_identity_directory_decode_resolve_result(
    const void *data, usize size, BreakIdentityDirectoryResolveResult *out)
{
    const u8 *bytes = (const u8 *)data;
    BreakIdentityDirectoryResolveResult decoded;
    if (!data || !out || size != BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE) return false;
    memset(&decoded, 0, sizeof(decoded));
    decoded.status = (BreakIdentityDirectoryStatus)get32(bytes);
    decoded.preferred_slot = get32(bytes + 4u);
    decoded.revision = get64(bytes + 8u);
    memcpy(decoded.key_id, bytes + 16u, 8u);
    memcpy(decoded.epoch.bytes, bytes + 24u, 16u);
    if (!valid_resolve_result(&decoded)) return false;
    *out = decoded;
    return true;
}

bool break_identity_directory_encode_snapshot_request(
    const BreakIdentityDirectorySnapshotRequest *request, u8 *out, usize capacity)
{
    if (!out || capacity < BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE ||
        !valid_snapshot_request(request)) {
        return false;
    }
    memcpy(out, request->epoch.bytes, 16u);
    put64(out + 16u, request->known_revision);
    memcpy(out + 24u, request->known_hash.bytes, 32u);
    put32(out + 56u, request->force_full ? 1u : 0u);
    put32(out + 60u, 0u);
    return true;
}

bool break_identity_directory_decode_snapshot_request(
    const void *data, usize size, BreakIdentityDirectorySnapshotRequest *out)
{
    const u8 *bytes = (const u8 *)data;
    BreakIdentityDirectorySnapshotRequest decoded;
    u32 flags;
    if (!data || !out || size != BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE) return false;
    flags = get32(bytes + 56u);
    if ((flags & ~1u) != 0u || get32(bytes + 60u) != 0u) return false;
    memset(&decoded, 0, sizeof(decoded));
    memcpy(decoded.epoch.bytes, bytes, 16u);
    decoded.known_revision = get64(bytes + 16u);
    memcpy(decoded.known_hash.bytes, bytes + 24u, 32u);
    decoded.force_full = flags == 1u;
    if (!valid_snapshot_request(&decoded)) return false;
    *out = decoded;
    return true;
}

bool break_identity_directory_encode_snapshot_result(
    const BreakIdentityDirectorySnapshotResult *result, u8 *out,
    usize capacity, usize *out_size)
{
    usize size;
    if (!out || !out_size || !valid_snapshot_result(result)) return false;
    size = BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE +
           (usize)result->snapshot.count * BREAK_IDENTITY_DIRECTORY_RECORD_SIZE;
    if (capacity < size) return false;
    put32(out, (u32)result->status);
    memcpy(out + 4u, result->snapshot.epoch.bytes, 16u);
    put64(out + 20u, result->snapshot.revision);
    put32(out + 28u, result->snapshot.count);
    memcpy(out + 32u, result->snapshot.hash.bytes, 32u);
    for (u32 i = 0u; i < result->snapshot.count; ++i) {
        memcpy(out + 64u + (usize)i * 12u, result->snapshot.records[i].key_id, 8u);
        put32(out + 72u + (usize)i * 12u, result->snapshot.records[i].preferred_slot);
    }
    *out_size = size;
    return true;
}

bool break_identity_directory_decode_snapshot_result(
    const void *data, usize size, BreakIdentityDirectorySnapshotResult *out)
{
    const u8 *bytes = (const u8 *)data;
    BreakIdentityDirectorySnapshotResult decoded;
    u32 count;
    usize expected_size;
    if (!data || !out || size < BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE ||
        size > BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE) {
        return false;
    }
    count = get32(bytes + 28u);
    if (count > BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES) return false;
    expected_size = BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE +
                    (usize)count * BREAK_IDENTITY_DIRECTORY_RECORD_SIZE;
    if (size != expected_size) return false;
    memset(&decoded, 0, sizeof(decoded));
    decoded.status = (BreakIdentityDirectoryStatus)get32(bytes);
    memcpy(decoded.snapshot.epoch.bytes, bytes + 4u, 16u);
    decoded.snapshot.revision = get64(bytes + 20u);
    decoded.snapshot.count = count;
    memcpy(decoded.snapshot.hash.bytes, bytes + 32u, 32u);
    for (u32 i = 0u; i < count; ++i) {
        memcpy(decoded.snapshot.records[i].key_id, bytes + 64u + (usize)i * 12u, 8u);
        decoded.snapshot.records[i].preferred_slot = get32(bytes + 72u + (usize)i * 12u);
    }
    if (!valid_snapshot_result(&decoded)) return false;
    *out = decoded;
    return true;
}

void break_identity_directory_message_registry(BreakNetMessageRegistry *registry)
{
    const BreakNetMessageDefinition definitions[] = {
        {BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE, 1u, 1u,
         BREAK_IDENTITY_DIRECTORY_RESOLVE_REQUEST_SIZE,
         BREAK_NET_MESSAGE_PHASE_AUTHENTICATED, BREAK_NET_DUPLICATE_IDEMPOTENT},
        {BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT, 1u, 1u,
         BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE,
         BREAK_NET_MESSAGE_PHASE_AUTHENTICATED, BREAK_NET_DUPLICATE_IDEMPOTENT},
        {BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT, 1u, 1u,
         BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE,
         BREAK_NET_MESSAGE_PHASE_AUTHENTICATED, BREAK_NET_DUPLICATE_IDEMPOTENT},
        {BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT_RESULT, 1u, 1u,
         BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE,
         BREAK_NET_MESSAGE_PHASE_AUTHENTICATED, BREAK_NET_DUPLICATE_IDEMPOTENT}
    };
    if (!registry) return;
    break_net_message_registry_init(registry);
    for (usize i = 0u; i < sizeof(definitions) / sizeof(definitions[0]); ++i) {
        (void)break_net_message_registry_register(registry, &definitions[i]);
    }
}

bool break_identity_directory_compute_hash(
    const BreakIdentityDirectoryEpoch *epoch, u64 revision,
    const BreakIdentityDirectoryRecord *records, u32 count,
    BreakIdentityDirectoryHash *out_hash)
{
    u8 input[7u + 16u + 8u + 4u + BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES * 12u];
    usize size = 0u;
    if (!epoch || !out_hash || count > BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES ||
        (count != 0u && !records)) {
        return false;
    }
    memcpy(input, "BRIDIR1", 7u);
    size += 7u;
    memcpy(input + size, epoch->bytes, 16u);
    size += 16u;
    put64(input + size, revision);
    size += 8u;
    put32(input + size, count);
    size += 4u;
    for (u32 i = 0u; i < count; ++i) {
        memcpy(input + size, records[i].key_id, 8u);
        size += 8u;
        put32(input + size, records[i].preferred_slot);
        size += 4u;
    }
    return break_crypto_sha256(input, size, out_hash->bytes);
}
