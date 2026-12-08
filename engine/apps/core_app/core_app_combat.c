#include "core_app_combat.h"

#include <stdlib.h>
#include <string.h>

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
    CoreAppCombatSceneBinding bindings[CORE_APP_COMBAT_SCENE_CAPACITY];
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
    scene->physics = physics;
    return scene;
}

void core_app_combat_scene_destroy(CoreAppCombatScene *scene) {
    if (!scene) return;
    break_lag_comp_destroy(scene->history);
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

bool core_app_combat_scene_record(CoreAppCombatScene *scene, u64 tick,
                                  const BreakLagCompBox *boxes, u32 count) {
    if (!scene || count > CORE_APP_COMBAT_SCENE_CAPACITY || (count != 0u && !boxes)) return false;
    for (u32 i = 0u; i < CORE_APP_COMBAT_SCENE_CAPACITY; ++i) {
        if (scene->bindings[i].used && i >= count) return false;
    }
    for (u32 i = 0u; i < count; ++i) {
        if (!valid_box(&boxes[i])) return false;
    }
    if (break_lag_comp_begin_tick(scene->history, tick) != BREAK_LAG_COMP_OK) return false;
    for (u32 i = 0u; i < CORE_APP_COMBAT_SCENE_CAPACITY; ++i) {
        const CoreAppCombatSceneBinding *binding = &scene->bindings[i];
        if (!binding->used) continue;
        if (break_lag_comp_record(scene->history, binding->persistent_id, &boxes[i]) !=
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
    if (direction.e[0] == 0.0f && direction.e[1] == 0.0f && direction.e[2] == 0.0f) {
        return BREAK_KERNEL_INVALID;
    }
    CoreAppCombatSceneBinding *shooter_binding = binding_for_entity(scene, shooter);
    if (!shooter_binding) return BREAK_KERNEL_STALE;
    if (!scene->has_current_tick || view_tick > scene->current_tick) return BREAK_KERNEL_REJECTED;

    if (view_tick == scene->current_tick) {
        PhysicsBodyHandle body = PHYSICS_BODY_HANDLE_INVALID;
        f32 distance = 0.0f;
        if (!physics_raycast_filtered_ignore(scene->physics, origin, direction, max_distance,
                                             ~0u, shooter_binding->body, &body, &distance)) {
            memset(out_hit, 0, sizeof(*out_hit));
            return BREAK_KERNEL_OK;
        }
        CoreAppCombatSceneBinding *target = binding_for_body(scene, body);
        if (!target) {
            memset(out_hit, 0, sizeof(*out_hit));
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

    BreakLagCompHit hit;
    BreakLagCompResult result = break_lag_comp_raycast(
        scene->history, view_tick, origin.e, direction.e, max_distance,
        shooter_binding->persistent_id, &hit);
    if (result == BREAK_LAG_COMP_MISS) {
        memset(out_hit, 0, sizeof(*out_hit));
        return BREAK_KERNEL_OK;
    }
    if (result != BREAK_LAG_COMP_OK) return lag_error(result);
    CoreAppCombatSceneBinding *target = binding_for_id(scene, hit.entity_id);
    if (!target) return BREAK_KERNEL_STALE;
    memset(out_hit, 0, sizeof(*out_hit));
    out_hit->target = target->entity;
    out_hit->distance = hit.distance;
    for (u32 i = 0u; i < 3u; ++i) out_hit->point.e[i] = hit.point[i];
    return BREAK_KERNEL_OK;
}
