#include "core_app_simulation.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CORE_APP_USER_RADIUS 0.4f
#define CORE_APP_USER_HEIGHT 2.0f

struct CoreAppSimulation {
    CoreAppSimulationDesc desc;
    CharacterController character;
    u64 tick_count;
    f32 in_air;
};

const char *core_app_simulation_unknown_action(const InputBindings *bindings) {
    return core_app_actions_unknown_action(bindings);
}

static f32 clamp_unit(f32 value) {
    if (value > 1.0f) return 1.0f;
    if (value < -1.0f) return -1.0f;
    return value;
}

CoreAppSimulation *core_app_simulation_create(const CoreAppSimulationDesc *desc) {
    CoreAppSimulation *simulation;
    if (!desc || !desc->world || !desc->actor_runtime || !desc->physics ||
        !world_entity_exists(desc->world, desc->user) ||
        !world_get_component(desc->world, desc->user,
                             BREAK_KERNEL_POSITION_COMPONENT) ||
        !isfinite(desc->spawn.e[0]) || !isfinite(desc->spawn.e[1]) ||
        !isfinite(desc->spawn.e[2])) {
        return NULL;
    }
    if (core_app_actions_bind_kernel(desc->actor_runtime, desc->bindings) != BREAK_KERNEL_OK) {
        return NULL;
    }
    simulation = (CoreAppSimulation *)calloc(1u, sizeof(*simulation));
    if (!simulation) return NULL;
    simulation->desc = *desc;
    simulation->character = character_create(desc->spawn, CORE_APP_USER_RADIUS,
                                             CORE_APP_USER_HEIGHT);
    return simulation;
}

void core_app_simulation_destroy(CoreAppSimulation *simulation) {
    free(simulation);
}

BreakRuntimeError core_app_simulation_intent(CoreAppSimulation *simulation,
                                             const CoreAppInputFrame *frame,
                                             CoreAppMoveIntent *out) {
    BreakKernelActionValue values[CORE_APP_ACTION_COUNT];
    f32 forward;
    f32 strafe;
    u32 i;
    if (out) memset(out, 0, sizeof(*out));
    if (!simulation || !frame || !out) return BREAK_RUNTIME_INVALID;
    if (break_kernel_eval_actions(simulation->desc.actor_runtime, &frame->state, values,
                                CORE_APP_ACTION_COUNT) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    forward = values[CORE_APP_ACTION_FORWARD].axis - values[CORE_APP_ACTION_BACK].axis;
    strafe = values[CORE_APP_ACTION_RIGHT].axis - values[CORE_APP_ACTION_LEFT].axis;
    for (i = 0u; i < frame->touch_count; ++i) {
        const InputTouch *touch = &frame->touches[i];
        if (touch->phase == INPUT_TOUCH_RELEASE || touch->phase == INPUT_TOUCH_CANCEL) {
            continue;
        }
        forward += (touch->start_y - touch->y) / CORE_APP_TOUCH_STICK_RADIUS;
        strafe += (touch->x - touch->start_x) / CORE_APP_TOUCH_STICK_RADIUS;
        break;
    }
    out->forward = clamp_unit(forward);
    out->strafe = clamp_unit(strafe);
    out->jump = values[CORE_APP_ACTION_JUMP].down;
    out->interact = values[CORE_APP_ACTION_INTERACT].down;
    out->stance = values[CORE_APP_ACTION_CROUCH].down ? BREAK_KERNEL_STANCE_CROUCH
                 : values[CORE_APP_ACTION_PRONE].down ? BREAK_KERNEL_STANCE_PRONE
                 : BREAK_KERNEL_STANCE_STAND;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_simulation_tick(CoreAppSimulation *simulation,
                                           const CoreAppInputFrame *frame) {
    CoreAppMoveIntent intent;
    BreakKernelMoveInput move_input;
    BreakKernelMoveOutput move_output;
    Vec3 *position;
    BreakRuntimeError result = core_app_simulation_intent(simulation, frame, &intent);
    if (result != BREAK_RUNTIME_OK) return result;
    position = (Vec3 *)world_get_component(simulation->desc.world,
                                           simulation->desc.user,
                                           BREAK_KERNEL_POSITION_COMPONENT);
    if (!position) return BREAK_RUNTIME_STALE;
    memset(&move_input, 0, sizeof(move_input));
    move_input.forward = intent.forward;
    move_input.strafe = intent.strafe;
    move_input.camera_yaw = 0.0f;
    move_input.jump = intent.jump;
    if (break_kernel_move_wish(&move_input, &move_output) != BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_FAILED;
    }
    character_update(&simulation->character, simulation->desc.physics,
                     CORE_APP_FIXED_DT, move_output.wish, move_output.jump);
    simulation->in_air =
        simulation->character.grounded ? 0.0f : simulation->in_air + CORE_APP_FIXED_DT;
    *position = simulation->character.position;
    simulation->tick_count++;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_simulation_user_position(
    const CoreAppSimulation *simulation, Vec3 *out) {
    if (!simulation || !out) return BREAK_RUNTIME_INVALID;
    *out = simulation->character.position;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_simulation_place_user(CoreAppSimulation *simulation,
                                                Vec3 position) {
    Vec3 *component;
    if (!simulation || !isfinite(position.e[0]) || !isfinite(position.e[1]) ||
        !isfinite(position.e[2])) {
        return BREAK_RUNTIME_INVALID;
    }
    component = (Vec3 *)world_get_component(simulation->desc.world, simulation->desc.user,
                                            BREAK_KERNEL_POSITION_COMPONENT);
    if (!component) return BREAK_RUNTIME_STALE;
    simulation->character.position = position;
    simulation->character.velocity = vec3(0.0f, 0.0f, 0.0f);
    simulation->character.grounded = false;
    simulation->character.ground_body = PHYSICS_BODY_HANDLE_INVALID;
    simulation->in_air = 0.0f;
    *component = position;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_simulation_user_velocity(
    const CoreAppSimulation *simulation, Vec3 *out) {
    if (!simulation || !out) return BREAK_RUNTIME_INVALID;
    *out = simulation->character.velocity;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_simulation_user_in_air(
    const CoreAppSimulation *simulation, f32 *out) {
    if (!simulation || !out) return BREAK_RUNTIME_INVALID;
    *out = simulation->in_air;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_simulation_restore_user(CoreAppSimulation *simulation,
                                                   Vec3 position, Vec3 velocity) {
    if (!simulation || !isfinite(velocity.e[0]) || !isfinite(velocity.e[1]) ||
        !isfinite(velocity.e[2])) {
        return BREAK_RUNTIME_INVALID;
    }
    BreakRuntimeError result = core_app_simulation_place_user(simulation, position);
    if (result != BREAK_RUNTIME_OK) return result;
    simulation->character.velocity = velocity;
    return BREAK_RUNTIME_OK;
}

u64 core_app_simulation_tick_count(const CoreAppSimulation *simulation) {
    return simulation ? simulation->tick_count : 0u;
}

u32 core_app_accumulator_advance(CoreAppAccumulator *accumulator, u64 elapsed_ns) {
    u64 total;
    u64 steps;
    if (!accumulator) return 0u;
    total = elapsed_ns > UINT64_MAX - accumulator->remainder_ns
                ? UINT64_MAX : accumulator->remainder_ns + elapsed_ns;
    steps = total / CORE_APP_FIXED_DT_NS;
    accumulator->remainder_ns = total - steps * CORE_APP_FIXED_DT_NS;
    if (steps > CORE_APP_MAX_SUBSTEPS) {
        u64 dropped = (steps - CORE_APP_MAX_SUBSTEPS) * CORE_APP_FIXED_DT_NS;
        accumulator->dropped_ns = dropped > UINT64_MAX - accumulator->dropped_ns
                                      ? UINT64_MAX : accumulator->dropped_ns + dropped;
        steps = CORE_APP_MAX_SUBSTEPS;
    }
    return (u32)steps;
}

BreakRuntimeError core_app_level_users_reset(CoreAppLevelUsers *users, Vec3 spawn) {
    if (!users || !isfinite(spawn.e[0]) || !isfinite(spawn.e[1]) || !isfinite(spawn.e[2])) {
        return BREAK_RUNTIME_INVALID;
    }
    memset(users, 0, sizeof(*users));
    users->spawn = spawn;
    return BREAK_RUNTIME_OK;
}

static BreakRuntimeError level_user_actor_error(BreakKernelError error) {
    switch (error) {
    case BREAK_KERNEL_INVALID: return BREAK_RUNTIME_INVALID;
    case BREAK_KERNEL_CLOSED: return BREAK_RUNTIME_CLOSED;
    case BREAK_KERNEL_OVERLOAD: return BREAK_RUNTIME_OVERLOAD;
    case BREAK_KERNEL_OOM: return BREAK_RUNTIME_OOM;
    case BREAK_KERNEL_TIMEOUT: return BREAK_RUNTIME_TIMEOUT;
    case BREAK_KERNEL_STALE: return BREAK_RUNTIME_STALE;
    case BREAK_KERNEL_REJECTED: return BREAK_RUNTIME_REJECTED;
    default: return BREAK_RUNTIME_FAILED;
    }
}

BreakRuntimeError core_app_level_user_actors_clear(CoreAppLevelUserActors *actors,
                                                   BreakKernel *kernel) {
    if (!actors || !kernel) return BREAK_RUNTIME_INVALID;
    for (u32 i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        if (!entity_valid(actors->entities[i])) continue;
        BreakKernelError result = break_kernel_despawn(kernel, actors->entities[i]);
        if (result != BREAK_KERNEL_OK) return level_user_actor_error(result);
        actors->entities[i] = ENTITY_NULL;
        actors->sessions[i] = 0u;
    }
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_level_user_actors_sync(CoreAppLevelUserActors *actors, World *world,
                                                  BreakKernel *kernel, u32 class_id,
                                                  const CoreAppLevelUsers *users) {
    if (!actors || !world || !kernel || !users) return BREAK_RUNTIME_INVALID;
    for (u32 i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        const CoreAppLevelUserSlot *slot = &users->slots[i];
        if (entity_valid(actors->entities[i]) &&
            (!slot->live || actors->sessions[i] != slot->session)) {
            BreakKernelError removed = break_kernel_despawn(kernel, actors->entities[i]);
            if (removed != BREAK_KERNEL_OK) return level_user_actor_error(removed);
            actors->entities[i] = ENTITY_NULL;
            actors->sessions[i] = 0u;
        }
        if (!slot->live) continue;
        if (!entity_valid(actors->entities[i])) {
            BreakKernelSpawn spawn = {class_id, slot->character.position};
            Entity entity = ENTITY_NULL;
            BreakKernelError spawned = break_kernel_spawn(kernel, &spawn, &entity);
            if (spawned != BREAK_KERNEL_OK) return level_user_actor_error(spawned);
            Vec3 *position = (Vec3 *)world_add_component(world, entity,
                                                         BREAK_KERNEL_POSITION_COMPONENT);
            if (!position) {
                (void)break_kernel_despawn(kernel, entity);
                return BREAK_RUNTIME_FAILED;
            }
            *position = slot->character.position;
            actors->entities[i] = entity;
            actors->sessions[i] = slot->session;
        }
        Vec3 *position = (Vec3 *)world_get_component(world, actors->entities[i],
                                                     BREAK_KERNEL_POSITION_COMPONENT);
        if (!position) return BREAK_RUNTIME_STALE;
        *position = slot->character.position;
    }
    return BREAK_RUNTIME_OK;
}

static CoreAppLevelUserState level_user_state(const CoreAppLevelUserSlot *slot, u32 index,
                                              u32 flags) {
    CoreAppLevelUserState state;
    memset(&state, 0, sizeof(state));
    state.slot = index;
    state.session = slot->session;
    state.x = slot->character.position.e[0];
    state.y = slot->character.position.e[1];
    state.z = slot->character.position.e[2];
    state.flags = flags;
    return state;
}

static bool level_user_accel_valid(i32 value) {
    return value >= -CORE_APP_PREDICTION_MAX_ACCEL && value <= CORE_APP_PREDICTION_MAX_ACCEL;
}

static bool level_user_view_valid(const CoreAppLevelUserIntent *intent) {
    const u32 flags = intent->view_flags;
    const f32 x = intent->view_direction[0];
    const f32 y = intent->view_direction[1];
    const f32 z = intent->view_direction[2];
    if (flags != 0u && flags != CORE_APP_LEVEL_USER_VIEW_REQUIRED &&
        flags != (CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID)) {
        return false;
    }
    if ((flags & CORE_APP_LEVEL_USER_VIEW_VALID) == 0u) {
        return x == 0.0f && y == 0.0f && z == 0.0f;
    }
    return isfinite(x) && isfinite(y) && isfinite(z) &&
           fabsf(sqrtf(x * x + y * y + z * z) - 1.0f) <= 1e-4f;
}

bool core_app_level_user_view_target_allows(
    const CoreAppLevelUserIntent *intent, Vec3 eye, Vec3 target) {
    Vec3 to_target;
    Vec3 view;
    f32 target_length;
    f32 view_length;
    if (!intent) return false;
    if (intent->view_flags == 0u) return true;
    if (intent->view_flags !=
        (CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID)) {
        return false;
    }
    to_target = vec3(target.e[0] - eye.e[0], target.e[1] - eye.e[1],
                     target.e[2] - eye.e[2]);
    view = vec3(intent->view_direction[0], intent->view_direction[1], intent->view_direction[2]);
    target_length = sqrtf(to_target.e[0] * to_target.e[0] +
                          to_target.e[1] * to_target.e[1] +
                          to_target.e[2] * to_target.e[2]);
    view_length = sqrtf(view.e[0] * view.e[0] + view.e[1] * view.e[1] +
                        view.e[2] * view.e[2]);
    if (!isfinite(target_length) || !isfinite(view_length) ||
        target_length <= 1e-6f || view_length <= 1e-6f) {
        return false;
    }
    to_target.e[0] /= target_length;
    to_target.e[1] /= target_length;
    to_target.e[2] /= target_length;
    view.e[0] /= view_length;
    view.e[1] /= view_length;
    view.e[2] /= view_length;
    return to_target.e[0] * view.e[0] + to_target.e[1] * view.e[1] +
               to_target.e[2] * view.e[2] >
           0.8f;
}

bool core_app_level_user_view_segment_aabb_allows(
    const CoreAppLevelUserIntent *intent, Vec3 eye,
    f32 reach, AABB bounds) {
    Vec3 view;
    Vec3 end;
    Vec3 h;
    Vec3 t;
    Vec3 ld;
    Vec3 cross;
    f32 view_length;
    if (!intent || intent->view_flags !=
        (CORE_APP_LEVEL_USER_VIEW_REQUIRED | CORE_APP_LEVEL_USER_VIEW_VALID) ||
        !isfinite(reach) || !(reach > 0.0f)) return false;
    view = vec3(intent->view_direction[0], intent->view_direction[1],
                intent->view_direction[2]);
    for (u32 i = 0; i < 3u; ++i) {
        if (!isfinite(eye.e[i]) || !isfinite(view.e[i]) ||
            !isfinite(bounds.min.e[i]) || !isfinite(bounds.max.e[i]) ||
            bounds.min.e[i] > bounds.max.e[i]) return false;
    }
    if (bounds.min.e[0] == bounds.max.e[0] &&
        bounds.min.e[1] == bounds.max.e[1] &&
        bounds.min.e[2] == bounds.max.e[2]) return false;
    view_length = sqrtf(view.e[0] * view.e[0] + view.e[1] * view.e[1] +
                        view.e[2] * view.e[2]);
    if (!isfinite(view_length) || !(view_length > 1e-6f)) return false;
    view.e[0] /= view_length;
    view.e[1] /= view_length;
    view.e[2] /= view_length;
    for (u32 i = 0; i < 3u; ++i) {
        end.e[i] = eye.e[i] + view.e[i] * reach;
        h.e[i] = (bounds.max.e[i] - bounds.min.e[i]) * 0.5f;
        t.e[i] = (eye.e[i] + end.e[i]) * 0.5f -
                 (bounds.max.e[i] + bounds.min.e[i]) * 0.5f;
        ld.e[i] = (end.e[i] - eye.e[i]) * 0.5f;
        if (!isfinite(end.e[i]) || !isfinite(h.e[i]) || !isfinite(t.e[i]) ||
            !isfinite(ld.e[i])) return false;
    }
    cross = vec3_cross(t, ld);
    if (!isfinite(cross.e[0]) || !isfinite(cross.e[1]) || !isfinite(cross.e[2])) return false;
    for (u32 i = 0; i < 3u; ++i) {
        f32 axis_radius = h.e[i] + fabsf(ld.e[i]);
        if (!isfinite(axis_radius)) return false;
        if (fabsf(t.e[i]) > axis_radius) return false;
    }
    {
        f32 radius_x = h.e[1] * fabsf(ld.e[2]) + h.e[2] * fabsf(ld.e[1]);
        f32 radius_y = h.e[0] * fabsf(ld.e[2]) + h.e[2] * fabsf(ld.e[0]);
        f32 radius_z = h.e[0] * fabsf(ld.e[1]) + h.e[1] * fabsf(ld.e[0]);
        if (!isfinite(radius_x) || !isfinite(radius_y) || !isfinite(radius_z)) return false;
        if (fabsf(cross.e[0]) > radius_x) return false;
        if (fabsf(cross.e[1]) > radius_y) return false;
        if (fabsf(cross.e[2]) > radius_z) return false;
    }
    return true;
}

BreakRuntimeError core_app_level_users_apply(CoreAppLevelUsers *users, PhysicsWorld *physics,
                                             const CoreAppLevelUserIntent *intents, u32 count,
                                             CoreAppLevelUserEvents *events) {
    const CoreAppLevelUserIntent *wanted[CORE_APP_LEVEL_USERS_MAX];
    u32 i;
    bool have_slot = false;
    u32 last_slot = 0u;
    if (!users || !physics || !events || (count > 0u && !intents)) {
        return BREAK_RUNTIME_INVALID;
    }
    memset(events, 0, sizeof(*events));
    /* MSVC C4090: the array holds pointers to const, not const pointers */
    memset((void *)wanted, 0, sizeof(wanted));
    for (i = 0u; i < count; ++i) {
        const CoreAppLevelUserIntent *intent = &intents[i];
        bool present = (intent->flags & CORE_APP_LEVEL_USER_PRESENT) != 0u;
        if (intent->slot >= CORE_APP_LEVEL_USERS_MAX || (have_slot && intent->slot <= last_slot) ||
            (present && intent->session == 0u) || !level_user_accel_valid(intent->ax) ||
            !level_user_accel_valid(intent->ay) ||
            (intent->buttons & ~CORE_APP_LEVEL_USER_BUTTON_INTERACT) != 0u ||
            !level_user_view_valid(intent)) {
            events->rejected++;
            continue;
        }
        have_slot = true;
        last_slot = intent->slot;
        if (!present) continue;
        wanted[intent->slot] = intent;
    }
    for (i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        CoreAppLevelUserSlot *slot = &users->slots[i];
        if (!slot->live || (wanted[i] && wanted[i]->session == slot->session)) continue;
        events->leaves[events->leave_count++] = level_user_state(slot, i, 0u);
        memset(slot, 0, sizeof(*slot));
    }
    for (i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        CoreAppLevelUserSlot *slot = &users->slots[i];
        Vec3 spawn;
        if (slot->live || !wanted[i]) continue;
        spawn = users->spawn;
        spawn.e[0] += 0.9f * (f32)(i + 1u);
        slot->session = wanted[i]->session;
        slot->character = character_create(spawn, CORE_APP_USER_RADIUS, CORE_APP_USER_HEIGHT);
        slot->live = true;
        slot->steps = 0u;
        slot->last_ax = 0;
        slot->last_ay = 0;
        slot->last_buttons = 0u;
        events->joins[events->join_count++] =
            level_user_state(slot, i, CORE_APP_LEVEL_USER_LIVE);
    }
    for (i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        CoreAppLevelUserSlot *slot = &users->slots[i];
        BreakKernelMoveInput move_input;
        BreakKernelMoveOutput move_output;
        u32 flags = CORE_APP_LEVEL_USER_LIVE;
        if (!slot->live) continue;
        if ((wanted[i]->flags & CORE_APP_LEVEL_USER_HAS_INPUT) != 0u) {
            const u32 held = wanted[i]->buttons & CORE_APP_LEVEL_USER_BUTTON_INTERACT;
            if (held && !(slot->last_buttons & CORE_APP_LEVEL_USER_BUTTON_INTERACT)) {
                events->interact_slots[events->interact_count++] = i;
            }
            slot->last_ax = wanted[i]->ax;
            slot->last_ay = wanted[i]->ay;
            slot->last_buttons = wanted[i]->buttons;
        }
        events->applied[events->applied_count++] = *wanted[i];
        if (slot->seated) {
            slot->steps++;
            events->stepped_ax[events->state_count] = slot->last_ax;
            events->stepped_ay[events->state_count] = slot->last_ay;
            events->states[events->state_count++] = level_user_state(slot, i, flags);
            continue;
        }
        memset(&move_input, 0, sizeof(move_input));
        move_input.strafe = (f32)slot->last_ax / 8.0f;
        move_input.forward = (f32)slot->last_ay / 8.0f;
        move_input.camera_yaw = 0.0f;
        move_input.jump = false;
        if (break_kernel_move_wish(&move_input, &move_output) != BREAK_KERNEL_OK) {
            return BREAK_RUNTIME_FAILED;
        }
        character_update(&slot->character, physics, CORE_APP_FIXED_DT, move_output.wish,
                         move_output.jump);
        slot->steps++;
        if (slot->character.grounded) flags |= CORE_APP_LEVEL_USER_GROUNDED;
        events->stepped_ax[events->state_count] = slot->last_ax;
        events->stepped_ay[events->state_count] = slot->last_ay;
        events->states[events->state_count++] = level_user_state(slot, i, flags);
    }
    return BREAK_RUNTIME_OK;
}
