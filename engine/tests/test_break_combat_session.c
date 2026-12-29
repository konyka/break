#include "test_framework.h"

#include <kernel/break_kernel_combat.h>
#include <network/break_combat_session.h>
#include <network/break_net_message.h>
#include <network/break_projectile_replica.h>

#include <snow/acceptor.h>
#include <snow/endpoint.h>

#define CONNECTION 11u
#define LEVEL 7u
#define WORLD_KEY 1u
#define TRACE_SHOT 1u
#define TRACE_DAMAGE 2u
#define TRACE_DEATH 3u
#define TRACE_PROJECTILE_SPAWN 4u
#define TRACE_PROJECTILE_RETIRE 5u

typedef struct {
    BreakCombatEvent values[16];
    u32 count;
    BreakCombatSession *session;
    u32 nested_calls;
    u32 nested_processed;
    bool reenter_pump;
    bool reenter_advance;
    u32 nested_advance_count;
    BreakKernelError nested_advance_results[2];
} EmittedEvents;

typedef struct {
    BreakProjectileReplicaEvent values[16];
    u32 count;
} EmittedProjectiles;

typedef struct {
    SnowAcceptor *acceptor;
    BreakNetReactor *reactor;
} Transport;

static bool transport_start(Transport *transport) {
    BreakNetReactorConfig config = {BREAK_NET_DRIVE_STEP, 0, 4u, 1000, 1000u, 1u, false};
    SnowEndpoint *endpoint = NULL;
    memset(transport, 0, sizeof(*transport));
    if (SnowEndpointCreate(&endpoint) != SNOW_OK ||
        SnowEndpointSetHost(endpoint, "127.0.0.1") != SNOW_OK ||
        SnowEndpointSetPort(endpoint, 0) != SNOW_OK ||
        SnowAcceptorCreate(endpoint, &transport->acceptor) != SNOW_OK) {
        SnowEndpointDestroy(endpoint);
        return false;
    }
    SnowEndpointDestroy(endpoint);
    if (SnowAcceptorBind(transport->acceptor, 1) != SNOW_OK) return false;
    transport->reactor = break_net_reactor_create(&config);
    return transport->reactor &&
           break_net_reactor_set_acceptor(transport->reactor, transport->acceptor) &&
           break_net_reactor_start(transport->reactor);
}

static void transport_stop(Transport *transport) {
    if (transport->reactor) {
        (void)break_net_reactor_stop(transport->reactor, 1000u);
        break_net_reactor_destroy(transport->reactor);
    }
    if (transport->acceptor) SnowAcceptorDestroy(transport->acceptor);
    memset(transport, 0, sizeof(*transport));
}

typedef struct Fixture Fixture;

struct Fixture {
    World *world;
    BreakKernel *kernel;
    BreakNetEntityMap *entities;
    BreakSessionManager *manager;
    BreakCombatSession *session;
    BreakKernelProjectileSystem *projectiles;
    Entity shooter;
    Entity target;
    BreakNetEntityId shooter_id;
    BreakNetEntityId target_id;
    Vec3 inherited_velocity;
    f32 damage_drop_per_meter;
    f32 damage_drop_min_distance;
    bool velocity_fails;
    bool block_hit;
    bool range_sensitive_hit;
    EmittedEvents emitted;
    EmittedProjectiles replicas;
    u8 trace[32];
    u32 trace_count;
    bool replica_reenter;
    u32 replica_nested_processed;
    u32 replica_nested_advance_count;
    BreakKernelError replica_nested_advance[2];
    Vec3 server_origin;
    bool origin_fails;
    bool origin_nan;
    u32 origin_calls;
    Vec3 ray_origin;
    Vec3 ray_direction;
    f32 ray_max_distance;
    u32 ray_calls;
    u32 velocity_calls;
    f32 spread_min;
    f32 spread_attack;
    f32 spread_speed_m;
    f32 spread_jump_m;
    u64 spread_seed;
    f32 in_air_seconds;
    bool in_air_fails;
    u32 in_air_calls;
    BreakCombatSpreadState spread_state;
    bool spread_state_fails;
    u32 spread_state_calls;
};

/* Spread weapon settings for the next fixture init; all zero by default. */
static struct {
    f32 minimum;
    f32 attack;
    f32 speed_m;
    u64 seed;
    bool hitscan_velocity;
    f32 jump_m;
    bool in_air;
    f32 rotation_m;
    f32 crouch_m;
    bool state;
} g_spread;

static Entity spawn_actor(BreakKernel *kernel) {
    ComponentType component = BREAK_KERNEL_POSITION_COMPONENT;
    BreakKernelClassDesc desc = {"pawn", &component, 1u, NULL};
    u32 class_id = 0u;
    Entity entity = ENTITY_NULL;
    BreakKernelError registered = break_kernel_register_class(kernel, &desc, &class_id);
    if (registered == BREAK_KERNEL_REJECTED) {
        class_id = 1u;
    } else if (registered != BREAK_KERNEL_OK) {
        return ENTITY_NULL;
    }
    BreakKernelSpawn spawn;
    memset(&spawn, 0, sizeof(spawn));
    spawn.class_id = class_id;
    if (break_kernel_spawn(kernel, &spawn, &entity) != BREAK_KERNEL_OK) return ENTITY_NULL;
    return entity;
}

static BreakKernelError target_raycast(void *user, Entity shooter, Vec3 origin,
                                       Vec3 direction, f32 max_distance, u64 view_tick,
                                       BreakKernelCombatHit *out_hit) {
    Entity target = *(Entity *)user;
    (void)shooter;
    (void)origin;
    (void)direction;
    (void)max_distance;
    (void)view_tick;
    memset(out_hit, 0, sizeof(*out_hit));
    out_hit->target = target;
    out_hit->point = vec3(0.0f, 0.0f, 5.0f);
    out_hit->distance = 5.0f;
    return BREAK_KERNEL_OK;
}

static BreakKernelError projectile_scene_raycast(
    void *user, Entity shooter, Vec3 origin, Vec3 direction, f32 max_distance,
    u64 view_tick, BreakKernelCombatHit *out_hit) {
    Fixture *fixture = (Fixture *)user;
    fixture->ray_calls++;
    fixture->ray_origin = origin;
    fixture->ray_direction = direction;
    fixture->ray_max_distance = max_distance;
    if (fixture->range_sensitive_hit && max_distance < 5.0f) {
        memset(out_hit, 0, sizeof(*out_hit));
        return BREAK_KERNEL_OK;
    }
    if (fixture->block_hit) {
        memset(out_hit, 0, sizeof(*out_hit));
        out_hit->blocked = true;
        return BREAK_KERNEL_OK;
    }
    return target_raycast(&fixture->target, shooter, origin, direction,
                          max_distance, view_tick, out_hit);
}

static BreakKernelError fixture_origin(void *user, Entity shooter, Vec3 *out_origin) {
    Fixture *fixture = (Fixture *)user;
    fixture->origin_calls++;
    if (!out_origin || !entity_valid(shooter)) return BREAK_KERNEL_INVALID;
    if (fixture->origin_fails) return BREAK_KERNEL_FAILED;
    *out_origin = fixture->origin_nan ? vec3(NAN, 0.0f, 0.0f) : fixture->server_origin;
    return BREAK_KERNEL_OK;
}

static BreakKernelError recording_raycast(void *user, Entity shooter, Vec3 origin,
                                          Vec3 direction, f32 max_distance, u64 view_tick,
                                          BreakKernelCombatHit *out_hit) {
    Fixture *fixture = (Fixture *)user;
    fixture->ray_calls++;
    fixture->ray_origin = origin;
    fixture->ray_direction = direction;
    fixture->ray_max_distance = max_distance;
    if (origin.e[2] < 0.0f) {
        memset(out_hit, 0, sizeof(*out_hit));
        out_hit->blocked = true;
        return BREAK_KERNEL_OK;
    }
    return target_raycast(&fixture->target, shooter, origin, direction,
                          max_distance, view_tick, out_hit);
}

static void trace_emit(Fixture *fixture, u8 kind) {
    if (fixture->trace_count < 32u) fixture->trace[fixture->trace_count] = kind;
    fixture->trace_count++;
}

static void record_projectile(void *user, const BreakProjectileReplicaEvent *event) {
    Fixture *fixture = (Fixture *)user;
    if (fixture->replicas.count < 16u) {
        fixture->replicas.values[fixture->replicas.count] = *event;
    }
    fixture->replicas.count++;
    trace_emit(fixture, event->kind == BREAK_PROJECTILE_REPLICA_SPAWN
                            ? TRACE_PROJECTILE_SPAWN : TRACE_PROJECTILE_RETIRE);
    if (fixture->replica_reenter) {
        fixture->replica_nested_processed += break_combat_session_pump(fixture->session, 8u);
        if (fixture->replica_nested_advance_count < 2u) {
            u32 index = fixture->replica_nested_advance_count;
            fixture->replica_nested_advance[index] = break_combat_session_advance(
                fixture->session, 0.5f, 2u, 33333334u);
        }
        fixture->replica_nested_advance_count++;
    }
}

static void record_event(void *user, const BreakCombatEvent *event) {
    Fixture *fixture = (Fixture *)user;
    EmittedEvents *events = &fixture->emitted;
    if (events->count < sizeof(events->values) / sizeof(events->values[0])) {
        events->values[events->count] = *event;
    }
    events->count++;
    if (event->kind == BREAK_COMBAT_EVENT_SHOT) trace_emit(fixture, TRACE_SHOT);
    if (event->kind == BREAK_COMBAT_EVENT_DAMAGE) trace_emit(fixture, TRACE_DAMAGE);
    if (event->kind == BREAK_COMBAT_EVENT_DEATH) trace_emit(fixture, TRACE_DEATH);
    if (events->reenter_pump) {
        events->nested_calls++;
        events->nested_processed += break_combat_session_pump(events->session, 8u);
    }
    if (events->reenter_advance && events->nested_advance_count < 2u) {
        u32 index = events->nested_advance_count++;
        events->nested_advance_results[index] = break_combat_session_advance(
            events->session, 0.5f, 2u, 33333334u);
    }
}

static bool authenticate_connection(BreakSessionManager *manager, BreakConnectionKey connection) {
    return break_session_manager_bind(manager, connection) &&
           break_session_manager_begin_auth(manager, connection) &&
           break_session_manager_auth_succeeded(manager, connection);
}

static BreakSessionManager *authenticated_manager(void) {
    BreakSessionConfig config;
    memset(&config, 0, sizeof(config));
    BreakSessionManager *manager = break_session_manager_create(&config);
    if (!manager || !authenticate_connection(manager, CONNECTION)) {
        break_session_manager_destroy(manager);
        return NULL;
    }
    return manager;
}

static BreakKernelError trusted_velocity(void *user, Entity shooter, Vec3 *out_velocity) {
    Fixture *fixture = (Fixture *)user;
    if (!fixture || !out_velocity || !entity_valid(shooter)) return BREAK_KERNEL_INVALID;
    fixture->velocity_calls++;
    if (fixture->velocity_fails) return BREAK_KERNEL_FAILED;
    *out_velocity = fixture->inherited_velocity;
    return BREAK_KERNEL_OK;
}

static BreakKernelError trusted_in_air(void *user, Entity shooter, f32 *out_seconds) {
    Fixture *fixture = (Fixture *)user;
    if (!fixture || !out_seconds || !entity_valid(shooter)) return BREAK_KERNEL_INVALID;
    fixture->in_air_calls++;
    if (fixture->in_air_fails) return BREAK_KERNEL_FAILED;
    *out_seconds = fixture->in_air_seconds;
    return BREAK_KERNEL_OK;
}

static BreakKernelError trusted_spread_state(void *user, Entity shooter,
                                             BreakCombatSpreadState *out) {
    Fixture *fixture = (Fixture *)user;
    if (!fixture || !out || !entity_valid(shooter)) return BREAK_KERNEL_INVALID;
    fixture->spread_state_calls++;
    if (fixture->spread_state_fails) return BREAK_KERNEL_FAILED;
    *out = fixture->spread_state;
    return BREAK_KERNEL_OK;
}

static bool fixture_init_configured(Fixture *fixture, BreakNetReactor *reactor,
                                    const BreakCombatProjectileConfig *projectile,
                                    u32 projectile_capacity, u32 damage,
                                    f32 drop, f32 minimum, bool emit_replicas,
                                    bool record_ray, bool register_origin,
                                    f32 authoritative_max_distance) {
    memset(fixture, 0, sizeof(*fixture));
    fixture->spread_min = g_spread.minimum;
    fixture->spread_attack = g_spread.attack;
    fixture->spread_speed_m = g_spread.speed_m;
    fixture->spread_seed = g_spread.seed;
    fixture->spread_jump_m = g_spread.jump_m;
    fixture->damage_drop_per_meter = drop;
    fixture->damage_drop_min_distance = minimum;
    fixture->world = world_create();
    if (!fixture->world) return false;
    world_register_component(fixture->world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    fixture->kernel = break_kernel_create(fixture->world, NULL);
    BreakNetEntityMapConfig map_config = {2u, 1u};
    if (!fixture->kernel ||
        !break_net_entity_map_create(&map_config, &fixture->entities)) {
        return false;
    }
    fixture->shooter = spawn_actor(fixture->kernel);
    fixture->target = spawn_actor(fixture->kernel);
    BreakKernelItemDesc ammo = {1u, 1000u};
    BreakKernelWeaponDesc weapon = {1u, 1u, damage, 32u, 0u, 1u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    weapon.spread_min = fixture->spread_min;
    weapon.spread_max = fixture->spread_min + 4.0f;
    weapon.spread_attack = fixture->spread_attack;
    weapon.spread_speed_m = fixture->spread_speed_m;
    weapon.spread_jump_m = fixture->spread_jump_m;
    weapon.spread_rotation_m = g_spread.rotation_m;
    weapon.spread_crouch_m = g_spread.crouch_m;
    weapon.recoil_decay = fixture->spread_attack > 0.0f ? 1.0f : 0.0f;
    weapon.damage_drop_per_meter = fixture->damage_drop_per_meter;
    weapon.damage_drop_min_distance = fixture->damage_drop_min_distance;
    weapon.max_distance = authoritative_max_distance;
    if (!entity_valid(fixture->shooter) || !entity_valid(fixture->target) ||
        break_net_entity_map_bind_new(fixture->entities, WORLD_KEY, fixture->shooter,
                                      &fixture->shooter_id) != BREAK_NET_ENTITY_OK ||
        break_net_entity_map_bind_new(fixture->entities, WORLD_KEY, fixture->target,
                                      &fixture->target_id) != BREAK_NET_ENTITY_OK ||
        break_kernel_item_define(fixture->kernel, &ammo) != BREAK_KERNEL_OK ||
        break_kernel_weapon_define(fixture->kernel, &weapon) != BREAK_KERNEL_OK ||
        break_kernel_weapon_equip(fixture->kernel, fixture->shooter, 1u) != BREAK_KERNEL_OK ||
        break_kernel_inventory_add(fixture->kernel, fixture->shooter, 1u, 32u) != BREAK_KERNEL_OK ||
        break_kernel_weapon_begin_reload(fixture->kernel, fixture->shooter) != BREAK_KERNEL_OK ||
        break_kernel_weapon_tick(fixture->kernel, fixture->shooter, 1u) != BREAK_KERNEL_OK) {
        return false;
    }
    if (projectile) {
        BreakKernelProjectileConfig projectile_config = {fixture->kernel, projectile_capacity};
        if (break_kernel_projectile_create(&projectile_config, &fixture->projectiles) !=
            BREAK_KERNEL_OK) {
            return false;
        }
    }
    fixture->manager = authenticated_manager();
    BreakCombatSessionConfig config;
    memset(&config, 0, sizeof(config));
    config.reactor = reactor;
    config.kernel = fixture->kernel;
    config.hit_provider.user = projectile ? (void *)fixture : (void *)&fixture->target;
    config.hit_provider.raycast = projectile ? projectile_scene_raycast : target_raycast;
    if (!projectile && record_ray) {
        config.hit_provider.user = fixture;
        config.hit_provider.raycast = recording_raycast;
    }
    if (register_origin) {
        config.shooter_origin = fixture_origin;
        config.origin_user = fixture;
    }
    config.entities = fixture->entities;
    config.world_key = WORLD_KEY;
    config.emit = record_event;
    config.emit_user = fixture;
    if (emit_replicas) {
        config.emit_projectile = record_projectile;
        config.emit_projectile_user = fixture;
    }
    config.max_connections = 2u;
    config.level_generation = LEVEL;
    config.spread_seed = fixture->spread_seed;
    if (g_spread.hitscan_velocity) {
        config.shooter_velocity = trusted_velocity;
        config.shooter_velocity_user = fixture;
    }
    if (g_spread.in_air) {
        config.shooter_in_air = trusted_in_air;
        config.shooter_in_air_user = fixture;
    }
    if (g_spread.state) {
        config.shooter_spread_state = trusted_spread_state;
        config.shooter_spread_state_user = fixture;
    }
    config.projectile = projectile;
    BreakCombatProjectileConfig configured;
    if (projectile) {
        configured = *projectile;
        configured.system = fixture->projectiles;
        config.projectile = &configured;
    }
    fixture->session = break_combat_session_create(&config);
    fixture->emitted.session = fixture->session;
    return fixture->manager && fixture->session &&
           break_combat_session_attach(fixture->session, fixture->manager);
}

static bool fixture_init_with_reactor(Fixture *fixture, BreakNetReactor *reactor,
                                      const BreakCombatProjectileConfig *projectile,
                                      u32 projectile_capacity, u32 damage,
                                      f32 drop, f32 minimum, bool emit_replicas) {
    return fixture_init_configured(fixture, reactor, projectile, projectile_capacity, damage,
                                   drop, minimum, emit_replicas, false, false, 0.0f);
}

static bool fixture_init_origin(Fixture *fixture, bool register_origin) {
    return fixture_init_configured(fixture, NULL, NULL, 0u, 7u, 0.0f, 0.0f, false,
                                   true, register_origin, 0.0f);
}

static bool fixture_init_projectile_origin(Fixture *fixture, bool register_origin,
                                           u32 damage, f32 drop) {
    BreakCombatProjectileConfig projectile;
    memset(&projectile, 0, sizeof(projectile));
    projectile.speed = 10.0f;
    projectile.speed_scale = 1.0f;
    projectile.lifetime = 1.0f;
    projectile.inherited_velocity = trusted_velocity;
    projectile.velocity_user = fixture;
    return fixture_init_configured(fixture, NULL, &projectile, 1u, damage, drop, 0.0f, true,
                                   false, register_origin, 0.0f);
}

static bool fixture_init(Fixture *fixture) {
    return fixture_init_with_reactor(fixture, NULL, NULL, 0u, 7u, 0.0f, 0.0f, false);
}

static bool fixture_init_projectile_with_damage_and_drop(
    Fixture *fixture, u32 capacity, f32 speed, f32 lifetime, u32 damage,
    f32 drop, f32 minimum) {
    BreakCombatProjectileConfig projectile;
    memset(&projectile, 0, sizeof(projectile));
    projectile.speed = speed;
    projectile.speed_scale = 1.0f;
    projectile.lifetime = lifetime;
    projectile.inherited_velocity = trusted_velocity;
    projectile.velocity_user = fixture;
    return fixture_init_with_reactor(fixture, NULL, &projectile, capacity, damage,
                                     drop, minimum, false);
}

static bool fixture_init_projectile_with_damage(Fixture *fixture, u32 capacity,
                                                f32 speed, f32 lifetime, u32 damage) {
    return fixture_init_projectile_with_damage_and_drop(
        fixture, capacity, speed, lifetime, damage, 0.0f, 0.0f);
}

static bool fixture_init_projectile_with_drop(Fixture *fixture, u32 damage,
                                              f32 drop, f32 minimum) {
    return fixture_init_projectile_with_damage_and_drop(
        fixture, 1u, 10.0f, 1.0f, damage, drop, minimum);
}

static bool fixture_init_projectile(Fixture *fixture, u32 capacity,
                                    f32 speed, f32 lifetime) {
    return fixture_init_projectile_with_damage(fixture, capacity, speed, lifetime, 7u);
}

static bool fixture_init_projectile_replica_with_damage(
    Fixture *fixture, u32 capacity, f32 speed, f32 lifetime, u32 damage) {
    BreakCombatProjectileConfig projectile;
    memset(&projectile, 0, sizeof(projectile));
    projectile.speed = speed;
    projectile.speed_scale = 1.0f;
    projectile.lifetime = lifetime;
    projectile.inherited_velocity = trusted_velocity;
    projectile.velocity_user = fixture;
    return fixture_init_with_reactor(fixture, NULL, &projectile, capacity, damage,
                                     0.0f, 0.0f, true);
}

static bool fixture_init_projectile_replica(
    Fixture *fixture, u32 capacity, f32 speed, f32 lifetime) {
    return fixture_init_projectile_replica_with_damage(
        fixture, capacity, speed, lifetime, 7u);
}

static void fixture_destroy(Fixture *fixture) {
    break_session_manager_destroy(fixture->manager);
    break_combat_session_destroy(fixture->session);
    break_net_entity_map_destroy(fixture->entities);
    break_kernel_projectile_destroy(fixture->projectiles);
    break_kernel_destroy(fixture->kernel);
    world_destroy(fixture->world);
}

static bool deliver_bytes(Fixture *fixture, BreakConnectionKey connection,
                          const u8 *bytes, usize size, u32 adapter_sequence) {
    BreakNetEvent event;
    memset(&event, 0, sizeof(event));
    event.type = BREAK_NET_EVENT_MESSAGE_RECEIVED;
    event.connection_key = connection;
    event.message.message_id = BREAK_NET_MESSAGE_ID_COMBAT_FIRE;
    event.message.protocol_version = BREAK_COMBAT_WIRE_VERSION;
    event.message.sequence = adapter_sequence;
    event.message.data = (void *)bytes;
    event.message.size = size;
    return break_session_manager_apply_adapter_event(fixture->manager, &event);
}

static bool deliver_ray(Fixture *fixture, BreakConnectionKey connection, u64 sequence,
                        u64 level_generation, u32 adapter_sequence, Vec3 origin,
                        Vec3 direction, f32 max_distance) {
    BreakCombatFireRequest request;
    memset(&request, 0, sizeof(request));
    request.sequence = sequence;
    request.level_generation = level_generation;
    request.view_tick = 10u;
    request.origin = origin;
    request.direction = direction;
    request.max_distance = max_distance;
    request.prediction_handle = 23u;
    u8 bytes[BREAK_COMBAT_FIRE_BYTES];
    if (break_combat_fire_encode(&request, bytes, sizeof(bytes)) != BREAK_COMBAT_WIRE_OK) {
        return false;
    }
    return deliver_bytes(fixture, connection, bytes, sizeof(bytes), adapter_sequence);
}

static bool deliver_pose(Fixture *fixture, BreakConnectionKey connection, u64 sequence,
                         u64 level_generation, u32 adapter_sequence, Vec3 origin,
                         Vec3 direction) {
    return deliver_ray(fixture, connection, sequence, level_generation, adapter_sequence,
                       origin, direction, 100.0f);
}

static bool deliver(Fixture *fixture, BreakConnectionKey connection, u64 sequence,
                    u64 level_generation, u32 adapter_sequence) {
    return deliver_pose(fixture, connection, sequence, level_generation, adapter_sequence,
                        vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f));
}

static i32 target_health(const Fixture *fixture) {
    i32 health = -1;
    return break_kernel_combat_health(fixture->kernel, fixture->target, &health) ==
           BREAK_KERNEL_OK ? health : -1;
}

static u32 shooter_ammo(const Fixture *fixture) {
    u32 ammo = 0u;
    return break_kernel_weapon_ammo(fixture->kernel, fixture->shooter, &ammo) ==
           BREAK_KERNEL_OK ? ammo : 0u;
}

TEST(authenticated_open_connection_queues_fire_for_the_owner_pump) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    ASSERT_EQ(fixture.emitted.count, 0u);
    ASSERT_EQ(break_combat_session_pump(fixture.session, 0u), 0u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    ASSERT_EQ(target_health(&fixture), 93);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(fixture.emitted.values[1].kind, BREAK_COMBAT_EVENT_DAMAGE);
    ASSERT_EQ(fixture.emitted.values[0].source, fixture.shooter_id);
    ASSERT_EQ(fixture.emitted.values[1].source, fixture.shooter_id);
    ASSERT_EQ(fixture.emitted.values[1].target, fixture.target_id);
    ASSERT_EQ(fixture.emitted.values[1].health, 93);
    ASSERT_EQ(fixture.emitted.values[1].transaction, 1u);
    ASSERT_EQ(fixture.emitted.values[1].prediction_handle, 23u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    ASSERT_EQ(stats.rejected, 0u);
    fixture_destroy(&fixture);
}

TEST(unopened_unauthenticated_and_old_level_requests_are_inert) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_FALSE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_TRUE(break_session_manager_bind(fixture.manager, 12u));
    ASSERT_FALSE(break_combat_session_open(fixture.session, 12u, fixture.shooter));
    ASSERT_FALSE(deliver(&fixture, 12u, 1u, LEVEL, 1u));
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_FALSE(deliver(&fixture, CONNECTION, 1u, LEVEL + 1u, 2u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    ASSERT_EQ(fixture.emitted.count, 0u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 0u);
    ASSERT_EQ(stats.rejected, 2u);
    fixture_destroy(&fixture);
}

TEST(zero_sequence_and_malformed_requests_do_not_reserve_a_request_number) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    BreakCombatFireRequest request;
    memset(&request, 0, sizeof(request));
    request.sequence = 1u;
    request.level_generation = LEVEL;
    request.direction = vec3(0.0f, 0.0f, 1.0f);
    u8 bytes[BREAK_COMBAT_FIRE_BYTES];
    ASSERT_EQ(break_combat_fire_encode(&request, bytes, sizeof(bytes)), BREAK_COMBAT_WIRE_OK);
    memset(bytes + 8u, 0, 8u);
    ASSERT_FALSE(deliver_bytes(&fixture, CONNECTION, bytes, sizeof(bytes), 1u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    ASSERT_EQ(target_health(&fixture), 93);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    ASSERT_EQ(stats.rejected, 1u);
    ASSERT_EQ(stats.duplicates, 0u);
    fixture_destroy(&fixture);
}

TEST(reactor_inbox_reaches_the_handler_without_executing_on_drain) {
    Transport transport;
    Fixture fixture;
    ASSERT_TRUE(transport_start(&transport));
    if (!fixture_init_with_reactor(&fixture, transport.reactor, NULL, 0u, 7u, 0.0f, 0.0f, false)) {
        fixture_destroy(&fixture);
        transport_stop(&transport);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_session_manager_attach_reactor(fixture.manager, transport.reactor));
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    BreakCombatFireRequest request;
    memset(&request, 0, sizeof(request));
    request.sequence = 1u;
    request.level_generation = LEVEL;
    request.direction = vec3(0.0f, 0.0f, 1.0f);
    u8 bytes[BREAK_COMBAT_FIRE_BYTES];
    ASSERT_EQ(break_combat_fire_encode(&request, bytes, sizeof(bytes)), BREAK_COMBAT_WIRE_OK);
    ASSERT_TRUE(break_net_reactor_enqueue_message_for_test(
        transport.reactor, CONNECTION, BREAK_NET_MESSAGE_ID_COMBAT_FIRE,
        BREAK_COMBAT_WIRE_VERSION, bytes, sizeof(bytes)));
    ASSERT_EQ(break_session_manager_poll_adapter(fixture.manager, 8u), 1u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    ASSERT_EQ(fixture.emitted.count, 0u);
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    ASSERT_EQ(target_health(&fixture), 93);
    ASSERT_EQ(fixture.emitted.count, 2u);
    (void)break_net_reactor_stop(transport.reactor, 1000u);
    fixture_destroy(&fixture);
    transport_stop(&transport);
}

TEST(duplicate_out_of_order_and_too_old_sequences_execute_at_most_once) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 2u, LEVEL, 1u));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 2u));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 2u, LEVEL, 3u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    ASSERT_EQ(target_health(&fixture), 93);
    ASSERT_EQ(fixture.emitted.values[0].transaction, 1u);
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    ASSERT_EQ(target_health(&fixture), 86);
    ASSERT_EQ(fixture.emitted.values[2].transaction, 2u);
    ASSERT_EQ(fixture.emitted.values[3].prediction_handle, 23u);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 4u));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 66u, LEVEL, 5u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(target_health(&fixture), 79);
    ASSERT_FALSE(deliver(&fixture, CONNECTION, 2u, LEVEL, 6u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    ASSERT_EQ(shooter_ammo(&fixture), 29u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 3u);
    ASSERT_EQ(stats.duplicates, 2u);
    ASSERT_EQ(stats.rejected, 1u);
    fixture_destroy(&fixture);
}

TEST(full_inboxes_drop_new_requests_but_allow_pending_duplicates) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    for (u64 sequence = 1u; sequence <= 8u; ++sequence) {
        ASSERT_TRUE(deliver(&fixture, CONNECTION, sequence, LEVEL, (u32)sequence));
    }
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_FALSE(deliver(&fixture, CONNECTION, 9u, LEVEL, 9u));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 8u, LEVEL, 10u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 3u), 3u);
    ASSERT_EQ(target_health(&fixture), 79);
    ASSERT_EQ(shooter_ammo(&fixture), 29u);
    fixture.emitted.count = 0u;
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 5u);
    ASSERT_EQ(target_health(&fixture), 44);
    ASSERT_EQ(shooter_ammo(&fixture), 24u);
    ASSERT_EQ(fixture.emitted.count, 10u);
    ASSERT_EQ(fixture.emitted.values[0].transaction, 4u);
    ASSERT_EQ(fixture.emitted.values[8].transaction, 8u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 8u);
    ASSERT_EQ(stats.rejected, 1u);
    ASSERT_EQ(stats.duplicates, 1u);
    fixture_destroy(&fixture);
}

TEST(empty_magazine_and_dead_shooter_reject_without_mutating_fire_state) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    for (u64 sequence = 1u; sequence <= 32u; ++sequence) {
        ASSERT_TRUE(deliver(&fixture, CONNECTION, sequence, LEVEL, (u32)sequence));
        ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    }
    ASSERT_EQ(shooter_ammo(&fixture), 0u);
    fixture.emitted.count = 0u;
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 33u, LEVEL, 33u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 0u);
    ASSERT_EQ(shooter_ammo(&fixture), 0u);
    ASSERT_EQ(fixture.emitted.count, 0u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.rejected, 1u);
    fixture_destroy(&fixture);

    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelDamage lethal = {fixture.target, fixture.shooter, 1u, 100u};
    BreakKernelDamageResult damage;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &lethal, &damage),
              BREAK_KERNEL_OK);
    ASSERT_EQ(damage.health, 0);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 0u);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    ASSERT_EQ(fixture.emitted.count, 0u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.rejected, 1u);
    fixture_destroy(&fixture);
}

/* The reference rules revive on the server: restore max health and tell every
 * client with ClRevive. The Session revives a dead Actor in the kernel and
 * emits a REVIVE event (weapon 0, the given source, the target's id, full
 * health, the next combat transaction) that the wire accepts. A dead actor
 * is always revived without its equipment, so its inventory is cleared. A
 * living or unknown Actor is rejected without an event or any change, and the
 * event id keeps rising after the DEATH. */
TEST(revive_restores_a_dead_target_and_emits_revive) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_EQ(break_combat_session_revive(fixture.session, fixture.shooter, fixture.target),
              BREAK_KERNEL_REJECTED);
    ASSERT_EQ(fixture.emitted.count, 0u);
    /* a revived dead actor never keeps its equipment: the inventory is
     * cleared, while the shooter's is untouched */
    ASSERT_EQ(break_kernel_inventory_add(fixture.kernel, fixture.target, 1u, 5u), BREAK_KERNEL_OK);
    BreakKernelDamage almost_lethal = {fixture.shooter, fixture.target, 1u, 93u};
    BreakKernelDamageResult damage;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &almost_lethal, &damage),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    ASSERT_EQ(fixture.emitted.count, 3u);
    ASSERT_EQ(fixture.emitted.values[2].kind, BREAK_COMBAT_EVENT_DEATH);
    ASSERT_EQ(break_combat_session_revive(fixture.session, fixture.shooter, fixture.target), BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.emitted.count, 4u);
    const BreakCombatEvent *revive = &fixture.emitted.values[3];
    ASSERT_EQ(revive->kind, BREAK_COMBAT_EVENT_REVIVE);
    ASSERT_EQ(revive->weapon_id, 0u);
    ASSERT_EQ(revive->target, fixture.target_id);
    ASSERT_EQ(revive->source, fixture.shooter_id);
    /* the encoded event must pass the wire contract (non-zero source) */
    u8 wire[BREAK_COMBAT_EVENT_BYTES];
    ASSERT_EQ(break_combat_event_encode(revive, wire, sizeof(wire)), BREAK_COMBAT_WIRE_OK);
    ASSERT_EQ(revive->health, BREAK_KERNEL_DEFAULT_HEALTH);
    ASSERT_EQ(revive->transaction, 3u);
    ASSERT_EQ(revive->level_generation, LEVEL);
    ASSERT_TRUE(revive->event_id > fixture.emitted.values[2].event_id);
    ASSERT_EQ(revive->flags, 0u);
    ASSERT_EQ(target_health(&fixture), BREAK_KERNEL_DEFAULT_HEALTH);
    u32 target_reserve = 99u;
    ASSERT_EQ(break_kernel_inventory_count(fixture.kernel, fixture.target, 1u, &target_reserve),
              BREAK_KERNEL_OK);
    ASSERT_EQ(target_reserve, 0u);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(break_kernel_inventory_add(fixture.kernel, fixture.target, 1u, 5u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_combat_session_revive(fixture.session, fixture.shooter, fixture.target),
              BREAK_KERNEL_REJECTED);
    ASSERT_EQ(break_kernel_inventory_count(fixture.kernel, fixture.target, 1u, &target_reserve),
              BREAK_KERNEL_OK);
    ASSERT_EQ(target_reserve, 5u);
    ASSERT_EQ(fixture.emitted.count, 4u);
    Entity unknown = {77u, 1u};
    ASSERT_TRUE(break_combat_session_revive(fixture.session, fixture.shooter, unknown) != BREAK_KERNEL_OK);
    /* an Actor the kernel knows but the entity map does not: rejected before
     * the kernel revives it */
    Entity unmapped = spawn_actor(fixture.kernel);
    ASSERT_TRUE(entity_valid(unmapped));
    BreakKernelDamage kill = {fixture.shooter, unmapped, 1u, 1000u};
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &kill, &damage), BREAK_KERNEL_OK);
    ASSERT_EQ(break_combat_session_revive(fixture.session, fixture.shooter, unmapped), BREAK_KERNEL_STALE);
    i32 unmapped_health = 1;
    ASSERT_EQ(break_kernel_combat_health(fixture.kernel, unmapped, &unmapped_health),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(unmapped_health <= 0);
    ASSERT_EQ(break_combat_session_revive(NULL, fixture.shooter, fixture.target), BREAK_KERNEL_INVALID);
    ASSERT_EQ(fixture.emitted.count, 4u);
    fixture_destroy(&fixture);
}

TEST(lethal_hit_emits_shot_damage_then_exactly_one_death) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelDamage almost_lethal = {fixture.shooter, fixture.target, 1u, 93u};
    BreakKernelDamageResult damage;
    ASSERT_EQ(break_kernel_combat_apply_damage(fixture.kernel, &almost_lethal, &damage),
              BREAK_KERNEL_OK);
    ASSERT_EQ(damage.health, 7);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    ASSERT_EQ(target_health(&fixture), 0);
    ASSERT_EQ(fixture.emitted.count, 3u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(fixture.emitted.values[1].kind, BREAK_COMBAT_EVENT_DAMAGE);
    ASSERT_EQ(fixture.emitted.values[2].kind, BREAK_COMBAT_EVENT_DEATH);
    ASSERT_EQ(fixture.emitted.values[2].transaction, 2u);
    ASSERT_EQ(fixture.emitted.values[2].health, 0);
    ASSERT_EQ(fixture.emitted.values[2].flags, BREAK_COMBAT_EVENT_FLAG_HIT);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 2u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    ASSERT_EQ(fixture.emitted.count, 4u);
    ASSERT_EQ(fixture.emitted.values[3].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(target_health(&fixture), 0);
    fixture_destroy(&fixture);
}

TEST(an_unmapped_hit_target_never_receives_damage) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_EQ(break_net_entity_map_release(fixture.entities, fixture.target_id),
              BREAK_NET_ENTITY_OK);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(fixture.emitted.values[0].flags, 0u);
    ASSERT_EQ(fixture.emitted.values[0].target, 0u);
    fixture_destroy(&fixture);
}

TEST(close_reopen_capacity_and_key_reuse_reset_authorization_and_replay) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(authenticate_connection(fixture.manager, 12u));
    ASSERT_TRUE(authenticate_connection(fixture.manager, 13u));
    Entity non_actor = world_create_entity(fixture.world);
    ASSERT_TRUE(entity_valid(non_actor));
    ASSERT_EQ(break_net_entity_map_rebind(fixture.entities, fixture.target_id, WORLD_KEY,
                                          non_actor), BREAK_NET_ENTITY_OK);
    ASSERT_FALSE(break_combat_session_open(fixture.session, CONNECTION, non_actor));
    ASSERT_EQ(break_net_entity_map_rebind(fixture.entities, fixture.target_id, WORLD_KEY,
                                          fixture.target), BREAK_NET_ENTITY_OK);
    ASSERT_FALSE(break_combat_session_open(fixture.session, 0u, fixture.shooter));
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_FALSE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(break_combat_session_open(fixture.session, 12u, fixture.target));
    ASSERT_FALSE(break_combat_session_open(fixture.session, 13u, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_TRUE(break_combat_session_close(fixture.session, CONNECTION));
    ASSERT_FALSE(break_combat_session_close(fixture.session, CONNECTION));
    ASSERT_FALSE(deliver(&fixture, CONNECTION, 1u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 3u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(target_health(&fixture), 93);
    ASSERT_TRUE(break_combat_session_close(fixture.session, 12u));
    fixture_destroy(&fixture);
}

TEST(emitted_events_cannot_reenter_the_domain_pump) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.emitted.reenter_pump = true;
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 2u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 2u), 2u);
    ASSERT_EQ(fixture.emitted.count, 4u);
    ASSERT_EQ(fixture.emitted.nested_calls, 4u);
    ASSERT_EQ(fixture.emitted.nested_processed, 0u);
    ASSERT_EQ(target_health(&fixture), 86);
    fixture_destroy(&fixture);
}

static BreakCombatEvent sample_event(const Fixture *fixture) {
    BreakCombatEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_COMBAT_EVENT_DAMAGE;
    event.flags = BREAK_COMBAT_EVENT_FLAG_HIT;
    event.level_generation = LEVEL;
    event.event_id = 41u;
    event.transaction = 9u;
    event.source = fixture->shooter_id;
    event.target = fixture->target_id;
    event.weapon_id = 1u;
    event.health = 93;
    event.prediction_handle = 23u;
    event.hit_distance = 5.0f;
    event.hit_point = vec3(0.0f, 0.0f, 5.0f);
    return event;
}

static BreakProjectileReplicaEvent sample_projectile_event(const Fixture *fixture) {
    BreakProjectileReplicaEvent event;
    memset(&event, 0, sizeof(event));
    event.kind = BREAK_PROJECTILE_REPLICA_SPAWN;
    event.event_id = 41u;
    event.projectile_id = 2u;
    event.level_generation = LEVEL;
    event.owner_id = fixture->shooter_id;
    event.host_id = 0u;
    event.weapon_id = 1u;
    event.initial_position = vec3(1.0f, 2.0f, 3.0f);
    event.initial_direction = vec3(0.0f, 0.0f, 1.0f);
    event.inherited_velocity = vec3(4.0f, 5.0f, 6.0f);
    return event;
}

TEST(publish_uses_real_reactor_recipients_and_counts_closed_failures) {
    Transport transport;
    Fixture fixture;
    BreakCombatSessionStats stats;
    BreakNetOwnedMessage outbound;
    BreakConnectionKey recipient = 0u;
    ASSERT_TRUE(transport_start(&transport));
    ASSERT_TRUE(break_net_reactor_add_identity_for_test(transport.reactor, CONNECTION, NULL));
    if (!fixture_init_with_reactor(&fixture, transport.reactor, NULL, 0u, 7u, 0.0f, 0.0f, false)) {
        fixture_destroy(&fixture);
        transport_stop(&transport);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(authenticate_connection(fixture.manager, 12u));
    ASSERT_TRUE(break_combat_session_open(fixture.session, 12u, fixture.target));
    ASSERT_TRUE(break_net_reactor_add_identity_for_test(transport.reactor, 12u, NULL));
    ASSERT_TRUE(break_net_reactor_close(transport.reactor, 12u));
    BreakCombatEvent event = sample_event(&fixture);
    ASSERT_EQ(break_combat_session_publish(fixture.session, CONNECTION, &event), BREAK_NET_SEND_OK);
    memset(&outbound, 0, sizeof(outbound));
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(recipient, CONNECTION);
    ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_COMBAT_EVENT);
    ASSERT_EQ(outbound.protocol_version, BREAK_COMBAT_WIRE_VERSION);
    ASSERT_EQ(outbound.size, BREAK_COMBAT_EVENT_BYTES);
    BreakCombatEvent decoded;
    ASSERT_EQ(break_combat_event_decode((const u8 *)outbound.data, outbound.size, &decoded),
              BREAK_COMBAT_WIRE_OK);
    ASSERT_EQ(decoded.event_id, 41u);
    ASSERT_EQ(decoded.source, fixture.shooter_id);
    ASSERT_EQ(decoded.target, fixture.target_id);
    ASSERT_EQ(decoded.health, 93);
    break_net_message_release(&outbound);
    ASSERT_EQ(break_combat_session_publish_all(fixture.session, &event), 1u);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(recipient, CONNECTION);
    break_net_message_release(&outbound);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_EMPTY);
    ASSERT_TRUE(break_combat_session_close(fixture.session, 12u));
    ASSERT_TRUE(authenticate_connection(fixture.manager, 13u));
    ASSERT_TRUE(break_combat_session_open(fixture.session, 13u, fixture.target));
    ASSERT_TRUE(break_net_reactor_add_identity_for_test(transport.reactor, 13u, NULL));
    ASSERT_EQ(break_combat_session_publish_all(fixture.session, &event), 2u);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(recipient, CONNECTION);
    break_net_message_release(&outbound);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(recipient, 13u);
    break_net_message_release(&outbound);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.events_sent, 4u);
    ASSERT_EQ(stats.send_failed, 1u);
    event.level_generation++;
    ASSERT_EQ(break_combat_session_publish(fixture.session, CONNECTION, &event),
              BREAK_NET_SEND_INVALID);
    ASSERT_EQ(break_combat_session_publish(fixture.session, 99u, &event),
              BREAK_NET_SEND_INVALID);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.events_sent, 4u);
    ASSERT_EQ(stats.send_failed, 1u);
    (void)break_net_reactor_stop(transport.reactor, 1000u);
    fixture_destroy(&fixture);
    transport_stop(&transport);
}

TEST(outbound_overload_is_counted_and_does_not_block_other_recipients) {
    Transport transport;
    Fixture fixture;
    BreakCombatSessionStats stats;
    BreakNetOwnedMessage outbound;
    BreakConnectionKey recipient = 0u;
    ASSERT_TRUE(transport_start(&transport));
    ASSERT_TRUE(break_net_reactor_add_identity_for_test(transport.reactor, CONNECTION, NULL));
    ASSERT_TRUE(break_net_reactor_add_identity_for_test(transport.reactor, 12u, NULL));
    if (!fixture_init_with_reactor(&fixture, transport.reactor, NULL, 0u, 7u, 0.0f, 0.0f, false)) {
        fixture_destroy(&fixture);
        transport_stop(&transport);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(authenticate_connection(fixture.manager, 12u));
    ASSERT_TRUE(break_combat_session_open(fixture.session, 12u, fixture.target));
    BreakCombatEvent event = sample_event(&fixture);
    for (u32 i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_combat_session_publish(fixture.session, CONNECTION, &event),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(break_combat_session_publish(fixture.session, CONNECTION, &event),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_EQ(break_combat_session_publish_all(fixture.session, &event), 0u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.events_sent, BREAK_NET_OUTBOUND_QUEUE_CAPACITY);
    ASSERT_EQ(stats.send_failed, 3u);
    memset(&outbound, 0, sizeof(outbound));
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_OK);
    break_net_message_release(&outbound);
    ASSERT_EQ(break_combat_session_publish(fixture.session, 12u, &event), BREAK_NET_SEND_OK);
    ASSERT_TRUE(break_net_reactor_close(transport.reactor, 12u));
    ASSERT_EQ(break_combat_session_publish(fixture.session, 12u, &event), BREAK_NET_SEND_CLOSED);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.events_sent, BREAK_NET_OUTBOUND_QUEUE_CAPACITY + 1u);
    ASSERT_EQ(stats.send_failed, 4u);
    (void)break_net_reactor_stop(transport.reactor, 1000u);
    fixture_destroy(&fixture);
    transport_stop(&transport);
}

TEST(projectile_publish_uses_snowflake_recipient_and_canonical_bytes) {
    Transport transport;
    Fixture fixture;
    BreakCombatSessionStats stats;
    BreakNetOwnedMessage outbound;
    BreakConnectionKey recipient = 0u;
    u8 canonical[BREAK_PROJECTILE_WIRE_BYTES];
    ASSERT_TRUE(transport_start(&transport));
    ASSERT_TRUE(break_net_reactor_add_identity_for_test(transport.reactor, CONNECTION, NULL));
    if (!fixture_init_with_reactor(&fixture, transport.reactor, NULL, 0u, 7u, 0.0f, 0.0f, false)) {
        fixture_destroy(&fixture);
        transport_stop(&transport);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(authenticate_connection(fixture.manager, 12u));
    ASSERT_TRUE(break_combat_session_open(fixture.session, 12u, fixture.target));
    ASSERT_TRUE(break_net_reactor_add_identity_for_test(transport.reactor, 12u, NULL));
    BreakProjectileReplicaEvent event = sample_projectile_event(&fixture);
    ASSERT_EQ(break_combat_session_publish_projectile(fixture.session, CONNECTION, &event),
              BREAK_NET_SEND_OK);
    memset(&outbound, 0, sizeof(outbound));
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(recipient, CONNECTION);
    ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA);
    ASSERT_EQ(outbound.protocol_version, BREAK_PROJECTILE_WIRE_VERSION);
    ASSERT_EQ(outbound.size, BREAK_PROJECTILE_WIRE_BYTES);
    BreakProjectileReplicaEvent decoded;
    ASSERT_EQ(break_projectile_replica_decode((const u8 *)outbound.data, outbound.size, &decoded),
              BREAK_PROJECTILE_WIRE_OK);
    ASSERT_EQ(decoded.event_id, 41u);
    ASSERT_EQ(decoded.projectile_id, 2u);
    ASSERT_EQ(decoded.owner_id, fixture.shooter_id);
    ASSERT_EQ(decoded.initial_direction.e[2], 1.0f);
    ASSERT_EQ(decoded.inherited_velocity.e[2], 6.0f);
    memcpy(canonical, outbound.data, sizeof(canonical));
    break_net_message_release(&outbound);
    ASSERT_EQ(break_combat_session_publish_projectile_all(fixture.session, &event), 2u);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(recipient, CONNECTION);
    ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA);
    ASSERT_EQ(outbound.protocol_version, BREAK_PROJECTILE_WIRE_VERSION);
    ASSERT_EQ(outbound.size, BREAK_PROJECTILE_WIRE_BYTES);
    ASSERT_TRUE(memcmp(outbound.data, canonical, sizeof(canonical)) == 0);
    break_net_message_release(&outbound);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(recipient, 12u);
    ASSERT_EQ(outbound.message_id, BREAK_NET_MESSAGE_ID_PROJECTILE_REPLICA);
    ASSERT_EQ(outbound.protocol_version, BREAK_PROJECTILE_WIRE_VERSION);
    ASSERT_EQ(outbound.size, BREAK_PROJECTILE_WIRE_BYTES);
    ASSERT_TRUE(memcmp(outbound.data, canonical, sizeof(canonical)) == 0);
    break_net_message_release(&outbound);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_EMPTY);
    ASSERT_TRUE(break_net_reactor_close(transport.reactor, 12u));
    ASSERT_EQ(break_combat_session_publish_projectile_all(fixture.session, &event), 1u);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(recipient, CONNECTION);
    ASSERT_EQ(outbound.size, BREAK_PROJECTILE_WIRE_BYTES);
    ASSERT_TRUE(memcmp(outbound.data, canonical, sizeof(canonical)) == 0);
    break_net_message_release(&outbound);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_EMPTY);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectile_events_sent, 4u);
    ASSERT_EQ(stats.projectile_send_failed, 1u);
    ASSERT_EQ(stats.events_sent, 0u);
    ASSERT_EQ(stats.send_failed, 0u);
    event.level_generation++;
    ASSERT_EQ(break_combat_session_publish_projectile(fixture.session, CONNECTION, &event),
              BREAK_NET_SEND_INVALID);
    event.level_generation--;
    ASSERT_EQ(break_combat_session_publish_projectile(fixture.session, 99u, &event),
              BREAK_NET_SEND_INVALID);
    event.kind = BREAK_PROJECTILE_REPLICA_RETIRE;
    event.retirement = BREAK_PROJECTILE_RETIRE_IMPACT;
    ASSERT_EQ(break_combat_session_publish_projectile(fixture.session, CONNECTION, &event),
              BREAK_NET_SEND_INVALID);
    ASSERT_EQ(break_combat_session_publish_projectile_all(fixture.session, &event), 0u);
    ASSERT_EQ(break_combat_session_publish_projectile(NULL, CONNECTION, &event),
              BREAK_NET_SEND_INVALID);
    ASSERT_EQ(break_combat_session_publish_projectile(fixture.session, CONNECTION, NULL),
              BREAK_NET_SEND_INVALID);
    ASSERT_EQ(break_combat_session_publish_projectile_all(NULL, &event), 0u);
    ASSERT_EQ(break_combat_session_publish_projectile_all(fixture.session, NULL), 0u);
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_EMPTY);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectile_events_sent, 4u);
    ASSERT_EQ(stats.projectile_send_failed, 1u);
    ASSERT_EQ(stats.events_sent, 0u);
    ASSERT_EQ(stats.send_failed, 0u);
    Fixture without_reactor;
    if (!fixture_init(&without_reactor)) {
        fixture_destroy(&without_reactor);
        (void)break_net_reactor_stop(transport.reactor, 1000u);
        fixture_destroy(&fixture);
        transport_stop(&transport);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(without_reactor.session, CONNECTION,
                                          without_reactor.shooter));
    event = sample_projectile_event(&without_reactor);
    ASSERT_EQ(break_combat_session_publish_projectile(without_reactor.session, CONNECTION, &event),
              BREAK_NET_SEND_INVALID);
    break_combat_session_stats(without_reactor.session, &stats);
    ASSERT_EQ(stats.projectile_events_sent, 0u);
    ASSERT_EQ(stats.projectile_send_failed, 0u);
    ASSERT_EQ(stats.events_sent, 0u);
    ASSERT_EQ(stats.send_failed, 0u);
    fixture_destroy(&without_reactor);
    (void)break_net_reactor_stop(transport.reactor, 1000u);
    fixture_destroy(&fixture);
    transport_stop(&transport);
}

TEST(projectile_publish_overload_does_not_block_other_recipients) {
    Transport transport;
    Fixture fixture;
    BreakCombatSessionStats stats;
    BreakNetOwnedMessage outbound;
    BreakConnectionKey recipient = 0u;
    ASSERT_TRUE(transport_start(&transport));
    ASSERT_TRUE(break_net_reactor_add_identity_for_test(transport.reactor, CONNECTION, NULL));
    ASSERT_TRUE(break_net_reactor_add_identity_for_test(transport.reactor, 12u, NULL));
    if (!fixture_init_with_reactor(&fixture, transport.reactor, NULL, 0u, 7u, 0.0f, 0.0f, false)) {
        fixture_destroy(&fixture);
        transport_stop(&transport);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(authenticate_connection(fixture.manager, 12u));
    ASSERT_TRUE(break_combat_session_open(fixture.session, 12u, fixture.target));
    BreakProjectileReplicaEvent event = sample_projectile_event(&fixture);
    for (u32 i = 0u; i < BREAK_NET_OUTBOUND_QUEUE_CAPACITY; ++i) {
        ASSERT_EQ(break_combat_session_publish_projectile(fixture.session, CONNECTION, &event),
                  BREAK_NET_SEND_OK);
    }
    ASSERT_EQ(break_combat_session_publish_projectile(fixture.session, CONNECTION, &event),
              BREAK_NET_SEND_OVERLOAD);
    ASSERT_TRUE(break_net_reactor_close(transport.reactor, CONNECTION));
    ASSERT_EQ(break_combat_session_publish_projectile_all(fixture.session, &event), 0u);
    memset(&outbound, 0, sizeof(outbound));
    ASSERT_EQ(break_net_reactor_poll_outbound_for_test(transport.reactor, &recipient, &outbound),
              BREAK_NET_EVENT_OK);
    ASSERT_EQ(recipient, CONNECTION);
    break_net_message_release(&outbound);
    ASSERT_EQ(break_combat_session_publish_projectile(fixture.session, 12u, &event),
              BREAK_NET_SEND_OK);
    ASSERT_TRUE(break_net_reactor_close(transport.reactor, 12u));
    ASSERT_EQ(break_combat_session_publish_projectile(fixture.session, 12u, &event),
              BREAK_NET_SEND_CLOSED);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectile_events_sent, BREAK_NET_OUTBOUND_QUEUE_CAPACITY + 1u);
    ASSERT_EQ(stats.projectile_send_failed, 4u);
    ASSERT_EQ(stats.events_sent, 0u);
    ASSERT_EQ(stats.send_failed, 0u);
    (void)break_net_reactor_stop(transport.reactor, 1000u);
    fixture_destroy(&fixture);
    transport_stop(&transport);
}

TEST(rebaseline_clears_old_level_queues_and_authorization_without_reusing_event_ids) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 2u, LEVEL, 2u));
    World *new_world = world_create();
    ASSERT_NOT_NULL(new_world);
    world_register_component(new_world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    BreakKernel *new_kernel = break_kernel_create(new_world, NULL);
    ASSERT_NOT_NULL(new_kernel);
    Entity new_shooter = spawn_actor(new_kernel);
    Entity new_target = spawn_actor(new_kernel);
    BreakKernelItemDesc ammo = {1u, 1000u};
    BreakKernelWeaponDesc weapon = {1u, 1u, 7u, 32u, 0u, 1u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    ASSERT_EQ(break_kernel_item_define(new_kernel, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_define(new_kernel, &weapon), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_equip(new_kernel, new_shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_add(new_kernel, new_shooter, 1u, 32u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(new_kernel, new_shooter), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(new_kernel, new_shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_net_entity_map_rebind(fixture.entities, fixture.shooter_id, WORLD_KEY,
                                          new_shooter), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_rebind(fixture.entities, fixture.target_id, WORLD_KEY,
                                          new_target), BREAK_NET_ENTITY_OK);
    ASSERT_FALSE(break_combat_session_rebaseline(fixture.session, NULL, LEVEL + 1u));
    ASSERT_FALSE(break_combat_session_rebaseline(fixture.session, new_kernel, 0u));
    ASSERT_TRUE(break_combat_session_rebaseline(fixture.session, new_kernel, LEVEL + 1u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    ASSERT_EQ(stats.rejected, 0u);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, new_shooter));
    ASSERT_FALSE(deliver(&fixture, CONNECTION, 1u, LEVEL, 3u));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL + 1u, 4u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 1u), 1u);
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(new_kernel, new_target, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 93);
    ASSERT_EQ(target_health(&fixture), 93);
    ASSERT_EQ(fixture.emitted.count, 4u);
    ASSERT_EQ(fixture.emitted.values[2].event_id, 3u);
    ASSERT_EQ(fixture.emitted.values[2].level_generation, LEVEL + 1u);
    ASSERT_EQ(fixture.emitted.values[3].event_id, 4u);
    break_kernel_destroy(fixture.kernel);
    world_destroy(fixture.world);
    fixture.kernel = new_kernel;
    fixture.world = new_world;
    fixture.shooter = new_shooter;
    fixture.target = new_target;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 2u);
    ASSERT_EQ(stats.rejected, 1u);
    ASSERT_EQ(stats.duplicates, 0u);
    fixture_destroy(&fixture);
}

TEST(projectile_fire_emits_shot_then_delayed_damage) {
    Fixture fixture;
    if (!fixture_init_projectile(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(fixture.emitted.values[0].transaction, 1u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(fixture.emitted.values[1].kind, BREAK_COMBAT_EVENT_DAMAGE);
    ASSERT_EQ(fixture.emitted.values[1].event_id, 2u);
    ASSERT_EQ(fixture.emitted.values[1].source, fixture.shooter_id);
    ASSERT_EQ(fixture.emitted.values[1].target, fixture.target_id);
    ASSERT_EQ(fixture.emitted.values[1].health, 93);
    ASSERT_EQ(fixture.emitted.values[1].prediction_handle, 23u);
    ASSERT_EQ(fixture.emitted.values[1].hit_distance, 5.0f);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectiles_launched, 1u);
    ASSERT_EQ(stats.projectile_impacts, 1u);
    ASSERT_EQ(stats.projectile_errors, 0u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 3u, 50000001u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.emitted.count, 2u);
    fixture_destroy(&fixture);
}

TEST(projectile_damage_drop_reaches_delayed_event) {
    Fixture fixture;
    if (!fixture_init_projectile_with_drop(&fixture, 20u, 0.5f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(fixture.emitted.values[0].event_id, 1u);
    ASSERT_EQ(fixture.emitted.values[0].transaction, 1u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(target_health(&fixture), 82);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(fixture.emitted.values[1].kind, BREAK_COMBAT_EVENT_DAMAGE);
    ASSERT_EQ(fixture.emitted.values[1].health, 82);
    ASSERT_EQ(fixture.emitted.values[1].transaction, 1u);
    ASSERT_TRUE(fixture.emitted.values[1].event_id > fixture.emitted.values[0].event_id);
    ASSERT_EQ(fixture.emitted.values[1].event_id, 2u);
    ASSERT_EQ(fixture.emitted.values[1].source, fixture.shooter_id);
    ASSERT_EQ(fixture.emitted.values[1].target, fixture.target_id);
    ASSERT_EQ(fixture.emitted.values[1].hit_distance, 5.0f);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 3u, 50000001u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(target_health(&fixture), 82);
    fixture_destroy(&fixture);
}

TEST(lethal_projectile_emits_damage_then_one_death) {
    Fixture fixture;
    if (!fixture_init_projectile_with_damage(&fixture, 1u, 10.0f, 1.0f, 100u)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.emitted.count, 3u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(fixture.emitted.values[1].kind, BREAK_COMBAT_EVENT_DAMAGE);
    ASSERT_EQ(fixture.emitted.values[2].kind, BREAK_COMBAT_EVENT_DEATH);
    ASSERT_EQ(fixture.emitted.values[1].transaction, 1u);
    ASSERT_EQ(fixture.emitted.values[2].transaction, 1u);
    ASSERT_EQ(fixture.emitted.values[1].event_id, 2u);
    ASSERT_EQ(fixture.emitted.values[2].event_id, 3u);
    ASSERT_EQ(target_health(&fixture), 0);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 3u, 50000001u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.emitted.count, 3u);
    fixture_destroy(&fixture);
}

TEST(projectile_capacity_duplicates_and_legacy_pump_are_bounded) {
    Fixture fixture;
    if (!fixture_init_projectile(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_FALSE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.rejected, 1u);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 2u, LEVEL, 3u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 2u, 33333334u), 0u);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    ASSERT_EQ(stats.duplicates, 1u);
    ASSERT_EQ(stats.rejected, 2u);
    ASSERT_EQ(stats.projectiles_launched, 1u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 3u, LEVEL, 4u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 3u, 50000001u), 1u);
    ASSERT_EQ(shooter_ammo(&fixture), 30u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 2u);
    ASSERT_EQ(stats.projectiles_launched, 2u);
    fixture_destroy(&fixture);
}

TEST(velocity_failure_and_pending_capacity_are_atomic) {
    Fixture fixture;
    if (!fixture_init_projectile(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    fixture.velocity_fails = true;
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 0u);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    fixture.velocity_fails = false;
    fixture.inherited_velocity = vec3(0, 0, NAN);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 0u);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    fixture.inherited_velocity = vec3(0, 0, 0);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 3u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(break_kernel_projectile_clear(fixture.projectiles), BREAK_KERNEL_OK);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 2u, LEVEL, 4u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 2u, 33333334u), 0u);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(target_health(&fixture), 100);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    ASSERT_EQ(stats.rejected, 3u);
    ASSERT_EQ(stats.projectiles_launched, 1u);
    fixture_destroy(&fixture);
}

TEST(close_and_key_reuse_keep_original_projectile_context) {
    Fixture fixture;
    if (!fixture_init_projectile_replica(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_EQ(fixture.replicas.values[0].owner_id, fixture.shooter_id);
    ASSERT_TRUE(break_combat_session_close(fixture.session, CONNECTION));
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.target));
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[1].owner_id, 0u);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(fixture.emitted.values[1].source, fixture.shooter_id);
    ASSERT_NEQ(fixture.emitted.values[1].source, fixture.target_id);
    ASSERT_EQ(fixture.emitted.values[1].prediction_handle, 23u);
    ASSERT_EQ(target_health(&fixture), 93);
    fixture_destroy(&fixture);
}

TEST(two_connections_have_independent_replay_and_projectile_identity) {
    Fixture fixture;
    if (!fixture_init_projectile_replica(&fixture, 4u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(authenticate_connection(fixture.manager, 12u));
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(break_combat_session_open(fixture.session, 12u, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_TRUE(deliver(&fixture, 12u, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 2u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[0].projectile_id, 1u);
    ASSERT_EQ(fixture.replicas.values[1].projectile_id, 2u);
    ASSERT_EQ(fixture.replicas.values[0].owner_id, fixture.shooter_id);
    ASSERT_EQ(fixture.replicas.values[1].owner_id, fixture.shooter_id);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 2u);
    ASSERT_EQ(stats.projectiles_launched, 2u);
    ASSERT_TRUE(break_combat_session_close(fixture.session, CONNECTION));
    ASSERT_TRUE(deliver(&fixture, 12u, 2u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 2u, 33333334u), 1u);
    ASSERT_EQ(fixture.replicas.count, 3u);
    ASSERT_EQ(fixture.replicas.values[2].projectile_id, 3u);
    fixture_destroy(&fixture);
}

TEST(projectile_events_cannot_reenter_owner_advance) {
    Fixture fixture;
    if (!fixture_init_projectile(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.emitted.reenter_advance = true;
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.emitted.nested_advance_count, 2u);
    ASSERT_EQ(fixture.emitted.nested_advance_results[0], BREAK_KERNEL_REJECTED);
    ASSERT_EQ(fixture.emitted.nested_advance_results[1], BREAK_KERNEL_REJECTED);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(target_health(&fixture), 93);
    fixture_destroy(&fixture);
}

TEST(projectile_rebaseline_clears_old_domain_and_resizes_pending) {
    Fixture fixture;
    if (!fixture_init_projectile(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    World *new_world = world_create();
    ASSERT_NOT_NULL(new_world);
    world_register_component(new_world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    BreakKernel *new_kernel = break_kernel_create(new_world, NULL);
    ASSERT_NOT_NULL(new_kernel);
    Entity new_shooter = spawn_actor(new_kernel);
    Entity new_target = spawn_actor(new_kernel);
    BreakKernelItemDesc ammo = {1u, 1000u};
    BreakKernelWeaponDesc weapon = {1u, 1u, 7u, 32u, 0u, 1u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    ASSERT_EQ(break_kernel_item_define(new_kernel, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_define(new_kernel, &weapon), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_equip(new_kernel, new_shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_add(new_kernel, new_shooter, 1u, 32u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(new_kernel, new_shooter), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(new_kernel, new_shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_net_entity_map_rebind(fixture.entities, fixture.shooter_id, WORLD_KEY,
                                          new_shooter), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_rebind(fixture.entities, fixture.target_id, WORLD_KEY,
                                          new_target), BREAK_NET_ENTITY_OK);
    BreakKernelProjectileSystem *new_projectiles = NULL;
    BreakKernelProjectileConfig domain = {new_kernel, 2u};
    ASSERT_EQ(break_kernel_projectile_create(&domain, &new_projectiles), BREAK_KERNEL_OK);
    BreakCombatProjectileConfig projectile;
    memset(&projectile, 0, sizeof(projectile));
    projectile.system = new_projectiles;
    projectile.speed = 10.0f;
    projectile.speed_scale = 1.0f;
    projectile.lifetime = 1.0f;
    BreakCombatProjectileConfig wrong_domain = projectile;
    wrong_domain.system = fixture.projectiles;
    ASSERT_FALSE(break_combat_session_rebaseline_projectile(
        fixture.session, new_kernel, LEVEL + 1u, &wrong_domain));
    u32 active = 99u;
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active), BREAK_KERNEL_OK);
    ASSERT_EQ(active, 1u);
    ASSERT_TRUE(break_combat_session_rebaseline_projectile(
        fixture.session, new_kernel, LEVEL + 1u, &projectile));
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active), BREAK_KERNEL_OK);
    ASSERT_EQ(active, 0u);
    ASSERT_EQ(break_kernel_projectile_active_count(new_projectiles, &active), BREAK_KERNEL_OK);
    ASSERT_EQ(active, 0u);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, new_shooter));
    ASSERT_FALSE(deliver(&fixture, CONNECTION, 1u, LEVEL, 2u));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL + 1u, 3u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 4u, 66666668u), 1u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 5u, 83333335u),
              BREAK_KERNEL_OK);
    i32 health = 0;
    ASSERT_EQ(break_kernel_combat_health(new_kernel, new_target, &health), BREAK_KERNEL_OK);
    ASSERT_EQ(health, 93);
    ASSERT_EQ(fixture.emitted.count, 3u);
    ASSERT_EQ(fixture.emitted.values[1].event_id, 2u);
    ASSERT_EQ(fixture.emitted.values[1].level_generation, LEVEL + 1u);
    ASSERT_EQ(fixture.emitted.values[2].event_id, 3u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 2u);
    ASSERT_EQ(stats.rejected, 1u);
    ASSERT_EQ(stats.projectiles_launched, 2u);
    ASSERT_EQ(stats.projectile_impacts, 1u);
    break_kernel_projectile_destroy(fixture.projectiles);
    break_kernel_destroy(fixture.kernel);
    world_destroy(fixture.world);
    fixture.kernel = new_kernel;
    fixture.world = new_world;
    fixture.shooter = new_shooter;
    fixture.target = new_target;
    fixture.projectiles = new_projectiles;
    fixture_destroy(&fixture);
}

TEST(projectile_block_releases_notification_capacity_without_damage) {
    Fixture fixture;
    if (!fixture_init_projectile(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.block_hit = true;
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectile_blocked, 1u);
    ASSERT_EQ(stats.projectile_impacts, 0u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(target_health(&fixture), 100);
    fixture.block_hit = false;
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 2u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 3u, 50000001u), 1u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 2u);
    ASSERT_EQ(stats.projectiles_launched, 2u);
    ASSERT_EQ(fixture.emitted.count, 2u);
    fixture_destroy(&fixture);
}

TEST(projectile_expiry_releases_notification_capacity_without_raycast) {
    Fixture fixture;
    if (!fixture_init_projectile(&fixture, 1u, 10.0f, 0.001f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectile_expired, 1u);
    ASSERT_EQ(stats.projectile_errors, 0u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 2u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 3u, 50000001u), 1u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 2u);
    ASSERT_EQ(stats.projectiles_launched, 2u);
    ASSERT_EQ(fixture.emitted.count, 2u);
    fixture_destroy(&fixture);
}

TEST(projectile_configuration_rejects_invalid_parameters_and_kernel_mismatch) {
    Fixture fixture;
    if (!fixture_init(&fixture)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    BreakKernelProjectileSystem *projectiles = NULL;
    BreakKernelProjectileConfig domain = {fixture.kernel, 1u};
    ASSERT_EQ(break_kernel_projectile_create(&domain, &projectiles), BREAK_KERNEL_OK);
    BreakCombatProjectileConfig projectile;
    memset(&projectile, 0, sizeof(projectile));
    projectile.system = projectiles;
    projectile.speed = 0.0f;
    projectile.speed_scale = 1.0f;
    projectile.lifetime = 1.0f;
    BreakCombatSessionConfig config;
    memset(&config, 0, sizeof(config));
    config.kernel = fixture.kernel;
    config.hit_provider.user = &fixture.target;
    config.hit_provider.raycast = target_raycast;
    config.entities = fixture.entities;
    config.world_key = WORLD_KEY;
    config.max_connections = 1u;
    config.level_generation = LEVEL;
    config.projectile = &projectile;
    ASSERT_TRUE(break_combat_session_create(&config) == NULL);
    projectile.speed = 10.0f;
    projectile.lifetime = 0.0009f;
    ASSERT_TRUE(break_combat_session_create(&config) == NULL);
    projectile.lifetime = 1.0f;
    projectile.system = NULL;
    ASSERT_TRUE(break_combat_session_create(&config) == NULL);
    projectile.system = projectiles;
    BreakKernel *other_kernel = break_kernel_create(fixture.world, NULL);
    ASSERT_NOT_NULL(other_kernel);
    config.kernel = other_kernel;
    ASSERT_TRUE(break_combat_session_create(&config) == NULL);
    break_kernel_destroy(other_kernel);
    break_kernel_projectile_destroy(projectiles);
    fixture_destroy(&fixture);
}

TEST(projectile_replica_spawn_precedes_shot_and_preserves_launch_fields) {
    Fixture fixture;
    if (!fixture_init_projectile_replica(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.inherited_velocity = vec3(4.0f, 5.0f, 6.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_pose(&fixture, CONNECTION, 1u, LEVEL, 1u,
                             vec3(1.0f, 2.0f, 3.0f), vec3(0.0f, 0.0f, 2.0f)));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.trace_count, 2u);
    ASSERT_EQ(fixture.trace[0], TRACE_PROJECTILE_SPAWN);
    ASSERT_EQ(fixture.trace[1], TRACE_SHOT);
    const BreakProjectileReplicaEvent *spawn = &fixture.replicas.values[0];
    ASSERT_EQ(spawn->kind, BREAK_PROJECTILE_REPLICA_SPAWN);
    ASSERT_EQ(spawn->retirement, BREAK_PROJECTILE_RETIRE_NONE);
    ASSERT_EQ(spawn->flags, 0u);
    ASSERT_EQ(spawn->event_id, 1u);
    ASSERT_EQ(spawn->projectile_id, 1u);
    ASSERT_EQ(spawn->level_generation, LEVEL);
    ASSERT_EQ(spawn->owner_id, fixture.shooter_id);
    ASSERT_EQ(spawn->host_id, 0u);
    ASSERT_EQ(spawn->weapon_id, 1u);
    ASSERT_EQ(spawn->initial_position.e[0], 1.0f);
    ASSERT_EQ(spawn->initial_position.e[1], 2.0f);
    ASSERT_EQ(spawn->initial_position.e[2], 3.0f);
    ASSERT_EQ(spawn->initial_direction.e[2], 2.0f);
    f32 along = 6.0f / sqrtf(77.0f);
    ASSERT_FLOAT_EQ(spawn->inherited_velocity.e[0], 4.0f * along, 1e-5f);
    ASSERT_FLOAT_EQ(spawn->inherited_velocity.e[1], 5.0f * along, 1e-5f);
    ASSERT_FLOAT_EQ(spawn->inherited_velocity.e[2], 6.0f * along, 1e-5f);
    ASSERT_EQ(fixture.emitted.values[0].event_id, 2u);
    u8 wire[BREAK_PROJECTILE_WIRE_BYTES];
    ASSERT_EQ(break_projectile_replica_encode(spawn, wire, sizeof(wire)),
              BREAK_PROJECTILE_WIRE_OK);
    fixture_destroy(&fixture);
}

static bool spawn_inherited_for(Vec3 shooter_velocity, Vec3 direction, Vec3 *out) {
    Fixture fixture;
    bool ok = fixture_init_projectile_replica(&fixture, 1u, 10.0f, 1.0f);
    if (ok) {
        fixture.inherited_velocity = shooter_velocity;
        ok = break_combat_session_open(fixture.session, CONNECTION, fixture.shooter) &&
             deliver_pose(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 0.0f),
                          direction) &&
             break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u) == 1u &&
             fixture.replicas.count == 1u &&
             fixture.replicas.values[0].kind == BREAK_PROJECTILE_REPLICA_SPAWN;
        if (ok) *out = fixture.replicas.values[0].inherited_velocity;
    }
    fixture_destroy(&fixture);
    return ok;
}

/* CSingle::GetFiringVelocity: the shooter velocity counts only along the
 * firing direction, sv.v * max(0, dot(normalize(sv.v), dir)), and a speed
 * with len2 <= 0.01 contributes nothing. A non-finite callback value is
 * rejected before launch. */
TEST(projectile_inherited_velocity_scales_by_firing_direction) {
    Vec3 inherited;
    ASSERT_TRUE(spawn_inherited_for(vec3(3.0f, 0.0f, 4.0f), vec3(0.0f, 0.0f, 2.0f),
                                    &inherited));
    ASSERT_FLOAT_EQ(inherited.e[0], 2.4f, 1e-5f);
    ASSERT_FLOAT_EQ(inherited.e[1], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(inherited.e[2], 3.2f, 1e-5f);
    ASSERT_TRUE(spawn_inherited_for(vec3(0.0f, 0.0f, -10.0f), vec3(0.0f, 0.0f, 1.0f),
                                    &inherited));
    ASSERT_EQ(inherited.e[0], 0.0f);
    ASSERT_EQ(inherited.e[1], 0.0f);
    ASSERT_EQ(inherited.e[2], 0.0f);
    ASSERT_TRUE(spawn_inherited_for(vec3(5.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f),
                                    &inherited));
    ASSERT_EQ(inherited.e[0], 0.0f);
    ASSERT_EQ(inherited.e[2], 0.0f);
    ASSERT_TRUE(spawn_inherited_for(vec3(0.0f, 0.0f, 0.09f), vec3(0.0f, 0.0f, 1.0f),
                                    &inherited));
    ASSERT_EQ(inherited.e[2], 0.0f);
    ASSERT_TRUE(spawn_inherited_for(vec3(0.0f, 0.0f, 0.11f), vec3(0.0f, 0.0f, 1.0f),
                                    &inherited));
    ASSERT_FLOAT_EQ(inherited.e[2], 0.11f, 1e-6f);
}

TEST(projectile_replica_is_absent_for_legacy_and_failed_launches) {
    Fixture fixture;
    BreakCombatSessionStats stats;
    if (!fixture_init_projectile(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 0u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].event_id, 1u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectiles_launched, 1u);
    fixture_destroy(&fixture);

    if (!fixture_init_projectile_replica(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    fixture.velocity_fails = true;
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 0u);
    ASSERT_EQ(fixture.replicas.count, 0u);
    ASSERT_EQ(fixture.trace_count, 0u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectiles_launched, 0u);
    fixture.velocity_fails = false;
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_EQ(fixture.trace_count, 2u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectiles_launched, 1u);

    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 3u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 2u, 33333334u), 0u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_EQ(fixture.trace_count, 2u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectiles_launched, 1u);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 2u, LEVEL, 4u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 2u, 33333334u), 0u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_EQ(fixture.trace_count, 2u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectiles_launched, 1u);
    fixture_destroy(&fixture);

    if (!fixture_init_with_reactor(&fixture, NULL, NULL, 0u, 7u,
                                   0.0f, 0.0f, true)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(fixture.replicas.count, 0u);
    ASSERT_EQ(fixture.trace_count, 2u);
    ASSERT_EQ(fixture.trace[0], TRACE_SHOT);
    ASSERT_EQ(fixture.trace[1], TRACE_DAMAGE);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(fixture.emitted.values[0].event_id, 1u);
    ASSERT_EQ(fixture.emitted.values[1].event_id, 2u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectiles_launched, 0u);
    fixture_destroy(&fixture);
}

TEST(projectile_replica_retire_follows_lethal_damage_and_death) {
    Fixture fixture;
    if (!fixture_init_projectile_replica_with_damage(&fixture, 1u, 10.0f, 1.0f, 100u)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.trace_count, 5u);
    ASSERT_EQ(fixture.trace[0], TRACE_PROJECTILE_SPAWN);
    ASSERT_EQ(fixture.trace[1], TRACE_SHOT);
    ASSERT_EQ(fixture.trace[2], TRACE_DAMAGE);
    ASSERT_EQ(fixture.trace[3], TRACE_DEATH);
    ASSERT_EQ(fixture.trace[4], TRACE_PROJECTILE_RETIRE);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[1].kind, BREAK_PROJECTILE_REPLICA_RETIRE);
    ASSERT_EQ(fixture.replicas.values[1].event_id, 5u);
    ASSERT_EQ(fixture.replicas.values[1].projectile_id, 1u);
    ASSERT_EQ(fixture.replicas.values[1].level_generation, LEVEL);
    ASSERT_EQ(fixture.replicas.values[1].retirement, BREAK_PROJECTILE_RETIRE_IMPACT);
    ASSERT_EQ(fixture.replicas.values[1].flags, 0u);
    ASSERT_EQ(fixture.replicas.values[1].weapon_id, 0u);
    ASSERT_EQ(fixture.replicas.values[1].owner_id, 0u);
    ASSERT_EQ(fixture.replicas.values[1].host_id, 0u);
    ASSERT_EQ(fixture.replicas.values[1].initial_position.e[0], 0.0f);
    ASSERT_EQ(fixture.replicas.values[1].initial_position.e[1], 0.0f);
    ASSERT_EQ(fixture.replicas.values[1].initial_position.e[2], 0.0f);
    ASSERT_EQ(fixture.replicas.values[1].initial_direction.e[0], 0.0f);
    ASSERT_EQ(fixture.replicas.values[1].initial_direction.e[1], 0.0f);
    ASSERT_EQ(fixture.replicas.values[1].initial_direction.e[2], 0.0f);
    ASSERT_EQ(fixture.replicas.values[1].inherited_velocity.e[0], 0.0f);
    ASSERT_EQ(fixture.replicas.values[1].inherited_velocity.e[1], 0.0f);
    ASSERT_EQ(fixture.replicas.values[1].inherited_velocity.e[2], 0.0f);
    ASSERT_EQ(fixture.emitted.count, 3u);
    ASSERT_EQ(fixture.emitted.values[1].event_id, 3u);
    ASSERT_EQ(fixture.emitted.values[2].event_id, 4u);
    ASSERT_EQ(target_health(&fixture), 0);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 3u, 50000001u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.trace_count, 5u);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.emitted.count, 3u);
    u8 wire[BREAK_PROJECTILE_WIRE_BYTES];
    ASSERT_EQ(break_projectile_replica_encode(&fixture.replicas.values[1], wire, sizeof(wire)),
              BREAK_PROJECTILE_WIRE_OK);
    fixture_destroy(&fixture);
}

TEST(projectile_replica_retire_blocked_emits_no_damage) {
    Fixture fixture;
    if (!fixture_init_projectile_replica(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.block_hit = true;
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.trace_count, 3u);
    ASSERT_EQ(fixture.trace[0], TRACE_PROJECTILE_SPAWN);
    ASSERT_EQ(fixture.trace[1], TRACE_SHOT);
    ASSERT_EQ(fixture.trace[2], TRACE_PROJECTILE_RETIRE);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[1].event_id, 3u);
    ASSERT_EQ(fixture.replicas.values[1].projectile_id, 1u);
    ASSERT_EQ(fixture.replicas.values[1].retirement, BREAK_PROJECTILE_RETIRE_BLOCKED);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 3u, 50000001u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.trace_count, 3u);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    fixture_destroy(&fixture);
}

TEST(projectile_replica_retire_expired_emits_no_damage) {
    Fixture fixture;
    if (!fixture_init_projectile_replica(&fixture, 1u, 10.0f, 0.001f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.trace_count, 3u);
    ASSERT_EQ(fixture.trace[0], TRACE_PROJECTILE_SPAWN);
    ASSERT_EQ(fixture.trace[1], TRACE_SHOT);
    ASSERT_EQ(fixture.trace[2], TRACE_PROJECTILE_RETIRE);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[1].event_id, 3u);
    ASSERT_EQ(fixture.replicas.values[1].projectile_id, 1u);
    ASSERT_EQ(fixture.replicas.values[1].retirement, BREAK_PROJECTILE_RETIRE_EXPIRED);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 3u, 50000001u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.trace_count, 3u);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    fixture_destroy(&fixture);
}

TEST(projectile_replica_rebaseline_preserves_event_highwater) {
    Fixture fixture;
    if (!fixture_init_projectile_replica(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_EQ(fixture.replicas.values[0].event_id, 1u);
    ASSERT_EQ(fixture.replicas.values[0].projectile_id, 1u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].event_id, 2u);
    BreakCombatProjectileConfig projectile;
    memset(&projectile, 0, sizeof(projectile));
    projectile.system = fixture.projectiles;
    projectile.speed = 10.0f;
    projectile.speed_scale = 1.0f;
    projectile.lifetime = 1.0f;
    projectile.inherited_velocity = trusted_velocity;
    projectile.velocity_user = &fixture;
    ASSERT_TRUE(break_combat_session_rebaseline_projectile(
        fixture.session, fixture.kernel, LEVEL + 1u, &projectile));
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_EQ(fixture.trace_count, 2u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL + 1u, 2u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 2u, 33333334u), 1u);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[1].kind, BREAK_PROJECTILE_REPLICA_SPAWN);
    ASSERT_EQ(fixture.replicas.values[1].event_id, 3u);
    ASSERT_EQ(fixture.replicas.values[1].projectile_id, 2u);
    ASSERT_EQ(fixture.replicas.values[1].level_generation, LEVEL + 1u);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(fixture.emitted.values[1].event_id, 4u);
    ASSERT_EQ(fixture.trace_count, 4u);
    ASSERT_EQ(fixture.trace[0], TRACE_PROJECTILE_SPAWN);
    ASSERT_EQ(fixture.trace[1], TRACE_SHOT);
    ASSERT_EQ(fixture.trace[2], TRACE_PROJECTILE_SPAWN);
    ASSERT_EQ(fixture.trace[3], TRACE_SHOT);
    fixture_destroy(&fixture);
}

TEST(projectile_replica_new_kernel_can_restart_projectile_ids) {
    Fixture fixture;
    if (!fixture_init_projectile_replica(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_EQ(fixture.replicas.values[0].event_id, 1u);
    ASSERT_EQ(fixture.replicas.values[0].projectile_id, 1u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].event_id, 2u);
    World *new_world = world_create();
    ASSERT_NOT_NULL(new_world);
    world_register_component(new_world, BREAK_KERNEL_POSITION_COMPONENT, sizeof(Vec3));
    BreakKernel *new_kernel = break_kernel_create(new_world, NULL);
    ASSERT_NOT_NULL(new_kernel);
    Entity new_shooter = spawn_actor(new_kernel);
    Entity new_target = spawn_actor(new_kernel);
    BreakKernelItemDesc ammo = {1u, 1000u};
    BreakKernelWeaponDesc weapon = {1u, 1u, 7u, 32u, 0u, 1u, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, false, 0.0f};
    ASSERT_EQ(break_kernel_item_define(new_kernel, &ammo), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_define(new_kernel, &weapon), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_equip(new_kernel, new_shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_inventory_add(new_kernel, new_shooter, 1u, 32u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(new_kernel, new_shooter), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(new_kernel, new_shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_net_entity_map_rebind(fixture.entities, fixture.shooter_id, WORLD_KEY,
                                          new_shooter), BREAK_NET_ENTITY_OK);
    ASSERT_EQ(break_net_entity_map_rebind(fixture.entities, fixture.target_id, WORLD_KEY,
                                          new_target), BREAK_NET_ENTITY_OK);
    BreakKernelProjectileSystem *new_projectiles = NULL;
    BreakKernelProjectileConfig domain = {new_kernel, 1u};
    ASSERT_EQ(break_kernel_projectile_create(&domain, &new_projectiles), BREAK_KERNEL_OK);
    BreakCombatProjectileConfig projectile;
    memset(&projectile, 0, sizeof(projectile));
    projectile.system = new_projectiles;
    projectile.speed = 10.0f;
    projectile.speed_scale = 1.0f;
    projectile.lifetime = 1.0f;
    projectile.inherited_velocity = trusted_velocity;
    projectile.velocity_user = &fixture;
    ASSERT_TRUE(break_combat_session_rebaseline_projectile(
        fixture.session, new_kernel, LEVEL + 1u, &projectile));
    u32 active = 99u;
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active), BREAK_KERNEL_OK);
    ASSERT_EQ(active, 0u);
    ASSERT_EQ(break_kernel_projectile_active_count(new_projectiles, &active), BREAK_KERNEL_OK);
    ASSERT_EQ(active, 0u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_EQ(fixture.trace_count, 2u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, new_shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL + 1u, 2u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 2u, 33333334u), 1u);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[1].kind, BREAK_PROJECTILE_REPLICA_SPAWN);
    ASSERT_EQ(fixture.replicas.values[1].event_id, 3u);
    ASSERT_EQ(fixture.replicas.values[1].projectile_id, 1u);
    ASSERT_EQ(fixture.replicas.values[1].level_generation, LEVEL + 1u);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(fixture.emitted.values[1].event_id, 4u);
    break_kernel_projectile_destroy(fixture.projectiles);
    break_kernel_destroy(fixture.kernel);
    world_destroy(fixture.world);
    fixture.kernel = new_kernel;
    fixture.world = new_world;
    fixture.shooter = new_shooter;
    fixture.target = new_target;
    fixture.projectiles = new_projectiles;
    fixture_destroy(&fixture);
}

TEST(projectile_replica_callbacks_cannot_reenter_session) {
    Fixture fixture;
    if (!fixture_init_projectile_replica(&fixture, 1u, 10.0f, 0.001f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.replica_reenter = true;
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.replica_nested_processed, 0u);
    ASSERT_EQ(fixture.replica_nested_advance_count, 2u);
    ASSERT_EQ(fixture.replica_nested_advance[0], BREAK_KERNEL_REJECTED);
    ASSERT_EQ(fixture.replica_nested_advance[1], BREAK_KERNEL_REJECTED);
    ASSERT_EQ(fixture.trace_count, 3u);
    ASSERT_EQ(fixture.trace[0], TRACE_PROJECTILE_SPAWN);
    ASSERT_EQ(fixture.trace[1], TRACE_SHOT);
    ASSERT_EQ(fixture.trace[2], TRACE_PROJECTILE_RETIRE);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(target_health(&fixture), 100);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    ASSERT_EQ(stats.projectiles_launched, 1u);
    ASSERT_EQ(stats.projectile_expired, 1u);
    ASSERT_EQ(stats.projectile_errors, 0u);
    fixture_destroy(&fixture);
}

TEST(server_origin_replaces_client_origin_and_aims_at_claimed_hit) {
    Fixture fixture;
    if (!fixture_init_origin(&fixture, true)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 2.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(fixture.origin_calls, 1u);
    ASSERT_EQ(fixture.ray_calls, 1u);
    ASSERT_EQ(fixture.ray_origin.e[0], 0.0f);
    ASSERT_EQ(fixture.ray_origin.e[1], 0.0f);
    ASSERT_EQ(fixture.ray_origin.e[2], 0.0f);
    ASSERT_FLOAT_EQ(fixture.ray_direction.e[0], 0.0f, 1e-6);
    ASSERT_FLOAT_EQ(fixture.ray_direction.e[1], 0.0f, 1e-6);
    ASSERT_FLOAT_EQ(fixture.ray_direction.e[2], 1.0f, 1e-6);
    ASSERT_FLOAT_EQ(fixture.ray_max_distance, 104.0f, 1e-4);
    ASSERT_EQ(target_health(&fixture), 93);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(fixture.emitted.values[1].kind, BREAK_COMBAT_EVENT_DAMAGE);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    ASSERT_EQ(stats.rejected, 0u);
    fixture_destroy(&fixture);
}

TEST(tampered_client_origin_cannot_bypass_server_occlusion) {
    Fixture fixture;
    if (!fixture_init_origin(&fixture, true)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, -1.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.5f),
                            vec3(0.0f, 0.0f, 1.0f), 1.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(fixture.origin_calls, 1u);
    ASSERT_EQ(fixture.ray_calls, 1u);
    ASSERT_EQ(fixture.ray_origin.e[2], -1.0f);
    ASSERT_FLOAT_EQ(fixture.ray_direction.e[2], 1.0f, 1e-6);
    ASSERT_FLOAT_EQ(fixture.ray_max_distance, 6.5f, 1e-5);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(fixture.emitted.values[0].flags & BREAK_COMBAT_EVENT_FLAG_HIT, 0u);
    ASSERT_EQ(fixture.emitted.values[0].target, 0u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    fixture_destroy(&fixture);
}

TEST(unregistered_origin_keeps_client_ray_unchanged) {
    Fixture fixture;
    if (!fixture_init_origin(&fixture, false)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, -1.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(1.0f, 2.0f, 3.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(fixture.origin_calls, 0u);
    ASSERT_EQ(fixture.ray_calls, 1u);
    ASSERT_EQ(fixture.ray_origin.e[0], 1.0f);
    ASSERT_EQ(fixture.ray_origin.e[1], 2.0f);
    ASSERT_EQ(fixture.ray_origin.e[2], 3.0f);
    ASSERT_EQ(fixture.ray_direction.e[0], 0.0f);
    ASSERT_EQ(fixture.ray_direction.e[1], 0.0f);
    ASSERT_EQ(fixture.ray_direction.e[2], 1.0f);
    ASSERT_EQ(fixture.ray_max_distance, 100.0f);
    ASSERT_EQ(target_health(&fixture), 93);
    fixture_destroy(&fixture);
}

TEST(origin_failure_nan_or_coincident_claim_rejects_without_firing) {
    for (u32 mode = 0u; mode < 3u; ++mode) {
        Fixture fixture;
        if (!fixture_init_origin(&fixture, true)) {
            fixture_destroy(&fixture);
            ASSERT_TRUE(false);
        }
        fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
        if (mode == 0u) fixture.origin_fails = true;
        if (mode == 1u) fixture.origin_nan = true;
        if (mode == 2u) fixture.server_origin = vec3(0.0f, 0.0f, 104.0f);
        ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
        ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                                vec3(0.0f, 0.0f, 2.0f), 100.0f));
        ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
        BreakCombatSessionStats stats;
        break_combat_session_stats(fixture.session, &stats);
        ASSERT_EQ(fixture.origin_calls, 1u);
        ASSERT_EQ(fixture.ray_calls, 0u);
        ASSERT_EQ(stats.rejected, 1u);
        ASSERT_EQ(stats.accepted, 0u);
        ASSERT_EQ(fixture.emitted.count, 0u);
        ASSERT_EQ(shooter_ammo(&fixture), 32u);
        ASSERT_EQ(target_health(&fixture), 100);
        fixture.origin_fails = false;
        fixture.origin_nan = false;
        fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
        ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 2u, vec3(0.0f, 0.0f, 4.0f),
                                vec3(0.0f, 0.0f, 2.0f), 100.0f));
        ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
        break_combat_session_stats(fixture.session, &stats);
        ASSERT_EQ(stats.accepted, 1u);
        ASSERT_EQ(stats.duplicates, 0u);
        ASSERT_EQ(target_health(&fixture), 93);
        fixture_destroy(&fixture);
    }
}

TEST(degenerate_direction_with_server_origin_rejects_without_firing) {
    const Vec3 directions[2] = {vec3(1e-7f, 0.0f, 0.0f), vec3(1e20f, 0.0f, 0.0f)};
    for (u32 mode = 0u; mode < 2u; ++mode) {
        Fixture fixture;
        if (!fixture_init_origin(&fixture, true)) {
            fixture_destroy(&fixture);
            ASSERT_TRUE(false);
        }
        fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
        ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
        ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                                directions[mode], 100.0f));
        ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
        BreakCombatSessionStats stats;
        break_combat_session_stats(fixture.session, &stats);
        ASSERT_EQ(fixture.ray_calls, 0u);
        ASSERT_EQ(stats.rejected, 1u);
        ASSERT_EQ(stats.accepted, 0u);
        ASSERT_EQ(fixture.emitted.count, 0u);
        ASSERT_EQ(shooter_ammo(&fixture), 32u);
        ASSERT_EQ(target_health(&fixture), 100);
        ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 2u, vec3(0.0f, 0.0f, 4.0f),
                                vec3(0.0f, 0.0f, 2.0f), 100.0f));
        ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
        break_combat_session_stats(fixture.session, &stats);
        ASSERT_EQ(stats.accepted, 1u);
        ASSERT_EQ(stats.duplicates, 0u);
        ASSERT_EQ(target_health(&fixture), 93);
        fixture_destroy(&fixture);
    }
}

static bool spawn_matches(const BreakProjectileReplicaEvent *spawn,
                          Vec3 position, Vec3 direction) {
    if (spawn->kind != BREAK_PROJECTILE_REPLICA_SPAWN) return false;
    for (u32 axis = 0u; axis < 3u; ++axis) {
        if (spawn->initial_position.e[axis] != position.e[axis] ||
            fabsf(spawn->initial_direction.e[axis] - direction.e[axis]) > 1e-6f) {
            return false;
        }
    }
    return true;
}

TEST(projectile_launches_from_server_origin_toward_claimed_hit) {
    Fixture fixture;
    if (!fixture_init_projectile_origin(&fixture, true, 7u, 0.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 2.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.origin_calls, 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_TRUE(spawn_matches(&fixture.replicas.values[0], vec3(0.0f, 0.0f, 0.0f),
                              vec3(0.0f, 0.0f, 1.0f)));
    ASSERT_EQ(fixture.trace_count, 2u);
    ASSERT_EQ(fixture.trace[0], TRACE_PROJECTILE_SPAWN);
    ASSERT_EQ(fixture.trace[1], TRACE_SHOT);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.ray_calls, 1u);
    ASSERT_EQ(fixture.ray_origin.e[0], 0.0f);
    ASSERT_EQ(fixture.ray_origin.e[1], 0.0f);
    ASSERT_EQ(fixture.ray_origin.e[2], 0.0f);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(fixture.emitted.values[1].kind, BREAK_COMBAT_EVENT_DAMAGE);
    ASSERT_EQ(fixture.emitted.values[1].health, 93);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[1].kind, BREAK_PROJECTILE_REPLICA_RETIRE);
    ASSERT_EQ(fixture.replicas.values[1].retirement, BREAK_PROJECTILE_RETIRE_IMPACT);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    ASSERT_EQ(stats.rejected, 0u);
    ASSERT_EQ(stats.projectiles_launched, 1u);
    ASSERT_EQ(stats.projectile_impacts, 1u);
    fixture_destroy(&fixture);
}

TEST(projectile_direction_points_from_server_origin_to_claimed_hit) {
    Fixture fixture;
    if (!fixture_init_projectile_origin(&fixture, true, 7u, 0.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(1.0f, 0.0f, 0.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.origin_calls, 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    const BreakProjectileReplicaEvent *spawn = &fixture.replicas.values[0];
    ASSERT_EQ(spawn->kind, BREAK_PROJECTILE_REPLICA_SPAWN);
    ASSERT_EQ(spawn->initial_position.e[0], 1.0f);
    ASSERT_EQ(spawn->initial_position.e[1], 0.0f);
    ASSERT_EQ(spawn->initial_position.e[2], 0.0f);
    Vec3 expected = vec3_normalize(vec3(-1.0f, 0.0f, 104.0f));
    Vec3 got = spawn->initial_direction;
    ASSERT_TRUE(vec3_dot(got, expected) >= 1.0f - 1e-6f);
    ASSERT_TRUE(fabsf(got.e[0]) > 1e-3f);
    ASSERT_TRUE(vec3_dot(got, vec3(0.0f, 0.0f, 1.0f)) < 1.0f - 1e-5f);
    fixture_destroy(&fixture);
}

/* NetShoot computes the server direction before NetGetFiringVelocity(dir),
 * so the inherited part is taken along the server-resolved direction. */
TEST(projectile_inherited_velocity_uses_server_direction) {
    Fixture fixture;
    if (!fixture_init_projectile_origin(&fixture, true, 7u, 0.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(10.0f, 0.0f, 0.0f);
    fixture.inherited_velocity = vec3(-3.0f, 0.0f, 0.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 0.0f),
                            vec3(0.0f, 0.0f, 1.0f), 10.0f));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    const BreakProjectileReplicaEvent *spawn = &fixture.replicas.values[0];
    Vec3 server_dir = vec3_normalize(vec3(-10.0f, 0.0f, 10.0f));
    ASSERT_TRUE(vec3_dot(spawn->initial_direction, server_dir) >= 1.0f - 1e-6f);
    f32 along = vec3_dot(vec3(-1.0f, 0.0f, 0.0f), server_dir);
    ASSERT_FLOAT_EQ(spawn->inherited_velocity.e[0], -3.0f * along, 1e-5f);
    ASSERT_EQ(spawn->inherited_velocity.e[1], 0.0f);
    ASSERT_EQ(spawn->inherited_velocity.e[2], 0.0f);
    fixture_destroy(&fixture);
}

/* A kernel launch failure after the Session accepted the request (here an
 * unequipped weapon) spends no ammo, emits nothing, keeps no pending slot
 * and leaves the sequence deliverable again. */
TEST(projectile_kernel_launch_failure_has_no_side_effects) {
    Fixture fixture;
    if (!fixture_init_projectile_replica(&fixture, 1u, 10.0f, 1.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_EQ(break_kernel_weapon_unequip(fixture.kernel, fixture.shooter), BREAK_KERNEL_OK);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 1u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 0u);
    ASSERT_EQ(fixture.replicas.count, 0u);
    ASSERT_EQ(fixture.emitted.count, 0u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 0u);
    ASSERT_EQ(stats.rejected, 1u);
    ASSERT_EQ(stats.projectiles_launched, 0u);
    ASSERT_EQ(break_kernel_weapon_equip(fixture.kernel, fixture.shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_begin_reload(fixture.kernel, fixture.shooter),
              BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(fixture.kernel, fixture.shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    ASSERT_TRUE(deliver(&fixture, CONNECTION, 1u, LEVEL, 2u));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    ASSERT_EQ(stats.projectiles_launched, 1u);
    fixture_destroy(&fixture);
}

/* The Session's spread random stream: splitmix64 from spread_seed, two draws
 * (rx then rz) per shot with non-zero spread, each the top 24 bits mapped
 * to [0,1] and shifted by -0.5. */
static u64 spread_test_next(u64 *state) {
    u64 z = (*state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

static f32 spread_test_offset(u64 *state) {
    return (f32)(spread_test_next(state) >> 40) / 16777215.0f - 0.5f;
}

static void spread_reset(void) { memset(&g_spread, 0, sizeof(g_spread)); }

/* NetShoot: dir = ApplySpread(NetGetFiringDir(hit, pos), GetSpread()); the
 * first shot uses min spread plus the speed term, and the shot after the
 * next spread update also carries the attack. */
TEST(hitscan_applies_weapon_spread_to_server_direction) {
    Fixture fixture;
    g_spread.minimum = 2.0f;
    g_spread.attack = 1.0f;
    g_spread.seed = 0x1234u;
    bool ready = fixture_init_origin(&fixture, true);
    spread_reset();
    if (!ready) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    u64 state = 0x1234u;
    f32 rx = spread_test_offset(&state);
    f32 rz = spread_test_offset(&state);
    Vec3 expected;
    ASSERT_EQ(break_kernel_apply_spread(vec3(0.0f, 0.0f, 1.0f), 2.0f, rx, rz, &expected),
              BREAK_KERNEL_OK);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(fixture.ray_direction.e[axis], expected.e[axis], 1e-6f);
    }
    ASSERT_TRUE(fabsf(fixture.ray_direction.e[0]) + fabsf(fixture.ray_direction.e[1]) > 1e-4f);
    ASSERT_FLOAT_EQ(fixture.ray_max_distance, 104.0f, 1e-4f);
    ASSERT_EQ(break_kernel_weapon_spread_update(fixture.kernel, fixture.shooter, 0.0f),
              BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(fixture.kernel, fixture.shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 2u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    rx = spread_test_offset(&state);
    rz = spread_test_offset(&state);
    ASSERT_EQ(break_kernel_apply_spread(vec3(0.0f, 0.0f, 1.0f), 3.0f, rx, rz, &expected),
              BREAK_KERNEL_OK);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(fixture.ray_direction.e[axis], expected.e[axis], 1e-6f);
    }
    fixture_destroy(&fixture);
}

/* Projectile: spread is applied to the server direction before the
 * inherited velocity is taken along it; the speed term uses the trusted
 * shooter velocity. */
TEST(projectile_applies_weapon_spread_before_inherited_velocity) {
    Fixture fixture;
    g_spread.minimum = 1.0f;
    g_spread.speed_m = 0.5f;
    g_spread.seed = 77u;
    bool ready = fixture_init_projectile_origin(&fixture, true, 7u, 0.0f);
    spread_reset();
    if (!ready) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    fixture.inherited_velocity = vec3(0.0f, 0.0f, 4.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 0.0f),
                            vec3(0.0f, 0.0f, 1.0f), 10.0f));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    const BreakProjectileReplicaEvent *spawn = &fixture.replicas.values[0];
    u64 state = 77u;
    f32 rx = spread_test_offset(&state);
    f32 rz = spread_test_offset(&state);
    Vec3 expected;
    ASSERT_EQ(break_kernel_apply_spread(vec3(0.0f, 0.0f, 1.0f), 1.0f + 0.5f * 4.0f, rx, rz,
                                        &expected), BREAK_KERNEL_OK);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(spawn->initial_direction.e[axis], expected.e[axis], 1e-6f);
    }
    ASSERT_TRUE(spawn->initial_direction.e[2] < 1.0f - 1e-6f);
    f32 along = expected.e[2];
    ASSERT_FLOAT_EQ(spawn->inherited_velocity.e[2], 4.0f * along, 1e-5f);
    ASSERT_EQ(spawn->inherited_velocity.e[0], 0.0f);
    fixture_destroy(&fixture);
}

/* CSingle::GetSpread adds |v| * speed_m for every shot; with a registered
 * shooter velocity callback the hitscan path uses the trusted velocity too,
 * and a failing or non-finite callback rejects the shot before it fires. */
TEST(hitscan_spread_speed_term_uses_trusted_shooter_velocity) {
    Fixture fixture;
    g_spread.minimum = 1.0f;
    g_spread.speed_m = 0.5f;
    g_spread.seed = 41u;
    g_spread.hitscan_velocity = true;
    bool ready = fixture_init_origin(&fixture, true);
    spread_reset();
    if (!ready) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    fixture.inherited_velocity = vec3(3.0f, 0.0f, 4.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(fixture.velocity_calls, 1u);
    u64 state = 41u;
    f32 rx = spread_test_offset(&state);
    f32 rz = spread_test_offset(&state);
    Vec3 expected;
    ASSERT_EQ(break_kernel_apply_spread(vec3(0.0f, 0.0f, 1.0f), 1.0f + 0.5f * 5.0f, rx, rz,
                                        &expected), BREAK_KERNEL_OK);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(fixture.ray_direction.e[axis], expected.e[axis], 1e-6f);
    }
    u32 ammo = shooter_ammo(&fixture);
    fixture.velocity_fails = true;
    ASSERT_EQ(break_kernel_weapon_tick(fixture.kernel, fixture.shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 2u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    fixture.velocity_fails = false;
    fixture.inherited_velocity = vec3(NAN, 0.0f, 0.0f);
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 3u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    ASSERT_EQ(shooter_ammo(&fixture), ammo);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    ASSERT_EQ(stats.rejected, 2u);
    fixture.inherited_velocity = vec3(0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 4u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    /* the two rejected requests drew nothing: this shot takes the stream's
     * second pair, at the spread after one shot's update (attack 0 here) */
    rx = spread_test_offset(&state);
    rz = spread_test_offset(&state);
    ASSERT_EQ(break_kernel_apply_spread(vec3(0.0f, 0.0f, 1.0f), 1.0f, rx, rz, &expected),
              BREAK_KERNEL_OK);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(fixture.ray_direction.e[axis], expected.e[axis], 1e-6f);
    }
    fixture_destroy(&fixture);
}

/* CSingle::GetSpread multiplies by spread_jump_m once the owner has been in
 * the air for 0.05 s. With a registered in-air callback the hitscan and
 * projectile paths both scale; a failing or non-finite callback rejects the
 * shot before it fires and draws nothing. */
TEST(spread_in_air_scales_hitscan_and_projectile) {
    Fixture fixture;
    g_spread.minimum = 1.0f;
    g_spread.jump_m = 1.5f;
    g_spread.seed = 23u;
    g_spread.in_air = true;
    bool ready = fixture_init_origin(&fixture, true);
    spread_reset();
    if (!ready) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    fixture.in_air_seconds = 0.2f;
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(fixture.in_air_calls, 1u);
    u64 state = 23u;
    f32 rx = spread_test_offset(&state);
    f32 rz = spread_test_offset(&state);
    Vec3 expected;
    ASSERT_EQ(break_kernel_apply_spread(vec3(0.0f, 0.0f, 1.0f), 1.5f, rx, rz, &expected),
              BREAK_KERNEL_OK);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(fixture.ray_direction.e[axis], expected.e[axis], 1e-6f);
    }
    u32 ammo = shooter_ammo(&fixture);
    fixture.in_air_fails = true;
    ASSERT_EQ(break_kernel_weapon_tick(fixture.kernel, fixture.shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 2u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    fixture.in_air_fails = false;
    fixture.in_air_seconds = NAN;
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 3u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    ASSERT_EQ(shooter_ammo(&fixture), ammo);
    fixture.in_air_seconds = 0.0f;
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 4u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    rx = spread_test_offset(&state);
    rz = spread_test_offset(&state);
    ASSERT_EQ(break_kernel_apply_spread(vec3(0.0f, 0.0f, 1.0f), 1.0f, rx, rz, &expected),
              BREAK_KERNEL_OK);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(fixture.ray_direction.e[axis], expected.e[axis], 1e-6f);
    }
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 2u);
    ASSERT_EQ(stats.rejected, 2u);
    fixture_destroy(&fixture);

    g_spread.minimum = 1.0f;
    g_spread.jump_m = 1.5f;
    g_spread.seed = 29u;
    g_spread.in_air = true;
    ready = fixture_init_projectile_origin(&fixture, true, 7u, 0.0f);
    spread_reset();
    if (!ready) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    fixture.in_air_seconds = 0.05f;
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 0.0f),
                            vec3(0.0f, 0.0f, 1.0f), 10.0f));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    state = 29u;
    rx = spread_test_offset(&state);
    rz = spread_test_offset(&state);
    ASSERT_EQ(break_kernel_apply_spread(vec3(0.0f, 0.0f, 1.0f), 1.5f, rx, rz, &expected),
              BREAK_KERNEL_OK);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(fixture.replicas.values[0].initial_direction.e[axis], expected.e[axis],
                        1e-6f);
    }
    fixture_destroy(&fixture);
}

/* The optional spread state callback supplies the rest of CSingle::GetSpread:
 * angular speed, stance, vehicle and zero-g. Crouching with |w| = 2 and
 * rotation_m 0.5 gives (1 + 1) * 0.85; a failing callback or an invalid
 * stance rejects the shot before anything is drawn. */
TEST(spread_state_callback_feeds_rotation_and_stance) {
    Fixture fixture;
    g_spread.minimum = 1.0f;
    g_spread.seed = 31u;
    g_spread.rotation_m = 0.5f;
    g_spread.crouch_m = 0.85f;
    g_spread.state = true;
    bool ready = fixture_init_origin(&fixture, true);
    spread_reset();
    if (!ready) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    fixture.spread_state.angular_velocity = vec3(0.0f, 2.0f, 0.0f);
    fixture.spread_state.stance = BREAK_KERNEL_STANCE_CROUCH;
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(fixture.spread_state_calls, 1u);
    u64 state = 31u;
    f32 rx = spread_test_offset(&state);
    f32 rz = spread_test_offset(&state);
    Vec3 expected;
    ASSERT_EQ(break_kernel_apply_spread(vec3(0.0f, 0.0f, 1.0f), 2.0f * 0.85f, rx, rz, &expected),
              BREAK_KERNEL_OK);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(fixture.ray_direction.e[axis], expected.e[axis], 1e-6f);
    }
    u32 ammo = shooter_ammo(&fixture);
    fixture.spread_state_fails = true;
    ASSERT_EQ(break_kernel_weapon_tick(fixture.kernel, fixture.shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 2u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    fixture.spread_state_fails = false;
    fixture.spread_state.stance = (BreakKernelStance)9;
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 3u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    ASSERT_EQ(shooter_ammo(&fixture), ammo);
    /* standing, no rotation: the next shot takes the second pair at spread 1 */
    fixture.spread_state.stance = BREAK_KERNEL_STANCE_STAND;
    fixture.spread_state.angular_velocity = vec3(0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 4u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    rx = spread_test_offset(&state);
    rz = spread_test_offset(&state);
    ASSERT_EQ(break_kernel_apply_spread(vec3(0.0f, 0.0f, 1.0f), 1.0f, rx, rz, &expected),
              BREAK_KERNEL_OK);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(fixture.ray_direction.e[axis], expected.e[axis], 1e-6f);
    }
    fixture_destroy(&fixture);
}

/* Zero spread draws no random numbers and leaves the direction bit-exact. */
TEST(zero_spread_leaves_direction_unchanged) {
    Fixture fixture;
    g_spread.seed = 5u;
    bool ready = fixture_init_origin(&fixture, true);
    spread_reset();
    if (!ready) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 2.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    /* the server aim of (0,0,104) scaled by 1/104, as before spread existed */
    ASSERT_EQ(fixture.ray_direction.e[0], 0.0f);
    ASSERT_EQ(fixture.ray_direction.e[1], 0.0f);
    ASSERT_EQ(fixture.ray_direction.e[2], 0x1.fffffep-1f);
    fixture_destroy(&fixture);
}

/* A zero-spread shot draws nothing: after one, a spread shot still gets the
 * first two values of the seeded stream. */
TEST(zero_spread_shot_draws_no_random_numbers) {
    Fixture fixture;
    g_spread.minimum = 0.0f;
    g_spread.attack = 2.0f;
    g_spread.seed = 99u;
    bool ready = fixture_init_origin(&fixture, true);
    spread_reset();
    if (!ready) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(fixture.ray_direction.e[0], 0.0f);
    ASSERT_EQ(fixture.ray_direction.e[1], 0.0f);
    ASSERT_EQ(break_kernel_weapon_spread_update(fixture.kernel, fixture.shooter, 0.0f),
              BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_tick(fixture.kernel, fixture.shooter, 1u), BREAK_KERNEL_OK);
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 2u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    u64 state = 99u;
    f32 rx = spread_test_offset(&state);
    f32 rz = spread_test_offset(&state);
    Vec3 expected;
    ASSERT_EQ(break_kernel_apply_spread(vec3(0.0f, 0.0f, 1.0f), 2.0f, rx, rz, &expected),
              BREAK_KERNEL_OK);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(fixture.ray_direction.e[axis], expected.e[axis], 1e-6f);
    }
    fixture_destroy(&fixture);
}

TEST(projectile_server_origin_rejections_have_no_side_effects) {
    for (u32 mode = 0u; mode < 4u; ++mode) {
        Fixture fixture;
        if (!fixture_init_projectile_origin(&fixture, true, 7u, 0.0f)) {
            fixture_destroy(&fixture);
            ASSERT_TRUE(false);
        }
        fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
        Vec3 direction = vec3(0.0f, 0.0f, 2.0f);
        if (mode == 0u) fixture.origin_fails = true;
        if (mode == 1u) fixture.origin_nan = true;
        if (mode == 2u) fixture.server_origin = vec3(0.0f, 0.0f, 104.0f);
        if (mode == 3u) direction = vec3(1e-7f, 0.0f, 0.0f);
        ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
        ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                                direction, 100.0f));
        ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 0u);
        BreakCombatSessionStats stats;
        break_combat_session_stats(fixture.session, &stats);
        ASSERT_EQ(fixture.origin_calls, 1u);
        ASSERT_EQ(fixture.velocity_calls, 0u);
        ASSERT_EQ(stats.rejected, 1u);
        ASSERT_EQ(stats.accepted, 0u);
        ASSERT_EQ(stats.projectiles_launched, 0u);
        ASSERT_EQ(fixture.replicas.count, 0u);
        ASSERT_EQ(fixture.emitted.count, 0u);
        ASSERT_EQ(fixture.trace_count, 0u);
        ASSERT_EQ(shooter_ammo(&fixture), 32u);
        u32 active = 99u;
        ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
                  BREAK_KERNEL_OK);
        ASSERT_EQ(active, 0u);
        fixture.origin_fails = false;
        fixture.origin_nan = false;
        fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
        ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 2u, vec3(0.0f, 0.0f, 4.0f),
                                vec3(0.0f, 0.0f, 2.0f), 100.0f));
        ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
        break_combat_session_stats(fixture.session, &stats);
        ASSERT_EQ(stats.accepted, 1u);
        ASSERT_EQ(stats.duplicates, 0u);
        ASSERT_EQ(stats.rejected, 1u);
        ASSERT_EQ(stats.projectiles_launched, 1u);
        ASSERT_EQ(fixture.velocity_calls, 1u);
        ASSERT_EQ(fixture.replicas.count, 1u);
        ASSERT_TRUE(spawn_matches(&fixture.replicas.values[0], vec3(0.0f, 0.0f, 0.0f),
                                  vec3(0.0f, 0.0f, 1.0f)));
        ASSERT_EQ(shooter_ammo(&fixture), 31u);
        fixture_destroy(&fixture);
    }
}

TEST(projectile_without_origin_callback_keeps_client_launch) {
    Fixture fixture;
    if (!fixture_init_projectile_origin(&fixture, false, 7u, 0.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(9.0f, 9.0f, 9.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_pose(&fixture, CONNECTION, 1u, LEVEL, 1u,
                             vec3(1.0f, 2.0f, 3.0f), vec3(0.0f, 0.0f, 2.0f)));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.origin_calls, 0u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    const BreakProjectileReplicaEvent *spawn = &fixture.replicas.values[0];
    ASSERT_EQ(spawn->kind, BREAK_PROJECTILE_REPLICA_SPAWN);
    ASSERT_EQ(spawn->initial_position.e[0], 1.0f);
    ASSERT_EQ(spawn->initial_position.e[1], 2.0f);
    ASSERT_EQ(spawn->initial_position.e[2], 3.0f);
    ASSERT_EQ(spawn->initial_direction.e[0], 0.0f);
    ASSERT_EQ(spawn->initial_direction.e[1], 0.0f);
    ASSERT_EQ(spawn->initial_direction.e[2], 2.0f);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.ray_calls, 1u);
    ASSERT_EQ(fixture.ray_origin.e[0], 1.0f);
    ASSERT_EQ(fixture.ray_origin.e[1], 2.0f);
    ASSERT_EQ(fixture.ray_origin.e[2], 3.0f);
    ASSERT_EQ(fixture.emitted.count, 2u);
    ASSERT_EQ(fixture.emitted.values[1].kind, BREAK_COMBAT_EVENT_DAMAGE);
    fixture_destroy(&fixture);
}

TEST(projectile_completion_uses_server_launch_origin) {
    Fixture fixture;
    if (!fixture_init_projectile_origin(&fixture, true, 20u, 2.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 4.0f),
                            vec3(0.0f, 0.0f, 1.0f), 0.5f));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_TRUE(spawn_matches(&fixture.replicas.values[0], vec3(0.0f, 0.0f, 0.0f),
                              vec3(0.0f, 0.0f, 1.0f)));
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.ray_calls, 1u);
    ASSERT_EQ(fixture.ray_origin.e[0], 0.0f);
    ASSERT_EQ(fixture.ray_origin.e[1], 0.0f);
    ASSERT_EQ(fixture.ray_origin.e[2], 0.0f);
    ASSERT_FLOAT_EQ(fixture.ray_direction.e[2], 1.0f, 1e-6);
    ASSERT_FLOAT_EQ(fixture.ray_max_distance, 5.0f, 1e-5);
    ASSERT_EQ(fixture.trace_count, 4u);
    ASSERT_EQ(fixture.trace[2], TRACE_DAMAGE);
    ASSERT_EQ(fixture.trace[3], TRACE_PROJECTILE_RETIRE);
    const BreakCombatEvent *damage = &fixture.emitted.values[1];
    ASSERT_EQ(damage->kind, BREAK_COMBAT_EVENT_DAMAGE);
    ASSERT_EQ(damage->transaction, 1u);
    ASSERT_EQ(damage->source, fixture.shooter_id);
    ASSERT_EQ(damage->target, fixture.target_id);
    ASSERT_EQ(damage->prediction_handle, 23u);
    ASSERT_EQ(damage->health, 90);
    ASSERT_EQ(target_health(&fixture), 90);
    const BreakProjectileReplicaEvent *retire = &fixture.replicas.values[1];
    ASSERT_EQ(retire->kind, BREAK_PROJECTILE_REPLICA_RETIRE);
    ASSERT_EQ(retire->projectile_id, fixture.replicas.values[0].projectile_id);
    ASSERT_EQ(retire->retirement, BREAK_PROJECTILE_RETIRE_IMPACT);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectile_impacts, 1u);
    ASSERT_EQ(stats.projectile_errors, 0u);
    fixture_destroy(&fixture);
}

TEST(server_weapon_range_caps_hitscan_with_and_without_origin) {
    Fixture fixture;
    if (!fixture_init_configured(&fixture, NULL, NULL, 0u, 7u, 0.0f, 0.0f, false,
                                 true, false, 5.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, vec3(0.0f, 0.0f, 0.0f),
                            vec3(0.0f, 0.0f, 1.0f), 100.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(fixture.ray_calls, 1u);
    ASSERT_FLOAT_EQ(fixture.ray_max_distance, 5.0f, 1e-6f);
    ASSERT_EQ(shooter_ammo(&fixture), 31u);
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 2u, LEVEL, 2u, vec3(0.0f, 0.0f, 0.0f),
                            vec3(0.0f, 0.0f, 1.0f), 2.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(fixture.ray_calls, 2u);
    ASSERT_FLOAT_EQ(fixture.ray_max_distance, 2.0f, 1e-6f);
    ASSERT_EQ(shooter_ammo(&fixture), 30u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 2u);
    fixture_destroy(&fixture);

    if (!fixture_init_configured(&fixture, NULL, NULL, 0u, 7u, 0.0f, 0.0f, false,
                                 true, true, 5.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    Vec3 request_origin = vec3(100.0f, 0.0f, 0.0f);
    Vec3 unit = vec3(0.0f, 0.0f, 1.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, request_origin, unit, 1000.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 1u);
    ASSERT_EQ(fixture.ray_calls, 1u);
    ASSERT_FLOAT_EQ(fixture.ray_max_distance, 5.0f, 1e-6f);
    Vec3 claimed = vec3_add(request_origin, vec3_scale(unit, 5.0f));
    Vec3 expected = vec3_normalize(vec3_sub(claimed, fixture.server_origin));
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(fixture.ray_direction.e[axis], expected.e[axis], 1e-6f);
    }
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.accepted, 1u);
    fixture_destroy(&fixture);
}

TEST(server_weapon_range_caps_projectile_aim_while_lifetime_stays_authoritative) {
    Fixture fixture;
    BreakCombatProjectileConfig projectile;
    memset(&projectile, 0, sizeof(projectile));
    projectile.speed = 10.0f;
    projectile.speed_scale = 1.0f;
    projectile.lifetime = 0.001f;
    projectile.inherited_velocity = trusted_velocity;
    projectile.velocity_user = &fixture;
    if (!fixture_init_configured(&fixture, NULL, &projectile, 1u, 7u, 0.0f, 0.0f, true,
                                 false, true, 5.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(0.0f, 0.0f, 0.0f);
    Vec3 request_origin = vec3(100.0f, 0.0f, 0.0f);
    Vec3 unit = vec3(0.0f, 0.0f, 1.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u, request_origin, unit, 1000.0f));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    const BreakProjectileReplicaEvent *spawn = &fixture.replicas.values[0];
    ASSERT_EQ(spawn->kind, BREAK_PROJECTILE_REPLICA_SPAWN);
    Vec3 claimed = vec3_add(request_origin, vec3_scale(unit, 5.0f));
    Vec3 expected = vec3_normalize(vec3_sub(claimed, fixture.server_origin));
    for (u32 axis = 0u; axis < 3u; ++axis) {
        ASSERT_FLOAT_EQ(spawn->initial_direction.e[axis], expected.e[axis], 1e-6f);
    }
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectile_expired, 1u);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[1].kind, BREAK_PROJECTILE_REPLICA_RETIRE);
    ASSERT_EQ(fixture.replicas.values[1].retirement, BREAK_PROJECTILE_RETIRE_EXPIRED);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    fixture_destroy(&fixture);
}

TEST(server_weapon_range_limits_projectile_flight_before_lifetime) {
    Fixture fixture;
    BreakCombatProjectileConfig projectile;
    memset(&projectile, 0, sizeof(projectile));
    projectile.speed = 10.0f;
    projectile.speed_scale = 1.0f;
    projectile.lifetime = 100.0f;
    projectile.inherited_velocity = trusted_velocity;
    projectile.velocity_user = &fixture;
    if (!fixture_init_configured(&fixture, NULL, &projectile, 1u, 7u, 0.0f, 0.0f, true,
                                 false, false, 0.05f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.range_sensitive_hit = true;
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u,
                            vec3(0.0f, 0.0f, 0.0f), vec3(0.0f, 0.0f, 1.0f), 1000.0f));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 1u);
    ASSERT_EQ(fixture.replicas.count, 1u);
    ASSERT_EQ(fixture.replicas.values[0].kind, BREAK_PROJECTILE_REPLICA_SPAWN);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    ASSERT_EQ(fixture.ray_calls, 1u);
    ASSERT_FLOAT_EQ(fixture.ray_max_distance, 0.05f, 1e-6f);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(stats.projectile_expired, 1u);
    ASSERT_EQ(stats.projectile_impacts, 0u);
    ASSERT_EQ(stats.projectile_errors, 0u);
    ASSERT_EQ(fixture.replicas.count, 2u);
    ASSERT_EQ(fixture.replicas.values[1].kind, BREAK_PROJECTILE_REPLICA_RETIRE);
    ASSERT_EQ(fixture.replicas.values[1].retirement, BREAK_PROJECTILE_RETIRE_EXPIRED);
    ASSERT_EQ(target_health(&fixture), 100);
    ASSERT_EQ(fixture.emitted.count, 1u);
    ASSERT_EQ(fixture.emitted.values[0].kind, BREAK_COMBAT_EVENT_SHOT);
    u32 active = 99u;
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
              BREAK_KERNEL_OK);
    ASSERT_EQ(active, 0u);
    fixture_destroy(&fixture);
}

TEST(zero_client_range_with_distinct_server_origin_rejects_hitscan_atomically) {
    Fixture fixture;
    if (!fixture_init_origin(&fixture, true)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(1.0f, 0.0f, 0.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u,
                            vec3(0.0f, 0.0f, 4.0f), vec3(0.0f, 0.0f, 2.0f), 0.0f));
    ASSERT_EQ(break_combat_session_pump(fixture.session, 8u), 0u);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(fixture.origin_calls, 1u);
    ASSERT_EQ(fixture.ray_calls, 0u);
    ASSERT_EQ(stats.accepted, 0u);
    ASSERT_EQ(stats.rejected, 1u);
    ASSERT_EQ(fixture.emitted.count, 0u);
    ASSERT_EQ(fixture.replicas.count, 0u);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    ASSERT_EQ(target_health(&fixture), 100);
    fixture_destroy(&fixture);
}

TEST(zero_client_range_with_distinct_server_origin_rejects_projectile_atomically) {
    Fixture fixture;
    if (!fixture_init_projectile_origin(&fixture, true, 7u, 0.0f)) {
        fixture_destroy(&fixture);
        ASSERT_TRUE(false);
    }
    fixture.server_origin = vec3(1.0f, 0.0f, 0.0f);
    ASSERT_TRUE(break_combat_session_open(fixture.session, CONNECTION, fixture.shooter));
    ASSERT_TRUE(deliver_ray(&fixture, CONNECTION, 1u, LEVEL, 1u,
                            vec3(0.0f, 0.0f, 4.0f), vec3(0.0f, 0.0f, 2.0f), 0.0f));
    ASSERT_EQ(break_combat_session_pump_at(fixture.session, 8u, 1u, 16666667u), 0u);
    ASSERT_EQ(break_combat_session_advance(fixture.session, 0.5f, 2u, 33333334u),
              BREAK_KERNEL_OK);
    BreakCombatSessionStats stats;
    break_combat_session_stats(fixture.session, &stats);
    ASSERT_EQ(fixture.origin_calls, 1u);
    ASSERT_EQ(fixture.velocity_calls, 0u);
    ASSERT_EQ(fixture.ray_calls, 0u);
    ASSERT_EQ(stats.accepted, 0u);
    ASSERT_EQ(stats.rejected, 1u);
    ASSERT_EQ(stats.projectiles_launched, 0u);
    ASSERT_EQ(fixture.emitted.count, 0u);
    ASSERT_EQ(fixture.replicas.count, 0u);
    ASSERT_EQ(fixture.trace_count, 0u);
    ASSERT_EQ(shooter_ammo(&fixture), 32u);
    ASSERT_EQ(target_health(&fixture), 100);
    u32 active = 99u;
    ASSERT_EQ(break_kernel_projectile_active_count(fixture.projectiles, &active),
              BREAK_KERNEL_OK);
    ASSERT_EQ(active, 0u);
    fixture_destroy(&fixture);
}

TEST_MAIN_BEGIN()
    RUN_TEST(authenticated_open_connection_queues_fire_for_the_owner_pump);
    RUN_TEST(unopened_unauthenticated_and_old_level_requests_are_inert);
    RUN_TEST(zero_sequence_and_malformed_requests_do_not_reserve_a_request_number);
    RUN_TEST(reactor_inbox_reaches_the_handler_without_executing_on_drain);
    RUN_TEST(duplicate_out_of_order_and_too_old_sequences_execute_at_most_once);
    RUN_TEST(full_inboxes_drop_new_requests_but_allow_pending_duplicates);
    RUN_TEST(empty_magazine_and_dead_shooter_reject_without_mutating_fire_state);
    RUN_TEST(lethal_hit_emits_shot_damage_then_exactly_one_death);
    RUN_TEST(revive_restores_a_dead_target_and_emits_revive);
    RUN_TEST(an_unmapped_hit_target_never_receives_damage);
    RUN_TEST(close_reopen_capacity_and_key_reuse_reset_authorization_and_replay);
    RUN_TEST(emitted_events_cannot_reenter_the_domain_pump);
    RUN_TEST(publish_uses_real_reactor_recipients_and_counts_closed_failures);
    RUN_TEST(outbound_overload_is_counted_and_does_not_block_other_recipients);
    RUN_TEST(projectile_publish_uses_snowflake_recipient_and_canonical_bytes);
    RUN_TEST(projectile_publish_overload_does_not_block_other_recipients);
    RUN_TEST(rebaseline_clears_old_level_queues_and_authorization_without_reusing_event_ids);
    RUN_TEST(projectile_fire_emits_shot_then_delayed_damage);
    RUN_TEST(projectile_damage_drop_reaches_delayed_event);
    RUN_TEST(lethal_projectile_emits_damage_then_one_death);
    RUN_TEST(projectile_capacity_duplicates_and_legacy_pump_are_bounded);
    RUN_TEST(velocity_failure_and_pending_capacity_are_atomic);
    RUN_TEST(close_and_key_reuse_keep_original_projectile_context);
    RUN_TEST(two_connections_have_independent_replay_and_projectile_identity);
    RUN_TEST(projectile_events_cannot_reenter_owner_advance);
    RUN_TEST(projectile_rebaseline_clears_old_domain_and_resizes_pending);
    RUN_TEST(projectile_block_releases_notification_capacity_without_damage);
    RUN_TEST(projectile_expiry_releases_notification_capacity_without_raycast);
    RUN_TEST(projectile_configuration_rejects_invalid_parameters_and_kernel_mismatch);
    RUN_TEST(projectile_replica_spawn_precedes_shot_and_preserves_launch_fields);
    RUN_TEST(projectile_inherited_velocity_scales_by_firing_direction);
    RUN_TEST(hitscan_applies_weapon_spread_to_server_direction);
    RUN_TEST(projectile_applies_weapon_spread_before_inherited_velocity);
    RUN_TEST(hitscan_spread_speed_term_uses_trusted_shooter_velocity);
    RUN_TEST(spread_in_air_scales_hitscan_and_projectile);
    RUN_TEST(spread_state_callback_feeds_rotation_and_stance);
    RUN_TEST(zero_spread_leaves_direction_unchanged);
    RUN_TEST(zero_spread_shot_draws_no_random_numbers);
    RUN_TEST(projectile_inherited_velocity_uses_server_direction);
    RUN_TEST(projectile_kernel_launch_failure_has_no_side_effects);
    RUN_TEST(projectile_replica_is_absent_for_legacy_and_failed_launches);
    RUN_TEST(projectile_replica_retire_follows_lethal_damage_and_death);
    RUN_TEST(projectile_replica_retire_blocked_emits_no_damage);
    RUN_TEST(projectile_replica_retire_expired_emits_no_damage);
    RUN_TEST(projectile_replica_rebaseline_preserves_event_highwater);
    RUN_TEST(projectile_replica_new_kernel_can_restart_projectile_ids);
    RUN_TEST(projectile_replica_callbacks_cannot_reenter_session);
    RUN_TEST(server_origin_replaces_client_origin_and_aims_at_claimed_hit);
    RUN_TEST(tampered_client_origin_cannot_bypass_server_occlusion);
    RUN_TEST(unregistered_origin_keeps_client_ray_unchanged);
    RUN_TEST(origin_failure_nan_or_coincident_claim_rejects_without_firing);
    RUN_TEST(degenerate_direction_with_server_origin_rejects_without_firing);
    RUN_TEST(projectile_launches_from_server_origin_toward_claimed_hit);
    RUN_TEST(projectile_direction_points_from_server_origin_to_claimed_hit);
    RUN_TEST(projectile_server_origin_rejections_have_no_side_effects);
    RUN_TEST(projectile_without_origin_callback_keeps_client_launch);
    RUN_TEST(projectile_completion_uses_server_launch_origin);
    RUN_TEST(server_weapon_range_caps_hitscan_with_and_without_origin);
    RUN_TEST(server_weapon_range_caps_projectile_aim_while_lifetime_stays_authoritative);
    RUN_TEST(server_weapon_range_limits_projectile_flight_before_lifetime);
    RUN_TEST(zero_client_range_with_distinct_server_origin_rejects_hitscan_atomically);
    RUN_TEST(zero_client_range_with_distinct_server_origin_rejects_projectile_atomically);
TEST_MAIN_END()
