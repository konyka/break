#include "authority_merge.h"

#include <stdlib.h>
#include <string.h>

typedef struct {
    BreakNetEntityId *ids; /* max_owned_per_connection entries */
    u32 count;
    bool open;
} AuthoritySlot;

struct BreakAuthorityMerge {
    BreakWorldMerge *merge;
    AuthoritySlot *slots;
    BreakNetEntityId *id_storage;
    u32 slot_count;
    u32 max_owned_per_connection;
    u32 rejected;
};

static BreakWorldMergeConnection slot_connection(u32 slot) {
    return (BreakWorldMergeConnection)slot + 1u;
}

static AuthoritySlot *slot_at(BreakAuthorityMerge *m, u32 slot) {
    return m && slot < m->slot_count ? &m->slots[slot] : NULL;
}

static const AuthoritySlot *slot_at_c(const BreakAuthorityMerge *m, u32 slot) {
    return m && slot < m->slot_count ? &m->slots[slot] : NULL;
}

static bool list_contains(const BreakNetEntityId *ids, u32 count, BreakNetEntityId id) {
    for (u32 i = 0u; i < count; ++i) {
        if (ids[i] == id) return true;
    }
    return false;
}

static void free_merge(BreakAuthorityMerge *m) {
    if (!m) return;
    break_world_merge_destroy(m->merge);
    free(m->id_storage);
    free(m->slots);
    free(m);
}

BreakWorldMergeResult break_authority_merge_create(const BreakAuthorityMergeConfig *config,
                                                   BreakAuthorityMerge **out) {
    BreakWorldMergeComponent comps[BREAK_WORLD_MERGE_MAX_COMPONENTS];
    BreakWorldMergeConfig wc;
    BreakAuthorityMerge *m;
    BreakWorldMergeResult result;
    u64 total;
    if (out) *out = NULL;
    if (!config || !out || !config->authoritative || !config->ids || !config->components ||
        config->component_count == 0u ||
        config->component_count > BREAK_WORLD_MERGE_MAX_COMPONENTS ||
        config->max_owned_per_connection == 0u ||
        config->max_owned_per_connection > BREAK_WORLD_MERGE_MAX_OWNED ||
        config->slot_count == 0u || config->slot_count > BREAK_AUTHORITY_MERGE_MAX_SLOTS) {
        return BREAK_WORLD_MERGE_INVALID;
    }
    for (u32 i = 0u; i < config->component_count; ++i) {
        if (!config->components[i].validate) return BREAK_WORLD_MERGE_INVALID;
        comps[i].component = config->components[i].component;
        comps[i].validate = config->components[i].validate;
        comps[i].user = config->components[i].user;
    }
    m = (BreakAuthorityMerge *)calloc(1u, sizeof(*m));
    if (!m) return BREAK_WORLD_MERGE_INVALID;
    m->slots = (AuthoritySlot *)calloc(config->slot_count, sizeof(*m->slots));
    m->id_storage = (BreakNetEntityId *)calloc(
        (size_t)config->slot_count * config->max_owned_per_connection, sizeof(*m->id_storage));
    if (!m->slots || !m->id_storage) {
        free_merge(m);
        return BREAK_WORLD_MERGE_INVALID;
    }
    m->slot_count = config->slot_count;
    m->max_owned_per_connection = config->max_owned_per_connection;
    for (u32 i = 0u; i < m->slot_count; ++i) {
        m->slots[i].ids = m->id_storage + (size_t)i * m->max_owned_per_connection;
    }
    memset(&wc, 0, sizeof(wc));
    wc.authoritative = config->authoritative;
    wc.ids = config->ids;
    wc.authoritative_key = config->authoritative_key;
    wc.components = comps;
    wc.component_count = config->component_count;
    /* Every slot may hold its full per-connection budget at once, plus one
     * budget for a re-open, which grants its new ids before releasing the old
     * ones. Past the merge's own cap an open can still be OVERLOAD, and is
     * rolled back. */
    total = (u64)config->max_owned_per_connection * ((u64)config->slot_count + 1u);
    wc.max_owned = total > BREAK_WORLD_MERGE_MAX_OWNED ? BREAK_WORLD_MERGE_MAX_OWNED : (u32)total;
    result = break_world_merge_create(&wc, &m->merge);
    if (result != BREAK_WORLD_MERGE_OK) {
        m->merge = NULL;
        free_merge(m);
        return result;
    }
    *out = m;
    return BREAK_WORLD_MERGE_OK;
}

void break_authority_merge_destroy(BreakAuthorityMerge *merge) { free_merge(merge); }

static void slot_revoke(BreakAuthorityMerge *m, AuthoritySlot *s) {
    for (u32 i = 0u; i < s->count; ++i) (void)break_world_merge_revoke(m->merge, s->ids[i]);
    s->count = 0u;
    s->open = false;
}

BreakWorldMergeResult break_authority_merge_open(BreakAuthorityMerge *merge, u32 slot,
                                                 const BreakNetEntityId *ids, u32 count) {
    AuthoritySlot *s = slot_at(merge, slot);
    BreakWorldMergeConnection self = slot_connection(slot);
    BreakWorldMergeResult result = BREAK_WORLD_MERGE_OK;
    u32 i;
    if (!s || !ids || count == 0u) return BREAK_WORLD_MERGE_INVALID;
    if (count > merge->max_owned_per_connection) return BREAK_WORLD_MERGE_OVERLOAD;
    for (i = 0u; i < count; ++i) {
        if (ids[i] == 0u || list_contains(ids, i, ids[i])) return BREAK_WORLD_MERGE_INVALID;
    }
    /* Grant only the ids this slot does not hold yet, so a rollback never
     * touches grants from the previous open. */
    for (i = 0u; i < count; ++i) {
        if (break_world_merge_owner(merge->merge, ids[i]) == self) continue;
        result = break_world_merge_grant(merge->merge, self, ids[i]);
        if (result != BREAK_WORLD_MERGE_OK) break;
    }
    if (result != BREAK_WORLD_MERGE_OK) {
        for (u32 j = 0u; j < i; ++j) {
            if (!list_contains(s->ids, s->count, ids[j])) {
                (void)break_world_merge_revoke(merge->merge, ids[j]);
            }
        }
        return result;
    }
    for (i = 0u; i < s->count; ++i) {
        if (!list_contains(ids, count, s->ids[i])) {
            (void)break_world_merge_revoke(merge->merge, s->ids[i]);
        }
    }
    memcpy(s->ids, ids, (size_t)count * sizeof(*ids));
    s->count = count;
    s->open = true;
    return BREAK_WORLD_MERGE_OK;
}

u32 break_authority_merge_close(BreakAuthorityMerge *merge, u32 slot) {
    AuthoritySlot *s = slot_at(merge, slot);
    u32 owned;
    if (!s || !s->open) return 0u;
    owned = s->count;
    slot_revoke(merge, s);
    return owned;
}

void break_authority_merge_reset(BreakAuthorityMerge *merge) {
    if (!merge) return;
    for (u32 i = 0u; i < merge->slot_count; ++i) slot_revoke(merge, &merge->slots[i]);
}

bool break_authority_merge_owns(const BreakAuthorityMerge *merge, u32 slot, BreakNetEntityId id) {
    const AuthoritySlot *s = slot_at_c(merge, slot);
    if (!s || !s->open || id == 0u) return false;
    return break_world_merge_owner(merge->merge, id) == slot_connection(slot);
}

u32 break_authority_merge_owned(const BreakAuthorityMerge *merge, u32 slot,
                                BreakNetEntityId *out_ids, u32 capacity) {
    const AuthoritySlot *s = slot_at_c(merge, slot);
    u32 written = 0u;
    if (!s || !s->open || !out_ids) return 0u;
    while (written < s->count && written < capacity) {
        out_ids[written] = s->ids[written];
        ++written;
    }
    return written;
}

u32 break_authority_merge_rejected(const BreakAuthorityMerge *merge) {
    return merge ? merge->rejected : 0u;
}

BreakWorldMergeResult break_authority_merge_apply(BreakAuthorityMerge *merge, u32 slot,
                                                  World *inbound,
                                                  const BreakNetEntityMap *inbound_ids,
                                                  u32 inbound_key,
                                                  BreakWorldMergeReport *report) {
    if (report) memset(report, 0, sizeof(*report));
    AuthoritySlot *s = slot_at(merge, slot);
    if (!s || !inbound || !inbound_ids) return BREAK_WORLD_MERGE_INVALID;
    BreakWorldMergeResult result =
        break_world_merge_connection(merge->merge, slot_connection(slot), inbound,
                                     inbound_ids, inbound_key, report);
    if (result == BREAK_WORLD_MERGE_REJECTED) merge->rejected++;
    return result;
}
