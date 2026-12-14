/* test_movie_playback.c - the reference CMovieSystem playback (Movie.cpp). */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_playback.h>
#include <stdio.h>
#include <string.h>

typedef struct Recorder {
    char log[2048];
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

static void playback_start(MoviePlayback *playback, Recorder *r) {
    MoviePlaybackHooks hooks = {r, on_animate, on_activate, on_deactivate, on_event};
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

TEST_MAIN_BEGIN()
    RUN_TEST(update_animates_then_advances_and_stops_at_the_end);
    RUN_TEST(loop_and_constant_out_of_range);
    RUN_TEST(tracked_sequences_stay_past_the_end);
    RUN_TEST(stop_behaviour_and_abort);
    RUN_TEST(pause_and_seek);
    RUN_TEST(no_cutscenes_refuses_and_stops_cut_scenes);
    RUN_TEST(stop_all_and_invalid_input);
TEST_MAIN_END()
