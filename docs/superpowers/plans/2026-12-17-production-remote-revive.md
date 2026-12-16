# Production Remote Revive Acceptance Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Prove production-server automatic revival reaches the formal production remote client, with exact lethal, REVIVE, health, convergence and timing evidence.

**Architecture:** Reuse the existing two-process remote-input launcher and add an early revive-specific checker branch. A Python checker independently parses the real client and server traces; the single-shot checker and production implementation remain unchanged unless the real path exposes a defect.

**Tech Stack:** C11 core_app, BRCF/BRCE/BRPJ, Snowflake TLS/AUTH-v2, CMake/CTest, Python 3, ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-production-remote-revive-design.md`.
- Use the production server and formal `core_app --connect` client, not the independent combat test client or a canonical peer substitute.
- Do not change Snowflake source, wire formats, revival rules or the single-shot fire assertions. No production change is planned; any exposed defect requires its own failing regression first.
- Keep fifteen distinct press/release edges, eight at tick 60 and seven at tick 80, and the tick-55 72-degree view. This respects the bounded eight-request combat queue. No automatic-fire claim and no post-revival aiming assumption.
- Require 15 SHOT, 15 DAMAGE, one DEATH, one REVIVE, transaction 16, health 100, dead 0, Aspect flags 0 and shared BRCE/BRPJ combat mirror high-water 62.
- Work on the authorized `master` checkout. TDD, documentation and independent review are required before pushing; do not mark the overall parity goal complete.

---

### Task 1: Real production REVIVE acceptance

**Files:**
- Create: `engine/tests/data/core_app_remote_revive.scenario`
- Create: `engine/tests/test_core_app_remote_revive.py`
- Modify: `engine/tests/test_core_app_remote_input_fire.cmake`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`

**Interfaces:**
- Consumes: existing `test_core_app_remote_launch.cmake`, `core_app_remote_fire_view_server.scenario`, `core_app_remote_fire.bindings`, `--combat-auto-revive`, real client/server traces.
- Produces: `test_core_app_network_remote_input_revive`, selected by CTest and the Snowflake CI regex; checker accepts `server.trace production.trace` and exits nonzero on any contract violation.

- [ ] **Step 1: Add the real input scenario**

Create `core_app_remote_revive.scenario` with the exact input stream below. The repeated pairs are fifteen independent clicks, eight at tick 60 and seven at tick 80, not held-fire support. Each batch fits the combat session's eight-request queue.

```text
core-app-scenario 1
seed 1
fixed-dt-ns 16666667
55 mouse-move -8.3859663759487297 0
60 key mouse-left 1
60 key mouse-left 0
60 key mouse-left 1
60 key mouse-left 0
60 key mouse-left 1
60 key mouse-left 0
60 key mouse-left 1
60 key mouse-left 0
60 key mouse-left 1
60 key mouse-left 0
60 key mouse-left 1
60 key mouse-left 0
60 key mouse-left 1
60 key mouse-left 0
60 key mouse-left 1
60 key mouse-left 0
80 key mouse-left 1
80 key mouse-left 0
80 key mouse-left 1
80 key mouse-left 0
80 key mouse-left 1
80 key mouse-left 0
80 key mouse-left 1
80 key mouse-left 0
80 key mouse-left 1
80 key mouse-left 0
80 key mouse-left 1
80 key mouse-left 0
80 key mouse-left 1
80 key mouse-left 0
400 quit
```

- [ ] **Step 2: Write the independent trace checker**

Create `test_core_app_remote_revive.py` with a `fail(message)` helper, a whitespace-token `fields(trace, event_name)` parser and these exact required client fields:

```python
required = {
    "errors": "0", "projectile_spawned": "15", "projectile_retired": "15",
    "projectile_active": "0", "projectile_initializations": "1",
    "projectile_rebaselines": "0", "combat_shots": "15",
    "combat_damage_events": "15", "combat_death_events": "1",
    "combat_revive_events": "1", "combat_duplicates": "0",
    "combat_event_highwater": "62", "combat_target": "4294967298",
    "combat_health_level": "1", "combat_health": "100", "combat_dead": "0",
    "combat_health_valid": "1", "aspect_health": "100", "aspect_flags": "0",
    "aspect_health_valid": "1", "combat_aspect_converged": "1",
    "fire_edges": "15", "fire_requests_sent": "15", "fire_shot_acks": "15",
    "fire_timeouts": "0", "fire_pending": "0", "fire_quit_requested": "1",
}
for name, expected in required.items():
    if actual.get(name) != expected:
        fail("%s=%r, expected %s" % (name, actual.get(name), expected))
```

Parse combat records in stream order. Require fifteen DAMAGE transactions 1..15 with health values `100 - 7 * transaction`, followed by DEATH and REVIVE matching:

```text
kind=death ... level=1 transaction=15 source=4294967297 target=4294967298 weapon=1 health=-5 dead=1 valid=1
kind=revive ... level=1 transaction=16 source=4294967297 target=4294967298 weapon=0 health=100 dead=0 valid=1
```

While scanning in order, retain the last `network_client_world level=1 tick=N` before DEATH and the first such snapshot after REVIVE. Require their tick difference to be at least 150; do not use the earlier pre-REVIVE snapshot, substitute a wall-clock sleep or claim an exact boundary from this integration test.

Require this exact server stats payload, with no substitutions for fewer hits or a second death:

```text
event=network_combat_stats accepted=15 rejected=0 duplicates=0 events_sent=32 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=15 projectile_impacts=15 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=30 projectile_send_failed=0
```

- [ ] **Step 3: Connect the checker without changing single-shot behavior**

At the beginning of `test_core_app_remote_input_fire.cmake`, initialize:

```cmake
set(auto_revive_args)
if(EXPECT_REVIVE)
    if(NOT DEFINED PYTHON OR "${PYTHON}" STREQUAL "")
        message(FATAL_ERROR "PYTHON is required with EXPECT_REVIVE")
    endif()
    set(auto_revive_args --combat-auto-revive)
endif()
```

Append `${auto_revive_args}` to the existing server command after `--combat-projectile`. After successful process exit, trace reading and port-file cleanup, but before the single-shot `production_stats` regex, add:

```cmake
if(EXPECT_REVIVE)
    execute_process(
        COMMAND "${PYTHON}" "${REMOTE_TEST_SOURCE_DIR}/test_core_app_remote_revive.py"
            "${WORK_DIR}/server.trace" "${WORK_DIR}/production.trace"
        RESULT_VARIABLE revive_rc OUTPUT_VARIABLE revive_out ERROR_VARIABLE revive_err)
    message(STATUS "${revive_out}")
    if(NOT revive_rc EQUAL 0)
        message(FATAL_ERROR "remote revive check failed\n${revive_out}\n${revive_err}")
    endif()
    message(STATUS "production core_app server/client revive loopback passed")
    return()
endif()
```

Register `test_core_app_network_remote_input_revive` beside the existing remote-input fire tests, using the view server, new client scenario, bindings, `EXPECT_REVIVE=1`, `PYTHON=${Python3_EXECUTABLE}`, the same TLS fixtures, a unique work directory and labels `network;snowflake;core_app;combat`. Add it to the macOS Snowflake regex in `.github/workflows/ci.yml`, change `Total Tests: 60` to 61, and require its name in `test_ci_execution_semantics.cmake` just as for the vehicle case.

- [ ] **Step 4: Run the real acceptance and diagnose any failure**

```bash
cmake -S engine -B build-predict
cmake --build build-predict -j16 --target core_app test_core_app_remote_driver test_core_app_net_client test_core_app_remote_input test_core_app_remote_peer
ctest --test-dir build-predict -R '^test_core_app_network_remote_input_revive$' --output-on-failure
```

Record the actual result. If it fails, trace whether the fifteen hits, death, revival or convergence diverged. Do not weaken health, event-count, production-endpoint or timing assertions to obtain GREEN. A production defect gets a smaller failing regression before its fix.

- [ ] **Step 5: Prove the checker can fail, then restore GREEN**

Temporarily remove `--combat-auto-revive` only from the new `auto_revive_args` branch and rerun the same test. It must fail because REVIVE/final convergence is missing. Restore that flag, rerun and require PASS. Also run:

```bash
ctest --test-dir build-predict -R '^(test_core_app_network_combat_revive|test_core_app_(remote_input|network_remote_input_(fire|revive)))' --output-on-failure
```

Expected: fifteen selected tests pass — the independent-server revive, thirteen existing remote-input tests and the new production revive; direct `test_core_app_remote_input` remains 26/26.

- [ ] **Step 6: Commit the acceptance slice**

```bash
git add engine/tests/data/core_app_remote_revive.scenario \
  engine/tests/test_core_app_remote_revive.py \
  engine/tests/test_core_app_remote_input_fire.cmake \
  engine/CMakeLists.txt .github/workflows/ci.yml \
  engine/tests/test_ci_execution_semantics.cmake
git commit -m "test: verify production remote revive"
```

### Task 2: Sanitizers, documentation and delivery

**Files:**
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1's actual production traces and mutation evidence.
- Produces: documented production-client REVIVE acceptance, independently reviewed and pushed `master`.

- [ ] **Step 1: Run Snowflake+ASan+UBSan and focused regressions**

```bash
cmake --build build-aoi-asan -j16 --target core_app test_core_app_remote_driver test_core_app_net_client test_core_app_remote_input test_core_app_remote_peer
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-aoi-asan \
  -R '^(test_core_app_network_combat_revive|test_core_app_(remote_input|network_remote_input_(fire|revive)))' \
  --output-on-failure
```

Require the same real two-process result and no sanitizer/leak diagnostics. Keep canonical and independent-client evidence distinct.

- [ ] **Step 2: Synchronize documentation**

Document the production endpoints, fifteen distinct inputs in batches of at most eight, health sequence, DEATH transaction 15, REVIVE transaction 16, shared BRCE/BRPJ mirror high-water 62, health 100/flags 0, at least 150 snapshot ticks, the disabled-auto-revive RED and restored GREEN, and actual test counts. Update all five documents above. Preserve the missing exit-vehicle, orientation, spawn-selection, automatic-fire, dynamic-Cry and native-platform boundaries. Commit with `docs: record production remote revive`.

- [ ] **Step 3: Complete verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Expected: full **683 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of the production topology, fifteen-hit assumption, exact transaction/high-water arithmetic, timing evidence, CI count and unchanged single-shot behavior. Fix Critical/Important findings through failing tests before pushing.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, use a new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.


## Implementation evidence and corrections (2026-12-17)

- The first fifteen-request burst hit the real eight-request Session queue: nine shots were accepted and six rejected. The fixture now uses eight clicks at tick 60 and seven at tick 80, with no protocol or assertion relaxation.
- `combat_event_highwater` is 62 because the mirror consumes BRCE event ids from the shared BRCE/BRPJ event space. The server independently reports 32 BRCE events and 30 BRPJ events.
- Timing uses the last World snapshot before DEATH and the first after REVIVE, requiring a span of at least 150 ticks. The pre-REVIVE snapshot is deliberately not used as the endpoint.
- The restored production test passes ordinarily. Disabling automatic revival produces the expected `combat_revive_events=0` failure; restoring it yields 15/15 selected ordinary tests and a passing CI execution-semantics contract. The CI selection is now 61.
- The new production REVIVE case passes under Snowflake+ASan+UBSan with leak detection. Independent reviewer agent-852 found that the earlier independent-client precheck failure came from a stale `test_core_app_net_client`, not a current sanitizer defect. After rebuilding every selected test executable, both ordinary and sanitizer focused selections pass 15/15; the earlier failure classification is retracted.
- Review also closed a sequence-checking gap: the checker now requires exactly 15 DAMAGE events followed by DEATH and REVIVE in stream order. Swapping the final DAMAGE and DEATH lines in a real trace was accepted before this assertion and rejected afterwards.
- agent-852's scoped re-review marked both findings ADDRESSED with no new Critical/Important issue and Ready to merge: Yes. The first full ordinary run had two timing-sensitive failures (spread_jump and remote_turn_move), which passed a focused 2/2 rerun; the subsequent identical `-j16` full run passed 683 tests with four configuration skips in 201.60 seconds. The final three contracts also passed. No focused rerun is presented as the first full result or as proof that timing sensitivity is absent.
