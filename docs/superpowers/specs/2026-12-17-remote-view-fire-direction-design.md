# Remote View Fire Direction Design

**Date:** 2026-12-17
**Status:** Approved for a bounded TDD slice under the continuing goal

## Current gap

`CoreAppRemoteInput` already integrates `rotate_yaw` and `rotate_pitch` into local view angles, uses yaw for movement, and can publish the view to the server World. However, `build_request` ignores those angles for combat. It always computes `direction = normalize(chaser - user_eye)` and `max_distance = distance_to_chaser + 1`, so every shot automatically locks onto the snapshot Chaser.

This is not the reference firing path. `CSingle::GetProbableHit` starts from the actor's aiming/view direction and uses `WEAPON_HIT_RANGE` (2000); `NetGetFiringDir` then points from the authoritative firing position to the claimed hit. Break must use its existing local view state for the client claim, not silently substitute an aimbot. Server-authoritative origin, spread, hit, ammo, damage and death remain unchanged.

## Approaches

### A. Use the integrated view for every request, without a fallback (selected)

Compute the BRCF direction from the local yaw/pitch and use the reference 2000 m probable-hit range. Keep the existing User/Chaser snapshot checks only for presentation identity and position validity. Update production scenarios to provide a real 45-degree view input before firing. This removes the incorrect automatic target lock instead of hiding it behind a compatibility mode.

### B. Retain auto-aim until the first mouse event

This preserves old tests without teaching them to aim, but leaves an unreferenced, target-locking default in production and makes behavior depend on whether a mouse event happened. Rejected because it perpetuates the exact gap under a compatibility label.

### C. Add a second aim-assist feature

The reference has optional aim-assist paths, but Break has not configured or validated one. Adding aim assist would expand scope and cannot justify applying it to every request. Rejected.

## Request contract

With Break Y-up, yaw zero pointing +Z, positive yaw turning toward +X, and positive pitch looking up:

```c
direction.x = sin(yaw) * cos(pitch);
direction.y = sin(pitch);
direction.z = cos(yaw) * cos(pitch);
```

The existing `rotate_yaw = -mouse_dx` and pitch integration/clamp remain unchanged. The resulting vector is unit length within floating-point tolerance and must be finite. `out->max_distance` is `2000.0f`, corresponding to `WEAPON_HIT_RANGE`. The existing sequence, level, view tick, origin and prediction handle are preserved. The server still replaces the client origin with its own eye and computes direction to the claimed hit, so there is no client-side damage authority.

The snapshot continues to require exactly one User and one Chaser with the established ids, generations, flags and finite positions. Chaser position is not used as an automatic firing direction. This remains a fixed two-actor production topology, not a general entity targeting system or an implementation of optional Cry aim assist.

## Production scenarios

`core_app_remote_fire_production.scenario` gains a tick-1 `mouse-move -5.2412289849679565 0`, whose yaw increment is exactly `5.2412289849679565 * 0.00333 * 45 = pi/4`. Fire moves from tick 120 to tick 30 so the initial Chaser remains near the +45-degree line. The vehicle case fires at tick 60, after the existing tick-40 seat entry, and its CTest seat-at-fire check moves from tick 120 to tick 60.

The jump server starts holding space at tick 3 instead of tick 112; the crouch server holds crouch from tick 1 instead of tick 100. Their existing forward input and 1500-tick end remain. These changes preserve the tested airborne/crouch state at the new shot time instead of weakening the assertions.

The spread checker additionally requires the traced BRCF direction to match 45 degrees within `1e-5` per component and `max_distance == 2000`. The old target-lock implementation must fail this check even if it still happens to hit. The same scenarios are used by the ordinary fire, spread, jump, crouch and vehicle loopbacks.

## TDD and verification

1. Add `view_rotation_drives_fire_direction` to `test_core_app_remote_input.c`: one tick of `mouse-move 1 1` yields yaw = `-0.14985` and pitch = `+0.14985`; after the fire edge, require the three components above and range 2000. The current auto-aim result must fail. Change the existing default-view range assertion from 5 to 2000. Direct tests increase from 25 to 26.
2. Add the explicit 45-degree direction/range checks to `test_core_app_remote_fire_spread.py`, then run the real spread loopback before changing production code and record its RED result.
3. Implement the direction formula and fixed range in `build_request`, update only the scenarios and vehicle fire-tick assertion described above, and run the direct and all real remote-input fire/peer tests.
4. Temporarily restore `normalize(chaser - user_eye)` in the production function; the new direct test and production direction checker must both fail. Restore view direction and rerun GREEN.
5. Run normal and Snowflake+ASan+UBSan focused tests, full CTest, final contracts and independent review before pushing `master`. No new CTest target or Snowflake selection count change is expected; the total remains 682.

## Scope limits

This slice does not deliver a rendered first-person camera, entity-body angular velocity, recoil camera offsets, general aim assist, multiple actors, dynamic Cry comparison, cross-machine acceptance or native Windows/macOS execution. It changes client claim geometry, not the BRCF wire layout, Snowflake code, server-origin rule, combat authority or hit/damage/death protocols.
