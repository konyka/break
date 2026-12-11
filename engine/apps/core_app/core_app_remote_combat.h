#pragma once

#include "core_app_remote.h"

#include <network/break_combat_wire.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum CoreAppRemoteCombatHealthOrigin {
    CORE_APP_REMOTE_COMBAT_HEALTH_NONE = 0,
    CORE_APP_REMOTE_COMBAT_HEALTH_DAMAGE,
    CORE_APP_REMOTE_COMBAT_HEALTH_DEATH,
    CORE_APP_REMOTE_COMBAT_HEALTH_REVIVE
} CoreAppRemoteCombatHealthOrigin;

typedef struct CoreAppRemoteCombatMirror {
    BreakNetEntityId source_id;
    CoreAppRemoteCombatState target;
    CoreAppRemoteCombatHealthOrigin health_origin;
    u64 accepted_level;
    u64 event_highwater;
    BreakCombatEvent last_event;
    u64 shots;
    u64 damage_events;
    u64 death_events;
    u64 revive_events;
    u64 duplicates;
} CoreAppRemoteCombatMirror;

bool core_app_remote_combat_mirror_init(CoreAppRemoteCombatMirror *mirror,
                                        BreakNetEntityId source,
                                        BreakNetEntityId target);
BreakRuntimeError core_app_remote_combat_mirror_accept_level(
    CoreAppRemoteCombatMirror *mirror, u64 level);
BreakRuntimeError core_app_remote_combat_mirror_apply(
    CoreAppRemoteCombatMirror *mirror, const BreakCombatEvent *event);
bool core_app_remote_combat_mirror_state(
    const CoreAppRemoteCombatMirror *mirror, BreakNetEntityId target,
    CoreAppRemoteCombatState *out);
void core_app_remote_combat_mirror_write_stats(
    const CoreAppRemoteCombatMirror *mirror, CoreAppRemoteStats *stats);
bool core_app_remote_combat_aspect_converged(
    const CoreAppRemoteCombatMirror *mirror,
    const CoreAppRemoteAspectState *aspect,
    u64 combat_health_sequence);

#ifdef __cplusplus
}
#endif
