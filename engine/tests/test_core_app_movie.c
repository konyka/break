/* test_core_app_movie.c - core_app's cutscene: a reference Track View
 * sequence driving the User and Chaser nodes and replacing the follow
 * camera with its director camera while it plays. */

#include "test_framework.h"

#include <core_app_movie.h>
#include <stdio.h>
#include <math.h>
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

/* The follow camera core_app passes in: eye (0, 6, -10) looking at the
 * origin. */
static const Vec3 kFollowEye = {{0.0f, 6.0f, -10.0f}};
static const Vec3 kFollowTarget = {{0.0f, 0.0f, 0.0f}};

/* One view system frame; a failed call leaves view_id 0, which every
 * caller's checks reject. */
static CoreAppMovieCamera view_frame(CoreAppMovie *movie, f32 dt) {
    CoreAppMovieCamera camera;
    memset(&camera, 0, sizeof(camera));
    if (core_app_movie_camera(movie, dt, kFollowEye, kFollowTarget, &camera) != BREAK_RUNTIME_OK) {
        memset(&camera, 0, sizeof(camera));
    }
    return camera;
}

#define assert_eye(camera, x, y, z, tolerance)                                     \
    do {                                                                           \
        ASSERT_TRUE((camera)->view_id != 0u);                                      \
        ASSERT_FLOAT_EQ((camera)->eye.e[0], (x), (tolerance));                     \
        ASSERT_FLOAT_EQ((camera)->eye.e[1], (y), (tolerance));                     \
        ASSERT_FLOAT_EQ((camera)->eye.e[2], (z), (tolerance));                     \
    } while (0)

/* Without blend parameters (the PlaySequence node's defaults 0, 0, false)
 * the view system cuts to the sequence camera and back: outside the
 * sequence the follow view looks from its eye at its target, the camera
 * view takes the camera node's position and field of view. */
TEST(the_view_cuts_to_the_sequence_camera_and_back_by_default) {
    CoreAppMovie *movie = load(kMovie);
    CoreAppMovieCamera camera;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    camera = view_frame(movie, 0.1f);
    ASSERT_TRUE(camera.view_id != 0u);
    assert_eye(&camera, 0.0f, 6.0f, -10.0f, 0.0);
    ASSERT_FLOAT_EQ(camera.forward.e[0], 0.0f, 1e-6);
    ASSERT_FLOAT_EQ(camera.forward.e[1], -6.0f / sqrtf(136.0f), 1e-6);
    ASSERT_FLOAT_EQ(camera.forward.e[2], 10.0f / sqrtf(136.0f), 1e-6);
    ASSERT_FLOAT_EQ(camera.fov, 0.0f, 0.0);
    ASSERT_FALSE(camera.just_activated);
    const u32 follow_view = camera.view_id;
    ASSERT_TRUE(follow_view != 0u);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.1f, pos, moved), BREAK_RUNTIME_OK);
    camera = view_frame(movie, 0.1f);
    assert_eye(&camera, 10.0f, 3.0f, 20.0f, 0.0);
    /* the camera node's identity rotation looks along +y */
    ASSERT_FLOAT_EQ(camera.forward.e[1], 1.0f, 1e-6);
    ASSERT_FLOAT_EQ(camera.fov, 30.0f * 3.14159265358979323846f / 180.0f, 1e-6);
    ASSERT_TRUE(camera.just_activated);
    ASSERT_TRUE(camera.view_id != follow_view);
    camera = view_frame(movie, 0.1f);
    ASSERT_FALSE(camera.just_activated);
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    camera = view_frame(movie, 0.1f);
    assert_eye(&camera, 0.0f, 6.0f, -10.0f, 1e-6);
    ASSERT_EQ(camera.view_id, follow_view);
    ASSERT_TRUE(camera.just_activated);
    /* the hand-back copied the camera's params, but the follow view sets
     * its own field of view each frame (the linked object's UpdateView) */
    ASSERT_FLOAT_EQ(camera.fov, 0.0f, 0.0);
    core_app_movie_destroy(movie);
}

/* The follow view's rotation turns the camera forward (+y) onto the
 * follow direction, whichever way it points (a half turn when it is -y). */
TEST(the_follow_view_looks_at_its_target) {
    static const Vec3 targets[4] = {{{3.0f, 2.0f, -4.0f}}, {{-5.0f, 6.0f, -10.0f}},
                                    {{0.0f, -10.0f, -10.0f}}, {{0.0f, 6.0f, 2.0f}}};
    CoreAppMovie *movie = load(kMovie);
    ASSERT_NOT_NULL(movie);
    for (u32 i = 0u; i < 4u; ++i) {
        CoreAppMovieCamera camera;
        const Vec3 d = vec3_normalize(vec3_sub(targets[i], kFollowEye));
        ASSERT_EQ(core_app_movie_camera(movie, 0.1f, kFollowEye, targets[i], &camera),
                  BREAK_RUNTIME_OK);
        ASSERT_FLOAT_EQ(camera.forward.e[0], d.e[0], 1e-5);
        ASSERT_FLOAT_EQ(camera.forward.e[1], d.e[1], 1e-5);
        ASSERT_FLOAT_EQ(camera.forward.e[2], d.e[2], 1e-5);
    }
    core_app_movie_destroy(movie);
}

/* SetBlendParams(5, 10, true) with dt 0.1: the camera view starts where
 * the follow view was and closes half the gap each frame (min(1, 5 * 0.1));
 * on stop the follow view starts at the camera view's last position and
 * closes half the gap at its own default speed 5. */
TEST(blend_params_blend_into_and_out_of_the_sequence_camera) {
    CoreAppMovie *movie = load(kMovie);
    CoreAppMovieCamera camera;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    (void)view_frame(movie, 0.1f);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    core_app_movie_set_blend_params(movie, 5.0f, 10.0f, true);
    ASSERT_EQ(core_app_movie_update(movie, 0.1f, pos, moved), BREAK_RUNTIME_OK);
    camera = view_frame(movie, 0.1f);
    assert_eye(&camera, 0.0f, 6.0f, -10.0f, 1e-5);
    ASSERT_EQ(core_app_movie_update(movie, 0.1f, pos, moved), BREAK_RUNTIME_OK);
    camera = view_frame(movie, 0.1f);
    assert_eye(&camera, 5.0f, 4.5f, 5.0f, 1e-5);
    ASSERT_EQ(core_app_movie_update(movie, 0.1f, pos, moved), BREAK_RUNTIME_OK);
    camera = view_frame(movie, 0.1f);
    assert_eye(&camera, 7.5f, 3.75f, 12.5f, 1e-5);
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    camera = view_frame(movie, 0.1f);
    assert_eye(&camera, 7.5f, 3.75f, 12.5f, 1e-5);
    camera = view_frame(movie, 0.1f);
    assert_eye(&camera, 3.75f, 4.875f, 1.25f, 1e-5);
    core_app_movie_destroy(movie);
}

/* Both blend-in speeds must be positive to blend in; blending out only
 * needs PerformBlendOut. Without it the hand-back is a cut. */
TEST(blend_in_needs_both_speeds_and_blend_out_needs_the_flag) {
    CoreAppMovie *movie = load(kMovie);
    CoreAppMovieCamera camera;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    (void)view_frame(movie, 0.1f);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    core_app_movie_set_blend_params(movie, 5.0f, 0.0f, true);
    ASSERT_EQ(core_app_movie_update(movie, 0.1f, pos, moved), BREAK_RUNTIME_OK);
    camera = view_frame(movie, 0.1f);
    assert_eye(&camera, 10.0f, 3.0f, 20.0f, 0.0);
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    camera = view_frame(movie, 0.1f);
    assert_eye(&camera, 10.0f, 3.0f, 20.0f, 1e-5);
    core_app_movie_destroy(movie);
    movie = load(kMovie);
    ASSERT_NOT_NULL(movie);
    (void)view_frame(movie, 0.1f);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    core_app_movie_set_blend_params(movie, 5.0f, 10.0f, false);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(core_app_movie_update(movie, 0.1f, pos, moved), BREAK_RUNTIME_OK);
        (void)view_frame(movie, 0.1f);
    }
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    /* the reference copies the camera view's params, blend offset
     * included, into the follow view: what is left of the blend-in offset,
     * (-2.5, 0.75, -7.5), halves on top of the follow eye */
    camera = view_frame(movie, 0.1f);
    assert_eye(&camera, -1.25f, 6.375f, -13.75f, 1e-5);
    ASSERT_TRUE(camera.just_activated);
    core_app_movie_destroy(movie);
}

/* A CUT_SCENE sequence runs inside BeginCutScene / EndCutScene, whose
 * ClearCutsceneViews removes the camera view created during it: playing it
 * again creates a new view. A plain sequence keeps its camera view. */
TEST(a_cut_scene_removes_its_camera_view_when_it_ends) {
    static const char cut_scene[] =
        "<Sequence Name=\"cut\" Flags=\"8\" StartTime=\"0\" EndTime=\"1\"><Nodes>"
        "<Node Id=\"3\" Type=\"3\" Name=\"shot\" Pos=\"10,3,20\"/>"
        "<Node Id=\"4\" Type=\"2\" Name=\"Director\">"
        " <Track ParamId=\"6\" Type=\"9\"><Key time=\"0\" node=\"shot\"/></Track></Node>"
        "</Nodes></Sequence>";
    const char *texts[2] = {cut_scene, kMovie};
    for (u32 t = 0u; t < 2u; ++t) {
        CoreAppMovie *movie = load(texts[t]);
        CoreAppMovieCamera camera;
        Vec3 pos[3];
        bool moved[3];
        u32 first = 0u;
        ASSERT_NOT_NULL(movie);
        (void)view_frame(movie, 0.1f);
        for (u32 run = 0u; run < 2u; ++run) {
            ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
            ASSERT_EQ(core_app_movie_update(movie, 0.1f, pos, moved), BREAK_RUNTIME_OK);
            camera = view_frame(movie, 0.1f);
            assert_eye(&camera, 10.0f, 3.0f, 20.0f, 0.0);
            if (run == 0u) first = camera.view_id;
            else if (t == 0u) ASSERT_TRUE(camera.view_id != first);
            else ASSERT_EQ(camera.view_id, first);
            ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
            camera = view_frame(movie, 0.1f);
            assert_eye(&camera, 0.0f, 6.0f, -10.0f, 1e-6);
        }
        core_app_movie_destroy(movie);
    }
}

/* A sequence that runs past its end hands the view back too (the
 * deactivate resets the director's camera). */
TEST(the_view_is_handed_back_when_the_sequence_runs_out) {
    CoreAppMovie *movie = load(kMovie);
    CoreAppMovieCamera camera;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    (void)view_frame(movie, 0.5f);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    for (u32 i = 0u; i < 5u; ++i) {
        ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
        camera = view_frame(movie, 0.5f);
    }
    assert_eye(&camera, 0.0f, 6.0f, -10.0f, 1e-6);
    ASSERT_EQ(core_app_movie_camera(NULL, 0.1f, kFollowEye, kFollowTarget, &camera),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_movie_camera(movie, 0.1f, kFollowEye, kFollowTarget, NULL),
              BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_movie_camera(movie, -1.0f, kFollowEye, kFollowTarget, &camera),
              BREAK_RUNTIME_INVALID);
    core_app_movie_destroy(movie);
}

/* A camera node with a Shake track: the camera view's rotation follows the
 * shaken node (the same sequence without the track looks straight along
 * +y), and two runs give the same frames (the noise table is the reference
 * one, seeded 5489). */
TEST(the_camera_shake_track_shakes_the_sequence_view) {
    static const char shaking[] =
        "<Sequence StartTime=\"0\" EndTime=\"2\"><Nodes>"
        "<Node Id=\"3\" Type=\"3\" Name=\"shot\" Pos=\"10,3,20\" AmplitudeA=\"4,4,4\">"
        "<Track ParamId=\"27\" Type=\"19\"><NewSubTrack defaultValue=\"0,1\"/><NewSubTrack/>"
        "<NewSubTrack defaultValue=\"0,2\"/><NewSubTrack/></Track></Node>"
        "<Node Id=\"4\" Type=\"2\" Name=\"Director\">"
        " <Track ParamId=\"6\" Type=\"9\"><Key time=\"0\" node=\"shot\"/></Track></Node>"
        "</Nodes></Sequence>";
    f32 forward_x[2][6];
    for (u32 run = 0u; run < 2u; ++run) {
        CoreAppMovie *movie = load(shaking);
        CoreAppMovieCamera camera;
        Vec3 pos[3];
        bool moved[3];
        ASSERT_NOT_NULL(movie);
        (void)view_frame(movie, 0.1f);
        ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
        for (u32 i = 0u; i < 6u; ++i) {
            ASSERT_EQ(core_app_movie_update(movie, 0.1f, pos, moved), BREAK_RUNTIME_OK);
            camera = view_frame(movie, 0.1f);
            assert_eye(&camera, 10.0f, 3.0f, 20.0f, 0.0);
            forward_x[run][i] = camera.forward.e[0];
        }
        core_app_movie_destroy(movie);
    }
    {
        u32 moving = 0u;
        for (u32 i = 0u; i < 6u; ++i) {
            ASSERT_FLOAT_EQ(forward_x[0][i], forward_x[1][i], 0.0);
            if (fabsf(forward_x[0][i]) > 1e-3f) moving++;
            if (i > 0u && forward_x[0][i] != forward_x[0][i - 1u]) moving++;
        }
        ASSERT_TRUE(moving >= 8u);
    }
}

/* The movie camera's depth of field track sets the post effect values
 * core_app keeps (its renderer has no depth of field pass), and its
 * FocusEntity track names a node of the sequence. */
TEST(the_movie_camera_sets_depth_of_field_and_focus) {
    static const char text[] =
        "<Sequence StartTime=\"0\" EndTime=\"2\"><Nodes>"
        "<Node Id=\"1\" Type=\"1\" Name=\"Chaser\"/>"
        "<Node Id=\"3\" Type=\"3\" Name=\"shot\" Pos=\"10,3,20\">"
        "<Track ParamId=\"30\" Type=\"20\"><NewSubTrack defaultValue=\"0,8\"/>"
        "<NewSubTrack defaultValue=\"0,2\"/><NewSubTrack defaultValue=\"0,0.5\"/></Track>"
        "<Track ParamId=\"100\" Type=\"9\"><Key time=\"0.5\" node=\"Chaser\"/></Track></Node>"
        "<Node Id=\"5\" Type=\"3\" Name=\"plain\" Pos=\"0,0,0\"/>"
        "<Node Id=\"4\" Type=\"2\" Name=\"Director\">"
        " <Track ParamId=\"6\" Type=\"9\"><Key time=\"0\" node=\"shot\"/>"
        "<Key time=\"1\" node=\"plain\"/></Track></Node>"
        "</Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    /* time 0: the camera node animates before the director picks it */
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_FALSE(stats.dof_active);
    ASSERT_EQ(stats.camera_entity, 2u);
    /* time 0.25: it is the movie camera now */
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_TRUE(stats.dof_active);
    ASSERT_FLOAT_EQ(stats.dof_focus_distance, 8.0f, 0.0);
    ASSERT_FLOAT_EQ(stats.dof_focus_range, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(stats.dof_blur_amount, 0.5f, 0.0);
    ASSERT_EQ(stats.focus_entity, 0u);
    /* time 0.5: the focus key names the Chaser node (entity 1) */
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.focus_entity, 1u);
    /* time 1: the director picks the plain camera; time 1.5: the plain
     * camera has no depth of field track and sets Dof_Active 0 */
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_FALSE(stats.dof_active);
    ASSERT_EQ(stats.focus_entity, 0u);
    core_app_movie_destroy(movie);
}

TEST_MAIN_BEGIN()
    RUN_TEST(the_movie_drives_the_named_actors_and_its_camera);
    RUN_TEST(the_camera_is_dropped_when_the_sequence_ends);
    RUN_TEST(malformed_and_unported_content_is_refused);
    RUN_TEST(the_view_cuts_to_the_sequence_camera_and_back_by_default);
    RUN_TEST(the_follow_view_looks_at_its_target);
    RUN_TEST(blend_params_blend_into_and_out_of_the_sequence_camera);
    RUN_TEST(blend_in_needs_both_speeds_and_blend_out_needs_the_flag);
    RUN_TEST(a_cut_scene_removes_its_camera_view_when_it_ends);
    RUN_TEST(the_view_is_handed_back_when_the_sequence_runs_out);
    RUN_TEST(the_camera_shake_track_shakes_the_sequence_view);
    RUN_TEST(the_movie_camera_sets_depth_of_field_and_focus);
TEST_MAIN_END()
