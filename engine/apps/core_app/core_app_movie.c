#include "core_app_movie.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* What a node's hooks get as user: the movie and the node's place in the
 * library. */
typedef struct NodeContext {
    struct CoreAppMovie *movie;
    u32 sequence; /* library position */
    u32 node;
} NodeContext;

struct CoreAppMovie {
    MovieXmlLibrary *library;
    NodeContext contexts[MOVIE_XML_LIBRARY_MAX][MOVIE_XML_MAX_NODES];
    /* Per sequence (library position): the parent sequence id while it
     * plays as a cut scene under one (SetParentSequence), whether it was
     * animated during this update, and per actor node whether it has been
     * reported since the sequence started and what it last reported. */
    u32 parent[MOVIE_XML_LIBRARY_MAX];
    bool animated[MOVIE_XML_LIBRARY_MAX];
    bool reported[MOVIE_XML_LIBRARY_MAX][MOVIE_XML_MAX_NODES];
    MovieVec3 last_position[MOVIE_XML_LIBRARY_MAX][MOVIE_XML_MAX_NODES];
    /* The parent PlaySequence was called with, for the START event. */
    u32 pending_parent;
    MoviePlayback playback;
    MovieCameraParams camera;
    CoreAppMovieStats stats;
    MovieCharacterHooks character_host;
    void *cvar_user;
    bool (*cvar_get)(void *user, const char *name, f32 *out_value);
    bool (*cvar_set)(void *user, const char *name, f32 value);
    /* The reference view system the movie camera is handed to. */
    MovieViewSystem views;
    MovieCameraFlowCamera system_camera;
    bool system_camera_override;
    u32 follow_view;
    Vec3 follow_eye;
    Vec3 follow_target;
    u32 last_camera_entity;
    /* The cut-scene flags BeginCutScene set and EndCutScene cleared (the
     * reference sets and clears CVars, so these are not counted). */
    i32 cut_scene_flags;
    /* The system noise generator the camera Shake tracks read, and the
     * frame start time (seconds of fixed steps played). */
    MovieNoise noise;
    f64 clock;
};

/* The entity the follow view links to; sequence nodes are
 * position * MOVIE_XML_MAX_NODES + index + 1. */
#define CORE_APP_MOVIE_FOLLOW_ENTITY UINT32_MAX

#define CUT_SCENE_MASK                                                                        \
    (MOVIE_SEQUENCE_NO_HUD | MOVIE_SEQUENCE_NO_CONTROLLED_ACTOR | MOVIE_SEQUENCE_NO_PHYSICS |   \
     MOVIE_SEQUENCE_NO_AI | MOVIE_SEQUENCE_IS_16TO9 | MOVIE_SEQUENCE_NO_WORLD_SOUNDS |          \
     MOVIE_SEQUENCE_NO_ABORT | MOVIE_SEQUENCE_NO_TRIGGERS)

static CoreAppMovieActor actor_for(const char *name) {
    if (strcmp(name, "User") == 0) return CORE_APP_MOVIE_ACTOR_USER;
    if (strcmp(name, "Chaser") == 0) return CORE_APP_MOVIE_ACTOR_CHASER;
    return CORE_APP_MOVIE_ACTOR_NONE;
}

static MovieXmlSequence *seq_at(const CoreAppMovie *movie, u32 position) {
    return movie_xml_library_at(movie->library, position);
}

static u32 seq_position(const CoreAppMovie *movie, u32 id) {
    for (u32 i = 0u; i < movie_xml_library_count(movie->library); ++i) {
        if (seq_at(movie, i)->sequence.id == id) return i;
    }
    return MOVIE_XML_LIBRARY_MAX;
}

/* The node's own transform: the entity it moves keeps what the node set. */
static void movie_set_position(void *user, MovieVec3 position) {
    (void)user;
    (void)position;
}

static void movie_get_transform(void *user, MovieVec3 *position, MovieQuat *rotation,
                                MovieVec3 *scale) {
    const NodeContext *c = (const NodeContext *)user;
    const MovieEntityNode *node = &seq_at(c->movie, c->sequence)->entities[c->node];
    *position = node->pos;
    *rotation = node->rotate;
    *scale = node->scale;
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
    ((NodeContext *)user)->movie->stats.events++;
}

/* FindEntityByName over the library's nodes: the first node with that name
 * in library order is the entity, its id position * MOVIE_XML_MAX_NODES +
 * index + 1; 0 when no node has that name. */
static u32 find_entity_id(const CoreAppMovie *movie, const char *name) {
    if (!name || !name[0]) return 0u;
    for (u32 s = 0u; s < movie_xml_library_count(movie->library); ++s) {
        const MovieXmlSequence *seq = seq_at(movie, s);
        for (u32 i = 0u; i < seq->sequence.node_count; ++i) {
            if (strcmp(seq->node_names[i], name) == 0) return s * MOVIE_XML_MAX_NODES + i + 1u;
        }
    }
    return 0u;
}

static u32 movie_find_entity(void *user, const char *name) {
    return find_entity_id((const CoreAppMovie *)user, name);
}

static u32 scene_find_entity(void *user, const char *name) {
    return find_entity_id(((const NodeContext *)user)->movie, name);
}

static void movie_global_event(void *user, const char *name) {
    (void)name;
    ((NodeContext *)user)->movie->stats.events++;
}

static void movie_console(void *user, const char *command) {
    (void)command;
    ((NodeContext *)user)->movie->stats.console++;
}

/* The Sequence track's FindSequence / IsPlaying / PlaySequence /
 * StopSequence over the library. */
static bool scene_find_sequence(void *user, const char *name, f32 *out_length) {
    const MovieXmlSequence *seq =
        movie_xml_library_find(((NodeContext *)user)->movie->library, name);
    if (!seq) return false;
    *out_length = seq->sequence.range_end - seq->sequence.range_start;
    return true;
}

static bool scene_sequence_range(void *user, const char *name, f32 *out_start, f32 *out_end) {
    const MovieXmlSequence *seq =
        movie_xml_library_find(((NodeContext *)user)->movie->library, name);
    if (!seq) return false;
    *out_start = seq->sequence.range_start;
    *out_end = seq->sequence.range_end;
    return true;
}

static void scene_animate_sequence(void *user, const char *name,
                                   const MovieAnimContext *context) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    const MovieXmlSequence *seq = movie_xml_library_find(movie->library, name);
    const u32 position = seq ? seq_position(movie, seq->sequence.id) : MOVIE_XML_LIBRARY_MAX;
    if (!seq) return;
    movie->animated[position] = true;
    movie_sequence_animate(&seq_at(movie, position)->sequence, context);
}

static bool scene_sequence_is_playing(void *user, const char *name) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    const MovieXmlSequence *seq = movie_xml_library_find(movie->library, name);
    return seq && movie_playback_is_playing(&movie->playback, seq->sequence.id);
}

static void scene_play_sequence(void *user, const char *name, f32 start, f32 end) {
    const NodeContext *c = (const NodeContext *)user;
    CoreAppMovie *movie = c->movie;
    const MovieXmlSequence *seq = movie_xml_library_find(movie->library, name);
    MovieSequenceDesc desc;
    if (!seq) return; /* the reference logs "not found" */
    desc = movie_sequence_desc(&seq->sequence);
    movie->pending_parent = seq_at(movie, c->sequence)->sequence.id;
    (void)movie_playback_play(&movie->playback, &desc, true, start, end);
    movie->pending_parent = 0u;
}

static void scene_stop_sequence(void *user, const char *name) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    const MovieXmlSequence *seq = movie_xml_library_find(movie->library, name);
    if (seq) (void)movie_playback_stop(&movie->playback, seq->sequence.id);
}

/* CAnimSequence::GetCutSceneFlags(localFlags): the sequence's cut-scene
 * bits, with its parent's added, or (local) with the parent's removed. */
static i32 sequence_cut_scene_flags(const CoreAppMovie *movie, u32 position, bool local) {
    const i32 own = seq_at(movie, position)->sequence.flags & CUT_SCENE_MASK;
    bool visited[MOVIE_XML_LIBRARY_MAX] = {false};
    i32 inherited = 0;
    u32 at = position;
    visited[position] = true;
    for (;;) {
        const u32 parent = movie->parent[at] ? seq_position(movie, movie->parent[at])
                                             : MOVIE_XML_LIBRARY_MAX;
        if (parent >= MOVIE_XML_LIBRARY_MAX || visited[parent]) break;
        visited[parent] = true;
        inherited |= seq_at(movie, parent)->sequence.flags & CUT_SCENE_MASK;
        at = parent;
    }
    return local ? own & ~inherited : own | inherited;
}

/* CMovieSystem::SetCameraParams hands the movie camera to the view system
 * (SetActiveCamera) whenever a node sets it; the bridge runs after each
 * call into the playback and before EndCutScene. */
static void sync_camera(CoreAppMovie *movie) {
    if (movie->camera.camera_entity != 0u || movie->last_camera_entity != 0u) {
        movie_view_system_set_active_camera(&movie->views, movie->camera.camera_entity,
                                            movie->camera.fov, movie->camera.just_activated);
    }
    movie->last_camera_entity = movie->camera.camera_entity;
}

static void playback_animate(void *user, u32 id, const MovieAnimContext *context) {
    CoreAppMovie *movie = (CoreAppMovie *)user;
    const u32 position = seq_position(movie, id);
    if (position >= MOVIE_XML_LIBRARY_MAX) return;
    movie->animated[position] = true;
    movie_sequence_animate(&seq_at(movie, position)->sequence, context);
}

static void playback_activate(void *user, u32 id) {
    CoreAppMovie *movie = (CoreAppMovie *)user;
    const u32 position = seq_position(movie, id);
    if (position >= MOVIE_XML_LIBRARY_MAX) return;
    memset(movie->reported[position], 0, sizeof(movie->reported[position]));
    movie_sequence_activate(&seq_at(movie, position)->sequence);
}

static void playback_deactivate(void *user, u32 id) {
    CoreAppMovie *movie = (CoreAppMovie *)user;
    const u32 position = seq_position(movie, id);
    if (position < MOVIE_XML_LIBRARY_MAX) {
        movie_sequence_deactivate(&seq_at(movie, position)->sequence);
    }
}

/* PlaySequence sets the parent and calls BeginCutScene(GetCutSceneFlags())
 * for a CUT_SCENE sequence; InternalStopSequence calls
 * EndCutScene(GetCutSceneFlags(true)) after the deactivate, then clears the
 * parent. BeginCutScene sets the flags' effects, EndCutScene clears them. */
static void playback_event(void *user, u32 id, MovieEvent event) {
    CoreAppMovie *movie = (CoreAppMovie *)user;
    const u32 position = seq_position(movie, id);
    if (position >= MOVIE_XML_LIBRARY_MAX) return;
    if (!(seq_at(movie, position)->sequence.flags & MOVIE_SEQUENCE_CUT_SCENE)) return;
    if (event == MOVIE_EVENT_START) {
        movie->parent[position] = movie->pending_parent;
        movie->cut_scene_flags |= sequence_cut_scene_flags(movie, position, false);
        movie_view_system_begin_cut_scene(&movie->views);
    } else {
        sync_camera(movie);
        movie->cut_scene_flags &= ~sequence_cut_scene_flags(movie, position, true);
        movie_view_system_end_cut_scene(&movie->views);
        movie->parent[position] = 0u;
    }
}

/* The LookAt track's look IK for the actor nodes. */
static u32 look_find_entity(void *user, const char *name) {
    return find_entity_id(((const NodeContext *)user)->movie, name);
}

static void look_at(void *user, u32 target, bool allow_additional, const f32 blends[5]) {
    const NodeContext *c = (const NodeContext *)user;
    const MovieXmlSequence *seq = seq_at(c->movie, c->sequence);
    const CoreAppMovieActor actor = actor_for(seq->node_names[c->node]);
    (void)allow_additional;
    (void)blends;
    if (actor == CORE_APP_MOVIE_ACTOR_NONE) return;
    c->movie->stats.look_at[actor] = target;
    c->movie->stats.look_at_bone_set[actor] = (i32)seq->entities[c->node].look_at_bone_set;
}

/* The Sound track's sound system: each created sound gets the next id and
 * no length (the sounds are not loaded). */
static u32 movie_sound_create(void *user, const MovieKey *key, i32 *out_length_ms) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    (void)key;
    *out_length_ms = 0;
    return (u32)(movie->stats.sounds_started + movie->stats.sounds_stopped + 1u);
}

static void movie_sound_stop(void *user, u32 sound) {
    (void)sound;
    ((NodeContext *)user)->movie->stats.sounds_stopped++;
}

static void movie_sound_start(void *user, u32 sound, const MovieKey *key, i32 offset_ms,
                              bool play) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    (void)sound;
    (void)offset_ms;
    if (!play) return;
    movie->stats.sounds_started++;
    snprintf(movie->stats.last_sound, sizeof(movie->stats.last_sound), "%s",
             key->u.sound.filename);
}

static bool scene_sound_create(void *user, const MovieKey *key, u32 *out_sound, i32 *out_length,
                               bool *out_event) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    *out_sound = movie_sound_create(user, key, out_length);
    *out_event = false;
    snprintf(movie->stats.last_sound, sizeof(movie->stats.last_sound), "%s", key->u.sound.filename);
    return *out_sound != 0u;
}

static void scene_sound_play(void *user, u32 sound) {
    (void)sound;
    ((NodeContext *)user)->movie->stats.sounds_started++;
}

static void scene_sound_subtitles(void *user, u32 sound) {
    (void)sound;
    ((NodeContext *)user)->movie->stats.subtitle_sounds++;
}

/* The Expression track's StartMorph. */
static void movie_morph(void *user, const MovieKey *key, f32 start_time) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    movie->stats.morphs++;
    snprintf(movie->stats.last_morph, sizeof(movie->stats.last_morph), "%s",
             key->u.expression.name);
    movie->stats.last_morph_time = start_time;
}

/* The character tracks' skeleton requests, counted here and optionally
 * forwarded to the host's animation state. */
static void movie_character_start(void *user, const MovieKey *key, i32 layer) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    movie->stats.character_starts++;
    snprintf(movie->stats.last_character_animation,
             sizeof(movie->stats.last_character_animation), "%s", key->u.character.animation);
    movie->stats.last_character_layer = layer;
    if (movie->character_host.start) {
        movie->character_host.start(movie->character_host.user, key, layer);
    }
}

static bool movie_character_duration(void *user, const char *animation, f32 *out_seconds) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    return movie->character_host.duration &&
           movie->character_host.duration(movie->character_host.user, animation, out_seconds);
}

static bool movie_character_driven_motion(void *user) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    return movie->character_host.driven_motion &&
           movie->character_host.driven_motion(movie->character_host.user);
}

static void movie_character_seek(void *user, i32 layer, f32 normalized, bool manual) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    movie->stats.character_seeks++;
    movie->stats.last_character_layer = layer;
    movie->stats.last_character_time = normalized;
    movie->stats.last_character_manual = manual;
    if (movie->character_host.seek) {
        movie->character_host.seek(movie->character_host.user, layer, normalized, manual);
    }
}

static void movie_character_stop(void *user, bool driven_motion) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    movie->stats.character_stops++;
    if (movie->character_host.stop) movie->character_host.stop(movie->character_host.user, driven_motion);
}

/* ITrackEventListener::OnTrackEvent(TER_TRIGGERED) for every sequence. */
static void movie_track_event(void *user, u32 sequence, const char *event, const char *value) {
    CoreAppMovie *movie = (CoreAppMovie *)user;
    (void)sequence;
    movie->stats.track_events++;
    snprintf(movie->stats.last_track_event, sizeof(movie->stats.last_track_event), "%s",
             event ? event : "");
    snprintf(movie->stats.last_track_event_value, sizeof(movie->stats.last_track_event_value),
             "%s", value ? value : "");
}

static void movie_music_enable_events(void *user, bool enable) {
    ((NodeContext *)user)->movie->stats.music_event_processing = enable;
}

static void movie_music_set_mood(void *user, const char *mood) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    snprintf(movie->stats.last_music_mood, sizeof(movie->stats.last_music_mood), "%s", mood);
}

static void movie_time_scale(void *user, f32 scale) {
    ((NodeContext *)user)->movie->stats.time_scale = scale;
}

static void movie_capture_start(void *user, const MovieKey *key) {
    CoreAppMovie *movie = ((NodeContext *)user)->movie;
    movie->stats.capture_starts++;
    movie->stats.last_capture_format = key->u.capture.format;
    snprintf(movie->stats.last_capture_folder, sizeof(movie->stats.last_capture_folder), "%s",
             key->u.capture.folder);
}

static void movie_capture_end(void *user) {
    ((NodeContext *)user)->movie->stats.capture_ends++;
}

static bool movie_procedural_get(void *user, i32 *out_value) {
    CoreAppMovie *movie = (CoreAppMovie *)user;
    f32 value;
    if (!movie->cvar_get || !movie->cvar_get(movie->cvar_user, "ca_eyes_procedural", &value)) {
        return false;
    }
    *out_value = (i32)value;
    return true;
}

static void movie_procedural_set(void *user, i32 value) {
    CoreAppMovie *movie = (CoreAppMovie *)user;
    if (movie->cvar_set) movie->cvar_set(movie->cvar_user, "ca_eyes_procedural", (f32)value);
}

/* Hooks every node of the library: entity and scene nodes get their
 * NodeContext; camera nodes look their entity up across the library (a
 * name in a later sequence is not known while an earlier one loads). */
static void wire_nodes(CoreAppMovie *movie) {
    for (u32 s = 0u; s < movie_xml_library_count(movie->library); ++s) {
        MovieXmlSequence *seq = seq_at(movie, s);
        movie_sequence_set_track_event_listener(&seq->sequence, movie_track_event, movie);
        for (u32 i = 0u; i < seq->sequence.node_count; ++i) {
            NodeContext *c = &movie->contexts[s][i];
            c->movie = movie;
            c->sequence = s;
            c->node = i;
            if (seq->kinds[i] == MOVIE_NODE_ENTITY) {
                MovieEntityNodeHooks *h = &seq->entities[i].hooks;
                memset(h, 0, sizeof(*h));
                h->user = c;
                h->set_position = movie_set_position;
                h->get_transform = movie_get_transform;
                h->event = movie_event;
                seq->entities[i].noise = &movie->noise;
                seq->entities[i].look_at_hooks.user = c;
                seq->entities[i].look_at_hooks.find_entity = look_find_entity;
                seq->entities[i].look_at_hooks.look_at = look_at;
                seq->entities[i].sound_hooks.user = c;
                seq->entities[i].sound_hooks.create = movie_sound_create;
                seq->entities[i].sound_hooks.stop = movie_sound_stop;
                seq->entities[i].sound_hooks.start = movie_sound_start;
                seq->entities[i].expression_hooks.user = c;
                seq->entities[i].expression_hooks.morph = movie_morph;
                seq->entities[i].character_hooks.user = c;
                seq->entities[i].character_hooks.start = movie_character_start;
                seq->entities[i].character_hooks.seek = movie_character_seek;
                seq->entities[i].character_hooks.stop = movie_character_stop;
                seq->entities[i].character_hooks.duration = movie_character_duration;
                seq->entities[i].character_hooks.driven_motion = movie_character_driven_motion;
            } else if (seq->kinds[i] == MOVIE_NODE_CAMERA) {
                MovieCameraNode *camera = &seq->cameras[i];
                camera->entity.noise = &movie->noise;
                camera->entity_id = find_entity_id(movie, seq->node_names[i]);
                camera->noise = &movie->noise;
                camera->post_effect = movie_post_effect;
                camera->post_effect_user = movie;
                camera->find_entity = movie_find_entity;
                camera->find_entity_user = movie;
            } else if (seq->kinds[i] == MOVIE_NODE_SCENE) {
                MovieSceneNodeHooks *h = &seq->scenes[i].hooks;
                h->user = c;
                h->find_entity = scene_find_entity;
                h->global_event = movie_global_event;
                h->console = movie_console;
                h->find_sequence = scene_find_sequence;
                h->sequence_range = scene_sequence_range;
                h->animate_sequence = scene_animate_sequence;
                h->sequence_is_playing = scene_sequence_is_playing;
                h->play_sequence = scene_play_sequence;
                h->stop_sequence = scene_stop_sequence;
                h->music_enable_events = movie_music_enable_events;
                h->music_set_mood = movie_music_set_mood;
                h->set_time_scale = movie_time_scale;
                h->capture_start = movie_capture_start;
                h->capture_end = movie_capture_end;
                seq->scenes[i].sound_hooks.user = c;
                seq->scenes[i].sound_hooks.create = scene_sound_create;
                seq->scenes[i].sound_hooks.stop = movie_sound_stop;
                seq->scenes[i].sound_hooks.play = scene_sound_play;
                seq->scenes[i].sound_hooks.play_subtitles = scene_sound_subtitles;
            }
        }
    }
}

BreakRuntimeError core_app_movie_create(const void *bytes, usize size, CoreAppMovie **out,
                                        char *error, usize error_size) {
    CoreAppMovie *movie;
    MovieXmlHooks hooks;
    MoviePlaybackHooks play_hooks;
    MovieXmlStatus status = MOVIE_XML_INVALID;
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
    hooks.camera_params = &movie->camera;
    if (break_xml_parse(document, bytes, size) == BREAK_XML_OK) {
        status = movie_xml_library_load(document, break_xml_root(document), &hooks,
                                        &movie->library, error, error_size);
    } else if (error && error_size > 0u) {
        snprintf(error, error_size, "malformed XML");
    }
    break_xml_destroy(document);
    if (status == MOVIE_XML_OK && movie_xml_library_count(movie->library) == 0u) {
        movie_xml_library_destroy(movie->library);
        if (error && error_size > 0u) snprintf(error, error_size, "no sequence");
        status = MOVIE_XML_INVALID;
    }
    if (status != MOVIE_XML_OK) {
        free(movie);
        return BREAK_RUNTIME_INVALID;
    }
    movie->stats.music_event_processing = true;
    movie->stats.time_scale = 1.0f;
    movie_noise_init(&movie->noise, 5489u);
    wire_nodes(movie);
    memset(&play_hooks, 0, sizeof(play_hooks));
    play_hooks.user = movie;
    play_hooks.animate = playback_animate;
    play_hooks.activate = playback_activate;
    play_hooks.deactivate = playback_deactivate;
    play_hooks.event = playback_event;
    play_hooks.procedural_get = movie_procedural_get;
    play_hooks.procedural_set = movie_procedural_set;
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

void core_app_movie_destroy(CoreAppMovie *movie) {
    if (!movie) return;
    movie_xml_library_destroy(movie->library);
    free(movie);
}

/* The camera node whose entity is the movie camera, NULL when none. */
static const MovieCameraNode *movie_camera_node(const CoreAppMovie *movie) {
    if (movie->camera.camera_entity == 0u) return NULL;
    for (u32 s = 0u; s < movie_xml_library_count(movie->library); ++s) {
        const MovieXmlSequence *seq = seq_at(movie, s);
        for (u32 i = 0u; i < seq->sequence.node_count; ++i) {
            if (seq->kinds[i] == MOVIE_NODE_CAMERA &&
                seq->cameras[i].entity_id == movie->camera.camera_entity) {
                return &seq->cameras[i];
            }
        }
    }
    return NULL;
}

static void refresh_stats(CoreAppMovie *movie) {
    const MovieCameraNode *camera;
    sync_camera(movie);
    movie->stats.playing =
        movie_playback_is_playing(&movie->playback, seq_at(movie, 0u)->sequence.id);
    movie->stats.playing_sequences = movie->playback.playing_count;
    movie->stats.camera_entity = movie->camera.camera_entity;
    movie->stats.cut_scene_flags = movie->cut_scene_flags;
    camera = movie_camera_node(movie);
    movie->stats.focus_entity = camera ? camera->focus_entity : 0u;
}

BreakRuntimeError core_app_movie_play(CoreAppMovie *movie) {
    MovieSequenceDesc desc;
    if (!movie) return BREAK_RUNTIME_INVALID;
    desc = movie_sequence_desc(&seq_at(movie, 0u)->sequence);
    movie->pending_parent = 0u;
    if (!movie_playback_play(&movie->playback, &desc, false, NAN, NAN)) {
        return BREAK_RUNTIME_FAILED;
    }
    refresh_stats(movie);
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_movie_stop(CoreAppMovie *movie) {
    if (!movie) return BREAK_RUNTIME_INVALID;
    (void)movie_playback_stop(&movie->playback, seq_at(movie, 0u)->sequence.id);
    refresh_stats(movie);
    return BREAK_RUNTIME_OK;
}

/* Actor nodes of the sequences animated in this update report their
 * position the first time after their sequence started and whenever it
 * changed; a later report of the same actor wins. */
BreakRuntimeError core_app_movie_update(CoreAppMovie *movie, f32 dt,
                                        Vec3 out_positions[3], bool out_moved[3]) {
    if (!movie || !(dt >= 0.0f) || !isfinite(dt)) return BREAK_RUNTIME_INVALID;
    if (out_positions) memset(out_positions, 0, 3u * sizeof(out_positions[0]));
    if (out_moved) memset(out_moved, 0, 3u * sizeof(out_moved[0]));
    const f64 frame_start = movie->clock;
    memset(movie->animated, 0, sizeof(movie->animated));
    for (u32 s = 0u; s < movie_xml_library_count(movie->library); ++s) {
        seq_at(movie, s)->sequence.frame_time = (f32)frame_start;
    }
    movie->clock += dt;
    movie_playback_update_at(&movie->playback, dt, frame_start, false);
    movie->stats.frames++;
    for (u32 s = 0u; s < movie_xml_library_count(movie->library); ++s) {
        const MovieXmlSequence *seq = seq_at(movie, s);
        if (!movie->animated[s]) continue;
        for (u32 i = 0u; i < seq->sequence.node_count; ++i) {
            const CoreAppMovieActor actor =
                seq->kinds[i] == MOVIE_NODE_ENTITY ? actor_for(seq->node_names[i])
                                                   : CORE_APP_MOVIE_ACTOR_NONE;
            const MovieVec3 pos = seq->entities[i].pos;
            const MovieVec3 last = movie->last_position[s][i];
            if (actor == CORE_APP_MOVIE_ACTOR_NONE) continue;
            if (movie->reported[s][i] && pos.x == last.x && pos.y == last.y && pos.z == last.z) {
                continue;
            }
            movie->reported[s][i] = true;
            movie->last_position[s][i] = pos;
            movie->stats.actor_writes++;
            if (out_positions) out_positions[actor] = vec3(pos.x, pos.y, pos.z);
            if (out_moved) out_moved[actor] = true;
        }
    }
    /* When a sequence stops, the deactivate resets its director, which
     * clears the movie camera it set (CAnimSceneNode::Reset). */
    refresh_stats(movie);
    return BREAK_RUNTIME_OK;
}

/* The active camera node's entity transform: its entity node's position and
 * rotation and the movie camera's field of view. */
void core_app_movie_view(const CoreAppMovie *movie, CoreAppMovieView *out) {
    const MovieCameraNode *camera;
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (!movie || movie->camera.camera_entity == 0u) return;
    out->active = true;
    out->fov = movie->camera.fov;
    out->rotation = quat_identity();
    camera = movie_camera_node(movie);
    if (camera) {
        out->eye = vec3(camera->entity.pos.x, camera->entity.pos.y, camera->entity.pos.z);
        /* the node's rotation is (w, x, y, z); Break's quat is (x, y, z, w) */
        out->rotation = BREAK_AGG(Quat){{camera->entity.rotate.x, camera->entity.rotate.y,
                                        camera->entity.rotate.z, camera->entity.rotate.w}};
    }
}

MovieViewSystem *core_app_movie_view_system(CoreAppMovie *movie) {
    return movie ? &movie->views : NULL;
}

BreakRuntimeError core_app_movie_get_system_camera(const CoreAppMovie *movie,
                                                   MovieCameraFlowCamera *out) {
    if (!movie || !out) return BREAK_RUNTIME_INVALID;
    const MovieView *view = NULL;
    for (u32 i = 0u; i < movie->views.view_count; ++i) {
        if (movie->views.views[i].id == movie->views.active_view_id) {
            view = &movie->views.views[i];
            break;
        }
    }
    if (!view) return BREAK_RUNTIME_STALE;
    if (movie->system_camera_override) {
        const MovieCameraMat3 override_matrix = movie_camera_orientation_ypr(movie->system_camera.ypr);
        *out = movie->system_camera;
        out->direction = (MovieVec3){override_matrix.m[0][1], override_matrix.m[1][1],
                                    override_matrix.m[2][1]};
        return BREAK_RUNTIME_OK;
    }
    const MovieCameraMat3 matrix = movie_camera_matrix_from_quat(view->params.rotation);
    out->position = view->params.position;
    out->direction = (MovieVec3){matrix.m[0][1], matrix.m[1][1], matrix.m[2][1]};
    out->ypr = movie_camera_angles_ypr_matrix(&matrix);
    return BREAK_RUNTIME_OK;
}

BreakRuntimeError core_app_movie_set_system_camera(CoreAppMovie *movie,
                                                   const MovieCameraFlowCamera *camera) {
    if (!movie || !camera) return BREAK_RUNTIME_INVALID;
    MovieView *view = movie_view_system_view(&movie->views, movie->views.active_view_id);
    if (!view) return BREAK_RUNTIME_STALE;
    movie->system_camera = *camera;
    movie->system_camera_override = true;
    view->params.position = camera->position;
    const MovieCameraMat3 matrix = movie_camera_orientation_ypr(camera->ypr);
    view->params.rotation = movie_camera_quat_from_matrix(&matrix);
    return BREAK_RUNTIME_OK;
}

void core_app_movie_clear_system_camera(CoreAppMovie *movie) {
    if (movie) movie->system_camera_override = false;
}

u32 core_app_movie_user_view_id(const CoreAppMovie *movie) {
    return movie ? movie->follow_view : MOVIE_VIEW_INVALID;
}

void core_app_movie_reset_shaking(CoreAppMovie *movie) {
    if (!movie) return;
    for (u32 i = 0u; i < movie->views.view_count; ++i) {
        movie_view_reset_shaking(&movie->views, movie->views.views[i].id);
    }
}

void core_app_movie_stats(const CoreAppMovie *movie, CoreAppMovieStats *out) {
    if (!out) return;
    memset(out, 0, sizeof(*out));
    if (movie) *out = movie->stats;
}

void core_app_movie_set_material_hooks(CoreAppMovie *movie,
                                       const MovieMaterialNodeHooks *hooks) {
    if (!movie || !hooks) return;
    for (u32 s = 0u; s < movie_xml_library_count(movie->library); ++s) {
        MovieXmlSequence *seq = seq_at(movie, s);
        for (u32 i = 0u; i < seq->sequence.node_count; ++i) {
            if (seq->kinds[i] == MOVIE_NODE_MATERIAL) {
                movie_material_node_set_hooks(&seq->materials[i], hooks);
            }
        }
    }
}

void core_app_movie_set_cvar_hooks(CoreAppMovie *movie, void *user,
                                   bool (*get)(void *user, const char *name, f32 *out_value),
                                   bool (*set)(void *user, const char *name, f32 value)) {
    if (!movie) return;
    movie->cvar_user = user;
    movie->cvar_get = get;
    movie->cvar_set = set;
    for (u32 s = 0u; s < movie_xml_library_count(movie->library); ++s) {
        MovieXmlSequence *seq = seq_at(movie, s);
        for (u32 i = 0u; i < seq->sequence.node_count; ++i) {
            const MovieCVarNodeHooks hooks = {user, get, set};
            if (seq->kinds[i] == MOVIE_NODE_CVAR) movie_cvar_node_set_hooks(&seq->cvars[i], &hooks);
        }
    }
}

void core_app_movie_set_character_hooks(CoreAppMovie *movie,
                                        const MovieCharacterHooks *hooks) {
    if (!movie) return;
    memset(&movie->character_host, 0, sizeof(movie->character_host));
    if (hooks) movie->character_host = *hooks;
}

void core_app_movie_set_script_hooks(CoreAppMovie *movie, void *user,
                                     void (*set_global)(void *user, const char *name, f32 value),
                                     bool (*set_in_table)(void *user, const char *table,
                                                          const char *key, f32 value)) {
    if (!movie) return;
    for (u32 s = 0u; s < movie_xml_library_count(movie->library); ++s) {
        MovieXmlSequence *seq = seq_at(movie, s);
        for (u32 i = 0u; i < seq->sequence.node_count; ++i) {
            const MovieScriptVarNodeHooks hooks = {user, set_global, set_in_table};
            if (seq->kinds[i] == MOVIE_NODE_SCRIPT_VAR) {
                movie_script_var_node_set_hooks(&seq->script_vars[i], &hooks);
            }
        }
    }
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
    for (u32 s = 0u; s < movie_xml_library_count(movie->library); ++s) {
        const MovieXmlSequence *seq = seq_at(movie, s);
        for (u32 i = 0u; i < seq->sequence.node_count; ++i) {
            if (seq->kinds[i] != MOVIE_NODE_CAMERA) continue;
            if (seq->cameras[i].entity_id != entity_id) continue;
            params->position = seq->cameras[i].entity.pos;
            params->rotation = seq->cameras[i].entity.rotate;
            return true;
        }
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
    if (movie->system_camera_override) {
        MovieView *active = movie_view_system_view(&movie->views, movie->views.active_view_id);
        if (active) {
            const MovieCameraMat3 matrix = movie_camera_orientation_ypr(movie->system_camera.ypr);
            active->params.position.x = movie->system_camera.position.x +
                                        active->params.current_shake_shift.x;
            active->params.position.y = movie->system_camera.position.y +
                                        active->params.current_shake_shift.y;
            active->params.position.z = movie->system_camera.position.z +
                                        active->params.current_shake_shift.z;
            active->params.rotation = movie_camera_quat_normalize_safe(
                movie_camera_quat_mul(movie_camera_quat_from_matrix(&matrix),
                                      active->params.current_shake_quat));
        }
    }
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
