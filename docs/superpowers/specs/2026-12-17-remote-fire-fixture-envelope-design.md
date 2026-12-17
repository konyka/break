# Remote Fire Server Fixture Envelope Design

**Date:** 2026-12-17
**Status:** Selected for a bounded TDD test-fixture fix under the continuing CryENGINE parity goal

## Observed failure and root cause

A full `-j16` CTest run failed `test_core_app_network_remote_input_fire_sequence`: both projectiles were accepted and launched, but both expired without damage. The client had 2/2 SHOT ACKs and no pending requests, so this is not the eight-entry queue overflow fixed by the preceding backpressure slice. The same two-process test passed in isolation.

The successful trace has launches at server ticks 76 and 123 and a stable moving User near z=2.5. The failed run's `fire_view_waits` increased from 62 to 309, showing a substantially different presentation/launch schedule. The shared server scenario alternates W/S only through tick 120 and then holds W forever. Actual trace inspection shows:

- tick 31–120: y is near zero and z alternates between 2.465 and 2.55;
- tick 121: z=2.635, already outside the previous narrow region;
- tick 300: y=-1.17199063, z=17.8500252;
- tick 396: y=-37.7053299, z=26.0099373.

Thus the fixture lets the server User leave the close-range region before a delayed launch. The server-eye-to-client-claim line then legitimately misses, making test success depend on authentication and scheduling rather than only the spread behavior under test. This is a fixture defect, not evidence that the spread rotation should change.

## Approaches

### A. Continue the existing W/S alternation for the whole scenario (selected)

Preserve every event through tick 120, then continue the same one-tick W/S alternation through tick 1500 and quit at 1501. Add a deterministic envelope assertion to the sequence validator for every tick 31–1500. This retains nonzero speed for the spread term while keeping delayed launches in the proven close-range geometry.

### B. Stop movement after tick 120

This would avoid continuous forward travel but makes a delayed launch stationary. The validator explicitly requires speed > 1 to exercise `speed_m`, so it would remove the behavior under test. Rejected.

### C. Change aim or accept only early shots

Changing server aim to force hits would alter production behavior rather than fix the fixture. Restricting acceptance to early launches would hide the scheduling dependency and lose delayed-launch coverage. Rejected.

## Contract

- `test_core_app_remote_fire_spread.py` gains a fixture-envelope check in `check_sequence`, after collecting the real per-tick User trace and before shot-specific checks. For every tick 31 through 1500, require a record with `abs(y) <= 0.001` and `2.4 <= z <= 2.6`. Missing records and the first out-of-envelope position fail with the tick and coordinates.
- The old fixture must fail this check deterministically at tick 121, even when its two shots happen to pass. This gives a behavioral RED independent of intermittent launch timing.
- `core_app_remote_fire_view_server.scenario` preserves all events through the base-ordered `120 key s 0` and `120 key w 1`, then alternates odd ticks `key w 0`/`key s 1` and even ticks `key w 1`/`key s 0` through 1500, followed by `1501 quit`. The resulting file has 2975 lines. Scenario quit is handled before `app_tick_level`, so `1500 quit` cannot produce the required tick-1500 User record; the extra even-tick input is also required to keep tick 1500 inside the envelope.
- No production C/C++, protocol, weapon/spread formula, Snowflake, client scenario or asset changes are allowed. The shared fixture is used by production fire, spread, revive and sequence tests; all four must be rerun.
- The envelope is a fixture invariant, not a claim that every possible spread shot must hit or that all network timing issues are solved. Existing launch tick, signed spread, inherited velocity and event-order assertions remain intact.

## TDD and verification

1. Add only the envelope assertion and run the sequence CTest on the old fixture. Require failure at tick 121 with z=2.63500094, rather than a compile/setup error or an intermittent damage failure.
2. Generate the alternating fixture exactly as above, verify its prefix and line count, then require sequence **1/1**, all four production scenarios using it, and the related **16/16** selection to pass.
3. Run **20/20** consecutive sequence iterations and Snowflake+ASan+UBSan production fire/spread/revive/sequence, each **1/1**, with no sanitizer/leak diagnostics.
4. Run the complete ordinary build and CTest: **684 tests, 0 failures, 4 configuration skips**, then **3/3** final contracts. Obtain independent review of the root-cause evidence, envelope boundaries, exact alternating generation, unchanged production code and remaining timing scope before pushing `master`.

## Documentation and scope limits

Update `input_extended.md`, `items_weapons.md`, `online_session_network.md`, `core_app_integration.md`, `cryengine_parity.md` and `Implementation_Status.md` with the observed launch/expiry evidence, tick-121 boundary, fixture-only fix and verification results. Do not claim production aim changes, general rejection retry, dynamic Cry comparison, cross-machine validation or native Windows/macOS execution. The overall CryENGINE parity goal remains active.
