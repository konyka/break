# Camera Flow Data Activation Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Register Camera:Camera and Camera:CameraYPR without changing their value-activation or regular-Update semantics.

**Architecture:** Extend break_flow with VECTOR links, queued scalar/vector activation, per-node input state, and runtime-owned camera state; then adapt core_app's system camera. Existing exec and pull-evaluation paths remain compatible.

**Tech Stack:** C11, break_flow, `movie_camera_flow_node`, CTest, ASan+UBSan, real core_app traces and GPU screenshots.

## Global Constraints

- No artificial exec input on either camera node.
- Existing v1/v2/v3 fixtures and default core_app traces remain unchanged.
- No value-activation events are added for legacy action nodes; data activation is enabled only in graphs containing camera nodes, preserving legacy event counts and budgets.
- Rollback covers all newly introduced mutable state.
- Commit implementation locally before full archive-based contract tests; push only after green verification.

### Task 1: VECTOR links and queued activation

**Files:** `engine/src/kernel/break_flow.h`, `break_flow_internal.h`, `break_flow_graph.c`, `break_flow_serial.c`, `break_flow_runtime.c`, `engine/tests/test_break_flow_graph.c`, `test_break_flow_serial.c`, `test_break_flow_runtime.c`.

**Interfaces:**
```c
#define BREAK_FLOW_PORT_VECTOR ((BreakFlowPortKind)3)
#define BREAK_FLOW_EVENT_VECTOR_OUT 3
BreakFlowError break_flow_runtime_post_vector(BreakFlowRuntime *runtime,
    u32 event_key, Entity entity, MovieVec3 value);
```
Add `BREAK_FLOW_NODE_CAMERA` and `BREAK_FLOW_NODE_CAMERA_YPR`. Add `MovieVec3 vector` and `bool vector_valid` to the private event. Extend `enqueue` to copy both. Add scalar/vector fire helpers that enqueue only math/camera targets; other targets retain pull-only behavior. Camera fields are a/b/c=position, d/e/f=direction, g=roll, h=active; YPR uses a/b/c=yaw/pitch/roll.

- [ ] Write graph/serial tests for VECTOR links and the event vector output; confirm RED.
- [ ] Add kind 3 validation, schema, names, and v3 golden coverage while preserving old fixtures.
- [ ] Write runtime tests: scalar EVENT→math→CameraYPR, vector EVENT→Camera position, wrong-kind rejection, and unchanged event counts for a legacy graph without camera nodes; confirm RED.
- [ ] Implement queued activation and per-node input storage initialized from `a..h`; execute activated math/camera nodes with `movie_camera_flow_node_activate`.
- [ ] Require runtime/serial/graph GREEN; mutation-check payload loss, target-port loss, wrong vector/scalar routing, and input fallback.
- [ ] Commit `flow: activate camera nodes through value ports`.

### Task 2: Initialize, regular Update, and rollback

**Files:** runtime/header and `engine/tests/test_break_flow_runtime.c`.

**Interfaces:**
```c
BreakFlowError break_flow_runtime_set_camera_host(
    BreakFlowRuntime *runtime, Entity local_player,
    const MovieCameraFlowCamera *initial_camera);
MovieCameraFlowHost *break_flow_runtime_camera_host(BreakFlowRuntime *runtime);
```
Node entity generation/index determines local-player status when `local_player` is valid, matching ViewShake.

- [ ] Test Camera Initialize from active, YPR always-on, Update output ordering by node id, and current-camera output values; confirm RED.
- [ ] Schedule regular Update in node-id order each tick and fire the three outputs with their current values.
- [ ] Test rollback after queue overflow/action failure restores camera, inputs, and regular flags; test reset after graph edits recomputes flags.
- [ ] Implement backups and reset semantics; require GREEN and mutation checks for skipped Update, wrong order, and incomplete rollback.
- [ ] Commit `flow: update camera nodes regularly`.

### Task 3: core_app system-camera adapter

**Files:** `engine/apps/core_app/core_app.c`, `core_app_movie.[ch]`, `engine/tests/test_core_app_runtime.c`, production `level.fg` only if a scenario asset is needed.

- [ ] Add a real core_app graph in which scalar events drive CameraYPR and assert view orientation changes only for the local User; test Camera position/direction with a vector event. Confirm RED.
- [ ] Synchronize the active view (follow or sequence) into the runtime before flow ticking and apply the resulting camera to that same active view before `app_publish_world`; do not update the inactive follow view during a sequence camera.
- [ ] Verify plain traces are unchanged, local/non-local and rollback mutations are RED, and run real Vulkan/OpenGL screenshot comparisons.
- [ ] Commit `core_app: connect camera flow nodes`.

### Task 4: Documentation and delivery

- [ ] Update `flow_graph.md`, `movie_sequence.md`, `missing_capabilities.md`, `core_app_integration.md`, and `Implementation_Status.md` with actual counts and remaining limits.
- [ ] Run ordinary full CTest and ASan+UBSan focused tests after every source commit; include transport-off target contracts and real CLI scenarios.
- [ ] Obtain read-only review, fix Critical/Important findings, fetch/rebase, rerun affected tests after conflicts, and push without force.
