#include <network/break_combat_session.h>
#include <network/break_replay_window.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define BREAK_COMBAT_MAX_CONNECTIONS 4096u

typedef struct {
    bool used;
    BreakConnectionKey connection;
    Entity shooter;
    BreakNetEntityId shooter_id;
    BreakReplayWindow replay;
    BreakCombatFireRequest queue[BREAK_COMBAT_FIRE_QUEUE_CAPACITY];
    u32 head;
    u32 count;
} BreakCombatSlot;

typedef struct {
    bool used;
    u64 projectile_id;
    BreakNetEntityId source_id;
    BreakCombatFireRequest request;
} PendingProjectile;

struct BreakCombatSession {
    BreakNetReactor *reactor;
    BreakKernel *kernel;
    BreakKernelCombatHitProvider hit_provider;
    BreakNetEntityMap *entities;
    u32 world_key;
    BreakCombatSessionEmitFn emit;
    void *emit_user;
    BreakCombatSessionProjectileEmitFn emit_projectile;
    void *emit_projectile_user;
    BreakCombatSessionOriginFn shooter_origin;
    void *origin_user;
    BreakSessionManager *manager;
    BreakCombatSlot *slots;
    usize max_connections;
    u64 level_generation;
    u64 next_event_id;
    BreakNetEntityId hit_target_id;
    BreakCombatSessionStats stats;
    BreakCombatProjectileConfig projectile;
    PendingProjectile *pending;
    u32 pending_capacity;
    bool in_pump;
    bool in_advance;
    u64 spread_state;
    BreakCombatSessionVelocityFn shooter_velocity;
    void *shooter_velocity_user;
    BreakCombatSessionInAirFn shooter_in_air;
    void *shooter_in_air_user;
    BreakCombatSessionSpreadStateFn shooter_spread_state;
    void *shooter_spread_state_user;
};

static bool finite_vec3_local(Vec3 v) {
    return isfinite(v.e[0]) && isfinite(v.e[1]) && isfinite(v.e[2]);
}

/* splitmix64; the top 24 bits map to the closed interval [0,1] like the
 * reference Random(). */
static f32 spread_random(BreakCombatSession *session) {
    u64 z = (session->spread_state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    z ^= z >> 31;
    return (f32)(z >> 40) / 16777215.0f;
}

/* CSingle::NetShoot: dir = ApplySpread(dir, GetSpread()). Zero spread
 * draws nothing and keeps the direction. A failing or non-finite in-air
 * callback fails before anything is drawn. */
static bool apply_weapon_spread(BreakCombatSession *session, Entity shooter,
                                Vec3 shooter_velocity, Vec3 *direction) {
    f32 spread = 0.0f;
    f32 in_air = 0.0f;
    if (session->shooter_in_air &&
        (session->shooter_in_air(session->shooter_in_air_user, shooter, &in_air) !=
             BREAK_KERNEL_OK ||
         !isfinite(in_air) || in_air < 0.0f)) {
        return false;
    }
    BreakKernelSpreadInput input;
    memset(&input, 0, sizeof(input));
    input.velocity = shooter_velocity;
    input.in_air_seconds = in_air;
    if (session->shooter_spread_state) {
        BreakCombatSpreadState state;
        memset(&state, 0, sizeof(state));
        if (session->shooter_spread_state(session->shooter_spread_state_user, shooter, &state) !=
            BREAK_KERNEL_OK) {
            return false;
        }
        input.angular_velocity = state.angular_velocity;
        input.stance = state.stance;
        input.in_vehicle = state.in_vehicle;
        input.zero_g = state.zero_g;
    }
    if (break_kernel_weapon_spread_full(session->kernel, shooter, &input, &spread) !=
        BREAK_KERNEL_OK) {
        return false;
    }
    if (spread == 0.0f) return true;
    f32 rx = spread_random(session) - 0.5f;
    f32 rz = spread_random(session) - 0.5f;
    return break_kernel_apply_spread(*direction, spread, rx, rz, direction) == BREAK_KERNEL_OK;
}

/* Only the part of the shooter's velocity along the firing direction is
 * inherited, and never backwards: v * max(0, dot(normalize(v), dir)). A
 * shooter slower than 0.1 m/s inherits nothing. */
static Vec3 firing_velocity(Vec3 shooter_velocity, Vec3 direction) {
    if (vec3_dot(shooter_velocity, shooter_velocity) <= 0.01f) return vec3(0, 0, 0);
    Vec3 unit = vec3_normalize(direction);
    f32 dot = vec3_dot(vec3_normalize(shooter_velocity), unit);
    if (!(dot > 0.0f)) return vec3(0, 0, 0);
    return vec3_scale(shooter_velocity, dot);
}

static bool resolve_server_aim(BreakCombatSession *session, Entity shooter,
                               const BreakCombatFireRequest *request,
                               Vec3 *out_origin, Vec3 *out_direction, f32 *out_length) {
    Vec3 server_origin;
    if (session->shooter_origin(session->origin_user, shooter, &server_origin) !=
            BREAK_KERNEL_OK ||
        !finite_vec3_local(server_origin)) {
        return false;
    }
    Vec3 unit = vec3_normalize(request->direction);
    if (unit.e[0] == 0.0f && unit.e[1] == 0.0f && unit.e[2] == 0.0f) return false;
    if (request->max_distance == 0.0f) return false;
    Vec3 claimed = vec3_add(request->origin, vec3_scale(unit, request->max_distance));
    Vec3 delta = vec3_sub(claimed, server_origin);
    f32 length = vec3_len(delta);
    if (!finite_vec3_local(claimed) || !isfinite(length) || length <= 0.0f) return false;
    *out_origin = server_origin;
    *out_direction = vec3_scale(delta, 1.0f / length);
    *out_length = length;
    return true;
}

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

static bool projectile_config_valid(const BreakCombatProjectileConfig *config,
                                    const BreakKernel *kernel, u32 *out_capacity) {
    if (!config) {
        *out_capacity = 0u;
        return true;
    }
    if (!config->system || break_kernel_projectile_kernel(config->system) != kernel ||
        !isfinite(config->speed) || config->speed <= 0.0f ||
        !isfinite(config->speed_scale) || config->speed_scale <= 0.0f ||
        !isfinite(config->lifetime) || config->lifetime <= 0.0f ||
        !isfinite(config->lifetime * 1000.0f) || config->lifetime * 1000.0f < 1.0f) {
        return false;
    }
    u32 capacity = break_kernel_projectile_capacity(config->system);
    u32 active = 0u;
    if (capacity == 0u || capacity > BREAK_KERNEL_PROJECTILE_MAX_CAPACITY ||
        break_kernel_projectile_active_count(config->system, &active) != BREAK_KERNEL_OK) {
        return false;
    }
    *out_capacity = capacity;
    return true;
}

static PendingProjectile *find_pending(BreakCombatSession *session, u64 projectile_id) {
    for (u32 i = 0u; i < session->pending_capacity; ++i) {
        if (session->pending[i].used && session->pending[i].projectile_id == projectile_id) {
            return &session->pending[i];
        }
    }
    return NULL;
}

static PendingProjectile *find_pending_free(BreakCombatSession *session) {
    for (u32 i = 0u; i < session->pending_capacity; ++i) {
        if (!session->pending[i].used) return &session->pending[i];
    }
    return NULL;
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
        u32 index = (slot->head + i) % BREAK_COMBAT_FIRE_QUEUE_CAPACITY;
        if (slot->queue[index].sequence == request.sequence) {
            session->stats.duplicates++;
            return true;
        }
    }
    if (slot->count == BREAK_COMBAT_FIRE_QUEUE_CAPACITY) {
        session->stats.rejected++;
        return false;
    }
    u32 tail = (slot->head + slot->count) % BREAK_COMBAT_FIRE_QUEUE_CAPACITY;
    slot->queue[tail] = request;
    slot->count++;
    return true;
}

BreakCombatSession *break_combat_session_create(const BreakCombatSessionConfig *config) {
    if (!config || !config->kernel || !config->hit_provider.raycast || !config->entities ||
        config->max_connections == 0u || config->max_connections > BREAK_COMBAT_MAX_CONNECTIONS ||
        config->level_generation == 0u) return NULL;
    u32 pending_capacity = 0u;
    if (!projectile_config_valid(config->projectile, config->kernel, &pending_capacity)) {
        return NULL;
    }
    BreakCombatSession *session = (BreakCombatSession *)calloc(1u, sizeof(*session));
    if (!session) return NULL;
    session->slots = (BreakCombatSlot *)calloc(config->max_connections, sizeof(*session->slots));
    if (!session->slots) {
        free(session);
        return NULL;
    }
    if (pending_capacity != 0u) {
        session->pending = (PendingProjectile *)calloc(pending_capacity, sizeof(*session->pending));
        if (!session->pending) {
            free(session->slots);
            free(session);
            return NULL;
        }
    }
    session->reactor = config->reactor;
    session->kernel = config->kernel;
    session->hit_provider = config->hit_provider;
    session->entities = config->entities;
    session->world_key = config->world_key;
    session->emit = config->emit;
    session->emit_user = config->emit_user;
    session->emit_projectile = config->emit_projectile;
    session->emit_projectile_user = config->emit_projectile_user;
    session->shooter_origin = config->shooter_origin;
    session->origin_user = config->origin_user;
    session->spread_state = config->spread_seed;
    session->shooter_velocity = config->shooter_velocity;
    session->shooter_velocity_user = config->shooter_velocity_user;
    session->shooter_in_air = config->shooter_in_air;
    session->shooter_in_air_user = config->shooter_in_air_user;
    session->shooter_spread_state = config->shooter_spread_state;
    session->shooter_spread_state_user = config->shooter_spread_state_user;
    session->max_connections = config->max_connections;
    session->level_generation = config->level_generation;
    session->pending_capacity = pending_capacity;
    if (config->projectile) session->projectile = *config->projectile;
    return session;
}

void break_combat_session_destroy(BreakCombatSession *session) {
    if (!session) return;
    free(session->pending);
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
        find_slot(session, connection) || session->in_pump || session->in_advance ||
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
    if (!slot || session->in_pump || session->in_advance) return false;
    memset(slot, 0, sizeof(*slot));
    return true;
}

static bool allocate_event_id(BreakCombatSession *session, u64 *out) {
    if (!session || !out || session->next_event_id == UINT64_MAX) return false;
    *out = ++session->next_event_id;
    return true;
}

static bool emit_event(BreakCombatSession *session, BreakCombatEventKind kind,
                       BreakNetEntityId source_id, const BreakCombatFireRequest *request,
                       const BreakKernelCombatShot *shot) {
    BreakCombatEvent event;
    memset(&event, 0, sizeof(event));
    if (!allocate_event_id(session, &event.event_id)) return false;
    event.kind = kind;
    event.level_generation = session->level_generation;
    event.transaction = kind == BREAK_COMBAT_EVENT_SHOT ? shot->fire.sequence
                                                        : shot->damage.transaction;
    event.source = source_id;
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

BreakKernelError break_combat_session_revive(BreakCombatSession *session, Entity source,
                                             Entity target) {
    if (!session) return BREAK_KERNEL_INVALID;
    BreakNetEntityId target_id = 0u;
    BreakNetEntityId source_id = 0u;
    if (!entity_id(session, target, &target_id) || !entity_id(session, source, &source_id)) {
        return BREAK_KERNEL_STALE;
    }
    if (session->next_event_id == UINT64_MAX) return BREAK_KERNEL_OVERLOAD;
    BreakKernelDamageResult revived;
    BreakKernelError result = break_kernel_combat_revive(session->kernel, target, &revived);
    if (result != BREAK_KERNEL_OK) return result;
    result = break_kernel_inventory_clear(session->kernel, target);
    if (result != BREAK_KERNEL_OK) return result;
    BreakCombatEvent event;
    memset(&event, 0, sizeof(event));
    (void)allocate_event_id(session, &event.event_id);
    event.kind = BREAK_COMBAT_EVENT_REVIVE;
    event.level_generation = session->level_generation;
    event.transaction = revived.transaction;
    event.source = source_id;
    event.target = target_id;
    event.health = revived.health;
    if (session->emit) session->emit(session->emit_user, &event);
    return BREAK_KERNEL_OK;
}

static void emit_projectile_spawn(
    BreakCombatSession *session, BreakNetEntityId source_id,
    const BreakCombatFireRequest *request, const BreakKernelCombatShot *shot,
    Vec3 inherited_velocity) {
    if (!session->emit_projectile || !session->projectile.system) return;
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_SPAWN;
    event.retirement = BREAK_PROJECTILE_RETIRE_NONE;
    event.weapon_id = shot->fire.weapon_id;
    event.projectile_id = shot->fire.sequence;
    event.level_generation = session->level_generation;
    event.owner_id = source_id;
    event.initial_position = request->origin;
    event.initial_direction = request->direction;
    event.inherited_velocity = inherited_velocity;
    if (!allocate_event_id(session, &event.event_id)) return;
    session->emit_projectile(session->emit_projectile_user, &event);
}

static void emit_impact(BreakCombatSession *session, BreakNetEntityId source_id,
                        const BreakCombatFireRequest *request,
                        const BreakKernelCombatShot *shot) {
    if (!shot->has_hit || shot->hit_error != BREAK_KERNEL_OK ||
        shot->damage.health == shot->damage.previous_health) {
        return;
    }
    (void)emit_event(session, BREAK_COMBAT_EVENT_DAMAGE, source_id, request, shot);
    if (shot->damage.died) {
        (void)emit_event(session, BREAK_COMBAT_EVENT_DEATH, source_id, request, shot);
    }
}

static void emit_projectile_retire(
    BreakCombatSession *session, u64 projectile_id,
    BreakKernelProjectileCompletion completion) {
    if (!session->emit_projectile) return;
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_RETIRE;
    event.projectile_id = projectile_id;
    event.level_generation = session->level_generation;
    if (completion == BREAK_KERNEL_PROJECTILE_IMPACT) {
        event.retirement = BREAK_PROJECTILE_RETIRE_IMPACT;
    } else if (completion == BREAK_KERNEL_PROJECTILE_BLOCKED) {
        event.retirement = BREAK_PROJECTILE_RETIRE_BLOCKED;
    } else if (completion == BREAK_KERNEL_PROJECTILE_EXPIRED) {
        event.retirement = BREAK_PROJECTILE_RETIRE_EXPIRED;
    } else {
        return;
    }
    if (!allocate_event_id(session, &event.event_id)) return;
    session->emit_projectile(session->emit_projectile_user, &event);
}

static void complete_projectile(void *user, u64 projectile_id,
                                BreakKernelProjectileCompletion completion,
                                const BreakKernelCombatShot *shot) {
    BreakCombatSession *session = (BreakCombatSession *)user;
    PendingProjectile *pending = find_pending(session, projectile_id);
    if (!pending) {
        session->stats.projectile_errors++;
        return;
    }
    if (completion == BREAK_KERNEL_PROJECTILE_IMPACT) {
        if (!shot || !shot->has_hit || shot->hit_error != BREAK_KERNEL_OK) {
            session->stats.projectile_errors++;
            return;
        }
        emit_impact(session, pending->source_id, &pending->request, shot);
    }
    emit_projectile_retire(session, projectile_id, completion);
    memset(pending, 0, sizeof(*pending));
}

u32 break_combat_session_pump_at(BreakCombatSession *session, u32 budget,
                                 u64 current_tick, u64 frame_start_ns) {
    if (!session || budget == 0u || session->in_pump || session->in_advance) return 0u;
    if (session->projectile.system && current_tick == 0u) return 0u;
    session->in_pump = true;
    u32 processed = 0u;
    for (usize i = 0u; i < session->max_connections && processed < budget; ++i) {
        BreakCombatSlot *slot = &session->slots[i];
        while (slot->used && slot->count != 0u && processed < budget) {
            BreakCombatFireRequest request = slot->queue[slot->head];
            slot->head = (slot->head + 1u) % BREAK_COMBAT_FIRE_QUEUE_CAPACITY;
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
            BreakKernelCombatShot shot;
            BreakKernelError result;
            f32 authoritative_max = 0.0f;
            result = break_kernel_weapon_max_distance(session->kernel, slot->shooter,
                                                      &authoritative_max);
            if (result != BREAK_KERNEL_OK) {
                session->stats.rejected++;
                continue;
            }
            if (authoritative_max > 0.0f && request.max_distance > authoritative_max) {
                request.max_distance = authoritative_max;
            }
            Vec3 inherited_velocity = vec3(0, 0, 0);
            if (session->projectile.system) {
                if (session->shooter_origin) {
                    Vec3 server_origin;
                    Vec3 server_direction;
                    f32 claimed_length = 0.0f;
                    if (!resolve_server_aim(session, slot->shooter, &request, &server_origin,
                                            &server_direction, &claimed_length)) {
                        session->stats.rejected++;
                        continue;
                    }
                    request.origin = server_origin;
                    request.direction = server_direction;
                }
                PendingProjectile *pending = find_pending_free(session);
                u32 active = 0u;
                if (!pending ||
                    break_kernel_projectile_active_count(session->projectile.system, &active) !=
                        BREAK_KERNEL_OK ||
                    active >= break_kernel_projectile_capacity(session->projectile.system)) {
                    session->stats.rejected++;
                    continue;
                }
                Vec3 shooter_velocity = vec3(0, 0, 0);
                if (session->projectile.inherited_velocity) {
                    result = session->projectile.inherited_velocity(
                        session->projectile.velocity_user, slot->shooter, &shooter_velocity);
                    if (result != BREAK_KERNEL_OK || !finite_vec3_local(shooter_velocity)) {
                        session->stats.rejected++;
                        continue;
                    }
                }
                if (!apply_weapon_spread(session, slot->shooter, shooter_velocity,
                                         &request.direction)) {
                    session->stats.rejected++;
                    continue;
                }
                inherited_velocity = firing_velocity(shooter_velocity, request.direction);
                BreakKernelProjectileLaunch launch = {
                    slot->shooter, request.origin, request.direction, inherited_velocity,
                    session->projectile.speed, session->projectile.speed_scale,
                    session->projectile.lifetime, frame_start_ns
                };
                result = break_kernel_projectile_fire(session->projectile.system, &launch, &shot);
                if (result != BREAK_KERNEL_OK) {
                    session->stats.rejected++;
                    continue;
                }
                pending->used = true;
                pending->projectile_id = shot.fire.sequence;
                pending->source_id = slot->shooter_id;
                pending->request = request;
                session->stats.projectiles_launched++;
                session->stats.last_projectile_id = pending->projectile_id;
            } else {
                Vec3 origin = request.origin;
                Vec3 direction = request.direction;
                f32 max_distance = request.max_distance;
                if (session->shooter_origin) {
                    if (!resolve_server_aim(session, slot->shooter, &request, &origin,
                                            &direction, &max_distance)) {
                        session->stats.rejected++;
                        continue;
                    }
                }
                if (authoritative_max > 0.0f && max_distance > authoritative_max) {
                    max_distance = authoritative_max;
                }
                Vec3 shooter_velocity = vec3(0, 0, 0);
                if (session->shooter_velocity &&
                    (session->shooter_velocity(session->shooter_velocity_user, slot->shooter,
                                               &shooter_velocity) != BREAK_KERNEL_OK ||
                     !finite_vec3_local(shooter_velocity))) {
                    session->stats.rejected++;
                    continue;
                }
                if (!apply_weapon_spread(session, slot->shooter, shooter_velocity, &direction)) {
                    session->stats.rejected++;
                    continue;
                }
                BreakKernelCombatHitProvider provider = {session, raycast_with_identity};
                result = break_kernel_combat_fire(session->kernel, slot->shooter, origin,
                                                  direction, max_distance,
                                                  request.view_tick, &provider, &shot);
                if (result != BREAK_KERNEL_OK) {
                    session->stats.rejected++;
                    continue;
                }
            }
            (void)break_replay_window_check_and_mark(&slot->replay, request.sequence);
            session->stats.accepted++;
            processed++;
            emit_projectile_spawn(session, slot->shooter_id, &request, &shot, inherited_velocity);
            (void)emit_event(session, BREAK_COMBAT_EVENT_SHOT, slot->shooter_id, &request, &shot);
            emit_impact(session, slot->shooter_id, &request, &shot);
        }
    }
    session->in_pump = false;
    return processed;
}

u32 break_combat_session_pump(BreakCombatSession *session, u32 budget) {
    return break_combat_session_pump_at(session, budget, 0u, 0u);
}

BreakKernelError break_combat_session_advance(
    BreakCombatSession *session, f32 dt, u64 current_tick, u64 frame_start_ns) {
    if (!session) return BREAK_KERNEL_INVALID;
    if (!session->projectile.system || session->in_pump || session->in_advance) {
        return BREAK_KERNEL_REJECTED;
    }
    session->in_advance = true;
    BreakKernelCombatHitProvider provider = {session, raycast_with_identity};
    BreakKernelProjectileTickResult result;
    BreakKernelError status = break_kernel_projectile_advance(
        session->projectile.system, dt, current_tick, frame_start_ns, &provider,
        complete_projectile, session, &result);
    session->in_advance = false;
    if (status != BREAK_KERNEL_OK) return status;
    session->stats.projectile_impacts += result.impacts;
    session->stats.projectile_blocked += result.blocked;
    session->stats.projectile_expired += result.expired;
    session->stats.projectile_errors += result.errors;
    return result.first_error;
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

BreakNetSendResult break_combat_session_publish_projectile(
    BreakCombatSession *session, BreakConnectionKey recipient,
    const BreakProjectileReplicaEvent *event) {
    if (!session || !session->reactor || !event || !find_slot(session, recipient) ||
        event->level_generation != session->level_generation) return BREAK_NET_SEND_INVALID;
    u8 bytes[BREAK_PROJECTILE_WIRE_BYTES];
    if (break_projectile_replica_encode(event, bytes, sizeof(bytes)) != BREAK_PROJECTILE_WIRE_OK) {
        return BREAK_NET_SEND_INVALID;
    }
    BreakNetSendResult result = break_net_reactor_send(
        session->reactor, recipient, BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA,
        BREAK_PROJECTILE_WIRE_VERSION, bytes, sizeof(bytes));
    if (result == BREAK_NET_SEND_OK) session->stats.projectile_events_sent++;
    else session->stats.projectile_send_failed++;
    return result;
}

u32 break_combat_session_publish_projectile_all(
    BreakCombatSession *session, const BreakProjectileReplicaEvent *event) {
    if (!session || !event) return 0u;
    u32 sent = 0u;
    for (usize i = 0u; i < session->max_connections; ++i) {
        if (session->slots[i].used &&
            break_combat_session_publish_projectile(session, session->slots[i].connection, event) ==
                BREAK_NET_SEND_OK) sent++;
    }
    return sent;
}

bool break_combat_session_rebaseline_projectile(
    BreakCombatSession *session, BreakKernel *kernel, u64 level_generation,
    const BreakCombatProjectileConfig *projectile) {
    if (!session || !kernel || level_generation == 0u || session->in_pump || session->in_advance) {
        return false;
    }
    u32 new_capacity = 0u;
    if (!projectile_config_valid(projectile, kernel, &new_capacity)) return false;
    if (session->projectile.system) {
        u32 active = 0u;
        if (break_kernel_projectile_active_count(session->projectile.system, &active) !=
            BREAK_KERNEL_OK) {
            return false;
        }
    }
    PendingProjectile *new_pending = NULL;
    bool resize = new_capacity != session->pending_capacity;
    if (resize && new_capacity != 0u) {
        new_pending = (PendingProjectile *)calloc(new_capacity, sizeof(*new_pending));
        if (!new_pending) return false;
    }
    if (session->projectile.system &&
        break_kernel_projectile_clear(session->projectile.system) != BREAK_KERNEL_OK) {
        free(new_pending);
        return false;
    }
    if (projectile && projectile->system != session->projectile.system &&
        break_kernel_projectile_clear(projectile->system) != BREAK_KERNEL_OK) {
        free(new_pending);
        return false;
    }
    memset(session->slots, 0, session->max_connections * sizeof(*session->slots));
    if (resize) {
        free(session->pending);
        session->pending = new_pending;
        session->pending_capacity = new_capacity;
    } else if (session->pending) {
        memset(session->pending, 0, session->pending_capacity * sizeof(*session->pending));
    }
    session->kernel = kernel;
    session->level_generation = level_generation;
    session->hit_target_id = 0u;
    memset(&session->projectile, 0, sizeof(session->projectile));
    if (projectile) session->projectile = *projectile;
    return true;
}

bool break_combat_session_rebaseline(BreakCombatSession *session,
                                     BreakKernel *kernel, u64 level_generation) {
    return break_combat_session_rebaseline_projectile(session, kernel, level_generation, NULL);
}

void break_combat_session_stats(const BreakCombatSession *session,
                                BreakCombatSessionStats *out) {
    if (!out) return;
    if (!session) memset(out, 0, sizeof(*out));
    else *out = session->stats;
}
