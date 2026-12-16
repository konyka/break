# Fire-Mode Spread Scheduling Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Stop idle spread decay by scheduling updates only for accepted shots and their active cooldown, while preserving the explicit one-step primitive.

**Architecture:** Track a pending update request, last scheduled tick and active/expiry/completed cooldown stage per Actor. A new wrapper validates calls, applies the existing one-step primitive only when required, and is the sole production core_app entry for spread updates.

**Tech Stack:** C11, BreakKernel weapons, core_app combat, CMake/CTest, Snowflake+ASan+UBSan.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-17-fire-mode-spread-scheduling-design.md`.
- Keep `break_kernel_weapon_spread_update` as an ungated explicit primitive with unchanged behavior and no scheduler-history side effects.
- A valid idle scheduled call returns `BREAK_KERNEL_OK` and `out_updated=false`; it never sets `tick_ok=false`.
- Run at most one scheduled update per `now_tick`, after an accepted shot or during active/expiry cooldown. Zero cooldown gets exactly one post-shot update; positive cooldown includes the expiry and following updates.
- Do not add wire fields, Snowflake changes, automatic fire, recoil camera offsets or general CSingle timers. Work on authorized `master`; TDD, documentation and independent review are required before pushing.

---

### Task 1: Kernel scheduler and production caller

**Files:**
- Modify: `engine/src/kernel/break_kernel.h`
- Modify: `engine/src/kernel/break_kernel_internal.h`
- Modify: `engine/src/kernel/break_kernel_weapons.c`
- Modify: `engine/apps/core_app/core_app_combat.c`
- Test: `engine/tests/test_break_kernel_weapons.c`
- Test: `engine/tests/test_core_app_combat.c`

**Interfaces:**
- Produces: `BreakKernelError break_kernel_weapon_spread_update_if_required(BreakKernel *kernel, Entity entity, f32 frame_seconds, bool *out_updated)`.
- Consumes: existing `break_kernel_weapon_fire`, `break_kernel_weapon_tick`, `break_kernel_weapon_spread_update`, equipment cleanup and `CORE_APP_FIXED_DT`.

- [ ] **Step 1: Add the failing kernel scheduling test**

Add `weapon_spread_updates_only_when_fire_mode_requires_it` and register it after `weapon_spread_follows_attack_decay_and_clamp`. Use the existing `make_world`, `make_kernel`, `define_spread_weapon`, `spawn_pawn`, `load_standard_weapon`, `spread_now` and `destroy_kernel` helpers. Its zero-cooldown section must be:

```c
World *world = make_world();
BreakKernel *kernel = make_kernel(world, 4u);
ASSERT_NOT_NULL(kernel);
ASSERT_TRUE(define_spread_weapon(kernel, 1.5f, 3.0f, 0.8f, 0.0f, 1.25f));
Entity actor = spawn_pawn(kernel);
ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
bool updated = true;
ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
          BREAK_KERNEL_OK);
ASSERT_FALSE(updated);
BreakKernelFireIntent intent;
ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
          BREAK_KERNEL_OK);
ASSERT_TRUE(updated);
ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.18f, 1e-6f);
updated = true;
ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
          BREAK_KERNEL_OK);
ASSERT_FALSE(updated);
ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.18f, 1e-6f);
ASSERT_EQ(break_kernel_weapon_tick(kernel, actor, 1u), BREAK_KERNEL_OK);
updated = true;
ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
          BREAK_KERNEL_OK);
ASSERT_FALSE(updated);
ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.18f, 1e-6f);
ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.1f), BREAK_KERNEL_OK);
ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.06f, 1e-6f);
updated = true;
ASSERT_EQ(break_kernel_weapon_spread_update_if_required(kernel, actor, 0.1f, &updated),
          BREAK_KERNEL_OK);
ASSERT_FALSE(updated);
ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.06f, 1e-6f);
destroy_kernel(kernel, world);
```

In a second fixture, set `kernel->weapons[WEAPON_ID].fire_interval_ticks = 3u` before equipping. Require the first scheduled update to produce 2.18, a duplicate same-tick call to do nothing, the next two weapon ticks to produce 2.06 and 1.94, the expiry update to produce 1.82 and the following final update to produce 1.70 before idle suppression. Fire again without updating, unequip/re-equip, then require idle `OK/false` and minimum spread 1.5. Also require NULL output and NaN time to return INVALID with no update, and add the new function to the existing non-owner suite with `REJECTED` and `out_updated=false`.

- [ ] **Step 2: Change the production test before its caller**

Rename `runtime_weapon_spread_uses_scar_parameters_and_advances_per_tick` to `runtime_weapon_spread_updates_once_after_zero_cooldown_shot`. Keep its real request, but require spread after tick 2 to be `1.5f + 0.8f - frame * 1.5f / 1.25f` (2.28), not the old two-step 2.26. Add tick 3 and require the same 2.28.

Build and run `./build-predict/test_break_kernel_weapons`; expect compilation failure because the new function is missing. Build and run `./build-predict/test_core_app_combat`; expect the changed runtime test to fail at tick 2 with actual 2.26 versus expected 2.28. Do not change the runtime caller yet.

- [ ] **Step 3: Implement scheduler state and the wrapper**

Append to `BreakKernelActor`:

```c
bool spread_update_required;
u32 last_spread_update_tick;
u32 spread_update_cooldown_stage;
```

Reset all three in `clear_weapon` and `clear_equipment`: pending `false`, last tick `UINT32_MAX`, and stage `WEAPON_SPREAD_COOLDOWN_NONE`. On the accepted-fire commit in `break_kernel_weapon_fire`, set `spread_update_required=true` alongside `fired=true`, and initialize stage to `WEAPON_SPREAD_COOLDOWN_ACTIVE` only when `fire_interval_ticks` is nonzero; zero cooldown uses `WEAPON_SPREAD_COOLDOWN_NONE`. Rejected shots must not set either.

Declare in `break_kernel.h` and implement in `break_kernel_weapons.c`:

```c
BreakKernelError break_kernel_weapon_spread_update_if_required(
    BreakKernel *kernel, Entity entity, f32 frame_seconds, bool *out_updated) {
    if (out_updated) *out_updated = false;
    if (!kernel || !out_updated || !isfinite(frame_seconds) || frame_seconds < 0.0f) {
        return BREAK_KERNEL_INVALID;
    }
    if (!break_kernel_is_owner(kernel)) return BREAK_KERNEL_REJECTED;
    u32 slot = 0u;
    BreakKernelError result = equipped_slot(kernel, entity, &slot);
    if (result != BREAK_KERNEL_OK) return result;
    BreakKernelActor *actor = &kernel->actors[slot];
    if ((!actor->spread_update_required &&
         actor->spread_update_cooldown_stage == WEAPON_SPREAD_COOLDOWN_NONE) ||
        actor->last_spread_update_tick == actor->now_tick) {
        return BREAK_KERNEL_OK;
    }
    result = break_kernel_weapon_spread_update(kernel, entity, frame_seconds);
    if (result != BREAK_KERNEL_OK) return result;
    actor->spread_update_required = false;
    actor->last_spread_update_tick = actor->now_tick;
    if (actor->spread_update_cooldown_stage == WEAPON_SPREAD_COOLDOWN_ACTIVE &&
        actor->now_tick >= actor->next_fire_tick) {
        actor->spread_update_cooldown_stage = WEAPON_SPREAD_COOLDOWN_EXPIRED;
    } else if (actor->spread_update_cooldown_stage == WEAPON_SPREAD_COOLDOWN_EXPIRED) {
        actor->spread_update_cooldown_stage = WEAPON_SPREAD_COOLDOWN_NONE;
    }
    *out_updated = true;
    return BREAK_KERNEL_OK;
}
```

Do not change the explicit one-step primitive. Run `./build-predict/test_break_kernel_weapons`; expected **29/29**, including cooldown, cleanup and non-owner cases.

- [ ] **Step 4: Switch only the production caller and run regressions**

Replace core_app's unconditional `break_kernel_weapon_spread_update` call with one wrapper call using a local `bool spread_updated = false` and `CORE_APP_FIXED_DT`. Preserve `tick_ok=false` on real errors; `OK/false` is normal idle. Run:

```bash
./build-predict/test_core_app_combat
./build-predict/test_break_combat_session
ctest --test-dir build-predict -R '^test_core_app_(remote_input|network_remote_input_(fire|revive))' --output-on-failure
```

Expected: core_app combat **33/33**, Session **57/57**, remote-input/revive **14/14**, including unchanged single-shot spread geometry. Commit with `weapons: schedule spread updates by fire mode`.

### Task 2: Sanitizers, documentation and delivery

**Files:**
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/cryengine_parity.md`
- Modify: `docs/design/core_app_integration.md`
- Modify: `docs/design/online_session_network.md`
- Modify: `docs/Implementation_Status.md`

**Interfaces:**
- Consumes: scheduler implementation, component evidence and production regression results.
- Produces: documented scheduling contract, independent review and pushed `master`.

- [ ] **Step 1: Run Snowflake+ASan+UBSan focused verification**

```bash
cmake --build build-aoi-asan -j16 --target \
  test_break_kernel_weapons test_core_app_combat test_break_combat_session \
  test_core_app_remote_input test_core_app_remote_peer core_app test_core_app_remote_driver
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_kernel_weapons
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_core_app_combat
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ./build-aoi-asan/test_break_combat_session
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 \
  ctest --test-dir build-aoi-asan -R '^test_core_app_(remote_input|network_remote_input_(fire|revive))' --output-on-failure
```

Require kernel **29/29**, core_app combat **33/33**, Session **57/57**, remote-input/revive **14/14**, with no sanitizer/leak diagnostics.

- [ ] **Step 2: Synchronize documentation**

Document the reference `RequireUpdate(eIUS_FireMode)` behavior, pending request, one-step-per-tick rule, cooldown expiry, OK/false idle, unchanged explicit primitive, equipment cleanup, production 2.28 expectation and all actual test results. Explain the already-existing 64-bit arbitrary mask plus 0–127 per-layer enable support instead of repeating the outdated single-joint gap. Update the five documents above. Commit with `docs: record fire-mode spread scheduling`.

- [ ] **Step 3: Complete full verification and independent review**

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict \
  -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)' \
  --output-on-failure
```

Require **683 tests, 0 failures, 4 configuration skips**, then **3/3** contracts. Request independent review of tick boundaries, state transitions, rollback/equipment cleanup, errors, production behavior and the reference interpretation. Fix Critical/Important findings through failing tests before pushing.

- [ ] **Step 4: Push and verify remote identity**

Fetch `origin`, rebase only if necessary and rerun affected checks. Push `master`; require clean status, `0 0` left/right count and identical local/remote SHA. Do not create a PR, new worktree or force-push. Do not mark the overall CryENGINE parity goal complete.


## Implementation evidence (2026-12-17)

- The new API first failed compilation; the changed production component then failed with a 0.02 difference under the old caller. Kernel tests now pass 29/29 and core_app combat 33/33 in both ordinary and Snowflake+ASan+UBSan builds. Session passes 57/57 and remote-input/revive 14/14 in both builds.
- The first scheduler gated cooldown solely by `next_fire_tick`, so a re-equip restarted updates while preserving that cooldown. The new test caught it. Cooldown now continues only after an initial scheduled update in the same equipment cycle; equipment cleanup clears pending and last-update history without changing the existing cooldown fields.
- The explicit one-step primitive is unchanged and does not mutate scheduling history. `test_animation` also passes 49/49, confirming that the older 64-bit mask and 0–127 per-layer enable work already covers the outdated mask gap without a new API.
- Full CTest, final contracts and independent review remain required before remote delivery.


## Independent review fixes (2026-12-17)

- agent-853 found that production never advanced the weapon clock after initial reload. A new three-shot hitscan/projectile regression reproduced a 0.72 deficit before the fix. core_app now calls `break_kernel_weapon_tick` exactly once per combat tick before pumping requests; the second shot reaches 3.0 and the third uses it.
- Cooldown now includes the expiry and following updates, matching `Single.cpp`'s entry-positive `m_next_shot` and subsequent `keepUpdating` behavior rather than documenting a local readiness cutoff. The three-tick sequence is 2.18, 2.06, 1.94, 1.82 and 1.70.
- Added same-tick batch/defer, pending-preserving errors, stale/missing equipment, non-owner and explicit-step history coverage. Corrected stale public comments and the misplaced attack-zero test comment. Focused ordinary and Snowflake+ASan+UBSan results are kernel 29/29, combat 33/33, Session 57/57 and remote-input/revive 14/14.
- Full CTest and final contracts must be rerun on these fixes; the earlier full result does not cover this multi-shot defect.


## Final verification (2026-12-17)

agent-853 confirmed the clock, coverage, cooldown and comment findings ADDRESSED, with no new Critical/Important and Ready to merge: Yes. The final ordinary build passed, full CTest passed 683 tests with four configuration skips in 202.18 seconds, and all three final contracts passed. Optional non-blocking suggestions about additional stage-preservation and large-jump assertions are test-coverage suggestions, not identified production defects.
