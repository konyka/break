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

Implemented by `b96c8aa7` and `de78776e`.

`CoreAppLevelUserActors` reconciles a component-free `RemoteUser` kernel class by slot and session;
it has no `lua_module`, so remote users do not enter the local User script tick. The projection
spawns/despawns through `break_kernel`, synchronizes `Position` after character/vehicle updates and
again after the post-physics driver placement, and clears actors before level close. The network
World schemas and Snowflake code are unchanged.

Remote trigger and sight callbacks use the existing Area tick and despawn paths. They are queued in
callback order and traced as `event=level_user_area` after `break_kernel_area_tick`. Remote events
do not set the local sight flag, queue local Flow posts, or start local area sound/haptics.

Verification:

- The direct lifecycle tests first failed to compile because the projection API did not exist.
  `test_core_app_runtime` now reports 154/154, including position, join/leave, session swap, and
  clear/rejoin coverage.
- The real replay initially produced zero `level_user_area` lines. Its final eight-line contract
  covers trigger enter/leave in both generations, sight enter, session-swap leave/enter, and sight
  re-entry after reload. Removing sight wiring makes this contract fail; restoring it passes.
- Normal focused replay/runtime/lifecycle: 4/4. Full normal CTest: 619 registered, 615 PASS, four
  existing conditional SKIP, zero FAIL. Clang ASan+UBSan+LSan focused: 3/3 with no diagnostic.
- Pinned Snowflake `c72c6285fac34bd0e0f5c5086a1eb0468156d53d`:
  `test_core_app_network_remote_level_user_move`, `test_core_app_network_world_level_users`, and
  `test_core_app_network_character_prediction` are 3/3 PASS.

Still open: generic remote-trigger Flow semantics, item pickup, chaser targeting, user-user
collision, rendering, saves, other physical platforms, and complete CryENGINE parity. Remote CI is
not claimed by this document.
