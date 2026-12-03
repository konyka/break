#include <network/break_identity_directory_wire.h>

#include <crypto/break_crypto.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef enum MessageKind {
    MESSAGE_RESOLVE_REQUEST = 0,
    MESSAGE_RESOLVE_RESULT,
    MESSAGE_SNAPSHOT_REQUEST,
    MESSAGE_SNAPSHOT_RESULT,
    MESSAGE_KIND_COUNT
} MessageKind;

typedef union WireModel {
    BreakIdentityDirectoryResolveRequest resolve_request;
    BreakIdentityDirectoryResolveResult resolve_result;
    BreakIdentityDirectorySnapshotRequest snapshot_request;
    BreakIdentityDirectorySnapshotResult snapshot_result;
} WireModel;

static u64 rng_state;

static u32 rnd(void)
{
    rng_state = rng_state * UINT64_C(6364136223846793005) +
                UINT64_C(1442695040888963407);
    return (u32)(rng_state >> 32u);
}

static u32 read32(const u8 *input)
{
    return (u32)input[0] | ((u32)input[1] << 8u) |
           ((u32)input[2] << 16u) | ((u32)input[3] << 24u);
}

static u64 read64(const u8 *input)
{
    return (u64)read32(input) | ((u64)read32(input + 4u) << 32u);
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

static bool bytes_zero(const u8 *bytes, usize size)
{
    for (usize i = 0u; i < size; ++i) {
        if (bytes[i] != 0u) return false;
    }
    return true;
}

static void random_bytes(u8 *out, usize size)
{
    for (usize i = 0u; i < size; ++i) out[i] = (u8)rnd();
}

static u64 random_u64(void)
{
    return (u64)rnd() | ((u64)rnd() << 32u);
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

static bool reference_resolve_request(const u8 *data, usize size, WireModel *out)
{
    if (size != BREAK_IDENTITY_DIRECTORY_RESOLVE_REQUEST_SIZE ||
        bytes_zero(data, 8u) || read32(data + 8u) >= 8u) {
        return false;
    }
    memcpy(out->resolve_request.key_id, data, 8u);
    out->resolve_request.candidate_slot = read32(data + 8u);
    return true;
}

static bool reference_resolve_result(const u8 *data, usize size, WireModel *out)
{
    u32 status;
    u32 preferred_slot;
    if (size != BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE) return false;
    status = read32(data);
    preferred_slot = read32(data + 4u);
    if (status > BREAK_IDENTITY_DIRECTORY_RETRY_LATER ||
        (status != BREAK_IDENTITY_DIRECTORY_INVALID && bytes_zero(data + 16u, 8u)) ||
        (status == BREAK_IDENTITY_DIRECTORY_OK ? preferred_slot >= 8u : preferred_slot != 0u)) {
        return false;
    }
    out->resolve_result.status = (BreakIdentityDirectoryStatus)status;
    out->resolve_result.preferred_slot = preferred_slot;
    out->resolve_result.revision = read64(data + 8u);
    memcpy(out->resolve_result.key_id, data + 16u, 8u);
    memcpy(out->resolve_result.epoch.bytes, data + 24u, 16u);
    return true;
}

static bool reference_snapshot_request(const u8 *data, usize size, WireModel *out)
{
    u32 flags;
    bool zero_epoch;
    if (size != BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE) return false;
    flags = read32(data + 56u);
    zero_epoch = bytes_zero(data, 16u);
    if ((flags & ~1u) != 0u || read32(data + 60u) != 0u ||
        (zero_epoch && (read64(data + 16u) != 0u || !bytes_zero(data + 24u, 32u) || flags != 1u))) {
        return false;
    }
    memcpy(out->snapshot_request.epoch.bytes, data, 16u);
    out->snapshot_request.known_revision = read64(data + 16u);
    memcpy(out->snapshot_request.known_hash.bytes, data + 24u, 32u);
    out->snapshot_request.force_full = flags == 1u;
    return true;
}

static bool reference_snapshot_result(const u8 *data, usize size, WireModel *out)
{
    BreakIdentityDirectoryHash hash;
    u32 status;
    u32 count;
    u64 revision;
    if (size < BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE) return false;
    status = read32(data);
    revision = read64(data + 20u);
    count = read32(data + 28u);
    if (status > BREAK_IDENTITY_DIRECTORY_RETRY_LATER ||
        bytes_zero(data + 4u, 16u) ||
        count > BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES ||
        size != BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE +
                    (usize)count * BREAK_IDENTITY_DIRECTORY_RECORD_SIZE ||
        (status != BREAK_IDENTITY_DIRECTORY_OK && count != 0u) ||
        (status == BREAK_IDENTITY_DIRECTORY_OK && revision != count)) {
        return false;
    }
    out->snapshot_result.status = (BreakIdentityDirectoryStatus)status;
    memcpy(out->snapshot_result.snapshot.epoch.bytes, data + 4u, 16u);
    out->snapshot_result.snapshot.revision = revision;
    out->snapshot_result.snapshot.count = count;
    memcpy(out->snapshot_result.snapshot.hash.bytes, data + 32u, 32u);
    for (u32 i = 0u; i < count; ++i) {
        const u8 *record = data + 64u + (usize)i * 12u;
        if (bytes_zero(record, 8u) || read32(record + 8u) >= 8u ||
            (i != 0u && memcmp(data + 64u + (usize)(i - 1u) * 12u, record, 8u) >= 0)) {
            return false;
        }
        memcpy(out->snapshot_result.snapshot.records[i].key_id, record, 8u);
        out->snapshot_result.snapshot.records[i].preferred_slot = read32(record + 8u);
    }
    if (status == BREAK_IDENTITY_DIRECTORY_OK) {
        if (!reference_hash(&out->snapshot_result.snapshot.epoch, revision,
                            out->snapshot_result.snapshot.records, count, &hash) ||
            memcmp(hash.bytes, data + 32u, 32u) != 0) {
            return false;
        }
    }
    return true;
}

static bool reference_decode(MessageKind kind, const u8 *data, usize size, WireModel *out)
{
    memset(out, 0, sizeof(*out));
    if (!data) return false;
    switch (kind) {
        case MESSAGE_RESOLVE_REQUEST:
            return reference_resolve_request(data, size, out);
        case MESSAGE_RESOLVE_RESULT:
            return reference_resolve_result(data, size, out);
        case MESSAGE_SNAPSHOT_REQUEST:
            return reference_snapshot_request(data, size, out);
        case MESSAGE_SNAPSHOT_RESULT:
            return reference_snapshot_result(data, size, out);
        default:
            return false;
    }
}

static bool actual_decode(MessageKind kind, const u8 *data, usize size, WireModel *out)
{
    switch (kind) {
        case MESSAGE_RESOLVE_REQUEST:
            return break_identity_directory_decode_resolve_request(
                data, size, &out->resolve_request);
        case MESSAGE_RESOLVE_RESULT:
            return break_identity_directory_decode_resolve_result(
                data, size, &out->resolve_result);
        case MESSAGE_SNAPSHOT_REQUEST:
            return break_identity_directory_decode_snapshot_request(
                data, size, &out->snapshot_request);
        case MESSAGE_SNAPSHOT_RESULT:
            return break_identity_directory_decode_snapshot_result(
                data, size, &out->snapshot_result);
        default:
            return false;
    }
}

static bool actual_encode(MessageKind kind, const WireModel *model, u8 *out, usize capacity,
                          usize *out_size)
{
    switch (kind) {
        case MESSAGE_RESOLVE_REQUEST:
            *out_size = BREAK_IDENTITY_DIRECTORY_RESOLVE_REQUEST_SIZE;
            return break_identity_directory_encode_resolve_request(
                &model->resolve_request, out, capacity);
        case MESSAGE_RESOLVE_RESULT:
            *out_size = BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE;
            return break_identity_directory_encode_resolve_result(
                &model->resolve_result, out, capacity);
        case MESSAGE_SNAPSHOT_REQUEST:
            *out_size = BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE;
            return break_identity_directory_encode_snapshot_request(
                &model->snapshot_request, out, capacity);
        case MESSAGE_SNAPSHOT_RESULT:
            return break_identity_directory_encode_snapshot_result(
                &model->snapshot_result, out, capacity, out_size);
        default:
            return false;
    }
}

static usize model_size(MessageKind kind)
{
    switch (kind) {
        case MESSAGE_RESOLVE_REQUEST:
            return sizeof(BreakIdentityDirectoryResolveRequest);
        case MESSAGE_RESOLVE_RESULT:
            return sizeof(BreakIdentityDirectoryResolveResult);
        case MESSAGE_SNAPSHOT_REQUEST:
            return sizeof(BreakIdentityDirectorySnapshotRequest);
        case MESSAGE_SNAPSHOT_RESULT:
            return sizeof(BreakIdentityDirectorySnapshotResult);
        default:
            return 0u;
    }
}

static void make_key(u8 key_id[8], u32 index)
{
    memcpy(key_id, "key\0", 4u);
    key_id[4] = (u8)(index >> 24u);
    key_id[5] = (u8)(index >> 16u);
    key_id[6] = (u8)(index >> 8u);
    key_id[7] = (u8)index;
}

static void write_snapshot_model(const BreakIdentityDirectorySnapshotResult *result, u8 *out)
{
    write32(out, (u32)result->status);
    memcpy(out + 4u, result->snapshot.epoch.bytes, 16u);
    write64(out + 20u, result->snapshot.revision);
    write32(out + 28u, result->snapshot.count);
    memcpy(out + 32u, result->snapshot.hash.bytes, 32u);
    for (u32 i = 0u; i < result->snapshot.count; ++i) {
        memcpy(out + 64u + (usize)i * 12u, result->snapshot.records[i].key_id, 8u);
        write32(out + 72u + (usize)i * 12u, result->snapshot.records[i].preferred_slot);
    }
}

static bool build_model(MessageKind kind, WireModel *model)
{
    memset(model, 0, sizeof(*model));
    switch (kind) {
        case MESSAGE_RESOLVE_REQUEST:
            memcpy(model->resolve_request.key_id, "device0a", 8u);
            model->resolve_request.candidate_slot = rnd() % 8u;
            return true;
        case MESSAGE_RESOLVE_RESULT:
            model->resolve_result.status = (BreakIdentityDirectoryStatus)(rnd() % 5u);
            model->resolve_result.preferred_slot =
                model->resolve_result.status == BREAK_IDENTITY_DIRECTORY_OK ? rnd() % 8u : 0u;
            model->resolve_result.revision = random_u64() % 1025u;
            memcpy(model->resolve_result.key_id, "device0a", 8u);
            random_bytes(model->resolve_result.epoch.bytes, 16u);
            return true;
        case MESSAGE_SNAPSHOT_REQUEST:
            if (rnd() % 4u == 0u) {
                model->snapshot_request.force_full = true;
            } else {
                random_bytes(model->snapshot_request.epoch.bytes, 16u);
                model->snapshot_request.known_revision = random_u64();
                random_bytes(model->snapshot_request.known_hash.bytes, 32u);
                model->snapshot_request.force_full = (rnd() & 1u) != 0u;
            }
            return true;
        case MESSAGE_SNAPSHOT_RESULT: {
            u32 count = 0u;
            model->snapshot_result.status = (BreakIdentityDirectoryStatus)(rnd() % 5u);
            random_bytes(model->snapshot_result.snapshot.epoch.bytes, 16u);
            if (model->snapshot_result.status == BREAK_IDENTITY_DIRECTORY_OK) {
                switch (rnd() % 8u) {
                    case 0u: count = 0u; break;
                    case 1u: count = 1u; break;
                    case 2u: count = 2u; break;
                    case 3u: count = 7u; break;
                    case 4u: count = 64u; break;
                    case 5u: count = BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES; break;
                    default: count = rnd() % 33u; break;
                }
                model->snapshot_result.snapshot.count = count;
                model->snapshot_result.snapshot.revision = count;
                for (u32 i = 0u; i < count; ++i) {
                    make_key(model->snapshot_result.snapshot.records[i].key_id, i);
                    model->snapshot_result.snapshot.records[i].preferred_slot = rnd() % 8u;
                }
                return reference_hash(&model->snapshot_result.snapshot.epoch, count,
                                      model->snapshot_result.snapshot.records, count,
                                      &model->snapshot_result.snapshot.hash);
            }
            model->snapshot_result.snapshot.revision = random_u64();
            random_bytes(model->snapshot_result.snapshot.hash.bytes, 32u);
            return true;
        }
        default:
            return false;
    }
}

static void flip_random_byte(u8 *buffer, usize size)
{
    if (size != 0u) buffer[rnd() % size] ^= (u8)(1u << (rnd() % 8u));
}

static usize mutate(MessageKind kind, WireModel *model, u8 *buffer, usize size)
{
    u32 action = rnd() % 14u;
    if (action == 0u) return size;
    if (action == 1u) {
        u32 operations = rnd() % 4u + 1u;
        for (u32 i = 0u; i < operations; ++i) flip_random_byte(buffer, size);
        return size;
    }
    if (action == 2u) return size == 0u ? 0u : rnd() % size;
    if (action == 3u) {
        buffer[size] = (u8)rnd();
        return size + 1u;
    }
    if (action == 4u && kind == MESSAGE_SNAPSHOT_REQUEST) {
        write32(buffer + 56u, (rnd() & 1u) != 0u ? 2u : 0x80000000u);
        return size;
    }
    if (action == 5u && kind == MESSAGE_SNAPSHOT_REQUEST) {
        write32(buffer + 60u, rnd() + 1u);
        return size;
    }
    if (action == 6u && kind == MESSAGE_SNAPSHOT_RESULT) {
        buffer[32u + rnd() % 32u] ^= (u8)(1u << (rnd() % 8u));
        return size;
    }
    if (action == 7u && kind == MESSAGE_SNAPSHOT_RESULT &&
        model->snapshot_result.status == BREAK_IDENTITY_DIRECTORY_OK) {
        u32 count = model->snapshot_result.snapshot.count;
        model->snapshot_result.snapshot.revision = count == 0u ? 1u : (u64)count - 1u;
        if (!reference_hash(&model->snapshot_result.snapshot.epoch,
                            model->snapshot_result.snapshot.revision,
                            model->snapshot_result.snapshot.records, count,
                            &model->snapshot_result.snapshot.hash)) {
            abort();
        }
        write_snapshot_model(&model->snapshot_result, buffer);
        return size;
    }
    if (action == 8u &&
        (kind == MESSAGE_RESOLVE_RESULT || kind == MESSAGE_SNAPSHOT_RESULT)) {
        write32(buffer, 5u);
        return size;
    }
    if (action == 9u && kind == MESSAGE_SNAPSHOT_RESULT &&
        model->snapshot_result.status == BREAK_IDENTITY_DIRECTORY_OK &&
        model->snapshot_result.snapshot.count >= 2u) {
        BreakIdentityDirectorySnapshot *snapshot = &model->snapshot_result.snapshot;
        if ((rnd() & 1u) != 0u) {
            BreakIdentityDirectoryRecord swap = snapshot->records[0];
            snapshot->records[0] = snapshot->records[1];
            snapshot->records[1] = swap;
        } else {
            snapshot->records[1] = snapshot->records[0];
        }
        if (!reference_hash(&snapshot->epoch, snapshot->revision, snapshot->records,
                            snapshot->count, &snapshot->hash)) {
            abort();
        }
        write_snapshot_model(&model->snapshot_result, buffer);
        return size;
    }
    if (action == 10u && kind == MESSAGE_SNAPSHOT_RESULT &&
        model->snapshot_result.status == BREAK_IDENTITY_DIRECTORY_OK &&
        model->snapshot_result.snapshot.count != 0u) {
        BreakIdentityDirectorySnapshot *snapshot = &model->snapshot_result.snapshot;
        if ((rnd() & 1u) != 0u) {
            memset(snapshot->records[0].key_id, 0, 8u);
        } else {
            snapshot->records[0].preferred_slot = 8u;
        }
        if (!reference_hash(&snapshot->epoch, snapshot->revision, snapshot->records,
                            snapshot->count, &snapshot->hash)) {
            abort();
        }
        write_snapshot_model(&model->snapshot_result, buffer);
        return size;
    }
    if (action == 11u) {
        if (kind == MESSAGE_RESOLVE_REQUEST) {
            memset(buffer, 0, 8u);
        } else if (kind == MESSAGE_RESOLVE_RESULT) {
            memset(buffer + 16u, 0, 8u);
        } else if (kind == MESSAGE_SNAPSHOT_REQUEST) {
            memset(buffer, 0, 56u);
            write32(buffer + 56u, 0u);
        } else {
            flip_random_byte(buffer, size);
        }
        return size;
    }
    if (action == 12u && kind == MESSAGE_RESOLVE_REQUEST) {
        write32(buffer + 8u, 8u);
        return size;
    }
    if (action == 13u && kind == MESSAGE_RESOLVE_RESULT) {
        model->resolve_result.status = BREAK_IDENTITY_DIRECTORY_OK;
        write32(buffer, BREAK_IDENTITY_DIRECTORY_OK);
        write32(buffer + 4u, 8u);
        return size;
    }
    flip_random_byte(buffer, size);
    return size;
}

static int check_one(MessageKind kind, const u8 *data, usize size, bool *accepted)
{
    WireModel expected;
    WireModel actual;
    u8 before[sizeof(actual)];
    u8 again[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE];
    usize again_size = 0u;
    bool expected_ok = reference_decode(kind, data, size, &expected);
    bool actual_ok;

    memset(&actual, 0xa5, sizeof(actual));
    memcpy(before, &actual, sizeof(actual));
    actual_ok = actual_decode(kind, data, size, &actual);
    if (actual_ok != expected_ok) {
        fprintf(stderr, "identity directory fuzz: model disagreement kind=%d expected=%d actual=%d\n",
                (int)kind, expected_ok ? 1 : 0, actual_ok ? 1 : 0);
        return 1;
    }
    if (!actual_ok) {
        if (memcmp(before, &actual, sizeof(actual)) != 0) {
            fprintf(stderr, "identity directory fuzz: rejection modified output kind=%d\n", (int)kind);
            return 1;
        }
        *accepted = false;
        return 0;
    }
    if (memcmp(&expected, &actual, model_size(kind)) != 0) {
        fprintf(stderr, "identity directory fuzz: decoded model mismatch kind=%d\n", (int)kind);
        return 1;
    }
    if (!actual_encode(kind, &actual, again, sizeof(again), &again_size) ||
        again_size != size || memcmp(again, data, size) != 0) {
        fprintf(stderr, "identity directory fuzz: accepted input is not canonical kind=%d\n", (int)kind);
        return 1;
    }
    *accepted = true;
    return 0;
}

static int check_zero_epoch_snapshot_results(unsigned long *coverage)
{
    WireModel model;
    u8 wire[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE];
    u8 encoded[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE];

    for (u32 status = BREAK_IDENTITY_DIRECTORY_OK;
         status <= BREAK_IDENTITY_DIRECTORY_RETRY_LATER; ++status) {
        usize encoded_size = 0u;
        bool accepted = false;
        memset(&model, 0, sizeof(model));
        model.snapshot_result.status = (BreakIdentityDirectoryStatus)status;
        if (!reference_hash(&model.snapshot_result.snapshot.epoch, 0u, NULL, 0u,
                            &model.snapshot_result.snapshot.hash)) {
            abort();
        }
        write_snapshot_model(&model.snapshot_result, wire);
        if (actual_encode(MESSAGE_SNAPSHOT_RESULT, &model, encoded, sizeof(encoded),
                          &encoded_size)) {
            fprintf(stderr,
                    "identity directory fuzz: zero-epoch snapshot encode accepted status=%u\n",
                    (unsigned)status);
            return 1;
        }
        if (check_one(MESSAGE_SNAPSHOT_RESULT, wire, sizeof(wire), &accepted) != 0) {
            fprintf(stderr, "identity directory fuzz: deterministic zero epoch status=%u\n",
                    (unsigned)status);
            return 1;
        }
        if (accepted) {
            fprintf(stderr, "identity directory fuzz: zero-epoch snapshot decode accepted\n");
            return 1;
        }

        model.snapshot_result.snapshot.epoch.bytes[0] = 1u;
        if (!reference_hash(&model.snapshot_result.snapshot.epoch, 0u, NULL, 0u,
                            &model.snapshot_result.snapshot.hash)) {
            abort();
        }
        if (!actual_encode(MESSAGE_SNAPSHOT_RESULT, &model, encoded, sizeof(encoded),
                           &encoded_size) ||
            encoded_size != sizeof(wire)) {
            fprintf(stderr, "identity directory fuzz: nonzero snapshot encode rejected\n");
            return 1;
        }
        write_snapshot_model(&model.snapshot_result, wire);
        if (memcmp(wire, encoded, sizeof(wire)) != 0) {
            fprintf(stderr, "identity directory fuzz: nonzero snapshot encode mismatch\n");
            return 1;
        }
        if (check_one(MESSAGE_SNAPSHOT_RESULT, encoded, sizeof(encoded), &accepted) != 0 ||
            !accepted) {
            fprintf(stderr, "identity directory fuzz: nonzero snapshot positive control failed\n");
            return 1;
        }
        ++*coverage;
    }
    return 0;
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
    static WireModel model;
    static u8 buffer[BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE + 1u];
    unsigned long seed = 97ul;
    unsigned long iterations = 20000ul;
    unsigned long accepted_count = 0ul;
    unsigned long rejected_count = 0ul;
    unsigned long zero_epoch_coverage = 0ul;

    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--seed") == 0 && i + 1 < argc) {
            if (!parse_number(argv[++i], &seed)) return 2;
        } else if (strcmp(argv[i], "--iterations") == 0 && i + 1 < argc) {
            if (!parse_number(argv[++i], &iterations) || iterations == 0ul) return 2;
        } else {
            fprintf(stderr, "usage: %s [--seed N] [--iterations N]\n", argv[0]);
            return 2;
        }
    }
    if (check_zero_epoch_snapshot_results(&zero_epoch_coverage) != 0) return 1;
    rng_state = (u64)seed ^ UINT64_C(0x9e3779b97f4a7c15);
    for (unsigned long iteration = 0ul; iteration < iterations; ++iteration) {
        MessageKind kind = (MessageKind)(rnd() % MESSAGE_KIND_COUNT);
        usize size = 0u;
        bool accepted = false;
        if (!build_model(kind, &model) ||
            !actual_encode(kind, &model, buffer,
                           BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE, &size)) {
            fprintf(stderr, "identity directory fuzz: could not build seed kind=%d\n", (int)kind);
            return 2;
        }
        size = mutate(kind, &model, buffer, size);
        if (check_one(kind, buffer, size, &accepted) != 0) {
            fprintf(stderr, "identity directory fuzz: seed=%lu iteration=%lu kind=%d size=%lu\n",
                    seed, iteration, (int)kind, (unsigned long)size);
            return 1;
        }
        if (accepted) {
            ++accepted_count;
        } else {
            ++rejected_count;
        }
    }
    printf("fuzz_break_identity_directory_wire: seed=%lu iterations=%lu accepted=%lu rejected=%lu "
           "zero_epoch_coverage=%lu\n",
           seed, iterations, accepted_count, rejected_count, zero_epoch_coverage);
    return 0;
}
