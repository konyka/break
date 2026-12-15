/* test_movie_playback.c - the reference CMovieSystem playback (Movie.cpp). */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_playback.h>
#include <stdio.h>
#include <string.h>

typedef struct Recorder {
    char log[2048];
    i32 procedural;
} Recorder;

static void rec(Recorder *r, const char *line) {
    strncat(r->log, line, sizeof(r->log) - strlen(r->log) - 1u);
}

static void on_animate(void *user, u32 sequence, const MovieAnimContext *c) {
    char line[96];
    snprintf(line, sizeof(line), "A%u@%g%s;", sequence, (double)c->time, c->single_frame ? "s" : "");
    rec((Recorder *)user, line);
}

static void on_activate(void *user, u32 sequence) {
    char line[32];
    snprintf(line, sizeof(line), "on%u;", sequence);
    rec((Recorder *)user, line);
}

static void on_deactivate(void *user, u32 sequence) {
    char line[32];
    snprintf(line, sizeof(line), "off%u;", sequence);
    rec((Recorder *)user, line);
}

static void on_event(void *user, u32 sequence, MovieEvent event) {
    static const char *const names[] = {"START", "STOP", "ABORTED"};
    char line[32];
    snprintf(line, sizeof(line), "%s%u;", names[event], sequence);
    rec((Recorder *)user, line);
}

static void on_still_update(void *user, u32 sequence) {
    char line[32];
    snprintf(line, sizeof(line), "S%u;", sequence);
    rec((Recorder *)user, line);
}

static void playback_start(MoviePlayback *playback, Recorder *r) {
    MoviePlaybackHooks hooks = {r, on_animate, on_activate, on_deactivate, on_event, on_still_update,
                                NULL, NULL, NULL, NULL};
    memset(r, 0, sizeof(*r));
    movie_playback_init(playback, &hooks);
}

static MovieSequenceDesc seq(u32 id, i32 flags, f32 start, f32 end) {
    MovieSequenceDesc d = {id, flags, start, end};
    return d;
}

/* Each update animates at the time before dt, then advances. Past the end a
 * plain sequence is not animated and is stopped after the pass: one last
 * single frame at the range end (GOTO_END_TIME), deactivate, STOP. */
TEST(update_animates_then_advances_and_stops_at_the_end) {
    static MoviePlayback playback;
    Recorder r;
    MovieSequenceDesc s = seq(1u, 0, 0.0f, 1.0f);
    playback_start(&playback, &r);
    ASSERT_TRUE(movie_playback_play(&playback, &s, false, NAN, NAN));
    ASSERT_FALSE(movie_playback_play(&playback, &s, false, NAN, NAN));
    movie_playback_update(&playback, 0.5f);
    movie_playback_update(&playback, 0.5f);
    ASSERT_FLOAT_EQ(movie_playback_time(&playback, 1u), 1.0f, 0.0);
    movie_playback_update(&playback, 0.5f);
    ASSERT_FALSE(movie_playback_is_playing(&playback, 1u));
    ASSERT_FLOAT_EQ(movie_playback_time(&playback, 1u), -1.0f, 0.0);
    ASSERT_STR_EQ(r.log, "on1;START1;A1@0;A1@0.5;A1@1s;off1;STOP1;");
}

/* ORT_LOOP wraps the time back to the start once it passes the end, and that
 * update animates at the time before dt. ORT_CONSTANT keeps going. Explicit
 * start/end override the range. */
TEST(loop_and_constant_out_of_range) {
    static MoviePlayback playback;
    Recorder r;
    MovieSequenceDesc loop = seq(2u, MOVIE_SEQUENCE_ORT_LOOP, 0.0f, 10.0f);
    MovieSequenceDesc constant = seq(3u, MOVIE_SEQUENCE_ORT_CONSTANT, 0.0f, 1.0f);
    playback_start(&playback, &r);
    ASSERT_TRUE(movie_playback_play(&playback, &loop, false, 1.0f, 2.0f));
    movie_playback_update(&playback, 0.75f);
    movie_playback_update(&playback, 0.75f);
    ASSERT_FLOAT_EQ(movie_playback_time(&playback, 2u), 1.0f, 0.0);
    movie_playback_update(&playback, 0.75f);
    ASSERT_STR_EQ(r.log, "on2;START2;A2@1;A2@1.75;A2@1;");
    playback_start(&playback, &r);
    ASSERT_TRUE(movie_playback_play(&playback, &constant, false, NAN, NAN));
    movie_playback_update(&playback, 2.0f);
    movie_playback_update(&playback, 2.0f);
    ASSERT_TRUE(movie_playback_is_playing(&playback, 3u));
    ASSERT_FLOAT_EQ(movie_playback_time(&playback, 3u), 4.0f, 0.0);
    ASSERT_STR_EQ(r.log, "on3;START3;A3@0;A3@2;");
}

/* A tracked sequence past its end is neither animated nor stopped. */
TEST(tracked_sequences_stay_past_the_end) {
    static MoviePlayback playback;
    Recorder r;
    MovieSequenceDesc s = seq(4u, 0, 0.0f, 1.0f);
    playback_start(&playback, &r);
    ASSERT_TRUE(movie_playback_play(&playback, &s, true, NAN, NAN));
    movie_playback_update(&playback, 2.0f);
    movie_playback_update(&playback, 2.0f);
    ASSERT_TRUE(movie_playback_is_playing(&playback, 4u));
    ASSERT_STR_EQ(r.log, "on4;START4;");
}

/* Stop behaviours, abort (with and without leave_time), NO_ABORT. */
TEST(stop_behaviour_and_abort) {
    static MoviePlayback playback;
    Recorder r;
    MovieSequenceDesc s = seq(5u, 0, 2.0f, 8.0f);
    MovieSequenceDesc locked = seq(6u, MOVIE_SEQUENCE_NO_ABORT, 0.0f, 1.0f);
    playback_start(&playback, &r);
    movie_playback_set_stop_behavior(&playback, MOVIE_ONSTOP_GOTO_START_TIME);
    ASSERT_TRUE(movie_playback_play(&playback, &s, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_stop(&playback, 5u));
    ASSERT_FALSE(movie_playback_stop(&playback, 5u));
    movie_playback_set_stop_behavior(&playback, MOVIE_ONSTOP_LEAVE_TIME);
    ASSERT_TRUE(movie_playback_play(&playback, &s, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_stop(&playback, 5u));
    ASSERT_STR_EQ(r.log, "on5;START5;A5@2s;off5;STOP5;on5;START5;off5;STOP5;");
    playback_start(&playback, &r);
    ASSERT_TRUE(movie_playback_play(&playback, &s, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_abort(&playback, 5u, false));
    ASSERT_TRUE(movie_playback_play(&playback, &s, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_abort(&playback, 5u, true));
    ASSERT_TRUE(movie_playback_play(&playback, &locked, false, NAN, NAN));
    ASSERT_FALSE(movie_playback_abort(&playback, 6u, false));
    ASSERT_TRUE(movie_playback_is_playing(&playback, 6u));
    ASSERT_STR_EQ(r.log, "on5;START5;A5@8s;off5;ABORTED5;on5;START5;ABORTED5;on6;START6;");
}

/* Pause stops time; SetPlayingTime jumps and makes the next frame a single
 * frame, except for NO_SEEK; it returns false like the reference. */
TEST(pause_and_seek) {
    static MoviePlayback playback;
    Recorder r;
    MovieSequenceDesc s = seq(7u, 0, 0.0f, 10.0f);
    MovieSequenceDesc fixed = seq(8u, MOVIE_SEQUENCE_NO_SEEK, 0.0f, 10.0f);
    playback_start(&playback, &r);
    ASSERT_TRUE(movie_playback_play(&playback, &s, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_play(&playback, &fixed, false, NAN, NAN));
    movie_playback_pause(&playback);
    movie_playback_update(&playback, 1.0f);
    movie_playback_resume(&playback);
    ASSERT_FALSE(movie_playback_set_time(&playback, 7u, 5.0f));
    ASSERT_FALSE(movie_playback_set_time(&playback, 8u, 5.0f));
    movie_playback_update(&playback, 1.0f);
    movie_playback_update(&playback, 1.0f);
    ASSERT_FLOAT_EQ(movie_playback_time(&playback, 7u), 7.0f, 0.0);
    ASSERT_FLOAT_EQ(movie_playback_time(&playback, 8u), 2.0f, 0.0);
    ASSERT_STR_EQ(r.log, "on7;START7;on8;START8;A7@5s;A8@0;A7@6;A8@1;");
}

/* mov_NoCutscenes: a CUT_SCENE or NO_HUD sequence does not start; one that
 * was already playing is stopped by the next update, which then leaves the
 * loop (the reference break), so later sequences are not animated. */
TEST(no_cutscenes_refuses_and_stops_cut_scenes) {
    static MoviePlayback playback;
    Recorder r;
    MovieSequenceDesc cut = seq(9u, MOVIE_SEQUENCE_CUT_SCENE, 0.0f, 10.0f);
    MovieSequenceDesc hud = seq(10u, MOVIE_SEQUENCE_NO_HUD, 0.0f, 10.0f);
    MovieSequenceDesc plain = seq(11u, 0, 0.0f, 10.0f);
    playback_start(&playback, &r);
    ASSERT_TRUE(movie_playback_play(&playback, &cut, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_play(&playback, &plain, false, NAN, NAN));
    playback.no_cutscenes = true;
    ASSERT_FALSE(movie_playback_play(&playback, &hud, false, NAN, NAN));
    movie_playback_update(&playback, 1.0f);
    ASSERT_FALSE(movie_playback_is_playing(&playback, 9u));
    ASSERT_STR_EQ(r.log, "on9;START9;on11;START11;A9@10s;off9;STOP9;");
    movie_playback_update(&playback, 1.0f);
    ASSERT_STR_EQ(r.log, "on9;START9;on11;START11;A9@10s;off9;STOP9;A11@0;");
}

TEST(stop_all_and_invalid_input) {
    static MoviePlayback playback;
    Recorder r;
    MovieSequenceDesc s;
    playback_start(&playback, &r);
    for (u32 i = 0u; i < MOVIE_PLAYBACK_MAX_PLAYING; ++i) {
        s = seq(100u + i, 0, 0.0f, 1.0f);
        ASSERT_TRUE(movie_playback_play(&playback, &s, false, NAN, NAN));
    }
    s = seq(999u, 0, 0.0f, 1.0f);
    ASSERT_FALSE(movie_playback_play(&playback, &s, false, NAN, NAN));
    movie_playback_stop_all(&playback);
    ASSERT_EQ(playback.playing_count, 0u);
    s = seq(1u, 0, 0.0f, INFINITY);
    ASSERT_FALSE(movie_playback_play(&playback, &s, false, NAN, NAN));
    ASSERT_FALSE(movie_playback_play(NULL, &s, false, NAN, NAN));
    movie_playback_update(NULL, 1.0f);
    ASSERT_FLOAT_EQ(movie_playback_time(NULL, 1u), -1.0f, 0.0);
}

/* ---- play and stop from inside Animate (the director's Sequence track) ---- */

typedef struct Nested {
    Recorder r;
    MoviePlayback *playback;
    u32 play_on;   /* the sequence whose animate plays play_id */
    f32 play_at;
    u32 play_id;
    u32 stop_on;   /* the sequence whose animate stops stop_id */
    f32 stop_at;
    u32 stop_id;
} Nested;

static void nested_animate(void *user, u32 sequence, const MovieAnimContext *c) {
    Nested *n = (Nested *)user;
    on_animate(&n->r, sequence, c);
    if (sequence == n->play_on && c->time == n->play_at && !c->single_frame) {
        MovieSequenceDesc d = seq(n->play_id, 0, 0.0f, 10.0f);
        (void)movie_playback_play(n->playback, &d, true, NAN, NAN);
    }
    if (sequence == n->stop_on && c->time == n->stop_at && !c->single_frame) {
        (void)movie_playback_stop(n->playback, n->stop_id);
    }
}

static void nested_event(void *user, u32 sequence, MovieEvent event) {
    on_event(&((Nested *)user)->r, sequence, event);
}

static void nested_activate(void *user, u32 sequence) { on_activate(&((Nested *)user)->r, sequence); }

static void nested_deactivate(void *user, u32 sequence) {
    on_deactivate(&((Nested *)user)->r, sequence);
}

static void nested_start(MoviePlayback *playback, Nested *n) {
    MoviePlaybackHooks hooks = {n, nested_animate, nested_activate, nested_deactivate, nested_event,
                                NULL, NULL, NULL, NULL, NULL};
    memset(n, 0, sizeof(*n));
    n->playback = playback;
    movie_playback_init(playback, &hooks);
}

/* A sequence played from another's Animate goes to the end of the list and
 * is animated later in the same Update (the reference list iteration
 * reaches the appended element). */
TEST(a_sequence_played_from_animate_runs_in_the_same_update) {
    static MoviePlayback playback;
    static Nested n;
    MovieSequenceDesc a = seq(1u, 0, 0.0f, 10.0f);
    nested_start(&playback, &n);
    n.play_on = 1u;
    n.play_at = 0.5f;
    n.play_id = 2u;
    ASSERT_TRUE(movie_playback_play(&playback, &a, false, NAN, NAN));
    n.r.log[0] = '\0';
    movie_playback_update(&playback, 0.5f);
    ASSERT_STR_EQ(n.r.log, "A1@0;");
    movie_playback_update(&playback, 0.5f);
    ASSERT_STR_EQ(n.r.log, "A1@0;A1@0.5;on2;START2;A2@0;");
    movie_playback_update(&playback, 0.5f);
    ASSERT_STR_EQ(n.r.log, "A1@0;A1@0.5;on2;START2;A2@0;A1@1;A2@0.5;");
}

/* Stopping another sequence from Animate removes it at once: one before
 * the animating one does not make the next one be skipped, one after it is
 * not animated in this pass. */
TEST(a_sequence_stopped_from_animate_leaves_the_pass_intact) {
    static MoviePlayback playback;
    static Nested n;
    MovieSequenceDesc s1 = seq(1u, 0, 0.0f, 10.0f);
    MovieSequenceDesc s2 = seq(2u, 0, 0.0f, 10.0f);
    MovieSequenceDesc s3 = seq(3u, 0, 0.0f, 10.0f);
    nested_start(&playback, &n);
    n.stop_on = 2u;
    n.stop_at = 0.5f;
    n.stop_id = 1u;
    ASSERT_TRUE(movie_playback_play(&playback, &s1, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_play(&playback, &s2, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_play(&playback, &s3, false, NAN, NAN));
    movie_playback_update(&playback, 0.5f);
    n.r.log[0] = '\0';
    movie_playback_update(&playback, 0.5f);
    ASSERT_STR_EQ(n.r.log, "A1@0.5;A2@0.5;A1@10s;off1;STOP1;A3@0.5;");
    nested_start(&playback, &n);
    n.stop_on = 1u;
    n.stop_at = 0.5f;
    n.stop_id = 3u;
    ASSERT_TRUE(movie_playback_play(&playback, &s1, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_play(&playback, &s2, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_play(&playback, &s3, false, NAN, NAN));
    movie_playback_update(&playback, 0.5f);
    n.r.log[0] = '\0';
    movie_playback_update(&playback, 0.5f);
    ASSERT_STR_EQ(n.r.log, "A1@0.5;A3@10s;off3;STOP3;A2@0.5;");
    ASSERT_FALSE(movie_playback_is_playing(&playback, 3u));
}

/* A sequence stopping itself from its own Animate (undefined in the
 * reference, which erases the element it iterates) is removed safely and
 * the next one is still animated. */
TEST(a_sequence_stopping_itself_from_animate_is_safe) {
    static MoviePlayback playback;
    static Nested n;
    MovieSequenceDesc s1 = seq(1u, 0, 0.0f, 10.0f);
    MovieSequenceDesc s2 = seq(2u, 0, 0.0f, 10.0f);
    nested_start(&playback, &n);
    n.stop_on = 1u;
    n.stop_at = 0.0f;
    n.stop_id = 1u;
    ASSERT_TRUE(movie_playback_play(&playback, &s1, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_play(&playback, &s2, false, NAN, NAN));
    n.r.log[0] = '\0';
    movie_playback_update(&playback, 0.5f);
    ASSERT_STR_EQ(n.r.log, "A1@0;A1@10s;off1;STOP1;A2@0;");
}

/* Stopping itself while playing another keeps the list length the same; the
 * next sequence is still animated, then the new one at the end. */
TEST(a_sequence_replacing_itself_from_animate_keeps_the_next_one) {
    static MoviePlayback playback;
    static Nested n;
    MovieSequenceDesc s1 = seq(1u, 0, 0.0f, 10.0f);
    MovieSequenceDesc s2 = seq(2u, 0, 0.0f, 10.0f);
    nested_start(&playback, &n);
    n.play_on = 1u;
    n.play_at = 0.0f;
    n.play_id = 3u;
    n.stop_on = 1u;
    n.stop_at = 0.0f;
    n.stop_id = 1u;
    ASSERT_TRUE(movie_playback_play(&playback, &s1, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_play(&playback, &s2, false, NAN, NAN));
    n.r.log[0] = '\0';
    movie_playback_update(&playback, 0.5f);
    ASSERT_STR_EQ(n.r.log, "A1@0;on3;START3;A1@10s;off1;STOP1;A2@0;A3@0;");
}

/* CMovieSystem::StillUpdate is editor-only and covers exactly the playing
 * list in order; pause does not suppress it and stopped sequences leave it. */
TEST(still_update_is_editor_only_and_covers_playing_sequences) {
    static MoviePlayback playback;
    Recorder r;
    MovieSequenceDesc s1 = seq(1u, 0, 0.0f, 10.0f);
    MovieSequenceDesc s2 = seq(2u, 0, 0.0f, 10.0f);
    playback_start(&playback, &r);
    ASSERT_TRUE(movie_playback_play(&playback, &s1, false, NAN, NAN));
    ASSERT_TRUE(movie_playback_play(&playback, &s2, false, NAN, NAN));
    r.log[0] = '\0';
    movie_playback_still_update(&playback, false);
    ASSERT_STR_EQ(r.log, "");
    movie_playback_still_update(&playback, true);
    ASSERT_STR_EQ(r.log, "S1;S2;");
    movie_playback_pause(&playback);
    movie_playback_still_update(&playback, true);
    ASSERT_STR_EQ(r.log, "S1;S2;S1;S2;");
    ASSERT_TRUE(movie_playback_stop(&playback, 1u));
    r.log[0] = '\0';
    movie_playback_still_update(&playback, true);
    ASSERT_STR_EQ(r.log, "S2;");
}

static bool procedural_get(void *user, i32 *out_value) {
    *out_value = ((Recorder *)user)->procedural;
    return true;
}
static void procedural_set(void *user, i32 value) {
    Recorder *r = (Recorder *)user;
    char line[32];
    r->procedural = value;
    snprintf(line, sizeof(line), "P%d;", value);
    rec(r, line);
}

/* PlaySequence stores ca_eyes_procedural and disables it even when the
 * cut-scene filter then refuses the sequence; duplicate play does not touch
 * it. Every InternalStopSequence writes 1, even for an unknown sequence;
 * the NO_ABORT early return never reaches that restore. */
TEST(play_and_stop_drive_the_procedural_animation_cvar) {
    static MoviePlayback playback;
    Recorder r;
    MovieSequenceDesc plain = seq(1u, 0, 0.0f, 1.0f);
    MovieSequenceDesc cut = seq(2u, MOVIE_SEQUENCE_CUT_SCENE, 0.0f, 1.0f);
    MovieSequenceDesc no_abort = seq(3u, MOVIE_SEQUENCE_NO_ABORT, 0.0f, 1.0f);
    playback_start(&playback, &r);
    playback.hooks.procedural_get = procedural_get;
    playback.hooks.procedural_set = procedural_set;
    r.procedural = 1;
    ASSERT_TRUE(movie_playback_play(&playback, &plain, false, NAN, NAN));
    ASSERT_EQ(r.procedural, 0);
    ASSERT_STR_EQ(r.log, "P0;on1;START1;");
    ASSERT_FALSE(movie_playback_play(&playback, &plain, false, NAN, NAN));
    ASSERT_STR_EQ(r.log, "P0;on1;START1;");
    ASSERT_EQ(playback.procedural_animation, 1);
    ASSERT_TRUE(movie_playback_stop(&playback, 1u));
    ASSERT_EQ(r.procedural, 1);
    ASSERT_STR_EQ(r.log, "P0;on1;START1;A1@1s;off1;STOP1;P1;");
    playback.no_cutscenes = true;
    r.log[0] = '\0';
    ASSERT_FALSE(movie_playback_play(&playback, &cut, false, NAN, NAN));
    ASSERT_EQ(r.procedural, 0);
    ASSERT_STR_EQ(r.log, "P0;");
    ASSERT_FALSE(movie_playback_stop(&playback, 2u));
    ASSERT_EQ(r.procedural, 1);
    ASSERT_STR_EQ(r.log, "P0;P1;");
    playback.no_cutscenes = false;
    r.log[0] = '\0';
    ASSERT_TRUE(movie_playback_play(&playback, &no_abort, false, NAN, NAN));
    ASSERT_FALSE(movie_playback_abort(&playback, 3u, false));
    ASSERT_EQ(r.procedural, 0);
    ASSERT_STR_EQ(r.log, "P0;on3;START3;");
    ASSERT_TRUE(movie_playback_stop(&playback, 3u));
}

/* Update with a frame start time: non-editor zero-dt calls at the same time
 * are skipped, a new time runs, and the editor never deduplicates. */
TEST(zero_dt_is_deduplicated_only_outside_the_editor) {
    static MoviePlayback playback;
    Recorder r;
    MovieSequenceDesc s = seq(1u, 0, 0.0f, 1.0f);
    playback_start(&playback, &r);
    ASSERT_TRUE(movie_playback_play(&playback, &s, false, NAN, NAN));
    r.log[0] = '\0';
    movie_playback_update_at(&playback, 0.0f, 10.0, false);
    movie_playback_update_at(&playback, 0.0f, 10.0, false);
    ASSERT_STR_EQ(r.log, "A1@0;");
    movie_playback_update_at(&playback, 0.0f, 11.0, false);
    ASSERT_STR_EQ(r.log, "A1@0;A1@0;");
    movie_playback_update_at(&playback, 0.0f, 11.0, true);
    ASSERT_STR_EQ(r.log, "A1@0;A1@0;A1@0;");
    movie_playback_update_at(&playback, 0.5f, 11.0, false);
    movie_playback_update_at(&playback, 0.5f, 11.0, false);
    ASSERT_STR_EQ(r.log, "A1@0;A1@0;A1@0;A1@0;A1@0.5;");
}

static void cutscene_begin(void *user, u32 sequence, bool reset_fx) {
    char line[32];
    (void)sequence;
    snprintf(line, sizeof(line), "B%d;", reset_fx ? 1 : 0);
    rec((Recorder *)user, line);
}
static void cutscene_end(void *user, u32 sequence) {
    (void)sequence;
    rec((Recorder *)user, "E;");
}

/* Editor-paused play and stop suppress the view callbacks. Pause ends every
 * playing cut-scene, resume restarts them only when allowed, and stopping
 * while paused does not end again. */
TEST(pause_and_resume_cutscenes_control_view_callbacks) {
    static MoviePlayback playback;
    Recorder r;
    MovieSequenceDesc first = seq(1u, MOVIE_SEQUENCE_CUT_SCENE, 0.0f, 1.0f);
    MovieSequenceDesc second = seq(2u, MOVIE_SEQUENCE_CUT_SCENE, 0.0f, 1.0f);
    playback_start(&playback, &r);
    playback.hooks.cutscene_begin = cutscene_begin;
    playback.hooks.cutscene_end = cutscene_end;
    movie_playback_set_editor(&playback, true);
    ASSERT_TRUE(movie_playback_play(&playback, &first, false, NAN, NAN));
    ASSERT_STR_EQ(r.log, "B0;on1;START1;");
    r.log[0] = '\0';
    movie_playback_pause_cutscenes(&playback);
    ASSERT_STR_EQ(r.log, "E;");
    r.log[0] = '\0';
    ASSERT_TRUE(movie_playback_play(&playback, &second, false, NAN, NAN));
    ASSERT_STR_EQ(r.log, "on2;START2;");
    r.log[0] = '\0';
    ASSERT_TRUE(movie_playback_stop(&playback, 2u));
    ASSERT_STR_EQ(r.log, "A2@1s;off2;STOP2;");
    r.log[0] = '\0';
    movie_playback_resume_cutscenes(&playback);
    ASSERT_STR_EQ(r.log, "B1;");
    r.log[0] = '\0';
    ASSERT_TRUE(movie_playback_stop(&playback, 1u));
    ASSERT_STR_EQ(r.log, "A1@1s;off1;E;STOP1;");
    movie_playback_pause_cutscenes(&playback);
    playback.no_cutscenes = true;
    r.log[0] = '\0';
    movie_playback_resume_cutscenes(&playback);
    ASSERT_STR_EQ(r.log, "");
    ASSERT_TRUE(playback.cutscenes_paused_in_editor);
}

TEST_MAIN_BEGIN()
    RUN_TEST(update_animates_then_advances_and_stops_at_the_end);
    RUN_TEST(loop_and_constant_out_of_range);
    RUN_TEST(tracked_sequences_stay_past_the_end);
    RUN_TEST(stop_behaviour_and_abort);
    RUN_TEST(pause_and_seek);
    RUN_TEST(no_cutscenes_refuses_and_stops_cut_scenes);
    RUN_TEST(stop_all_and_invalid_input);
    RUN_TEST(a_sequence_played_from_animate_runs_in_the_same_update);
    RUN_TEST(a_sequence_stopped_from_animate_leaves_the_pass_intact);
    RUN_TEST(a_sequence_stopping_itself_from_animate_is_safe);
    RUN_TEST(a_sequence_replacing_itself_from_animate_keeps_the_next_one);
    RUN_TEST(still_update_is_editor_only_and_covers_playing_sequences);
    RUN_TEST(play_and_stop_drive_the_procedural_animation_cvar);
    RUN_TEST(zero_dt_is_deduplicated_only_outside_the_editor);
    RUN_TEST(pause_and_resume_cutscenes_control_view_callbacks);
TEST_MAIN_END()
