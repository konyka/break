# core_app World Prediction Bodies Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** When `--prediction` and `--world-replication` are both enabled, each connection slot's server-authoritative prediction body appears as a fixed entity in the authoritative World and reaches every connection through the existing world snapshot/delta stream.

**Architecture:** `net_world_create` creates 8 fixed slot entities after the 2 fixed objects, with components 7/8/9 registered only in the combined mode. A new `net_world_update_prediction` runs after `net_pump` and before world publication and copies each slot's prediction state into its entity. Single-option modes keep their schema, epoch and bytes unchanged.

**Tech Stack:** C11, ECS `World`, `break_world_session`, `break_prediction_session`, CTest, real TLS loopback.

Spec: `docs/superpowers/specs/2026-11-29-core-app-world-prediction-bodies-design.md`.

## Global Constraints

- Slot entities: exactly `CORE_APP_NET_MAX_CONNECTIONS` (8), created once in `net_world_create` in slot order directly after the 2 fixed objects; never created or destroyed at runtime.
- Components (combined mode only): 7 `prediction_position` i32 = state bytes 0..3 little-endian; 8 `prediction_velocity` i32 = state bytes 4..7 little-endian; 9 `prediction_slot_flags` u32, bit0 = slot has an open and authenticated prediction connection, other bits 0. The 2 fixed objects never carry 7..9; slot entities carry only 7..9.
- Write order inside `net_tick`: `net_world_update` → `net_pump` → `net_world_update_prediction` → world publication. A slot that is not both prediction-open and authenticated is written 0/0/0.
- With only one of the two options enabled: entity count stays 2, components 7..9 are not registered, schema hash and epoch are byte-identical to before.
- No new CLI option, no new public production API; test-only seams go behind `CORE_APP_NET_TRANSPORT_TESTING`.
- Naming follows the repository's existing Google-style conventions and passes both `test_repo_naming_contract` and `test_core_app_naming_contract`.
- Builds: `build-aoi-net` (Debug, -Werror, Snowflake + crypto, `CORE_APP_ENABLE_NETWORK=ON`), `build-aoi-asan`, `build-aoi-tsan`. The full `build-aoi-net` ctest runs after the final commit (archive contracts read HEAD). TSan real core_app processes keep the existing Lua longjmp limitation and are not claimed as passing.
- Docs append dated Chinese entries, never overwrite history, contain no U+FFFD; `Implementation_Status.md` entries end with 「本提交自身的远端工作流结果不在此预写。」.

---

### Task 1: Slot entities in the authoritative World

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.c` (`net_world_create`, a new `net_world_update_prediction`, `net_tick` call order, world test view fill)
- Modify: `engine/apps/core_app/core_app_net_transport.h` (test view fields; testing seams)
- Test: `engine/tests/test_core_app_net_transport.c`

**Interfaces:**
- Consumes: existing `prediction_bodies[slot]`, `prediction_open[slot]`, `core_app_prediction_step`, `net_world_create`, `core_app_net_transport_world_for_test`.
- Produces (testing only):
  - `CoreAppNetWorldTestView` gains `Entity prediction_slots[CORE_APP_NET_MAX_CONNECTIONS]` and `u32 prediction_slot_count` (0 unless combined mode).
  - `bool core_app_net_transport_prediction_open_for_test(CoreAppNetTransport *transport, u64 key);` opens prediction for an authenticated connection key.
  - `bool core_app_net_transport_prediction_apply_for_test(CoreAppNetTransport *transport, u64 key, i32 accel);` applies one input through the same `net_prediction_apply` path.
  - `void core_app_net_transport_world_prediction_sync_for_test(CoreAppNetTransport *transport);` runs `net_world_update_prediction` once.

- [ ] **Step 1: Write the failing tests** in `test_core_app_net_transport.c`, using the existing world fixture helpers (see `world_transport_two_connections_isolate_diagnostic_world_and_reopen` for how two authenticated connections are set up):
  - `world_prediction_slots_exist_only_in_combined_mode`: combined mode → `prediction_slot_count == 8`, World entity count 10, slot entities have components 7/8/9 and not 1..6, fixed objects lack 7..9; prediction-only and world-only modes → `prediction_slot_count == 0`, entity count 2 (world-only), component 7 unregistered.
  - `world_prediction_slots_mirror_each_connection_state`: two connections, open prediction on both, apply accel 3 twice on the first and -2 once on the second, sync; the slot entities' components 7/8 equal values computed locally with `core_app_prediction_step` from a zero state, component 9 equals 1 for both; all other slots are 0/0/0.
  - `world_prediction_slot_resets_on_close_and_keeps_its_handle`: after closing one connection and syncing, its slot is 0/0/0 and its `Entity` (index and generation) is unchanged; the other slot keeps its values.
- [ ] **Step 2: Build and run in `build-aoi-net`** (`cmake --build . --target test_core_app_net_transport -j2 && ./test_core_app_net_transport`). Expected: compile failure on the missing seams/fields — RED.
- [ ] **Step 3: Implement.** Register components 7..9 and create 8 slot entities in `net_world_create` only when `t->prediction && t->world_replication` (use the existing field names); store them in a new `world_prediction_slots[CORE_APP_NET_MAX_CONNECTIONS]`. Write `net_world_update_prediction` (decode state bytes little-endian with explicit byte assembly, not pointer casts). Call it in `net_tick` right after `net_pump`. Fill the test view. Add the three seams behind `CORE_APP_NET_TRANSPORT_TESTING`.
- [ ] **Step 4: Run GREEN** in `build-aoi-net`, then `test_core_app_net_transport` in `build-aoi-asan` and `build-aoi-tsan`.
- [ ] **Step 5: Mutations** (apply, rebuild, confirm a test fails, revert): skip the sync call; register 7..9 in prediction-only mode; leave a closed slot's flag at 1; write velocity into component 7.
- [ ] **Step 6: Commit** `core_app: mirror per-connection prediction bodies into the authoritative World`.

### Task 2: Real TLS loopback scenario and docs

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c` (new scenario `world_prediction`: world peer schema gains 7..9 in this scenario only)
- Modify: `engine/tests/test_core_app_network.cmake` (new mode `world_prediction`), `engine/CMakeLists.txt` (CTest `test_core_app_network_world_prediction` with the same labels as `test_core_app_network_world`)
- Modify docs: `docs/design/core_app_integration.md`, `docs/design/ecs_snapshot_replication_aoi.md`, `docs/cross_engine/missing_capabilities.md`, `docs/Implementation_Status.md`, spec status line

**Interfaces:**
- Consumes: Task 1 server behavior; existing client helpers `world_peer_init`, `world_receive_attempt`, `scenario_prediction` input sending.
- Produces: CTest `test_core_app_network_world_prediction`.

- [ ] **Step 1: Write the failing scenario.** The server starts with `--world-replication --prediction`. The client authenticates over TLS, opens world and prediction, sends a fixed input sequence (for example accel 2, 2, -1), waits until the server confirms the last input tick, keeps receiving world packets until the rebuilt World shows a slot with flag 1, then asserts: exactly one occupied slot; its position/velocity equal the locally computed `core_app_prediction_step` result; at least one delta was applied (not only fulls). Report lines follow the existing `check pass ...` style.
- [ ] **Step 2: Run** `ctest -R '^test_core_app_network_world_prediction$' --output-on-failure` against the Task 1 commit with the scenario's schema change only; if Task 1 is already correct this goes GREEN directly — then prove RED by temporarily disabling the server sync call and confirming the scenario fails, and revert.
- [ ] **Step 3: Regression.** `test_core_app_network_world`, `test_core_app_network_world_reliable`, `test_core_app_network_prediction` pass unchanged in `build-aoi-net` and `build-aoi-asan`.
- [ ] **Step 4: Docs.** Append dated sections (2026-11-29) in `core_app_integration.md` (combined mode, slot layout, write order, size measured from the scenario), `ecs_snapshot_replication_aoi.md` (fixed-slot rationale vs runtime create/destroy index reuse), `missing_capabilities.md` (the per-connection authoritative state is now visible to all connections; multi-user level simulation still missing), an `Implementation_Status.md` entry, and set the spec status to implemented with the actual tests.
- [ ] **Step 5: Commit** `core_app: verify world prediction slots over TLS and document them`; then the full `build-aoi-net` ctest after the commit.
