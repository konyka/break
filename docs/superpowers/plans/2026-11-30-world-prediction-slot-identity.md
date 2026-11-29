# World Prediction Slot Identity Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Each occupied prediction slot entity in the authoritative World carries the AUTH v2 `key_id` of the device that holds it, so other connections can tell which device a slot belongs to.

**Architecture:** The session layer gains a read-only accessor for an authenticated session's `key_id`. `core_app` reads it once when a slot authenticates, keeps it per slot, and writes it into a new component 10 on the slot entity under the same open-and-authenticated condition as components 7..9.

**Tech Stack:** C11, `break_session`, ECS `World`, CTest, real TLS loopback.

Spec: `docs/superpowers/specs/2026-11-30-world-prediction-slot-identity-design.md`.

## Global Constraints

- Accessor (exact): `bool break_session_manager_key_id(const BreakSessionManager *manager, BreakConnectionKey connection, u8 out_key_id[8]);` declared in the existing `BREAK_ENABLE_CRYPTO` block of `break_session.h`, next to `break_session_manager_close_key_id`. False with `out_key_id` zeroed when manager or out is NULL, the connection has no session, the session is not AUTHENTICATED, or the session has no AUTH v2 key_id (including after `close_key_id` revokes it). Out is not touched only when it is NULL.
- Component 10 `prediction_slot_identity`, u64, combined mode only (`--world-replication` and `--prediction`), registered together with 7..9, present only on the 8 slot entities. Value = the 8 key_id bytes assembled little-endian (`k[0]` lowest byte) with explicit shifts, no pointer casts. Written under the same condition as 7..9 (`prediction_open && authenticated`); otherwise 0.
- The key_id is read once per authentication in `net_sync_sessions` and stored per slot; it is cleared whenever the slot is released or closed. In builds without `BREAK_ENABLE_CRYPTO` component 10 is still registered in combined mode and always 0.
- Single-option modes: schema, epoch and bytes unchanged.
- No new CLI option; test-only seams stay behind the existing testing macros.
- Naming follows the repository's existing Google-style conventions and passes `test_repo_naming_contract` and `test_core_app_naming_contract`.
- Builds: `build-aoi-net` (Debug, -Werror, Snowflake + crypto, `CORE_APP_ENABLE_NETWORK=ON`), `build-aoi-asan`, `build-aoi-tsan`. The full `build-aoi-net` ctest runs after the final commit. TSan real core_app processes keep the existing Lua longjmp limitation and are not claimed.
- Docs append dated Chinese entries, never overwrite history, contain no U+FFFD; `Implementation_Status.md` entries end with 「本提交自身的远端工作流结果不在此预写。」.

---

### Task 1: Session key_id accessor

**Files:**
- Modify: `engine/src/network/break_session.h`, `engine/src/network/break_session.c`
- Test: `engine/tests/test_break_session.c`
- Docs: `docs/design/session_protocol.md` (dated note)

**Interfaces:**
- Produces: `break_session_manager_key_id` exactly as in Global Constraints.

- [ ] **Step 1: Failing tests** in `test_break_session.c`, reusing the AUTH v2 loopback fixture of `break_session_auth_v2_loopback_authenticates` and the keyring setup of `break_session_close_key_id_closes_only_that_identity`:
  - `break_session_key_id_reports_the_authenticated_key`: after AUTH v2 with a known key_id, the accessor returns true and the same 8 bytes.
  - `break_session_key_id_is_false_before_auth_and_for_unknown_connections`: a NEW session, an unknown connection key, a NULL manager and a NULL out all return false; a non-NULL out is all zeros afterwards (pre-fill it with 0xAA first).
  - `break_session_key_id_is_false_after_revocation`: after `break_session_manager_close_key_id` for that key, the accessor returns false and zeroes out.
- [ ] **Step 2: RED** — build `test_break_session` in `build-aoi-net`; expected compile failure (undeclared function).
- [ ] **Step 3: Implement** using the existing `find_const_entry`.
- [ ] **Step 4: GREEN** in `build-aoi-net`, `build-aoi-asan`, `build-aoi-tsan`; also compile `break_session.c` without `BREAK_ENABLE_CRYPTO` (existing crypto-off check used by earlier tasks) to show the guard is right.
- [ ] **Step 5: Mutations:** drop the AUTHENTICATED state check; skip zeroing out on false; ignore `key_id_valid`. Each must turn a test red.
- [ ] **Step 6: Commit** `network: expose the authenticated AUTH v2 key_id of a session`.

### Task 2: Component 10 on prediction slots, TLS scenarios, docs

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.c` (component 10 registration, per-slot key_id store, write, clear on release/close), `engine/apps/core_app/core_app_net_transport.h` (test view field if needed)
- Test: `engine/tests/test_core_app_net_transport.c`, `engine/tests/test_core_app_net_client.c` (client schema adds component 10 in the two prediction-slot scenarios; read and check it), `engine/tests/test_core_app_network.cmake` (report regex if the line changes)
- Docs: `docs/design/core_app_integration.md`, `docs/design/security_threat_model.md` (authenticated peers can see each other's device key_id in combined mode), `docs/cross_engine/missing_capabilities.md`, `docs/Implementation_Status.md`, spec status line

**Interfaces:**
- Consumes: `break_session_manager_key_id` (Task 1); existing `net_world_write_prediction_slot`, `net_sync_sessions`, `world_prediction_slots[]`, slot release/close paths; client `world_peer_init(peer, level, true)`, `world_prediction_read_slots`, `k_key_id` (`"coreapp1"`).

- [ ] **Step 1: Failing unit tests** in `test_core_app_net_transport.c`: component 10 registered only in combined mode and only on slot entities; two connections authenticated with different key_ids (use the keyring mode the transport tests already support, or the existing authenticate seam if it sets the key) show their own key_id as u64 in component 10; an unauthenticated slot shows 0; after close the slot shows 0 and its entity handle is unchanged. RED first.
- [ ] **Step 2: Implement** per Global Constraints. GREEN in all three trees.
- [ ] **Step 3: TLS scenarios.** In `scenario_world_prediction` and `scenario_world_reliable_prediction`, add component 10 to the slot schema and assert the occupied slot's component 10 equals `k_key_id` assembled little-endian. Prove RED by temporarily writing 0 for component 10 on the server (rebuild and confirm `core_app` was relinked), then revert.
- [ ] **Step 4: Regression.** `test_core_app_network_world`, `_world_reliable`, `_world_prediction`, `_world_reliable_prediction`, `_prediction`, `test_core_app_net_transport`, both naming contracts in `build-aoi-net`; the network scenarios and transport test in `build-aoi-asan`; transport test in `build-aoi-tsan`.
- [ ] **Step 5: Docs** (dated 2026-11-30 additions) including the security note from spec §4 and the `--psk-env` caveat (all devices share `coreapp1`, so component 10 does not distinguish them in that mode).
- [ ] **Step 6: Commit** `core_app: tag world prediction slots with the device key_id`; then the full `build-aoi-net` ctest after the commit.
