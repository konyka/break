#include <network/break_projectile_replica.h>

#include <core/platform_thread.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    bool active;
    BreakProjectileReplicaEvent spawn;
} ProjectileReplicaSlot;

struct BreakProjectileReplicaStore {
    u32 capacity;
    u64 level_generation;
    PlatformThreadId owner;
    u64 last_event_id;
    u64 largest_projectile_id;
    ProjectileReplicaSlot *slots;
};

static bool replica_owner(const BreakProjectileReplicaStore *store) {
    return store && platform_thread_id_equal(store->owner, platform_thread_current_id());
}

BreakProjectileReplicaResult break_projectile_replica_create(
    u32 capacity, u64 level_generation, BreakProjectileReplicaStore **out) {
    if (!out || capacity == 0u || capacity > BREAK_PROJECTILE_REPLICA_MAX_CAPACITY ||
        level_generation == 0u) {
        return BREAK_PROJECTILE_REPLICA_INVALID;
    }
    BreakProjectileReplicaStore *store = (BreakProjectileReplicaStore *)calloc(1u, sizeof(*store));
    if (!store) return BREAK_PROJECTILE_REPLICA_OOM;
    store->slots = (ProjectileReplicaSlot *)calloc(capacity, sizeof(*store->slots));
    if (!store->slots) {
        free(store);
        return BREAK_PROJECTILE_REPLICA_OOM;
    }
    store->capacity = capacity;
    store->level_generation = level_generation;
    store->owner = platform_thread_current_id();
    *out = store;
    return BREAK_PROJECTILE_REPLICA_OK;
}

BreakProjectileReplicaResult break_projectile_replica_destroy(BreakProjectileReplicaStore *store) {
    if (!store) return BREAK_PROJECTILE_REPLICA_OK;
    if (!replica_owner(store)) return BREAK_PROJECTILE_REPLICA_REJECTED;
    free(store->slots);
    free(store);
    return BREAK_PROJECTILE_REPLICA_OK;
}

BreakProjectileReplicaResult break_projectile_replica_apply(
    BreakProjectileReplicaStore *store, const BreakProjectileReplicaEvent *event) {
    if (!store || !event) return BREAK_PROJECTILE_REPLICA_INVALID;
    if (!replica_owner(store)) return BREAK_PROJECTILE_REPLICA_REJECTED;
    u8 encoded[BREAK_PROJECTILE_WIRE_BYTES];
    if (break_projectile_replica_encode(event, encoded, sizeof(encoded)) !=
        BREAK_PROJECTILE_WIRE_OK) {
        return BREAK_PROJECTILE_REPLICA_INVALID;
    }
    if (event->level_generation != store->level_generation) {
        return BREAK_PROJECTILE_REPLICA_STALE;
    }
    if (event->event_id <= store->last_event_id) return BREAK_PROJECTILE_REPLICA_STALE;
    if (event->kind == BREAK_PROJECTILE_REPLICA_SPAWN) {
        if (event->projectile_id <= store->largest_projectile_id) {
            return BREAK_PROJECTILE_REPLICA_STALE;
        }
        ProjectileReplicaSlot *available = NULL;
        for (u32 i = 0u; i < store->capacity; ++i) {
            if (store->slots[i].active &&
                store->slots[i].spawn.projectile_id == event->projectile_id) {
                return BREAK_PROJECTILE_REPLICA_STALE;
            }
            if (!store->slots[i].active && !available) available = &store->slots[i];
        }
        if (!available) return BREAK_PROJECTILE_REPLICA_OVERLOAD;
        available->active = true;
        available->spawn = *event;
        store->last_event_id = event->event_id;
        store->largest_projectile_id = event->projectile_id;
        return BREAK_PROJECTILE_REPLICA_OK;
    }
    for (u32 i = 0u; i < store->capacity; ++i) {
        ProjectileReplicaSlot *slot = &store->slots[i];
        if (slot->active && slot->spawn.projectile_id == event->projectile_id) {
            memset(slot, 0, sizeof(*slot));
            store->last_event_id = event->event_id;
            return BREAK_PROJECTILE_REPLICA_OK;
        }
    }
    return BREAK_PROJECTILE_REPLICA_STALE;
}

BreakProjectileReplicaResult break_projectile_replica_get(
    const BreakProjectileReplicaStore *store, u64 projectile_id,
    BreakProjectileReplicaEvent *out) {
    if (!store || projectile_id == 0u || !out) return BREAK_PROJECTILE_REPLICA_INVALID;
    if (!replica_owner(store)) return BREAK_PROJECTILE_REPLICA_REJECTED;
    for (u32 i = 0u; i < store->capacity; ++i) {
        if (store->slots[i].active && store->slots[i].spawn.projectile_id == projectile_id) {
            *out = store->slots[i].spawn;
            return BREAK_PROJECTILE_REPLICA_OK;
        }
    }
    return BREAK_PROJECTILE_REPLICA_STALE;
}

BreakProjectileReplicaResult break_projectile_replica_active_count(
    const BreakProjectileReplicaStore *store, u32 *out) {
    if (!store || !out) return BREAK_PROJECTILE_REPLICA_INVALID;
    if (!replica_owner(store)) return BREAK_PROJECTILE_REPLICA_REJECTED;
    u32 count = 0u;
    for (u32 i = 0u; i < store->capacity; ++i) {
        if (store->slots[i].active) count++;
    }
    *out = count;
    return BREAK_PROJECTILE_REPLICA_OK;
}

BreakProjectileReplicaResult break_projectile_replica_rebaseline(
    BreakProjectileReplicaStore *store, u64 new_level_generation) {
    if (!store || new_level_generation == 0u) return BREAK_PROJECTILE_REPLICA_INVALID;
    if (!replica_owner(store)) return BREAK_PROJECTILE_REPLICA_REJECTED;
    if (new_level_generation == store->level_generation) return BREAK_PROJECTILE_REPLICA_REJECTED;
    memset(store->slots, 0, store->capacity * sizeof(*store->slots));
    store->level_generation = new_level_generation;
    store->largest_projectile_id = 0u;
    return BREAK_PROJECTILE_REPLICA_OK;
}
