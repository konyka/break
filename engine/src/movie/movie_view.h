#pragma once

/* The reference view system camera hand-over (CViewSystem::SetActiveCamera,
 * ClearCutsceneViews and CView::Update in the reference ViewSystem.cpp and
 * View.cpp, SViewParams in IViewSystem.h): which view is active while a
 * sequence drives the camera, and the position / rotation blend between the
 * view that was active before the sequence and the sequence camera. */

#include <movie/movie_noise.h>
#include <movie/movie_spline.h>

#define MOVIE_VIEW_MAX 16u
#define MOVIE_VIEW_FIRST_ID 1000u
#define MOVIE_VIEW_INVALID 0u

/* SViewParams: the blend part, plus the fields a view update fills. */
typedef struct MovieViewParams {
    MovieVec3 position;
    MovieQuat rotation;
    f32 fov; /* radians; 0 = the default */
    f32 nearplane; /* custom near clipping plane; 0 = cl_camera_nearz */
    u8 view_id;
    bool blend;
    f32 blend_pos_speed;
    f32 blend_rot_speed;
    MovieVec3 blend_pos_offset;
    MovieQuat blend_rot_offset;
    bool just_activated;
    u8 view_id_last;
    MovieVec3 position_last;
    MovieQuat rotation_last;
    /* What ProcessShaking leaves for the frame: the largest ratio of the
     * running shakes (0..1), whether one is ground-only, and the combined
     * rotation and shift (the shift already turned by the view rotation). */
    bool ground_only;
    f32 shaking_ratio;
    MovieQuat current_shake_quat;
    MovieVec3 current_shake_shift;
} MovieViewParams;

#define MOVIE_VIEW_MAX_SHAKES 8u

/* IView::SShakeParams: angles in radians (Ang3, x y z), durations in
 * seconds. The constructor's defaults come from movie_view_shake_params_init. */
typedef struct MovieViewShakeParams {
    MovieVec3 angle;
    MovieVec3 shift;
    f32 sustain;
    f32 fade_in;
    f32 fade_out;
    f32 frequency;
    f32 randomness;
    i32 id;
    bool flip;
    bool update_only;
    bool ground_only;
    bool permanent; /* sustain is ignored */
} MovieViewShakeParams;

/* CView::SShake */
typedef struct MovieViewShake {
    bool updating;
    bool flip;
    bool do_flip;
    bool ground_only;
    bool permanent;
    bool interrupted;
    i32 id;
    f32 next_shake;
    f32 time_done;
    f32 sustain;
    f32 fade_in;
    f32 fade_out;
    f32 frequency;
    f32 ratio;
    f32 randomness;
    MovieQuat goal_shake;
    MovieVec3 goal_shake_vector;
    MovieVec3 amount;
    MovieVec3 amount_vector;
    MovieQuat shake_quat;
    MovieVec3 shake_vector;
} MovieViewShake;



/* The SViewParams constructor: blend on, speeds 5 and 10, identities. */
void movie_view_params_init(MovieViewParams *params);
/* BlendFrom: the next blend starts at from's position and rotation. */
void movie_view_params_blend_from(MovieViewParams *params, const MovieViewParams *from);
/* SaveLast, called before a view update. */
void movie_view_params_save_last(MovieViewParams *params);
/* UpdateBlending, called after a view update set position and rotation. */
void movie_view_params_update_blending(MovieViewParams *params, f32 frame_time);

/* Fills a view's params for its linked entity (the reference linked object
 * view update, or the entity world matrix). false: the entity is gone; the
 * view is unlinked like the reference CView::Update. */
typedef bool (*MovieViewUpdateFn)(void *user, u32 entity_id, MovieViewParams *params);

typedef struct MovieView {
    u32 id;
    u32 entity_id; /* 0 = unlinked */
    MovieViewParams params;
    MovieViewShake shakes[MOVIE_VIEW_MAX_SHAKES];
    u32 shake_count;
    /* The frustum the last update set on the view's camera
     * (m_camera.SetFrustum): field of view in radians, near and far. */
    f32 camera_fov;
    f32 camera_near;
    f32 camera_far;
} MovieView;

typedef struct MovieViewSystem {
    MovieView views[MOVIE_VIEW_MAX];
    u32 view_count;
    u32 next_view_id;
    u32 active_view_id;
    u32 pre_sequence_view_id;
    u32 cutscene_view_id;
    u32 cutscene_count;
    u32 cutscene_views[MOVIE_VIEW_MAX];
    u32 cutscene_view_count;
    bool active_view_from_sequence;
    f32 blend_in_pos_speed;
    f32 blend_in_rot_speed;
    bool perform_blend_out;
    /* c_shakeMult (1 by default) and the generator the shakes draw from. */
    f32 shake_mult;
    MovieRandom random; /* the reference module generator */
    /* cl_camera_nearz (DEFAULT_NEAR 0.25) and the 3D engine's max view
     * distance (DEFAULT_FAR 1024 until the host sets it). */
    f32 default_near;
    f32 max_view_distance;
} MovieViewSystem;

/* Seeded 5489 (the CMTRand_int32 default), shake multiplier 1. */
void movie_view_system_init(MovieViewSystem *vs);
/* ESYSTEM_EVENT_RANDOM_SEED: g_random_generator.seed(seed). */
void movie_view_system_seed(MovieViewSystem *vs, u32 seed);
/* cl_camera_nearz */
void movie_view_system_set_default_near(MovieViewSystem *vs, f32 near_z);
/* GetMaxViewDistance, the far plane of every view. */
void movie_view_system_set_max_view_distance(MovieViewSystem *vs, f32 distance);
/* The c_shakeMult CVar, read when a shake is set. */
void movie_view_system_set_shake_mult(MovieViewSystem *vs, f32 mult);
/* CreateView linked to entity_id; a view created during a cut scene is
 * removed when it ends. MOVIE_VIEW_INVALID when the table is full. */
u32 movie_view_system_create_view(MovieViewSystem *vs, u32 entity_id);
void movie_view_system_set_active_view(MovieViewSystem *vs, u32 view_id);
/* GetActiveViewId: a cut scene's camera view while one plays. */
u32 movie_view_system_active_view_id(const MovieViewSystem *vs);
MovieView *movie_view_system_view(MovieViewSystem *vs, u32 view_id);
/* SetBlendParams (the PlaySequence flow node ports). */
void movie_view_system_set_blend_params(MovieViewSystem *vs, f32 pos_speed, f32 rot_speed,
                                        bool perform_blend_out);
/* SetActiveCamera: a camera entity makes its view (created when missing)
 * active, blending in from the previous view when both blend-in speeds are
 * positive; entity 0 hands back to the view active before the sequence,
 * blending out when asked. fov in radians. */
void movie_view_system_set_active_camera(MovieViewSystem *vs, u32 camera_entity_id, f32 fov,
                                         bool just_activated);
void movie_view_system_begin_cut_scene(MovieViewSystem *vs);
/* EndCutScene: ClearCutsceneViews hands back to the pre-sequence view and
 * removes the views created during the cut scene. */
void movie_view_system_end_cut_scene(MovieViewSystem *vs);
/* The SShakeParams constructor: fade-out 2, flip on, the rest 0 / off. */
void movie_view_shake_params_init(MovieViewShakeParams *params);
/* SetViewShakeEx on view_id: reuses the shake with the same id or adds one
 * (ignored when MOVIE_VIEW_MAX_SHAKES are in use); ignored while the shake
 * multiplier is below 0.001. update_only changes only the frequency. */
void movie_view_set_shake(MovieViewSystem *vs, u32 view_id, const MovieViewShakeParams *params);
/* SetViewShake: no fade-in or sustain, a fade-out over duration. */
void movie_view_set_view_shake(MovieViewSystem *vs, u32 view_id, MovieVec3 angle, MovieVec3 shift,
                               f32 duration, f32 frequency, f32 randomness, i32 id, bool flip,
                               bool update_only, bool ground_only);
/* StopShake: the running shake with that id fades out over 0.5 s. */
void movie_view_stop_shake(MovieViewSystem *vs, u32 view_id, i32 id);
/* ResetShaking (on loading a save): every shake stops at once. */
void movie_view_reset_shaking(MovieViewSystem *vs, u32 view_id);

/* CViewSystem::Update for the active view (the others are not updated):
 * SaveLast, ProcessShaking, the update callback, UpdateBlending, then the
 * frustum (a field of view below 0.001 is DEFAULT_FOV, 75 degrees; a near
 * plane of 0.01 or less is the default near) and the shake applied
 * (rotation * shake, position + shift). out_just_activated gets the
 * flag the camera receives this frame, which is then cleared. false when no
 * view is active or its entity is gone. */
bool movie_view_system_update(MovieViewSystem *vs, f32 frame_time, MovieViewUpdateFn update,
                              void *user, bool *out_just_activated);
