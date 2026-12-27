#include "core_app_actions.h"

#include <string.h>

#define CORE_APP_KEY_SPACE 32
#define CORE_APP_KEY_F5 275
#define CORE_APP_KEY_F9 279

static const char *const k_action_names[CORE_APP_ACTION_COUNT] = {
    "forward", "back", "left", "right", "jump",
    "interact", "fire", "save", "load", "rotate_yaw", "rotate_pitch", "crouch", "prone"
};

const char *core_app_actions_unknown_action(const InputBindings *bindings) {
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

static BreakKernelError describe_actions(BreakKernelActionDesc actions[CORE_APP_ACTION_COUNT],
                                         BreakKernelBinding bindings[CORE_APP_ACTION_COUNT]
                                                                    [BREAK_KERNEL_HARD_MAX_BINDINGS],
                                         const InputBindings *override) {
    u32 counts[CORE_APP_ACTION_COUNT];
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
    /* the reference rotateyaw: mouse x, m_deltaRotation.z -= value */
    bindings[CORE_APP_ACTION_ROTATE_YAW][0] = key_binding(0, -1.0f);
    bindings[CORE_APP_ACTION_ROTATE_YAW][0].source = BREAK_KERNEL_BIND_MOUSE_AXIS;
    counts[CORE_APP_ACTION_ROTATE_YAW] = 1u;
    /* the reference rotatepitch: mouse y, m_deltaRotation.x -= value */
    bindings[CORE_APP_ACTION_ROTATE_PITCH][0] = key_binding(1, -1.0f);
    bindings[CORE_APP_ACTION_ROTATE_PITCH][0].source = BREAK_KERNEL_BIND_MOUSE_AXIS;
    counts[CORE_APP_ACTION_ROTATE_PITCH] = 1u;
    bindings[CORE_APP_ACTION_CROUCH][0] = key_binding('c', 1.0f);
    counts[CORE_APP_ACTION_CROUCH] = 1u;
    bindings[CORE_APP_ACTION_PRONE][0] = key_binding('z', 1.0f);
    counts[CORE_APP_ACTION_PRONE] = 1u;
    for (i = 0u; i < CORE_APP_ACTION_COUNT; ++i) {
        actions[i].name = k_action_names[i];
        actions[i].bindings = bindings[i];
        actions[i].binding_count = counts[i];
    }
    if (override) {
        for (u32 o = 0u; o < override->action_count; o++) {
            const InputAction *replacement = &override->actions[o];
            for (i = 0u; i < CORE_APP_ACTION_COUNT; ++i) {
                if (strcmp(actions[i].name, replacement->name) != 0) continue;
                actions[i].bindings = &replacement->bindings[0].binding;
                actions[i].binding_count = replacement->binding_count;
                break;
            }
            if (i == CORE_APP_ACTION_COUNT) return BREAK_KERNEL_REJECTED;
        }
    }
    return BREAK_KERNEL_OK;
}

BreakKernelError core_app_actions_bind(BreakKernelActionMap *map,
                                       const InputBindings *override) {
    BreakKernelBinding bindings[CORE_APP_ACTION_COUNT][BREAK_KERNEL_HARD_MAX_BINDINGS];
    BreakKernelActionDesc actions[CORE_APP_ACTION_COUNT];
    BreakKernelError result = describe_actions(actions, bindings, override);
    if (result != BREAK_KERNEL_OK) return result;
    return break_kernel_action_map_bind(map, actions, CORE_APP_ACTION_COUNT);
}

BreakKernelError core_app_actions_bind_kernel(BreakKernel *kernel,
                                              const InputBindings *override) {
    BreakKernelBinding bindings[CORE_APP_ACTION_COUNT][BREAK_KERNEL_HARD_MAX_BINDINGS];
    BreakKernelActionDesc actions[CORE_APP_ACTION_COUNT];
    BreakKernelError result = describe_actions(actions, bindings, override);
    if (result != BREAK_KERNEL_OK) return result;
    return break_kernel_bind_actions(kernel, actions, CORE_APP_ACTION_COUNT);
}

BreakRuntimeError core_app_actions_fire_pressed(
    const BreakKernelActionMap *map, const CoreAppScenarioEvent *event,
    const InputState *before, const InputState *after, bool *out_pressed) {
    BreakKernelBindSource source;
    i32 pad = 0;
    BreakKernelError result;
    if (out_pressed) *out_pressed = false;
    if (!map || !event || !before || !after || !out_pressed) return BREAK_RUNTIME_INVALID;
    switch (event->kind) {
    case CORE_APP_SCENARIO_KEY:
        if (event->key_source == CORE_APP_SCENARIO_KEYBOARD) {
            source = BREAK_KERNEL_BIND_KEY;
        } else if (event->key_source == CORE_APP_SCENARIO_MOUSE_BUTTON) {
            source = BREAK_KERNEL_BIND_MOUSE_BUTTON;
        } else {
            return BREAK_RUNTIME_INVALID;
        }
        break;
    case CORE_APP_SCENARIO_PAD_BUTTON:
        if (event->pad > (u32)INT32_MAX) return BREAK_RUNTIME_INVALID;
        source = BREAK_KERNEL_BIND_PAD_BUTTON;
        pad = (i32)event->pad;
        break;
    default:
        return BREAK_RUNTIME_OK;
    }
    result = break_kernel_action_map_event_pressed(map, CORE_APP_ACTION_FIRE,
                                                   source, event->key_code, pad,
                                                   before, after, out_pressed);
    return result == BREAK_KERNEL_OK ? BREAK_RUNTIME_OK : BREAK_RUNTIME_INVALID;
}

BreakRuntimeError core_app_actions_fire_down(
    const BreakKernelActionMap *map, const InputState *state, bool *out_down) {
    BreakKernelActionValue values[CORE_APP_ACTION_COUNT];
    if (out_down) *out_down = false;
    if (!map || !state || !out_down) return BREAK_RUNTIME_INVALID;
    if (break_kernel_action_map_eval(map, state, values, CORE_APP_ACTION_COUNT) !=
        BREAK_KERNEL_OK) {
        return BREAK_RUNTIME_INVALID;
    }
    *out_down = values[CORE_APP_ACTION_FIRE].down;
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_actions_interact_pressed(
    const BreakKernelActionMap *map, const CoreAppScenarioEvent *event,
    const InputState *before, const InputState *after, bool *out_pressed) {
    BreakKernelBindSource source;
    i32 pad = 0;
    BreakKernelError result;
    if (out_pressed) *out_pressed = false;
    if (!map || !event || !before || !after || !out_pressed) return BREAK_RUNTIME_INVALID;
    switch (event->kind) {
    case CORE_APP_SCENARIO_KEY:
        if (event->key_source == CORE_APP_SCENARIO_KEYBOARD) {
            source = BREAK_KERNEL_BIND_KEY;
        } else if (event->key_source == CORE_APP_SCENARIO_MOUSE_BUTTON) {
            source = BREAK_KERNEL_BIND_MOUSE_BUTTON;
        } else {
            return BREAK_RUNTIME_INVALID;
        }
        break;
    case CORE_APP_SCENARIO_PAD_BUTTON:
        if (event->pad > (u32)INT32_MAX) return BREAK_RUNTIME_INVALID;
        source = BREAK_KERNEL_BIND_PAD_BUTTON;
        pad = (i32)event->pad;
        break;
    default:
        return BREAK_RUNTIME_OK;
    }
    result = break_kernel_action_map_event_pressed(map, CORE_APP_ACTION_INTERACT,
                                                   source, event->key_code, pad,
                                                   before, after, out_pressed);
    return result == BREAK_KERNEL_OK ? BREAK_RUNTIME_OK : BREAK_RUNTIME_INVALID;
}
