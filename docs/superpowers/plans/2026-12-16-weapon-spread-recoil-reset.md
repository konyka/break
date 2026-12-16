# Weapon Spread Recoil Reset Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Implement Cry's non-positive recoil-maximum spread reset as an explicitly configured kernel behavior without changing legacy weapon descriptions or any network behavior.

**Architecture:** Add two recoil maximum components and a presence flag to the existing trusted weapon descriptor. Keep the existing spread update as the intermediate calculation, then override its result with `spread_min` when both supplied maxima are non-positive; the existing successful-update path still clears the fired flag.

**Tech Stack:** C11, Break kernel, existing C test harness, CMake/CTest, Clang ASan+UBSan, Git.

## Global Constraints

- Follow `docs/superpowers/specs/2026-12-16-weapon-spread-recoil-reset-design.md`.
- Append `recoil_max_x`, `recoil_max_y`, then `has_recoil_max`; do not reorder existing `BreakKernelWeaponDesc` fields.
- `has_recoil_max == false` preserves old behavior and does not read either maximum. When true, both values must be finite; negative values are valid.
- Do not substitute view yaw/pitch or mouse deltas for physical angular velocity. Do not add camera recoil, network fields, Snowflake changes, new dependencies or a new CTest target.
- Work directly on the authorized `master` checkout. Every production behavior change needs a failing test first. Push only after complete tests, contracts and independent review.

---

### Task 1: Reproduce and implement the recoil-controlled reset

**Files:**
- Modify: `engine/tests/test_break_kernel_weapons.c`
- Modify: `engine/src/kernel/break_kernel.h:54-77,226-235`
- Modify: `engine/src/kernel/break_kernel_weapons.c:59-97,296-324`

**Interfaces:**
- Consumes: `break_kernel_weapon_spread_update(BreakKernel *, Entity, f32)` and `break_kernel_weapon_spread(const BreakKernel *, Entity, Vec3, f32 *)`.
- Produces: `BreakKernelWeaponDesc.recoil_max_x`, `.recoil_max_y` (both `f32`) and `.has_recoil_max` (`bool`), with final reset `actor->spread = weapon->spread_min` only when explicitly enabled and both maxima are non-positive.

- [ ] **Step 1: Write the failing reset and compatibility tests**

Add this helper next to `define_spread_weapon`:

```c
static bool define_recoil_spread_weapon(BreakKernel *kernel, f32 minimum, f32 maximum,
                                        f32 max_x, f32 max_y) {
    BreakKernelItemDesc ammo = {AMMO_ID, 30u};
    BreakKernelWeaponDesc weapon;
    memset(&weapon, 0, sizeof(weapon));
    weapon.weapon_id = WEAPON_ID;
    weapon.ammo_item_id = AMMO_ID;
    weapon.damage = 7u;
    weapon.magazine_capacity = 10u;
    weapon.reload_ticks = 1u;
    weapon.spread_min = minimum;
    weapon.spread_max = maximum;
    weapon.spread_attack = 0.8f;
    weapon.recoil_decay = 1.25f;
    weapon.recoil_max_x = max_x;
    weapon.recoil_max_y = max_y;
    weapon.has_recoil_max = true;
    return break_kernel_item_define(kernel, &ammo) == BREAK_KERNEL_OK &&
           break_kernel_weapon_define(kernel, &weapon) == BREAK_KERNEL_OK;
}
```

Add one test covering all six configurations and the legacy compatibility case:

```c
TEST(weapon_spread_nonpositive_recoil_max_resets_to_minimum) {
    const struct {
        f32 x, y, minimum, maximum, expected;
    } cases[] = {
        {0.0f, 0.0f, 1.5f, 3.0f, 1.5f},
        {-1.0f, 0.0f, 1.5f, 3.0f, 1.5f},
        {0.0f, -1.0f, 1.5f, 3.0f, 1.5f},
        {8.0f, 0.0f, 1.5f, 3.0f, 2.18f},
        {0.0f, 4.0f, 1.5f, 3.0f, 2.18f},
        {0.0f, 0.0f, 2.0f, 1.0f, 2.0f},
    };
    for (u32 i = 0u; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        World *world = make_world();
        BreakKernel *kernel = make_kernel(world, 4u);
        ASSERT_NOT_NULL(kernel);
        ASSERT_TRUE(define_recoil_spread_weapon(kernel, cases[i].minimum, cases[i].maximum,
                                                cases[i].x, cases[i].y));
        Entity actor = spawn_pawn(kernel);
        ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
        ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
        BreakKernelFireIntent intent;
        ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
        ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.1f), BREAK_KERNEL_OK);
        ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), cases[i].expected, 1e-6f);
        ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.1f), BREAK_KERNEL_OK);
        f32 idle_expected = cases[i].x <= 0.0f && cases[i].y <= 0.0f
                                ? cases[i].minimum : 2.06f;
        ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), idle_expected, 1e-6f);
        destroy_kernel(kernel, world);
    }
    World *world = make_world();
    BreakKernel *kernel = make_kernel(world, 4u);
    ASSERT_NOT_NULL(kernel);
    ASSERT_TRUE(define_spread_weapon(kernel, 1.5f, 3.0f, 0.8f, 0.0f, 1.25f));
    Entity actor = spawn_pawn(kernel);
    ASSERT_EQ(break_kernel_weapon_equip(kernel, actor, WEAPON_ID), BREAK_KERNEL_OK);
    ASSERT_TRUE(load_standard_weapon(kernel, actor, 10u));
    BreakKernelFireIntent intent;
    ASSERT_EQ(break_kernel_weapon_fire(kernel, actor, &intent), BREAK_KERNEL_OK);
    ASSERT_EQ(break_kernel_weapon_spread_update(kernel, actor, 0.0f), BREAK_KERNEL_OK);
    ASSERT_FLOAT_EQ(spread_now(kernel, actor, vec3(0, 0, 0)), 2.3f, 1e-6f);
    destroy_kernel(kernel, world);
}
```

For the first reset case, set the white-box Actor spread to 2.5 while fired is true, then require NAN and negative updates to return `BREAK_KERNEL_INVALID` without changing that spread or clearing fired. For the legacy case, define `full_spread_desc()` with attack 0.8, decay 1.25, NaN/Inf recoil maxima and `has_recoil_max = false`; require definition success and the unchanged 2.3 result. These assertions catch unconditional finite validation and state mutation on invalid updates.

Extend `weapon_spread_definition_and_argument_validation` from 13 to 15 modes. Set `bad.has_recoil_max = true` only for modes 13 and 14; use `bad.recoil_max_x = NAN` for mode 13 and `bad.recoil_max_y = INFINITY` for mode 14. Both must return `BREAK_KERNEL_INVALID`.

- [ ] **Step 2: Run the test to verify RED before changing production code**

Run:

```bash
make -C build-predict -j16 test_break_kernel_weapons
```

Expected: compilation fails because `BreakKernelWeaponDesc` has no `recoil_max_x`, `recoil_max_y` or `has_recoil_max`. Record the compiler diagnostics. Do not add a stub that silently skips the behavior assertions.

- [ ] **Step 3: Declare the fields and demonstrate the behavioral RED**

Append exactly these fields after `spread_zero_g_m`:

```c
    f32 recoil_max_x;
    f32 recoil_max_y;
    bool has_recoil_max;
```

Rebuild and run `./build-predict/test_break_kernel_weapons`. Expected: the non-positive cases still produce 2.18 instead of 1.5, and the inverted-clamp case produces its old intermediate result instead of `spread_min`. The new invalid-maximum cases must also fail because validation is not implemented yet.

- [ ] **Step 4: Implement validation and the final reset**

In `break_kernel_weapon_define`, before copying the descriptor, reject only explicitly supplied non-finite maxima:

```c
    if (desc->has_recoil_max &&
        (!isfinite(desc->recoil_max_x) || !isfinite(desc->recoil_max_y))) {
        return BREAK_KERNEL_INVALID;
    }
```

In `break_kernel_weapon_spread_update`, after the existing attack/decay branch and before `actor->spread = next`, add:

```c
    if (weapon->has_recoil_max &&
        weapon->recoil_max_x <= 0.0f && weapon->recoil_max_y <= 0.0f) {
        next = weapon->spread_min;
    }
```

Leave `actor->fired = false` and all validation and failure exits unchanged. Update the public field and function comments to describe the opt-in rule; do not claim that the whole recoil system exists.

- [ ] **Step 5: Run focused tests and the mutation check**

Run:

```bash
make -C build-predict -j16 test_break_kernel_weapons test_break_combat_session test_core_app_combat
./build-predict/test_break_kernel_weapons
./build-predict/test_break_combat_session
./build-predict/test_core_app_combat
```

Expected: kernel **26/26**, Session **57/57**, core_app combat **32/32**; inspect the actual summary rather than relying on the expected counts.

Temporarily remove only the new `next = weapon->spread_min` assignment. Expect the new reset test to fail while positive-max cases still pass. Restore the exact implementation and require kernel **26/26** again.

Run `git diff --check`, inspect the diff, then commit:

```bash
git add engine/src/kernel/break_kernel.h engine/src/kernel/break_kernel_weapons.c engine/apps/core_app/core_app_combat.c engine/tests/test_break_kernel_weapons.c engine/tests/test_break_kernel_projectile.c engine/tests/test_break_kernel_combat.c engine/tests/test_break_combat_session.c engine/tests/test_core_app_combat.c
git commit -m "kernel: reset spread for non-positive recoil maxima"
```

### Task 2: Sanitizer, documentation and final delivery

**Files:**
- Modify: `docs/design/items_weapons.md`
- Modify: `docs/design/cryengine_parity.md:652-669`
- Modify: `docs/Implementation_Status.md`
- Modify only for review findings or recorded verification results: `docs/superpowers/plans/2026-12-16-weapon-spread-recoil-reset.md`

**Interfaces:**
- Consumes: Task 1's opt-in descriptor fields and final reset in `break_kernel_weapon_spread_update`.
- Produces: documentation that distinguishes the new kernel reset from unimplemented recoil, physical angular velocity and production behavior; verified and pushed `master`.

- [ ] **Step 1: Run ASan+UBSan and focused production regressions**

Run:

```bash
cmake --build build-aoi-asan -j16 --target test_break_kernel_weapons test_break_combat_session test_core_app_combat core_app
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build-aoi-asan/test_break_kernel_weapons
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build-aoi-asan/test_break_combat_session
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1 ./build-aoi-asan/test_core_app_combat
ctest --test-dir build-predict -R '^(test_core_app_network_remote_input_fire_(spread|spread_jump|crouch|vehicle)|test_break_kernel_weapons)$' --output-on-failure
```

Expected: no sanitizer/leak diagnostics; kernel **26/26** in both trees and the five focused CTest entries pass. Existing production spread scenarios retain their prior values. No new production-loopback scenario is claimed for a kernel-only branch that the SCAR does not select.

- [ ] **Step 2: Record implementation and verified evidence**

Append a dated section to `items_weapons.md` describing the three trailing fields, explicit opt-in, finite validation, non-positive reset, fired clearing and unchanged legacy descriptions. State that positive maxima do not add view recoil and that core_app's angular-velocity input is still absent because client-view yaw/pitch is not `pe_status_dynamics.w`.

At `cryengine_parity.md:662`, replace the statement that this reset is unmodelled with a reference to the new dated section. Append the reference lines, interface rule, actual RED/GREEN/mutation evidence and exact sanitizer/focused results; retain the separate on-demand-update limitation. Append the same evidence to `Implementation_Status.md`. Do not write unexecuted tests as passed or claim full CryENGINE parity.

Commit the documentation:

```bash
git add docs/design/items_weapons.md docs/design/cryengine_parity.md docs/Implementation_Status.md
git commit -m "docs: record recoil-controlled spread reset"
```

- [ ] **Step 3: Run complete verification**

Run:

```bash
cmake --build build-predict -j16
ctest --test-dir build-predict --output-on-failure -j16
ctest --test-dir build-predict -R '^(test_core_app_contract_compat|test_core_app_naming_contract|test_source_encoding)$' --output-on-failure
```

Expected: **682 tests, 0 failures, 4 configuration skips**, and contracts **3/3**. These are expectations to check, not results to write before execution. Inspect `git status --short` and remove only generated files created by this task that are not deliverables.

- [ ] **Step 4: Obtain independent review and address findings**

Request a read-only review of opt-in compatibility, non-finite validation, final-reset ordering, fired clearing, inverted clamp behavior, test quality and documentation boundaries. Critical/Important findings require a failing regression test and a fix, followed by affected tests and a fresh review. Record the verdict without treating review as a substitute for tests.

- [ ] **Step 5: Push and verify remote identity**

Run `git fetch origin`. If `origin/master` has advanced, rebase this work onto it and rerun affected checks; never force-push. Push with `git push origin master`. Require an empty `git status --porcelain=v1`, `git rev-list --left-right --count origin/master...HEAD` of `0 0`, and `git ls-remote origin refs/heads/master` equal to local `HEAD`. The overall CryENGINE parity goal remains active after this bounded slice.
