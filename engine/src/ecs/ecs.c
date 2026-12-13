#include <ecs/ecs.h>
#include <core/log.h>
#include <stdlib.h>
#include <string.h>
#include <ecs/ecs_internal.h>

#ifdef ECS_TESTING
static i32 clone_fail_after = -1;
void world_clone_test_fail_after(i32 allocation_index) { clone_fail_after = allocation_index; }
static bool clone_should_fail(void) {
    if (clone_fail_after < 0) return false;
    if (clone_fail_after == 0) { clone_fail_after = -1; return true; }
    clone_fail_after--;
    return false;
}
#else
static bool clone_should_fail(void) { return false; }
#endif

static bool archetype_pointer_index(const Archetype *base, u32 count,
                                    const Archetype *ptr, u32 *out_index) {
    uintptr_t begin = (uintptr_t)base;
    uintptr_t end = begin + (usize)count * sizeof(*base);
    uintptr_t value = (uintptr_t)ptr;
    if (!ptr || value < begin || value >= end ||
        ((value - begin) % sizeof(*base)) != 0u) return false;
    *out_index = (u32)((value - begin) / sizeof(*base));
    return true;
}

static void *clone_malloc(usize size) {
    return clone_should_fail() ? NULL : malloc(size);
}

static void *clone_calloc(usize count, usize size) {
    return clone_should_fail() ? NULL : calloc(count, size);
}

/* FNV1a hash of sorted component type IDs for archetype early-reject */
static u32 archetype_key_hash(const ComponentType *types, u32 count) {
    u32 h = 2166136261u;
    for (u32 i = 0; i < count; i++) {
        h ^= types[i];
        h *= 16777619u;
    }
    return h;
}

static Archetype *find_archetype(World *w, const ComponentType *types, u32 count) {
    u32 target_hash = archetype_key_hash(types, count);
    for (u32 i = 0; i < w->archetype_count; i++) {
        if (w->archetype_hash[i] != target_hash) continue;  /* fast early-reject */
        Archetype *a = &w->archetypes[i];
        if (a->key.count != count) continue;
        bool match = true;
        for (u32 j = 0; j < count; j++) {
            if (a->key.ids[j] != types[j]) { match = false; break; }
        }
        if (match) return a;
    }
    return NULL;
}

static i32 archetype_find_component(Archetype *a, ComponentType id) {
    for (u32 i = 0; i < a->key.count; i++) {
        if (a->key.ids[i] == id) return (i32)i;
    }
    return -1;
}

/* R102: Archetype edge cache — O(1) transition lookup for add/remove.
 * Each archetype stores a small array of (component_id → target_archetype*)
 * edges.  The first add/remove of a given component from a given archetype
 * pays the O(N) find_archetype cost; subsequent transitions with the same
 * component are O(E) where E is edges per archetype (typically ≤ component
 * type count, almost always single-digit). */

static Archetype *edge_lookup_add(Archetype *a, ComponentType id) {
    for (u32 i = 0; i < a->edges_add_count; i++) {
        if (a->edges_add[i].component == id) return a->edges_add[i].target;
    }
    return NULL;
}

static Archetype *edge_lookup_remove(Archetype *a, ComponentType id) {
    for (u32 i = 0; i < a->edges_remove_count; i++) {
        if (a->edges_remove[i].component == id) return a->edges_remove[i].target;
    }
    return NULL;
}

static void edge_cache_add(Archetype *a, ComponentType id, Archetype *target) {
    for (u32 i = 0; i < a->edges_add_count; i++) {
        if (a->edges_add[i].component == id) {
            a->edges_add[i].target = target;
            return;
        }
    }
    ArchetypeEdge *new_arr = realloc(a->edges_add,
                                     (a->edges_add_count + 1) * sizeof(ArchetypeEdge));
    if (!new_arr) return;
    a->edges_add = new_arr;
    a->edges_add[a->edges_add_count].component = id;
    a->edges_add[a->edges_add_count].target    = target;
    a->edges_add_count++;
}

static void edge_cache_remove(Archetype *a, ComponentType id, Archetype *target) {
    for (u32 i = 0; i < a->edges_remove_count; i++) {
        if (a->edges_remove[i].component == id) {
            a->edges_remove[i].target = target;
            return;
        }
    }
    ArchetypeEdge *new_arr = realloc(a->edges_remove,
                                     (a->edges_remove_count + 1) * sizeof(ArchetypeEdge));
    if (!new_arr) return;
    a->edges_remove = new_arr;
    a->edges_remove[a->edges_remove_count].component = id;
    a->edges_remove[a->edges_remove_count].target    = target;
    a->edges_remove_count++;
}

static Chunk *chunk_alloc(u32 chunk_size) {
    Chunk *c = calloc(1, chunk_size);
    if (!c) return NULL;
    c->next = NULL;
    c->count = 0;
    return c;
}

/* Derive a safe column alignment from a component's registered size.
 * world_register_component takes no alignment, but sizeof(T) is guaranteed to
 * be a multiple of alignof(T), so the largest power of two dividing the size
 * covers any type whose alignment is a power of two (all supported targets).
 * Cap at 16: chunks come from calloc (max_align_t) and the base offset is
 * 16-aligned, so a larger derived alignment could not be honored anyway. */
static u32 ecs_component_align(u32 size) {
    if (size == 0) return 1u;
    u32 a = size & (~size + 1u); /* lowest set bit = largest pow2 dividing size */
    return a > 16u ? 16u : a;
}

static Archetype *create_archetype(World *w, const ComponentType *types, u32 count) {
    if (w->archetype_count >= ECS_MAX_ARCHETYPES) {
        LOG_FATAL("ECS archetype limit reached");
        return NULL;
    }

    /* The layout is computed in u64 and rejected if any offset or the chunk
     * size would not fit in u32 (offsets, chunk_bytes and the per-row
     * arithmetic in the accessors are all u32). */
    u64 per_entity = sizeof(u32);
    for (u32 i = 0; i < count; i++) {
        per_entity += w->component_sizes[types[i]];
    }
    u64 capacity = (ECS_CHUNK_SIZE - 64) / per_entity;
    if (capacity == 0) capacity = 1;

    u32 idx = w->archetype_count;
    Archetype *a = &w->archetypes[idx];
    /* Single alloc: key.ids (ComponentType[]) + offsets (u32[]) */
    u32 *arch_buf = (u32 *)calloc((usize)count * 2u, sizeof(u32));
    if (!arch_buf) return NULL;
    u32 *offsets = arch_buf + count;

    u64 offset = sizeof(Chunk) + sizeof(u32) * capacity;
    offset = (offset + 15u) & ~(u64)15u;
    for (u32 i = 0; i < count; i++) {
        /* Each column must be aligned to its component's alignment: advancing
         * by size*capacity alone leaves e.g. an 8-byte column right behind a
         * 1-byte column misaligned (UB on strict-alignment targets). Round
         * every column offset up to the alignment derived from its size. */
        u32 align = ecs_component_align(w->component_sizes[types[i]]);
        offset = (offset + align - 1u) & ~(u64)(align - 1u);
        if (offset > UINT32_MAX) break;
        offsets[i] = (u32)offset;
        offset += (u64)w->component_sizes[types[i]] * capacity;
    }

    /* R416: size chunk for oversized components. A component larger than
     * ~ECS_CHUNK_SIZE clamps chunk_capacity to 1, so the entity array +
     * column layout can exceed ECS_CHUNK_SIZE; allocate the actual
     * required bytes instead of blindly calloc'ing ECS_CHUNK_SIZE. */
    u64 required = (offset + 15u) & ~(u64)15u;
    if (required > UINT32_MAX) {
        LOG_ERROR("ECS archetype chunk layout too large (%u components)", count);
        free(arch_buf);
        return NULL;
    }

    w->archetype_count++;
    a->key.ids = arch_buf;
    memcpy(a->key.ids, types, count * sizeof(ComponentType));
    a->key.count = count;
    a->chunks = NULL;
    a->chunk_tail = NULL;
    a->total_count = 0;
    a->edges_add = NULL;
    a->edges_add_count = 0;
    a->edges_remove = NULL;
    a->edges_remove_count = 0;
    w->archetype_hash[idx] = archetype_key_hash(types, count);
    a->chunk_capacity = (u32)capacity;
    a->offsets = offsets;
    a->entity_offset = sizeof(Chunk);
    a->chunk_bytes = required > ECS_CHUNK_SIZE ? (u32)required : ECS_CHUNK_SIZE;

    return a;
}

World *world_create(void) {
    World *w = calloc(1, sizeof(World));
    if (!w) return NULL;

    /* Single allocation for all per-entity arrays (saves 3 calloc calls).
     * Layout: [Entity entities | u32 archetype | u32 index | u32 free_stack] */
    usize ent_bytes  = (usize)ECS_MAX_ENTITIES * sizeof(Entity);
    usize arch_bytes = (usize)ECS_MAX_ENTITIES * sizeof(u32);
    usize idx_bytes  = (usize)ECS_MAX_ENTITIES * sizeof(u32);
    usize free_bytes = (usize)ECS_MAX_ENTITIES * sizeof(u32);
    u8 *block = (u8 *)calloc(1, ent_bytes + arch_bytes + idx_bytes + free_bytes);
    if (!block) { free(w); return NULL; }
    w->entities        = (Entity *)block;
    w->entity_archetype = (u32 *)(block + ent_bytes);
    w->entity_index     = (u32 *)(block + ent_bytes + arch_bytes);
    w->free_stack       = (u32 *)(block + ent_bytes + arch_bytes + idx_bytes);

    w->free_stack_top = 0;
    w->entity_count = 1;
    w->query_next_slot = 0;
    w->cache_version = 1;

    /* Initialize query cache to empty */
    for (u32 i = 0; i < ECS_QUERY_CACHE_SIZE; i++) {
        w->query_cache[i] = 0xFFFFFFFF;
    }

    w->archetypes[0].key.ids = NULL;
    w->archetypes[0].key.count = 0;
    w->archetypes[0].chunks = NULL;
    w->archetypes[0].chunk_tail = NULL;
    w->archetypes[0].offsets = NULL;
    w->archetypes[0].chunk_capacity = 128;
    w->archetypes[0].chunk_bytes = ECS_CHUNK_SIZE;
    w->archetypes[0].entity_offset = sizeof(Chunk);
    w->archetypes[0].total_count = 0;
    w->archetype_hash[0] = archetype_key_hash(NULL, 0);
    w->archetype_count = 1;

    return w;
}

static void world_release_contents(World *w) {
    for (u32 i = 0; i < w->archetype_count; i++) {
        Archetype *a = &w->archetypes[i];
        Chunk *c = a->chunks;
        a->chunks = NULL;
        while (c) {
            Chunk *next = c->next;
            c->next = NULL;
            free(c);
            c = next;
        }
        free(a->key.ids); /* single alloc: key.ids + offsets */
        a->key.ids = NULL;
        a->offsets = NULL;
        free(a->edges_add);
        a->edges_add = NULL;
        free(a->edges_remove);
        a->edges_remove = NULL;
    }
    for (u32 i = 0; i < 256; i++) {
        if (w->queries[i].match_cap > ECS_QUERY_INLINE_CAP) {
            free(w->queries[i].matching);
        }
        w->queries[i].matching = NULL;
    }
    /* Single free for all per-entity arrays (allocated as one block) */
    free(w->entities);
    w->entities = NULL;
}

void world_destroy(World *w) {
    if (!w) return;
    world_release_contents(w);
    free(w);
}


static bool clone_archetype(World *dst, const World *src, u32 index) {
    const Archetype *sa = &src->archetypes[index];
    Archetype *da = &dst->archetypes[index];
    memset(da, 0, sizeof(*da));
    da->key.count = sa->key.count;
    da->chunk_capacity = sa->chunk_capacity;
    da->chunk_bytes = sa->chunk_bytes;
    da->entity_offset = sa->entity_offset;
    da->total_count = sa->total_count;
    da->edges_add_count = sa->edges_add_count;
    da->edges_remove_count = sa->edges_remove_count;
    if ((sa->edges_add_count > 0u && !sa->edges_add) ||
        (sa->edges_remove_count > 0u && !sa->edges_remove)) return false;
    if (sa->key.count) {
        usize bytes = (usize)sa->key.count * sizeof(ComponentType) +
                      (usize)sa->key.count * sizeof(u32);
        da->key.ids = (ComponentType *)clone_malloc(bytes);
        if (!da->key.ids) return false;
        memcpy(da->key.ids, sa->key.ids, bytes);
        da->offsets = (u32 *)(da->key.ids + sa->key.count);
    }
    for (const Chunk *sc = sa->chunks; sc; sc = sc->next) {
        Chunk *dc = clone_should_fail() ? NULL : chunk_alloc(sa->chunk_bytes);
        if (!dc) return false;
        memcpy(dc, sc, sa->chunk_bytes);
        dc->next = NULL;
        if (!da->chunks) da->chunks = dc;
        else da->chunk_tail->next = dc;
        da->chunk_tail = dc;
    }
    da->edges_add = NULL;
    da->edges_remove = NULL;
    if (sa->edges_add_count) {
        da->edges_add = clone_malloc((usize)sa->edges_add_count * sizeof(*da->edges_add));
        if (!da->edges_add) return false;
        memcpy(da->edges_add, sa->edges_add,
               (usize)sa->edges_add_count * sizeof(*da->edges_add));
    }
    if (sa->edges_remove_count) {
        da->edges_remove = clone_malloc((usize)sa->edges_remove_count * sizeof(*da->edges_remove));
        if (!da->edges_remove) return false;
        memcpy(da->edges_remove, sa->edges_remove,
               (usize)sa->edges_remove_count * sizeof(*da->edges_remove));
    }
    return true;
}

World *world_clone_deep(const World *source) {
    if (!source) return NULL;
    World *clone = clone_calloc(1, sizeof(*clone));
    if (!clone) return NULL;
    atomic_init(&clone->query_next_slot,
                atomic_load_explicit(&source->query_next_slot, memory_order_relaxed));
    memcpy(clone->component_sizes, source->component_sizes, sizeof(clone->component_sizes));
    memcpy(clone->archetype_hash, source->archetype_hash, sizeof(clone->archetype_hash));
    memcpy(clone->entity_bitmap, source->entity_bitmap, sizeof(clone->entity_bitmap));
    memcpy(clone->query_cache, source->query_cache, sizeof(clone->query_cache));
    clone->archetype_count = 0;
    clone->query_count = source->query_count;
    clone->entity_count = source->entity_count;
    clone->free_stack_top = source->free_stack_top;
    clone->cache_version = source->cache_version;
    usize ent_bytes = (usize)ECS_MAX_ENTITIES * sizeof(Entity);
    usize array_bytes = (usize)ECS_MAX_ENTITIES * sizeof(u32);
    u8 *block = clone_calloc(1u, ent_bytes + array_bytes * 3u);
    if (!block) { world_destroy(clone); return NULL; }
    clone->entities = (Entity *)block;
    clone->entity_archetype = (u32 *)(block + ent_bytes);
    clone->entity_index = clone->entity_archetype + ECS_MAX_ENTITIES;
    clone->free_stack = clone->entity_index + ECS_MAX_ENTITIES;
    memcpy(clone->entities, source->entities, ent_bytes);
    memcpy(clone->entity_archetype, source->entity_archetype, array_bytes);
    memcpy(clone->entity_index, source->entity_index, array_bytes);
    memcpy(clone->free_stack, source->free_stack, array_bytes);
    for (u32 i = 0; i < source->archetype_count; ++i) {
        clone->archetype_count = i + 1u;
        if (!clone_archetype(clone, source, i)) {
            world_destroy(clone);
            return NULL;
        }
    }
    for (u32 i = 0; i < clone->archetype_count; ++i) {
        Archetype *a = &clone->archetypes[i];
        const Archetype *sa = &source->archetypes[i];
        for (u32 j = 0; j < a->edges_add_count; ++j) {
            if (!sa->edges_add[j].target) {
                a->edges_add[j].target = NULL;
                continue;
            }
            u32 target;
            if (!archetype_pointer_index(source->archetypes, source->archetype_count,
                                         sa->edges_add[j].target, &target)) {
                world_destroy(clone);
                return NULL;
            }
            a->edges_add[j].target = target < clone->archetype_count ?
                &clone->archetypes[target] : NULL;
        }
        for (u32 j = 0; j < a->edges_remove_count; ++j) {
            if (!sa->edges_remove[j].target) {
                a->edges_remove[j].target = NULL;
                continue;
            }
            u32 target;
            if (!archetype_pointer_index(source->archetypes, source->archetype_count,
                                         sa->edges_remove[j].target, &target)) {
                world_destroy(clone);
                return NULL;
            }
            a->edges_remove[j].target = target < clone->archetype_count ?
                &clone->archetypes[target] : NULL;
        }
    }
    for (u32 i = 0; i < 256u; ++i) {
        clone->queries[i] = source->queries[i];
        clone->queries[i].matching = NULL;
        Query *q = &clone->queries[i];
        if (source->queries[i].match_cap > ECS_QUERY_INLINE_CAP) {
            q->matching = clone_malloc((usize)q->match_cap * sizeof(*q->matching));
            if (!q->matching) { world_destroy(clone); return NULL; }
        } else {
            q->matching = q->_inline_matching;
        }
        if (q->match_count > q->match_cap ||
            (q->match_count > 0u && !source->queries[i].matching)) {
            world_destroy(clone);
            return NULL;
        }
        for (u32 j = 0; j < q->match_count; ++j) {
            u32 ai;
            if (!archetype_pointer_index(source->archetypes, source->archetype_count,
                                         source->queries[i].matching[j], &ai)) {
                world_destroy(clone);
                return NULL;
            }
            q->matching[j] = &clone->archetypes[ai];
        }
    }
    return clone;
}

bool world_replace_contents(World *destination, World *replacement) {
    if (!destination || !replacement || destination == replacement) return false;
    if (replacement->archetype_count == 0u ||
        replacement->archetype_count > ECS_MAX_ARCHETYPES ||
        replacement->entity_count > ECS_MAX_ENTITIES ||
        replacement->free_stack_top > ECS_MAX_ENTITIES ||
        !replacement->entities || !replacement->entity_archetype ||
        !replacement->entity_index || !replacement->free_stack) return false;
    for (u32 i = 0; i < replacement->archetype_count; ++i) {
        Archetype *a = &replacement->archetypes[i];
        if (a->edges_add_count > ECS_MAX_ARCHETYPES ||
            a->edges_remove_count > ECS_MAX_ARCHETYPES ||
            (a->edges_add_count > 0u && !a->edges_add) ||
            (a->edges_remove_count > 0u && !a->edges_remove)) return false;
        for (u32 j = 0; j < a->edges_add_count; ++j) {
            u32 ignored;
            if (a->edges_add[j].target &&
                !archetype_pointer_index(replacement->archetypes,
                                         replacement->archetype_count,
                                         a->edges_add[j].target, &ignored)) return false;
        }
        for (u32 j = 0; j < a->edges_remove_count; ++j) {
            u32 ignored;
            if (a->edges_remove[j].target &&
                !archetype_pointer_index(replacement->archetypes,
                                         replacement->archetype_count,
                                         a->edges_remove[j].target, &ignored)) return false;
        }
    }
    /* Query match remapping scratch: flat heap buffer sized by the actual
     * total match count instead of a fixed 256*ECS_MAX_ARCHETYPES stack frame
     * (1 MiB, which alone can exhaust a Windows thread stack). Validation and
     * allocation both complete before destination is touched, so failure here
     * leaves the old world state intact. */
    usize total_matches = 0u;
    for (u32 i = 0; i < 256u; ++i) {
        Query *q = &replacement->queries[i];
        if (q->match_count > ECS_MAX_ARCHETYPES ||
            q->match_count > q->match_cap ||
            (q->match_cap <= ECS_QUERY_INLINE_CAP &&
             q->matching != q->_inline_matching) ||
            (q->match_cap > ECS_QUERY_INLINE_CAP && !q->matching) ||
            (q->match_count > 0u && !q->matching)) return false;
        total_matches += q->match_count;
    }
    u32 *query_indices = NULL;
    if (total_matches != 0u) {
        query_indices = (u32 *)malloc(total_matches * sizeof(*query_indices));
        if (!query_indices) return false;
    }
    usize match_offset = 0u;
    for (u32 i = 0; i < 256u; ++i) {
        Query *q = &replacement->queries[i];
        for (u32 j = 0; j < q->match_count; ++j) {
            if (!archetype_pointer_index(replacement->archetypes,
                                         replacement->archetype_count,
                                         q->matching[j],
                                         &query_indices[match_offset + j])) {
                free(query_indices);
                return false;
            }
        }
        match_offset += q->match_count;
    }
    world_release_contents(destination);
    *destination = *replacement;
    for (u32 i = 0; i < destination->archetype_count; ++i) {
        Archetype *a = &destination->archetypes[i];
        for (u32 j = 0; j < a->edges_add_count; ++j) {
            if (a->edges_add[j].target) {
                u32 ai = 0u;
                (void)archetype_pointer_index(replacement->archetypes,
                                              replacement->archetype_count,
                                              a->edges_add[j].target, &ai);
                a->edges_add[j].target = destination->archetypes + ai;
            }
        }
        for (u32 j = 0; j < a->edges_remove_count; ++j) {
            if (a->edges_remove[j].target) {
                u32 ai = 0u;
                (void)archetype_pointer_index(replacement->archetypes,
                                              replacement->archetype_count,
                                              a->edges_remove[j].target, &ai);
                a->edges_remove[j].target = destination->archetypes + ai;
            }
        }
    }
    match_offset = 0u;
    for (u32 i = 0; i < 256u; ++i) {
        Query *q = &destination->queries[i];
        Archetype **old_matching = q->matching;
        u32 old_match_count = q->match_count;
        if (q->match_cap <= ECS_QUERY_INLINE_CAP) {
            memcpy(q->_inline_matching, old_matching,
                   (usize)old_match_count * sizeof(*old_matching));
            q->matching = q->_inline_matching;
        }
        for (u32 j = 0; j < old_match_count; ++j) {
            q->matching[j] = destination->archetypes + query_indices[match_offset + j];
        }
        match_offset += old_match_count;
    }
    free(query_indices);
    memset(replacement, 0, sizeof(*replacement));
    free(replacement);
    return true;
}

void world_register_component(World *w, ComponentType id, u32 size) {
    if (id >= ECS_MAX_COMPONENTS) return;
    /* R431: re-registering an id with a DIFFERENT size used to silently
     * overwrite component_sizes[id], invalidating the offsets/capacity baked
     * into existing archetype chunk layouts (heap corruption on next access).
     * Same-size re-registration is a harmless no-op; a size change is a bug —
     * refuse it and keep the original size. */
    if (size > ECS_MAX_COMPONENT_SIZE) {
        LOG_ERROR("ECS: component %u size %u exceeds ECS_MAX_COMPONENT_SIZE, ignoring",
                  (u32)id, size);
        return;
    }
    if (w->component_sizes[id] != 0 && w->component_sizes[id] != size) {
        LOG_ERROR("ECS: component %u already registered with size %u, "
                  "ignoring re-registration with size %u",
                  (u32)id, w->component_sizes[id], size);
        return;
    }
    /* An id added before registration already sits in archetypes laid out
     * for size 0; giving it a size now would make those columns overflow. */
    if (w->component_sizes[id] == 0 && size != 0) {
        for (u32 i = 0; i < w->archetype_count; i++) {
            if (archetype_find_component(&w->archetypes[i], id) >= 0) {
                LOG_ERROR("ECS: component %u was added before registration, "
                          "ignoring registration with size %u", (u32)id, size);
                return;
            }
        }
    }
    w->component_sizes[id] = size;
}

static bool entity_is_live(const World *w, Entity e) {
    if (e.index == 0 || e.generation == 0 || e.index >= w->entity_count) return false;
    if (!(w->entity_bitmap[e.index / 64] & ((u64)1 << (e.index % 64)))) return false;
    return w->entities[e.index].generation == e.generation;
}

/* R352: undo a partially committed create when empty-archetype chunk_alloc
 * fails. Without this, entity_bitmap marks the slot live with entity_index=0
 * → world_get_component aliases empty-archetype global slot 0. */
static void create_entity_rollback(World *w, u32 idx, bool from_free_stack) {
    w->entity_bitmap[idx / 64] &= ~((u64)1 << (idx % 64));
    w->entity_archetype[idx] = 0;
    w->entity_index[idx] = 0;
    if (from_free_stack) {
        if (w->free_stack_top < ECS_MAX_ENTITIES)
            w->free_stack[w->free_stack_top++] = idx;
    } else if (w->entity_count == idx + 1u) {
        w->entity_count--;
        w->entities[idx].index = 0;
        w->entities[idx].generation = 0;
    }
    w->cache_version++;
}

static bool place_in_empty_archetype(World *w, u32 idx) {
    w->entity_archetype[idx] = 0;
    w->entity_index[idx] = 0;

    /* Update entity bitmap */
    w->entity_bitmap[idx / 64] |= (u64)1 << (idx % 64);
    /* Invalidate query cache on structural change */
    w->cache_version++;

    Archetype *empty = &w->archetypes[0];
    if (!empty->chunks) {
        empty->chunks = chunk_alloc(empty->chunk_bytes);
        if (!empty->chunks) return false;
        empty->chunks->capacity = empty->chunk_capacity;
        empty->chunk_tail = empty->chunks;
    }
    Chunk *c = empty->chunk_tail;
    if (c->count >= c->capacity) {
        Chunk *nc = chunk_alloc(empty->chunk_bytes);
        if (!nc) return false;
        nc->capacity = empty->chunk_capacity;
        c->next = nc;
        empty->chunk_tail = nc;
        c = nc;
    }

    u32 ei = c->count++;
    u32 *entities = (u32 *)((u8 *)c + empty->entity_offset);
    entities[ei] = idx;
    w->entity_index[idx] = empty->total_count;
    empty->total_count++;
    return true;
}

Entity world_create_entity(World *w) {
    u32 idx;
    bool from_free_stack = false;
    if (w->free_stack_top > 0) {
        idx = w->free_stack[--w->free_stack_top];
        w->entities[idx].generation++;
        if (w->entities[idx].generation == 0) w->entities[idx].generation = 1;
        from_free_stack = true;
    } else {
        if (w->entity_count >= ECS_MAX_ENTITIES) {
            LOG_FATAL("ECS entity limit reached");
            return ENTITY_NULL;
        }
        idx = w->entity_count++;
        w->entities[idx].index = idx;
        w->entities[idx].generation = 1;
    }

    if (!place_in_empty_archetype(w, idx)) {
        create_entity_rollback(w, idx, from_free_stack);
        return ENTITY_NULL;
    }
    return w->entities[idx];
}

Entity world_create_entity_at(World *w, Entity wanted) {
    if (!w || wanted.index == 0 || wanted.generation == 0 ||
        wanted.index >= ECS_MAX_ENTITIES) return ENTITY_NULL;
    u32 idx = wanted.index;
    if (w->entity_bitmap[idx / 64] & ((u64)1 << (idx % 64))) return ENTITY_NULL;

    u32 old_count = w->entity_count;
    if (idx >= old_count &&
        (usize)w->free_stack_top + (idx - old_count) > ECS_MAX_ENTITIES) return ENTITY_NULL;
    u32 old_cache_version = w->cache_version;
    Entity old_slot = w->entities[idx];
    u32 old_archetype = w->entity_archetype[idx];
    u32 old_index = w->entity_index[idx];
    u32 free_pos = 0;
    bool removed_from_free_stack = false;
    if (idx < old_count) {
        while (free_pos < w->free_stack_top && w->free_stack[free_pos] != idx) free_pos++;
        if (free_pos < w->free_stack_top) {
            memmove(&w->free_stack[free_pos], &w->free_stack[free_pos + 1],
                    (usize)(w->free_stack_top - free_pos - 1) * sizeof(*w->free_stack));
            w->free_stack_top--;
            removed_from_free_stack = true;
        }
    } else {
        for (u32 i = old_count; i < idx; i++) {
            w->entities[i].index = i;
            w->entities[i].generation = 0;
            w->free_stack[w->free_stack_top++] = i;
        }
        w->entity_count = idx + 1;
    }
    w->entities[idx].index = idx;
    w->entities[idx].generation = wanted.generation;

    if (!place_in_empty_archetype(w, idx)) {
        w->entity_bitmap[idx / 64] &= ~((u64)1 << (idx % 64));
        w->entity_archetype[idx] = old_archetype;
        w->entity_index[idx] = old_index;
        w->entities[idx] = old_slot;
        if (removed_from_free_stack) {
            memmove(&w->free_stack[free_pos + 1], &w->free_stack[free_pos],
                    (usize)(w->free_stack_top - free_pos) * sizeof(*w->free_stack));
            w->free_stack[free_pos] = idx;
            w->free_stack_top++;
        } else if (idx >= old_count) {
            for (u32 i = old_count; i < idx; i++) {
                w->entities[i].index = 0;
                w->entities[i].generation = 0;
            }
            w->free_stack_top -= idx - old_count;
            w->entity_count = old_count;
        }
        w->cache_version = old_cache_version;
        return ENTITY_NULL;
    }
    return w->entities[idx];
}

/* R286 (CORRECTNESS): archetype-global swap-remove.
 *
 * Removes the entity occupying dense global slot `global_slot` by moving the
 * archetype's LAST entity (global slot total_count-1) into the freed slot and
 * decrementing the chunk that actually held that last entity. This preserves
 * the packing invariant "every chunk before the last occupied one is full", so
 * entity_index (a dense global slot) keeps resolving correctly through the
 * count-walk used by world_get_component / the migration paths.
 *
 * The previous per-site logic swapped the removed entity with the last row of
 * *its own* chunk and decremented THAT chunk. When an archetype spans more than
 * one chunk and the removed entity is not the global-last, this left a non-tail
 * chunk under-full: the global-slot walk (which subtracts each chunk's current
 * count) then mis-addressed every entity living in later chunks, silently
 * corrupting their component lookups (world_get_component could even return the
 * wrong row or NULL). */
static void archetype_swap_remove(World *w, Archetype *a, u32 global_slot) {
    if (a->total_count == 0) return;
    u32 last_slot = a->total_count - 1;

    /* Locate the removed slot's (chunk, local row). */
    Chunk *rc = a->chunks; u32 roff = 0;
    while (rc && global_slot >= roff + rc->count) { roff += rc->count; rc = rc->next; }
    if (!rc) return;
    u32 rlocal = global_slot - roff;

    /* Locate the archetype-global last entity's (chunk, local row). Walking by
     * total_count-1 is robust even if the tail chunk was previously emptied. */
    Chunk *lc = a->chunks; u32 loff = 0;
    while (lc && last_slot >= loff + lc->count) { loff += lc->count; lc = lc->next; }
    if (!lc) return;
    u32 llocal = last_slot - loff;

    if (rc != lc || rlocal != llocal) {
        for (u32 ci = 0; ci < a->key.count; ci++) {
            u8 *rcol = (u8 *)rc + a->offsets[ci];
            u8 *lcol = (u8 *)lc + a->offsets[ci];
            u32 sz = w->component_sizes[a->key.ids[ci]];
            memcpy(rcol + (usize)rlocal * sz, lcol + (usize)llocal * sz, sz);
        }
        u32 *rents = (u32 *)((u8 *)rc + a->entity_offset);
        u32 *lents = (u32 *)((u8 *)lc + a->entity_offset);
        rents[rlocal] = lents[llocal];
        w->entity_index[rents[rlocal]] = global_slot;
    }
    lc->count--;
    a->total_count--;
}

void world_destroy_entity(World *w, Entity e) {
    /* R345: index 0 is ENTITY_NULL sentinel (world_create reserves it). Same
     * aliasing hole as R260/R344 — generation 0 matches calloc'd entities[0]
     * and free gap slots, and a destroyed slot keeps a matching generation
     * until reuse, so only live handles are accepted. */
    if (!entity_is_live(w, e)) return;

    u32 arch_idx = w->entity_archetype[e.index];
    Archetype *a = &w->archetypes[arch_idx];

    /* R286: archetype-global swap-remove (see archetype_swap_remove). Using the
     * removed entity's dense global slot keeps entity_index consistent even when
     * the archetype spans multiple chunks. */
    archetype_swap_remove(w, a, w->entity_index[e.index]);

    w->free_stack[w->free_stack_top++] = e.index;
    w->entities[e.index].generation++;
    /* Clear entity bitmap */
    w->entity_bitmap[e.index / 64] &= ~((u64)1 << (e.index % 64));
    /* Invalidate query cache on structural change */
    w->cache_version++;
}

static void *archetype_alloc_slot(World *w, Archetype *a, u32 *out_global_index) {
    (void)w;
    if (!a->chunks) {
        a->chunks = chunk_alloc(a->chunk_bytes);
        if (!a->chunks) return NULL;
        a->chunks->capacity = a->chunk_capacity;
        a->chunk_tail = a->chunks;
    }
    Chunk *c = a->chunk_tail;
    if (c->count >= c->capacity) {
        Chunk *nc = chunk_alloc(a->chunk_bytes);
        if (!nc) return NULL;
        nc->capacity = a->chunk_capacity;
        c->next = nc;
        a->chunk_tail = nc;
        c = nc;
    }
    *out_global_index = a->total_count;
    c->count++;
    a->total_count++;
    return c;
}

void *world_add_component(World *w, Entity e, ComponentType id) {
    /* R345: reject ENTITY_NULL and non-live handles (see world_destroy_entity). */
    if (id >= ECS_MAX_COMPONENTS || !entity_is_live(w, e)) return NULL;

    u32 arch_idx = w->entity_archetype[e.index];
    Archetype *old = &w->archetypes[arch_idx];

    i32 existing = archetype_find_component(old, id);
    if (existing >= 0) {
        u32 global_ei = w->entity_index[e.index];
        Chunk *c = old->chunks;
        u32 coffset = 0;
        while (c) {
            if (coffset + c->count > global_ei) {
                u32 local = global_ei - coffset;
                return (u8 *)c + old->offsets[existing] + w->component_sizes[id] * local;
            }
            coffset += c->count;
            c = c->next;
        }
        return NULL;
    }

    /* R102: Edge cache — try O(1) lookup before O(N) find_archetype */
    Archetype *dest = edge_lookup_add(old, id);
    if (!dest) {
        u32 new_count = old->key.count + 1;
        /* Stack buffer to avoid heap alloc for typical component counts (<16) */
        ComponentType stack_types[16];
        ComponentType *new_types = (new_count <= 16) ? stack_types
            : (ComponentType *)calloc(new_count, sizeof(ComponentType));
        if (!new_types) return NULL;
        if (old->key.count > 0 && old->key.ids) {
            memcpy(new_types, old->key.ids, old->key.count * sizeof(ComponentType));
        }
        new_types[old->key.count] = id;
        for (u32 i = old->key.count; i > 0 && new_types[i] < new_types[i-1]; i--) {
            ComponentType tmp = new_types[i];
            new_types[i] = new_types[i-1];
            new_types[i-1] = tmp;
        }

        dest = find_archetype(w, new_types, new_count);
        if (!dest) {
            dest = create_archetype(w, new_types, new_count);
        }
        if (new_types != stack_types) free(new_types);
        /* R345-B: create_archetype can fail (cap/OOM); remove path already guards. */
        if (!dest) return NULL;

        edge_cache_add(old, id, dest);
    }

    u32 old_slot = w->entity_index[e.index];
    Chunk *old_chunk = old->chunks;
    u32 chunk_offset = 0;
    while (old_chunk) {
        if (chunk_offset + old_chunk->count > old_slot) break;
        chunk_offset += old_chunk->count;
        old_chunk = old_chunk->next;
    }

    u32 local_old = old_slot - chunk_offset;

    if (!old_chunk) return NULL;

    /* 使用紧凑排列的临时缓冲区，避免使用 chunk 偏移量造成栈溢出。
       chunk 内偏移量包含 chunk 头部、entity 索引数组以及前面所有列
       的容量，可能远超 4096 字节，无法直接作为临时缓冲区的写入位置。 */
    u32 total_size = 0;
    for (u32 ci = 0; ci < old->key.count; ci++) {
        total_size += w->component_sizes[old->key.ids[ci]];
    }

    u8 stack_buf[4096];
    u8 *old_data = stack_buf;
    if (total_size > sizeof(stack_buf)) {
        old_data = (u8 *)malloc(total_size);
        if (!old_data) return NULL;
    }

    u32 compact_offset = 0;
    for (u32 ci = 0; ci < old->key.count; ci++) {
        u8 *col = (u8 *)old_chunk + old->offsets[ci];
        u32 sz = w->component_sizes[old->key.ids[ci]];
        memcpy(old_data + compact_offset, col + local_old * sz, sz);
        compact_offset += sz;
    }

    u32 new_global_slot;
    Chunk *new_chunk = archetype_alloc_slot(w, dest, &new_global_slot);
    if (!new_chunk) { if (old_data != stack_buf) free(old_data); return NULL; }
    u32 local_new = new_chunk->count - 1;
    u32 *entities = (u32 *)((u8 *)new_chunk + dest->entity_offset);
    entities[local_new] = e.index;

    compact_offset = 0;
    for (u32 ci = 0; ci < old->key.count; ci++) {
        u32 sz = w->component_sizes[old->key.ids[ci]];
        i32 di = archetype_find_component(dest, old->key.ids[ci]);
        if (di >= 0) {
            u8 *dst = (u8 *)new_chunk + dest->offsets[di];
            memcpy(dst + local_new * sz, old_data + compact_offset, sz);
        }
        compact_offset += sz;
    }

    if (old_data != stack_buf) {
        free(old_data);
    }

    /* R286: remove the migrated entity from the old archetype via an
     * archetype-global swap-remove (old_slot is its dense global slot in `old`).
     * The intersection component data was already copied to `dest` above, so
     * overwriting old's row here is safe. */
    archetype_swap_remove(w, old, old_slot);

    w->entity_archetype[e.index] = (u32)(dest - w->archetypes);
    w->entity_index[e.index] = new_global_slot;
    /* Invalidate query cache - archetype membership changed */
    w->cache_version++;

    i32 new_comp_idx = archetype_find_component(dest, id);
    if (new_comp_idx < 0) return NULL;
    u32 sz = w->component_sizes[id];
    /* The added component is zero-initialized: chunk rows are recycled
     * (swap-remove leaves the old bytes behind), so without this a new
     * component would start with a destroyed entity's data. */
    u8 *added = (u8 *)new_chunk + dest->offsets[new_comp_idx] + local_new * sz;
    memset(added, 0, sz);
    return added;
}

void *world_get_component(World *w, Entity e, ComponentType id) {
    /* R345: reject ENTITY_NULL and non-live handles (see world_destroy_entity). */
    if (id >= ECS_MAX_COMPONENTS || !entity_is_live(w, e)) return NULL;

    u32 arch_idx = w->entity_archetype[e.index];
    Archetype *a = &w->archetypes[arch_idx];
    i32 ci = archetype_find_component(a, id);
    if (ci < 0) return NULL;

    u32 ei = w->entity_index[e.index];
    Chunk *c = a->chunks;
    while (c) {
        if (ei < c->count) {
            return (u8 *)c + a->offsets[ci] + w->component_sizes[id] * ei;
        }
        ei -= c->count;
        c = c->next;
    }
    return NULL;
}

void world_remove_component(World *w, Entity e, ComponentType id) {
    /* R345: reject ENTITY_NULL and non-live handles (see world_destroy_entity). */
    if (id >= ECS_MAX_COMPONENTS || !entity_is_live(w, e)) return;

    u32 arch_idx = w->entity_archetype[e.index];
    Archetype *old = &w->archetypes[arch_idx];

    i32 removed = archetype_find_component(old, id);
    if (removed < 0) return;

    /* R102: Edge cache — try O(1) lookup before O(N) find_archetype */
    Archetype *dest = edge_lookup_remove(old, id);
    if (!dest) {
        u32 new_count = old->key.count - 1;
        if (new_count == 0) {
            dest = &w->archetypes[0];
        } else {
            /* Stack buffer to avoid heap alloc for typical component counts (<16) */
            ComponentType stack_types[16];
            ComponentType *new_types = (new_count <= 16) ? stack_types
                : (ComponentType *)calloc(new_count, sizeof(ComponentType));
            if (!new_types) return;
            u32 j = 0;
            for (u32 i = 0; i < old->key.count; i++) {
                if ((i32)i == removed) continue;
                new_types[j++] = old->key.ids[i];
            }
            dest = find_archetype(w, new_types, new_count);
            if (!dest) {
                dest = create_archetype(w, new_types, new_count);
                /* archetypes 数组是固定大小的内联存储，create_archetype 不会使旧
                   指针失效，但保险起见重新解算 old 指针。 */
                old = &w->archetypes[arch_idx];
            }
            if (new_types != stack_types) free(new_types);
            if (!dest) return;
        }
        edge_cache_remove(old, id, dest);
    }

    u32 old_slot = w->entity_index[e.index];
    Chunk *old_chunk = old->chunks;
    u32 chunk_offset = 0;
    while (old_chunk) {
        if (chunk_offset + old_chunk->count > old_slot) break;
        chunk_offset += old_chunk->count;
        old_chunk = old_chunk->next;
    }
    if (!old_chunk) return;

    u32 local_old = old_slot - chunk_offset;

    /* 使用紧凑排列的临时缓冲区，仅保存除被移除组件外的列数据，
       与 world_add_component 对应的镜像处理。 */
    u32 total_size = 0;
    for (u32 ci = 0; ci < old->key.count; ci++) {
        if ((i32)ci == removed) continue;
        total_size += w->component_sizes[old->key.ids[ci]];
    }

    u8 stack_buf[4096];
    u8 *old_data = stack_buf;
    if (total_size > sizeof(stack_buf)) {
        old_data = (u8 *)malloc(total_size);
        if (!old_data) return;
    }

    u32 compact_offset = 0;
    for (u32 ci = 0; ci < old->key.count; ci++) {
        if ((i32)ci == removed) continue;
        u8 *col = (u8 *)old_chunk + old->offsets[ci];
        u32 sz = w->component_sizes[old->key.ids[ci]];
        memcpy(old_data + compact_offset, col + local_old * sz, sz);
        compact_offset += sz;
    }

    u32 new_global_slot;
    Chunk *new_chunk = archetype_alloc_slot(w, dest, &new_global_slot);
    if (!new_chunk) { if (old_data != stack_buf) free(old_data); return; }
    u32 local_new = new_chunk->count - 1;
    u32 *entities = (u32 *)((u8 *)new_chunk + dest->entity_offset);
    entities[local_new] = e.index;

    compact_offset = 0;
    for (u32 ci = 0; ci < old->key.count; ci++) {
        if ((i32)ci == removed) continue;
        u32 sz = w->component_sizes[old->key.ids[ci]];
        i32 di = archetype_find_component(dest, old->key.ids[ci]);
        if (di >= 0) {
            u8 *dst = (u8 *)new_chunk + dest->offsets[di];
            memcpy(dst + local_new * sz, old_data + compact_offset, sz);
        }
        compact_offset += sz;
    }

    if (old_data != stack_buf) {
        free(old_data);
    }

    /* R286: archetype-global swap-remove of the migrated entity from `old`
     * (old_slot is its dense global slot). The kept-component data was already
     * copied to `dest` above; a chunk-local swap here corrupted addressing when
     * `old` spanned multiple chunks. */
    archetype_swap_remove(w, old, old_slot);

    w->entity_archetype[e.index] = (u32)(dest - w->archetypes);
    w->entity_index[e.index] = new_global_slot;
    /* Invalidate query cache - archetype membership changed */
    w->cache_version++;
}

void *chunk_get_component(Chunk *c, u32 index, u32 component_offset, u32 component_size) {
    return (u8 *)c + component_offset + index * component_size;
}

Entity chunk_get_entity(Chunk *c, u32 index, u32 entity_offset) {
    u32 *entities = (u32 *)((u8 *)c + entity_offset);
    /* R416: generation is filled with 0 — the signature has no World access,
     * so the real generation cannot be looked up. The returned handle is
     * NOT validity-checked (entity_valid fails on it); use the raw index
     * only, or resolve the generation via the World if you need a handle. */
    Entity e = {entities[index], 0};
    return e;
}

/* Build component bitmask for a given archetype (covers component IDs 0-63) */
static u64 archetype_component_mask(Archetype *a) {
    u64 mask = 0;
    for (u32 i = 0; i < a->key.count; i++) {
        if (a->key.ids[i] < 64) {
            mask |= (u64)1 << a->key.ids[i];
        }
    }
    return mask;
}

/* Contract: queries live in a fixed 256-slot ring (w->queries) handed out
 * round-robin, so at most 256 world_query results may be outstanding at once —
 * the 257th world_query silently recycles the oldest slot (frees its heap
 * matching buffer). Call query_done when finished; note query_done is ONLY for
 * world_query results — never call it on a world_query_cached result (see
 * below), which must stay valid until the cache entry is invalidated. */
Query *world_query(World *w, const ComponentType *types, u32 count) {
    /* Atomic slot claim: concurrent world_query calls (nested dispatch from
     * parallel workers) each get a distinct slot; slot-local state below is
     * then only ever touched by the claiming thread. */
    u32 slot = atomic_fetch_add_explicit(&w->query_next_slot, 1u,
                                         memory_order_relaxed) % 256;
    Query *q = &w->queries[slot];
    /* Free heap-allocated matching (from previous use with >64 results) */
    if (q->match_cap > ECS_QUERY_INLINE_CAP) { free(q->matching); }
    q->match_count = 0;
    q->match_cap = ECS_QUERY_INLINE_CAP;
    q->matching = q->_inline_matching;
    q->exclude_mask = 0;
    q->optional_mask = 0;
    q->cached = false;

    for (u32 i = 0; i < w->archetype_count; i++) {
        Archetype *a = &w->archetypes[i];
        bool match = true;
        for (u32 j = 0; j < count; j++) {
            if (archetype_find_component(a, types[j]) < 0) {
                match = false;
                break;
            }
        }
        if (match && a->total_count > 0) {
            if (q->match_count >= q->match_cap) {
                u32 new_cap = q->match_cap * 2;
                Archetype **new_buf;
                if (q->match_cap <= ECS_QUERY_INLINE_CAP) {
                    /* Transition from inline to heap */
                    new_buf = (Archetype **)malloc(new_cap * sizeof(Archetype *));
                    if (!new_buf) break;
                    memcpy(new_buf, q->matching, q->match_count * sizeof(Archetype *));
                } else {
                    new_buf = (Archetype **)realloc(q->matching, new_cap * sizeof(Archetype *));
                    if (!new_buf) break;
                }
                q->matching = new_buf;
                q->match_cap = new_cap;
            }
            q->matching[q->match_count++] = a;
        }
    }
    return q;
}

bool query_next(QueryIter *it) {
    if (!it->query) return false;

    /* R261 (CORRECTNESS): on return, it->index must be the CURRENT row to read
     * (0-based), matching the documented pattern
     *   while (query_next(&it)) { T *c = chunk_get_component(it.chunk, it.index, ...); }
     * (see PureC_Engine_DeepDive.md ECS_GET). The previous code pre-incremented
     * it->index before `return true`, so callers read rows 1..count instead of
     * 0..count-1 — skipping each chunk's first entity and reading one past the end
     * on the final iteration (OOB). Iteration COUNT was already correct, so the
     * counting-only tests never caught it. Here it->index is a sentinel
     * ((u32)-1) between rows and is advanced *before* the bounds check, so a
     * successful return leaves it->index pointing at the valid current row. */
    while (it->arch_index < it->query->match_count) {
        if (!it->chunk) {
            it->arch_index++;
            if (it->arch_index >= it->query->match_count) return false;
            it->chunk = it->query->matching[it->arch_index]->chunks;
            it->index = (u32)-1;
            continue;
        }
        it->index++;
        if (it->index < it->chunk->count) {
            return true;
        }
        /* current chunk exhausted; move to the next (index resets on entry) */
        it->chunk = it->chunk->next;
        it->index = (u32)-1;
    }
    return false;
}

/* Releases a world_query result (frees any heap matching buffer and resets the
 * slot). Do NOT call on a world_query_cached result: cached queries are
 * recycled by cache invalidation (cache_version), and resetting the slot here
 * would leave the cache pointing at an emptied query. */
void query_done(Query *q) {
    if (q) {
        if (q->match_cap > ECS_QUERY_INLINE_CAP) {
            free(q->matching);
        }
        q->matching = q->_inline_matching;
        q->match_count = 0;
        q->match_cap = ECS_QUERY_INLINE_CAP;
    }
}

QueryIter query_begin(Query *q) {
    QueryIter it = {0};
    it.query = q;
    it.arch_index = 0;
    it.chunk = (q && q->match_count > 0) ? q->matching[0]->chunks : NULL;
    /* R261: sentinel so the first query_next advances to row 0 (see query_next). */
    it.index = (u32)-1;
    return it;
}

/* ---- Query Cache ---- */

static u32 query_signature_hash(const ComponentType *types, u32 count) {
    /* FNV-1a hash of component type IDs */
    u32 hash = 2166136261u;
    for (u32 i = 0; i < count; i++) {
        hash ^= types[i];
        hash *= 16777619u;
    }
    return hash;
}

/* Query component IDs are registry indices, so an exact 128-bit inclusion
 * mask is a compact, O(count) cache key. Values outside that fixed registry
 * are left uncached: they cannot match a valid archetype and need no slot. */
static bool query_type_mask(const ComponentType *types, u32 count,
                            u64 *out_lo, u64 *out_hi) {
    u64 lo = 0u, hi = 0u;
    for (u32 i = 0u; i < count; i++) {
        ComponentType id = types[i];
        if (id >= ECS_MAX_COMPONENTS) return false;
        if (id < 64u) lo |= (u64)1u << id;
        else          hi |= (u64)1u << (id - 64u);
    }
    *out_lo = lo;
    *out_hi = hi;
    return true;
}

/* Cached variant of world_query: the result occupies one of the same 256 ring
 * slots but is owned by the cache. Contract: NEVER call query_done on it — the
 * cached match list stays valid until a structural change bumps cache_version,
 * and query_done would free/reset state the cache still references. The ring
 * contract still applies: >256 interleaved live queries can recycle the slot. */
Query *world_query_cached(World *w, const ComponentType *types, u32 count) {
    if (!w || !types || count == 0) return NULL;

    u32 sig = query_signature_hash(types, count);
    u64 type_mask_lo, type_mask_hi;
    if (!query_type_mask(types, count, &type_mask_lo, &type_mask_hi))
        return world_query(w, types, count);
    u32 cache_slot = sig % ECS_QUERY_CACHE_SIZE;

    /* Check cache */
    u32 slot_idx = w->query_cache[cache_slot];
    if (slot_idx != 0xFFFFFFFF) {
        Query *q = &w->queries[slot_idx];
        /* A signature narrows the lookup but is not unique. Verify the exact
         * component set before reusing a cached match list. */
        if (q->cache_signature == sig && q->cached &&
            q->cache_version == w->cache_version &&
            q->cache_type_mask_lo == type_mask_lo &&
            q->cache_type_mask_hi == type_mask_hi) {
            return q; /* Cache hit */
        }
        /* Stale or collision - invalidate this cache entry */
        w->query_cache[cache_slot] = 0xFFFFFFFF;
    }

    /* Cache miss - perform full query */
    Query *q = world_query(w, types, count);
    q->cache_signature = sig;
    q->cache_version = w->cache_version;
    q->cache_type_mask_lo = type_mask_lo;
    q->cache_type_mask_hi = type_mask_hi;
    q->cached = true;

    /* Store in cache */
    u32 q_slot = (u32)(q - w->queries);
    w->query_cache[cache_slot] = q_slot;

    return q;
}

bool world_entity_exists(World *w, Entity e) {
    return w && entity_is_live(w, e);
}

void world_query_invalidate(World *w) {
    if (!w) return;
    w->cache_version++;
    /* Clear all cache entries */
    for (u32 i = 0; i < ECS_QUERY_CACHE_SIZE; i++) {
        w->query_cache[i] = 0xFFFFFFFF;
    }
}

/* ---- Exclude / Optional query helpers ---- */

void ecs_query_exclude(Query *q, ComponentType comp_id) {
    if (!q || comp_id >= 64) return;
    q->exclude_mask |= (u64)1 << comp_id;
}

void ecs_query_optional(Query *q, ComponentType comp_id) {
    if (!q || comp_id >= 64) return;
    q->optional_mask |= (u64)1 << comp_id;
}

void ecs_query_refresh(World *w, Query *q, const ComponentType *types, u32 count) {
    if (!w || !q) return;

    /* Save exclude/optional masks before resetting via world_query internals */
    u64 saved_exclude  = q->exclude_mask;
    u64 saved_optional = q->optional_mask;

    /* Free old heap buffer if present */
    if (q->match_cap > ECS_QUERY_INLINE_CAP) { free(q->matching); }
    q->match_count = 0;
    q->match_cap   = ECS_QUERY_INLINE_CAP;
    q->matching    = q->_inline_matching;
    q->exclude_mask  = saved_exclude;
    q->optional_mask = saved_optional;
    q->cached = false;

    for (u32 i = 0; i < w->archetype_count; i++) {
        Archetype *a = &w->archetypes[i];

        /* Must contain all required (non-optional) components */
        bool match = true;
        for (u32 j = 0; j < count; j++) {
            ComponentType cid = types[j];
            bool is_optional = (cid < 64) && (saved_optional & ((u64)1 << cid));
            if (!is_optional && archetype_find_component(a, cid) < 0) {
                match = false;
                break;
            }
        }
        if (!match) continue;

        /* Exclude: reject archetype if it has any excluded component */
        if (saved_exclude) {
            u64 arch_mask = archetype_component_mask(a);
            if (arch_mask & saved_exclude) continue;
        }

        if (a->total_count == 0) continue;

        if (q->match_count >= q->match_cap) {
            u32 new_cap = q->match_cap * 2;
            Archetype **new_buf;
            if (q->match_cap <= ECS_QUERY_INLINE_CAP) {
                new_buf = (Archetype **)malloc(new_cap * sizeof(Archetype *));
                if (!new_buf) break;
                memcpy(new_buf, q->matching, q->match_count * sizeof(Archetype *));
            } else {
                new_buf = (Archetype **)realloc(q->matching, new_cap * sizeof(Archetype *));
                if (!new_buf) break;
            }
            q->matching = new_buf;
            q->match_cap = new_cap;
        }
        q->matching[q->match_count++] = a;
    }
}
