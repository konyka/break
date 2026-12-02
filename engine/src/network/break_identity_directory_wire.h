#pragma once

#include <core/types.h>
#include <network/break_net_message_registry.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES 1024u
#define BREAK_IDENTITY_DIRECTORY_EPOCH_SIZE 16u
#define BREAK_IDENTITY_DIRECTORY_HASH_SIZE 32u
#define BREAK_IDENTITY_DIRECTORY_RESOLVE_REQUEST_SIZE 12u
#define BREAK_IDENTITY_DIRECTORY_RESOLVE_RESULT_SIZE 40u
#define BREAK_IDENTITY_DIRECTORY_SNAPSHOT_REQUEST_SIZE 64u
#define BREAK_IDENTITY_DIRECTORY_SNAPSHOT_HEADER_SIZE 64u
#define BREAK_IDENTITY_DIRECTORY_RECORD_SIZE 12u
#define BREAK_IDENTITY_DIRECTORY_SNAPSHOT_MAX_SIZE 12352u

#define BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE 0x4010u
#define BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_RESOLVE_RESULT 0x4011u
#define BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT 0x4012u
#define BREAK_NET_MESSAGE_ID_IDENTITY_DIRECTORY_SNAPSHOT_RESULT 0x4013u

typedef struct { u8 bytes[16]; } BreakIdentityDirectoryEpoch;
typedef struct { u8 bytes[32]; } BreakIdentityDirectoryHash;
typedef struct { u8 key_id[8]; u32 preferred_slot; } BreakIdentityDirectoryRecord;
typedef struct {
    BreakIdentityDirectoryEpoch epoch;
    u64 revision;
    BreakIdentityDirectoryHash hash;
    BreakIdentityDirectoryRecord records[BREAK_IDENTITY_DIRECTORY_MAX_IDENTITIES];
    u32 count;
} BreakIdentityDirectorySnapshot;
typedef enum BreakIdentityDirectoryStatus {
    BREAK_IDENTITY_DIRECTORY_OK = 0,
    BREAK_IDENTITY_DIRECTORY_UNCHANGED,
    BREAK_IDENTITY_DIRECTORY_INVALID,
    BREAK_IDENTITY_DIRECTORY_CAPACITY_FULL,
    BREAK_IDENTITY_DIRECTORY_RETRY_LATER
} BreakIdentityDirectoryStatus;
typedef struct { u8 key_id[8]; u32 candidate_slot; } BreakIdentityDirectoryResolveRequest;
typedef struct {
    BreakIdentityDirectoryStatus status;
    u32 preferred_slot;
    u64 revision;
    u8 key_id[8];
    BreakIdentityDirectoryEpoch epoch;
} BreakIdentityDirectoryResolveResult;
typedef struct {
    BreakIdentityDirectoryEpoch epoch;
    u64 known_revision;
    BreakIdentityDirectoryHash known_hash;
    bool force_full;
} BreakIdentityDirectorySnapshotRequest;
typedef struct {
    BreakIdentityDirectoryStatus status;
    BreakIdentityDirectorySnapshot snapshot;
} BreakIdentityDirectorySnapshotResult;

bool break_identity_directory_encode_resolve_request(
    const BreakIdentityDirectoryResolveRequest *request, u8 *out, usize capacity);
bool break_identity_directory_decode_resolve_request(
    const void *data, usize size, BreakIdentityDirectoryResolveRequest *out);
bool break_identity_directory_encode_resolve_result(
    const BreakIdentityDirectoryResolveResult *result, u8 *out, usize capacity);
bool break_identity_directory_decode_resolve_result(
    const void *data, usize size, BreakIdentityDirectoryResolveResult *out);
bool break_identity_directory_encode_snapshot_request(
    const BreakIdentityDirectorySnapshotRequest *request, u8 *out, usize capacity);
bool break_identity_directory_decode_snapshot_request(
    const void *data, usize size, BreakIdentityDirectorySnapshotRequest *out);
bool break_identity_directory_encode_snapshot_result(
    const BreakIdentityDirectorySnapshotResult *result, u8 *out,
    usize capacity, usize *out_size);
bool break_identity_directory_decode_snapshot_result(
    const void *data, usize size, BreakIdentityDirectorySnapshotResult *out);
void break_identity_directory_message_registry(BreakNetMessageRegistry *registry);
bool break_identity_directory_compute_hash(
    const BreakIdentityDirectoryEpoch *epoch, u64 revision,
    const BreakIdentityDirectoryRecord *records, u32 count,
    BreakIdentityDirectoryHash *out_hash);

#ifdef __cplusplus
}
#endif
