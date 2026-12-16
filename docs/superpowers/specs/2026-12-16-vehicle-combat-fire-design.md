# Vehicle Occupant Combat Fire Design

**Date:** 2026-12-16
**Status:** Approved for a bounded TDD slice

## Problem and evidence

The authoritative hit, health, death and uniform-point-projectile paths already exist. `docs/design/items_weapons.md` still records that a real two-process occupant-fire run has not been exercised.

A throwaway run using the existing production server/client launcher and this server input sequence reproduces a real defect without changing source:

```text
3 key a 1; 33 key a 0; 40 key e 1; 42 key e 0
```

The server accepts `vehicle_enter tick=40 ok=1`, accepts one fire request and emits a projectile. The projectile retires as `projectile_blocked=1`, with no damage. Its server-authoritative origin is `(-4,1.07547498,2)`, inside the chassis box centered near `(-4,0.825474977,2)`. `core_app_combat_scene_raycast` ignores only the shooter proxy, so the chassis becomes the nearest world occluder.

This is not a request to invent vehicle weapons, a general muzzle locator or a new network protocol. It is a narrow self-occlusion bug in the existing occupant-fire path.

## Approaches

### A. Ignore only the occupant's linked vehicle (selected)

Carry the chassis handle through the existing combat binding. When the User is seated and the handle resolves, current raycasts ignore both the shooter proxy and that chassis; historical world-occluder records exclude the same handle. Other bodies keep their normal blocking behavior. When the User is not seated, the chassis blocks normally again.

This is the smallest change that fixes the observed cause without weakening world collision globally.

### B. Move the firing origin outside the chassis

Advancing the origin along the shot direction can move it through a wall and still does not model Cry's `weaponPosition` or animated weapon helper. It changes geometry rather than fixing the incorrect occluder classification, so it is rejected for this slice.

### C. Accept BLOCKED as the expected occupant behavior

This preserves the defect and does not close the documented occupant-fire gap. It is rejected.

## Binding and scene contract

Append `PhysicsBodyHandle vehicle_body` to `CoreAppCombatBinding`. Existing zero-initialized/designated initializers keep `user_in_vehicle=false`, so they do not ignore any additional body. Production passes `level->vehicle.chassis` alongside `level->vehicle.occupied`.

`CoreAppCombatScene` stores the linked handle only when `user_in_vehicle` is true and the handle is valid and resolves in the bound physics world. Otherwise it stores `PHYSICS_BODY_HANDLE_INVALID`. Same-level rebind updates this state together with the existing User position/in-air/vehicle fields; level replacement destroys the old scene as before. An occupied flag with an unavailable handle does not disable arbitrary occlusion and is not a new rejection path in this slice.

Add a pair-ignore physics query:

```c
bool physics_raycast_filtered_ignore_pair(
    const PhysicsWorld *pw, Vec3 origin, Vec3 dir, f32 max_dist, u32 mask,
    PhysicsBodyHandle first_ignore, PhysicsBodyHandle second_ignore,
    PhysicsBodyHandle *out_body, f32 *out_t);
```

The existing `physics_raycast_filtered_ignore` becomes a wrapper with an invalid second handle. Handle comparison includes both index and generation, so a recycled slot is not ignored accidentally.

The combat scene uses the pair query for current-tick hits. Its occluder recorder omits the linked chassis while occupied, so current and rewound queries apply the same rule. The shooter proxy, other Actor proxies, walls, ground and unrelated vehicles are unchanged.

## Required behavior

1. A projectile fired by a seated User from inside the linked chassis can reach and damage the existing Chaser.
2. A different wall between that User and Chaser still blocks the projectile without damage.
3. After the binding changes to not seated, the same chassis blocks again.
4. Existing on-foot requests, event ordering, ammo, health/death transactions, BRPJ/BRCE formats and Snowflake code remain unchanged.
5. No arbitrary vehicle is ignored, no physics collision layer/mask is changed, and no client-supplied handle is trusted; the handle comes only from the server level binding.

## Tests

### Component RED

Add `runtime_projectile_from_seated_user_ignores_only_linked_vehicle` to `test_core_app_combat.c`:

- Create a chassis enclosing the User's server eye position and set `user_in_vehicle=true` plus `vehicle_body`.
- Fire once and require health 93, one impact and zero blocked completions.
- Add a separate wall, fire again and require one blocked completion with no additional damage.
- Rebind as not seated, fire again and require the chassis to block, again with no additional damage.

The new binding field makes the first version fail to compile before implementation. The test exercises real kernel/session/physics code rather than a mock.

### Real two-process acceptance

Register `test_core_app_network_remote_input_fire_vehicle` with a new server scenario that enters at tick 40 and the unchanged production client fire scenario at tick 120. Use the existing TLS/AUTH-v2 production server and production client. Require:

- `vehicle_enter tick=40 generation=1 ok=1` and an occupied vehicle at tick 120;
- client SHOT → DAMAGE health 93 → RETIRE in the established order;
- server `projectiles_launched=1 projectile_impacts=1 projectile_blocked=0`;
- the existing accepted/event, BRCE/BRPJ, Aspect and connection counts, with no protocol errors.

The exploratory source version already demonstrates the expected RED: accepted fire and SPAWN but BLOCKED, zero damage and no matching client stats.

Run focused normal and ASan+UBSan tests, the real loopback in both modes where supported, the full CTest suite and final repository contracts. Request independent review before pushing `master`. Do not claim macOS/Windows devices, cross-machine deployment or full-process Lua/core_app TSan without running them.

## Scope limits

This slice fixes only self-occlusion by the currently linked chassis in the fixed User/Chaser production topology. It does not implement Cry's weapon helper, vehicle-mounted weapons, general linked-entity hierarchy, multiple occupants, client-authoritative damage, new projectile types or dynamic CryENGINE comparison. No wire format, public network message ID, Snowflake source or third-party dependency changes are allowed.
