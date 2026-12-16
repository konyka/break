# Remote Spread Sequence Acceptance Design

**Date:** 2026-12-17
**Status:** Approved for a bounded acceptance slice under the continuing CryENGINE parity goal

## Current gap

The new production weapon-clock regression proves two shots advance spread inside `CoreAppCombatRuntime`, but the real remote-input acceptance tests still exercise only one projectile. They cannot show that the next real BRCF/BRPJ sequence actually uses that updated spread, consumes the next seeded random pair, and retains the correct server origin and inherited velocity.

This is an acceptance gap, not a request to reimplement the scheduler. The production implementation is already in `d2edc05d`; this slice connects it to the formal remote client and checks the resulting geometry.

## Approaches

### A. Extend the existing production spread checker for a two-shot sequence (selected)

Add a dedicated two-click scenario and a `--sequence` mode to `test_core_app_remote_fire_spread.py`, reusing its vector math and production launch helpers. Add an early sequence-specific checker branch to the existing CMake harness so all single-shot checks remain unchanged.

### B. Keep only runtime component assertions

This adds no process overhead, but it cannot verify actual network sequencing, replicated spawn geometry, or authoritative per-launch timing. Rejected because the missing evidence is specifically the production sequence.

### C. Implement automatic fire or change the weapon interval

Those are separate behavioral tasks with input and cooldown implications. They are not needed to validate consecutive accepted shots and are outside this slice.

## Acceptance contract

- Reuse the production view server, formal TLS/AUTH-v2 client and SCAR spread seed 394. The client applies the established 72-degree yaw at tick 55 and produces separate clicks at ticks 60 and 80. These are two distinct requests, not automatic fire and not a same-tick burst. The two authoritative launch ticks must differ so the second shot follows the first post-shot update and a nontrivial idle interval.
- The server emits two launch records with cumulative counts 1 and 2. Their actual ticks drive the position, velocity and timing checks; no fixed network view tick or launch tick is assumed.
- Both shots hit: health 93 after the first and 86 after the second, with DAMAGE transactions 1 and 2 and no death or revival. Final Aspect health is 86, flags 0 and ordered convergence holds.
- Both requests are acknowledged and both projectiles spawn and retire, leaving none active. Server stats contain accepted 2, rejected 0, events_sent 4 and projectile_events_sent 4. The combat mirror's final high-water is 7: the last BRCE DAMAGE shares the eight-event BRCE/BRPJ sequence with final RETIRE 8.
- The first spawn uses spread base `1.5 + 1.5 * speed`. The second uses `2.28 + 1.5 * speed`, where 2.28 is the first post-shot update at 60 Hz: 1.5 + 0.8 - (1/60) * 1.5 / 1.25. If the second shot arrives later, idle ticks must not decay this value.
- Seed 394 yields `(0.11848363986513855, 0.04098710662049687)` for shot one and `(0.06831202318143981, -0.013361901841277002)` for shot two. Use the exact splitmix64/high-24-bit rule from production, not hard-coded rounded output.
- For each spawn, independently require the authoritative eye at that launch tick, the correct inherited forward velocity, and the seeded spread deviation within the existing 0.02-degree tolerance. Both client requests use the 72-degree view and 2000 m probable-hit range; neither derives direction from the Chaser.

## TDD and verification

1. Add the scenario, sequence checker and CTest registration. Run the real two-process acceptance and diagnose any failure without reducing the two-hit or geometry requirements.
2. First record that restoring per-tick decay gives only one adjacent-tick difference, which remains within the 0.02-degree tolerance; do not misreport that mutation as RED. Then temporarily omit the post-shot spread update entirely. The sequence checker must reject the second spawn (observed deviation 0.636899 versus expected 0.691193). Restore the scheduled wrapper and require GREEN. The direct component tests remain responsible for the exact idle-decay boundary.
3. Run ordinary and Snowflake+ASan+UBSan sequence and existing spread/revive regressions, then full CTest and final contracts. The new test raises the full total from 683 to 684 and the Snowflake CI selection from 61 to 62.
4. Request independent review of launch-to-shot association, spread arithmetic, seed order, timing, event counts, production topology and unchanged single-shot behavior. Fix Critical/Important findings through failing tests before pushing `master`.
5. Update `items_weapons.md`, `cryengine_parity.md`, `core_app_integration.md`, `online_session_network.md` and `Implementation_Status.md`.

## Scope limits

This slice does not add automatic fire, change cooldown fields, add a wire message, or claim complete recoil/view behavior. It remains a fixed two-Actor Linux loopback, not dynamic Cry comparison, cross-machine or native Windows/macOS acceptance. Snowflake source and production wire formats stay unchanged.
