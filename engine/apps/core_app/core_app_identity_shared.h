#pragma once

#include <core/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CORE_APP_IDENTITY_SHARED_MAX_IDENTITIES 1024u
#define CORE_APP_IDENTITY_SHARED_MAX_SLOTS 8u

typedef enum CoreAppIdentitySharedResult {
    CORE_APP_IDENTITY_SHARED_OK = 0,
    CORE_APP_IDENTITY_SHARED_BUSY,
    CORE_APP_IDENTITY_SHARED_FAILED,
    CORE_APP_IDENTITY_SHARED_CONFLICT,
    CORE_APP_IDENTITY_SHARED_OVERLOAD,
    CORE_APP_IDENTITY_SHARED_DURABILITY_UNKNOWN
} CoreAppIdentitySharedResult;

typedef enum CoreAppIdentitySharedStage {
    CORE_APP_IDENTITY_SHARED_STAGE_NONE = 0,
    CORE_APP_IDENTITY_SHARED_STAGE_OPEN,
    CORE_APP_IDENTITY_SHARED_STAGE_LOCK,
    CORE_APP_IDENTITY_SHARED_STAGE_READ,
    CORE_APP_IDENTITY_SHARED_STAGE_PARSE,
    CORE_APP_IDENTITY_SHARED_STAGE_WRITE,
    CORE_APP_IDENTITY_SHARED_STAGE_COMMIT,
    CORE_APP_IDENTITY_SHARED_STAGE_UNLOCK,
    CORE_APP_IDENTITY_SHARED_STAGE_CLOSE
} CoreAppIdentitySharedStage;

typedef struct CoreAppIdentitySharedOutcome {
    CoreAppIdentitySharedResult result;
    CoreAppIdentitySharedStage stage;
    bool changed;
} CoreAppIdentitySharedOutcome;

typedef struct CoreAppIdentitySharedConfig {
    const char *path;
    u32 slot_capacity;
} CoreAppIdentitySharedConfig;

typedef struct CoreAppIdentityShared CoreAppIdentityShared;

CoreAppIdentityShared *core_app_identity_shared_create(
    const CoreAppIdentitySharedConfig *config, CoreAppIdentitySharedOutcome *outcome);
void core_app_identity_shared_destroy(CoreAppIdentityShared *shared);
CoreAppIdentitySharedOutcome core_app_identity_shared_refresh(CoreAppIdentityShared *shared);
CoreAppIdentitySharedOutcome core_app_identity_shared_resolve(
    CoreAppIdentityShared *shared, const u8 key_id[8], u32 candidate_slot,
    u32 *preferred_slot);
bool core_app_identity_shared_lookup(const CoreAppIdentityShared *shared,
                                     const u8 key_id[8], u32 *preferred_slot);
u32 core_app_identity_shared_count(const CoreAppIdentityShared *shared);

typedef struct CoreAppIdentitySharedRecord {
    u8 key_id[8];
    u32 preferred_slot;
} CoreAppIdentitySharedRecord;

#ifdef CORE_APP_IDENTITY_SHARED_TESTING
CoreAppIdentitySharedResult core_app_identity_shared_parse_for_test(
    const void *data, usize size, u32 slot_capacity,
    CoreAppIdentitySharedRecord *records, u32 *count);
bool core_app_identity_shared_encode_for_test(
    const CoreAppIdentitySharedRecord *records, u32 count,
    char *text, usize capacity, usize *size);
void core_app_identity_shared_fault_for_test(CoreAppIdentityShared *shared, u32 fault_mask);
#endif

#ifdef __cplusplus
} /* extern "C" */
#endif
