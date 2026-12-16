# Weapon Spread Recoil Reset Design

**Date:** 2026-12-16
**Status:** Approved for a bounded TDD slice under the continuing goal

## Current gap

`break_kernel_weapon_spread_update` already models the reference spread attack, recoil-decay subtraction, `CLAMP` order and fired-edge consumption. It does not model the end of `CSingle::UpdateRecoil`: when both `m_recoilparams.max.x` and `.y` are non-positive, `ResetRecoil()` restores `m_spread` to `m_spreadparams.min` (`Single.cpp:2691-2693,2742-2765`). Break currently has no recoil maximum inputs, so this observable branch cannot be selected.

The earlier candidate of supplying `BreakCombatSpreadState.angular_velocity` is not part of this slice. Cry reads `pe_status_dynamics.w` from the shooter's physical entity (`Single.cpp:2486-2499`). Break's `CharacterController` owns position and linear velocity, not physical orientation or angular velocity (`engine/src/physics/character.h:6-23`). The production core_app has no actor yaw/pitch; World components 19/20 are validated client-view values in the remote-input path (`core_app_remote.c:1364-1402`), not actor angular velocity. Differentiating those view values or treating mouse deltas as `pe_status_dynamics.w` would be incorrect. No such substitution is permitted.

## Approaches

### A. Optional recoil maxima, with the reset at the end of the existing update (selected)

Append two finite recoil maximum components and an explicit presence flag to `BreakKernelWeaponDesc`. Only a host that supplies the maxima selects the new reference branch; zero-initialized legacy descriptions retain their old behavior. This gives the kernel a real configuration input without inventing a player rotation or recoil-view subsystem.

### B. Treat every zero-initialized description as two non-positive recoil maxima

This would match the reference only if every caller had explicitly supplied that recoil configuration. Existing Break callers use zero initialization to mean that optional spread features are absent; this interpretation would silently pin their spread to minimum after each update. Rejected because it breaks established behavior.

### C. Supply view angular velocity to core_app spread first

Rejected for this slice because there is no authoritative actor angular-velocity state to supply. Adding a complete physical actor rotation model and consuming remote view orientation requires a separate design, not a callback populated from an unrelated quantity.

## Interface and behavior

Append these fields to `BreakKernelWeaponDesc`, preserving every existing field's position:

```c
f32 recoil_max_x;
f32 recoil_max_y;
bool has_recoil_max;
```

`has_recoil_max == false` is the compatibility mode: the two values are not read and the update is exactly the old attack/decay/minimum calculation. It does not assert that the host has supplied a Cry recoil configuration.

When the flag is true, both values must be finite; negative and zero values are valid because they select the reset branch. Definition rejection occurs before modifying the weapon table, as with the existing spread validation.

When the flag is true, a successful `break_kernel_weapon_spread_update` behaves as follows:

1. Preserve the existing calculation and `CLAMP` semantics. A positive `spread_attack` still requires positive `recoil_decay`; an invalid frame, arithmetic result, caller or entity leaves state unchanged under the existing rules.
2. After that calculation, if both `recoil_max_x <= 0.0f` and `recoil_max_y <= 0.0f`, set the stored spread to `spread_min`, regardless of attack, decay, or the previous inverted-clamp result.
3. If either component is greater than zero, do not reset. This slice adds no view recoil offset or direction behavior for that branch.
4. Clear the fired flag on the same successful updates as before, including reset updates. Equipping and firing are unchanged; a shot still uses the pre-update spread.

The recoil maxima are trusted host configuration, not client request fields. No Snowflake source, network message layout, Session callback, core_app binding, projectile geometry, random stream or production scenario needs to change. The reference SCAR has recoil maxima 30/0. The core_app descriptor deliberately remains zero-initialized with `has_recoil_max == false` in this slice, so its compatibility path leaves production spread unchanged; no positive-maximum runtime wiring or new production-loopback behavior is claimed.

## TDD and verification

1. Add `weapon_spread_nonpositive_recoil_max_resets_to_minimum` to `test_break_kernel_weapons.c`. Before the fields exist, require a compile-time RED. With only the fields declared, require the reset assertions to fail.
2. Cover `(0, 0)`, `(-1, 0)` and `(0, -1)`: fire, update for 0.1 seconds, and require minimum rather than the unreset 2.18. Repeat an idle update and require minimum. Include an inverted spread min/max case so the final reset cannot accidentally retain the intermediate clamp result.
3. Cover `(8, 0)` and `(0, 4)`: the existing 2.18 attack/decay result and subsequent 2.06 result remain unchanged. Cover explicit non-finite maxima, flag-false NaN/Inf being ignored, and invalid updates retaining the previous spread/fired state. Increase the direct kernel test count from 25 to 26.
4. Run the ordinary and ASan+UBSan `test_break_kernel_weapons`, followed by the existing kernel/Session/core_app combat spread regressions. Temporarily remove the final reset and require the new test to fail; restore it and rerun GREEN.
5. Update `items_weapons.md`, `cryengine_parity.md` and `Implementation_Status.md` with exact verified counts and remaining boundaries. The existing parity paragraph at `cryengine_parity.md:662` must stop describing this branch as unmodelled.
6. Run the complete build and CTest, final contracts, independent review, then push `master` only after all checks pass. No new CTest target or Snowflake CI selection entry is expected; the existing total remains 682 unless review uncovers a required change.

## Scope limits

This is the recoil-maximum-controlled spread reset only. It does not deliver recoil attack/decay state, camera-angle recoil, direction hints/randomness, dual wield, `m_recoilMultiplier`, AI-owner exceptions, on-demand fire-mode updates, actor physical angular velocity, zero-g input or dynamic CryENGINE comparison. Native Windows/macOS execution and cross-machine validation are not implied.
