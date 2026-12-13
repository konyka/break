#pragma once
/* Authority merge wiring: connection lifetime in, merge grants out.
 *
 * docs/design/ecs_snapshot_replication_aoi.md "权威合并" describes
 * break_world_merge, which decides what a single batch may write but knows
 * nothing about connections. This module is the policy layer the transport
 * uses:
 *
 *  - One connection per slot. slot+1 is its BreakWorldMergeConnection, so 0
 *    stays "nobody owns this".
 *  - Opening a slot grants exactly the persistent ids passed in. The authority
 *    decides that list; a connection is granted its own controlled entity and
 *    nothing else, so level geometry and other connections' actors are read-only
 *    to it.
 *  - Closing a slot revokes its grants. The authoritative entities stay in the
 *    World and keep simulating under the authority; only the peer's write
 *    rights go away, so a late packet from a closed connection cannot land.
 *  - A level rebuild resets every grant: the ids of the previous level mean
 *    something else now.
 *  - A rejected batch changes nothing and is counted; the caller turns that
 *    into a need-full for the connection.
 *
 * Owner thread only (the thread that owns the authoritative World); no locks.
 *
 * Design: docs/design/ecs_snapshot_replication_aoi.md "权威合并的连接接线" */

#include <ecs/net_entity_map.h>
#include <ecs/world_merge.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BREAK_AUTHORITY_MERGE_MAX_SLOTS 32u

typedef struct BreakAuthorityMerge BreakAuthorityMerge;

typedef struct BreakAuthorityMergeComponent {
    ComponentType component;
    BreakWorldMergeValidateFn validate; /* required */
    void *user;
} BreakAuthorityMergeComponent;

typedef struct BreakAuthorityMergeConfig {
    World *authoritative;               /* borrowed */
    const BreakNetEntityMap *ids;       /* borrowed; resolves ids in the authoritative World */
    u32 authoritative_key;              /* world_key of the authoritative World in `ids` */
    const BreakAuthorityMergeComponent *components; /* copied */
    u32 component_count;                /* 1..BREAK_WORLD_MERGE_MAX_COMPONENTS */
    u32 max_owned_per_connection;       /* 1..BREAK_WORLD_MERGE_MAX_OWNED */
    u32 slot_count;                     /* 1..BREAK_AUTHORITY_MERGE_MAX_SLOTS */
} BreakAuthorityMergeConfig;

/* Merges `inbound` for `slot`. A slot that is not open owns nothing, so the
 * batch is OK with nothing written. REJECTED changes nothing in the
 * authoritative World and is counted (break_authority_merge_rejected).
 * `report` may be NULL; it is zeroed on any non-OK result. */
BreakWorldMergeResult break_authority_merge_apply(BreakAuthorityMerge *merge, u32 slot,
                                                  World *inbound,
                                                  const BreakNetEntityMap *inbound_ids,
                                                  u32 inbound_key,
                                                  BreakWorldMergeReport *report);

BreakWorldMergeResult break_authority_merge_create(const BreakAuthorityMergeConfig *config,
                                                   BreakAuthorityMerge **out);
void break_authority_merge_destroy(BreakAuthorityMerge *merge);

/* Grants `ids` to `slot`. All or nothing: on any non-OK result the slot keeps
 * exactly what it owned before. More than max_owned_per_connection ids is
 * OVERLOAD, an id owned by another slot is CONFLICT, and a zero or repeated
 * id is INVALID. Re-opening an open slot replaces its grants, so an open is
 * always "these ids and no others". */
BreakWorldMergeResult break_authority_merge_open(BreakAuthorityMerge *merge, u32 slot,
                                                 const BreakNetEntityId *ids, u32 count);
/* Revokes every id `slot` owns and returns how many. Closing a closed slot is
 * 0, not an error. */
u32 break_authority_merge_close(BreakAuthorityMerge *merge, u32 slot);
/* Drops every grant on every slot (a level rebuild). */
void break_authority_merge_reset(BreakAuthorityMerge *merge);
bool break_authority_merge_owns(const BreakAuthorityMerge *merge, u32 slot,
                                BreakNetEntityId id);
/* Copies up to `capacity` ids `slot` currently owns, in grant order, and
 * returns how many were written. */
u32 break_authority_merge_owned(const BreakAuthorityMerge *merge, u32 slot,
                                BreakNetEntityId *out_ids, u32 capacity);
u32 break_authority_merge_rejected(const BreakAuthorityMerge *merge);

#ifdef __cplusplus
}
#endif
