#pragma once

#include <network/break_projectile_replica.h>
#include <network/break_session.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct BreakProjectileSession BreakProjectileSession;
typedef struct {
    u32 capacity;
    u64 level_generation;
} BreakProjectileSessionConfig;
typedef struct {
    u64 spawned;
    u64 retired;
    u64 stale;
    u64 rejected;
    u64 overloaded;
} BreakProjectileSessionStats;

BreakProjectileSession *break_projectile_session_create(
    const BreakProjectileSessionConfig *config);
BreakProjectileReplicaResult break_projectile_session_destroy(
    BreakProjectileSession *session);
bool break_projectile_session_attach(
    BreakProjectileSession *session, BreakSessionManager *manager);
bool break_projectile_session_open(
    BreakProjectileSession *session, BreakConnectionKey connection);
bool break_projectile_session_close(
    BreakProjectileSession *session, BreakConnectionKey connection);
bool break_projectile_session_rebaseline(
    BreakProjectileSession *session, u64 new_level_generation);
const BreakProjectileReplicaStore *break_projectile_session_store(
    const BreakProjectileSession *session);
BreakProjectileReplicaResult break_projectile_session_last_result(
    const BreakProjectileSession *session);
void break_projectile_session_stats(
    const BreakProjectileSession *session, BreakProjectileSessionStats *out);

#ifdef __cplusplus
}
#endif
