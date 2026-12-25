#include <ecs/world_delta_wire.h>
#include <ecs/ecs_internal.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifdef BREAK_WORLD_DELTA_TESTING
static usize wire_test_fail_after_mutation;

void break_world_delta_wire_test_fail_after_mutation(usize mutation_count) {
    wire_test_fail_after_mutation = mutation_count;
}

static bool wire_test_mutation_fault(void) {
    if (wire_test_fail_after_mutation == 0u) return false;
    --wire_test_fail_after_mutation;
    return wire_test_fail_after_mutation == 0u;
}

static u64 wire_test_identity_comparisons;

void break_world_delta_wire_test_reset_identity_comparisons(void) {
    wire_test_identity_comparisons = 0u;
}

u64 break_world_delta_wire_test_identity_comparisons(void) {
    return wire_test_identity_comparisons;
}

static bool wire_test_fail_identity_aux_allocation;

void break_world_delta_wire_test_fail_identity_aux_allocation(bool enable) {
    wire_test_fail_identity_aux_allocation = enable;
}
#endif

static void put16(u8 *p, u16 value) {
    p[0] = (u8)value;
    p[1] = (u8)(value >> 8u);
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

static u16 get16(const u8 *p) {
    return (u16)p[0] | ((u16)p[1] << 8u);
}

static u32 get32(const u8 *p) {
    return (u32)p[0] | ((u32)p[1] << 8u) |
           ((u32)p[2] << 16u) | ((u32)p[3] << 24u);
}

static u64 get64(const u8 *p) {
    return (u64)get32(p) | ((u64)get32(p + 4u) << 32u);
}

static u64 entity_handle(Entity entity) {
    return (u64)entity.index | ((u64)entity.generation << 32u);
}

static Entity handle_entity(u64 handle) {
    Entity entity = {(u32)handle, (u32)(handle >> 32u)};
    return entity;
}

static u16 wire_version(const BreakWorldDeltaWire *message) {
    if (!message) return 0u;
    if (message->version == 0u || message->version == BREAK_WORLD_DELTA_WIRE_VERSION) {
        return BREAK_WORLD_DELTA_WIRE_VERSION;
    }
    if (message->version == BREAK_WORLD_DELTA_WIRE_VERSION_V2) {
        return BREAK_WORLD_DELTA_WIRE_VERSION_V2;
    }
    return 0u;
}

static usize wire_header_size(u16 version) {
    return version == BREAK_WORLD_DELTA_WIRE_VERSION_V2
               ? BREAK_WORLD_DELTA_WIRE_HEADER_SIZE_V2
               : BREAK_WORLD_DELTA_WIRE_HEADER_SIZE;
}

static BreakWorldDeltaWireResult validate_identity_record(
    const BreakWorldDeltaWire *message, u32 index) {
    const BreakWorldDeltaWireIdentityRecord *current = &message->identity_records[index];
    if ((current->kind != BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND &&
         current->kind != BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND) ||
        current->identity == 0u || current->entity.index == 0u ||
        !entity_valid(current->entity)) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    if (message->kind == BREAK_WORLD_DELTA_WIRE_FULL &&
        current->kind != BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    return BREAK_WORLD_DELTA_WIRE_OK;
}

typedef struct {
    u64 key;
    u32 index;
} WireIdentityKey;

static int compare_identity_keys(const void *left, const void *right) {
    const WireIdentityKey *a = (const WireIdentityKey *)left;
    const WireIdentityKey *b = (const WireIdentityKey *)right;
#ifdef BREAK_WORLD_DELTA_TESTING
    ++wire_test_identity_comparisons;
#endif
    if (a->key < b->key) return -1;
    if (a->key > b->key) return 1;
    if (a->index < b->index) return -1;
    if (a->index > b->index) return 1;
    return 0;
}

static bool duplicate_identity_records(const BreakWorldDeltaWireIdentityRecord *current,
                                       const BreakWorldDeltaWireIdentityRecord *other) {
    return other->identity == current->identity ||
           (current->kind == BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND &&
            other->kind == BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND &&
            other->entity.index == current->entity.index &&
            other->entity.generation == current->entity.generation);
}

static BreakWorldDeltaWireResult validate_identity_uniqueness(
    const BreakWorldDeltaWire *message) {
    const u32 count = message->identity_record_count;
    if (count <= 32u) {
        for (u32 i = 0u; i < count; ++i) {
            for (u32 earlier = 0u; earlier < i; ++earlier) {
#ifdef BREAK_WORLD_DELTA_TESTING
                ++wire_test_identity_comparisons;
#endif
                if (duplicate_identity_records(&message->identity_records[i],
                                               &message->identity_records[earlier])) {
                    return BREAK_WORLD_DELTA_WIRE_INVALID;
                }
            }
        }
        return BREAK_WORLD_DELTA_WIRE_OK;
    }
#ifdef BREAK_WORLD_DELTA_TESTING
    if (wire_test_fail_identity_aux_allocation) return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
#endif
    WireIdentityKey *keys = (WireIdentityKey *)malloc((usize)count * sizeof(*keys));
    if (!keys) return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
    for (u32 i = 0u; i < count; ++i) {
        keys[i].key = message->identity_records[i].identity;
        keys[i].index = i;
    }
    qsort(keys, count, sizeof(*keys), compare_identity_keys);
    for (u32 i = 1u; i < count; ++i) {
        if (keys[i - 1u].key == keys[i].key) {
            free(keys);
            return BREAK_WORLD_DELTA_WIRE_INVALID;
        }
    }
    u32 bind_count = 0u;
    for (u32 i = 0u; i < count; ++i) {
        if (message->identity_records[i].kind != BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND) continue;
        keys[bind_count].key = entity_handle(message->identity_records[i].entity);
        keys[bind_count].index = i;
        ++bind_count;
    }
    qsort(keys, bind_count, sizeof(*keys), compare_identity_keys);
    for (u32 i = 1u; i < bind_count; ++i) {
        if (keys[i - 1u].key == keys[i].key) {
            free(keys);
            return BREAK_WORLD_DELTA_WIRE_INVALID;
        }
    }
    free(keys);
    return BREAK_WORLD_DELTA_WIRE_OK;
}

static BreakWorldDeltaWireResult validate_identity_header(
    const BreakWorldDeltaWire *message, u16 version) {
    if (version == BREAK_WORLD_DELTA_WIRE_VERSION) {
        return message->identity_hash == 0u && message->identity_record_count == 0u &&
                       message->identity_records == NULL
                   ? BREAK_WORLD_DELTA_WIRE_OK
                   : BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    if (message->identity_record_count > BREAK_WORLD_DELTA_WIRE_MAX_IDENTITY_RECORD_COUNT) {
        return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
    }
    if (message->identity_hash == 0u) return BREAK_WORLD_DELTA_WIRE_INVALID;
    return BREAK_WORLD_DELTA_WIRE_OK;
}

static BreakWorldDeltaWireResult validate_header(const BreakWorldDeltaWire *message) {
    if (!message) return BREAK_WORLD_DELTA_WIRE_INVALID;
    if (message->kind != BREAK_WORLD_DELTA_WIRE_FULL &&
        message->kind != BREAK_WORLD_DELTA_WIRE_DELTA) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    if (message->target_tick <= message->base_tick) return BREAK_WORLD_DELTA_WIRE_INVALID;
    if (message->kind == BREAK_WORLD_DELTA_WIRE_FULL) {
        if (message->base_snapshot_id != 0u || message->base_tick != 0u) {
            return BREAK_WORLD_DELTA_WIRE_INVALID;
        }
    } else if (message->base_snapshot_id == 0u) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    if (message->record_count > BREAK_WORLD_DELTA_WIRE_MAX_RECORD_COUNT) {
        return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
    }
    return BREAK_WORLD_DELTA_WIRE_OK;
}

static BreakWorldDeltaWireResult validate_record(const BreakWorldDeltaWire *message,
                                                  const BreakWorldDeltaRecord *record) {
    if (!record || entity_handle(record->entity) == 0u) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    switch (record->kind) {
    case BREAK_DELTA_ENTITY_CREATE:
    case BREAK_DELTA_ENTITY_DESTROY:
    case BREAK_DELTA_COMPONENT_ADD:
    case BREAK_DELTA_COMPONENT_REMOVE:
    case BREAK_DELTA_COMPONENT_UPDATE:
        break;
    default:
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    if (message->kind == BREAK_WORLD_DELTA_WIRE_FULL &&
        record->kind != BREAK_DELTA_ENTITY_CREATE &&
        record->kind != BREAK_DELTA_COMPONENT_ADD) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    if (record->kind == BREAK_DELTA_ENTITY_CREATE ||
        record->kind == BREAK_DELTA_ENTITY_DESTROY) {
        if (record->component != 0u || record->size != 0u) {
            return BREAK_WORLD_DELTA_WIRE_INVALID;
        }
        return BREAK_WORLD_DELTA_WIRE_OK;
    }
    if (record->component == 0u) return BREAK_WORLD_DELTA_WIRE_INVALID;
    if (record->kind == BREAK_DELTA_COMPONENT_REMOVE) {
        return record->size == 0u ? BREAK_WORLD_DELTA_WIRE_OK : BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    if (record->size == 0u || !record->bytes) return BREAK_WORLD_DELTA_WIRE_INVALID;
    return BREAK_WORLD_DELTA_WIRE_OK;
}

static BreakWorldDeltaWireResult validate_message(const BreakWorldDeltaWire *message,
                                                   usize *out_size) {
    u16 version = wire_version(message);
    BreakWorldDeltaWireResult result;
    usize total;
    if (version == 0u) return BREAK_WORLD_DELTA_WIRE_INVALID;
    result = validate_identity_header(message, version);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
    if (version == BREAK_WORLD_DELTA_WIRE_VERSION_V2 &&
        (message->identity_record_count == 0u) != (message->identity_records == NULL)) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    result = validate_header(message);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
    total = wire_header_size(version);
    if (message->record_count != 0u && !message->records) return BREAK_WORLD_DELTA_WIRE_INVALID;
    for (u32 i = 0u; i < message->record_count; ++i) {
        const BreakWorldDeltaRecord *record = &message->records[i];
        result = validate_record(message, record);
        if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
        if (total > (usize)BREAK_WORLD_DELTA_WIRE_MAX_BYTES -
                        BREAK_WORLD_DELTA_WIRE_RECORD_HEADER_SIZE) {
            return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
        }
        total += BREAK_WORLD_DELTA_WIRE_RECORD_HEADER_SIZE;
        if (record->size > (usize)BREAK_WORLD_DELTA_WIRE_MAX_BYTES - total) {
            return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
        }
        total += record->size;
    }
    if (version == BREAK_WORLD_DELTA_WIRE_VERSION_V2) {
        for (u32 i = 0u; i < message->identity_record_count; ++i) {
            result = validate_identity_record(message, i);
            if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
            if (total > (usize)BREAK_WORLD_DELTA_WIRE_MAX_BYTES -
                            BREAK_WORLD_DELTA_WIRE_IDENTITY_RECORD_SIZE) {
                return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
            }
            total += BREAK_WORLD_DELTA_WIRE_IDENTITY_RECORD_SIZE;
        }
        result = validate_identity_uniqueness(message);
        if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
    }
    if (out_size) *out_size = total;
    return BREAK_WORLD_DELTA_WIRE_OK;
}

BreakWorldDeltaWireResult break_world_delta_wire_encoded_size(
    const BreakWorldDeltaWire *message, usize *out_size) {
    usize size = 0u;
    BreakWorldDeltaWireResult result;
    if (out_size) *out_size = 0u;
    if (!out_size) return BREAK_WORLD_DELTA_WIRE_INVALID;
    result = validate_message(message, &size);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
    *out_size = size;
    return BREAK_WORLD_DELTA_WIRE_OK;
}

BreakWorldDeltaWireResult break_world_delta_wire_encode(
    const BreakWorldDeltaWire *message, u8 *out, usize capacity, usize *out_size) {
    usize size = 0u;
    usize offset;
    u16 version;
    BreakWorldDeltaWireResult result;
    if (out_size) *out_size = 0u;
    if (!out || !out_size) return BREAK_WORLD_DELTA_WIRE_INVALID;
    result = validate_message(message, &size);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
    if (capacity < size) return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
    version = wire_version(message);
    offset = wire_header_size(version);

    memcpy(out, "BRWD", 4u);
    put16(out + 4u, version);
    put16(out + 6u, (u16)message->kind);
    put64(out + 8u, message->schema_hash);
    put64(out + 16u, message->level_generation);
    put64(out + 24u, message->base_snapshot_id);
    put64(out + 32u, message->target_snapshot_id);
    put64(out + 40u, message->base_tick);
    put64(out + 48u, message->target_tick);
    put32(out + 56u, message->record_count);
    if (version == BREAK_WORLD_DELTA_WIRE_VERSION_V2) {
        put64(out + 60u, message->identity_hash);
        put32(out + 68u, message->identity_record_count);
    }
    for (u32 i = 0u; i < message->record_count; ++i) {
        const BreakWorldDeltaRecord *record = &message->records[i];
        out[offset] = (u8)record->kind;
        put64(out + offset + 1u, entity_handle(record->entity));
        put32(out + offset + 9u, record->component);
        put32(out + offset + 13u, (u32)record->size);
        offset += BREAK_WORLD_DELTA_WIRE_RECORD_HEADER_SIZE;
        if (record->size != 0u) {
            memcpy(out + offset, record->bytes, record->size);
            offset += record->size;
        }
    }
    if (version == BREAK_WORLD_DELTA_WIRE_VERSION_V2) {
        for (u32 i = 0u; i < message->identity_record_count; ++i) {
            const BreakWorldDeltaWireIdentityRecord *record = &message->identity_records[i];
            out[offset] = (u8)record->kind;
            put64(out + offset + 1u, record->identity);
            put32(out + offset + 9u, record->entity.index);
            put32(out + offset + 13u, record->entity.generation);
            offset += BREAK_WORLD_DELTA_WIRE_IDENTITY_RECORD_SIZE;
        }
    }
    *out_size = size;
    return BREAK_WORLD_DELTA_WIRE_OK;
}

BreakWorldDeltaWireResult break_world_delta_wire_decode(
    const void *data, usize size, BreakWorldDeltaWire *out_message) {
    const u8 *bytes = (const u8 *)data;
    BreakWorldDeltaWire decoded;
    BreakWorldDeltaWireResult result = BREAK_WORLD_DELTA_WIRE_INVALID;
    usize offset;
    usize header_size;
    u16 version;
    if (out_message) memset(out_message, 0, sizeof(*out_message));
    if (!data || !out_message) return BREAK_WORLD_DELTA_WIRE_INVALID;
    if (size > BREAK_WORLD_DELTA_WIRE_MAX_BYTES) return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
    if (size < BREAK_WORLD_DELTA_WIRE_HEADER_SIZE) return BREAK_WORLD_DELTA_WIRE_INVALID;
    if (memcmp(bytes, "BRWD", 4u) != 0) return BREAK_WORLD_DELTA_WIRE_INVALID;
    version = get16(bytes + 4u);
    if (version != BREAK_WORLD_DELTA_WIRE_VERSION &&
        version != BREAK_WORLD_DELTA_WIRE_VERSION_V2) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    header_size = wire_header_size(version);
    if (size < header_size) return BREAK_WORLD_DELTA_WIRE_INVALID;
    offset = header_size;

    memset(&decoded, 0, sizeof(decoded));
    decoded.version = version;
    decoded.kind = (BreakWorldDeltaWireKind)get16(bytes + 6u);
    decoded.schema_hash = get64(bytes + 8u);
    decoded.level_generation = get64(bytes + 16u);
    decoded.base_snapshot_id = get64(bytes + 24u);
    decoded.target_snapshot_id = get64(bytes + 32u);
    decoded.base_tick = get64(bytes + 40u);
    decoded.target_tick = get64(bytes + 48u);
    decoded.record_count = get32(bytes + 56u);
    if (version == BREAK_WORLD_DELTA_WIRE_VERSION_V2) {
        decoded.identity_hash = get64(bytes + 60u);
        decoded.identity_record_count = get32(bytes + 68u);
    }
    result = validate_identity_header(&decoded, version);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
    result = validate_header(&decoded);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
    if (decoded.record_count > (size - header_size) /
                                   BREAK_WORLD_DELTA_WIRE_RECORD_HEADER_SIZE) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    if (decoded.record_count != 0u) {
        decoded.records = calloc(decoded.record_count, sizeof(*decoded.records));
        if (!decoded.records) return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
    }

    for (u32 i = 0u; i < decoded.record_count; ++i) {
        BreakWorldDeltaRecord *record = &decoded.records[i];
        u32 payload_size;
        if (size - offset < BREAK_WORLD_DELTA_WIRE_RECORD_HEADER_SIZE) {
            result = BREAK_WORLD_DELTA_WIRE_INVALID;
            goto fail;
        }
        record->kind = (BreakWorldDeltaRecordKind)bytes[offset];
        record->entity = handle_entity(get64(bytes + offset + 1u));
        record->component = get32(bytes + offset + 9u);
        payload_size = get32(bytes + offset + 13u);
        offset += BREAK_WORLD_DELTA_WIRE_RECORD_HEADER_SIZE;
        if ((usize)payload_size > (usize)BREAK_WORLD_DELTA_WIRE_MAX_BYTES - offset) {
            result = BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
            goto fail;
        }
        if ((usize)payload_size > size - offset) {
            result = BREAK_WORLD_DELTA_WIRE_INVALID;
            goto fail;
        }
        record->size = payload_size;
        record->bytes = payload_size != 0u ? bytes + offset : NULL;
        result = validate_record(&decoded, record);
        if (result != BREAK_WORLD_DELTA_WIRE_OK) goto fail;
        offset += payload_size;
    }
    if (version == BREAK_WORLD_DELTA_WIRE_VERSION_V2 &&
        decoded.identity_record_count != 0u) {
        decoded.identity_records = calloc(decoded.identity_record_count,
                                          sizeof(*decoded.identity_records));
        if (!decoded.identity_records) {
            result = BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
            goto fail;
        }
    }
    for (u32 i = 0u; i < decoded.identity_record_count; ++i) {
        BreakWorldDeltaWireIdentityRecord *record = &decoded.identity_records[i];
        if (size - offset < BREAK_WORLD_DELTA_WIRE_IDENTITY_RECORD_SIZE) {
            result = BREAK_WORLD_DELTA_WIRE_INVALID;
            goto fail;
        }
        record->kind = (BreakWorldDeltaWireIdentityKind)bytes[offset];
        record->identity = get64(bytes + offset + 1u);
        record->entity.index = get32(bytes + offset + 9u);
        record->entity.generation = get32(bytes + offset + 13u);
        offset += BREAK_WORLD_DELTA_WIRE_IDENTITY_RECORD_SIZE;
        result = validate_identity_record(&decoded, i);
        if (result != BREAK_WORLD_DELTA_WIRE_OK) goto fail;
    }
    if (offset != size) {
        result = BREAK_WORLD_DELTA_WIRE_INVALID;
        goto fail;
    }
    result = validate_identity_uniqueness(&decoded);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) goto fail;
    *out_message = decoded;
    return BREAK_WORLD_DELTA_WIRE_OK;

fail:
    free(decoded.identity_records);
    free(decoded.records);
    return result;
}

void break_world_delta_wire_clear(BreakWorldDeltaWire *message) {
    if (!message) return;
    free(message->identity_records);
    free(message->records);
    memset(message, 0, sizeof(*message));
}

static bool register_schema_components(World *world,
                                       const BreakComponentSchemaRegistry *schemas) {
    for (u32 component = 0u; component < ECS_MAX_COMPONENTS; ++component) {
        const BreakComponentSchema *schema = break_schema_lookup(schemas, component);
        if (!schema) continue;
        if (schema->size == 0u || schema->size > UINT32_MAX) return false;
        world_register_component(world, component, (u32)schema->size);
    }
    return true;
}

static bool push_placeholder(Entity **items, u32 *count, u32 *capacity, Entity entity) {
    Entity *grown;
    if (*count == *capacity) {
        u32 next = *capacity == 0u ? 8u : *capacity * 2u;
        grown = (Entity *)realloc(*items, next * sizeof(*grown));
        if (!grown) return false;
        *items = grown;
        *capacity = next;
    }
    (*items)[(*count)++] = entity;
    return true;
}

static Entity create_full_entity(World *world, Entity expected,
                                 Entity **placeholders, u32 *count, u32 *capacity) {
    Entity created;
    if (expected.index == 0u || expected.generation == 0u) return ENTITY_NULL;
    for (;;) {
        created = world_create_entity(world);
        if (created.index == 0u && created.generation == 0u) return created;
        if (created.index > expected.index) return ENTITY_NULL;
        if (created.index == expected.index) break;
        if (!push_placeholder(placeholders, count, capacity, created)) return ENTITY_NULL;
    }
    if (created.generation != expected.generation) {
        world_destroy_entity(world, created);
        world->entities[created.index].generation = expected.generation - 1u;
        created = world_create_entity(world);
    }
    if (created.index != expected.index || created.generation != expected.generation) {
        return ENTITY_NULL;
    }
    return created;
}

static int compare_create_indices(const void *left, const void *right) {
    const Entity *a = (const Entity *)left;
    const Entity *b = (const Entity *)right;
    if (a->index < b->index) return -1;
    if (a->index > b->index) return 1;
    return 0;
}

static bool create_entities(World *world, const BreakWorldDeltaWire *message, bool full,
                            const u64 *destroyed) {
    Entity *placeholders = NULL;
    Entity *creates = NULL;
    u32 create_count = 0u;
    u32 create_pos = 0u;
    u32 count = 0u;
    u32 capacity = 0u;
    bool ok = true;
    if (full) {
        creates = (Entity *)calloc(message->record_count == 0u ? 1u
                                                               : message->record_count,
                                   sizeof(*creates));
        if (!creates) return false;
        for (u32 i = 0u; i < message->record_count; ++i) {
            if (message->records[i].kind == BREAK_DELTA_ENTITY_CREATE) {
                creates[create_count++] = message->records[i].entity;
            }
        }
        if (create_count >= ECS_MAX_ENTITIES) {
            free(creates);
            return false;
        }
        qsort(creates, create_count, sizeof(*creates), compare_create_indices);
        for (u32 i = 1u; i < create_count; ++i) {
            if (creates[i - 1u].index == creates[i].index) {
                free(creates);
                return false;
            }
        }
    }
    for (u32 i = 0u; i < message->record_count && ok; ++i) {
        const BreakWorldDeltaRecord *record = &message->records[i];
        Entity expected;
        Entity created;
        if (record->kind != BREAK_DELTA_ENTITY_CREATE) continue;
        if (record->entity.index == 0u || record->entity.generation == 0u) {
            ok = false;
            break;
        }
        expected = full ? creates[create_pos++] : record->entity;
        if (destroyed && expected.index < ECS_MAX_ENTITIES &&
            (destroyed[expected.index / 64u] & ((u64)1 << (expected.index % 64u))) &&
            (u32)(world->entities[expected.index].generation - 1u) == expected.generation) {
            ok = false;
            break;
        }
        created = full ? create_full_entity(world, expected, &placeholders,
                                            &count, &capacity)
                       : world_create_entity_at(world, expected);
        if (created.index != expected.index ||
            created.generation != expected.generation) {
            ok = false;
        }
    }
    for (u32 i = 0u; i < count; ++i) {
        world_destroy_entity(world, placeholders[i]);
    }
    free(placeholders);
    free(creates);
    return ok;
}

static bool apply_records(World *world, const BreakWorldDeltaWire *message, bool full) {
    u64 *destroyed = NULL;
    bool created;
    if (!full) {
        destroyed = (u64 *)calloc(ECS_ENTITY_BITMAP_WORDS, sizeof(*destroyed));
        if (!destroyed) return false;
    }
    for (u32 i = 0u; i < message->record_count; ++i) {
        const BreakWorldDeltaRecord *record = &message->records[i];
        if (record->kind != BREAK_DELTA_ENTITY_DESTROY) continue;
        if (record->entity.index == 0u || record->entity.generation == 0u ||
            !world_entity_exists(world, record->entity)) {
            free(destroyed);
            return false;
        }
        world_destroy_entity(world, record->entity);
        if (destroyed) {
            destroyed[record->entity.index / 64u] |= (u64)1 << (record->entity.index % 64u);
        }
    }
    created = create_entities(world, message, full, destroyed);
    free(destroyed);
    if (!created) return false;
#ifdef BREAK_WORLD_DELTA_TESTING
    if (wire_test_mutation_fault()) return false;
#endif
    for (u32 i = 0u; i < message->record_count; ++i) {
        const BreakWorldDeltaRecord *record = &message->records[i];
        void *component;
        if (record->kind == BREAK_DELTA_ENTITY_CREATE ||
            record->kind == BREAK_DELTA_ENTITY_DESTROY) {
            continue;
        }
        if (record->component >= ECS_MAX_COMPONENTS || record->entity.index == 0u ||
            record->entity.generation == 0u ||
            !world_entity_exists(world, record->entity)) {
            return false;
        }
        if (record->kind == BREAK_DELTA_COMPONENT_REMOVE) {
            component = world_get_component(world, record->entity, record->component);
            if (!component) return false;
            world_remove_component(world, record->entity, record->component);
            continue;
        }
        if (world->component_sizes[record->component] != record->size) return false;
        if (record->kind == BREAK_DELTA_COMPONENT_ADD) {
            if (world_get_component(world, record->entity, record->component)) return false;
            component = world_add_component(world, record->entity, record->component);
        } else if (record->kind == BREAK_DELTA_COMPONENT_UPDATE) {
            component = world_get_component(world, record->entity, record->component);
        } else {
            return false;
        }
        if (!component) return false;
        memcpy(component, record->bytes, record->size);
    }
    return true;
}

BreakWorldDeltaWireResult break_world_delta_wire_rebuild(
    const BreakWorldDeltaWire *message, World *world, const BreakWorldSnapshot *base,
    const BreakComponentSchemaRegistry *schemas, u64 level_generation,
    BreakWorldSnapshot **out_target) {
    BreakWorldDeltaWireResult result;
    BreakWorldSnapshot *current = NULL;
    BreakWorldSnapshot *target = NULL;
    World *staging = NULL;
    bool full;
    if (out_target) *out_target = NULL;
    if (!out_target) return BREAK_WORLD_DELTA_WIRE_INVALID;
    result = validate_message(message, NULL);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
    if (wire_version(message) != BREAK_WORLD_DELTA_WIRE_VERSION) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    if (!schemas) return BREAK_WORLD_DELTA_WIRE_INVALID;
    if (message->level_generation != level_generation) {
        return BREAK_WORLD_DELTA_WIRE_LEVEL_MISMATCH;
    }
    if (break_schema_hash(schemas) != message->schema_hash) {
        return BREAK_WORLD_DELTA_WIRE_SCHEMA_MISMATCH;
    }
    full = message->kind == BREAK_WORLD_DELTA_WIRE_FULL;
    if (full) {
        staging = world_create();
        if (!staging || !register_schema_components(staging, schemas)) {
            result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
            goto done;
        }
    } else {
        if (!world || !base) return BREAK_WORLD_DELTA_WIRE_BASE_MISMATCH;
        if (break_world_snapshot_schema_hash(base) != message->schema_hash) {
            return BREAK_WORLD_DELTA_WIRE_SCHEMA_MISMATCH;
        }
        if (break_world_snapshot_id(base) != message->base_snapshot_id ||
            break_world_snapshot_tick(base) != message->base_tick) {
            return BREAK_WORLD_DELTA_WIRE_BASE_MISMATCH;
        }
        current = break_world_snapshot_build(world, schemas, message->base_tick);
        if (!current || break_world_snapshot_id(current) != message->base_snapshot_id) {
            result = BREAK_WORLD_DELTA_WIRE_BASE_MISMATCH;
            goto done;
        }
        staging = world_clone_deep(world);
        if (!staging) {
            result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
            goto done;
        }
    }
    if (!apply_records(staging, message, full)) {
        result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
        goto done;
    }
    target = break_world_snapshot_build(staging, schemas, message->target_tick);
    if (!target) {
        result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
        goto done;
    }
    if (break_world_snapshot_id(target) != message->target_snapshot_id) {
        result = BREAK_WORLD_DELTA_WIRE_TARGET_MISMATCH;
        goto done;
    }
    *out_target = target;
    target = NULL;
    result = BREAK_WORLD_DELTA_WIRE_OK;

done:
    break_world_snapshot_release(target);
    break_world_snapshot_release(current);
    world_destroy(staging);
    return result;
}


BreakWorldDeltaWireResult break_world_delta_wire_apply_full(
    const BreakWorldDeltaWire *message, const BreakComponentSchemaRegistry *schemas,
    u64 level_generation, World *world, BreakWorldSnapshot **out_target) {
    BreakWorldDeltaWireResult result;
    BreakWorldSnapshot *target = NULL;
    World *staging = NULL;
    World *replacement = NULL;
    if (out_target) *out_target = NULL;
    if (!world || !out_target || !message ||
        message->kind != BREAK_WORLD_DELTA_WIRE_FULL) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    result = validate_message(message, NULL);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
    if (wire_version(message) != BREAK_WORLD_DELTA_WIRE_VERSION) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    if (!schemas) return BREAK_WORLD_DELTA_WIRE_INVALID;
    if (message->level_generation != level_generation) {
        return BREAK_WORLD_DELTA_WIRE_LEVEL_MISMATCH;
    }
    if (break_schema_hash(schemas) != message->schema_hash) {
        return BREAK_WORLD_DELTA_WIRE_SCHEMA_MISMATCH;
    }
    staging = world_create();
    if (!staging || !register_schema_components(staging, schemas)) {
        result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
        goto done;
    }
    if (!apply_records(staging, message, true)) {
        result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
        goto done;
    }
    target = break_world_snapshot_build(staging, schemas, message->target_tick);
    if (!target) {
        result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
        goto done;
    }
    if (break_world_snapshot_id(target) != message->target_snapshot_id) {
        result = BREAK_WORLD_DELTA_WIRE_TARGET_MISMATCH;
        goto done;
    }
    replacement = world_clone_deep(staging);
    if (!replacement || !world_replace_contents(world, replacement)) {
        world_destroy(replacement);
        replacement = NULL;
        result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
        goto done;
    }
    replacement = NULL;
    *out_target = target;
    target = NULL;
    result = BREAK_WORLD_DELTA_WIRE_OK;

done:
    break_world_snapshot_release(target);
    world_destroy(staging);
    return result;
}

static BreakWorldDeltaWire world_records_only(const BreakWorldDeltaWire *message) {
    BreakWorldDeltaWire world_message = *message;
    world_message.version = BREAK_WORLD_DELTA_WIRE_VERSION;
    world_message.identity_hash = 0u;
    world_message.identity_record_count = 0u;
    world_message.identity_records = NULL;
    return world_message;
}

static bool identities_match(const Entity left, const Entity right) {
    return left.index == right.index && left.generation == right.generation;
}

static bool identity_candidate_matches_target(const BreakNetEntityMap *candidate,
                                              const BreakWorldSnapshot *target,
                                              u32 identity_world_key) {
    BreakNetEntityMapStats stats;
    if (break_net_entity_map_stats(candidate, &stats) != BREAK_NET_ENTITY_OK) return false;
    for (u32 i = 0u; i < stats.bound; ++i) {
        BreakNetEntityId id = 0u;
        u32 world_key = 0u;
        Entity entity = ENTITY_NULL;
        if (break_net_entity_map_binding_at(candidate, i, &id, &world_key, &entity) !=
                BREAK_NET_ENTITY_OK ||
            world_key != identity_world_key ||
            !break_world_snapshot_has_entity(target, entity)) {
            return false;
        }
    }
    return true;
}

static bool prepare_identity_candidate(const BreakWorldDeltaWire *message,
                                       const BreakWorldSnapshot *target,
                                       BreakNetEntityMap *candidate,
                                       u32 identity_world_key) {
    if (message->kind == BREAK_WORLD_DELTA_WIRE_FULL &&
        !break_net_entity_map_reset_bindings(candidate)) {
        return false;
    }
    for (u32 i = 0u; i < message->identity_record_count; ++i) {
        const BreakWorldDeltaWireIdentityRecord *record = &message->identity_records[i];
        u32 world_key = 0u;
        Entity current = ENTITY_NULL;
        if (record->kind != BREAK_WORLD_DELTA_WIRE_IDENTITY_UNBIND) continue;
        if (break_net_entity_map_entity(candidate, record->identity, &world_key, &current) !=
                BREAK_NET_ENTITY_OK ||
            world_key != identity_world_key || !identities_match(current, record->entity) ||
            break_net_entity_map_release(candidate, record->identity) != BREAK_NET_ENTITY_OK) {
            return false;
        }
    }
    for (u32 i = 0u; i < message->identity_record_count; ++i) {
        const BreakWorldDeltaWireIdentityRecord *record = &message->identity_records[i];
        u32 world_key = 0u;
        Entity current = ENTITY_NULL;
        BreakNetEntityResult result;
        if (record->kind != BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND) continue;
        result = break_net_entity_map_entity(candidate, record->identity, &world_key, &current);
        if (result == BREAK_NET_ENTITY_OK &&
            break_net_entity_map_release(candidate, record->identity) != BREAK_NET_ENTITY_OK) {
            return false;
        }
        if (result != BREAK_NET_ENTITY_OK && result != BREAK_NET_ENTITY_NOT_FOUND) return false;
    }
    for (u32 i = 0u; i < message->identity_record_count; ++i) {
        const BreakWorldDeltaWireIdentityRecord *record = &message->identity_records[i];
        if (record->kind == BREAK_WORLD_DELTA_WIRE_IDENTITY_BIND &&
            break_net_entity_map_adopt(candidate, record->identity, identity_world_key,
                                       record->entity) != BREAK_NET_ENTITY_OK) {
            return false;
        }
    }
    return identity_candidate_matches_target(candidate, target, identity_world_key) &&
           break_net_entity_map_binding_hash(candidate) == message->identity_hash;
}

BreakWorldDeltaWireResult break_world_delta_wire_apply_identity(
    const BreakWorldDeltaWire *message, World *world, const BreakWorldSnapshot *base,
    const BreakComponentSchemaRegistry *schemas, u64 level_generation,
    BreakNetEntityMap *identity_map, u32 identity_world_key,
    BreakWorldSnapshot **out_target) {
    BreakWorldDeltaWire world_message;
    BreakWorldDeltaWireResult result = BREAK_WORLD_DELTA_WIRE_INVALID;
    BreakWorldSnapshot *target = NULL;
    BreakWorldSnapshot *applied_target = NULL;
    BreakNetEntityMap *candidate = NULL;
    BreakWorldDelta *delta = NULL;
    if (out_target) *out_target = NULL;
    if (!world || !identity_map || !out_target ||
        wire_version(message) != BREAK_WORLD_DELTA_WIRE_VERSION_V2) {
        return BREAK_WORLD_DELTA_WIRE_INVALID;
    }
    result = validate_message(message, NULL);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) return result;
    world_message = world_records_only(message);
    result = break_world_delta_wire_rebuild(&world_message, world, base, schemas,
                                            level_generation, &target);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) goto done;
    candidate = break_net_entity_map_clone(identity_map);
    if (!candidate ||
        !prepare_identity_candidate(message, target, candidate, identity_world_key)) {
        result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
        goto done;
    }
    if (message->kind == BREAK_WORLD_DELTA_WIRE_FULL) {
        result = break_world_delta_wire_apply_full(&world_message, schemas, level_generation,
                                                   world, &applied_target);
        if (result != BREAK_WORLD_DELTA_WIRE_OK) goto done;
    } else {
        BreakDeltaApplyResult apply_result;
        delta = break_world_delta_diff(base, target);
        if (!delta) {
            result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
            goto done;
        }
        apply_result = break_world_delta_apply(world, delta);
        if (apply_result != BREAK_DELTA_OK && apply_result != BREAK_DELTA_ALREADY_APPLIED) {
            result = BREAK_WORLD_DELTA_WIRE_APPLY_FAILED;
            goto done;
        }
    }
    (void)break_net_entity_map_commit(identity_map, &candidate);
    *out_target = target;
    target = NULL;
    result = BREAK_WORLD_DELTA_WIRE_OK;

done:
    break_world_delta_release(delta);
    break_world_snapshot_release(applied_target);
    break_net_entity_map_destroy(candidate);
    break_world_snapshot_release(target);
    return result;
}

BreakWorldDeltaWireResult break_world_delta_wire_encode_full_snapshot(
    const BreakWorldSnapshot *snapshot, u64 level_generation, u8 **out_wire,
    usize *out_size) {
    BreakWorldDeltaWire message;
    BreakWorldDeltaWireResult result;
    usize entity_count;
    usize count = 0u;
    usize slot = 0u;
    usize size = 0u;
    u8 *wire;
    if (out_wire) *out_wire = NULL;
    if (out_size) *out_size = 0u;
    if (!snapshot || !out_wire || !out_size) return BREAK_WORLD_DELTA_WIRE_INVALID;
    entity_count = break_world_snapshot_entity_count(snapshot);
    for (usize i = 0u; i < entity_count; ++i) {
        Entity entity = break_world_snapshot_entity_at(snapshot, i);
        count++;
        for (u32 component = 0u; component < ECS_MAX_COMPONENTS; ++component) {
            const void *bytes = NULL;
            usize bytes_size = 0u;
            if (break_world_snapshot_component_bytes(snapshot, entity, component, &bytes,
                                                      &bytes_size)) {
                count++;
            }
        }
    }
    if (count > UINT32_MAX) return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
    memset(&message, 0, sizeof(message));
    message.kind = BREAK_WORLD_DELTA_WIRE_FULL;
    message.schema_hash = break_world_snapshot_schema_hash(snapshot);
    message.level_generation = level_generation;
    message.target_snapshot_id = break_world_snapshot_id(snapshot);
    message.target_tick = break_world_snapshot_tick(snapshot);
    message.record_count = (u32)count;
    message.records =
        count != 0u ? (BreakWorldDeltaRecord *)calloc(count, sizeof(*message.records)) : NULL;
    if (count != 0u && !message.records) return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
    for (usize i = 0u; i < entity_count; ++i) {
        Entity entity = break_world_snapshot_entity_at(snapshot, i);
        message.records[slot].kind = BREAK_DELTA_ENTITY_CREATE;
        message.records[slot].entity = entity;
        slot++;
        for (u32 component = 0u; component < ECS_MAX_COMPONENTS; ++component) {
            const void *bytes = NULL;
            usize bytes_size = 0u;
            if (break_world_snapshot_component_bytes(snapshot, entity, component, &bytes,
                                                      &bytes_size)) {
                message.records[slot].kind = BREAK_DELTA_COMPONENT_ADD;
                message.records[slot].entity = entity;
                message.records[slot].component = component;
                message.records[slot].bytes = bytes;
                message.records[slot].size = bytes_size;
                slot++;
            }
        }
    }
    result = break_world_delta_wire_encoded_size(&message, &size);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) {
        free(message.records);
        return result;
    }
    wire = (u8 *)malloc(size);
    if (!wire) {
        free(message.records);
        return BREAK_WORLD_DELTA_WIRE_OVER_LIMIT;
    }
    result = break_world_delta_wire_encode(&message, wire, size, &size);
    free(message.records);
    if (result != BREAK_WORLD_DELTA_WIRE_OK) {
        free(wire);
        return result;
    }
    *out_wire = wire;
    *out_size = size;
    return BREAK_WORLD_DELTA_WIRE_OK;
}
