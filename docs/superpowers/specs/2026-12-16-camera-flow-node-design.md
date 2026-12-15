# Camera Flow Node Logic Design

**Date:** 2026-12-16
**Reference:** `Code/CryEngine/CryAction/FlowSystem/Nodes/FlowCameraNodes.cpp:17-178`

## Scope

Port `CFlowNode_Camera` and `CFlowNode_CameraYPR` event behavior into a standalone movie-layer module using the already ported YPR math. Registration in `break_flow`, BREAKFG changes, and core_app system-camera wiring are a later slice.

## Host model

`MovieCameraFlowHost` contains the current system-camera snapshot (position, view direction, YPR angles), the local-entity flag, regularly-updated state, the last applied camera, and an apply count. Activating a node changes the current snapshot immediately, matching `SetViewCamera`; no render dependency is introduced.

## Behavior

- Both node kinds do nothing to camera or outputs unless the target entity is the local player.
- Camera Initialize sets regular updates from the `active` input (default true). Activate reads only active pos/dir/roll ports, retaining current values otherwise. An active `active` port changes regular updates. If direction squared length is greater than zero, normalize it, derive orientation from direction and roll, preserve/set the selected position, and apply the camera. Zero direction does not apply.
- Camera Update outputs current position, direction, and roll.
- YPR Initialize always enables regular updates. Activate reads active yaw/pitch/roll ports, retaining current angles otherwise, applies those angles, and preserves current position. It applies even when no input port is active.
- YPR Update outputs current yaw, pitch, and roll.
- No extra direction epsilon, angle wrapping, or finite-input rejection is added.

## Tests

A new `test_movie_camera_flow_node` checks local-player gating, both Initialize policies, partial-port fallback, zero and nonzero direction, normalization, roll/position preservation, immediate subsequent reads, both Update output sets, and YPR activation with no active ports. Mutations cover every branch and constant.
