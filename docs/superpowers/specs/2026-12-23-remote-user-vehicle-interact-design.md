# Remote users enter and leave the level vehicle

## Problem

A remote user (`--level-users`) is a physics character in the server's level, driven by the
connection's BRPI inputs. Its input is `[0] ax, [4] ay, [8] az` (`CORE_APP_PREDICTION_INPUT_BYTES`
= 12, `core_app_network.h:191-199`). Only `ax` and `ay` are used:
`net_level_user_intents` (`core_app_net_transport.c:5414`) copies them into
`CoreAppLevelUserIntent`, and `core_app_level_users_apply` steps the character. The interact action
exists only for the local user: `app_tick_vehicle` (`core_app.c:1344`) enters the vehicle when the
user is within `CORE_APP_VEHICLE_REACH` (3 m) and leaves it on the next press. A remote user can
walk up to the vehicle but cannot enter it. The ledger lists this under "远端用户的交互、碰撞、渲染与存档".

In CryENGINE the interactor (`CInteractor`) of every actor, local or remote, sends the use request
to the server, which runs `CVehicle::OnUsed` → `EnterVehicle` for that actor. This slice gives a
remote user the same enter/leave path for the one level vehicle.

## Approach

`az` is validated (|az| ≤ 8) on the server and in the character prediction step, but nothing reads
it in level-user mode. This slice gives it a meaning there: bit 0 of `az` is "interact held".

1. **Client** (`core_app_remote_input_move`): writes `az = 1` while the interact action is held,
   else 0. The value is inside the existing ±8 check, so BRPI, its size and the prediction step are
   unchanged; an older server ignores it.
2. **Server intent**: `CoreAppLevelUserIntent` gains `u32 buttons` (bit 0 interact), filled from
   `az & 1` in `net_level_user_intents`; `az` values other than 0 and 1 are rejected there as
   `level_user_queue_dropped`-style invalid input (counted in a new `level_user_input_rejected`).
3. **Level**: `core_app_level_users_apply` keeps a per-slot `interact_was_down` and reports a press
   (held now, not held at the previous applied input) in `CoreAppLevelUserEvents.interact_pressed`.
   A slot without new input keeps its last buttons, as it keeps its last axes.
4. **Vehicle**: after `app_tick_level_users`, `core_app.c` handles each press in slot order with the
   local rules: if the vehicle is free and the slot's character is within 3 m (x/z), enter;
   if that slot is the driver, leave and place the character at the exit point. The vehicle gets an
   owner field: local user (as today) or level-user slot N. A press from another slot while the
   vehicle is occupied is refused. Trace lines:
   `event=level_user_vehicle_enter tick generation slot ok` and `event=level_user_vehicle_exit ...`.
   While a remote slot drives, its `ax/ay` become steer/throttle and its character is not stepped,
   as `app_tick_vehicle` does for the local user. A slot that leaves while driving frees the vehicle.
5. **Record/replay**: the level-user record line gains the buttons field at the end; the replay
   parser accepts old 7-field lines as buttons 0.

## Testing (TDD)

- Unit (`test_core_app_simulation` or the level-user test file): presses are edges; a slot without
  new input keeps buttons; leave clears the edge state.
- Server unit (`test_core_app_net_transport`): `az` 1 sets the interact bit, `az` 2 is rejected.
- End to end: an existing two-process level-user test (`test_core_app_network_remote_level_user_move`)
  gets a sibling scenario that walks the remote user to the vehicle (the slot-0 user joins at
  x≈0.9, z=0 and moves about 0.085 m per tick under ax=8; the vehicle chassis sits at x=-4, z=2, so
  holding A for about 40 ticks brings it within the 3 m reach), presses interact, and requires
  `event=level_user_vehicle_enter ... ok=1` in the server trace and, after a second press,
  `level_user_vehicle_exit ... ok=1`. RED first: the server never writes these lines.

## Assumptions

- Auto mode: no user questions; choices above are mine.
- One vehicle per level, as today.
- Remote drivers are not predicted on the client in this slice; the client keeps predicting its
  character, which the server snapshot then corrects.

## As delivered (2026-12-23)

- `az` values other than 0 and 1 make `net_prediction_apply` return false, so the input is refused
  the way an out-of-range axis already was; no new counter was added.
- A seated slot keeps its input and is listed in `states`, but its character does not step
  (`CoreAppLevelUserSlot.seated`); each physics tick places it on the chassis. The local user's
  press while a remote slot drives writes `event=vehicle_enter ... ok=0`. The level checkpoint flag
  `VEHICLE_OCCUPIED` only records a local driver, because level users are not part of that state.
- The level-user record line gains an eighth field (buttons); the parsers accept seven or eight
  fields.
- The end-to-end test is an offline replay (`test_core_app_level_users_vehicle`) of a recorded
  level-user log instead of a two-process run: the production client produces one movement input per
  received World snapshot, which arrive tens to hundreds of ticks apart, so a two-process run cannot
  place a press on a chosen tick. The log is the server's own record format, so the replay drives the
  same `app_tick_level_users` path the network does. The client and transport halves are covered by
  `move_input_sends_the_held_interact_button` and
  `level_users_third_axis_carries_the_interact_button`.
