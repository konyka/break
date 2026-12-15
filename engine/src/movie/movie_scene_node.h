#pragma once

/* The reference Track View director node (CAnimSceneNode, the reference
 * SceneNode.cpp) for its camera select, event, console and goto tracks. The
 * camera choice goes into the movie camera parameters (the reference
 * CMovieSystem::SetCameraParams); the rest go out through hooks. */

#include "movie_playback.h"
#include "movie_spline.h"
#include "movie_track.h"

/* The reference SCameraParams: the camera entity (0 = none), its field of
 * view in radians (0 = default) and whether it just switched. */
typedef struct MovieCameraParams {
    u32 camera_entity;
    f32 fov;
    bool just_activated;
} MovieCameraParams;

#define MOVIE_SCENE_SOUND_TRACKS 3u

/* Scene sounds: 2D movie sounds. create returns false on load failure and
 * supplies the id, length and FLAG_SOUND_EVENT state. configure applies
 * MOVIE_SOUND_PRIORITY, volume and pan for non-event sounds; seek sets the
 * sample offset; play starts an idle sound; play_subtitles is CUT_SCENE only. */
typedef struct MovieSceneSoundHooks {
    void *user;
    /* MakeDialogKey for voice files; a NULL hook or result keeps the
     * original name. The result may point at the filename passed in. */
    const char *(*dialog_key)(void *user, const char *filename);
    bool (*create)(void *user, const MovieKey *key, u32 *out_sound, i32 *out_length_ms,
                   bool *out_event);
    void (*stop)(void *user, u32 sound);
    void (*configure)(void *user, u32 sound, const MovieKey *key);
    void (*seek)(void *user, u32 sound, i32 offset_ms);
    void (*play)(void *user, u32 sound);
    void (*play_subtitles)(void *user, u32 sound);
} MovieSceneSoundHooks;

typedef struct MovieSceneSound {
    i32 last_key;
    char last_filename[MOVIE_SELECT_NAME_SIZE];
    u32 sound;
    i32 length_ms;
} MovieSceneSound;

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
    /* The sequence's own range and editor-only direct Animate. */
    bool (*sequence_range)(void *user, const char *name, f32 *out_start, f32 *out_end);
    void (*animate_sequence)(void *user, const char *name, const MovieAnimContext *context);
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
    u32 track_mask;
    MovieTrack camera;  /* MOVIE_KEY_SELECT */
    MovieTrack events;  /* MOVIE_KEY_EVENT */
    MovieTrack console; /* MOVIE_KEY_CONSOLE */
    MovieTrack go_to;   /* MOVIE_KEY_DISCRETE_FLOAT */
    MovieTrack sequence; /* MOVIE_KEY_SEQUENCE */
    MovieTrack music;    /* MOVIE_KEY_MUSIC */
    MovieFloatTrack time_warp;
    MovieTrack capture; /* MOVIE_KEY_CAPTURE */
    MovieTrack sounds[MOVIE_SCENE_SOUND_TRACKS]; /* MOVIE_KEY_SOUND */
    u32 sound_count;
    MovieSceneSound sounds_state[MOVIE_SCENE_SOUND_TRACKS];
    MovieSceneSoundHooks sound_hooks;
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
    bool cut_scene;
    f32 dt;
    f32 fps;
    u32 current_camera_entity;
    f32 time;
} MovieSceneNode;

void movie_scene_node_init(MovieSceneNode *node, const MovieSceneNodeHooks *hooks,
                           MovieCameraParams *camera_params);
/* CAnimSceneNode::Activate(true): every Sequence key whose sequence is
 * known gets that sequence's range length as its duration (the override
 * range's, max(0, end - start), when it overrides the times). */
void movie_scene_node_activate(MovieSceneNode *node);
/* Add one of at most three scene Sound tracks; -1 when full. */
i32 movie_scene_node_add_sound_track(MovieSceneNode *node);
/* CAnimSceneNode::Reset for these tracks: clears the movie camera when it is
 * still this node's camera, stops the last Sequence key's sequence, restores
 * music event processing after a SetMood, restores time scale 1 with a
 * Timewarp track, ends an open capture, stops scene sounds and resets the
 * last keys. */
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
 * a known sequence sets the key's duration. In the editor the same key also
 * directly animates its subsequence at parent-relative time, clamped to the
 * (possibly overridden) end. Up to three 2D Sound tracks
 * create on filename changes, configure and play only new sounds, seek on
 * every evaluation and stop on empty keys; CUT_SCENE also requests subtitles. */
void movie_scene_node_animate(MovieSceneNode *node, f32 time, bool single_frame, bool resetting);
