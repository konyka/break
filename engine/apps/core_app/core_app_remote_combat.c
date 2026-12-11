#include "core_app_remote_combat.h"

#include <string.h>

bool core_app_remote_combat_mirror_init(CoreAppRemoteCombatMirror *mirror,
                                        BreakNetEntityId source,
                                        BreakNetEntityId target) {
    if (!mirror) return false;
    memset(mirror, 0, sizeof(*mirror));
    if (source == 0u || target == 0u || source == target) return false;
    mirror->source_id = source;
    mirror->target.target = target;
    return true;
}

BreakRuntimeError core_app_remote_combat_mirror_accept_level(
    CoreAppRemoteCombatMirror *mirror, u64 level) {
    if (!mirror || level == 0u) return BREAK_RUNTIME_INVALID;
    if (level < mirror->accepted_level) return BREAK_RUNTIME_STALE;
    if (level == mirror->accepted_level) return BREAK_RUNTIME_OK;
    mirror->accepted_level = level;
    mirror->target.level = 0u;
    mirror->target.transaction = 0u;
    mirror->target.health = 0;
    mirror->target.dead = 0u;
    mirror->target.valid = 0u;
    mirror->health_origin = CORE_APP_REMOTE_COMBAT_HEALTH_NONE;
    return BREAK_RUNTIME_OK;
}

static void commit_new(CoreAppRemoteCombatMirror *mirror,
                       const BreakCombatEvent *event,
                       const CoreAppRemoteCombatState *next_target,
                       CoreAppRemoteCombatHealthOrigin next_origin) {
    if (next_target) {
        mirror->target = *next_target;
        mirror->health_origin = next_origin;
    }
    mirror->last_event = *event;
    mirror->event_highwater = event->event_id;
}

BreakRuntimeError core_app_remote_combat_mirror_apply(
    CoreAppRemoteCombatMirror *mirror, const BreakCombatEvent *event) {
    u8 encoded[BREAK_COMBAT_EVENT_BYTES];
    CoreAppRemoteCombatState next;
    CoreAppRemoteCombatHealthOrigin next_origin;
    if (!mirror || !event) return BREAK_RUNTIME_INVALID;
    if (event->level_generation < mirror->accepted_level) return BREAK_RUNTIME_STALE;
    if (event->level_generation != mirror->accepted_level) return BREAK_RUNTIME_REJECTED;
    if (break_combat_event_encode(event, encoded, sizeof(encoded)) != BREAK_COMBAT_WIRE_OK) {
        return BREAK_RUNTIME_INVALID;
    }
    if (event->source != mirror->source_id || event->transaction == 0u ||
        (event->kind == BREAK_COMBAT_EVENT_SHOT
             ? event->target != 0u && event->target != mirror->target.target
             : event->target != mirror->target.target) ||
        (event->kind == BREAK_COMBAT_EVENT_REVIVE ? event->weapon_id != 0u
                                                  : event->weapon_id != 1u)) {
        return BREAK_RUNTIME_REJECTED;
    }
    if (event->event_id < mirror->event_highwater) return BREAK_RUNTIME_REJECTED;
    if (event->event_id == mirror->event_highwater) {
        u8 last_encoded[BREAK_COMBAT_EVENT_BYTES];
        if (break_combat_event_encode(&mirror->last_event, last_encoded,
                                      sizeof(last_encoded)) != BREAK_COMBAT_WIRE_OK) {
            return BREAK_RUNTIME_INVALID;
        }
        if (memcmp(encoded, last_encoded, sizeof(encoded)) != 0) return BREAK_RUNTIME_REJECTED;
        mirror->duplicates++;
        return BREAK_RUNTIME_OK;
    }

    next = mirror->target;
    next_origin = mirror->health_origin;
    if (event->kind == BREAK_COMBAT_EVENT_SHOT) {
        commit_new(mirror, event, NULL, CORE_APP_REMOTE_COMBAT_HEALTH_NONE);
        mirror->shots++;
        return BREAK_RUNTIME_OK;
    }
    switch (event->kind) {
        case BREAK_COMBAT_EVENT_DAMAGE:
            if ((next.valid && next.dead) ||
                (!next.valid && event->health >= 100) ||
                (next.valid && (event->transaction <= next.transaction ||
                                event->health >= next.health))) {
                return BREAK_RUNTIME_REJECTED;
            }
            next.dead = 0u;
            next_origin = CORE_APP_REMOTE_COMBAT_HEALTH_DAMAGE;
            break;
        case BREAK_COMBAT_EVENT_DEATH:
            if (event->health > 0 || (next.valid && next.dead) ||
                (next.valid && event->transaction < next.transaction) ||
                (next.valid && event->transaction == next.transaction &&
                 (mirror->health_origin != CORE_APP_REMOTE_COMBAT_HEALTH_DAMAGE ||
                  event->health != next.health))) {
                return BREAK_RUNTIME_REJECTED;
            }
            next.dead = 1u;
            next_origin = CORE_APP_REMOTE_COMBAT_HEALTH_DEATH;
            break;
        case BREAK_COMBAT_EVENT_REVIVE:
            if (!next.valid || !next.dead || event->transaction <= next.transaction ||
                event->health <= 0) {
                return BREAK_RUNTIME_REJECTED;
            }
            next.dead = 0u;
            next_origin = CORE_APP_REMOTE_COMBAT_HEALTH_REVIVE;
            break;
        default:
            return BREAK_RUNTIME_INVALID;
    }
    next.valid = 1u;
    next.level = event->level_generation;
    next.health = event->health;
    next.transaction = event->transaction;
    commit_new(mirror, event, &next, next_origin);
    if (event->kind == BREAK_COMBAT_EVENT_DAMAGE) {
        mirror->damage_events++;
    } else if (event->kind == BREAK_COMBAT_EVENT_DEATH) {
        mirror->death_events++;
    } else {
        mirror->revive_events++;
    }
    return BREAK_RUNTIME_OK;
}

bool core_app_remote_combat_mirror_state(
    const CoreAppRemoteCombatMirror *mirror, BreakNetEntityId target,
    CoreAppRemoteCombatState *out) {
    if (out) memset(out, 0, sizeof(*out));
    if (!mirror || !out || target != mirror->target.target) return false;
    *out = mirror->target;
    return true;
}

void core_app_remote_combat_mirror_write_stats(
    const CoreAppRemoteCombatMirror *mirror, CoreAppRemoteStats *stats) {
    if (!mirror || !stats) return;
    stats->combat_shots = mirror->shots;
    stats->combat_damage_events = mirror->damage_events;
    stats->combat_death_events = mirror->death_events;
    stats->combat_revive_events = mirror->revive_events;
    stats->combat_duplicates = mirror->duplicates;
    stats->combat_event_highwater = mirror->event_highwater;
    stats->combat_target = mirror->target.valid ? mirror->target.target : 0u;
    stats->combat_health_level = mirror->target.valid ? mirror->target.level : 0u;
    stats->combat_health = mirror->target.valid ? mirror->target.health : 0;
    stats->combat_dead = mirror->target.valid ? mirror->target.dead : 0u;
    stats->combat_health_valid = mirror->target.valid;
}

bool core_app_remote_combat_aspect_converged(
    const CoreAppRemoteCombatMirror *mirror,
    const CoreAppRemoteAspectState *aspect,
    u64 combat_health_sequence) {
    return mirror && aspect && mirror->target.valid && aspect->valid &&
           mirror->target.target == aspect->target &&
           mirror->target.health == aspect->health &&
           (aspect->flags & ~1u) == 0u &&
           mirror->target.dead == (aspect->flags & 1u) &&
           combat_health_sequence != 0u && aspect->observed_sequence != 0u &&
           aspect->observed_sequence > combat_health_sequence;
}
