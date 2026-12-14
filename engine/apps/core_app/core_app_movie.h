#pragma once

/* core_app's Track View cutscene, the reference CMovieSystem wired to the
 * level: one sequence loaded from the reference XML, played by
 * MoviePlayback, its entity nodes named "User" or "Chaser" driving those
 * actors and its director camera replacing the follow camera while it is
 * the movie camera. */

#include <core/types.h>
#include <math/math.h>
#include <movie/movie_xml.h>
#include <runtime/runtime_types.h>

typedef struct CoreAppMovie CoreAppMovie;

/* The actors a node may name; anything else is left alone. */
typedef enum CoreAppMovieActor {
    CORE_APP_MOVIE_ACTOR_NONE = 0,
    CORE_APP_MOVIE_ACTOR_USER,
    CORE_APP_MOVIE_ACTOR_CHASER,
} CoreAppMovieActor;

typedef struct CoreAppMovieView {
    bool active; /* the sequence's director has a camera */
    Vec3 eye;
    Quat rotation; /* Break order (x, y, z, w) */
    f32 fov;       /* radians; 0 = the default */
} CoreAppMovieView;

typedef struct CoreAppMovieStats {
    /* The cut-scene flags in effect: while a CUT_SCENE sequence plays, its
     * NO_HUD, controlled-actor, NO_PHYSICS, NO_AI, IS_16TO9, world-sound,
     * NO_ABORT and NO_TRIGGERS bits (CAnimSequence::GetCutSceneFlags, handed to
     * BeginCutScene); 0 otherwise. */
    i32 cut_scene_flags;
    u64 frames;
    u64 events;
    u64 console;
    u64 actor_writes;
    u32 camera_entity;
    bool playing;
} CoreAppMovieStats;

/* Parses and loads the sequence in bytes; INVALID on malformed or unported
 * content (the loader's error is copied into error). */
BreakRuntimeError core_app_movie_create(const void *bytes, usize size, CoreAppMovie **out,
                                        char *error, usize error_size);
void core_app_movie_destroy(CoreAppMovie *movie);
/* PlaySequence over the whole range; StopSequence (the last frame at the
 * range end, then the deactivate resets the nodes). Stopping a sequence that
 * is not playing changes nothing. */
BreakRuntimeError core_app_movie_play(CoreAppMovie *movie);
BreakRuntimeError core_app_movie_stop(CoreAppMovie *movie);
/* Update(dt). Actor positions the sequence sets are returned in
 * out_positions[actor] with out_moved[actor] true. */
BreakRuntimeError core_app_movie_update(CoreAppMovie *movie, f32 dt,
                                        Vec3 out_positions[3], bool out_moved[3]);
void core_app_movie_view(const CoreAppMovie *movie, CoreAppMovieView *out);
void core_app_movie_stats(const CoreAppMovie *movie, CoreAppMovieStats *out);
