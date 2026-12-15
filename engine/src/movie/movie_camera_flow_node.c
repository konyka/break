#include <movie/movie_camera_flow_node.h>

#include <float.h>
#include <math.h>

static void apply_camera(MovieCameraFlowHost *host) {
    const MovieCameraMat3 matrix = movie_camera_orientation_ypr(host->camera.ypr);
    host->camera.direction.x = matrix.m[0][1];
    host->camera.direction.y = matrix.m[1][1];
    host->camera.direction.z = matrix.m[2][1];
    host->camera.ypr = movie_camera_angles_ypr_matrix(&matrix);
    host->applied = host->camera;
    host->apply_count++;
}

void movie_camera_flow_node_initialize(MovieCameraFlowNodeKind kind,
    MovieCameraFlowHost *host, const MovieCameraFlowInputs *inputs) {
    host->regularly_updated = kind == MOVIE_CAMERA_FLOW_YPR ? true : inputs->active;
}

void movie_camera_flow_node_activate(MovieCameraFlowNodeKind kind,
    MovieCameraFlowHost *host, const MovieCameraFlowInputs *inputs, u32 active_mask) {
    if (!host->entity_is_local_player) return;
    if (kind == MOVIE_CAMERA_FLOW_YPR) {
        if (active_mask & 1u) host->camera.ypr.x = inputs->yaw;
        if (active_mask & 2u) host->camera.ypr.y = inputs->pitch;
        if (active_mask & 4u) host->camera.ypr.z = inputs->roll;
        apply_camera(host);
        return;
    }
    MovieCameraFlowCamera camera = host->camera;
    if (active_mask & 1u) camera.position = inputs->position;
    if (active_mask & 2u) camera.direction = inputs->direction;
    if (active_mask & 4u) camera.ypr.z = inputs->roll;
    if (active_mask & 8u) host->regularly_updated = inputs->active;
    MovieVec3 direction = camera.direction;
    const f32 len2 = direction.x * direction.x + direction.y * direction.y +
                     direction.z * direction.z;
    if (len2 > 0.0f) {
        const f32 inv_len = 1.0f / sqrtf(len2 + FLT_MIN);
        direction.x *= inv_len;
        direction.y *= inv_len;
        direction.z *= inv_len;
        camera.ypr = movie_camera_angles_ypr_direction(direction, camera.ypr.z);
        host->camera = camera;
        apply_camera(host);
    }
}

bool movie_camera_flow_node_update(MovieCameraFlowNodeKind kind,
    const MovieCameraFlowHost *host, MovieCameraFlowCamera *out) {
    (void)kind;
    if (!host->entity_is_local_player) return false;
    *out = host->camera;
    return true;
}
