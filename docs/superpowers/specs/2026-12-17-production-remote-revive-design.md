# Production Remote Revive Acceptance Design

**Date:** 2026-12-17
**Status:** Approved for a bounded acceptance slice under the continuing CryENGINE parity goal

## Current gap

`test_core_app_network_combat_revive` proves a production server can kill and automatically revive the Chaser, but its receiver is the independent `test_core_app_net_client`. Canonical peer tests and `CoreAppRemoteCombatMirror` unit tests separately prove the production client's REVIVE decoder and state rules. There is no real two-process test connecting the production server's automatic revival to the formal `core_app --connect` client, so the documented production-client REVIVE acceptance gap remains open.

The required behavior already has production implementations: `CoreAppCombatRuntime` revives after more than 150 combat ticks, `BreakCombatSession` emits canonical REVIVE, and `CoreAppRemoteCombatMirror` accepts a strictly newer transaction with positive health only after an observed death. This slice therefore starts with acceptance tests, not a replacement implementation.

## Approaches

### A. Connect the existing production endpoints in one acceptance test (selected)

Run the production server with `--combat-auto-revive` and the formal remote client with a scenario containing fifteen distinct fire edges. Verify the lethal sequence and subsequent revival through the client's actual BRCE and Aspect paths. This closes the specific missing evidence without inventing new revival rules.

### B. Add only another canonical peer case

This would be smaller, but it would not exercise the production server, its timed rule, or its authoritative Aspect updates. It cannot close the stated gap.

### C. Implement additional revival mechanics first

Exit-vehicle, orientation, spawn selection and automatic weapon cadence are separate behavior slices with their own reference contracts. Expanding this acceptance task into those changes would obscure failures and is deferred.

## Acceptance contract

- Reuse `core_app_remote_fire_view_server.scenario`, the formal TLS/AUTH-v2 launcher and the production remote-input bindings. Enable World/Aspect replication, combat, projectiles and automatic revival; do not enable weapon spread.
- The client turns to the established 72-degree view at tick 55. It produces eight separate press/release fire edges at tick 60 and seven at tick 80, respecting the combat session's bounded eight-request queue rather than relying on a fifteen-request burst. These are distinct clicks, not a synthetic protocol stream and not a claim of automatic-fire support. It remains connected through tick 400 so the timed REVIVE can arrive before the scenario quit.
- Exactly fifteen authoritative shots produce fifteen damage events and one death. The fifteenth damage takes health to -5 and transaction 15; death has the same transaction. A subsequent REVIVE on level 1 has transaction 16 and health 100.
- The final client state is alive: health 100, dead 0, Aspect health 100/flags 0, and ordered BRCE/Aspect convergence. The combat mirror has 15 SHOT, 15 DAMAGE, one DEATH and one REVIVE, and the shared BRCE/BRPJ event sequence ends at high-water 62. There is no second death or level change.
- All fifteen distinct BRCF requests are acknowledged, with no pending request, timeout or protocol error. All fifteen projectiles spawn and retire, leaving none active. Server stats contain accepted 15, rejected 0, events_sent 32 and projectile_events_sent 30.
- Death precedes REVIVE in the real client trace. The last World snapshot before DEATH and the first World snapshot after REVIVE must be at least 150 level ticks apart; using the earlier pre-REVIVE snapshot would underestimate the interval. The direct combat test remains responsible for the exact `>150` boundary. This acceptance test does not replace that unit boundary with wall-clock timing.

The server emits 32 canonical BRCE events: 15 SHOT + 15 DAMAGE + 1 DEATH + 1 REVIVE. BRPJ spawn/retire traffic shares the same server event-id sequence, so the client's combat mirror high-water after the final REVIVE is 15 SHOT + 15 DAMAGE + 1 DEATH + 1 REVIVE + 15 SPAWN + 15 RETIRE = 62. The server combat counter and client high-water are deliberately not conflated.

## Implementation shape

Add one scenario and one focused CMake acceptance checker, with a dedicated CTest name such as `test_core_app_network_remote_input_revive`. Reuse the existing remote launch helper rather than duplicating process control. Keep the single-shot fire checker unchanged. Register the new test in the Snowflake CI selection and its execution-semantics contract, increasing that selected count from 60 to 61 and the full local count from 682 to 683.

No production change is planned. If the real acceptance path exposes a defect, first reduce it to a focused failing test and make the smallest production correction under the same plan.

## TDD and verification

1. Add the scenario, process checker and registration. Run the real production test and record its initial result; do not call a missing implementation complete from canonical-peer evidence.
2. Independently mutate the server by disabling automatic revival. The new checker must fail because REVIVE and final convergence are absent. Restore the flag and require GREEN.
3. Exercise ordinary and Snowflake+ASan+UBSan acceptance plus existing revive, remote-input and combat regressions. Run the full ordinary suite and final contracts before delivery.
4. Request independent review of topology, exact event/transaction counts, actual production endpoints, CI registration, timing proof and scope claims. Fix Critical/Important findings through failing tests before pushing `master`.
5. Update `items_weapons.md`, `online_session_network.md`, `cryengine_parity.md`, `core_app_integration.md` and `Implementation_Status.md`, keeping this separate from canonical REVIVE and independent-client evidence.

## Scope limits

This slice does not add revival requests, spawn-point selection, orientation reset, vehicle exit, mounted-weapon handling, inventory respawn, automatic fire, remote presentation or dynamic Cry comparison. It uses the fixed two-Actor Linux loopback and does not establish cross-machine, native Windows/macOS or full-process TSan acceptance. Snowflake source and production wire formats remain unchanged. The overall CryENGINE parity goal remains active.


## Implementation note

The real fixture must respect the eight-request Session queue, so its fifteen clicks are split eight at tick 60 and seven at tick 80. The production REVIVE event has shared BRCE/BRPJ event id 62, while the server reports 32 BRCE events; these are different counters. Timing compares the last World snapshot before DEATH with the first after REVIVE. These corrections follow real trace evidence and do not alter the acceptance contract's combat requirements.
