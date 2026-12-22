# Remote level users and level areas

## Problem

The level's areas (`break_kernel_area_add` in `app_load_level`, `core_app.c`) are tested by
`break_kernel_area_tick` against the kernel's actors: every live actor slot's `Position`
component (`break_kernel_area.c:113-152`). The local user is a kernel actor; a remote level user is
not. It is a `CharacterController` in `CoreAppLevelUsers` (`core_app_simulation.h`), with no World
entity and no actor slot. So a remote user walking into the trigger area or the chaser's sight area
raises no event: no flow post, no area sound, and the chaser never sees it. The ledger row
"远端用户与区域、物品、chaser 的交互，用户间碰撞、渲染与存档" covers this.

In CryENGINE an area (`CArea`) reports enter/leave for every entity that its `CAreaManager` tracks,
and every actor, local or remote, is an entity; the server runs the area logic for all of them.

## Options

1. **Give each remote level user a kernel actor.** On join, create a World entity with a `Position`
   component and register it with `break_kernel` as an actor; update the component after each step;
   despawn on leave. Area enter/leave then comes from the existing tick, and the kernel's other
   actor features (inventory, health) become available to remote users later. Cost: entity and
   actor lifetime must follow the slot exactly (join, leave, session swap, level reload), the World
   schema the snapshot publishes must not change, and the actor cap must cover 1 + 8 users.
2. **Test remote users against the areas directly.** Add a kernel query
   `break_kernel_area_contains(kernel, area_id, point, expanded)` and keep a per-slot inside bit in
   `CoreAppLevelUsers`; `app_tick_level_users` emits enter/leave per slot. Smaller, but it duplicates
   the hysteresis logic and leaves remote users outside every other actor feature.

Recommended: option 1, because items and the chaser's perception (the other two parts of the open
row) need remote users to be actors as well.

## Scope of the first slice

- Remote level users become kernel actors with a `Position` component that follows the character.
- `app_area_event` accepts an enter from any remote user's entity and records the slot; the trace
  gains `event=level_user_area slot=N area=trigger|sight kind=enter|leave`.
- The flow post and the area sound keep their current meaning (the local user); what a remote
  user's trigger enter should do in the flow graph is a separate decision.

## Testing (TDD)

An offline level-user replay, like `test_core_app_level_users_vehicle`, walks slot 0 into the
trigger area (centred 3 m in front of the spawn) and out again, and requires the enter and leave
lines; RED first. Unit tests cover actor lifetime across join, leave, session swap and reload.

## Status

Design only; not implemented.
