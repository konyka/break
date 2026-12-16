#pragma once

/* core_app's Track View cutscene, the reference CMovieSystem wired to the
 * level: a sequence library loaded from the reference XML (<SequenceData>,
 * or one <Sequence>), its first sequence played by MoviePlayback and its
 * directors' Sequence tracks playing the others, entity nodes named "User"
 * or "Chaser" driving those actors and the director camera replacing the
 * follow camera while it is the movie camera. */

#include <core/types.h>
#include <math/math.h>
#include <movie/movie_camera_flow_node.h>
#include <movie/movie_view.h>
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

/* The view the reference view system shows this frame: the follow view
 * core_app passes in, or the sequence camera's view, with the blend between
 * them (CViewSystem::SetActiveCamera, CView::Update). */
typedef struct CoreAppMovieCamera {
    u32 view_id;
    Vec3 eye;
    Vec3 forward; /* unit */
    f32 fov;      /* radians; 0 = the default */
    bool just_activated;
} CoreAppMovieCamera;

typedef struct CoreAppMovieStats {
    /* The cut-scene flags in effect: the NO_HUD, controlled-actor,
     * NO_PHYSICS, NO_AI, IS_16TO9, world-sound, NO_ABORT and NO_TRIGGERS
     * bits each CUT_SCENE sequence set when it began
     * (BeginCutScene(GetCutSceneFlags()), its own and its parent's) less
     * those cleared when one ended (EndCutScene(GetCutSceneFlags(true)), its
     * own that its parent does not hold). */
    i32 cut_scene_flags;
    u64 frames;
    u64 events;
    u64 console;
    u64 actor_writes;
    u32 camera_entity;
    bool playing; /* the first sequence */
    u32 playing_sequences;
    /* The depth of field post effect the movie camera last set
     * (Dof_Active, Dof_FocusDistance, Dof_FocusRange, Dof_BlurAmount);
     * core_app's renderer has no depth of field pass, so this is where the
     * values end. */
    bool dof_active;
    f32 dof_focus_distance;
    f32 dof_focus_range;
    f32 dof_blur_amount;
    /* The movie camera's focus entity (its FocusEntity track), 0 = none. */
    u32 focus_entity;
    /* Track events the sequences' event nodes triggered
     * (TriggerTrackEvent), and the last one's event and value. */
    u64 track_events;
    /* Per actor (CoreAppMovieActor): the entity its LookAt track aims the
     * look IK at (0 = off) and the bone set (ELookAtKeyBoneSet). core_app's
     * actors have no look IK, so these are where the values end. */
    u32 look_at[3];
    i32 look_at_bone_set[3];
    /* Sounds the entity nodes' Sound tracks started (CreateSound and play)
     * and stopped, and the last file started. core_app's audio has a fixed
     * set of level sounds, so the movie sounds are counted, not played. */
    u64 sounds_started;
    u64 sounds_stopped;
    char last_sound[MOVIE_SELECT_NAME_SIZE];
    /* CUT_SCENE director sounds that requested PlaySubtitles. */
    u64 subtitle_sounds;
    /* Morph starts the Expression tracks made (StartMorph), the last morph
     * target and its start time in the key. core_app's actors have no
     * morph targets, so these are counted, not shown. */
    u64 morphs;
    char last_morph[MOVIE_SELECT_NAME_SIZE];
    f32 last_morph_time;
    /* Character-track StartAnimation requests, layer-time seeks and full
     * stops, with the last animation, layer, normalized time and whether
     * the seek was manual. Without character host hooks these are only
     * reported and key lengths are not looked up. */
    u64 character_starts;
    u64 character_seeks;
    u64 character_stops;
    char last_character_animation[MOVIE_EVENT_NAME_SIZE];
    i32 last_character_layer;
    f32 last_character_time;
    bool last_character_manual;
    /* The director Music track's last SetMood and whether music event
     * processing is enabled. core_app has no music system, so this is state
     * only, not audible playback. */
    bool music_event_processing;
    char last_music_mood[MOVIE_EVENT_NAME_SIZE];
    /* The Timewarp track's requested scale (initial and reset value 1).
     * core_app's fixed-step clock does not apply a variable rate. */
    f32 time_scale;
    /* Capture start/end requests and the last key's format and folder.
     * Encoding and file output belong to the host, not core_app. */
    u64 capture_starts;
    u64 capture_ends;
    i32 last_capture_format;
    char last_capture_folder[256];
    char last_track_event[MOVIE_EVENT_NAME_SIZE];
    char last_track_event_value[MOVIE_EVENT_NAME_SIZE];
} CoreAppMovieStats;

/* Parses and loads the sequence library in bytes; INVALID on malformed or
 * unported content or a library without a sequence (the loader's error,
 * "sequence N: ...", "malformed XML" or "no sequence" is copied into
 * error). */
BreakRuntimeError core_app_movie_create(const void *bytes, usize size, CoreAppMovie **out,
                                        char *error, usize error_size);
void core_app_movie_destroy(CoreAppMovie *movie);
/* PlaySequence of the first sequence over its whole range; StopSequence
 * (the last frame at the range end, then the deactivate resets the nodes,
 * which stops the sub-sequences its directors play). Stopping a sequence
 * that is not playing changes nothing. */
BreakRuntimeError core_app_movie_play(CoreAppMovie *movie);
BreakRuntimeError core_app_movie_stop(CoreAppMovie *movie);
/* Update(dt). Actor positions the sequence sets are returned in
 * out_positions[actor] with out_moved[actor] true. INVALID for a NULL
 * movie or a negative or non-finite dt. */
BreakRuntimeError core_app_movie_update(CoreAppMovie *movie, f32 dt,
                                        Vec3 out_positions[3], bool out_moved[3]);
void core_app_movie_view(const CoreAppMovie *movie, CoreAppMovieView *out);
/* The borrowed view system and the follow view used as the local actor's view. */
MovieViewSystem *core_app_movie_view_system(CoreAppMovie *movie);
u32 core_app_movie_user_view_id(const CoreAppMovie *movie);
/* The active view as the system camera used by Camera flow nodes. */
BreakRuntimeError core_app_movie_get_system_camera(const CoreAppMovie *movie,
                                                   MovieCameraFlowCamera *out);
BreakRuntimeError core_app_movie_set_system_camera(CoreAppMovie *movie,
                                                   const MovieCameraFlowCamera *camera);
void core_app_movie_clear_system_camera(CoreAppMovie *movie);
/* CView::ResetShaking on every view when a level or save is replaced. */
void core_app_movie_reset_shaking(CoreAppMovie *movie);
/* SetBlendParams, the PlaySequence flow node's BlendPosSpeed,
 * BlendRotSpeed and PerformBlendOut ports (0, 0, false until set). */
void core_app_movie_set_blend_params(CoreAppMovie *movie, f32 pos_speed, f32 rot_speed,
                                     bool perform_blend_out);
/* CViewSystem::Update for one frame of dt seconds. The follow view, the
 * active view from load on, looks from follow_eye at follow_target; while the sequence has a camera its view is active. INVALID
 * for a NULL movie or out, or a negative or non-finite dt. */
BreakRuntimeError core_app_movie_camera(CoreAppMovie *movie, f32 dt, Vec3 follow_eye,
                                        Vec3 follow_target, CoreAppMovieCamera *out);
void core_app_movie_stats(const CoreAppMovie *movie, CoreAppMovieStats *out);
/* Track View material nodes' named material lookup and parameter writes. */
void core_app_movie_set_material_hooks(CoreAppMovie *movie,
                                       const MovieMaterialNodeHooks *hooks);
/* The console variables the library's CVar nodes read and set (ICVar
 * GetFVal / Set by name), also used for PlaySequence's ca_eyes_procedural
 * disable and StopSequence's restore to 1. Setting the hooks gives every
 * CVar node the variable's current value, like the reference SetName when a
 * node is named; without hooks the nodes and procedural CVar set nothing. */
void core_app_movie_set_cvar_hooks(CoreAppMovie *movie, void *user,
                                   bool (*get)(void *user, const char *name, f32 *out_value),
                                   bool (*set)(void *user, const char *name, f32 value));
/* The ScriptVar nodes' IScriptSystem writes. A plain node name calls
 * set_global; "table.key" calls set_in_table with the part before the first
 * dot and the whole remainder as the key. NULL hooks leave values unchanged. */
void core_app_movie_set_script_hooks(CoreAppMovie *movie, void *user,
                                     void (*set_global)(void *user, const char *name, f32 value),
                                     bool (*set_in_table)(void *user, const char *table,
                                                          const char *key, f32 value));
/* Optional character-system host calls, in addition to the statistics.
 * duration supplies the animation set's length for PrepareAnimations and
 * StartAnimation; driven_motion is the state restored by stop. NULL hooks
 * leave the host's animation untouched. */
void core_app_movie_set_character_hooks(CoreAppMovie *movie,
                                        const MovieCharacterHooks *hooks);
