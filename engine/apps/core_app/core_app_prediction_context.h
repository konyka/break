#pragma once

#include <physics/physics_replay_context.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CoreAppPredictionContextSendResult {
    CORE_APP_PREDICTION_CONTEXT_SEND_ACCEPTED = 0,
    CORE_APP_PREDICTION_CONTEXT_SEND_OVERLOAD,
    CORE_APP_PREDICTION_CONTEXT_SEND_CLOSED,
    CORE_APP_PREDICTION_CONTEXT_SEND_INVALID
} CoreAppPredictionContextSendResult;

typedef CoreAppPredictionContextSendResult (*CoreAppPredictionContextSendFn)(
    void *user, u64 connection, const u8 *data, usize size);
typedef bool (*CoreAppPredictionContextTickFn)(void *user, u64 connection,
                                               u64 *out_next_input_tick);
typedef bool (*CoreAppPredictionContextReadyFn)(void *user, u64 connection);

typedef struct CoreAppPredictionContextDriverConfig {
    u32 max_connections;
    void *user;
    CoreAppPredictionContextSendFn send;
    CoreAppPredictionContextTickFn next_input_tick;
    CoreAppPredictionContextReadyFn ready;
} CoreAppPredictionContextDriverConfig;

typedef struct CoreAppPredictionContextDriver CoreAppPredictionContextDriver;

typedef struct CoreAppPredictionContextDriverStats {
    u64 published;
    u64 sent;
    u64 send_failed;
    u64 rejected;
    u64 pending;
} CoreAppPredictionContextDriverStats;

CoreAppPredictionContextDriver *core_app_prediction_context_driver_create(
    const CoreAppPredictionContextDriverConfig *config);
void core_app_prediction_context_driver_destroy(CoreAppPredictionContextDriver *driver);
bool core_app_prediction_context_driver_open(CoreAppPredictionContextDriver *driver,
                                             u64 connection);
void core_app_prediction_context_driver_close(CoreAppPredictionContextDriver *driver,
                                              u64 connection);
void core_app_prediction_context_driver_reset(CoreAppPredictionContextDriver *driver,
                                              u64 level_generation);
bool core_app_prediction_context_driver_publish(
    CoreAppPredictionContextDriver *driver, const PhysicsWorld *physics,
    u64 level_generation);
void core_app_prediction_context_driver_stats(
    const CoreAppPredictionContextDriver *driver,
    CoreAppPredictionContextDriverStats *out);
bool core_app_prediction_context_next_revision(u64 current, u64 *out);

#ifdef __cplusplus
}
#endif
