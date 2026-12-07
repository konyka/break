#include "core_app_simulation.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define CORE_APP_KEY_SPACE 32
#define CORE_APP_KEY_F5 275
#define CORE_APP_KEY_F9 279
#define CORE_APP_USER_RADIUS 0.4f
#define CORE_APP_USER_HEIGHT 2.0f

struct CoreAppSimulation {
    CoreAppSimulationDesc desc;
    CharacterController character;
    u64 tick_count;
};

static BreakKernelBinding key_binding(i32 code, f32 scale) {
    BreakKernelBinding binding;
    memset(&binding, 0, sizeof(binding));
    binding.source = BREAK_KERNEL_BIND_KEY;
    binding.code = code;
    binding.scale = scale;
    return binding;
}

static BreakKernelBinding pad_binding(BreakKernelBindSource source, i32 code, f32 scale) {
    BreakKernelBinding binding;
    memset(&binding, 0, sizeof(binding));
    binding.source = source;
    binding.code = code;
    binding.pad = 0;
    binding.scale = scale;
    return binding;
}

static const char *const k_action_names[CORE_APP_ACTION_COUNT] = {
    "forward", "back", "left", "right", "jump",
    "interact", "fire", "save", "load"
};

const char *core_app_simulation_unknown_action(const InputBindings *bindings) {
    if (!bindings) return NULL;
    for (u32 o = 0u; o < bindings->action_count; o++) {
        bool known = false;
        for (u32 i = 0u; i < CORE_APP_ACTION_COUNT; ++i) {
            if (strcmp(k_action_names[i], bindings->actions[o].name) == 0) known = true;
        }
        if (!known) return bindings->actions[o].name;
    }
    return NULL;
}

static BreakKernelError bind_actions(BreakKernel *actor_runtime,
                                    const InputBindings *override) {
    BreakKernelBinding bindings[CORE_APP_ACTION_COUNT][2];
    u32 counts[CORE_APP_ACTION_COUNT];
    BreakKernelActionDesc actions[CORE_APP_ACTION_COUNT];
    u32 i;
    bindings[CORE_APP_ACTION_FORWARD][0] = key_binding('w', 1.0f);
    bindings[CORE_APP_ACTION_FORWARD][1] =
        pad_binding(BREAK_KERNEL_BIND_PAD_AXIS, PAD_AXIS_LEFT_Y, -1.0f);
    counts[CORE_APP_ACTION_FORWARD] = 2u;
    bindings[CORE_APP_ACTION_BACK][0] = key_binding('s', 1.0f);
    counts[CORE_APP_ACTION_BACK] = 1u;
    bindings[CORE_APP_ACTION_LEFT][0] = key_binding('a', 1.0f);
    counts[CORE_APP_ACTION_LEFT] = 1u;
    bindings[CORE_APP_ACTION_RIGHT][0] = key_binding('d', 1.0f);
    bindings[CORE_APP_ACTION_RIGHT][1] =
        pad_binding(BREAK_KERNEL_BIND_PAD_AXIS, PAD_AXIS_LEFT_X, 1.0f);
    counts[CORE_APP_ACTION_RIGHT] = 2u;
    bindings[CORE_APP_ACTION_JUMP][0] = key_binding(CORE_APP_KEY_SPACE, 1.0f);
    bindings[CORE_APP_ACTION_JUMP][1] =
        pad_binding(BREAK_KERNEL_BIND_PAD_BUTTON, PAD_BTN_SOUTH, 1.0f);
    counts[CORE_APP_ACTION_JUMP] = 2u;
    bindings[CORE_APP_ACTION_INTERACT][0] = key_binding('e', 1.0f);
    bindings[CORE_APP_ACTION_INTERACT][1] =
        pad_binding(BREAK_KERNEL_BIND_PAD_BUTTON, PAD_BTN_WEST, 1.0f);
    counts[CORE_APP_ACTION_INTERACT] = 2u;
    bindings[CORE_APP_ACTION_FIRE][0] = key_binding(INPUT_MOUSE_LEFT, 1.0f);
    bindings[CORE_APP_ACTION_FIRE][0].source = BREAK_KERNEL_BIND_MOUSE_BUTTON;
    bindings[CORE_APP_ACTION_FIRE][1] =
        pad_binding(BREAK_KERNEL_BIND_PAD_BUTTON, PAD_BTN_RB, 1.0f);
    counts[CORE_APP_ACTION_FIRE] = 2u;
    bindings[CORE_APP_ACTION_SAVE][0] = key_binding(CORE_APP_KEY_F5, 1.0f);
    counts[CORE_APP_ACTION_SAVE] = 1u;
    bindings[CORE_APP_ACTION_LOAD][0] = key_binding(CORE_APP_KEY_F9, 1.0f);
    counts[CORE_APP_ACTION_LOAD] = 1u;
    for (i = 0u; i < CORE_APP_ACTION_COUNT; ++i) {
        actions[i].name = k_action_names[i];
        actions[i].bindings = bindings[i];
        actions[i].binding_count = counts[i];
    }
    /* A loaded asset overrides the actions it names; an action it omits keeps
     * the built-in default, so the index-addressed CORE_APP_ACTION_* lookup in
     * core_app_simulation_intent never sees an unbound slot. */
    if (override) {
        for (u32 o = 0u; o < override->action_count; o++) {
            const InputAction *replacement = &override->actions[o];
            for (i = 0u; i < CORE_APP_ACTION_COUNT; ++i) {
                if (strcmp(actions[i].name, replacement->name) != 0) continue;
                actions[i].bindings = &replacement->bindings[0].binding;
                actions[i].binding_count = replacement->binding_count;
                break;
            }
        }
    }
    return break_kernel_bind_actions(actor_runtime, actions, CORE_APP_ACTION_COUNT);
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
    if (bind_actions(desc->actor_runtime, desc->bindings) != BREAK_KERNEL_OK) return NULL;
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
    *component = position;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_simulation_user_velocity(
    const CoreAppSimulation *simulation, Vec3 *out) {
    if (!simulation || !out) return BREAK_RUNTIME_INVALID;
    *out = simulation->character.velocity;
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
            !level_user_accel_valid(intent->ay)) {
            events->rejected++;
            continue;
        }
        have_slot = true;
        last_slot = intent->slot;
        if (!present) continue;
        wanted[intent->slot] = intent;
        events->applied[events->applied_count++] = *intent;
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
        events->joins[events->join_count++] =
            level_user_state(slot, i, CORE_APP_LEVEL_USER_LIVE);
    }
    for (i = 0u; i < CORE_APP_LEVEL_USERS_MAX; ++i) {
        CoreAppLevelUserSlot *slot = &users->slots[i];
        BreakKernelMoveInput move_input;
        BreakKernelMoveOutput move_output;
        u32 flags = CORE_APP_LEVEL_USER_LIVE;
        if (!slot->live) continue;
        memset(&move_input, 0, sizeof(move_input));
        move_input.strafe = (f32)wanted[i]->ax / 8.0f;
        move_input.forward = (f32)wanted[i]->ay / 8.0f;
        move_input.camera_yaw = 0.0f;
        move_input.jump = false;
        if (break_kernel_move_wish(&move_input, &move_output) != BREAK_KERNEL_OK) {
            return BREAK_RUNTIME_FAILED;
        }
        character_update(&slot->character, physics, CORE_APP_FIXED_DT, move_output.wish,
                         move_output.jump);
        if (slot->character.grounded) flags |= CORE_APP_LEVEL_USER_GROUNDED;
        events->states[events->state_count++] = level_user_state(slot, i, flags);
    }
    return BREAK_RUNTIME_OK;
}
