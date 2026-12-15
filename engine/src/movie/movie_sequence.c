#include "movie_sequence.h"

#include <math.h>
#include <string.h>

void movie_sequence_init(MovieSequence *sequence, u32 id, i32 flags, f32 range_start,
                         f32 range_end) {
    if (!sequence) return;
    memset(sequence, 0, sizeof(*sequence));
    sequence->id = id;
    sequence->flags = flags;
    sequence->range_start = range_start;
    sequence->range_end = range_end;
}

bool movie_sequence_add(MovieSequence *sequence, MovieNodeKind kind, void *node) {
    if (!sequence || !node || sequence->node_count >= MOVIE_SEQUENCE_MAX_NODES) return false;
    if (kind != MOVIE_NODE_ENTITY && kind != MOVIE_NODE_CAMERA && kind != MOVIE_NODE_SCENE &&
        kind != MOVIE_NODE_CVAR && kind != MOVIE_NODE_SCRIPT_VAR && kind != MOVIE_NODE_EVENT &&
        kind != MOVIE_NODE_GROUP && kind != MOVIE_NODE_MATERIAL) {
        return false;
    }
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        if (sequence->nodes[i].node == node) return false;
    }
    sequence->nodes[sequence->node_count].kind = kind;
    sequence->nodes[sequence->node_count].node = node;
    sequence->node_count++;
    return true;
}

bool movie_sequence_add_node(MovieSequence *sequence, MovieEntityNode *node) {
    return movie_sequence_add(sequence, MOVIE_NODE_ENTITY, node);
}

void movie_sequence_remove_node(MovieSequence *sequence, void *node) {
    u32 kept = 0u;
    if (!sequence) return;
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        if (sequence->nodes[i].node != node) sequence->nodes[kept++] = sequence->nodes[i];
    }
    sequence->node_count = kept;
}

static void node_reset(MovieNodeRef *ref) {
    switch (ref->kind) {
    case MOVIE_NODE_ENTITY:
        movie_entity_node_reset((MovieEntityNode *)ref->node);
        break;
    case MOVIE_NODE_CAMERA:
        movie_camera_node_reset((MovieCameraNode *)ref->node);
        break;
    case MOVIE_NODE_SCENE:
        movie_scene_node_reset((MovieSceneNode *)ref->node);
        break;
    case MOVIE_NODE_CVAR:
        movie_cvar_node_reset((MovieCVarNode *)ref->node);
        break;
    case MOVIE_NODE_EVENT:
        movie_event_node_reset((MovieEventNode *)ref->node);
        break;
    case MOVIE_NODE_SCRIPT_VAR:
        movie_script_var_node_reset((MovieScriptVarNode *)ref->node);
        break;
    case MOVIE_NODE_GROUP:
    case MOVIE_NODE_MATERIAL:
        break;
    }
}

static void node_animate(MovieSequence *sequence, MovieNodeRef *ref, f32 time, f32 dt,
                         f32 frame_time, bool single_frame, bool resetting) {
    switch (ref->kind) {
    case MOVIE_NODE_ENTITY:
        movie_entity_node_animate_frame((MovieEntityNode *)ref->node, time, dt, single_frame,
                                        resetting);
        break;
    case MOVIE_NODE_CAMERA:
        movie_camera_node_animate((MovieCameraNode *)ref->node, time, resetting);
        movie_camera_node_animate_focus((MovieCameraNode *)ref->node, time, single_frame);
        (void)movie_camera_node_animate_shake((MovieCameraNode *)ref->node, time, frame_time,
                                              single_frame);
        break;
    case MOVIE_NODE_SCENE:
        movie_scene_node_animate((MovieSceneNode *)ref->node, time, single_frame, resetting);
        break;
    case MOVIE_NODE_CVAR:
        movie_cvar_node_animate((MovieCVarNode *)ref->node, time);
        break;
    case MOVIE_NODE_SCRIPT_VAR:
        movie_script_var_node_animate((MovieScriptVarNode *)ref->node, time);
        break;
    case MOVIE_NODE_EVENT:
        movie_event_node_animate((MovieEventNode *)ref->node, time, sequence->track_event,
                                 sequence->track_event_user, sequence->id);
        break;
    case MOVIE_NODE_MATERIAL:
        movie_material_node_animate((MovieMaterialNode *)ref->node, time);
        break;
    case MOVIE_NODE_GROUP:
        break;
    }
}

static MovieEntityNodeTracks *node_entity_tracks(MovieNodeRef *ref) {
    if (ref->kind == MOVIE_NODE_ENTITY) return &((MovieEntityNode *)ref->node)->tracks;
    if (ref->kind == MOVIE_NODE_CAMERA) return &((MovieCameraNode *)ref->node)->entity.tracks;
    return NULL;
}

void movie_sequence_set_track_event_listener(MovieSequence *sequence, MovieTrackEventFn fn,
                                             void *user) {
    if (!sequence) return;
    sequence->track_event = fn;
    sequence->track_event_user = user;
}

/* Activate: each node's Activate(true): the director sets its Sequence key
 * durations, entity and camera nodes prepare their character and facial
 * sequence key durations and clear their LookAt state. */
void movie_sequence_activate(MovieSequence *sequence) {
    if (!sequence || sequence->active) return;
    sequence->active = true;
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        if (sequence->nodes[i].kind == MOVIE_NODE_SCENE) {
            movie_scene_node_activate((MovieSceneNode *)sequence->nodes[i].node);
        } else if (sequence->nodes[i].kind == MOVIE_NODE_ENTITY) {
            movie_entity_node_activate((MovieEntityNode *)sequence->nodes[i].node);
        } else if (sequence->nodes[i].kind == MOVIE_NODE_CAMERA) {
            movie_entity_node_activate(&((MovieCameraNode *)sequence->nodes[i].node)->entity);
        }
    }
}

void movie_sequence_deactivate(MovieSequence *sequence) {
    if (!sequence || !sequence->active) return;
    for (u32 i = 0u; i < sequence->node_count; ++i) node_reset(&sequence->nodes[i]);
    sequence->active = false;
}

void movie_sequence_still_update(MovieSequence *sequence) {
    if (!sequence) return;
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        if (sequence->nodes[i].kind == MOVIE_NODE_ENTITY) {
            movie_entity_node_still_update((MovieEntityNode *)sequence->nodes[i].node);
        } else if (sequence->nodes[i].kind == MOVIE_NODE_CAMERA) {
            movie_entity_node_still_update(&((MovieCameraNode *)sequence->nodes[i].node)->entity);
        }
    }
}

static void animate_nodes(MovieSequence *sequence, f32 time, f32 dt, bool single_frame,
                          bool resetting) {
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        node_animate(sequence, &sequence->nodes[i], time, dt, sequence->frame_time, single_frame,
                     resetting);
    }
}

static void set_editor(MovieSequence *sequence, bool editor, bool editor_play_mode, f32 dt,
                       f32 fps) {
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        if (sequence->nodes[i].kind == MOVIE_NODE_SCENE) {
            MovieSceneNode *scene = (MovieSceneNode *)sequence->nodes[i].node;
            scene->editor = editor;
            scene->editor_play_mode = editor_play_mode;
            scene->cut_scene = (sequence->flags & MOVIE_SEQUENCE_CUT_SCENE) != 0;
            scene->dt = dt;
            scene->fps = fps;
        }
    }
}

static void set_track_masks(MovieSequence *sequence, u32 mask) {
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        MovieNodeRef *ref = &sequence->nodes[i];
        switch (ref->kind) {
        case MOVIE_NODE_ENTITY:
            ((MovieEntityNode *)ref->node)->track_mask = mask;
            break;
        case MOVIE_NODE_CAMERA:
            ((MovieCameraNode *)ref->node)->entity.track_mask = mask;
            break;
        case MOVIE_NODE_SCENE:
            ((MovieSceneNode *)ref->node)->track_mask = mask;
            break;
        case MOVIE_NODE_CVAR:
            ((MovieCVarNode *)ref->node)->track_mask = mask;
            break;
        case MOVIE_NODE_SCRIPT_VAR:
            ((MovieScriptVarNode *)ref->node)->track_mask = mask;
            break;
        case MOVIE_NODE_EVENT:
            ((MovieEventNode *)ref->node)->track_mask = mask;
            break;
        case MOVIE_NODE_MATERIAL:
            ((MovieMaterialNode *)ref->node)->track_mask = mask;
            break;
        case MOVIE_NODE_GROUP:
            break;
        }
    }
}

void movie_sequence_animate(MovieSequence *sequence, const MovieAnimContext *context) {
    if (!sequence || !context) return;
    set_editor(sequence, context->editor, context->editor_play_mode, context->dt, context->fps);
    set_track_masks(sequence, context->track_mask);
    animate_nodes(sequence, context->time, context->dt, context->single_frame, false);
}

void movie_sequence_reset(MovieSequence *sequence, bool seek_to_start) {
    bool was_active;
    if (!sequence) return;
    if (!seek_to_start) {
        for (u32 i = 0u; i < sequence->node_count; ++i) node_reset(&sequence->nodes[i]);
        return;
    }
    was_active = sequence->active;
    if (!was_active) movie_sequence_activate(sequence);
    animate_nodes(sequence, sequence->range_start, 0.0f, true, true);
    if (!was_active) {
        movie_sequence_deactivate(sequence);
    } else {
        for (u32 i = 0u; i < sequence->node_count; ++i) node_reset(&sequence->nodes[i]);
    }
}

/* CCompoundSplineTrack::GetKeyTime over the flattened sub-track keys. */
static f32 compound_key_time(MovieFloatTrack tracks[3], u32 index) {
    for (u32 i = 0u; i < 3u; ++i) {
        const u32 n = movie_float_track_key_count(&tracks[i]);
        if (index < n) return movie_float_track_key(&tracks[i], index)->time;
        index -= n;
    }
    return 0.0f;
}

static void widen_compound(MovieFloatTrack tracks[3], f32 *start, f32 *end) {
    const u32 n = movie_float_track_key_count(&tracks[0]) + movie_float_track_key_count(&tracks[1]) +
                  movie_float_track_key_count(&tracks[2]);
    if (n == 0u) return;
    *start = fminf(*start, compound_key_time(tracks, 0u));
    *end = fmaxf(*end, compound_key_time(tracks, n - 1u));
}

/* A track of subs float sub-tracks (1 for a plain float track). */
static void widen_compound_n(MovieFloatTrack *tracks, u32 subs, f32 *start, f32 *end) {
    if (subs == 3u) {
        widen_compound(tracks, start, end);
    } else {
        const u32 n = movie_float_track_key_count(&tracks[0]);
        if (n == 0u) return;
        *start = fminf(*start, movie_float_track_key(&tracks[0], 0u)->time);
        *end = fmaxf(*end, movie_float_track_key(&tracks[0], n - 1u)->time);
    }
}

static void widen_track(MovieTrack *track, f32 *start, f32 *end) {
    const u32 n = movie_track_key_count(track);
    if (n == 0u) return;
    *start = fminf(*start, movie_track_key(track, 0u)->time);
    *end = fmaxf(*end, movie_track_key(track, n - 1u)->time);
}

void movie_sequence_compute_time_range(MovieSequence *sequence) {
    f32 start, end;
    if (!sequence) return;
    start = sequence->range_start;
    end = sequence->range_end;
    for (u32 i = 0u; i < sequence->node_count; ++i) {
        MovieEntityNodeTracks *t = node_entity_tracks(&sequence->nodes[i]);
        if (sequence->nodes[i].kind == MOVIE_NODE_EVENT) {
            widen_track(&((MovieEventNode *)sequence->nodes[i].node)->events, &start, &end);
            continue;
        }
        if (sequence->nodes[i].kind == MOVIE_NODE_CVAR ||
            sequence->nodes[i].kind == MOVIE_NODE_SCRIPT_VAR) {
            MovieFloatTrack *track;
            bool has;
            u32 n;
            if (sequence->nodes[i].kind == MOVIE_NODE_CVAR) {
                MovieCVarNode *cvar = (MovieCVarNode *)sequence->nodes[i].node;
                track = &cvar->track;
                has = cvar->has_value;
            } else {
                MovieScriptVarNode *var = (MovieScriptVarNode *)sequence->nodes[i].node;
                track = &var->track;
                has = var->has_value;
            }
            n = has ? movie_float_track_key_count(track) : 0u;
            if (n > 0u) {
                start = fminf(start, movie_float_track_key(track, 0u)->time);
                end = fmaxf(end, movie_float_track_key(track, n - 1u)->time);
            }
            continue;
        }
        if (sequence->nodes[i].kind == MOVIE_NODE_SCENE) {
            MovieSceneNode *scene = (MovieSceneNode *)sequence->nodes[i].node;
            if (scene->has_camera) widen_track(&scene->camera, &start, &end);
            if (scene->has_events) widen_track(&scene->events, &start, &end);
            if (scene->has_console) widen_track(&scene->console, &start, &end);
            if (scene->has_go_to) widen_track(&scene->go_to, &start, &end);
            if (scene->has_music) widen_track(&scene->music, &start, &end);
            if (scene->has_time_warp) widen_compound_n(&scene->time_warp, 1u, &start, &end);
            if (scene->has_capture) widen_track(&scene->capture, &start, &end);
            for (u32 k = 0u; k < scene->sound_count; ++k) {
                widen_track(&scene->sounds[k], &start, &end);
            }
            continue;
        }
        if (sequence->nodes[i].kind == MOVIE_NODE_CAMERA) {
            MovieCameraNode *camera = (MovieCameraNode *)sequence->nodes[i].node;
            if (camera->has_fov && movie_float_track_key_count(&camera->fov) > 0u) {
                const u32 n = movie_float_track_key_count(&camera->fov);
                start = fminf(start, movie_float_track_key(&camera->fov, 0u)->time);
                end = fmaxf(end, movie_float_track_key(&camera->fov, n - 1u)->time);
            }
        }
        if (sequence->nodes[i].kind == MOVIE_NODE_MATERIAL) {
            MovieMaterialNode *material = (MovieMaterialNode *)sequence->nodes[i].node;
            for (u32 k = 0u; k < material->track_count; ++k) {
                const u32 subs = movie_material_param_is_color(material->tracks[k].param) ? 3u : 1u;
                widen_compound_n(material->tracks[k].tracks, subs, &start, &end);
            }
            continue;
        }
        if (!t) continue;
        if (t->has_position) widen_compound(t->position, &start, &end);
        if (t->has_rotation) widen_compound(t->rotation, &start, &end);
        if (t->has_scale) widen_compound(t->scale, &start, &end);
        if (t->has_visible) widen_track(&t->visible, &start, &end);
        if (t->has_events) widen_track(&t->events, &start, &end);
        if (t->has_look_at) widen_track(&t->look_at, &start, &end);
        if (t->has_face) widen_track(&t->face, &start, &end);
        for (u32 k = 0u; k < t->character_count; ++k) widen_track(&t->characters[k], &start, &end);
        for (u32 k = 0u; k < t->sound_count; ++k) widen_track(&t->sounds[k], &start, &end);
        for (u32 k = 0u; k < t->expression_count; ++k) {
            widen_track(&t->expressions[k], &start, &end);
        }
        if (t->has_noise) {
            for (u32 k = 0u; k < 4u; ++k) widen_compound_n(&t->noise[k], 1u, &start, &end);
        }
    }
    if (start > 0) start = 0;
    sequence->range_start = start;
    sequence->range_end = end;
}

MovieSequenceDesc movie_sequence_desc(const MovieSequence *sequence) {
    MovieSequenceDesc desc = {0u, 0, 0.0f, 0.0f};
    if (sequence) {
        desc.id = sequence->id;
        desc.flags = sequence->flags;
        desc.range_start = sequence->range_start;
        desc.range_end = sequence->range_end;
    }
    return desc;
}

static MovieSequence *find(void *user, u32 id) {
    MovieSequenceSet *set = (MovieSequenceSet *)user;
    for (u32 i = 0u; set && i < set->count; ++i) {
        if (set->sequences[i] && set->sequences[i]->id == id) return set->sequences[i];
    }
    return NULL;
}

static void hook_animate(void *user, u32 id, const MovieAnimContext *context) {
    movie_sequence_animate(find(user, id), context);
}

static void hook_activate(void *user, u32 id) { movie_sequence_activate(find(user, id)); }

static void hook_deactivate(void *user, u32 id) { movie_sequence_deactivate(find(user, id)); }

MoviePlaybackHooks movie_sequence_playback_hooks(MovieSequenceSet *set) {
    MoviePlaybackHooks hooks;
    memset(&hooks, 0, sizeof(hooks));
    hooks.user = set;
    hooks.animate = hook_animate;
    hooks.activate = hook_activate;
    hooks.deactivate = hook_deactivate;
    return hooks;
}
