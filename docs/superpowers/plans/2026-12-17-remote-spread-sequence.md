# Remote Spread Sequence Acceptance Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Verify that the second real remote-input projectile uses the post-shot spread, seeded random pair, authoritative origin and inherited velocity.

**Architecture:** Add a two-click production scenario and a `--sequence` mode to the existing spread checker. An early CMake branch invokes that mode; no production behavior or single-shot assertion changes.

**Tech Stack:** C11 core_app, BRCF/BRCE/BRPJ, Snowflake TLS/AUTH-v2, Python 3, CMake/CTest, ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-remote-spread-sequence-design.md`.
- Use production server/client only, seed 394, clicks at ticks 60 and 80, and distinct authoritative launch ticks.
- Require health 93→86, two ACKs, two spawned/retired projectiles, server accepted/events_sent=2/4, projectile_events_sent=4 and final mirror high-water 7.
- First spread base is 1.5 plus speed; second is 2.28 plus speed. Consume the first and second splitmix64 pairs exactly; do not hard-code rounded offsets or use the Chaser for aiming.
- Keep existing single-shot checks, Snowflake and wire unchanged. No automatic fire, cooldown changes or new production code unless a defect is reproduced. Work on authorized `master` with TDD, documentation and independent review before pushing.

---

### Task 1: Real two-shot spread acceptance

**Files:**
- Create: `engine/tests/data/core_app_remote_fire_sequence.scenario`
- Modify: `engine/tests/test_core_app_remote_fire_spread.py`
- Modify: `engine/tests/test_core_app_remote_input_fire.cmake`
- Modify: `engine/apps/core_app/core_app_net_transport.c`
- Modify: `engine/src/network/break_combat_session.c`
- Modify: `engine/src/network/break_combat_session.h`
- Modify: `engine/CMakeLists.txt`
- Modify: `.github/workflows/ci.yml`
- Modify: `engine/tests/test_ci_execution_semantics.cmake`

**Interfaces:**
- Consumes: existing production launcher, `core_app_remote_fire_view_server.scenario`, bindings, seed 394 and trace geometry.
- Produces: `test_core_app_network_remote_input_fire_sequence`; `test_core_app_remote_fire_spread.py server.trace production.trace --sequence`.

- [ ] **Step 1: Add the two-click scenario**

```text
core-app-scenario 1
seed 1
fixed-dt-ns 16666667
55 mouse-move -8.3859663759487297 0
60 key mouse-left 1
60 key mouse-left 0
80 key mouse-left 1
80 key mouse-left 0
400 quit
```

- [ ] **Step 2: Implement the independent sequence checker**

Add `check_sequence(server, production)` before `main()` and invoke it when `--sequence` is present, after reading the two traces. Preserve the existing in-air/crouch/default path. The checker must:

1. Parse `network_client_stats` across line breaks and require:

```python
required = {
    "errors": "0", "projectile_spawned": "2", "projectile_retired": "2",
    "projectile_active": "0", "projectile_initializations": "1",
    "projectile_rebaselines": "0", "combat_shots": "2",
    "combat_damage_events": "2", "combat_death_events": "0",
    "combat_revive_events": "0", "combat_duplicates": "0",
    "combat_event_highwater": "7", "combat_target": "4294967298",
    "combat_health_level": "1", "combat_health": "86", "combat_dead": "0",
    "combat_health_valid": "1", "aspect_health": "86", "aspect_flags": "0",
    "aspect_health_valid": "1", "combat_aspect_converged": "1",
    "fire_edges": "2", "fire_requests_sent": "2", "fire_shot_acks": "2",
    "fire_timeouts": "0", "fire_pending": "0", "fire_quit_requested": "1",
}
```

2. Require DAMAGE `(transaction=1,health=93)` then `(transaction=2,health=86)` and this exact server stats substring:

```text
event=network_combat_stats accepted=2 rejected=0 duplicates=0 events_sent=4 send_failed=0 aspect_errors=0 bind_errors=0 tick_errors=0 projectiles_launched=2 projectile_impacts=2 projectile_blocked=0 projectile_expired=0 projectile_errors=0 projectile_events_sent=4 projectile_send_failed=0
```

3. Parse two BRCF requests with sequence 1/2, require the established 72-degree direction and 2000 range, and require two `network_projectile_launch` records with counts 1/2 and different ticks.

4. For each projectile 1/2, parse its geometry and launch-tick User history. Require its position to equal that tick's eye within `1e-4`. Use base `1.5` for shot one and `1.5 + 0.8 - FIXED_DT * 1.5 / 1.25` for shot two, each plus `1.5 * speed`.

5. Implement the production random step with unsigned 64-bit wrap:

```python
def spread_random(state):
    state = (state + 0x9E3779B97F4A7C15) & 0xFFFFFFFFFFFFFFFF
    z = state
    z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & 0xFFFFFFFFFFFFFFFF
    z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & 0xFFFFFFFFFFFFFFFF
    z ^= z >> 31
    return state, (z >> 40) / 16777215.0 - 0.5
```

Draw x/z for each shot starting at 394. With those offsets, compute `ax=radians(rx*spread)`, `az=radians(rz*spread)` and `degrees(acos(cos(ax)*cos(az)))`. Compare the spawn's deviation from the server-eye-to-claim line within 0.02 degrees and inherited velocity `v * max(0,dot(normalize(v),normalize(spawn_direction)))` within the existing tolerance.

- [ ] **Step 3: Register the isolated checker and CI case**

Add an `EXPECT_SPREAD_SEQUENCE` early-return branch beside `EXPECT_REVIVE`, invoking the existing Python checker with `--sequence` and the two traces. Do not enter the single-shot regex path for this mode.

Register `test_core_app_network_remote_input_fire_sequence` beside the other remote-input fire tests, with the view server, new scenario, `SERVER_SPREAD=1`, `EXPECT_SPREAD_SEQUENCE=1`, Python and a unique work directory. Add it to the macOS Snowflake regex, update registration/execution counts from 61 to 62, and add a presence assertion in `test_ci_execution_semantics.cmake`.

- [ ] **Step 4: Run the real acceptance and diagnose failures**

```bash
cmake -S engine -B build-predict
cmake --build build-predict -j16 --target core_app test_core_app_remote_driver
ctest --test-dir build-predict -R '^test_core_app_network_remote_input_fire_sequence$' --output-on-failure
ctest --test-dir build-predict -R '^test_ci_execution_semantics$' --output-on-failure
```

Record the actual result. Do not reduce the two-hit, spread, event or timing assertions to obtain GREEN.

- [ ] **Step 5: Prove the checker catches loss of spread progression**

First restore the old ungated per-tick update and record that adjacent combat ticks differ by only one step, which remains within the 0.02-degree tolerance; do not call that mutation RED. Then temporarily remove the post-shot update entirely, rebuild `core_app`, and rerun. The second spawn must fail: observed deviation 0.636899 versus expected 0.691193. Restore the scheduled wrapper exactly and rerun GREEN. Then require the existing remote-input/revive group **15/15**. The direct component tests continue to prove the exact idle boundary.

- [ ] **Step 6: Commit the acceptance slice**

```bash
git add engine/tests/data/core_app_remote_fire_sequence.scenario \
  engine/tests/test_core_app_remote_fire_spread.py \
  engine/tests/test_core_app_remote_input_fire.cmake \
  engine/CMakeLists.txt .github/workflows/ci.yml \
  engine/tests/test_ci_execution_semantics.cmake
git commit -m "test: verify remote spread progression"
```

### Task 2: Sanitizers, documentation and delivery

**Files:**
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: actual two-shot traces and mutation evidence.
- Produces: documented sequence acceptance, independent review and pushed `master`.

- [ ] **Step 1: Run Snowflake+ASan+UBSan**

```bash
cmake --build build-aoi-asan -j16 --target \
  test_break_kernel_weapons test_core_app_combat test_break_combat_session test_core_app_net_transport \
  test_core_app_remote_input test_core_app_remote_peer core_app test_core_app_remote_driver
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_kernel_weapons
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_core_app_combat
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_combat_session
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_core_app_net_transport
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-aoi-asan -R '^test_core_app_(remote_input|network_remote_input_(fire|revive))' --output-on-failure
```

Require kernel **29/29**, combat **33/33**, Session **57/57**, remote-input/revive **15/15** and CI semantics, with no sanitizer/leak diagnostics.

- [ ] **Step 2: Synchronize documentation**

Record the two distinct launch ticks, first/second spread bases, exact random pairs, health 93→86, mirror high-water 7, per-spawn eye/inheritance checks, the omitted-post-shot-update RED and restored GREEN, and actual counts. Update all five documents. Commit with `docs: record remote spread sequence`.

- [ ] **Step 3: Complete full verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require **684 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of launch/shot association, random order, arithmetic, timing, event counts and unchanged single-shot behavior. Fix Critical/Important findings through failing tests before pushing.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.


## Independent review fixes (2026-12-17)

- agent-854 found that aggregate counters hid event association errors. The checker now requires the exact eight-event SPAWN/SHOT/DAMAGE/RETIRE order, including event ids, projectile ids, transactions and health. Geometry ids are exactly 1 and 5.
- It also found that angle magnitude did not verify signed seed geometry. The checker now independently implements the reference basis conversion and ordered rx/rz rotation, requiring all three components within 1e-5, while retaining the spread-deviation assertion.
- Launch records now require a strictly later tick with at least one intervening idle tick. `BreakCombatSessionStats.last_projectile_id` is appended on successful launches; single-launch ticks additionally emit `network_projectile_launch_shot tick=N projectile=M transaction=M`. The checker directly binds those ids to launch ticks instead of relying only on ordinal position. Existing cumulative diagnostics and wire formats are unchanged.
- Real-trace mutations for a wrong final RETIRE id, reversed SHOT transactions, swapped rx/rz and adjacent launch ticks are all rejected. The required missing-identity RED occurred before the diagnostic was added.
- Ordinary and Snowflake+ASan+UBSan results are Session 57/57, net transport 175/175 and remote-input/revive 15/15. Kernel 29/29 and combat 33/33 remain green. Full CTest and final contracts must run on the revised production diagnostic and checker.


## Final verification (2026-12-17)

agent-854 confirmed all review findings ADDRESSED with no new Critical/Important and Ready to merge: Yes. The first revised full run had one old INFLIGHT failure, which passed alone; the subsequent identical `-j16` full run passed 684 tests with four configuration skips in 200.86 seconds. The final three contracts passed. This records both runs rather than substituting a focused rerun for the first full result.
