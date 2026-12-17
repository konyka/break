# Remote Fire ACK Backpressure Design

**Date:** 2026-12-17
**Status:** Selected for a bounded TDD bug-fix slice under the continuing CryENGINE parity goal

## Observed failure and root cause

A full `-j16` CTest run failed `test_core_app_network_remote_input_revive` with server=0 and client=1. The client exited with 15 fire edges/requests, only 10 SHOT ACKs and five pending requests; the server reported `accepted=10 rejected=5`, 10 launches/impacts and `session_handler_failed=5`. The target remained at health 30 and no death/revive occurred. The isolated test passed, so this required a mechanism-level investigation rather than a retry-only conclusion.

The server has `BREAK_COMBAT_QUEUE_CAPACITY = 8` per authenticated connection. The revive scenario queues eight fire edges at client tick 60 and seven at tick 80. Under load, only two of the first eight had been pumped when the second batch arrived: two free slots accepted two more, and the remaining five were rejected. The client has no rejection notice or retry path, leaving exactly five requests permanently pending. This arithmetic explains every observed counter; projectile geometry and the Lua table changes in the preceding slice are not involved.

## Approaches

### A. Bound sent-unacknowledged requests with SHOT ACK backpressure (selected)

Expose the existing per-connection queue capacity as `BREAK_COMBAT_FIRE_QUEUE_CAPACITY = 8` in `break_combat_wire.h` and use that single constant in the server and formal client. Before preparing a new request, the client counts only slots with `sent && !acknowledged`. At eight it returns `BREAK_RUNTIME_OK` with `ready=false`; after a SHOT ACK it resumes the next unsent sequence.

Every server-queue entry is dequeued before its SHOT event can be acknowledged by the client. Thus an ACK proves a server queue slot was released before the client sends another request. Limiting sent-unacknowledged requests to eight therefore prevents this overflow without depending on timing.

### B. Increase the server queue

A larger fixed queue would hide this scenario's current size but preserve the same failure at a larger burst and change the existing rejection/memory contract. Rejected.

### C. Spread or retry the test scenario

Longer delays remain scheduler-dependent and do not protect the formal client from real input bursts. Retrying a full-suite failure without changing the sender would leave the production defect in place. Rejected.

## Contract

- Add `#define BREAK_COMBAT_FIRE_QUEUE_CAPACITY 8u` beside the existing combat wire constants. Replace the server's private capacity macro with this shared value; server queue behavior and rejection behavior for other causes stay unchanged.
- Add a small client helper that counts `sent && !acknowledged` in the existing `RemoteFireSlot` array. Do not add another state counter that could diverge during prefix compaction.
- `core_app_remote_input_prepare` returns OK with zeroed request and `ready=false` when that count reaches eight, before selecting an unsent slot. Existing initial output clearing is retained.
- `fire_pending` keeps its current meaning: all local fire edges not yet acknowledged, including unsent edges. It must not be used as the backpressure count, or an initial burst larger than eight would deadlock before anything could be sent.
- Sequence allocation, repeated prepare-before-send behavior, prefix compaction, exact SHOT ACK matching, quit completion, view gating and all existing statistics remain unchanged. Backpressure is not a view wait and adds no trace field.
- No fire edge is dropped and no rejection is fabricated. The existing `remote_pump_input` loop simply stops when `ready=false`; later SHOT ACK processing permits the next sequence.
- BRCF/BRCE payloads, protocol versions, Snowflake transport, server weapon/combat rules and production assets do not change. This is reliability work on Break's protocol, not a claim of new dynamic Cry behavior.

## TDD and verification

1. Add `fire_burst_waits_for_shot_ack_at_server_queue_capacity` to `test_core_app_remote_input.c`, using the real 15-edge revive scenario and snapshots at ticks 60 and 80. Prepare/mark sequences 1–8, require sequence 9 to return OK/`ready=false` with a zeroed request, ACK sequence 1, then require sequence 9 to prepare successfully with pending=14. Use the literal capacity 8 in the test so the old implementation compiles and fails behaviorally before production changes.
2. Run the component test before implementation: the new test must FAIL because sequence 9 is immediately ready; the existing 26 tests remain green. After implementing the shared constant and sent-unacknowledged guard, require remote-input **27/27**, combat Session **57/57** and the real production revive CTest **1/1**.
3. Run related remote-input/fire/revive CTest, 20 consecutive production revive iterations, and Snowflake+ASan+UBSan for remote-input, combat Session and the production revive loopback with no sanitizer/leak diagnostics.
4. Run the complete ordinary build and CTest: **684 tests, 0 failures, 4 configuration skips**, then **3/3** final contracts. Obtain independent review of the queue invariant, unsent-vs-sent distinction, ACK/compaction behavior, constant sharing and unchanged wire format before pushing `master`.

## Documentation and scope limits

Update `input_extended.md`, `items_weapons.md`, `online_session_network.md`, `core_app_integration.md`, `cryengine_parity.md` and `Implementation_Status.md` with the observed 8+7/2 arithmetic, the exact backpressure invariant and direct evidence. Do not claim that every possible network timing issue, rejected-shot retry, dynamic Cry comparison, cross-machine case or native Windows/macOS path is covered. The overall CryENGINE parity goal remains active.
