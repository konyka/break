/* test_movie_track.c - the reference Track View discrete tracks over
 * TAnimTrack (the reference AnimTrack.h, BoolTrack.cpp, GotoTrack.cpp). */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_spline.h>
#include <movie/movie_track.h>
#include <string.h>

static MovieKey key_at(f32 time) {
    MovieKey key;
    memset(&key, 0, sizeof(key));
    key.time = time;
    return key;
}

static MovieKey event_key(f32 time, const char *name) {
    MovieKey key = key_at(time);
    strcpy(key.u.event.event, name);
    return key;
}

/* GetActiveKey: the last key at or before the time, -1 before the first;
 * keys added out of order are sorted first. */
TEST(active_key_is_the_last_key_at_or_before_time) {
    static MovieTrack track;
    MovieKey out;
    MovieKey a = event_key(2.0f, "b");
    MovieKey b = event_key(0.5f, "a");
    MovieKey c = event_key(4.0f, "c");
    movie_track_init(&track, MOVIE_KEY_EVENT);
    ASSERT_EQ(movie_track_active_key(&track, 1.0f, &out), -1);
    ASSERT_EQ(movie_track_add_key(&track, &a), 0);
    ASSERT_EQ(movie_track_add_key(&track, &b), 1);
    ASSERT_EQ(movie_track_add_key(&track, &c), 2);
    ASSERT_EQ(movie_track_active_key(&track, 0.25f, &out), -1);
    ASSERT_EQ(movie_track_active_key(&track, 0.5f, &out), 0);
    ASSERT_STR_EQ(out.u.event.event, "a");
    ASSERT_EQ(movie_track_active_key(&track, 3.0f, &out), 1);
    ASSERT_STR_EQ(out.u.event.event, "b");
    ASSERT_EQ(movie_track_active_key(&track, 9.0f, &out), 2);
    /* backwards: the search restarts from the first key */
    ASSERT_EQ(movie_track_active_key(&track, 1.0f, &out), 0);
    ASSERT_TRUE(movie_track_remove_key(&track, 0u));
    ASSERT_EQ(movie_track_active_key(&track, 1.0f, &out), -1);
}

/* With LOOP the time wraps by fmod with the last key time; going backwards
 * past the first key right after a wrap keeps the last key active (the
 * reference bTimeWrap branch). A select key's duration extends the loop. */
TEST(loop_wraps_and_keeps_the_last_key_after_a_wrap) {
    static MovieTrack track;
    MovieKey out;
    MovieKey a = event_key(1.0f, "a");
    MovieKey b = event_key(3.0f, "b");
    MovieKey s0 = key_at(1.0f);
    MovieKey s1 = key_at(3.0f);
    movie_track_init(&track, MOVIE_KEY_EVENT);
    movie_track_set_flags(&track, MOVIE_TRACK_LOOP);
    ASSERT_EQ(movie_track_add_key(&track, &a), 0);
    ASSERT_EQ(movie_track_add_key(&track, &b), 1);
    ASSERT_EQ(movie_track_active_key(&track, 2.5f, &out), 0);
    /* 3.5 wraps to 0.5: earlier than last time 2.5, before the first key */
    ASSERT_EQ(movie_track_active_key(&track, 3.5f, &out), 1);
    ASSERT_STR_EQ(out.u.event.event, "b");
    /* 3.75 wraps to 0.75: later than 0.5, no wrap, before the first key */
    ASSERT_EQ(movie_track_active_key(&track, 3.75f, &out), -1);
    ASSERT_EQ(movie_track_active_key(&track, 4.5f, &out), 0);

    movie_track_init(&track, MOVIE_KEY_SELECT);
    movie_track_set_flags(&track, MOVIE_TRACK_CYCLE);
    s1.u.select.duration = 2.0f;
    strcpy(s0.u.select.selection, "cam0");
    strcpy(s1.u.select.selection, "cam1");
    ASSERT_EQ(movie_track_add_key(&track, &s0), 0);
    ASSERT_EQ(movie_track_add_key(&track, &s1), 1);
    /* the loop ends at 3 + 2: time 4.5 is still the second key */
    ASSERT_EQ(movie_track_active_key(&track, 4.5f, &out), 1);
    ASSERT_STR_EQ(out.u.select.selection, "cam1");
    ASSERT_EQ(movie_track_active_key(&track, 6.5f, &out), 0);
}

/* CBoolTrack: true with no keys, then each key at or before the time
 * toggles it. */
TEST(bool_track_toggles_at_each_key) {
    static MovieTrack track;
    MovieKey k1 = key_at(1.0f);
    MovieKey k2 = key_at(2.0f);
    movie_track_init(&track, MOVIE_KEY_BOOL);
    ASSERT_TRUE(movie_bool_track_value(&track, 5.0f));
    ASSERT_EQ(movie_track_add_key(&track, &k2), 0);
    ASSERT_EQ(movie_track_add_key(&track, &k1), 1);
    ASSERT_TRUE(movie_bool_track_value(&track, 0.5f));
    ASSERT_FALSE(movie_bool_track_value(&track, 1.0f));
    ASSERT_FALSE(movie_bool_track_value(&track, 1.5f));
    ASSERT_TRUE(movie_bool_track_value(&track, 2.0f));
    ASSERT_TRUE(movie_bool_track_value(&track, 9.0f));
}

/* CGototTrack: default -1; the value of the last key at or before the time;
 * a set within 0.01 updates that key and keeps its flags. */
TEST(goto_track_holds_the_last_key_value) {
    static MovieTrack track;
    movie_track_init(&track, MOVIE_KEY_DISCRETE_FLOAT);
    ASSERT_FLOAT_EQ(movie_discrete_float_track_value(&track, 3.0f), -1.0f, 0.0);
    ASSERT_TRUE(movie_discrete_float_track_set_value(&track, 0.0f, 7.0f, true));
    ASSERT_FLOAT_EQ(movie_discrete_float_track_value(&track, 3.0f), 7.0f, 0.0);
    ASSERT_TRUE(movie_discrete_float_track_set_value(&track, 2.0f, 10.0f, false));
    ASSERT_TRUE(movie_discrete_float_track_set_value(&track, 1.0f, 5.0f, false));
    ASSERT_FLOAT_EQ(movie_discrete_float_track_value(&track, 0.5f), 7.0f, 0.0);
    ASSERT_FLOAT_EQ(movie_discrete_float_track_value(&track, 1.5f), 5.0f, 0.0);
    ASSERT_FLOAT_EQ(movie_discrete_float_track_value(&track, 2.0f), 10.0f, 0.0);
    {
        MovieKey flagged = *movie_track_key(&track, 0u);
        flagged.flags = 4;
        ASSERT_TRUE(movie_track_set_key(&track, 0u, &flagged));
    }
    ASSERT_TRUE(movie_discrete_float_track_set_value(&track, 1.006f, 6.0f, false));
    ASSERT_EQ(movie_track_key_count(&track), 2u);
    ASSERT_EQ(movie_track_key(&track, 0u)->flags, 4);
    ASSERT_FLOAT_EQ(movie_discrete_float_track_value(&track, 1.5f), 6.0f, 0.0);
}

/* Full tracks, unterminated strings, non-finite input and NULL fail with the
 * track unchanged. */
TEST(invalid_keys_are_refused) {
    static MovieTrack track;
    MovieKey out;
    MovieKey key = key_at(0.0f);
    MovieKey bad = key_at(0.0f);
    movie_track_init(&track, MOVIE_KEY_CONSOLE);
    memset(bad.u.command, 'x', sizeof(bad.u.command));
    ASSERT_EQ(movie_track_add_key(&track, &bad), -1);
    bad = key_at(NAN);
    ASSERT_EQ(movie_track_add_key(&track, &bad), -1);
    for (u32 i = 0u; i < MOVIE_TRACK_MAX_KEYS; ++i) {
        key.time = (f32)i;
        ASSERT_EQ(movie_track_add_key(&track, &key), (i32)i);
    }
    ASSERT_EQ(movie_track_add_key(&track, &key), -1);
    ASSERT_EQ(movie_track_key_count(&track), MOVIE_TRACK_MAX_KEYS);
    ASSERT_EQ(movie_track_active_key(&track, NAN, &out), -1);
    ASSERT_EQ(movie_track_active_key(NULL, 0.0f, &out), -1);
    ASSERT_FALSE(movie_track_remove_key(&track, MOVIE_TRACK_MAX_KEYS));
    ASSERT_FALSE(movie_discrete_float_track_set_value(&track, 0.0f, 1.0f, false));
}

/* GetKeyInfo's duration sets the LOOP end. A character key lasts
 * (length - start) / speed, a looping one (character or sound) until the
 * next key or the track's own time range end. */
TEST(character_and_sound_key_durations_set_the_loop_end) {
    static MovieTrack track;
    MovieKey out;
    MovieKey k = key_at(1.0f);
    movie_track_init(&track, MOVIE_KEY_CHARACTER);
    movie_track_set_flags(&track, MOVIE_TRACK_LOOP);
    strcpy(k.u.character.animation, "walk");
    k.u.character.duration = 3.0f;
    k.u.character.start_time = 1.0f;
    k.u.character.speed = 2.0f;
    ASSERT_EQ(movie_track_add_key(&track, &k), 0);
    /* the loop ends at 1 + (3 - 1) / 2 = 2 */
    ASSERT_EQ(movie_track_active_key(&track, 2.5f, &out), -1);
    ASSERT_EQ(movie_track_active_key(&track, 3.25f, &out), 0);

    movie_track_init(&track, MOVIE_KEY_CHARACTER);
    movie_track_set_flags(&track, MOVIE_TRACK_LOOP);
    movie_track_set_time_range(&track, 0.0f, 10.0f);
    k.u.character.loop = true;
    ASSERT_EQ(movie_track_add_key(&track, &k), 0);
    k.time = 2.0f;
    ASSERT_EQ(movie_track_add_key(&track, &k), 1);
    /* the last looping key lasts to the range end 10 */
    ASSERT_EQ(movie_track_active_key(&track, 9.5f, &out), 1);
    /* an empty animation has no duration: the loop ends at its time */
    k.u.character.animation[0] = '\0';
    ASSERT_TRUE(movie_track_set_key(&track, 1u, &k));
    ASSERT_EQ(movie_track_active_key(&track, 9.5f, &out), 0);

    movie_track_init(&track, MOVIE_KEY_SOUND);
    movie_track_set_flags(&track, MOVIE_TRACK_LOOP);
    movie_track_set_time_range(&track, 0.0f, 6.0f);
    k = key_at(2.0f);
    k.u.sound.duration = 1.0f;
    k.u.sound.loop = true;
    ASSERT_EQ(movie_track_add_key(&track, &k), 0);
    /* looping: the key lasts to 6, so 4.5 does not wrap */
    ASSERT_EQ(movie_track_active_key(&track, 4.5f, &out), 0);
    movie_track_init(&track, MOVIE_KEY_SOUND);
    movie_track_set_flags(&track, MOVIE_TRACK_LOOP);
    movie_track_set_time_range(&track, 0.0f, 6.0f);
    k.u.sound.loop = false;
    ASSERT_EQ(movie_track_add_key(&track, &k), 0);
    /* not looping: it lasts its duration, 4.5 wraps on 3 to 1.5 */
    ASSERT_EQ(movie_track_active_key(&track, 4.5f, &out), -1);
}

TEST_MAIN_BEGIN()
    RUN_TEST(active_key_is_the_last_key_at_or_before_time);
    RUN_TEST(loop_wraps_and_keeps_the_last_key_after_a_wrap);
    RUN_TEST(bool_track_toggles_at_each_key);
    RUN_TEST(goto_track_holds_the_last_key_value);
    RUN_TEST(invalid_keys_are_refused);
    RUN_TEST(character_and_sound_key_durations_set_the_loop_end);
TEST_MAIN_END()
