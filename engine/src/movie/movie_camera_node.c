#include "movie_camera_node.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

void movie_camera_node_init(MovieCameraNode *node, const char *name, u32 entity_id,
                            const MovieEntityNodeHooks *hooks, MovieCameraParams *camera_params) {
    if (!node) return;
    memset(node, 0, sizeof(*node));
    movie_entity_node_init(&node->entity, hooks);
    snprintf(node->name, sizeof(node->name), "%s", name ? name : "");
    node->entity_id = entity_id;
    movie_float_track_init(&node->fov);
    node->fov_degrees = 60.0f;
    node->camera_params = camera_params;
}

void movie_camera_node_create_fov_track(MovieCameraNode *node) {
    if (!node) return;
    movie_float_track_init(&node->fov);
    (void)movie_float_track_set_value(&node->fov, 0.0f, node->fov_degrees, true);
    node->has_fov = true;
}

f32 movie_camera_node_fov(MovieCameraNode *node, f32 time) {
    f32 value;
    if (!node) return 0.0f;
    if (node->has_fov && movie_float_track_get_value(&node->fov, time, &value)) return value;
    return node->fov_degrees;
}

void movie_camera_node_animate(MovieCameraNode *node, f32 time, bool resetting) {
    f32 fov;
    if (!node || !isfinite(time)) return;
    movie_entity_node_animate(&node->entity, time, resetting);
    fov = node->fov_degrees;
    if (node->has_fov) (void)movie_float_track_get_value(&node->fov, time, &fov);
    if (node->camera_params && node->entity_id != 0u &&
        node->camera_params->camera_entity == node->entity_id) {
        node->camera_params->fov = fov * (3.14159265358979323846f / 180.0f);
    }
    node->fov_degrees = fov;
}

void movie_camera_node_reset(MovieCameraNode *node) {
    if (node) movie_entity_node_reset(&node->entity);
}

bool movie_camera_node_set_fov(void *set, const char *name, f32 time, f32 *out_degrees) {
    MovieCameraNodeSet *s = (MovieCameraNodeSet *)set;
    if (!s || !name || !out_degrees) return false;
    for (u32 i = 0u; i < s->count; ++i) {
        if (s->nodes[i] && strcmp(s->nodes[i]->name, name) == 0) {
            *out_degrees = movie_camera_node_fov(s->nodes[i], time);
            return true;
        }
    }
    return false;
}
