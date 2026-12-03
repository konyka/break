#include "test_framework.h"

#include <network/break_identity_directory_wire.h>

#include <stdio.h>
#include <string.h>

#define ASSERT_DECODE_REJECT(expression, output)                                             \
    do {                                                                                     \
        u8 before_[sizeof(output)];                                                           \
        memset(&(output), 0xa5, sizeof(output));                                              \
        memcpy(before_, &(output), sizeof(output));                                           \
        ASSERT_FALSE(expression);                                                             \
        ASSERT_TRUE(memcmp(before_, &(output), sizeof(output)) == 0);                         \
    } while (0)

static const u8 k_one_record_hash[32] = {
    0xb7u, 0x7du, 0x7cu, 0x0au, 0xf8u, 0x2bu, 0xc0u, 0x49u,
    0x8bu, 0x7cu, 0x55u, 0x10u, 0xa1u, 0xfau, 0x7eu, 0x06u,
    0x2du, 0x29u, 0xccu, 0x59u, 0xaau, 0x9eu, 0x59u, 0x25u,
    0x53u, 0xcdu, 0xebu, 0xceu, 0xc2u, 0x9fu, 0x78u, 0x48u
};

static void put32(u8 *out, u32 value)
{
    for (u32 i = 0u; i < 4u; ++i) out[i] = (u8)(value >> (8u * i));
}

static void put64(u8 *out, u64 value)
{
    for (u32 i = 0u; i < 8u; ++i) out[i] = (u8)(value >> (8u * i));
}

static bool all_bytes(const u8 *bytes, usize size, u8 value)
{
    for (usize i = 0u; i < size; ++i) {
        if (bytes[i] != value) return false;
    }
    return true;
}

static bool hex_equals(const u8 *bytes, usize size, const char *hex)
{
    for (usize i = 0u; i < size; ++i) {
        char text[3];
        (void)snprintf(text, sizeof(text), "%02x", bytes[i]);
        if (text[0] != hex[i * 2u] || text[1] != hex[i * 2u + 1u]) return false;
    }
    return hex[size * 2u] == '\0';
}

static BreakIdentityDirectoryEpoch test_epoch(void)
{
    BreakIdentityDirectoryEpoch epoch;
    for (u32 i = 0u; i < BREAK_IDENTITY_DIRECTORY_EPOCH_SIZE; ++i) {
        epoch.bytes[i] = (u8)i;
    }
    return epoch;
}

static BreakIdentityDirectoryRecord one_record(void)
{
    BreakIdentityDirectoryRecord record = {0};
    memcpy(record.key_id, "device0a", 8u);
    record.preferred_slot = 3u;
    return record;
}

static void make_indexed_key(u8 key_id[8], u32 index)
{
    memcpy(key_id, "key\0", 4u);
    key_id[4] = (u8)(index >> 24u);
    key_id[5] = (u8)(index >> 16u);
    key_id[6] = (u8)(index >> 8u);
    key_id[7] = (u8)index;
}

static bool refresh_hash(BreakIdentityDirectorySnapshotResult *result)
{
    return break_identity_directory_compute_hash(
        &result->snapshot.epoch, result->snapshot.revision,
        result->snapshot.records, result->snapshot.count, &result->snapshot.hash);
}

static bool init_full_result(BreakIdentityDirectorySnapshotResult *result, u32 count)
{
    memset(result, 0, sizeof(*result));
    result->status = BREAK_IDENTITY_DIRECTORY_OK;
    result->snapshot.epoch = test_epoch();
    result->snapshot.revision = count;
    result->snapshot.count = count;
    for (u32 i = 0u; i < count; ++i) {
        make_indexed_key(result->snapshot.records[i].key_id, i);
        result->snapshot.records[i].preferred_slot = i % 8u;
    }
    return refresh_hash(result);
}

static void write_snapshot_wire(const BreakIdentityDirectorySnapshotResult *result, u8 *out)
{
    put32(out, (u32)result->status);
    memcpy(out + 4u, result->snapshot.epoch.bytes, 16u);
    put64(out + 20u, result->snapshot.revision);
    put32(out + 28u, result->snapshot.count);
    memcpy(out + 32u, result->snapshot.hash.bytes, 32u);
    for (u32 i = 0u; i < result->snapshot.count; ++i) {
        memcpy(out + 64u + (usize)i * 12u, result->snapshot.records[i].key_id, 8u);
        put32(out + 72u + (usize)i * 12u, result->snapshot.records[i].preferred_slot);
    }
}

TEST(resolve_request_golden_and_round_trip)
{
    BreakIdentityDirectoryResolveRequest request = {0};
    BreakIdentityDirectoryResolveRequest decoded;
    u8 out[BREAK_IDENTITY_DIRECTORY_RESOLVE_REQUEST_SIZE];
    const u8 expected[12] = {
        0x64u, 0x65u, 0x76u, 0x69u, 0x63u, 0x65u, 0x30u, 0x61u,
        3u, 0u, 0u, 0u
    };

    ASSERT_EQ(BREAK_IDENTITY_DIRECTORY_RESOLVE_REQUEST_SIZE, 12u);
    memcpy(request.key_id, "device0a", 8u);
    request.candidate_slot = 3u;
    ASSERT_TRUE(break_identity_directory_encode_resolve_request(&request, out, sizeof(out)));
    ASSERT_TRUE(memcmp(out, expected, sizeof(expected)) == 0);
    memset(&decoded, 0xa5, sizeof(decoded));
    ASSERT_TRUE(break_identity_directory_decode_resolve_request(out, sizeof(out), &decoded));
    ASSERT_TRUE(memcmp(&decoded, &request, sizeof(request)) == 0);
}

TEST(resolve_request_rejects_invalid_fields_lengths_and_capacity)
{
    BreakIdentityDirectoryResolveRequest request = {0};
    BreakIdentityDirectoryResolveRequest decoded;
    u8 good[12];
    u8 bad[13];
    u8 encoded[12];

    memcpy(request.key_id, "device0a", 8u);
    request.candidate_slot = 7u;
    ASSERT_TRUE(break_identity_directory_encode_resolve_request(&request, good, sizeof(good)));
    for (usize size = 0u; size < sizeof(good); ++size) {
        ASSERT_DECODE_REJECT(
            break_identity_directory_decode_resolve_request(good, size, &decoded), decoded);
    }
    memcpy(bad, good, sizeof(good));
    bad[12] = 0u;
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_resolve_request(bad, sizeof(bad), &decoded), decoded);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_resolve_request(NULL, sizeof(good), &decoded), decoded);
    ASSERT_FALSE(break_identity_directory_decode_resolve_request(good, sizeof(good), NULL));

    memset(bad, 0, 8u);
    memcpy(bad + 8u, good + 8u, 4u);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_resolve_request(bad, sizeof(good), &decoded), decoded);
    memcpy(bad, good, sizeof(good));
    put32(bad + 8u, 8u);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_resolve_request(bad, sizeof(good), &decoded), decoded);

    memset(encoded, 0xa5, sizeof(encoded));
    request.candidate_slot = 8u;
    ASSERT_FALSE(break_identity_directory_encode_resolve_request(&request, encoded, sizeof(encoded)));
    ASSERT_TRUE(all_bytes(encoded, sizeof(encoded), 0xa5u));
    request.candidate_slot = 3u;
    memset(request.key_id, 0, sizeof(request.key_id));
    ASSERT_FALSE(break_identity_directory_encode_resolve_request(&request, encoded, sizeof(encoded)));
    ASSERT_TRUE(all_bytes(encoded, sizeof(encoded), 0xa5u));
    memcpy(request.key_id, "device0a", 8u);
    for (usize capacity = 0u; capacity < sizeof(encoded); ++capacity) {
        ASSERT_FALSE(break_identity_directory_encode_resolve_request(&request, encoded, capacity));
        ASSERT_TRUE(all_bytes(encoded, sizeof(encoded), 0xa5u));
    }
    ASSERT_FALSE(break_identity_directory_encode_resolve_request(NULL, encoded, sizeof(encoded)));
    ASSERT_FALSE(break_identity_directory_encode_resolve_request(&request, NULL, sizeof(encoded)));
}

TEST(resolve_result_golden_and_all_statuses_round_trip)
{
    BreakIdentityDirectoryResolveResult result;
    BreakIdentityDirectoryResolveResult decoded;
    u8 out[BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE];
    u8 expected[BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE] = {0};

    ASSERT_EQ(BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE, 40u);
    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    result.preferred_slot = 3u;
    result.revision = 1u;
    memcpy(result.key_id, "device0a", 8u);
    result.epoch = test_epoch();
    put32(expected + 4u, 3u);
    put64(expected + 8u, 1u);
    memcpy(expected + 16u, "device0a", 8u);
    for (u32 i = 0u; i < 16u; ++i) expected[24u + i] = (u8)i;

    ASSERT_TRUE(break_identity_directory_encode_resolve_result(&result, out, sizeof(out)));
    ASSERT_TRUE(memcmp(out, expected, sizeof(expected)) == 0);
    memset(&decoded, 0xa5, sizeof(decoded));
    ASSERT_TRUE(break_identity_directory_decode_resolve_result(out, sizeof(out), &decoded));
    ASSERT_TRUE(memcmp(&decoded, &result, sizeof(result)) == 0);

    for (u32 status = BREAK_IDENTITY_DIRECTORY_UNCHANGED;
         status <= BREAK_IDENTITY_DIRECTORY_RETRY_LATER; ++status) {
        result.status = (BreakIdentityDirectoryStatus)status;
        result.preferred_slot = 0u;
        result.revision = 7u;
        ASSERT_TRUE(break_identity_directory_encode_resolve_result(&result, out, sizeof(out)));
        ASSERT_TRUE(break_identity_directory_decode_resolve_result(out, sizeof(out), &decoded));
        ASSERT_TRUE(memcmp(&decoded, &result, sizeof(result)) == 0);
    }
}

TEST(resolve_result_rejects_invalid_status_key_slot_and_lengths)
{
    BreakIdentityDirectoryResolveResult result;
    BreakIdentityDirectoryResolveResult decoded;
    BreakIdentityDirectoryResolveResult invalid;
    u8 good[40];
    u8 bad[41];
    u8 encoded[40];

    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    result.preferred_slot = 3u;
    result.revision = 1u;
    memcpy(result.key_id, "device0a", 8u);
    result.epoch = test_epoch();
    ASSERT_TRUE(break_identity_directory_encode_resolve_result(&result, good, sizeof(good)));
    for (usize size = 0u; size < sizeof(good); ++size) {
        ASSERT_DECODE_REJECT(
            break_identity_directory_decode_resolve_result(good, size, &decoded), decoded);
    }
    memcpy(bad, good, sizeof(good));
    bad[40] = 0u;
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_resolve_result(bad, sizeof(bad), &decoded), decoded);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_resolve_result(NULL, sizeof(good), &decoded), decoded);
    ASSERT_FALSE(break_identity_directory_decode_resolve_result(good, sizeof(good), NULL));

    invalid = result;
    invalid.status = (BreakIdentityDirectoryStatus)5;
    ASSERT_FALSE(break_identity_directory_encode_resolve_result(&invalid, encoded, sizeof(encoded)));
    memcpy(bad, good, sizeof(good));
    put32(bad, 5u);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_resolve_result(bad, sizeof(good), &decoded), decoded);

    invalid = result;
    invalid.preferred_slot = 8u;
    ASSERT_FALSE(break_identity_directory_encode_resolve_result(&invalid, encoded, sizeof(encoded)));
    memcpy(bad, good, sizeof(good));
    put32(bad + 4u, 8u);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_resolve_result(bad, sizeof(good), &decoded), decoded);

    invalid = result;
    invalid.status = BREAK_IDENTITY_DIRECTORY_RETRY_LATER;
    invalid.preferred_slot = 1u;
    ASSERT_FALSE(break_identity_directory_encode_resolve_result(&invalid, encoded, sizeof(encoded)));
    memcpy(bad, good, sizeof(good));
    put32(bad, BREAK_IDENTITY_DIRECTORY_RETRY_LATER);
    put32(bad + 4u, 1u);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_resolve_result(bad, sizeof(good), &decoded), decoded);

    invalid = result;
    memset(invalid.key_id, 0, sizeof(invalid.key_id));
    ASSERT_FALSE(break_identity_directory_encode_resolve_result(&invalid, encoded, sizeof(encoded)));
    memcpy(bad, good, sizeof(good));
    memset(bad + 16u, 0, 8u);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_resolve_result(bad, sizeof(good), &decoded), decoded);

    memset(encoded, 0xa5, sizeof(encoded));
    for (usize capacity = 0u; capacity < sizeof(encoded); ++capacity) {
        ASSERT_FALSE(break_identity_directory_encode_resolve_result(&result, encoded, capacity));
        ASSERT_TRUE(all_bytes(encoded, sizeof(encoded), 0xa5u));
    }
    ASSERT_FALSE(break_identity_directory_encode_resolve_result(NULL, encoded, sizeof(encoded)));
    ASSERT_FALSE(break_identity_directory_encode_resolve_result(&result, NULL, sizeof(encoded)));
}

TEST(snapshot_request_golden_bootstrap_and_round_trip)
{
    BreakIdentityDirectorySnapshotRequest request;
    BreakIdentityDirectorySnapshotRequest decoded;
    u8 out[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE];
    u8 expected[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE] = {0};

    ASSERT_EQ(BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE, 64u);
    memset(&request, 0, sizeof(request));
    request.epoch = test_epoch();
    request.known_revision = UINT64_C(0x1122334455667788);
    for (u32 i = 0u; i < 32u; ++i) request.known_hash.bytes[i] = (u8)(0xa0u + i);
    request.force_full = true;
    for (u32 i = 0u; i < 16u; ++i) expected[i] = (u8)i;
    put64(expected + 16u, UINT64_C(0x1122334455667788));
    for (u32 i = 0u; i < 32u; ++i) expected[24u + i] = (u8)(0xa0u + i);
    put32(expected + 56u, 1u);

    ASSERT_TRUE(break_identity_directory_encode_snapshot_request(&request, out, sizeof(out)));
    ASSERT_TRUE(memcmp(out, expected, sizeof(expected)) == 0);
    memset(&decoded, 0xa5, sizeof(decoded));
    ASSERT_TRUE(break_identity_directory_decode_snapshot_request(out, sizeof(out), &decoded));
    ASSERT_TRUE(memcmp(&decoded, &request, sizeof(request)) == 0);

    memset(&request, 0, sizeof(request));
    request.force_full = true;
    memset(expected, 0, sizeof(expected));
    put32(expected + 56u, 1u);
    ASSERT_TRUE(break_identity_directory_encode_snapshot_request(&request, out, sizeof(out)));
    ASSERT_TRUE(memcmp(out, expected, sizeof(expected)) == 0);
    ASSERT_TRUE(break_identity_directory_decode_snapshot_request(out, sizeof(out), &decoded));
    ASSERT_TRUE(memcmp(&decoded, &request, sizeof(request)) == 0);
}

TEST(snapshot_request_rejects_unknown_flags_reserved_and_bad_bootstrap)
{
    BreakIdentityDirectorySnapshotRequest request;
    BreakIdentityDirectorySnapshotRequest decoded;
    BreakIdentityDirectorySnapshotRequest invalid;
    u8 good[64];
    u8 bad[65];
    u8 encoded[64];

    memset(&request, 0, sizeof(request));
    request.epoch = test_epoch();
    request.known_revision = 1u;
    memcpy(request.known_hash.bytes, k_one_record_hash, 32u);
    ASSERT_TRUE(break_identity_directory_encode_snapshot_request(&request, good, sizeof(good)));
    for (usize size = 0u; size < sizeof(good); ++size) {
        ASSERT_DECODE_REJECT(
            break_identity_directory_decode_snapshot_request(good, size, &decoded), decoded);
    }
    memcpy(bad, good, sizeof(good));
    bad[64] = 0u;
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_request(bad, sizeof(bad), &decoded), decoded);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_request(NULL, sizeof(good), &decoded), decoded);
    ASSERT_FALSE(break_identity_directory_decode_snapshot_request(good, sizeof(good), NULL));

    memcpy(bad, good, sizeof(good));
    put32(bad + 56u, 2u);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_request(bad, sizeof(good), &decoded), decoded);
    memcpy(bad, good, sizeof(good));
    put32(bad + 56u, 0x80000000u);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_request(bad, sizeof(good), &decoded), decoded);
    memcpy(bad, good, sizeof(good));
    put32(bad + 60u, 1u);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_request(bad, sizeof(good), &decoded), decoded);

    memset(&request, 0, sizeof(request));
    request.force_full = true;
    ASSERT_TRUE(break_identity_directory_encode_snapshot_request(&request, good, sizeof(good)));
    invalid = request;
    invalid.force_full = false;
    ASSERT_FALSE(break_identity_directory_encode_snapshot_request(&invalid, encoded, sizeof(encoded)));
    memcpy(bad, good, sizeof(good));
    put32(bad + 56u, 0u);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_request(bad, sizeof(good), &decoded), decoded);
    invalid = request;
    invalid.known_revision = 1u;
    ASSERT_FALSE(break_identity_directory_encode_snapshot_request(&invalid, encoded, sizeof(encoded)));
    memcpy(bad, good, sizeof(good));
    put64(bad + 16u, 1u);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_request(bad, sizeof(good), &decoded), decoded);
    invalid = request;
    invalid.known_hash.bytes[0] = 1u;
    ASSERT_FALSE(break_identity_directory_encode_snapshot_request(&invalid, encoded, sizeof(encoded)));
    memcpy(bad, good, sizeof(good));
    bad[24] = 1u;
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_request(bad, sizeof(good), &decoded), decoded);

    request.epoch = test_epoch();
    memset(encoded, 0xa5, sizeof(encoded));
    for (usize capacity = 0u; capacity < sizeof(encoded); ++capacity) {
        ASSERT_FALSE(break_identity_directory_encode_snapshot_request(&request, encoded, capacity));
        ASSERT_TRUE(all_bytes(encoded, sizeof(encoded), 0xa5u));
    }
    ASSERT_FALSE(break_identity_directory_encode_snapshot_request(NULL, encoded, sizeof(encoded)));
    ASSERT_FALSE(break_identity_directory_encode_snapshot_request(&request, NULL, sizeof(encoded)));
}

TEST(snapshot_hash_golden_and_empty_hash)
{
    BreakIdentityDirectoryEpoch epoch = test_epoch();
    BreakIdentityDirectoryRecord record = one_record();
    BreakIdentityDirectoryHash hash;

    ASSERT_TRUE(break_identity_directory_compute_hash(&epoch, 1u, &record, 1u, &hash));
    ASSERT_TRUE(memcmp(hash.bytes, k_one_record_hash, sizeof(k_one_record_hash)) == 0);
    ASSERT_TRUE(hex_equals(hash.bytes, 32u,
        "b77d7c0af82bc0498b7c5510a1fa7e062d29cc59aa9e592553cdebcec29f7848"));
    ASSERT_TRUE(break_identity_directory_compute_hash(&epoch, 0u, NULL, 0u, &hash));
    ASSERT_TRUE(hex_equals(hash.bytes, 32u,
        "7b8061dcefd07ce502814cc2d4f7e5d3d1db71be45a9685a7b4f276c04b5bc8c"));

    ASSERT_FALSE(break_identity_directory_compute_hash(NULL, 0u, NULL, 0u, &hash));
    ASSERT_FALSE(break_identity_directory_compute_hash(&epoch, 0u, NULL, 1u, &hash));
    ASSERT_FALSE(break_identity_directory_compute_hash(
        &epoch, 0u, NULL, BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES + 1u, &hash));
    ASSERT_FALSE(break_identity_directory_compute_hash(&epoch, 0u, NULL, 0u, NULL));
}

TEST(snapshot_result_rejects_zero_epoch)
{
    BreakIdentityDirectorySnapshotResult result;
    BreakIdentityDirectorySnapshotResult decoded;
    u8 encoded[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE];
    usize encoded_size;

    for (u32 status = BREAK_IDENTITY_DIRECTORY_OK;
         status <= BREAK_IDENTITY_DIRECTORY_RETRY_LATER; ++status) {
        memset(&result, 0, sizeof(result));
        result.status = (BreakIdentityDirectoryStatus)status;
        ASSERT_TRUE(refresh_hash(&result));
        memset(encoded, 0xa5, sizeof(encoded));
        encoded_size = 99u;
        ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
            &result, encoded, sizeof(encoded), &encoded_size));
        ASSERT_EQ(encoded_size, 99u);
        ASSERT_TRUE(all_bytes(encoded, sizeof(encoded), 0xa5u));
        write_snapshot_wire(&result, encoded);
        ASSERT_DECODE_REJECT(break_identity_directory_decode_snapshot_result(
            encoded, sizeof(encoded), &decoded), decoded);

        result.snapshot.epoch.bytes[0] = 1u;
        ASSERT_TRUE(refresh_hash(&result));
        ASSERT_TRUE(break_identity_directory_encode_snapshot_result(
            &result, encoded, sizeof(encoded), &encoded_size));
        ASSERT_EQ(encoded_size, sizeof(encoded));
        ASSERT_TRUE(break_identity_directory_decode_snapshot_result(
            encoded, encoded_size, &decoded));
        ASSERT_TRUE(memcmp(&decoded, &result, sizeof(result)) == 0);
    }
}

TEST(snapshot_result_golden_and_non_full_statuses_round_trip)
{
    BreakIdentityDirectorySnapshotResult result;
    BreakIdentityDirectorySnapshotResult decoded;
    u8 out[64u + BREAK_IDENTITY_DIRECTORY_RECORD_SIZE];
    u8 expected[64u + BREAK_IDENTITY_DIRECTORY_RECORD_SIZE] = {0};
    usize out_size = 0u;

    ASSERT_EQ(BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE, 64u);
    ASSERT_EQ(BREAK_IDENTITY_DIRECTORY_RECORD_SIZE, 12u);
    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    result.snapshot.epoch = test_epoch();
    result.snapshot.revision = 1u;
    result.snapshot.count = 1u;
    result.snapshot.records[0] = one_record();
    memcpy(result.snapshot.hash.bytes, k_one_record_hash, 32u);
    for (u32 i = 0u; i < 16u; ++i) expected[4u + i] = (u8)i;
    put64(expected + 20u, 1u);
    put32(expected + 28u, 1u);
    memcpy(expected + 32u, k_one_record_hash, 32u);
    memcpy(expected + 64u, "device0a", 8u);
    put32(expected + 72u, 3u);

    ASSERT_TRUE(break_identity_directory_encode_snapshot_result(
        &result, out, sizeof(out), &out_size));
    ASSERT_EQ(out_size, sizeof(out));
    ASSERT_TRUE(memcmp(out, expected, sizeof(expected)) == 0);
    memset(&decoded, 0xa5, sizeof(decoded));
    ASSERT_TRUE(break_identity_directory_decode_snapshot_result(out, out_size, &decoded));
    ASSERT_TRUE(memcmp(&decoded, &result, sizeof(result)) == 0);

    result.snapshot.count = 0u;
    result.snapshot.revision = 0u;
    result.snapshot.records[0].preferred_slot = 8u;
    memset(result.snapshot.records[0].key_id, 0xff, 8u);
    ASSERT_TRUE(refresh_hash(&result));
    for (u32 status = BREAK_IDENTITY_DIRECTORY_UNCHANGED;
         status <= BREAK_IDENTITY_DIRECTORY_RETRY_LATER; ++status) {
        result.status = (BreakIdentityDirectoryStatus)status;
        ASSERT_TRUE(break_identity_directory_encode_snapshot_result(
            &result, out, sizeof(out), &out_size));
        ASSERT_EQ(out_size, BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE);
        ASSERT_TRUE(break_identity_directory_decode_snapshot_result(out, out_size, &decoded));
        ASSERT_EQ(decoded.status, result.status);
        ASSERT_EQ(decoded.snapshot.count, 0u);
        ASSERT_TRUE(all_bytes((const u8 *)decoded.snapshot.records,
                              sizeof(decoded.snapshot.records), 0u));
    }
}

TEST(snapshot_result_maximum_size_round_trip_and_capacity)
{
    static BreakIdentityDirectorySnapshotResult result;
    static BreakIdentityDirectorySnapshotResult decoded;
    static u8 wire[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE];
    static u8 over_wire[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE + 12u];
    usize out_size = 99u;

    ASSERT_EQ(BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES, 1024u);
    ASSERT_EQ(BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE, 12352u);
    ASSERT_TRUE(init_full_result(&result, BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES));
    ASSERT_TRUE(break_identity_directory_encode_snapshot_result(
        &result, wire, sizeof(wire), &out_size));
    ASSERT_EQ(out_size, 12352u);
    ASSERT_TRUE(break_identity_directory_decode_snapshot_result(wire, out_size, &decoded));
    ASSERT_EQ(decoded.snapshot.revision, 1024u);
    ASSERT_EQ(decoded.snapshot.count, 1024u);
    ASSERT_TRUE(memcmp(decoded.snapshot.records, result.snapshot.records,
                       sizeof(result.snapshot.records)) == 0);

    memset(wire, 0xa5, sizeof(wire));
    out_size = 77u;
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &result, wire, sizeof(wire) - 1u, &out_size));
    ASSERT_EQ(out_size, 77u);
    ASSERT_TRUE(all_bytes(wire, sizeof(wire), 0xa5u));
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(&result, NULL, sizeof(wire), &out_size));
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(&result, wire, sizeof(wire), NULL));
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(NULL, wire, sizeof(wire), &out_size));

    result.snapshot.count = BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES + 1u;
    result.snapshot.revision = BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES + 1u;
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &result, wire, sizeof(wire), &out_size));

    ASSERT_TRUE(init_full_result(&result, BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES));
    write_snapshot_wire(&result, over_wire);
    put32(over_wire + 28u, BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES + 1u);
    put64(over_wire + 20u, BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES + 1u);
    memset(over_wire + BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE, 0, 12u);
    ASSERT_DECODE_REJECT(break_identity_directory_decode_snapshot_result(
        over_wire, sizeof(over_wire), &decoded), decoded);
}

TEST(snapshot_result_rejects_duplicate_unsorted_zero_key_and_slot_eight)
{
    static BreakIdentityDirectorySnapshotResult result;
    static BreakIdentityDirectorySnapshotResult invalid;
    static BreakIdentityDirectorySnapshotResult decoded;
    u8 wire[64u + 2u * BREAK_IDENTITY_DIRECTORY_RECORD_SIZE];
    BreakIdentityDirectoryRecord swap;
    usize out_size = 0u;

    ASSERT_TRUE(init_full_result(&result, 2u));

    invalid = result;
    swap = invalid.snapshot.records[0];
    invalid.snapshot.records[0] = invalid.snapshot.records[1];
    invalid.snapshot.records[1] = swap;
    ASSERT_TRUE(refresh_hash(&invalid));
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &invalid, wire, sizeof(wire), &out_size));
    write_snapshot_wire(&invalid, wire);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(wire, sizeof(wire), &decoded), decoded);

    invalid = result;
    invalid.snapshot.records[1] = invalid.snapshot.records[0];
    ASSERT_TRUE(refresh_hash(&invalid));
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &invalid, wire, sizeof(wire), &out_size));
    write_snapshot_wire(&invalid, wire);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(wire, sizeof(wire), &decoded), decoded);

    invalid = result;
    memset(invalid.snapshot.records[0].key_id, 0, 8u);
    ASSERT_TRUE(refresh_hash(&invalid));
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &invalid, wire, sizeof(wire), &out_size));
    write_snapshot_wire(&invalid, wire);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(wire, sizeof(wire), &decoded), decoded);

    invalid = result;
    invalid.snapshot.records[0].preferred_slot = 8u;
    ASSERT_TRUE(refresh_hash(&invalid));
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &invalid, wire, sizeof(wire), &out_size));
    write_snapshot_wire(&invalid, wire);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(wire, sizeof(wire), &decoded), decoded);
}

TEST(snapshot_result_rejects_revision_count_mismatch)
{
    BreakIdentityDirectorySnapshotResult result;
    BreakIdentityDirectorySnapshotResult invalid;
    BreakIdentityDirectorySnapshotResult decoded;
    u8 wire[64u + BREAK_IDENTITY_DIRECTORY_RECORD_SIZE];
    usize out_size = 0u;

    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    result.snapshot.epoch = test_epoch();
    result.snapshot.revision = 1u;
    result.snapshot.count = 1u;
    result.snapshot.records[0] = one_record();
    ASSERT_TRUE(refresh_hash(&result));

    invalid = result;
    invalid.snapshot.revision = 0u;
    ASSERT_TRUE(refresh_hash(&invalid));
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &invalid, wire, sizeof(wire), &out_size));
    write_snapshot_wire(&invalid, wire);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(wire, sizeof(wire), &decoded), decoded);

    invalid = result;
    invalid.snapshot.revision = 2u;
    ASSERT_TRUE(refresh_hash(&invalid));
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &invalid, wire, sizeof(wire), &out_size));
    write_snapshot_wire(&invalid, wire);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(wire, sizeof(wire), &decoded), decoded);

    result.snapshot.count = 0u;
    result.snapshot.revision = 1u;
    ASSERT_TRUE(refresh_hash(&result));
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &result, wire, sizeof(wire), &out_size));
    write_snapshot_wire(&result, wire);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(wire, 64u, &decoded), decoded);
}

TEST(snapshot_result_rejects_wrong_hash_and_error_records)
{
    BreakIdentityDirectorySnapshotResult result;
    BreakIdentityDirectorySnapshotResult invalid;
    BreakIdentityDirectorySnapshotResult decoded;
    u8 wire[64u + BREAK_IDENTITY_DIRECTORY_RECORD_SIZE];
    usize out_size = 0u;

    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    result.snapshot.epoch = test_epoch();
    result.snapshot.revision = 1u;
    result.snapshot.count = 1u;
    result.snapshot.records[0] = one_record();
    ASSERT_TRUE(refresh_hash(&result));

    invalid = result;
    invalid.snapshot.hash.bytes[0] ^= 1u;
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &invalid, wire, sizeof(wire), &out_size));
    write_snapshot_wire(&invalid, wire);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(wire, sizeof(wire), &decoded), decoded);

    invalid = result;
    invalid.status = BREAK_IDENTITY_DIRECTORY_UNCHANGED;
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &invalid, wire, sizeof(wire), &out_size));
    write_snapshot_wire(&invalid, wire);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(wire, sizeof(wire), &decoded), decoded);

    invalid.status = (BreakIdentityDirectoryStatus)5;
    invalid.snapshot.count = 0u;
    invalid.snapshot.revision = 0u;
    ASSERT_FALSE(break_identity_directory_encode_snapshot_result(
        &invalid, wire, sizeof(wire), &out_size));
    write_snapshot_wire(&invalid, wire);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(wire, 64u, &decoded), decoded);
}

TEST(snapshot_result_rejects_every_truncation_and_trailing_byte)
{
    BreakIdentityDirectorySnapshotResult result;
    BreakIdentityDirectorySnapshotResult decoded;
    u8 good[64u + BREAK_IDENTITY_DIRECTORY_RECORD_SIZE];
    u8 bad[64u + BREAK_IDENTITY_DIRECTORY_RECORD_SIZE + 1u];
    usize out_size = 0u;

    memset(&result, 0, sizeof(result));
    result.status = BREAK_IDENTITY_DIRECTORY_OK;
    result.snapshot.epoch = test_epoch();
    result.snapshot.revision = 1u;
    result.snapshot.count = 1u;
    result.snapshot.records[0] = one_record();
    ASSERT_TRUE(refresh_hash(&result));
    ASSERT_TRUE(break_identity_directory_encode_snapshot_result(
        &result, good, sizeof(good), &out_size));
    for (usize size = 0u; size < sizeof(good); ++size) {
        ASSERT_DECODE_REJECT(
            break_identity_directory_decode_snapshot_result(good, size, &decoded), decoded);
    }
    memcpy(bad, good, sizeof(good));
    bad[sizeof(good)] = 0u;
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(bad, sizeof(bad), &decoded), decoded);
    ASSERT_DECODE_REJECT(
        break_identity_directory_decode_snapshot_result(NULL, sizeof(good), &decoded), decoded);
    ASSERT_FALSE(break_identity_directory_decode_snapshot_result(good, sizeof(good), NULL));
}

TEST(directory_registry_contains_only_the_four_authenticated_idempotent_messages)
{
    static const u16 ids[] = {
        BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE,
        BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT,
        BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT,
        BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT_RESULT
    };
    static const usize limits[] = {12u, 40u, 64u, 12352u};
    BreakNetMessageRegistry registry;
    const BreakNetMessageRegistry *defaults = break_net_message_registry_default();
    usize default_count = defaults->count;

    ASSERT_EQ(ids[0], 0x4010u);
    ASSERT_EQ(ids[1], 0x4011u);
    ASSERT_EQ(ids[2], 0x4012u);
    ASSERT_EQ(ids[3], 0x4013u);
    memset(&registry, 0xa5, sizeof(registry));
    break_identity_directory_message_registry(&registry);
    ASSERT_EQ(registry.count, 4u);
    for (usize i = 0u; i < 4u; ++i) {
        const BreakNetMessageDefinition *definition =
            break_net_message_registry_lookup(&registry, ids[i]);
        ASSERT_NOT_NULL(definition);
        ASSERT_EQ(definition->minimum_version, 1u);
        ASSERT_EQ(definition->maximum_version, 1u);
        ASSERT_EQ(definition->payload_limit, limits[i]);
        ASSERT_EQ(definition->phase, BREAK_NET_MESSAGE_PHASE_AUTHENTICATED);
        ASSERT_EQ(definition->duplicate_policy, BREAK_NET_DUPLICATE_IDEMPOTENT);
        ASSERT_TRUE(break_net_message_definition_supports_version(definition, 1u));
        ASSERT_FALSE(break_net_message_definition_supports_version(definition, 2u));
    }
    ASSERT_TRUE(break_net_message_registry_lookup(&registry, 0x400fu) == NULL);
    ASSERT_TRUE(break_net_message_registry_lookup(&registry, 0x4014u) == NULL);
    break_identity_directory_message_registry(NULL);
    ASSERT_EQ(defaults->count, default_count);
    for (usize i = 0u; i < 4u; ++i) {
        ASSERT_TRUE(break_net_message_registry_lookup(defaults, ids[i]) == NULL);
    }
}

TEST_MAIN_BEGIN()
    RUN_TEST(resolve_request_golden_and_round_trip);
    RUN_TEST(resolve_request_rejects_invalid_fields_lengths_and_capacity);
    RUN_TEST(resolve_result_golden_and_all_statuses_round_trip);
    RUN_TEST(resolve_result_rejects_invalid_status_key_slot_and_lengths);
    RUN_TEST(snapshot_request_golden_bootstrap_and_round_trip);
    RUN_TEST(snapshot_request_rejects_unknown_flags_reserved_and_bad_bootstrap);
    RUN_TEST(snapshot_hash_golden_and_empty_hash);
    RUN_TEST(snapshot_result_rejects_zero_epoch);
    RUN_TEST(snapshot_result_golden_and_non_full_statuses_round_trip);
    RUN_TEST(snapshot_result_maximum_size_round_trip_and_capacity);
    RUN_TEST(snapshot_result_rejects_duplicate_unsorted_zero_key_and_slot_eight);
    RUN_TEST(snapshot_result_rejects_revision_count_mismatch);
    RUN_TEST(snapshot_result_rejects_wrong_hash_and_error_records);
    RUN_TEST(snapshot_result_rejects_every_truncation_and_trailing_byte);
    RUN_TEST(directory_registry_contains_only_the_four_authenticated_idempotent_messages);
TEST_MAIN_END()
