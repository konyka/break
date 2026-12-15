#pragma once

/* The reference CMovieSystem playback (the reference Movie.cpp): the list of
 * playing sequences, their time advance, out-of-range handling, stop
 * behaviour and listener events. A sequence is animated through a callback;
 * the sequence content (nodes and tracks) is the caller's. */

#include <core/types.h>

#define MOVIE_PLAYBACK_MAX_PLAYING 32u

/* The reference IAnimSequence flags used by playback. */
#define MOVIE_SEQUENCE_PLAY_ONRESET 0x0001
#define MOVIE_SEQUENCE_ORT_CONSTANT 0x0002
#define MOVIE_SEQUENCE_ORT_LOOP 0x0004
#define MOVIE_SEQUENCE_CUT_SCENE 0x0008
#define MOVIE_SEQUENCE_NO_HUD 0x0010
/* 0x0020 hides the controlled actor, 0x0200 mutes the world sounds. */
#define MOVIE_SEQUENCE_NO_CONTROLLED_ACTOR 0x0020
#define MOVIE_SEQUENCE_NO_PHYSICS 0x0040
#define MOVIE_SEQUENCE_NO_AI 0x0080
#define MOVIE_SEQUENCE_IS_16TO9 0x0100
#define MOVIE_SEQUENCE_NO_WORLD_SOUNDS 0x0200
#define MOVIE_SEQUENCE_NO_TRIGGERS 0x1000
#define MOVIE_SEQUENCE_NO_SEEK 0x0400
#define MOVIE_SEQUENCE_NO_ABORT 0x0800

/* The reference ESequenceStopBehavior. */
typedef enum MovieStopBehavior {
    MOVIE_ONSTOP_LEAVE_TIME = 0,
    MOVIE_ONSTOP_GOTO_END_TIME = 1,
    MOVIE_ONSTOP_GOTO_START_TIME = 2,
} MovieStopBehavior;

/* The reference IMovieListener::EMovieEvent. */
typedef enum MovieEvent {
    MOVIE_EVENT_START = 0,
    MOVIE_EVENT_STOP,
    MOVIE_EVENT_ABORTED,
} MovieEvent;

/* The reference SAnimContext fields playback sets. */
typedef struct MovieAnimContext {
    f32 time;
    f32 dt;
    f32 fps;
    bool single_frame;
    bool editor;
    bool editor_play_mode;
    u32 track_mask; /* 0 = all, else 1u << EAnimTrackType */
} MovieAnimContext;

typedef struct MovieSequenceDesc {
    u32 id;
    i32 flags;
    f32 range_start;
    f32 range_end;
} MovieSequenceDesc;

/* Hooks run inside play/stop/update and must not call back into the playback
 * (the reference notes Animate can invalidate its iterator). */
typedef struct MoviePlaybackHooks {
    void *user;
    /* IAnimSequence::Animate */
    void (*animate)(void *user, u32 sequence, const MovieAnimContext *context);
    /* IAnimSequence::Activate / Deactivate */
    void (*activate)(void *user, u32 sequence);
    void (*deactivate)(void *user, u32 sequence);
    /* IMovieListener::OnMovieEvent */
    void (*event)(void *user, u32 sequence, MovieEvent event);
    /* IAnimSequence::StillUpdate */
    void (*still_update)(void *user, u32 sequence);
    /* ca_eyes_procedural GetIVal / Set(int): NULL means no such CVar. */
    bool (*procedural_get)(void *user, i32 *out_value);
    void (*procedural_set)(void *user, i32 value);
    /* IMovieUser::BeginCutScene(resetFx) and EndCutScene. */
    void (*cutscene_begin)(void *user, u32 sequence, bool reset_fx);
    void (*cutscene_end)(void *user, u32 sequence);
} MoviePlaybackHooks;

typedef struct MoviePlayingSequence {
    MovieSequenceDesc sequence;
    f32 start_time;
    f32 end_time;
    f32 current_time;
    bool tracked;
    bool single_frame;
} MoviePlayingSequence;

typedef struct MoviePlayback {
    MoviePlaybackHooks hooks;
    MoviePlayingSequence playing[MOVIE_PLAYBACK_MAX_PLAYING];
    u32 playing_count;
    bool paused;
    bool last_frame_animate_on_stop;
    MovieStopBehavior stop_behavior;
    bool no_cutscenes; /* the reference mov_NoCutscenes */
    i32 procedural_animation; /* m_nProceduralAnimation, saved at PlaySequence */
    f64 last_update_time;
    bool has_last_update_time;
    bool editor;
    bool cutscenes_paused_in_editor;
} MoviePlayback;

/* Not paused, stop behaviour GOTO_END_TIME, mov_NoCutscenes 0. */
void movie_playback_init(MoviePlayback *playback, const MoviePlaybackHooks *hooks);
/* PlaySequence: ignored when already playing. Otherwise saves and disables
 * ca_eyes_procedural, including when no_cutscenes then refuses a CUT_SCENE
 * or NO_HUD sequence. start/end of NAN use the sequence range (the reference
 * -FLT_MAX default). Activates, then sends START. False when not started
 * (including a full list). */
bool movie_playback_play(MoviePlayback *playback, const MovieSequenceDesc *sequence, bool tracked,
                       f32 start_time, f32 end_time);
/* StopSequence: animates a single frame at the range end or start per the
 * stop behaviour, deactivates, sends STOP and restores ca_eyes_procedural
 * to 1 (also when the sequence was not playing). False when not playing. */
bool movie_playback_stop(MoviePlayback *playback, u32 sequence);
/* AbortSequence: refused for NO_ABORT without restoring the procedural
 * CVar; otherwise with leave_time no last frame and no deactivate, sends
 * ABORTED and restores ca_eyes_procedural to 1. */
bool movie_playback_abort(MoviePlayback *playback, u32 sequence, bool leave_time);
void movie_playback_stop_all(MoviePlayback *playback);
/* The system editor mode used by Play/StopSequence and PauseCutScenes. */
void movie_playback_set_editor(MoviePlayback *playback, bool editor);
/* PauseCutScenes / ResumeCutScenes: pause ends every playing CUT_SCENE.
 * Resume is ignored with no_cutscenes set; otherwise it clears the flag and
 * calls BeginCutScene(resetFx=true) for each one. */
void movie_playback_pause_cutscenes(MoviePlayback *playback);
void movie_playback_resume_cutscenes(MoviePlayback *playback);
bool movie_playback_is_playing(const MoviePlayback *playback, u32 sequence);
/* Update(dt): nothing while paused. Each sequence is animated at its time
 * before this dt, then advanced; past the end it loops to the start
 * (ORT_LOOP), continues (ORT_CONSTANT) or, unless tracked, is stopped after
 * the pass without being animated. */
void movie_playback_update(MoviePlayback *playback, f32 dt);
/* The same with the frame start time and editor mode: outside the editor a
 * zero-dt call at the same time is skipped before any sequence animates. */
void movie_playback_update_at(MoviePlayback *playback, f32 dt, f64 frame_start_time,
                              bool editor);
/* CMovieSystem::StillUpdate: no-op outside the editor. Otherwise calls the
 * hook for every currently playing sequence in list order, even when paused. */
void movie_playback_still_update(MoviePlayback *playback, bool editor);
void movie_playback_pause(MoviePlayback *playback);
void movie_playback_resume(MoviePlayback *playback);
/* GetPlayingTime: -1 when not playing. */
f32 movie_playback_time(const MoviePlayback *playback, u32 sequence);
/* SetPlayingTime: ignored for NO_SEEK; the next update animates a single
 * frame. Returns false like the reference. */
bool movie_playback_set_time(MoviePlayback *playback, u32 sequence, f32 time);
void movie_playback_set_stop_behavior(MoviePlayback *playback, MovieStopBehavior behavior);
