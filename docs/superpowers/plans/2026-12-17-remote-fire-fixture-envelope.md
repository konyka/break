# Remote Fire Server Fixture Envelope Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make the shared remote-fire server fixture retain its moving, close-range User geometry for the entire 1500-tick run, eliminating scheduler-dependent expired spread shots without changing production behavior.

**Architecture:** Add a deterministic User-envelope assertion to the existing sequence validator, then extend the current one-tick W/S alternation through tick 1500 and quit at 1501. Preserve all existing scenario events through tick 120 and every production source file.

**Tech Stack:** Python 3 validator, core_app scenario fixtures, Snowflake production loopback, CMake/CTest, ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-remote-fire-fixture-envelope-design.md`.
- For every tick 31–1500 require a real User record with `abs(y) <= 0.001` and `2.4 <= z <= 2.6`. Old-fixture RED must identify tick 121 and z=2.63500094.
- Preserve scenario events through the base-ordered `120 key s 0` / `120 key w 1`; alternate odd ticks `w=0,s=1` and even ticks `w=1,s=0` through 1500, then `1501 quit`. Final fixture has 2975 lines.
- Do not change production C/C++, protocol, weapon/spread formula, Snowflake, client scenario or assets. Work on authorized `master` with TDD, documentation and independent review before pushing; no PR, new worktree or force-push.

---

### Task 1: Deterministic fixture-envelope regression and alternating scenario

**Files:**
- Modify: `engine/tests/test_core_app_remote_fire_spread.py`
- Modify: `engine/tests/data/core_app_remote_fire_view_server.scenario`

**Interfaces:**
- Consumes: `check_sequence`'s real `users` map from `event=user tick=...` and the existing shared server scenario.
- Produces: a deterministic tick-121 RED on the old fixture and a 1500-tick moving close-range fixture after the change.

- [ ] **Step 1: Add the failing envelope assertion**

Insert immediately after the `users` collection loop in `check_sequence` and before `state = 394`:

```python
    for tick in range(31, 1501):
        if tick not in users:
            fail("fixture missing User tick %d" % tick)
        y, z = users[tick][1], users[tick][2]
        if not abs(y) <= 0.001 or not 2.4 <= z <= 2.6:
            fail("fixture User left envelope at tick %d: y=%s z=%s" % (tick, y, z))
```

Do not alter launch, damage, event-order, signed-spread or inherited-velocity checks.

- [ ] **Step 2: Verify deterministic RED on the old fixture**

```bash
ctest --test-dir build-predict \
  -R '^test_core_app_network_remote_input_fire_sequence$' --output-on-failure -j1
```

Expected: the two shots can pass their existing checks, but the new validator fails with:

```text
remote fire spread: fixture User left envelope at tick 121: y=-8.38190317e-09 z=2.63500094
```

This must be a real trace-envelope failure, not an intermittent `combat_damage_events=0` result.

- [ ] **Step 3: Extend only the scenario alternation**

Use this exact generator to preserve the prefix through tick 120 and emit the remaining alternating events:

```bash
python3 - <<'PY'
from pathlib import Path
path = Path("engine/tests/data/core_app_remote_fire_view_server.scenario")
lines = path.read_text(encoding="utf-8").splitlines()
prefix = lines[:-1]
assert prefix[-2:] == ["120 key s 0", "120 key w 1"]
assert lines[-1] == "1500 quit"
out = list(prefix)
for tick in range(121, 1501):
    if tick % 2:
        out.extend((f"{tick} key w 0", f"{tick} key s 1"))
    else:
        out.extend((f"{tick} key w 1", f"{tick} key s 0"))
out.append("1501 quit")
assert len(out) == 2975
path.write_text("\n".join(out) + "\n", encoding="utf-8")
PY
wc -l engine/tests/data/core_app_remote_fire_view_server.scenario
git diff --check
```

Require 2975 lines. The odd-tick events are `w=0,s=1`; even-tick events are `w=1,s=0`. The final quit is `1501 quit` because scenario quit is handled before `app_tick_level`, so `1500 quit` would leave no User record at tick 1500. Do not edit the client scenario or any C/C++ file.

- [ ] **Step 4: Run GREEN and all scenarios using the fixture**

```bash
ctest --test-dir build-predict \
  -R '^(test_core_app_network_remote_input_fire|test_core_app_network_remote_input_fire_spread|test_core_app_network_remote_input_revive|test_core_app_network_remote_input_fire_sequence)$' \
  --output-on-failure -j4
ctest --test-dir build-predict \
  -R '^(test_core_app_remote_input|test_break_combat_session|test_core_app_network_remote_input_.*)$' \
  --output-on-failure -j16
```

Expected: all four production scenarios **4/4**, related selection **16/16**. Commit with `test: keep remote fire server in range`.

### Task 2: Stress, sanitizers, documentation and delivery

**Files:**
- Modify: `docs/design/input_extended.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: deterministic fixture-envelope RED and the alternating-scenario GREEN.
- Produces: documented fixture invariant, stress/sanitizer evidence, independent review and pushed `master`.

- [ ] **Step 1: Run repeated and sanitizer verification**

```bash
for i in {1..20}; do
  ctest --test-dir build-predict \
    -R '^test_core_app_network_remote_input_fire_sequence$' --output-on-failure -j1 || exit 1
done
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-aoi-asan \
  -R '^(test_core_app_network_remote_input_fire|test_core_app_network_remote_input_fire_spread|test_core_app_network_remote_input_revive|test_core_app_network_remote_input_fire_sequence)$' \
  --output-on-failure -j4
```

Require **20/20** sequence iterations and **4/4** sanitizer production scenarios, without sanitizer/leak diagnostics.

- [ ] **Step 2: Synchronize documentation**

Document the accepted-but-expired two-shot failure, successful launch ticks 76/123, increased view waits, tick-121 z=2.63500094 and later falling positions, the tick 31–1500 envelope, exact alternating generation and unchanged production code. Record deterministic RED, related/repeated/sanitizer results without claiming production aim changes or that all timing issues are solved. Commit with `docs: record stable remote fire fixture`.

- [ ] **Step 3: Complete full verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require **684 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of root-cause evidence, envelope boundaries, exact generation, unchanged production code and remaining timing scope. Fix Critical/Important findings through failing tests before pushing.

Actual result: the full build succeeded; CTest completed **684 tests with 0 failures and 4 configuration skips in 236.03 seconds**, followed by **3/3** final contracts in 48.40 seconds. Whole-slice reviewer `agent-868` found no Critical/Important issues and one Minor stale plan predicate. The predicate was synchronized to `not abs(y) <= 0.001` in `2b748b38`; scoped re-review returned **ADDRESSED** with no new breakage and **Ready to merge: Yes**.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.
