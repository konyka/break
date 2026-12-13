#include "test_framework.h"
#include <ecs/ecs.h>
#include <ecs/replication_schema.h>
#include <ecs/world_snapshot.h>
#include <ecs/world_delta.h>
#include <ecs/world_delta_wire.h>
#include <network/break_aoi.h>

#include <float.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define COMP_POSITION 11u
#define COMP_HEALTH   12u
#define COMP_POINTER  13u

typedef struct {
    float x;
    float y;
    float z;
} Position;

typedef struct {
    int hp;
} Health;

typedef struct {
    void *resource;
} PointerComponent;

static BreakComponentSchemaRegistry *make_schemas(void) {
    return break_schema_registry_create();
}

static void register_position(BreakComponentSchemaRegistry *schemas) {
    BreakComponentSchema schema = {
        .component_id = COMP_POSITION,
        .version = 1u,
        .size = sizeof(Position),
        .alignment = _Alignof(Position),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };
    ASSERT_EQ(break_schema_register(schemas, &schema), BREAK_SCHEMA_OK);
}

static World *make_world_with_position(float x) {
    World *world = world_create();
    if (!world) return NULL;
    world_register_component(world, COMP_POSITION, sizeof(Position));
    Entity entity = world_create_entity(world);
    Position *position = (Position *)world_add_component(world, entity, COMP_POSITION);
    if (!position) {
        world_destroy(world);
        return NULL;
    }
    position->x = x;
    position->y = 2.0f;
    position->z = 3.0f;
    return world;
}

TEST(schema_registration_accepts_valid_schema_and_supports_lookup) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    BreakComponentSchema schema = {
        .component_id = COMP_POSITION,
        .version = 7u,
        .size = sizeof(Position),
        .alignment = _Alignof(Position),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };

    ASSERT_EQ(break_schema_register(schemas, &schema), BREAK_SCHEMA_OK);
    const BreakComponentSchema *found = break_schema_lookup(schemas, COMP_POSITION);
    ASSERT_NOT_NULL(found);
    ASSERT_EQ(found->component_id, COMP_POSITION);
    ASSERT_EQ(found->version, 7u);
    ASSERT_EQ(found->size, sizeof(Position));
    ASSERT_EQ(found->alignment, _Alignof(Position));
    ASSERT_EQ(found->flags, schema.flags);

    break_schema_registry_destroy(schemas);
}

TEST(schema_registration_rejects_duplicate_component_id) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    BreakComponentSchema schema = {
        .component_id = COMP_POSITION,
        .version = 1u,
        .size = sizeof(Position),
        .alignment = _Alignof(Position),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };

    ASSERT_EQ(break_schema_register(schemas, &schema), BREAK_SCHEMA_OK);
    ASSERT_EQ(break_schema_register(schemas, &schema), BREAK_SCHEMA_DUPLICATE);

    break_schema_registry_destroy(schemas);
}

TEST(schema_registration_rejects_out_of_range_component_id) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    BreakComponentSchema schema = {
        .component_id = ECS_MAX_COMPONENTS,
        .version = 1u,
        .size = sizeof(Position),
        .alignment = _Alignof(Position),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };
    ASSERT_EQ(break_schema_register(schemas, &schema), BREAK_SCHEMA_INVALID_ARGUMENT);
    ASSERT_TRUE(break_schema_lookup(schemas, ECS_MAX_COMPONENTS) == NULL);
    break_schema_registry_destroy(schemas);
}

/* The delta wire reserves component 0 for entity create/destroy records, so a
 * schema for id 0 could never be published; registration must refuse it. */
TEST(schema_registration_rejects_component_id_zero) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    BreakComponentSchema schema = {
        .component_id = 0u,
        .version = 1u,
        .size = sizeof(Position),
        .alignment = _Alignof(Position),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };
    ASSERT_EQ(break_schema_register(schemas, &schema), BREAK_SCHEMA_INVALID_ARGUMENT);
    ASSERT_TRUE(break_schema_lookup(schemas, 0u) == NULL);
    schema.component_id = 1u;
    ASSERT_EQ(break_schema_register(schemas, &schema), BREAK_SCHEMA_OK);
    break_schema_registry_destroy(schemas);
}

TEST(schema_registration_rejects_zero_size_and_invalid_alignment) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    BreakComponentSchema zero_size = {
        .component_id = COMP_POSITION,
        .version = 1u,
        .size = 0u,
        .alignment = _Alignof(Position),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };
    BreakComponentSchema bad_alignment = zero_size;
    bad_alignment.component_id = COMP_HEALTH;
    bad_alignment.size = sizeof(Health);
    bad_alignment.alignment = 3u;

    ASSERT_EQ(break_schema_register(schemas, &zero_size), BREAK_SCHEMA_INVALID_SIZE);
    ASSERT_EQ(break_schema_register(schemas, &bad_alignment), BREAK_SCHEMA_INVALID_ALIGNMENT);
    ASSERT_TRUE(break_schema_lookup(schemas, COMP_POSITION) == NULL);
    ASSERT_TRUE(break_schema_lookup(schemas, COMP_HEALTH) == NULL);

    break_schema_registry_destroy(schemas);
}

TEST(schema_registration_rejects_pointer_component_as_raw_bytes) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    BreakComponentSchema schema = {
        .component_id = COMP_POINTER,
        .version = 1u,
        .size = sizeof(PointerComponent),
        .alignment = _Alignof(PointerComponent),
        .flags = BREAK_SCHEMA_FLAG_POINTER_CONTAINING | BREAK_SCHEMA_FLAG_RAW_BYTES
    };

    ASSERT_EQ(break_schema_register(schemas, &schema), BREAK_SCHEMA_UNSUPPORTED_POLICY);
    ASSERT_TRUE(break_schema_lookup(schemas, COMP_POINTER) == NULL);

    break_schema_registry_destroy(schemas);
}

TEST(schema_hash_is_stable_for_same_registration_order_and_changes_on_schema_change) {
    BreakComponentSchemaRegistry *first = make_schemas();
    BreakComponentSchemaRegistry *second = make_schemas();
    BreakComponentSchema position = {
        .component_id = COMP_POSITION,
        .version = 1u,
        .size = sizeof(Position),
        .alignment = _Alignof(Position),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };
    BreakComponentSchema health = {
        .component_id = COMP_HEALTH,
        .version = 2u,
        .size = sizeof(Health),
        .alignment = _Alignof(Health),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };

    ASSERT_EQ(break_schema_register(first, &position), BREAK_SCHEMA_OK);
    ASSERT_EQ(break_schema_register(first, &health), BREAK_SCHEMA_OK);
    ASSERT_EQ(break_schema_register(second, &position), BREAK_SCHEMA_OK);
    ASSERT_EQ(break_schema_register(second, &health), BREAK_SCHEMA_OK);
    ASSERT_EQ(break_schema_hash(first), break_schema_hash(second));

    health.version++;
    BreakComponentSchemaRegistry *changed = make_schemas();
    ASSERT_EQ(break_schema_register(changed, &position), BREAK_SCHEMA_OK);
    ASSERT_EQ(break_schema_register(changed, &health), BREAK_SCHEMA_OK);
    ASSERT_NEQ(break_schema_hash(first), break_schema_hash(changed));

    break_schema_registry_destroy(changed);
    break_schema_registry_destroy(second);
    break_schema_registry_destroy(first);
}

TEST(snapshot_contains_generation_aware_entity_identity) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *world = world_create();
    ASSERT_NOT_NULL(world);
    world_register_component(world, COMP_POSITION, sizeof(Position));
    Entity old_entity = world_create_entity(world);
    ASSERT_NOT_NULL(world_add_component(world, old_entity, COMP_POSITION));
    world_destroy_entity(world, old_entity);
    Entity current_entity = world_create_entity(world);
    ASSERT_NOT_NULL(world_add_component(world, current_entity, COMP_POSITION));
    ASSERT_EQ(current_entity.index, old_entity.index);
    ASSERT_NEQ(current_entity.generation, old_entity.generation);

    BreakWorldSnapshot *snapshot = break_world_snapshot_build(world, schemas, 4u);
    ASSERT_NOT_NULL(snapshot);
    ASSERT_EQ(break_world_snapshot_entity_count(snapshot), 1u);
    Entity stored = break_world_snapshot_entity_at(snapshot, 0u);
    ASSERT_EQ(stored.index, current_entity.index);
    ASSERT_EQ(stored.generation, current_entity.generation);
    ASSERT_TRUE(!break_world_snapshot_has_entity(snapshot, old_entity));
    ASSERT_TRUE(break_world_snapshot_has_entity(snapshot, current_entity));

    break_world_snapshot_release(snapshot);
    world_destroy(world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_deep_copy_is_immune_to_world_mutation) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *world = make_world_with_position(10.0f);
    Entity entity = world_create_entity(world);
    Position *position = (Position *)world_add_component(world, entity, COMP_POSITION);
    ASSERT_NOT_NULL(position);
    position->x = 11.0f;

    BreakWorldSnapshot *snapshot = break_world_snapshot_build(world, schemas, 5u);
    ASSERT_NOT_NULL(snapshot);
    const void *bytes = NULL;
    usize size = 0u;
    ASSERT_TRUE(break_world_snapshot_component_bytes(snapshot, entity, COMP_POSITION,
                                                     &bytes, &size));
    ASSERT_EQ(size, sizeof(Position));
    Position copied = {0};
    memcpy(&copied, bytes, sizeof(copied));

    position->x = 99.0f;
    ASSERT_TRUE(break_world_snapshot_component_bytes(snapshot, entity, COMP_POSITION,
                                                     &bytes, &size));
    ASSERT_FLOAT_EQ(((const Position *)bytes)->x, copied.x, 1e-6f);

    break_world_snapshot_release(snapshot);
    world_destroy(world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_entity_order_and_hash_are_deterministic) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *first_world = world_create();
    World *second_world = world_create();
    world_register_component(first_world, COMP_POSITION, sizeof(Position));
    world_register_component(second_world, COMP_POSITION, sizeof(Position));
    for (int i = 0; i < 3; i++) {
        Entity first_entity = world_create_entity(first_world);
        Entity second_entity = world_create_entity(second_world);
        Position *first_position = (Position *)world_add_component(first_world, first_entity,
                                                                     COMP_POSITION);
        Position *second_position = (Position *)world_add_component(second_world, second_entity,
                                                                      COMP_POSITION);
        first_position->x = second_position->x = (float)(20 - i);
    }

    BreakWorldSnapshot *first = break_world_snapshot_build(first_world, schemas, 9u);
    BreakWorldSnapshot *second = break_world_snapshot_build(second_world, schemas, 9u);
    ASSERT_NOT_NULL(first);
    ASSERT_NOT_NULL(second);
    ASSERT_EQ(break_world_snapshot_entity_count(first), 3u);
    ASSERT_EQ(break_world_snapshot_entity_at(first, 0u).index, 1u);
    ASSERT_EQ(break_world_snapshot_entity_at(first, 1u).index, 2u);
    ASSERT_EQ(break_world_snapshot_entity_at(first, 2u).index, 3u);
    ASSERT_EQ(break_world_snapshot_hash(first), break_world_snapshot_hash(second));

    break_world_snapshot_release(second);
    break_world_snapshot_release(first);
    world_destroy(second_world);
    world_destroy(first_world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_retain_release_keeps_reader_alive_until_final_release) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *world = make_world_with_position(7.0f);
    BreakWorldSnapshot *snapshot = break_world_snapshot_build(world, schemas, 12u);
    ASSERT_NOT_NULL(snapshot);
    break_world_snapshot_retain(snapshot);
    break_world_snapshot_release(snapshot);

    ASSERT_EQ(break_world_snapshot_entity_count(snapshot), 1u);
    break_world_snapshot_release(snapshot);
    world_destroy(world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_rejects_unregistered_or_unsupported_component_bytes) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    World *world = world_create();
    world_register_component(world, COMP_POINTER, sizeof(PointerComponent));
    Entity entity = world_create_entity(world);
    PointerComponent *component = (PointerComponent *)world_add_component(world, entity,
                                                                            COMP_POINTER);
    ASSERT_NOT_NULL(component);
    component->resource = (void *)(uintptr_t)0x1234u;

    BreakWorldSnapshot *snapshot = break_world_snapshot_build(world, schemas, 13u);
    ASSERT_TRUE(snapshot == NULL);

    world_destroy(world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_delta_classifies_entity_and_component_changes) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *base_world = make_world_with_position(1.0f);
    World *target_world = make_world_with_position(2.0f);
    BreakWorldSnapshot *base = break_world_snapshot_build(base_world, schemas, 1u);
    BreakWorldSnapshot *target = break_world_snapshot_build(target_world, schemas, 2u);
    BreakWorldDelta *delta;

    ASSERT_NOT_NULL(base);
    ASSERT_NOT_NULL(target);
    delta = break_world_delta_diff(base, target);
    ASSERT_NOT_NULL(delta);
    ASSERT_EQ(break_world_delta_base_id(delta), break_world_snapshot_id(base));
    ASSERT_EQ(break_world_delta_target_id(delta), break_world_snapshot_id(target));
    ASSERT_TRUE(break_world_delta_update_count(delta) >= 1u);

    break_world_delta_release(delta);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(target_world);
    world_destroy(base_world);
    break_schema_registry_destroy(schemas);
}

TEST(schema_hash_is_canonical_across_registration_order) {
    BreakComponentSchemaRegistry *first = make_schemas();
    BreakComponentSchemaRegistry *second = make_schemas();
    BreakComponentSchema position = {
        .component_id = COMP_POSITION,
        .version = 1u,
        .size = sizeof(Position),
        .alignment = _Alignof(Position),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };
    BreakComponentSchema health = {
        .component_id = COMP_HEALTH,
        .version = 2u,
        .size = sizeof(Health),
        .alignment = _Alignof(Health),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };

    ASSERT_EQ(break_schema_register(first, &health), BREAK_SCHEMA_OK);
    ASSERT_EQ(break_schema_register(first, &position), BREAK_SCHEMA_OK);
    ASSERT_EQ(break_schema_register(second, &position), BREAK_SCHEMA_OK);
    ASSERT_EQ(break_schema_register(second, &health), BREAK_SCHEMA_OK);
    ASSERT_EQ(break_schema_hash(first), break_schema_hash(second));

    break_schema_registry_destroy(second);
    break_schema_registry_destroy(first);
}

TEST(snapshot_delta_rejects_malformed_component_without_mutation) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *base_world = make_world_with_position(1.0f);
    World *target_world = make_world_with_position(2.0f);
    World *apply_world = make_world_with_position(1.0f);
    BreakWorldSnapshot *base = break_world_snapshot_build(base_world, schemas, 1u);
    BreakWorldSnapshot *target = break_world_snapshot_build(target_world, schemas, 2u);
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    ASSERT_NOT_NULL(delta);
    apply_world->component_sizes[COMP_POSITION] = sizeof(Position) - 1u;

    ASSERT_EQ(break_world_delta_apply(apply_world, delta), BREAK_DELTA_BASE_MISMATCH);
    ASSERT_EQ(break_world_entity_count(apply_world), 1u);
    Position *position = (Position *)world_get_component(apply_world,
                                                           (Entity){1u, 1u}, COMP_POSITION);
    ASSERT_NOT_NULL(position);
    ASSERT_FLOAT_EQ(position->x, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(position->y, 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(position->z, 3.0f, 1e-6f);

    break_world_delta_release(delta);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(apply_world);
    world_destroy(target_world);
    world_destroy(base_world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_delta_apply_is_idempotent_after_success) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *base_world = make_world_with_position(1.0f);
    World *target_world = make_world_with_position(2.0f);
    BreakWorldSnapshot *base = break_world_snapshot_build(base_world, schemas, 1u);
    BreakWorldSnapshot *target = break_world_snapshot_build(target_world, schemas, 2u);
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    ASSERT_NOT_NULL(delta);

    ASSERT_EQ(break_world_delta_apply(base_world, delta), BREAK_DELTA_OK);
    ASSERT_EQ(break_world_delta_apply(base_world, delta), BREAK_DELTA_ALREADY_APPLIED);

    break_world_delta_release(delta);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(target_world);
    world_destroy(base_world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_delta_apply_simulates_destroy_before_create_reuse) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *base_world = make_world_with_position(1.0f);
    World *target_world = make_world_with_position(2.0f);
    Entity target_old = (Entity){1u, 1u};
    world_destroy_entity(target_world, target_old);
    Entity target_new = world_create_entity(target_world);
    ASSERT_EQ(target_new.index, target_old.index);
    ASSERT_NEQ(target_new.generation, target_old.generation);
    Position *target_position = (Position *)world_add_component(target_world, target_new, COMP_POSITION);
    ASSERT_NOT_NULL(target_position);
    target_position->x = 3.0f;
    BreakWorldSnapshot *base = break_world_snapshot_build(base_world, schemas, 1u);
    BreakWorldSnapshot *target = break_world_snapshot_build(target_world, schemas, 2u);
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    ASSERT_NOT_NULL(delta);

    ASSERT_EQ(break_world_delta_apply(base_world, delta), BREAK_DELTA_OK);
    ASSERT_TRUE(world_entity_exists(base_world, target_new));
    ASSERT_TRUE(!world_entity_exists(base_world, target_old));

    break_world_delta_release(delta);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(target_world);
    world_destroy(base_world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_delta_rejects_tampered_payload_before_mutation) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *base_world = make_world_with_position(1.0f);
    World *target_world = make_world_with_position(2.0f);
    BreakWorldSnapshot *base = break_world_snapshot_build(base_world, schemas, 1u);
    BreakWorldSnapshot *target = break_world_snapshot_build(target_world, schemas, 2u);
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    ASSERT_NOT_NULL(delta);
    for (usize i = 0u; i < break_world_delta_record_count(delta); ++i) {
        BreakWorldDeltaRecord record = {0};
        ASSERT_TRUE(break_world_delta_record_at(delta, i, &record));
        if (record.kind == BREAK_DELTA_COMPONENT_UPDATE) {
            ((u8 *)record.bytes)[0] ^= 0x7fu;
            break;
        }
    }

    ASSERT_EQ(break_world_delta_apply(base_world, delta), BREAK_DELTA_APPLY_FAILED);
    Position *position = (Position *)world_get_component(base_world, (Entity){1u, 1u}, COMP_POSITION);
    ASSERT_NOT_NULL(position);
    ASSERT_FLOAT_EQ(position->x, 1.0f, 1e-6f);

    break_world_delta_release(delta);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(target_world);
    world_destroy(base_world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_delta_rejects_non_increasing_tick_before_mutation) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *base_world = make_world_with_position(1.0f);
    World *target_world = make_world_with_position(2.0f);
    BreakWorldSnapshot *base = break_world_snapshot_build(base_world, schemas, 5u);
    BreakWorldSnapshot *target = break_world_snapshot_build(target_world, schemas, 5u);
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    ASSERT_NOT_NULL(delta);
    ASSERT_EQ(break_world_delta_apply(base_world, delta), BREAK_DELTA_INVALID);
    ASSERT_FLOAT_EQ(((Position *)world_get_component(base_world, (Entity){1u, 1u}, COMP_POSITION))->x,
                    1.0f, 1e-6f);
    break_world_delta_release(delta);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(target_world);
    world_destroy(base_world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_delta_rejects_schema_mismatch_before_mutation) {
    BreakComponentSchemaRegistry *base_schemas = make_schemas();
    BreakComponentSchemaRegistry *target_schemas = make_schemas();
    register_position(base_schemas);
    BreakComponentSchema changed = {
        .component_id = COMP_POSITION, .version = 2u, .size = sizeof(Position),
        .alignment = _Alignof(Position),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };
    ASSERT_EQ(break_schema_register(target_schemas, &changed), BREAK_SCHEMA_OK);
    World *base_world = make_world_with_position(1.0f);
    World *target_world = make_world_with_position(2.0f);
    BreakWorldSnapshot *base = break_world_snapshot_build(base_world, base_schemas, 1u);
    BreakWorldSnapshot *target = break_world_snapshot_build(target_world, target_schemas, 2u);
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    ASSERT_NOT_NULL(delta);

    ASSERT_EQ(break_world_delta_apply(base_world, delta), BREAK_DELTA_SCHEMA_MISMATCH);
    ASSERT_FLOAT_EQ(((Position *)world_get_component(base_world, (Entity){1u, 1u}, COMP_POSITION))->x,
                    1.0f, 1e-6f);

    break_world_delta_release(delta);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(target_world);
    world_destroy(base_world);
    break_schema_registry_destroy(target_schemas);
    break_schema_registry_destroy(base_schemas);
}

TEST(snapshot_delta_rolls_back_when_mutation_fault_is_injected) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *base_world = make_world_with_position(1.0f);
    World *target_world = make_world_with_position(2.0f);
    BreakWorldSnapshot *base = break_world_snapshot_build(base_world, schemas, 1u);
    BreakWorldSnapshot *target = break_world_snapshot_build(target_world, schemas, 2u);
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    ASSERT_NOT_NULL(delta);
    break_world_delta_test_fail_after_mutation(1u);

    ASSERT_EQ(break_world_delta_apply(base_world, delta), BREAK_DELTA_APPLY_FAILED);
    ASSERT_FLOAT_EQ(((Position *)world_get_component(base_world, (Entity){1u, 1u}, COMP_POSITION))->x,
                    1.0f, 1e-6f);
    ASSERT_EQ(break_world_entity_count(base_world), 1u);
    break_world_delta_test_fail_after_mutation(0u);

    break_world_delta_release(delta);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(target_world);
    world_destroy(base_world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_delta_rolls_back_archetype_migration_after_fault) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    BreakComponentSchema health_schema = {
        .component_id = COMP_HEALTH, .version = 1u, .size = sizeof(Health),
        .alignment = _Alignof(Health),
        .flags = BREAK_SCHEMA_FLAG_DETERMINISTIC_POD | BREAK_SCHEMA_FLAG_RAW_BYTES
    };
    ASSERT_EQ(break_schema_register(schemas, &health_schema), BREAK_SCHEMA_OK);
    World *base_world = make_world_with_position(1.0f);
    World *target_world = make_world_with_position(2.0f);
    world_register_component(base_world, COMP_HEALTH, sizeof(Health));
    world_register_component(target_world, COMP_HEALTH, sizeof(Health));
    Health *health = (Health *)world_add_component(target_world, (Entity){1u, 1u}, COMP_HEALTH);
    ASSERT_NOT_NULL(health);
    health->hp = 99;
    BreakWorldSnapshot *base = break_world_snapshot_build(base_world, schemas, 1u);
    BreakWorldSnapshot *target = break_world_snapshot_build(target_world, schemas, 2u);
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    ASSERT_NOT_NULL(delta);
    break_world_delta_test_fail_after_mutation(1u);

    u32 original_archetype_count = base_world->archetype_count;
    u32 original_cache_version = base_world->cache_version;
    ASSERT_EQ(break_world_delta_apply(base_world, delta), BREAK_DELTA_APPLY_FAILED);
    break_world_delta_test_fail_after_mutation(0u);
    ASSERT_EQ(base_world->archetype_count, original_archetype_count);
    ASSERT_EQ(base_world->cache_version, original_cache_version);
    ASSERT_TRUE(world_get_component(base_world, (Entity){1u, 1u}, COMP_HEALTH) == NULL);
    Health *after = (Health *)world_add_component(base_world, (Entity){1u, 1u}, COMP_HEALTH);
    ASSERT_NOT_NULL(after);
    after->hp = 7;
    world_remove_component(base_world, (Entity){1u, 1u}, COMP_HEALTH);
    ASSERT_TRUE(world_get_component(base_world, (Entity){1u, 1u}, COMP_HEALTH) == NULL);

    break_world_delta_release(delta);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(target_world);
    world_destroy(base_world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_delta_rolls_back_after_final_validation_failure) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *base_world = make_world_with_position(1.0f);
    World *target_world = make_world_with_position(2.0f);
    BreakWorldSnapshot *base = break_world_snapshot_build(base_world, schemas, 1u);
    BreakWorldSnapshot *target = break_world_snapshot_build(target_world, schemas, 2u);
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    ASSERT_NOT_NULL(delta);
    break_world_delta_test_fail_final_validation(true);
    ASSERT_EQ(break_world_delta_apply(base_world, delta), BREAK_DELTA_APPLY_FAILED);
    break_world_delta_test_fail_final_validation(false);
    ASSERT_FLOAT_EQ(((Position *)world_get_component(base_world, (Entity){1u, 1u}, COMP_POSITION))->x,
                    1.0f, 1e-6f);
    break_world_delta_release(delta);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(target_world);
    world_destroy(base_world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_delta_rejects_wrong_base_before_world_mutation) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *first_world = make_world_with_position(1.0f);
    World *second_world = make_world_with_position(2.0f);
    World *apply_world = make_world_with_position(99.0f);
    BreakWorldSnapshot *first = break_world_snapshot_build(first_world, schemas, 1u);
    BreakWorldSnapshot *second = break_world_snapshot_build(second_world, schemas, 2u);
    BreakWorldDelta *delta = break_world_delta_diff(first, second);
    ASSERT_NOT_NULL(delta);
    ASSERT_EQ(break_world_delta_apply(apply_world, delta), BREAK_DELTA_BASE_MISMATCH);
    ASSERT_EQ(break_world_entity_count(apply_world), 1u);

    break_world_delta_release(delta);
    break_world_snapshot_release(second);
    break_world_snapshot_release(first);
    world_destroy(apply_world);
    world_destroy(second_world);
    world_destroy(first_world);
    break_schema_registry_destroy(schemas);
}

static World *make_world_with_positions(u32 count) {
    World *world = world_create();
    if (!world) return NULL;
    world_register_component(world, COMP_POSITION, sizeof(Position));
    for (u32 i = 0u; i < count; ++i) {
        Entity entity = world_create_entity(world);
        Position *position = (Position *)world_add_component(world, entity, COMP_POSITION);
        if (!position) {
            world_destroy(world);
            return NULL;
        }
        position->x = (float)(i + 1u);
    }
    return world;
}

static void check_record_rejected_before_mutation(u32 base_count, u32 target_count,
                                                  Entity destroyed,
                                                  BreakWorldDeltaRecordKind extra_kind,
                                                  Entity extra_entity) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *base_world = make_world_with_positions(base_count);
    World *target_world = make_world_with_positions(target_count);
    ASSERT_NOT_NULL(base_world);
    ASSERT_NOT_NULL(target_world);
    if (destroyed.index != 0u) world_destroy_entity(target_world, destroyed);
    BreakWorldSnapshot *base = break_world_snapshot_build(base_world, schemas, 1u);
    BreakWorldSnapshot *target = break_world_snapshot_build(target_world, schemas, 2u);
    BreakWorldDelta *bad = break_world_delta_diff(base, target);
    BreakWorldDelta *good = break_world_delta_diff(base, target);
    ASSERT_NOT_NULL(bad);
    ASSERT_NOT_NULL(good);
    ASSERT_TRUE(break_world_delta_test_append_entity_record(bad, extra_kind, extra_entity));

    break_world_delta_test_fail_after_mutation(1u);
    ASSERT_EQ(break_world_delta_apply(base_world, bad), BREAK_DELTA_APPLY_FAILED);
    ASSERT_EQ(break_world_delta_apply(base_world, good), BREAK_DELTA_APPLY_FAILED);
    break_world_delta_test_fail_after_mutation(0u);
    ASSERT_EQ(break_world_entity_count(base_world), base_count);
    ASSERT_EQ(break_world_delta_apply(base_world, good), BREAK_DELTA_OK);

    break_world_delta_release(good);
    break_world_delta_release(bad);
    break_world_snapshot_release(target);
    break_world_snapshot_release(base);
    world_destroy(target_world);
    world_destroy(base_world);
    break_schema_registry_destroy(schemas);
}

TEST(snapshot_delta_rejects_create_of_index_live_after_destroys_before_mutation) {
    check_record_rejected_before_mutation(2u, 2u, (Entity){1u, 1u}, BREAK_DELTA_ENTITY_CREATE,
                                          (Entity){2u, 5u});
}

TEST(snapshot_delta_rejects_duplicate_destroy_before_mutation) {
    check_record_rejected_before_mutation(2u, 2u, (Entity){1u, 1u}, BREAK_DELTA_ENTITY_DESTROY,
                                          (Entity){1u, 1u});
}

TEST(snapshot_delta_rejects_create_of_handle_destroyed_in_same_packet_before_mutation) {
    check_record_rejected_before_mutation(2u, 2u, (Entity){1u, 1u}, BREAK_DELTA_ENTITY_CREATE,
                                          (Entity){1u, 1u});
}

TEST(snapshot_delta_rejects_duplicate_create_before_mutation) {
    check_record_rejected_before_mutation(1u, 2u, ENTITY_NULL, BREAK_DELTA_ENTITY_CREATE,
                                          (Entity){2u, 2u});
}

TEST(snapshot_delta_rejects_out_of_range_create_before_mutation) {
    check_record_rejected_before_mutation(1u, 2u, ENTITY_NULL, BREAK_DELTA_ENTITY_CREATE,
                                          (Entity){0u, 1u});
    check_record_rejected_before_mutation(1u, 2u, ENTITY_NULL, BREAK_DELTA_ENTITY_CREATE,
                                          (Entity){3u, 0u});
    check_record_rejected_before_mutation(1u, 2u, ENTITY_NULL, BREAK_DELTA_ENTITY_CREATE,
                                          (Entity){(u32)ECS_MAX_ENTITIES, 1u});
}

static bool keep_position_below(void *user, const BreakWorldSnapshot *snapshot, Entity entity) {
    const void *bytes = NULL;
    usize size = 0u;
    if (!break_world_snapshot_component_bytes(snapshot, entity, COMP_POSITION, &bytes, &size)) {
        return false;
    }
    return ((const Position *)bytes)->x < *(const float *)user;
}

static Entity spawn_position(World *world, float x) {
    Entity entity = world_create_entity(world);
    Position *position = (Position *)world_add_component(world, entity, COMP_POSITION);
    if (!position) return ENTITY_NULL;
    position->x = x;
    return entity;
}

static bool set_position_x(World *world, Entity entity, float x) {
    Position *position = (Position *)world_get_component(world, entity, COMP_POSITION);
    if (!position) return false;
    position->x = x;
    return true;
}

static BreakWorldSnapshot *filtered_view(World *world, const BreakComponentSchemaRegistry *schemas,
                                         u64 tick, float limit) {
    BreakWorldSnapshot *full = break_world_snapshot_build(world, schemas, tick);
    BreakWorldSnapshot *view = full ? break_world_snapshot_filter(full, keep_position_below,
                                                                  &limit)
                                    : NULL;
    break_world_snapshot_release(full);
    return view;
}

static BreakDeltaApplyResult apply_view_delta(World *client, const BreakWorldSnapshot *base,
                                              const BreakWorldSnapshot *target) {
    BreakWorldDelta *delta = break_world_delta_diff(base, target);
    BreakDeltaApplyResult result;
    if (!delta) return BREAK_DELTA_INVALID;
    result = break_world_delta_apply(client, delta);
    break_world_delta_release(delta);
    return result;
}

static bool client_matches_view(World *client, const BreakComponentSchemaRegistry *schemas,
                                const BreakWorldSnapshot *view) {
    BreakWorldSnapshot *built = break_world_snapshot_build(client, schemas,
                                                           break_world_snapshot_tick(view));
    bool same = built && break_world_snapshot_hash(built) == break_world_snapshot_hash(view);
    break_world_snapshot_release(built);
    return same;
}

static bool client_from_full(World *client, const BreakComponentSchemaRegistry *schemas,
                             const BreakWorldSnapshot *snapshot) {
    usize entity_count = break_world_snapshot_entity_count(snapshot);
    usize count = 0u;
    BreakWorldDeltaWire message;
    BreakWorldSnapshot *rebuilt = NULL;
    BreakWorldDeltaWireResult result;
    memset(&message, 0, sizeof(message));
    message.kind = BREAK_WORLD_DELTA_WIRE_FULL;
    message.schema_hash = break_world_snapshot_schema_hash(snapshot);
    message.level_generation = 1u;
    message.target_snapshot_id = break_world_snapshot_id(snapshot);
    message.target_tick = break_world_snapshot_tick(snapshot);
    message.records = calloc(entity_count * 2u + 1u, sizeof(*message.records));
    if (!message.records) return false;
    for (usize i = 0u; i < entity_count; ++i) {
        Entity entity = break_world_snapshot_entity_at(snapshot, i);
        const void *bytes = NULL;
        usize size = 0u;
        message.records[count].kind = BREAK_DELTA_ENTITY_CREATE;
        message.records[count++].entity = entity;
        if (break_world_snapshot_component_bytes(snapshot, entity, COMP_POSITION, &bytes, &size)) {
            message.records[count].kind = BREAK_DELTA_COMPONENT_ADD;
            message.records[count].entity = entity;
            message.records[count].component = COMP_POSITION;
            message.records[count].bytes = bytes;
            message.records[count++].size = size;
        }
    }
    message.record_count = (u32)count;
    result = break_world_delta_wire_apply_full(&message, schemas, 1u, client, &rebuilt);
    break_world_snapshot_release(rebuilt);
    free(message.records);
    return result == BREAK_WORLD_DELTA_WIRE_OK;
}

TEST(filtered_view_entity_leaves_and_reenters_as_deltas) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *server = world_create();
    World *client = world_create();
    ASSERT_NOT_NULL(server);
    ASSERT_NOT_NULL(client);
    world_register_component(server, COMP_POSITION, sizeof(Position));
    world_register_component(client, COMP_POSITION, sizeof(Position));
    BreakWorldSnapshot *empty = break_world_snapshot_build(client, schemas, 0u);
    ASSERT_NOT_NULL(empty);
    (void)spawn_position(server, 1.0f);
    Entity roamer = spawn_position(server, 2.0f);
    ASSERT_EQ(roamer.index, 2u);

    BreakWorldSnapshot *view1 = filtered_view(server, schemas, 1u, 10.0f);
    ASSERT_NOT_NULL(view1);
    ASSERT_EQ(break_world_snapshot_entity_count(view1), 2u);
    ASSERT_EQ(apply_view_delta(client, empty, view1), BREAK_DELTA_OK);
    ASSERT_TRUE(client_matches_view(client, schemas, view1));

    ASSERT_TRUE(set_position_x(server, roamer, 50.0f));
    BreakWorldSnapshot *view2 = filtered_view(server, schemas, 2u, 10.0f);
    ASSERT_NOT_NULL(view2);
    ASSERT_EQ(break_world_snapshot_entity_count(view2), 1u);
    ASSERT_EQ(apply_view_delta(client, view1, view2), BREAK_DELTA_OK);
    ASSERT_TRUE(client_matches_view(client, schemas, view2));

    ASSERT_TRUE(set_position_x(server, roamer, 3.0f));
    BreakWorldSnapshot *view3 = filtered_view(server, schemas, 3u, 10.0f);
    ASSERT_NOT_NULL(view3);
    ASSERT_EQ(break_world_snapshot_entity_count(view3), 2u);
    ASSERT_EQ(apply_view_delta(client, view2, view3), BREAK_DELTA_OK);
    ASSERT_TRUE(client_matches_view(client, schemas, view3));
    ASSERT_TRUE(world_entity_exists(client, roamer));

    break_world_snapshot_release(view3);
    break_world_snapshot_release(view2);
    break_world_snapshot_release(view1);
    break_world_snapshot_release(empty);
    world_destroy(client);
    world_destroy(server);
    break_schema_registry_destroy(schemas);
}

TEST(filtered_view_first_enter_at_full_gap_index_applies_as_delta) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *server = world_create();
    World *client = world_create();
    ASSERT_NOT_NULL(server);
    ASSERT_NOT_NULL(client);
    world_register_component(server, COMP_POSITION, sizeof(Position));
    world_register_component(client, COMP_POSITION, sizeof(Position));
    (void)spawn_position(server, 1.0f);
    Entity hidden = spawn_position(server, 50.0f);
    (void)spawn_position(server, 2.0f);
    ASSERT_EQ(hidden.index, 2u);

    BreakWorldSnapshot *view1 = filtered_view(server, schemas, 1u, 10.0f);
    ASSERT_NOT_NULL(view1);
    ASSERT_EQ(break_world_snapshot_entity_count(view1), 2u);
    ASSERT_FALSE(break_world_snapshot_has_entity(view1, hidden));
    ASSERT_TRUE(client_from_full(client, schemas, view1));
    ASSERT_TRUE(client_matches_view(client, schemas, view1));

    ASSERT_TRUE(set_position_x(server, hidden, 3.0f));
    BreakWorldSnapshot *view2 = filtered_view(server, schemas, 2u, 10.0f);
    ASSERT_NOT_NULL(view2);
    ASSERT_EQ(break_world_snapshot_entity_count(view2), 3u);
    ASSERT_EQ(apply_view_delta(client, view1, view2), BREAK_DELTA_OK);
    ASSERT_TRUE(client_matches_view(client, schemas, view2));
    ASSERT_TRUE(world_entity_exists(client, hidden));

    Entity local = world_create_entity(client);
    ASSERT_NEQ(local.index, 0u);
    ASSERT_TRUE(local.index > 3u);

    break_world_snapshot_release(view2);
    break_world_snapshot_release(view1);
    world_destroy(client);
    world_destroy(server);
    break_schema_registry_destroy(schemas);
}

TEST(filtered_view_two_entities_reenter_in_one_delta) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *server = world_create();
    World *client = world_create();
    ASSERT_NOT_NULL(server);
    ASSERT_NOT_NULL(client);
    world_register_component(server, COMP_POSITION, sizeof(Position));
    world_register_component(client, COMP_POSITION, sizeof(Position));
    BreakWorldSnapshot *empty = break_world_snapshot_build(client, schemas, 0u);
    ASSERT_NOT_NULL(empty);
    (void)spawn_position(server, 1.0f);
    Entity first = spawn_position(server, 2.0f);
    Entity second = spawn_position(server, 3.0f);

    BreakWorldSnapshot *view1 = filtered_view(server, schemas, 1u, 10.0f);
    ASSERT_NOT_NULL(view1);
    ASSERT_EQ(apply_view_delta(client, empty, view1), BREAK_DELTA_OK);

    ASSERT_TRUE(set_position_x(server, first, 50.0f));
    ASSERT_TRUE(set_position_x(server, second, 60.0f));
    BreakWorldSnapshot *view2 = filtered_view(server, schemas, 2u, 10.0f);
    ASSERT_NOT_NULL(view2);
    ASSERT_EQ(break_world_snapshot_entity_count(view2), 1u);
    ASSERT_EQ(apply_view_delta(client, view1, view2), BREAK_DELTA_OK);

    ASSERT_TRUE(set_position_x(server, first, 4.0f));
    ASSERT_TRUE(set_position_x(server, second, 5.0f));
    BreakWorldSnapshot *view3 = filtered_view(server, schemas, 3u, 10.0f);
    ASSERT_NOT_NULL(view3);
    ASSERT_EQ(break_world_snapshot_entity_count(view3), 3u);
    ASSERT_EQ(apply_view_delta(client, view2, view3), BREAK_DELTA_OK);
    ASSERT_TRUE(client_matches_view(client, schemas, view3));
    ASSERT_TRUE(world_entity_exists(client, first));
    ASSERT_TRUE(world_entity_exists(client, second));

    break_world_snapshot_release(view3);
    break_world_snapshot_release(view2);
    break_world_snapshot_release(view1);
    break_world_snapshot_release(empty);
    world_destroy(client);
    world_destroy(server);
    break_schema_registry_destroy(schemas);
}

static BreakWorldDeltaWireResult rebuild_delta_message(World *client,
                                                       const BreakComponentSchemaRegistry *schemas,
                                                       const BreakWorldSnapshot *base,
                                                       const BreakWorldDelta *delta,
                                                       u64 *out_target_id) {
    usize count = break_world_delta_record_count(delta);
    BreakWorldDeltaWire message;
    BreakWorldSnapshot *rebuilt = NULL;
    BreakWorldDeltaWireResult result;
    memset(&message, 0, sizeof(message));
    message.kind = BREAK_WORLD_DELTA_WIRE_DELTA;
    message.schema_hash = break_world_delta_target_schema_hash(delta);
    message.level_generation = 1u;
    message.base_snapshot_id = break_world_delta_base_id(delta);
    message.target_snapshot_id = break_world_delta_target_id(delta);
    message.base_tick = break_world_delta_base_tick(delta);
    message.target_tick = break_world_delta_target_tick(delta);
    message.record_count = (u32)count;
    message.records = calloc(count ? count : 1u, sizeof(*message.records));
    if (!message.records) return BREAK_WORLD_DELTA_WIRE_INVALID;
    for (usize i = 0u; i < count; ++i) {
        if (!break_world_delta_record_at(delta, i, &message.records[i])) {
            free(message.records);
            return BREAK_WORLD_DELTA_WIRE_INVALID;
        }
    }
    result = break_world_delta_wire_rebuild(&message, client, base, schemas, 1u, &rebuilt);
    *out_target_id = rebuilt ? break_world_snapshot_id(rebuilt) : 0u;
    break_world_snapshot_release(rebuilt);
    free(message.records);
    return result;
}

TEST(filtered_view_first_enter_beyond_client_entity_count_applies_as_delta) {
    BreakComponentSchemaRegistry *schemas = make_schemas();
    register_position(schemas);
    World *server = world_create();
    World *client = world_create();
    ASSERT_NOT_NULL(server);
    ASSERT_NOT_NULL(client);
    world_register_component(server, COMP_POSITION, sizeof(Position));
    world_register_component(client, COMP_POSITION, sizeof(Position));
    BreakWorldSnapshot *empty = break_world_snapshot_build(client, schemas, 0u);
    ASSERT_NOT_NULL(empty);
    Entity visible = spawn_position(server, 1.0f);
    Entity far = ENTITY_NULL;
    for (u32 i = 0u; i < 4u; ++i) far = spawn_position(server, 50.0f);
    ASSERT_EQ(visible.index, 1u);
    ASSERT_EQ(far.index, 5u);
    ASSERT_EQ(far.generation, 1u);

    BreakWorldSnapshot *view1 = filtered_view(server, schemas, 1u, 10.0f);
    ASSERT_NOT_NULL(view1);
    ASSERT_EQ(break_world_snapshot_entity_count(view1), 1u);
    ASSERT_EQ(apply_view_delta(client, empty, view1), BREAK_DELTA_OK);
    ASSERT_EQ(client->entity_count, 2u);

    ASSERT_TRUE(set_position_x(server, far, 2.0f));
    BreakWorldSnapshot *view2 = filtered_view(server, schemas, 2u, 10.0f);
    ASSERT_NOT_NULL(view2);
    ASSERT_EQ(break_world_snapshot_entity_count(view2), 2u);
    BreakWorldDelta *delta = break_world_delta_diff(view1, view2);
    ASSERT_NOT_NULL(delta);
    u64 rebuilt_id = 0u;
    ASSERT_EQ(rebuild_delta_message(client, schemas, view1, delta, &rebuilt_id),
              BREAK_WORLD_DELTA_WIRE_OK);
    ASSERT_EQ(rebuilt_id, break_world_snapshot_id(view2));
    ASSERT_EQ(client->entity_count, 2u);
    ASSERT_EQ(break_world_delta_apply(client, delta), BREAK_DELTA_OK);
    break_world_delta_release(delta);
    ASSERT_TRUE(client_matches_view(client, schemas, view2));
    ASSERT_TRUE(world_entity_exists(client, far));

    usize live_before = break_world_entity_count(client);
    Entity local = world_create_entity(client);
    ASSERT_NEQ(local.index, 0u);
    ASSERT_NEQ(local.index, visible.index);
    ASSERT_NEQ(local.index, far.index);
    ASSERT_TRUE(world_entity_exists(client, local));
    ASSERT_TRUE(world_entity_exists(client, visible));
    ASSERT_TRUE(world_entity_exists(client, far));
    ASSERT_EQ(break_world_entity_count(client), live_before + 1u);

    break_world_snapshot_release(view2);
    break_world_snapshot_release(view1);
    break_world_snapshot_release(empty);
    world_destroy(client);
    world_destroy(server);
    break_schema_registry_destroy(schemas);
}

TEST(aoi_returns_deterministic_enter_stay_leave_sets) {
    BreakSpatialIndex *index = break_spatial_index_create(8.0f);
    BreakWitness witness = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f},
                           {0.0f, 0.0f, 0.0f}, 10.0f, 0u, 1u};
    BreakReplicationObject object = {0x11u, 0x22u, {5.0f, 0.0f, 0.0f}, 0u, 0u};
    BreakAoIScope previous = {0};
    BreakAoIResult result = {0};

    ASSERT_NOT_NULL(index);
    ASSERT_TRUE(break_spatial_index_insert(index, &object));
    ASSERT_TRUE(break_aoi_compute(index, &witness, 1u, &previous, &result));
    ASSERT_EQ(result.enter_count, 1u);
    ASSERT_EQ(result.enter[0], object.entity_id);
    break_aoi_result_clear(&result);
    ASSERT_TRUE(break_aoi_scope_assign(&previous, &object.entity_id, 1u));

    witness.position[0] = 100.0f;
    ASSERT_TRUE(break_aoi_compute(index, &witness, 1u, &previous, &result));
    ASSERT_EQ(result.leave_count, 1u);
    ASSERT_EQ(result.leave[0], object.entity_id);
    break_aoi_result_clear(&result);
    break_aoi_scope_clear(&previous);
    break_spatial_index_destroy(index);
}

TEST(aoi_leave_sorts_by_priority_then_id) {
    BreakSpatialIndex *index = break_spatial_index_create(8.0f);
    BreakWitness witness = {{100.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f},
                           {0.0f, 0.0f, 0.0f}, 1.0f, 0u, 1u};
    BreakReplicationObject low = {1u, 0u, {0.0f, 0.0f, 0.0f}, 0u, 1u};
    BreakReplicationObject high_id = {3u, 0u, {0.0f, 0.0f, 0.0f}, 0u, 5u};
    BreakReplicationObject high = {2u, 0u, {0.0f, 0.0f, 0.0f}, 0u, 5u};
    BreakAoIEntityId previous_ids[] = {low.entity_id, high_id.entity_id, high.entity_id};
    BreakAoIScope previous = {0};
    BreakAoIResult result = {0};

    ASSERT_NOT_NULL(index);
    ASSERT_TRUE(break_spatial_index_insert(index, &low));
    ASSERT_TRUE(break_spatial_index_insert(index, &high_id));
    ASSERT_TRUE(break_spatial_index_insert(index, &high));
    ASSERT_TRUE(break_aoi_scope_assign(&previous, previous_ids, 3u));
    ASSERT_TRUE(break_aoi_compute(index, &witness, 1u, &previous, &result));
    ASSERT_EQ(result.enter_count, 0u);
    ASSERT_EQ(result.stay_count, 0u);
    ASSERT_EQ(result.leave_count, 3u);
    ASSERT_EQ(result.leave[0], high.entity_id);
    ASSERT_EQ(result.leave[1], high_id.entity_id);
    ASSERT_EQ(result.leave[2], low.entity_id);

    break_aoi_result_clear(&result);
    break_aoi_scope_clear(&previous);
    break_spatial_index_destroy(index);
}

TEST(aoi_unions_multiple_witnesses_and_sorts_by_priority_then_id) {
    BreakSpatialIndex *index = break_spatial_index_create(8.0f);
    BreakWitness witnesses[2] = {
        {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, 2.0f, 0u, 9u},
        {{20.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, 2.0f, 0u, 9u}
    };
    BreakReplicationObject low = {3u, 0u, {20.0f, 0.0f, 0.0f}, 0u, 1u};
    BreakReplicationObject high = {9u, 0u, {0.0f, 0.0f, 0.0f}, 0u, 5u};
    BreakAoIResult result = {0};

    ASSERT_TRUE(break_spatial_index_insert(index, &low));
    ASSERT_TRUE(break_spatial_index_insert(index, &high));
    ASSERT_TRUE(break_aoi_compute(index, witnesses, 2u, NULL, &result));
    ASSERT_EQ(result.enter_count, 2u);
    ASSERT_EQ(result.enter[0], 9u);
    ASSERT_EQ(result.enter[1], 3u);
    break_aoi_result_clear(&result);
    break_spatial_index_destroy(index);
}

TEST(aoi_always_relevant_does_not_bypass_owner_only_and_deduplicates_scope) {
    BreakSpatialIndex *index = break_spatial_index_create(8.0f);
    BreakWitness witness = {{100.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, 1.0f, 0u, 1u};
    BreakReplicationObject owner_only = {7u, 2u, {0.0f, 0.0f, 0.0f}, BREAK_AOI_OBJECT_ALWAYS_RELEVANT | BREAK_AOI_OBJECT_OWNER_ONLY, 0u};
    BreakReplicationObject dormant = {8u, 1u, {100.0f, 0.0f, 0.0f}, BREAK_AOI_OBJECT_DORMANT, 0u};
    BreakAoIEntityId duplicate_ids[] = {7u, 7u, 8u};
    BreakAoIScope previous = {0};
    BreakAoIResult result = {0};

    ASSERT_TRUE(break_spatial_index_insert(index, &owner_only));
    ASSERT_TRUE(break_spatial_index_insert(index, &dormant));
    ASSERT_TRUE(break_aoi_scope_assign(&previous, duplicate_ids, 3u));
    ASSERT_EQ(previous.count, 2u);
    ASSERT_TRUE(break_aoi_compute(index, &witness, 1u, &previous, &result));
    ASSERT_EQ(result.enter_count, 0u);
    ASSERT_EQ(result.stay_count, 0u);
    ASSERT_EQ(result.leave_count, 2u);
    ASSERT_EQ(result.leave[0], 7u);
    ASSERT_EQ(result.leave[1], 8u);
    break_aoi_result_clear(&result);
    break_aoi_scope_clear(&previous);
    break_spatial_index_destroy(index);
}

TEST(aoi_duplicate_witness_hits_emit_one_candidate_and_equal_priority_uses_id) {
    BreakSpatialIndex *index = break_spatial_index_create(4.0f);
    BreakWitness witnesses[2] = {
        {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, 10.0f, 0u, 1u},
        {{1.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, 10.0f, 0u, 1u}
    };
    BreakReplicationObject first = {2u, 0u, {0.0f, 0.0f, 0.0f}, 0u, 4u};
    BreakReplicationObject second = {1u, 0u, {0.0f, 0.0f, 0.0f}, 0u, 4u};
    BreakAoIResult result = {0};
    ASSERT_TRUE(break_spatial_index_insert(index, &first));
    ASSERT_TRUE(break_spatial_index_insert(index, &second));
    ASSERT_TRUE(break_aoi_compute(index, witnesses, 2u, NULL, &result));
    ASSERT_EQ(result.enter_count, 2u);
    ASSERT_EQ(result.enter[0], 1u);
    ASSERT_EQ(result.enter[1], 2u);
    break_aoi_result_clear(&result);
    break_spatial_index_destroy(index);
}

TEST(aoi_rejects_non_finite_and_negative_inputs) {
    BreakReplicationObject object = {1u, 0u, {0.0f, 0.0f, 0.0f}, 0u, 0u};
    BreakWitness witness = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, 1.0f, 0u, 1u};
    BreakAoIResult result = {0};
    BreakSpatialIndex *index = break_spatial_index_create(1.0f);
    ASSERT_TRUE(index != NULL);
    object.position[0] = NAN;
    ASSERT_FALSE(break_spatial_index_insert(index, &object));
    object.position[0] = 0.0f;
    witness.radius = -1.0f;
    ASSERT_FALSE(break_aoi_compute(index, &witness, 1u, NULL, &result));
    witness.radius = INFINITY;
    ASSERT_FALSE(break_aoi_compute(index, &witness, 1u, NULL, &result));
    witness.radius = 1.0f;
    witness.enter_hysteresis = -1.0f;
    ASSERT_FALSE(break_aoi_compute(index, &witness, 1u, NULL, &result));
    break_aoi_result_clear(&result);
    break_spatial_index_destroy(index);
}

TEST(aoi_update_moves_object_between_grid_cells) {
    BreakSpatialIndex *index = break_spatial_index_create(1.0f);
    BreakWitness witness = {{10.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, 0.25f, 0u, 1u};
    BreakReplicationObject object = {55u, 0u, {0.0f, 0.0f, 0.0f}, 0u, 0u};
    BreakAoIResult result = {0};
    ASSERT_TRUE(break_spatial_index_insert(index, &object));
    object.position[0] = 10.0f;
    ASSERT_TRUE(break_spatial_index_insert(index, &object));
    ASSERT_TRUE(break_aoi_compute(index, &witness, 1u, NULL, &result));
    ASSERT_EQ(result.enter_count, 1u);
    ASSERT_EQ(result.enter[0], object.entity_id);
    break_aoi_result_clear(&result);
    break_spatial_index_destroy(index);
}

TEST(aoi_remove_non_last_entry_keeps_swapped_entry_queryable) {
    BreakSpatialIndex *index = break_spatial_index_create(1.0f);
    BreakWitness witness = {{20.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 0.0f}, 0.5f, 0u, 1u};
    BreakReplicationObject removed = {60u, 0u, {0.0f, 0.0f, 0.0f}, 0u, 0u};
    BreakReplicationObject kept = {61u, 0u, {20.0f, 0.0f, 0.0f}, 0u, 0u};
    BreakAoIResult result = {0};
    ASSERT_TRUE(break_spatial_index_insert(index, &removed));
    ASSERT_TRUE(break_spatial_index_insert(index, &kept));
    ASSERT_TRUE(break_spatial_index_remove(index, removed.entity_id));
    ASSERT_TRUE(break_aoi_compute(index, &witness, 1u, NULL, &result));
    ASSERT_EQ(result.enter_count, 1u);
    ASSERT_EQ(result.enter[0], kept.entity_id);
    break_aoi_result_clear(&result);
    break_spatial_index_destroy(index);
}

TEST(aoi_rejects_invalid_shape_and_safe_extreme_sphere) {
    BreakSpatialIndex *index = break_spatial_index_create(1.0e30f);
    BreakReplicationObject object = {56u, 0u, {0.0f, 0.0f, 0.0f}, 0u, 0u};
    BreakWitness witness = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, FLT_MAX, 0u, 1u};
    BreakAoIResult result = {0};
    ASSERT_TRUE(break_spatial_index_insert(index, &object));
    witness.shape = (BreakAoIShape)99;
    ASSERT_FALSE(break_aoi_compute(index, &witness, 1u, NULL, &result));
    witness.shape = BREAK_AOI_SHAPE_SPHERE;
    ASSERT_TRUE(break_aoi_compute(index, &witness, 1u, NULL, &result));
    ASSERT_EQ(result.enter_count, 1u);
    break_aoi_result_clear(&result);
    break_spatial_index_destroy(index);
}

TEST(aoi_hysteresis_leave_margin_keeps_previous_scope_across_candidate_cells) {
    BreakSpatialIndex *index = break_spatial_index_create(4.0f);
    BreakWitness witness = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, 0.0f, 0u, 1u};
    BreakReplicationObject object = {5u, 0u, {5.0f, 0.0f, 0.0f}, 0u, 0u};
    BreakAoIScope previous = {0};
    BreakAoIResult result = {0};

    witness.shape = BREAK_AOI_SHAPE_AABB;
    witness.half_extents[0] = 1.0f;
    witness.half_extents[1] = 1.0f;
    witness.half_extents[2] = 1.0f;
    witness.enter_hysteresis = 0.0f;
    witness.leave_hysteresis = 5.0f;
    ASSERT_TRUE(break_spatial_index_insert(index, &object));
    ASSERT_TRUE(break_aoi_scope_assign(&previous, &object.entity_id, 1u));
    ASSERT_TRUE(break_aoi_compute(index, &witness, 1u, &previous, &result));
    ASSERT_EQ(result.enter_count, 0u);
    ASSERT_EQ(result.stay_count, 1u);
    ASSERT_EQ(result.stay[0], object.entity_id);
    ASSERT_EQ(result.leave_count, 0u);

    break_aoi_result_clear(&result);
    break_aoi_scope_clear(&previous);
    break_spatial_index_destroy(index);
}

TEST(aoi_zero_witness_always_relevant_requires_owner_for_owner_only) {
    BreakSpatialIndex *index = break_spatial_index_create(4.0f);
    BreakReplicationObject always = {6u, 99u, {100.0f, 0.0f, 0.0f}, BREAK_AOI_OBJECT_ALWAYS_RELEVANT, 0u};
    BreakReplicationObject owner_only = {7u, 99u, {100.0f, 0.0f, 0.0f}, BREAK_AOI_OBJECT_ALWAYS_RELEVANT | BREAK_AOI_OBJECT_OWNER_ONLY, 0u};
    BreakAoIResult result = {0};

    ASSERT_TRUE(break_spatial_index_insert(index, &always));
    ASSERT_TRUE(break_spatial_index_insert(index, &owner_only));
    ASSERT_TRUE(break_aoi_compute(index, NULL, 0u, NULL, &result));
    ASSERT_EQ(result.enter_count, 1u);
    ASSERT_EQ(result.enter[0], always.entity_id);
    ASSERT_EQ(result.stay_count, 0u);
    ASSERT_EQ(result.leave_count, 0u);

    break_aoi_result_clear(&result);
    break_spatial_index_destroy(index);
}

TEST(aoi_supports_shape_candidates_and_hysteresis) {
    BreakSpatialIndex *index = break_spatial_index_create(4.0f);
    BreakWitness witness = {{0.0f, 0.0f, 0.0f}, {0.0f, 0.0f, 1.0f}, {0.0f, 0.0f, 0.0f}, 5.0f, 0u, 1u};
    BreakReplicationObject object = {4u, 0u, {5.5f, 0.0f, 0.0f}, 0u, 0u};
    BreakAoIScope previous = {0};
    BreakAoIResult result = {0};

    witness.shape = BREAK_AOI_SHAPE_AABB;
    witness.half_extents[0] = 6.0f;
    witness.half_extents[1] = 1.0f;
    witness.half_extents[2] = 1.0f;
    witness.enter_hysteresis = 0.0f;
    witness.leave_hysteresis = 2.0f;
    ASSERT_TRUE(break_spatial_index_insert(index, &object));
    ASSERT_TRUE(break_aoi_compute(index, &witness, 1u, &previous, &result));
    ASSERT_EQ(result.enter_count, 1u);
    break_aoi_result_clear(&result);
    ASSERT_TRUE(break_aoi_scope_assign(&previous, &object.entity_id, 1u));
    witness.position[0] = 7.0f;
    ASSERT_TRUE(break_aoi_compute(index, &witness, 1u, &previous, &result));
    ASSERT_EQ(result.stay_count, 1u);
    break_aoi_result_clear(&result);
    break_aoi_scope_clear(&previous);
    break_spatial_index_destroy(index);
}

TEST_MAIN_BEGIN()
    RUN_TEST(snapshot_delta_classifies_entity_and_component_changes);
    RUN_TEST(schema_hash_is_canonical_across_registration_order);
    RUN_TEST(snapshot_delta_rejects_malformed_component_without_mutation);
    RUN_TEST(snapshot_delta_apply_is_idempotent_after_success);
    RUN_TEST(snapshot_delta_apply_simulates_destroy_before_create_reuse);
    RUN_TEST(snapshot_delta_rejects_tampered_payload_before_mutation);
    RUN_TEST(snapshot_delta_rejects_non_increasing_tick_before_mutation);
    RUN_TEST(snapshot_delta_rejects_schema_mismatch_before_mutation);
    RUN_TEST(snapshot_delta_rolls_back_when_mutation_fault_is_injected);
    RUN_TEST(snapshot_delta_rolls_back_archetype_migration_after_fault);
    RUN_TEST(snapshot_delta_rolls_back_after_final_validation_failure);
    RUN_TEST(snapshot_delta_rejects_wrong_base_before_world_mutation);
    RUN_TEST(filtered_view_entity_leaves_and_reenters_as_deltas);
    RUN_TEST(filtered_view_first_enter_at_full_gap_index_applies_as_delta);
    RUN_TEST(filtered_view_two_entities_reenter_in_one_delta);
    RUN_TEST(filtered_view_first_enter_beyond_client_entity_count_applies_as_delta);
    RUN_TEST(snapshot_delta_rejects_create_of_index_live_after_destroys_before_mutation);
    RUN_TEST(snapshot_delta_rejects_duplicate_destroy_before_mutation);
    RUN_TEST(snapshot_delta_rejects_create_of_handle_destroyed_in_same_packet_before_mutation);
    RUN_TEST(snapshot_delta_rejects_duplicate_create_before_mutation);
    RUN_TEST(snapshot_delta_rejects_out_of_range_create_before_mutation);
    RUN_TEST(aoi_returns_deterministic_enter_stay_leave_sets);
    RUN_TEST(aoi_leave_sorts_by_priority_then_id);
    RUN_TEST(aoi_unions_multiple_witnesses_and_sorts_by_priority_then_id);
    RUN_TEST(aoi_always_relevant_does_not_bypass_owner_only_and_deduplicates_scope);
    RUN_TEST(aoi_duplicate_witness_hits_emit_one_candidate_and_equal_priority_uses_id);
    RUN_TEST(aoi_rejects_non_finite_and_negative_inputs);
    RUN_TEST(aoi_update_moves_object_between_grid_cells);
    RUN_TEST(aoi_remove_non_last_entry_keeps_swapped_entry_queryable);
    RUN_TEST(aoi_rejects_invalid_shape_and_safe_extreme_sphere);
    RUN_TEST(aoi_supports_shape_candidates_and_hysteresis);
    RUN_TEST(aoi_hysteresis_leave_margin_keeps_previous_scope_across_candidate_cells);
    RUN_TEST(aoi_zero_witness_always_relevant_requires_owner_for_owner_only);
    RUN_TEST(schema_registration_rejects_out_of_range_component_id);
    RUN_TEST(schema_registration_rejects_component_id_zero);
    RUN_TEST(schema_registration_accepts_valid_schema_and_supports_lookup);
    RUN_TEST(schema_registration_rejects_duplicate_component_id);
    RUN_TEST(schema_registration_rejects_zero_size_and_invalid_alignment);
    RUN_TEST(schema_registration_rejects_pointer_component_as_raw_bytes);
    RUN_TEST(schema_hash_is_stable_for_same_registration_order_and_changes_on_schema_change);
    RUN_TEST(snapshot_contains_generation_aware_entity_identity);
    RUN_TEST(snapshot_deep_copy_is_immune_to_world_mutation);
    RUN_TEST(snapshot_entity_order_and_hash_are_deterministic);
    RUN_TEST(snapshot_retain_release_keeps_reader_alive_until_final_release);
    RUN_TEST(snapshot_rejects_unregistered_or_unsupported_component_bytes);
TEST_MAIN_END()
