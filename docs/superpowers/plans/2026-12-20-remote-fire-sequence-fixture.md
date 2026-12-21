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

- `engine/tests/data/core_app_remote_fire_sequence.scenario`: the only file changed under `engine/`, a test fixture; no production code changed.
- `docs/superpowers/plans/2026-12-20-remote-fire-sequence-fixture.md`: this plan's execution record.
- Dated documentation that names the tick-60/tick-80 edges: updated in Task 2.

---

### Task 1: Fixture timing fix

**Files:**
- Modify: `engine/tests/data/core_app_remote_fire_sequence.scenario`

**Interfaces:**
- Consumes: the registered CTest `test_core_app_network_remote_input_fire_sequence`, the checker `engine/tests/test_core_app_remote_fire_spread.py`, the driver `engine/tests/test_core_app_remote_input_fire.cmake`.
- Produces: a fixture whose two fire edges are applied in different presented frames; no change to any assertion, driver, registration or production source.

- [x] **Step 1: Record the RED evidence**

  Actual result: the saved traces were present, so no reproduction was needed. The checker exits 1 on all eight captured failing traces (`fail-w1-1`, `fail-w1-3`, `fail-w1-4`, `fail-w2-11`, `fail-w2-12`, `fail-w3-1`, `fail-w3-8`, `fail-w3-12`) with first line `remote fire spread: missing or out-of-order event: event=network_client_combat kind=damage event_id=3 ...`, and exits 0 on the captured passing trace `/tmp/pitch-seq-fail/pass-run-30`. The failing run `fail-w1-1` sent both requests with `view_tick=82` (`1@82 2@82`); the passing run sent `1@77 2@87`.

RED exists before any change: with the committed fixture the registered test fails intermittently, and eight captured failing traces make the checker exit 1 while one captured passing trace exits 0. Record in the report the commands and the first line of checker output for at least one captured failing trace, for example:

```bash
/home/timeshift/.local/bin/python3.11 engine/tests/test_core_app_remote_fire_spread.py \
  /tmp/pitch-seq-load/keep/fail-w1-1/server.trace \
  /tmp/pitch-seq-load/keep/fail-w1-1/production.trace --sequence
```

Expected: exit 1 with `remote fire spread: missing or out-of-order event: event=network_client_combat kind=damage event_id=3`. If those saved traces are absent, reproduce RED by running the registered test repeatedly until it fails and copy that run's `server.trace` and `production.trace` from `build-predict/core_app_network_remote_input_fire_sequence/` before changing the fixture.

- [x] **Step 2: Apply the fixture edit**

  Actual result: `git diff` showed exactly two changed lines, `80 key mouse-left 1` and `80 key mouse-left 0` becoming `90 key mouse-left 1` and `90 key mouse-left 0` (`2 insertions(+), 2 deletions(-)`). The tick-55 mouse move, the tick-60 first edge and the tick-400 quit are unchanged.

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

- [x] **Step 3: Run the registered test repeatedly**

  Actual result: 60 of 60 sequential runs passed (about 2.75 s each, about 166 s in total). 36 of 36 runs with three parallel workers passed with no `FAIL` line (about 32 s in total); a hand re-check of all 36 saved trace pairs gave `checker_failures=0 same_or_wrong_count=0 distinct_ok=36`. Every one of the 36 parallel runs sent its two requests with different `view_tick` values (first send 60–88, second send 90–101); the smallest gap was 9 ticks (`1@81 2@90`). All `build-predict/_pitch_seq_fix_*` directories were removed afterwards.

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

- [x] **Step 4: Run the sibling tests that share the server scenario**

  Actual result: 4 of 4 passed (`test_core_app_network_remote_input_fire` 2.75 s, `test_core_app_network_remote_input_fire_spread` 2.75 s, `test_core_app_network_remote_input_revive` 2.76 s, `test_core_app_network_remote_projectile_production` 0.28 s), `100% tests passed, 0 tests failed out of 4`. Registration count: `Total Tests: 684`.

```bash
ctest --test-dir build-predict --output-on-failure \
  -R '^(test_core_app_network_remote_input_fire|test_core_app_network_remote_input_fire_spread|test_core_app_network_remote_input_revive|test_core_app_network_remote_projectile_production)$'
ctest --test-dir build-predict -N | tail -1
```

Expected: 4 of 4 pass and `Total Tests: 684`.

- [x] **Step 5: Commit the fixture change**

  Actual result: commit `19723c6c72b3ebe9db1c5f638f33721aed13697f` (`test: separate the remote fire sequence edges`) contains exactly one file, `engine/tests/data/core_app_remote_fire_sequence.scenario`, and the working tree was clean afterwards. `git diff HEAD^ HEAD -- engine/tests/test_core_app_remote_fire_spread.py engine/tests/test_core_app_remote_input_fire.cmake engine/tests/data/core_app_remote_fire_view_server.scenario engine/CMakeLists.txt` is empty.

```bash
git add engine/tests/data/core_app_remote_fire_sequence.scenario
git commit -m "test: separate the remote fire sequence edges"
git status --short
```

The commit must contain exactly one file and the working tree must be clean.

### Task 2: Documentation, review and delivery

**Files:**
- Modify: `docs/superpowers/plans/2026-12-20-remote-fire-sequence-fixture.md`
- Modify: `docs/design/items_weapons.md` (the 2026-12-17 section that describes the sequence test as two clicks at ticks 60/80, near line 518), `docs/design/cryengine_parity.md` (the `CRY-NETWORK-REMOTE-SPREAD-SEQUENCE-001` entry near line 939) and `docs/Implementation_Status.md` (the 2026-12-17 sequence entry near line 17388). Leave the REVIVE entries alone: their tick-60/tick-80 batches belong to a different test and stay as history. `docs/design/core_app_integration.md` (the 2026-12-17 section `连续远端散布序列`, near line 3220) was added after the whole-slice review found it still stated the old spacing.

**Interfaces:**
- Consumes: the Task 1 commit and its executed evidence.
- Produces: current documentation, independent review, the complete gate and verified remote `master`.

- [x] **Step 1: Update the documentation with executed evidence**

  Actual result: a new final section was appended to `docs/design/items_weapons.md`, `docs/design/cryengine_parity.md` and `docs/Implementation_Status.md` stating the tick-80 to tick-90 move, the Task 1 measured counts (60/60 sequential, 36/36 with three workers with distinct `view_tick` in all 36, 4/4 siblings, 684 registered), that no assertion was relaxed and no production code changed, the reason the old spacing failed, the residual coalescing risk and the one-fixture scope. The dated 2026-12-17 statements and the REVIVE entries were left as history. At that commit the slice-level independent review, the complete gate and the remote delivery had not been executed and were not claimed; Steps 2 and 3 below record what was executed afterwards, and the remote delivery is still not executed.

In each listed document, append a dated note that the sequence fixture's second edge moved from tick 80 to tick 90, state the measured pass counts from Task 1, and state that no assertion was relaxed and no production code changed. Preserve the dated history of the earlier statements instead of rewriting them. Do not claim a complete gate, review or delivery. Commit with `docs: record remote fire sequence fixture timing`.

- [x] **Step 2: Obtain an independent review**

  Actual result: a fresh independent reviewer returned Ready to merge: Yes with no Critical/Important and six Minors; Minors 1–3 (the fourth document, the phase attribution, the plan wording) are fixed by this commit; Minor 4 (the post-change residual rate is bounded only from above at 0 of 96 runs) is reported in the handoff; Minors 5–6 (second-shot inherited velocity is zero in most passing runs, a pre-existing condition; the design's offset sign convention differs from the reviewer's recomputation while the magnitudes agree) stay deferred.

Dispatch a fresh `coder` reviewer with the design, this plan and the diff from `54a2b0c82107aa6faa6ace4b991fcd58fade8ab7` to HEAD. Ask it to verify that only the fixture changed, that no assertion or driver was relaxed, that the executed evidence supports the change, and that the documentation matches the code. Resolve any Critical/Important with a failing test before continuing.

- [x] **Step 3: Run the complete gate on the exact final HEAD**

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

Actual result on the reviewed HEAD `6864fd19fdbb21a98f887288d2e51e459347ac76`, before this record: build exit 0; unfiltered CTest **100% tests passed, 0 tests failed out of 684 (503.94 seconds, `-j3`)**, with the four configuration skips `test_d3d12_dependency_gate`, `test_core_app_nm_missing`, `test_core_app_nm_unsupported` and `test_core_app_nm_symbol_missing_unsupported`; `test_core_app_network_remote_input_fire_sequence` passed in 2.47 seconds and `test_core_app_network_identity_directory_concurrent` passed in 32.78 seconds; contracts **3/3 PASS (56.04 seconds)**; HEAD unchanged and tree clean. This record changes the documentation HEAD; the complete gate is repeated on the resulting commit before the push, and that repeated result is recorded outside this file.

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
