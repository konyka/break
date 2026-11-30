# core_app Level Users Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** With `--level-users`, each authenticated prediction connection drives a physics character inside the authoritative level simulation. Each character's state is published through World slot components 13..16. A networked run can be replayed offline line for line.

**Architecture:**
- **Pure table:** `CoreAppLevelUsers` in `core_app_simulation.{h,c}`.
- **App wiring:** `core_app.{h,c}` and `main.c` add the intent and state hooks, trace lines, and the record/replay file. The parser lives in `scenario.{h,c}`.
- **Transport:** `core_app_net_transport.{h,c}` adds a per-slot input FIFO, the two hooks, and components 13..16.
- **Real TLS scenario:** a new test mode that drives the whole path end to end.

**Tech Stack:** C11, physics `CharacterController`, `break_kernel` move wish, `break_world_session`, CTest, real TLS loopback.

Spec: `docs/superpowers/specs/2026-11-30-core-app-level-users-design.md` (types, trace formats and file format are normative there).

## Global Constraints

- **Default stays byte-identical.** Without `--level-users`, hooks are NULL, and trace, schema hash and behavior are unchanged. All existing tests pass unmodified, except where a test asserts the full hook list or a pinned source list; update those deliberately.
- **No new `.c` files in `core_app_runtime`.** It has a pinned SOURCES contract (`engine/CMakeLists.txt` ~:9567), so put code in the existing files named above.
- **Validation at the trust boundary.** The app re-validates every intent (spec §3.1), and the transport validates CLI and config.
- **Naming:** Google style. No cry/game/player/enemy or 玩家/敌人 anywhere. Must pass `test_repo_naming_contract` and `test_core_app_naming_contract`.
- **Builds:**
  - `build-aoi-net` (-Werror, network) runs the full ctest after the final commit.
  - `build-aoi-asan` runs the touched tests.
  - `build-aoi-tsan` runs the transport unit tests only. Real core_app processes under TSan keep the Lua longjmp limitation and are not claimed.
- **Docs:** dated Chinese appends that never rewrite history and contain no U+FFFD. `Implementation_Status.md` entries end with 「本提交自身的远端工作流结果不在此预写。」.

---

### Task 1: `CoreAppLevelUsers` table and log parser (offline)

**Files:** `engine/apps/core_app/core_app_simulation.{h,c}`, `engine/apps/core_app/scenario.{h,c}`; tests in the existing core_app runtime/simulation test file (find where `core_app_simulation_*` and the scenario parser are tested, likely `engine/tests/test_core_app_runtime.c`).

- [ ] **Step 1: Failing tests.**
  - Join creates a live slot at the spawn offset.
  - 30 ticks at ay=8 move the character along forward, and it stays grounded on the level floor fixture used by existing simulation tests.
  - Leave clears the slot.
  - A session change is a leave followed by a join.
  - Invalid intents are rejected: slot ≥ 8, non-ascending, present with session 0, accel out of range.
  - Parser accepts the header and valid lines.
  - Parser rejects a bad header, ax 9, slot 8, a duplicate slot in a tick, a decreasing (generation, tick), and an oversize file.
- [ ] **Step 2: RED**, **Step 3: implement**, **Step 4: GREEN** (net and asan).
- [ ] **Step 5: Mutations.** Each must fail a test:
  - skip the session-change leave
  - accept accel 9
  - step slots in reverse order (use two users that interact, or assert order through the event list)
- [ ] **Step 6: Commit** `core_app: add the level user table and its input log parser`.

### Task 2: App wiring, trace, record and replay

**Files:** `engine/apps/core_app/core_app.h` (types, hook pair, config fields, invariant comment), `core_app.c` (call in `app_tick_level` right after the local user tick; `level_user_states` in `app_network_publish`; half-pair check next to the `world_adapter` pair check; reset on level load and unload; record writer; replay source), `main.c` (`--level-users-record`, `--level-users-replay`; replay works without the network transport and is refused with `--network`), the CLI contract test (`engine/tests/test_core_app_target_contract.cmake`).

- [ ] **Step 1: Failing tests.**
  - With hooks that return 0 intents, the trace equals the run without hooks.
  - A fake hook with scripted intents and recording on produces join and `level_user` lines.
  - Replaying that recording offline produces an identical core trace.
  - Invalid entries are dropped and not recorded.
  - A half pair of hooks is INVALID.
  - CLI: the replay/network conflict, and record without `--level-users`.
- [ ] **Step 2-4:** RED, implement, GREEN.
- [ ] **Step 5: Mutations.** Each must fail a test:
  - record before validation
  - apply intents before the local user
  - omit the replay source
- [ ] **Step 6: Commit** `core_app: drive level users from a recorded intent stream`.

### Task 3: Transport intents and slot components 13..16

**Files:** `engine/apps/core_app/core_app_net_transport.{h,c}`, `main.c` (`--level-users` and its prerequisites), `engine/tests/test_core_app_net_transport.c`.

- [ ] **Step 1: Failing tests.**
  - Two authenticated connections get intents in ascending slot order, one input per call in FIFO order; overflow is counted.
  - Unauthenticated and closed slots are absent.
  - Components 13..16 hold the stored state only for a matching session; they are 0 for a stale session or a closed slot.
  - The schema hash changes only with the flag.
  - The interest radius drops the slot together with its level state.
  - CLI and create prerequisites are enforced.
  - The `network_level_user_stats` line is written.
- [ ] **Step 2-4:** RED, implement, GREEN (net, asan, tsan for the transport tests).
- [ ] **Step 5: Mutations.** Each must fail a test:
  - ignore the session match
  - pop two inputs per call
  - register 13..16 unconditionally
- [ ] **Step 6: Commit** `core_app: feed prediction inputs to level users and publish their state`.

### Task 4: Real TLS scenario and docs

**Files:** `engine/tests/test_core_app_net_client.c` (new scenario; `world_peer_init` registers 13..16 when needed), `engine/tests/test_core_app_network.cmake` (new MODE `world_level_users`), `engine/CMakeLists.txt` (`add_test`).
- Docs:
  - `docs/design/core_app_integration.md`, `docs/cross_engine/missing_capabilities.md`: dated supplements that mark 关卡多用户 simulation and 物理角色 as delivered within this scope.
  - `docs/Implementation_Status.md`: an entry.
  - The spec's status line.

- [ ] **Step 1: The scenario.**
  - The server runs with `--world-replication --prediction --level-users --level-users-record`.
  - The client authenticates and sends inputs with ay=8.
  - The server trace has a join for its slot and a changing position.
  - The client reads component 16 bit0 and a moved position from the World.
  - An offline replay of the recording equals the networked core trace.
  - A plain offline trace differs.
- [ ] **Step 2:** Show RED by mutating the server: write 0 to component 13, or do not record. Restore, then GREEN in net and asan.
- [ ] **Step 3:** Docs.
- [ ] **Step 4: Commit** `core_app: verify level users over TLS and document them`.
