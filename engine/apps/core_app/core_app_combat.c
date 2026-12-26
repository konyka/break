#include "core_app_combat.h"
#include "core_app_simulation.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#ifdef BREAK_ENABLE_SNOWFLAKE
#include <kernel/break_kernel_internal.h>
#include <network/break_combat_session.h>
#include <network/break_online_aspect_replication.h>
#endif

#define CORE_APP_COMBAT_SCENE_CAPACITY 2u

typedef struct {
    bool used;
    Entity entity;
    PhysicsBodyHandle body;
    BreakNetEntityId persistent_id;
} CoreAppCombatSceneBinding;

struct CoreAppCombatScene {
    PhysicsWorld *physics;
    BreakLagComp *history;
    BreakLagComp *occluder_history;
    CoreAppCombatSceneBinding bindings[CORE_APP_COMBAT_SCENE_CAPACITY];
    PhysicsBodyHandle shooter_vehicle;
    u64 current_tick;
    bool has_current_tick;
};

static CoreAppCombatSceneBinding *binding_at(CoreAppCombatScene *scene, u32 slot) {
    if (!scene || slot >= CORE_APP_COMBAT_SCENE_CAPACITY) return NULL;
    return &scene->bindings[slot];
}

static CoreAppCombatSceneBinding *binding_for_entity(CoreAppCombatScene *scene, Entity entity) {
    for (u32 i = 0u; i < CORE_APP_COMBAT_SCENE_CAPACITY; ++i) {
        CoreAppCombatSceneBinding *binding = &scene->bindings[i];
        if (binding->used && binding->entity.index == entity.index &&
            binding->entity.generation == entity.generation) {
            return binding;
        }
    }
    return NULL;
}

static CoreAppCombatSceneBinding *binding_for_body(CoreAppCombatScene *scene,
                                               PhysicsBodyHandle body) {
    for (u32 i = 0u; i < CORE_APP_COMBAT_SCENE_CAPACITY; ++i) {
        CoreAppCombatSceneBinding *binding = &scene->bindings[i];
        if (binding->used && physics_body_handle_equal(binding->body, body)) return binding;
    }
    return NULL;
}

static CoreAppCombatSceneBinding *binding_for_id(CoreAppCombatScene *scene,
                                             BreakNetEntityId persistent_id) {
    for (u32 i = 0u; i < CORE_APP_COMBAT_SCENE_CAPACITY; ++i) {
        CoreAppCombatSceneBinding *binding = &scene->bindings[i];
        if (binding->used && binding->persistent_id == persistent_id) return binding;
    }
    return NULL;
}

CoreAppCombatScene *core_app_combat_scene_create(PhysicsWorld *physics,
                                                  u32 history_ticks,
                                                  u32 max_rewind_ticks) {
    if (!physics) return NULL;
    CoreAppCombatScene *scene = (CoreAppCombatScene *)calloc(1u, sizeof(*scene));
    if (!scene) return NULL;
    BreakLagCompConfig config = {CORE_APP_COMBAT_SCENE_CAPACITY, history_ticks, max_rewind_ticks};
    if (break_lag_comp_create(&config, &scene->history) != BREAK_LAG_COMP_OK) {
        free(scene);
        return NULL;
    }
    config.max_entities = physics->capacity;
    if (break_lag_comp_create(&config, &scene->occluder_history) != BREAK_LAG_COMP_OK) {
        break_lag_comp_destroy(scene->history);
        free(scene);
        return NULL;
    }
    scene->physics = physics;
    scene->shooter_vehicle = PHYSICS_BODY_HANDLE_INVALID;
    return scene;
}

void core_app_combat_scene_destroy(CoreAppCombatScene *scene) {
    if (!scene) return;
    break_lag_comp_destroy(scene->history);
    break_lag_comp_destroy(scene->occluder_history);
    free(scene);
}

bool core_app_combat_scene_bind(CoreAppCombatScene *scene, u32 slot, Entity entity,
                                PhysicsBodyHandle body, BreakNetEntityId persistent_id) {
    CoreAppCombatSceneBinding *binding = binding_at(scene, slot);
    if (!binding || binding->used || !entity_valid(entity) || persistent_id == 0u ||
        !physics_body_handle_is_valid(body) ||
        !physics_body_resolve(scene->physics, body)) {
        return false;
    }
    for (u32 i = 0u; i < CORE_APP_COMBAT_SCENE_CAPACITY; ++i) {
        const CoreAppCombatSceneBinding *other = &scene->bindings[i];
        if (!other->used) continue;
        if ((other->entity.index == entity.index && other->entity.generation == entity.generation) ||
            physics_body_handle_equal(other->body, body) || other->persistent_id == persistent_id) {
            return false;
        }
    }
    binding->entity = entity;
    binding->body = body;
    binding->persistent_id = persistent_id;
    binding->used = true;
    return true;
}

static bool valid_box(const BreakLagCompBox *box) {
    for (u32 i = 0u; i < 3u; ++i) {
        if (!isfinite(box->min[i]) || !isfinite(box->max[i]) || box->min[i] > box->max[i]) {
            return false;
        }
    }
    return true;
}

static bool scene_occluder_box(CoreAppCombatScene *scene, u32 slot, BreakLagCompBox *out) {
    for (u32 i = 0u; i < CORE_APP_COMBAT_SCENE_CAPACITY; ++i) {
        if (scene->bindings[i].used && scene->bindings[i].body.index == slot) return false;
    }
    const RigidBody *body = &scene->physics->bodies[slot];
    if ((physics_body_handle_is_valid(scene->shooter_vehicle) &&
         slot == scene->shooter_vehicle.index &&
         body->generation == scene->shooter_vehicle.generation) ||
        body->retired || physics_body_is_parked(body) || body->collision_layer == 0u) {
        return false;
    }
    AABB bounds = aabb_from_body(body);
    for (u32 axis = 0u; axis < 3u; ++axis) {
        out->min[axis] = bounds.min.e[axis];
        out->max[axis] = bounds.max.e[axis];
    }
    return true;
}

bool core_app_combat_scene_record(CoreAppCombatScene *scene, u64 tick,
                                  const BreakLagCompBox *boxes, u32 count) {
    if (!scene || count > CORE_APP_COMBAT_SCENE_CAPACITY || (count != 0u && !boxes)) return false;
    for (u32 i = 0u; i < CORE_APP_COMBAT_SCENE_CAPACITY; ++i) {
        if (scene->bindings[i].used && i >= count) return false;
    }
    for (u32 i = 0u; i < count; ++i) {
        if (!valid_box(&boxes[i])) return false;
    }
    for (u32 i = 0u; i < scene->physics->count; ++i) {
        BreakLagCompBox box;
        if (scene_occluder_box(scene, i, &box) && !valid_box(&box)) return false;
    }
    if (break_lag_comp_begin_tick(scene->history, tick) != BREAK_LAG_COMP_OK ||
        break_lag_comp_begin_tick(scene->occluder_history, tick) != BREAK_LAG_COMP_OK) return false;
    for (u32 i = 0u; i < CORE_APP_COMBAT_SCENE_CAPACITY; ++i) {
        const CoreAppCombatSceneBinding *binding = &scene->bindings[i];
        if (!binding->used) continue;
        if (break_lag_comp_record(scene->history, binding->persistent_id, &boxes[i]) !=
            BREAK_LAG_COMP_OK) {
            return false;
        }
    }
    for (u32 i = 0u; i < scene->physics->count; ++i) {
        BreakLagCompBox box;
        if (scene_occluder_box(scene, i, &box) &&
            break_lag_comp_record(scene->occluder_history, (u64)i + 1u, &box) !=
                BREAK_LAG_COMP_OK) {
            return false;
        }
    }
    scene->current_tick = tick;
    scene->has_current_tick = true;
    return true;
}

static BreakKernelError lag_error(BreakLagCompResult result) {
    switch (result) {
        case BREAK_LAG_COMP_INVALID: return BREAK_KERNEL_INVALID;
        case BREAK_LAG_COMP_FULL: return BREAK_KERNEL_OVERLOAD;
        case BREAK_LAG_COMP_REJECTED: return BREAK_KERNEL_REJECTED;
        case BREAK_LAG_COMP_OOM: return BREAK_KERNEL_OOM;
        default: return BREAK_KERNEL_FAILED;
    }
}

BreakKernelError core_app_combat_scene_raycast(void *user, Entity shooter,
                                               Vec3 origin, Vec3 direction,
                                               f32 max_distance, u64 view_tick,
                                               BreakKernelCombatHit *out_hit) {
    CoreAppCombatScene *scene = (CoreAppCombatScene *)user;
    if (!scene || !out_hit) return BREAK_KERNEL_INVALID;
    if (!isfinite(max_distance) || max_distance < 0.0f) return BREAK_KERNEL_INVALID;
    for (u32 i = 0u; i < 3u; ++i) {
        if (!isfinite(origin.e[i]) || !isfinite(direction.e[i])) return BREAK_KERNEL_INVALID;
    }
    f32 direction_length = sqrtf(direction.e[0] * direction.e[0] +
                                 direction.e[1] * direction.e[1] +
                                 direction.e[2] * direction.e[2]);
    if (!(direction_length > 0.0f) || !isfinite(direction_length)) return BREAK_KERNEL_INVALID;
    for (u32 i = 0u; i < 3u; ++i) direction.e[i] /= direction_length;
    CoreAppCombatSceneBinding *shooter_binding = binding_for_entity(scene, shooter);
    if (!shooter_binding) return BREAK_KERNEL_STALE;
    if (!scene->has_current_tick || view_tick > scene->current_tick) return BREAK_KERNEL_REJECTED;

    if (view_tick == scene->current_tick) {
        PhysicsBodyHandle body = PHYSICS_BODY_HANDLE_INVALID;
        f32 distance = 0.0f;
        if (!physics_raycast_filtered_ignore_pair(scene->physics, origin, direction,
                                                  nextafterf(max_distance, INFINITY),
                                                  ~0u, shooter_binding->body,
                                                  scene->shooter_vehicle, &body, &distance)) {
            memset(out_hit, 0, sizeof(*out_hit));
            return BREAK_KERNEL_OK;
        }
        CoreAppCombatSceneBinding *target = binding_for_body(scene, body);
        if (!target) {
            memset(out_hit, 0, sizeof(*out_hit));
            out_hit->blocked = true;
            return BREAK_KERNEL_OK;
        }
        memset(out_hit, 0, sizeof(*out_hit));
        out_hit->target = target->entity;
        out_hit->distance = distance;
        for (u32 i = 0u; i < 3u; ++i) {
            out_hit->point.e[i] = origin.e[i] + direction.e[i] * distance;
        }
        return BREAK_KERNEL_OK;
    }

    BreakLagCompHit occluder;
    BreakLagCompResult occluder_result = break_lag_comp_raycast(
        scene->occluder_history, view_tick, origin.e, direction.e, max_distance, 0u, &occluder);
    if (occluder_result != BREAK_LAG_COMP_OK && occluder_result != BREAK_LAG_COMP_MISS) {
        return lag_error(occluder_result);
    }
    BreakLagCompHit hit;
    BreakLagCompResult result = break_lag_comp_raycast(
        scene->history, view_tick, origin.e, direction.e, max_distance,
        shooter_binding->persistent_id, &hit);
    if (result != BREAK_LAG_COMP_OK && result != BREAK_LAG_COMP_MISS) return lag_error(result);
    if (result == BREAK_LAG_COMP_MISS ||
        (occluder_result == BREAK_LAG_COMP_OK && occluder.distance <= hit.distance)) {
        memset(out_hit, 0, sizeof(*out_hit));
        out_hit->blocked = occluder_result == BREAK_LAG_COMP_OK;
        return BREAK_KERNEL_OK;
    }
    CoreAppCombatSceneBinding *target = binding_for_id(scene, hit.entity_id);
    if (!target) return BREAK_KERNEL_STALE;
    memset(out_hit, 0, sizeof(*out_hit));
    out_hit->target = target->entity;
    out_hit->distance = hit.distance;
    for (u32 i = 0u; i < 3u; ++i) out_hit->point.e[i] = hit.point[i];
    return BREAK_KERNEL_OK;
}

#ifdef BREAK_ENABLE_SNOWFLAKE
#define CORE_APP_COMBAT_WORLD_KEY 1u
#define CORE_APP_COMBAT_WEAPON 1u
#define CORE_APP_COMBAT_AMMO 1u
#define CORE_APP_COMBAT_DAMAGE 7u
#define CORE_APP_COMBAT_MAGAZINE 32u
#define CORE_APP_COMBAT_HEALTH_ASPECT 7u
#define CORE_APP_COMBAT_FLAGS_ASPECT 8u
#define CORE_APP_COMBAT_DEAD_FLAG 1u
#define CORE_APP_COMBAT_PROJECTILE_CAPACITY 64u
#define CORE_APP_COMBAT_PROJECTILE_SPEED 120.0f
#define CORE_APP_COMBAT_PROJECTILE_LIFETIME 1.0f
#define CORE_APP_COMBAT_EYE_HEIGHT 0.25f
/* SCAR.xml spread (min, max, attack, speed_m) and its recoil decay, which
 * the reference uses for the spread decay. */
#define CORE_APP_COMBAT_SPREAD_MIN 1.5f
#define CORE_APP_COMBAT_SPREAD_MAX 3.0f
#define CORE_APP_COMBAT_SPREAD_ATTACK 0.8f
#define CORE_APP_COMBAT_SPREAD_SPEED_M 1.5f
#define CORE_APP_COMBAT_SPREAD_JUMP_M 1.5f
#define CORE_APP_COMBAT_SPREAD_ROTATION_M 0.35f
#define CORE_APP_COMBAT_SPREAD_CROUCH_M 0.85f
#define CORE_APP_COMBAT_SPREAD_PRONE_M 0.75f
#define CORE_APP_COMBAT_SPREAD_ZERO_G_M 1.0f
#define CORE_APP_COMBAT_RECOIL_DECAY 1.25f

struct CoreAppCombatRuntime {
    CoreAppCombatTransport transport;
    BreakNetEntityMap *entities;
    BreakCombatSession *session;
    CoreAppCombatScene *scene;
    BreakKernelProjectileSystem *projectiles;
    BreakKernel *kernel;
    PhysicsWorld *physics;
    Vec3 inherited_velocity;
    Vec3 previous_user_position;
    Entity user;
    Entity chaser;
    Vec3 user_position;
    Vec3 chaser_position;
    f32 user_in_air;
    bool user_in_vehicle;
    BreakKernelStance user_stance;
    u64 current_tick;
    u64 chaser_death_tick;
    bool chaser_dead;
    PhysicsBodyHandle proxies[2];
    u64 level_generation;
    u64 aspect_errors;
    bool bound;
    bool tick_ok;
    bool has_previous_user_position;
};

typedef struct {
    u32 slots[2];
    BreakKernelActor actors_before[2];
    u32 inventory_before[2];
    bool item_defined;
    bool weapon_defined;
    bool equipped[2];
} WeaponPreparation;

static BreakKernelError runtime_raycast(void *user, Entity shooter, Vec3 origin,
                                        Vec3 direction, f32 max_distance, u64 view_tick,
                                        BreakKernelCombatHit *out_hit) {
    CoreAppCombatRuntime *runtime = (CoreAppCombatRuntime *)user;
    return core_app_combat_scene_raycast(runtime->scene, shooter, origin, direction,
                                         max_distance, view_tick, out_hit);
}

static BreakKernelError runtime_projectile_velocity(void *user, Entity shooter,
                                                     Vec3 *out_velocity) {
    CoreAppCombatRuntime *runtime = (CoreAppCombatRuntime *)user;
    if (!runtime || !out_velocity || shooter.index != runtime->user.index ||
        shooter.generation != runtime->user.generation) {
        return BREAK_KERNEL_INVALID;
    }
    *out_velocity = runtime->inherited_velocity;
    return BREAK_KERNEL_OK;
}

static BreakKernelError runtime_user_in_air(void *user, Entity shooter, f32 *out_seconds) {
    CoreAppCombatRuntime *runtime = (CoreAppCombatRuntime *)user;
    if (!runtime || !out_seconds || shooter.index != runtime->user.index ||
        shooter.generation != runtime->user.generation) {
        return BREAK_KERNEL_INVALID;
    }
    *out_seconds = runtime->user_in_air;
    return BREAK_KERNEL_OK;
}

/* The character has no independent angular velocity or zero-g; stance and the
 * seat come from the binding, and a linked chassis supplies its physical w. */
static BreakKernelError runtime_user_spread_state(void *user, Entity shooter,
                                                  BreakCombatSpreadState *out) {
    CoreAppCombatRuntime *runtime = (CoreAppCombatRuntime *)user;
    if (!runtime || !out || shooter.index != runtime->user.index ||
        shooter.generation != runtime->user.generation) {
        return BREAK_KERNEL_INVALID;
    }
    memset(out, 0, sizeof(*out));
    out->stance = runtime->user_stance;
    out->in_vehicle = runtime->user_in_vehicle;
    if (runtime->scene && physics_body_handle_is_valid(runtime->scene->shooter_vehicle)) {
        const RigidBody *body = physics_body_resolve(runtime->physics,
                                                     runtime->scene->shooter_vehicle);
        if (body) {
            if (!isfinite(body->angular_velocity.e[0]) ||
                !isfinite(body->angular_velocity.e[1]) ||
                !isfinite(body->angular_velocity.e[2])) {
                return BREAK_KERNEL_INVALID;
            }
            out->angular_velocity = body->angular_velocity;
        }
    }
    return BREAK_KERNEL_OK;
}

static BreakKernelError runtime_shooter_origin(void *user, Entity shooter, Vec3 *out_origin) {
    CoreAppCombatRuntime *runtime = (CoreAppCombatRuntime *)user;
    if (!runtime || !out_origin || shooter.index != runtime->user.index ||
        shooter.generation != runtime->user.generation) {
        return BREAK_KERNEL_INVALID;
    }
    *out_origin = vec3(runtime->user_position.e[0],
                       runtime->user_position.e[1] + CORE_APP_COMBAT_EYE_HEIGHT,
                       runtime->user_position.e[2]);
    return BREAK_KERNEL_OK;
}

static void runtime_projectile_config(CoreAppCombatRuntime *runtime,
                                      BreakCombatProjectileConfig *out) {
    memset(out, 0, sizeof(*out));
    out->system = runtime->projectiles;
    out->speed = CORE_APP_COMBAT_PROJECTILE_SPEED;
    out->speed_scale = 1.0f;
    out->lifetime = CORE_APP_COMBAT_PROJECTILE_LIFETIME;
    out->inherited_velocity = runtime_projectile_velocity;
    out->velocity_user = runtime;
}

static bool runtime_identity_bind(BreakNetEntityMap *entities, BreakNetEntityId id,
                                  Entity entity) {
    u32 world_key = 0u;
    Entity current = ENTITY_NULL;
    BreakNetEntityResult result = break_net_entity_map_entity(entities, id, &world_key, &current);
    if (result == BREAK_NET_ENTITY_NOT_FOUND) {
        return break_net_entity_map_adopt(entities, id, CORE_APP_COMBAT_WORLD_KEY, entity) ==
               BREAK_NET_ENTITY_OK;
    }
    return result == BREAK_NET_ENTITY_OK && world_key == CORE_APP_COMBAT_WORLD_KEY &&
           break_net_entity_map_rebind(entities, id, CORE_APP_COMBAT_WORLD_KEY, entity) ==
               BREAK_NET_ENTITY_OK;
}

static void runtime_proxy_clear(CoreAppCombatRuntime *runtime) {
    for (u32 i = 0u; i < 2u; ++i) {
        if (runtime->physics && physics_body_handle_is_valid(runtime->proxies[i])) {
            physics_body_park(runtime->physics, runtime->proxies[i]);
        }
        runtime->proxies[i] = PHYSICS_BODY_HANDLE_INVALID;
    }
    core_app_combat_scene_destroy(runtime->scene);
    runtime->scene = NULL;
    break_kernel_projectile_destroy(runtime->projectiles);
    runtime->projectiles = NULL;
}

static bool runtime_position(const CoreAppCombatBinding *binding, Entity entity, Vec3 *out) {
    const Vec3 *position = (const Vec3 *)world_get_component(
        binding->actors->world, entity, BREAK_KERNEL_POSITION_COMPONENT);
    if (!position && entity.index == binding->user.index &&
        entity.generation == binding->user.generation) position = &binding->user_position;
    if (!position && entity.index == binding->chaser.index &&
        entity.generation == binding->chaser.generation) position = &binding->chaser_position;
    if (!position) return false;
    *out = *position;
    return true;
}

static void runtime_scene_vehicle(CoreAppCombatRuntime *runtime,
                                  const CoreAppCombatBinding *binding) {
    runtime->scene->shooter_vehicle =
        binding->user_in_vehicle &&
        physics_body_handle_is_valid(binding->vehicle_body) &&
        physics_body_resolve(binding->physics, binding->vehicle_body)
            ? binding->vehicle_body : PHYSICS_BODY_HANDLE_INVALID;
}

static bool runtime_proxies_create(CoreAppCombatRuntime *runtime,
                                   const CoreAppCombatBinding *binding) {
    Vec3 positions[2];
    if (!runtime_position(binding, binding->user, &positions[0]) ||
        !runtime_position(binding, binding->chaser, &positions[1])) return false;
    runtime->physics = binding->physics;
    runtime->scene = core_app_combat_scene_create(binding->physics, 65u, 64u);
    if (!runtime->scene) return false;
    runtime_scene_vehicle(runtime, binding);
    Entity entities[2] = {binding->user, binding->chaser};
    BreakNetEntityId ids[2] = {
        break_aspect_aoi_id(runtime->transport.aspect_objects[0]),
        break_aspect_aoi_id(runtime->transport.aspect_objects[1])
    };
    for (u32 i = 0u; i < 2u; ++i) {
        runtime->proxies[i] = physics_body_create_capsule(binding->physics, positions[i],
                                                          0.5f, 0.5f, 0.0f, true, 0u);
        if (!physics_body_handle_is_valid(runtime->proxies[i])) {
            runtime_proxy_clear(runtime);
            return false;
        }
        physics_body_set_collision_filter(binding->physics, runtime->proxies[i], 2u, 0u);
        if (!runtime_identity_bind(runtime->entities, ids[i], entities[i]) ||
            !core_app_combat_scene_bind(runtime->scene, i, entities[i], runtime->proxies[i], ids[i])) {
            runtime_proxy_clear(runtime);
            return false;
        }
    }
    return true;
}

static void runtime_weapon_rollback(BreakKernel *kernel, WeaponPreparation *preparation) {
    for (u32 i = 0u; i < 2u; ++i) {
        BreakKernelActor *actor = &kernel->actors[preparation->slots[i]];
        if (preparation->equipped[i]) (void)break_kernel_weapon_unequip(kernel, actor->entity);
        kernel->actors[preparation->slots[i]] = preparation->actors_before[i];
        kernel->inventories[(usize)preparation->slots[i] * (BREAK_KERNEL_MAX_ITEMS + 1u) +
                            CORE_APP_COMBAT_AMMO] = preparation->inventory_before[i];
    }
    if (preparation->weapon_defined) {
        memset(&kernel->weapons[CORE_APP_COMBAT_WEAPON], 0,
               sizeof(kernel->weapons[CORE_APP_COMBAT_WEAPON]));
    }
    if (preparation->item_defined) {
        memset(&kernel->items[CORE_APP_COMBAT_AMMO], 0, sizeof(kernel->items[CORE_APP_COMBAT_AMMO]));
    }
}

static bool runtime_weapon_actor_prepare(BreakKernel *kernel, Entity entity,
                                         WeaponPreparation *preparation, u32 index) {
    preparation->equipped[index] = false;
    if (break_kernel_inventory_add(kernel, entity, CORE_APP_COMBAT_AMMO,
                                   CORE_APP_COMBAT_MAGAZINE) != BREAK_KERNEL_OK ||
        break_kernel_weapon_equip(kernel, entity, CORE_APP_COMBAT_WEAPON) != BREAK_KERNEL_OK) {
        return false;
    }
    preparation->equipped[index] = true;
    return break_kernel_weapon_begin_reload(kernel, entity) == BREAK_KERNEL_OK &&
           break_kernel_weapon_tick(kernel, entity, 1u) == BREAK_KERNEL_OK;
}

static bool runtime_weapon_prepare(BreakKernel *kernel, Entity user, Entity chaser,
                                   const CoreAppCombatTransport *transport,
                                   WeaponPreparation *preparation) {
    memset(preparation, 0, sizeof(*preparation));
    preparation->slots[0] = break_kernel_actor_slot(kernel, user);
    preparation->slots[1] = break_kernel_actor_slot(kernel, chaser);
    if (preparation->slots[0] == UINT32_MAX || preparation->slots[1] == UINT32_MAX ||
        user.index == chaser.index || kernel->weapons[CORE_APP_COMBAT_WEAPON].weapon_id != 0u) {
        return false;
    }
    for (u32 i = 0u; i < 2u; ++i) {
        if (kernel->actors[preparation->slots[i]].weapon_id != 0u) return false;
        preparation->actors_before[i] = kernel->actors[preparation->slots[i]];
        u32 count = kernel->inventories[(usize)preparation->slots[i] *
                                       (BREAK_KERNEL_MAX_ITEMS + 1u) + CORE_APP_COMBAT_AMMO];
        preparation->inventory_before[i] = count;
        u32 limit = kernel->items[CORE_APP_COMBAT_AMMO].stack_limit;
        if (limit != 0u && (count > limit || limit - count < CORE_APP_COMBAT_MAGAZINE)) return false;
    }
    BreakKernelItemDesc item = {CORE_APP_COMBAT_AMMO, 1000000u};
    if (kernel->items[CORE_APP_COMBAT_AMMO].stack_limit == 0u) {
        if (break_kernel_item_define(kernel, &item) != BREAK_KERNEL_OK) return false;
        preparation->item_defined = true;
    }
    BreakKernelWeaponDesc weapon = {CORE_APP_COMBAT_WEAPON, CORE_APP_COMBAT_AMMO,
                                    CORE_APP_COMBAT_DAMAGE, CORE_APP_COMBAT_MAGAZINE, 0u, 1u,
                                    0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                                    0.0f, 0.0f, false, 2000.0f};
    weapon.damage_drop_per_meter = transport->projectile_damage_drop_per_meter;
    weapon.damage_drop_min_distance = transport->projectile_damage_drop_min_distance;
    if (transport->weapon_spread) {
        weapon.spread_min = CORE_APP_COMBAT_SPREAD_MIN;
        weapon.spread_max = CORE_APP_COMBAT_SPREAD_MAX;
        weapon.spread_attack = CORE_APP_COMBAT_SPREAD_ATTACK;
        weapon.spread_speed_m = CORE_APP_COMBAT_SPREAD_SPEED_M;
        weapon.spread_jump_m = CORE_APP_COMBAT_SPREAD_JUMP_M;
        weapon.spread_rotation_m = CORE_APP_COMBAT_SPREAD_ROTATION_M;
        weapon.spread_crouch_m = CORE_APP_COMBAT_SPREAD_CROUCH_M;
        weapon.spread_prone_m = CORE_APP_COMBAT_SPREAD_PRONE_M;
        weapon.spread_zero_g_m = CORE_APP_COMBAT_SPREAD_ZERO_G_M;
        weapon.recoil_decay = CORE_APP_COMBAT_RECOIL_DECAY;
    }
    if (break_kernel_weapon_define(kernel, &weapon) != BREAK_KERNEL_OK) goto fail;
    preparation->weapon_defined = true;
    if (!runtime_weapon_actor_prepare(kernel, user, preparation, 0u) ||
        !runtime_weapon_actor_prepare(kernel, chaser, preparation, 1u)) {
        goto fail;
    }
    return true;
fail:
    runtime_weapon_rollback(kernel, preparation);
    return false;
}

static bool runtime_write_aspect(CoreAppCombatRuntime *runtime, Entity entity) {
    u32 index;
    if (entity.index == runtime->user.index && entity.generation == runtime->user.generation) {
        index = 0u;
    } else if (entity.index == runtime->chaser.index &&
               entity.generation == runtime->chaser.generation) {
        index = 1u;
    } else {
        return false;
    }
    i32 health = 0;
    if (break_kernel_combat_health(runtime->kernel, entity, &health) != BREAK_KERNEL_OK ||
        break_aspect_replication_set_i32(runtime->transport.aspects,
                                         runtime->transport.aspect_objects[index],
                                         CORE_APP_COMBAT_HEALTH_ASPECT, health) != BREAK_RUNTIME_OK ||
        break_aspect_replication_set_u32(runtime->transport.aspects,
                                         runtime->transport.aspect_objects[index],
                                         CORE_APP_COMBAT_FLAGS_ASPECT,
                                         health <= 0 ? CORE_APP_COMBAT_DEAD_FLAG : 0u) !=
            BREAK_RUNTIME_OK) {
        runtime->aspect_errors++;
        return false;
    }
    return true;
}

static void runtime_emit(void *user, const BreakCombatEvent *event) {
    CoreAppCombatRuntime *runtime = (CoreAppCombatRuntime *)user;
    if (event->kind == BREAK_COMBAT_EVENT_DEATH && event->target != 0u &&
        event->target == break_aspect_aoi_id(runtime->transport.aspect_objects[1])) {
        runtime->chaser_dead = true;
        runtime->chaser_death_tick = runtime->current_tick;
    }
    if (event->target != 0u) {
        u32 world_key = 0u;
        Entity target = ENTITY_NULL;
        if (break_net_entity_map_entity(runtime->entities, event->target, &world_key, &target) !=
                BREAK_NET_ENTITY_OK || world_key != CORE_APP_COMBAT_WORLD_KEY ||
            !runtime_write_aspect(runtime, target)) {
            runtime->tick_ok = false;
        }
    }
    (void)break_combat_session_publish_all(runtime->session, event);
}

static void runtime_emit_projectile(void *user, const BreakProjectileReplicaEvent *event) {
    CoreAppCombatRuntime *runtime = (CoreAppCombatRuntime *)user;
    (void)break_combat_session_publish_projectile_all(runtime->session, event);
}

bool core_app_combat_stats(const CoreAppCombatRuntime *runtime, CoreAppCombatStats *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!runtime) return false;
    break_combat_session_stats(runtime->session, &out->session);
    out->aspect_errors = runtime->aspect_errors;
    return true;
}

CoreAppCombatRuntime *core_app_combat_create(const CoreAppCombatTransport *transport) {
    if (!transport) return NULL;
    f32 minimum_squared = transport->projectile_damage_drop_min_distance *
                          transport->projectile_damage_drop_min_distance;
    if (!isfinite(transport->projectile_damage_drop_per_meter) ||
        !isfinite(transport->projectile_damage_drop_min_distance) || !isfinite(minimum_squared) ||
        (!transport->projectile && (transport->projectile_damage_drop_per_meter != 0.0f ||
                                   transport->projectile_damage_drop_min_distance != 0.0f))) {
        return NULL;
    }
    if (!transport->sessions || !transport->aspects || !transport->aspect_objects ||
        !break_online_handle_valid(transport->aspect_objects[0]) ||
        !break_online_handle_valid(transport->aspect_objects[1])) return NULL;
    CoreAppCombatRuntime *runtime = (CoreAppCombatRuntime *)calloc(1u, sizeof(*runtime));
    if (!runtime) return NULL;
    runtime->transport = *transport;
    BreakNetEntityMapConfig map_config = {2u, 1u};
    if (!break_net_entity_map_create(&map_config, &runtime->entities)) {
        free(runtime);
        return NULL;
    }
    return runtime;
}

void core_app_combat_destroy(CoreAppCombatRuntime *runtime) {
    if (!runtime) return;
    core_app_combat_unbind(runtime, runtime->level_generation);
    break_combat_session_destroy(runtime->session);
    break_net_entity_map_destroy(runtime->entities);
    free(runtime);
}

bool core_app_combat_bind(CoreAppCombatRuntime *runtime,
                          const CoreAppCombatBinding *binding) {
    if (!runtime || !binding || !binding->actors || !binding->physics ||
        binding->level_generation == 0u) return false;
    if (runtime->bound) {
        if (runtime->level_generation == binding->level_generation) {
            bool same = runtime->kernel == binding->actors && runtime->physics == binding->physics &&
                        runtime->user.index == binding->user.index &&
                        runtime->user.generation == binding->user.generation &&
                        runtime->chaser.index == binding->chaser.index &&
                        runtime->chaser.generation == binding->chaser.generation;
            if (same) {
                runtime_scene_vehicle(runtime, binding);
                runtime->user_position = binding->user_position;
                runtime->chaser_position = binding->chaser_position;
                runtime->user_in_air = binding->user_in_air;
                runtime->user_in_vehicle = binding->user_in_vehicle;
                runtime->user_stance = binding->user_stance;
            }
            return same;
        }
        core_app_combat_unbind(runtime, runtime->level_generation);
    }
    i32 health = 0;
    if (break_kernel_combat_health(binding->actors, binding->user, &health) != BREAK_KERNEL_OK ||
        break_kernel_combat_health(binding->actors, binding->chaser, &health) != BREAK_KERNEL_OK ||
        !runtime_proxies_create(runtime, binding)) return false;
    runtime->kernel = binding->actors;
    runtime->physics = binding->physics;
    runtime->user = binding->user;
    runtime->chaser = binding->chaser;
    runtime->user_position = binding->user_position;
    runtime->chaser_position = binding->chaser_position;
    runtime->user_in_air = binding->user_in_air;
    runtime->user_in_vehicle = binding->user_in_vehicle;
    runtime->user_stance = binding->user_stance;
    runtime->level_generation = binding->level_generation;
    WeaponPreparation preparation;
    if (!runtime_weapon_prepare(binding->actors, binding->user, binding->chaser,
                                &runtime->transport, &preparation)) {
        runtime_proxy_clear(runtime);
        return false;
    }
    if (runtime->transport.projectile) {
        BreakKernelProjectileConfig projectile_domain = {
            binding->actors, CORE_APP_COMBAT_PROJECTILE_CAPACITY
        };
        if (break_kernel_projectile_create(&projectile_domain, &runtime->projectiles) !=
            BREAK_KERNEL_OK) {
            runtime_weapon_rollback(binding->actors, &preparation);
            runtime_proxy_clear(runtime);
            return false;
        }
    }
    BreakCombatProjectileConfig projectile_config;
    runtime_projectile_config(runtime, &projectile_config);
    bool created = false;
    if (!runtime->session) {
        BreakCombatSessionConfig config;
        memset(&config, 0, sizeof(config));
        config.reactor = runtime->transport.reactor;
        config.kernel = binding->actors;
        config.hit_provider.user = runtime;
        config.hit_provider.raycast = runtime_raycast;
        config.entities = runtime->entities;
        config.world_key = CORE_APP_COMBAT_WORLD_KEY;
        config.emit = runtime_emit;
        config.emit_user = runtime;
        config.shooter_origin = runtime_shooter_origin;
        config.origin_user = runtime;
        config.max_connections = 2u;
        config.level_generation = binding->level_generation;
        config.spread_seed = runtime->transport.spread_seed;
        if (runtime->transport.weapon_spread) {
            config.shooter_velocity = runtime_projectile_velocity;
            config.shooter_velocity_user = runtime;
            config.shooter_in_air = runtime_user_in_air;
            config.shooter_in_air_user = runtime;
            config.shooter_spread_state = runtime_user_spread_state;
            config.shooter_spread_state_user = runtime;
        }
        config.projectile = runtime->transport.projectile ? &projectile_config : NULL;
        if (runtime->transport.projectile) {
            config.emit_projectile = runtime_emit_projectile;
            config.emit_projectile_user = runtime;
        }
        runtime->session = break_combat_session_create(&config);
        created = runtime->session != NULL;
    }
    if (!runtime->session || (created && !break_combat_session_attach(runtime->session,
                                                                     runtime->transport.sessions)) ||
        (!created && (runtime->transport.projectile
                          ? !break_combat_session_rebaseline_projectile(
                                runtime->session, binding->actors, binding->level_generation,
                                &projectile_config)
                          : !break_combat_session_rebaseline(runtime->session, binding->actors,
                                                            binding->level_generation)))) {
        break_combat_session_destroy(created ? runtime->session : NULL);
        if (created) runtime->session = NULL;
        runtime_weapon_rollback(binding->actors, &preparation);
        runtime_proxy_clear(runtime);
        return false;
    }
    runtime->bound = true;
    if (!runtime_write_aspect(runtime, runtime->user) ||
        !runtime_write_aspect(runtime, runtime->chaser)) {
        core_app_combat_unbind(runtime, runtime->level_generation);
        runtime_weapon_rollback(binding->actors, &preparation);
        return false;
    }
    return true;
}

bool core_app_combat_open(CoreAppCombatRuntime *runtime, BreakConnectionKey connection) {
    if (!runtime) return false;
    return break_combat_session_open(runtime->session, connection, runtime->user);
}

void core_app_combat_close(CoreAppCombatRuntime *runtime, BreakConnectionKey connection) {
    if (!runtime || connection == 0u) return;
    (void)break_combat_session_close(runtime->session, connection);
}

#define CORE_APP_COMBAT_REVIVE_TICKS 150u

bool core_app_combat_tick(CoreAppCombatRuntime *runtime, u64 tick) {
    if (!runtime || !runtime->bound || tick == 0u) return false;
    runtime->current_tick = tick;
    if (runtime->projectiles && tick > UINT64_MAX / CORE_APP_FIXED_DT_NS) return false;
    u64 frame_start_ns = runtime->projectiles ? tick * CORE_APP_FIXED_DT_NS : 0u;
    runtime->tick_ok = true;
    BreakLagCompBox boxes[2];
    Entity entities[2] = {runtime->user, runtime->chaser};
    CoreAppCombatBinding binding = {runtime->kernel, runtime->physics, runtime->user,
                                    runtime->chaser, runtime->level_generation,
                                    runtime->user_position, runtime->chaser_position,
                                    runtime->user_in_air, runtime->user_in_vehicle,
                                    runtime->scene->shooter_vehicle, runtime->user_stance};
    Vec3 current_user_position = vec3(0, 0, 0);
    for (u32 i = 0u; i < 2u; ++i) {
        Vec3 position;
        RigidBody *body = physics_body_resolve(runtime->physics, runtime->proxies[i]);
        if (!runtime_position(&binding, entities[i], &position) || !body) {
            runtime->tick_ok = false;
            break;
        }
        if (i == 0u) current_user_position = position;
        body->position = position;
        runtime->physics->bvh_dirty = true;
        AABB box = aabb_from_body(body);
        for (u32 axis = 0u; axis < 3u; ++axis) {
            boxes[i].min[axis] = box.min.e[axis];
            boxes[i].max[axis] = box.max.e[axis];
        }
    }
    if (runtime->tick_ok &&
        !core_app_combat_scene_record(runtime->scene, tick, boxes, 2u)) runtime->tick_ok = false;
    if (runtime->tick_ok && (runtime->projectiles || runtime->transport.weapon_spread)) {
        Vec3 inherited = vec3(0, 0, 0);
        if (runtime->has_previous_user_position) {
            for (u32 axis = 0u; axis < 3u; ++axis) {
                inherited.e[axis] = (current_user_position.e[axis] -
                                     runtime->previous_user_position.e[axis]) /
                                    CORE_APP_FIXED_DT;
                if (!isfinite(inherited.e[axis])) runtime->tick_ok = false;
            }
        }
        runtime->inherited_velocity = inherited;
        runtime->previous_user_position = current_user_position;
        runtime->has_previous_user_position = true;
    }
    if (runtime->tick_ok &&
        break_kernel_weapon_tick(runtime->kernel, runtime->user, 1u) != BREAK_KERNEL_OK) {
        runtime->tick_ok = false;
    }
    if (runtime->tick_ok && runtime->projectiles &&
        break_combat_session_advance(runtime->session, CORE_APP_FIXED_DT,
                                     tick, frame_start_ns) != BREAK_KERNEL_OK) {
        runtime->tick_ok = false;
    }
    if (runtime->tick_ok) {
        (void)break_combat_session_pump_at(runtime->session, 8u, tick, frame_start_ns);
    }
    if (runtime->tick_ok && runtime->transport.weapon_spread) {
        bool spread_updated = false;
        if (break_kernel_weapon_spread_update_if_required(
                runtime->kernel, runtime->user, CORE_APP_FIXED_DT, &spread_updated) !=
            BREAK_KERNEL_OK) {
            runtime->tick_ok = false;
        }
    }
    if (runtime->tick_ok && runtime->transport.auto_revive && runtime->chaser_dead &&
        tick > runtime->chaser_death_tick &&
        tick - runtime->chaser_death_tick > CORE_APP_COMBAT_REVIVE_TICKS) {
        if (break_combat_session_revive(runtime->session, runtime->user, runtime->chaser) == BREAK_KERNEL_OK) {
            runtime->chaser_dead = false;
        } else {
            runtime->tick_ok = false;
        }
    }
    return runtime->tick_ok;
}

bool core_app_combat_user_spread_state(const CoreAppCombatRuntime *runtime,
                                       BreakCombatSpreadState *out) {
    if (!runtime || !runtime->bound || !out) return false;
    return runtime_user_spread_state((void *)runtime, runtime->user, out) == BREAK_KERNEL_OK;
}

bool core_app_combat_user_in_air(const CoreAppCombatRuntime *runtime, f32 *out) {
    if (!runtime || !out || !runtime->bound) return false;
    *out = runtime->user_in_air;
    return true;
}

bool core_app_combat_user_velocity(const CoreAppCombatRuntime *runtime, Vec3 *out) {
    if (!runtime || !out || !runtime->bound) return false;
    *out = runtime->inherited_velocity;
    return true;
}

void core_app_combat_unbind(CoreAppCombatRuntime *runtime, u64 level_generation) {
    if (!runtime || !runtime->bound || runtime->level_generation != level_generation) return;
    (void)break_combat_session_rebaseline(runtime->session, runtime->kernel, level_generation);
    runtime->bound = false;
    runtime_proxy_clear(runtime);
    runtime->kernel = NULL;
    runtime->physics = NULL;
    runtime->user = ENTITY_NULL;
    runtime->chaser = ENTITY_NULL;
    runtime->inherited_velocity = vec3(0, 0, 0);
    runtime->user_in_air = 0.0f;
    runtime->user_in_vehicle = false;
    runtime->chaser_dead = false;
    runtime->chaser_death_tick = 0u;
    runtime->previous_user_position = vec3(0, 0, 0);
    runtime->has_previous_user_position = false;
}
#endif
