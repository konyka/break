# Core App Vehicle Occupancy Design

**Date:** 2026-12-17
**Status:** Approved for a bounded TDD slice under the continuing goal

## Current gap

`core_app --ai-occupancy-steering` uses the existing reference-derived occupancy gather and steering code, but `app_chaser_occupancy_steer` supplies only the User as a candidate. Its `BreakSteerObstacleInfo.linked_vehicle` is always false, so a seated User is still represented as a walking circular obstacle. The real chassis, despite being an active `Vehicle` with an oriented box, is never supplied to the occupancy map.

The library already supports vehicle rectangles, velocity expansion and navigation-interaction checks. Cry keeps idle vehicles eligible (they need not be AI-enabled), ignores an obstacle actor linked into a vehicle, and uses the vehicle's oriented bounds rather than the occupant's capsule (`Puppet.cpp:2476-2549,2614-2765`). The missing work is therefore the core_app adapter, not another avoidance algorithm or RVO implementation.

## Approaches

### A. Testable core_app candidate adapters, then use them in the existing production path (selected)

Add two small public core_app helpers: one constructs the User candidate and reports whether the navigation-interaction rule includes it; the other converts a resolved chassis `RigidBody` to an oriented-box candidate. The existing gather and steering functions remain unchanged. This tests real physical state and exact coordinate conversion without adding a second steering implementation.

### B. Force a full-level chase scene around the initial chassis

The current navigation heightfield starts at `x = -1`, while the chassis starts at `x = -4`. A reachable full-level scene requires moving the vehicle through a long input sequence or expanding the navigation grid/level. That adds unrelated asset and physics changes and does not provide a focused test of the adapter. Rejected for this slice.

### C. Keep treating the seated User as the only obstacle

This would preserve the existing circle but contradict the reference's linked-vehicle ignore rule and misses the chassis rectangle. Rejected.

## Public helper contracts

Include `ai/break_ai.h` from `core_app.h`, which already exposes physics types, and add:

```c
BreakNavError core_app_occupancy_user_candidate(
    Vec3 position, Vec3 velocity, bool linked_vehicle,
    BreakSteerOccupancyCandidate *out, bool *out_include);
BreakNavError core_app_vehicle_occupancy_candidate(
    const RigidBody *body, BreakSteerOccupancyCandidate *out);
BreakNavError core_app_occupancy_candidates(
    Vec3 user_position, Vec3 user_velocity, bool user_linked_vehicle,
    const RigidBody *chassis, BreakSteerOccupancyCandidate out[2], u32 *out_count);
```

Both functions validate their inputs, return `BREAK_NAV_INVALID` for null or non-finite data, and zero their outputs on entry when those outputs are non-null.

The User helper copies position and velocity, sets path/gather radius to `0.4`, vertical extent to `[position.y, position.y + 2.0]`, and preserves the existing body direction. `out_include` is the existing `break_steer_nav_interaction(BREAK_STEER_OBJECT_PUPPET, info)` result with `linked_vehicle` taken from the caller. A seated User therefore returns `BREAK_NAV_OK` with `out_include == false`, not an error and not a replacement chassis candidate.

The vehicle helper requires a resolved box `RigidBody` with finite position, velocity, orientation and positive half extents. It treats a zero-length orientation as identity, as the physics code does, and otherwise normalizes it. It produces:

- `position` and `velocity` from the body;
- `vehicle = true`, `path_radius = 0`, `body_dir = axis_forward` (body_dir is unused by the vehicle step);
- `axis_right = rotation * (1,0,0)`, `axis_forward = rotation * (0,0,1)`, `axis_up = rotation * (0,1,0)`;
- reference-local `local_min = (-half.x, -half.z, -half.y)` and `local_max = (half.x, half.z, half.y)`, because the library's local y is forward and local z is up;
- vertical bounds from the oriented world box: `vertical_half = |axis_right.y|*hx + |axis_forward.y|*hz + |axis_up.y|*hy`, with `bottom/top = position.y ∓ vertical_half`; and a conservative gather radius equal to the half-box diagonal. The existing gather approximation is retained; this is not an exact physics cylinder/OBB intersection.

An idle chassis is a valid vehicle candidate: it represents the vehicle actor for which the reference keeps navigation eligibility even without an enabled driver. No new AI driver or generic entity-proxy framework is claimed.

## Production data flow

The combined helper builds a fixed two-candidate array in deterministic order: User first when included, then the chassis. It zeroes the array and count on entry and returns an error rather than a partial count if either input is invalid. A walking User therefore produces two candidates; a seated User produces only the chassis.

`CoreAppOccupancySteering` owns the gather/adjustment state and borrows the physics world and chassis handle. `core_app_occupancy_steer(steering, tick, user_position, user_velocity, user_linked_vehicle, chaser_position, path_end, desired_velocity, out_velocity)` is the real production gather/step: it validates inputs, resolves the chassis, calls the combined helper, and passes the result through the unchanged library. `app_chaser_occupancy_steer` only obtains simulation velocity and forwards actual level fields. An unresolved handle returns `BREAK_RUNTIME_STALE`, invalid arguments return `BREAK_RUNTIME_INVALID`, and invalid candidate/library data returns `BREAK_RUNTIME_FAILED`. Disabled steering preserves the desired velocity.

The feature remains behind `CoreAppConfig.ai_occupancy_steering`, default false. When enabled, a walking User keeps the old circular behavior, a seated User is excluded, and the chassis contributes its oriented rectangle and velocity. The initial chassis is outside the existing navigation grid and outside the usual gather area, so the default scenarios must retain their traces. No network message, Snowflake source, combat rule, checkpoint layout or physics integration changes.

The separately investigated fire-mode spread scheduling is not changed by this slice. Its update requests depend on shot timers, actual recoil and other effects; a simple `spread != min` proxy would not establish Cry-equivalent scheduling.

## TDD and verification

1. Add three tests to `test_core_app_runtime` before implementing the helpers, producing compile-time RED for the missing API:
   - `occupancy_user_candidate_ignores_linked_user`: a walking User is included with the expected circle and height; the same User with `linked_vehicle=true` is excluded; invalid input is rejected. The combined helper returns two candidates while walking and exactly one chassis candidate while seated, so dropping the chassis from production composition is directly observable.
   - `occupancy_vehicle_candidate_uses_real_chassis_box`: create a real `Vehicle`/`PhysicsWorld`, resolve the chassis, rotate it 90 degrees around Y, and check the world axes and reference-local bounds. Feed the resulting candidate to the real `break_steer_occupancy_step` with an agent at the origin moving +X, path radius `0.4` and avoidance radius `1.5`. At chassis position `(3,0,0)`, the near rectangle edge is `x=0.8` with `z=±1.3` (forward half length 1.8 and lateral half width 0.9, each grown by 0.4); require steering with `state.bias == 1` and direction `(cos(atan2(1.3,0.8)), 0, sin(atan2(1.3,0.8)))` within `1e-5`. Also reject a non-finite half extent. For a 45-degree roll about Z at `position.y=3`, require `vertical_half = (0.9+0.35)*sqrt(0.5)` and successful gathering through the `[0,2.5]` cylinder; the old unrotated Y extent must fail this case.
   - `occupancy_steer_gathers_real_chassis_and_filters_seated_user`: call the real production step with the actual chassis inside the gather area; walking produces two gathered neighbors and seated produces exactly the chassis. This guards the production call site, not just helper arithmetic.
2. Implement the helpers, then replace the single-user production adapter with the ordered two-candidate array. Run the new tests and the existing `occupancy_steering_keeps_the_chaser_off_the_user`; the runtime suite should increase from 145 to 148 tests without a new CTest target.
3. Verify the original 600-tick occupancy scenario is unchanged when the chassis is outside the gather area. Temporarily force `linked_vehicle=false` in the User helper and omit the chassis append; each mutation must fail the corresponding test. Restore and rerun GREEN.
4. Run normal and ASan+UBSan focused tests, the complete build/CTest, final repository contracts and independent review before pushing `master`. Keep the total at 682 CTest entries unless review identifies a required registration change.

## Scope limits

This slice adds only the User seating flag and the existing chassis to the existing occupancy steering path. It does not add other AI actors, generic vehicle/proxy support, a broader navigation mesh, independent actor body orientation, exact physics-cylinder gathering, RVO, full-level dynamic Cry comparison, cross-machine evidence or native Windows/macOS execution. Direct adapter and production-step tests must not be described as a full-level vehicle-chase acceptance run.
