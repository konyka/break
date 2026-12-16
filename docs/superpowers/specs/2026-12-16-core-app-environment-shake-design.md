# Core App Environment Shake Integration Design

**Date:** 2026-12-16

## Scope

Expose one optional `CShake` source through `CoreAppConfig` and the core_app CLI, using the already ported `movie_environment_shake_update`. The official level assets remain unchanged; script-table properties and checkpoint serialization are not added in this slice.

## Configuration

`CoreAppConfig` gains `environment_shake` (off by default), `environment_shake_position`, `environment_shake_radius`, and `environment_shake_amount`. Programmatic callers supply all values. `--environment-shake X,Y,Z` enables a source with the reference defaults Radius 30 and Shake 0.05; malformed, non-finite, or missing components are CLI errors. `--environment-shake-radius R` and `--environment-shake-amount A` override either property, also enable the source, and are order-independent.

## Runtime

After user/vehicle/movie positioning and before the user trace each level tick, when enabled; core_app creates its view system even without `--movie` by using the same empty sequence, convert the current User position and call the ported update with the User view entity id. Out-of-range or missing-view results are normal no-ops. The call occurs before `app_publish_world`, so an active follow view contains the shake in the same tick's rendered/recorded camera. During a sequence camera, only that active view is updated; the shake stored on the inactive follow view does not affect the sequence-camera frame. No extra active-view requirement is added to the update call itself.

## Tests

Extend the real core_app view-trace helper with an optional environment config. A 90-tick scenario compares disabled and enabled runs: disabled has no environmental difference, enabled changes eye x/z from the first frame and keeps shaking while the source stays in range. Mutating out the core_app update must make the test fail. CLI parsing is checked through the real executable/help contract and a malformed-value rejection. Existing tests run with the feature off and must remain byte-compatible.
