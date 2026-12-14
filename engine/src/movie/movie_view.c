#include "movie_view.h"

#include <math.h>
#include <string.h>

static MovieQuat vq(f32 w, f32 x, f32 y, f32 z) {
    MovieQuat q = {w, x, y, z};
    return q;
}

static MovieQuat vq_identity(void) { return vq(1.0f, 0.0f, 0.0f, 0.0f); }

static f32 vq_dot(MovieQuat a, MovieQuat b) { return a.w * b.w + a.x * b.x + a.y * b.y + a.z * b.z; }

/* The reference operator *: q * p. */
static MovieQuat vq_mul(MovieQuat q, MovieQuat p) {
    return vq(q.w * p.w - (q.x * p.x + q.y * p.y + q.z * p.z),
              q.y * p.z - q.z * p.y + q.w * p.x + q.x * p.w,
              q.z * p.x - q.x * p.z + q.w * p.y + q.y * p.w,
              q.x * p.y - q.y * p.x + q.w * p.z + q.z * p.w);
}

static MovieQuat vq_normalize(MovieQuat q) {
    const f32 d = 1.0f / sqrtf(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
    return vq(q.w * d, q.x * d, q.y * d, q.z * d);
}

/* Quat::SetNlerp */
static MovieQuat vq_nlerp(MovieQuat p, MovieQuat q, f32 t) {
    if (vq_dot(p, q) < 0.0f) q = vq(-q.w, -q.x, -q.y, -q.z);
    return vq_normalize(vq(p.w + (q.w - p.w) * t, p.x + (q.x - p.x) * t,
                           p.y + (q.y - p.y) * t, p.z + (q.z - p.z) * t));
}

/* Quat::SetSlerp */
static MovieQuat vq_slerp(MovieQuat p, MovieQuat q, f32 t) {
    MovieQuat q2;
    f32 cosine = vq_dot(p, q);
    f32 sine, angle;
    if (cosine < 0.0f) {
        cosine = -cosine;
        q = vq(-q.w, -q.x, -q.y, -q.z);
    }
    if (cosine > 0.9999f) return vq_nlerp(p, q, t);
    q2 = vq(q.w - p.w * cosine, q.x - p.x * cosine, q.y - p.y * cosine, q.z - p.z * cosine);
    sine = sqrtf(vq_dot(q2, q2));
    angle = atan2f(sine, cosine) * t;
    {
        const f32 s = sinf(angle), c = cosf(angle);
        return vq(p.w * c + q2.w * s / sine, p.x * c + q2.x * s / sine,
                  p.y * c + q2.y * s / sine, p.z * c + q2.z * s / sine);
    }
}

void movie_view_params_init(MovieViewParams *params) {
    memset(params, 0, sizeof(*params));
    params->rotation = vq_identity();
    params->blend = true;
    params->blend_pos_speed = 5.0f;
    params->blend_rot_speed = 10.0f;
    params->blend_rot_offset = vq_identity();
    params->rotation_last = vq_identity();
}

void movie_view_params_blend_from(MovieViewParams *params, const MovieViewParams *from) {
    params->position_last = from->position;
    params->rotation_last = from->rotation;
    params->blend = true;
    params->view_id_last = 0xffu;
}

void movie_view_params_save_last(MovieViewParams *params) {
    if (params->view_id_last != 0xffu) {
        params->position_last = params->position;
        params->rotation_last = params->rotation;
    } else {
        params->view_id_last = 0xfeu;
    }
}

void movie_view_params_update_blending(MovieViewParams *params, f32 frame_time) {
    if (params->blend) {
        if (params->view_id_last != params->view_id) {
            params->blend_pos_offset.x = params->position_last.x - params->position.x;
            params->blend_pos_offset.y = params->position_last.y - params->position.y;
            params->blend_pos_offset.z = params->position_last.z - params->position.z;
            /* (rotationLast / rotation) = !rotation * rotationLast */
            {
                const MovieQuat r = params->rotation;
                params->blend_rot_offset =
                    vq_normalize(vq_mul(vq(r.w, -r.x, -r.y, -r.z), params->rotation_last));
            }
        } else {
            f32 k = params->blend_pos_speed * frame_time;
            if (k > 1.0f) k = 1.0f;
            params->blend_pos_offset.x -= params->blend_pos_offset.x * k;
            params->blend_pos_offset.y -= params->blend_pos_offset.y * k;
            params->blend_pos_offset.z -= params->blend_pos_offset.z * k;
            params->blend_rot_offset = vq_slerp(params->blend_rot_offset, vq_identity(),
                                                frame_time * params->blend_rot_speed);
        }
        params->position.x += params->blend_pos_offset.x;
        params->position.y += params->blend_pos_offset.y;
        params->position.z += params->blend_pos_offset.z;
        params->rotation = vq_mul(params->rotation, params->blend_rot_offset);
    } else {
        memset(&params->blend_pos_offset, 0, sizeof(params->blend_pos_offset));
        params->blend_rot_offset = vq_identity();
    }
    params->view_id_last = params->view_id;
}

void movie_view_system_init(MovieViewSystem *vs) {
    memset(vs, 0, sizeof(*vs));
    vs->next_view_id = MOVIE_VIEW_FIRST_ID;
}

MovieView *movie_view_system_view(MovieViewSystem *vs, u32 view_id) {
    if (view_id == MOVIE_VIEW_INVALID) return NULL;
    for (u32 i = 0u; i < vs->view_count; ++i) {
        if (vs->views[i].id == view_id) return &vs->views[i];
    }
    return NULL;
}

u32 movie_view_system_create_view(MovieViewSystem *vs, u32 entity_id) {
    MovieView *view;
    if (vs->view_count >= MOVIE_VIEW_MAX) return MOVIE_VIEW_INVALID;
    view = &vs->views[vs->view_count++];
    view->id = vs->next_view_id++;
    view->entity_id = entity_id;
    movie_view_params_init(&view->params);
    if (vs->cutscene_count > 0u && vs->cutscene_view_count < MOVIE_VIEW_MAX) {
        vs->cutscene_views[vs->cutscene_view_count++] = view->id;
    }
    return view->id;
}

/* SetActiveView(viewId): only an existing view. */
void movie_view_system_set_active_view(MovieViewSystem *vs, u32 view_id) {
    if (movie_view_system_view(vs, view_id)) {
        vs->active_view_id = view_id;
        vs->active_view_from_sequence = false;
    }
}

u32 movie_view_system_active_view_id(const MovieViewSystem *vs) {
    if (vs->cutscene_count > 0u && vs->cutscene_view_id != MOVIE_VIEW_INVALID) {
        return vs->cutscene_view_id;
    }
    return vs->active_view_id;
}

void movie_view_system_set_blend_params(MovieViewSystem *vs, f32 pos_speed, f32 rot_speed,
                                        bool perform_blend_out) {
    vs->blend_in_pos_speed = pos_speed;
    vs->blend_in_rot_speed = rot_speed;
    vs->perform_blend_out = perform_blend_out;
}

/* GetViewByEntityId(id, forceCreate = true). */
static MovieView *view_for_entity(MovieViewSystem *vs, u32 entity_id) {
    for (u32 i = 0u; i < vs->view_count; ++i) {
        if (vs->views[i].entity_id == entity_id) return &vs->views[i];
    }
    return movie_view_system_view(vs, movie_view_system_create_view(vs, entity_id));
}

void movie_view_system_set_active_camera(MovieViewSystem *vs, u32 camera_entity_id, f32 fov,
                                         bool just_activated) {
    MovieView *view = NULL;
    if (camera_entity_id != 0u) {
        view = view_for_entity(vs, camera_entity_id);
        if (view) {
            MovieViewParams params = view->params;
            params.fov = fov;
            if (!vs->active_view_from_sequence && vs->pre_sequence_view_id == MOVIE_VIEW_INVALID) {
                MovieView *previous = movie_view_system_view(vs, vs->active_view_id);
                vs->pre_sequence_view_id = vs->active_view_id;
                if (previous && vs->blend_in_pos_speed > 0.0f && vs->blend_in_rot_speed > 0.0f) {
                    params.blend_pos_speed = vs->blend_in_pos_speed;
                    params.blend_rot_speed = vs->blend_in_rot_speed;
                    movie_view_params_blend_from(&params, &previous->params);
                }
            }
            if (vs->active_view_id != view->id && just_activated) params.just_activated = true;
            view->params = params;
            vs->active_view_id = view->id;
            vs->active_view_from_sequence = true;
        }
    } else if (vs->pre_sequence_view_id != MOVIE_VIEW_INVALID) {
        MovieView *active = movie_view_system_view(vs, vs->active_view_id);
        MovieView *own = movie_view_system_view(vs, vs->pre_sequence_view_id);
        if (active && own && vs->perform_blend_out) {
            MovieViewParams params = own->params;
            movie_view_params_blend_from(&params, &active->params);
            if (vs->active_view_id != vs->pre_sequence_view_id && just_activated) {
                params.just_activated = true;
            }
            own->params = params;
            vs->active_view_id = own->id;
            vs->active_view_from_sequence = false;
        } else if (active && vs->active_view_id != vs->pre_sequence_view_id && just_activated) {
            /* The reference copies the active (sequence) view's params into
             * the pre-sequence view. */
            MovieViewParams params = active->params;
            params.just_activated = true;
            if (own) {
                own->params = params;
                vs->active_view_id = own->id;
                vs->active_view_from_sequence = false;
            }
        }
        vs->pre_sequence_view_id = MOVIE_VIEW_INVALID;
        vs->active_view_from_sequence = false;
    }
    vs->cutscene_view_id = view ? view->id : MOVIE_VIEW_INVALID;
}

void movie_view_system_begin_cut_scene(MovieViewSystem *vs) { vs->cutscene_count++; }

static void remove_view(MovieViewSystem *vs, u32 view_id) {
    for (u32 i = 0u; i < vs->view_count; ++i) {
        if (vs->views[i].id == view_id) {
            memmove(&vs->views[i], &vs->views[i + 1u],
                    (vs->view_count - i - 1u) * sizeof(vs->views[0]));
            vs->view_count--;
            return;
        }
    }
}

void movie_view_system_end_cut_scene(MovieViewSystem *vs) {
    if (vs->cutscene_count > 0u) vs->cutscene_count--;
    if (vs->pre_sequence_view_id != MOVIE_VIEW_INVALID) {
        movie_view_system_set_active_camera(vs, 0u, 0.0f, true);
    }
    for (u32 i = 0u; i < vs->cutscene_view_count; ++i) remove_view(vs, vs->cutscene_views[i]);
    vs->cutscene_view_count = 0u;
}

bool movie_view_system_update(MovieViewSystem *vs, f32 frame_time, MovieViewUpdateFn update,
                              void *user, bool *out_just_activated) {
    MovieView *view = movie_view_system_view(vs, vs->active_view_id);
    bool updated = false;
    if (out_just_activated) *out_just_activated = false;
    if (!view) return false;
    if (view->entity_id != 0u && update) {
        MovieViewParams before = view->params;
        movie_view_params_save_last(&view->params);
        if (update(user, view->entity_id, &view->params)) {
            movie_view_params_update_blending(&view->params, frame_time);
            updated = true;
        } else {
            view->params = before;
            view->entity_id = 0u;
        }
    } else {
        view->entity_id = 0u;
    }
    if (out_just_activated) *out_just_activated = view->params.just_activated;
    view->params.just_activated = false;
    return updated;
}
