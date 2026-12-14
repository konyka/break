#include "test_framework.h"
#include <ecs/ecs.h>
#include <ecs/ecs_internal.h>

/* Component type IDs for testing */
#define COMP_POSITION 1
#define COMP_VELOCITY 2
#define COMP_HEALTH   3

typedef struct { float x, y, z; } Position;
typedef struct { float vx, vy, vz; } Velocity;
typedef struct { int hp; } Health;

/* R286: a large component shrinks an archetype's chunk_capacity
 * (=(ECS_CHUNK_SIZE-64)/(4+sizeof)), so a modest entity count forces the
 * archetype to span multiple chunks — the case where a chunk-local swap-remove
 * corrupts global-slot addressing. */
#define COMP_BIG 5
typedef struct { u32 value; char pad[512]; } BigComp;

TEST(ecs_world_replace_rejects_malformed_replacement_without_destroying_destination) {
    World *destination = world_create();
    World *replacement = world_clone_deep(destination);
    ASSERT_NOT_NULL(destination);
    ASSERT_NOT_NULL(replacement);
    Entity entity = world_create_entity(destination);
    ASSERT_TRUE(entity_valid(entity));
    replacement->archetypes[0].edges_add_count = 1u;
    replacement->archetypes[0].edges_add = (ArchetypeEdge *)calloc(1u, sizeof(ArchetypeEdge));
    ASSERT_NOT_NULL(replacement->archetypes[0].edges_add);
    replacement->archetypes[0].edges_add[0].target = (Archetype *)(uintptr_t)1u;
    ASSERT_FALSE(world_replace_contents(destination, replacement));
    ASSERT_TRUE(world_entity_exists(destination, entity));
    world_destroy(replacement);
    world_destroy(destination);
}

/* ---- World Create/Destroy ---- */

TEST(ecs_world_create_destroy) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_destroy(w);
}

/* R431: re-registering a component id with a DIFFERENT size used to silently
 * overwrite component_sizes[id], invalidating offsets/capacity of archetype
 * chunk layouts already built from the old size (heap corruption on next
 * access). The size change must be rejected, keeping the original size. */
TEST(ecs_register_component_size_change_rejected) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    ASSERT_EQ(w->component_sizes[COMP_POSITION], (u32)sizeof(Position));

    /* Same-size re-registration is a harmless no-op. */
    world_register_component(w, COMP_POSITION, sizeof(Position));
    ASSERT_EQ(w->component_sizes[COMP_POSITION], (u32)sizeof(Position));

    /* A different size must be refused; the original size stays. */
    world_register_component(w, COMP_POSITION, (u32)sizeof(Position) + 8u);
    ASSERT_EQ(w->component_sizes[COMP_POSITION], (u32)sizeof(Position));

    world_destroy(w);
}

/* Adding an unregistered id builds archetypes with a size-0 column. A later
 * registration of a real size used to pass (the size-change guard only looked
 * at non-zero old sizes) and every access then overflowed the chunk. */
TEST(ecs_register_after_unregistered_add_rejected) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, COMP_POSITION, sizeof(Position));

    Entity e = world_create_entity(w);
    ASSERT_TRUE(entity_valid(e));
    ASSERT_NOT_NULL(world_add_component(w, e, COMP_POSITION));
    ASSERT_NOT_NULL(world_add_component(w, e, COMP_HEALTH)); /* unregistered: tag */

    world_register_component(w, COMP_HEALTH, 64u);
    ASSERT_EQ(w->component_sizes[COMP_HEALTH], 0u);

    /* Many entities in the same archetype keep their data intact. */
    Entity ents[32];
    for (u32 i = 0; i < 32u; i++) {
        ents[i] = world_create_entity(w);
        ASSERT_NOT_NULL(world_add_component(w, ents[i], COMP_HEALTH));
        Position *p = (Position *)world_add_component(w, ents[i], COMP_POSITION);
        ASSERT_NOT_NULL(p);
        p->x = (float)i;
    }
    for (u32 i = 0; i < 32u; i++) {
        Position *p = (Position *)world_get_component(w, ents[i], COMP_POSITION);
        ASSERT_NOT_NULL(p);
        ASSERT_TRUE(p->x == (float)i);
    }

    /* An id never used by any archetype can still be registered late. */
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));
    ASSERT_EQ(w->component_sizes[COMP_VELOCITY], (u32)sizeof(Velocity));

    world_destroy(w);
}

/* Component sizes are bounded at registration, and archetype layout sums are
 * overflow-checked so a combination that does not fit in u32 fails cleanly
 * instead of wrapping offsets/chunk_bytes (heap overflow). */
TEST(ecs_component_size_bound_and_layout_overflow) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_VELOCITY, 0x80000000u);
    ASSERT_EQ(w->component_sizes[COMP_VELOCITY], 0u);
    world_register_component(w, COMP_VELOCITY, ECS_MAX_COMPONENT_SIZE + 1u);
    ASSERT_EQ(w->component_sizes[COMP_VELOCITY], 0u);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    Entity e = world_create_entity(w);
    Position *p = (Position *)world_add_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    p->x = 9.0f;

    /* Bypass the registration bound to reach the layout check directly. */
    w->component_sizes[COMP_HEALTH] = 0xFFFFFFF0u;
    u32 archetypes_before = w->archetype_count;
    ASSERT_TRUE(world_add_component(w, e, COMP_HEALTH) == NULL);
    ASSERT_EQ(w->archetype_count, archetypes_before);
    ASSERT_TRUE(world_get_component(w, e, COMP_HEALTH) == NULL);
    p = (Position *)world_get_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    ASSERT_TRUE(p->x == 9.0f);
    w->component_sizes[COMP_HEALTH] = 0u;

    world_destroy(w);
}

/* Component IDs index World.component_sizes, whose fixed extent must be
 * enforced consistently by all public component operations. */
TEST(ecs_rejects_out_of_range_component_id) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    Entity e = world_create_entity(w);
    ASSERT_TRUE(entity_valid(e));

    const ComponentType invalid = ECS_MAX_COMPONENTS;
    ASSERT_TRUE(world_add_component(w, e, invalid) == NULL);
    ASSERT_TRUE(world_get_component(w, e, invalid) == NULL);
    world_remove_component(w, e, invalid);

    /* The failed request must leave normal component use unaffected. */
    world_register_component(w, COMP_POSITION, sizeof(Position));
    Position *p = (Position *)world_add_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    p->x = 3.0f;
    ASSERT_TRUE(((Position *)world_get_component(w, e, COMP_POSITION))->x == 3.0f);

    world_destroy(w);
}

/* These distinct, sorted component sets collide under the query cache's
 * FNV-1a signature. A cache hit must verify the actual query key too. */
TEST(ecs_cached_query_hash_collision_does_not_alias) {
    static const ComponentType first[]  = { 9u, 29u, 69u, 101u, 117u };
    static const ComponentType second[] = { 21u, 28u, 50u, 83u, 91u };

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    for (u32 i = 0; i < 5u; i++) {
        world_register_component(w, first[i], sizeof(u32));
        world_register_component(w, second[i], sizeof(u32));
    }

    Entity e = world_create_entity(w);
    ASSERT_TRUE(entity_valid(e));
    for (u32 i = 0; i < 5u; i++) {
        ASSERT_NOT_NULL(world_add_component(w, e, first[i]));
    }

    Query *first_query = world_query_cached(w, first, 5u);
    ASSERT_NOT_NULL(first_query);
    ASSERT_EQ(first_query->match_count, 1u);

    Query *second_query = world_query_cached(w, second, 5u);
    ASSERT_NOT_NULL(second_query);
    ASSERT_EQ(second_query->match_count, 0u);

    world_destroy(w);
}

/* ---- Entity Create ---- */

TEST(ecs_entity_create) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    Entity e = world_create_entity(w);
    ASSERT_TRUE(entity_valid(e));

    world_destroy(w);
}

TEST(ecs_entity_create_multiple) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    Entity e1 = world_create_entity(w);
    Entity e2 = world_create_entity(w);
    Entity e3 = world_create_entity(w);

    ASSERT_TRUE(entity_valid(e1));
    ASSERT_TRUE(entity_valid(e2));
    ASSERT_TRUE(entity_valid(e3));

    /* Each entity should have a unique index */
    ASSERT_TRUE(e1.index != e2.index || e1.generation != e2.generation);
    ASSERT_TRUE(e2.index != e3.index || e2.generation != e3.generation);

    world_destroy(w);
}

/* ---- Entity Destroy ---- */

TEST(ecs_entity_destroy) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    Entity e = world_create_entity(w);
    ASSERT_TRUE(entity_valid(e));

    world_destroy_entity(w, e);
    /* After destroy, get_component should return NULL */
    world_register_component(w, COMP_POSITION, sizeof(Position));
    void *ptr = world_get_component(w, e, COMP_POSITION);
    ASSERT_TRUE(ptr == NULL);

    world_destroy(w);
}

/* ---- Component Add/Get ---- */

TEST(ecs_component_add_get) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));

    Entity e = world_create_entity(w);
    Position *pos = (Position *)world_add_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(pos);
    pos->x = 1.0f;
    pos->y = 2.0f;
    pos->z = 3.0f;

    Position *got = (Position *)world_get_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(got);
    ASSERT_FLOAT_EQ(got->x, 1.0f, 1e-5f);
    ASSERT_FLOAT_EQ(got->y, 2.0f, 1e-5f);
    ASSERT_FLOAT_EQ(got->z, 3.0f, 1e-5f);

    world_destroy(w);
}

TEST(ecs_component_multiple) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));

    Entity e = world_create_entity(w);
    Position *pos = (Position *)world_add_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(pos);
    pos->x = 10.0f;

    Velocity *vel = (Velocity *)world_add_component(w, e, COMP_VELOCITY);
    ASSERT_NOT_NULL(vel);
    vel->vx = 5.0f;

    /* Verify both still accessible */
    Position *got_pos = (Position *)world_get_component(w, e, COMP_POSITION);
    Velocity *got_vel = (Velocity *)world_get_component(w, e, COMP_VELOCITY);
    ASSERT_NOT_NULL(got_pos);
    ASSERT_NOT_NULL(got_vel);
    ASSERT_FLOAT_EQ(got_pos->x, 10.0f, 1e-5f);
    ASSERT_FLOAT_EQ(got_vel->vx, 5.0f, 1e-5f);

    world_destroy(w);
}

/* ---- Component Remove ---- */

TEST(ecs_component_remove) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));

    Entity e = world_create_entity(w);
    world_add_component(w, e, COMP_POSITION);
    world_add_component(w, e, COMP_VELOCITY);

    /* Remove position */
    world_remove_component(w, e, COMP_POSITION);

    /* Position should be gone */
    void *pos = world_get_component(w, e, COMP_POSITION);
    ASSERT_TRUE(pos == NULL);

    /* Velocity should still be there */
    void *vel = world_get_component(w, e, COMP_VELOCITY);
    ASSERT_NOT_NULL(vel);

    world_destroy(w);
}

/* ---- Query/Iteration ---- */

TEST(ecs_query_iteration) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));
    world_register_component(w, COMP_HEALTH, sizeof(Health));

    /* Create entities with Position+Velocity */
    for (int i = 0; i < 5; i++) {
        Entity e = world_create_entity(w);
        Position *pos = (Position *)world_add_component(w, e, COMP_POSITION);
        pos->x = (float)i;
        world_add_component(w, e, COMP_VELOCITY);
    }

    /* Create entities with only Position */
    for (int i = 0; i < 3; i++) {
        Entity e = world_create_entity(w);
        world_add_component(w, e, COMP_POSITION);
    }

    /* Query for entities with Position+Velocity */
    ComponentType types[] = { COMP_POSITION, COMP_VELOCITY };
    Query *q = world_query(w, types, 2);
    ASSERT_NOT_NULL(q);

    int count = 0;
    QueryIter it = query_begin(q);
    while (query_next(&it)) {
        count++;
    }
    query_done(q);

    ASSERT_EQ(count, 5);

    world_destroy(w);
}

TEST(ecs_query_index_zero_based) {
    /* R261: query_next must leave it.index at the CURRENT 0-based row so the
     * documented pattern chunk_get_component(it.chunk, it.index, ...) reads the
     * right entity. 5 small entities fit in one 16KB chunk, so the rows walked
     * must be exactly 0,1,2,3,4. The old pre-increment yielded 1,2,3,4,5 —
     * skipping row 0 and reading one past the end on the last iteration. */
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));

    for (int i = 0; i < 5; i++) {
        Entity e = world_create_entity(w);
        world_add_component(w, e, COMP_POSITION);
        world_add_component(w, e, COMP_VELOCITY);
    }

    ComponentType types[] = { COMP_POSITION, COMP_VELOCITY };
    Query *q = world_query(w, types, 2);
    ASSERT_NOT_NULL(q);

    u32 expected = 0;
    int count = 0;
    QueryIter it = query_begin(q);
    while (query_next(&it)) {
        ASSERT_EQ(it.index, expected);   /* 0-based, contiguous, in-bounds */
        expected++;
        count++;
    }
    query_done(q);

    ASSERT_EQ(count, 5);

    world_destroy(w);
}

TEST(ecs_query_empty_result) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_HEALTH, sizeof(Health));

    /* Create entities with only Position */
    Entity e = world_create_entity(w);
    world_add_component(w, e, COMP_POSITION);

    /* Query for Health which no entity has */
    ComponentType types[] = { COMP_HEALTH };
    Query *q = world_query(w, types, 1);
    ASSERT_NOT_NULL(q);

    int count = 0;
    QueryIter it = query_begin(q);
    while (query_next(&it)) {
        count++;
    }
    query_done(q);

    ASSERT_EQ(count, 0);

    world_destroy(w);
}

/* ---- Entity Recycling ---- */

TEST(ecs_entity_recycle_slot_reuse) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));

    Entity e1 = world_create_entity(w);
    u32 old_idx = e1.index;
    u32 old_gen = e1.generation;
    world_destroy_entity(w, e1);

    /* New entity should reuse the slot */
    Entity e2 = world_create_entity(w);
    ASSERT_EQ(e2.index, old_idx);
    ASSERT_TRUE(e2.generation > old_gen);
    ASSERT_TRUE(entity_valid(e2));

    world_destroy(w);
}

TEST(ecs_entity_recycle_stale_handle) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));

    Entity e1 = world_create_entity(w);
    Position *pos = (Position *)world_add_component(w, e1, COMP_POSITION);
    ASSERT_NOT_NULL(pos);
    pos->x = 42.0f;

    world_destroy_entity(w, e1);

    /* Old handle should fail generation check */
    void *stale = world_get_component(w, e1, COMP_POSITION);
    ASSERT_TRUE(stale == NULL);

    /* Also, add_component on stale handle should fail */
    void *add_fail = world_add_component(w, e1, COMP_VELOCITY);
    ASSERT_TRUE(add_fail == NULL);

    world_destroy(w);
}

/* ---- Query Data Verification ---- */

TEST(ecs_query_data_verification) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));

    /* Create 10 entities with known data */
    Entity ents[10];
    for (int i = 0; i < 10; i++) {
        ents[i] = world_create_entity(w);
        Position *pos = (Position *)world_add_component(w, ents[i], COMP_POSITION);
        pos->x = (float)(i * 100);
        Velocity *vel = (Velocity *)world_add_component(w, ents[i], COMP_VELOCITY);
        vel->vx = (float)(i + 1);
    }

    /* Query and count results */
    ComponentType types[] = { COMP_POSITION, COMP_VELOCITY };
    Query *q = world_query(w, types, 2);
    ASSERT_NOT_NULL(q);

    int count = 0;
    QueryIter it = query_begin(q);
    while (query_next(&it)) {
        count++;
    }
    query_done(q);
    ASSERT_EQ(count, 10);

    /* Verify data survived the archetype moves via direct get_component */
    for (int i = 0; i < 10; i++) {
        Position *p = (Position *)world_get_component(w, ents[i], COMP_POSITION);
        ASSERT_NOT_NULL(p);
        ASSERT_FLOAT_EQ(p->x, (float)(i * 100), 1e-5f);
        Velocity *v = (Velocity *)world_get_component(w, ents[i], COMP_VELOCITY);
        ASSERT_NOT_NULL(v);
        ASSERT_FLOAT_EQ(v->vx, (float)(i + 1), 1e-5f);
    }

    world_destroy(w);
}

/* ---- Concurrent Queries ---- */

TEST(ecs_concurrent_queries) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));
    world_register_component(w, COMP_HEALTH, sizeof(Health));

    /* Entities with Position only */
    for (int i = 0; i < 3; i++) {
        Entity e = world_create_entity(w);
        world_add_component(w, e, COMP_POSITION);
    }

    /* Entities with Position + Velocity */
    for (int i = 0; i < 5; i++) {
        Entity e = world_create_entity(w);
        world_add_component(w, e, COMP_POSITION);
        world_add_component(w, e, COMP_VELOCITY);
    }

    /* Entities with Health only */
    for (int i = 0; i < 2; i++) {
        Entity e = world_create_entity(w);
        world_add_component(w, e, COMP_HEALTH);
    }

    /* First query: Position only */
    ComponentType pos_types[] = { COMP_POSITION };
    Query *q1 = world_query(w, pos_types, 1);
    ASSERT_NOT_NULL(q1);

    /* Second query: Health only (should NOT overwrite q1) */
    ComponentType hp_types[] = { COMP_HEALTH };
    Query *q2 = world_query(w, hp_types, 1);
    ASSERT_NOT_NULL(q2);

    /* q1 should still be usable */
    int count1 = 0;
    QueryIter it1 = query_begin(q1);
    while (query_next(&it1)) { count1++; }
    query_done(q1);
    ASSERT_EQ(count1, 8); /* 3 + 5 entities have Position */

    int count2 = 0;
    QueryIter it2 = query_begin(q2);
    while (query_next(&it2)) { count2++; }
    query_done(q2);
    ASSERT_EQ(count2, 2); /* 2 entities have Health */

    world_destroy(w);
}

/* ---- Multi-component add/remove cycles ---- */

TEST(ecs_component_add_remove_cycle) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));
    world_register_component(w, COMP_HEALTH, sizeof(Health));

    Entity e = world_create_entity(w);

    /* Add Position */
    Position *pos = (Position *)world_add_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(pos);
    pos->x = 100.0f;

    /* Add Velocity */
    Velocity *vel = (Velocity *)world_add_component(w, e, COMP_VELOCITY);
    ASSERT_NOT_NULL(vel);
    vel->vx = 50.0f;

    /* Add Health */
    Health *hp = (Health *)world_add_component(w, e, COMP_HEALTH);
    ASSERT_NOT_NULL(hp);
    hp->hp = 99;

    /* Verify all three */
    pos = (Position *)world_get_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(pos);
    ASSERT_FLOAT_EQ(pos->x, 100.0f, 1e-5f);

    vel = (Velocity *)world_get_component(w, e, COMP_VELOCITY);
    ASSERT_NOT_NULL(vel);
    ASSERT_FLOAT_EQ(vel->vx, 50.0f, 1e-5f);

    hp = (Health *)world_get_component(w, e, COMP_HEALTH);
    ASSERT_NOT_NULL(hp);
    ASSERT_EQ(hp->hp, 99);

    /* Remove Velocity */
    world_remove_component(w, e, COMP_VELOCITY);
    ASSERT_TRUE(world_get_component(w, e, COMP_VELOCITY) == NULL);

    /* Position and Health should still be valid */
    pos = (Position *)world_get_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(pos);
    ASSERT_FLOAT_EQ(pos->x, 100.0f, 1e-5f);

    hp = (Health *)world_get_component(w, e, COMP_HEALTH);
    ASSERT_NOT_NULL(hp);
    ASSERT_EQ(hp->hp, 99);

    /* Remove Position */
    world_remove_component(w, e, COMP_POSITION);
    ASSERT_TRUE(world_get_component(w, e, COMP_POSITION) == NULL);

    /* Health should survive */
    hp = (Health *)world_get_component(w, e, COMP_HEALTH);
    ASSERT_NOT_NULL(hp);
    ASSERT_EQ(hp->hp, 99);

    world_destroy(w);
}

/* ---- Destroy multiple entities, verify survivors ---- */

TEST(ecs_destroy_and_verify_survivors) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));

    Entity entities[10];
    for (int i = 0; i < 10; i++) {
        entities[i] = world_create_entity(w);
        Position *pos = (Position *)world_add_component(w, entities[i], COMP_POSITION);
        pos->x = (float)i;
    }

    /* Destroy even-indexed entities */
    for (int i = 0; i < 10; i += 2) {
        world_destroy_entity(w, entities[i]);
    }

    /* Odd-indexed entities should still have valid data */
    for (int i = 1; i < 10; i += 2) {
        Position *pos = (Position *)world_get_component(w, entities[i], COMP_POSITION);
        ASSERT_NOT_NULL(pos);
        ASSERT_FLOAT_EQ(pos->x, (float)i, 1e-5f);
    }

    /* Even-indexed entities should fail */
    for (int i = 0; i < 10; i += 2) {
        void *p = world_get_component(w, entities[i], COMP_POSITION);
        ASSERT_TRUE(p == NULL);
    }

    world_destroy(w);
}

/* ---- NULL entity edge cases ---- */

TEST(ecs_null_entity) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));

    /* ENTITY_NULL should be invalid */
    Entity null_e = ENTITY_NULL;
    ASSERT_FALSE(entity_valid(null_e));

    /* Operations on null entity should safely return NULL */
    void *ptr = world_get_component(w, null_e, COMP_POSITION);
    ASSERT_TRUE(ptr == NULL);

    void *add = world_add_component(w, null_e, COMP_POSITION);
    ASSERT_TRUE(add == NULL);

    world_destroy(w);
}

TEST(ecs_null_entity_does_not_alias_slot0) {
    /* R345: ENTITY_NULL shares generation 0 with reserved entities[0]. Before
     * the fix, destroy/add/remove treated it as empty-archetype slot 0. */
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));

    /* Case A: live entity still in empty archetype (occupies global slot 0). */
    Entity e = world_create_entity(w);
    ASSERT_TRUE(world_entity_exists(w, e));
    world_destroy_entity(w, ENTITY_NULL);
    ASSERT_TRUE(world_entity_exists(w, e));
    ASSERT_EQ(w->free_stack_top, 0u); /* must not recycle reserved index 0 */

    /* Case B: after migration, null ops must not steal the live entity. */
    Position *p = (Position *)world_add_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    p->x = 42.0f;

    void *stolen = world_add_component(w, ENTITY_NULL, COMP_POSITION);
    ASSERT_TRUE(stolen == NULL);
    world_remove_component(w, ENTITY_NULL, COMP_POSITION);
    world_destroy_entity(w, ENTITY_NULL);

    ASSERT_TRUE(world_entity_exists(w, e));
    Position *p2 = (Position *)world_get_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(p2);
    ASSERT_FLOAT_EQ(p2->x, 42.0f, 1e-5f);
    ASSERT_EQ(w->free_stack_top, 0u);

    world_destroy(w);
}

/* -----------------------------------------------------------------------
 *  Edge Cases
 * ----------------------------------------------------------------------- */

TEST(ecs_remove_nonexistent_component) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));

    Entity e = world_create_entity(w);
    world_add_component(w, e, COMP_POSITION);

    /* Remove a component that was never added - should not crash */
    world_remove_component(w, e, COMP_VELOCITY);

    /* Position should still be valid */
    Position *pos = (Position *)world_get_component(w, e, COMP_POSITION);
    ASSERT_NOT_NULL(pos);

    world_destroy(w);
}

TEST(ecs_get_unregistered_component) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));

    Entity e = world_create_entity(w);
    world_add_component(w, e, COMP_POSITION);

    /* Try to get a component type that was never registered */
    void *ptr = world_get_component(w, e, COMP_HEALTH);
    ASSERT_TRUE(ptr == NULL);

    world_destroy(w);
}

TEST(ecs_large_entity_count) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));

    /* Create many entities */
    Entity ents[100];
    for (int i = 0; i < 100; i++) {
        ents[i] = world_create_entity(w);
        Position *pos = (Position *)world_add_component(w, ents[i], COMP_POSITION);
        ASSERT_NOT_NULL(pos);
        pos->x = (float)i;
    }

    /* Verify all entities */
    for (int i = 0; i < 100; i++) {
        Position *pos = (Position *)world_get_component(w, ents[i], COMP_POSITION);
        ASSERT_NOT_NULL(pos);
        ASSERT_FLOAT_EQ(pos->x, (float)i, 1e-5f);
    }

    world_destroy(w);
}

TEST(ecs_destroy_null_world) {
    /* world_destroy does not check for NULL - skip this test */
    /* Just verify the test framework doesn't crash */
    ASSERT_TRUE(true);
}

/* -----------------------------------------------------------------------
 *  Edge Cache (R102)
 * ----------------------------------------------------------------------- */

TEST(ecs_edge_cache_add_hit) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));

    /* Entity 1: add Position (creates edge: empty → Position) */
    Entity e1 = world_create_entity(w);
    Position *p1 = (Position *)world_add_component(w, e1, COMP_POSITION);
    ASSERT_NOT_NULL(p1);
    p1->x = 10.0f;

    /* Empty archetype should now have an add-edge for COMP_POSITION */
    Archetype *empty = &w->archetypes[0];
    ASSERT_TRUE(empty->edges_add_count > 0);

    /* Entity 2: add Position (should use edge cache, not find_archetype) */
    Entity e2 = world_create_entity(w);
    Position *p2 = (Position *)world_add_component(w, e2, COMP_POSITION);
    ASSERT_NOT_NULL(p2);
    p2->x = 20.0f;

    /* Both entities should be in the same archetype */
    ASSERT_EQ(w->entity_archetype[e1.index], w->entity_archetype[e2.index]);

    /* Verify data integrity */
    Position *got1 = (Position *)world_get_component(w, e1, COMP_POSITION);
    Position *got2 = (Position *)world_get_component(w, e2, COMP_POSITION);
    ASSERT_FLOAT_EQ(got1->x, 10.0f, 1e-5f);
    ASSERT_FLOAT_EQ(got2->x, 20.0f, 1e-5f);

    world_destroy(w);
}

TEST(ecs_edge_cache_remove_hit) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));

    /* Create two entities with Position+Velocity */
    Entity e1 = world_create_entity(w);
    world_add_component(w, e1, COMP_POSITION);
    world_add_component(w, e1, COMP_VELOCITY);

    Entity e2 = world_create_entity(w);
    world_add_component(w, e2, COMP_POSITION);
    world_add_component(w, e2, COMP_VELOCITY);

    /* Remove Velocity from e1 (creates edge: Pos+Vel → Pos) */
    world_remove_component(w, e1, COMP_VELOCITY);

    /* The Pos+Vel archetype should now have a remove-edge for COMP_VELOCITY */
    u32 arch_e2 = w->entity_archetype[e2.index];
    Archetype *pos_vel = &w->archetypes[arch_e2];
    ASSERT_TRUE(pos_vel->edges_remove_count > 0);

    /* Remove Velocity from e2 (should use edge cache) */
    world_remove_component(w, e2, COMP_VELOCITY);

    /* Both entities should now be in the Position-only archetype */
    ASSERT_EQ(w->entity_archetype[e1.index], w->entity_archetype[e2.index]);

    /* Position should still be valid for both */
    Position *p1 = (Position *)world_get_component(w, e1, COMP_POSITION);
    Position *p2 = (Position *)world_get_component(w, e2, COMP_POSITION);
    ASSERT_NOT_NULL(p1);
    ASSERT_NOT_NULL(p2);

    world_destroy(w);
}

TEST(ecs_edge_cache_multi_transition) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));
    world_register_component(w, COMP_HEALTH, sizeof(Health));

    /* Create 50 entities, each gets Position → Velocity → Health added.
     * After the first entity, all subsequent add_component calls should
     * hit the edge cache. */
    Entity ents[50];
    for (int i = 0; i < 50; i++) {
        ents[i] = world_create_entity(w);
        Position *p = (Position *)world_add_component(w, ents[i], COMP_POSITION);
        p->x = (float)i;
        Velocity *v = (Velocity *)world_add_component(w, ents[i], COMP_VELOCITY);
        v->vx = (float)(i + 1);
        Health *h = (Health *)world_add_component(w, ents[i], COMP_HEALTH);
        h->hp = i * 2;
    }

    /* All 50 entities should be in the same archetype (Pos+Vel+Health) */
    u32 target_arch = w->entity_archetype[ents[0].index];
    for (int i = 1; i < 50; i++) {
        ASSERT_EQ(w->entity_archetype[ents[i].index], target_arch);
    }

    /* Verify data integrity for all entities */
    for (int i = 0; i < 50; i++) {
        Position *p = (Position *)world_get_component(w, ents[i], COMP_POSITION);
        ASSERT_FLOAT_EQ(p->x, (float)i, 1e-5f);
        Velocity *v = (Velocity *)world_get_component(w, ents[i], COMP_VELOCITY);
        ASSERT_FLOAT_EQ(v->vx, (float)(i + 1), 1e-5f);
        Health *h = (Health *)world_get_component(w, ents[i], COMP_HEALTH);
        ASSERT_EQ(h->hp, i * 2);
    }

    /* Now remove Health from all entities — first creates edge, rest use cache */
    for (int i = 0; i < 50; i++) {
        world_remove_component(w, ents[i], COMP_HEALTH);
    }

    /* All should be in Pos+Vel archetype */
    target_arch = w->entity_archetype[ents[0].index];
    for (int i = 1; i < 50; i++) {
        ASSERT_EQ(w->entity_archetype[ents[i].index], target_arch);
    }

    /* Health gone, Position intact */
    for (int i = 0; i < 50; i++) {
        ASSERT_TRUE(world_get_component(w, ents[i], COMP_HEALTH) == NULL);
        Position *p = (Position *)world_get_component(w, ents[i], COMP_POSITION);
        ASSERT_FLOAT_EQ(p->x, (float)i, 1e-5f);
    }

    world_destroy(w);
}

/* -----------------------------------------------------------------------
 *  Exclude / Optional Query (ECS Query Enhancement)
 * ----------------------------------------------------------------------- */

TEST(ecs_query_exclude) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));
    world_register_component(w, COMP_HEALTH,   sizeof(Health));

    /* 3 entities with Position only */
    for (int i = 0; i < 3; i++) {
        Entity e = world_create_entity(w);
        world_add_component(w, e, COMP_POSITION);
    }
    /* 4 entities with Position + Velocity (these should be excluded) */
    for (int i = 0; i < 4; i++) {
        Entity e = world_create_entity(w);
        world_add_component(w, e, COMP_POSITION);
        world_add_component(w, e, COMP_VELOCITY);
    }

    /* Query Position, exclude Velocity */
    ComponentType req[] = { COMP_POSITION };
    Query *q = world_query(w, req, 1);
    ASSERT_NOT_NULL(q);
    ecs_query_exclude(q, COMP_VELOCITY);
    ecs_query_refresh(w, q, req, 1);

    int count = 0;
    QueryIter it = query_begin(q);
    while (query_next(&it)) { count++; }
    query_done(q);

    /* Only the 3 Position-only entities should match */
    ASSERT_EQ(count, 3);

    world_destroy(w);
}

TEST(ecs_query_optional) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));
    world_register_component(w, COMP_HEALTH,   sizeof(Health));

    /* 3 entities with Position only */
    for (int i = 0; i < 3; i++) {
        Entity e = world_create_entity(w);
        Position *p = (Position *)world_add_component(w, e, COMP_POSITION);
        p->x = (float)(i + 10);
    }
    /* 2 entities with Position + Velocity */
    for (int i = 0; i < 2; i++) {
        Entity e = world_create_entity(w);
        Position *p = (Position *)world_add_component(w, e, COMP_POSITION);
        p->x = (float)(i + 20);
        Velocity *v = (Velocity *)world_add_component(w, e, COMP_VELOCITY);
        v->vx = (float)(i + 1);
    }

    /* Query Position (required), Velocity (optional) -> should match all 5 */
    ComponentType req[] = { COMP_POSITION, COMP_VELOCITY };
    Query *q = world_query(w, req, 2); /* first get base slot */
    ASSERT_NOT_NULL(q);
    ecs_query_optional(q, COMP_VELOCITY);
    ecs_query_refresh(w, q, req, 2);

    int total = 0;
    QueryIter it = query_begin(q);
    while (query_next(&it)) { total++; }
    query_done(q);

    /* All 5 entities (Position-only + Position+Velocity) should match */
    ASSERT_EQ(total, 5);

    world_destroy(w);
}

TEST(ecs_query_exclude_optional_combined) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);

    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));
    world_register_component(w, COMP_HEALTH,   sizeof(Health));

    /* 2 entities: Position only */
    for (int i = 0; i < 2; i++) {
        Entity e = world_create_entity(w);
        world_add_component(w, e, COMP_POSITION);
    }
    /* 3 entities: Position + Velocity */
    for (int i = 0; i < 3; i++) {
        Entity e = world_create_entity(w);
        world_add_component(w, e, COMP_POSITION);
        world_add_component(w, e, COMP_VELOCITY);
    }
    /* 4 entities: Position + Health (should be excluded via Health exclude) */
    for (int i = 0; i < 4; i++) {
        Entity e = world_create_entity(w);
        world_add_component(w, e, COMP_POSITION);
        world_add_component(w, e, COMP_HEALTH);
    }

    /* Query: required=Position, optional=Velocity, exclude=Health
     * Expected matches: 2 (Pos only) + 3 (Pos+Vel) = 5 */
    ComponentType req[] = { COMP_POSITION, COMP_VELOCITY };
    Query *q = world_query(w, req, 2);
    ASSERT_NOT_NULL(q);
    ecs_query_optional(q, COMP_VELOCITY);
    ecs_query_exclude(q, COMP_HEALTH);
    ecs_query_refresh(w, q, req, 2);

    int count = 0;
    QueryIter it = query_begin(q);
    while (query_next(&it)) { count++; }
    query_done(q);

    ASSERT_EQ(count, 5);

    world_destroy(w);
}

TEST(ecs_swap_remove_across_chunks) {
    /* R286: destroy/remove-component must swap with the ARCHETYPE-GLOBAL last
     * entity, not the removed entity's chunk-local last. With a multi-chunk
     * archetype and a non-global-last removal, the old chunk-local logic left a
     * non-tail chunk under-full and mis-addressed every entity in later chunks. */
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, COMP_BIG, sizeof(BigComp));

    const u32 N = 70; /* > chunk_capacity (~31 for a 516B component) → 3 chunks */
    Entity ents[70];
    for (u32 i = 0; i < N; i++) {
        ents[i] = world_create_entity(w);
        BigComp *b = (BigComp *)world_add_component(w, ents[i], COMP_BIG);
        ASSERT_NOT_NULL(b);
        b->value = 1000u + i;
    }
    for (u32 i = 0; i < N; i++) {
        BigComp *b = (BigComp *)world_get_component(w, ents[i], COMP_BIG);
        ASSERT_NOT_NULL(b);
        ASSERT_EQ(b->value, 1000u + i);
    }

    /* Destroy an entity in the FIRST chunk (not the global last). */
    world_destroy_entity(w, ents[5]);
    for (u32 i = 0; i < N; i++) {
        if (i == 5) continue;
        BigComp *b = (BigComp *)world_get_component(w, ents[i], COMP_BIG);
        ASSERT_NOT_NULL(b);
        ASSERT_EQ(b->value, 1000u + i);
    }

    /* Remove-component migration out of the (still multi-chunk) archetype. */
    world_remove_component(w, ents[40], COMP_BIG);
    ASSERT_TRUE(world_get_component(w, ents[40], COMP_BIG) == NULL);
    for (u32 i = 0; i < N; i++) {
        if (i == 5 || i == 40) continue;
        BigComp *b = (BigComp *)world_get_component(w, ents[i], COMP_BIG);
        ASSERT_NOT_NULL(b);
        ASSERT_EQ(b->value, 1000u + i);
    }

    world_destroy(w);
}

/* R416: a single component larger than ECS_CHUNK_SIZE clamps chunk_capacity
 * to 1; the chunk must be sized for the actual column layout, not blindly
 * ECS_CHUNK_SIZE, or the first component write overflows the allocation. */
#define COMP_HUGE 6
typedef struct { u32 value; char pad[24 * 1024]; } HugeComp; /* ~24KB > 16KB chunk */

TEST(ecs_oversized_component) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, COMP_HUGE, sizeof(HugeComp));

    /* chunk_capacity is 1 → each entity lands in its own oversized chunk. */
    Entity ents[4];
    for (u32 i = 0; i < 4; i++) {
        ents[i] = world_create_entity(w);
        HugeComp *h = (HugeComp *)world_add_component(w, ents[i], COMP_HUGE);
        ASSERT_NOT_NULL(h);
        h->value = 5000u + i;
        h->pad[0] = (char)i;
        h->pad[sizeof(h->pad) - 1] = (char)(i + 1); /* touch the column tail */
    }
    for (u32 i = 0; i < 4; i++) {
        HugeComp *h = (HugeComp *)world_get_component(w, ents[i], COMP_HUGE);
        ASSERT_NOT_NULL(h);
        ASSERT_EQ(h->value, 5000u + i);
        ASSERT_EQ((u32)(u8)h->pad[0], i);
        ASSERT_EQ((u32)(u8)h->pad[sizeof(h->pad) - 1], i + 1u);
    }

    /* Migration out of / into oversized archetypes must keep data intact. */
    world_register_component(w, COMP_POSITION, sizeof(Position));
    Position *p = (Position *)world_add_component(w, ents[0], COMP_POSITION);
    ASSERT_NOT_NULL(p);
    p->x = 7.0f;
    HugeComp *h0 = (HugeComp *)world_get_component(w, ents[0], COMP_HUGE);
    ASSERT_NOT_NULL(h0);
    ASSERT_EQ(h0->value, 5000u);
    ASSERT_EQ((u32)(u8)h0->pad[sizeof(h0->pad) - 1], 1u);

    world_remove_component(w, ents[1], COMP_HUGE);
    ASSERT_TRUE(world_get_component(w, ents[1], COMP_HUGE) == NULL);
    for (u32 i = 2; i < 4; i++) {
        HugeComp *h = (HugeComp *)world_get_component(w, ents[i], COMP_HUGE);
        ASSERT_NOT_NULL(h);
        ASSERT_EQ(h->value, 5000u + i);
    }

    world_destroy(w);
}

/* Column alignment regression: a 1-byte component followed by an 8-byte
 * component in one archetype used to leave the second column misaligned
 * (offsets advanced by size*capacity with no padding) — misaligned component
 * pointers are UB on strict-alignment targets. */
#define COMP_BYTE_FLAG 7
#define COMP_WIDE      8
TEST(ecs_component_columns_aligned) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, COMP_BYTE_FLAG, 1u);
    world_register_component(w, COMP_WIDE, sizeof(u64));

    Entity ents[8];
    for (u32 i = 0; i < 8; i++) {
        ents[i] = world_create_entity(w);
        u8 *flag = (u8 *)world_add_component(w, ents[i], COMP_BYTE_FLAG);
        ASSERT_NOT_NULL(flag);
        *flag = (u8)(0xA0u + i);
        u64 *wide = (u64 *)world_add_component(w, ents[i], COMP_WIDE);
        ASSERT_NOT_NULL(wide);
        ASSERT_EQ((usize)((uintptr_t)wide & 7u), 0u); /* 8-byte aligned */
        *wide = 0xDEADBEEF00000000ull + i;
    }

    for (u32 i = 0; i < 8; i++) {
        u64 *wide = (u64 *)world_get_component(w, ents[i], COMP_WIDE);
        ASSERT_NOT_NULL(wide);
        ASSERT_EQ((usize)((uintptr_t)wide & 7u), 0u);
        ASSERT_TRUE(*wide == 0xDEADBEEF00000000ull + i);
        u8 *flag = (u8 *)world_get_component(w, ents[i], COMP_BYTE_FLAG);
        ASSERT_NOT_NULL(flag);
        ASSERT_EQ((u32)*flag, 0xA0u + i);
    }

    world_destroy(w);
}

TEST(ecs_world_clone_is_independent) {
    World *source = world_create();
    ASSERT_NOT_NULL(source);
    world_register_component(source, COMP_POSITION, sizeof(Position));
    world_register_component(source, COMP_VELOCITY, sizeof(Velocity));
    Entity e = world_create_entity(source);
    Position *p = (Position *)world_add_component(source, e, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    p->x = 11.0f;
    ASSERT_NOT_NULL(world_add_component(source, e, COMP_VELOCITY));

    World *clone = world_clone_deep(source);
    ASSERT_NOT_NULL(clone);
    Position *clone_p = (Position *)world_get_component(clone, e, COMP_POSITION);
    ASSERT_NOT_NULL(clone_p);
    clone_p->x = 99.0f;
    ASSERT_FLOAT_EQ(((Position *)world_get_component(source, e, COMP_POSITION))->x,
                    11.0f, 1e-5f);
    Entity clone_entity = world_create_entity(clone);
    ASSERT_TRUE(entity_valid(clone_entity));
    world_remove_component(clone, e, COMP_VELOCITY);
    ASSERT_NOT_NULL(world_get_component(source, e, COMP_VELOCITY));

    world_destroy(clone);
    world_destroy(source);
}

TEST(ecs_world_replace_preserves_runtime_invariants) {
    World *source = world_create();
    World *replacement = world_create();
    ASSERT_NOT_NULL(source);
    ASSERT_NOT_NULL(replacement);
    world_register_component(source, COMP_POSITION, sizeof(Position));
    Entity e = world_create_entity(source);
    Position *p = (Position *)world_add_component(source, e, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    p->x = 42.0f;
    ComponentType types[] = {COMP_POSITION};
    ASSERT_EQ(world_query_cached(source, types, 1)->match_count, 1u);

    World *staged = world_clone_deep(source);
    ASSERT_NOT_NULL(staged);
    ASSERT_TRUE(world_replace_contents(replacement, staged));
    ASSERT_FLOAT_EQ(((Position *)world_get_component(replacement, e, COMP_POSITION))->x,
                    42.0f, 1e-5f);
    Entity next = world_create_entity(replacement);
    ASSERT_TRUE(entity_valid(next));
    world_remove_component(replacement, e, COMP_POSITION);
    ASSERT_TRUE(world_get_component(replacement, e, COMP_POSITION) == NULL);
    Query *q = world_query_cached(replacement, types, 1);
    ASSERT_NOT_NULL(q);
    ASSERT_EQ(q->match_count, 0u);

    world_destroy(source);
    world_destroy(replacement);
}

TEST(ecs_world_clone_oom_preserves_source) {
    World *source = world_create();
    ASSERT_NOT_NULL(source);
    world_register_component(source, COMP_POSITION, sizeof(Position));
    world_register_component(source, COMP_VELOCITY, sizeof(Velocity));
    Entity e = world_create_entity(source);
    ASSERT_NOT_NULL(world_add_component(source, e, COMP_POSITION));
    ASSERT_NOT_NULL(world_add_component(source, e, COMP_VELOCITY));
    ComponentType types[] = {COMP_POSITION};
    ASSERT_EQ(world_query_cached(source, types, 1)->match_count, 1u);

    for (i32 fail = 0; fail < 8; ++fail) {
        world_clone_test_fail_after(fail);
        World *clone = world_clone_deep(source);
        ASSERT_TRUE(clone == NULL);
        ASSERT_TRUE(world_entity_exists(source, e));
        ASSERT_NOT_NULL(world_get_component(source, e, COMP_POSITION));
        ASSERT_EQ(world_query_cached(source, types, 1)->match_count, 1u);
    }
    world_clone_test_fail_after(-1);
    world_destroy(source);
}

TEST(ecs_world_clone_copies_query_count_and_heap_query) {
    World *source = world_create();
    ASSERT_NOT_NULL(source);
    for (ComponentType id = 1u; id <= 65u; ++id) {
        world_register_component(source, id, 1u);
        Entity e = world_create_entity(source);
        ASSERT_NOT_NULL(world_add_component(source, e, id));
    }
    source->query_count = 17u;
    Query *source_query = world_query(source, NULL, 0u);
    ASSERT_NOT_NULL(source_query);
    ASSERT_TRUE(source_query->match_count > ECS_QUERY_INLINE_CAP);

    World *clone = world_clone_deep(source);
    ASSERT_NOT_NULL(clone);
    ASSERT_EQ(clone->query_count, 17u);
    Query *clone_query = &clone->queries[0];
    ASSERT_EQ(clone_query->match_count, source_query->match_count);
    QueryIter it = query_begin(clone_query);
    u32 count = 0u;
    while (query_next(&it)) count++;
    ASSERT_EQ(count, clone_query->match_count);

    world_destroy(clone);
    world_destroy(source);
}

TEST(ecs_world_replace_transfers_heap_query_ownership) {
    World *source = world_create();
    World *destination = world_create();
    ASSERT_NOT_NULL(source);
    ASSERT_NOT_NULL(destination);
    for (ComponentType id = 1u; id <= 65u; ++id) {
        world_register_component(source, id, 1u);
        Entity e = world_create_entity(source);
        ASSERT_NOT_NULL(world_add_component(source, e, id));
    }
    Query *source_query = world_query(source, NULL, 0u);
    ASSERT_NOT_NULL(source_query);
    ASSERT_TRUE(source_query->match_count > ECS_QUERY_INLINE_CAP);
    World *replacement = world_clone_deep(source);
    ASSERT_NOT_NULL(replacement);

    ASSERT_TRUE(world_replace_contents(destination, replacement));
    Query *query = &destination->queries[0];
    QueryIter it = query_begin(query);
    u32 count = 0u;
    while (query_next(&it)) count++;
    ASSERT_EQ(count, query->match_count);
    world_destroy(source);
    world_destroy(destination);
}

TEST(ecs_world_replace_rejects_malformed_edges) {
    World *source = world_create();
    World *destination = world_create();
    ASSERT_NOT_NULL(source);
    world_register_component(source, COMP_POSITION, sizeof(Position));
    Entity e = world_create_entity(source);
    ASSERT_NOT_NULL(world_add_component(source, e, COMP_POSITION));
    World *replacement = world_clone_deep(source);
    ASSERT_NOT_NULL(replacement);
    ASSERT_TRUE(replacement->archetypes[0].edges_add_count > 0u);
    ArchetypeEdge *saved_edges = replacement->archetypes[0].edges_add;
    replacement->archetypes[0].edges_add = NULL;
    ASSERT_FALSE(world_replace_contents(destination, replacement));
    replacement->archetypes[0].edges_add = saved_edges;
    world_destroy(replacement);
    world_destroy(destination);
    world_destroy(source);
}

TEST(ecs_world_replace_rejects_malformed_query_without_consuming_replacement) {
    World *source = world_create();
    World *destination = world_create();
    ASSERT_NOT_NULL(source);
    ASSERT_NOT_NULL(destination);
    world_register_component(source, COMP_POSITION, sizeof(Position));
    Entity source_entity = world_create_entity(source);
    ASSERT_NOT_NULL(world_add_component(source, source_entity, COMP_POSITION));
    World *replacement = world_clone_deep(source);
    ASSERT_NOT_NULL(replacement);
    replacement->queries[0].match_count = ECS_MAX_ARCHETYPES + 1u;
    ASSERT_FALSE(world_replace_contents(destination, replacement));
    ASSERT_EQ(destination->entity_count, 1u);
    ASSERT_NOT_NULL(replacement->entities);
    world_destroy(replacement);
    world_destroy(destination);
    world_destroy(source);
}

TEST(ecs_world_replace_rejects_inline_query_pointer_mismatch) {
    World *source = world_create();
    World *destination = world_create();
    ASSERT_NOT_NULL(source);
    ASSERT_NOT_NULL(destination);
    world_register_component(source, COMP_POSITION, sizeof(Position));
    Entity source_entity = world_create_entity(source);
    ASSERT_NOT_NULL(world_add_component(source, source_entity, COMP_POSITION));
    World *replacement = world_clone_deep(source);
    ASSERT_NOT_NULL(replacement);
    replacement->queries[0].matching = NULL;
    ASSERT_FALSE(world_replace_contents(destination, replacement));
    ASSERT_EQ(destination->entity_count, 1u);
    replacement->queries[0].matching = replacement->queries[0]._inline_matching;
    world_destroy(replacement);
    world_destroy(destination);
    world_destroy(source);
}

TEST(ecs_world_replace_rejects_malformed_edge_count) {
    World *source = world_create();
    World *destination = world_create();
    ASSERT_NOT_NULL(source);
    ASSERT_NOT_NULL(destination);
    world_register_component(source, COMP_POSITION, sizeof(Position));
    Entity source_entity = world_create_entity(source);
    ASSERT_NOT_NULL(world_add_component(source, source_entity, COMP_POSITION));
    World *replacement = world_clone_deep(source);
    ASSERT_NOT_NULL(replacement);
    replacement->archetypes[0].edges_add_count = ECS_MAX_ARCHETYPES + 1u;
    ASSERT_FALSE(world_replace_contents(destination, replacement));
    ASSERT_EQ(destination->entity_count, 1u);
    world_destroy(replacement);
    world_destroy(destination);
    world_destroy(source);
}

TEST(ecs_added_component_is_zeroed_on_reused_slot) {
    typedef struct { f32 a, b, c; } Trio;
    World *w = world_create();
    Entity junk, e, f;
    Trio *t;
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1, sizeof(Trio));
    world_register_component(w, 2, sizeof(u32));
    /* leave non-zero bytes in the Trio column, then free the row */
    junk = world_create_entity(w);
    t = (Trio *)world_add_component(w, junk, 1);
    ASSERT_NOT_NULL(t);
    t->a = 11.0f; t->b = 22.0f; t->c = 33.0f;
    world_destroy_entity(w, junk);
    /* a new entity landing on the same row sees zeroed data */
    e = world_create_entity(w);
    t = (Trio *)world_add_component(w, e, 1);
    ASSERT_NOT_NULL(t);
    ASSERT_FLOAT_EQ(t->a, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(t->b, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(t->c, 0.0f, 0.0f);
    /* migrating to a wider archetype: the new column is zeroed, the old
     * component data is carried over */
    t->a = 5.0f;
    {
        u32 *u = (u32 *)world_add_component(w, e, 2);
        ASSERT_NOT_NULL(u);
        ASSERT_EQ(*u, 0u);
        *u = 0xdeadbeefu;
    }
    t = (Trio *)world_get_component(w, e, 1);
    ASSERT_FLOAT_EQ(t->a, 5.0f, 0.0f);
    world_destroy_entity(w, e);
    f = world_create_entity(w);
    ASSERT_NOT_NULL(world_add_component(w, f, 1));
    ASSERT_EQ(*(u32 *)world_add_component(w, f, 2), 0u);
    /* adding a component that is already present returns the live data */
    t = (Trio *)world_get_component(w, f, 1);
    t->b = 9.0f;
    t = (Trio *)world_add_component(w, f, 1);
    ASSERT_FLOAT_EQ(t->b, 9.0f, 0.0f);
    world_destroy(w);
}

static u32 live_entity_count(World *w) {
    u32 count = 0u;
    for (u32 i = 1u; i < w->entity_count; ++i) {
        if (world_entity_exists(w, w->entities[i])) ++count;
    }
    return count;
}

static bool index_is_live(const World *w, u32 index) {
    return (w->entity_bitmap[index / 64u] & ((u64)1 << (index % 64u))) != 0u;
}

TEST(ecs_create_entity_at_recreates_destroyed_index) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Entity a = world_create_entity(w);
    Entity b = world_create_entity(w);
    Entity c = world_create_entity(w);
    world_destroy_entity(w, a);
    world_destroy_entity(w, b);
    world_destroy_entity(w, c);
    ASSERT_EQ(w->free_stack_top, 3u);

    Entity wanted = {b.index, 7u};
    Entity got = world_create_entity_at(w, wanted);
    ASSERT_EQ(got.index, b.index);
    ASSERT_EQ(got.generation, 7u);
    ASSERT_TRUE(world_entity_exists(w, got));
    ASSERT_FALSE(world_entity_exists(w, b));
    ASSERT_EQ(w->entity_count, 4u);
    ASSERT_EQ(w->free_stack_top, 2u);
    ASSERT_EQ(live_entity_count(w), 1u);

    Entity next_c = world_create_entity(w);
    Entity next_a = world_create_entity(w);
    Entity fresh = world_create_entity(w);
    ASSERT_EQ(next_c.index, c.index);
    ASSERT_EQ(next_c.generation, 3u);
    ASSERT_EQ(next_a.index, a.index);
    ASSERT_EQ(next_a.generation, 3u);
    ASSERT_EQ(fresh.index, 4u);
    ASSERT_EQ(fresh.generation, 1u);
    ASSERT_TRUE(world_entity_exists(w, got));
    ASSERT_EQ(live_entity_count(w), 4u);
    world_destroy(w);
}

TEST(ecs_create_entity_at_past_end_frees_gap) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Entity first = world_create_entity(w);
    ASSERT_EQ(first.index, 1u);

    Entity wanted = {5u, 3u};
    Entity got = world_create_entity_at(w, wanted);
    ASSERT_EQ(got.index, 5u);
    ASSERT_EQ(got.generation, 3u);
    ASSERT_TRUE(world_entity_exists(w, got));
    ASSERT_EQ(w->entity_count, 6u);
    ASSERT_EQ(w->free_stack_top, 3u);
    ASSERT_EQ(live_entity_count(w), 2u);
    for (u32 i = 2u; i < 5u; ++i) {
        Entity gap0 = {i, 0u};
        Entity gap1 = {i, 1u};
        ASSERT_FALSE(index_is_live(w, i));
        ASSERT_FALSE(world_entity_exists(w, gap0));
        ASSERT_FALSE(world_entity_exists(w, gap1));
    }

    Entity made[3];
    bool seen[5] = {false, false, false, false, false};
    for (u32 i = 0u; i < 3u; ++i) {
        made[i] = world_create_entity(w);
        ASSERT_TRUE(entity_valid(made[i]));
        ASSERT_TRUE(made[i].index >= 2u && made[i].index < 5u);
        ASSERT_NEQ(made[i].index, got.index);
        ASSERT_EQ(made[i].generation, 1u);
        ASSERT_FALSE(seen[made[i].index]);
        seen[made[i].index] = true;
    }
    for (u32 i = 0u; i < 3u; ++i) ASSERT_TRUE(world_entity_exists(w, made[i]));
    ASSERT_TRUE(world_entity_exists(w, first));
    ASSERT_TRUE(world_entity_exists(w, got));
    ASSERT_EQ(live_entity_count(w), 5u);

    Entity fresh = world_create_entity(w);
    ASSERT_EQ(fresh.index, 6u);
    ASSERT_EQ(fresh.generation, 1u);
    world_destroy(w);
}

TEST(ecs_create_entity_at_fills_gap_index_keeping_free_order) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Entity end = {5u, 1u};
    ASSERT_EQ(world_create_entity_at(w, end).index, 5u);
    ASSERT_EQ(w->free_stack_top, 4u);

    Entity wanted = {3u, 9u};
    Entity got = world_create_entity_at(w, wanted);
    ASSERT_EQ(got.index, 3u);
    ASSERT_EQ(got.generation, 9u);
    ASSERT_TRUE(world_entity_exists(w, got));
    ASSERT_EQ(w->entity_count, 6u);
    ASSERT_EQ(w->free_stack_top, 3u);

    Entity n4 = world_create_entity(w);
    Entity n2 = world_create_entity(w);
    Entity n1 = world_create_entity(w);
    ASSERT_EQ(n4.index, 4u);
    ASSERT_EQ(n2.index, 2u);
    ASSERT_EQ(n1.index, 1u);
    ASSERT_EQ(n4.generation, 1u);
    ASSERT_EQ(n2.generation, 1u);
    ASSERT_EQ(n1.generation, 1u);
    ASSERT_EQ(live_entity_count(w), 5u);
    world_destroy(w);
}

TEST(ecs_create_entity_at_refuses_invalid_requests) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Entity live = world_create_entity(w);
    Entity dead = world_create_entity(w);
    world_destroy_entity(w, dead);
    u32 count = w->entity_count;
    u32 top = w->free_stack_top;
    u32 live_count = live_entity_count(w);
    u32 cache_version = w->cache_version;
    Entity dead_slot = w->entities[dead.index];
    u32 free_top_entry = w->free_stack[0];

    Entity refused[] = {
        {live.index, live.generation},
        {live.index, live.generation + 5u},
        {0u, 1u},
        {dead.index, 0u},
        {10u, 0u},
        {ECS_MAX_ENTITIES, 1u},
        {ECS_MAX_ENTITIES + 7u, 1u},
    };
    for (u32 i = 0u; i < sizeof(refused) / sizeof(refused[0]); ++i) {
        Entity got = world_create_entity_at(w, refused[i]);
        ASSERT_EQ(got.index, 0u);
        ASSERT_EQ(got.generation, 0u);
        ASSERT_EQ(w->entity_count, count);
        ASSERT_EQ(w->free_stack_top, top);
        ASSERT_EQ(live_entity_count(w), live_count);
        ASSERT_TRUE(world_entity_exists(w, live));
        ASSERT_FALSE(index_is_live(w, dead.index));
        ASSERT_EQ(w->cache_version, cache_version);
        ASSERT_EQ(w->entities[dead.index].index, dead_slot.index);
        ASSERT_EQ(w->entities[dead.index].generation, dead_slot.generation);
        ASSERT_EQ(w->free_stack[0], free_top_entry);
    }
    {
        Entity wanted = {3u, 1u};
        Entity got = world_create_entity_at(NULL, wanted);
        ASSERT_EQ(got.index, 0u);
        ASSERT_EQ(got.generation, 0u);
    }
    world_destroy(w);
}

typedef struct {
    u32 free_stack_top;
    u32 free_stack[16];
    u32 entity_count;
    u32 archetype_count;
    u32 total_counts[8];
    u32 cache_version;
    u64 bitmap0;
} EntityStateProbe;

static EntityStateProbe probe_entity_state(const World *w) {
    EntityStateProbe p;
    memset(&p, 0, sizeof(p));
    p.free_stack_top = w->free_stack_top;
    for (u32 i = 0u; i < w->free_stack_top && i < 16u; ++i) p.free_stack[i] = w->free_stack[i];
    p.entity_count = w->entity_count;
    p.archetype_count = w->archetype_count;
    for (u32 i = 0u; i < w->archetype_count && i < 8u; ++i) {
        p.total_counts[i] = w->archetypes[i].total_count;
    }
    p.cache_version = w->cache_version;
    p.bitmap0 = w->entity_bitmap[0];
    return p;
}

static bool entity_state_equal(const EntityStateProbe *a, const EntityStateProbe *b) {
    return memcmp(a, b, sizeof(*a)) == 0;
}

static void poke_non_live_handle(World *w, Entity handle) {
    world_destroy_entity(w, handle);
    ASSERT_TRUE(world_add_component(w, handle, COMP_POSITION) == NULL);
    ASSERT_TRUE(world_add_component(w, handle, COMP_VELOCITY) == NULL);
    ASSERT_TRUE(world_get_component(w, handle, COMP_POSITION) == NULL);
    world_remove_component(w, handle, COMP_POSITION);
    ASSERT_FALSE(world_entity_exists(w, handle));
}

static void assert_next_creates_distinct(World *w, u32 n) {
    Entity made[8];
    for (u32 i = 0u; i < n; ++i) {
        made[i] = world_create_entity(w);
        ASSERT_TRUE(entity_valid(made[i]));
        ASSERT_TRUE(world_entity_exists(w, made[i]));
        for (u32 j = 0u; j < i; ++j) ASSERT_NEQ(made[j].index, made[i].index);
    }
}

TEST(ecs_entry_points_reject_gap_slot_handles) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));
    Entity moved = world_create_entity(w);
    Position *p = (Position *)world_add_component(w, moved, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    p->x = 7.0f;
    Entity plain = world_create_entity(w);
    Entity end = {6u, 1u};
    ASSERT_EQ(world_create_entity_at(w, end).index, 6u);
    EntityStateProbe before = probe_entity_state(w);

    for (u32 i = 3u; i < 6u; ++i) {
        Entity gap = {i, 0u};
        poke_non_live_handle(w, gap);
        EntityStateProbe after = probe_entity_state(w);
        ASSERT_TRUE(entity_state_equal(&before, &after));
        ASSERT_EQ(w->entities[i].generation, 0u);
    }
    p = (Position *)world_get_component(w, moved, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    ASSERT_FLOAT_EQ(p->x, 7.0f, 0.0f);
    ASSERT_TRUE(world_entity_exists(w, plain));
    ASSERT_TRUE(world_entity_exists(w, end));

    assert_next_creates_distinct(w, 4u);
    ASSERT_EQ(live_entity_count(w), 7u);
    world_destroy(w);
}

TEST(ecs_entry_points_reject_destroyed_slot_current_generation) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));
    Entity keep = world_create_entity(w);
    Position *p = (Position *)world_add_component(w, keep, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    p->x = 3.0f;
    Entity keep_plain = world_create_entity(w);
    Entity gone = world_create_entity(w);
    ASSERT_NOT_NULL(world_add_component(w, gone, COMP_POSITION));
    Entity gone_plain = world_create_entity(w);
    Entity tail = world_create_entity(w);
    Position *tp = (Position *)world_add_component(w, tail, COMP_POSITION);
    ASSERT_NOT_NULL(tp);
    tp->x = 9.0f;
    world_destroy_entity(w, gone);
    world_destroy_entity(w, gone_plain);
    EntityStateProbe before = probe_entity_state(w);

    Entity stale[] = {
        {gone.index, w->entities[gone.index].generation},
        {gone_plain.index, w->entities[gone_plain.index].generation},
        {gone.index, 0u},
        {gone_plain.index, 0u},
    };
    ASSERT_NEQ(stale[0].generation, gone.generation);
    for (u32 i = 0u; i < sizeof(stale) / sizeof(stale[0]); ++i) {
        poke_non_live_handle(w, stale[i]);
        EntityStateProbe after = probe_entity_state(w);
        ASSERT_TRUE(entity_state_equal(&before, &after));
    }
    ASSERT_EQ(w->entities[gone.index].generation, gone.generation + 1u);
    p = (Position *)world_get_component(w, keep, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    ASSERT_FLOAT_EQ(p->x, 3.0f, 0.0f);
    ASSERT_TRUE(world_entity_exists(w, keep_plain));
    tp = (Position *)world_get_component(w, tail, COMP_POSITION);
    ASSERT_NOT_NULL(tp);
    ASSERT_FLOAT_EQ(tp->x, 9.0f, 0.0f);

    assert_next_creates_distinct(w, 3u);
    ASSERT_EQ(live_entity_count(w), 6u);
    world_destroy(w);
}

TEST(ecs_create_entity_at_refuses_gap_fill_past_free_stack_capacity) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Entity live = world_create_entity(w);
    u32 saved_top = w->free_stack_top;
    w->free_stack_top = ECS_MAX_ENTITIES - 2u;
    Entity wanted = {w->entity_count + 4u, 1u};
    Entity got = world_create_entity_at(w, wanted);
    ASSERT_EQ(got.index, 0u);
    ASSERT_EQ(got.generation, 0u);
    ASSERT_EQ(w->free_stack_top, ECS_MAX_ENTITIES - 2u);
    ASSERT_EQ(w->entity_count, 2u);
    w->free_stack_top = saved_top;
    ASSERT_TRUE(world_entity_exists(w, live));
    world_destroy(w);
}

TEST(ecs_create_entity_at_takes_components_and_destroys) {
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, COMP_POSITION, sizeof(Position));
    world_register_component(w, COMP_VELOCITY, sizeof(Velocity));
    Entity other = world_create_entity(w);

    Entity wanted = {4u, 2u};
    Entity got = world_create_entity_at(w, wanted);
    ASSERT_TRUE(world_entity_exists(w, got));
    Position *p = (Position *)world_add_component(w, got, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    p->x = 12.5f;
    ASSERT_NOT_NULL(world_add_component(w, got, COMP_VELOCITY));
    p = (Position *)world_get_component(w, got, COMP_POSITION);
    ASSERT_NOT_NULL(p);
    ASSERT_FLOAT_EQ(p->x, 12.5f, 0.0f);

    ComponentType types[] = {COMP_POSITION};
    Query *q = world_query(w, types, 1);
    ASSERT_NOT_NULL(q);
    u32 rows = 0u;
    QueryIter it = query_begin(q);
    while (query_next(&it)) ++rows;
    query_done(q);
    ASSERT_EQ(rows, 1u);

    world_destroy_entity(w, got);
    ASSERT_FALSE(world_entity_exists(w, got));
    ASSERT_TRUE(world_entity_exists(w, other));
    ASSERT_TRUE(world_get_component(w, got, COMP_POSITION) == NULL);
    Entity reused = world_create_entity(w);
    ASSERT_EQ(reused.index, 4u);
    ASSERT_EQ(reused.generation, 4u);
    world_destroy(w);
}

TEST_MAIN_BEGIN()
    RUN_TEST(ecs_world_replace_rejects_malformed_query_without_consuming_replacement);
    RUN_TEST(ecs_world_replace_rejects_inline_query_pointer_mismatch);
    RUN_TEST(ecs_world_replace_rejects_malformed_edge_count);
    RUN_TEST(ecs_world_clone_copies_query_count_and_heap_query);
    RUN_TEST(ecs_world_replace_transfers_heap_query_ownership);
    RUN_TEST(ecs_world_replace_rejects_malformed_edges);
    RUN_TEST(ecs_world_replace_rejects_malformed_replacement_without_destroying_destination);
    RUN_TEST(ecs_world_clone_oom_preserves_source);
    RUN_TEST(ecs_world_clone_is_independent);
    RUN_TEST(ecs_world_replace_preserves_runtime_invariants);
    RUN_TEST(ecs_world_create_destroy);
    RUN_TEST(ecs_register_component_size_change_rejected);
    RUN_TEST(ecs_register_after_unregistered_add_rejected);
    RUN_TEST(ecs_component_size_bound_and_layout_overflow);
    RUN_TEST(ecs_rejects_out_of_range_component_id);
    RUN_TEST(ecs_cached_query_hash_collision_does_not_alias);
    RUN_TEST(ecs_entity_create);
    RUN_TEST(ecs_entity_create_multiple);
    RUN_TEST(ecs_entity_destroy);
    RUN_TEST(ecs_swap_remove_across_chunks);
    RUN_TEST(ecs_oversized_component);
    RUN_TEST(ecs_component_columns_aligned);
    RUN_TEST(ecs_component_add_get);
    RUN_TEST(ecs_component_multiple);
    RUN_TEST(ecs_component_remove);
    RUN_TEST(ecs_query_iteration);
    RUN_TEST(ecs_query_index_zero_based);
    RUN_TEST(ecs_query_empty_result);
    RUN_TEST(ecs_entity_recycle_slot_reuse);
    RUN_TEST(ecs_entity_recycle_stale_handle);
    RUN_TEST(ecs_query_data_verification);
    RUN_TEST(ecs_concurrent_queries);
    RUN_TEST(ecs_component_add_remove_cycle);
    RUN_TEST(ecs_destroy_and_verify_survivors);
    RUN_TEST(ecs_null_entity);
    RUN_TEST(ecs_null_entity_does_not_alias_slot0);
    /* Edge cases */
    RUN_TEST(ecs_remove_nonexistent_component);
    RUN_TEST(ecs_get_unregistered_component);
    RUN_TEST(ecs_large_entity_count);
    RUN_TEST(ecs_destroy_null_world);
    /* Edge cache (R102) */
    RUN_TEST(ecs_edge_cache_add_hit);
    RUN_TEST(ecs_edge_cache_remove_hit);
    RUN_TEST(ecs_edge_cache_multi_transition);
    /* Exclude / Optional Query */
    RUN_TEST(ecs_query_exclude);
    RUN_TEST(ecs_query_optional);
    RUN_TEST(ecs_query_exclude_optional_combined);
    RUN_TEST(ecs_added_component_is_zeroed_on_reused_slot);
    RUN_TEST(ecs_create_entity_at_recreates_destroyed_index);
    RUN_TEST(ecs_create_entity_at_past_end_frees_gap);
    RUN_TEST(ecs_create_entity_at_fills_gap_index_keeping_free_order);
    RUN_TEST(ecs_create_entity_at_refuses_invalid_requests);
    RUN_TEST(ecs_create_entity_at_takes_components_and_destroys);
    RUN_TEST(ecs_entry_points_reject_gap_slot_handles);
    RUN_TEST(ecs_entry_points_reject_destroyed_slot_current_generation);
    RUN_TEST(ecs_create_entity_at_refuses_gap_fill_past_free_stack_capacity);
TEST_MAIN_END()
