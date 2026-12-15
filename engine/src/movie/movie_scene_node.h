#pragma once

/* The reference Track View director node (CAnimSceneNode, the reference
 * SceneNode.cpp) for its camera select, event, console and goto tracks. The
 * camera choice goes into the movie camera parameters (the reference
 * CMovieSystem::SetCameraParams); the rest go out through hooks. */

#include "movie_spline.h"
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
    /* The Sequence track's movie system calls. find_sequence: FindSequence,
     * giving its time range length; sequence_is_playing: IsPlaying (false for
     * an unknown name); play_sequence: PlaySequence(name, this node's
     * sequence as the parent, bResetFx, tracked) with start/end NAN for the
     * sequence's own range (the reference -FLT_MAX); stop_sequence:
     * StopSequence(name). */
    bool (*find_sequence)(void *user, const char *name, f32 *out_range_length);
    bool (*sequence_is_playing)(void *user, const char *name);
    void (*play_sequence)(void *user, const char *name, f32 start_time, f32 end_time);
    void (*stop_sequence)(void *user, const char *name);
    /* IMusicSystem::EnableEventProcessing and SetMood. */
    void (*music_enable_events)(void *user, bool enable);
    void (*music_set_mood)(void *user, const char *mood);
    /* ITimer::SetTimeScale. */
    void (*set_time_scale)(void *user, f32 scale);
    /* CMovieSystem::StartCapture(key) and EndCapture. */
    void (*capture_start)(void *user, const MovieKey *key);
    void (*capture_end)(void *user);
} MovieSceneNodeHooks;

typedef struct MovieSceneNode {
    MovieTrack camera;  /* MOVIE_KEY_SELECT */
    MovieTrack events;  /* MOVIE_KEY_EVENT */
    MovieTrack console; /* MOVIE_KEY_CONSOLE */
    MovieTrack go_to;   /* MOVIE_KEY_DISCRETE_FLOAT */
    MovieTrack sequence; /* MOVIE_KEY_SEQUENCE */
    MovieTrack music;    /* MOVIE_KEY_MUSIC */
    MovieFloatTrack time_warp;
    MovieTrack capture; /* MOVIE_KEY_CAPTURE */
    bool has_camera, has_events, has_console, has_go_to, has_sequence, has_music, has_time_warp,
        has_capture;
    MovieSceneNodeHooks hooks;
    MovieCameraParams *camera_params; /* the movie system's, shared */
    i32 last_camera_key;
    i32 last_event_key;
    i32 last_console_key;
    i32 last_go_to_key;
    i32 last_sequence_key;
    i32 last_music_key;
    bool music_mood_set;
    i32 last_capture_key;
    bool capture_ended; /* m_bLastCapturingEnded, initially true */
    bool editor;
    bool editor_play_mode;
    u32 current_camera_entity;
    f32 time;
} MovieSceneNode;

void movie_scene_node_init(MovieSceneNode *node, const MovieSceneNodeHooks *hooks,
                           MovieCameraParams *camera_params);
/* CAnimSceneNode::Activate(true): every Sequence key whose sequence is
 * known gets that sequence's range length as its duration (the override
 * range's, max(0, end - start), when it overrides the times). */
void movie_scene_node_activate(MovieSceneNode *node);
/* CAnimSceneNode::Reset for these tracks: clears the movie camera when it is
 * still this node's camera, stops the last Sequence key's sequence, restores
 * music event processing after a SetMood, restores time scale 1 with a
 * Timewarp track, ends an open capture and resets the last keys. */
void movie_scene_node_reset(MovieSceneNode *node);
/* CAnimSceneNode::Animate: nothing while resetting. The camera follows the
 * override camera when one names an entity (applied when it is not already
 * the movie camera), else the select track's active key when it changed.
 * Events and console commands fire when their active key changes to a key;
 * a console key on a single frame fires only exactly on its time. Music
 * SetMood keys follow the same single-frame rule and disable event
 * processing; VolumeRamp has no animate action. Timewarp writes its value
 * clamped below at 0, including an empty track's default. Capture starts
 * on new keys and ends past duration (not at the endpoint), once leaves no
 * open capture, and editor non-play mode or a single frame never starts.
 * Goto jumps
 * when its active key changes to one with a value >= 0, except on a single
 * frame. The Sequence track applies its active key when the key changed or
 * its sequence is not playing (ApplySequenceKey, on single frames too): the
 * previous key's sequence is stopped unless the new key says do not stop,
 * and the new key's sequence is played, over its override range when set;
 * a known sequence sets the key's duration. */
void movie_scene_node_animate(MovieSceneNode *node, f32 time, bool single_frame, bool resetting);
