#pragma once

#include "scenario.h"

#include <input/input_bindings.h>
#include <platform/input.h>
#include <kernel/break_kernel.h>

typedef enum CoreAppAction {
    CORE_APP_ACTION_FORWARD = 0,
    CORE_APP_ACTION_BACK,
    CORE_APP_ACTION_LEFT,
    CORE_APP_ACTION_RIGHT,
    CORE_APP_ACTION_JUMP,
    CORE_APP_ACTION_INTERACT,
    CORE_APP_ACTION_FIRE,
    CORE_APP_ACTION_SAVE,
    CORE_APP_ACTION_LOAD,
    CORE_APP_ACTION_ROTATE_YAW,
    CORE_APP_ACTION_ROTATE_PITCH,
    CORE_APP_ACTION_CROUCH,
    CORE_APP_ACTION_PRONE,
    CORE_APP_ACTION_COUNT
} CoreAppAction;

const char *core_app_actions_unknown_action(const InputBindings *bindings);
BreakKernelError core_app_actions_bind(
    BreakKernelActionMap *map, const InputBindings *override);
BreakKernelError core_app_actions_bind_kernel(
    BreakKernel *kernel, const InputBindings *override);
BreakRuntimeError core_app_actions_fire_pressed(
    const BreakKernelActionMap *map, const CoreAppScenarioEvent *event,
    const InputState *before, const InputState *after, bool *out_pressed);
BreakRuntimeError core_app_actions_fire_down(
    const BreakKernelActionMap *map, const InputState *state, bool *out_down);
/* The same test for the interact action. */
BreakRuntimeError core_app_actions_interact_pressed(
    const BreakKernelActionMap *map, const CoreAppScenarioEvent *event,
    const InputState *before, const InputState *after, bool *out_pressed);
