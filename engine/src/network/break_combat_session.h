#pragma once

#include <kernel/break_kernel_combat.h>
#include <network/break_combat_wire.h>
#include <network/break_net_adapter.h>
#include <network/break_session.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BreakCombatSession BreakCombatSession;
typedef void (*BreakCombatSessionEmitFn)(void *user, const BreakCombatEvent *event);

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
} BreakCombatSessionConfig;

typedef struct BreakCombatSessionStats {
    u64 accepted;
    u64 rejected;
    u64 duplicates;
    u64 send_failed;
    u64 events_sent;
} BreakCombatSessionStats;

BreakCombatSession *break_combat_session_create(const BreakCombatSessionConfig *config);
void break_combat_session_destroy(BreakCombatSession *session);
bool break_combat_session_attach(BreakCombatSession *session,
                                 BreakSessionManager *manager);
bool break_combat_session_open(BreakCombatSession *session,
                               BreakConnectionKey connection, Entity shooter);
bool break_combat_session_close(BreakCombatSession *session,
                                BreakConnectionKey connection);
u32 break_combat_session_pump(BreakCombatSession *session, u32 budget);
BreakNetSendResult break_combat_session_publish(BreakCombatSession *session,
                                                BreakConnectionKey recipient,
                                                const BreakCombatEvent *event);
u32 break_combat_session_publish_all(BreakCombatSession *session,
                                     const BreakCombatEvent *event);
bool break_combat_session_rebaseline(BreakCombatSession *session,
                                     BreakKernel *kernel, u64 level_generation);
void break_combat_session_stats(const BreakCombatSession *session,
                                BreakCombatSessionStats *out);

#ifdef __cplusplus
}
#endif
