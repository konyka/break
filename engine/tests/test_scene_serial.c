/* ==========================================================================
 *  test_scene_serial.c — Unit tests for BSCN binary scene serialization.
 * ========================================================================== */

#include "test_framework.h"
#include <scene/scene_serial.h>
#include <ecs/ecs.h>
#include <asset/asset.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

/* ----------------------------------------------------------------------- */
/*  Header format validation                                                */
/* ----------------------------------------------------------------------- */

TEST(bscn_magic_value)
{
    /* BSCN_MAGIC = 0x4E534342, stored as LE bytes: 42='B', 43='C', 53='S', 4E='N' */
    u32 magic = BSCN_MAGIC;
    u8 *bytes = (u8 *)&magic;
    ASSERT_EQ(bytes[0], (u8)'B');
    ASSERT_EQ(bytes[1], (u8)'C');
    ASSERT_EQ(bytes[2], (u8)'S');
    ASSERT_EQ(bytes[3], (u8)'N');
}

TEST(bscn_version)
{
    /* R585: v2 — RESOURCES material descriptor f[8]->f[12] (+occlusion strength,
     * +emissive factor rgb) + u2 texture-presence bits; v1 files stay loadable
     * (see load_binary_v1_resources_defaults). */
    ASSERT_EQ(BSCN_VERSION, 3u); /* R605: v3 — per-slot texture links */
    ASSERT_EQ(BSCN_VERSION_V1, 1u);
}

TEST(bscn_header_size)
{
    /* Header is 3 u32 fields = 12 bytes */
    ASSERT_EQ(sizeof(BscnHeader), 12u);
}

TEST(bscn_chunk_entry_size)
{
    /* ChunkEntry is 3 u32 fields = 12 bytes */
    ASSERT_EQ(sizeof(BscnChunkEntry), 12u);
}

/* ----------------------------------------------------------------------- */
/*  load_binary rejects invalid files                                       */
/* ----------------------------------------------------------------------- */

TEST(load_binary_null_args)
{
    ASSERT_TRUE(!scene_load_binary(NULL, NULL, "/tmp/nonexistent.bscn"));
}

TEST(load_binary_nonexistent_file)
{
    char path[128];
    test_tmp(path, sizeof(path), "scene_no_such_file.bscn");
    remove(path);

    World w = {0};
    ASSERT_TRUE(!scene_load_binary(&w, NULL, path));
}

TEST(load_binary_bad_magic)
{
    /* Write a file with wrong magic */
    char path[512]; test_tmp(path, sizeof path, "test_bad_magic.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    {
        BscnHeader h = {0};
        h.magic = 0xDEADBEEF;
        h.version = BSCN_VERSION;
        h.chunk_count = 0;
        FILE *fp = fopen(path, "wb");
        if (fp) { fwrite(&h, sizeof(h), 1, fp); fclose(fp); }
    }
    World w = {0};
    ASSERT_TRUE(!scene_load_binary(&w, NULL, path));
    remove(path);
}

TEST(load_binary_bad_version)
{
    /* Write a file with wrong version */
    char path[512]; test_tmp(path, sizeof path, "test_bad_version.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    {
        BscnHeader h = {0};
        h.magic = BSCN_MAGIC;
        h.version = 999;
        h.chunk_count = 0;
        FILE *fp = fopen(path, "wb");
        if (fp) { fwrite(&h, sizeof(h), 1, fp); fclose(fp); }
    }
    World w = {0};
    ASSERT_TRUE(!scene_load_binary(&w, NULL, path));
    remove(path);
}

TEST(load_binary_truncated)
{
    /* Write a file smaller than header */
    char path[512]; test_tmp(path, sizeof path, "test_truncated.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    {
        u8 data[4] = {0};
        FILE *fp = fopen(path, "wb");
        if (fp) { fwrite(data, sizeof(data), 1, fp); fclose(fp); }
    }
    World w = {0};
    ASSERT_TRUE(!scene_load_binary(&w, NULL, path));
    remove(path);
}

TEST(load_binary_too_many_chunks)
{
    /* chunk_count > 64 should be rejected */
    char path[512]; test_tmp(path, sizeof path, "test_many_chunks.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    {
        BscnHeader h = {0};
        h.magic = BSCN_MAGIC;
        h.version = BSCN_VERSION;
        h.chunk_count = 100;
        FILE *fp = fopen(path, "wb");
        if (fp) { fwrite(&h, sizeof(h), 1, fp); fclose(fp); }
    }
    World w = {0};
    ASSERT_TRUE(!scene_load_binary(&w, NULL, path));
    remove(path);
}

/* Chunk payloads must follow the chunk table, including chunks the loader
 * intentionally ignores for forward compatibility. */
TEST(load_binary_rejects_chunk_overlapping_table)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_table_overlap.bscn");
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 1 };
    BscnChunkEntry entry = { .type = BSCN_CHUNK_HIERARCHY,
                             .offset = (u32)sizeof(BscnHeader),
                             .size = (u32)sizeof(BscnChunkEntry) };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&entry, sizeof(entry), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_probe_binary(path));
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* A COMPONENTS instance belongs to exactly one saved entity.  Unknown component
 * types may be skipped for forward compatibility, but an invalid owner index
 * is not a compatible extension of a known record. */
TEST(load_binary_rejects_component_instance_without_entity)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_component_bad_entity.bscn");
    const u32 entity_chunk[] = { 1u, 1u, 0u };
    const u32 component_chunk[] = { 1u, 1u, sizeof(u32), 1u, 1u, 0xA5A5A5A5u };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_ENTITIES, .offset = base, .size = sizeof(entity_chunk) },
        { .type = BSCN_CHUNK_COMPONENTS, .offset = base + sizeof(entity_chunk),
          .size = sizeof(component_chunk) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(component_chunk, sizeof(component_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    ASSERT_TRUE(scene_probe_binary(path));
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* The writer emits at most one instance of a component type per saved entity. */
TEST(load_binary_rejects_excessive_component_instances)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_many_component_instances.bscn");
    const u32 entity_chunk[] = { 1u, 1u, 0u };
    const u32 component_chunk[] = {
        1u, 1u, sizeof(u32), 2u,
        0u, 0x11111111u,
        0u, 0x22222222u
    };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_ENTITIES, .offset = base, .size = sizeof(entity_chunk) },
        { .type = BSCN_CHUNK_COMPONENTS, .offset = base + sizeof(entity_chunk),
          .size = sizeof(component_chunk) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(component_chunk, sizeof(component_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* A writer emits one record for each registered component type.  Duplicate
 * records would otherwise make the final payload silently win by table order. */
TEST(load_binary_rejects_duplicate_component_type)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_duplicate_component_type.bscn");
    const u32 entity_chunk[] = { 1u, 1u, 0u };
    const u32 component_chunk[] = {
        2u,
        1u, sizeof(u32), 1u, 0u, 0x11111111u,
        1u, sizeof(u32), 1u, 0u, 0x22222222u
    };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_ENTITIES, .offset = base, .size = sizeof(entity_chunk) },
        { .type = BSCN_CHUNK_COMPONENTS, .offset = base + sizeof(entity_chunk),
          .size = sizeof(component_chunk) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(component_chunk, sizeof(component_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* Defined v1 chunks have no extension trailer.  Only unknown chunk types are
 * forward-compatible skips; otherwise a malformed payload is accepted as a
 * valid prefix and its bytes are silently ignored. */
TEST(load_binary_rejects_known_chunk_trailing_bytes)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_known_chunk_trailer.bscn");
    const u32 entity_chunk[] = { 1u, 1u, 0u, 0xDEADBEEFu };
    const u32 base = (u32)sizeof(BscnHeader) + (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 1 };
    BscnChunkEntry entry = { .type = BSCN_CHUNK_ENTITIES,
                             .offset = base, .size = sizeof(entity_chunk) };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&entry, sizeof(entry), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* An ECS archetype key is a set.  Repeated IDs cannot be emitted by the
 * writer and otherwise make the loader silently accept a malformed entity. */
TEST(load_binary_rejects_duplicate_entity_component_type)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_duplicate_entity_component.bscn");
    const u32 entity_chunk[] = { 1u, 1u, 2u, 1u, 1u };
    const u32 base = (u32)sizeof(BscnHeader) + (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 1 };
    BscnChunkEntry entry = { .type = BSCN_CHUNK_ENTITIES,
                             .offset = base, .size = sizeof(entity_chunk) };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&entry, sizeof(entry), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* Saved entities are live handles, whose generations are never zero.  Loading
 * zero as the newly-created generation instead silently changes the identity. */
TEST(load_binary_rejects_zero_entity_generation)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_zero_entity_generation.bscn");
    const u32 entity_chunk[] = { 1u, 0u, 0u };
    const u32 base = (u32)sizeof(BscnHeader) + (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 1 };
    BscnChunkEntry entry = { .type = BSCN_CHUNK_ENTITIES,
                             .offset = base, .size = sizeof(entity_chunk) };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&entry, sizeof(entry), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* COMPONENTS must agree with the archetype declared by ENTITIES. */
TEST(load_binary_rejects_component_not_declared_by_entity)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_undeclared_component.bscn");
    const u32 entity_chunk[] = { 1u, 1u, 0u };
    const u32 component_chunk[] = { 1u, 1u, sizeof(u32), 1u, 0u, 0x12345678u };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_ENTITIES, .offset = base, .size = sizeof(entity_chunk) },
        { .type = BSCN_CHUNK_COMPONENTS, .offset = base + sizeof(entity_chunk),
          .size = sizeof(component_chunk) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(component_chunk, sizeof(component_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* ENTITIES declares the complete local archetype.  The writer therefore emits
 * one matching COMPONENTS instance for every declared, compatible component. */
TEST(load_binary_rejects_declared_component_without_instance)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_missing_component_instance.bscn");
    const u32 entity_chunk[] = { 1u, 1u, 1u, 1u };
    const u32 component_chunk[] = { 1u, 1u, sizeof(u32), 0u };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_ENTITIES, .offset = base, .size = sizeof(entity_chunk) },
        { .type = BSCN_CHUNK_COMPONENTS, .offset = base + sizeof(entity_chunk),
          .size = sizeof(component_chunk) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(component_chunk, sizeof(component_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

TEST(load_binary_rejects_declared_component_without_type_record)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_missing_component_record.bscn");
    const u32 entity_chunk[] = { 1u, 1u, 1u, 1u };
    const u32 component_chunk[] = { 0u };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_ENTITIES, .offset = base, .size = sizeof(entity_chunk) },
        { .type = BSCN_CHUNK_COMPONENTS, .offset = base + sizeof(entity_chunk),
          .size = sizeof(component_chunk) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(component_chunk, sizeof(component_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

TEST(load_binary_rejects_duplicate_component_instance_owner)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_duplicate_component_owner.bscn");
    const u32 entity_chunk[] = { 2u, 1u, 1u, 1u, 1u, 1u, 1u };
    const u32 component_chunk[] = {
        1u, 1u, sizeof(u32), 2u, 0u, 0x11111111u, 0u, 0x22222222u
    };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_ENTITIES, .offset = base, .size = sizeof(entity_chunk) },
        { .type = BSCN_CHUNK_COMPONENTS, .offset = base + sizeof(entity_chunk),
          .size = sizeof(component_chunk) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(component_chunk, sizeof(component_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* Skipped future component payloads still use the one-instance-per-entity
 * record shape.  Compatibility does not permit ambiguous duplicate owners. */
TEST(load_binary_rejects_duplicate_unknown_component_instance_owner)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_duplicate_unknown_component_owner.bscn");
    const u32 entity_chunk[] = { 2u, 1u, 0u, 1u, 0u };
    /* Two records fit the entity-count bound but both point at entity 0. */
    const u32 duplicate_component_chunk[] = {
        1u, ECS_MAX_COMPONENTS, sizeof(u32), 2u,
        0u, 0x11111111u, 0u, 0x22222222u
    };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_ENTITIES, .offset = base, .size = sizeof(entity_chunk) },
        { .type = BSCN_CHUNK_COMPONENTS, .offset = base + sizeof(entity_chunk),
          .size = sizeof(duplicate_component_chunk) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(duplicate_component_chunk, sizeof(duplicate_component_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* A v1 COMPONENTS chunk is grouped by type, so a future type remains a single
 * record even when this engine skips its payload for compatibility. */
TEST(load_binary_rejects_duplicate_unknown_component_type)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_duplicate_unknown_component_type.bscn");
    const u32 entity_chunk[] = { 1u, 1u, 0u };
    const u32 component_chunk[] = {
        2u,
        ECS_MAX_COMPONENTS, sizeof(u32), 1u, 0u, 0x11111111u,
        ECS_MAX_COMPONENTS, sizeof(u32), 0u
    };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_ENTITIES, .offset = base, .size = sizeof(entity_chunk) },
        { .type = BSCN_CHUNK_COMPONENTS, .offset = base + sizeof(entity_chunk),
          .size = sizeof(component_chunk) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(entity_chunk, sizeof(entity_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(component_chunk, sizeof(component_chunk), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* The writer emits exactly one COMPONENTS chunk; multiple chunks make the
 * final component state depend on table order. */
TEST(load_binary_rejects_duplicate_components_chunk)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_duplicate_components_chunk.bscn");
    const u32 empty_entities[] = { 0u };
    const u32 empty_components[] = { 0u };
    const u32 base = (u32)sizeof(BscnHeader) + 3u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 3 };
    BscnChunkEntry table[3] = {
        { .type = BSCN_CHUNK_ENTITIES, .offset = base, .size = sizeof(empty_entities) },
        { .type = BSCN_CHUNK_COMPONENTS, .offset = base + sizeof(empty_entities),
          .size = sizeof(empty_components) },
        { .type = BSCN_CHUNK_COMPONENTS, .offset = base + sizeof(empty_entities) + sizeof(empty_components),
          .size = sizeof(empty_components) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(empty_entities, sizeof(empty_entities), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(empty_components, sizeof(empty_components), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(empty_components, sizeof(empty_components), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* v1 writer output contains one optional SCENE_NODES and RESOURCES payload
 * each.  Repeated payloads make the result depend on chunk-table ordering. */
TEST(load_binary_rejects_duplicate_scene_nodes_chunk)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_duplicate_scene_nodes.bscn");
    const u32 empty_nodes[] = { 0u };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_SCENE_NODES, .offset = base, .size = sizeof(empty_nodes) },
        { .type = BSCN_CHUNK_SCENE_NODES, .offset = base + sizeof(empty_nodes),
          .size = sizeof(empty_nodes) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(empty_nodes, sizeof(empty_nodes), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(empty_nodes, sizeof(empty_nodes), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* v1 node flags only encode has_mesh (bit 0) and skinned (bit 1).  Unknown
 * bits cannot be produced by the writer and must not be silently discarded. */
TEST(load_binary_rejects_unknown_node_flags)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_unknown_node_flags.bscn");
    const u32 base = (u32)sizeof(BscnHeader) + (u32)sizeof(BscnChunkEntry);
    const u32 count = 1u;
    Mat4 identity = mat4_identity();
    const u32 fields[] = { UINT32_MAX, 0u, 0u, 0u, 4u };
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 1 };
    BscnChunkEntry entry = {
        .type = BSCN_CHUNK_SCENE_NODES,
        .offset = base,
        .size = (u32)sizeof(count) + 2u * (u32)sizeof(identity) + (u32)sizeof(fields)
    };
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&entry, sizeof(entry), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&count, sizeof(count), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&identity, sizeof(identity), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&identity, sizeof(identity), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(fields, sizeof(fields), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

TEST(load_binary_rejects_duplicate_resources_chunk)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_duplicate_resources.bscn");
    const u32 empty_resources[] = { 0u };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_RESOURCES, .offset = base, .size = sizeof(empty_resources) },
        { .type = BSCN_CHUNK_RESOURCES, .offset = base + sizeof(empty_resources),
          .size = sizeof(empty_resources) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(empty_resources, sizeof(empty_resources), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(empty_resources, sizeof(empty_resources), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* v1 resource flags only encode whether a descriptor is inlined (bit 0). */
TEST(load_binary_rejects_unknown_resource_flags)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_unknown_resource_flags.bscn");
    const u32 base = (u32)sizeof(BscnHeader) + (u32)sizeof(BscnChunkEntry);
    const u32 count = 1u, type = BSCN_RES_MESH, ref_index = 0u;
    const u32 flags = 2u, path_len = 0u;
    const u64 guid = 1u;
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 1 };
    BscnChunkEntry entry = {
        .type = BSCN_CHUNK_RESOURCES,
        .offset = base,
        .size = (u32)sizeof(count) + (u32)sizeof(guid) +
                (u32)sizeof(type) + (u32)sizeof(ref_index) +
                (u32)sizeof(flags) + (u32)sizeof(path_len)
    };
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&entry, sizeof(entry), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&count, sizeof(count), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&guid, sizeof(guid), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&type, sizeof(type), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&ref_index, sizeof(ref_index), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&flags, sizeof(flags), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&path_len, sizeof(path_len), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* Chunk payloads are distinct regions in writer output.  Overlap gives one
 * byte range multiple logical meanings, even when both chunks are skipped. */
TEST(load_binary_rejects_overlapping_chunk_payloads)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_overlapping_payloads.bscn");
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    const u32 payload = 0u;
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_HIERARCHY, .offset = base, .size = sizeof(payload) },
        { .type = 0xF00Du, .offset = base, .size = sizeof(payload) }
    };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&payload, sizeof(payload), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_probe_binary(path));
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* The writer emits at most one record per registered component type.  A
 * larger count is malformed rather than a forward-compatible empty payload. */
TEST(load_binary_rejects_excessive_component_type_count)
{
    char path[512];
    test_tmp(path, sizeof path, "test_bscn_many_component_types.bscn");
    const u32 type_count = ECS_MAX_COMPONENTS + 1u;
    const u32 chunk_size = sizeof(u32) + type_count * 3u * sizeof(u32);
    const u32 chunk_offset = (u32)sizeof(BscnHeader) + (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION, .chunk_count = 1 };
    BscnChunkEntry entry = { .type = BSCN_CHUNK_COMPONENTS,
                             .offset = chunk_offset, .size = chunk_size };

    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&entry, sizeof(entry), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(&type_count, sizeof(type_count), 1, fp), (usize)1);
    for (u32 i = 0; i < type_count; i++) {
        const u32 empty_header[3] = { i, 0u, 0u };
        ASSERT_EQ(fwrite(empty_header, sizeof(empty_header), 1, fp), (usize)1);
    }
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* ----------------------------------------------------------------------- */
/*  save_binary validation                                                  */
/* ----------------------------------------------------------------------- */

TEST(save_binary_null_world)
{
    ASSERT_TRUE(!scene_save_binary(NULL, NULL, "/tmp/test.bscn", NULL));
}

TEST(bytebuf_reserve_rejects_u32_wrap)
{
    ASSERT_TRUE(scene_serial_test_bytebuf_rejects_wrap());
}

TEST(prefab_block_rejects_u32_wrap)
{
    ASSERT_TRUE(scene_serial_test_prefab_block_rejects_wrap());
}

TEST(save_binary_null_path)
{
    World w = {0};
    ASSERT_TRUE(!scene_save_binary(&w, NULL, NULL, NULL));
}

/* R482: stdio can defer a write error until fclose (for example /dev/full). */
TEST(save_binary_reports_close_failure)
{
#if defined(ENGINE_PLATFORM_WINDOWS)
    /* /dev/full is a POSIX error-injection facility. */
#else
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_save_binary(w, NULL, "/dev/full", NULL));
    world_destroy(w);
#endif
}

TEST(save_json_reports_close_failure)
{
#if defined(ENGINE_PLATFORM_WINDOWS)
    /* /dev/full is a POSIX error-injection facility. */
#else
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_save_json(w, NULL, "/dev/full", NULL));
    world_destroy(w);
#endif
}

TEST(save_prefab_reports_close_failure)
{
#if defined(ENGINE_PLATFORM_WINDOWS)
    /* /dev/full is a POSIX error-injection facility. */
#else
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Entity entity = world_create_entity(w);
    ASSERT_TRUE(entity_valid(entity));
    ASSERT_FALSE(scene_save_prefab(w, &entity, 1u, "/dev/full"));
    world_destroy(w);
#endif
}

/* ----------------------------------------------------------------------- */
/*  JSON format validation                                                  */
/* ----------------------------------------------------------------------- */

TEST(load_json_nonexistent)
{
    char path[128];
    test_tmp(path, sizeof(path), "scene_no_such_file.json");
    remove(path);

    World w = {0};
    ASSERT_TRUE(!scene_load_json(&w, NULL, path));
}

TEST(save_json_null_world)
{
    ASSERT_TRUE(!scene_save_json(NULL, NULL, "/tmp/test.json", NULL));
}

/* ----------------------------------------------------------------------- */
/*  Edge Cases                                                              */
/* ----------------------------------------------------------------------- */

TEST(load_binary_empty_path)
{
    World w = {0};
    /* Empty path should fail gracefully */
    ASSERT_TRUE(!scene_load_binary(&w, NULL, ""));
}

TEST(save_binary_empty_path)
{
    World w = {0};
    /* Empty path should fail gracefully */
    ASSERT_TRUE(!scene_save_binary(&w, NULL, "", NULL));
}

TEST(load_json_empty_path)
{
    World w = {0};
    /* Empty path should fail gracefully */
    ASSERT_TRUE(!scene_load_json(&w, NULL, ""));
}

TEST(load_json_rejects_zero_entity_generation)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_zero_entity_generation.json");
    const char *doc = "{\"version\":1,\"entities\":[{\"gen\":0,\"components\":[]}]}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_json(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* JSON saves contain one complete object for each entity component.  Duplicate
 * type objects otherwise make the final value depend on input order. */
TEST(load_json_rejects_duplicate_component_type)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_duplicate_component_type.json");
    const char *doc =
        "{\"version\":1,\"entities\":[{\"gen\":1,\"components\":["
        "{\"type\":1,\"size\":4,\"data\":\"11111111\"},"
        "{\"type\":1,\"size\":4,\"data\":\"22222222\"}]}]}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    ASSERT_FALSE(scene_load_json(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* A JSON component record has one type, size and payload.  Repeating any
 * field lets key order select the resulting component definition. */
TEST(load_json_rejects_duplicate_component_fields)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_duplicate_component_field.json");
    const char *docs[] = {
        "{\"version\":1,\"entities\":[{\"components\":[{\"type\":1,\"type\":2,\"size\":4,\"data\":\"01000000\"}]}]}",
        "{\"version\":1,\"entities\":[{\"components\":[{\"type\":1,\"size\":4,\"size\":8,\"data\":\"0100000002000000\"}]}]}",
        "{\"version\":1,\"entities\":[{\"components\":[{\"type\":1,\"size\":4,\"data\":\"01000000\",\"data\":\"02000000\"}]}]}"
    };

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    for (u32 i = 0; i < (u32)(sizeof(docs) / sizeof(docs[0])); i++) {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(docs[i], 1, strlen(docs[i]), fp) == strlen(docs[i]));
        ASSERT_TRUE(fclose(fp) == 0);
        ASSERT_FALSE(scene_load_json(w, NULL, path));
    }

    const char *valid =
        "{\"version\":1,\"future\":[{\"nested\":[true,null]}]}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(valid, 1, strlen(valid), fp) == strlen(valid));
    ASSERT_TRUE(fclose(fp) == 0);
    ASSERT_TRUE(scene_load_json(w, NULL, path));

    world_destroy(w);
    remove(path);
}

TEST(load_json_rejects_component_data_before_size)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_component_data_before_size.json");
    const char *doc =
        "{\"version\":1,\"entities\":[{\"components\":[{"
        "\"type\":1,\"data\":\"\",\"size\":4}]}]}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    ASSERT_FALSE(scene_load_json(w, NULL, path));
    world_destroy(w);
    remove(path);
}

TEST(load_json_rejects_incomplete_component_record)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_incomplete_component.json");
    const char *docs[] = {
        "{\"version\":1,\"entities\":[{\"components\":[{\"size\":4,\"data\":\"00000000\"}]}]}",
        "{\"version\":1,\"entities\":[{\"components\":[{\"type\":1,\"data\":\"\"}]}]}",
        "{\"version\":1,\"entities\":[{\"components\":[{\"type\":1,\"size\":4}]}]}"
    };

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1u, sizeof(u32));
    for (u32 i = 0; i < (u32)(sizeof(docs) / sizeof(docs[0])); i++) {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(docs[i], 1, strlen(docs[i]), fp) == strlen(docs[i]));
        ASSERT_EQ(fclose(fp), 0);
        ASSERT_FALSE(scene_load_json(w, NULL, path));
    }
    world_destroy(w);
    remove(path);
}

TEST(load_json_rejects_component_when_archetypes_are_exhausted)
{
    char path[512], binary_path[512];
    test_tmp(path, sizeof path, "test_json_component_archetype_limit.json");
    test_tmp(binary_path, sizeof binary_path, "test_bscn_component_archetype_limit.bscn");
    const char *doc =
        "{\"version\":1,\"entities\":[{\"gen\":1,\"components\":["
        "{\"type\":10,\"size\":4,\"data\":\"01000000\"}]}]}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
    ASSERT_EQ(fclose(fp), 0);

    World *source = world_create();
    ASSERT_NOT_NULL(source);
    world_register_component(source, 10u, sizeof(u32));
    Entity source_entity = world_create_entity(source);
    ASSERT_TRUE(entity_valid(source_entity));
    u32 *source_value = (u32 *)world_add_component(source, source_entity, 10u);
    ASSERT_NOT_NULL(source_value);
    *source_value = 1u;
    ASSERT_TRUE(scene_save_binary(source, NULL, binary_path, NULL));

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    for (u32 type = 0; type <= 10u; type++)
        world_register_component(w, type, sizeof(u32));
    for (u32 mask = 1; mask < ECS_MAX_ARCHETYPES; mask++) {
        Entity e = world_create_entity(w);
        ASSERT_TRUE(entity_valid(e));
        for (u32 bit = 0; bit < 10u; bit++) {
            if (mask & ((u32)1 << bit))
                ASSERT_NOT_NULL(world_add_component(w, e, bit));
        }
    }

    ASSERT_FALSE(scene_load_json(w, NULL, path));
    ASSERT_FALSE(scene_load_binary(w, NULL, binary_path));
    world_destroy(w);
    world_destroy(source);
    remove(path);
    remove(binary_path);
}

/* An entity has one serialized generation.  Repeating it lets input order
 * select the final unified ID instead of describing one canonical handle. */
TEST(load_json_rejects_duplicate_entity_generation)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_duplicate_entity_generation.json");
    const char *doc =
        "{\"version\":1,\"entities\":[{\"gen\":1,\"gen\":2,\"components\":[]}]}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_json(w, NULL, path));
    world_destroy(w);
    remove(path);
}

TEST(load_json_rejects_duplicate_entity_components)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_duplicate_entity_components.json");
    const char *doc =
        "{\"version\":1,\"entities\":[{\"gen\":1,\"components\":[],\"components\":[]}]}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_json(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* A JSON save has one entities array.  Repeating it silently appends another
 * batch of entities, making the loaded world depend on duplicate key order. */
TEST(load_json_rejects_duplicate_entities_key)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_duplicate_entities_key.json");
    const char *doc =
        "{\"version\":1,\"entities\":[],\"entities\":[]}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_json(w, NULL, path));
    world_destroy(w);
    remove(path);
}

TEST(load_json_rejects_duplicate_nodes_key)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_duplicate_nodes_key.json");
    const char *doc =
        "{\"version\":1,\"entities\":[],\"nodes\":[],\"nodes\":[]}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    Scene scene; memset(&scene, 0, sizeof(scene));
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_json(w, &scene, path));
    scene_serial_free(&scene);
    world_destroy(w);
    remove(path);
}

/* A scene document must consume the complete file.  Ignoring a trailing value
 * makes a valid prefix hide appended, unparsed scene data. */
TEST(load_json_rejects_trailing_content)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_trailing_content.json");
    const char *doc = "{\"version\":1,\"entities\":[]}{}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
    ASSERT_TRUE(fclose(fp) == 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_json(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* JSON object members need exactly one comma between them and never one before
 * the closing brace.  The tailored parser must not accept malformed syntax. */
TEST(load_json_rejects_invalid_object_member_separators)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_bad_object_separator.json");
    const char *docs[] = {
        "{\"version\":1 \"entities\":[]}",
        "{\"version\":1,}",
        "{\"version\":1,\"entities\":[{\"gen\":1 \"components\":[]}]}",
        "{\"version\":1,\"entities\":[{\"gen\":1,}]}",
        "{\"version\":1,\"entities\":[{\"components\":[{\"type\":1 \"size\":0}]}]}",
        "{\"version\":1,\"entities\":[{\"components\":[{\"type\":1,}]}]}",
        "{\"version\":1,\"nodes\":[{\"parent\":0 \"mesh\":0}]}",
        "{\"version\":1,\"nodes\":[{\"parent\":0,}]}"
    };

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    for (u32 i = 0; i < (u32)(sizeof(docs) / sizeof(docs[0])); i++) {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(docs[i], 1, strlen(docs[i]), fp) == strlen(docs[i]));
        ASSERT_TRUE(fclose(fp) == 0);
        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_FALSE(scene_load_json(w, &dst, path));
        scene_serial_free(&dst);
    }

    const char *valid =
        "{\"version\":1,\"future_number\":-1.5e+2,\"future_bool\":true,\"future_null\":null}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(valid, 1, strlen(valid), fp) == strlen(valid));
    ASSERT_TRUE(fclose(fp) == 0);
    ASSERT_TRUE(scene_load_json(w, NULL, path));

    world_destroy(w);
    remove(path);
}

TEST(load_json_rejects_trailing_nodes_array_comma)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_trailing_nodes_comma.json");
    const char *doc = "{\"version\":1,\"nodes\":[{},]}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
    ASSERT_TRUE(fclose(fp) == 0);

    World *w = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_json(w, &dst, path));
    scene_serial_free(&dst);
    world_destroy(w);
    remove(path);
}

/* Unknown fields remain forward-compatible, but their values must still be
 * valid JSON values rather than arbitrary bare tokens. */
TEST(load_json_rejects_invalid_unknown_primitive)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_invalid_unknown_primitive.json");
    const char *docs[] = {
        "{\"version\":1,\"future\":garbage}",
        "{\"version\":1,\"entities\":[{\"future\":garbage}]}",
        "{\"version\":1,\"entities\":[{\"components\":[{\"future\":garbage}]}]}",
        "{\"version\":1,\"nodes\":[{\"future\":garbage}]}"
    };

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    for (u32 i = 0; i < (u32)(sizeof(docs) / sizeof(docs[0])); i++) {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(docs[i], 1, strlen(docs[i]), fp) == strlen(docs[i]));
        ASSERT_TRUE(fclose(fp) == 0);
        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_FALSE(scene_load_json(w, &dst, path));
        scene_serial_free(&dst);
    }

    world_destroy(w);
    remove(path);
}

/* Forward-compatible unknown compound values still need properly matched
 * object and array delimiters. */
TEST(load_json_rejects_mismatched_unknown_compound_delimiters)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_bad_unknown_compound.json");
    const char *docs[] = {
        "{\"version\":1,\"future\":[}}",
        "{\"version\":1,\"future\":{]}}"
    };

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    for (u32 i = 0; i < (u32)(sizeof(docs) / sizeof(docs[0])); i++) {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(docs[i], 1, strlen(docs[i]), fp) == strlen(docs[i]));
        ASSERT_TRUE(fclose(fp) == 0);
        ASSERT_FALSE(scene_load_json(w, NULL, path));
    }

    const char *valid =
        "{\"version\":1,\"future\":\"quote:\\\" slash:\\\\ unicode:\\u4e2d\"}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(valid, 1, strlen(valid), fp) == strlen(valid));
    ASSERT_TRUE(fclose(fp) == 0);
    ASSERT_TRUE(scene_load_json(w, NULL, path));

    world_destroy(w);
    remove(path);
}

/* Skipping a future object or array must validate its own nested JSON grammar,
 * not merely find matching delimiters. */
TEST(load_json_rejects_invalid_unknown_compound_syntax)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_invalid_unknown_compound_syntax.json");
    const char *docs[] = {
        "{\"version\":1,\"future\":[garbage]}",
        "{\"version\":1,\"future\":{\"key\" 1}}",
        "{\"version\":1,\"future\":[1,]}",
        "{\"version\":1,\"future\":{\"key\":1 \"next\":2}}"
    };

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    for (u32 i = 0; i < (u32)(sizeof(docs) / sizeof(docs[0])); i++) {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(docs[i], 1, strlen(docs[i]), fp) == strlen(docs[i]));
        ASSERT_TRUE(fclose(fp) == 0);
        ASSERT_FALSE(scene_load_json(w, NULL, path));
    }

    world_destroy(w);
    remove(path);
}

TEST(load_json_rejects_invalid_unknown_strings)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_invalid_unknown_string.json");
    const char *docs[] = {
        "{\"version\":1,\"future\":\"\\q\"}",
        "{\"version\":1,\"future\":\"\\u12G4\"}",
        "{\"version\":1,\"future\":\"line\nfeed\"}"
    };

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    for (u32 i = 0; i < (u32)(sizeof(docs) / sizeof(docs[0])); i++) {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(docs[i], 1, strlen(docs[i]), fp) == strlen(docs[i]));
        ASSERT_TRUE(fclose(fp) == 0);
        ASSERT_FALSE(scene_load_json(w, NULL, path));
    }

    world_destroy(w);
    remove(path);
}

TEST(save_json_empty_path)
{
    World w = {0};
    /* Empty path should fail gracefully */
    ASSERT_TRUE(!scene_save_json(&w, NULL, "", NULL));
}

TEST(load_binary_zero_chunks)
{
    /* Valid file with zero chunks */
    char path[512]; test_tmp(path, sizeof path, "test_zero_chunks.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    {
        BscnHeader h = {0};
        h.magic = BSCN_MAGIC;
        h.version = BSCN_VERSION;
        h.chunk_count = 0;
        FILE *fp = fopen(path, "wb");
        if (fp) { fwrite(&h, sizeof(h), 1, fp); fclose(fp); }
    }
    World w = {0};
    /* Zero chunks should load successfully */
    bool ok = scene_load_binary(&w, NULL, path);
    /* May or may not succeed depending on implementation - just don't crash */
    (void)ok;
    remove(path);
}

TEST(load_binary_rollback_orphans_on_bad_components)
{
    /* R353: ENTITIES succeed then COMPONENTS fail → destroy created entities. */
    char path[512]; test_tmp(path, sizeof path, "test_rollback_orphans.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    {
        u32 ent_chunk[3] = {1u, 1u, 0u}; /* n, gen, comp_count */
        u32 comp_chunk[1] = {1u};        /* type_count only → truncated */

        BscnHeader h = {0};
        h.magic = BSCN_MAGIC;
        h.version = BSCN_VERSION;
        h.chunk_count = 2;
        BscnChunkEntry table[2];
        u32 base = (u32)sizeof(h) + 2u * (u32)sizeof(BscnChunkEntry);
        table[0].type = BSCN_CHUNK_ENTITIES;
        table[0].offset = base;
        table[0].size = (u32)sizeof(ent_chunk);
        table[1].type = BSCN_CHUNK_COMPONENTS;
        table[1].offset = base + (u32)sizeof(ent_chunk);
        table[1].size = (u32)sizeof(comp_chunk);

        FILE *fp = fopen(path, "wb");
        ASSERT_TRUE(fp != NULL);
        fwrite(&h, sizeof(h), 1, fp);
        fwrite(table, sizeof(table), 1, fp);
        fwrite(ent_chunk, sizeof(ent_chunk), 1, fp);
        fwrite(comp_chunk, sizeof(comp_chunk), 1, fp);
        fclose(fp);
    }

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    u32 live_before = 0;
    for (u32 i = 0; i < w->entity_count; i++) {
        if (world_entity_exists(w, w->entities[i])) live_before++;
    }

    ASSERT_TRUE(!scene_load_binary(w, NULL, path));

    u32 live_after = 0;
    for (u32 i = 0; i < w->entity_count; i++) {
        if (world_entity_exists(w, w->entities[i])) live_after++;
    }
    ASSERT_EQ(live_before, live_after);

    world_destroy(w);
    remove(path);
}

/* ----------------------------------------------------------------------- */
/*  Round 8: RESOURCES chunk + include_resources + generation restore       */
/* ----------------------------------------------------------------------- */

/* Build a small in-memory scene with 2 meshes + 2 materials (no GPU handles). */
static void make_scene(Scene *s) {
    memset(s, 0, sizeof(*s));
    s->mesh_count = 2;
    s->meshes = (Mesh *)calloc(2, sizeof(Mesh));
    s->meshes[0].index_count = 36;  s->meshes[0].vertex_count = 24;
    s->meshes[0].material_idx = 0;
    s->meshes[0].aabb_min = vec3(-1, -1, -1); s->meshes[0].aabb_max = vec3(1, 1, 1);
    s->meshes[1].index_count = 6;   s->meshes[1].vertex_count = 4;
    s->meshes[1].material_idx = 1;
    s->meshes[1].aabb_min = vec3(0, 0, 0);    s->meshes[1].aabb_max = vec3(2, 0, 2);

    s->material_count = 2;
    s->materials = (Material *)calloc(2, sizeof(Material));
    s->materials[0].base_color[0] = 0.25f; s->materials[0].base_color[1] = 0.5f;
    s->materials[0].base_color[2] = 0.75f; s->materials[0].base_color[3] = 1.0f;
    s->materials[0].metallic_factor = 0.1f; s->materials[0].roughness_factor = 0.8f;
    s->materials[0].emissive_strength = 0.0f; s->materials[0].alpha_cutoff = 0.5f;
    /* R585: v2 descriptor fields — occlusion strength + emissive factor rgb. */
    s->materials[0].occlusion_strength = 0.7f;
    s->materials[0].emissive_factor[0] = 0.2f;
    s->materials[0].emissive_factor[1] = 0.4f;
    s->materials[0].emissive_factor[2] = 0.6f;
    s->materials[0].alpha_mode = ALPHA_OPAQUE;
    s->materials[1].base_color[0] = 1.0f; s->materials[1].base_color[1] = 0.0f;
    s->materials[1].base_color[2] = 0.0f; s->materials[1].base_color[3] = 0.5f;
    s->materials[1].metallic_factor = 0.9f; s->materials[1].roughness_factor = 0.2f;
    s->materials[1].occlusion_strength = 1.0f; /* R585 */
    s->materials[1].emissive_factor[0] = 1.0f;
    s->materials[1].emissive_factor[2] = 0.5f;
    s->materials[1].alpha_mode = ALPHA_BLEND;
}

static void free_scene_src(Scene *s) {
    free(s->meshes);
    free(s->materials);
    free(s->texture_sources); /* R604 */
    /* R383: scene_load_binary also allocates `nodes` — and does so even for a
     * zero-node scene, so node_count==0 is no proof there is nothing to free. */
    scene_serial_free(s);
    memset(s, 0, sizeof(*s));
}

/* Reject the SCENE_NODES chunk by making its node count exceed the loader cap.
 * SCENE_NODES is written last, so RESOURCES has already been applied by then. */
static bool corrupt_scene_nodes_count(const char *path)
{
    FILE *f = fopen(path, "r+b");
    if (!f) return false;
    BscnHeader h;
    if (fread(&h, sizeof(h), 1, f) != 1) { fclose(f); return false; }
    bool done = false;
    for (u32 i = 0; i < h.chunk_count; i++) {
        BscnChunkEntry e;
        long ent_off = (long)(sizeof(BscnHeader) + i * sizeof(BscnChunkEntry));
        if (fseek(f, ent_off, SEEK_SET) != 0) break;
        if (fread(&e, sizeof(e), 1, f) != 1) break;
        if (e.type != BSCN_CHUNK_SCENE_NODES) continue;
        u32 bogus = 0xFFFFFFFFu;
        if (fseek(f, (long)e.offset, SEEK_SET) != 0) break;
        done = fwrite(&bogus, sizeof(bogus), 1, f) == 1;
        break;
    }
    fclose(f);
    return done;
}

/* R387: overwrite the RESOURCES chunk's entry count. Found by mutation fuzzing:
 * the count went straight into calloc(n, sizeof(SceneResource)). */
static bool set_resources_count(const char *path, u32 value)
{
    FILE *f = fopen(path, "r+b");
    if (!f) return false;
    BscnHeader h;
    if (fread(&h, sizeof(h), 1, f) != 1) { fclose(f); return false; }
    bool done = false;
    for (u32 i = 0; i < h.chunk_count; i++) {
        BscnChunkEntry e;
        long ent_off = (long)(sizeof(BscnHeader) + i * sizeof(BscnChunkEntry));
        if (fseek(f, ent_off, SEEK_SET) != 0) break;
        if (fread(&e, sizeof(e), 1, f) != 1) break;
        if (e.type != BSCN_CHUNK_RESOURCES) continue;
        if (fseek(f, (long)e.offset, SEEK_SET) != 0) break;
        done = fwrite(&value, sizeof(value), 1, f) == 1;
        break;
    }
    fclose(f);
    return done;
}

static bool patch_chunk_f32(const char *path, u32 chunk_type, u32 relative_offset)
{
    FILE *f = fopen(path, "r+b");
    if (!f) return false;
    BscnHeader h;
    bool done = fread(&h, sizeof(h), 1, f) == 1;
    for (u32 i = 0; done && i < h.chunk_count; i++) {
        BscnChunkEntry e;
        long entry_off = (long)(sizeof(BscnHeader) + i * sizeof(BscnChunkEntry));
        if (fseek(f, entry_off, SEEK_SET) != 0 || fread(&e, sizeof(e), 1, f) != 1)
            break;
        if (e.type != chunk_type || e.size < sizeof(f32) ||
            relative_offset > e.size - sizeof(f32)) continue;
        const f32 nonfinite = NAN;
        if (fseek(f, (long)e.offset + relative_offset, SEEK_SET) != 0)
            break;
        done = fwrite(&nonfinite, sizeof(nonfinite), 1, f) == 1;
        break;
    }
    fclose(f);
    return done;
}

/* BSCN resource descriptors and node matrices contain file-controlled floats.
 * Reject NaN before committing the staged Scene so rendering never observes it. */
TEST(load_binary_rejects_nonfinite_scene_values)
{
    char path[512]; test_tmp(path, sizeof path, "test_bscn_nonfinite.bscn");
    World *src_world = world_create();
    ASSERT_NOT_NULL(src_world);
    Scene src; make_scene(&src);
    src.node_count = 1;
    src.nodes = (SceneNode *)calloc(1, sizeof(SceneNode));
    ASSERT_NOT_NULL(src.nodes);
    src.nodes[0].parent_index = UINT32_MAX;
    src.nodes[0].local_transform = mat4_identity();
    src.nodes[0].world_transform = mat4_identity();
    SerializeOptions opts = { .include_resources = true, .pretty_json = false };
    const struct { u32 type; u32 relative_offset; } patches[] = {
        { BSCN_CHUNK_RESOURCES, 56u }, /* count + entry header + u0/u1/u2 + tex_slots (R605 v3) + f[0] */
        { BSCN_CHUNK_SCENE_NODES, 4u }, /* count + local_transform[0][0] */
        { BSCN_CHUNK_SCENE_NODES, 4u + (u32)sizeof(Mat4) },
    };

    for (usize i = 0; i < sizeof(patches) / sizeof(patches[0]); i++) {
        ASSERT_TRUE(scene_save_binary(src_world, &src, path, &opts));
        ASSERT_TRUE(patch_chunk_f32(path, patches[i].type, patches[i].relative_offset));

        World *dst_world = world_create();
        ASSERT_NOT_NULL(dst_world);
        Scene dst; memset(&dst, 0, sizeof(dst));
        dst.node_count = 1;
        dst.nodes = (SceneNode *)calloc(1, sizeof(SceneNode));
        dst.resources = (SceneResource *)calloc(1, sizeof(SceneResource));
        ASSERT_NOT_NULL(dst.nodes);
        ASSERT_NOT_NULL(dst.resources);
        dst.resources[0].f[0] = 9.0f;
        dst.nodes[0].local_transform = mat4_identity();
        dst.nodes[0].local_transform.e[3][0] = 9.0f;

        ASSERT_FALSE(scene_load_binary(dst_world, &dst, path));
        ASSERT_EQ(dst.node_count, 1u);
        ASSERT_EQ(dst.resource_count, 0u);
        ASSERT_TRUE(fabsf(dst.resources[0].f[0] - 9.0f) < 1e-6f);
        ASSERT_TRUE(fabsf(dst.nodes[0].local_transform.e[3][0] - 9.0f) < 1e-6f);

        scene_serial_free(&dst);
        world_destroy(dst_world);
    }

    /* Supplying no Scene only discards the loaded graph; it must not weaken
     * validation of the same file-controlled node transforms. */
    ASSERT_TRUE(scene_save_binary(src_world, &src, path, &opts));
    ASSERT_TRUE(patch_chunk_f32(path, BSCN_CHUNK_SCENE_NODES, 4u));
    World *discard_world = world_create();
    ASSERT_NOT_NULL(discard_world);
    ASSERT_FALSE(scene_load_binary(discard_world, NULL, path));
    world_destroy(discard_world);

    free_scene_src(&src);
    world_destroy(src_world);
    remove(path);
}

TEST(save_rejects_nonfinite_scene_values)
{
    char binary_path[512], json_path[512];
    test_tmp(binary_path, sizeof binary_path, "test_save_nonfinite.bscn");
    test_tmp(json_path, sizeof json_path, "test_save_nonfinite.json");
    World *w = world_create();
    Scene scene; memset(&scene, 0, sizeof(scene));
    ASSERT_NOT_NULL(w);
    scene.node_count = 1u;
    scene.nodes = (SceneNode *)calloc(1, sizeof(SceneNode));
    ASSERT_NOT_NULL(scene.nodes);
    scene.nodes[0].local_transform = mat4_identity();
    scene.nodes[0].world_transform = mat4_identity();
    scene.nodes[0].local_transform.e[0][0] = NAN;

    ASSERT_FALSE(scene_save_binary(w, &scene, binary_path, NULL));
    ASSERT_FALSE(scene_save_json(w, &scene, json_path, NULL));

    scene_serial_free(&scene);
    world_destroy(w);
    remove(binary_path);
    remove(json_path);
}

TEST(save_rejects_nodes_above_load_limit)
{
    char binary_path[512], json_path[512];
    test_tmp(binary_path, sizeof binary_path, "test_save_node_limit.bscn");
    test_tmp(json_path, sizeof json_path, "test_save_node_limit.json");
    World *w = world_create();
    Scene scene; memset(&scene, 0, sizeof(scene));
    ASSERT_NOT_NULL(w);
    scene.node_count = 64u * 1024u + 1u;
    scene.nodes = (SceneNode *)calloc(scene.node_count, sizeof(SceneNode));
    ASSERT_NOT_NULL(scene.nodes);

    ASSERT_FALSE(scene_save_binary(w, &scene, binary_path, NULL));
    ASSERT_FALSE(scene_save_json(w, &scene, json_path, NULL));

    scene_serial_free(&scene);
    world_destroy(w);
    remove(binary_path);
    remove(json_path);
}

TEST(save_rejects_missing_scene_node_storage)
{
    char binary_path[512], json_path[512];
    test_tmp(binary_path, sizeof binary_path, "test_save_missing_nodes.bscn");
    test_tmp(json_path, sizeof json_path, "test_save_missing_nodes.json");
    World *w = world_create();
    Scene scene; memset(&scene, 0, sizeof(scene));
    ASSERT_NOT_NULL(w);
    scene.node_count = 1u;

    ASSERT_FALSE(scene_save_binary(w, &scene, binary_path, NULL));
    ASSERT_FALSE(scene_save_json(w, &scene, json_path, NULL));

    world_destroy(w);
    remove(binary_path);
    remove(json_path);
}

TEST(save_binary_rejects_missing_resource_storage)
{
    char path[512];
    test_tmp(path, sizeof path, "test_save_missing_resources.bscn");
    World *w = world_create();
    Scene scene; memset(&scene, 0, sizeof(scene));
    ASSERT_NOT_NULL(w);

    scene.mesh_count = 1u;
    ASSERT_FALSE(scene_save_binary(w, &scene, path, NULL));
    scene.mesh_count = 0u;
    scene.material_count = 1u;
    ASSERT_FALSE(scene_save_binary(w, &scene, path, NULL));

    world_destroy(w);
    remove(path);
}

/* R396: overwrite the first entity's comp_count in the ENTITIES chunk. */
static bool set_first_entity_comp_count(const char *path, u32 value)
{
    FILE *f = fopen(path, "r+b");
    if (!f) return false;
    BscnHeader h;
    if (fread(&h, sizeof(h), 1, f) != 1) { fclose(f); return false; }
    bool done = false;
    for (u32 i = 0; i < h.chunk_count; i++) {
        BscnChunkEntry e;
        long ent_off = (long)(sizeof(BscnHeader) + i * sizeof(BscnChunkEntry));
        if (fseek(f, ent_off, SEEK_SET) != 0) break;
        if (fread(&e, sizeof(e), 1, f) != 1) break;
        if (e.type != BSCN_CHUNK_ENTITIES) continue;
        if (fseek(f, (long)e.offset + 8, SEEK_SET) != 0) break;
        done = fwrite(&value, sizeof(value), 1, f) == 1;
        break;
    }
    fclose(f);
    return done;
}

TEST(resources_count_bounded_by_chunk_size)
{
    char path[512]; test_tmp(path, sizeof path, "test_bscn_rescount.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    SerializeOptions opts = { .include_resources = true, .pretty_json = false };
    World *w = world_create();
    Scene src; make_scene(&src);
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    /* A count no chunk this small could hold must be rejected before it
     * reaches calloc, not turned into a ~1.2TB request. */
    ASSERT_TRUE(set_resources_count(path, 0xFFFFFFFFu));

    World *w2 = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(!scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.resource_count, 0u);

    free_scene_src(&dst); free_scene_src(&src);
    world_destroy(w); world_destroy(w2);
    remove(path);
}

TEST(entities_comp_count_bounded)
{
    char path[512]; test_tmp(path, sizeof path, "test_bscn_compcount.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    World *w = world_create();
    world_register_component(w, 1, sizeof(u32));
    Entity e = world_create_entity(w);
    world_add_component(w, e, 1);
    ASSERT_TRUE(scene_save_binary(w, NULL, path, NULL));
    ASSERT_TRUE(set_first_entity_comp_count(path, 1000u));

    World *w2 = world_create();
    world_register_component(w2, 1, sizeof(u32));
    u32 live_before = 0;
    for (u32 i = 0; i < w2->entity_count; i++) {
        if (world_entity_exists(w2, w2->entities[i])) live_before++;
    }
    ASSERT_TRUE(!scene_load_binary(w2, NULL, path));
    u32 live_after = 0;
    for (u32 i = 0; i < w2->entity_count; i++) {
        if (world_entity_exists(w2, w2->entities[i])) live_after++;
    }
    ASSERT_EQ(live_before, live_after);

    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* R398: scene_load_* read the entire file — reject before malloc. */
static bool write_sparse_file(const char *path, long size)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
#if defined(_POSIX_C_SOURCE) && _POSIX_C_SOURCE >= 200112L
    bool ok = ftruncate(fileno(f), (off_t)size) == 0;
#else
    bool ok = false;
    if (fseek(f, size - 1, SEEK_SET) == 0) ok = fputc('x', f) != EOF;
#endif
    fclose(f);
    return ok;
}

TEST(load_binary_rejects_oversized_file)
{
    char path[512]; test_tmp(path, sizeof path, "test_bscn_huge.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    ASSERT_TRUE(write_sparse_file(path, (long)BSCN_MAX_FILE_BYTES + 1));

    World *w = world_create();
    ASSERT_TRUE(!scene_load_binary(w, NULL, path));
    ASSERT_TRUE(!scene_probe_binary(path));

    world_destroy(w);
    remove(path);
}

TEST(load_json_rejects_oversized_file)
{
    char path[512]; test_tmp(path, sizeof path, "test_bscn_huge.json"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    ASSERT_TRUE(write_sparse_file(path, (long)BSCN_MAX_FILE_BYTES + 1));

    World *w = world_create();
    ASSERT_TRUE(!scene_load_json(w, NULL, path));

    world_destroy(w);
    remove(path);
}

/* R387: two ENTITIES chunks made the first pass call load_entities_chunk twice,
 * overwriting (and leaking) the first allocation. */
TEST(duplicate_entities_chunk_rejected)
{
    char path[512]; test_tmp(path, sizeof path, "test_bscn_dupents.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    SerializeOptions opts = { .include_resources = true, .pretty_json = false };
    World *w = world_create();
    Scene src; make_scene(&src);
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    /* Retype a second table slot to ENTITIES, pointing at the real one. */
    FILE *f = fopen(path, "r+b");
    ASSERT_NOT_NULL(f);
    BscnHeader h;
    ASSERT_TRUE(fread(&h, sizeof(h), 1, f) == 1);
    ASSERT_TRUE(h.chunk_count >= 2u);
    BscnChunkEntry ents_entry;
    memset(&ents_entry, 0, sizeof(ents_entry));
    bool found = false;
    for (u32 i = 0; i < h.chunk_count && !found; i++) {
        BscnChunkEntry e;
        fseek(f, (long)(sizeof(BscnHeader) + i * sizeof(BscnChunkEntry)), SEEK_SET);
        if (fread(&e, sizeof(e), 1, f) != 1) break;
        if (e.type == BSCN_CHUNK_ENTITIES) { ents_entry = e; found = true; }
    }
    ASSERT_TRUE(found);
    /* Slot 2 is HIERARCHY in the writer's fixed order; alias it to ENTITIES. */
    fseek(f, (long)(sizeof(BscnHeader) + 2u * sizeof(BscnChunkEntry)), SEEK_SET);
    ASSERT_TRUE(fwrite(&ents_entry, sizeof(ents_entry), 1, f) == 1);
    fclose(f);

    World *w2 = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(!scene_load_binary(w2, &dst, path));

    free_scene_src(&dst); free_scene_src(&src);
    world_destroy(w); world_destroy(w2);
    remove(path);
}

/* R384: a chunk that fails after RESOURCES was applied must not leave the
 * caller's Scene half-overwritten — scene_load_binary now stages and commits. */
TEST(failed_load_keeps_previous_scene)
{
    char pa[512]; test_tmp(pa, sizeof pa, "test_bscn_keep_a.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    char pb[512]; test_tmp(pb, sizeof pb, "test_bscn_keep_b.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    ASSERT_TRUE(strcmp(pa, pb) != 0);
    SerializeOptions opts = { .include_resources = true, .pretty_json = false };

    /* A: 2 meshes + 2 materials → 4 resources. */
    World *wa = world_create();
    Scene a; make_scene(&a);
    ASSERT_TRUE(scene_save_binary(wa, &a, pa, &opts));

    /* B: 1 mesh only → 1 resource, then corrupt its trailing SCENE_NODES. */
    World *wb = world_create();
    Scene b; memset(&b, 0, sizeof(b));
    b.mesh_count = 1;
    b.meshes = (Mesh *)calloc(1, sizeof(Mesh));
    ASSERT_TRUE(scene_save_binary(wb, &b, pb, &opts));
    ASSERT_TRUE(corrupt_scene_nodes_count(pb));

    World *wd = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(wd, &dst, pa));
    ASSERT_EQ(dst.resource_count, 4u);

    /* Loading B fails; A's manifest must survive intact rather than be swapped
     * for B's single entry. */
    World *wd2 = world_create();
    ASSERT_TRUE(!scene_load_binary(wd2, &dst, pb));
    ASSERT_EQ(dst.resource_count, 4u);
    ASSERT_TRUE(dst.resources != NULL);

    free_scene_src(&dst); free_scene_src(&a); free_scene_src(&b);
    world_destroy(wa); world_destroy(wb);
    world_destroy(wd); world_destroy(wd2);
    remove(pa); remove(pb);
}

TEST(resources_roundtrip_include)
{
    char path[512]; test_tmp(path, sizeof path, "test_res_include.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    World *w = world_create();
    Scene src; make_scene(&src);

    SerializeOptions opts = { .include_resources = true, .pretty_json = false };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    World *w2 = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));

    /* 2 meshes + 2 materials + 0 textures (no valid GPU handles). */
    ASSERT_EQ(dst.resource_count, 4u);

    /* Find mesh 0 and material 1, verify inlined descriptors round-tripped. */
    bool found_mesh0 = false, found_mat0 = false, found_mat1 = false;
    for (u32 i = 0; i < dst.resource_count; i++) {
        SceneResource *r = &dst.resources[i];
        ASSERT_TRUE((r->flags & 1u) != 0);   /* descriptor inlined */
        if (r->type == BSCN_RES_MESH && r->ref_index == 0) {
            found_mesh0 = true;
            ASSERT_EQ(r->u0, 36u);   /* index_count */
            ASSERT_EQ(r->u1, 24u);   /* vertex_count */
        }
        if (r->type == BSCN_RES_MATERIAL && r->ref_index == 0) {
            found_mat0 = true;
            /* R585: v2 descriptor fields round-trip */
            ASSERT_TRUE(fabsf(r->f[8] - 0.7f) < 1e-6f);  /* occlusion_strength */
            ASSERT_TRUE(fabsf(r->f[9] - 0.2f) < 1e-6f);  /* emissive_factor.r */
            ASSERT_TRUE(fabsf(r->f[10] - 0.4f) < 1e-6f);
            ASSERT_TRUE(fabsf(r->f[11] - 0.6f) < 1e-6f);
            ASSERT_EQ(r->u2, 0u); /* no textures -> no presence bits */
        }
        if (r->type == BSCN_RES_MATERIAL && r->ref_index == 1) {
            found_mat1 = true;
            ASSERT_TRUE(fabsf(r->f[0] - 1.0f) < 1e-6f);  /* base_color.r */
            ASSERT_TRUE(fabsf(r->f[3] - 0.5f) < 1e-6f);  /* base_color.a */
            ASSERT_EQ(r->u0, (u32)ALPHA_BLEND);
            /* R585: v2 descriptor fields round-trip */
            ASSERT_TRUE(fabsf(r->f[8] - 1.0f) < 1e-6f);  /* occlusion_strength */
            ASSERT_TRUE(fabsf(r->f[9] - 1.0f) < 1e-6f);  /* emissive_factor.r */
            ASSERT_TRUE(fabsf(r->f[10] - 0.0f) < 1e-6f);
            ASSERT_TRUE(fabsf(r->f[11] - 0.5f) < 1e-6f);
        }
    }
    ASSERT_TRUE(found_mesh0);
    ASSERT_TRUE(found_mat0);
    ASSERT_TRUE(found_mat1);

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

TEST(resources_roundtrip_refs_only)
{
    char path[512]; test_tmp(path, sizeof path, "test_res_refs.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    World *w = world_create();
    Scene src; make_scene(&src);

    SerializeOptions opts = { .include_resources = false, .pretty_json = false };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    World *w2 = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));

    ASSERT_EQ(dst.resource_count, 4u);
    for (u32 i = 0; i < dst.resource_count; i++) {
        SceneResource *r = &dst.resources[i];
        /* path-only: no descriptor inlined, but guid + type + ref kept. */
        ASSERT_EQ(r->flags & 1u, 0u);
        ASSERT_TRUE(r->guid != 0);
        ASSERT_EQ(r->u0, 0u);
        ASSERT_TRUE(fabsf(r->f[0]) < 1e-9f);
    }

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* R585: v2 material descriptor — occlusion_strength (f[8]) + emissive_factor
 * rgb (f[9..11]) + u2 texture-presence bits, and the occlusion texture handle
 * joins the texture-reference collection. */
TEST(resources_material_extended_descriptor_roundtrip)
{
    char path[512]; test_tmp(path, sizeof path, "test_res_mat_v2.bscn");
    World *w = world_create();
    Scene src; memset(&src, 0, sizeof(src));
    src.material_count = 1;
    src.materials = (Material *)calloc(1, sizeof(Material));
    ASSERT_NOT_NULL(src.materials);
    Material *m = &src.materials[0];
    m->alpha_mode = ALPHA_MASK;
    m->base_color[0] = 0.5f;
    m->metallic_factor = 0.3f; m->roughness_factor = 0.6f;
    m->emissive_strength = 2.5f; m->alpha_cutoff = 0.33f;
    m->occlusion_strength = 0.65f;
    m->emissive_factor[0] = 0.1f; m->emissive_factor[1] = 0.9f;
    m->emissive_factor[2] = 0.3f;
    m->albedo.index = 11u;             m->albedo.generation = 1u;
    m->metallic_roughness.index = 22u; m->metallic_roughness.generation = 1u;
    m->normal_map.index = 33u;         m->normal_map.generation = 1u;
    m->emissive.index = 44u;           m->emissive.generation = 1u;
    m->occlusion.index = 55u;          m->occlusion.generation = 1u;

    SerializeOptions opts = { .include_resources = true, .pretty_json = false };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    World *w2 = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));

    /* 1 material + 5 texture references (albedo/mr/normal/emissive/occlusion). */
    ASSERT_EQ(dst.resource_count, 6u);
    bool found_mat = false;
    u32 tex_mask = 0;
    for (u32 i = 0; i < dst.resource_count; i++) {
        SceneResource *r = &dst.resources[i];
        if (r->type == BSCN_RES_TEXTURE) {
            if (r->ref_index == 11u) tex_mask |= 1u;
            if (r->ref_index == 22u) tex_mask |= 2u;
            if (r->ref_index == 33u) tex_mask |= 4u;
            if (r->ref_index == 44u) tex_mask |= 8u;
            if (r->ref_index == 55u) tex_mask |= 16u; /* occlusion collected */
            continue;
        }
        ASSERT_EQ(r->type, (u32)BSCN_RES_MATERIAL);
        found_mat = true;
        ASSERT_TRUE((r->flags & 1u) != 0);
        ASSERT_EQ(r->u0, (u32)ALPHA_MASK);
        ASSERT_EQ(r->u1, 1u);        /* has_albedo */
        ASSERT_EQ(r->u2, 0xFu);      /* mr | normal | emissive | occlusion */
        /* R605: v3 per-slot texture links round-trip (albedo/mr/normal/
         * emissive/occlusion -> the texture entries' ref_index values). */
        ASSERT_EQ(r->tex_slots[0], 11u);
        ASSERT_EQ(r->tex_slots[1], 22u);
        ASSERT_EQ(r->tex_slots[2], 33u);
        ASSERT_EQ(r->tex_slots[3], 44u);
        ASSERT_EQ(r->tex_slots[4], 55u);
        ASSERT_TRUE(fabsf(r->f[0] - 0.5f) < 1e-6f);
        ASSERT_TRUE(fabsf(r->f[4] - 0.3f) < 1e-6f);
        ASSERT_TRUE(fabsf(r->f[5] - 0.6f) < 1e-6f);
        ASSERT_TRUE(fabsf(r->f[6] - 2.5f) < 1e-6f);  /* emissive_strength */
        ASSERT_TRUE(fabsf(r->f[7] - 0.33f) < 1e-6f);
        ASSERT_TRUE(fabsf(r->f[8] - 0.65f) < 1e-6f); /* occlusion_strength */
        ASSERT_TRUE(fabsf(r->f[9] - 0.1f) < 1e-6f);  /* emissive_factor rgb */
        ASSERT_TRUE(fabsf(r->f[10] - 0.9f) < 1e-6f);
        ASSERT_TRUE(fabsf(r->f[11] - 0.3f) < 1e-6f);
    }
    ASSERT_TRUE(found_mat);
    ASSERT_EQ(tex_mask, 31u);

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* R604: texture source-path manifest — the serializer fills
 * SceneResource.path for texture entries from Scene.texture_sources (the
 * glTF image uri = content-stable identity, unlike the handle index);
 * untracked textures and mesh/material entries keep the empty path
 * ("unknown"). */
TEST(resources_texture_source_path_roundtrip)
{
    char path[512]; test_tmp(path, sizeof path, "test_res_texpath.bscn");
    World *w = world_create();
    Scene src; memset(&src, 0, sizeof(src));
    src.material_count = 1;
    src.materials = (Material *)calloc(1, sizeof(Material));
    ASSERT_NOT_NULL(src.materials);
    Material *m = &src.materials[0];
    m->base_color[0] = 1.0f; m->base_color[3] = 1.0f;
    m->albedo.index = 11u;     m->albedo.generation = 1u;
    m->normal_map.index = 33u; m->normal_map.generation = 1u;

    src.texture_source_count = 1;
    src.texture_sources = (SceneTextureSource *)calloc(1, sizeof(SceneTextureSource));
    ASSERT_NOT_NULL(src.texture_sources);
    src.texture_sources[0].handle_index = 11u;
    memset(src.texture_sources[0].uri, 'x', sizeof(src.texture_sources[0].uri) - 1u);
    src.texture_sources[0].uri[sizeof(src.texture_sources[0].uri) - 1u] = '\0';

    SerializeOptions opts = { .include_resources = true, .pretty_json = false };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    World *w2 = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));

    /* 1 material + 2 texture references (albedo/normal_map). */
    ASSERT_EQ(dst.resource_count, 3u);
    bool found_tex11 = false, found_tex33 = false, found_mat = false;
    for (u32 i = 0; i < dst.resource_count; i++) {
        SceneResource *r = &dst.resources[i];
        if (r->type == BSCN_RES_TEXTURE && r->ref_index == 11u) {
            found_tex11 = true;
            ASSERT_EQ(strlen(r->path), sizeof(r->path) - 1u);
            ASSERT_TRUE(r->path[sizeof(r->path) - 1u] == '\0');
            for (u32 k = 0; k < sizeof(r->path) - 1u; k++)
                ASSERT_EQ(r->path[k], 'x');
        } else if (r->type == BSCN_RES_TEXTURE && r->ref_index == 33u) {
            found_tex33 = true;
            ASSERT_TRUE(r->path[0] == '\0'); /* untracked -> unknown */
        } else {
            ASSERT_EQ(r->type, (u32)BSCN_RES_MATERIAL);
            found_mat = true;
            ASSERT_TRUE(r->path[0] == '\0'); /* materials carry no source path */
        }
    }
    ASSERT_TRUE(found_tex11);
    ASSERT_TRUE(found_tex33);
    ASSERT_TRUE(found_mat);

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* Public RESOURCES chunk parser (editor dependency graph): the kept chunk
 * bytes decode into a SceneResource array with the loader's own rules. */
static usize put_res_bytes(u8 *buf, usize at, const void *src, usize n)
{
    memcpy(buf + at, src, n);
    return at + n;
}

static usize build_texture_chunk(u8 *buf, u64 guid, const char *path)
{
    u32 count = 1u, type = (u32)BSCN_RES_TEXTURE, ref = 0u, flags = 0u;
    u32 plen = (u32)strlen(path);
    usize at = 0;
    at = put_res_bytes(buf, at, &count, 4);
    at = put_res_bytes(buf, at, &guid, 8);
    at = put_res_bytes(buf, at, &type, 4);
    at = put_res_bytes(buf, at, &ref, 4);
    at = put_res_bytes(buf, at, &flags, 4);
    at = put_res_bytes(buf, at, &plen, 4);
    return put_res_bytes(buf, at, path, plen);
}

TEST(resources_parse_chunk_decodes_entries)
{
    u8 buf[128];
    usize size = build_texture_chunk(buf, 0xABCDull, "tex/a.png");
    SceneResource *res = (SceneResource *)(uintptr_t)1;
    u32 count = 99u;
    ASSERT_TRUE(scene_resources_parse_chunk(buf, size, BSCN_VERSION, &res, &count));
    ASSERT_EQ(count, 1u);
    ASSERT_NOT_NULL(res);
    ASSERT_EQ(res[0].guid, 0xABCDull);
    ASSERT_EQ(res[0].type, (u32)BSCN_RES_TEXTURE);
    ASSERT_STR_EQ(res[0].path, "tex/a.png");
    free(res);
}

TEST(resources_parse_chunk_empty_manifest)
{
    u32 zero = 0u;
    SceneResource *res = (SceneResource *)(uintptr_t)1;
    u32 count = 99u;
    ASSERT_TRUE(scene_resources_parse_chunk(&zero, sizeof zero, BSCN_VERSION, &res, &count));
    ASSERT_EQ(count, 0u);
    ASSERT_TRUE(res == NULL);
}

TEST(resources_parse_chunk_rejects_bad_input)
{
    u8 buf[128];
    usize size = build_texture_chunk(buf, 0xABCDull, "tex/a.png");
    SceneResource *res = (SceneResource *)(uintptr_t)1;
    u32 count = 99u;
    /* trailing byte, truncation, unknown version, NULL arguments */
    buf[size] = 0u;
    ASSERT_FALSE(scene_resources_parse_chunk(buf, size + 1u, BSCN_VERSION, &res, &count));
    ASSERT_TRUE(res == NULL);
    ASSERT_EQ(count, 0u);
    ASSERT_FALSE(scene_resources_parse_chunk(buf, size - 1u, BSCN_VERSION, &res, &count));
    ASSERT_FALSE(scene_resources_parse_chunk(buf, size, 0u, &res, &count));
    ASSERT_FALSE(scene_resources_parse_chunk(buf, size, BSCN_VERSION + 1u, &res, &count));
    ASSERT_FALSE(scene_resources_parse_chunk(NULL, size, BSCN_VERSION, &res, &count));
    ASSERT_FALSE(scene_resources_parse_chunk(buf, size, BSCN_VERSION, NULL, &count));
    ASSERT_FALSE(scene_resources_parse_chunk(buf, size, BSCN_VERSION, &res, NULL));
    /* v1 and v2 layouts stay accepted (no descriptor: same wire bytes) */
    ASSERT_TRUE(scene_resources_parse_chunk(buf, size, BSCN_VERSION_V1, &res, &count));
    free(res);
    ASSERT_TRUE(scene_resources_parse_chunk(buf, size, BSCN_VERSION_V2, &res, &count));
    ASSERT_EQ(count, 1u);
    free(res);
}

/* R585: a BSCN v1 file (f[8] material descriptors, no u2 presence bits) must
 * still load — the reader back-fills the v2 fields with glTF defaults. */
TEST(load_binary_v1_resources_defaults)
{
    char path[512]; test_tmp(path, sizeof path, "test_res_v1_compat.bscn");
    /* Hand-craft a minimal v1 file: header(v1) + one RESOURCES chunk holding
     * a single material entry with the v1 wire layout (u0,u1,u2 + f[8]). */
    const f32 f8[8] = { 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f };
    {
        BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION_V1,
                              .chunk_count = 1 };
        const u32 payload_off = (u32)sizeof(BscnHeader) + (u32)sizeof(BscnChunkEntry);
        /* count(4) + guid(8) + type/ref/flags(12) + u(12) + f(32) + plen(4) */
        const u32 payload_size = 4u + 8u + 4u * 3u + 12u + 32u + 4u;
        BscnChunkEntry entry = { .type = BSCN_CHUNK_RESOURCES,
                                 .offset = payload_off, .size = payload_size };
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&entry, sizeof(entry), 1, fp), (usize)1);
        u32 count = 1u;
        u64 guid = 0x1122334455667788ull;
        u32 type = (u32)BSCN_RES_MATERIAL, ref = 0u, flags = 1u;
        u32 u0 = (u32)ALPHA_OPAQUE, u1 = 1u, u2 = 0u, plen = 0u;
        ASSERT_EQ(fwrite(&count, sizeof(count), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&guid, sizeof(guid), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&type, sizeof(type), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&ref, sizeof(ref), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&flags, sizeof(flags), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&u0, sizeof(u0), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&u1, sizeof(u1), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&u2, sizeof(u2), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(f8, sizeof(f8), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&plen, sizeof(plen), 1, fp), (usize)1);
        ASSERT_EQ(fclose(fp), 0);
    }

    ASSERT_TRUE(scene_probe_binary(path));
    World *w = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w, &dst, path));
    ASSERT_EQ(dst.resource_count, 1u);
    const SceneResource *r = &dst.resources[0];
    ASSERT_EQ(r->type, (u32)BSCN_RES_MATERIAL);
    ASSERT_EQ(r->u0, (u32)ALPHA_OPAQUE);
    ASSERT_EQ(r->u2, 0u);                          /* v1: no presence bits */
    /* R605: v1 files predate per-slot links — back-fill "unknown" (~0u). */
    for (int ts = 0; ts < 5; ts++) ASSERT_EQ(r->tex_slots[ts], ~0u);
    ASSERT_TRUE(fabsf(r->f[0] - 0.1f) < 1e-6f);    /* v1 layout preserved */
    ASSERT_TRUE(fabsf(r->f[7] - 0.8f) < 1e-6f);
    ASSERT_TRUE(fabsf(r->f[8] - 1.0f) < 1e-6f);    /* glTF defaults back-filled */
    ASSERT_TRUE(fabsf(r->f[9]) < 1e-9f);
    ASSERT_TRUE(fabsf(r->f[10]) < 1e-9f);
    ASSERT_TRUE(fabsf(r->f[11]) < 1e-9f);

    free_scene_src(&dst);
    world_destroy(w);
    remove(path);
}

/* R605: BSCN v3 — per-slot texture links with a partially-textured material:
 * populated slots carry the texture entries' ref_index, empty slots ~0u. */
TEST(resources_material_partial_texture_links)
{
    char path[512]; test_tmp(path, sizeof path, "test_res_links_v3.bscn");
    World *w = world_create();
    Scene src; memset(&src, 0, sizeof(src));
    src.material_count = 1;
    src.materials = (Material *)calloc(1, sizeof(Material));
    ASSERT_NOT_NULL(src.materials);
    Material *m = &src.materials[0];
    m->base_color[0] = 1.0f; m->base_color[3] = 1.0f;
    m->albedo.index = 11u;   m->albedo.generation = 1u;
    m->emissive.index = 44u; m->emissive.generation = 1u;
    /* mr/normal/occlusion deliberately absent. */

    SerializeOptions opts = { .include_resources = true, .pretty_json = false };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    World *w2 = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));

    /* 1 material + 2 texture references. */
    ASSERT_EQ(dst.resource_count, 3u);
    bool found_mat = false;
    for (u32 i = 0; i < dst.resource_count; i++) {
        SceneResource *r = &dst.resources[i];
        if (r->type != BSCN_RES_MATERIAL) continue;
        found_mat = true;
        ASSERT_EQ(r->u2, 4u);            /* emissive presence bit only */
        ASSERT_EQ(r->tex_slots[0], 11u); /* albedo -> texture entry 11 */
        ASSERT_EQ(r->tex_slots[1], ~0u);
        ASSERT_EQ(r->tex_slots[2], ~0u);
        ASSERT_EQ(r->tex_slots[3], 44u); /* emissive -> texture entry 44 */
        ASSERT_EQ(r->tex_slots[4], ~0u);
    }
    ASSERT_TRUE(found_mat);

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* R605: v2 files (12-float descriptor, no tex_slots) stay loadable — slot
 * links back-fill "unknown" (~0u), descriptor content preserved. */
TEST(load_binary_v2_resources_defaults)
{
    char path[512]; test_tmp(path, sizeof path, "test_res_v2_compat.bscn");
    /* Hand-craft a minimal v2 file: header(v2) + one RESOURCES chunk holding
     * a single material entry with the v2 wire layout (u0,u1,u2 + f[12]). */
    const f32 f12[12] = { 0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f,
                          0.7f, 0.8f, 0.9f, 1.0f, 1.1f, 1.2f };
    {
        BscnHeader header = { .magic = BSCN_MAGIC, .version = 2u,
                              .chunk_count = 1 };
        const u32 payload_off = (u32)sizeof(BscnHeader) + (u32)sizeof(BscnChunkEntry);
        /* count(4) + guid(8) + type/ref/flags(12) + u(12) + f(48) + plen(4) */
        const u32 payload_size = 4u + 8u + 4u * 3u + 12u + 48u + 4u;
        BscnChunkEntry entry = { .type = BSCN_CHUNK_RESOURCES,
                                 .offset = payload_off, .size = payload_size };
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&entry, sizeof(entry), 1, fp), (usize)1);
        u32 count = 1u;
        u64 guid = 0x1122334455667788ull;
        u32 type = (u32)BSCN_RES_MATERIAL, ref = 0u, flags = 1u;
        u32 u0 = (u32)ALPHA_BLEND, u1 = 1u, u2 = 5u, plen = 0u;
        ASSERT_EQ(fwrite(&count, sizeof(count), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&guid, sizeof(guid), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&type, sizeof(type), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&ref, sizeof(ref), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&flags, sizeof(flags), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&u0, sizeof(u0), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&u1, sizeof(u1), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&u2, sizeof(u2), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(f12, sizeof(f12), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&plen, sizeof(plen), 1, fp), (usize)1);
        ASSERT_EQ(fclose(fp), 0);
    }

    ASSERT_TRUE(scene_probe_binary(path));
    World *w = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w, &dst, path));
    ASSERT_EQ(dst.resource_count, 1u);
    const SceneResource *r = &dst.resources[0];
    ASSERT_EQ(r->type, (u32)BSCN_RES_MATERIAL);
    ASSERT_EQ(r->u0, (u32)ALPHA_BLEND);
    ASSERT_EQ(r->u2, 5u);                          /* v2 presence bits kept */
    ASSERT_TRUE(fabsf(r->f[0] - 0.1f) < 1e-6f);  /* v2 layout preserved */
    ASSERT_TRUE(fabsf(r->f[11] - 1.2f) < 1e-6f);
    for (int ts = 0; ts < 5; ts++) ASSERT_EQ(r->tex_slots[ts], ~0u);

    free_scene_src(&dst);
    world_destroy(w);
    remove(path);
}

/* R606: load-side material rebuild — the CPU half of the material roundtrip.
 * A saved+loaded scene's manifest must be sufficient to reconstruct every
 * material factor field; textures stay invalid (GPU rebind is separate). */
TEST(rebuild_materials_from_manifest_roundtrip)
{
    char path[512]; test_tmp(path, sizeof path, "test_rebuild_mats.bscn");
    World *w = world_create();
    Scene src; memset(&src, 0, sizeof(src));
    src.material_count = 2;
    src.materials = (Material *)calloc(2, sizeof(Material));
    ASSERT_NOT_NULL(src.materials);
    Material *m0 = &src.materials[0];
    m0->alpha_mode = ALPHA_MASK;
    m0->base_color[0] = 0.25f; m0->base_color[1] = 0.5f;
    m0->base_color[2] = 0.75f; m0->base_color[3] = 0.9f;
    m0->metallic_factor = 0.3f; m0->roughness_factor = 0.6f;
    m0->emissive_strength = 2.5f; m0->alpha_cutoff = 0.33f;
    m0->occlusion_strength = 0.65f;
    m0->emissive_factor[0] = 0.1f; m0->emissive_factor[1] = 0.9f;
    m0->emissive_factor[2] = 0.3f;
    Material *m1 = &src.materials[1];
    m1->alpha_mode = ALPHA_BLEND;
    m1->base_color[0] = 1.0f; m1->base_color[3] = 0.5f;
    m1->metallic_factor = 1.0f; m1->roughness_factor = 0.0f;
    m1->emissive_strength = 1.0f; m1->alpha_cutoff = 0.5f;
    m1->occlusion_strength = 1.0f;

    SerializeOptions opts = { .include_resources = true, .pretty_json = false };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    World *w2 = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_TRUE(dst.materials == NULL); /* load alone does not rebuild */

    ASSERT_TRUE(scene_rebuild_materials_from_manifest(&dst));
    ASSERT_EQ(dst.material_count, 2u);
    const Material *r0 = &dst.materials[0];
    ASSERT_EQ((u32)r0->alpha_mode, (u32)ALPHA_MASK);
    ASSERT_TRUE(fabsf(r0->base_color[0] - 0.25f) < 1e-6f);
    ASSERT_TRUE(fabsf(r0->base_color[1] - 0.5f) < 1e-6f);
    ASSERT_TRUE(fabsf(r0->base_color[2] - 0.75f) < 1e-6f);
    ASSERT_TRUE(fabsf(r0->base_color[3] - 0.9f) < 1e-6f);
    ASSERT_TRUE(fabsf(r0->metallic_factor - 0.3f) < 1e-6f);
    ASSERT_TRUE(fabsf(r0->roughness_factor - 0.6f) < 1e-6f);
    ASSERT_TRUE(fabsf(r0->emissive_strength - 2.5f) < 1e-6f);
    ASSERT_TRUE(fabsf(r0->alpha_cutoff - 0.33f) < 1e-6f);
    ASSERT_TRUE(fabsf(r0->occlusion_strength - 0.65f) < 1e-6f);
    ASSERT_TRUE(fabsf(r0->emissive_factor[0] - 0.1f) < 1e-6f);
    ASSERT_TRUE(fabsf(r0->emissive_factor[1] - 0.9f) < 1e-6f);
    ASSERT_TRUE(fabsf(r0->emissive_factor[2] - 0.3f) < 1e-6f);
    ASSERT_TRUE(!rhi_handle_valid(r0->albedo)); /* no GPU rebind here */
    const Material *r1 = &dst.materials[1];
    ASSERT_EQ((u32)r1->alpha_mode, (u32)ALPHA_BLEND);
    ASSERT_TRUE(fabsf(r1->base_color[3] - 0.5f) < 1e-6f);
    ASSERT_TRUE(fabsf(r1->metallic_factor - 1.0f) < 1e-6f);

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* R606: refs-only saves (no inlined descriptor) still establish the material
 * slots — rebuilt materials get glTF defaults. */
TEST(rebuild_materials_refs_only_defaults)
{
    char path[512]; test_tmp(path, sizeof path, "test_rebuild_refs.bscn");
    World *w = world_create();
    Scene src; make_scene(&src); /* 2 meshes + 2 materials */

    SerializeOptions opts = { .include_resources = false, .pretty_json = false };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    World *w2 = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_TRUE(scene_rebuild_materials_from_manifest(&dst));
    ASSERT_EQ(dst.material_count, 2u);
    for (u32 i = 0; i < dst.material_count; i++) {
        const Material *m = &dst.materials[i];
        ASSERT_EQ((u32)m->alpha_mode, (u32)ALPHA_OPAQUE);
        ASSERT_TRUE(fabsf(m->base_color[0] - 1.0f) < 1e-6f);
        ASSERT_TRUE(fabsf(m->base_color[3] - 1.0f) < 1e-6f);
        ASSERT_TRUE(fabsf(m->metallic_factor - 1.0f) < 1e-6f);
        ASSERT_TRUE(fabsf(m->roughness_factor - 1.0f) < 1e-6f);
        ASSERT_TRUE(fabsf(m->emissive_strength - 1.0f) < 1e-6f);
        ASSERT_TRUE(fabsf(m->alpha_cutoff - 0.5f) < 1e-6f);
        ASSERT_TRUE(fabsf(m->occlusion_strength - 1.0f) < 1e-6f);
        ASSERT_TRUE(fabsf(m->emissive_factor[0]) < 1e-9f);
    }

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* R606: a material entry whose ref_index exceeds what the chunk could
 * legitimately hold (>= resource_count) is corrupt — rebuild refuses rather
 * than allocating file-controlled amounts. */
TEST(rebuild_materials_rejects_out_of_range_ref)
{
    char path[512]; test_tmp(path, sizeof path, "test_rebuild_badref.bscn");
    const f32 f12[12] = {0};
    const u32 slots[5] = { ~0u, ~0u, ~0u, ~0u, ~0u };
    {
        BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION,
                              .chunk_count = 1 };
        const u32 payload_off = (u32)sizeof(BscnHeader) + (u32)sizeof(BscnChunkEntry);
        /* count(4) + guid(8) + type/ref/flags(12) + u(12) + slots(20) + f(48) + plen(4) */
        const u32 payload_size = 4u + 8u + 4u * 3u + 12u + 20u + 48u + 4u;
        BscnChunkEntry entry = { .type = BSCN_CHUNK_RESOURCES,
                                 .offset = payload_off, .size = payload_size };
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&entry, sizeof(entry), 1, fp), (usize)1);
        u32 count = 1u;
        u64 guid = 0x42ull;
        u32 type = (u32)BSCN_RES_MATERIAL, ref = 5u, flags = 1u;
        u32 u0 = 0u, u1 = 0u, u2 = 0u, plen = 0u;
        ASSERT_EQ(fwrite(&count, sizeof(count), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&guid, sizeof(guid), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&type, sizeof(type), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&ref, sizeof(ref), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&flags, sizeof(flags), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&u0, sizeof(u0), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&u1, sizeof(u1), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&u2, sizeof(u2), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(slots, sizeof(slots), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(f12, sizeof(f12), 1, fp), (usize)1);
        ASSERT_EQ(fwrite(&plen, sizeof(plen), 1, fp), (usize)1);
        ASSERT_EQ(fclose(fp), 0);
    }

    World *w = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w, &dst, path)); /* load itself is fine */
    ASSERT_EQ(dst.resource_count, 1u);
    ASSERT_FALSE(scene_rebuild_materials_from_manifest(&dst));
    ASSERT_TRUE(dst.materials == NULL);
    ASSERT_EQ(dst.material_count, 0u);

    free_scene_src(&dst);
    world_destroy(w);
    remove(path);
}

/* ---------------------------------------------------------------- */
/* R612: MESH_DATA chunk — static-mesh geometry in BSCN             */
/* ---------------------------------------------------------------- */

/* Fake geometry source: deterministic per-slot bytes so the roundtrip can
 * tell slots apart; fail_mask bit i makes mesh i's read fail (drives the
 * best-effort skip path). */
typedef struct {
    u32 fail_mask;
    u32 calls;
} FakeGeomSrc;

static void fake_geom_expected(u32 mesh_index, u8 *v, usize vbytes,
                               u32 *idx, usize icount) {
    for (usize i = 0; i < vbytes; i++)
        v[i] = (u8)(mesh_index * 17u + (u32)(i & 0xFFu));
    for (usize i = 0; i < icount; i++)
        idx[i] = mesh_index * 1000u + (u32)i;
}

static bool fake_mesh_geometry_reader(void *user, const Mesh *mesh, u32 mesh_index,
                                      void *dst_vertices, usize vertex_bytes,
                                      void *dst_indices, usize index_bytes) {
    FakeGeomSrc *src = (FakeGeomSrc *)user;
    src->calls++;
    if (mesh_index >= 32u) return false;
    if (src->fail_mask & (1u << mesh_index)) return false;
    if (vertex_bytes != (usize)mesh->vertex_count * BSCN_MESH_VERTEX_STRIDE)
        return false;
    if (index_bytes != (usize)mesh->index_count * sizeof(u32)) return false;
    fake_geom_expected(mesh_index, (u8 *)dst_vertices, vertex_bytes,
                       (u32 *)dst_indices, index_bytes / sizeof(u32));
    return true;
}

/* Overwrite a u32 field (0 mesh_index, 1 vertex_count, 2 index_count,
 * 3 vertex_stride) of record `record` in chunk `chunk_type` of a saved file.
 * MESH_DATA and SKIN_MESH_DATA share the record layout (R613). */
static bool patch_geom_record_field(const char *path, u32 chunk_type,
                                    u32 record, u32 field, u32 value)
{
    FILE *f = fopen(path, "r+b");
    if (!f) return false;
    BscnHeader h;
    bool done = fread(&h, sizeof(h), 1, f) == 1;
    for (u32 i = 0; done && i < h.chunk_count; i++) {
        BscnChunkEntry e;
        long entry_off = (long)(sizeof(BscnHeader) + i * sizeof(BscnChunkEntry));
        if (fseek(f, entry_off, SEEK_SET) != 0 || fread(&e, sizeof(e), 1, f) != 1)
            break;
        if (e.type != chunk_type) continue;
        u32 off = e.offset + 4u; /* skip record_count */
        for (u32 r = 0; r < record; r++) {
            u32 vc = 0, ic = 0, stride = 0;
            if (fseek(f, (long)off + 4, SEEK_SET) != 0) { done = false; break; }
            if (fread(&vc, 4, 1, f) != 1 || fread(&ic, 4, 1, f) != 1 ||
                fread(&stride, 4, 1, f) != 1) { done = false; break; }
            off += 16u + vc * stride + ic * 4u;
        }
        if (!done) break;
        if (fseek(f, (long)off + (long)field * 4, SEEK_SET) != 0) break;
        done = fwrite(&value, sizeof(value), 1, f) == 1;
        break;
    }
    fclose(f);
    return done;
}

static bool patch_mesh_data_field(const char *path, u32 record, u32 field,
                                  u32 value)
{
    return patch_geom_record_field(path, BSCN_CHUNK_MESH_DATA, record, field,
                                   value);
}

/* Rewrite a chunk's declared size in the table (truncation attacks). */
static bool patch_chunk_declared_size(const char *path, u32 chunk_type,
                                      u32 new_size)
{
    FILE *f = fopen(path, "r+b");
    if (!f) return false;
    BscnHeader h;
    bool done = fread(&h, sizeof(h), 1, f) == 1;
    for (u32 i = 0; done && i < h.chunk_count; i++) {
        BscnChunkEntry e;
        long entry_off = (long)(sizeof(BscnHeader) + i * sizeof(BscnChunkEntry));
        if (fseek(f, entry_off, SEEK_SET) != 0 || fread(&e, sizeof(e), 1, f) != 1)
            break;
        if (e.type != chunk_type) continue;
        e.size = new_size;
        if (fseek(f, entry_off, SEEK_SET) != 0) break;
        done = fwrite(&e, sizeof(e), 1, f) == 1;
        break;
    }
    fclose(f);
    return done;
}

TEST(mesh_data_roundtrip_fake_reader)
{
    char path[512]; test_tmp(path, sizeof path, "test_mesh_geom_rt.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_scene(&src);

    FakeGeomSrc gs = { 0u, 0u };
    SerializeOptions opts = { .include_resources = true,
                              .read_mesh_geometry = fake_mesh_geometry_reader,
                              .read_mesh_geometry_user = &gs };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    ASSERT_EQ(gs.calls, 2u);

    /* The writer emitted the optional sixth chunk. */
    {
        FILE *fp = fopen(path, "rb");
        ASSERT_NOT_NULL(fp);
        BscnHeader h;
        ASSERT_EQ(fread(&h, sizeof(h), 1, fp), (usize)1);
        fclose(fp);
        ASSERT_EQ(h.chunk_count, 6u);
    }

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.mesh_geometry_count, 2u);

    for (u32 r = 0; r < dst.mesh_geometry_count; r++) {
        const SceneMeshGeometry *g = &dst.mesh_geometry[r];
        u32 mi = g->mesh_index;
        ASSERT_TRUE(mi < 2u);
        u32 want_v = (mi == 0u) ? 24u : 4u;
        u32 want_i = (mi == 0u) ? 36u : 6u;
        ASSERT_EQ(g->vertex_count, want_v);
        ASSERT_EQ(g->index_count, want_i);
        u8 ev[24 * 32]; u32 ei[36];
        fake_geom_expected(mi, ev, (usize)want_v * BSCN_MESH_VERTEX_STRIDE,
                           ei, want_i);
        ASSERT_TRUE(memcmp(g->vertices, ev,
                           (usize)want_v * BSCN_MESH_VERTEX_STRIDE) == 0);
        ASSERT_TRUE(memcmp(g->indices, ei, (usize)want_i * sizeof(u32)) == 0);
    }

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

TEST(mesh_data_omitted_without_reader)
{
    char path[512]; test_tmp(path, sizeof path, "test_mesh_geom_none.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_scene(&src);
    SerializeOptions opts = { .include_resources = true };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    /* No geometry source -> the optional chunk is not emitted at all. */
    {
        FILE *fp = fopen(path, "rb");
        ASSERT_NOT_NULL(fp);
        BscnHeader h;
        ASSERT_EQ(fread(&h, sizeof(h), 1, fp), (usize)1);
        fclose(fp);
        ASSERT_EQ(h.chunk_count, 5u);
    }

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.mesh_geometry_count, 0u);
    ASSERT_TRUE(dst.mesh_geometry == NULL);

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

TEST(mesh_data_reader_failure_skips_mesh)
{
    char path[512]; test_tmp(path, sizeof path, "test_mesh_geom_skip.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_scene(&src);

    FakeGeomSrc gs = { 1u, 0u }; /* mesh 0's read fails */
    SerializeOptions opts = { .include_resources = true,
                              .read_mesh_geometry = fake_mesh_geometry_reader,
                              .read_mesh_geometry_user = &gs };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    ASSERT_EQ(gs.calls, 2u); /* both meshes were attempted */

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.mesh_geometry_count, 1u);
    ASSERT_EQ(dst.mesh_geometry[0].mesh_index, 1u);
    ASSERT_EQ(dst.mesh_geometry[0].vertex_count, 4u);
    ASSERT_EQ(dst.mesh_geometry[0].index_count, 6u);
    u8 ev[4 * 32]; u32 ei[6];
    fake_geom_expected(1u, ev, sizeof(ev), ei, 6u);
    ASSERT_TRUE(memcmp(dst.mesh_geometry[0].vertices, ev, sizeof(ev)) == 0);
    ASSERT_TRUE(memcmp(dst.mesh_geometry[0].indices, ei, sizeof(ei)) == 0);

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* The writer cannot produce these shapes, so accepting one means the loader
 * stopped validating (R387 philosophy: bounds derived from the chunk's own
 * bytes, never trusted from the file). */
TEST(mesh_data_rejects_corrupt_records)
{
    char path[512]; test_tmp(path, sizeof path, "test_mesh_geom_corrupt.bscn");
    const struct { u32 record; u32 field; u32 value; } patches[] = {
        { 0u, 1u, 0u },          /* vertex_count 0 — records always carry verts */
        { 0u, 1u, 0x10000000u }, /* vertex bytes far past the chunk */
        { 0u, 2u, 0x10000000u }, /* index bytes far past the chunk */
        { 0u, 3u, 24u },         /* unknown vertex stride */
        { 1u, 0u, 0u },          /* duplicate mesh_index (record 1 -> 0) */
        { 0u, 0u, 100000u },     /* mesh_index past the slot bound */
    };
    for (usize i = 0; i < sizeof(patches) / sizeof(patches[0]); i++) {
        World *w = world_create();
        ASSERT_NOT_NULL(w);
        Scene src; make_scene(&src);
        FakeGeomSrc gs = { 0u, 0u };
        SerializeOptions opts = { .include_resources = true,
                                  .read_mesh_geometry = fake_mesh_geometry_reader,
                                  .read_mesh_geometry_user = &gs };
        ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
        ASSERT_TRUE(patch_mesh_data_field(path, patches[i].record,
                                          patches[i].field, patches[i].value));

        World *w2 = world_create();
        ASSERT_NOT_NULL(w2);
        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_FALSE(scene_load_binary(w2, &dst, path));
        ASSERT_EQ(dst.mesh_geometry_count, 0u);

        free_scene_src(&dst);
        free_scene_src(&src);
        world_destroy(w);
        world_destroy(w2);
    }

    /* Truncated: the count claims two records but the chunk ends inside the
     * first record's header. */
    {
        World *w = world_create();
        ASSERT_NOT_NULL(w);
        Scene src; make_scene(&src);
        FakeGeomSrc gs = { 0u, 0u };
        SerializeOptions opts = { .include_resources = true,
                                  .read_mesh_geometry = fake_mesh_geometry_reader,
                                  .read_mesh_geometry_user = &gs };
        ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
        ASSERT_TRUE(patch_chunk_declared_size(path, BSCN_CHUNK_MESH_DATA, 8u));

        World *w2 = world_create();
        ASSERT_NOT_NULL(w2);
        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_FALSE(scene_load_binary(w2, &dst, path));

        free_scene_src(&dst);
        free_scene_src(&src);
        world_destroy(w);
        world_destroy(w2);
    }
    remove(path);
}

/* A NULL Scene means parse-and-discard; validation must not weaken. */
TEST(mesh_data_validates_with_null_scene)
{
    char path[512]; test_tmp(path, sizeof path, "test_mesh_geom_null.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_scene(&src);
    FakeGeomSrc gs = { 0u, 0u };
    SerializeOptions opts = { .include_resources = true,
                              .read_mesh_geometry = fake_mesh_geometry_reader,
                              .read_mesh_geometry_user = &gs };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    ASSERT_TRUE(scene_load_binary(w2, NULL, path));

    ASSERT_TRUE(patch_mesh_data_field(path, 0u, 3u, 24u)); /* bad stride */
    World *w3 = world_create();
    ASSERT_NOT_NULL(w3);
    ASSERT_FALSE(scene_load_binary(w3, NULL, path));

    world_destroy(w3);
    world_destroy(w2);
    free_scene_src(&src);
    world_destroy(w);
    remove(path);
}

TEST(mesh_data_rejects_duplicate_chunk)
{
    char path[512]; test_tmp(path, sizeof path, "test_mesh_geom_dup.bscn");
    const u32 empty[] = { 0u };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION,
                          .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_MESH_DATA, .offset = base, .size = sizeof(empty) },
        { .type = BSCN_CHUNK_MESH_DATA, .offset = base + sizeof(empty),
          .size = sizeof(empty) }
    };
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(empty, sizeof(empty), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(empty, sizeof(empty), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* ---------------------------------------------------------------- */
/* R613: SKIN_MESH_DATA chunk — skinned-mesh geometry in BSCN         */
/* ---------------------------------------------------------------- */

/* The skinned vertex contract is the 64-byte stride
 * (BSCN_SKINNED_MESH_VERTEX_STRIDE); the deterministic bytes come from the
 * same fake_geom_expected pattern as the static side. */
static bool fake_skinned_geometry_reader(void *user, const SkinnedMesh *mesh,
                                         u32 mesh_index, void *dst_vertices,
                                         usize vertex_bytes, void *dst_indices,
                                         usize index_bytes) {
    FakeGeomSrc *src = (FakeGeomSrc *)user;
    src->calls++;
    if (mesh_index >= 32u) return false;
    if (src->fail_mask & (1u << mesh_index)) return false;
    if (vertex_bytes !=
        (usize)mesh->vertex_count * BSCN_SKINNED_MESH_VERTEX_STRIDE)
        return false;
    if (index_bytes != (usize)mesh->index_count * sizeof(u32)) return false;
    fake_geom_expected(mesh_index, (u8 *)dst_vertices, vertex_bytes,
                       (u32 *)dst_indices, index_bytes / sizeof(u32));
    return true;
}

/* Scene with two skinned meshes and no static ones: slot 0 = 3 verts /
 * 3 indices / material 1, slot 1 = 4 verts / 6 indices / material 0. Two
 * bare materials keep material_idx 1 a live slot. */
static void make_skinned_scene(Scene *s) {
    memset(s, 0, sizeof(*s));
    s->skinned_mesh_count = 2;
    s->skinned_meshes = (SkinnedMesh *)calloc(2, sizeof(SkinnedMesh));
    s->skinned_meshes[0].vertex_count = 3;
    s->skinned_meshes[0].index_count = 3;
    s->skinned_meshes[0].material_idx = 1;
    s->skinned_meshes[0].skinned = true;
    s->skinned_meshes[1].vertex_count = 4;
    s->skinned_meshes[1].index_count = 6;
    s->skinned_meshes[1].material_idx = 0;
    s->skinned_meshes[1].skinned = true;
    s->material_count = 2;
    s->materials = (Material *)calloc(2, sizeof(Material));
}

/* Count manifest entries of one resource type. */
static u32 manifest_count_type(const Scene *s, u32 type) {
    u32 n = 0;
    for (u32 i = 0; i < s->resource_count; i++)
        if (s->resources[i].type == type) n++;
    return n;
}

TEST(skin_mesh_data_roundtrip_fake_reader)
{
    char path[512]; test_tmp(path, sizeof path, "test_skin_geom_rt.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_skinned_scene(&src);

    FakeGeomSrc gs = { 0u, 0u };
    SerializeOptions opts =
        { .include_resources = true,
          .read_skinned_mesh_geometry = fake_skinned_geometry_reader,
          .read_skinned_mesh_geometry_user = &gs };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    ASSERT_EQ(gs.calls, 2u);

    /* No static geometry source was given, so the file carries the five base
     * chunks plus SKIN_MESH_DATA only. */
    {
        FILE *fp = fopen(path, "rb");
        ASSERT_NOT_NULL(fp);
        BscnHeader h;
        ASSERT_EQ(fread(&h, sizeof(h), 1, fp), (usize)1);
        fclose(fp);
        ASSERT_EQ(h.chunk_count, 6u);
    }

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.skinned_mesh_geometry_count, 2u);

    for (u32 r = 0; r < dst.skinned_mesh_geometry_count; r++) {
        const SceneMeshGeometry *g = &dst.skinned_mesh_geometry[r];
        u32 mi = g->mesh_index;
        ASSERT_TRUE(mi < 2u);
        u32 want_v = (mi == 0u) ? 3u : 4u;
        u32 want_i = (mi == 0u) ? 3u : 6u;
        ASSERT_EQ(g->vertex_count, want_v);
        ASSERT_EQ(g->index_count, want_i);
        u8 ev[4 * 64]; u32 ei[6];
        fake_geom_expected(mi, ev,
                           (usize)want_v * BSCN_SKINNED_MESH_VERTEX_STRIDE,
                           ei, want_i);
        ASSERT_TRUE(memcmp(g->vertices, ev,
                           (usize)want_v * BSCN_SKINNED_MESH_VERTEX_STRIDE) == 0);
        ASSERT_TRUE(memcmp(g->indices, ei, (usize)want_i * sizeof(u32)) == 0);
    }

    /* Manifest: one SKINNED_MESH entry per slot carrying counts + material. */
    ASSERT_EQ(manifest_count_type(&dst, BSCN_RES_SKINNED_MESH), 2u);
    ASSERT_EQ(manifest_count_type(&dst, BSCN_RES_MESH), 0u);
    for (u32 i = 0; i < dst.resource_count; i++) {
        const SceneResource *r = &dst.resources[i];
        if (r->type != BSCN_RES_SKINNED_MESH) continue;
        ASSERT_TRUE(r->ref_index < 2u);
        ASSERT_EQ(r->flags & 1u, 1u); /* include_resources inlined it */
        ASSERT_EQ(r->u0, (r->ref_index == 0u) ? 3u : 6u);
        ASSERT_EQ(r->u1, (r->ref_index == 0u) ? 3u : 4u);
        ASSERT_EQ(r->u2, (r->ref_index == 0u) ? 1u : 0u);
    }

    free_scene_src(&dst);
    free(src.skinned_meshes);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

TEST(skin_mesh_data_omitted_without_reader)
{
    char path[512]; test_tmp(path, sizeof path, "test_skin_geom_none.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_skinned_scene(&src);
    SerializeOptions opts = { .include_resources = true };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    /* No geometry source -> the optional chunk is not emitted at all. The
     * manifest still describes the skinned slots (the payload is the
     * optional half, mirroring R612). */
    {
        FILE *fp = fopen(path, "rb");
        ASSERT_NOT_NULL(fp);
        BscnHeader h;
        ASSERT_EQ(fread(&h, sizeof(h), 1, fp), (usize)1);
        fclose(fp);
        ASSERT_EQ(h.chunk_count, 5u);
    }

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.skinned_mesh_geometry_count, 0u);
    ASSERT_TRUE(dst.skinned_mesh_geometry == NULL);
    ASSERT_EQ(manifest_count_type(&dst, BSCN_RES_SKINNED_MESH), 2u);

    free_scene_src(&dst);
    free(src.skinned_meshes);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

TEST(skin_mesh_data_reader_failure_skips_mesh)
{
    char path[512]; test_tmp(path, sizeof path, "test_skin_geom_skip.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_skinned_scene(&src);

    FakeGeomSrc gs = { 1u, 0u }; /* skinned mesh 0's read fails */
    SerializeOptions opts =
        { .include_resources = true,
          .read_skinned_mesh_geometry = fake_skinned_geometry_reader,
          .read_skinned_mesh_geometry_user = &gs };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    ASSERT_EQ(gs.calls, 2u); /* both meshes were attempted */

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.skinned_mesh_geometry_count, 1u);
    ASSERT_EQ(dst.skinned_mesh_geometry[0].mesh_index, 1u);
    ASSERT_EQ(dst.skinned_mesh_geometry[0].vertex_count, 4u);
    ASSERT_EQ(dst.skinned_mesh_geometry[0].index_count, 6u);
    u8 ev[4 * 64]; u32 ei[6];
    fake_geom_expected(1u, ev, sizeof(ev), ei, 6u);
    ASSERT_TRUE(memcmp(dst.skinned_mesh_geometry[0].vertices, ev,
                       sizeof(ev)) == 0);
    ASSERT_TRUE(memcmp(dst.skinned_mesh_geometry[0].indices, ei,
                       sizeof(ei)) == 0);

    free_scene_src(&dst);
    free(src.skinned_meshes);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* Same shapes as the static corrupt-record family (R612); the writer never
 * emits any of them, so accepting one means the loader stopped validating. */
TEST(skin_mesh_data_rejects_corrupt_records)
{
    char path[512]; test_tmp(path, sizeof path, "test_skin_geom_corrupt.bscn");
    const struct { u32 record; u32 field; u32 value; } patches[] = {
        { 0u, 1u, 0u },          /* vertex_count 0 — records always carry verts */
        { 0u, 1u, 0x10000000u }, /* vertex bytes far past the chunk */
        { 0u, 2u, 0x10000000u }, /* index bytes far past the chunk */
        { 0u, 3u, BSCN_MESH_VERTEX_STRIDE }, /* static stride in a skin record */
        { 1u, 0u, 0u },          /* duplicate mesh_index (record 1 -> 0) */
        { 0u, 0u, 100000u },     /* mesh_index past the slot bound */
    };
    for (usize i = 0; i < sizeof(patches) / sizeof(patches[0]); i++) {
        World *w = world_create();
        ASSERT_NOT_NULL(w);
        Scene src; make_skinned_scene(&src);
        FakeGeomSrc gs = { 0u, 0u };
        SerializeOptions opts =
            { .include_resources = true,
              .read_skinned_mesh_geometry = fake_skinned_geometry_reader,
              .read_skinned_mesh_geometry_user = &gs };
        ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
        ASSERT_TRUE(patch_geom_record_field(path, BSCN_CHUNK_SKIN_MESH_DATA,
                                            patches[i].record,
                                            patches[i].field,
                                            patches[i].value));

        World *w2 = world_create();
        ASSERT_NOT_NULL(w2);
        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_FALSE(scene_load_binary(w2, &dst, path));
        ASSERT_EQ(dst.skinned_mesh_geometry_count, 0u);

        free_scene_src(&dst);
        free(src.skinned_meshes);
        free_scene_src(&src);
        world_destroy(w);
        world_destroy(w2);
    }

    /* Truncated: the count claims two records but the chunk ends inside the
     * first record's header. */
    {
        World *w = world_create();
        ASSERT_NOT_NULL(w);
        Scene src; make_skinned_scene(&src);
        FakeGeomSrc gs = { 0u, 0u };
        SerializeOptions opts =
            { .include_resources = true,
              .read_skinned_mesh_geometry = fake_skinned_geometry_reader,
              .read_skinned_mesh_geometry_user = &gs };
        ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
        ASSERT_TRUE(patch_chunk_declared_size(path, BSCN_CHUNK_SKIN_MESH_DATA,
                                              8u));

        World *w2 = world_create();
        ASSERT_NOT_NULL(w2);
        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_FALSE(scene_load_binary(w2, &dst, path));

        free_scene_src(&dst);
        free(src.skinned_meshes);
        free_scene_src(&src);
        world_destroy(w);
        world_destroy(w2);
    }
    remove(path);
}

/* A NULL Scene means parse-and-discard; validation must not weaken. */
TEST(skin_mesh_data_validates_with_null_scene)
{
    char path[512]; test_tmp(path, sizeof path, "test_skin_geom_null.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_skinned_scene(&src);
    FakeGeomSrc gs = { 0u, 0u };
    SerializeOptions opts =
        { .include_resources = true,
          .read_skinned_mesh_geometry = fake_skinned_geometry_reader,
          .read_skinned_mesh_geometry_user = &gs };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    ASSERT_TRUE(scene_load_binary(w2, NULL, path));

    /* The static stride is invalid inside a SKIN_MESH_DATA record. */
    ASSERT_TRUE(patch_geom_record_field(path, BSCN_CHUNK_SKIN_MESH_DATA,
                                        0u, 3u, BSCN_MESH_VERTEX_STRIDE));
    World *w3 = world_create();
    ASSERT_NOT_NULL(w3);
    ASSERT_FALSE(scene_load_binary(w3, NULL, path));

    world_destroy(w3);
    world_destroy(w2);
    free(src.skinned_meshes);
    free_scene_src(&src);
    world_destroy(w);
    remove(path);
}

TEST(skin_mesh_data_rejects_duplicate_chunk)
{
    char path[512]; test_tmp(path, sizeof path, "test_skin_geom_dup.bscn");
    const u32 empty[] = { 0u };
    const u32 base = (u32)sizeof(BscnHeader) + 2u * (u32)sizeof(BscnChunkEntry);
    BscnHeader header = { .magic = BSCN_MAGIC, .version = BSCN_VERSION,
                          .chunk_count = 2 };
    BscnChunkEntry table[2] = {
        { .type = BSCN_CHUNK_SKIN_MESH_DATA, .offset = base,
          .size = sizeof(empty) },
        { .type = BSCN_CHUNK_SKIN_MESH_DATA, .offset = base + sizeof(empty),
          .size = sizeof(empty) }
    };
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_EQ(fwrite(&header, sizeof(header), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(table, sizeof(table), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(empty, sizeof(empty), 1, fp), (usize)1);
    ASSERT_EQ(fwrite(empty, sizeof(empty), 1, fp), (usize)1);
    ASSERT_EQ(fclose(fp), 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);
    remove(path);
}

/* Static + skinned geometry sources together: both optional chunks ride the
 * same save (7 chunks), each landing in its own store on load. */
TEST(skin_mesh_data_combined_with_static_seven_chunks)
{
    char path[512]; test_tmp(path, sizeof path, "test_skin_geom_both.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_scene(&src);
    src.skinned_mesh_count = 1;
    src.skinned_meshes = (SkinnedMesh *)calloc(1, sizeof(SkinnedMesh));
    ASSERT_NOT_NULL(src.skinned_meshes);
    src.skinned_meshes[0].vertex_count = 4;
    src.skinned_meshes[0].index_count = 6;
    src.skinned_meshes[0].material_idx = 1;
    src.skinned_meshes[0].skinned = true;

    FakeGeomSrc gs = { 0u, 0u }, sgs = { 0u, 0u };
    SerializeOptions opts =
        { .include_resources = true,
          .read_mesh_geometry = fake_mesh_geometry_reader,
          .read_mesh_geometry_user = &gs,
          .read_skinned_mesh_geometry = fake_skinned_geometry_reader,
          .read_skinned_mesh_geometry_user = &sgs };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    ASSERT_EQ(gs.calls, 2u);
    ASSERT_EQ(sgs.calls, 1u);

    {
        FILE *fp = fopen(path, "rb");
        ASSERT_NOT_NULL(fp);
        BscnHeader h;
        ASSERT_EQ(fread(&h, sizeof(h), 1, fp), (usize)1);
        fclose(fp);
        ASSERT_EQ(h.chunk_count, 7u);
    }

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.mesh_geometry_count, 2u);
    ASSERT_EQ(dst.skinned_mesh_geometry_count, 1u);
    ASSERT_EQ(dst.skinned_mesh_geometry[0].mesh_index, 0u);
    ASSERT_EQ(dst.skinned_mesh_geometry[0].vertex_count, 4u);
    ASSERT_EQ(dst.skinned_mesh_geometry[0].index_count, 6u);
    u8 ev[4 * 64]; u32 ei[6];
    fake_geom_expected(0u, ev, sizeof(ev), ei, 6u);
    ASSERT_TRUE(memcmp(dst.skinned_mesh_geometry[0].vertices, ev,
                       sizeof(ev)) == 0);
    ASSERT_TRUE(memcmp(dst.skinned_mesh_geometry[0].indices, ei,
                       sizeof(ei)) == 0);
    ASSERT_EQ(manifest_count_type(&dst, BSCN_RES_MESH), 2u);
    ASSERT_EQ(manifest_count_type(&dst, BSCN_RES_SKINNED_MESH), 1u);

    free_scene_src(&dst);
    free(src.skinned_meshes);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* ---------------------------------------------------------------- */
/* R614: SKELETON + ANIMS chunks — rig & animation clips in BSCN      */
/* ---------------------------------------------------------------- */

/* Scene with a 3-joint rig (root + chain) and one 2-channel clip carrying an
 * event. The joint store uses the loader's single-alloc layout
 * (joint_parents + 16B-aligned inverse_bind in one block) so the scene's
 * usual teardown releases it correctly. */
static void make_rig_scene(Scene *s) {
    memset(s, 0, sizeof(*s));
    s->joint_count = 3;
    usize jp_bytes = 3 * sizeof(u32);
    usize ib_off = (jp_bytes + 15u) & ~(usize)15u;
    u8 *buf = (u8 *)calloc(1, ib_off + 3 * sizeof(Mat4));
    s->joint_parents = (u32 *)buf;
    s->inverse_bind = (Mat4 *)(buf + ib_off);
    s->joint_parents[0] = UINT32_MAX;
    s->joint_parents[1] = 0u;
    s->joint_parents[2] = 1u;
    s->inverse_bind[0] = mat4_identity();
    s->inverse_bind[1] = mat4_translation(1.0f, 2.0f, 3.0f);
    /* Per-element distinct values catch any transpose in the roundtrip. */
    for (u32 c = 0; c < 4; c++)
        for (u32 r = 0; r < 4; r++)
            s->inverse_bind[2].e[c][r] = (f32)(c * 4 + r) + 0.5f;

    s->anim_clip_count = 1;
    s->anim_clips = (AnimClip *)calloc(1, sizeof(AnimClip));
    AnimClip *clip = &s->anim_clips[0];
    /* Direct field fill — the anim_clip_* helpers live in skeleton.c, which
     * drags RHI link deps into this test binary (the ANIMS loader fills the
     * struct the same way). */
    clip->duration = 2.5f;
    clip->loop = true;
    clip->playing = true; /* matches anim_clip_init (fresh glTF load) */
    AnimChannel *ch0 = &clip->channels[clip->channel_count++];
    ch0->joint_index = 0u;
    ch0->path = ANIM_PATH_TRANSLATION;
    ch0->interp = ANIM_INTERP_LINEAR;
    ch0->keyframe_count = 2u;
    ch0->times[0] = 0.0f; ch0->times[1] = 2.5f;
    ch0->values[1][0] = 1.0f; ch0->values[1][1] = 2.0f; ch0->values[1][2] = 3.0f;
    AnimChannel *ch1 = &clip->channels[clip->channel_count++];
    ch1->joint_index = 2u;
    ch1->path = ANIM_PATH_ROTATION;
    ch1->interp = ANIM_INTERP_STEP;
    ch1->keyframe_count = 3u;
    ch1->times[0] = 0.0f; ch1->times[1] = 1.0f; ch1->times[2] = 2.5f;
    ch1->values[0][3] = 1.0f;
    ch1->values[1][1] = 0.7071f; ch1->values[1][3] = 0.7071f;
    ch1->values[2][1] = 1.0f;
    clip->event_count = 1u;
    clip->events[0].time = 1.25f;
    strcpy(clip->events[0].name, "footstep");
}

/* Exact-match assertion of the make_rig_scene contents after a load. */
static void assert_rig_scene(const Scene *s) {
    ASSERT_EQ(s->joint_count, 3u);
    ASSERT_NOT_NULL(s->joint_parents);
    ASSERT_NOT_NULL(s->inverse_bind);
    ASSERT_EQ(s->joint_parents[0], UINT32_MAX);
    ASSERT_EQ(s->joint_parents[1], 0u);
    ASSERT_EQ(s->joint_parents[2], 1u);
    for (u32 c = 0; c < 4; c++)
        for (u32 r = 0; r < 4; r++) {
            ASSERT_FLOAT_EQ(s->inverse_bind[0].e[c][r],
                            (c == r) ? 1.0f : 0.0f, 1e-6f);
            ASSERT_FLOAT_EQ(s->inverse_bind[2].e[c][r],
                            (f32)(c * 4 + r) + 0.5f, 1e-6f);
        }
    ASSERT_FLOAT_EQ(s->inverse_bind[1].e[3][0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(s->inverse_bind[1].e[3][1], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(s->inverse_bind[1].e[3][2], 3.0f, 1e-6f);

    ASSERT_EQ(s->anim_clip_count, 1u);
    ASSERT_NOT_NULL(s->anim_clips);
    const AnimClip *clip = &s->anim_clips[0];
    ASSERT_FLOAT_EQ(clip->duration, 2.5f, 1e-6f);
    ASSERT_TRUE(clip->loop);
    ASSERT_EQ(clip->channel_count, 2u);
    const AnimChannel *ch0 = &clip->channels[0];
    ASSERT_EQ(ch0->joint_index, 0u);
    ASSERT_EQ((u32)ch0->path, (u32)ANIM_PATH_TRANSLATION);
    ASSERT_EQ((u32)ch0->interp, (u32)ANIM_INTERP_LINEAR);
    ASSERT_EQ(ch0->keyframe_count, 2u);
    ASSERT_FLOAT_EQ(ch0->times[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch0->times[1], 2.5f, 1e-6f);
    ASSERT_FLOAT_EQ(ch0->values[1][0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch0->values[1][1], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(ch0->values[1][2], 3.0f, 1e-6f);
    const AnimChannel *ch1 = &clip->channels[1];
    ASSERT_EQ(ch1->joint_index, 2u);
    ASSERT_EQ((u32)ch1->path, (u32)ANIM_PATH_ROTATION);
    ASSERT_EQ((u32)ch1->interp, (u32)ANIM_INTERP_STEP);
    ASSERT_EQ(ch1->keyframe_count, 3u);
    ASSERT_FLOAT_EQ(ch1->times[2], 2.5f, 1e-6f);
    ASSERT_FLOAT_EQ(ch1->values[1][1], 0.7071f, 1e-4f);
    ASSERT_EQ(clip->event_count, 1u);
    ASSERT_FLOAT_EQ(clip->events[0].time, 1.25f, 1e-6f);
    ASSERT_TRUE(strcmp(clip->events[0].name, "footstep") == 0);
}

static u32 file_chunk_count(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0u;
    BscnHeader h;
    u32 n = (fread(&h, sizeof(h), 1, fp) == 1) ? h.chunk_count : 0u;
    fclose(fp);
    return n;
}

TEST(skeleton_anims_roundtrip)
{
    char path[512]; test_tmp(path, sizeof path, "test_rig_rt.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_rig_scene(&src);

    SerializeOptions opts = { .include_resources = true };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    /* 5 base chunks + SKELETON + ANIMS (CPU-resident data needs no reader). */
    ASSERT_EQ(file_chunk_count(path), 7u);

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    assert_rig_scene(&dst);

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

TEST(skeleton_omitted_without_rig)
{
    char path[512]; test_tmp(path, sizeof path, "test_rig_none.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_scene(&src); /* meshes/materials only */
    SerializeOptions opts = { .include_resources = true };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    ASSERT_EQ(file_chunk_count(path), 5u);

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.joint_count, 0u);
    ASSERT_TRUE(dst.joint_parents == NULL);
    ASSERT_TRUE(dst.inverse_bind == NULL);
    ASSERT_EQ(dst.anim_clip_count, 0u);
    ASSERT_TRUE(dst.anim_clips == NULL);

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

TEST(skeleton_only_without_anims)
{
    char path[512]; test_tmp(path, sizeof path, "test_rig_skel.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_rig_scene(&src);
    free(src.anim_clips);
    src.anim_clips = NULL;
    src.anim_clip_count = 0;

    SerializeOptions opts = { .include_resources = true };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    ASSERT_EQ(file_chunk_count(path), 6u); /* base 5 + SKELETON only */

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.joint_count, 3u);
    ASSERT_EQ(dst.joint_parents[2], 1u);
    ASSERT_EQ(dst.anim_clip_count, 0u);
    ASSERT_TRUE(dst.anim_clips == NULL);

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* Overwrite the u32 at `offset` inside chunk `chunk_type` of a saved file. */
static bool patch_chunk_bytes_at(const char *path, u32 chunk_type, u32 offset,
                                 u32 value) {
    FILE *f = fopen(path, "r+b");
    if (!f) return false;
    BscnHeader h;
    bool done = fread(&h, sizeof(h), 1, f) == 1;
    for (u32 i = 0; done && i < h.chunk_count; i++) {
        BscnChunkEntry e;
        long entry_off = (long)(sizeof(BscnHeader) + i * sizeof(BscnChunkEntry));
        if (fseek(f, entry_off, SEEK_SET) != 0 ||
            fread(&e, sizeof(e), 1, f) != 1)
            break;
        if (e.type != chunk_type) continue;
        if (fseek(f, (long)e.offset + (long)offset, SEEK_SET) != 0) break;
        done = fwrite(&value, sizeof(value), 1, f) == 1;
        break;
    }
    fclose(f);
    return done;
}

/* SKELETON corrupt family — fixed layout, so patches land exactly:
 * offset 0 = joint_count, 4..15 = parents, 16.. = inverse_bind floats. */
TEST(skeleton_rejects_corrupt)
{
    char path[512]; test_tmp(path, sizeof path, "test_rig_corrupt.bscn");
    const struct { u32 offset; u32 value; } patches[] = {
        { 0u, 256u },        /* joint_count past SKELETON_MAX_JOINTS */
        { 8u, 7u },          /* parents[1] >= joint_count (and != ~0u) */
        { 16u, 0x7FC00000u },/* inverse_bind[0].e[0][0] = NaN */
    };
    for (usize i = 0; i < sizeof(patches) / sizeof(patches[0]); i++) {
        World *w = world_create();
        ASSERT_NOT_NULL(w);
        Scene src; make_rig_scene(&src);
        SerializeOptions opts = { .include_resources = true };
        ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
        ASSERT_TRUE(patch_chunk_bytes_at(path, BSCN_CHUNK_SKELETON,
                                         patches[i].offset, patches[i].value));

        World *w2 = world_create();
        ASSERT_NOT_NULL(w2);
        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_FALSE(scene_load_binary(w2, &dst, path));
        ASSERT_EQ(dst.joint_count, 0u);

        free_scene_src(&dst);
        free_scene_src(&src);
        world_destroy(w);
        world_destroy(w2);
    }

    /* Truncated inside the inverse_bind block. */
    {
        World *w = world_create();
        ASSERT_NOT_NULL(w);
        Scene src; make_rig_scene(&src);
        SerializeOptions opts = { .include_resources = true };
        ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
        ASSERT_TRUE(patch_chunk_declared_size(path, BSCN_CHUNK_SKELETON, 10u));

        World *w2 = world_create();
        ASSERT_NOT_NULL(w2);
        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_FALSE(scene_load_binary(w2, &dst, path));

        free_scene_src(&dst);
        free_scene_src(&src);
        world_destroy(w);
        world_destroy(w2);
    }
    remove(path);
}

/* Canonical 3-joint SKELETON payload (208 bytes) for hand-crafted files. */
static usize build_skel_payload(u8 *p) {
    usize n = 0;
    memcpy(p + n, &(u32){3u}, 4); n += 4;
    memcpy(p + n, &(u32){UINT32_MAX}, 4); n += 4;
    memcpy(p + n, &(u32){0u}, 4); n += 4;
    memcpy(p + n, &(u32){1u}, 4); n += 4;
    for (u32 j = 0; j < 3; j++)
        for (u32 i = 0; i < 16; i++) {
            f32 v = (i % 5 == 0) ? 1.0f : 0.0f; /* identity */
            memcpy(p + n, &v, 4); n += 4;
        }
    return n;
}

/* Canonical 1-clip ANIMS payload (88 bytes); every field offset is fixed:
 * 0 clip_count, 4 duration, 8 loop, 12 channel_count, 16 joint_index,
 * 20 path, 24 interp, 28 keyframe_count, 32/36 times, 40..71 values,
 * 72 event_count, 76 event time, 80 name_len, 84 name. */
static usize build_anims_payload(u8 *p) {
    usize n = 0;
    memcpy(p + n, &(u32){1u}, 4); n += 4;
    memcpy(p + n, &(f32){2.0f}, 4); n += 4;
    memcpy(p + n, &(u32){1u}, 4); n += 4;
    memcpy(p + n, &(u32){1u}, 4); n += 4;
    memcpy(p + n, &(u32){1u}, 4); n += 4;
    memcpy(p + n, &(u32){0u}, 4); n += 4;
    memcpy(p + n, &(u32){0u}, 4); n += 4;
    memcpy(p + n, &(u32){2u}, 4); n += 4;
    memcpy(p + n, &(f32){0.0f}, 4); n += 4;
    memcpy(p + n, &(f32){2.0f}, 4); n += 4;
    static const f32 vals[8] = { 0,0,0,0, 1,1,1,0 };
    memcpy(p + n, vals, sizeof(vals)); n += sizeof(vals);
    memcpy(p + n, &(u32){1u}, 4); n += 4;
    memcpy(p + n, &(f32){0.5f}, 4); n += 4;
    memcpy(p + n, &(u32){4u}, 4); n += 4;
    memcpy(p + n, "step", 4); n += 4;
    return n;
}

/* Write a whole BSCN file from explicit chunk payloads. */
static bool write_chunks_file(const char *path, const u32 *types,
                              const u8 **payloads, const u32 *sizes,
                              u32 nchunks) {
    FILE *fp = fopen(path, "wb");
    if (!fp) return false;
    BscnHeader h = { BSCN_MAGIC, BSCN_VERSION, nchunks };
    bool ok = fwrite(&h, sizeof(h), 1, fp) == 1;
    u32 cursor = (u32)sizeof(h) + nchunks * (u32)sizeof(BscnChunkEntry);
    for (u32 i = 0; ok && i < nchunks; i++) {
        BscnChunkEntry e = { types[i], cursor, sizes[i] };
        ok = fwrite(&e, sizeof(e), 1, fp) == 1;
        cursor += sizes[i];
    }
    for (u32 i = 0; ok && i < nchunks; i++)
        ok = fwrite(payloads[i], 1, sizes[i], fp) == sizes[i];
    if (fclose(fp) != 0) ok = false;
    return ok;
}

TEST(anims_rejects_corrupt)
{
    char path[512]; test_tmp(path, sizeof path, "test_rig_anim_corrupt.bscn");
    u8 skel[208], anim[88];
    const struct { u32 offset; u32 value; } patches[] = {
        { 12u, 65u },         /* channel_count past SKELETON_MAX_CHANNELS */
        { 16u, 255u },        /* joint_index past SKELETON_MAX_JOINTS */
        { 16u, 3u },          /* joint_index >= the file's joint_count */
        { 20u, 3u },          /* unknown animation path */
        { 24u, 2u },          /* unknown interpolation */
        { 28u, 0u },          /* keyframeless channel */
        { 28u, 257u },        /* past SKELETON_MAX_KEYFRAMES */
        { 72u, 33u },         /* event_count past SKELETON_MAX_EVENTS */
        { 80u, 32u },         /* event name past SKELETON_MAX_EVENT_NAME */
        { 4u, 0x7FC00000u },  /* NaN duration */
        { 32u, 0x7FC00000u }, /* NaN keyframe time */
    };
    for (usize i = 0; i < sizeof(patches) / sizeof(patches[0]); i++) {
        u32 ssz = (u32)build_skel_payload(skel);
        u32 asz = (u32)build_anims_payload(anim);
        memcpy(anim + patches[i].offset, &patches[i].value, 4);
        const u32 types[2] = { BSCN_CHUNK_SKELETON, BSCN_CHUNK_ANIMS };
        const u8 *pls[2] = { skel, anim };
        const u32 szs[2] = { ssz, asz };
        ASSERT_TRUE(write_chunks_file(path, types, pls, szs, 2u));

        World *w = world_create();
        ASSERT_NOT_NULL(w);
        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_FALSE(scene_load_binary(w, &dst, path));
        ASSERT_EQ(dst.anim_clip_count, 0u);
        free_scene_src(&dst);
        world_destroy(w);
    }

    /* Truncated inside the channel block. */
    {
        u32 ssz = (u32)build_skel_payload(skel);
        build_anims_payload(anim); /* payload content; declared short below */
        const u32 types[2] = { BSCN_CHUNK_SKELETON, BSCN_CHUNK_ANIMS };
        const u8 *pls[2] = { skel, anim };
        const u32 szs[2] = { ssz, 40u }; /* declared short */
        ASSERT_TRUE(write_chunks_file(path, types, pls, szs, 2u));

        World *w = world_create();
        ASSERT_NOT_NULL(w);
        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_FALSE(scene_load_binary(w, &dst, path));
        free_scene_src(&dst);
        world_destroy(w);
    }
    remove(path);
}

/* The writer only emits ANIMS alongside SKELETON (channels index joints);
 * a file carrying clips without a rig is corrupt. */
TEST(anims_rejected_without_skeleton_chunk)
{
    char path[512]; test_tmp(path, sizeof path, "test_rig_orphan_anim.bscn");
    u8 anim[88];
    u32 asz = (u32)build_anims_payload(anim);
    const u32 types[1] = { BSCN_CHUNK_ANIMS };
    const u8 *pls[1] = { anim };
    const u32 szs[1] = { asz };
    ASSERT_TRUE(write_chunks_file(path, types, pls, szs, 1u));

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_FALSE(scene_load_binary(w, &dst, path));
    free_scene_src(&dst);
    world_destroy(w);
    remove(path);
}

TEST(skeleton_anims_reject_duplicate_chunks)
{
    char path[512]; test_tmp(path, sizeof path, "test_rig_dup.bscn");
    u8 skel[208], anim[88];
    u32 ssz = (u32)build_skel_payload(skel);
    u32 asz = (u32)build_anims_payload(anim);

    const u32 types_s[2] = { BSCN_CHUNK_SKELETON, BSCN_CHUNK_SKELETON };
    const u8 *pls_s[2] = { skel, skel };
    const u32 szs_s[2] = { ssz, ssz };
    ASSERT_TRUE(write_chunks_file(path, types_s, pls_s, szs_s, 2u));
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);

    const u32 types_a[3] = { BSCN_CHUNK_SKELETON, BSCN_CHUNK_ANIMS,
                             BSCN_CHUNK_ANIMS };
    const u8 *pls_a[3] = { skel, anim, anim };
    const u32 szs_a[3] = { ssz, asz, asz };
    ASSERT_TRUE(write_chunks_file(path, types_a, pls_a, szs_a, 3u));
    w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_binary(w, NULL, path));
    world_destroy(w);

    remove(path);
}

/* The writer's rig/clip eligibility must match every loader rule: a rig or
 * clip the loader would reject drops its chunk (best-effort) so the saved
 * file still loads, instead of producing an unloadable file. */
TEST(rig_writer_drops_chunks_loader_rejects)
{
    char path[512]; test_tmp(path, sizeof path, "test_rig_writer_rules.bscn");
    enum { BAD_IBM, BAD_KF_ZERO, BAD_TIME, BAD_VALUE, BAD_EVENT_TIME,
           BAD_PATH, BAD_INTERP, BAD_COUNT };
    for (u32 bad = 0; bad < (u32)BAD_COUNT; bad++) {
        World *w = world_create();
        ASSERT_NOT_NULL(w);
        Scene src; make_rig_scene(&src);
        AnimClip *clip = &src.anim_clips[0];
        u32 expect_chunks = 6u; /* base 5 + SKELETON, ANIMS dropped */
        switch (bad) {
        case BAD_IBM:
            src.inverse_bind[1].e[2][1] = INFINITY;
            expect_chunks = 5u; /* rig dropped, clips go with it */
            break;
        case BAD_KF_ZERO:    clip->channels[1].keyframe_count = 0u; break;
        case BAD_TIME:       clip->channels[1].times[2] = NAN; break;
        case BAD_VALUE:      clip->channels[0].values[1][3] = -INFINITY; break;
        case BAD_EVENT_TIME: clip->events[0].time = NAN; break;
        case BAD_PATH:       clip->channels[0].path = (AnimPathType)3; break;
        default:             clip->channels[0].interp = (AnimInterp)2; break;
        }
        SerializeOptions opts = { .include_resources = true };
        ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
        ASSERT_EQ(file_chunk_count(path), expect_chunks);

        World *w2 = world_create();
        ASSERT_NOT_NULL(w2);
        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_TRUE(scene_load_binary(w2, &dst, path));
        ASSERT_EQ(dst.joint_count, expect_chunks == 6u ? 3u : 0u);
        ASSERT_EQ(dst.anim_clip_count, 0u);

        free_scene_src(&dst);
        free_scene_src(&src);
        world_destroy(w);
        world_destroy(w2);
    }
    remove(path);
}

/* A NULL Scene means parse-and-discard; validation must not weaken. */
TEST(skeleton_anims_validate_with_null_scene)
{
    char path[512]; test_tmp(path, sizeof path, "test_rig_null.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_rig_scene(&src);
    SerializeOptions opts = { .include_resources = true };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    ASSERT_TRUE(scene_load_binary(w2, NULL, path));

    ASSERT_TRUE(patch_chunk_bytes_at(path, BSCN_CHUNK_SKELETON, 0u, 256u));
    World *w3 = world_create();
    ASSERT_NOT_NULL(w3);
    ASSERT_FALSE(scene_load_binary(w3, NULL, path));

    world_destroy(w3);
    world_destroy(w2);
    free_scene_src(&src);
    world_destroy(w);
    remove(path);
}

/* Full skinned scene: static + skinned geometry payloads and the rig ride
 * one save (9 chunks), each store landing on load. */
TEST(rig_combined_with_geometry_chunks)
{
    char path[512]; test_tmp(path, sizeof path, "test_rig_full.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene src; make_scene(&src);
    src.skinned_mesh_count = 1;
    src.skinned_meshes = (SkinnedMesh *)calloc(1, sizeof(SkinnedMesh));
    ASSERT_NOT_NULL(src.skinned_meshes);
    src.skinned_meshes[0].vertex_count = 4;
    src.skinned_meshes[0].index_count = 6;
    src.skinned_meshes[0].material_idx = 1;
    src.skinned_meshes[0].skinned = true;
    /* Rig from make_rig_scene (make_scene has none). */
    {
        Scene rig; make_rig_scene(&rig);
        src.joint_count = rig.joint_count;
        src.joint_parents = rig.joint_parents;
        src.inverse_bind = rig.inverse_bind;
        src.anim_clip_count = rig.anim_clip_count;
        src.anim_clips = rig.anim_clips;
    }

    FakeGeomSrc gs = { 0u, 0u }, sgs = { 0u, 0u };
    SerializeOptions opts =
        { .include_resources = true,
          .read_mesh_geometry = fake_mesh_geometry_reader,
          .read_mesh_geometry_user = &gs,
          .read_skinned_mesh_geometry = fake_skinned_geometry_reader,
          .read_skinned_mesh_geometry_user = &sgs };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    ASSERT_EQ(file_chunk_count(path), 9u);

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.mesh_geometry_count, 2u);
    ASSERT_EQ(dst.skinned_mesh_geometry_count, 1u);
    assert_rig_scene(&dst);

    free_scene_src(&dst);
    free(src.skinned_meshes);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

TEST(save_binary_rejects_more_than_256_distinct_material_textures)
{
    char path[512];
    test_tmp(path, sizeof path, "test_res_texture_limit.bscn");
    World *w = world_create();
    Scene scene; memset(&scene, 0, sizeof(scene));
    ASSERT_NOT_NULL(w);
    scene.material_count = 257u;
    scene.materials = (Material *)calloc(scene.material_count, sizeof(Material));
    ASSERT_NOT_NULL(scene.materials);
    for (u32 i = 0; i < scene.material_count; i++) {
        scene.materials[i].albedo.index = i + 1u;
        scene.materials[i].albedo.generation = 1u;
    }

    ASSERT_FALSE(scene_save_binary(w, &scene, path, NULL));

    free_scene_src(&scene);
    world_destroy(w);
    remove(path);
}

TEST(save_binary_rejects_files_above_load_limit)
{
    char path[512];
    test_tmp(path, sizeof path, "test_save_file_limit.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    const u32 component_size = BSCN_MAX_FILE_BYTES;
    world_register_component(w, 1u, component_size);
    Entity entity = world_create_entity(w);
    ASSERT_TRUE(entity_valid(entity));
    ASSERT_NOT_NULL(world_add_component(w, entity, 1u));

    ASSERT_FALSE(scene_save_binary(w, NULL, path, NULL));

    world_destroy(w);
    remove(path);
}

TEST(save_prefab_rejects_files_above_load_limit)
{
    char path[512];
    test_tmp(path, sizeof path, "test_save_prefab_file_limit.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    const u32 component_size = BSCN_MAX_FILE_BYTES;
    world_register_component(w, 1u, component_size);
    Entity entity = world_create_entity(w);
    ASSERT_TRUE(entity_valid(entity));
    ASSERT_NOT_NULL(world_add_component(w, entity, 1u));

    ASSERT_FALSE(scene_save_prefab(w, &entity, 1u, path));

    world_destroy(w);
    remove(path);
}

TEST(save_json_rejects_files_above_load_limit)
{
    char path[512];
    test_tmp(path, sizeof path, "test_save_file_limit.json");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    const u32 component_size = BSCN_MAX_FILE_BYTES / 2u;
    world_register_component(w, 1u, component_size);
    Entity entity = world_create_entity(w);
    ASSERT_TRUE(entity_valid(entity));
    ASSERT_NOT_NULL(world_add_component(w, entity, 1u));

    ASSERT_FALSE(scene_save_json(w, NULL, path, NULL));

    world_destroy(w);
    remove(path);
}

TEST(resources_guid_deterministic)
{
    char p1[512]; test_tmp(p1, sizeof p1, "test_res_g1.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    char p2[512]; test_tmp(p2, sizeof p2, "test_res_g2.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    World *w = world_create();
    Scene src; make_scene(&src);
    SerializeOptions opts = { .include_resources = true, .pretty_json = false };

    ASSERT_TRUE(scene_save_binary(w, &src, p1, &opts));
    ASSERT_TRUE(scene_save_binary(w, &src, p2, &opts));

    World *wa = world_create(); Scene a; memset(&a, 0, sizeof(a));
    World *wb = world_create(); Scene b; memset(&b, 0, sizeof(b));
    ASSERT_TRUE(scene_load_binary(wa, &a, p1));
    ASSERT_TRUE(scene_load_binary(wb, &b, p2));

    ASSERT_EQ(a.resource_count, b.resource_count);
    for (u32 i = 0; i < a.resource_count; i++) {
        ASSERT_TRUE(a.resources[i].guid == b.resources[i].guid);
        ASSERT_EQ(a.resources[i].type, b.resources[i].type);
    }

    free_scene_src(&a); free_scene_src(&b); free_scene_src(&src);
    world_destroy(w); world_destroy(wa); world_destroy(wb);
    remove(p1); remove(p2);
}

TEST(generation_restore_roundtrip)
{
    char path[512]; test_tmp(path, sizeof path, "test_gen_restore.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    World *w = world_create();
    world_register_component(w, 1, sizeof(u32));

    Entity a = world_create_entity(w);   /* idx1 gen1 */
    Entity b = world_create_entity(w);   /* idx2 gen1 */
    world_destroy_entity(w, a);          /* free idx1 (bumps its generation) */
    Entity c = world_create_entity(w);   /* reuse idx1 -> generation bumped again */
    world_add_component(w, b, 1);
    world_add_component(w, c, 1);

    /* Capture the live generations to compare after a round-trip. */
    u32 idx_c = c.index, idx_b = b.index;
    u32 gen_c = w->entities[idx_c].generation;
    u32 gen_b = w->entities[idx_b].generation;
    ASSERT_TRUE(gen_c > 1u);   /* idx1 was reused, so its generation advanced */

    ASSERT_TRUE(scene_save_binary(w, NULL, path, NULL));

    World *w2 = world_create();
    world_register_component(w2, 1, sizeof(u32));
    ASSERT_TRUE(scene_load_binary(w2, NULL, path));

    /* Saved order is by ascending index; the loader recreates entities in that
     * same order and restores each generation. */
    ASSERT_EQ(w2->entities[idx_c].generation, gen_c);
    ASSERT_EQ(w2->entities[idx_b].generation, gen_b);

    /* The restored (index,generation) identity resolves as a live entity. */
    Entity restored = { idx_c, gen_c };
    ASSERT_TRUE(world_entity_exists(w2, restored));

    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* R243: JSON path must restore generation just like the binary path. Save emits
 * "gen"; load previously discarded it, breaking (index, generation) identity on
 * JSON round-trips. */
TEST(generation_restore_roundtrip_json)
{
    char path[512]; test_tmp(path, sizeof path, "test_gen_restore.json"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    World *w = world_create();
    world_register_component(w, 1, sizeof(u32));

    Entity a = world_create_entity(w);
    Entity b = world_create_entity(w);
    world_destroy_entity(w, a);
    Entity c = world_create_entity(w);
    world_add_component(w, b, 1);
    world_add_component(w, c, 1);

    u32 idx_c = c.index, idx_b = b.index;
    u32 gen_c = w->entities[idx_c].generation;
    u32 gen_b = w->entities[idx_b].generation;
    ASSERT_TRUE(gen_c > 1u);

    SerializeOptions opts = { .include_resources = false, .pretty_json = false };
    ASSERT_TRUE(scene_save_json(w, NULL, path, &opts));

    World *w2 = world_create();
    world_register_component(w2, 1, sizeof(u32));
    ASSERT_TRUE(scene_load_json(w2, NULL, path));

    ASSERT_EQ(w2->entities[idx_c].generation, gen_c);
    ASSERT_EQ(w2->entities[idx_b].generation, gen_b);

    Entity restored = { idx_c, gen_c };
    ASSERT_TRUE(world_entity_exists(w2, restored));

    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* Loading into a non-fresh World reuses destroyed slots. Restoring a saved
 * generation at or below the slot's current one would make a destroyed
 * entity's stale handle resolve again. */
TEST(generation_restore_never_revives_stale_handle)
{
    char bpath[512]; test_tmp(bpath, sizeof bpath, "test_gen_stale.bscn");
    char jpath[512]; test_tmp(jpath, sizeof jpath, "test_gen_stale.json");
    World *src = world_create();
    ASSERT_NOT_NULL(src);
    world_register_component(src, 1, sizeof(u32));
    Entity se = world_create_entity(src);
    ASSERT_EQ(se.generation, 1u);
    world_add_component(src, se, 1);
    ASSERT_TRUE(scene_save_binary(src, NULL, bpath, NULL));
    ASSERT_TRUE(scene_save_json(src, NULL, jpath, NULL));

    for (u32 pass = 0; pass < 2u; pass++) {
        World *w = world_create();
        ASSERT_NOT_NULL(w);
        world_register_component(w, 1, sizeof(u32));
        Entity old = world_create_entity(w);
        ASSERT_EQ(old.index, 1u);
        ASSERT_EQ(old.generation, 1u);
        world_destroy_entity(w, old);
        ASSERT_FALSE(world_entity_exists(w, old));

        if (pass == 0u)
            ASSERT_TRUE(scene_instantiate_prefab(w, NULL, bpath, vec3(0, 0, 0)));
        else
            ASSERT_TRUE(scene_load_json(w, NULL, jpath));

        ASSERT_FALSE(world_entity_exists(w, old));
        Entity fresh = w->entities[old.index];
        ASSERT_TRUE(fresh.generation > old.generation);
        ASSERT_TRUE(world_entity_exists(w, fresh));
        world_destroy(w);
    }

    world_destroy(src);
    remove(bpath);
    remove(jpath);
}

TEST(scene_node_indices_roundtrip_json)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_scene_node_indices.json");
    World *source_world = world_create();
    World *dest_world = world_create();
    Scene source; memset(&source, 0, sizeof(source));
    Scene dest; memset(&dest, 0, sizeof(dest));
    ASSERT_NOT_NULL(source_world);
    ASSERT_NOT_NULL(dest_world);

    source.node_count = 1u;
    source.nodes = (SceneNode *)calloc(1, sizeof(SceneNode));
    ASSERT_NOT_NULL(source.nodes);
    source.nodes[0].parent_index = UINT32_MAX;
    source.nodes[0].mesh_index = 5u;
    source.nodes[0].material_idx = 7u;
    source.nodes[0].skin_mesh_index = 9u;
    source.nodes[0].has_mesh = true;
    source.nodes[0].skinned = true;
    source.nodes[0].local_transform = mat4_identity();

    ASSERT_TRUE(scene_save_json(source_world, &source, path, NULL));
    ASSERT_TRUE(scene_load_json(dest_world, &dest, path));
    ASSERT_EQ(dest.node_count, 1u);
    ASSERT_EQ(dest.nodes[0].mesh_index, 5u);
    ASSERT_EQ(dest.nodes[0].material_idx, 7u);
    ASSERT_EQ(dest.nodes[0].skin_mesh_index, 9u);

    scene_serial_free(&source);
    scene_serial_free(&dest);
    world_destroy(source_world);
    world_destroy(dest_world);
    remove(path);
}

TEST(empty_scene_replaces_nodes_roundtrip_json)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_empty_scene.json");
    World *source_world = world_create();
    World *dest_world = world_create();
    Scene source; memset(&source, 0, sizeof(source));
    Scene dest; memset(&dest, 0, sizeof(dest));
    ASSERT_NOT_NULL(source_world);
    ASSERT_NOT_NULL(dest_world);

    dest.node_count = 1u;
    dest.nodes = (SceneNode *)calloc(1, sizeof(SceneNode));
    ASSERT_NOT_NULL(dest.nodes);
    dest.nodes[0].local_transform = mat4_identity();

    ASSERT_TRUE(scene_save_json(source_world, &source, path, NULL));
    ASSERT_TRUE(scene_load_json(dest_world, &dest, path));
    ASSERT_EQ(dest.node_count, 0u);
    ASSERT_TRUE(dest.nodes == NULL);

    scene_serial_free(&dest);
    world_destroy(source_world);
    world_destroy(dest_world);
    remove(path);
}

/* Caller memory has no alignment guarantee: a valid BSCN placed at an odd
 * address must load identically (UBSan flags misaligned table reads). */
TEST(load_binary_memory_accepts_unaligned_buffer)
{
    char path[512]; test_tmp(path, sizeof path, "test_unaligned_mem.bscn");
    World *w = world_create();
    ASSERT_NOT_NULL(w);
    world_register_component(w, 1, sizeof(u32));
    Entity e = world_create_entity(w);
    world_add_component(w, e, 1);
    *(u32 *)world_get_component(w, e, 1) = 0xC0FFEEu;
    Scene src; make_rig_scene(&src);
    SerializeOptions opts = { .include_resources = true };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));

    FILE *fp = fopen(path, "rb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fseek(fp, 0, SEEK_END) == 0);
    long fsz = ftell(fp);
    ASSERT_TRUE(fsz > 0);
    ASSERT_TRUE(fseek(fp, 0, SEEK_SET) == 0);
    u8 *raw = (u8 *)malloc((usize)fsz + 1u);
    ASSERT_NOT_NULL(raw);
    ASSERT_EQ(fread(raw + 1, 1, (usize)fsz, fp), (usize)fsz);
    fclose(fp);

    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    world_register_component(w2, 1, sizeof(u32));
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary_memory(w2, &dst, raw + 1, (usize)fsz));
    assert_rig_scene(&dst);
    Entity loaded = { e.index, e.generation };
    ASSERT_TRUE(world_entity_exists(w2, loaded));
    const u32 *v = (const u32 *)world_get_component(w2, loaded, 1);
    ASSERT_NOT_NULL(v);
    ASSERT_EQ(*v, 0xC0FFEEu);

    free(raw);
    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(w);
    world_destroy(w2);
    remove(path);
}

/* ----------------------------------------------------------------------- */

TEST(instantiate_prefab_offsets_root_nodes_only)
{
    /* R416: scene_load_binary replaces s->nodes wholesale, so the position
     * offset must apply to the loaded nodes — not a tail slice starting at
     * the pre-load node count.
     * R422: but only to ROOT nodes — children inherit the root's translation
     * through world-transform composition, so offsetting every node displaced
     * a depth-d node by (d+1)x the position. */
    char path[512]; test_tmp(path, sizeof path, "test_prefab_offset.bscn"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */

    /* Prefab: depth-2 hierarchy — root at (1,0,0), child at (0,2,0),
     * grandchild at (0,0,3). */
    World *ws = world_create();
    Scene src; memset(&src, 0, sizeof(src));
    src.node_count = 3;
    src.nodes = (SceneNode *)calloc(3, sizeof(SceneNode));
    ASSERT_NOT_NULL(src.nodes);
    src.nodes[0].parent_index = UINT32_MAX;
    src.nodes[0].local_transform = mat4_identity();
    src.nodes[0].local_transform.e[3][0] = 1.0f;
    src.nodes[1].parent_index = 0;
    src.nodes[1].local_transform = mat4_identity();
    src.nodes[1].local_transform.e[3][1] = 2.0f;
    src.nodes[2].parent_index = 1;
    src.nodes[2].local_transform = mat4_identity();
    src.nodes[2].local_transform.e[3][2] = 3.0f;
    ASSERT_TRUE(scene_save_binary(ws, &src, path, NULL));

    /* Destination already holds 4 nodes (more than the prefab's 3): with the
     * old tail-slice loop, nodes [4..3) — nothing — would have been offset. */
    World *wd = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    dst.node_count = 4;
    dst.nodes = (SceneNode *)calloc(4, sizeof(SceneNode));
    ASSERT_NOT_NULL(dst.nodes);

    Vec3 offset = vec3(10.0f, 20.0f, 30.0f);
    ASSERT_TRUE(scene_instantiate_prefab(wd, &dst, path, offset));

    /* Replace semantics: the scene now holds exactly the prefab's nodes. */
    ASSERT_EQ(dst.node_count, 3u);
    ASSERT_EQ(dst.nodes[1].parent_index, 0u);
    ASSERT_EQ(dst.nodes[2].parent_index, 1u);

    /* Root: offset applied. */
    ASSERT_FLOAT_EQ(dst.nodes[0].local_transform.e[3][0], 1.0f + 10.0f, 1e-5f);
    ASSERT_FLOAT_EQ(dst.nodes[0].local_transform.e[3][1], 0.0f + 20.0f, 1e-5f);
    ASSERT_FLOAT_EQ(dst.nodes[0].local_transform.e[3][2], 0.0f + 30.0f, 1e-5f);
    /* Children: local transforms untouched — they inherit the root's move. */
    ASSERT_FLOAT_EQ(dst.nodes[1].local_transform.e[3][0], 0.0f, 1e-5f);
    ASSERT_FLOAT_EQ(dst.nodes[1].local_transform.e[3][1], 2.0f, 1e-5f);
    ASSERT_FLOAT_EQ(dst.nodes[1].local_transform.e[3][2], 0.0f, 1e-5f);
    ASSERT_FLOAT_EQ(dst.nodes[2].local_transform.e[3][0], 0.0f, 1e-5f);
    ASSERT_FLOAT_EQ(dst.nodes[2].local_transform.e[3][1], 0.0f, 1e-5f);
    ASSERT_FLOAT_EQ(dst.nodes[2].local_transform.e[3][2], 3.0f, 1e-5f);

    free_scene_src(&dst);
    free_scene_src(&src);
    world_destroy(ws);
    world_destroy(wd);
    remove(path);
}

/* R422: the JSON loader committed s->nodes (freeing the caller's old graph)
 * the moment the "nodes" array parsed — BEFORE the rest of the document. A
 * later top-level failure returned false with the old scene destroyed. Nodes
 * are now staged and committed only on full success (the binary path's R384
 * pattern). */
TEST(load_json_failure_preserves_old_graph)
{
    char path[512]; test_tmp(path, sizeof path, "test_json_partial.json"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */

    World *w = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    dst.node_count = 2;
    dst.nodes = (SceneNode *)calloc(2, sizeof(SceneNode));
    ASSERT_NOT_NULL(dst.nodes);
    dst.nodes[0].local_transform = mat4_identity();
    dst.nodes[0].local_transform.e[3][0] = 5.0f;
    dst.nodes[1].local_transform = mat4_identity();
    SceneNode *old_nodes = dst.nodes;

    /* Valid "nodes" array, then a top-level failure AFTER it. */
    const char *bad =
        "{\"version\":1,"
        "\"nodes\":[{\"parent\":4294967295,\"mesh\":0,\"flags\":0}],"
        "\"entities\":garbage}";
    {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(bad, 1, strlen(bad), fp) == strlen(bad));
        fclose(fp);
    }

    ASSERT_TRUE(!scene_load_json(w, &dst, path));
    /* Old graph must survive untouched — same pointer, same contents. */
    ASSERT_TRUE(dst.nodes == old_nodes);
    ASSERT_EQ(dst.node_count, 2u);
    ASSERT_FLOAT_EQ(dst.nodes[0].local_transform.e[3][0], 5.0f, 1e-6f);

    /* A fully valid document still replaces the old graph. */
    const char *good =
        "{\"version\":1,"
        "\"nodes\":[{\"parent\":4294967295,\"mesh\":0,\"flags\":0}]}";
    {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(good, 1, strlen(good), fp) == strlen(good));
        fclose(fp);
    }
    ASSERT_TRUE(scene_load_json(w, &dst, path));
    ASSERT_EQ(dst.node_count, 1u);
    ASSERT_NOT_NULL(dst.nodes);

    scene_serial_free(&dst);
    world_destroy(w);
    remove(path);
}

/* R426: JSON nodes were memset to 0, so a node missing the "parent" key got
 * parent_index == 0 — silently parented to node 0 instead of being a root.
 * The default is now UINT32_MAX, matching the binary/glTF paths. */
TEST(load_json_node_without_parent_is_root)
{
    char path[512]; test_tmp(path, sizeof path, "test_json_noparent.json"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    const char *doc =
        "{\"version\":1,"
        "\"nodes\":[{\"mesh\":0,\"flags\":0},"
        "{\"parent\":0,\"mesh\":0,\"flags\":0}]}";
    {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
        fclose(fp);
    }

    World *w = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_json(w, &dst, path));
    ASSERT_EQ(dst.node_count, 2u);
    ASSERT_EQ(dst.nodes[0].parent_index, UINT32_MAX); /* missing key -> root */
    ASSERT_EQ(dst.nodes[1].parent_index, 0u);         /* explicit parent kept */

    scene_serial_free(&dst);
    world_destroy(w);
    remove(path);
}

/* JSON output describes each SceneNode with one value per known field.  A
 * duplicate field makes the final graph depend on key order. */
TEST(load_json_rejects_duplicate_node_fields)
{
    char path[512]; test_tmp(path, sizeof path, "test_json_duplicate_node_field.json");
    const char *docs[] = {
        "{\"version\":1,\"entities\":[],\"nodes\":[{\"parent\":4294967295,\"parent\":0}]}",
        "{\"version\":1,\"entities\":[],\"nodes\":[{\"mesh\":0,\"mesh\":1}]}",
        "{\"version\":1,\"entities\":[],\"nodes\":[{\"flags\":0,\"flags\":1}]}",
        "{\"version\":1,\"entities\":[],\"nodes\":[{\"flags\":0,\"fl\\u0061gs\":1}]}"
    };

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    for (u32 i = 0; i < (u32)(sizeof(docs) / sizeof(docs[0])); i++) {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(docs[i], 1, strlen(docs[i]), fp) == strlen(docs[i]));
        ASSERT_TRUE(fclose(fp) == 0);

        Scene dst; memset(&dst, 0, sizeof(dst));
        ASSERT_FALSE(scene_load_json(w, &dst, path));
        scene_serial_free(&dst);
    }

    Mat4 matrix = mat4_identity();
    char hex[sizeof(matrix) * 2u + 1u];
    const u8 *bytes = (const u8 *)matrix.e;
    for (usize i = 0; i < sizeof(matrix); i++)
        snprintf(hex + i * 2u, sizeof(hex) - i * 2u, "%02x", bytes[i]);
    char local_doc[512];
    int n = snprintf(local_doc, sizeof(local_doc),
                     "{\"version\":1,\"entities\":[],\"nodes\":[{\"local\":\"%s\",\"local\":\"%s\"}]}",
                     hex, hex);
    ASSERT_TRUE(n > 0 && (usize)n < sizeof(local_doc));
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(local_doc, 1, (usize)n, fp) == (usize)n);
    ASSERT_TRUE(fclose(fp) == 0);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_FALSE(scene_load_json(w, &dst, path));
    scene_serial_free(&dst);

    world_destroy(w);
    remove(path);
}

TEST(load_json_rejects_unknown_node_flags)
{
    char path[512];
    test_tmp(path, sizeof path, "test_json_unknown_node_flags.json");
    const char *doc = "{\"version\":1,\"nodes\":[{\"flags\":4}]}";
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
    ASSERT_TRUE(fclose(fp) == 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    ASSERT_FALSE(scene_load_json(w, NULL, path));
    world_destroy(w);
    remove(path);
}

TEST(load_json_rejects_nonfinite_node_matrix)
{
    char path[512]; test_tmp(path, sizeof path, "test_json_nonfinite_matrix.json");
    Mat4 matrix = mat4_identity();
    matrix.e[0][0] = NAN;
    char hex[sizeof(matrix) * 2u + 1u];
    const u8 *bytes = (const u8 *)matrix.e;
    for (usize i = 0; i < sizeof(matrix); i++)
        snprintf(hex + i * 2u, sizeof(hex) - i * 2u, "%02x", bytes[i]);
    char doc[512];
    int n = snprintf(doc, sizeof(doc),
                     "{\"version\":1,\"nodes\":[{\"local\":\"%s\"}]}", hex);
    ASSERT_TRUE(n > 0 && (usize)n < sizeof(doc));
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fwrite(doc, 1, (usize)n, fp) == (usize)n);
    ASSERT_TRUE(fclose(fp) == 0);

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    Scene dst; memset(&dst, 0, sizeof(dst));
    dst.node_count = 1;
    dst.nodes = (SceneNode *)calloc(1, sizeof(SceneNode));
    ASSERT_NOT_NULL(dst.nodes);
    dst.nodes[0].local_transform = mat4_identity();
    dst.nodes[0].local_transform.e[3][1] = 9.0f;

    ASSERT_FALSE(scene_load_json(w, &dst, path));
    ASSERT_EQ(dst.node_count, 1u);
    ASSERT_TRUE(fabsf(dst.nodes[0].local_transform.e[3][1] - 9.0f) < 1e-6f);

    /* Discarding graph output must not make the same malformed node valid. */
    ASSERT_FALSE(scene_load_json(w, NULL, path));

    scene_serial_free(&dst);
    world_destroy(w);
    remove(path);
}

/* JSON and binary scene imports share the same bounded SceneNode model. A
 * compact nodes array must not make JSON grow an unbounded staging buffer. */
TEST(load_json_rejects_too_many_nodes)
{
    char path[512]; test_tmp(path, sizeof path, "test_json_nodecap.json");
    FILE *fp = fopen(path, "wb");
    ASSERT_NOT_NULL(fp);
    ASSERT_TRUE(fputs("{\"version\":1,\"nodes\":[", fp) >= 0);
    for (u32 i = 0; i < 64u * 1024u + 1u; i++) {
        if (i > 0) ASSERT_TRUE(fputc(',', fp) != EOF);
        ASSERT_TRUE(fputs("{}", fp) >= 0);
    }
    ASSERT_TRUE(fputs("]}", fp) >= 0);
    ASSERT_TRUE(fclose(fp) == 0);

    World *w = world_create();
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(!scene_load_json(w, &dst, path));
    ASSERT_TRUE(dst.nodes == NULL);
    ASSERT_EQ(dst.node_count, 0u);

    scene_serial_free(&dst);
    world_destroy(w);
    remove(path);
}

/* R426: js_u32 wrapped silently on literals > UINT32_MAX (v*10+d). They are
 * now rejected, failing the whole parse instead of loading a wrapped value. */
TEST(load_json_rejects_oversized_u32_literal)
{
    char path[512]; test_tmp(path, sizeof path, "test_json_biglit.json"); /* R444: per-pid path — parallel ctest trees raced on the fixed name */
    /* 4294967296 = UINT32_MAX + 1. */
    const char *doc = "{\"version\":4294967296,\"entities\":[]}";
    {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(doc, 1, strlen(doc), fp) == strlen(doc));
        fclose(fp);
    }

    World *w = world_create();
    ASSERT_TRUE(!scene_load_json(w, NULL, path));

    /* The largest in-range literal must still parse. */
    const char *ok_doc =
        "{\"version\":1,"
        "\"nodes\":[{\"parent\":4294967295,\"mesh\":0,\"flags\":0}]}";
    {
        FILE *fp = fopen(path, "wb");
        ASSERT_NOT_NULL(fp);
        ASSERT_TRUE(fwrite(ok_doc, 1, strlen(ok_doc), fp) == strlen(ok_doc));
        fclose(fp);
    }
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_json(w, &dst, path));
    ASSERT_EQ(dst.node_count, 1u);
    ASSERT_EQ(dst.nodes[0].parent_index, UINT32_MAX);

    scene_serial_free(&dst);
    world_destroy(w);
    remove(path);
}

TEST(temp_long_names_use_distinct_fallbacks)
{
#if defined(_WIN32)
    char first[1024];
    char second[1024];
    char pid_text[16];
    int pid_digits = snprintf(pid_text, sizeof(pid_text), "%d", (int)TEST_GETPID());
    size_t cap = strlen(test_tmp_root()) + 17u + (unsigned)pid_digits;
    const char *first_leaf;
    const char *second_leaf;
    if (cap < 32u) cap = 32u;
    ASSERT_TRUE(cap <= sizeof(first));
    (void)test_tmp(first, cap, "same_prefix_with_a_very_long_suffix_a");
    (void)test_tmp(second, cap, "same_prefix_with_a_very_long_suffix_b");
    first_leaf = strrchr(first, '/');
    second_leaf = strrchr(second, '/');
    ASSERT_NOT_NULL(first_leaf);
    ASSERT_NOT_NULL(second_leaf);
    ASSERT_TRUE(strncmp(first_leaf + 1, "break_", 6u) == 0);
    ASSERT_TRUE(strncmp(second_leaf + 1, "break_", 6u) == 0);
    ASSERT_TRUE(strcmp(first, second) != 0);
    ASSERT_TRUE(strlen(first) < cap);
    ASSERT_TRUE(strlen(second) < cap);
#endif
}

TEST(bscn_rig_accepts_255_joints_and_rejects_256)
{
    char path[512]; test_tmp(path, sizeof path, "test_rig_255.bscn");
    Scene src;
    memset(&src, 0, sizeof(src));
    src.joint_count = 255u;
    usize jp_bytes = 256u * sizeof(u32);
    usize ib_off = (jp_bytes + 15u) & ~(usize)15u;
    u8 *buf = (u8 *)calloc(1, ib_off + 256u * sizeof(Mat4));
    ASSERT_NOT_NULL(buf);
    src.joint_parents = (u32 *)buf;
    src.inverse_bind = (Mat4 *)(buf + ib_off);
    for (u32 i = 0; i < 256u; i++) {
        src.joint_parents[i] = UINT32_MAX;
        src.inverse_bind[i] = mat4_identity();
    }
    src.joint_parents[0] = 254u;
    src.anim_clip_count = 1u;
    src.anim_clips = (AnimClip *)calloc(1, sizeof(AnimClip));
    ASSERT_NOT_NULL(src.anim_clips);
    AnimClip *clip = &src.anim_clips[0];
    clip->duration = 1.0f;
    clip->playing = true;
    clip->channel_count = 1u;
    clip->channels[0].joint_index = 254u;
    clip->channels[0].path = ANIM_PATH_TRANSLATION;
    clip->channels[0].interp = ANIM_INTERP_LINEAR;
    clip->channels[0].keyframe_count = 1u;
    clip->channels[0].values[0][0] = 4.0f;

    World *w = world_create();
    ASSERT_NOT_NULL(w);
    SerializeOptions opts = { .include_resources = true };
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    ASSERT_EQ(file_chunk_count(path), 7u);
    World *w2 = world_create();
    ASSERT_NOT_NULL(w2);
    Scene dst; memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.joint_count, 255u);
    ASSERT_EQ(dst.joint_parents[0], 254u);
    ASSERT_EQ(dst.anim_clip_count, 1u);
    ASSERT_EQ(dst.anim_clips[0].channels[0].joint_index, 254u);
    ASSERT_FLOAT_EQ(dst.anim_clips[0].channels[0].values[0][0], 4.0f, 0.0f);
    free_scene_src(&dst);
    world_destroy(w2);

    const struct { u32 type; u32 offset; u32 value; } bad[] = {
        { BSCN_CHUNK_SKELETON, 0u, 256u },
        { BSCN_CHUNK_SKELETON, 4u, 255u },
        { BSCN_CHUNK_ANIMS, 16u, 255u },
    };
    for (u32 i = 0; i < 3u; i++) {
        ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
        ASSERT_TRUE(patch_chunk_bytes_at(path, bad[i].type, bad[i].offset, bad[i].value));
        World *rejected = world_create();
        ASSERT_NOT_NULL(rejected);
        Scene invalid; memset(&invalid, 0, sizeof(invalid));
        ASSERT_FALSE(scene_load_binary(rejected, &invalid, path));
        ASSERT_EQ(invalid.joint_count, 0u);
        ASSERT_EQ(invalid.anim_clip_count, 0u);
        free_scene_src(&invalid);
        world_destroy(rejected);
    }

    src.joint_count = 256u;
    ASSERT_TRUE(scene_save_binary(w, &src, path, &opts));
    ASSERT_EQ(file_chunk_count(path), 5u);
    w2 = world_create();
    ASSERT_NOT_NULL(w2);
    memset(&dst, 0, sizeof(dst));
    ASSERT_TRUE(scene_load_binary(w2, &dst, path));
    ASSERT_EQ(dst.joint_count, 0u);
    ASSERT_EQ(dst.anim_clip_count, 0u);
    free_scene_src(&dst);
    world_destroy(w2);
    free_scene_src(&src);
    world_destroy(w);
    remove(path);
}

TEST_MAIN_BEGIN()
    RUN_TEST(bscn_rig_accepts_255_joints_and_rejects_256);
    RUN_TEST(temp_long_names_use_distinct_fallbacks);
    RUN_TEST(bscn_magic_value);
    RUN_TEST(bscn_version);
    RUN_TEST(bscn_header_size);
    RUN_TEST(bscn_chunk_entry_size);
    RUN_TEST(load_binary_null_args);
    RUN_TEST(load_binary_nonexistent_file);
    RUN_TEST(load_binary_bad_magic);
    RUN_TEST(load_binary_bad_version);
    RUN_TEST(load_binary_truncated);
    RUN_TEST(load_binary_too_many_chunks);
    RUN_TEST(load_binary_rejects_chunk_overlapping_table);
    RUN_TEST(load_binary_rejects_component_instance_without_entity);
    RUN_TEST(load_binary_rejects_excessive_component_instances);
    RUN_TEST(load_binary_rejects_duplicate_component_type);
    RUN_TEST(load_binary_rejects_known_chunk_trailing_bytes);
    RUN_TEST(load_binary_rejects_duplicate_entity_component_type);
    RUN_TEST(load_binary_rejects_zero_entity_generation);
    RUN_TEST(load_binary_rejects_component_not_declared_by_entity);
    RUN_TEST(load_binary_rejects_declared_component_without_instance);
    RUN_TEST(load_binary_rejects_declared_component_without_type_record);
    RUN_TEST(load_binary_rejects_duplicate_component_instance_owner);
    RUN_TEST(load_binary_rejects_duplicate_unknown_component_instance_owner);
    RUN_TEST(load_binary_rejects_duplicate_unknown_component_type);
    RUN_TEST(load_binary_rejects_duplicate_components_chunk);
    RUN_TEST(load_binary_rejects_duplicate_scene_nodes_chunk);
    RUN_TEST(load_binary_rejects_unknown_node_flags);
    RUN_TEST(load_binary_rejects_duplicate_resources_chunk);
    RUN_TEST(load_binary_rejects_unknown_resource_flags);
    RUN_TEST(load_binary_rejects_overlapping_chunk_payloads);
    RUN_TEST(load_binary_rejects_excessive_component_type_count);
    RUN_TEST(save_binary_null_world);
    RUN_TEST(bytebuf_reserve_rejects_u32_wrap);
    RUN_TEST(prefab_block_rejects_u32_wrap);
    RUN_TEST(save_binary_null_path);
    RUN_TEST(save_binary_reports_close_failure);
    RUN_TEST(save_json_reports_close_failure);
    RUN_TEST(save_prefab_reports_close_failure);
    RUN_TEST(load_json_nonexistent);
    RUN_TEST(save_json_null_world);
    /* Edge cases */
    RUN_TEST(load_binary_empty_path);
    RUN_TEST(save_binary_empty_path);
    RUN_TEST(load_json_empty_path);
    RUN_TEST(load_json_rejects_zero_entity_generation);
    RUN_TEST(load_json_rejects_duplicate_component_type);
    RUN_TEST(load_json_rejects_duplicate_component_fields);
    RUN_TEST(load_json_rejects_component_data_before_size);
    RUN_TEST(load_json_rejects_incomplete_component_record);
    RUN_TEST(load_json_rejects_component_when_archetypes_are_exhausted);
    RUN_TEST(load_json_rejects_duplicate_entity_generation);
    RUN_TEST(load_json_rejects_duplicate_entity_components);
    RUN_TEST(load_json_rejects_duplicate_entities_key);
    RUN_TEST(load_json_rejects_duplicate_nodes_key);
    RUN_TEST(load_json_rejects_trailing_content);
    RUN_TEST(load_json_rejects_invalid_object_member_separators);
    RUN_TEST(load_json_rejects_trailing_nodes_array_comma);
    RUN_TEST(load_json_rejects_invalid_unknown_primitive);
    RUN_TEST(load_json_rejects_mismatched_unknown_compound_delimiters);
    RUN_TEST(load_json_rejects_invalid_unknown_compound_syntax);
    RUN_TEST(load_json_rejects_invalid_unknown_strings);
    RUN_TEST(save_json_empty_path);
    RUN_TEST(load_binary_zero_chunks);
    RUN_TEST(load_binary_rollback_orphans_on_bad_components);
    RUN_TEST(failed_load_keeps_previous_scene);
    RUN_TEST(resources_count_bounded_by_chunk_size);
    RUN_TEST(load_binary_rejects_nonfinite_scene_values);
    RUN_TEST(save_rejects_nonfinite_scene_values);
    RUN_TEST(save_rejects_nodes_above_load_limit);
    RUN_TEST(save_rejects_missing_scene_node_storage);
    RUN_TEST(save_binary_rejects_missing_resource_storage);
    RUN_TEST(load_binary_rejects_oversized_file);
    RUN_TEST(load_json_rejects_oversized_file);
    RUN_TEST(entities_comp_count_bounded);
    RUN_TEST(duplicate_entities_chunk_rejected);
    /* Round 8: resources + generation */
    RUN_TEST(resources_roundtrip_include);
    RUN_TEST(resources_roundtrip_refs_only);
    RUN_TEST(resources_material_extended_descriptor_roundtrip);
    RUN_TEST(resources_texture_source_path_roundtrip);
    RUN_TEST(load_binary_v1_resources_defaults);
    RUN_TEST(resources_parse_chunk_decodes_entries);
    RUN_TEST(resources_parse_chunk_empty_manifest);
    RUN_TEST(resources_parse_chunk_rejects_bad_input);
    RUN_TEST(resources_material_partial_texture_links);
    RUN_TEST(load_binary_v2_resources_defaults);
    RUN_TEST(rebuild_materials_from_manifest_roundtrip);
    RUN_TEST(rebuild_materials_refs_only_defaults);
    RUN_TEST(rebuild_materials_rejects_out_of_range_ref);
    RUN_TEST(mesh_data_roundtrip_fake_reader);
    RUN_TEST(mesh_data_omitted_without_reader);
    RUN_TEST(mesh_data_reader_failure_skips_mesh);
    RUN_TEST(mesh_data_rejects_corrupt_records);
    RUN_TEST(mesh_data_validates_with_null_scene);
    RUN_TEST(mesh_data_rejects_duplicate_chunk);
    RUN_TEST(skin_mesh_data_roundtrip_fake_reader);
    RUN_TEST(skin_mesh_data_omitted_without_reader);
    RUN_TEST(skin_mesh_data_reader_failure_skips_mesh);
    RUN_TEST(skin_mesh_data_rejects_corrupt_records);
    RUN_TEST(skin_mesh_data_validates_with_null_scene);
    RUN_TEST(skin_mesh_data_rejects_duplicate_chunk);
    RUN_TEST(skin_mesh_data_combined_with_static_seven_chunks);
    RUN_TEST(skeleton_anims_roundtrip);
    RUN_TEST(skeleton_omitted_without_rig);
    RUN_TEST(skeleton_only_without_anims);
    RUN_TEST(skeleton_rejects_corrupt);
    RUN_TEST(anims_rejects_corrupt);
    RUN_TEST(anims_rejected_without_skeleton_chunk);
    RUN_TEST(skeleton_anims_reject_duplicate_chunks);
    RUN_TEST(rig_writer_drops_chunks_loader_rejects);
    RUN_TEST(skeleton_anims_validate_with_null_scene);
    RUN_TEST(rig_combined_with_geometry_chunks);
    RUN_TEST(save_binary_rejects_more_than_256_distinct_material_textures);
    RUN_TEST(save_binary_rejects_files_above_load_limit);
    RUN_TEST(save_prefab_rejects_files_above_load_limit);
    RUN_TEST(save_json_rejects_files_above_load_limit);
    RUN_TEST(resources_guid_deterministic);
    RUN_TEST(generation_restore_roundtrip);
    RUN_TEST(generation_restore_roundtrip_json);
    RUN_TEST(generation_restore_never_revives_stale_handle);
    RUN_TEST(load_binary_memory_accepts_unaligned_buffer);
    RUN_TEST(scene_node_indices_roundtrip_json);
    RUN_TEST(empty_scene_replaces_nodes_roundtrip_json);
    RUN_TEST(instantiate_prefab_offsets_root_nodes_only);
    RUN_TEST(load_json_failure_preserves_old_graph);
    RUN_TEST(load_json_node_without_parent_is_root);
    RUN_TEST(load_json_rejects_duplicate_node_fields);
    RUN_TEST(load_json_rejects_unknown_node_flags);
    RUN_TEST(load_json_rejects_nonfinite_node_matrix);
    RUN_TEST(load_json_rejects_too_many_nodes);
    RUN_TEST(load_json_rejects_oversized_u32_literal);
TEST_MAIN_END()
