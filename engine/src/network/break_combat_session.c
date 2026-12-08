#include <network/break_combat_session.h>
#include <network/break_replay_window.h>

#include <stdlib.h>
#include <string.h>

#define BREAK_COMBAT_QUEUE_CAPACITY 8u
#define BREAK_COMBAT_MAX_CONNECTIONS 4096u

typedef struct {
    bool used;
    BreakConnectionKey connection;
    Entity shooter;
    BreakNetEntityId shooter_id;
    BreakReplayWindow replay;
    BreakCombatFireRequest queue[BREAK_COMBAT_QUEUE_CAPACITY];
    u32 head;
    u32 count;
} BreakCombatSlot;

struct BreakCombatSession {
    BreakNetReactor *reactor;
    BreakKernel *kernel;
    BreakKernelCombatHitProvider hit_provider;
    BreakNetEntityMap *entities;
    u32 world_key;
    BreakCombatSessionEmitFn emit;
    void *emit_user;
    BreakSessionManager *manager;
    BreakCombatSlot *slots;
    usize max_connections;
    u64 level_generation;
    u64 next_event_id;
    BreakNetEntityId hit_target_id;
    BreakCombatSessionStats stats;
    bool in_pump;
};

static BreakCombatSlot *find_slot(BreakCombatSession *session,
                                  BreakConnectionKey connection) {
    if (!session || connection == 0u) return NULL;
    for (usize i = 0u; i < session->max_connections; ++i) {
        if (session->slots[i].used && session->slots[i].connection == connection) {
            return &session->slots[i];
        }
    }
    return NULL;
}

static bool entity_id(const BreakCombatSession *session, Entity entity,
                      BreakNetEntityId *out_id) {
    if (out_id) *out_id = 0u;
    return session && out_id && entity_valid(entity) &&
           break_net_entity_map_id(session->entities, session->world_key, entity, out_id) ==
               BREAK_NET_ENTITY_OK && *out_id != 0u;
}

static BreakKernelError raycast_with_identity(void *user, Entity shooter, Vec3 origin,
                                              Vec3 direction, f32 max_distance,
                                              u64 view_tick, BreakKernelCombatHit *out_hit) {
    BreakCombatSession *session = (BreakCombatSession *)user;
    session->hit_target_id = 0u;
    BreakKernelError result = session->hit_provider.raycast(
        session->hit_provider.user, shooter, origin, direction, max_distance, view_tick, out_hit);
    if (result != BREAK_KERNEL_OK || !entity_valid(out_hit->target)) return result;
    if (!entity_id(session, out_hit->target, &session->hit_target_id)) {
        memset(out_hit, 0, sizeof(*out_hit));
        return BREAK_KERNEL_STALE;
    }
    return BREAK_KERNEL_OK;
}

static bool receive_fire(BreakConnectionKey connection, const BreakNetOwnedMessage *message,
                         void *user_data) {
    BreakCombatSession *session = (BreakCombatSession *)user_data;
    BreakCombatSlot *slot = find_slot(session, connection);
    if (!slot) {
        if (session) session->stats.rejected++;
        return false;
    }
    if (!session->manager ||
        break_session_manager_state(session->manager, connection) != BREAK_SESSION_AUTHENTICATED) {
        session->stats.rejected++;
        return false;
    }
    BreakCombatFireRequest request;
    if (!message || break_combat_fire_decode((const u8 *)message->data, message->size, &request) !=
                        BREAK_COMBAT_WIRE_OK ||
        request.level_generation != session->level_generation) {
        session->stats.rejected++;
        return false;
    }
    BreakReplayResult replay = break_replay_window_check(&slot->replay, request.sequence);
    if (replay == BREAK_REPLAY_DUPLICATE) {
        session->stats.duplicates++;
        return true;
    }
    if (replay != BREAK_REPLAY_OK) {
        session->stats.rejected++;
        return false;
    }
    for (u32 i = 0u; i < slot->count; ++i) {
        u32 index = (slot->head + i) % BREAK_COMBAT_QUEUE_CAPACITY;
        if (slot->queue[index].sequence == request.sequence) {
            session->stats.duplicates++;
            return true;
        }
    }
    if (slot->count == BREAK_COMBAT_QUEUE_CAPACITY) {
        session->stats.rejected++;
        return false;
    }
    u32 tail = (slot->head + slot->count) % BREAK_COMBAT_QUEUE_CAPACITY;
    slot->queue[tail] = request;
    slot->count++;
    return true;
}

BreakCombatSession *break_combat_session_create(const BreakCombatSessionConfig *config) {
    if (!config || !config->kernel || !config->hit_provider.raycast || !config->entities ||
        config->max_connections == 0u || config->max_connections > BREAK_COMBAT_MAX_CONNECTIONS ||
        config->level_generation == 0u) return NULL;
    BreakCombatSession *session = (BreakCombatSession *)calloc(1u, sizeof(*session));
    if (!session) return NULL;
    session->slots = (BreakCombatSlot *)calloc(config->max_connections, sizeof(*session->slots));
    if (!session->slots) {
        free(session);
        return NULL;
    }
    session->reactor = config->reactor;
    session->kernel = config->kernel;
    session->hit_provider = config->hit_provider;
    session->entities = config->entities;
    session->world_key = config->world_key;
    session->emit = config->emit;
    session->emit_user = config->emit_user;
    session->max_connections = config->max_connections;
    session->level_generation = config->level_generation;
    return session;
}

void break_combat_session_destroy(BreakCombatSession *session) {
    if (!session) return;
    free(session->slots);
    free(session);
}

bool break_combat_session_attach(BreakCombatSession *session,
                                 BreakSessionManager *manager) {
    if (!session || !manager || session->manager) return false;
    if (!break_session_manager_set_message_handler(
            manager, BREAK_NET_MESSAGE_ID_COMBAT_FIRE, receive_fire, session)) return false;
    session->manager = manager;
    return true;
}

bool break_combat_session_open(BreakCombatSession *session,
                               BreakConnectionKey connection, Entity shooter) {
    if (!session || !session->manager || connection == 0u || !entity_valid(shooter) ||
        find_slot(session, connection) ||
        break_session_manager_state(session->manager, connection) != BREAK_SESSION_AUTHENTICATED) {
        return false;
    }
    BreakNetEntityId shooter_id = 0u;
    i32 health = 0;
    if (!entity_id(session, shooter, &shooter_id) ||
        break_kernel_combat_health(session->kernel, shooter, &health) != BREAK_KERNEL_OK) {
        return false;
    }
    for (usize i = 0u; i < session->max_connections; ++i) {
        BreakCombatSlot *slot = &session->slots[i];
        if (slot->used) continue;
        memset(slot, 0, sizeof(*slot));
        slot->used = true;
        slot->connection = connection;
        slot->shooter = shooter;
        slot->shooter_id = shooter_id;
        break_replay_window_init(&slot->replay);
        return true;
    }
    return false;
}

bool break_combat_session_close(BreakCombatSession *session,
                                BreakConnectionKey connection) {
    BreakCombatSlot *slot = find_slot(session, connection);
    if (!slot) return false;
    memset(slot, 0, sizeof(*slot));
    return true;
}

static bool emit_event(BreakCombatSession *session, BreakCombatEventKind kind,
                       const BreakCombatSlot *slot, const BreakCombatFireRequest *request,
                       const BreakKernelCombatShot *shot) {
    if (session->next_event_id == UINT64_MAX) return false;
    BreakCombatEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = kind;
    event.level_generation = session->level_generation;
    event.event_id = ++session->next_event_id;
    event.transaction = kind == BREAK_COMBAT_EVENT_SHOT ? shot->fire.sequence
                                                        : shot->damage.transaction;
    event.source = slot->shooter_id;
    event.target = shot->has_hit ? session->hit_target_id : 0u;
    event.weapon_id = shot->fire.weapon_id;
    event.health = shot->has_hit ? shot->damage.health : 0;
    event.prediction_handle = request->prediction_handle;
    if (shot->has_hit && shot->hit_error == BREAK_KERNEL_OK) {
        event.flags = BREAK_COMBAT_EVENT_FLAG_HIT;
        event.hit_distance = shot->hit.distance;
        event.hit_point = shot->hit.point;
    }
    if (session->emit) session->emit(session->emit_user, &event);
    return true;
}

u32 break_combat_session_pump(BreakCombatSession *session, u32 budget) {
    if (!session || budget == 0u || session->in_pump) return 0u;
    session->in_pump = true;
    u32 processed = 0u;
    for (usize i = 0u; i < session->max_connections && processed < budget; ++i) {
        BreakCombatSlot *slot = &session->slots[i];
        while (slot->used && slot->count != 0u && processed < budget) {
            BreakCombatFireRequest request = slot->queue[slot->head];
            slot->head = (slot->head + 1u) % BREAK_COMBAT_QUEUE_CAPACITY;
            slot->count--;
            BreakReplayResult replay = break_replay_window_check(&slot->replay, request.sequence);
            if (replay != BREAK_REPLAY_OK) {
                if (replay == BREAK_REPLAY_DUPLICATE) session->stats.duplicates++;
                else session->stats.rejected++;
                continue;
            }
            BreakNetEntityId shooter_id = 0u;
            if (request.level_generation != session->level_generation ||
                !entity_id(session, slot->shooter, &shooter_id) || shooter_id != slot->shooter_id) {
                session->stats.rejected++;
                continue;
            }
            BreakKernelCombatHitProvider provider = {session, raycast_with_identity};
            BreakKernelCombatShot shot;
            if (break_kernel_combat_fire(session->kernel, slot->shooter, request.origin,
                                         request.direction, request.max_distance,
                                         request.view_tick, &provider, &shot) != BREAK_KERNEL_OK) {
                session->stats.rejected++;
                continue;
            }
            (void)break_replay_window_check_and_mark(&slot->replay, request.sequence);
            session->stats.accepted++;
            processed++;
            (void)emit_event(session, BREAK_COMBAT_EVENT_SHOT, slot, &request, &shot);
            if (shot.has_hit && shot.hit_error == BREAK_KERNEL_OK &&
                shot.damage.health != shot.damage.previous_health) {
                (void)emit_event(session, BREAK_COMBAT_EVENT_DAMAGE, slot, &request, &shot);
                if (shot.damage.died) {
                    (void)emit_event(session, BREAK_COMBAT_EVENT_DEATH, slot, &request, &shot);
                }
            }
        }
    }
    session->in_pump = false;
    return processed;
}

BreakNetSendResult break_combat_session_publish(BreakCombatSession *session,
                                                BreakConnectionKey recipient,
                                                const BreakCombatEvent *event) {
    if (!session || !session->reactor || !event || !find_slot(session, recipient) ||
        event->level_generation != session->level_generation) return BREAK_NET_SEND_INVALID;
    u8 bytes[BREAK_COMBAT_EVENT_BYTES];
    if (break_combat_event_encode(event, bytes, sizeof(bytes)) != BREAK_COMBAT_WIRE_OK) {
        return BREAK_NET_SEND_INVALID;
    }
    BreakNetSendResult result = break_net_reactor_send(
        session->reactor, recipient, BREAK_NET_MESSAGE_ID_COMBAT_EVENT,
        BREAK_COMBAT_WIRE_VERSION, bytes, sizeof(bytes));
    if (result == BREAK_NET_SEND_OK) session->stats.events_sent++;
    else session->stats.send_failed++;
    return result;
}

u32 break_combat_session_publish_all(BreakCombatSession *session,
                                     const BreakCombatEvent *event) {
    if (!session || !event) return 0u;
    u32 sent = 0u;
    for (usize i = 0u; i < session->max_connections; ++i) {
        if (session->slots[i].used &&
            break_combat_session_publish(session, session->slots[i].connection, event) ==
                BREAK_NET_SEND_OK) sent++;
    }
    return sent;
}

bool break_combat_session_rebaseline(BreakCombatSession *session,
                                     BreakKernel *kernel, u64 level_generation) {
    if (!session || !kernel || level_generation == 0u || session->in_pump) return false;
    memset(session->slots, 0, session->max_connections * sizeof(*session->slots));
    session->kernel = kernel;
    session->level_generation = level_generation;
    return true;
}

void break_combat_session_stats(const BreakCombatSession *session,
                                BreakCombatSessionStats *out) {
    if (!out) return;
    if (!session) memset(out, 0, sizeof(*out));
    else *out = session->stats;
}
