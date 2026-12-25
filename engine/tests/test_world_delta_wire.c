#include "test_framework.h"
#include <ecs/ecs_internal.h>
#include <ecs/net_entity_map.h>
#include <ecs/world_delta_wire.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define COMP_VALUE 11u
#define COMP_EXTRA 12u
#define COMP_THIRD 13u
#define TEST_LEVEL 7u
#define RICH_LEVEL UINT64_C(0xf123456789abcde0)

#define WIRE_KIND_OFFSET 6u
#define WIRE_BASE_ID_OFFSET 24u
#define WIRE_TARGET_ID_OFFSET 32u
#define WIRE_BASE_TICK_OFFSET 40u
#define WIRE_TARGET_TICK_OFFSET 48u
#define WIRE_COUNT_OFFSET 56u
#define WIRE_RECORDS_OFFSET 60u
#define GOLDEN_SECOND_RECORD_OFFSET 77u
#define GOLDEN_SECOND_COMPONENT_OFFSET 86u
#define GOLDEN_SECOND_SIZE_OFFSET 90u

typedef struct {
    u32 value;
} Value;

typedef struct {
    u64 value;
} Extra;

typedef struct {
    u16 low;
    u16 high;
} Third;

typedef struct {
    BreakComponentSchemaRegistry *schemas;
    World *base_world;
    World *target_world;
    BreakWorldSnapshot *base;
    BreakWorldSnapshot *target;
    BreakWorldDelta *delta;
    BreakWorldDeltaWire delta_message;
    BreakWorldDeltaWire full_message;
} Fixture;

static const u8 golden_payload[] = {0xdeu, 0xadu, 0xbeu, 0xefu};
static const u8 golden_wire[] = {
    0x42u, 0x52u, 0x57u, 0x44u, 0x01u, 0x00u, 0x01u, 0x00u,
    0x88u, 0x77u, 0x66u, 0x55u, 0x44u, 0x33u, 0x22u, 0x11u,
    0x00u, 0xffu, 0xeeu, 0xddu, 0xccu, 0xbbu, 0xaau, 0x99u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x08u, 0x07u, 0x06u, 0x05u, 0x04u, 0x03u, 0x02u, 0x01u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x02u, 0x00u, 0x00u, 0x00u,
    0x00u,
    0x44u, 0x33u, 0x22u, 0x11u, 0x88u, 0x77u, 0x66u, 0x55u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x02u,
    0x44u, 0x33u, 0x22u, 0x11u, 0x88u, 0x77u, 0x66u, 0x55u,
    0x44u, 0x33u, 0x22u, 0x11u, 0x04u, 0x00u, 0x00u, 0x00u,
    0xdeu, 0xadu, 0xbeu, 0xefu
};

static const u8 golden_v2_full_wire[] = {
    0x42u, 0x52u, 0x57u, 0x44u, 0x02u, 0x00u, 0x01u, 0x00u,
    0x88u, 0x77u, 0x66u, 0x55u, 0x44u, 0x33u, 0x22u, 0x11u,
    0x00u, 0xffu, 0xeeu, 0xddu, 0xccu, 0xbbu, 0xaau, 0x99u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x08u, 0x07u, 0x06u, 0x05u, 0x04u, 0x03u, 0x02u, 0x01u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x02u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x01u, 0x00u, 0x00u, 0x00u,
    0x11u, 0x22u, 0x33u, 0x44u, 0x55u, 0x66u, 0x77u, 0x88u,
    0x01u, 0x00u, 0x00u, 0x00u,
    0x00u,
    0x44u, 0x33u, 0x22u, 0x11u, 0x88u, 0x77u, 0x66u, 0x55u,
    0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u,
    0x01u,
    0x08u, 0x07u, 0x06u, 0x05u, 0x04u, 0x03u, 0x02u, 0x01u,
    0x44u, 0x33u, 0x22u, 0x11u, 0x88u, 0x77u, 0x66u, 0x55u
};

static BreakWorldDeltaWire golden_v2_message(void) {
    static BreakWorldDeltaRecord records[1];
    static BreakWorldDeltaWireIdentityRecord identities[1];
    BreakWorldDeltaWire message;
    memset(&message, 0, sizeof(message));
    memset(records, 0, sizeof(records));
    memset(identities, 0, sizeof(identities));
    records[0].kind = BREAK_DELTA_ENTITY_CREATE;
    records[0].entity = (Entity){0x11223344u, 0x55667788u};
    identities[0].kind = BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND;
    identities[0].identity = UINT64_C(0x0102030405060708);
    identities[0].entity = records[0].entity;
    message.version = BREAK_WORLD_DELTA_WIRE_VERSION_V2;
    message.kind = BREAK_WORLD_DELTA_WIRE_FULL;
    message.schema_hash = UINT64_C(0x1122334455667788);
    message.level_generation = UINT64_C(0x99aabbccddeeff00);
    message.target_snapshot_id = UINT64_C(0x0102030405060708);
    message.target_tick = 2u;
    message.record_count = 1u;
    message.records = records;
    message.identity_hash = UINT64_C(0x8877665544332211);
    message.identity_record_count = 1u;
    message.identity_records = identities;
    return message;
}

static void put32(u8 *p, u32 value) {
    p[0] = (u8)value;
    p[1] = (u8)(value >> 8u);
    p[2] = (u8)(value >> 16u);
    p[3] = (u8)(value >> 24u);
}

static void put64(u8 *p, u64 value) {
    put32(p, (u32)value);
    put32(p + 4u, (u32)(value >> 32u));
}

static u32 get32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8u) |
           ((u32)p[2] << 16u) | ((u32)p[3] << 24u);
}

static u64 get64(const u8 *p) {
    return (u64)get32(p) | ((u64)get32(p + 4u) << 32u);
}

static bool bytes_are(const u8 *bytes, usize size, u8 value) {
    for (usize i = 0u; i < size; ++i) {
        if (bytes[i] != value) return false;
    }
    return true;
}

static bool message_is_zero(const BreakWorldDeltaWire *message) {
    BreakWorldDeltaWire zero;
    memset(&zero, 0, sizeof(zero));
    return memcmp(message, &zero, sizeof(zero)) == 0;
}

static BreakWorldDeltaWire golden_message(void) {
    static BreakWorldDeltaRecord records[2];
    BreakWorldDeltaWire message;
    memset(&message, 0, sizeof(message));
    memset(records, 0, sizeof(records));
    records[0].kind = BREAK_DELTA_ENTITY_CREATE;
    records[0].entity = (Entity){0x11223344u, 0x55667788u};
    records[1].kind = BREAK_DELTA_COMPONENT_ADD;
    records[1].entity = records[0].entity;
    records[1].component = 0x11223344u;
    records[1].bytes = golden_payload;
    records[1].size = sizeof(golden_payload);
    message.kind = BREAK_WORLD_DELTA_WIRE_FULL;
    message.schema_hash = UINT64_C(0x1122334455667788);
    message.level_generation = UINT64_C(0x99aabbccddeeff00);
    message.target_snapshot_id = UINT64_C(0x0102030405060708);
    message.target_tick = 2u;
    message.record_count = 2u;
    message.records = records;
    return message;
}

static bool register_component(BreakComponentSchemaRegistry *schemas, u32 id,
                               usize size, usize alignment, u32 version) {
    BreakComponentSchema schema;
    memset(&schema, 0, sizeof(schema));
    schema.component_id = id;
    schema.version = version;
    schema.size = size;
    schema.alignment = alignment;
    schema.flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES;
    return break_schema_register(schemas, &schema) == BREAK_SCHEMA_OK;
}

static bool add_value(World *world, Entity entity, u32 value) {
    Value *component = (Value *)world_add_component(world, entity, COMP_VALUE);
    if (!component) return false;
    component->value = value;
    return true;
}

static bool add_extra(World *world, Entity entity, u64 value) {
    Extra *component = (Extra *)world_add_component(world, entity, COMP_EXTRA);
    if (!component) return false;
    component->value = value;
    return true;
}

static bool add_third(World *world, Entity entity, u16 low, u16 high) {
    Third *component = (Third *)world_add_component(world, entity, COMP_THIRD);
    if (!component) return false;
    component->low = low;
    component->high = high;
    return true;
}

static bool message_from_delta(const BreakWorldDelta *delta, u64 level_generation,
                               BreakWorldDeltaWire *out_message) {
    BreakWorldDeltaWire message;
    usize count = break_world_delta_record_count(delta);
    memset(&message, 0, sizeof(message));
    if (count > UINT32_MAX) return false;
    message.kind = BREAK_WORLD_DELTA_WIRE_DELTA;
    message.schema_hash = break_world_delta_target_schema_hash(delta);
    message.level_generation = level_generation;
    message.base_snapshot_id = break_world_delta_base_id(delta);
    message.target_snapshot_id = break_world_delta_target_id(delta);
    message.base_tick = break_world_delta_base_tick(delta);
    message.target_tick = break_world_delta_target_tick(delta);
    message.record_count = (u32)count;
    if (count != 0u) {
        message.records = calloc(count, sizeof(*message.records));
        if (!message.records) return false;
        for (usize i = 0u; i < count; ++i) {
            if (!break_world_delta_record_at(delta, i, &message.records[i])) {
                free(message.records);
                return false;
            }
        }
    }
    *out_message = message;
    return true;
}

static bool message_from_snapshot(const BreakWorldSnapshot *snapshot, u64 level_generation,
                                  BreakWorldDeltaWire *out_message) {
    BreakWorldDeltaWire message;
    usize entity_count = break_world_snapshot_entity_count(snapshot);
    usize count = 0u;
    usize slot = 0u;
    memset(&message, 0, sizeof(message));
    for (usize i = 0u; i < entity_count; ++i) {
        Entity entity = break_world_snapshot_entity_at(snapshot, i);
        ++count;
        for (u32 component = 0u; component < ECS_MAX_COMPONENTS; ++component) {
            const void *bytes = NULL;
            usize size = 0u;
            if (break_world_snapshot_component_bytes(snapshot, entity, component,
                                                      &bytes, &size)) {
                ++count;
            }
        }
    }
    if (count > UINT32_MAX) return false;
    message.kind = BREAK_WORLD_DELTA_WIRE_FULL;
    message.schema_hash = break_world_snapshot_schema_hash(snapshot);
    message.level_generation = level_generation;
    message.target_snapshot_id = break_world_snapshot_id(snapshot);
    message.target_tick = break_world_snapshot_tick(snapshot);
    message.record_count = (u32)count;
    if (count != 0u) {
        message.records = calloc(count, sizeof(*message.records));
        if (!message.records) return false;
    }
    for (usize i = 0u; i < entity_count; ++i) {
        Entity entity = break_world_snapshot_entity_at(snapshot, i);
        message.records[slot].kind = BREAK_DELTA_ENTITY_CREATE;
        message.records[slot].entity = entity;
        ++slot;
        for (u32 component = 0u; component < ECS_MAX_COMPONENTS; ++component) {
            const void *bytes = NULL;
            usize size = 0u;
            if (break_world_snapshot_component_bytes(snapshot, entity, component,
                                                      &bytes, &size)) {
                message.records[slot].kind = BREAK_DELTA_COMPONENT_ADD;
                message.records[slot].entity = entity;
                message.records[slot].component = component;
                message.records[slot].bytes = bytes;
                message.records[slot].size = size;
                ++slot;
            }
        }
    }
    *out_message = message;
    return true;
}

static bool fixture_init(Fixture *fixture) {
    Entity first;
    Entity second;
    Entity third;
    memset(fixture, 0, sizeof(*fixture));
    fixture->schemas = break_schema_registry_create();
    if (!fixture->schemas ||
        !register_component(fixture->schemas, COMP_VALUE, sizeof(Value), _Alignof(Value), 1u) ||
        !register_component(fixture->schemas, COMP_EXTRA, sizeof(Extra), _Alignof(Extra), 2u)) {
        return false;
    }
    fixture->base_world = world_create();
    fixture->target_world = world_create();
    if (!fixture->base_world || !fixture->target_world) return false;
    world_register_component(fixture->base_world, COMP_VALUE, sizeof(Value));
    world_register_component(fixture->base_world, COMP_EXTRA, sizeof(Extra));
    world_register_component(fixture->target_world, COMP_VALUE, sizeof(Value));
    world_register_component(fixture->target_world, COMP_EXTRA, sizeof(Extra));

    first = world_create_entity(fixture->base_world);
    second = world_create_entity(fixture->base_world);
    third = world_create_entity(fixture->base_world);
    if (!add_value(fixture->base_world, first, 10u) ||
        !add_value(fixture->base_world, second, 20u) ||
        !add_extra(fixture->base_world, second, 200u) ||
        !add_value(fixture->base_world, third, 30u)) {
        return false;
    }

    first = world_create_entity(fixture->target_world);
    second = world_create_entity(fixture->target_world);
    third = world_create_entity(fixture->target_world);
    if (!add_value(fixture->target_world, first, 11u) ||
        !add_extra(fixture->target_world, first, 101u) ||
        !add_value(fixture->target_world, second, 20u) ||
        !add_value(fixture->target_world, third, 30u)) {
        return false;
    }
    world_destroy_entity(fixture->target_world, third);
    third = world_create_entity(fixture->target_world);
    if (third.index != 3u || third.generation != 3u ||
        !add_value(fixture->target_world, third, 40u)) {
        return false;
    }

    fixture->base = break_world_snapshot_build(fixture->base_world, fixture->schemas, 10u);
    fixture->target = break_world_snapshot_build(fixture->target_world, fixture->schemas, 20u);
    if (!fixture->base || !fixture->target) return false;
    fixture->delta = break_world_delta_diff(fixture->base, fixture->target);
    if (!fixture->delta ||
        !message_from_delta(fixture->delta, TEST_LEVEL, &fixture->delta_message) ||
        !message_from_snapshot(fixture->target, TEST_LEVEL, &fixture->full_message)) {
        return false;
    }
    return true;
}

static void fixture_destroy(Fixture *fixture) {
    free(fixture->full_message.records);
    free(fixture->delta_message.records);
    break_world_delta_release(fixture->delta);
    break_world_snapshot_release(fixture->target);
    break_world_snapshot_release(fixture->base);
    world_destroy(fixture->target_world);
    world_destroy(fixture->base_world);
    break_schema_registry_destroy(fixture->schemas);
    memset(fixture, 0, sizeof(*fixture));
}

static bool rich_fixture_init(Fixture *fixture) {
    Entity entities[4];
    memset(fixture, 0, sizeof(*fixture));
    fixture->schemas = break_schema_registry_create();
    if (!fixture->schemas ||
        !register_component(fixture->schemas, COMP_VALUE, sizeof(Value), _Alignof(Value), 1u) ||
        !register_component(fixture->schemas, COMP_EXTRA, sizeof(Extra), _Alignof(Extra), 2u) ||
        !register_component(fixture->schemas, COMP_THIRD, sizeof(Third), _Alignof(Third), 3u)) {
        return false;
    }
    fixture->base_world = world_create();
    fixture->target_world = world_create();
    if (!fixture->base_world || !fixture->target_world) return false;
    world_register_component(fixture->base_world, COMP_VALUE, sizeof(Value));
    world_register_component(fixture->base_world, COMP_EXTRA, sizeof(Extra));
    world_register_component(fixture->base_world, COMP_THIRD, sizeof(Third));
    world_register_component(fixture->target_world, COMP_VALUE, sizeof(Value));
    world_register_component(fixture->target_world, COMP_EXTRA, sizeof(Extra));
    world_register_component(fixture->target_world, COMP_THIRD, sizeof(Third));

    for (u32 i = 0u; i < 4u; ++i) entities[i] = world_create_entity(fixture->base_world);
    if (!add_value(fixture->base_world, entities[0], 10u) ||
        !add_extra(fixture->base_world, entities[0], 100u) ||
        !add_third(fixture->base_world, entities[0], 1u, 2u) ||
        !add_value(fixture->base_world, entities[1], 20u) ||
        !add_value(fixture->base_world, entities[2], 30u) ||
        !add_extra(fixture->base_world, entities[2], 300u) ||
        !add_third(fixture->base_world, entities[2], 3u, 4u) ||
        !add_value(fixture->base_world, entities[3], 40u) ||
        !add_third(fixture->base_world, entities[3], 5u, 6u)) {
        return false;
    }

    for (u32 i = 0u; i < 4u; ++i) entities[i] = world_create_entity(fixture->target_world);
    if (!add_value(fixture->target_world, entities[0], 11u) ||
        !add_third(fixture->target_world, entities[0], 7u, 8u) ||
        !add_value(fixture->target_world, entities[1], 20u) ||
        !add_extra(fixture->target_world, entities[1], 200u) ||
        !add_third(fixture->target_world, entities[1], 9u, 10u) ||
        !add_value(fixture->target_world, entities[2], 30u) ||
        !add_extra(fixture->target_world, entities[2], 300u) ||
        !add_third(fixture->target_world, entities[2], 3u, 4u) ||
        !add_value(fixture->target_world, entities[3], 40u) ||
        !add_third(fixture->target_world, entities[3], 5u, 6u)) {
        return false;
    }
    world_destroy_entity(fixture->target_world, entities[2]);
    entities[2] = world_create_entity(fixture->target_world);
    if (entities[2].index != 3u || entities[2].generation != 3u ||
        !add_value(fixture->target_world, entities[2], 33u) ||
        !add_extra(fixture->target_world, entities[2], 333u) ||
        !add_third(fixture->target_world, entities[2], 11u, 12u)) {
        return false;
    }

    fixture->base = break_world_snapshot_build(fixture->base_world, fixture->schemas,
                                                UINT64_C(0x8000000000000000));
    fixture->target = break_world_snapshot_build(fixture->target_world, fixture->schemas,
                                                  UINT64_C(0x8000000000000001));
    if (!fixture->base || !fixture->target) return false;
    fixture->delta = break_world_delta_diff(fixture->base, fixture->target);
    if (!fixture->delta ||
        !message_from_delta(fixture->delta, RICH_LEVEL, &fixture->delta_message) ||
        !message_from_snapshot(fixture->target, RICH_LEVEL, &fixture->full_message)) {
        return false;
    }
    return true;
}

static bool messages_equal(const BreakWorldDeltaWire *a, const BreakWorldDeltaWire *b) {
    if (a->kind != b->kind || a->schema_hash != b->schema_hash ||
        a->level_generation != b->level_generation ||
        a->base_snapshot_id != b->base_snapshot_id ||
        a->target_snapshot_id != b->target_snapshot_id || a->base_tick != b->base_tick ||
        a->target_tick != b->target_tick || a->record_count != b->record_count) {
        return false;
    }
    for (u32 i = 0u; i < a->record_count; ++i) {
        const BreakWorldDeltaRecord *left = &a->records[i];
        const BreakWorldDeltaRecord *right = &b->records[i];
        if (left->kind != right->kind || left->entity.index != right->entity.index ||
            left->entity.generation != right->entity.generation ||
            left->component != right->component || left->size != right->size) {
            return false;
        }
        if (left->size != 0u && memcmp(left->bytes, right->bytes, left->size) != 0) return false;
    }
    return true;
}

static bool encode_alloc(const BreakWorldDeltaWire *message, u8 **out_wire, usize *out_size) {
    u8 *wire;
    usize size = 0u;
    *out_wire = NULL;
    *out_size = 0u;
    if (break_world_delta_wire_encoded_size(message, &size) != BREAK_WORLD_DELTA_WIRE_OK) {
        return false;
    }
    wire = (u8 *)malloc(size ? size : 1u);
    if (!wire) return false;
    if (break_world_delta_wire_encode(message, wire, size, &size) != BREAK_WORLD_DELTA_WIRE_OK) {
        free(wire);
        return false;
    }
    *out_wire = wire;
    *out_size = size;
    return true;
}

static bool canonical_reencoding(const void *initial, usize size, u32 rounds) {
    u8 *first = (u8 *)malloc(size ? size : 1u);
    u8 *second = (u8 *)malloc(size ? size : 1u);
    const u8 *current = (const u8 *)initial;
    u8 *next = first;
    bool ok = true;
    if (!first || !second) {
        free(second);
        free(first);
        return false;
    }
    for (u32 round = 0u; round < rounds; ++round) {
        BreakWorldDeltaWire decoded;
        usize encoded_size = 0u;
        memset(&decoded, 0, sizeof(decoded));
        if (break_world_delta_wire_decode(current, size, &decoded) != BREAK_WORLD_DELTA_WIRE_OK) {
            ok = false;
            break;
        }
        if (break_world_delta_wire_encode(&decoded, next, size, &encoded_size) !=
                BREAK_WORLD_DELTA_WIRE_OK ||
            encoded_size != size || memcmp(next, current, size) != 0) {
            break_world_delta_wire_clear(&decoded);
            ok = false;
            break;
        }
        break_world_delta_wire_clear(&decoded);
        current = next;
        next = (current == first) ? second : first;
    }
    free(second);
    free(first);
    return ok;
}

static void check_decode_rejection(const void *data, usize size,
                                   BreakWorldDeltaWireResult expected) {
    BreakWorldDeltaWire decoded;
    BreakWorldDeltaWireResult actual;
    memset(&decoded, 0xa5, sizeof(decoded));
    actual = break_world_delta_wire_decode(data, size, &decoded);
    if (actual != expected) {
        printf("  decode result %d, expected %d, size %llu\n", (int)actual, (int)expected,
               (unsigned long long)size);
    }
    ASSERT_EQ(actual, expected);
    ASSERT_TRUE(message_is_zero(&decoded));
    break_world_delta_wire_clear(&decoded);
}

static void check_encode_rejection(const BreakWorldDeltaWire *message,
                                   BreakWorldDeltaWireResult expected) {
    u8 out[128];
    usize size = 99u;
    memset(out, 0xa5, sizeof(out));
    ASSERT_EQ(break_world_delta_wire_encoded_size(message, &size), expected);
    ASSERT_EQ(size, 0u);
    size = 99u;
    ASSERT_EQ(break_world_delta_wire_encode(message, out, sizeof(out), &size), expected);
    ASSERT_EQ(size, 0u);
    ASSERT_TRUE(bytes_are(out, sizeof(out), 0xa5u));
}

static void check_delta_rebuild_rejection(Fixture *fixture,
                                          const BreakWorldDeltaWire *message,
                                          const BreakComponentSchemaRegistry *schemas,
                                          u64 level, BreakWorldDeltaWireResult expected) {
    BreakWorldSnapshot *before = break_world_snapshot_build(
        fixture->base_world, fixture->schemas, break_world_snapshot_tick(fixture->base));
    BreakWorldSnapshot *after = NULL;
    BreakWorldSnapshot *rebuilt = (BreakWorldSnapshot *)(uintptr_t)1u;
    ASSERT_NOT_NULL(before);
    ASSERT_EQ(break_world_delta_wire_rebuild(message, fixture->base_world, fixture->base,
                                             schemas, level, &rebuilt),
              expected);
    ASSERT_TRUE(rebuilt == NULL);
    after = break_world_snapshot_build(fixture->base_world, fixture->schemas,
                                       break_world_snapshot_tick(fixture->base));
    ASSERT_NOT_NULL(after);
    ASSERT_EQ(break_world_snapshot_id(after), break_world_snapshot_id(before));
    break_world_snapshot_release(after);
    break_world_snapshot_release(before);
}

TEST(world_delta_wire_golden_full_layout_and_round_trip) {
    BreakWorldDeltaWire message = golden_message();
    BreakWorldDeltaWire decoded;
    u8 out[sizeof(golden_wire)];
    u8 input_copy[sizeof(golden_wire)];
    usize size = 0u;

    ASSERT_EQ(sizeof(golden_wire), 98u);
    ASSERT_EQ(BREAK_WORLD_DELTA_WIRE_HEADER_SIZE, 60u);
    ASSERT_EQ(break_world_delta_wire_encoded_size(&message, &size), BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(size, sizeof(golden_wire));
    memset(out, 0xa5, sizeof(out));
    ASSERT_EQ(break_world_delta_wire_encode(&message, out, sizeof(out), &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(size, sizeof(golden_wire));
    ASSERT_TRUE(memcmp(out, golden_wire, sizeof(golden_wire)) == 0);
    memcpy(input_copy, out, sizeof(out));
    memset(&decoded, 0xa5, sizeof(decoded));
    ASSERT_EQ(break_world_delta_wire_decode(out, size, &decoded), BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_TRUE(messages_equal(&message, &decoded));
    ASSERT_EQ(decoded.records[1].bytes, out + 94u);
    ASSERT_TRUE(memcmp(out, input_copy, sizeof(out)) == 0);
    break_world_delta_wire_clear(&decoded);
    ASSERT_TRUE(message_is_zero(&decoded));
}

TEST(world_delta_wire_unaligned_decode_borrows_input) {
    union {
        u64 alignment;
        u8 bytes[sizeof(golden_wire) + 1u];
    } storage;
    BreakWorldDeltaWire decoded;
    memset(&storage, 0, sizeof(storage));
    memcpy(storage.bytes + 1u, golden_wire, sizeof(golden_wire));
    ASSERT_EQ(break_world_delta_wire_decode(storage.bytes + 1u, sizeof(golden_wire), &decoded),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(decoded.schema_hash, UINT64_C(0x1122334455667788));
    ASSERT_EQ(decoded.records[0].entity.index, 0x11223344u);
    ASSERT_EQ(decoded.records[0].entity.generation, 0x55667788u);
    ASSERT_EQ(decoded.records[1].component, 0x11223344u);
    ASSERT_EQ(decoded.records[1].bytes, storage.bytes + 1u + 94u);
    break_world_delta_wire_clear(&decoded);
}

TEST(world_delta_wire_full_rebuilds_snapshot_from_empty_base) {
    Fixture fixture;
    BreakWorldDeltaWire decoded;
    BreakWorldSnapshot *rebuilt = NULL;
    u8 *wire = NULL;
    u8 *wire_copy = NULL;
    usize size = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_EQ(fixture.full_message.record_count, 7u);
    ASSERT_EQ(break_world_delta_wire_encoded_size(&fixture.full_message, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    wire = malloc(size);
    wire_copy = malloc(size);
    ASSERT_NOT_NULL(wire);
    ASSERT_NOT_NULL(wire_copy);
    ASSERT_EQ(break_world_delta_wire_encode(&fixture.full_message, wire, size, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    memcpy(wire_copy, wire, size);
    ASSERT_EQ(break_world_delta_wire_decode(wire, size, &decoded), BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_world_delta_wire_rebuild(&decoded, NULL, NULL, fixture.schemas,
                                             TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_NOT_NULL(rebuilt);
    ASSERT_EQ(break_world_snapshot_id(rebuilt), break_world_snapshot_id(fixture.target));
    ASSERT_EQ(break_world_snapshot_tick(rebuilt), 20u);
    ASSERT_EQ(break_world_snapshot_entity_count(rebuilt), 3u);
    ASSERT_TRUE(break_world_snapshot_has_entity(rebuilt, (Entity){3u, 3u}));
    ASSERT_TRUE(memcmp(wire, wire_copy, size) == 0);
    break_world_snapshot_release(rebuilt);
    break_world_delta_wire_clear(&decoded);
    free(wire_copy);
    free(wire);
    fixture_destroy(&fixture);
}

/* A full of a snapshot: one CREATE per entity and one ADD per component, in
 * snapshot order; it rebuilds to the same snapshot id. */
TEST(world_delta_wire_full_of_a_snapshot_rebuilds_it) {
    Fixture fixture;
    BreakWorldDeltaWire decoded;
    BreakWorldSnapshot *rebuilt = NULL;
    u8 *wire = NULL;
    usize size = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_EQ(break_world_delta_wire_encode_full_snapshot(fixture.target, TEST_LEVEL, &wire,
                                                          &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_NOT_NULL(wire);
    ASSERT_EQ(break_world_delta_wire_decode(wire, size, &decoded), BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(decoded.kind, BREAK_WORLD_DELTA_WIRE_FULL);
    ASSERT_EQ(decoded.record_count, fixture.full_message.record_count);
    ASSERT_EQ(decoded.level_generation, (u64)TEST_LEVEL);
    ASSERT_EQ(break_world_delta_wire_rebuild(&decoded, NULL, NULL, fixture.schemas,
                                             TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_world_snapshot_id(rebuilt), break_world_snapshot_id(fixture.target));
    break_world_snapshot_release(rebuilt);
    break_world_delta_wire_clear(&decoded);
    free(wire);
    wire = NULL;
    ASSERT_EQ(break_world_delta_wire_encode_full_snapshot(NULL, TEST_LEVEL, &wire, &size),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_TRUE(wire == NULL);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_delta_round_trip_rebuilds_all_record_kinds) {
    Fixture fixture;
    BreakWorldDeltaWire decoded;
    BreakWorldSnapshot *rebuilt = NULL;
    BreakWorldSnapshot *caller_after = NULL;
    u8 *wire = NULL;
    usize size = 0u;
    bool kinds[5] = {false, false, false, false, false};
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_EQ(fixture.delta_message.record_count, 6u);
    for (u32 i = 0u; i < fixture.delta_message.record_count; ++i) {
        kinds[fixture.delta_message.records[i].kind] = true;
    }
    for (u32 i = 0u; i < 5u; ++i) ASSERT_TRUE(kinds[i]);
    ASSERT_EQ(break_world_delta_wire_encoded_size(&fixture.delta_message, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    wire = malloc(size);
    ASSERT_NOT_NULL(wire);
    ASSERT_EQ(break_world_delta_wire_encode(&fixture.delta_message, wire, size, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_world_delta_wire_decode(wire, size, &decoded), BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_TRUE(messages_equal(&fixture.delta_message, &decoded));
    ASSERT_EQ(break_world_delta_wire_rebuild(&decoded, fixture.base_world, fixture.base,
                                             fixture.schemas, TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_NOT_NULL(rebuilt);
    ASSERT_EQ(break_world_snapshot_id(rebuilt), break_world_snapshot_id(fixture.target));
    ASSERT_EQ(((Value *)world_get_component(fixture.base_world, (Entity){1u, 1u}, COMP_VALUE))->value,
              10u);
    ASSERT_TRUE(world_get_component(fixture.base_world, (Entity){1u, 1u}, COMP_EXTRA) == NULL);
    ASSERT_TRUE(world_entity_exists(fixture.base_world, (Entity){3u, 1u}));
    ASSERT_FALSE(world_entity_exists(fixture.base_world, (Entity){3u, 3u}));
    caller_after = break_world_snapshot_build(fixture.base_world, fixture.schemas, 10u);
    ASSERT_NOT_NULL(caller_after);
    ASSERT_EQ(break_world_snapshot_id(caller_after), break_world_snapshot_id(fixture.base));
    break_world_snapshot_release(caller_after);
    break_world_snapshot_release(rebuilt);
    break_world_delta_wire_clear(&decoded);
    free(wire);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_decode_rejects_magic_version_and_kind) {
    u8 wire[sizeof(golden_wire)];
    for (usize i = 0u; i < 4u; ++i) {
        memcpy(wire, golden_wire, sizeof(wire));
        wire[i] ^= 1u;
        check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    }
    memcpy(wire, golden_wire, sizeof(wire));
    wire[4] = 2u;
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    wire[5] = 1u;
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    wire[WIRE_KIND_OFFSET] = 0u;
    wire[WIRE_KIND_OFFSET + 1u] = 0u;
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    wire[WIRE_KIND_OFFSET] = 3u;
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    wire[WIRE_RECORDS_OFFSET] = 5u;
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    check_decode_rejection(NULL, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_EQ(break_world_delta_wire_decode(golden_wire, sizeof(golden_wire), NULL),
              BREAK_WORLD_DELTA_WIRE_INVALID);
}

TEST(world_delta_wire_decode_rejects_every_truncation_and_trailing_bytes) {
    u8 wire[sizeof(golden_wire) + 1u];
    for (usize size = 0u; size < sizeof(golden_wire); ++size) {
        check_decode_rejection(golden_wire, size, BREAK_WORLD_DELTA_WIRE_INVALID);
    }
    memcpy(wire, golden_wire, sizeof(golden_wire));
    wire[sizeof(golden_wire)] = 0u;
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    wire[sizeof(golden_wire)] = 0x7fu;
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_TRUE(memcmp(wire, golden_wire, sizeof(golden_wire)) == 0);
}

TEST(world_delta_wire_decode_enforces_count_and_byte_limits) {
    u8 wire[sizeof(golden_wire)];
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + WIRE_COUNT_OFFSET, 0u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + WIRE_COUNT_OFFSET, 1u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + WIRE_COUNT_OFFSET, 3u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + WIRE_COUNT_OFFSET, BREAK_WORLD_DELTA_WIRE_MAX_RECORD_COUNT + 1u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + GOLDEN_SECOND_SIZE_OFFSET, BREAK_WORLD_DELTA_WIRE_MAX_BYTES);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + GOLDEN_SECOND_SIZE_OFFSET, UINT32_MAX);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
    check_decode_rejection(golden_wire, (usize)BREAK_WORLD_DELTA_WIRE_MAX_BYTES + 1u,
                           BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
}

TEST(world_delta_wire_decode_rejects_invalid_record_shapes) {
    u8 wire[sizeof(golden_wire)];
    memcpy(wire, golden_wire, sizeof(wire));
    memset(wire + WIRE_RECORDS_OFFSET + 1u, 0, 8u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + GOLDEN_SECOND_COMPONENT_OFFSET, 0u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + WIRE_RECORDS_OFFSET + 9u, 1u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + WIRE_RECORDS_OFFSET + 13u, 1u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + GOLDEN_SECOND_SIZE_OFFSET, 0u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + GOLDEN_SECOND_SIZE_OFFSET, 3u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    put32(wire + GOLDEN_SECOND_SIZE_OFFSET, 5u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
}

TEST(world_delta_wire_full_requires_zero_base_and_ordered_ticks) {
    u8 wire[sizeof(golden_wire)];
    memcpy(wire, golden_wire, sizeof(wire));
    put64(wire + WIRE_BASE_ID_OFFSET, 1u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    put64(wire + WIRE_BASE_TICK_OFFSET, 1u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    put64(wire + WIRE_TARGET_TICK_OFFSET, 0u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    wire[WIRE_KIND_OFFSET] = BREAK_WORLD_DELTA_WIRE_DELTA;
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    wire[WIRE_KIND_OFFSET] = BREAK_WORLD_DELTA_WIRE_DELTA;
    put64(wire + WIRE_BASE_ID_OFFSET, 1u);
    put64(wire + WIRE_BASE_TICK_OFFSET, 2u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_wire, sizeof(wire));
    wire[WIRE_KIND_OFFSET] = BREAK_WORLD_DELTA_WIRE_DELTA;
    put64(wire + WIRE_BASE_ID_OFFSET, 1u);
    put64(wire + WIRE_BASE_TICK_OFFSET, 3u);
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
}

TEST(world_delta_wire_encode_validation_clears_size_and_preserves_output) {
    BreakWorldDeltaWire message = golden_message();
    u8 out[sizeof(golden_wire)];
    usize size = 99u;
    check_encode_rejection(NULL, BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_EQ(break_world_delta_wire_encoded_size(&message, NULL),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_EQ(break_world_delta_wire_encode(&message, NULL, sizeof(out), &size),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_EQ(size, 0u);
    size = 99u;
    ASSERT_EQ(break_world_delta_wire_encode(&message, out, sizeof(out), NULL),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_EQ(size, 99u);
    memset(out, 0xa5, sizeof(out));
    ASSERT_EQ(break_world_delta_wire_encode(&message, out, sizeof(out) - 1u, &size),
              BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
    ASSERT_EQ(size, 0u);
    ASSERT_TRUE(bytes_are(out, sizeof(out), 0xa5u));

    message.base_snapshot_id = 1u;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.base_tick = 1u;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.target_tick = 0u;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.records[0].entity = ENTITY_NULL;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.records[1].component = 0u;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.records[1].size = 0u;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.records[1].bytes = NULL;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.records[0].kind = (BreakWorldDeltaRecordKind)5;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.record_count = BREAK_WORLD_DELTA_WIRE_MAX_RECORD_COUNT + 1u;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
    message = golden_message();
    message.records = NULL;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.records[1].size = BREAK_WORLD_DELTA_WIRE_MAX_BYTES;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
}

TEST(world_delta_wire_rebuild_rejects_target_hash_and_payload_tampering) {
    Fixture fixture;
    BreakWorldDeltaWire message;
    BreakWorldDeltaRecord records[6];
    u32 changed_value = 12u;
    ASSERT_TRUE(fixture_init(&fixture));
    message = fixture.delta_message;
    message.target_snapshot_id ^= 1u;
    check_delta_rebuild_rejection(&fixture, &message, fixture.schemas, TEST_LEVEL,
                                  BREAK_WORLD_DELTA_WIRE_TARGET_MISMATCH);

    message = fixture.delta_message;
    memcpy(records, fixture.delta_message.records, sizeof(records));
    message.records = records;
    for (u32 i = 0u; i < message.record_count; ++i) {
        if (records[i].kind == BREAK_DELTA_COMPONENT_UPDATE) {
            records[i].bytes = &changed_value;
            break;
        }
    }
    check_delta_rebuild_rejection(&fixture, &message, fixture.schemas, TEST_LEVEL,
                                  BREAK_WORLD_DELTA_WIRE_TARGET_MISMATCH);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_rebuild_rejects_base_schema_level_and_tick_mismatches) {
    Fixture fixture;
    BreakWorldDeltaWire message;
    BreakComponentSchemaRegistry *changed_schemas;
    BreakWorldSnapshot *rebuilt = (BreakWorldSnapshot *)(uintptr_t)1u;
    ASSERT_TRUE(fixture_init(&fixture));
    message = fixture.delta_message;
    message.base_snapshot_id ^= 1u;
    check_delta_rebuild_rejection(&fixture, &message, fixture.schemas, TEST_LEVEL,
                                  BREAK_WORLD_DELTA_WIRE_BASE_MISMATCH);
    message = fixture.delta_message;
    message.base_tick = 9u;
    check_delta_rebuild_rejection(&fixture, &message, fixture.schemas, TEST_LEVEL,
                                  BREAK_WORLD_DELTA_WIRE_BASE_MISMATCH);
    message = fixture.delta_message;
    message.target_tick = 19u;
    check_delta_rebuild_rejection(&fixture, &message, fixture.schemas, TEST_LEVEL,
                                  BREAK_WORLD_DELTA_WIRE_TARGET_MISMATCH);
    message = fixture.delta_message;
    message.schema_hash ^= 1u;
    check_delta_rebuild_rejection(&fixture, &message, fixture.schemas, TEST_LEVEL,
                                  BREAK_WORLD_DELTA_WIRE_SCHEMA_MISMATCH);
    check_delta_rebuild_rejection(&fixture, &fixture.delta_message, fixture.schemas,
                                  TEST_LEVEL + 1u, BREAK_WORLD_DELTA_WIRE_LEVEL_MISMATCH);

    changed_schemas = break_schema_registry_create();
    ASSERT_NOT_NULL(changed_schemas);
    ASSERT_TRUE(register_component(changed_schemas, COMP_VALUE, sizeof(Value), _Alignof(Value), 9u));
    ASSERT_TRUE(register_component(changed_schemas, COMP_EXTRA, sizeof(Extra), _Alignof(Extra), 2u));
    check_delta_rebuild_rejection(&fixture, &fixture.delta_message, changed_schemas, TEST_LEVEL,
                                  BREAK_WORLD_DELTA_WIRE_SCHEMA_MISMATCH);
    break_schema_registry_destroy(changed_schemas);

    ASSERT_EQ(break_world_delta_wire_rebuild(&fixture.delta_message, fixture.target_world,
                                             fixture.base, fixture.schemas, TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_BASE_MISMATCH);
    ASSERT_TRUE(rebuilt == NULL);
    rebuilt = (BreakWorldSnapshot *)(uintptr_t)1u;
    ASSERT_EQ(break_world_delta_wire_rebuild(&fixture.delta_message, fixture.base_world,
                                             fixture.target, fixture.schemas, TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_BASE_MISMATCH);
    ASSERT_TRUE(rebuilt == NULL);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_rebuild_rejects_invalid_application_without_mutation) {
    Fixture fixture;
    BreakWorldDeltaWire message;
    BreakWorldDeltaRecord records[6];
    ASSERT_TRUE(fixture_init(&fixture));
    message = fixture.delta_message;
    memcpy(records, fixture.delta_message.records, sizeof(records));
    message.records = records;
    for (u32 i = 0u; i < message.record_count; ++i) {
        if (records[i].kind == BREAK_DELTA_ENTITY_CREATE) {
            records[i].entity.generation = 9u;
            break;
        }
    }
    check_delta_rebuild_rejection(&fixture, &message, fixture.schemas, TEST_LEVEL,
                                  BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);
    message = fixture.delta_message;
    message.base_snapshot_id = 1u;
    message.kind = BREAK_WORLD_DELTA_WIRE_FULL;
    check_delta_rebuild_rejection(&fixture, &message, fixture.schemas, TEST_LEVEL,
                                  BREAK_WORLD_DELTA_WIRE_INVALID);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_clear_and_null_rebuild_arguments_are_safe) {
    Fixture fixture;
    BreakWorldSnapshot *rebuilt = (BreakWorldSnapshot *)(uintptr_t)1u;
    break_world_delta_wire_clear(NULL);
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_EQ(break_world_delta_wire_rebuild(NULL, fixture.base_world, fixture.base,
                                             fixture.schemas, TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_TRUE(rebuilt == NULL);
    rebuilt = (BreakWorldSnapshot *)(uintptr_t)1u;
    ASSERT_EQ(break_world_delta_wire_rebuild(&fixture.delta_message, NULL, fixture.base,
                                             fixture.schemas, TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_BASE_MISMATCH);
    ASSERT_TRUE(rebuilt == NULL);
    ASSERT_EQ(break_world_delta_wire_rebuild(&fixture.delta_message, fixture.base_world,
                                             fixture.base, fixture.schemas, TEST_LEVEL, NULL),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    fixture_destroy(&fixture);
}


TEST(world_delta_wire_full_rebuilds_sparse_entity_indices) {
    Fixture fixture;
    World *world;
    Entity first, second, third;
    BreakWorldSnapshot *snapshot;
    BreakWorldDeltaWire message;
    BreakWorldDeltaWire decoded;
    BreakWorldSnapshot *rebuilt = NULL;
    u8 *wire = NULL;
    usize size = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    world = world_create();
    ASSERT_NOT_NULL(world);
    world_register_component(world, COMP_VALUE, sizeof(Value));
    first = world_create_entity(world);
    second = world_create_entity(world);
    third = world_create_entity(world);
    ASSERT_EQ(first.index, 1u);
    ASSERT_EQ(second.index, 2u);
    ASSERT_EQ(third.index, 3u);
    world_destroy_entity(world, second);
    ASSERT_TRUE(add_value(world, first, 5u));
    ASSERT_TRUE(add_value(world, third, 7u));
    snapshot = break_world_snapshot_build(world, fixture.schemas, 20u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_EQ(break_world_snapshot_entity_count(snapshot), 2u);
    ASSERT_TRUE(message_from_snapshot(snapshot, TEST_LEVEL, &message));
    ASSERT_EQ(break_world_delta_wire_encoded_size(&message, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    wire = (u8 *)malloc(size);
    ASSERT_NOT_NULL(wire);
    ASSERT_EQ(break_world_delta_wire_encode(&message, wire, size, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_world_delta_wire_decode(wire, size, &decoded),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_world_delta_wire_rebuild(&decoded, NULL, NULL, fixture.schemas,
                                             TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_NOT_NULL(rebuilt);
    ASSERT_EQ(break_world_snapshot_id(rebuilt), break_world_snapshot_id(snapshot));
    break_world_snapshot_release(rebuilt);
    break_world_delta_wire_clear(&decoded);
    free(wire);
    break_world_snapshot_release(snapshot);
    free(message.records);
    world_destroy(world);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_rejects_negative_record_kind) {
    Fixture fixture;
    BreakWorldDeltaWire message = golden_message();
    BreakWorldSnapshot *rebuilt = NULL;
    u8 out[64];
    usize size = 0u;
    message.records[0].kind = (BreakWorldDeltaRecordKind)-1;
    ASSERT_EQ(break_world_delta_wire_encoded_size(&message, &size),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_EQ(size, 0u);
    ASSERT_EQ(break_world_delta_wire_encode(&message, out, sizeof(out), &size),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_EQ(size, 0u);
    ASSERT_TRUE(fixture_init(&fixture));
    fixture.delta_message.records[0].kind = (BreakWorldDeltaRecordKind)-1;
    ASSERT_EQ(break_world_delta_wire_rebuild(&fixture.delta_message, NULL, fixture.base,
                                             fixture.schemas, TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_TRUE(rebuilt == NULL);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_rejects_remove_record_with_payload) {
    Fixture fixture;
    BreakWorldDeltaWire decoded;
    u8 *wire = NULL;
    usize size = 0u;
    usize offset = WIRE_RECORDS_OFFSET;
    bool found = false;
    ASSERT_TRUE(fixture_init(&fixture));
    for (u32 i = 0u; i < fixture.delta_message.record_count; ++i) {
        BreakWorldDeltaRecord *record = &fixture.delta_message.records[i];
        if (!found && record->kind == BREAK_DELTA_COMPONENT_REMOVE) {
            found = true;
            break;
        }
        offset += 17u + record->size;
    }
    ASSERT_TRUE(found);
    ASSERT_EQ(break_world_delta_wire_encoded_size(&fixture.delta_message, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    wire = (u8 *)malloc(size);
    ASSERT_NOT_NULL(wire);
    ASSERT_EQ(break_world_delta_wire_encode(&fixture.delta_message, wire, size, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    put32(wire + offset + 13u, 4u);
    ASSERT_EQ(break_world_delta_wire_decode(wire, size, &decoded),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_TRUE(message_is_zero(&decoded));
    free(wire);
    for (u32 i = 0u; i < fixture.delta_message.record_count; ++i) {
        if (fixture.delta_message.records[i].kind == BREAK_DELTA_COMPONENT_REMOVE) {
            fixture.delta_message.records[i].size = 4u;
            break;
        }
    }
    size = 0u;
    ASSERT_EQ(break_world_delta_wire_encoded_size(&fixture.delta_message, &size),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_EQ(size, 0u);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_multi_entity_component_full_delta_are_canonical) {
    Fixture fixture;
    BreakWorldDeltaWire decoded;
    BreakWorldSnapshot *rebuilt = NULL;
    u8 *delta_wire = NULL;
    u8 *full_wire = NULL;
    usize delta_size = 0u;
    usize full_size = 0u;
    bool kinds[5] = {false, false, false, false, false};
    ASSERT_TRUE(rich_fixture_init(&fixture));
    ASSERT_EQ(fixture.delta_message.record_count, 10u);
    ASSERT_EQ(fixture.full_message.record_count, 14u);
    for (u32 i = 0u; i < fixture.delta_message.record_count; ++i) {
        kinds[fixture.delta_message.records[i].kind] = true;
    }
    for (u32 i = 0u; i < 5u; ++i) ASSERT_TRUE(kinds[i]);

    ASSERT_TRUE(encode_alloc(&fixture.delta_message, &delta_wire, &delta_size));
    ASSERT_EQ(break_world_delta_wire_decode(delta_wire, delta_size, &decoded),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_world_delta_wire_rebuild(&decoded, fixture.base_world, fixture.base,
                                             fixture.schemas, RICH_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_NOT_NULL(rebuilt);
    ASSERT_EQ(break_world_snapshot_id(rebuilt), break_world_snapshot_id(fixture.target));
    ASSERT_EQ(break_world_snapshot_tick(rebuilt), UINT64_C(0x8000000000000001));
    ASSERT_EQ(break_world_snapshot_entity_count(rebuilt), 4u);
    ASSERT_TRUE(canonical_reencoding(delta_wire, delta_size, 8u));
    ASSERT_EQ(((Value *)world_get_component(fixture.base_world, (Entity){1u, 1u}, COMP_VALUE))->value,
              10u);
    break_world_snapshot_release(rebuilt);
    break_world_delta_wire_clear(&decoded);

    ASSERT_TRUE(encode_alloc(&fixture.full_message, &full_wire, &full_size));
    rebuilt = NULL;
    ASSERT_EQ(break_world_delta_wire_decode(full_wire, full_size, &decoded),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_world_delta_wire_rebuild(&decoded, NULL, NULL, fixture.schemas,
                                             RICH_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_NOT_NULL(rebuilt);
    ASSERT_EQ(break_world_snapshot_id(rebuilt), break_world_snapshot_id(fixture.target));
    ASSERT_TRUE(canonical_reencoding(full_wire, full_size, 8u));
    break_world_snapshot_release(rebuilt);
    break_world_delta_wire_clear(&decoded);
    free(full_wire);
    free(delta_wire);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_wide_u64_fields_survive_repeated_round_trips) {
    static const u8 expected_base_id[] = {
        0x01u, 0x00u, 0x00u, 0x00u, 0x01u, 0x00u, 0x00u, 0x80u
    };
    static const u8 expected_target_id[] = {
        0xefu, 0xcdu, 0xabu, 0x89u, 0x67u, 0x45u, 0x23u, 0xf1u
    };
    static const u8 expected_base_tick[] = {
        0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x80u
    };
    static const u8 expected_target_tick[] = {
        0x01u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x00u, 0x80u
    };
    BreakWorldDeltaWire message = golden_message();
    BreakWorldDeltaWire decoded;
    u8 *wire = NULL;
    usize size = 0u;
    message.kind = BREAK_WORLD_DELTA_WIRE_DELTA;
    message.base_snapshot_id = UINT64_C(0x8000000100000001);
    message.target_snapshot_id = UINT64_C(0xf123456789abcdef);
    message.base_tick = UINT64_C(0x8000000000000000);
    message.target_tick = UINT64_C(0x8000000000000001);
    ASSERT_TRUE(encode_alloc(&message, &wire, &size));
    ASSERT_EQ(size, sizeof(golden_wire));
    ASSERT_TRUE(memcmp(wire + WIRE_BASE_ID_OFFSET, expected_base_id, 8u) == 0);
    ASSERT_TRUE(memcmp(wire + WIRE_TARGET_ID_OFFSET, expected_target_id, 8u) == 0);
    ASSERT_TRUE(memcmp(wire + WIRE_BASE_TICK_OFFSET, expected_base_tick, 8u) == 0);
    ASSERT_TRUE(memcmp(wire + WIRE_TARGET_TICK_OFFSET, expected_target_tick, 8u) == 0);
    ASSERT_EQ(break_world_delta_wire_decode(wire, size, &decoded), BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(decoded.schema_hash, UINT64_C(0x1122334455667788));
    ASSERT_EQ(decoded.level_generation, UINT64_C(0x99aabbccddeeff00));
    ASSERT_EQ(decoded.base_snapshot_id, UINT64_C(0x8000000100000001));
    ASSERT_EQ(decoded.target_snapshot_id, UINT64_C(0xf123456789abcdef));
    ASSERT_EQ(decoded.base_tick, UINT64_C(0x8000000000000000));
    ASSERT_EQ(decoded.target_tick, UINT64_C(0x8000000000000001));
    break_world_delta_wire_clear(&decoded);
    ASSERT_TRUE(canonical_reencoding(wire, size, 16u));
    free(wire);
}

TEST(world_delta_wire_empty_record_full_message_rebuilds_empty_snapshot) {
    Fixture fixture;
    World *empty_world;
    BreakWorldSnapshot *empty;
    BreakWorldDeltaWire message;
    BreakWorldDeltaWire decoded;
    BreakWorldSnapshot *rebuilt = NULL;
    u8 *wire = NULL;
    usize size = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    empty_world = world_create();
    ASSERT_NOT_NULL(empty_world);
    empty = break_world_snapshot_build(empty_world, fixture.schemas, UINT64_C(0x100000000));
    ASSERT_NOT_NULL(empty);
    ASSERT_TRUE(message_from_snapshot(empty, TEST_LEVEL, &message));
    ASSERT_EQ(message.record_count, 0u);
    ASSERT_TRUE(message.records == NULL);
    ASSERT_TRUE(encode_alloc(&message, &wire, &size));
    ASSERT_EQ(size, BREAK_WORLD_DELTA_WIRE_HEADER_SIZE);
    ASSERT_EQ(break_world_delta_wire_decode(wire, size, &decoded), BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(decoded.record_count, 0u);
    ASSERT_TRUE(decoded.records == NULL);
    ASSERT_EQ(break_world_delta_wire_rebuild(&decoded, NULL, NULL, fixture.schemas,
                                             TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_NOT_NULL(rebuilt);
    ASSERT_EQ(break_world_snapshot_entity_count(rebuilt), 0u);
    ASSERT_EQ(break_world_snapshot_id(rebuilt), break_world_snapshot_id(empty));
    ASSERT_TRUE(canonical_reencoding(wire, size, 8u));
    break_world_snapshot_release(rebuilt);
    break_world_delta_wire_clear(&decoded);
    free(wire);
    break_world_snapshot_release(empty);
    world_destroy(empty_world);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_maximum_size_record_round_trips_exactly) {
    const usize payload_size = (usize)BREAK_WORLD_DELTA_WIRE_MAX_BYTES -
                               BREAK_WORLD_DELTA_WIRE_HEADER_SIZE -
                               BREAK_WORLD_DELTA_WIRE_RECORD_HEADER_SIZE;
    BreakWorldDeltaWire message = golden_message();
    u8 *payload = (u8 *)malloc(payload_size + 1u);
    u8 *wire = (u8 *)malloc((usize)BREAK_WORLD_DELTA_WIRE_MAX_BYTES + 1u);
    usize size = 99u;
    ASSERT_NOT_NULL(payload);
    ASSERT_NOT_NULL(wire);
    for (usize i = 0u; i < payload_size; ++i) payload[i] = (u8)(i ^ (i >> 8u));
    payload[payload_size] = 0x5au;
    message.record_count = 1u;
    message.records = &message.records[1];
    message.records[0].bytes = payload;
    message.records[0].size = payload_size + 1u;
    ASSERT_EQ(break_world_delta_wire_encoded_size(&message, &size),
              BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
    ASSERT_EQ(size, 0u);
    memset(wire, 0xa5, 32u);
    size = 99u;
    ASSERT_EQ(break_world_delta_wire_encode(&message, wire,
                                            (usize)BREAK_WORLD_DELTA_WIRE_MAX_BYTES + 1u, &size),
              BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
    ASSERT_EQ(size, 0u);
    ASSERT_TRUE(bytes_are(wire, 32u, 0xa5u));

    message.records[0].size = payload_size;
    ASSERT_EQ(break_world_delta_wire_encoded_size(&message, &size), BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(size, BREAK_WORLD_DELTA_WIRE_MAX_BYTES);
    ASSERT_EQ(break_world_delta_wire_encode(&message, wire,
                                            BREAK_WORLD_DELTA_WIRE_MAX_BYTES, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(size, BREAK_WORLD_DELTA_WIRE_MAX_BYTES);
    ASSERT_EQ(wire[WIRE_COUNT_OFFSET], 1u);
    free(payload);
    ASSERT_TRUE(canonical_reencoding(wire, size, 3u));
    free(wire);
}


TEST(world_delta_wire_full_rebuilds_shuffled_create_order) {
    Fixture fixture;
    World *world;
    Entity first, second, third;
    BreakWorldSnapshot *snapshot;
    BreakWorldDeltaWire message;
    BreakWorldDeltaWire decoded;
    BreakWorldSnapshot *rebuilt = NULL;
    BreakWorldDeltaRecord swap;
    u32 first_create = UINT32_MAX;
    u32 second_create = UINT32_MAX;
    u8 *wire = NULL;
    usize size = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    world = world_create();
    ASSERT_NOT_NULL(world);
    world_register_component(world, COMP_VALUE, sizeof(Value));
    first = world_create_entity(world);
    second = world_create_entity(world);
    third = world_create_entity(world);
    ASSERT_EQ(first.index, 1u);
    ASSERT_EQ(second.index, 2u);
    ASSERT_EQ(third.index, 3u);
    world_destroy_entity(world, second);
    ASSERT_TRUE(add_value(world, first, 5u));
    ASSERT_TRUE(add_value(world, third, 7u));
    snapshot = break_world_snapshot_build(world, fixture.schemas, 20u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_TRUE(message_from_snapshot(snapshot, TEST_LEVEL, &message));
    for (u32 i = 0u; i < message.record_count; ++i) {
        if (message.records[i].kind != BREAK_DELTA_ENTITY_CREATE) continue;
        if (first_create == UINT32_MAX) {
            first_create = i;
        } else {
            second_create = i;
            break;
        }
    }
    ASSERT_TRUE(first_create != UINT32_MAX && second_create != UINT32_MAX);
    ASSERT_EQ(message.records[first_create].entity.index, 1u);
    ASSERT_EQ(message.records[second_create].entity.index, 3u);
    swap = message.records[first_create];
    message.records[first_create] = message.records[second_create];
    message.records[second_create] = swap;
    ASSERT_EQ(break_world_delta_wire_encoded_size(&message, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    wire = (u8 *)malloc(size);
    ASSERT_NOT_NULL(wire);
    ASSERT_EQ(break_world_delta_wire_encode(&message, wire, size, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_world_delta_wire_decode(wire, size, &decoded),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_world_delta_wire_rebuild(&decoded, NULL, NULL, fixture.schemas,
                                             TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_NOT_NULL(rebuilt);
    ASSERT_EQ(break_world_snapshot_id(rebuilt), break_world_snapshot_id(snapshot));
    break_world_snapshot_release(rebuilt);
    break_world_delta_wire_clear(&decoded);
    free(wire);
    break_world_snapshot_release(snapshot);
    free(message.records);
    world_destroy(world);
    fixture_destroy(&fixture);
}


static bool keep_value_below(void *user, const BreakWorldSnapshot *snapshot, Entity entity) {
    const void *bytes = NULL;
    usize size = 0u;
    if (!break_world_snapshot_component_bytes(snapshot, entity, COMP_VALUE, &bytes, &size)) {
        return false;
    }
    return ((const Value *)bytes)->value < *(const u32 *)user;
}

static BreakWorldSnapshot *value_view(World *world, const BreakComponentSchemaRegistry *schemas,
                                      u64 tick, u32 limit) {
    BreakWorldSnapshot *full = break_world_snapshot_build(world, schemas, tick);
    BreakWorldSnapshot *view = full ? break_world_snapshot_filter(full, keep_value_below, &limit)
                                    : NULL;
    break_world_snapshot_release(full);
    return view;
}

static BreakWorldDeltaWireResult rebuild_view_delta(World *client,
                                                    const BreakComponentSchemaRegistry *schemas,
                                                    const BreakWorldSnapshot *base,
                                                    const BreakWorldSnapshot *target) {
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    BreakWorldDeltaWire message;
    BreakWorldDeltaWire decoded;
    BreakWorldSnapshot *rebuilt = NULL;
    BreakWorldDeltaWireResult result = BREAK_WORLD_DELTA_WIRE_INVALID;
    u8 *wire = NULL;
    usize size = 0u;
    memset(&message, 0, sizeof(message));
    memset(&decoded, 0, sizeof(decoded));
    if (!delta || !message_from_delta(delta, TEST_LEVEL, &message) ||
        !encode_alloc(&message, &wire, &size) ||
        break_world_delta_wire_decode(wire, size, &decoded) != BREAK_WORLD_DELTA_WIRE_OK) {
        goto done;
    }
    result = break_world_delta_wire_rebuild(&decoded, client, base, schemas, TEST_LEVEL,
                                            &rebuilt);
    if (result == BREAK_WORLD_DELTA_WIRE_OK &&
        break_world_snapshot_id(rebuilt) != break_world_snapshot_id(target)) {
        result = BREAK_WORLD_DELTA_WIRE_TARGET_MISMATCH;
    }
    if (result == BREAK_WORLD_DELTA_WIRE_OK &&
        break_world_delta_apply(client, delta) != BREAK_DELTA_OK) {
        result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
    }
done:
    break_world_snapshot_release(rebuilt);
    break_world_delta_wire_clear(&decoded);
    free(wire);
    free(message.records);
    break_world_delta_release(delta);
    return result;
}

TEST(world_delta_wire_filtered_view_leave_and_reenter_rebuilds_as_deltas) {
    Fixture fixture;
    World *server;
    World *client;
    Entity roamer;
    BreakWorldDeltaWire full;
    BreakWorldSnapshot *rebuilt = NULL;
    BreakWorldSnapshot *view1;
    BreakWorldSnapshot *view2;
    BreakWorldSnapshot *view3;
    ASSERT_TRUE(fixture_init(&fixture));
    server = world_create();
    client = world_create();
    ASSERT_NOT_NULL(server);
    ASSERT_NOT_NULL(client);
    world_register_component(server, COMP_VALUE, sizeof(Value));
    world_register_component(client, COMP_VALUE, sizeof(Value));
    world_register_component(client, COMP_EXTRA, sizeof(Extra));
    ASSERT_TRUE(add_value(server, world_create_entity(server), 1u));
    roamer = world_create_entity(server);
    ASSERT_TRUE(add_value(server, roamer, 2u));

    view1 = value_view(server, fixture.schemas, 10u, 10u);
    ASSERT_NOT_NULL(view1);
    ASSERT_EQ(break_world_snapshot_entity_count(view1), 2u);
    ASSERT_TRUE(message_from_snapshot(view1, TEST_LEVEL, &full));
    ASSERT_EQ(break_world_delta_wire_apply_full(&full, fixture.schemas, TEST_LEVEL, client,
                                                &rebuilt),
              BREAK_WORLD_DELTA_WIRE_OK);
    break_world_snapshot_release(rebuilt);
    free(full.records);

    ((Value *)world_get_component(server, roamer, COMP_VALUE))->value = 50u;
    view2 = value_view(server, fixture.schemas, 20u, 10u);
    ASSERT_NOT_NULL(view2);
    ASSERT_EQ(break_world_snapshot_entity_count(view2), 1u);
    ASSERT_EQ(rebuild_view_delta(client, fixture.schemas, view1, view2),
              BREAK_WORLD_DELTA_WIRE_OK);

    ((Value *)world_get_component(server, roamer, COMP_VALUE))->value = 3u;
    view3 = value_view(server, fixture.schemas, 30u, 10u);
    ASSERT_NOT_NULL(view3);
    ASSERT_EQ(break_world_snapshot_entity_count(view3), 2u);
    ASSERT_EQ(rebuild_view_delta(client, fixture.schemas, view2, view3),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_TRUE(world_entity_exists(client, roamer));

    break_world_snapshot_release(view3);
    break_world_snapshot_release(view2);
    break_world_snapshot_release(view1);
    world_destroy(client);
    world_destroy(server);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_rejects_create_of_live_or_generation_zero_index) {
    /* A delta whose only record is the CREATE: no other record can fail, so
     * APPLY_FAILED comes from the CREATE itself (a live index, then
     * generation 0), and the world stays unchanged. */
    static const Entity rejected[2] = {{2u, 4u}, {3u, 0u}};
    BreakComponentSchemaRegistry *schemas = break_schema_registry_create();
    World *world = world_create();
    BreakWorldSnapshot *base;
    BreakWorldSnapshot *target;
    ASSERT_NOT_NULL(schemas);
    ASSERT_NOT_NULL(world);
    ASSERT_TRUE(register_component(schemas, COMP_VALUE, sizeof(Value), _Alignof(Value), 1u));
    world_register_component(world, COMP_VALUE, sizeof(Value));
    ASSERT_TRUE(add_value(world, world_create_entity(world), 1u));
    ASSERT_TRUE(add_value(world, world_create_entity(world), 2u));
    base = break_world_snapshot_build(world, schemas, 10u);
    target = break_world_snapshot_build(world, schemas, 20u);
    ASSERT_NOT_NULL(base);
    ASSERT_NOT_NULL(target);
    for (u32 k = 0u; k < 2u; ++k) {
        BreakWorldDeltaWire message;
        BreakWorldDeltaRecord record;
        BreakWorldSnapshot *rebuilt = NULL;
        BreakWorldSnapshot *after;
        memset(&message, 0, sizeof(message));
        memset(&record, 0, sizeof(record));
        record.kind = BREAK_DELTA_ENTITY_CREATE;
        record.entity = rejected[k];
        message.kind = BREAK_WORLD_DELTA_WIRE_DELTA;
        message.schema_hash = break_world_snapshot_schema_hash(base);
        message.level_generation = TEST_LEVEL;
        message.base_snapshot_id = break_world_snapshot_id(base);
        message.target_snapshot_id = break_world_snapshot_id(target);
        message.base_tick = 10u;
        message.target_tick = 20u;
        message.record_count = 1u;
        message.records = &record;
        ASSERT_EQ(break_world_delta_wire_rebuild(&message, world, base, schemas, TEST_LEVEL,
                                                 &rebuilt),
                  BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);
        ASSERT_TRUE(rebuilt == NULL);
        after = break_world_snapshot_build(world, schemas, 10u);
        ASSERT_NOT_NULL(after);
        ASSERT_EQ(break_world_snapshot_id(after), break_world_snapshot_id(base));
        break_world_snapshot_release(after);
    }
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(world);
    break_schema_registry_destroy(schemas);
}

TEST(world_delta_wire_rejects_create_of_handle_destroyed_in_same_packet) {
    BreakComponentSchemaRegistry *schemas = break_schema_registry_create();
    World *world = world_create();
    BreakWorldSnapshot *base;
    BreakWorldSnapshot *target;
    BreakWorldSnapshot *before;
    BreakWorldSnapshot *after;
    BreakWorldSnapshot *rebuilt = NULL;
    BreakWorldDeltaWire message;
    BreakWorldDeltaRecord records[2];
    Entity bare;
    ASSERT_NOT_NULL(schemas);
    ASSERT_NOT_NULL(world);
    ASSERT_TRUE(register_component(schemas, COMP_VALUE, sizeof(Value), _Alignof(Value), 1u));
    world_register_component(world, COMP_VALUE, sizeof(Value));
    bare = world_create_entity(world);
    ASSERT_TRUE(add_value(world, world_create_entity(world), 7u));
    base = break_world_snapshot_build(world, schemas, 10u);
    target = break_world_snapshot_build(world, schemas, 20u);
    ASSERT_NOT_NULL(base);
    ASSERT_NOT_NULL(target);
    memset(&message, 0, sizeof(message));
    memset(records, 0, sizeof(records));
    records[0].kind = BREAK_DELTA_ENTITY_DESTROY;
    records[0].entity = bare;
    records[1].kind = BREAK_DELTA_ENTITY_CREATE;
    records[1].entity = bare;
    message.kind = BREAK_WORLD_DELTA_WIRE_DELTA;
    message.schema_hash = break_world_snapshot_schema_hash(base);
    message.level_generation = TEST_LEVEL;
    message.base_snapshot_id = break_world_snapshot_id(base);
    message.target_snapshot_id = break_world_snapshot_id(target);
    message.base_tick = 10u;
    message.target_tick = 20u;
    message.record_count = 2u;
    message.records = records;
    ASSERT_EQ(break_world_delta_wire_rebuild(&message, world, base, schemas, TEST_LEVEL,
                                             &rebuilt),
              BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);
    ASSERT_TRUE(rebuilt == NULL);
    before = base;
    after = break_world_snapshot_build(world, schemas, 10u);
    ASSERT_NOT_NULL(after);
    ASSERT_EQ(break_world_snapshot_id(after), break_world_snapshot_id(before));
    break_world_snapshot_release(after);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(world);
    break_schema_registry_destroy(schemas);
}

TEST(world_delta_wire_rejects_duplicate_create_in_one_packet) {
    Fixture fixture;
    BreakWorldDeltaWire message;
    BreakWorldDeltaRecord records[8];
    Entity reused = ENTITY_NULL;
    ASSERT_TRUE(fixture_init(&fixture));
    ASSERT_EQ(fixture.delta_message.record_count, 6u);
    message = fixture.delta_message;
    memcpy(records, fixture.delta_message.records, 6u * sizeof(records[0]));
    for (u32 i = 0u; i < 6u; ++i) {
        if (records[i].kind == BREAK_DELTA_ENTITY_CREATE) reused = records[i].entity;
    }
    ASSERT_EQ(reused.index, 3u);
    memset(&records[6], 0, 2u * sizeof(records[0]));
    records[6].kind = BREAK_DELTA_ENTITY_CREATE;
    records[6].entity = reused;
    message.records = records;
    message.record_count = 7u;
    check_delta_rebuild_rejection(&fixture, &message, fixture.schemas, TEST_LEVEL,
                                  BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);

    records[6].entity = (Entity){6u, 1u};
    records[7].kind = BREAK_DELTA_ENTITY_CREATE;
    records[7].entity = (Entity){6u, 2u};
    message.record_count = 8u;
    check_delta_rebuild_rejection(&fixture, &message, fixture.schemas, TEST_LEVEL,
                                  BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_full_rejects_over_capacity_creates_before_sorting) {
    Fixture fixture;
    BreakWorldDeltaWire message = golden_message();
    BreakWorldSnapshot *rebuilt = NULL;
    const u32 count = (u32)ECS_MAX_ENTITIES;
    ASSERT_TRUE(fixture_init(&fixture));
    message.records = (BreakWorldDeltaRecord *)calloc(count, sizeof(*message.records));
    ASSERT_NOT_NULL(message.records);
    message.record_count = count;
    message.level_generation = TEST_LEVEL;
    message.schema_hash = break_world_snapshot_schema_hash(fixture.target);
    for (u32 i = 0u; i < count; ++i) {
        message.records[i].kind = BREAK_DELTA_ENTITY_CREATE;
        message.records[i].entity.index = count - i;
        message.records[i].entity.generation = 1u;
    }
    ASSERT_EQ(break_world_delta_wire_rebuild(&message, NULL, NULL, fixture.schemas,
                                             TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);
    ASSERT_TRUE(rebuilt == NULL);
    free(message.records);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_v2_golden_full_layout_and_round_trip) {
    BreakWorldDeltaWire message = golden_v2_message();
    BreakWorldDeltaWire decoded;
    u8 out[sizeof(golden_v2_full_wire)];
    usize size = 0u;
    ASSERT_EQ(sizeof(golden_v2_full_wire), 106u);
    ASSERT_EQ(BREAK_WORLD_DELTA_WIRE_HEADER_SIZE_V2, 72u);
    ASSERT_EQ(BREAK_WORLD_DELTA_WIRE_IDENTITY_RECORD_SIZE, 17u);
    ASSERT_EQ(BREAK_WORLD_DELTA_WIRE_MAX_IDENTITY_RECORD_COUNT, 65536u);
    memset(out, 0xa5, sizeof(out));
    ASSERT_EQ(break_world_delta_wire_encode(&message, out, sizeof(out), &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(size, sizeof(golden_v2_full_wire));
    ASSERT_TRUE(memcmp(out, golden_v2_full_wire, sizeof(out)) == 0);
    ASSERT_EQ(get64(out + 60), UINT64_C(0x8877665544332211));
    ASSERT_EQ(get32(out + 68), 1u);
    ASSERT_EQ(out[89], BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND);
    ASSERT_EQ(get64(out + 90), UINT64_C(0x0102030405060708));
    ASSERT_EQ(get32(out + 98), 0x11223344u);
    ASSERT_EQ(get32(out + 102), 0x55667788u);
    memset(&decoded, 0xa5, sizeof(decoded));
    ASSERT_EQ(break_world_delta_wire_decode(out, size, &decoded),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(decoded.version, BREAK_WORLD_DELTA_WIRE_VERSION_V2);
    ASSERT_TRUE(messages_equal(&message, &decoded));
    ASSERT_EQ(decoded.identity_hash, UINT64_C(0x8877665544332211));
    ASSERT_EQ(decoded.identity_record_count, 1u);
    ASSERT_EQ(decoded.identity_records[0].kind, BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND);
    ASSERT_EQ(decoded.identity_records[0].identity, UINT64_C(0x0102030405060708));
    ASSERT_EQ(decoded.identity_records[0].entity.index, 0x11223344u);
    ASSERT_EQ(decoded.identity_records[0].entity.generation, 0x55667788u);
    break_world_delta_wire_clear(&decoded);
    ASSERT_TRUE(message_is_zero(&decoded));
    ASSERT_TRUE(canonical_reencoding(golden_v2_full_wire,
                                     sizeof(golden_v2_full_wire), 8u));
}

TEST(world_delta_wire_v2_delta_unbind_and_unaligned_decode) {
    union {
        u64 alignment;
        u8 bytes[sizeof(golden_v2_full_wire) + 1u];
    } storage;
    BreakWorldDeltaWire message = golden_v2_message();
    BreakWorldDeltaWire decoded;
    u8 wire[sizeof(golden_v2_full_wire)];
    usize size = 0u;
    message.kind = BREAK_WORLD_DELTA_WIRE_DELTA;
    message.base_snapshot_id = 9u;
    message.base_tick = 1u;
    message.identity_records[0].kind = BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND;
    ASSERT_EQ(break_world_delta_wire_encode(&message, wire, sizeof(wire), &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(size, sizeof(golden_v2_full_wire));
    ASSERT_EQ(wire[89], BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND);
    memset(&storage, 0, sizeof(storage));
    memcpy(storage.bytes + 1u, wire, size);
    ASSERT_EQ(break_world_delta_wire_decode(storage.bytes + 1u, size, &decoded),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(decoded.version, 2u);
    ASSERT_EQ(decoded.base_snapshot_id, 9u);
    ASSERT_EQ(decoded.identity_records[0].kind, BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND);
    ASSERT_EQ(decoded.identity_records[0].entity.index, 0x11223344u);
    break_world_delta_wire_clear(&decoded);
}

TEST(world_delta_wire_v2_rejects_every_truncation_trailing_bytes_and_limits) {
    u8 wire[sizeof(golden_v2_full_wire) + 1u];
    for (usize size = 0u; size < sizeof(golden_v2_full_wire); ++size) {
        check_decode_rejection(golden_v2_full_wire, size, BREAK_WORLD_DELTA_WIRE_INVALID);
    }
    memcpy(wire, golden_v2_full_wire, sizeof(golden_v2_full_wire));
    wire[sizeof(golden_v2_full_wire)] = 0u;
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    wire[sizeof(golden_v2_full_wire)] = 0x7fu;
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    memcpy(wire, golden_v2_full_wire, sizeof(golden_v2_full_wire));
    put32(wire + 68u, BREAK_WORLD_DELTA_WIRE_MAX_IDENTITY_RECORD_COUNT + 1u);
    check_decode_rejection(wire, sizeof(golden_v2_full_wire),
                           BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
    memcpy(wire, golden_v2_full_wire, sizeof(golden_v2_full_wire));
    memset(wire + 60u, 0, 8u);
    check_decode_rejection(wire, sizeof(golden_v2_full_wire), BREAK_WORLD_DELTA_WIRE_INVALID);
}

TEST(world_delta_wire_v2_rejects_invalid_identity_shapes) {
    static const usize zero_offsets[] = {90u, 98u, 102u};
    static const usize zero_sizes[] = {8u, 4u, 4u};
    u8 wire[sizeof(golden_v2_full_wire)];
    BreakWorldDeltaWireIdentityRecord pair[2];
    BreakWorldDeltaWire message;
    u8 *encoded = NULL;
    usize size = 0u;
    for (usize kind = 0u; kind <= 3u; ++kind) {
        if (kind == 1u) continue;
        memcpy(wire, golden_v2_full_wire, sizeof(wire));
        wire[89] = (u8)kind;
        check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    }
    memcpy(wire, golden_v2_full_wire, sizeof(wire));
    wire[89] = BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND;
    check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    for (usize i = 0u; i < 3u; ++i) {
        memcpy(wire, golden_v2_full_wire, sizeof(wire));
        memset(wire + zero_offsets[i], 0, zero_sizes[i]);
        check_decode_rejection(wire, sizeof(wire), BREAK_WORLD_DELTA_WIRE_INVALID);
    }

    memset(pair, 0, sizeof(pair));
    message = golden_v2_message();
    message.identity_record_count = 2u;
    message.identity_records = pair;
    pair[0] = message.identity_records[0];
    pair[0].kind = BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND;
    pair[0].identity = 100u;
    pair[0].entity = (Entity){1u, 1u};
    pair[1] = pair[0];
    pair[1].identity = 200u;
    pair[1].entity = (Entity){2u, 1u};
    ASSERT_TRUE(encode_alloc(&message, &encoded, &size));
    put64(encoded + 107u, 100u);
    check_decode_rejection(encoded, size, BREAK_WORLD_DELTA_WIRE_INVALID);
    free(encoded);
    encoded = NULL;
    ASSERT_TRUE(encode_alloc(&message, &encoded, &size));
    put32(encoded + 115u, 1u);
    put32(encoded + 119u, 1u);
    check_decode_rejection(encoded, size, BREAK_WORLD_DELTA_WIRE_INVALID);
    free(encoded);
}

TEST(world_delta_wire_v1_rejects_identity_fields_and_unknown_versions) {
    BreakWorldDeltaWire message = golden_message();
    BreakWorldDeltaWireIdentityRecord identity;
    memset(&identity, 0, sizeof(identity));
    message.identity_hash = 1u;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.identity_record_count = 1u;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.identity_records = &identity;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_message();
    message.version = 3u;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message = golden_v2_message();
    message.identity_hash = 0u;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
    message.identity_hash = 1u;
    message.identity_record_count = 0u;
    check_encode_rejection(&message, BREAK_WORLD_DELTA_WIRE_INVALID);
}

TEST(world_delta_wire_v1_rebuild_rejects_v2_without_world_mutation) {
    Fixture fixture;
    BreakWorldDeltaWire message;
    BreakWorldSnapshot *rebuilt = (BreakWorldSnapshot *)(uintptr_t)1u;
    BreakWorldSnapshot *after;
    ASSERT_TRUE(fixture_init(&fixture));
    message = fixture.full_message;
    message.version = BREAK_WORLD_DELTA_WIRE_VERSION_V2;
    message.identity_hash = 1u;
    ASSERT_EQ(break_world_delta_wire_rebuild(&message, fixture.base_world, fixture.base,
                                             fixture.schemas, TEST_LEVEL, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_TRUE(rebuilt == NULL);
    rebuilt = (BreakWorldSnapshot *)(uintptr_t)1u;
    ASSERT_EQ(break_world_delta_wire_apply_full(&message, fixture.schemas, TEST_LEVEL,
                                                fixture.base_world, &rebuilt),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    ASSERT_TRUE(rebuilt == NULL);
    after = break_world_snapshot_build(fixture.base_world, fixture.schemas,
                                       break_world_snapshot_tick(fixture.base));
    ASSERT_NOT_NULL(after);
    ASSERT_EQ(break_world_snapshot_id(after), break_world_snapshot_id(fixture.base));
    break_world_snapshot_release(after);
    fixture_destroy(&fixture);
}

static BreakNetEntityMap *wire_map(u32 capacity) {
    BreakNetEntityMapConfig config = {capacity, 1u};
    BreakNetEntityMap *map = NULL;
    return break_net_entity_map_create(&config, &map) ? map : NULL;
}

static BreakWorldDeltaWireIdentityRecord wire_identity(
    BreakWorldDeltaWireIdentityKind kind, u64 id, Entity entity) {
    BreakWorldDeltaWireIdentityRecord record;
    memset(&record, 0, sizeof(record));
    record.kind = kind;
    record.identity = id;
    record.entity = entity;
    return record;
}

static void prepare_v2_message(BreakWorldDeltaWire *message,
                               BreakWorldDeltaWireIdentityRecord *identities, u32 count,
                               const BreakNetEntityMap *expected) {
    message->version = BREAK_WORLD_DELTA_WIRE_VERSION_V2;
    message->identity_records = identities;
    message->identity_record_count = count;
    message->identity_hash = break_net_entity_map_binding_hash(expected);
}

static void check_joint_apply_rejection(Fixture *fixture, BreakWorldDeltaWire *message,
                                        BreakNetEntityMap *live,
                                        BreakWorldDeltaWireResult expected) {
    BreakWorldSnapshot *target = (BreakWorldSnapshot *)(uintptr_t)1u;
    BreakWorldSnapshot *after;
    BreakNetEntityMapStats before, after_stats;
    u64 before_hash = break_net_entity_map_binding_hash(live);
    ASSERT_EQ(break_net_entity_map_stats(live, &before), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_world_delta_wire_apply_identity(message, fixture->base_world, fixture->base,
                                                    fixture->schemas, TEST_LEVEL, live, 7u,
                                                    &target),
              expected);
    ASSERT_TRUE(target == NULL);
    after = break_world_snapshot_build(fixture->base_world, fixture->schemas,
                                       break_world_snapshot_tick(fixture->base));
    ASSERT_NOT_NULL(after);
    ASSERT_EQ(break_world_snapshot_id(after), break_world_snapshot_id(fixture->base));
    break_world_snapshot_release(after);
    ASSERT_EQ(break_net_entity_map_stats(live, &after_stats), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(after_stats.bound, before.bound);
    ASSERT_EQ(after_stats.next_id, before.next_id);
    ASSERT_EQ(after_stats.conflicts, before.conflicts);
    ASSERT_EQ(after_stats.overloads, before.overloads);
    ASSERT_EQ(break_net_entity_map_binding_hash(live), before_hash);
}

TEST(world_delta_wire_v2_full_commits_world_and_replaces_identity_map) {
    Fixture fixture;
    BreakNetEntityMap *live;
    BreakNetEntityMap *expected;
    BreakWorldDeltaWireIdentityRecord binds[1];
    BreakWorldDeltaWire message;
    BreakWorldSnapshot *target = NULL;
    Entity target_entity;
    Entity bound = ENTITY_NULL;
    u32 world_key = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(4u);
    expected = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_NOT_NULL(expected);
    target_entity = break_world_snapshot_entity_at(fixture.target, 0u);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(expected, 900u, 7u, target_entity),
              BREAK_NET_ENTITY_OK);
    binds[0] = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 900u, target_entity);
    message = fixture.full_message;
    prepare_v2_message(&message, binds, 1u, expected);
    ASSERT_EQ(break_world_delta_wire_apply_identity(&message, fixture.base_world, NULL,
                                                    fixture.schemas, TEST_LEVEL, live, 7u,
                                                    &target),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_NOT_NULL(target);
    ASSERT_EQ(break_world_snapshot_id(target), break_world_snapshot_id(fixture.target));
    ASSERT_EQ(break_net_entity_map_entity(live, 900u, &world_key, &bound),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(world_key, 7u);
    ASSERT_EQ(bound.index, target_entity.index);
    ASSERT_EQ(bound.generation, target_entity.generation);
    ASSERT_EQ(break_net_entity_map_entity(live, 100u, &world_key, &bound),
              BREAK_NET_ENTITY_NOT_FOUND);
    break_world_snapshot_release(target);
    break_net_entity_map_destroy(expected);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_v2_delta_applies_bind_unbind_rebind_and_swap) {
    Fixture fixture;
    BreakNetEntityMap *live;
    BreakNetEntityMap *expected;
    BreakWorldDeltaWireIdentityRecord identities[4];
    BreakWorldDeltaWire message;
    BreakWorldSnapshot *target = NULL;
    Entity entities[3];
    Entity bound = ENTITY_NULL;
    u32 world_key = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    for (usize i = 0u; i < 3u; ++i) {
        entities[i] = break_world_snapshot_entity_at(fixture.base, i);
    }
    live = wire_map(4u);
    expected = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_NOT_NULL(expected);
    ASSERT_EQ(break_net_entity_map_adopt(live, 100u, 7u, entities[0]), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(live, 200u, 7u, entities[1]), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(live, 300u, 7u, entities[2]), BREAK_NET_ENTITY_OK);
    entities[0] = break_world_snapshot_entity_at(fixture.target, 0u);
    entities[1] = break_world_snapshot_entity_at(fixture.target, 1u);
    entities[2] = break_world_snapshot_entity_at(fixture.target, 2u);
    ASSERT_EQ(break_net_entity_map_adopt(expected, 100u, 7u, entities[1]),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(expected, 300u, 7u, entities[2]),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(expected, 400u, 7u, entities[0]),
              BREAK_NET_ENTITY_OK);
    identities[0] = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 100u, entities[1]);
    identities[1] = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND, 200u,
                                  break_world_snapshot_entity_at(fixture.base, 1u));
    identities[2] = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 300u, entities[2]);
    identities[3] = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 400u, entities[0]);
    message = fixture.delta_message;
    prepare_v2_message(&message, identities, 4u, expected);
    ASSERT_EQ(break_world_delta_wire_apply_identity(&message, fixture.base_world, fixture.base,
                                                    fixture.schemas, TEST_LEVEL, live, 7u,
                                                    &target),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_world_snapshot_id(target), break_world_snapshot_id(fixture.target));
    ASSERT_EQ(break_net_entity_map_entity(live, 100u, &world_key, &bound),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(bound.index, entities[1].index);
    ASSERT_EQ(break_net_entity_map_entity(live, 200u, &world_key, &bound),
              BREAK_NET_ENTITY_NOT_FOUND);
    ASSERT_EQ(break_net_entity_map_entity(live, 300u, &world_key, &bound),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(bound.generation, entities[2].generation);
    ASSERT_EQ(break_net_entity_map_entity(live, 400u, &world_key, &bound),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(bound.index, entities[0].index);
    break_world_snapshot_release(target);
    break_net_entity_map_destroy(expected);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_v2_delta_swaps_identities_independent_of_record_order) {
    Fixture fixture;
    BreakNetEntityMap *live;
    BreakNetEntityMap *expected;
    BreakWorldDeltaWireIdentityRecord identities[2];
    BreakWorldDeltaWire message;
    BreakWorldSnapshot *target = NULL;
    Entity first = ENTITY_NULL;
    Entity second = ENTITY_NULL;
    Entity bound = ENTITY_NULL;
    u32 world_key = 0u;
    ASSERT_TRUE(fixture_init(&fixture));
    first = break_world_snapshot_entity_at(fixture.base, 0u);
    second = break_world_snapshot_entity_at(fixture.base, 1u);
    live = wire_map(2u);
    expected = wire_map(2u);
    ASSERT_NOT_NULL(live);
    ASSERT_NOT_NULL(expected);
    ASSERT_EQ(break_net_entity_map_adopt(live, 100u, 7u, first), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(live, 200u, 7u, second), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(expected, 100u, 7u, second), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(expected, 200u, 7u, first), BREAK_NET_ENTITY_OK);
    identities[0] = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 100u, second);
    identities[1] = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 200u, first);
    message = fixture.delta_message;
    prepare_v2_message(&message, identities, 2u, expected);
    ASSERT_EQ(break_world_delta_wire_apply_identity(&message, fixture.base_world, fixture.base,
                                                    fixture.schemas, TEST_LEVEL, live, 7u,
                                                    &target),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_net_entity_map_entity(live, 100u, &world_key, &bound),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(bound.index, second.index);
    ASSERT_EQ(break_net_entity_map_entity(live, 200u, &world_key, &bound),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(bound.index, first.index);
    break_world_snapshot_release(target);
    break_net_entity_map_destroy(expected);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_v2_delta_without_changes_hashes_unchanged_bindings) {
    Fixture fixture;
    BreakNetEntityMap *live;
    BreakNetEntityMap *expected;
    BreakWorldDeltaWire message;
    BreakWorldSnapshot *target = NULL;
    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(2u);
    expected = wire_map(2u);
    ASSERT_NOT_NULL(live);
    ASSERT_NOT_NULL(expected);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 200u, 7u, break_world_snapshot_entity_at(fixture.base, 1u)),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(
                  expected, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(
                  expected, 200u, 7u, break_world_snapshot_entity_at(fixture.base, 1u)),
              BREAK_NET_ENTITY_OK);
    message = fixture.delta_message;
    prepare_v2_message(&message, NULL, 0u, expected);
    ASSERT_EQ(break_world_delta_wire_apply_identity(&message, fixture.base_world, fixture.base,
                                                    fixture.schemas, TEST_LEVEL, live, 7u,
                                                    &target),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(break_world_snapshot_id(target), break_world_snapshot_id(fixture.target));
    ASSERT_EQ(break_net_entity_map_binding_hash(live),
              break_net_entity_map_binding_hash(expected));
    break_world_snapshot_release(target);
    break_net_entity_map_destroy(expected);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_v2_full_hash_mismatch_rolls_back_world_and_map) {
    Fixture fixture;
    BreakNetEntityMap *live;
    BreakNetEntityMap *expected;
    BreakWorldDeltaWireIdentityRecord bind;
    BreakWorldDeltaWire message;
    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(4u);
    expected = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_NOT_NULL(expected);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(
                  expected, 900u, 7u, break_world_snapshot_entity_at(fixture.target, 0u)),
              BREAK_NET_ENTITY_OK);
    bind = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 900u,
                         break_world_snapshot_entity_at(fixture.target, 0u));
    message = fixture.full_message;
    prepare_v2_message(&message, &bind, 1u, expected);
    message.identity_hash ^= 1u;
    check_joint_apply_rejection(&fixture, &message, live,
                                BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);
    break_net_entity_map_destroy(expected);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_v2_rejects_bad_unbind_missing_entity_destroy_and_capacity) {
    Fixture fixture;
    BreakNetEntityMap *live;
    BreakNetEntityMap *expected;
    BreakWorldDeltaWireIdentityRecord identity;
    BreakWorldDeltaWire message;

    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    identity = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND, 100u,
                             break_world_snapshot_entity_at(fixture.base, 1u));
    message = fixture.delta_message;
    message.version = BREAK_WORLD_DELTA_WIRE_VERSION_V2;
    message.identity_records = &identity;
    message.identity_record_count = 1u;
    message.identity_hash = 1u;
    check_joint_apply_rejection(&fixture, &message, live,
                                BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);

    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(4u);
    expected = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_NOT_NULL(expected);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(
                  expected, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(expected, 900u, 7u, (Entity){99u, 1u}),
              BREAK_NET_ENTITY_OK);
    identity = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 900u, (Entity){99u, 1u});
    message = fixture.delta_message;
    prepare_v2_message(&message, &identity, 1u, expected);
    check_joint_apply_rejection(&fixture, &message, live,
                                BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);
    break_net_entity_map_destroy(expected);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);

    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(2u);
    expected = wire_map(2u);
    ASSERT_NOT_NULL(live);
    ASSERT_NOT_NULL(expected);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 300u, 7u, break_world_snapshot_entity_at(fixture.base, 2u)),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(
                  expected, 300u, 7u, break_world_snapshot_entity_at(fixture.base, 2u)),
              BREAK_NET_ENTITY_OK);
    message = fixture.delta_message;
    prepare_v2_message(&message, NULL, 0u, expected);
    check_joint_apply_rejection(&fixture, &message, live,
                                BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);
    break_net_entity_map_destroy(expected);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);

    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(1u);
    expected = wire_map(2u);
    ASSERT_NOT_NULL(live);
    ASSERT_NOT_NULL(expected);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(
                  expected, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(
                  expected, 900u, 7u, break_world_snapshot_entity_at(fixture.target, 1u)),
              BREAK_NET_ENTITY_OK);
    identity = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 900u,
                             break_world_snapshot_entity_at(fixture.target, 1u));
    message = fixture.delta_message;
    prepare_v2_message(&message, &identity, 1u, expected);
    check_joint_apply_rejection(&fixture, &message, live,
                                BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);
    break_net_entity_map_destroy(expected);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_v2_world_commit_fault_discards_identity_candidate) {
    Fixture fixture;
    BreakNetEntityMap *live;
    BreakNetEntityMap *expected;
    BreakWorldDeltaWireIdentityRecord bind;
    BreakWorldDeltaWire message;
    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(4u);
    expected = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_NOT_NULL(expected);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_adopt(
                  expected, 900u, 7u, break_world_snapshot_entity_at(fixture.target, 0u)),
              BREAK_NET_ENTITY_OK);
    bind = wire_identity(BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND, 900u,
                         break_world_snapshot_entity_at(fixture.target, 0u));
    message = fixture.full_message;
    prepare_v2_message(&message, &bind, 1u, expected);
    break_world_delta_wire_test_fail_after_mutation(2u);
    check_joint_apply_rejection(&fixture, &message, live,
                                BREAK_WORLD_DELTA_WIRE_APPLY_FAILED);
    break_world_delta_wire_test_fail_after_mutation(0u);
    break_net_entity_map_destroy(expected);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_v2_apply_rejects_invalid_message_before_mutation) {
    Fixture fixture;
    BreakNetEntityMap *live;
    BreakWorldDeltaWire message;
    BreakWorldDeltaWireIdentityRecord records[2];

    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    message = fixture.full_message;
    message.version = BREAK_WORLD_DELTA_WIRE_VERSION_V2;
    message.identity_hash = break_net_entity_map_binding_hash(live);
    message.identity_record_count = 1u;
    message.identity_records = records;
    memset(records, 0, sizeof(records));
    records[0].kind = (BreakWorldDeltaWireIdentityKind)99;
    records[0].identity = 100u;
    records[0].entity = break_world_snapshot_entity_at(fixture.base, 0u);
    check_joint_apply_rejection(&fixture, &message, live, BREAK_WORLD_DELTA_WIRE_INVALID);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);

    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    message = fixture.full_message;
    message.version = BREAK_WORLD_DELTA_WIRE_VERSION_V2;
    message.identity_record_count = 1u;
    message.identity_records = records;
    records[0].kind = BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND;
    records[0].identity = 100u;
    records[0].entity = break_world_snapshot_entity_at(fixture.base, 0u);
    message.identity_hash = 1u;
    check_joint_apply_rejection(&fixture, &message, live, BREAK_WORLD_DELTA_WIRE_INVALID);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);

    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    message = fixture.full_message;
    message.version = BREAK_WORLD_DELTA_WIRE_VERSION_V2;
    message.identity_hash = 0u;
    message.identity_record_count = 1u;
    message.identity_records = records;
    records[0].kind = BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND;
    check_joint_apply_rejection(&fixture, &message, live, BREAK_WORLD_DELTA_WIRE_INVALID);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);

    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    message = fixture.full_message;
    message.version = BREAK_WORLD_DELTA_WIRE_VERSION_V2;
    message.identity_hash = 1u;
    message.identity_record_count = 2u;
    message.identity_records = records;
    records[0].kind = BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND;
    records[0].identity = 100u;
    records[0].entity = break_world_snapshot_entity_at(fixture.base, 0u);
    records[1] = records[0];
    records[1].entity = break_world_snapshot_entity_at(fixture.base, 1u);
    check_joint_apply_rejection(&fixture, &message, live, BREAK_WORLD_DELTA_WIRE_INVALID);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_v2_apply_rejects_null_identity_records) {
    Fixture fixture;
    BreakNetEntityMap *live;
    BreakWorldDeltaWire message;
    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    message = fixture.full_message;
    message.version = BREAK_WORLD_DELTA_WIRE_VERSION_V2;
    message.identity_hash = 1u;
    message.identity_record_count = 1u;
    message.identity_records = NULL;
    check_joint_apply_rejection(&fixture, &message, live, BREAK_WORLD_DELTA_WIRE_INVALID);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_v2_apply_rejects_over_limit_identity_count) {
    Fixture fixture;
    BreakNetEntityMap *live;
    BreakWorldDeltaWire message;
    BreakWorldDeltaWireIdentityRecord record;
    ASSERT_TRUE(fixture_init(&fixture));
    live = wire_map(4u);
    ASSERT_NOT_NULL(live);
    ASSERT_EQ(break_net_entity_map_adopt(
                  live, 100u, 7u, break_world_snapshot_entity_at(fixture.base, 0u)),
              BREAK_NET_ENTITY_OK);
    message = fixture.full_message;
    message.version = BREAK_WORLD_DELTA_WIRE_VERSION_V2;
    message.identity_hash = 1u;
    message.identity_record_count = BREAK_WORLD_DELTA_WIRE_MAX_IDENTITY_RECORD_COUNT + 1u;
    message.identity_records = &record;
    memset(&record, 0, sizeof(record));
    record.kind = BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND;
    record.identity = 100u;
    record.entity = break_world_snapshot_entity_at(fixture.base, 0u);
    check_joint_apply_rejection(&fixture, &message, live, BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
    break_net_entity_map_destroy(live);
    fixture_destroy(&fixture);
}

TEST(world_delta_wire_v2_max_identities_have_bounded_validation_work) {
    const u32 count = BREAK_WORLD_DELTA_WIRE_MAX_IDENTITY_RECORD_COUNT;
    const u32 max_index = (u32)ECS_MAX_ENTITIES - 1u;
    BreakWorldDeltaWire message = golden_v2_message();
    BreakWorldDeltaWire decoded;
    BreakWorldDeltaWireIdentityRecord *records =
        (BreakWorldDeltaWireIdentityRecord *)calloc(count, sizeof(*records));
    u8 *wire = NULL;
    usize size = 0u;
    ASSERT_NOT_NULL(records);
    message.record_count = 0u;
    message.records = NULL;
    message.identity_record_count = count;
    message.identity_records = records;
    for (u32 i = 0u; i < count; ++i) {
        records[i].kind = BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND;
        records[i].identity = (u64)i + 1u;
        records[i].entity.index = i % max_index + 1u;
        records[i].entity.generation = i / max_index + 1u;
    }
    break_world_delta_wire_test_reset_identity_comparisons();
    ASSERT_EQ(break_world_delta_wire_encoded_size(&message, &size),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(size, BREAK_WORLD_DELTA_WIRE_HEADER_SIZE_V2 +
                       count * BREAK_WORLD_DELTA_WIRE_IDENTITY_RECORD_SIZE);
    ASSERT_TRUE(break_world_delta_wire_test_identity_comparisons() > 0u);
    ASSERT_TRUE(break_world_delta_wire_test_identity_comparisons() <= (u64)count * 64u);
    ASSERT_TRUE(encode_alloc(&message, &wire, &size));
    break_world_delta_wire_test_reset_identity_comparisons();
    ASSERT_EQ(break_world_delta_wire_decode(wire, size, &decoded),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(decoded.identity_record_count, count);
    ASSERT_TRUE(break_world_delta_wire_test_identity_comparisons() > 0u);
    ASSERT_TRUE(break_world_delta_wire_test_identity_comparisons() <= (u64)count * 64u);
    ASSERT_TRUE(memcmp(message.identity_records, decoded.identity_records,
                       count * sizeof(*records)) == 0);
    break_world_delta_wire_clear(&decoded);
    const usize encoded_size = size;
    break_world_delta_wire_test_fail_identity_aux_allocation(true);
    ASSERT_EQ(break_world_delta_wire_encoded_size(&message, &size),
              BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
    ASSERT_EQ(size, 0u);
    memset(&decoded, 0xa5, sizeof(decoded));
    ASSERT_EQ(break_world_delta_wire_decode(wire, encoded_size, &decoded),
              BREAK_WORLD_DELTA_WIRE_OVER_LIMIT);
    ASSERT_TRUE(message_is_zero(&decoded));
    break_world_delta_wire_test_fail_identity_aux_allocation(false);
    free(wire);
    records[count - 1u].identity = records[0].identity;
    ASSERT_EQ(break_world_delta_wire_encoded_size(&message, &size),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    records[count - 1u].identity = (u64)count + 1u;
    records[count - 1u].entity = records[0].entity;
    ASSERT_EQ(break_world_delta_wire_encoded_size(&message, &size),
              BREAK_WORLD_DELTA_WIRE_INVALID);
    free(records);
}

TEST_MAIN_BEGIN()
    RUN_TEST(world_delta_wire_golden_full_layout_and_round_trip);
    RUN_TEST(world_delta_wire_unaligned_decode_borrows_input);
    RUN_TEST(world_delta_wire_full_rebuilds_snapshot_from_empty_base);
    RUN_TEST(world_delta_wire_delta_round_trip_rebuilds_all_record_kinds);
    RUN_TEST(world_delta_wire_decode_rejects_magic_version_and_kind);
    RUN_TEST(world_delta_wire_decode_rejects_every_truncation_and_trailing_bytes);
    RUN_TEST(world_delta_wire_decode_enforces_count_and_byte_limits);
    RUN_TEST(world_delta_wire_decode_rejects_invalid_record_shapes);
    RUN_TEST(world_delta_wire_full_requires_zero_base_and_ordered_ticks);
    RUN_TEST(world_delta_wire_encode_validation_clears_size_and_preserves_output);
    RUN_TEST(world_delta_wire_rebuild_rejects_target_hash_and_payload_tampering);
    RUN_TEST(world_delta_wire_rebuild_rejects_base_schema_level_and_tick_mismatches);
    RUN_TEST(world_delta_wire_rebuild_rejects_invalid_application_without_mutation);
    RUN_TEST(world_delta_wire_clear_and_null_rebuild_arguments_are_safe);
    RUN_TEST(world_delta_wire_full_rebuilds_sparse_entity_indices);
    RUN_TEST(world_delta_wire_rejects_negative_record_kind);
    RUN_TEST(world_delta_wire_rejects_remove_record_with_payload);
    RUN_TEST(world_delta_wire_full_rebuilds_shuffled_create_order);
    RUN_TEST(world_delta_wire_full_rejects_over_capacity_creates_before_sorting);
    RUN_TEST(world_delta_wire_multi_entity_component_full_delta_are_canonical);
    RUN_TEST(world_delta_wire_wide_u64_fields_survive_repeated_round_trips);
    RUN_TEST(world_delta_wire_empty_record_full_message_rebuilds_empty_snapshot);
    RUN_TEST(world_delta_wire_maximum_size_record_round_trips_exactly);
    RUN_TEST(world_delta_wire_filtered_view_leave_and_reenter_rebuilds_as_deltas);
    RUN_TEST(world_delta_wire_rejects_create_of_live_or_generation_zero_index);
    RUN_TEST(world_delta_wire_rejects_create_of_handle_destroyed_in_same_packet);
    RUN_TEST(world_delta_wire_rejects_duplicate_create_in_one_packet);
    RUN_TEST(world_delta_wire_full_of_a_snapshot_rebuilds_it);
    RUN_TEST(world_delta_wire_v2_golden_full_layout_and_round_trip);
    RUN_TEST(world_delta_wire_v2_delta_unbind_and_unaligned_decode);
    RUN_TEST(world_delta_wire_v2_rejects_every_truncation_trailing_bytes_and_limits);
    RUN_TEST(world_delta_wire_v2_rejects_invalid_identity_shapes);
    RUN_TEST(world_delta_wire_v1_rejects_identity_fields_and_unknown_versions);
    RUN_TEST(world_delta_wire_v1_rebuild_rejects_v2_without_world_mutation);
    RUN_TEST(world_delta_wire_v2_full_commits_world_and_replaces_identity_map);
    RUN_TEST(world_delta_wire_v2_delta_applies_bind_unbind_rebind_and_swap);
    RUN_TEST(world_delta_wire_v2_delta_swaps_identities_independent_of_record_order);
    RUN_TEST(world_delta_wire_v2_delta_without_changes_hashes_unchanged_bindings);
    RUN_TEST(world_delta_wire_v2_full_hash_mismatch_rolls_back_world_and_map);
    RUN_TEST(world_delta_wire_v2_rejects_bad_unbind_missing_entity_destroy_and_capacity);
    RUN_TEST(world_delta_wire_v2_world_commit_fault_discards_identity_candidate);
    RUN_TEST(world_delta_wire_v2_apply_rejects_invalid_message_before_mutation);
    RUN_TEST(world_delta_wire_v2_apply_rejects_null_identity_records);
    RUN_TEST(world_delta_wire_v2_apply_rejects_over_limit_identity_count);
    RUN_TEST(world_delta_wire_v2_max_identities_have_bounded_validation_work);
TEST_MAIN_END()
