#pragma once

#include <ecs/world_delta.h>
#include <ecs/net_entity_map.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BREAK_WORLD_DELTA_WIRE_VERSION 1u
#define BREAK_WORLD_DELTA_WIRE_VERSION_V2 2u
#define BREAK_WORLD_DELTA_WIRE_HEADER_SIZE 60u
#define BREAK_WORLD_DELTA_WIRE_HEADER_SIZE_V2 72u
#define BREAK_WORLD_DELTA_WIRE_RECORD_HEADER_SIZE 17u
#define BREAK_WORLD_DELTA_WIRE_IDENTITY_RECORD_SIZE 17u
#define BREAK_WORLD_DELTA_WIRE_MAX_RECORD_COUNT 1048576u
#define BREAK_WORLD_DELTA_WIRE_MAX_IDENTITY_RECORD_COUNT 65536u
#define BREAK_WORLD_DELTA_WIRE_MAX_BYTES (64u * 1024u * 1024u)

typedef enum {
    BREAK_WORLD_DELTA_WIRE_FULL = 1,
    BREAK_WORLD_DELTA_WIRE_DELTA = 2
} BreakWorldDeltaWireKind;

typedef enum {
    BREAK_WORLD_DELTA_WIRE_OK = 0,
    BREAK_WORLD_DELTA_WIRE_INVALID,
    BREAK_WORLD_DELTA_WIRE_OVER_LIMIT,
    BREAK_WORLD_DELTA_WIRE_BASE_MISMATCH,
    BREAK_WORLD_DELTA_WIRE_SCHEMA_MISMATCH,
    BREAK_WORLD_DELTA_WIRE_LEVEL_MISMATCH,
    BREAK_WORLD_DELTA_WIRE_TARGET_MISMATCH,
    BREAK_WORLD_DELTA_WIRE_APPLY_FAILED
} BreakWorldDeltaWireResult;

typedef enum {
    BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND = 1,
    BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND = 2
} BreakWorldDeltaWireIdentityKind;

typedef struct {
    BreakWorldDeltaWireIdentityKind kind;
    u64 identity;
    Entity entity;
} BreakWorldDeltaWireIdentityRecord;

typedef struct {
    BreakWorldDeltaWireKind kind;
    u64 schema_hash;
    u64 level_generation;
    u64 base_snapshot_id;
    u64 target_snapshot_id;
    u64 base_tick;
    u64 target_tick;
    u32 record_count;
    BreakWorldDeltaRecord *records;
    u16 version; /* 0 selects v1 for source compatibility; decode reports 1 or 2. */
    u64 identity_hash;
    u32 identity_record_count;
    BreakWorldDeltaWireIdentityRecord *identity_records;
} BreakWorldDeltaWire;

BreakWorldDeltaWireResult break_world_delta_wire_encoded_size(
    const BreakWorldDeltaWire *message, usize *out_size);
BreakWorldDeltaWireResult break_world_delta_wire_encode(
    const BreakWorldDeltaWire *message, u8 *out, usize capacity, usize *out_size);
/* Decoded records own their record array but borrow each payload from data.
 * Call clear to release the record array; data must outlive the decoded message. */
BreakWorldDeltaWireResult break_world_delta_wire_decode(
    const void *data, usize size, BreakWorldDeltaWire *out_message);
void break_world_delta_wire_clear(BreakWorldDeltaWire *message);

/* Encodes `snapshot` as a BRWD_FULL for `level_generation`: one ENTITY_CREATE
 * per entity in snapshot order, each followed by one COMPONENT_ADD per
 * component it has, in component-id order. *out_wire is malloc'd (free it);
 * on any failure it stays NULL. Allocation failure is OVER_LIMIT, as in
 * decode. */
BreakWorldDeltaWireResult break_world_delta_wire_encode_full_snapshot(
    const BreakWorldSnapshot *snapshot, u64 level_generation, u8 **out_wire,
    usize *out_size);

/* Rebuilds into a private staging world and never mutates world. Delta rebuilds
 * require world and base to describe the wire base; full rebuilds ignore both. */
BreakWorldDeltaWireResult break_world_delta_wire_rebuild(
    const BreakWorldDeltaWire *message, World *world, const BreakWorldSnapshot *base,
    const BreakComponentSchemaRegistry *schemas, u64 level_generation,
    BreakWorldSnapshot **out_target);

/* Applies only BRWD_FULL into a new empty staging World, validates the target
 * snapshot, then atomically replaces world. The old destination is preserved on
 * every failure. On success out_target is owned by the caller. */
BreakWorldDeltaWireResult break_world_delta_wire_apply_full(
    const BreakWorldDeltaWire *message, const BreakComponentSchemaRegistry *schemas,
    u64 level_generation, World *world, BreakWorldSnapshot **out_target);

/* Applies only v2. Rebuilds and validates target plus an identity-map candidate
 * before committing World, then commits the candidate without further failure.
 * Every rejection preserves World, identity_map and *out_target == NULL. */
BreakWorldDeltaWireResult break_world_delta_wire_apply_identity(
    const BreakWorldDeltaWire *message, World *world, const BreakWorldSnapshot *base,
    const BreakComponentSchemaRegistry *schemas, u64 level_generation,
    BreakNetEntityMap *identity_map, u32 identity_world_key,
    BreakWorldSnapshot **out_target);

#ifdef BREAK_WORLD_DELTA_TESTING
void break_world_delta_wire_test_fail_after_mutation(usize mutation_count);
void break_world_delta_wire_test_reset_identity_comparisons(void);
u64 break_world_delta_wire_test_identity_comparisons(void);
void break_world_delta_wire_test_fail_identity_aux_allocation(bool enable);
#endif

#ifdef __cplusplus
}
#endif
