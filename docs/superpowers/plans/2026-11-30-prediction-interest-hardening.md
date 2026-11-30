# Prediction Slot Interest Hardening Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Close three limits that the 2026-11-30 final review recorded for `--prediction-interest-radius`. The transport API accepts a radius together with reliable publishing. Distance ignores the u32 wrap-around of prediction positions. The no-slot fallback is untested.

**Architecture:** Each change is local: one validation clause in `core_app_net_transport_create`, a circular distance in `core_app_prediction_slot_in_interest`, and one transport test. Behavior with the option unset is unchanged.

**Tech Stack:** C11, CTest.

Context: `docs/superpowers/specs/2026-11-30-core-app-prediction-slot-interest-design.md`. The limits are recorded in the dated 2026-11-30 "终审记录的已知边界" block of `docs/cross_engine/missing_capabilities.md`.

## Global Constraints

- `core_app_net_transport_create` returns NULL when `prediction_interest_radius != 0` and `world_reliable_publish` is true. This matches the existing CLI refusal. Radius 0 with reliable stays accepted.
- Positions advance by `get_u32(s) + (u32)velocity`, so they live on a ring of 2^32 values. Distance becomes the circular distance: `d = (u32)other_position - (u32)viewer_position` as u32 arithmetic, then `min(d, 2^32 - d)`, computed in u64. The rule is unchanged otherwise: the viewer's own slot is always kept, both slots must be occupied, and the comparison is `<= radius`.
- The existing unit assertion `in_interest(0, INT32_MIN, true, 1, INT32_MAX, true, 1000000) == false` changes to true. The two positions are 1 apart around the ring. Replace that assertion. Add cases for being exactly radius apart across the wrap point (in), radius + 1 across it (out), and the antipode, 2^31 apart (out for any radius ≤ 1000000).
- The header comment of `core_app_prediction_slot_in_interest` and the `CoreAppNetTransportConfig.prediction_interest_radius` comment must describe the circular distance and the reliable refusal.
- No new CLI option. Naming follows the repository's existing Google-style conventions and passes `test_repo_naming_contract` and `test_core_app_naming_contract`.
- Builds: `build-aoi-net` (-Werror), `build-aoi-asan`, `build-aoi-tsan`. The full `build-aoi-net` ctest runs after the final commit.
- Docs append dated Chinese entries, never overwrite history, contain no U+FFFD. `Implementation_Status.md` entries end with 「本提交自身的远端工作流结果不在此预写。」.

---

### Task 1: Reliable refusal, circular distance, no-slot fallback test

**Files:**
- Modify: `engine/apps/core_app/core_app_net_transport.c` (validation in create), `engine/apps/core_app/core_app_net_transport.h` (config comment), `engine/apps/core_app/core_app_network.c` and `engine/apps/core_app/core_app_network.h` (distance and comment)
- Test: `engine/tests/test_core_app_network.c` (`prediction_slot_in_interest_*`), `engine/tests/test_core_app_net_transport.c` (reliable refusal and no-slot fallback; rewrite or replace `world_prediction_interest_leaves_the_reliable_path_unfiltered`, which builds a transport with radius plus reliable that create must now refuse)
- Docs: the "已知边界" block in `docs/cross_engine/missing_capabilities.md` (dated note marking the three items closed), `docs/design/core_app_integration.md` (dated note), `docs/Implementation_Status.md`

**Interfaces:** the signatures are unchanged.

- [ ] **Step 1: Write the failing tests.**
  - The wrap-around unit cases from the Global Constraints.
  - `core_app_net_transport_create` returns NULL for radius plus reliable, and non-NULL for reliable without a radius.
  - A no-slot fallback test: a connection key with no prediction slot gets a World view of exactly the 2 fixed objects. Use the existing fixtures. If a published connection always has a slot, drive `publish_keep_user_for` through the adapter with a key that `net_slot_find` cannot resolve, and say in the report which route you used.
- [ ] **Step 2: Confirm RED** for each test.
- [ ] **Step 3: Implement.**
- [ ] **Step 4: Confirm GREEN** in the three trees. Also run `test_core_app_target_contract`, the `test_core_app_network_world_prediction_interest` TLS scenario and the other World TLS scenarios in `build-aoi-net` and `build-aoi-asan`.
- [ ] **Step 5: Mutations.** Each must turn a test red:
  - Revert to linear distance.
  - Use `<` instead of `<=` on the circular distance.
  - Drop the reliable refusal.
  - Make the no-slot context keep everything.
- [ ] **Step 6: Docs, then commit** `core_app: refuse interest with reliable publishing and measure slot distance around the position ring`. Run the full `build-aoi-net` ctest after the commit.
