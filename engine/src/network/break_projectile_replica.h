#pragma once

#include <core/types.h>
#include <ecs/net_entity_map.h>
#include <math/math.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BREAK_PROJECTILE_WIRE_MAGIC 0x4a505242u
#define BREAK_PROJECTILE_WIRE_VERSION 1u
#define BREAK_PROJECTILE_WIRE_BYTES 88u

typedef enum BreakProjectileReplicaKind {
    BREAK_PROJECTILE_REPLICA_SPAWN = 1,
    BREAK_PROJECTILE_REPLICA_RETIRE = 2
} BreakProjectileReplicaKind;

typedef enum BreakProjectileRetirement {
    BREAK_PROJECTILE_RETIRE_NONE = 0,
    BREAK_PROJECTILE_RETIRE_IMPACT = 1,
    BREAK_PROJECTILE_RETIRE_BLOCKED = 2,
    BREAK_PROJECTILE_RETIRE_EXPIRED = 3
} BreakProjectileRetirement;

typedef struct BreakProjectileReplicaEvent {
    u8 kind;
    u8 retirement;
    u16 flags;
    u32 weapon_id;
    u64 event_id;
    u64 projectile_id;
    u64 level_generation;
    BreakNetEntityId owner_id;
    BreakNetEntityId host_id;
    Vec3 initial_position;
    Vec3 initial_direction;
    Vec3 inherited_velocity;
} BreakProjectileReplicaEvent;

typedef enum BreakProjectileWireResult {
    BREAK_PROJECTILE_WIRE_OK = 0,
    BREAK_PROJECTILE_WIRE_INVALID,
    BREAK_PROJECTILE_WIRE_FULL
} BreakProjectileWireResult;

typedef struct BreakProjectileReplicaStore BreakProjectileReplicaStore;

BreakProjectileWireResult break_projectile_replica_encode(
    const BreakProjectileReplicaEvent *event, u8 *out, usize capacity);
BreakProjectileWireResult break_projectile_replica_decode(
    const u8 *data, usize size, BreakProjectileReplicaEvent *out);

#define BREAK_PROJECTILE_REPLICA_MAX_CAPACITY 64u

typedef enum BreakProjectileReplicaResult {
    BREAK_PROJECTILE_REPLICA_OK = 0,
    BREAK_PROJECTILE_REPLICA_INVALID,
    BREAK_PROJECTILE_REPLICA_REJECTED,
    BREAK_PROJECTILE_REPLICA_STALE,
    BREAK_PROJECTILE_REPLICA_OVERLOAD,
    BREAK_PROJECTILE_REPLICA_OOM
} BreakProjectileReplicaResult;

BreakProjectileReplicaResult break_projectile_replica_create(
    u32 capacity, u64 level_generation, BreakProjectileReplicaStore **out);
BreakProjectileReplicaResult break_projectile_replica_destroy(
    BreakProjectileReplicaStore *store);
BreakProjectileReplicaResult break_projectile_replica_apply(
    BreakProjectileReplicaStore *store, const BreakProjectileReplicaEvent *event);
BreakProjectileReplicaResult break_projectile_replica_get(
    const BreakProjectileReplicaStore *store, u64 projectile_id,
    BreakProjectileReplicaEvent *out);
BreakProjectileReplicaResult break_projectile_replica_active_count(
    const BreakProjectileReplicaStore *store, u32 *out);
BreakProjectileReplicaResult break_projectile_replica_rebaseline(
    BreakProjectileReplicaStore *store, u64 new_level_generation);

#ifdef __cplusplus
}
#endif
