#include <movie/movie_camera_flow_node.h>

#include <float.h>
#include <math.h>

static bool camera_finite(const MovieCameraFlowCamera *camera) {
    return isfinite(camera->position.x) && isfinite(camera->position.y) &&
           isfinite(camera->position.z) && isfinite(camera->direction.x) &&
           isfinite(camera->direction.y) && isfinite(camera->direction.z) &&
           isfinite(camera->ypr.x) && isfinite(camera->ypr.y) && isfinite(camera->ypr.z);
}

static bool apply_camera(MovieCameraFlowHost *host) {
    MovieCameraFlowCamera camera = host->camera;
    const MovieCameraMat3 matrix = movie_camera_orientation_ypr(camera.ypr);
    camera.direction.x = matrix.m[0][1];
    camera.direction.y = matrix.m[1][1];
    camera.direction.z = matrix.m[2][1];
    camera.ypr = movie_camera_angles_ypr_matrix(&matrix);
    if (!camera_finite(&camera)) return false;
    host->camera = camera;
    host->applied = camera;
    host->apply_count++;
    return true;
}

void movie_camera_flow_node_initialize(MovieCameraFlowNodeKind kind,
    MovieCameraFlowHost *host, const MovieCameraFlowInputs *inputs) {
    host->regularly_updated = kind == MOVIE_CAMERA_FLOW_YPR ? true : inputs->active;
}

void movie_camera_flow_node_activate(MovieCameraFlowNodeKind kind,
    MovieCameraFlowHost *host, const MovieCameraFlowInputs *inputs, u32 active_mask) {
    if (!host->entity_is_local_player) return;
    if (!camera_finite(&host->camera)) return;
    MovieCameraFlowHost next = *host;
    if (kind == MOVIE_CAMERA_FLOW_YPR) {
        if (active_mask & 1u) next.camera.ypr.x = inputs->yaw;
        if (active_mask & 2u) next.camera.ypr.y = inputs->pitch;
        if (active_mask & 4u) next.camera.ypr.z = inputs->roll;
        if (apply_camera(&next)) *host = next;
        return;
    }
    MovieCameraFlowCamera camera = host->camera;
    if (active_mask & 1u) camera.position = inputs->position;
    if (active_mask & 2u) camera.direction = inputs->direction;
    if (active_mask & 4u) camera.ypr.z = inputs->roll;
    if (active_mask & 8u) next.regularly_updated = inputs->active;
    if (!camera_finite(&camera)) return;
    MovieVec3 direction = camera.direction;
    const f32 len2 = direction.x * direction.x + direction.y * direction.y +
                     direction.z * direction.z;
    if (len2 > 0.0f || direction.x != 0.0f || direction.y != 0.0f || direction.z != 0.0f) {
        if (len2 > 0.0f && isfinite(len2)) {
            const f32 inv_len = 1.0f / sqrtf(len2 + FLT_MIN);
            direction.x *= inv_len;
            direction.y *= inv_len;
            direction.z *= inv_len;
        } else {
            const double wide_len2 = (double)direction.x * direction.x +
                                     (double)direction.y * direction.y +
                                     (double)direction.z * direction.z;
            const double inv_len = 1.0 / sqrt(wide_len2);
            direction.x = (f32)(direction.x * inv_len);
            direction.y = (f32)(direction.y * inv_len);
            direction.z = (f32)(direction.z * inv_len);
        }
        camera.ypr = movie_camera_angles_ypr_direction(direction, camera.ypr.z);
        next.camera = camera;
        if (apply_camera(&next)) *host = next;
    } else {
        *host = next;
    }
}

bool movie_camera_flow_node_update(MovieCameraFlowNodeKind kind,
    const MovieCameraFlowHost *host, MovieCameraFlowCamera *out) {
    (void)kind;
    if (!host->entity_is_local_player) return false;
    if (!camera_finite(&host->camera)) return false;
    *out = host->camera;
    return true;
}
