# Network Receive-Context Lifetime Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Eliminate the heap-use-after-free caused by freeing an identity's `send_recv` from inside a Snowflake callback while later send contexts in the same driver step still reference it.

**Architecture:** Callbacks only record identity state. The existing post-`SnowNetThreadStep` close-processing pass releases every closing or retired identity after Snowflake has finished the current send-pipe drain and connection cleanup; reactor destruction remains the final fallback. No Snowflake source or public adapter API changes.

**Tech Stack:** C11, Snowflake, `break_net_adapter`, CTest, ASan+UBSan, TSan.

## Global Constraints

- Work directly on master; do not push until the final rebased HEAD passes the full `build-aoi-net` suite.
- Preserve STEP and THREAD drive modes and all TLS/plaintext behavior.
- Do not modify `/home/timeshift/opensource/snowflake-pin`; fix ownership timing in this repository.
- Reproduce the original ASan failure before changing code and retain the stack as evidence.
- No public production test hooks. Existing `BREAK_NET_TESTING` seams are allowed.
- Naming follows the current repository and Google style; prohibited legacy/domain terms are not introduced.
- Update stale comments and versioned Chinese documentation; do not claim Windows/TSan process verification that the environment cannot run.

## Evidence And Root Cause

On the unmodified tree, `ASAN_OPTIONS=detect_leaks=1 ctest -R '^test_core_app_network_world_reliable$' --output-on-failure` in `build-aoi-asan` failed on the first reproduction run. `NtDrainSendQueue` called `SnowSendContextUid` for a later send after `break_net_on_closed` → `break_net_identity_mark_closed` → `break_net_identity_release_if_drained` → `SnowRecvContextFree` had freed the shared 192-byte receive context. The allocation originated in `break_net_on_new_connection`.

`pending_send_count == 0` is not proof that no send context references `send_recv`: send-drained and close callbacks run inside Snowflake's send processing, and closing a connection does not issue a drained callback for every queued context. The existing retired-identity path already defers cleanup until after the driver step. Extend that timing to normal closed identities and release regardless of the unreliable counter once the step has finished.

---

### Task 1: Defer receive-context release until the driver step finishes

**Files:**
- Modify: `engine/src/network/break_net_adapter.c` (identity lifecycle helpers and `break_net_process_server_closes`)
- Modify: `engine/tests/test_break_net_adapter.c` (lifecycle regression name/assertions through the existing test seam)
- Modify: `docs/design/session_protocol.md` (dated lifecycle note)
- Modify: `docs/Implementation_Status.md` (append a Chinese delivery/verification entry)

**Interfaces:**
- Consumes: existing `break_net_identity_mark_closed`, `break_net_identity_mark_send_drained`, `break_net_identity_abort`, `break_net_process_server_closes`, and `break_net_reactor_pending_send_close_contract_for_test`.
- Produces: no new public API. The testing contract returns true only when the context survives both callbacks and is released by the post-step pass.

- [ ] **Step 1: Run the original scenario and save the RED evidence**

Run from `build-aoi-asan`:

```bash
ASAN_OPTIONS=detect_leaks=1 ctest -R '^test_core_app_network_world_reliable$' --output-on-failure
```

Expected before the fix: an ASan heap-use-after-free in `SnowRecvContextUid` / `NtDrainSendQueue`, freed by `break_net_identity_release_if_drained`. If the intermittent scenario passes, repeat up to 12 times and retain the first complete failure; do not treat a passing run as a fix.

- [ ] **Step 2: Make the deterministic lifecycle test fail**

Keep the existing test entry point but strengthen `break_net_reactor_pending_send_close_contract_for_test` so it checks survival after *both* callbacks before invoking the post-step pass:

```c
identity->pending_send_count = 1u;
break_net_identity_mark_closed(identity);
break_net_identity_mark_send_drained(identity);
deferred = identity->valid && identity->send_recv != NULL;
platform_mutex_unlock(&reactor->queue_mutex);
break_net_process_server_closes(reactor, NULL);
released = !identity->valid && identity->send_recv == NULL;
return deferred && released;
```

The implementation may move the post-step call into a small testing-only wrapper if needed, but must not hold `queue_mutex` when calling `break_net_process_server_closes`, which takes that lock itself. Rename the test to `break_net_adapter_close_releases_recv_context_only_after_the_driver_step` and register that name.

Run in `build-aoi-net`:

```bash
cmake --build . --target test_break_net_adapter -j2
./test_break_net_adapter
```

Expected RED: `deferred` is false because `break_net_identity_mark_send_drained` currently releases the identity inside the callback.

- [ ] **Step 3: Implement the single lifecycle fix**

Change the callback helpers so they only mutate state:

```c
static void break_net_identity_mark_closed(BreakNetConnectionIdentity *identity)
{
    if (identity != NULL) identity->closing = true;
}

static void break_net_identity_mark_send_drained(BreakNetConnectionIdentity *identity)
{
    if (identity != NULL) identity->pending_send_count = 0u;
}
```

Remove `break_net_identity_release_if_drained` and its forward declaration. In `break_net_process_server_closes`, release every closing identity, including retired identities, before handling new close requests:

```c
if (identity->valid && identity->closing) {
    break_net_identity_abort(identity);
    continue;
}
```

Do this only in the post-`SnowNetThreadStep` function, never in `break_net_on_closed` or `break_net_on_send_drained`. Update the identity and process-close comments to state the actual invariant: a closing identity's Snow objects live until the current driver step has returned; `pending_send_count` no longer gates release. Keep allocation-failure aborts and the reactor-destroy sweep unchanged.

- [ ] **Step 4: Verify deterministic GREEN and the original scenario**

Run `test_break_net_adapter`, `test_break_session`, and `test_core_app_net_transport` in `build-aoi-net`, `build-aoi-asan`, and `build-aoi-tsan`. Run the real world-reliable process test once in `build-aoi-net` and 20 times in `build-aoi-asan`:

```bash
for i in $(seq 1 20); do
  ASAN_OPTIONS=detect_leaks=1 ctest -R '^test_core_app_network_world_reliable$' --output-on-failure || exit 1
done
```

Expected: all targeted tests pass; 20/20 real ASan runs have no use-after-free or leak report. Do not claim the TSan process scenario passes while the existing Lua longjmp limitation remains.

- [ ] **Step 5: Prove the regression test catches the old timing**

Temporarily restore an immediate `break_net_identity_abort(identity)` when a closing identity's send count reaches zero in `break_net_identity_mark_send_drained`. Rebuild and run `test_break_net_adapter`; the deterministic test must fail because the identity disappears before the post-step pass. Revert the mutation and rerun normal and ASan targeted tests to confirm GREEN.

- [ ] **Step 6: Commit, review, rebase, run the full suite, and push**

Commit the implementation with `network: release closed connection contexts after the driver step`, then append the dated documentation entry with `docs: record post-step connection context release`. Perform an independent task review covering STEP/THREAD, TLS, retired identities, close-after-flush, and reactor destruction. After a clean review, fetch and rebase `origin/master`, resolve conflicts without dropping either side's documentation, and run:

```bash
cmake --build build-aoi-net -j2
ctest --test-dir build-aoi-net --output-on-failure -j2
```

Expected: the full suite has zero failures, with only existing conditional skips. Push the resulting HEAD to `origin/master` and confirm `git status --short` is empty and local HEAD equals `origin/master`.
