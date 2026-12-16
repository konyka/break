#pragma once

#include <kernel/break_kernel_combat.h>
#include <kernel/break_kernel_projectile.h>
#include <network/break_combat_wire.h>
#include <network/break_net_adapter.h>
#include <network/break_projectile_replica.h>
#include <network/break_session.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BreakCombatSession BreakCombatSession;
typedef void (*BreakCombatSessionEmitFn)(void *user, const BreakCombatEvent *event);
typedef void (*BreakCombatSessionProjectileEmitFn)(
    void *user, const BreakProjectileReplicaEvent *event);
typedef BreakKernelError (*BreakCombatSessionVelocityFn)(
    void *user, Entity shooter, Vec3 *out_velocity);
typedef BreakKernelError (*BreakCombatSessionOriginFn)(
    void *user, Entity shooter, Vec3 *out_origin);
typedef BreakKernelError (*BreakCombatSessionInAirFn)(
    void *user, Entity shooter, f32 *out_seconds);

/* The trusted shooter state CSingle::GetSpread reads besides velocity and
 * in-air time: angular velocity, stance, a linked vehicle and zero-g. */
typedef struct BreakCombatSpreadState {
    Vec3 angular_velocity;
    BreakKernelStance stance;
    bool in_vehicle;
    bool zero_g;
} BreakCombatSpreadState;
typedef BreakKernelError (*BreakCombatSessionSpreadStateFn)(
    void *user, Entity shooter, BreakCombatSpreadState *out);

typedef struct {
    BreakKernelProjectileSystem *system;
    f32 speed;
    f32 speed_scale;
    f32 lifetime;
    BreakCombatSessionVelocityFn inherited_velocity;
    void *velocity_user;
} BreakCombatProjectileConfig;

typedef struct BreakCombatSessionConfig {
    BreakNetReactor *reactor;
    BreakKernel *kernel;
    BreakKernelCombatHitProvider hit_provider;
    BreakNetEntityMap *entities;
    u32 world_key;
    BreakCombatSessionEmitFn emit;
    void *emit_user;
    usize max_connections;
    u64 level_generation;
    const BreakCombatProjectileConfig *projectile;
    BreakCombatSessionProjectileEmitFn emit_projectile;
    void *emit_projectile_user;
    BreakCombatSessionOriginFn shooter_origin;
    void *origin_user;
    /* Seed of the deterministic stream that draws the two spread offsets of
     * every shot whose weapon spread is non-zero. */
    u64 spread_seed;
    /* Optional trusted shooter velocity for the hitscan spread speed term;
     * projectiles use BreakCombatProjectileConfig.inherited_velocity. */
    BreakCombatSessionVelocityFn shooter_velocity;
    void *shooter_velocity_user;
    /* Optional trusted time the shooter has been in the air, for the spread
     * in-air multiplier of both paths; unregistered means on the ground. */
    BreakCombatSessionInAirFn shooter_in_air;
    void *shooter_in_air_user;
    /* Optional; unregistered means standing, not rotating, on foot, normal
     * gravity. A failing callback or invalid state rejects the shot. */
    BreakCombatSessionSpreadStateFn shooter_spread_state;
    void *shooter_spread_state_user;
} BreakCombatSessionConfig;

typedef struct BreakCombatSessionStats {
    u64 accepted;
    u64 rejected;
    u64 duplicates;
    u64 send_failed;
    u64 events_sent;
    u64 projectiles_launched;
    u64 projectile_impacts;
    u64 projectile_blocked;
    u64 projectile_expired;
    u64 projectile_errors;
    u64 projectile_events_sent;
    u64 projectile_send_failed;
    /* Last successful launch; its transaction is the same fire sequence. */
    u64 last_projectile_id;
} BreakCombatSessionStats;

BreakCombatSession *break_combat_session_create(const BreakCombatSessionConfig *config);
void break_combat_session_destroy(BreakCombatSession *session);
bool break_combat_session_attach(BreakCombatSession *session,
                                 BreakSessionManager *manager);
bool break_combat_session_open(BreakCombatSession *session,
                               BreakConnectionKey connection, Entity shooter);
/* The reference rules revive, server side: revive a dead Actor in the kernel
 * (max health, next combat transaction), clear its inventory (the reference
 * rules never keep a dead actor's equipment) and emit a REVIVE event to every
 * client. A living Actor is REJECTED; an Actor the entity map does not know
 * is rejected before the kernel changes; neither emits anything. The event
 * source is `source` (non-zero on the wire; core_app passes its single
 * shooter), which must be in the entity map too. */
BreakKernelError break_combat_session_revive(BreakCombatSession *session, Entity source,
                                             Entity target);
bool break_combat_session_close(BreakCombatSession *session,
                                BreakConnectionKey connection);
u32 break_combat_session_pump(BreakCombatSession *session, u32 budget);
u32 break_combat_session_pump_at(BreakCombatSession *session, u32 budget,
                                 u64 current_tick, u64 frame_start_ns);
BreakKernelError break_combat_session_advance(
    BreakCombatSession *session, f32 dt, u64 current_tick, u64 frame_start_ns);
BreakNetSendResult break_combat_session_publish(BreakCombatSession *session,
                                                BreakConnectionKey recipient,
                                                const BreakCombatEvent *event);
u32 break_combat_session_publish_all(BreakCombatSession *session,
                                     const BreakCombatEvent *event);
BreakNetSendResult break_combat_session_publish_projectile(
    BreakCombatSession *session, BreakConnectionKey recipient,
    const BreakProjectileReplicaEvent *event);
u32 break_combat_session_publish_projectile_all(
    BreakCombatSession *session, const BreakProjectileReplicaEvent *event);
bool break_combat_session_rebaseline(BreakCombatSession *session,
                                     BreakKernel *kernel, u64 level_generation);
bool break_combat_session_rebaseline_projectile(
    BreakCombatSession *session, BreakKernel *kernel, u64 level_generation,
    const BreakCombatProjectileConfig *projectile);
void break_combat_session_stats(const BreakCombatSession *session,
                                BreakCombatSessionStats *out);

#ifdef __cplusplus
}
#endif
