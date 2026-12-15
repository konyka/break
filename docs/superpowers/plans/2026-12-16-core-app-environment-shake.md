# Core App Environment Shake Integration Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Drive the ported CShake update from a real core_app level tick and CLI configuration without changing default assets.

**Architecture:** Optional `CoreAppConfig` values are copied with the app config; the level tick calls `movie_environment_shake_update` after final User positioning and before view publication.

**Tech Stack:** C11, core_app runtime, movie view system, CTest, ASan+UBSan.

## Global Constraints

- Feature is disabled by a zeroed config; existing traces must not change.
- CLI uses Radius 30 and Shake 0.05 and rejects malformed/non-finite triples.
- No level-asset, Lua-property, or checkpoint-format change in this slice.

### Task 1: Runtime integration

**Files:** `engine/apps/core_app/core_app.h`, `engine/apps/core_app/core_app.c`, `engine/tests/test_core_app_runtime.c`.

- [ ] Extend `movie_view_trace_run` with an optional environment config and add a disabled/enabled trajectory test referencing the new fields; confirm compile RED.
- [ ] Add the config fields, include `movie_environment_shake.h`, and call the update after final User positioning with `core_app_movie_user_view_id`.
- [ ] Rebuild and require `test_core_app_runtime` GREEN; remove the call temporarily and require the new test RED, then restore.

### Task 2: CLI integration

**Files:** `engine/apps/core_app/main.c`, `engine/tests/test_core_app_target_contract.cmake`.

- [ ] Add `--environment-shake X,Y,Z` to help and the value-option list; parse exactly three finite components with `strtof`, applying defaults 30/0.05.
- [ ] Exercise real CLI valid and malformed values; preserve the config pre-pass contract.

### Task 3: Docs and delivery

- [ ] Update `movie_sequence.md`, `missing_capabilities.md`, `core_app_integration.md`, and `Implementation_Status.md` with actual scope and counts.
- [ ] Run full ordinary CTest and ASan+UBSan focused tests, plus the real CLI scenario.
- [ ] Obtain read-only review, fix findings, record results, commit, rebase, and push without force.
