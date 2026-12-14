#include "core_app_movie.h"

#include <math.h>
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
};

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
    movie->sequence_list[0] = &movie->loaded.sequence;
    movie->sequence_set.sequences = movie->sequence_list;
    movie->sequence_set.count = 1u;
    play_hooks = movie_sequence_playback_hooks(&movie->sequence_set);
    movie_playback_init(&movie->playback, &play_hooks);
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

static void refresh_stats(CoreAppMovie *movie) {
    movie->stats.playing = movie_playback_is_playing(&movie->playback, 1u);
    movie->stats.camera_entity = movie->camera.camera_entity;
    movie->stats.cut_scene_flags = cut_scene_flags(movie);
}

BreakRuntimeError core_app_movie_play(CoreAppMovie *movie) {
    MovieSequenceDesc desc;
    if (!movie) return BREAK_RUNTIME_INVALID;
    desc = movie_sequence_desc(&movie->loaded.sequence);
    if (!movie_playback_play(&movie->playback, &desc, false, NAN, NAN)) {
        return BREAK_RUNTIME_FAILED;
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
