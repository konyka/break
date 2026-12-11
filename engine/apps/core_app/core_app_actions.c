#include "core_app_actions.h"

#include <string.h>

#define CORE_APP_KEY_SPACE 32
#define CORE_APP_KEY_F5 275
#define CORE_APP_KEY_F9 279

static const char *const k_action_names[CORE_APP_ACTION_COUNT] = {
    "forward", "back", "left", "right", "jump",
    "interact", "fire", "save", "load"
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

static void describe_actions(BreakKernelActionDesc actions[CORE_APP_ACTION_COUNT],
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
        }
    }
}

BreakKernelError core_app_actions_bind(BreakKernelActionMap *map,
                                       const InputBindings *override) {
    BreakKernelBinding bindings[CORE_APP_ACTION_COUNT][BREAK_KERNEL_HARD_MAX_BINDINGS];
    BreakKernelActionDesc actions[CORE_APP_ACTION_COUNT];
    describe_actions(actions, bindings, override);
    return break_kernel_action_map_bind(map, actions, CORE_APP_ACTION_COUNT);
}

BreakKernelError core_app_actions_bind_kernel(BreakKernel *kernel,
                                              const InputBindings *override) {
    BreakKernelBinding bindings[CORE_APP_ACTION_COUNT][BREAK_KERNEL_HARD_MAX_BINDINGS];
    BreakKernelActionDesc actions[CORE_APP_ACTION_COUNT];
    describe_actions(actions, bindings, override);
    return break_kernel_bind_actions(kernel, actions, CORE_APP_ACTION_COUNT);
}
