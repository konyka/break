# Stance Spread Input Design

**Date:** 2026-12-16
**Status:** Approved for a bounded TDD slice

## Current gap

`break_kernel_weapon_spread_full` already implements the reference `CSingle::GetSpread` stance factors: crouch `0.85`, prone `0.75`, with the existing in-air, vehicle and zero-g precedence. `CoreAppCombatBinding` carries only a vehicle flag, and `runtime_user_spread_state` always returns `BREAK_KERNEL_STANCE_STAND`, so production can never exercise the crouch/prone branches.

The missing piece is only trustworthy stance input to the existing spread formula. Character stance, capsule resizing, locomotion, animation, movement-speed changes and a general stance state machine are outside this slice and must not be claimed as delivered.

## Approaches

### A. Compute stance from the existing ActionMap each tick (selected)

Add `crouch` and `prone` actions and evaluate them in `core_app_simulation_intent`. If prone is held use `BREAK_KERNEL_STANCE_PRONE`; otherwise if crouch is held use `BREAK_KERNEL_STANCE_CROUCH`; otherwise stand. Pass that value through the existing combat binding to `runtime_user_spread_state`.

This is small, preserves the current fixed-step data flow, and requires no wire or simulation physics change.

### B. Add a persistent stance subsystem

A full stance state machine would own transitions, capsule geometry, movement and animation. It is a separate, much larger project and is not required to prove the spread input. It is excluded.

### C. Set stance only in tests

Directly forcing the callback would prove arithmetic but not production wiring. A real production scenario is required in addition to component tests.

## Action and binding contract

Append `CORE_APP_ACTION_CROUCH` and `CORE_APP_ACTION_PRONE` after the existing actions, keeping all existing enum values. Their names are `crouch` and `prone`, with local defaults `c` and `z`. Existing bindings and all default state are unchanged. The shipped text includes both new bindings; partial override files leave those defaults intact, while either action can be rebound by name.

`CoreAppMoveIntent` gains a `BreakKernelStance stance`. `core_app_simulation_intent` computes it from held actions with prone taking precedence over crouch. `CoreAppCombatBinding` gains `user_stance` after `vehicle_body`; production sets it from the same intent used by the current tick. Same-level combat rebind updates it with the other User fields. Zero-initialized bindings retain stand.

`runtime_user_spread_state` returns the stored stance. Existing kernel precedence remains untouched: in-air suppresses crouch/prone multipliers, a linked vehicle cancels in-air, and zero-g follows the existing full-spread rule.

## Required behavior

1. Default input remains standing, so existing traces, shots and spread values are unchanged.
2. Held crouch produces `BREAK_KERNEL_STANCE_CROUCH`; held prone produces `BREAK_KERNEL_STANCE_PRONE`; both held produces prone.
3. The full spread uses crouch `0.85` and prone `0.75` only when the existing kernel rules allow those branches.
4. A production server/client run with crouch held before fire computes the seeded spread with the `0.85` factor, while preserving server-authoritative origin, hit, health, event order and BRPJ/BRCE formats.
5. Snowflake and all network message layouts remain unchanged.

## TDD and verification

### Action tests

Extend `test_core_app_actions` with held `c`/`z` assertions and a named prone rebind. Update the shipped-text and platform-code expectations to include both actions and the new action count 13. Existing indices and assertions remain meaningful.

### Combat component tests

Add a runtime test that binds each stance in turn and checks both `core_app_combat_user_spread_state` and `break_kernel_weapon_spread_full`: crouch multiplier `0.85`, prone multiplier `0.75`, then stand `1.0`. The new binding field produces a compile-time RED before implementation. Rebinding must update the value rather than retaining the first stance.

### Production loopback

Register `test_core_app_network_remote_input_fire_crouch`, reusing the existing production server/client spread scenario and seed. The server holds `w` from tick 1 and `c` from tick 100; the production client fires at tick 120. Extend the existing independent spread checker with `--crouch`, requiring the `0.85` multiplier. The source version is RED because the callback always reports stand.

Update the Snowflake selection and semantic contract from 59 to 60. Run normal and Snowflake+ASan+UBSan focused tests, existing spread/fire regressions, full CTest and final repository contracts. Request independent review before pushing `master`.

## Scope limits

This is only stance input to weapon spread. It does not add a stance state machine, character pose or capsule changes, prone/crouch animation, speed changes, new network fields, dynamic CryENGINE comparison or native Windows/macOS execution. Default local key choices do not claim to be a complete import of every reference ActionMap.
