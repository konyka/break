# Remote Fire Sequence Fixture Timing Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Make `test_core_app_network_remote_input_fire_sequence` exercise its own contract on every run by moving the second client fire edge from tick 80 to tick 90 in its fixture.

**Architecture:** Change one test fixture line pair. The checker, its CMake driver, the shared server scenario, the bindings, CMake registration and all production code stay unchanged, so the test's assertions are not relaxed.

**Tech Stack:** core_app scenario text, CMake/CTest, Python trace checker, Snowflake TLS loopback.

## Global Constraints

- Implement `docs/superpowers/specs/2026-12-20-remote-fire-sequence-fixture-design.md`.
- Work from `/home/timeshift/opensource/break` on authorized `master`; no new worktree, PR, force-push or dependency.
- Only `engine/tests/data/core_app_remote_fire_sequence.scenario` may change under `engine/`. Do not edit the checker `engine/tests/test_core_app_remote_fire_spread.py`, the driver `engine/tests/test_core_app_remote_input_fire.cmake`, the launcher, the shared server scenario `engine/tests/data/core_app_remote_fire_view_server.scenario`, the bindings, any CMake file, or any production source.
- The tick-55 mouse move, the tick-60 first edge and the tick-400 quit stay exactly as they are.
- Do not relax any assertion: two distinct authoritative launch ticks, an idle tick between them, the eight-event order, the seeded spread values and the inherited velocity all remain required.
- Use `build-predict` for the registered test. Use distinct work directories under `build-predict/` for repeated runs and delete them afterwards.
- Do not claim a full gate, review or delivery in this task.

## File structure

- `engine/tests/data/core_app_remote_fire_sequence.scenario`: the only production-side file changed, a test fixture.
- `docs/superpowers/plans/2026-12-20-remote-fire-sequence-fixture.md`: this plan's execution record.
- Dated documentation that names the tick-60/tick-80 edges: updated in Task 2.

---

### Task 1: Fixture timing fix

**Files:**
- Modify: `engine/tests/data/core_app_remote_fire_sequence.scenario`

**Interfaces:**
- Consumes: the registered CTest `test_core_app_network_remote_input_fire_sequence`, the checker `engine/tests/test_core_app_remote_fire_spread.py`, the driver `engine/tests/test_core_app_remote_input_fire.cmake`.
- Produces: a fixture whose two fire edges are applied in different presented frames; no change to any assertion, driver, registration or production source.

- [ ] **Step 1: Record the RED evidence**

RED exists before any change: with the committed fixture the registered test fails intermittently, and eight captured failing traces make the checker exit 1 while one captured passing trace exits 0. Record in the report the commands and the first line of checker output for at least one captured failing trace, for example:

```bash
/home/timeshift/.local/bin/python3.11 engine/tests/test_core_app_remote_fire_spread.py \
  /tmp/pitch-seq-load/keep/fail-w1-1/server.trace \
  /tmp/pitch-seq-load/keep/fail-w1-1/production.trace --sequence
```

Expected: exit 1 with `remote fire spread: missing or out-of-order event: event=network_client_combat kind=damage event_id=3`. If those saved traces are absent, reproduce RED by running the registered test repeatedly until it fails and copy that run's `server.trace` and `production.trace` from `build-predict/core_app_network_remote_input_fire_sequence/` before changing the fixture.

- [ ] **Step 2: Apply the fixture edit**

Replace the full content of `engine/tests/data/core_app_remote_fire_sequence.scenario` with exactly:

```text
core-app-scenario 1
seed 1
fixed-dt-ns 16666667
55 mouse-move -8.3859663759487297 0
60 key mouse-left 1
60 key mouse-left 0
90 key mouse-left 1
90 key mouse-left 0
400 quit
```

`git diff` must show exactly two changed lines: `80 key mouse-left 1` and `80 key mouse-left 0` become tick 90.

- [ ] **Step 3: Run the registered test repeatedly**

```bash
cd /home/timeshift/opensource/break
cmake --build build-predict -j16 --target core_app
for i in $(seq 1 60); do
  ctest --test-dir build-predict -R '^test_core_app_network_remote_input_fire_sequence$' \
    --output-on-failure || exit 1
done
```

Expected: 60 of 60 pass. Then run 36 times with three parallel workers using distinct work directories, each run invoking the same driver with `-DWORK_DIR=build-predict/_pitch_seq_fix_<worker>_<index>`:

```bash
cd /home/timeshift/opensource/break
for w in 1 2 3; do
  for i in $(seq 1 12); do
    cmake -DCORE_APP=build-predict/core_app -DASSET_DIR=engine/assets/core_app \
      -DSERVER_SCENARIO=engine/tests/data/core_app_remote_fire_view_server.scenario \
      -DSCENARIO=engine/tests/data/core_app_remote_fire_sequence.scenario \
      -DBINDINGS=engine/tests/data/core_app_remote_fire.bindings \
      -DWORK_DIR=build-predict/_pitch_seq_fix_${w}_${i} \
      -DTLS_CERT=/home/timeshift/opensource/snowflake-pin/tests/common/fixtures/ssl/snow_test_cert.pem \
      -DTLS_KEY=/home/timeshift/opensource/snowflake-pin/tests/common/fixtures/ssl/snow_test_key.pem \
      -DSERVER_SPREAD=1 -DEXPECT_SPREAD_SEQUENCE=1 -DPYTHON=/home/timeshift/.local/bin/python3.11 \
      -P engine/tests/test_core_app_remote_input_fire.cmake || echo "FAIL ${w}_${i}"
  done &
done
wait
```

Expected: 36 of 36 pass and no `FAIL` line. Then check every parallel run's trace: the two sends must carry different `view_tick` values.

```bash
for d in build-predict/_pitch_seq_fix_*; do
  echo "$d: $(grep -E 'event=network_client_fire phase=send' "$d/production.trace" \
    | sed -E 's/.*sequence=([0-9]+).*view_tick=([0-9]+).*/\1@\2/' | tr '\n' ' ')"
done
```

Expected: every line shows two sends with different view ticks, for example `1@74 2@98`. Then remove every `build-predict/_pitch_seq_fix_*` directory:

```bash
rm -rf build-predict/_pitch_seq_fix_*
```

- [ ] **Step 4: Run the sibling tests that share the server scenario**

```bash
ctest --test-dir build-predict --output-on-failure \
  -R '^(test_core_app_network_remote_input_fire|test_core_app_network_remote_input_fire_spread|test_core_app_network_remote_input_revive|test_core_app_network_remote_projectile_production)$'
ctest --test-dir build-predict -N | tail -1
```

Expected: 4 of 4 pass and `Total Tests: 684`.

- [ ] **Step 5: Commit the fixture change**

```bash
git add engine/tests/data/core_app_remote_fire_sequence.scenario
git commit -m "test: separate the remote fire sequence edges"
git status --short
```

The commit must contain exactly one file and the working tree must be clean.

### Task 2: Documentation, review and delivery

**Files:**
- Modify: `docs/superpowers/plans/2026-12-20-remote-fire-sequence-fixture.md`
- Modify: `docs/design/items_weapons.md` (the 2026-12-17 section that describes the sequence test as two clicks at ticks 60/80, near line 518), `docs/design/cryengine_parity.md` (the `CRY-NETWORK-REMOTE-SPREAD-SEQUENCE-001` entry near line 939) and `docs/Implementation_Status.md` (the 2026-12-17 sequence entry near line 17388). Leave the REVIVE entries alone: their tick-60/tick-80 batches belong to a different test and stay as history.

**Interfaces:**
- Consumes: the Task 1 commit and its executed evidence.
- Produces: current documentation, independent review, the complete gate and verified remote `master`.

- [ ] **Step 1: Update the documentation with executed evidence**

In each listed document, append a dated note that the sequence fixture's second edge moved from tick 80 to tick 90, state the measured pass counts from Task 1, and state that no assertion was relaxed and no production code changed. Preserve the dated history of the earlier statements instead of rewriting them. Do not claim a complete gate, review or delivery. Commit with `docs: record remote fire sequence fixture timing`.

- [ ] **Step 2: Obtain an independent review**

Dispatch a fresh `coder` reviewer with the design, this plan and the diff from `54a2b0c82107aa6faa6ace4b991fcd58fade8ab7` to HEAD. Ask it to verify that only the fixture changed, that no assertion or driver was relaxed, that the executed evidence supports the change, and that the documentation matches the code. Resolve any Critical/Important with a failing test before continuing.

- [ ] **Step 3: Run the complete gate on the exact final HEAD**

```bash
git status --short
git diff --check
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j3
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Capture complete output and exit codes. The current expectation is **684 registered, 0 failures, 4 configuration skips**, then **3/3** contracts. Report the actual result, including any timing-sensitive failure, rather than forcing the expected count. Do not substitute an isolated retry for a green full run.

- [ ] **Step 4: Push and verify remote identity**

```bash
git fetch origin
git status --short
git rev-list --left-right --count HEAD...origin/master
git push origin master
git fetch origin
git status --short
git rev-parse HEAD
git rev-parse origin/master
git rev-list --left-right --count HEAD...origin/master
```

Require a clean tree, identical local/remote SHA and left/right **0 0**. Do not mark the overall CryENGINE parity goal complete.
