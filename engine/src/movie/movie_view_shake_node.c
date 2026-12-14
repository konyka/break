#include "movie_view_shake_node.h"

#include <string.h>

#define DEG2RAD(a) ((a) * (3.14159265358979323846f / 180.0f))

void movie_view_shake_node_defaults(MovieViewShakeNodeInputs *in, bool ex) {
    memset(in, 0, sizeof(*in));
    in->restriction = MOVIE_VIEW_SHAKE_ANY;
    in->view = MOVIE_VIEW_SHAKE_FIRST_PERSON;
    in->range_max = 30.0f;
    if (ex) {
        in->angle = (MovieVec3){0.7f, 0.7f, 0.7f};
        in->shift = (MovieVec3){0.01f, 0.01f, 0.01f};
        in->frequency = 12.0f;
        in->randomness = 1.0f;
        in->fade_out = 3.0f;
    } else {
        in->duration = 1.0f;
        in->frequency = 10.0f;
        in->randomness = 0.1f;
    }
}

/* CFlowNode_CameraViewShakeEx::m_Presets: angle (degrees), shift,
 * frequency, randomness, distance, range min, range max, sustain, fade-in,
 * fade-out. */
typedef struct Preset {
    MovieVec3 angle;
    MovieVec3 shift;
    f32 frequency, randomness, distance, range_min, range_max, sustain, fade_in, fade_out;
} Preset;

static const Preset kPresets[4] = {
    /* DistantExplosion */
    {{0.4f, 0.4f, 0.4f}, {0.003f, 0.003f, 0.003f}, 14, 1, 0, 0, 30, 0, 0.4f, 1.5f},
    /* CloseExplosion */
    {{0.9f, 0.9f, 0.9f}, {0.015f, 0.015f, 0.015f}, 14, 1, 0, 0, 30, 0, 0, 2.7f},
    /* SmallTremor */
    {{0.2f, 0.2f, 0.2f}, {0.001f, 0.001f, 0.001f}, 20, 1, 0, 0, 30, 2, 1.2f, 3.f},
    /* SmallTremor2 */
    {{0.5f, 0.5f, 0.5f}, {0.002f, 0.002f, 0.002f}, 17, 1, 0, 0, 30, 2, 1.2f, 3.f},
};

/* ReadCurrentInputParams: a preset replaces every parameter port,
 * including the restriction and view (the presets use none and first
 * person). */
static MovieViewShakeNodeInputs read_inputs(const MovieViewShakeNodeInputs *in, bool ex) {
    MovieViewShakeNodeInputs r = *in;
    if (ex && in->preset > 0 && in->preset <= 4) {
        const Preset *p = &kPresets[in->preset - 1];
        r.restriction = MOVIE_VIEW_SHAKE_ANY;
        r.view = MOVIE_VIEW_SHAKE_FIRST_PERSON;
        r.ground_only = false;
        r.angle = p->angle;
        r.shift = p->shift;
        r.frequency = p->frequency;
        r.randomness = p->randomness;
        r.distance = p->distance;
        r.range_min = p->range_min;
        r.range_max = p->range_max;
        r.sustain = p->sustain;
        r.fade_in = p->fade_in;
        r.fade_out = p->fade_out;
    }
    return r;
}

/* GetView: the player's view (honouring the vehicle restriction) or the
 * active view; only the active view is shaken. */
static u32 node_view(const MovieViewShakeNodeHost *host, const MovieViewShakeNodeInputs *in) {
    u32 view;
    if (in->view == MOVIE_VIEW_SHAKE_FIRST_PERSON) {
        if (!host->has_client_actor) return MOVIE_VIEW_INVALID;
        if (in->restriction == MOVIE_VIEW_SHAKE_IN_VEHICLE && !host->in_vehicle) {
            return MOVIE_VIEW_INVALID;
        }
        if (in->restriction == MOVIE_VIEW_SHAKE_NO_VEHICLE && host->in_vehicle) {
            return MOVIE_VIEW_INVALID;
        }
        view = host->player_view;
    } else {
        view = host->active_view;
    }
    if (view == MOVIE_VIEW_INVALID || view != host->active_view) return MOVIE_VIEW_INVALID;
    return view;
}

/* min(1, max(0, (rangeMax - distance) / (rangeMax - rangeMin))) */
static f32 falloff(const MovieViewShakeNodeInputs *in) {
    f32 amount = (in->range_max - in->distance) / (in->range_max - in->range_min);
    amount = 0.0f < amount ? amount : 0.0f;
    return amount < 1.0f ? amount : 1.0f;
}

bool movie_view_shake_node_activate(MovieViewSystem *vs, const MovieViewShakeNodeHost *host,
                                    const MovieViewShakeNodeInputs *in, bool ex,
                                    bool trigger_active, bool frequency_active, bool stop_active) {
    MovieViewShakeNodeInputs r;
    MovieViewShakeParams params;
    u32 view;
    f32 freq, amount;
    if (!vs || !host || !in || !host->entity_is_local_player) return false;
    r = read_inputs(in, ex);
    if (ex && stop_active) {
        view = node_view(host, &r);
        if (view == MOVIE_VIEW_INVALID) return false;
        movie_view_stop_shake(vs, view, MOVIE_VIEW_SHAKE_NODE_ID);
        return true;
    }
    if (!trigger_active && !frequency_active) return false;
    view = node_view(host, &r);
    if (view == MOVIE_VIEW_INVALID) return false;
    freq = r.frequency;
    if (freq != 0.0f) freq = 1.0f / freq;
    amount = falloff(&r);
    movie_view_shake_params_init(&params);
    params.angle = (MovieVec3){DEG2RAD(r.angle.x) * amount, DEG2RAD(r.angle.y) * amount,
                               DEG2RAD(r.angle.z) * amount};
    params.shift = (MovieVec3){r.shift.x * amount, r.shift.y * amount, r.shift.z * amount};
    params.frequency = freq;
    params.randomness = r.randomness;
    params.id = MOVIE_VIEW_SHAKE_NODE_ID;
    params.flip = true;
    params.update_only = !trigger_active && frequency_active;
    params.ground_only = r.ground_only;
    if (ex) {
        params.sustain = r.sustain;
        params.permanent = r.sustain == -1.0f;
        params.fade_in = r.fade_in;
        params.fade_out = r.fade_out;
    } else {
        /* SetViewShake: the shake fades out over the duration from the
         * start */
        params.sustain = 0.0f;
        params.fade_in = 0.0f;
        params.fade_out = r.duration;
    }
    movie_view_set_shake(vs, view, &params);
    return true;
}
