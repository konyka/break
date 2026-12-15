# Camera Flow Node Logic Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Port Camera:Camera and Camera:CameraYPR Initialize/Activate/Update behavior exactly.

**Architecture:** A standalone module transforms a plain host camera snapshot through `movie_camera_math`; break_flow serialization/execution and core_app wiring follow separately.

**Tech Stack:** C11, libm, existing test framework and CMake/CTest.

## Global Constraints

- Local-player check is mandatory for Activate and Update.
- Camera zero direction never applies; YPR always applies on local Activate.
- Use strict `dir.len2() > 0`, then normalize; no extra epsilon or angle policy.
- TDD and mutation checks are required.

### Task 1: Node module

**Files:** create `engine/src/movie/movie_camera_flow_node.[ch]` and `engine/tests/test_movie_camera_flow_node.c`; modify `engine/CMakeLists.txt` beside `test_movie_camera_math`.

**Interfaces:**
```c
typedef enum MovieCameraFlowNodeKind {
    MOVIE_CAMERA_FLOW_CAMERA,
    MOVIE_CAMERA_FLOW_YPR
} MovieCameraFlowNodeKind;

typedef struct MovieCameraFlowCamera {
    MovieVec3 position;
    MovieVec3 direction;
    MovieVec3 ypr;
} MovieCameraFlowCamera;

typedef struct MovieCameraFlowHost {
    bool entity_is_local_player;
    MovieCameraFlowCamera camera;
    MovieCameraFlowCamera applied;
    u32 apply_count;
    bool regularly_updated;
} MovieCameraFlowHost;

typedef struct MovieCameraFlowInputs {
    MovieVec3 position;
    MovieVec3 direction;
    f32 roll;
    f32 yaw;
    f32 pitch;
    bool active;
} MovieCameraFlowInputs;

void movie_camera_flow_node_initialize(MovieCameraFlowNodeKind kind,
    MovieCameraFlowHost *host, const MovieCameraFlowInputs *inputs);
void movie_camera_flow_node_activate(MovieCameraFlowNodeKind kind,
    MovieCameraFlowHost *host, const MovieCameraFlowInputs *inputs, u32 active_mask);
bool movie_camera_flow_node_update(MovieCameraFlowNodeKind kind,
    const MovieCameraFlowHost *host, MovieCameraFlowCamera *out);
```
Active mask bits are Camera pos/dir/roll/active = 0..3 and YPR yaw/pitch/roll = 0..2. Update writes position/direction/ypr from the current camera; only the relevant fields are consumed by each node type.

- [ ] Add tests and a target without the implementation; confirm compile RED.
- [ ] Implement the reference branches using `movie_camera_orientation_ypr` and `movie_camera_angles_ypr_direction`; normalize with `sqrtf` and divide all three components.
- [ ] Run the full new test GREEN and existing `test_movie_camera_math` unchanged.
- [ ] Mutate local checks, active-port fallbacks, zero-direction guard, normalization, apply preservation, Initialize policies, and Update fields; require RED and restore.
- [ ] Commit `movie: port camera flow node logic`.

### Task 2: Docs and delivery

- [ ] Append `movie_sequence.md`, update `missing_capabilities.md` and `Implementation_Status.md`, explicitly leaving break_flow/core_app integration open.
- [ ] Run ordinary full build/CTest and ASan+UBSan focused tests including both camera tests and naming contract.
- [ ] Obtain read-only review, fix findings, record actual counts, commit docs, rebase, and push without force.
