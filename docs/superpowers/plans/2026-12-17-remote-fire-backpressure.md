# Remote Fire ACK Backpressure Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Prevent the formal remote client from overflowing the server's eight-entry per-connection fire queue during bursts, without dropping input or changing wire payloads.

**Architecture:** Share one capacity constant through `break_combat_wire.h`. Before preparing a new request, count only `sent && !acknowledged` slots; stop at eight and resume after exact SHOT ACKs. Total `fire_pending`, including unsent edges, remains unchanged.

**Tech Stack:** C11, core_app remote input, BreakCombatSession, Snowflake loopback, CMake/CTest, ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-remote-fire-backpressure-design.md`.
- Use `BREAK_COMBAT_FIRE_QUEUE_CAPACITY = 8u` as the single server/client capacity value. Backpressure counts `sent && !acknowledged`, never total `fire_pending`.
- Preserve BRCF/BRCE payloads and versions, request sequences, exact ACK matching, prefix compaction, existing statistics, view gating, server combat rules, production assets and Snowflake.
- Work on authorized `master` with TDD, documentation and independent review before pushing. Do not create a PR, new worktree or force-push.

---

### Task 1: SHOT-ACK backpressure in the formal client

**Files:**
- Modify: `engine/tests/test_core_app_remote_input.c`
- Modify: `engine/src/network/break_combat_wire.h`
- Modify: `engine/src/network/break_combat_session.c`
- Modify: `engine/apps/core_app/core_app_remote_input.c`

**Interfaces:**
- Consumes: `RemoteFireSlot.sent`, `RemoteFireSlot.acknowledged`, `core_app_remote_input_prepare`, `core_app_remote_input_mark_sent`, `core_app_remote_input_acknowledge`, `shot_event`, `snapshot_two_actors` and the real `core_app_remote_revive.scenario`.
- Produces: shared `BREAK_COMBAT_FIRE_QUEUE_CAPACITY`; OK/`ready=false` with a zero request at eight sent-unacknowledged requests, then normal preparation after SHOT ACK.

- [ ] **Step 1: Add the failing burst/backpressure test**

Add `fire_burst_waits_for_shot_ack_at_server_queue_capacity` immediately after `edges_sequences_and_ack_prefix_compaction`:

```c
TEST(fire_burst_waits_for_shot_ack_at_server_queue_capacity) {
    CoreAppRemoteInput *input = core_app_remote_input_create(
        CORE_APP_TEST_DATA_DIR "/core_app_remote_revive.scenario", NULL);
    BreakCombatFireRequest request;
    CoreAppRemoteInputStats stats;
    bool ready = true;
    ASSERT_NOT_NULL(input);
    CoreAppSnapshot snapshot = snapshot_two_actors(1u, 60u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    snapshot = snapshot_two_actors(1u, 80u);
    ASSERT_EQ(core_app_remote_input_accept_snapshot(input, &snapshot), BREAK_RUNTIME_OK);
    for (u32 sequence = 1u; sequence <= 8u; ++sequence) {
        ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 80u, &request, &ready),
                  BREAK_RUNTIME_OK);
        ASSERT_TRUE(ready);
        ASSERT_EQ(request.sequence, sequence);
        ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
    }
    memset(&request, 0xa5, sizeof(request));
    ready = true;
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 80u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_FALSE(ready);
    ASSERT_TRUE(request_is_zero(&request));

    BreakCombatEvent ack = shot_event(100u, 1u, 1u);
    core_app_remote_input_acknowledge(input, &ack);
    ASSERT_EQ(core_app_remote_input_prepare(input, 1u, 1u, 80u, &request, &ready),
              BREAK_RUNTIME_OK);
    ASSERT_TRUE(ready);
    ASSERT_EQ(request.sequence, 9u);
    ASSERT_EQ(core_app_remote_input_mark_sent(input, &request), BREAK_RUNTIME_OK);
    core_app_remote_input_stats(input, &stats);
    ASSERT_EQ(stats.fire_edges, 15u);
    ASSERT_EQ(stats.fire_requests_sent, 9u);
    ASSERT_EQ(stats.fire_shot_acks, 1u);
    ASSERT_EQ(stats.fire_pending, 14u);
    core_app_remote_input_destroy(input);
}
```

Register it immediately after `edges_sequences_and_ack_prefix_compaction`. Keep the literal 8 so the old code compiles and fails behaviorally.

- [ ] **Step 2: Verify behavioral RED**

```bash
cmake --build build-predict -j16 --target test_core_app_remote_input && \
  ./build-predict/test_core_app_remote_input
```

Expected: compile/link succeeds; the new test FAILs at `ASSERT_FALSE(ready)` because sequence 9 is immediately prepared. Existing tests stay green: **26 passed, 1 failed, 27 total**.

- [ ] **Step 3: Implement shared capacity and sent-unacknowledged gating**

Add beside the other constants in `break_combat_wire.h`:

```c
#define BREAK_COMBAT_FIRE_QUEUE_CAPACITY 8u
```

In `break_combat_session.c`, remove the private `BREAK_COMBAT_QUEUE_CAPACITY` definition and use `BREAK_COMBAT_FIRE_QUEUE_CAPACITY` in `BreakCombatSlot.queue` and the full-queue check. Do not alter queue insertion or pumping.

Add immediately before `core_app_remote_input_prepare`:

```c
static u32 sent_unacknowledged_fire(const CoreAppRemoteInput *input) {
    u32 count = 0u;
    for (u32 i = 0u; i < input->fire_count; ++i) {
        if (input->fire[i].sent && !input->fire[i].acknowledged) ++count;
    }
    return count;
}
```

After the existing `if (!input->enabled) return BREAK_RUNTIME_OK;`, add:

```c
    if (sent_unacknowledged_fire(input) >= BREAK_COMBAT_FIRE_QUEUE_CAPACITY) {
        return BREAK_RUNTIME_OK;
    }
```

The function already clears the request and sets `ready=false` before this guard. Do not gate on `stats.fire_pending`, add another counter, or change ACK/compaction logic.

- [ ] **Step 4: Run GREEN and direct production regression**

```bash
cmake --build build-predict -j16 --target \
  test_core_app_remote_input test_break_combat_session
./build-predict/test_core_app_remote_input
./build-predict/test_break_combat_session
ctest --test-dir build-predict \
  -R '^test_core_app_network_remote_input_revive$' --output-on-failure -j1
```

Expected: remote-input **27/27**, combat Session **57/57**, production revive **1/1**. Commit with `remote: backpressure fire bursts with shot acks`.

### Task 2: Stress, sanitizers, documentation and delivery

**Files:**
- Modify: `docs/design/input_extended.md`
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: Task 1's shared constant and ACK-gated prepare behavior.
- Produces: documented backpressure invariant, stress/sanitizer evidence, independent review and pushed `master`.

- [ ] **Step 1: Run related, repeated and sanitizer verification**

```bash
ctest --test-dir build-predict \
  -R '^(test_core_app_remote_input|test_break_combat_session|test_core_app_network_remote_input_.*)$' \
  --output-on-failure -j16
for i in {1..20}; do
  ctest --test-dir build-predict \
    -R '^test_core_app_network_remote_input_revive$' --output-on-failure -j1 || exit 1
done
cmake --build build-aoi-asan -j16 --target \
  test_core_app_remote_input test_break_combat_session
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_core_app_remote_input
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_combat_session
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-aoi-asan \
  -R '^test_core_app_network_remote_input_revive$' --output-on-failure -j1
```

Require all related tests and **20/20** production revive iterations to pass; sanitizer remote-input **27/27**, Session **57/57**, revive **1/1**, without sanitizer/leak diagnostics.

- [ ] **Step 2: Synchronize documentation**

Document the observed eight-at-60 plus seven-at-80 burst, two free slots and five rejected requests, the sent-unacknowledged invariant, the fact that SHOT ACK follows server dequeue, unchanged `fire_pending`, zeroed/not-ready behavior and unchanged wire format. Record direct RED/GREEN, related, repeated and sanitizer evidence without claiming general rejected-shot retry or dynamic Cry validation. Commit with `docs: record remote fire backpressure`.

- [ ] **Step 3: Complete full verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require **684 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of the queue invariant, unsent-vs-sent distinction, ACK/compaction behavior, shared constant and unchanged wire format. Fix Critical/Important findings through failing tests before pushing.

Actual result: the full build succeeded. The first full CTest had two failures: `test_core_app_network_remote_input_fire_sequence` (two launches expired without damage, below the backpressure threshold) and the legacy `test_core_app_network_remote_projectile_production` (fire=1, not using the new remote-input path). Both passed in isolation. A fresh full `-j16` run then completed **684 tests with 0 failures and 4 configuration skips in 229.11 seconds**, followed by **3/3** final contracts in 48.01 seconds. Other network timing sensitivities are not declared fixed. Whole-slice reviewer `agent-864` returned **Ready to merge: Yes** with no Critical/Important/Minor findings.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.
