# Vehicle Angular Velocity Spread Design

**Date:** 2026-12-17
**Status:** Approved for a bounded TDD slice under the continuing CryENGINE parity goal

## Current gap

`CSingle::GetSpread` includes clamped angular speed from `pe_status_dynamics.w`. `BreakKernelSpreadInput` and `break_kernel_weapon_spread_full` already implement that formula, but `runtime_user_spread_state` always supplies a zero vector, even when a linked vehicle's `RigidBody` already contains a real `angular_velocity`. The existing runtime comment incorrectly treats all physical angular velocity as unavailable.

The missing behavior is narrow: expose the actual linked chassis vector to the existing spread callback. Independent character-body yaw is still unavailable and must not be invented from view input.

## Approaches

### A. Read the linked RigidBody's angular velocity (selected)

When the current combat binding marks the User seated and `scene->shooter_vehicle` resolves, copy that body's actual `angular_velocity` into `BreakCombatSpreadState`. Non-seated and unresolved handles remain zero. Non-finite components return `BREAK_KERNEL_INVALID`.

### B. Derive angular speed from orientation deltas

This would duplicate an already stored physical quantity and add normalization, discontinuity and frame-step issues. Rejected.

### C. Add a client-provided angular velocity field

This would create a new trust and protocol boundary without any need. The server already owns the physical body. Rejected.

## Contract

- `runtime_user_spread_state` continues to validate the bound User and returns the current stance and seat flag.
- Only a valid, currently linked `scene->shooter_vehicle` contributes its `RigidBody.angular_velocity`. No view yaw, mouse delta or quaternion difference is consulted.
- When there is no linked valid body, all three components are zero. If the selected body has any non-finite component, the callback returns `BREAK_KERNEL_INVALID` instead of allowing NaN into spread calculation.
- The existing `break_kernel_weapon_spread_full` computes `(base + clamp(|w| * rotation_m, 0, 3)) * stanceScale`. No changes to speed, air, stance, zero-g, recoil scheduling, protocols or Snowflake.
- The direct runtime test sets a physical chassis vector, verifies all components and independently evaluates the spread. Rebinding without a seat must restore zero angular velocity even if the chassis continues to rotate.

This closes only the linked-chassis angular-velocity input. It does not claim an independent character-body orientation model, general vehicle occupant dynamics or complete Cry parity.

## TDD and verification

1. Add `runtime_spread_state_uses_linked_vehicle_angular_velocity`: current zero-vector behavior must fail before implementation. Include vector magnitude and the 0.35 rotation coefficient in the independently computed expectation.
2. Implement the narrow callback read and stale comment update. Require core_app combat **34/34** and existing kernel, Session and remote-input/revive regressions.
3. Run the same checks under Snowflake+ASan+UBSan, then full ordinary CTest and final contracts. The full total remains **684**; only the direct combat test count changes.
4. Request independent review of physical provenance, handle lifetime, invalid values, coordinate/magnitude semantics and scope. Fix Critical/Important findings through failing tests before pushing `master`.
5. Update `items_weapons.md`, `cryengine_parity.md`, `core_app_integration.md`, `online_session_network.md` and `Implementation_Status.md`.

## Scope limits

No automatic fire, occupant yaw, general angular dynamics, new wire field or client authority is added. Existing vehicle self-occlusion and firing behavior must remain unchanged. No dynamic Cry comparison, cross-machine or native Windows/macOS acceptance is claimed.
