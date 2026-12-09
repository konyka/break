#include "core_app_prediction_context.h"

#include <stdlib.h>
#include <string.h>

#define CORE_APP_PREDICTION_CONTEXT_MAX_CONNECTIONS 64u

typedef struct {
    u64 key;
    bool used;
    bool pending;
    u64 pending_revision;
    u64 sent_revision;
    usize pending_size;
    u8 bytes[PHYSICS_REPLAY_CONTEXT_MAX_BYTES];
} CoreAppPredictionContextSlot;

struct CoreAppPredictionContextDriver {
    CoreAppPredictionContextDriverConfig config;
    CoreAppPredictionContextSlot *slots;
    u64 level_generation;
    u64 current_revision;
    u64 current_fingerprint;
    bool content_valid;
    u64 published;
    u64 sent;
    u64 send_failed;
    u64 rejected;
};

static CoreAppPredictionContextSlot *driver_find(CoreAppPredictionContextDriver *driver,
                                                  u64 key) {
    if (!driver || key == 0u) return NULL;
    for (u32 i = 0u; i < driver->config.max_connections; ++i) {
        if (driver->slots[i].used && driver->slots[i].key == key) return &driver->slots[i];
    }
    return NULL;
}

CoreAppPredictionContextDriver *core_app_prediction_context_driver_create(
    const CoreAppPredictionContextDriverConfig *config) {
    if (!config || config->max_connections == 0u ||
        config->max_connections > CORE_APP_PREDICTION_CONTEXT_MAX_CONNECTIONS ||
        !config->send || !config->next_input_tick || !config->ready) {
        return NULL;
    }
    CoreAppPredictionContextDriver *driver =
        (CoreAppPredictionContextDriver *)calloc(1u, sizeof(*driver));
    if (!driver) return NULL;
    driver->slots = (CoreAppPredictionContextSlot *)calloc(config->max_connections,
                                                            sizeof(*driver->slots));
    if (!driver->slots) {
        free(driver);
        return NULL;
    }
    driver->config = *config;
    return driver;
}

void core_app_prediction_context_driver_destroy(CoreAppPredictionContextDriver *driver) {
    if (!driver) return;
    free(driver->slots);
    free(driver);
}

bool core_app_prediction_context_driver_open(CoreAppPredictionContextDriver *driver,
                                             u64 connection) {
    if (!driver || connection == 0u || driver_find(driver, connection)) return false;
    for (u32 i = 0u; i < driver->config.max_connections; ++i) {
        CoreAppPredictionContextSlot *slot = &driver->slots[i];
        if (slot->used) continue;
        memset(slot, 0, sizeof(*slot));
        slot->key = connection;
        slot->used = true;
        return true;
    }
    return false;
}

void core_app_prediction_context_driver_close(CoreAppPredictionContextDriver *driver,
                                              u64 connection) {
    CoreAppPredictionContextSlot *slot = driver_find(driver, connection);
    if (slot) memset(slot, 0, sizeof(*slot));
}

void core_app_prediction_context_driver_reset(CoreAppPredictionContextDriver *driver,
                                              u64 level_generation) {
    if (!driver || level_generation == 0u) return;
    driver->level_generation = level_generation;
    driver->current_revision = 0u;
    driver->current_fingerprint = 0u;
    driver->content_valid = false;
    for (u32 i = 0u; i < driver->config.max_connections; ++i) {
        CoreAppPredictionContextSlot *slot = &driver->slots[i];
        slot->pending = false;
        slot->pending_revision = 0u;
        slot->pending_size = 0u;
        slot->sent_revision = 0u;
    }
}

bool core_app_prediction_context_next_revision(u64 current, u64 *out) {
    if (!out || current == UINT64_MAX) return false;
    *out = current + 1u;
    return true;
}

static void driver_send_pending(CoreAppPredictionContextDriver *driver,
                                CoreAppPredictionContextSlot *slot) {
    CoreAppPredictionContextSendResult result = driver->config.send(
        driver->config.user, slot->key, slot->bytes, slot->pending_size);
    if (result == CORE_APP_PREDICTION_CONTEXT_SEND_ACCEPTED) {
        slot->sent_revision = slot->pending_revision;
        slot->pending = false;
        slot->pending_size = 0u;
        driver->sent++;
    } else {
        driver->send_failed++;
    }
}

bool core_app_prediction_context_driver_publish(
    CoreAppPredictionContextDriver *driver, const PhysicsWorld *physics,
    u64 level_generation) {
    if (!driver || !physics || level_generation == 0u) return false;
    if (driver->level_generation != level_generation) {
        core_app_prediction_context_driver_reset(driver, level_generation);
    }
    u64 fingerprint = 0u;
    if (!physics_replay_context_fingerprint(physics, &fingerprint)) {
        driver->rejected++;
        return false;
    }
    if (!driver->content_valid || fingerprint != driver->current_fingerprint) {
        if (!driver->content_valid) {
            driver->current_revision = 1u;
        } else if (!core_app_prediction_context_next_revision(driver->current_revision,
                                                               &driver->current_revision)) {
            driver->rejected++;
            return false;
        }
        driver->current_fingerprint = fingerprint;
        driver->content_valid = true;
        driver->published++;
    }

    for (u32 i = 0u; i < driver->config.max_connections; ++i) {
        CoreAppPredictionContextSlot *slot = &driver->slots[i];
        if (!slot->used || !driver->config.ready(driver->config.user, slot->key)) continue;
        if (slot->pending) {
            driver_send_pending(driver, slot);
            if (slot->pending) continue;
        }
        if (slot->sent_revision == driver->current_revision) continue;
        u64 next_input_tick = 0u;
        if (!driver->config.next_input_tick(driver->config.user, slot->key, &next_input_tick) ||
            next_input_tick == 0u) {
            driver->rejected++;
            continue;
        }
        usize size = physics_replay_context_encode(physics, level_generation, next_input_tick,
                                                   driver->current_revision, slot->bytes,
                                                   sizeof(slot->bytes));
        if (size == 0u) {
            driver->rejected++;
            continue;
        }
        slot->pending_revision = driver->current_revision;
        slot->pending_size = size;
        slot->pending = true;
        driver_send_pending(driver, slot);
    }
    return true;
}

void core_app_prediction_context_driver_stats(
    const CoreAppPredictionContextDriver *driver,
    CoreAppPredictionContextDriverStats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!driver) return;
    out->published = driver->published;
    out->sent = driver->sent;
    out->send_failed = driver->send_failed;
    out->rejected = driver->rejected;
    for (u32 i = 0u; i < driver->config.max_connections; ++i) {
        if (driver->slots[i].pending) out->pending++;
    }
}
