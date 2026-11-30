# Prediction Body 2D Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** The core_app prediction body moves in two dimensions, and `--prediction-interest-radius` culls by the 2D ring distance.

**Architecture:**
- **Pure functions:** `core_app_network.{h,c}` holds the step and the interest predicate. Both become 2D.
- **Transport:** `core_app_net_transport.c` writes and reads the new slot components 11 (y) and 12 (vy).
- **Tests:** the test clients and fixtures send 8-byte inputs and register the new components.

**Tech Stack:** C11, `break_prediction`, `break_world_session`, CTest, real TLS loopback.

Spec: `docs/superpowers/specs/2026-11-30-prediction-body-2d-design.md`.

## Global Constraints

- **State (16 bytes, little-endian):** `[0] i32 x`, `[4] i32 vx`, `[8] i32 y`, `[12] i32 vy`. `CORE_APP_PREDICTION_STATE_BYTES` is 16.
- **Input (8 bytes):** `[0] i32 ax`, `[4] i32 ay`. `CORE_APP_PREDICTION_INPUT_BYTES` is 8.
- **Step:** each axis advances as today: `v += a`, clamp to ±MAX_SPEED (the stored v is clamped first), then `p += v` with u32 wrap. If either accel is outside ±MAX_ACCEL, the whole step is refused and nothing is written. `out_state` may alias `state`.
- **Interest:** the new signature is `bool core_app_prediction_slot_in_interest(u32 viewer_slot, const i32 viewer_position[2], bool viewer_occupied, u32 other_slot, const i32 other_position[2], bool other_occupied, u32 radius);`.
  - Own slot is always true. Either side unoccupied gives false.
  - Otherwise each axis takes the u32 ring distance `min(d, 2^32 - d)` in u64, and the slot is kept when `dx*dx + dy*dy <= radius*radius`, all in u64.
- **Slot components:** 11 (y, i32) and 12 (vy, i32) are registered only when the prediction slots are created, with the same schema flags as 7 and 8. They are written with the same open/authenticated rule (0 otherwise).
- **Unchanged:** CLI, radius range, the publication and reliable wiring, and the fixed objects.
- **Naming:** passes `test_repo_naming_contract` and `test_core_app_naming_contract`.
- **Builds:**
  - `build-aoi-net` (-Werror) gets the full ctest after the last commit.
  - `build-aoi-asan` runs the touched tests.
  - `build-aoi-tsan` runs `test_core_app_net_transport`. Real core_app processes under TSan are not claimed, because of the existing Lua longjmp limitation.
- **Docs:** dated Chinese appends, history kept, no U+FFFD. `Implementation_Status.md` entries end with 「本提交自身的远端工作流结果不在此预写。」.

---

### Task 1: 2D step and interest predicate

**Files:**
- Modify: `engine/apps/core_app/core_app_network.h` (~:190-220), `engine/apps/core_app/core_app_network.c` (step ~:330-360, interest ~:361)
- Test: `engine/tests/test_core_app_network.c` (~:637-735)
- Keep building: every caller of the two functions and every 4-byte input builder.
  - Callers: `core_app_net_transport.c` (`net_world_prediction_keep`, `core_app_net_transport_prediction_apply_for_test`).
  - Input builders: `test_core_app_net_transport.c` and `test_core_app_net_client.c`.
  - In this task they pass y = 0 and ay = 0, so behavior is the same as before.
  - `core_app_net_transport_prediction_apply_for_test` gains an `i32 accel_y` parameter.

- [ ] **Step 1: Write the failing unit tests.**
  - Golden bytes for both axes.
  - Per-axis clamp and wrap, and the hostile stored vy clamp.
  - Refusal when ay alone is out of range, with the output untouched.
  - Interest at radius 5: (3,4) in, (4,4) out, (0,5) in, (0,6) out.
  - Both axes across the wrap point.
  - i32 extremes on both axes.
  - Keep the existing 1D cases, adapted to y = 0.
- [ ] **Step 2: RED**, then **Step 3: implement**, then **Step 4: GREEN.** Run `test_core_app_network`, `test_core_app_net_transport` and `test_core_app_net_client` builds, plus the existing prediction and interest tests.
- [ ] **Step 5: Mutations.** Each must turn a test red: check only ax; compare `dx+dy`; drop the ring on y.
- [ ] **Step 6: Commit** `core_app: move the prediction body in two dimensions`.

### Task 2: Slot components 11 and 12 and the 2D cull

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.c` (`net_world_create_prediction_slots` ~:1141, `net_world_write_prediction_slot` ~:1714, `net_world_prediction_read` ~:1251), `core_app_net_transport.h` (field comment ~:73-82)
- Test: `engine/tests/test_core_app_net_transport.c`
  - `WorldAttempt` reads components 7..12.
  - `world_interest_move` moves on both axes.
  - Add the new diagonal test.
- Modify: `engine/tests/test_core_app_net_client.c` `world_peer_init` (register 11 and 12 with prediction slots).

- [ ] **Step 1: Failing tests.**
  - A full carries 11 and 12 for an open slot, at its y and vy.
  - An unopened slot carries 0.
  - Diagonal cull: A at (0,0), B at (3,4), C at (4,4), radius 5. A sees B and not C. After C moves to (3,4), A sees C as a delta and `need_full` stays 0.
- [ ] **Step 2: RED**, then **Step 3: implement**, then **Step 4: GREEN.** Run `test_core_app_net_transport` in all three trees. Run the TLS scenarios `test_core_app_network_world`, `_world_prediction`, `_world_prediction_interest`, `_world_reliable_prediction`, `_world_reliable_prediction_interest` and `test_core_app_network_prediction` in net and asan.
- [ ] **Step 5: Mutations.** Each must turn a test red: write 0 to component 11; read y from component 7.
- [ ] **Step 6: Commit** `core_app: publish the prediction y axis and cull slots by 2D distance`.

### Task 3: TLS y-axis coverage and docs

**Files:**
- Modify: `engine/tests/test_core_app_net_client.c` `scenario_world_prediction` (inputs with non-zero ay; the slot check also covers 11 and 12), `engine/tests/test_core_app_network.cmake` (report regex and comment for MODE=world_prediction)
- Docs:
  - `docs/design/core_app_integration.md`, `docs/design/runtime_world_aoi_integration.md` and `docs/cross_engine/missing_capabilities.md`: dated appends.
  - `docs/Implementation_Status.md`: entry.
  - The spec status line.

- [ ] **Step 1:** Change the scenario so it fails against a server that ignores ay (verify by mutation), then GREEN.
- [ ] **Step 2:** Docs.
- [ ] **Step 3: Commit** `core_app: verify the prediction y axis over TLS and document 2D interest`.
