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
    movie_track_init(&node->sequence, MOVIE_KEY_SEQUENCE);
    movie_track_init(&node->music, MOVIE_KEY_MUSIC);
    movie_float_track_init(&node->time_warp);
    movie_track_init(&node->capture, MOVIE_KEY_CAPTURE);
    if (hooks) node->hooks = *hooks;
    node->camera_params = camera_params;
    node->last_camera_key = -1;
    node->last_event_key = -1;
    node->last_console_key = -1;
    node->last_go_to_key = -1;
    node->last_sequence_key = -1;
    node->last_music_key = -1;
    node->last_capture_key = -1;
    node->capture_ended = true;
}

void movie_scene_node_reset(MovieSceneNode *node) {
    if (!node) return;
    if (node->camera_params && node->camera_params->camera_entity != 0u &&
        node->camera_params->camera_entity == node->current_camera_entity) {
        node->camera_params->camera_entity = 0u;
        node->camera_params->fov = 0.0f;
        node->camera_params->just_activated = true;
    }
    if (node->last_sequence_key >= 0 && node->has_sequence && node->hooks.stop_sequence) {
        const MovieKey *last = movie_track_key(&node->sequence, (u32)node->last_sequence_key);
        if (last) node->hooks.stop_sequence(node->hooks.user, last->u.sequence.selection);
    }
    if (node->music_mood_set) {
        if (node->hooks.music_enable_events) node->hooks.music_enable_events(node->hooks.user, true);
        node->music_mood_set = false;
    }
    if (node->has_time_warp && node->hooks.set_time_scale) {
        node->hooks.set_time_scale(node->hooks.user, 1.0f);
    }
    if (!node->capture_ended) {
        if (node->hooks.capture_end) node->hooks.capture_end(node->hooks.user);
        node->capture_ended = true;
    }
    node->last_camera_key = -1;
    node->last_event_key = -1;
    node->last_console_key = -1;
    node->last_go_to_key = -1;
    node->last_sequence_key = -1;
    node->last_music_key = -1;
    node->last_capture_key = -1;
    node->current_camera_entity = 0u;
}

/* The key's duration from its sequence, as Activate and ApplySequenceKey
 * set it; false when the sequence is not known. */
static bool key_duration_from_sequence(MovieSceneNode *node, MovieKey *key) {
    f32 length = 0.0f;
    if (!node->hooks.find_sequence ||
        !node->hooks.find_sequence(node->hooks.user, key->u.sequence.selection, &length)) {
        return false;
    }
    if (key->u.sequence.override_times) {
        const f32 d = key->u.sequence.end_time - key->u.sequence.start_time;
        key->u.sequence.duration = d > 0.0f ? d : 0.0f;
    } else {
        key->u.sequence.duration = length;
    }
    return true;
}

void movie_scene_node_activate(MovieSceneNode *node) {
    if (!node || !node->has_sequence) return;
    for (u32 i = 0u; i < movie_track_key_count(&node->sequence); ++i) {
        MovieKey key = *movie_track_key(&node->sequence, i);
        if (key_duration_from_sequence(node, &key)) (void)movie_track_set_key(&node->sequence, i, &key);
    }
}

/* ApplySequenceKey */
static void apply_sequence(MovieSceneNode *node, i32 prev, i32 curr, MovieKey *key) {
    if (!key->u.sequence.do_not_stop && prev >= 0 && node->hooks.stop_sequence) {
        const MovieKey *previous = movie_track_key(&node->sequence, (u32)prev);
        if (previous) node->hooks.stop_sequence(node->hooks.user, previous->u.sequence.selection);
    }
    if (curr >= 0 && key->u.sequence.selection[0]) {
        f32 start = NAN, end = NAN;
        if (key_duration_from_sequence(node, key)) {
            if (key->u.sequence.override_times) {
                start = key->u.sequence.start_time;
                end = key->u.sequence.end_time;
            }
            (void)movie_track_set_key(&node->sequence, (u32)curr, key);
        }
        if (node->hooks.play_sequence) {
            node->hooks.play_sequence(node->hooks.user, key->u.sequence.selection, start, end);
        }
    }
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
    if (node->has_music) {
        const i32 index = movie_track_active_key(&node->music, time, &key);
        if (index != node->last_music_key && index >= 0 && (!single_frame || key.time == time)) {
            if (key.u.music.type == 0) {
                node->music_mood_set = true;
                if (node->hooks.music_enable_events) {
                    node->hooks.music_enable_events(node->hooks.user, false);
                }
                if (node->hooks.music_set_mood) {
                    node->hooks.music_set_mood(node->hooks.user, key.u.music.mood);
                }
            }
        }
        node->last_music_key = index;
    }
    if (node->has_time_warp) {
        f32 scale = 0.0f;
        (void)movie_float_track_get_value(&node->time_warp, time, &scale);
        if (scale < 0.0f) scale = 0.0f;
        if (node->hooks.set_time_scale) node->hooks.set_time_scale(node->hooks.user, scale);
    }
    if (node->has_capture) {
        i32 index;
        bool just_ended;
        memset(&key, 0, sizeof(key));
        index = movie_track_active_key(&node->capture, time, &key);
        just_ended = !node->capture_ended && key.time + key.u.capture.duration < time;
        if (!single_frame && !(node->editor && !node->editor_play_mode)) {
            if (index != node->last_capture_key && index >= 0) {
                if (!node->capture_ended) {
                    if (node->hooks.capture_end) node->hooks.capture_end(node->hooks.user);
                    node->capture_ended = true;
                }
                if (node->hooks.capture_start) node->hooks.capture_start(node->hooks.user, &key);
                if (!key.u.capture.once) node->capture_ended = false;
                node->last_capture_key = index;
            } else if (just_ended) {
                if (node->hooks.capture_end) node->hooks.capture_end(node->hooks.user);
                node->capture_ended = true;
            }
        }
    }
    if (node->has_go_to) {
        const i32 index = movie_track_active_key(&node->go_to, time, &key);
        if (index != node->last_go_to_key && index >= 0 && !single_frame &&
            key.u.discrete_value >= 0 && node->hooks.go_to_frame) {
            node->hooks.go_to_frame(node->hooks.user, key.u.discrete_value);
        }
        node->last_go_to_key = index;
    }
    if (node->has_sequence) {
        const i32 index = movie_track_active_key(&node->sequence, time, &key);
        const bool playing =
            index >= 0 && node->hooks.sequence_is_playing &&
            node->hooks.sequence_is_playing(node->hooks.user, key.u.sequence.selection);
        if (index != node->last_sequence_key || !playing) {
            if (index < 0) memset(&key, 0, sizeof(key));
            apply_sequence(node, node->last_sequence_key, index, &key);
        }
        node->last_sequence_key = index;
    }
    node->time = time;
}
