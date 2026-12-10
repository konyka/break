#include <network/break_projectile_session.h>

#include <stdlib.h>

struct BreakProjectileSession {
    BreakProjectileReplicaStore *store;
    BreakSessionManager *manager;
    BreakConnectionKey connection;
    BreakProjectileSessionStats stats;
    BreakProjectileReplicaResult last_result;
    bool open;
    bool ever_open;
};

static bool receive_projectile(BreakConnectionKey connection,
                               const BreakNetOwnedMessage *message, void *user_data) {
    BreakProjectileSession *session = (BreakProjectileSession *)user_data;
    if (!session) return false;
    if (!session->open || session->connection != connection || !message) {
        session->last_result = BREAK_PROJECTILE_REPLICA_REJECTED;
        session->stats.rejected++;
        return false;
    }
    if (message->message_id != BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA ||
        message->protocol_version != BREAK_PROJECTILE_WIRE_VERSION) {
        session->last_result = BREAK_PROJECTILE_REPLICA_INVALID;
        session->stats.rejected++;
        return false;
    }
    BreakProjectileReplicaEvent event;
    if (break_projectile_replica_decode((const u8 *)message->data, message->size, &event) !=
        BREAK_PROJECTILE_WIRE_OK) {
        session->last_result = BREAK_PROJECTILE_REPLICA_INVALID;
        session->stats.rejected++;
        return false;
    }
    session->last_result = break_projectile_replica_apply(session->store, &event);
    switch (session->last_result) {
        case BREAK_PROJECTILE_REPLICA_OK:
            if (event.kind == BREAK_PROJECTILE_REPLICA_SPAWN) session->stats.spawned++;
            else session->stats.retired++;
            return true;
        case BREAK_PROJECTILE_REPLICA_STALE:
            session->stats.stale++;
            return true;
        case BREAK_PROJECTILE_REPLICA_OVERLOAD:
            session->stats.overloaded++;
            return false;
        default:
            session->stats.rejected++;
            return false;
    }
}

BreakProjectileSession *break_projectile_session_create(
    const BreakProjectileSessionConfig *config) {
    if (!config) return NULL;
    BreakProjectileSession *session = (BreakProjectileSession *)calloc(1u, sizeof(*session));
    if (!session) return NULL;
    BreakProjectileReplicaResult result = break_projectile_replica_create(
        config->capacity, config->level_generation, &session->store);
    if (result != BREAK_PROJECTILE_REPLICA_OK) {
        free(session);
        return NULL;
    }
    session->last_result = BREAK_PROJECTILE_REPLICA_OK;
    return session;
}

BreakProjectileReplicaResult break_projectile_session_destroy(
    BreakProjectileSession *session) {
    if (!session) return BREAK_PROJECTILE_REPLICA_OK;
    BreakProjectileReplicaResult result = break_projectile_replica_destroy(session->store);
    if (result != BREAK_PROJECTILE_REPLICA_OK) return result;
    free(session);
    return BREAK_PROJECTILE_REPLICA_OK;
}

bool break_projectile_session_attach(
    BreakProjectileSession *session, BreakSessionManager *manager) {
    if (!session || !manager || session->manager) return false;
    if (!break_session_manager_set_message_handler(
            manager, BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA, receive_projectile, session)) {
        return false;
    }
    session->manager = manager;
    return true;
}

bool break_projectile_session_open(
    BreakProjectileSession *session, BreakConnectionKey connection) {
    if (!session || !session->manager || connection == 0u || session->open ||
        session->ever_open ||
        break_session_manager_state(session->manager, connection) != BREAK_SESSION_AUTHENTICATED) {
        return false;
    }
    session->connection = connection;
    session->open = true;
    session->ever_open = true;
    return true;
}

bool break_projectile_session_close(
    BreakProjectileSession *session, BreakConnectionKey connection) {
    if (!session || !session->open || session->connection != connection) return false;
    session->open = false;
    return true;
}

bool break_projectile_session_rebaseline(
    BreakProjectileSession *session, u64 new_level_generation) {
    if (!session) return false;
    session->last_result = break_projectile_replica_rebaseline(session->store, new_level_generation);
    return session->last_result == BREAK_PROJECTILE_REPLICA_OK;
}

const BreakProjectileReplicaStore *break_projectile_session_store(
    const BreakProjectileSession *session) {
    return session ? session->store : NULL;
}

BreakProjectileReplicaResult break_projectile_session_last_result(
    const BreakProjectileSession *session) {
    return session ? session->last_result : BREAK_PROJECTILE_REPLICA_INVALID;
}

void break_projectile_session_stats(
    const BreakProjectileSession *session, BreakProjectileSessionStats *out) {
    if (!out) return;
    *out = session ? session->stats : (BreakProjectileSessionStats){0};
}
