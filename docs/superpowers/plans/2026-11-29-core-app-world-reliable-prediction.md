# core_app Reliable World With Prediction Slots Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Cover `--world-replication --world-reliable --prediction` with a real TLS loopback scenario so the reliable publication path is proven to carry the per-connection prediction slot entities.

**Architecture:** The prediction slots (spec `docs/superpowers/specs/2026-11-29-core-app-world-prediction-bodies-design.md`) are written by `net_world_update_prediction` before both publication paths; `net_world_publish_reliable` builds every tick's snapshot from the same authoritative World. Only test coverage and docs are missing. A new client scenario applies every reliable World packet into its World, ACKs each one, sends prediction inputs, and checks both the reliable ordering rules and slot convergence.

**Tech Stack:** C11, CTest, real TLS loopback (`test_core_app_net_client`, `test_core_app_network.cmake`).

## Global Constraints

- No production code change is expected. If the scenario exposes a production defect, stop and report it instead of patching around it in the test.
- The existing `world`, `world_reliable`, `world_prediction` and `prediction` modes keep their client behavior and their CMake assertions unchanged.
- The client World schema includes components 7..9 only in scenarios whose server runs with `--prediction` and `--world-replication`.
- Reliable rules the new scenario must hold: no target tick skipped between consecutive packets, every delta's base equals the previous packet's target, at least one delta.
- Slot rule: exactly one occupied slot; its position/velocity equal `core_app_prediction_step` applied to the fixed inputs {2, 2, -1} from rest (position 9, velocity 3); a slot left at position 0 fails.
- Naming follows the repository's existing Google-style conventions and passes `test_repo_naming_contract` and `test_core_app_naming_contract`.
- Builds: `build-aoi-net` (Debug, -Werror, Snowflake + crypto, `CORE_APP_ENABLE_NETWORK=ON`) and `build-aoi-asan`. The full `build-aoi-net` ctest runs after the final commit. TSan real core_app processes keep the existing Lua longjmp limitation and are not claimed.
- Docs append dated Chinese entries, never overwrite history, contain no U+FFFD; `Implementation_Status.md` entries end with 「本提交自身的远端工作流结果不在此预写。」.

---

### Task 1: Reliable World prediction scenario, CTest and docs

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c` (new scenario `world-reliable-prediction`, usage text, dispatch)
- Modify: `engine/tests/test_core_app_network.cmake` (new `MODE=world_reliable_prediction`: header comment, client mode mapping, server args `--world-replication --world-reliable --prediction`, assertion block, default-off guards updated so this mode is allowed to emit World and prediction statistics)
- Modify: `engine/CMakeLists.txt` (CTest `test_core_app_network_world_reliable_prediction`, same labels and timeout as `test_core_app_network_world_reliable`)
- Modify docs: `docs/design/core_app_integration.md`, `docs/cross_engine/missing_capabilities.md` (remove the "no test for reliable + prediction" gap in a dated note), `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: existing client helpers `world_peer_init(peer, level, with_slot_schema)`, `world_receive_attempt`, `world_send_control`, `world_prediction_read_slots`, `prediction_send_batch`, `prediction_wait_tick`, `check_welcome`, and the reliable checks in `scenario_world_reliable`.
- Produces: CTest `test_core_app_network_world_reliable_prediction` and report lines `world_reliable_prediction packets=... full=... delta=... gaps=0 broken_chain=0 occupied=1 position=... velocity=... expected_position=... expected_velocity=...`.

- [ ] **Step 1: Write the scenario.** Authenticate over TLS, init the World peer with the slot schema, then loop: receive and apply each reliable packet with `world_receive_attempt`, check its tick follows the previous one and that a delta builds on the previous target, ACK it with `world_send_control`. After the first full, send the three prediction inputs and wait for the server snapshot of the last one. Keep reading until the slot converges to the locally computed 9/3, with a packet cap. Assert exactly one occupied slot, convergence, zero gaps, zero broken chains, at least one delta.
- [ ] **Step 2: Add the CMake mode and CTest.** The assertions mirror the `world_reliable` block (one authenticated peer, `reliable=1`, `reliable_published` at least the packet count) plus the `world_prediction` slot checks (converged values equal, position not 0) and `network_prediction_stats` `applied=3 rejected=0 apply_failed=0`, and the non-network trace equals the offline trace.
- [ ] **Step 3: Prove RED.** Temporarily disable the `net_world_update_prediction(t)` call in `net_tick` (for example `if (0)`, so `-Werror` still compiles; deleting the call makes the function unused and the build silently keeps the old binary), rebuild, and confirm the new CTest fails on the slot assertion. Revert.
- [ ] **Step 4: GREEN and regression.** Run `test_core_app_network_world_reliable_prediction`, `test_core_app_network_world_reliable`, `test_core_app_network_world_prediction`, `test_core_app_network_world`, `test_core_app_network_prediction` and both naming contracts in `build-aoi-net`; the first five in `build-aoi-asan`.
- [ ] **Step 5: Docs and commit.** Append dated 2026-11-29 notes, then commit `core_app: verify prediction slots on the reliable World path over TLS`. Run the full `build-aoi-net` ctest after the commit.
