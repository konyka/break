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
    for (u32 i = 0u; i < 4u; ++i) movie_float_track_init(&node->shake_mult[i]);
    for (u32 i = 0u; i < 3u; ++i) movie_float_track_init(&node->dof[i]);
    movie_track_init(&node->focus, MOVIE_KEY_SELECT);
    node->last_focus_key = -1;
    for (u32 i = 0u; i < MOVIE_CAMERA_SHAKE_COUNT; ++i) {
        node->shake[i].amplitude = (MovieVec3){1.0f, 1.0f, 1.0f};
        node->shake[i].frequency = (MovieVec3){1.0f, 1.0f, 1.0f};
        node->shake[i].reset_phase = true;
    }
}

void movie_camera_node_create_shake_track(MovieCameraNode *node) {
    f32 v[4];
    if (!node) return;
    v[0] = node->shake[0].amplitude_mult;
    v[1] = node->shake[1].amplitude_mult;
    v[2] = node->shake[0].frequency_mult;
    v[3] = node->shake[1].frequency_mult;
    for (u32 i = 0u; i < 4u; ++i) {
        movie_float_track_init(&node->shake_mult[i]);
        (void)movie_float_track_set_value(&node->shake_mult[i], 0.0f, v[i], true);
    }
    node->has_shake_mult = true;
}

/* ShakeParam::ApplyCameraShake, angles in degrees. */
static MovieVec3 apply_shake(MovieCameraShake *s, const MovieNoise *noise, f32 time,
                             f32 prev_time, MovieVec3 angles) {
    const f32 noise_amp = s->amplitude_mult * s->noise_amp_mult;
    const f32 noise_freq = s->frequency_mult * s->noise_freq_mult;
    if (s->reset_phase) {
        const f32 t = time + s->time_offset;
        s->phase.x = (t + 15.0f) * s->frequency.x * s->frequency_mult;
        s->phase.y = (t + 55.1f) * s->frequency.y * s->frequency_mult;
        s->phase.z = (t + 101.2f) * s->frequency.z * s->frequency_mult;
        s->phase_noise.x = (t + 70.0f) * s->frequency.x * noise_freq;
        s->phase_noise.y = (t + 10.0f) * s->frequency.y * noise_freq;
        s->phase_noise.z = (t + 30.5f) * s->frequency.z * noise_freq;
        s->reset_phase = false;
    } else {
        const f32 t = time - prev_time;
        s->phase.x += t * s->frequency.x * s->frequency_mult;
        s->phase.y += t * s->frequency.y * s->frequency_mult;
        s->phase.z += t * s->frequency.z * s->frequency_mult;
        s->phase_noise.x += t * s->frequency.x * noise_freq;
        s->phase_noise.y += t * s->frequency.y * noise_freq;
        s->phase_noise.z += t * s->frequency.z * noise_freq;
    }
    angles.x += movie_noise_1d(noise, s->phase.x) * s->amplitude.x * s->amplitude_mult +
                movie_noise_1d(noise, s->phase_noise.x) * s->amplitude.x * noise_amp;
    angles.y += movie_noise_1d(noise, s->phase.y) * s->amplitude.y * s->amplitude_mult +
                movie_noise_1d(noise, s->phase_noise.y) * s->amplitude.y * noise_amp;
    angles.z += movie_noise_1d(noise, s->phase.z) * s->amplitude.z * s->amplitude_mult +
                movie_noise_1d(noise, s->phase_noise.z) * s->amplitude.z * noise_amp;
    return angles;
}

/* Quat::SetRotationXYZ */
static MovieQuat rotation_xyz(MovieVec3 a) {
    const f32 sx = sinf(a.x * 0.5f), cx = cosf(a.x * 0.5f);
    const f32 sy = sinf(a.y * 0.5f), cy = cosf(a.y * 0.5f);
    const f32 sz = sinf(a.z * 0.5f), cz = cosf(a.z * 0.5f);
    MovieQuat q;
    q.w = cx * cy * cz + sx * sy * sz;
    q.x = cz * cy * sx - sz * sy * cx;
    q.y = cz * sy * cx + sz * cy * sx;
    q.z = sz * cy * cx - cz * sy * sx;
    return q;
}

bool movie_camera_node_animate_shake(MovieCameraNode *node, f32 time, f32 frame_time,
                                     bool single_frame) {
    const f32 pi = 3.14159265358979323846f;
    bool animated = false;
    f32 mult[4];
    if (!node || !isfinite(time) || !isfinite(frame_time) ||
        !movie_track_type_allowed(node->entity.track_mask, 19)) {
        return false;
    }
    mult[0] = node->shake[0].amplitude_mult;
    mult[1] = node->shake[1].amplitude_mult;
    mult[2] = node->shake[0].frequency_mult;
    mult[3] = node->shake[1].frequency_mult;
    if (node->has_shake_mult) {
        for (u32 i = 0u; i < 4u; ++i) {
            f32 v = mult[i];
            (void)movie_float_track_get_value(&node->shake_mult[i], time, &v);
            mult[i] = v;
        }
    }
    if (mult[0] != node->shake[0].amplitude_mult || mult[1] != node->shake[1].amplitude_mult ||
        mult[2] != node->shake[0].frequency_mult || mult[3] != node->shake[1].frequency_mult) {
        node->shake[0].amplitude_mult = mult[0];
        node->shake[1].amplitude_mult = mult[1];
        node->shake[0].frequency_mult = mult[2];
        node->shake[1].frequency_mult = mult[3];
        animated = true;
    }
    if (node->entity_id != 0u && node->noise && !single_frame && node->has_shake_mult &&
        (node->shake[0].amplitude_mult != 0.0f || node->shake[1].amplitude_mult != 0.0f)) {
        MovieVec3 pos = node->entity.pos, scale = node->entity.scale;
        MovieQuat rotation = node->entity.rotate;
        MovieVec3 angles;
        if (node->entity.hooks.get_transform) {
            node->entity.hooks.get_transform(node->entity.hooks.user, &pos, &rotation, &scale);
        }
        angles = movie_angles_xyz(rotation);
        angles.x = angles.x * 180.0f / pi;
        angles.y = angles.y * 180.0f / pi;
        angles.z = angles.z * 180.0f / pi;
        for (u32 i = 0u; i < MOVIE_CAMERA_SHAKE_COUNT; ++i) {
            if (node->shake[i].amplitude_mult != 0.0f) {
                angles = apply_shake(&node->shake[i], node->noise, frame_time, node->prev_time,
                                     angles);
            }
        }
        angles.x = angles.x * pi / 180.0f;
        angles.y = angles.y * pi / 180.0f;
        angles.z = angles.z * pi / 180.0f;
        rotation = rotation_xyz(angles);
        node->entity.rotate = rotation;
        if (node->entity.hooks.set_rotation) {
            node->entity.hooks.set_rotation(node->entity.hooks.user, rotation);
        }
        node->prev_time = frame_time;
        animated = true;
    }
    return animated;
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
    MovieVec3 dof = node->dof_value;
    movie_entity_node_animate(&node->entity, time, resetting);
    if (movie_track_type_allowed(node->entity.track_mask, 20) && node->has_dof) {
        (void)movie_float_track_get_value(&node->dof[0], time, &dof.x);
        (void)movie_float_track_get_value(&node->dof[1], time, &dof.y);
        (void)movie_float_track_get_value(&node->dof[2], time, &dof.z);
    }
    fov = node->fov_degrees;
    if (movie_track_type_allowed(node->entity.track_mask, 4) && node->has_fov) {
        (void)movie_float_track_get_value(&node->fov, time, &fov);
    }
    if (node->camera_params && node->entity_id != 0u &&
        node->camera_params->camera_entity == node->entity_id) {
        node->camera_params->fov = fov * (3.14159265358979323846f / 180.0f);
        if (node->post_effect) {
            void *u = node->post_effect_user;
            if (node->has_dof) {
                node->post_effect(u, "Dof_Active", 1.0f);
                node->post_effect(u, "Dof_FocusDistance", dof.x);
                node->post_effect(u, "Dof_FocusRange", dof.y);
                node->post_effect(u, "Dof_BlurAmount", dof.z);
            } else {
                node->post_effect(u, "Dof_Active", 0.0f);
            }
        }
    }
    node->fov_degrees = fov;
    node->dof_value = dof;
}

void movie_camera_node_reset(MovieCameraNode *node) {
    if (!node) return;
    movie_entity_node_reset(&node->entity);
    node->last_focus_key = -1;
}

void movie_camera_node_animate_focus(MovieCameraNode *node, f32 time, bool single_frame) {
    MovieKey key;
    i32 index;
    if (!node || !node->has_focus || !isfinite(time) ||
        !movie_track_type_allowed(node->entity.track_mask, 9)) {
        return;
    }
    memset(&key, 0, sizeof(key));
    index = movie_track_active_key(&node->focus, time, &key);
    if (index != node->last_focus_key && (!single_frame || key.time == time)) {
        /* ApplyFocusKey */
        node->focus_entity = 0u;
        if (key.u.select.selection[0] && node->find_entity) {
            node->focus_entity = node->find_entity(node->find_entity_user, key.u.select.selection);
        }
    }
    node->last_focus_key = index;
}

bool movie_camera_node_set_param_vec3(MovieCameraNode *node, f32 time, MovieCameraParam param,
                                      MovieVec3 value) {
    (void)time;
    if (!node || !isfinite(value.x) || !isfinite(value.y) || !isfinite(value.z)) return false;
    switch (param) {
    case MOVIE_CAMERA_SHAKE_AMP_A:
        node->shake[0].amplitude = value;
        break;
    case MOVIE_CAMERA_SHAKE_AMP_B:
        node->shake[1].amplitude = value;
        break;
    case MOVIE_CAMERA_SHAKE_FREQ_A:
        node->shake[0].frequency = value;
        node->shake[0].reset_phase = true;
        break;
    case MOVIE_CAMERA_SHAKE_FREQ_B:
        node->shake[1].frequency = value;
        node->shake[1].reset_phase = true;
        break;
    default:
        break;
    }
    return false;
}

bool movie_camera_node_get_param_vec3(const MovieCameraNode *node, f32 time,
                                      MovieCameraParam param, MovieVec3 *out_value) {
    (void)time;
    if (!node || !out_value) return false;
    switch (param) {
    case MOVIE_CAMERA_SHAKE_AMP_A:
        *out_value = node->shake[0].amplitude;
        return true;
    case MOVIE_CAMERA_SHAKE_AMP_B:
        *out_value = node->shake[1].amplitude;
        return true;
    case MOVIE_CAMERA_SHAKE_FREQ_A:
        *out_value = node->shake[0].frequency;
        return true;
    case MOVIE_CAMERA_SHAKE_FREQ_B:
        *out_value = node->shake[1].frequency;
        return true;
    default:
        return false;
    }
}

bool movie_camera_node_set_param_vec4(MovieCameraNode *node, f32 time, MovieCameraParam param,
                                      MovieVec4 value) {
    (void)time;
    if (!node || !isfinite(value.x) || !isfinite(value.y) || !isfinite(value.z) ||
        !isfinite(value.w)) {
        return false;
    }
    switch (param) {
    case MOVIE_CAMERA_SHAKE_MULT:
        node->shake[0].amplitude_mult = value.x;
        node->shake[1].amplitude_mult = value.y;
        node->shake[0].frequency_mult = value.z;
        node->shake[1].frequency_mult = value.w;
        break;
    case MOVIE_CAMERA_SHAKE_NOISE:
        node->shake[0].noise_amp_mult = value.x;
        node->shake[1].noise_amp_mult = value.y;
        node->shake[0].noise_freq_mult = value.z;
        node->shake[1].noise_freq_mult = value.w;
        break;
    case MOVIE_CAMERA_SHAKE_WORKING:
        node->shake[0].time_offset = value.x;
        node->shake[1].time_offset = value.y;
        node->shake[0].reset_phase = true;
        node->shake[1].reset_phase = true;
        break;
    default:
        break;
    }
    return false;
}

bool movie_camera_node_get_param_vec4(const MovieCameraNode *node, f32 time,
                                      MovieCameraParam param, MovieVec4 *out_value) {
    (void)time;
    if (!node || !out_value) return false;
    switch (param) {
    case MOVIE_CAMERA_SHAKE_MULT:
        *out_value = (MovieVec4){node->shake[0].amplitude_mult, node->shake[1].amplitude_mult,
                                node->shake[0].frequency_mult, node->shake[1].frequency_mult};
        return true;
    case MOVIE_CAMERA_SHAKE_NOISE:
        *out_value = (MovieVec4){node->shake[0].noise_amp_mult, node->shake[1].noise_amp_mult,
                                node->shake[0].noise_freq_mult, node->shake[1].noise_freq_mult};
        return true;
    case MOVIE_CAMERA_SHAKE_WORKING:
        *out_value = (MovieVec4){node->shake[0].time_offset, node->shake[1].time_offset, 0.0f, 0.0f};
        return true;
    default:
        return false;
    }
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
