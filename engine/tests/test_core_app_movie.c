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
    ASSERT_EQ(core_app_movie_create("<Sequence><Nodes><Node Type=\"9\"/></Nodes></Sequence>",
                                    strlen("<Sequence><Nodes><Node Type=\"9\"/></Nodes></Sequence>"),
                                    &movie, error, sizeof(error)),
              BREAK_RUNTIME_INVALID);
    ASSERT_STR_EQ(error, "sequence 1: node Type 9");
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

/* ---- a sequence library: the director's Sequence track plays sub-sequences ---- */

/* "main" (CUT_SCENE | NO_AI = 136, 0..3) has a director whose Sequence
 * track plays "sub" at 0.5 and an empty key at 2 (which stops it). "sub"
 * (flags given, 0..10) moves the Chaser along x from 0 to 10. A third
 * sequence is never played. */
static char g_library[2048];
static const char *library_text(i32 sub_flags) {
    (void)snprintf(g_library, sizeof(g_library),
        "<Level><SequenceData>"
        "<Sequence Name=\"main\" Flags=\"136\" StartTime=\"0\" EndTime=\"3\"><Nodes>"
        "<Node Id=\"1\" Type=\"2\" Name=\"Director\">"
        "<Track ParamId=\"13\" Type=\"18\"><Key time=\"0.5\" node=\"Sub\"/>"
        "<Key time=\"2\" node=\"\"/></Track></Node></Nodes></Sequence>"
        "<Sequence Name=\"sub\" Flags=\"%d\" StartTime=\"0\" EndTime=\"10\"><Nodes>"
        "<Node Id=\"1\" Type=\"1\" Name=\"Chaser\" Pos=\"0,0,7\">"
        "<Track ParamId=\"1\" Type=\"5\">"
        "<NewSubTrack><Key time=\"0\" value=\"0,0\" ds=\"0,0\" dd=\"0,0\"/>"
        "<Key time=\"10\" value=\"10,10\" ds=\"0,0\" dd=\"0,0\"/></NewSubTrack>"
        "<NewSubTrack/><NewSubTrack defaultValue=\"0,7\"/></Track></Node></Nodes></Sequence>"
        "<Sequence Name=\"unused\" StartTime=\"0\" EndTime=\"1\"><Nodes>"
        "<Node Id=\"1\" Type=\"1\" Name=\"Chaser\" Pos=\"50,0,50\"/></Nodes></Sequence>"
        "</SequenceData></Level>",
        (int)sub_flags);
    return g_library;
}

/* --movie plays the first sequence of the library. Its director plays the
 * sub-sequence at 0.5 (found case-insensitively), which drives the Chaser
 * from then on; the empty key at 2 stops it. The unplayed sequence never
 * moves the Chaser. */
TEST(the_director_plays_and_stops_a_sub_sequence) {
    CoreAppMovie *movie = load(library_text(0));
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    f32 last_x = -1.0f;
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    for (u32 frame = 0u; frame < 12u; ++frame) {
        const f32 time = 0.25f * (f32)frame;
        ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
        core_app_movie_stats(movie, &stats);
        ASSERT_TRUE(stats.playing);
        if (moved[CORE_APP_MOVIE_ACTOR_CHASER]) {
            ASSERT_FLOAT_EQ(pos[CORE_APP_MOVIE_ACTOR_CHASER].e[2], 7.0f, 0.0);
            ASSERT_TRUE(pos[CORE_APP_MOVIE_ACTOR_CHASER].e[0] < 40.0f);
            ASSERT_TRUE(pos[CORE_APP_MOVIE_ACTOR_CHASER].e[0] > last_x);
            last_x = pos[CORE_APP_MOVIE_ACTOR_CHASER].e[0];
        }
        if (time < 0.5f) ASSERT_EQ(stats.playing_sequences, 1u);
        else if (time < 2.0f) ASSERT_EQ(stats.playing_sequences, 2u);
        else ASSERT_EQ(stats.playing_sequences, 1u);
    }
    /* the sub-sequence played from 0.5 to 2: its stop frame went to its
     * range end (x = 10) */
    ASSERT_FLOAT_EQ(last_x, 10.0f, 1e-4);
    ASSERT_EQ(core_app_movie_update(movie, 1.0f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_FALSE(stats.playing);
    ASSERT_EQ(stats.playing_sequences, 0u);
    core_app_movie_destroy(movie);
}

static i32 flags_at(CoreAppMovie *movie, u32 frames) {
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    for (u32 i = 0u; i < frames; ++i) {
        if (core_app_movie_update(movie, 0.25f, pos, moved) != BREAK_RUNTIME_OK) return -1;
    }
    core_app_movie_stats(movie, &stats);
    return stats.cut_scene_flags;
}

/* A cut-scene sub-sequence begins its cut scene with its flags merged with
 * the parent's (GetCutSceneFlags) and ends it with only its own flags that
 * the parent does not have (GetCutSceneFlags(true)): a NO_TRIGGERS child
 * adds NO_TRIGGERS while it plays; a child with NO_AI too leaves NO_AI on
 * when it ends, because the parent still holds it. */
TEST(sub_sequence_cut_scene_flags_merge_with_the_parent) {
    const i32 no_ai = MOVIE_SEQUENCE_NO_AI;
    const i32 no_triggers = MOVIE_SEQUENCE_NO_TRIGGERS;
    const i32 cut = MOVIE_SEQUENCE_CUT_SCENE;
    CoreAppMovie *movie = load(library_text(cut | no_triggers));
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(flags_at(movie, 1u), no_ai);
    ASSERT_EQ(flags_at(movie, 2u), no_ai | no_triggers);
    ASSERT_EQ(flags_at(movie, 6u), no_ai);
    ASSERT_EQ(flags_at(movie, 6u), 0);
    core_app_movie_destroy(movie);
    movie = load(library_text(cut | no_ai | no_triggers));
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(flags_at(movie, 3u), no_ai | no_triggers);
    ASSERT_EQ(flags_at(movie, 6u), no_ai);
    core_app_movie_destroy(movie);
    /* a plain (not CUT_SCENE) sub-sequence adds no flags */
    movie = load(library_text(no_triggers));
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(flags_at(movie, 3u), no_ai);
    core_app_movie_destroy(movie);
}

/* Stopping the main sequence resets its director, which stops the
 * sub-sequence (CAnimSceneNode::Reset), ending both cut scenes. */
TEST(stopping_the_main_sequence_stops_its_sub_sequence) {
    CoreAppMovie *movie =
        load(library_text(MOVIE_SEQUENCE_CUT_SCENE | MOVIE_SEQUENCE_NO_TRIGGERS));
    CoreAppMovieStats stats;
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(flags_at(movie, 4u), MOVIE_SEQUENCE_NO_AI | MOVIE_SEQUENCE_NO_TRIGGERS);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.playing_sequences, 2u);
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.playing_sequences, 0u);
    ASSERT_EQ(stats.cut_scene_flags, 0);
    ASSERT_FALSE(stats.playing);
    core_app_movie_destroy(movie);
}

/* Entities are looked up by name across the library: a camera node named
 * like a node of another sequence is the same entity, and the first
 * sequence keeps the ids it had alone (node index + 1). */
TEST(entity_ids_are_shared_by_name_across_sequences) {
    static const char text[] =
        "<L><SequenceData>"
        "<Sequence Name=\"a\" EndTime=\"2\"><Nodes>"
        "<Node Id=\"1\" Type=\"1\" Name=\"Chaser\"/>"
        "<Node Id=\"2\" Type=\"3\" Name=\"shot\" Pos=\"1,2,3\"/>"
        "<Node Id=\"3\" Type=\"2\" Name=\"Director\">"
        "<Track ParamId=\"6\" Type=\"9\"><Key time=\"0\" node=\"far\"/></Track></Node>"
        "</Nodes></Sequence>"
        "<Sequence Name=\"b\" EndTime=\"2\"><Nodes>"
        "<Node Id=\"1\" Type=\"3\" Name=\"far\" Pos=\"9,9,9\"/>"
        "<Node Id=\"2\" Type=\"3\" Name=\"shot\" Pos=\"5,5,5\"/>"
        "</Nodes></Sequence></SequenceData></L>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    /* "far" is node 0 of the second sequence: 64 + 1 */
    ASSERT_EQ(stats.camera_entity, MOVIE_XML_MAX_NODES + 1u);
    core_app_movie_destroy(movie);
}

/* A sub-sequence is played tracked: past its own end it stays in the
 * playing list (not animated, not stopped) until the director stops it, so
 * the director does not play it again. */
TEST(a_sub_sequence_stays_playing_past_its_end_until_stopped) {
    static const char text[] =
        "<L><SequenceData>"
        "<Sequence Name=\"main\" EndTime=\"3\"><Nodes><Node Id=\"1\" Type=\"2\" Name=\"D\">"
        "<Track ParamId=\"13\" Type=\"18\"><Key time=\"0\" node=\"short\"/>"
        "<Key time=\"2\" node=\"\"/></Track></Node></Nodes></Sequence>"
        "<Sequence Name=\"short\" EndTime=\"0.5\"><Nodes>"
        "<Node Id=\"1\" Type=\"1\" Name=\"Chaser\"><Track ParamId=\"1\" Type=\"5\">"
        "<NewSubTrack><Key time=\"0\" value=\"0,0\" ds=\"0,0\" dd=\"0,0\"/>"
        "<Key time=\"0.5\" value=\"0.5,1\" ds=\"0,0\" dd=\"0,0\"/></NewSubTrack>"
        "<NewSubTrack/><NewSubTrack/></Track></Node></Nodes></Sequence>"
        "</SequenceData></L>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    u32 moves = 0u;
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    for (u32 frame = 0u; frame < 8u; ++frame) {
        ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
        core_app_movie_stats(movie, &stats);
        if (moved[CORE_APP_MOVIE_ACTOR_CHASER]) moves++;
        if (frame >= 1u) ASSERT_EQ(stats.playing_sequences, 2u);
    }
    /* frames at 0.25 and 0.5 move it (the first one after the start reports
     * too); past 0.5 it is neither animated nor restarted */
    ASSERT_TRUE(moves <= 3u);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.playing_sequences, 1u);
    core_app_movie_destroy(movie);
}

/* Playing the sequence again reports its actors again on the first frame,
 * even where they stand where they stood. */
TEST(a_restarted_sequence_reports_its_actors_again) {
    static const char text[] =
        "<Sequence EndTime=\"0.5\"><Nodes><Node Id=\"1\" Type=\"1\" Name=\"Chaser\""
        " Pos=\"3,0,4\"/></Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    for (u32 run = 0u; run < 2u; ++run) {
        ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
        ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
        ASSERT_TRUE(moved[CORE_APP_MOVIE_ACTOR_CHASER]);
        ASSERT_FLOAT_EQ(pos[CORE_APP_MOVIE_ACTOR_CHASER].e[0], 3.0f, 0.0);
        ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
        ASSERT_FALSE(moved[CORE_APP_MOVIE_ACTOR_CHASER]);
        ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    }
    core_app_movie_destroy(movie);
}

/* The Sequence key's duration is the sub-sequence's range length, which a
 * looping Sequence track wraps on: keys "" at 0 and "sub" (length 2) at 0.5
 * wrap at 2.5, so "sub" plays from 0.5 until the wrap back to the empty
 * key stops it. */
TEST(a_looping_sequence_track_wraps_on_the_sub_sequence_length) {
    static const char text[] =
        "<L><SequenceData>"
        "<Sequence Name=\"main\" EndTime=\"4\"><Nodes><Node Id=\"1\" Type=\"2\" Name=\"D\">"
        "<Track ParamId=\"13\" Type=\"18\" Flags=\"4\"><Key time=\"0\" node=\"\"/>"
        "<Key time=\"0.5\" node=\"sub\"/></Track></Node></Nodes></Sequence>"
        "<Sequence Name=\"sub\" EndTime=\"2\"/>"
        "</SequenceData></L>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    for (u32 frame = 0u; frame <= 11u; ++frame) {
        const f32 time = 0.25f * (f32)frame;
        ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
        core_app_movie_stats(movie, &stats);
        if (time < 0.5f) ASSERT_EQ(stats.playing_sequences, 1u);
        else if (time < 2.5f) ASSERT_EQ(stats.playing_sequences, 2u);
        else ASSERT_EQ(stats.playing_sequences, 1u);
    }
    core_app_movie_destroy(movie);
}

/* The director replays a sub-sequence whose key holds once it is no longer
 * playing: "sub" is stopped by a second director's key and then played
 * again on the next frame by the first director's still-active key. */
TEST(a_sub_sequence_stopped_elsewhere_is_played_again) {
    static const char text[] =
        "<L><SequenceData>"
        "<Sequence Name=\"main\" EndTime=\"3\"><Nodes>"
        "<Node Id=\"1\" Type=\"2\" Name=\"D\"><Track ParamId=\"13\" Type=\"18\">"
        "<Key time=\"0\" node=\"sub\"/></Track></Node>"
        "<Node Id=\"2\" Type=\"2\" Name=\"E\"><Track ParamId=\"13\" Type=\"18\">"
        "<Key time=\"0\" node=\"\"/><Key time=\"0.5\" node=\"sub\" donotstop=\"1\"/>"
        "<Key time=\"0.75\" node=\"\"/></Track></Node>"
        "</Nodes></Sequence>"
        "<Sequence Name=\"sub\" Flags=\"8\" EndTime=\"10\"/>"
        "</SequenceData></L>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    /* 0: D plays sub. 0.5: E's key names sub, which is already playing (its
     * play is ignored). 0.75: E's empty key stops E's previous key, sub. */
    for (u32 frame = 0u; frame < 3u; ++frame) {
        ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
        core_app_movie_stats(movie, &stats);
        ASSERT_EQ(stats.playing_sequences, 2u);
    }
    /* frame at 0.75: E stops sub after D animated, so sub is not playing
     * at the end of this frame */
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.playing_sequences, 1u);
    ASSERT_EQ(stats.cut_scene_flags, 0);
    /* frame at 1: D's key still holds and sub is not playing: played again */
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.playing_sequences, 2u);
    core_app_movie_destroy(movie);
}

/* Each run of the main sequence links the sub-sequence to it again and the
 * end of both cut scenes clears every flag. */
TEST(the_parent_link_ends_with_the_cut_scene) {
    CoreAppMovie *movie =
        load(library_text(MOVIE_SEQUENCE_CUT_SCENE | MOVIE_SEQUENCE_NO_TRIGGERS));
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(flags_at(movie, 3u), MOVIE_SEQUENCE_NO_AI | MOVIE_SEQUENCE_NO_TRIGGERS);
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(flags_at(movie, 1u), 0);
    /* play main again: the sub-sequence is a child of main again, and when
     * main ends first (stop), both sets are cleared */
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(flags_at(movie, 3u), MOVIE_SEQUENCE_NO_AI | MOVIE_SEQUENCE_NO_TRIGGERS);
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(flags_at(movie, 1u), 0);
    core_app_movie_destroy(movie);
}

/* A console variable node in a core_app sequence goes through the hooks the
 * host sets with core_app_movie_set_cvar_hooks; it reads the variable when
 * the hooks are set (the node's SetName), then sets it while it plays. */
typedef struct FakeConsole {
    f32 fog;
    u32 sets;
} FakeConsole;

static bool fake_get(void *user, const char *name, f32 *out) {
    if (strcmp(name, "r_fog") != 0) return false;
    *out = ((FakeConsole *)user)->fog;
    return true;
}

static bool fake_set(void *user, const char *name, f32 value) {
    if (strcmp(name, "r_fog") != 0) return false;
    ((FakeConsole *)user)->fog = value;
    ((FakeConsole *)user)->sets++;
    return true;
}

TEST(a_cvar_node_sets_the_host_console_variable) {
    static const char text[] =
        "<Sequence EndTime=\"2\"><Nodes><Node Id=\"1\" Type=\"4\" Name=\"r_fog\">"
        "<Track ParamId=\"19\" Type=\"4\"><Key time=\"0\" value=\"0,1\" ds=\"0,0\" dd=\"0,0\"/>"
        "<Key time=\"1\" value=\"1,1\" ds=\"0,0\" dd=\"0,0\"/>"
        "<Key time=\"2\" value=\"2,0\" ds=\"0,0\" dd=\"0,0\"/></Track></Node>"
        "</Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    FakeConsole console = {1.0f, 0u};
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    core_app_movie_set_cvar_hooks(movie, &console, fake_get, fake_set);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    /* the node starts from the variable's 1, so the first key (1) sets
     * nothing */
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    ASSERT_EQ(console.sets, 0u);
    /* 0.5 and 1 are still on the flat first segment; 1.5 is past it */
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    ASSERT_TRUE(console.sets >= 1u);
    ASSERT_TRUE(console.fog < 1.0f);
    ASSERT_EQ(core_app_movie_update(movie, 1.0f, pos, moved), BREAK_RUNTIME_OK);
    /* the stop frame at the end sets 0 */
    ASSERT_FLOAT_EQ(console.fog, 0.0f, 1e-6);
    core_app_movie_set_cvar_hooks(NULL, NULL, NULL, NULL);
    core_app_movie_destroy(movie);
}

/* A sequence's event node triggers track events: core_app counts them in
 * the stats (track_events) and keeps the last one, for the trace. */
TEST(the_event_node_triggers_track_events_in_core_app) {
    static const char text[] =
        "<Sequence EndTime=\"2\"><Nodes><Node Id=\"1\" Type=\"7\" Name=\"E\">"
        "<Track ParamId=\"22\" Type=\"17\"><Key time=\"0.5\" event=\"gate\" eventValue=\"up\"/>"
        "<Key time=\"1\" event=\"gate\" eventValue=\"down\"/></Track></Node></Nodes>"
        "<Events><Event Name=\"gate\"/></Events></Sequence>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.track_events, 0u);
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.track_events, 1u);
    ASSERT_STR_EQ(stats.last_track_event, "gate");
    ASSERT_STR_EQ(stats.last_track_event_value, "up");
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.track_events, 2u);
    ASSERT_STR_EQ(stats.last_track_event_value, "down");
    core_app_movie_destroy(movie);
}

/* An entity node's Noise track moves its actor through core_app (the
 * reference noise table, seeded 5489): the Chaser leaves its node position
 * frame by frame, and two runs give the same positions. */
TEST(the_entity_noise_track_moves_the_actor) {
    static const char text[] =
        "<Sequence EndTime=\"2\"><Nodes><Node Id=\"1\" Type=\"1\" Name=\"Chaser\" Pos=\"4,0,5\">"
        "<Track ParamId=\"35\" Type=\"23\"><NewSubTrack defaultValue=\"0,0.5\">"
        "<Key time=\"0\" value=\"0,0.5\" ds=\"0,0\" dd=\"0,0\"/></NewSubTrack>"
        "<NewSubTrack defaultValue=\"0,3\"/><NewSubTrack/><NewSubTrack/></Track></Node>"
        "</Nodes></Sequence>";
    f32 xs[2][6];
    for (u32 run = 0u; run < 2u; ++run) {
        CoreAppMovie *movie = load(text);
        Vec3 pos[3];
        bool moved[3];
        ASSERT_NOT_NULL(movie);
        ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
        for (u32 i = 0u; i < 6u; ++i) {
            ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
            ASSERT_TRUE(moved[CORE_APP_MOVIE_ACTOR_CHASER]);
            xs[run][i] = pos[CORE_APP_MOVIE_ACTOR_CHASER].e[0];
        }
        core_app_movie_destroy(movie);
    }
    for (u32 i = 0u; i < 6u; ++i) ASSERT_FLOAT_EQ(xs[0][i], xs[1][i], 0.0);
    ASSERT_TRUE(fabsf(xs[0][5] - 4.0f) > 1e-3f);
}

/* A LookAt track on the Chaser node names its look target: core_app finds
 * it across the library (entity id) and reports it per actor with the
 * bone set's last blend weight; before the first key there is none. */
TEST(the_look_at_track_reports_the_actor_look_target) {
    static const char text[] =
        "<Sequence EndTime=\"2\"><Nodes>"
        "<Node Id=\"1\" Type=\"1\" Name=\"User\"/>"
        "<Node Id=\"2\" Type=\"1\" Name=\"Chaser\"><Track ParamId=\"21\" Type=\"16\">"
        "<Key time=\"0.5\" node=\"User\" boneSet=\"2\"/></Track></Node>"
        "</Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.look_at[CORE_APP_MOVIE_ACTOR_CHASER], 0u);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.look_at[CORE_APP_MOVIE_ACTOR_CHASER], 1u);
    ASSERT_EQ(stats.look_at_bone_set[CORE_APP_MOVIE_ACTOR_CHASER], 2);
    ASSERT_EQ(stats.look_at[CORE_APP_MOVIE_ACTOR_USER], 0u);
    core_app_movie_destroy(movie);
}

/* A Sound track on an actor node goes to core_app's movie sound hooks:
 * the stats count the sounds started and stopped and keep the last file.
 * The looping key holds until the empty key at 1, which stops it. */
TEST(the_sound_track_reaches_core_app) {
    static const char text[] =
        "<Sequence EndTime=\"2\"><Nodes><Node Id=\"1\" Type=\"1\" Name=\"Chaser\">"
        "<Track ParamId=\"7\" Type=\"11\"><Key time=\"0.5\" filename=\"growl.wav\" Loop=\"1\"/>"
        "<Key time=\"1\" filename=\"\"/></Track></Node></Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    }
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.sounds_started, 1u);
    ASSERT_EQ(stats.sounds_stopped, 0u);
    ASSERT_STR_EQ(stats.last_sound, "growl.wav");
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.sounds_stopped, 1u);
    core_app_movie_destroy(movie);
}

/* An Expression track on an actor drives its morph targets through
 * core_app: the stats count the morph starts and keep the last morph. */
TEST(the_expression_track_reaches_core_app) {
    static const char text[] =
        "<Sequence EndTime=\"2\"><Nodes><Node Id=\"1\" Type=\"1\" Name=\"User\">"
        "<Track ParamId=\"14\" Type=\"12\"><Key time=\"0.25\" name=\"smile\" amp=\"0.5\""
        " blendin=\"0.25\" hold=\"0.25\" blendout=\"0.25\"/></Track></Node></Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    /* frames at 0, 0.25, 0.5, 0.75, 1: the key spans 0.25 .. 1 */
    for (u32 i = 0u; i < 5u; ++i) {
        ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    }
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.morphs, 3u);
    ASSERT_STR_EQ(stats.last_morph, "smile");
    ASSERT_FLOAT_EQ(stats.last_morph_time, 0.5f, 1e-6);
    core_app_movie_destroy(movie);
}

/* core_app actors have no facial instance, so like the reference without
 * one a Facial Sequence track loads and plays without touching anything. */
TEST(a_facial_sequence_track_plays_without_a_facial_instance) {
    static const char text[] =
        "<Sequence EndTime=\"1\"><Nodes><Node Id=\"1\" Type=\"1\" Name=\"User\">"
        "<Track ParamId=\"20\" Type=\"15\"><Key time=\"0\" node=\"talk\"/></Track>"
        "</Node></Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
        ASSERT_FALSE(moved[0]);
    }
    core_app_movie_destroy(movie);
}

/* Character tracks report their Track View animation requests through
 * core_app: start on the track's layer, normalized seeks with the frame's
 * manual flag, and one stop at the key end. The actors' locomotion remains
 * under core_app's control; there is no animation-set duration lookup. */
TEST(the_character_track_reaches_core_app) {
    static const char text[] =
        "<Sequence EndTime=\"2\"><Nodes><Node Id=\"1\" Type=\"1\" Name=\"User\">"
        "<Track ParamId=\"10\" Type=\"10\"><Key time=\"0\" anim=\"walk\" length=\"2\""
        " blend=\"0.25\"/></Track></Node></Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    for (u32 i = 0u; i < 3u; ++i) {
        ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    }
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.character_starts, 1u);
    ASSERT_EQ(stats.character_seeks, 3u);
    ASSERT_EQ(stats.character_stops, 0u);
    ASSERT_STR_EQ(stats.last_character_animation, "walk");
    ASSERT_EQ(stats.last_character_layer, 0);
    ASSERT_FLOAT_EQ(stats.last_character_time, 0.25f, 1e-6);
    ASSERT_TRUE(stats.last_character_manual);
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.character_stops, 1u);
    core_app_movie_destroy(movie);
}

static void script_set_global(void *user, const char *name, f32 value) {
    char line[96];
    snprintf(line, sizeof(line), "global %s=%g;", name, (double)value);
    strncat((char *)user, line, 255u - strlen((char *)user));
}

static bool script_set_in_table(void *user, const char *table, const char *key, f32 value) {
    char line[96];
    snprintf(line, sizeof(line), "table %s.%s=%g;", table, key, (double)value);
    strncat((char *)user, line, 255u - strlen((char *)user));
    return true;
}

/* The host script hooks reach every ScriptVar node: a plain name is a
 * global, the first dot splits a table and its key, and an unchanged value
 * is not written again. */
TEST(script_var_nodes_reach_their_host_hooks) {
    static const char text[] =
        "<Sequence EndTime=\"1\"><Nodes>"
        "<Node Id=\"1\" Type=\"5\" Name=\"movie_speed\"><Track ParamId=\"19\" Type=\"4\">"
        "<Key time=\"0\" value=\"0,1.5\" ds=\"0,0\" dd=\"0,0\"/></Track></Node>"
        "<Node Id=\"2\" Type=\"5\" Name=\"settings.nested.deep\"><Track ParamId=\"19\" Type=\"4\">"
        "<Key time=\"0\" value=\"0,2.5\" ds=\"0,0\" dd=\"0,0\"/></Track></Node>"
        "</Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    char log[256] = "";
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    core_app_movie_set_script_hooks(movie, log, script_set_global, script_set_in_table);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    ASSERT_STR_EQ(log, "global movie_speed=1.5;table settings.nested.deep=2.5;");
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    ASSERT_STR_EQ(log, "global movie_speed=1.5;table settings.nested.deep=2.5;");
    core_app_movie_set_script_hooks(NULL, NULL, NULL, NULL);
    core_app_movie_destroy(movie);
}

/* core_app has no music system: the music key's mood and event-processing
 * state are retained exactly, and stopping the sequence re-enables events. */
TEST(music_keys_update_core_app_music_state) {
    static const char text[] =
        "<Sequence EndTime=\"1\"><Nodes><Node Id=\"1\" Type=\"2\" Name=\"Director\">"
        "<Track ParamId=\"18\" Type=\"14\"><Key time=\"0\" mood=\"calm\"/></Track>"
        "</Node></Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_FALSE(stats.music_event_processing);
    ASSERT_STR_EQ(stats.last_music_mood, "calm");
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_TRUE(stats.music_event_processing);
    core_app_movie_destroy(movie);
}

/* core_app has no variable-rate clock: Timewarp's requested scale is state
 * only, clamped to zero and restored to one on stop. */
TEST(time_warp_updates_core_app_time_scale_state) {
    static const char text[] =
        "<Sequence EndTime=\"1\"><Nodes><Node Id=\"1\" Type=\"2\" Name=\"Director\">"
        "<Track ParamId=\"36\" Type=\"4\"><Key time=\"0\" value=\"0,-0.5\" ds=\"0,0\" dd=\"0,0\"/>"
        "</Track></Node></Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    core_app_movie_stats(movie, &stats);
    ASSERT_FLOAT_EQ(stats.time_scale, 1.0f, 0.0);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_FLOAT_EQ(stats.time_scale, 0.0f, 0.0);
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_FLOAT_EQ(stats.time_scale, 1.0f, 0.0);
    core_app_movie_destroy(movie);
}

/* Capture requests are observable without an encoder: start on the key and
 * end after its duration, with format and folder retained. */
TEST(capture_keys_update_core_app_capture_state) {
    static const char text[] =
        "<Sequence EndTime=\"0.05\"><Nodes><Node Id=\"1\" Type=\"2\" Name=\"Director\">"
        "<Track ParamId=\"34\" Type=\"22\"><Key time=\"0\" format=\"jpg\" duration=\"0\""
        " folder=\"shots\" timeStep=\"0.02\"/></Track></Node></Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.016f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.capture_starts, 1u);
    ASSERT_EQ(stats.capture_ends, 0u);
    ASSERT_EQ(stats.last_capture_format, MOVIE_CAPTURE_JPG);
    ASSERT_STR_EQ(stats.last_capture_folder, "shots");
    ASSERT_EQ(core_app_movie_update(movie, 0.016f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.capture_ends, 1u);
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.capture_ends, 1u);
    core_app_movie_destroy(movie);
}

/* Scene sounds share the counted sound requests and additionally request
 * subtitles only for CUT_SCENE sequences. */
TEST(scene_sound_and_subtitles_reach_core_app) {
    static const char text[] =
        "<Sequence Flags=\"8\" EndTime=\"1\"><Nodes><Node Id=\"1\" Type=\"2\" Name=\"Director\">"
        "<Track ParamId=\"7\" Type=\"11\"><Key time=\"0\" filename=\"a.wav\"/></Track>"
        "</Node></Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.sounds_started, 1u);
    ASSERT_EQ(stats.subtitle_sounds, 1u);
    ASSERT_STR_EQ(stats.last_sound, "a.wav");
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.sounds_started, 1u);
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.sounds_stopped, 1u);
    core_app_movie_destroy(movie);
}

/* core_app is a non-editor host: a zero-dt update at the same frame start
 * does not animate the character track again. */
TEST(zero_dt_at_the_same_frame_start_does_not_animate_twice) {
    static const char text[] =
        "<Sequence EndTime=\"2\"><Nodes><Node Id=\"1\" Type=\"1\" Name=\"User\">"
        "<Track ParamId=\"10\" Type=\"10\"><Key time=\"0\" anim=\"walk\" length=\"2\"/></Track>"
        "</Node></Nodes></Sequence>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, 0.25f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.character_seeks, 1u);
    /* the first zero dt is a new frame start and runs once; the second is
     * the same frame start and is skipped */
    ASSERT_EQ(core_app_movie_update(movie, 0.0f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.character_seeks, 2u);
    ASSERT_EQ(core_app_movie_update(movie, 0.0f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.character_seeks, 2u);
    ASSERT_EQ(core_app_movie_update(movie, 0.1f, pos, moved), BREAK_RUNTIME_OK);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.character_seeks, 3u);
    core_app_movie_destroy(movie);
}

/* A library without a sequence has nothing to play: it is refused at
 * load, not handed to play, stop or update. */
TEST(an_empty_sequence_library_is_refused) {
    static const char text[] = "<L><SequenceData></SequenceData></L>";
    CoreAppMovie *movie = NULL;
    char error[96];
    ASSERT_EQ(core_app_movie_create(text, strlen(text), &movie, error, sizeof(error)),
              BREAK_RUNTIME_INVALID);
    ASSERT_TRUE(movie == NULL);
    ASSERT_STR_EQ(error, "no sequence");
}

/* "main" (CUT_SCENE | NO_AI) plays "a" (CUT_SCENE | NO_TRIGGERS) at 0
 * and keeps it playing past its own end with a donotstop key for "b";
 * main's stop then stops b only, so a keeps main as its parent. a's
 * director plays main again at 2: main and a are each other's parent, and
 * the merged flags stay finite (each sequence's bits once). */
TEST(a_parent_cycle_keeps_the_cut_scene_flags_finite) {
    static const char text[] =
        "<L><SequenceData>"
        "<Sequence Name=\"main\" Flags=\"136\" EndTime=\"1\"><Nodes>"
        "<Node Id=\"1\" Type=\"2\" Name=\"D\"><Track ParamId=\"13\" Type=\"18\">"
        "<Key time=\"0\" node=\"a\"/><Key time=\"0.5\" node=\"b\" donotstop=\"1\"/>"
        "</Track></Node></Nodes></Sequence>"
        "<Sequence Name=\"a\" Flags=\"4104\" EndTime=\"10\"><Nodes>"
        "<Node Id=\"1\" Type=\"2\" Name=\"E\"><Track ParamId=\"13\" Type=\"18\">"
        "<Key time=\"0\" node=\"\"/><Key time=\"2\" node=\"main\"/></Track></Node>"
        "</Nodes></Sequence>"
        "<Sequence Name=\"b\" EndTime=\"10\"/>"
        "</SequenceData></L>";
    CoreAppMovie *movie = load(text);
    CoreAppMovieStats stats;
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(flags_at(movie, 2u), MOVIE_SEQUENCE_NO_AI | MOVIE_SEQUENCE_NO_TRIGGERS);
    ASSERT_EQ(flags_at(movie, 4u), MOVIE_SEQUENCE_NO_TRIGGERS);
    core_app_movie_stats(movie, &stats);
    ASSERT_FALSE(stats.playing);
    ASSERT_EQ(flags_at(movie, 6u), MOVIE_SEQUENCE_NO_AI | MOVIE_SEQUENCE_NO_TRIGGERS);
    core_app_movie_stats(movie, &stats);
    ASSERT_TRUE(stats.playing);
    ASSERT_EQ(core_app_movie_stop(movie), BREAK_RUNTIME_OK);
    core_app_movie_destroy(movie);
}

/* An infinite step is refused like a negative one and leaves the clock
 * where it was: the next frame still animates. */
TEST(a_non_finite_step_is_refused) {
    CoreAppMovie *movie = load(kMovie);
    CoreAppMovieStats stats;
    Vec3 pos[3];
    bool moved[3];
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    ASSERT_EQ(core_app_movie_update(movie, INFINITY, pos, moved), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_movie_update(movie, NAN, pos, moved), BREAK_RUNTIME_INVALID);
    ASSERT_EQ(core_app_movie_update(movie, -1.0f, pos, moved), BREAK_RUNTIME_INVALID);
    core_app_movie_stats(movie, &stats);
    ASSERT_EQ(stats.frames, 0u);
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, pos, moved), BREAK_RUNTIME_OK);
    ASSERT_TRUE(moved[CORE_APP_MOVIE_ACTOR_USER]);
    core_app_movie_destroy(movie);
}

TEST(the_system_camera_adapter_roundtrips_the_active_view) {
    CoreAppMovie *movie = load("<Sequence EndTime=\"1\"><Nodes/></Sequence>");
    ASSERT_NOT_NULL(movie);
    MovieCameraFlowCamera camera;
    ASSERT_EQ(core_app_movie_get_system_camera(movie, &camera), BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(camera.direction.y, 1.0f, 1e-6f);
    camera.position = (MovieVec3){1.0f, 2.0f, 3.0f};
    camera.ypr = (MovieVec3){0.4f, -0.3f, 0.7f};
    ASSERT_EQ(core_app_movie_set_system_camera(movie, &camera), BREAK_RUNTIME_OK);
    MovieCameraFlowCamera actual;
    ASSERT_EQ(core_app_movie_get_system_camera(movie, &actual), BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(actual.position.x, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(actual.position.y, 2.0f, 0.0f);
    ASSERT_FLOAT_EQ(actual.position.z, 3.0f, 0.0f);
    ASSERT_FLOAT_EQ(actual.ypr.x, 0.4f, 2e-5f);
    ASSERT_FLOAT_EQ(actual.ypr.y, -0.3f, 2e-5f);
    ASSERT_FLOAT_EQ(actual.ypr.z, 0.7f, 2e-5f);
    MovieCameraMat3 matrix = movie_camera_orientation_ypr(camera.ypr);
    ASSERT_FLOAT_EQ(actual.direction.x, matrix.m[0][1], 2e-5f);
    ASSERT_FLOAT_EQ(actual.direction.y, matrix.m[1][1], 2e-5f);
    ASSERT_FLOAT_EQ(actual.direction.z, matrix.m[2][1], 2e-5f);
    CoreAppMovieCamera output;
    ASSERT_EQ(core_app_movie_camera(movie, 0.0f, vec3(0, 0, 0), vec3(0, 0, 1), &output),
              BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(output.eye.e[0], 1.0f, 2e-5f);
    ASSERT_FLOAT_EQ(output.forward.e[0], matrix.m[0][1], 2e-5f);
    core_app_movie_destroy(movie);
}

TEST(the_system_camera_adapter_uses_the_sequence_view_not_the_follow_view) {
    CoreAppMovie *movie = load(kMovie);
    ASSERT_NOT_NULL(movie);
    ASSERT_EQ(core_app_movie_play(movie), BREAK_RUNTIME_OK);
    Vec3 positions[3];
    bool moved[3];
    ASSERT_EQ(core_app_movie_update(movie, 0.5f, positions, moved), BREAK_RUNTIME_OK);
    CoreAppMovieCamera output;
    ASSERT_EQ(core_app_movie_camera(movie, 0.0f, vec3(0, 0, 0), vec3(0, 0, 1), &output),
              BREAK_RUNTIME_OK);
    MovieViewSystem *views = core_app_movie_view_system(movie);
    MovieView *follow = movie_view_system_view(views, core_app_movie_user_view_id(movie));
    const MovieVec3 follow_position = follow->params.position;
    MovieCameraFlowCamera camera;
    ASSERT_EQ(core_app_movie_get_system_camera(movie, &camera), BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(camera.position.x, 10.0f, 2e-5f);
    ASSERT_FLOAT_EQ(camera.position.z, 20.0f, 2e-5f);
    camera.position = (MovieVec3){30.0f, 40.0f, 50.0f};
    ASSERT_EQ(core_app_movie_set_system_camera(movie, &camera), BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(follow->params.position.x, follow_position.x, 0.0f);
    ASSERT_FLOAT_EQ(follow->params.position.y, follow_position.y, 0.0f);
    ASSERT_FLOAT_EQ(follow->params.position.z, follow_position.z, 0.0f);
    ASSERT_EQ(core_app_movie_get_system_camera(movie, &camera), BREAK_RUNTIME_OK);
    ASSERT_FLOAT_EQ(camera.position.x, 30.0f, 0.0f);
    core_app_movie_destroy(movie);
}

TEST(the_system_camera_override_preserves_view_shake) {
    CoreAppMovie *movie = load("<Sequence EndTime=\"1\"><Nodes/></Sequence>");
    ASSERT_NOT_NULL(movie);
    MovieCameraFlowCamera camera;
    ASSERT_EQ(core_app_movie_get_system_camera(movie, &camera), BREAK_RUNTIME_OK);
    camera.position = (MovieVec3){1.0f, 2.0f, 3.0f};
    camera.ypr = (MovieVec3){0.4f, -0.3f, 0.7f};
    ASSERT_EQ(core_app_movie_set_system_camera(movie, &camera), BREAK_RUNTIME_OK);
    MovieViewSystem *views = core_app_movie_view_system(movie);
    const u32 follow = core_app_movie_user_view_id(movie);
    movie_view_set_view_shake(views, follow, (MovieVec3){0.01f, 0.0f, 0.0f},
        (MovieVec3){0.1f, 0.2f, 0.3f}, 1.0f, 0.1f, 0.0f, 7, false, false, false);
    CoreAppMovieCamera output;
    ASSERT_EQ(core_app_movie_camera(movie, 1.0f / 60.0f, vec3(0, 0, 0), vec3(0, 0, 1), &output),
              BREAK_RUNTIME_OK);
    MovieView *view = movie_view_system_view(views, follow);
    ASSERT_FLOAT_EQ(output.eye.e[0], 1.0f + view->params.current_shake_shift.x, 2e-5f);
    ASSERT_FLOAT_EQ(output.eye.e[1], 2.0f + view->params.current_shake_shift.y, 2e-5f);
    ASSERT_FLOAT_EQ(output.eye.e[2], 3.0f + view->params.current_shake_shift.z, 2e-5f);
    const MovieCameraMat3 matrix = movie_camera_orientation_ypr(camera.ypr);
    const MovieQuat expected_q = movie_camera_quat_normalize_safe(
        movie_camera_quat_mul(movie_camera_quat_from_matrix(&matrix),
                              view->params.current_shake_quat));
    const Quat engine_q = BREAK_AGG(Quat){{expected_q.x, expected_q.y, expected_q.z, expected_q.w}};
    const Vec3 expected_forward = vec3_normalize(quat_rotate_vec3(engine_q, vec3(0.0f, 1.0f, 0.0f)));
    ASSERT_FLOAT_EQ(output.forward.e[0], expected_forward.e[0], 2e-5f);
    ASSERT_FLOAT_EQ(output.forward.e[1], expected_forward.e[1], 2e-5f);
    ASSERT_FLOAT_EQ(output.forward.e[2], expected_forward.e[2], 2e-5f);
    const f32 dx = output.forward.e[0] - matrix.m[0][1];
    const f32 dy = output.forward.e[1] - matrix.m[1][1];
    const f32 dz = output.forward.e[2] - matrix.m[2][1];
    ASSERT_TRUE(dx * dx + dy * dy + dz * dz > 1e-8);
    core_app_movie_destroy(movie);
}

TEST_MAIN_BEGIN()
    RUN_TEST(an_empty_sequence_library_is_refused);
    RUN_TEST(a_parent_cycle_keeps_the_cut_scene_flags_finite);
    RUN_TEST(a_non_finite_step_is_refused);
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
    RUN_TEST(the_director_plays_and_stops_a_sub_sequence);
    RUN_TEST(sub_sequence_cut_scene_flags_merge_with_the_parent);
    RUN_TEST(stopping_the_main_sequence_stops_its_sub_sequence);
    RUN_TEST(entity_ids_are_shared_by_name_across_sequences);
    RUN_TEST(a_sub_sequence_stays_playing_past_its_end_until_stopped);
    RUN_TEST(a_restarted_sequence_reports_its_actors_again);
    RUN_TEST(a_looping_sequence_track_wraps_on_the_sub_sequence_length);
    RUN_TEST(a_sub_sequence_stopped_elsewhere_is_played_again);
    RUN_TEST(the_parent_link_ends_with_the_cut_scene);
    RUN_TEST(a_cvar_node_sets_the_host_console_variable);
    RUN_TEST(the_event_node_triggers_track_events_in_core_app);
    RUN_TEST(the_entity_noise_track_moves_the_actor);
    RUN_TEST(the_look_at_track_reports_the_actor_look_target);
    RUN_TEST(the_sound_track_reaches_core_app);
    RUN_TEST(the_expression_track_reaches_core_app);
    RUN_TEST(a_facial_sequence_track_plays_without_a_facial_instance);
    RUN_TEST(the_character_track_reaches_core_app);
    RUN_TEST(script_var_nodes_reach_their_host_hooks);
    RUN_TEST(music_keys_update_core_app_music_state);
    RUN_TEST(time_warp_updates_core_app_time_scale_state);
    RUN_TEST(capture_keys_update_core_app_capture_state);
    RUN_TEST(scene_sound_and_subtitles_reach_core_app);
    RUN_TEST(zero_dt_at_the_same_frame_start_does_not_animate_twice);
    RUN_TEST(the_system_camera_adapter_roundtrips_the_active_view);
    RUN_TEST(the_system_camera_adapter_uses_the_sequence_view_not_the_follow_view);
    RUN_TEST(the_system_camera_override_preserves_view_shake);
TEST_MAIN_END()
