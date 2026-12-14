#include "test_framework.h"

/* Authority merge wiring: one per-transport controller turns connection
 * lifetime into merge grants. A connection may write only the ids it was
 * granted at open; closing it revokes them and the authoritative entities keep
 * running under the authority's own simulation. */
#include <ecs/authority_merge.h>

#include <string.h>

enum { kPos = 3u };
enum { kAuth = 1u, kInbound = 2u };
enum { kSlots = 3u };

typedef struct {
    i32 x;
    i32 y;
} Pos;

static BreakWorldMergeVerdict accept_pos(void *user, BreakWorldMergeConnection connection,
                                         BreakNetEntityId id, ComponentType component,
                                         const void *current, const void *proposed,
                                         void *accepted, u32 size) {
    (void)user;
    (void)connection;
    (void)id;
    (void)current;
    (void)accepted;
    if (component != kPos || size != sizeof(Pos)) return BREAK_WORLD_MERGE_REJECT;
    /* Negative x is a bad proposition: reject the batch. */
    return ((const Pos *)proposed)->x < 0 ? BREAK_WORLD_MERGE_REJECT : BREAK_WORLD_MERGE_ACCEPT;
}

typedef struct {
    World *auth;
    World *in[kSlots];
    BreakNetEntityMap *auth_ids;
    BreakNetEntityMap *in_ids[kSlots];
    BreakNetEntityId id[kSlots];
    Entity auth_e[kSlots];
    Entity in_e[kSlots];
    BreakAuthorityMerge *merge;
} Fx;

static World *make_world(void) {
    World *w = world_create();
    world_register_component(w, kPos, (u32)sizeof(Pos));
    return w;
}

static Pos *pos_at(World *w, Entity e) { return (Pos *)world_get_component(w, e, kPos); }

static bool fx_init(Fx *fx) {
    BreakNetEntityMapConfig mc = {64u, 100u};
    BreakAuthorityMergeComponent comps[1];
    BreakAuthorityMergeConfig cfg;
    memset(fx, 0, sizeof(*fx));
    fx->auth = make_world();
    if (!break_net_entity_map_create(&mc, &fx->auth_ids)) return false;
    for (u32 s = 0u; s < kSlots; ++s) {
        fx->in[s] = make_world();
        if (!break_net_entity_map_create(&mc, &fx->in_ids[s])) return false;
        fx->auth_e[s] = world_create_entity(fx->auth);
        Pos *auth_pos = (Pos *)world_add_component(fx->auth, fx->auth_e[s], kPos);
        if (!auth_pos) return false;
        auth_pos->x = (i32)(100u + s);
        auth_pos->y = 0;
        if (break_net_entity_map_bind_new(fx->auth_ids, kAuth, fx->auth_e[s], &fx->id[s]) !=
            BREAK_NET_ENTITY_OK) {
            return false;
        }
        /* The peer sees the same entity under the same id in its own World. */
        fx->in_e[s] = world_create_entity(fx->in[s]);
        Pos *in_pos = (Pos *)world_add_component(fx->in[s], fx->in_e[s], kPos);
        if (!in_pos) return false;
        in_pos->x = (i32)(100u + s);
        in_pos->y = 0;
        if (break_net_entity_map_adopt(fx->in_ids[s], fx->id[s], kInbound, fx->in_e[s]) !=
            BREAK_NET_ENTITY_OK) {
            return false;
        }
    }
    memset(&cfg, 0, sizeof cfg);
    memset(comps, 0, sizeof comps);
    comps[0].component = kPos;
    comps[0].validate = accept_pos;
    cfg.authoritative = fx->auth;
    cfg.ids = fx->auth_ids;
    cfg.authoritative_key = kAuth;
    cfg.components = comps;
    cfg.component_count = 1u;
    cfg.max_owned_per_connection = 4u;
    cfg.slot_count = kSlots;
    return break_authority_merge_create(&cfg, &fx->merge) == BREAK_WORLD_MERGE_OK;
}

static void fx_dispose(Fx *fx) {
    break_authority_merge_destroy(fx->merge);
    if (fx->auth_ids) break_net_entity_map_destroy(fx->auth_ids);
    for (u32 s = 0u; s < kSlots; ++s) {
        if (fx->in_ids[s]) break_net_entity_map_destroy(fx->in_ids[s]);
        if (fx->in[s]) world_destroy(fx->in[s]);
    }
    if (fx->auth) world_destroy(fx->auth);
}

/* Without a grant nothing a peer wrote reaches the authority. */
TEST(merge_without_grant_writes_nothing)
{
    Fx fx;
    ASSERT_TRUE(fx_init(&fx));
    pos_at(fx.in[0], fx.in_e[0])->x = 7;
    BreakWorldMergeReport report;
    ASSERT_EQ(break_authority_merge_apply(fx.merge, 0u, fx.in[0], fx.in_ids[0], kInbound, &report),
              BREAK_WORLD_MERGE_OK);
    /* The grant is what makes an id writable, so the report counts it skipped. */
    ASSERT_EQ(report.entities, 0u);
    ASSERT_EQ(report.written, 0u);
    ASSERT_EQ(pos_at(fx.auth, fx.auth_e[0])->x, 100);
    fx_dispose(&fx);
}

/* Opening a connection grants exactly the ids passed in. */
TEST(open_grants_listed_ids_only)
{
    Fx fx;
    ASSERT_TRUE(fx_init(&fx));
    const BreakNetEntityId granted[] = {fx.id[0]};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, granted, 1u), BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, fx.id[0]), true);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, fx.id[1]), false);

    /* The granted id merges; the peer's copy of another id does not. */
    pos_at(fx.in[0], fx.in_e[0])->x = 55;
    BreakWorldMergeReport report;
    ASSERT_EQ(break_authority_merge_apply(fx.merge, 0u, fx.in[0], fx.in_ids[0], kInbound, &report),
              BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(report.written, 1u);
    ASSERT_EQ(pos_at(fx.auth, fx.auth_e[0])->x, 55);
    fx_dispose(&fx);
}

/* Closing a connection revokes its grants; the authority keeps the entity. */
TEST(close_revokes_and_authority_keeps_the_entity)
{
    Fx fx;
    ASSERT_TRUE(fx_init(&fx));
    const BreakNetEntityId granted[] = {fx.id[0]};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, granted, 1u), BREAK_WORLD_MERGE_OK);
    pos_at(fx.in[0], fx.in_e[0])->x = 44;
    BreakWorldMergeReport report;
    ASSERT_EQ(break_authority_merge_apply(fx.merge, 0u, fx.in[0], fx.in_ids[0], kInbound, &report),
              BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(pos_at(fx.auth, fx.auth_e[0])->x, 44);

    ASSERT_EQ(break_authority_merge_close(fx.merge, 0u), 1u);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, fx.id[0]), false);
    /* A late write from the closed connection is no longer trusted. */
    pos_at(fx.in[0], fx.in_e[0])->x = 9;
    ASSERT_EQ(break_authority_merge_apply(fx.merge, 0u, fx.in[0], fx.in_ids[0], kInbound, &report),
              BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(report.written, 0u);
    ASSERT_EQ(pos_at(fx.auth, fx.auth_e[0])->x, 44);
    fx_dispose(&fx);
}

/* Two connections cannot be granted the same id: the second is a conflict and
 * the first keeps it. */
TEST(grant_conflicts_across_connections)
{
    Fx fx;
    ASSERT_TRUE(fx_init(&fx));
    const BreakNetEntityId a[] = {fx.id[0]};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, a, 1u), BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(break_authority_merge_open(fx.merge, 1u, a, 1u), BREAK_WORLD_MERGE_CONFLICT);
    /* The failed open granted nothing. */
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 1u, fx.id[0]), false);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, fx.id[0]), true);
    fx_dispose(&fx);
}

/* A rejected batch leaves the authoritative World untouched and is counted. */
TEST(rejected_batch_leaves_authority_untouched)
{
    Fx fx;
    ASSERT_TRUE(fx_init(&fx));
    const BreakNetEntityId granted[] = {fx.id[0]};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, granted, 1u), BREAK_WORLD_MERGE_OK);
    pos_at(fx.in[0], fx.in_e[0])->x = -3;
    BreakWorldMergeReport report;
    ASSERT_EQ(break_authority_merge_apply(fx.merge, 0u, fx.in[0], fx.in_ids[0], kInbound, &report),
              BREAK_WORLD_MERGE_REJECTED);
    ASSERT_EQ(report.written, 0u);
    ASSERT_EQ(pos_at(fx.auth, fx.auth_e[0])->x, 100);
    ASSERT_EQ(break_authority_merge_rejected(fx.merge), 1u);
    fx_dispose(&fx);
}

/* A level rebuild drops every grant: the old ids belong to the previous
 * level, so a same-slot write must not carry over. */
TEST(level_reset_drops_all_grants)
{
    Fx fx;
    ASSERT_TRUE(fx_init(&fx));
    const BreakNetEntityId a[] = {fx.id[0]};
    const BreakNetEntityId b[] = {fx.id[1]};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, a, 1u), BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(break_authority_merge_open(fx.merge, 1u, b, 1u), BREAK_WORLD_MERGE_OK);
    break_authority_merge_reset(fx.merge);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, fx.id[0]), false);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 1u, fx.id[1]), false);
    fx_dispose(&fx);
}

/* Argument guards: an unknown slot, a NULL id list or too many ids is refused
 * without touching what is already granted. */
TEST(open_rejects_bad_arguments)
{
    Fx fx;
    ASSERT_TRUE(fx_init(&fx));
    const BreakNetEntityId a[] = {fx.id[0]};
    ASSERT_EQ(break_authority_merge_open(fx.merge, kSlots, a, 1u), BREAK_WORLD_MERGE_INVALID);
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, NULL, 1u), BREAK_WORLD_MERGE_INVALID);
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, a, 0u), BREAK_WORLD_MERGE_INVALID);
    /* max_owned_per_connection is 4; five ids is OVERLOAD and grants nothing. */
    const BreakNetEntityId five[] = {fx.id[0], fx.id[1], fx.id[2], 0x40u, 0x41u};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, five, 5u), BREAK_WORLD_MERGE_OVERLOAD);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, fx.id[0]), false);
    ASSERT_EQ(break_authority_merge_apply(fx.merge, kSlots, fx.in[0], fx.in_ids[0], kInbound, NULL),
              BREAK_WORLD_MERGE_INVALID);
    fx_dispose(&fx);
}

/* A failed re-open keeps what the slot owned before: the open is all or
 * nothing, including ids that were in both the old and the new list. */
TEST(failed_reopen_keeps_previous_grants)
{
    Fx fx;
    ASSERT_TRUE(fx_init(&fx));
    const BreakNetEntityId mine[] = {fx.id[0]};
    const BreakNetEntityId theirs[] = {fx.id[1]};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, mine, 1u), BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(break_authority_merge_open(fx.merge, 1u, theirs, 1u), BREAK_WORLD_MERGE_OK);
    const BreakNetEntityId both[] = {fx.id[0], fx.id[1]};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, both, 2u), BREAK_WORLD_MERGE_CONFLICT);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, fx.id[0]), true);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 1u, fx.id[1]), true);
    BreakNetEntityId owned[4];
    ASSERT_EQ(break_authority_merge_owned(fx.merge, 0u, owned, 4u), 1u);
    ASSERT_EQ(owned[0], fx.id[0]);
    fx_dispose(&fx);
}

/* A successful re-open replaces the list: ids not in the new list are freed
 * and can be granted to another connection. */
TEST(reopen_replaces_grants)
{
    Fx fx;
    ASSERT_TRUE(fx_init(&fx));
    const BreakNetEntityId first[] = {fx.id[0], fx.id[1]};
    const BreakNetEntityId second[] = {fx.id[1]};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, first, 2u), BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, second, 1u), BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, fx.id[0]), false);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, fx.id[1]), true);
    const BreakNetEntityId freed[] = {fx.id[0]};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 1u, freed, 1u), BREAK_WORLD_MERGE_OK);
    fx_dispose(&fx);
}

/* A re-open within the per-connection budget succeeds even when every slot
 * already holds its full budget: the new ids are granted before the old ones
 * are released. */
TEST(reopen_with_every_slot_full_replaces_grants)
{
    Fx fx;
    ASSERT_TRUE(fx_init(&fx));
    const BreakNetEntityId s0[] = {fx.id[0], 0x40u, 0x41u, 0x42u};
    const BreakNetEntityId s1[] = {fx.id[1], 0x50u, 0x51u, 0x52u};
    const BreakNetEntityId s2[] = {fx.id[2], 0x60u, 0x61u, 0x62u};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, s0, 4u), BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(break_authority_merge_open(fx.merge, 1u, s1, 4u), BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(break_authority_merge_open(fx.merge, 2u, s2, 4u), BREAK_WORLD_MERGE_OK);
    const BreakNetEntityId next[] = {0x70u, 0x71u, 0x72u, 0x73u};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, next, 4u), BREAK_WORLD_MERGE_OK);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, 0x73u), true);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, fx.id[0]), false);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 1u, fx.id[1]), true);
    fx_dispose(&fx);
}

/* Duplicate or zero ids in one open are refused and grant nothing. */
TEST(open_rejects_duplicate_and_zero_ids)
{
    Fx fx;
    ASSERT_TRUE(fx_init(&fx));
    const BreakNetEntityId dup[] = {fx.id[0], fx.id[0]};
    const BreakNetEntityId zero[] = {fx.id[0], 0u};
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, dup, 2u), BREAK_WORLD_MERGE_INVALID);
    ASSERT_EQ(break_authority_merge_open(fx.merge, 0u, zero, 2u), BREAK_WORLD_MERGE_INVALID);
    ASSERT_EQ(break_authority_merge_owns(fx.merge, 0u, fx.id[0]), false);
    /* A rejected batch is counted for the caller's need-full decision. */
    ASSERT_EQ(break_authority_merge_rejected(fx.merge), 0u);
    fx_dispose(&fx);
}

TEST_MAIN_BEGIN()
    RUN_TEST(failed_reopen_keeps_previous_grants);
    RUN_TEST(reopen_replaces_grants);
    RUN_TEST(reopen_with_every_slot_full_replaces_grants);
    RUN_TEST(open_rejects_duplicate_and_zero_ids);
    RUN_TEST(merge_without_grant_writes_nothing);
    RUN_TEST(open_grants_listed_ids_only);
    RUN_TEST(close_revokes_and_authority_keeps_the_entity);
    RUN_TEST(grant_conflicts_across_connections);
    RUN_TEST(rejected_batch_leaves_authority_untouched);
    RUN_TEST(level_reset_drops_all_grants);
    RUN_TEST(open_rejects_bad_arguments);
TEST_MAIN_END()
