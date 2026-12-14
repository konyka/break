/* test_movie_camera_node.c - the reference Track View camera node
 * (CAnimCameraNode) field of view with the director node's camera switch. */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_camera_node.h>
#include <stdio.h>
#include <string.h>

typedef struct Host {
    MovieCameraNodeSet cameras;
} Host;

static u32 find_entity(void *u, const char *name) {
    (void)u;
    if (strcmp(name, "cam_a") == 0) return 21u;
    if (strcmp(name, "cam_b") == 0) return 22u;
    return 0u;
}

static bool camera_fov(void *u, const char *name, f32 time, f32 *out) {
    return movie_camera_node_set_fov(&((Host *)u)->cameras, name, time, out);
}

static const f32 kDegToRad = 3.14159265358979323846f / 180.0f;

/* The FOV track runs from 30 to 90 degrees over 0..2 (Bezier, so the middle
 * is the track value, not 60). While cam_a is the movie camera the camera
 * node writes its FOV each frame; when the director switches to cam_b the
 * cam_a node stops writing. With no FOV track the node's own 60 is used. */
TEST(the_active_camera_node_drives_the_movie_fov) {
    static MovieCameraNode cam_a, cam_b;
    static MovieSceneNode director;
    MovieCameraNode *list[2] = {&cam_a, &cam_b};
    Host host = {{list, 2u}};
    MovieCameraParams params = {0u, 0.0f, false};
    MovieSceneNodeHooks hooks;
    MovieKey key;
    f32 mid;
    memset(&hooks, 0, sizeof(hooks));
    hooks.user = &host;
    hooks.find_entity = find_entity;
    hooks.camera_fov = camera_fov;
    movie_camera_node_init(&cam_a, "cam_a", 21u, NULL, &params);
    movie_camera_node_init(&cam_b, "cam_b", 22u, NULL, &params);
    movie_camera_node_create_fov_track(&cam_a);
    ASSERT_TRUE(movie_float_track_set_value(&cam_a.fov, 0.0f, 30.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam_a.fov, 2.0f, 90.0f, false));
    movie_scene_node_init(&director, &hooks, &params);
    director.has_camera = true;
    memset(&key, 0, sizeof(key));
    snprintf(key.u.select.selection, sizeof(key.u.select.selection), "cam_a");
    ASSERT_EQ(movie_track_add_key(&director.camera, &key), 0);
    key.time = 1.5f;
    snprintf(key.u.select.selection, sizeof(key.u.select.selection), "cam_b");
    ASSERT_EQ(movie_track_add_key(&director.camera, &key), 1);

    /* the director picks cam_a at time 0: fov from its track at 0 */
    movie_scene_node_animate(&director, 0.0f, false, false);
    ASSERT_EQ(params.camera_entity, 21u);
    ASSERT_FLOAT_EQ(params.fov, 30.0f * kDegToRad, 1e-6);
    /* the camera node then writes its fov at time 1 */
    movie_scene_node_animate(&director, 1.0f, false, false);
    movie_camera_node_animate(&cam_a, 1.0f, false);
    movie_camera_node_animate(&cam_b, 1.0f, false);
    mid = movie_camera_node_fov(&cam_a, 1.0f);
    ASSERT_TRUE(mid > 30.0f && mid < 90.0f);
    ASSERT_FLOAT_EQ(params.fov, mid * kDegToRad, 1e-6);
    ASSERT_FLOAT_EQ(cam_a.fov_degrees, mid, 0.0);
    /* switch to cam_b: the director uses cam_b's default 60; cam_a stops */
    movie_scene_node_animate(&director, 1.6f, false, false);
    ASSERT_EQ(params.camera_entity, 22u);
    ASSERT_FLOAT_EQ(params.fov, 60.0f * kDegToRad, 1e-6);
    movie_camera_node_animate(&cam_a, 1.8f, false);
    ASSERT_FLOAT_EQ(params.fov, 60.0f * kDegToRad, 1e-6);
    movie_camera_node_animate(&cam_b, 1.8f, false);
    ASSERT_FLOAT_EQ(params.fov, 60.0f * kDegToRad, 1e-6);
}

/* CreateTrack(APARAM_FOV) seeds the empty track's default with the node's
 * fov, so an empty track still reads that value; the fov the node keeps
 * becomes the default of a later new track. */
TEST(fov_track_defaults_to_the_node_fov) {
    static MovieCameraNode cam;
    MovieCameraParams params = {5u, 0.0f, false};
    movie_camera_node_init(&cam, "c", 5u, NULL, &params);
    cam.fov_degrees = 45.0f;
    movie_camera_node_create_fov_track(&cam);
    movie_camera_node_animate(&cam, 3.0f, false);
    ASSERT_FLOAT_EQ(params.fov, 45.0f * kDegToRad, 1e-6);
    ASSERT_TRUE(movie_float_track_set_value(&cam.fov, 0.0f, 70.0f, false));
    movie_camera_node_animate(&cam, 3.0f, false);
    ASSERT_FLOAT_EQ(cam.fov_degrees, 70.0f, 0.0);
    movie_camera_node_create_fov_track(&cam);
    ASSERT_FLOAT_EQ(movie_camera_node_fov(&cam, 0.0f), 70.0f, 0.0);
    ASSERT_FALSE(movie_camera_node_set_fov(NULL, "c", 0.0f, NULL));
}

/* Entity 0 is no entity: with no movie camera (camera_entity 0) a node
 * without an entity is not the movie camera and leaves the default fov 0. */
TEST(node_without_entity_is_not_the_movie_camera) {
    static MovieCameraNode cam;
    MovieCameraParams params = {0u, 0.0f, true};
    movie_camera_node_init(&cam, "c", 0u, NULL, &params);
    movie_camera_node_animate(&cam, 0.0f, false);
    ASSERT_EQ(params.camera_entity, 0u);
    ASSERT_FLOAT_EQ(params.fov, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.fov_degrees, 60.0f, 0.0);
}

TEST_MAIN_BEGIN()
    RUN_TEST(the_active_camera_node_drives_the_movie_fov);
    RUN_TEST(fov_track_defaults_to_the_node_fov);
    RUN_TEST(node_without_entity_is_not_the_movie_camera);
TEST_MAIN_END()
