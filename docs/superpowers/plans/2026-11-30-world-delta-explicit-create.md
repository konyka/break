# World Delta Explicit Create Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** A delta `ENTITY_CREATE` creates exactly the index and generation it names on the receiving World, so entities can leave and re-enter a per-connection filtered view as deltas instead of forcing a full.

**Architecture:** A new internal ECS primitive `world_create_entity_at` creates a chosen index and generation. `break_world_delta_apply` and the delta branch of `break_world_delta_wire_rebuild` use it instead of `world_create_entity` plus a match check. The allocator-prediction scratch in `world_delta.c` is replaced by preflight checks. Final target-snapshot validation and staging-then-atomic-replace are unchanged.

**Tech Stack:** C11, ECS (`engine/src/ecs`), CTest.

Spec: `docs/superpowers/specs/2026-11-30-world-delta-explicit-create-design.md`.

## Global Constraints

- Primitive (exact): `Entity world_create_entity_at(World *world, Entity wanted);` declared in `engine/src/ecs/ecs_internal.h`, not in the public `ecs.h`. It returns `ENTITY_NULL` and leaves the World unchanged when `world` is NULL, `wanted.index == 0`, `wanted.generation == 0`, `wanted.index >= ECS_MAX_ENTITIES`, the index is live, or an allocation fails.
- Free index below `entity_count`: remove it from the free stack and keep the other entries' relative order. Set its generation to `wanted.generation`. Place it in the empty archetype the same way `world_create_entity` does.
- Index at or beyond `entity_count`: push each gap index `entity_count .. index-1` onto the free stack with `entities[i].index = i` and generation 0. Then create `index`, and set `entity_count = index + 1`. A later `world_create_entity` must hand out unique, valid entities.
- The delta paths keep these failure behaviors unchanged: any invalid record fails the whole packet, and the destination World is untouched (staging plus atomic replace). The wire format and snapshot hashes are unchanged. Full rebuild (`create_full_entity`) is unchanged.
- Delta preflight must reject the packet in each of these cases:
  - a CREATE whose index is live after this packet's DESTROYs are applied;
  - two CREATEs for the same index in one packet;
  - a CREATE with index 0, generation 0 or index ≥ `ECS_MAX_ENTITIES`.
- No public API change outside the internal header. Naming follows the repository's existing Google-style conventions and passes `test_repo_naming_contract` and `test_core_app_naming_contract`.
- Builds: `build-aoi-net` (Debug, -Werror), `build-aoi-asan`, `build-aoi-tsan`. The full `build-aoi-net` ctest runs after the final commit.
- Docs append dated Chinese entries, never overwrite history, and contain no U+FFFD. `Implementation_Status.md` entries end with 「本提交自身的远端工作流结果不在此预写。」.

---

### Task 1: `world_create_entity_at` primitive

**Files:**
- Modify: `engine/src/ecs/ecs_internal.h`, `engine/src/ecs/ecs.c`
- Test: `engine/tests/test_ecs.c` (already compiled with `ECS_TESTING`)

**Interfaces:**
- Produces: `world_create_entity_at` exactly as in Global Constraints.

- [ ] **Step 1: Write the failing tests** in `test_ecs.c`:
  - Recreate a destroyed index with a chosen generation; `world_entity_exists` is true for it.
  - Create past the end with a gap: the gap indices are not live, and the next three `world_create_entity` calls return distinct, live, non-NULL entities. None of them collides with the created one, and the gap slots come back with generation 1.
  - Each refused case returns `ENTITY_NULL`: a live index, index 0, generation 0, index ≥ `ECS_MAX_ENTITIES`, and a NULL world. In every case `entity_count`, `free_stack_top` and `break_world_entity_count`/`world_entity_exists` are unchanged.
  - The created entity can take components and be destroyed normally.
  - If the existing `ECS_TESTING` hooks can force `chunk_alloc` to fail, cover the rollback leaving the World unchanged. Otherwise skip this case and say so in the report.
- [ ] **Step 2: RED**: `cmake --build . --target test_ecs` in `build-aoi-net` fails on the undeclared function.
- [ ] **Step 3: Implement.** Share the empty-archetype placement with `world_create_entity` through a small static helper, rather than copying it.
- [ ] **Step 4: GREEN** in `build-aoi-net`, `build-aoi-asan` and `build-aoi-tsan`.
- [ ] **Step 5: Mutations.** Each must turn a test red: skip removing the index from the free stack; skip the live check; push gap indices with generation 1 instead of 0; forget to advance `entity_count`.
- [ ] **Step 6: Commit** `ecs: create an entity at an exact index and generation`.

### Task 2: Delta paths use exact creation; leave/re-enter regressions; docs

**Files:**
- Modify: `engine/src/ecs/world_delta.c` (`apply_records`, `apply_in_place`), `engine/src/ecs/world_delta_wire.c` (`create_entities`, delta branch)
- Test: `engine/tests/test_ecs_replication.c`, `engine/tests/test_world_delta_wire.c`, `engine/tests/test_world_session_recovery.c`
- Docs: `docs/design/ecs_snapshot_replication_aoi.md` (dated note superseding the 2026-11-29 constraint), `docs/cross_engine/missing_capabilities.md`, `docs/Implementation_Status.md`, spec status line

**Interfaces:**
- Consumes: `world_create_entity_at` (Task 1).

- [ ] **Step 1: Write the failing regressions:**
  - `test_ecs_replication`: a server entity leaves and then re-enters a filtered view across ticks 1→2→3. All three `break_world_delta_apply` calls return OK, and the client snapshot hash equals the view's. Add a first enter at a gap index after a full: build the client from a full that has a hole, then enter the hole index. Add two entities entering in one delta.
  - `test_world_delta_wire`: the same leave/re-enter sequence through BRWD encode and `break_world_delta_wire_rebuild` succeeds with a matching target id. A CREATE for an index that is live after DESTROYs, and a duplicate CREATE in one packet, both return `APPLY_FAILED` and leave the World unmutated.
  - `test_world_session_recovery`: filtered publish through a real world session. An entity leaves and re-enters scope, the receiver's NEED_FULL count stays 0, and its World matches the view.
  - Confirm RED on the current code: the re-enter apply returns `APPLY_FAILED`, matching the probe in spec §1.
- [ ] **Step 2: Implement.** Replace the prediction scratch with the preflight in Global Constraints, and use `world_create_entity_at` in both delta paths. Leave `create_full_entity` as it is.
- [ ] **Step 3: GREEN plus regression.** Run `test_ecs`, `test_ecs_replication`, `test_world_delta_wire`, `test_world_snapshot_filter`, `test_world_session`, `test_world_session_recovery`, `test_world_session_loopback`, `test_world_snapshot_publication`, `test_world_snapshot_log`, `test_runtime_world_session`, `test_break_prediction_world` and `test_core_app_net_transport` in `build-aoi-net`, `build-aoi-asan` and `build-aoi-tsan`. Also run the four core_app World TLS scenarios in `build-aoi-net` and `build-aoi-asan`.
- [ ] **Step 4: Mutations.** Each must turn a test red: drop the post-DESTROY live check; drop the duplicate-CREATE check; revert the delta branch to `world_create_entity`.
- [ ] **Step 5: Docs.** Add a dated 2026-11-30 note stating that delta CREATE now places exact ids, so per-connection filtered views can leave and re-enter without a full. Note that core_app prediction slots still use fixed entities, and that enabling AOI in core_app is a separate slice. Add the `Implementation_Status.md` entry and set the spec status to implemented with the actual tests.
- [ ] **Step 6: Commit** `ecs: apply delta creates at their wire ids so filtered views can re-enter`, then run the full `build-aoi-net` ctest after the commit.
