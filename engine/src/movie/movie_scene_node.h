#pragma once

/* The reference Track View director node (CAnimSceneNode, the reference
 * SceneNode.cpp) for its camera select, event, console and goto tracks. The
 * camera choice goes into the movie camera parameters (the reference
 * CMovieSystem::SetCameraParams); the rest go out through hooks. */

#include "movie_track.h"

/* The reference SCameraParams: the camera entity (0 = none), its field of
 * view in radians (0 = default) and whether it just switched. */
typedef struct MovieCameraParams {
    u32 camera_entity;
    f32 fov;
    bool just_activated;
} MovieCameraParams;

typedef struct MovieSceneNodeHooks {
    void *user;
    /* FindEntityByName: 0 when there is none. */
    u32 (*find_entity)(void *user, const char *name);
    /* The field of view in degrees of the sequence's camera node with that
     * name; false when the sequence has no camera node so named. */
    bool (*camera_fov)(void *user, const char *name, f32 time, f32 *out_degrees);
    /* SendGlobalEvent with the reference "Event_" prefix already added. */
    void (*global_event)(void *user, const char *name);
    /* IConsole::ExecuteString */
    void (*console)(void *user, const char *command);
    /* CMovieSystem::GoToFrame for this node's sequence. */
    void (*go_to_frame)(void *user, f32 time);
    /* GetOverrideCamName (mov_overrideCam): NULL or empty for none. */
    const char *(*override_camera)(void *user);
    /* When set, camera_fov gets this instead of user (the sequence's camera
     * nodes, see movie_camera_node_set_fov). */
    void *camera_fov_user;
} MovieSceneNodeHooks;

typedef struct MovieSceneNode {
    MovieTrack camera;  /* MOVIE_KEY_SELECT */
    MovieTrack events;  /* MOVIE_KEY_EVENT */
    MovieTrack console; /* MOVIE_KEY_CONSOLE */
    MovieTrack go_to;   /* MOVIE_KEY_DISCRETE_FLOAT */
    bool has_camera, has_events, has_console, has_go_to;
    MovieSceneNodeHooks hooks;
    MovieCameraParams *camera_params; /* the movie system's, shared */
    i32 last_camera_key;
    i32 last_event_key;
    i32 last_console_key;
    i32 last_go_to_key;
    u32 current_camera_entity;
    f32 time;
} MovieSceneNode;

void movie_scene_node_init(MovieSceneNode *node, const MovieSceneNodeHooks *hooks,
                           MovieCameraParams *camera_params);
/* CAnimSceneNode::Reset for these tracks: clears the movie camera when it is
 * still this node's camera and resets the last keys. */
void movie_scene_node_reset(MovieSceneNode *node);
/* CAnimSceneNode::Animate: nothing while resetting. The camera follows the
 * override camera when one names an entity (applied when it is not already
 * the movie camera), else the select track's active key when it changed.
 * Events and console commands fire when their active key changes to a key;
 * a console key on a single frame fires only exactly on its time. Goto jumps
 * when its active key changes to one with a value >= 0, except on a single
 * frame. */
void movie_scene_node_animate(MovieSceneNode *node, f32 time, bool single_frame, bool resetting);
