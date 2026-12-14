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

/* CMTRand_int32::seed */
void movie_view_system_seed(MovieViewSystem *vs, u32 seed) {
    vs->random.state[0] = seed;
    for (u32 i = 1u; i < 624u; ++i) {
        const u32 prev = vs->random.state[i - 1u];
        vs->random.state[i] = 1812433253u * (prev ^ (prev >> 30)) + i;
    }
    vs->random.index = 624u;
}

static u32 twiddle(u32 u, u32 v) {
    return (((u & 0x80000000u) | (v & 0x7fffffffu)) >> 1) ^ ((v & 1u) ? 0x9908b0dfu : 0u);
}

/* CMTRand_int32::rand_int32 with gen_state */
static u32 random_u32(MovieViewRandom *r) {
    u32 x;
    if (r->index >= 624u) {
        for (u32 i = 0u; i < 624u - 397u; ++i) {
            r->state[i] = r->state[i + 397u] ^ twiddle(r->state[i], r->state[i + 1u]);
        }
        for (u32 i = 624u - 397u; i < 623u; ++i) {
            r->state[i] = r->state[i + 397u - 624u] ^ twiddle(r->state[i], r->state[i + 1u]);
        }
        r->state[623] = r->state[396] ^ twiddle(r->state[623], r->state[0]);
        r->index = 0u;
    }
    x = r->state[r->index++];
    x ^= (x >> 11);
    x ^= (x << 7) & 0x9d2c5680u;
    x ^= (x << 15) & 0xefc60000u;
    return x ^ (x >> 18);
}

/* View.cpp RANDOM(): the reference rand() is the generator masked to RAND_MAX (0x7fff
 * on the reference PC build), mapped to [-1, 1]. */
static f32 random_signed(MovieViewRandom *r) {
    return (((f32)(random_u32(r) & 0x7fffu) / (f32)0x7fff) * 2.0f) - 1.0f;
}

/* Quat::SetRotationXYZ */
static MovieQuat vq_rotation_xyz(MovieVec3 a) {
    const f32 sx = sinf(a.x * 0.5f), cx = cosf(a.x * 0.5f);
    const f32 sy = sinf(a.y * 0.5f), cy = cosf(a.y * 0.5f);
    const f32 sz = sinf(a.z * 0.5f), cz = cosf(a.z * 0.5f);
    return vq(cx * cy * cz + sx * sy * sz, cz * cy * sx - sz * sy * cx,
              cz * sy * cx + sz * cy * sx, sz * cy * cx - cz * sy * sx);
}

/* Quat::NormalizeSafe */
static MovieQuat vq_normalize_safe(MovieQuat q) {
    const f32 d = q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z;
    if (d > 1e-8f) {
        const f32 k = 1.0f / sqrtf(d);
        return vq(q.w * k, q.x * k, q.y * k, q.z * k);
    }
    return vq_identity();
}

/* Quat::IsEquivalent: either sign within e on every component. */
static bool vq_equivalent(MovieQuat p, MovieQuat q, f32 e) {
    const bool same = fabsf(p.x - q.x) <= e && fabsf(p.y - q.y) <= e && fabsf(p.z - q.z) <= e &&
                      fabsf(p.w - q.w) <= e;
    const bool negated = fabsf(p.x + q.x) <= e && fabsf(p.y + q.y) <= e &&
                         fabsf(p.z + q.z) <= e && fabsf(p.w + q.w) <= e;
    return same || negated;
}

/* Quat * Vec3 */
static MovieVec3 vq_rotate(MovieQuat q, MovieVec3 v) {
    MovieVec3 out, r2;
    r2.x = (q.y * v.z - q.z * v.y) + q.w * v.x;
    r2.y = (q.z * v.x - q.x * v.z) + q.w * v.y;
    r2.z = (q.x * v.y - q.y * v.x) + q.w * v.z;
    out.x = (r2.z * q.y - r2.y * q.z);
    out.x += out.x + v.x;
    out.y = (r2.x * q.z - r2.z * q.x);
    out.y += out.y + v.y;
    out.z = (r2.y * q.x - r2.x * q.y);
    out.z += out.z + v.z;
    return out;
}

/* Vec3::CreateLerp */
static MovieVec3 v3_lerp(MovieVec3 p, MovieVec3 q, f32 t) {
    MovieVec3 r;
    r.x = p.x + (q.x - p.x) * t;
    r.y = p.y + (q.y - p.y) * t;
    r.z = p.z + (q.z - p.z) * t;
    return r;
}

static MovieVec3 v3(f32 x, f32 y, f32 z) {
    MovieVec3 r = {x, y, z};
    return r;
}

void movie_view_shake_params_init(MovieViewShakeParams *params) {
    memset(params, 0, sizeof(*params));
    params->fade_out = 2.0f;
    params->flip = true;
}

/* The SShake constructor. */
static void shake_init(MovieViewShake *shake, i32 id) {
    memset(shake, 0, sizeof(*shake));
    shake->goal_shake = vq_identity();
    shake->shake_quat = vq_identity();
    shake->randomness = 0.5f;
    shake->id = id;
}

void movie_view_set_shake(MovieViewSystem *vs, u32 view_id, const MovieViewShakeParams *params) {
    MovieView *view = movie_view_system_view(vs, view_id);
    MovieViewShake *shake = NULL;
    const f32 mult = vs->shake_mult;
    if (!view || !params || mult < 0.001f) return;
    for (u32 i = 0u; i < view->shake_count; ++i) {
        if (view->shakes[i].id == params->id) {
            shake = &view->shakes[i];
            break;
        }
    }
    if (!shake) {
        if (view->shake_count >= MOVIE_VIEW_MAX_SHAKES) return;
        shake = &view->shakes[view->shake_count++];
        shake_init(shake, params->id);
    }
    shake->frequency = params->frequency > 0.00001f ? params->frequency : 0.00001f;
    if (!params->update_only) {
        shake->amount = v3(params->angle.x * mult, params->angle.y * mult, params->angle.z * mult);
        shake->amount_vector =
            v3(params->shift.x * mult, params->shift.y * mult, params->shift.z * mult);
        shake->randomness = params->randomness;
        shake->do_flip = params->flip;
        shake->ground_only = params->ground_only;
        shake->permanent = params->permanent;
        shake->fade_in = params->fade_in;
        shake->fade_out = params->fade_out;
        shake->sustain = params->sustain;
        shake->time_done = 0.0f;
        shake->updating = true;
        shake->interrupted = false;
    }
}

void movie_view_set_view_shake(MovieViewSystem *vs, u32 view_id, MovieVec3 angle, MovieVec3 shift,
                               f32 duration, f32 frequency, f32 randomness, i32 id, bool flip,
                               bool update_only, bool ground_only) {
    MovieViewShakeParams params;
    movie_view_shake_params_init(&params);
    params.angle = angle;
    params.shift = shift;
    params.frequency = frequency;
    params.randomness = randomness;
    params.id = id;
    params.flip = flip;
    params.update_only = update_only;
    params.ground_only = ground_only;
    params.fade_in = 0.0f;
    params.fade_out = duration;
    params.sustain = 0.0f;
    movie_view_set_shake(vs, view_id, &params);
}

void movie_view_stop_shake(MovieViewSystem *vs, u32 view_id, i32 id) {
    MovieView *view = movie_view_system_view(vs, view_id);
    if (!view) return;
    for (u32 i = 0u; i < view->shake_count; ++i) {
        if (view->shakes[i].id == id && view->shakes[i].updating) view->shakes[i].interrupted = true;
    }
}

void movie_view_reset_shaking(MovieViewSystem *vs, u32 view_id) {
    MovieView *view = movie_view_system_view(vs, view_id);
    if (!view) return;
    for (u32 i = 0u; i < view->shake_count; ++i) {
        view->shakes[i].updating = false;
        view->shakes[i].time_done = 0.0f;
    }
}

static void add_shake(MovieViewParams *params, const MovieViewShake *shake) {
    params->current_shake_quat = vq_mul(params->current_shake_quat, shake->shake_quat);
    params->current_shake_shift.x += shake->shake_vector.x;
    params->current_shake_shift.y += shake->shake_vector.y;
    params->current_shake_shift.z += shake->shake_vector.z;
}

/* ProcessShake_FinalDamping */
static void shake_final_damping(MovieViewParams *params, MovieViewShake *shake, f32 frame_time) {
    shake->shake_quat = vq_slerp(shake->shake_quat, vq_identity(), frame_time * 5.0f);
    shake->shake_vector = v3_lerp(shake->shake_vector, v3(0.0f, 0.0f, 0.0f), frame_time * 5.0f);
    add_shake(params, shake);
    {
        const MovieVec3 v = shake->shake_vector;
        const f32 len2 = v.x * v.x + v.y * v.y + v.z * v.z;
        if (vq_equivalent(shake->shake_quat, vq_identity(), 0.0001f) && len2 < 0.01f) {
            shake->shake_quat = vq_identity();
            shake->shake_vector = v3(0.0f, 0.0f, 0.0f);
            shake->ratio = 0.0f;
            shake->next_shake = 0.0f;
            shake->flip = false;
            shake->updating = false;
        }
    }
}

/* ProcessShake_CalcRatio */
static void shake_calc_ratio(MovieViewShake *shake, f32 frame_time, f32 end_sustain) {
    if (shake->interrupted) {
        const f32 r = shake->ratio - frame_time / 0.5f;
        shake->ratio = r > 0.0f ? r : 0.0f;
    } else if (shake->time_done >= end_sustain && shake->fade_out > 0.0f) {
        const f32 r = 1.0f - (shake->time_done - end_sustain) / shake->fade_out;
        shake->ratio = r < 0.0f ? 0.0f : (r > 1.0f ? 1.0f : r);
    } else if (shake->time_done >= shake->fade_in) {
        shake->ratio = 1.0f;
    } else {
        const f32 r = shake->time_done / shake->fade_in;
        shake->ratio = r < 1.0f ? r : 1.0f;
    }
    if (shake->permanent && shake->time_done >= shake->fade_in && !shake->interrupted) {
        shake->ratio = 1.0f;
    }
}

/* ProcessShake_DoShaking. The reference builds each Ang3 / Vec3 of
 * RANDOM() draws with its arguments evaluated right to left (MSVC), so the
 * z draw comes first. */
static void shake_do_shaking(MovieViewRandom *random, MovieViewShake *shake, f32 frame_time) {
    f32 t;
    if (shake->next_shake <= 0.0f) {
        const f32 amount = shake->randomness;
        f32 len;
        shake->goal_shake = vq_rotation_xyz(shake->amount);
        if (shake->flip) {
            const MovieQuat g = shake->goal_shake;
            shake->goal_shake = vq(g.w, -g.x, -g.y, -g.z);
        }
        shake->goal_shake_vector = shake->amount_vector;
        if (shake->flip) {
            shake->goal_shake_vector = v3(-shake->amount_vector.x, -shake->amount_vector.y,
                                          -shake->amount_vector.z);
        }
        if (shake->do_flip) shake->flip = !shake->flip;
        len = (fabsf(shake->amount.x) + fabsf(shake->amount.y) + fabsf(shake->amount.z)) / 3.0f;
        {
            const f32 rz = random_signed(random) * len * amount;
            const f32 ry = random_signed(random) * len * amount;
            const f32 rx = random_signed(random) * len * amount;
            shake->goal_shake = vq_mul(shake->goal_shake, vq_rotation_xyz(v3(rx, ry, rz)));
        }
        len = (fabsf(shake->amount_vector.x) + fabsf(shake->amount_vector.y) +
               fabsf(shake->amount_vector.z)) / 3.0f;
        {
            const f32 rz = random_signed(random) * len * amount;
            const f32 ry = random_signed(random) * len * amount;
            const f32 rx = random_signed(random) * len * amount;
            shake->goal_shake_vector.x += rx;
            shake->goal_shake_vector.y += ry;
            shake->goal_shake_vector.z += rz;
        }
        t = 1.0f - (shake->ratio * shake->ratio);
        shake->goal_shake = vq_slerp(shake->goal_shake, vq_identity(), t);
        shake->goal_shake_vector = v3_lerp(shake->goal_shake_vector, v3(0.0f, 0.0f, 0.0f), t);
        shake->next_shake = shake->frequency;
    }
    shake->next_shake = shake->next_shake - frame_time > 0.0f ? shake->next_shake - frame_time : 0.0f;
    t = frame_time * (1.0f / shake->frequency);
    if (t > 1.0f) t = 1.0f;
    shake->shake_quat = vq_normalize(vq_slerp(shake->shake_quat, shake->goal_shake, t));
    shake->shake_vector = v3_lerp(shake->shake_vector, shake->goal_shake_vector, t);
}

/* ProcessShaking / ProcessShake */
static void process_shaking(MovieViewSystem *vs, MovieView *view, f32 frame_time) {
    MovieViewParams *params = &view->params;
    params->current_shake_quat = vq_identity();
    params->current_shake_shift = v3(0.0f, 0.0f, 0.0f);
    params->shaking_ratio = 0.0f;
    params->ground_only = false;
    for (u32 i = 0u; i < view->shake_count; ++i) {
        MovieViewShake *shake = &view->shakes[i];
        f32 end_sustain, total;
        bool final_damping;
        if (!shake->updating) continue;
        shake->time_done += frame_time;
        end_sustain = shake->fade_in + shake->sustain;
        total = end_sustain + shake->fade_out;
        final_damping = (!shake->permanent && shake->time_done > total) ||
                        (shake->interrupted && shake->ratio < 0.05f);
        if (final_damping) {
            shake_final_damping(params, shake, frame_time);
        } else {
            shake_calc_ratio(shake, frame_time, end_sustain);
            shake_do_shaking(&vs->random, shake, frame_time);
            if (shake->ground_only) params->ground_only = true;
            if (shake->ratio > params->shaking_ratio) params->shaking_ratio = shake->ratio;
            add_shake(params, shake);
        }
    }
}

void movie_view_params_init(MovieViewParams *params) {
    memset(params, 0, sizeof(*params));
    params->rotation = vq_identity();
    params->current_shake_quat = vq_identity();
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
    vs->shake_mult = 1.0f;
    movie_view_system_seed(vs, 5489u);
}

void movie_view_system_set_shake_mult(MovieViewSystem *vs, f32 mult) { vs->shake_mult = mult; }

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
        /* CView::Update runs only for a view whose entity exists; when the
         * callback reports it gone nothing of this frame is kept. */
        const MovieViewParams before = view->params;
        MovieViewShake shakes_before[MOVIE_VIEW_MAX_SHAKES];
        const MovieViewRandom random_before = vs->random;
        memcpy(shakes_before, view->shakes, sizeof(shakes_before));
        movie_view_params_save_last(&view->params);
        process_shaking(vs, view, frame_time);
        view->params.current_shake_shift =
            vq_rotate(view->params.rotation, view->params.current_shake_shift);
        if (update(user, view->entity_id, &view->params)) {
            movie_view_params_update_blending(&view->params, frame_time);
            view->params.rotation =
                vq_normalize_safe(vq_mul(view->params.rotation, view->params.current_shake_quat));
            view->params.position.x += view->params.current_shake_shift.x;
            view->params.position.y += view->params.current_shake_shift.y;
            view->params.position.z += view->params.current_shake_shift.z;
            updated = true;
        } else {
            view->params = before;
            memcpy(view->shakes, shakes_before, sizeof(shakes_before));
            vs->random = random_before;
            view->entity_id = 0u;
        }
    } else {
        view->entity_id = 0u;
    }
    if (out_just_activated) *out_just_activated = view->params.just_activated;
    view->params.just_activated = false;
    return updated;
}
