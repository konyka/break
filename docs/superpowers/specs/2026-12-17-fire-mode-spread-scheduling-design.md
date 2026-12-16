# Fire-Mode Spread Scheduling Design

**Date:** 2026-12-17
**Status:** Approved for a bounded TDD slice under the continuing CryENGINE parity goal

## Current gap

`CSingle::Update` performs recoil work while its fire-mode update is active, and calls `RequireUpdate(eIUS_FireMode)` only while other timers or effects require another update (`Single.cpp:194-310`). Shooting requests that update (`Single.cpp:2893`). In contrast, `core_app_combat_tick` currently calls `break_kernel_weapon_spread_update` after every combat tick, so spread continues decaying indefinitely even when no fire-mode update should run.

The existing `break_kernel_weapon_spread_update` is also a useful explicit one-step primitive. Changing it into an implicitly gated operation would break existing hosts and tests. The missing behavior is a scheduling layer, not a replacement for that primitive.

## Approaches

### A. Add a scheduled wrapper and use it in core_app (selected)

Add `break_kernel_weapon_spread_update_if_required` with an `out_updated` result. Accepted shots request an update; the wrapper runs at most once per weapon tick and continues while cooldown is active. Production combat uses this wrapper. The explicit one-step API remains unchanged for hosts that intentionally drive it.

### B. Change the existing one-step API into an implicit scheduler

This would reduce the number of public functions, but it would silently change the established primitive and make intentional direct updates impossible. Rejected for unnecessary compatibility risk.

### C. Keep continuous decay and document it as a host choice

This avoids a code change but leaves the known reference difference in the production path. Rejected because the goal is behavioral alignment rather than merely documenting divergence.

## Scheduling contract

Add the following public API:

```c
BreakKernelError break_kernel_weapon_spread_update_if_required(
    BreakKernel *kernel, Entity entity, f32 frame_seconds, bool *out_updated);
```

- `out_updated` is required and is cleared on entry. NULL kernel/output, non-finite or negative time, non-owner calls, stale entities and missing/invalid equipment follow existing error rules and do not perform an update.
- A valid idle call returns `BREAK_KERNEL_OK` with `*out_updated == false`. It is not a rejected shot or a runtime tick error.
- An accepted shot sets a pending update request and records the existing `fired` marker. Rejected shots create no new request. Clearing equipment or despawning the Actor clears the request and scheduler history.
- The wrapper runs only when a request is pending or cooldown is still in its active/expiry phase, and only if the last scheduled update tick differs from `now_tick`. Thus a zero-cooldown shot gets exactly one post-shot update. A positive cooldown permits one update per tick while active, one at expiry and one final update after expiry, matching the reference's entry-positive `m_next_shot` and subsequent `keepUpdating` behavior.
- A successful scheduled step clears the pending request, records `now_tick`, preserves the existing attack/decay/clamp and non-positive-recoil-max behavior, and sets `*out_updated=true`. The cooldown stage advances from active to expiry-processed at or after `next_fire_tick`, then to complete after the following update. `break_kernel_weapon_tick` supplies the existing tick progression. core_app advances the User's weapon clock exactly once per combat tick before pumping fire requests.
- The explicit `break_kernel_weapon_spread_update` remains an ungated primitive and does not alter scheduler history. It cannot be used by core_app to bypass this policy accidentally; the production caller is changed to the wrapper.
- Re-equip starts with the existing minimum spread and no pending request or scheduler-driven cooldown update, even though the weapon cooldown fields retain their current semantics. Scheduler state is not a second cooldown system.

For example, with min 1.5, max 3, attack 0.8 and recoil decay 1.25, a zero-cooldown shot at 0.1 seconds produces 2.18 on its single scheduled update. Further idle calls leave 2.18 rather than producing 2.06 and eventually 1.5. With a three-tick cooldown, updates at the firing tick and following two ticks produce 2.18, 2.06 and 1.94; the expiry update produces 1.82 and the following final update produces 1.70, after which idle calls stop.

## Production integration

`core_app_combat_tick` calls the wrapper once after combat-session pumping, with `CORE_APP_FIXED_DT`. `OK/false` leaves `tick_ok` unchanged; any actual error still sets it false. No new protocol, Snowflake code, weapon descriptor field, client-side authority or public configuration is needed. Accepted projectile and hitscan shots both reach scheduling through the existing authoritative `break_kernel_weapon_fire` call.

The existing component expectation after a shot and two idle combat ticks changes from 2.26 to 2.28: the firing tick performs 1.5 + 0.8 - 0.02 = 2.28, and the next tick does not decay. This is the intended reference correction, not a loosened assertion. A third tick must also remain 2.28.

## TDD and verification

1. Add a kernel scheduling test first. It must fail to compile because the new API is absent. Cover valid idle, one post-shot update, duplicate calls in one tick, cooldown expiry, unchanged explicit-step behavior, re-equip reset, invalid input and non-owner rejection.
2. Implement the pending flag, last-update tick and wrapper. Require kernel tests 29/29 while leaving the old explicit-step tests green. Cover same-tick batches, a later shot deferred to the next tick, pending-preserving errors and cooldown expiry/follow-up.
3. Update the production component expectation before changing its caller: with the old continuous-decay caller, it must fail at the second idle tick (actual 2.26, expected 2.28). Switch that caller to the wrapper and advance the User's weapon clock exactly once before pumping requests. Require a three-shot regression in both hitscan and projectile modes to reach spread 3.0, with core_app combat 33/33 plus existing spread/remote-input regressions.
4. Run ordinary and Snowflake+ASan+UBSan focused tests, full CTest and final contracts. No CTest count change is expected; the full total remains 683. Request independent review of scheduling state, tick boundaries, rollback/equipment cleanup, errors and reference interpretation.
5. Update `items_weapons.md`, `cryengine_parity.md`, `core_app_integration.md`, `online_session_network.md` and `Implementation_Status.md`, then push `master` only after a clean review and verified remote identity.

## Scope limits

This slice does not implement automatic fire, recoil camera offsets, hints/randomness, dual wield, AI exceptions, zoom, mounted weapons, muzzle helpers or every other `keepUpdating` effect. The scheduler covers the existing spread update only; it is not a complete CSingle timer implementation. No dynamic Cry comparison, cross-machine or native Windows/macOS acceptance is claimed. The overall CryENGINE parity goal remains active.
