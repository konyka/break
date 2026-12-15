# Camera YPR Math Port Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Port the four CCamera YPR conversion routines exactly for later Camera flow-node use.

**Architecture:** A standalone `movie_camera_math` module uses plain float matrices and `MovieVec3`; no renderer or view-system dependency. Flow-node integration is a later slice.

**Tech Stack:** C11, libm, existing test framework, CTest, ASan+UBSan.

## Global Constraints

- Match `Cry_Camera.h` formulas and the strict `l > 0.0001` branch exactly.
- No extra normalization, wrapping, or error policy.
- TDD with compile-time RED, behavioral GREEN, and mutation checks.

### Task 1: Camera math and tests

**Files:**
- Create: `engine/src/movie/movie_camera_math.h`
- Create: `engine/src/movie/movie_camera_math.c`
- Create: `engine/tests/test_movie_camera_math.c`
- Modify: `engine/CMakeLists.txt` beside `test_movie_view`

**Interfaces:**
```c
typedef struct MovieCameraMat3 { f32 m[3][3]; } MovieCameraMat3;
MovieCameraMat3 movie_camera_orientation_ypr(MovieVec3 ypr);
MovieVec3 movie_camera_angles_ypr_matrix(const MovieCameraMat3 *matrix);
MovieVec3 movie_camera_angles_ypr_direction(MovieVec3 direction, f32 roll);
MovieVec3 movie_camera_viewdir(MovieVec3 ypr);
```

- [ ] Write tests for `(yaw,pitch,roll)=(0.4,-0.3,0.7)` against all nine reference terms, `viewdir`, direction-to-YPR, matrix-to-YPR round trip, roll preservation, and `l` immediately below/above 0.0001.
- [ ] Run `make test_movie_camera_math`; confirm RED because the target/header do not exist.
- [ ] Add the target and implement the four formulas verbatim with `sinf`, `cosf`, `atan2f`, and `sqrtf`.
- [ ] Run the test; expect all cases GREEN.
- [ ] Mutate matrix signs/terms, direction signs, both degenerate branches, and threshold; require RED and restore after each.
- [ ] Commit `movie: port camera ypr math`.

### Task 2: Documentation and delivery

- [ ] Append a `movie_sequence.md` section stating the exact contract and that Camera flow nodes remain unwired; update `missing_capabilities.md` and `Implementation_Status.md` with actual counts.
- [ ] Run full build and `ctest -j8 --output-on-failure`; run the new test plus `test_movie_view`, `test_core_app_movie`, and naming contract under ASan+UBSan.
- [ ] Obtain read-only review, fix findings, update actual results, commit, fetch/rebase, rerun focused tests if source changed, and push without force.
