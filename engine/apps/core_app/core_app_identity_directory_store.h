#pragma once

#include <core/types.h>
#include <network/break_identity_directory_wire.h>
#include <platform/platform_fs.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct CoreAppIdentityDirectoryStore CoreAppIdentityDirectoryStore;
typedef enum CoreAppIdentityDirectoryStoreResult {
    CORE_APP_IDENTITY_DIRECTORY_STORE_OK = 0,
    CORE_APP_IDENTITY_DIRECTORY_STORE_BUSY,
    CORE_APP_IDENTITY_DIRECTORY_STORE_FAILED,
    CORE_APP_IDENTITY_DIRECTORY_STORE_CONFLICT,
    CORE_APP_IDENTITY_DIRECTORY_STORE_CAPACITY_FULL,
    CORE_APP_IDENTITY_DIRECTORY_STORE_RETRY_LATER
} CoreAppIdentityDirectoryStoreResult;

typedef enum CoreAppIdentityDirectoryStoreStage {
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_NONE = 0,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_OPEN,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_LOCK,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_READ,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_PARSE,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RANDOM,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_WRITE,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_COMMIT,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_RECOVER,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_UNLOCK,
    CORE_APP_IDENTITY_DIRECTORY_STORE_STAGE_CLOSE
} CoreAppIdentityDirectoryStoreStage;

typedef struct CoreAppIdentityDirectoryStoreOutcome {
    CoreAppIdentityDirectoryStoreResult result;
    CoreAppIdentityDirectoryStoreStage stage;
    bool changed;
} CoreAppIdentityDirectoryStoreOutcome;

typedef bool (*CoreAppIdentityDirectoryRandomFn)(void *user, u8 *out, usize size);
typedef struct CoreAppIdentityDirectoryStoreConfig {
    const char *path;
    bool initialize;
    CoreAppIdentityDirectoryRandomFn random;
    void *random_user;
} CoreAppIdentityDirectoryStoreConfig;

CoreAppIdentityDirectoryStore *core_app_identity_directory_store_create(
    const CoreAppIdentityDirectoryStoreConfig *config,
    CoreAppIdentityDirectoryStoreOutcome *outcome);
CoreAppIdentityDirectoryStoreOutcome core_app_identity_directory_store_resolve(
    CoreAppIdentityDirectoryStore *store, const u8 key_id[8],
    u32 candidate_slot, BreakIdentityDirectoryRecord *out_record);
const BreakIdentityDirectorySnapshot *core_app_identity_directory_store_snapshot(
    const CoreAppIdentityDirectoryStore *store);
CoreAppIdentityDirectoryStoreOutcome core_app_identity_directory_store_recover(
    CoreAppIdentityDirectoryStore *store);
bool core_app_identity_directory_store_needs_recovery(
    const CoreAppIdentityDirectoryStore *store);
bool core_app_identity_directory_store_destroy(CoreAppIdentityDirectoryStore *store);
#ifdef CORE_APP_IDENTITY_DIRECTORY_STORE_TESTING
void core_app_identity_directory_store_inject_commit_for_test(
    CoreAppIdentityDirectoryStore *store, PlatformAtomicCommitResult result);
#endif

#ifdef __cplusplus
} /* extern "C" */
#endif
