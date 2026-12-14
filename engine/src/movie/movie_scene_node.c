#include "movie_scene_node.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

void movie_scene_node_init(MovieSceneNode *node, const MovieSceneNodeHooks *hooks,
                           MovieCameraParams *camera_params) {
    if (!node) return;
    memset(node, 0, sizeof(*node));
    movie_track_init(&node->camera, MOVIE_KEY_SELECT);
    movie_track_init(&node->events, MOVIE_KEY_EVENT);
    movie_track_init(&node->console, MOVIE_KEY_CONSOLE);
    movie_track_init(&node->go_to, MOVIE_KEY_DISCRETE_FLOAT);
    if (hooks) node->hooks = *hooks;
    node->camera_params = camera_params;
    node->last_camera_key = -1;
    node->last_event_key = -1;
    node->last_console_key = -1;
    node->last_go_to_key = -1;
}

void movie_scene_node_reset(MovieSceneNode *node) {
    if (!node) return;
    if (node->camera_params && node->camera_params->camera_entity != 0u &&
        node->camera_params->camera_entity == node->current_camera_entity) {
        node->camera_params->camera_entity = 0u;
        node->camera_params->fov = 0.0f;
        node->camera_params->just_activated = true;
    }
    node->last_camera_key = -1;
    node->last_event_key = -1;
    node->last_console_key = -1;
    node->last_go_to_key = -1;
    node->current_camera_entity = 0u;
}

/* ApplyCameraKey */
static void apply_camera(MovieSceneNode *node, const char *name, f32 time) {
    MovieCameraParams params = {0u, 0.0f, true};
    f32 fov = 60.0f;
    if (node->hooks.find_entity) params.camera_entity = node->hooks.find_entity(node->hooks.user, name);
    if (node->hooks.camera_fov &&
        node->hooks.camera_fov(node->hooks.camera_fov_user ? node->hooks.camera_fov_user
                                                           : node->hooks.user,
                               name, time, &fov)) {
        params.fov = fov * (3.14159265358979323846f / 180.0f);
    }
    node->current_camera_entity = params.camera_entity;
    if (node->camera_params) *node->camera_params = params;
}

void movie_scene_node_animate(MovieSceneNode *node, f32 time, bool single_frame, bool resetting) {
    const char *override_name = NULL;
    u32 override_entity = 0u;
    MovieKey key;
    if (!node || !isfinite(time) || resetting) return;
    if (node->hooks.override_camera) override_name = node->hooks.override_camera(node->hooks.user);
    if (override_name && override_name[0] && node->hooks.find_entity) {
        override_entity = node->hooks.find_entity(node->hooks.user, override_name);
    }
    if (override_entity != 0u) {
        if (!node->camera_params || override_entity != node->camera_params->camera_entity) {
            char name[MOVIE_SELECT_NAME_SIZE];
            snprintf(name, sizeof(name), "%s", override_name);
            apply_camera(node, name, time);
        }
    } else if (node->has_camera) {
        const i32 index = movie_track_active_key(&node->camera, time, &key);
        if (index != node->last_camera_key) {
            /* The reference applies the key even when none is active (-1):
             * an empty selection, so no entity and no field of view. */
            apply_camera(node, index >= 0 ? key.u.select.selection : "", time);
        }
        node->last_camera_key = index;
    }
    if (node->has_events) {
        const i32 index = movie_track_active_key(&node->events, time, &key);
        if (index != node->last_event_key && index >= 0 && node->hooks.global_event) {
            char name[MOVIE_EVENT_NAME_SIZE + 8u];
            snprintf(name, sizeof(name), "Event_%s", key.u.event.event);
            node->hooks.global_event(node->hooks.user, name);
        }
        node->last_event_key = index;
    }
    if (node->has_console) {
        const i32 index = movie_track_active_key(&node->console, time, &key);
        if (index != node->last_console_key && index >= 0) {
            if ((!single_frame || key.time == time) && key.u.command[0] && node->hooks.console) {
                node->hooks.console(node->hooks.user, key.u.command);
            }
        }
        node->last_console_key = index;
    }
    if (node->has_go_to) {
        const i32 index = movie_track_active_key(&node->go_to, time, &key);
        if (index != node->last_go_to_key && index >= 0 && !single_frame &&
            key.u.discrete_value >= 0 && node->hooks.go_to_frame) {
            node->hooks.go_to_frame(node->hooks.user, key.u.discrete_value);
        }
        node->last_go_to_key = index;
    }
    node->time = time;
}
