# Remote fire sequence fixture timing design

**Date:** 2026-12-20
**Status:** Selected for a bounded test-only TDD slice under the continuing CryENGINE parity goal

## Problem

`test_core_app_network_remote_input_fire_sequence` fails intermittently. Observed on this machine with the committed fixture: 8 failures in 30 sequential runs, 5 in 36 runs with three parallel workers, and once in the first of the two complete gates on `f601fbe5` (the second gate failed a different entry). The checker, its CMake driver, the shared server scenario and all production code are identical in passing and failing runs.

Every captured failure has the same shape:

- Both fire edges of the client scenario (tick 60 and tick 80) are applied in one presented snapshot frame, so both BRCF requests carry the same `view_tick` and are sent back to back.
- The weapon has a zero fire interval, so the server launches both projectiles in the same tick or in adjacent ticks while the first is still in flight.
- The shared event ids then interleave as spawn 1, shot 1, spawn 2, shot 2, damage 1, retire 1, damage 2, retire 2, and the checker rejects the first damage at `event_id=3`.

Server statistics are correct in those runs (`accepted=2`, `projectile_impacts=2`) and the final client state is correct. Production behaviour is legitimate; the fixture failed to establish the test's premise.

## Why the checker is not at fault

`engine/tests/test_core_app_remote_fire_spread.py` requires two distinct authoritative launch ticks with at least one idle tick between them, then a fixed eight-event order. That is the contract the test exists to verify: the second shot must use the spread updated after the first. When both edges land in one frame there is no update between the shots, so the run does not exercise the contract at all. The order and idle-tick assertions were added after an earlier review to catch event-association errors (swapped transactions, mismatched projectile ids). Relaxing them would remove the coverage the test was strengthened to provide.

## Root cause

The client consumes scenario events only up to the presented snapshot frame. Early in a connection the presented frames are sparse: over 216 loaded samples the first frame arrived at tick 13–30, the gap to the next frame was 17–52 ticks, the following gap 11–32 ticks, and the first frame at or after tick 60 landed between ticks 60 and 89 (one sample at 102 under four workers). A 20-tick edge spacing therefore falls inside a single gap in a noticeable fraction of runs: the first frame at or after tick 60 landed at or after tick 80 in 5 of 36 loaded runs.

Discriminating experiment (30 sequential runs): every failure had both sends with the same `view_tick`; every pass had distinct view ticks. No other variable separated the two groups.

## Approaches

### A. Move the second fire edge from tick 80 to tick 90 (selected)

The window between the edges becomes 30 ticks. Measured with the work directory under `build-predict` and three parallel workers (36 runs) and with four workers plus a concurrent identity-directory loop (60 runs): 96 of 96 passed, none with a shared view tick. The second launch landed at ticks 99–125 with an offset from the fixed 72-degree line of −3.40..+0.24 degrees and a lateral miss of at most 0.172 m, computed from the deterministic server trajectory. For comparison, the trajectory gives 0.528 m at tick 160, where the second projectile expired in 4 of 20 runs. The launch gap was 8–34 ticks.

### B. Let the checker accept interleaved events

Rejected. It would drop the idle-tick premise and weaken the event-association coverage added by an earlier review.

### C. Move the second edge much later

Rejected on margin. Ticks 110 and 120 each passed 36 of 36 with three workers, but the second-launch offset rose to +5.99 and +7.70 degrees and the lateral miss to 0.279 and 0.354 m. Tick 130 passed 20 of 20 sequential runs with offsets up to +10.62 degrees; tick 140 expired the second projectile in 4 of 20 runs, at offsets of +13.04 to +14.27 degrees. The chaser walks off the fixed aim line after about tick 120.

### D. Change the shared driver or the server poll interval

Rejected as out of scope. The driver and the 2975-line server scenario are shared by five registered tests, and the envelope assertion covers ticks 31–1500.

## Contract

- Only `engine/tests/data/core_app_remote_fire_sequence.scenario` changes: the second press and release move from tick 80 to tick 90. The tick-55 mouse move, the tick-60 first edge and the tick-400 quit stay.
- The checker, its CMake driver, the shared server scenario, the bindings file, CMake registration and all production code are unchanged.
- The test still requires two distinct authoritative launch ticks, an idle tick between them, the eight-event order, the seeded spread values and the inherited velocity. Nothing is relaxed.

## Residual risk

Coalescing still occurs when the first presented frame at or after tick 60 arrives at tick 90 or later. That was not observed in the 96 candidate runs; across all frame samples collected, one frame arrived that late (tick 102, under four workers). Such a run fails loudly in the checker; it is never silently accepted. The residual is recorded here rather than hidden.

## TDD and acceptance criteria

1. RED already exists and is reproducible: the committed fixture fails under load, and eight captured failing traces make the checker exit 1 with the missing first damage. The same checker exits 0 on a captured passing trace.
2. Apply only the fixture edit. Run the registered test 60 times sequentially and 36 times with three parallel workers and distinct work directories under `build-predict`; require 96 of 96 passes and no shared view tick.
3. Run the four sibling tests that share the server scenario once each and require them to pass.
4. Obtain an independent review of the fixture change, the evidence and the claim that no contract was relaxed.
5. Update the dated documentation that names the tick-60/tick-80 edges, then run the complete ordinary build, the unfiltered CTest and the three repository contracts on the final HEAD. Push only after a green gate and remote identity checks.

## Scope limits

This slice changes one test fixture. It does not change production behaviour, the checker, the wire format, Snowflake, the shared server scenario or the other registered tests. The separate unreproduced failure of `test_core_app_network_identity_directory_concurrent` is not addressed here and its cause remains unestablished.
