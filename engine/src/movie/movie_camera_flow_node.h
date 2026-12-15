#pragma once

#include <movie/movie_camera_math.h>

/* CFlowNode_Camera and CFlowNode_CameraYPR. */
typedef enum MovieCameraFlowNodeKind {
    MOVIE_CAMERA_FLOW_CAMERA,
    MOVIE_CAMERA_FLOW_YPR
} MovieCameraFlowNodeKind;

/* The system-camera values read by GetPosition, GetViewdir and GetAngles. */
typedef struct MovieCameraFlowCamera {
    MovieVec3 position;
    MovieVec3 direction;
    MovieVec3 ypr;
} MovieCameraFlowCamera;

/* Host state plus the last SetViewCamera and SetRegularlyUpdated effects. */
typedef struct MovieCameraFlowHost {
    bool entity_is_local_player;
    MovieCameraFlowCamera camera;
    MovieCameraFlowCamera applied;
    u32 apply_count;
    bool regularly_updated;
} MovieCameraFlowHost;

/* Camera uses position/direction/roll/active; YPR uses yaw/pitch/roll. */
typedef struct MovieCameraFlowInputs {
    MovieVec3 position;
    MovieVec3 direction;
    f32 roll;
    f32 yaw;
    f32 pitch;
    bool active;
} MovieCameraFlowInputs;

/* eFE_Initialize: Camera reads active (default true); YPR always enables. */
void movie_camera_flow_node_initialize(MovieCameraFlowNodeKind kind,
    MovieCameraFlowHost *host, const MovieCameraFlowInputs *inputs);
/* eFE_Activate: Camera mask pos/dir/roll/active = bits 0..3; YPR bits 0..2. */
void movie_camera_flow_node_activate(MovieCameraFlowNodeKind kind,
    MovieCameraFlowHost *host, const MovieCameraFlowInputs *inputs, u32 active_mask);
/* eFE_Update: current camera outputs, false for a non-local target entity. */
bool movie_camera_flow_node_update(MovieCameraFlowNodeKind kind,
    const MovieCameraFlowHost *host, MovieCameraFlowCamera *out);
