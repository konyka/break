#include "core_app_movie.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct CoreAppMovie {
    MovieXmlSequence loaded;
    /* The playback hooks look the sequence up through these, so they live
     * as long as the movie. */
    MovieSequence *sequence_list[1];
    MovieSequenceSet sequence_set;
    Vec3 last_position[3];
    MoviePlayback playback;
    MovieCameraParams camera;
    CoreAppMovieStats stats;
    /* The reference view system the movie camera is handed to. */
    MovieViewSystem views;
    u32 follow_view;
    Vec3 follow_eye;
    Vec3 follow_target;
    u32 last_camera_entity;
    bool in_cut_scene;
    /* The system noise generator the camera Shake tracks read, and the
     * frame start time (seconds of fixed steps played). */
    MovieNoise noise;
    f64 clock;
};

/* The entity the follow view links to; sequence nodes are index + 1. */
#define CORE_APP_MOVIE_FOLLOW_ENTITY UINT32_MAX

static CoreAppMovieActor actor_for(const char *name) {
    if (strcmp(name, "User") == 0) return CORE_APP_MOVIE_ACTOR_USER;
    if (strcmp(name, "Chaser") == 0) return CORE_APP_MOVIE_ACTOR_CHASER;
    return CORE_APP_MOVIE_ACTOR_NONE;
}

/* The actor's index in the xml block, or MOVIE_XML_MAX_NODES. */
static u32 actor_node(const CoreAppMovie *movie, CoreAppMovieActor actor) {
    for (u32 i = 0u; i < movie->loaded.sequence.node_count; ++i) {
        if (movie->loaded.kinds[i] != MOVIE_NODE_ENTITY) continue;
        if (actor_for(movie->loaded.node_names[i]) == actor) return i;
    }
    return MOVIE_XML_MAX_NODES;
}

/* The node's own pos is updated by the entity node; this runs while the
 * movie camera is set: it remembers which camera is current so the view can
 * follow it. */
static void movie_set_position(void *user, MovieVec3 position) {
    (void)user;
    (void)position;
}

static void movie_get_transform(void *user, MovieVec3 *position, MovieQuat *rotation,
                                MovieVec3 *scale) {
    CoreAppMovie *movie = (CoreAppMovie *)user;
    const u32 i = actor_node(movie, CORE_APP_MOVIE_ACTOR_USER);
    if (i >= MOVIE_XML_MAX_NODES) return;
    *position = movie->loaded.entities[i].pos;
    *rotation = movie->loaded.entities[i].rotate;
    *scale = movie->loaded.entities[i].scale;
}

/* SetPostEffectParam for the depth of field parameters. */
static void movie_post_effect(void *user, const char *name, f32 value) {
    CoreAppMovieStats *stats = &((CoreAppMovie *)user)->stats;
    if (strcmp(name, "Dof_Active") == 0) stats->dof_active = value != 0.0f;
    else if (strcmp(name, "Dof_FocusDistance") == 0) stats->dof_focus_distance = value;
    else if (strcmp(name, "Dof_FocusRange") == 0) stats->dof_focus_range = value;
    else if (strcmp(name, "Dof_BlurAmount") == 0) stats->dof_blur_amount = value;
}

static void movie_event(void *user, const MovieKey *key) {
    (void)key;
    ((CoreAppMovie *)user)->stats.events++;
}

/* FindEntityByName over the sequence's own nodes: a node's entity id is its
 * index + 1, 0 when no node has that name. */
static u32 movie_find_entity(void *user, const char *name) {
    const CoreAppMovie *movie = (const CoreAppMovie *)user;
    if (!name || !name[0]) return 0u;
    for (u32 i = 0u; i < MOVIE_XML_MAX_NODES; ++i) {
        if (strcmp(movie->loaded.node_names[i], name) == 0) return i + 1u;
    }
    return 0u;
}

static void movie_global_event(void *user, const char *name) {
    (void)name;
    ((CoreAppMovie *)user)->stats.events++;
}

static void movie_console(void *user, const char *command) {
    (void)command;
    ((CoreAppMovie *)user)->stats.console++;
}

/* Each actor node keeps its own last position so the playback result can
 * report which ones moved. */
BreakRuntimeError core_app_movie_create(const void *bytes, usize size, CoreAppMovie **out,
                                        char *error, usize error_size) {
    CoreAppMovie *movie;
    MovieXmlHooks hooks;
    MoviePlaybackHooks play_hooks;
    MovieXmlStatus status;
    BreakXmlLimits limits = {64u * 1024u, 4096u, BREAK_XML_HARD_MAX_ATTRIBUTES, 24u, 64u * 1024u};
    BreakXmlDocument *document;
    if (!out) return BREAK_RUNTIME_INVALID;
    *out = NULL;
    if (error && error_size > 0u) error[0] = '\0';
    if (!bytes || size == 0u) return BREAK_RUNTIME_INVALID;
    movie = (CoreAppMovie *)calloc(1u, sizeof(*movie));
    if (!movie) return BREAK_RUNTIME_OOM;
    document = break_xml_create(&limits);
    if (!document) {
        free(movie);
        return BREAK_RUNTIME_OOM;
    }
    memset(&hooks, 0, sizeof(hooks));
    hooks.entity.user = movie;
    hooks.entity.set_position = movie_set_position;
    hooks.entity.get_transform = movie_get_transform;
    hooks.entity.event = movie_event;
    hooks.scene.user = movie;
    hooks.scene.find_entity = movie_find_entity;
    hooks.scene.global_event = movie_global_event;
    hooks.scene.console = movie_console;
    hooks.camera_params = &movie->camera;
    hooks.entity_id = movie_find_entity;
    hooks.user = movie;
    status = break_xml_parse(document, bytes, size) == BREAK_XML_OK
                 ? movie_xml_load_sequence(document, break_xml_root(document), 1u, &hooks,
                                           &movie->loaded)
                 : MOVIE_XML_INVALID;
    if (status != MOVIE_XML_OK) {
        if (error && error_size > 0u) {
            snprintf(error, error_size, "%s",
                     movie->loaded.error[0] ? movie->loaded.error : "malformed XML");
        }
        break_xml_destroy(document);
        free(movie);
        return BREAK_RUNTIME_INVALID;
    }
    break_xml_destroy(document);
    movie_noise_init(&movie->noise, 5489u);
    for (u32 i = 0u; i < movie->loaded.sequence.node_count; ++i) {
        if (movie->loaded.kinds[i] != MOVIE_NODE_CAMERA) continue;
        movie->loaded.cameras[i].noise = &movie->noise;
        movie->loaded.cameras[i].post_effect = movie_post_effect;
        movie->loaded.cameras[i].post_effect_user = movie;
        movie->loaded.cameras[i].find_entity = movie_find_entity;
        movie->loaded.cameras[i].find_entity_user = movie;
    }
    movie->sequence_list[0] = &movie->loaded.sequence;
    movie->sequence_set.sequences = movie->sequence_list;
    movie->sequence_set.count = 1u;
    play_hooks = movie_sequence_playback_hooks(&movie->sequence_set);
    movie_playback_init(&movie->playback, &play_hooks);
    /* The follow view exists before any sequence plays, so a cut
     * scene's ClearCutsceneViews never removes it. */
    movie_view_system_init(&movie->views);
    movie->follow_view = movie_view_system_create_view(&movie->views,
                                                       CORE_APP_MOVIE_FOLLOW_ENTITY);
    movie_view_system_set_active_view(&movie->views, movie->follow_view);
    *out = movie;
    return BREAK_RUNTIME_OK;
}

void core_app_movie_destroy(CoreAppMovie *movie) { free(movie); }

/* CAnimSequence::GetCutSceneFlags (no parent sequence) when it is a cut
 * scene: CMovieSystem::PlaySequence calls BeginCutScene only for CUT_SCENE
 * sequences, and StopSequence calls EndCutScene for them. */
static i32 cut_scene_flags(const CoreAppMovie *movie) {
    const i32 flags = movie->loaded.sequence.flags;
    if (!movie->stats.playing || !(flags & MOVIE_SEQUENCE_CUT_SCENE)) return 0;
    return flags & (MOVIE_SEQUENCE_NO_HUD | MOVIE_SEQUENCE_NO_CONTROLLED_ACTOR |
                    MOVIE_SEQUENCE_NO_PHYSICS | MOVIE_SEQUENCE_NO_AI | MOVIE_SEQUENCE_IS_16TO9 |
                    MOVIE_SEQUENCE_NO_WORLD_SOUNDS | MOVIE_SEQUENCE_NO_ABORT |
                    MOVIE_SEQUENCE_NO_TRIGGERS);
}

/* CMovieSystem::SetCameraParams hands the movie camera to the view system
 * (SetActiveCamera) whenever a node sets it: the camera node does so every
 * frame while it is the active camera, the director when it picks another
 * one or resets. Then EndCutScene once the cut scene is no longer playing
 * (InternalStopSequence ends it after the deactivate reset the camera). */
static void refresh_stats(CoreAppMovie *movie) {
    movie->stats.playing = movie_playback_is_playing(&movie->playback, 1u);
    if (movie->camera.camera_entity != 0u || movie->last_camera_entity != 0u) {
        movie_view_system_set_active_camera(&movie->views, movie->camera.camera_entity,
                                            movie->camera.fov, movie->camera.just_activated);
    }
    movie->last_camera_entity = movie->camera.camera_entity;
    if (movie->in_cut_scene && !movie->stats.playing) {
        movie_view_system_end_cut_scene(&movie->views);
        movie->in_cut_scene = false;
    }
    movie->stats.camera_entity = movie->camera.camera_entity;
    movie->stats.cut_scene_flags = cut_scene_flags(movie);
    movie->stats.focus_entity = 0u;
    for (u32 i = 0u; i < movie->loaded.sequence.node_count; ++i) {
        const MovieCameraNode *camera = &movie->loaded.cameras[i];
        if (movie->loaded.kinds[i] == MOVIE_NODE_CAMERA && camera->entity_id != 0u &&
            camera->entity_id == movie->camera.camera_entity) {
            movie->stats.focus_entity = camera->focus_entity;
        }
    }
}

BreakRuntimeError core_app_movie_play(CoreAppMovie *movie) {
    MovieSequenceDesc desc;
    if (!movie) return BREAK_RUNTIME_INVALID;
    desc = movie_sequence_desc(&movie->loaded.sequence);
    if (!movie_playback_play(&movie->playback, &desc, false, NAN, NAN)) {
        return BREAK_RUNTIME_FAILED;
    }
    /* PlaySequence calls BeginCutScene for a CUT_SCENE sequence. */
    if (movie->loaded.sequence.flags & MOVIE_SEQUENCE_CUT_SCENE) {
        movie_view_system_begin_cut_scene(&movie->views);
        movie->in_cut_scene = true;
    }
    refresh_stats(movie);
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_movie_stop(CoreAppMovie *movie) {
    if (!movie) return BREAK_RUNTIME_INVALID;
    (void)movie_playback_stop(&movie->playback, 1u);
    refresh_stats(movie);
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_movie_update(CoreAppMovie *movie, f32 dt,
                                        Vec3 out_positions[3], bool out_moved[3]) {
    static const CoreAppMovieActor kActors[3] = {CORE_APP_MOVIE_ACTOR_NONE,
                                                 CORE_APP_MOVIE_ACTOR_USER,
                                                 CORE_APP_MOVIE_ACTOR_CHASER};
    if (!movie || !(dt >= 0.0f)) return BREAK_RUNTIME_INVALID;
    if (out_positions) memset(out_positions, 0, 3u * sizeof(out_positions[0]));
    if (out_moved) memset(out_moved, 0, 3u * sizeof(out_moved[0]));
    movie->loaded.sequence.frame_time = (f32)movie->clock;
    movie->clock += dt;
    movie_playback_update(&movie->playback, dt);
    movie->stats.frames++;
    for (u32 a = 1u; a < 3u; ++a) {
        const u32 i = actor_node(movie, kActors[a]);
        MovieVec3 pos;
        if (i >= MOVIE_XML_MAX_NODES) continue;
        pos = movie->loaded.entities[i].pos;
        if (pos.x == movie->last_position[a].e[0] && pos.y == movie->last_position[a].e[1] &&
            pos.z == movie->last_position[a].e[2] && movie->stats.frames > 1u) {
            continue;
        }
        movie->last_position[a] = vec3(pos.x, pos.y, pos.z);
        movie->stats.actor_writes++;
        if (out_positions) out_positions[a] = vec3(pos.x, pos.y, pos.z);
        if (out_moved) out_moved[a] = true;
    }
    /* When the sequence stops, the deactivate resets the director node,
     * which clears the movie camera it set (CAnimSceneNode::Reset). */
    refresh_stats(movie);
    return BREAK_RUNTIME_OK;
}

/* The active camera node's entity transform: its entity node's position and
 * rotation and the movie camera's field of view. */
void core_app_movie_view(const CoreAppMovie *movie, CoreAppMovieView *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!movie || movie->camera.camera_entity == 0u) return;
    out->active = true;
    out->fov = movie->camera.fov;
    out->rotation = quat_identity();
    for (u32 i = 0u; i < movie->loaded.sequence.node_count; ++i) {
        if (movie->loaded.kinds[i] != MOVIE_NODE_CAMERA) continue;
        if (movie->loaded.cameras[i].entity_id != movie->camera.camera_entity) continue;
        out->eye = vec3(movie->loaded.cameras[i].entity.pos.x,
                        movie->loaded.cameras[i].entity.pos.y,
                        movie->loaded.cameras[i].entity.pos.z);
        /* the node's rotation is (w, x, y, z); Break's quat is (x, y, z, w) */
        out->rotation = BREAK_AGG(Quat){{movie->loaded.cameras[i].entity.rotate.x,
                                        movie->loaded.cameras[i].entity.rotate.y,
                                        movie->loaded.cameras[i].entity.rotate.z,
                                        movie->loaded.cameras[i].entity.rotate.w}};
        break;
    }
}

void core_app_movie_stats(const CoreAppMovie *movie, CoreAppMovieStats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (movie) *out = movie->stats;
}

void core_app_movie_set_blend_params(CoreAppMovie *movie, f32 pos_speed, f32 rot_speed,
                                     bool perform_blend_out) {
    if (movie) movie_view_system_set_blend_params(&movie->views, pos_speed, rot_speed,
                                                  perform_blend_out);
}

/* The rotation turning the camera forward +y onto forward (unit): the
 * shortest arc, a half turn about x when forward is -y. */
static MovieQuat look_rotation(Vec3 forward) {
    const f32 c = forward.e[1];
    MovieQuat q;
    if (c < -0.999999f) {
        q.w = 0.0f;
        q.x = 1.0f;
        q.y = 0.0f;
        q.z = 0.0f;
        return q;
    }
    {
        /* (+y) x forward = (forward.z, 0, -forward.x) */
        const f32 s = sqrtf(2.0f * (1.0f + c));
        q.w = 0.5f * s;
        q.x = forward.e[2] / s;
        q.y = 0.0f;
        q.z = -forward.e[0] / s;
    }
    return q;
}

/* CView::Update's linked entity: the follow view takes the follow camera
 * and the default field of view (the linked object's UpdateView sets its own),
 * a camera node's view that node's position and rotation. */
static bool view_update(void *user, u32 entity_id, MovieViewParams *params) {
    const CoreAppMovie *movie = (const CoreAppMovie *)user;
    if (entity_id == CORE_APP_MOVIE_FOLLOW_ENTITY) {
        Vec3 forward = vec3_sub(movie->follow_target, movie->follow_eye);
        forward = vec3_len(forward) > 0.0f ? vec3_normalize(forward) : vec3(0.0f, 1.0f, 0.0f);
        params->position.x = movie->follow_eye.e[0];
        params->position.y = movie->follow_eye.e[1];
        params->position.z = movie->follow_eye.e[2];
        params->rotation = look_rotation(forward);
        params->fov = 0.0f;
        return true;
    }
    for (u32 i = 0u; i < movie->loaded.sequence.node_count; ++i) {
        if (movie->loaded.kinds[i] != MOVIE_NODE_CAMERA) continue;
        if (movie->loaded.cameras[i].entity_id != entity_id) continue;
        params->position = movie->loaded.cameras[i].entity.pos;
        params->rotation = movie->loaded.cameras[i].entity.rotate;
        return true;
    }
    return false;
}

BreakRuntimeError core_app_movie_camera(CoreAppMovie *movie, f32 dt, Vec3 follow_eye,
                                        Vec3 follow_target, CoreAppMovieCamera *out) {
    MovieView *view;
    bool just_activated = false;
    if (!movie || !out || !(dt >= 0.0f) || !isfinite(dt)) return BREAK_RUNTIME_INVALID;
    memset(out, 0, sizeof(*out));
    movie->follow_eye = follow_eye;
    movie->follow_target = follow_target;
    (void)movie_view_system_update(&movie->views, dt, view_update, movie, &just_activated);
    view = movie_view_system_view(&movie->views, movie->views.active_view_id);
    if (!view) return BREAK_RUNTIME_FAILED;
    {
        const MovieQuat r = view->params.rotation;
        const Quat q = BREAK_AGG(Quat){{r.x, r.y, r.z, r.w}};
        out->view_id = view->id;
        out->eye = vec3(view->params.position.x, view->params.position.y,
                        view->params.position.z);
        out->forward = vec3_normalize(quat_rotate_vec3(q, vec3(0.0f, 1.0f, 0.0f)));
        out->fov = view->params.fov;
        out->just_activated = just_activated;
    }
    return BREAK_RUNTIME_OK;
}
