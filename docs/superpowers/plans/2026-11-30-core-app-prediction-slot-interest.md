# core_app Prediction Slot Interest Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** With `--prediction-interest-radius N`, each connection's World view contains the 2 fixed objects, its own prediction slot, and only the other occupied slots within N of its own position; entities entering, leaving and re-entering the view travel as deltas.

**Architecture:** A pure decision function, plus a `publish_keep` filter and a `publish_keep_user_for` hook on the existing runtime-adapter publication path. A per-connection context is held in a fixed transport array, and the filter reads only snapshot bytes.

**Tech Stack:** C11, `break_runtime_world_session` publish_keep, ECS snapshots, CTest.

Spec: `docs/superpowers/specs/2026-11-30-core-app-prediction-slot-interest-design.md`.

## Global Constraints

- CLI: `--prediction-interest-radius N`, N an integer 1..1000000. It is a CLI error unless both `--world-replication` and `--prediction` are set, and a CLI error together with `--world-reliable`. It is also refused by `core_app_net_transport_create` when `world_use_legacy_publish` is set. Unset (0) keeps today's behavior byte-identical.
- Decision function (exact): `bool core_app_prediction_slot_in_interest(u32 viewer_slot, i32 viewer_position, bool viewer_occupied, u32 other_slot, i32 other_position, bool other_occupied, u32 radius);`. It returns true when `other_slot == viewer_slot`, or when both slots are occupied and `|(i64)other_position - (i64)viewer_position| <= radius`. Otherwise false.
- View contents: the 2 fixed objects are always kept, and the viewer's own slot entity is always kept. Any other slot entity is kept only when the decision function admits it, using the snapshot's components 7 (position) and 9 (bit0 = occupied).
- The filter reads only the snapshot passed to it, never live transport state. The per-connection user returned by `publish_keep_user_for` is a fixed transport array element (no allocation) holding the viewer's slot index and, captured from the same snapshot, its position and occupancy. If a key has no slot, the hook returns a context that keeps only the fixed objects.
- The runtime publication path only (`config.publication`): the reliable log path and the legacy path are untouched.
- Naming follows the repository's existing Google-style conventions and passes `test_repo_naming_contract` and `test_core_app_naming_contract`.
- Builds: `build-aoi-net` (Debug, -Werror), `build-aoi-asan`, `build-aoi-tsan`. The full `build-aoi-net` ctest runs after the final commit. TSan real core_app processes keep the existing Lua longjmp limitation and are not claimed.
- Docs append dated Chinese entries, never overwrite history, and contain no U+FFFD. `Implementation_Status.md` entries end with 「本提交自身的远端工作流结果不在此预写。」.

---

### Task 1: Decision function, CLI option, adapter wiring

**Files:**
- Modify: `engine/apps/core_app/core_app_network.h` and `engine/apps/core_app/core_app_network.c` (the decision function, next to `core_app_prediction_step`)
- Modify: `engine/apps/core_app/core_app_net_transport.h` (`CoreAppNetTransportConfig.prediction_interest_radius`) and `engine/apps/core_app/core_app_net_transport.c` (validation in create, filter + user hook, `net_world_adapter_register`)
- Modify: `engine/apps/core_app/main.c` (option, usage line, CLI errors)
- Test: `engine/tests/test_core_app_network.c` (decision function, next to the `prediction_step_*` tests), `engine/tests/test_core_app_net_transport.c` (view contents and enter/leave/re-enter through a receiving world session), CLI error checks in `engine/tests/test_core_app_target_contract.cmake` (where the `--world-reliable requires --world-replication` error is already asserted)

**Interfaces:**
- Produces: the decision function exactly as above; the `u32 prediction_interest_radius` config field.

- [ ] **Step 1: Write the failing tests.**
  - Decision-function boundaries: difference equal to the radius; radius + 1; the viewer's own slot when unoccupied; other slot unoccupied; i32 min vs max without overflow.
  - Transport test with three authenticated connections A/B/C and radius 10. Drive positions through the existing prediction apply seam: A=0, B=5, C=100.
    - A's published view contains the fixed objects plus A and B, and not C.
    - After C moves to 8, A's next view contains C. After C moves back to 100, it does not. After C returns to 8, it contains C again.
    - Throughout, a receiving `BreakWorldSession` for A applies every packet, its `need_full_packets` stays 0, and its World snapshot equals A's view.
  - Radius 0, or unset: every connection sees all 10 entities, as before.
  - CLI errors for every combination the constraints refuse, and for out-of-range N.
- [ ] **Step 2: RED.**
- [ ] **Step 3: Implement** per the Global Constraints.
- [ ] **Step 4: GREEN** in all three trees. Also run `test_core_app_network_world`, `_world_prediction`, `_world_reliable_prediction` and `_prediction`, unchanged, in `build-aoi-net` and `build-aoi-asan`.
- [ ] **Step 5: Mutations.** Each must turn a test red:
  - `<` instead of `<=`;
  - drop the own-slot rule;
  - read the viewer position from live state instead of the snapshot;
  - set `publish_keep` on the reliable path.
- [ ] **Step 6: Commit** `core_app: publish prediction slots only within each connection's interest radius`.

### Task 2: Real TLS scenario and docs

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c` (new scenario `world-prediction-interest`), `engine/tests/test_core_app_network.cmake` (mode `world_prediction_interest`, server args `--world-replication --prediction --prediction-interest-radius 5`), `engine/CMakeLists.txt` (CTest `test_core_app_network_world_prediction_interest`, labels as `test_core_app_network_world_prediction`)
- Docs: `docs/design/core_app_integration.md`, `docs/design/runtime_world_aoi_integration.md` (dated note superseding the 2026-11-26 conclusion), `docs/cross_engine/missing_capabilities.md`, `docs/Implementation_Status.md`, spec status line

**Interfaces:**
- Consumes: Task 1.

- [ ] **Step 1: Scenario.** Two TLS clients authenticate as two devices against a keyring. Reuse the keyring setup the existing `keyring` mode uses, and add a second key. Client A stays at 0. Client B sends inputs that move it out of A's radius, back in, out again, and back in. A applies every World packet. A asserts that B's slot is absent when B is out of range and present with B's position when B is in range, that at least one leave and one re-enter happened as deltas, and that the server's NEED_FULL count for A is 0. A also asserts that its own slot is always present.
- [ ] **Step 2: RED** by temporarily making the filter keep everything (rebuild and confirm `core_app` relinked), then revert. **GREEN** in `build-aoi-net` and `build-aoi-asan`. The existing World scenarios and both naming contracts must stay unchanged.
- [ ] **Step 3: Docs.** Add dated 2026-11-30 entries. `runtime_world_aoi_integration.md` records that core_app now filters prediction slots by a 1-D interest radius on the runtime publication path. It also states that the reliable path, multi-dimensional spatial indexing and per-identity scopes remain undelivered.
- [ ] **Step 4: Commit** `core_app: verify prediction slot interest over TLS and document it`, then run the full `build-aoi-net` ctest after the commit.
