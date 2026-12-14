#pragma once

/* The reference view system camera hand-over (CViewSystem::SetActiveCamera,
 * ClearCutsceneViews and CView::Update in the reference ViewSystem.cpp and
 * View.cpp, SViewParams in IViewSystem.h): which view is active while a
 * sequence drives the camera, and the position / rotation blend between the
 * view that was active before the sequence and the sequence camera. */

#include <movie/movie_spline.h>

#define MOVIE_VIEW_MAX 16u
#define MOVIE_VIEW_FIRST_ID 1000u
#define MOVIE_VIEW_INVALID 0u

/* SViewParams: the blend part, plus the fields a view update fills. */
typedef struct MovieViewParams {
    MovieVec3 position;
    MovieQuat rotation;
    f32 fov; /* radians; 0 = the default */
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
} MovieViewParams;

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
} MovieViewSystem;

void movie_view_system_init(MovieViewSystem *vs);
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
/* CViewSystem::Update for the active view (the others are not updated):
 * SaveLast, the update callback, UpdateBlending. out_just_activated gets the
 * flag the camera receives this frame, which is then cleared. false when no
 * view is active or its entity is gone. */
bool movie_view_system_update(MovieViewSystem *vs, f32 frame_time, MovieViewUpdateFn update,
                              void *user, bool *out_just_activated);
