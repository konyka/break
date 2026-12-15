# Environment Shake Port Design

**Date:** 2026-12-15
**Reference:** `Code/Game/GameDll/Environment/Shake.cpp`, `Code/CryEngine/CryAction/ViewSystem/View.cpp:128`, `Code/CryEngine/CryAction/IViewSystem.h:221`

## Scope

Port `CShake::Update` as a small movie-layer module callable by any app that has a `MovieViewSystem`. This slice does not add a level entity class, script properties, or checkpoint serialization to core_app; those belong to the entity-integration slice.

## Behavior

`MovieEnvironmentShake` stores the source world position, radius, and shake amount. Init uses the reference defaults: radius 30, shake 0.05.

`movie_environment_shake_update` reproduces `CShake::Update`:

- Compute squared distance from the client position to the source; if it is not strictly below `radius * radius`, do nothing and return false.
- Find the view linked to the client entity id. If none exists, do nothing and return false. The reference reads the active view but never uses it, so no active-view requirement is added.
- `strength = (1 - dist2 / (radius * radius)) * 0.5`.
- Call the equivalent of `SetViewShake(ZERO, Vec3(shake * strength, 0, shake * strength), 0.1f, 0.0225f, 1.5f, 1)`, with the interface defaults flip=true, update_only=false, ground_only=false, and return true.
- The existing view layer keeps responsibility for the shake multiplier, shake-id reuse, and fade-out; no duplicate implementation is added.

## Testing

Extend `test_movie_view`: defaults; zero-distance strength; exact-boundary rejection; out-of-range rejection; missing client view; another entity's view is not used; angle/flip/id/duration/frequency/randomness constants; radius and shake parameters affect the result; repeated updates reuse shake id 1. Mutation checks cover the strict comparison, strength factor, shifted axes, constants, and entity lookup.

## Documentation

Append a section to `docs/design/movie_sequence.md`, update the Environment/Shake mention in section 22 and `docs/cross_engine/missing_capabilities.md`, and append the actual test/mutation counts to `docs/Implementation_Status.md`.
