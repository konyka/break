# Reliable Log Filtering Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The reliable per-epoch World publish path can cull each connection's view with a keep predicate, so core_app's prediction slot interest radius also works with `--world-reliable`.

**Architecture:**
- **Session layer:** a filtered variant of `break_world_session_publish_from_log` culls each epoch through the existing `break_world_session_publish_snapshot_filtered_id`. The original function becomes a NULL-filter call of it.
- **Runtime adapter:** accepts `log` together with `publish_keep` and passes the per-connection keep user on the log path.
- **core_app:** drops its radius-plus-reliable refusal and sets the same keep fields on the reliable branch.

**Tech Stack:** C11, `break_world_session`, `break_runtime_world_session`, CTest, real TLS loopback.

Spec: `docs/superpowers/specs/2026-11-30-reliable-log-filtering-design.md`.

## Global Constraints

- **New function (exact):**
  `BreakWorldSessionLogResult break_world_session_publish_from_log_filtered(BreakWorldSession *session, BreakConnectionKey connection, BreakWorldSnapshotLog *log, BreakWorldSnapshotReaderId reader, u64 level_generation, BreakWorldSnapshotEntityFilter keep, void *keep_user, u64 *out_epoch);`
  - Declare it in `engine/src/ecs/world_session.h` next to `break_world_session_publish_from_log`.
  - Behavior with `keep == NULL` is byte-identical to today's `break_world_session_publish_from_log`, which becomes a call with NULL, NULL.
  - Epoch consumption, LAGGED, resume and INVALID re-offer rules are unchanged.
  - A resumed attempt keeps the view it was built with.
- **Runtime adapter config:** `log` with `publish_keep` is now accepted. `log` with `publication` or `publish_waits_for_ack` stays rejected. `publish_keep_user_for` without `publish_keep` stays rejected. On the log path, the per-connection keep user is `publish_keep_user_for(publish_keep_ctx, key)` when set, else `publish_keep_ctx`.
- **core_app:**
  - Both `core_app_net_transport_create` and the CLI accept `--prediction-interest-radius` with `--world-reliable`. The CLI error "--prediction-interest-radius conflicts with --world-reliable" is removed, and its contract assertion becomes an accept assertion.
  - The radius stays refused with legacy publish.
  - The reliable branch of `net_world_adapter_register` sets the same three keep fields as the publication branch.
- **Unchanged paths:** publication-path behavior, single-option modes and unset-radius behavior stay byte-identical.
- **Naming:** follows the repository's existing Google-style conventions and passes `test_repo_naming_contract` and `test_core_app_naming_contract`.
- **Builds:** `build-aoi-net` (-Werror), `build-aoi-asan`, `build-aoi-tsan`. The full `build-aoi-net` ctest runs after the final commit. TSan real core_app processes keep the existing Lua longjmp limitation and are not claimed.
- **Docs:** append dated Chinese entries, never overwrite history, contain no U+FFFD. `Implementation_Status.md` entries end with 「本提交自身的远端工作流结果不在此预写。」.

---

### Task 1: Session-layer filtered log publish

**Files:**
- Modify: `engine/src/ecs/world_session.h`, `engine/src/ecs/world_session.c` (`break_world_session_publish_from_log` ~:975)
- Test: `engine/tests/test_world_session_recovery.c` (next to `world_session_publish_from_log_*`, ~:2447-2745)

**Interfaces:**
- Produces: the new function exactly as in Global Constraints.

- [ ] **Step 1: Write the failing tests.**
  - With a keep predicate, every epoch packet decodes to the connection's culled view.
  - An entity leaves and re-enters the view across epochs. A receiving `BreakWorldSession` applies every packet with `need_full_packets == 0`, and its World equals the view.
  - The full packet after LAGGED is also the culled view.
  - With `keep == NULL`, the output is byte-identical to `break_world_session_publish_from_log` on the same log.
  - An OVERLOAD resume keeps the original view.
- [ ] **Step 2: RED**, then **Step 3: implement**, then **Step 4: GREEN** in all three trees. Also run the existing `world_session_publish_from_log_*` tests and `test_world_session`.
- [ ] **Step 5: Mutations.** Each must turn a test red: ignore `keep`; advance the epoch before the attempt exists; rebuild the view on resume.
- [ ] **Step 6: Commit** `ecs: cull reliable log epochs per connection`.

### Task 2: Runtime adapter accepts log with publish_keep

**Files:**
- Modify: `engine/src/runtime/runtime_world_session.h` (config comment ~:63-96), `engine/src/runtime/runtime_world_session.c` (config validation ~:676-690, log drain ~:557-562)
- Test: `engine/tests/test_runtime_world_session.c` (next to `publish_log_*`, ~:5235-5707)

**Interfaces:**
- Consumes: Task 1's function.

- [ ] **Step 1: Write the failing tests.**
  - `log` + `publish_keep` creates successfully.
  - Two connections receive their own culled views over several epochs.
  - Rebaseline and the `publish_log_max_unacked` gate still behave as before with a keep set.
  - The existing exclusivity rules still reject `log` + `publication`, `log` + `publish_waits_for_ack`, and `publish_keep_user_for` without `publish_keep`.
  - Update `publish_log_config_is_exclusive_with_publication_and_unsupported_gates` so it no longer expects `publish_keep` to be rejected.
- [ ] **Step 2: RED**, then implement, then GREEN in the three trees.
- [ ] **Step 3: Mutations.** Each must turn a test red: pass `publish_keep_ctx` instead of the per-connection user; skip the filter on the log path.
- [ ] **Step 4: Commit** `runtime: allow per-connection culling on the reliable log path`.

### Task 3: core_app reliable interest, TLS scenario, docs

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.c` (create validation and the reliable branch of `net_world_adapter_register`), `engine/apps/core_app/core_app_net_transport.h` (config comment), `engine/apps/core_app/main.c` (remove the conflict error), `engine/tests/test_core_app_target_contract.cmake` (accept instead of reject)
- Test: `engine/tests/test_core_app_net_transport.c` (reliable plus radius), `engine/tests/test_core_app_net_client.c` and `engine/tests/test_core_app_network.cmake` (new mode `world_reliable_prediction_interest`, server args `--world-replication --world-reliable --prediction --prediction-interest-radius 5`), `engine/CMakeLists.txt` (CTest `test_core_app_network_world_reliable_prediction_interest`, labels and timeout as `test_core_app_network_world_reliable_prediction`)
- Docs: `docs/design/core_app_integration.md`, `docs/design/runtime_world_aoi_integration.md`, `docs/cross_engine/missing_capabilities.md` (dated note: reliable-path culling delivered; the 2026-11-30 refusal is withdrawn), `docs/Implementation_Status.md`, spec status line

**Interfaces:**
- Consumes: Tasks 1 and 2.

- [ ] **Step 1: Write the failing tests.**
  - The reliable plus radius transport test: three devices produce the same views as on the publication path, every epoch is in order with no gaps, and there is no NEED_FULL.
  - Rework the radius-plus-reliable refusal tests into acceptance tests.
  - Add the CLI contract accept assertion.
- [ ] **Step 2: Implement**, then GREEN.
- [ ] **Step 3: TLS scenario.** Model it on `world_prediction_interest` (two keyring devices; B moves out, in, out, in), using the reliable ACK-each-packet pattern from `world_reliable_prediction`. A must see B's slot absent and present in line with distance. Leaves and re-enters must arrive as deltas, with no tick gaps and no NEED_FULL. The networked trace must equal the offline trace. Prove RED with the filter set to keep everything (confirm `core_app` relinked), then revert.
- [ ] **Step 4: Regression.** Run all World and prediction TLS scenarios, `test_core_app_target_contract` and both naming contracts in `build-aoi-net` and `build-aoi-asan`, and `test_core_app_net_transport` in `build-aoi-tsan`.
- [ ] **Step 5: Docs, then commit** `core_app: cull prediction slots on the reliable World path and verify it over TLS`. Run the full `build-aoi-net` ctest after the commit.
