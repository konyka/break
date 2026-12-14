/* test_core_app_movie.c - core_app's cutscene: a reference Track View
 * sequence driving the User and Chaser nodes and replacing the follow
 * camera with its director camera while it plays. */

#include "test_framework.h"

#include <core_app_movie.h>
#include <stdio.h>
#include <string.h>

/* An entity node named User moving +x from 0 to 4 over 0..2, one named
 * Chaser moving +x to 7 at z = 9 (the empty z sub-track's default; an
 * empty sub-track gives its default, 0 unless set), a camera node "shot" at
 * (10, 3, 20) with a field of view of 30 degrees that the director picks at
 * 0, and a console key at 0.5. */
static const char kMovie[] =
    "<Sequence Name=\"intro\" StartTime=\"0\" EndTime=\"2\">"
    "<Nodes>"
    "<Node Id=\"1\" Type=\"1\" Name=\"User\" Pos=\"0,0,0\" Rotate=\"1,0,0,0\" Scale=\"1,1,1\">"
    " <Track ParamId=\"1\" Type=\"5\">"
    "  <NewSubTrack><Key time=\"0\" value=\"0,0\" ds=\"1,0\" dd=\"1,0\"/>"
    "   <Key time=\"2\" value=\"2,4\" ds=\"1,0\" dd=\"1,0\"/></NewSubTrack>"
    "  <NewSubTrack/><NewSubTrack/></Track>"
    "</Node>"
    "<Node Id=\"2\" Type=\"1\" Name=\"Chaser\" Pos=\"0,0,9\" Rotate=\"1,0,0,0\" Scale=\"1,1,1\">"
    " <Track ParamId=\"1\" Type=\"5\">"
    "  <NewSubTrack><Key time=\"0\" value=\"0,0\" ds=\"0,0\" dd=\"0,0\"/>"
    "   <Key time=\"2\" value=\"3,7\" ds=\"0,0\" dd=\"0,0\"/></NewSubTrack>"
    "  <NewSubTrack/><NewSubTrack defaultValue=\"0,9\"/></Track>"
    "</Node>"
    "<Node Id=\"3\" Type=\"3\" Name=\"shot\" Pos=\"10,3,20\" Rotate=\"1,0,0,0\" Scale=\"1,1,1\">"
    " <Track ParamId=\"0\" Type=\"4\" defaultValue=\"0,30\"/></Node>"
    "<Node Id=\"4\" Type=\"2\" Name=\"Director\">"
    " <Track ParamId=\"6\" Type=\"9\"><Key time=\"0\" node=\"shot\"/></Track>"
    " <Track ParamId=\"17\" Type=\"13\"><Key time=\"0.5\" command=\"r_fog 0\"/></Track>"
    "</Node>"
    "</Nodes></Sequence>";

static CoreAppMovie *load(const char *text) {
    CoreAppMovie *movie = NULL;
    char error[96];
    BreakRuntimeError result =
        core_app_movie_create(text, strlen(text), &movie, error, sizeof(error));
    if (result != BREAK_RUNTIME_OK) return NULL;
    return movie;
}

/* The User and Chaser nodes drive those actors; the director picks the
 * "shot" camera node, so the view follows that node's transform and field
 * of view. */
TEST(the_movie_drives_the_named_actors_and_its_camera) {
    CoreAppMovie *movie = load(kMovie);
    CoreAppMovieView view;
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_view(movie, &view);
    core_app_movie_stats(movie, &stats);
    ASSERT_TRUE(moved[CORE_APP_MOVIE_ACTOR_USER]);
    ASSERT_TRUE(moved[CORE_APP_MOVIE_ACTOR_CHASER]);
    ASSERT_FLOAT_EQ(pos[CORE_APP_MOVIE_ACTOR_USER].e[2], 0.0f, 0.0);
    ASSERT_FLOAT_EQ(pos[CORE_APP_MOVIE_ACTOR_CHASER].e[2], 9.0f, 0.0);
    ASSERT_FALSE(moved[0]);
    ASSERT_TRUE(stats.playing);
    /* the first update animates the time before dt (0): the console key at
     * 0.5 fires on the next one */
    ASSERT_EQ(stats.console, 0u);
    ASSERT_TRUE(view.active);
    ASSERT_FLOAT_EQ(view.eye.e[0], 10.0f, 0.0);
    ASSERT_FLOAT_EQ(view.eye.e[2], 20.0f, 0.0);
    ASSERT_FLOAT_EQ(view.fov, 30.0f * 3.14159265358979323846f / 180.0f, 1e-6);
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.console, 1u);
    ASSERT_TRUE(moved[CORE_APP_MOVIE_ACTOR_USER]);
    ASSERT_TRUE(pos[CORE_APP_MOVIE_ACTOR_USER].e[0] > 0.0f);
    ASSERT_FLOAT_EQ(pos[CORE_APP_MOVIE_ACTOR_CHASER].e[2], 9.0f, 0.0);
    core_app_movie_destroy(movie);
}

/* Past the end the sequence stops and the camera is dropped; a second play
 * starts over. */
TEST(the_camera_is_dropped_when_the_sequence_ends) {
    CoreAppMovie *movie = load(kMovie);
    CoreAppMovieView view;
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    for (u32 i = 0; i < 5u; ++i) ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_view(movie, &view);
    core_app_movie_stats(movie, &stats);
    ASSERT_FALSE(stats.playing);
    ASSERT_FALSE(view.active);
    ASSERT_FLOAT_EQ(view.fov, 0.0f, 0.0);
    ASSERT_EQ(stats.camera_entity, 0u);
    /* playing again picks the camera again */
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.0f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_view(movie, &view);
    ASSERT_TRUE(view.active);
    core_app_movie_destroy(movie);
}

TEST(malformed_and_unported_content_is_refused) {
    CoreAppMovie *movie = NULL;
    char error[128];
    ASSERT_EQ(core_app_movie_create("<Sequence><Nodes><Node Type=\"4\"/></Nodes></Sequence>",
                                    strlen("<Sequence><Nodes><Node Type=\"4\"/></Nodes></Sequence>"),
                                    &movie, error, sizeof(error)),
              BREAK_RUNTIME_INVALID);
    ASSERT_STR_EQ(error, "node Type 4");
    error[0] = '\0';
    ASSERT_EQ(core_app_movie_create("<broken", 7u, &movie, error, sizeof(error)),
              BREAK_RUNTIME_INVALID);
    ASSERT_STR_EQ(error, "malformed XML");
    ASSERT_TRUE(movie == NULL);
    ASSERT_EQ(core_app_movie_create(NULL, 0u, &movie, error, sizeof(error)),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_movie_update(NULL, 0.0f, NULL, NULL), BREAK_RUNTIME_INVALID);
    core_app_movie_destroy(NULL);
}

TEST_MAIN_BEGIN()
    RUN_TEST(the_movie_drives_the_named_actors_and_its_camera);
    RUN_TEST(the_camera_is_dropped_when_the_sequence_ends);
    RUN_TEST(malformed_and_unported_content_is_refused);
TEST_MAIN_END()
