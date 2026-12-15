# Camera YPR Math Port Design

**Date:** 2026-12-15
**Reference:** `Code/CryEngine/CryCommon/Cry_Camera.h:406-460`

## Scope

Port `CCamera::CreateOrientationYPR`, both `CreateAnglesYPR` overloads, and `CreateViewdir` as dependency-free movie camera math. This is preparation for the `Camera:Camera` and `Camera:CameraYPR` flow nodes; those nodes and core_app wiring are not in this slice.

## Contract

- Use single-precision fields and the reference matrix layout (`m00..m22`), yaw=x, pitch=y, roll=z.
- Orientation and direction formulas are copied exactly, including the direction vector `(-sin(yaw)*cos(pitch), cos(yaw)*cos(pitch), sin(pitch))`.
- Matrix-to-angles uses `l = sqrt(m01² + m11²)`. If `l > 0.0001`, return `atan2(-m01/l,m11/l)`, `atan2(m21,l)`, `atan2(-m20/l,m22/l)`; otherwise yaw and roll are zero and pitch is `atan2(m21,l)`.
- Direction-to-angles uses `l = sqrt(dir.x² + dir.y²)`, the same threshold, and preserves the supplied roll in both branches.
- Do not add angle wrapping, normalization, epsilon clamps, or finite-value rejection not present in these reference functions. The flow node normalizes its direction before calling the direction overload.

## Tests

A new `test_movie_camera_math` checks a non-commuting YPR matrix element by element, view direction, matrix round trips, forward/yaw conventions, roll preservation, both sides of the 0.0001 planar-length threshold, and near-vertical directions. Mutations cover matrix terms, angle signs, threshold, and degenerate-branch fields.
