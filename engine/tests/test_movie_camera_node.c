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

/* ---- the camera Shake track (APARAM_SHAKEMULT, ShakeParam::ApplyCameraShake) ---- */

/* The reference CPNoise3 built from the system generator (MT19937 seeded
 * 5489): 256 swaps with (rand32 & 255), then 256 gradients of three
 * (rand32 / 4294967295 - 0.5) normalized. Values from a Python port of the
 * reference generator and Noise1D, in float. */
TEST(noise_matches_the_reference_tables) {
    MovieNoise noise;
    movie_noise_init(&noise, 5489u);
    ASSERT_EQ(noise.permutation[0], 92u);
    ASSERT_EQ(noise.permutation[3], 78u);
    ASSERT_FLOAT_EQ(noise.gx[0], -0.403209627f, 1e-7);
    ASSERT_FLOAT_EQ(noise.gx[2], 0.645633459f, 1e-7);
    ASSERT_FLOAT_EQ(noise.gy[0], -0.763905764f, 1e-7);
    ASSERT_FLOAT_EQ(noise.gz[0], 0.50385505f, 1e-7);
    ASSERT_FLOAT_EQ(movie_noise_1d(&noise, 0.25f), -0.146643639f, 1e-7);
    ASSERT_FLOAT_EQ(movie_noise_1d(&noise, 0.5f), -0.232197821f, 1e-7);
    ASSERT_FLOAT_EQ(movie_noise_1d(&noise, 1.75f), -0.0745967031f, 1e-7);
    ASSERT_FLOAT_EQ(movie_noise_1d(&noise, -0.5f), 0.252549052f, 1e-7);
    ASSERT_FLOAT_EQ(movie_noise_1d(&noise, 300.6f), 0.21552977f, 1e-6);
    ASSERT_FLOAT_EQ(movie_noise_1d(&noise, 16.0f), 0.0f, 0.0);
}

/* From 2^23 up every float is a whole number, where the noise is 0; larger
 * or non-finite phases (a long shake, a huge frequency) give 0 instead of an
 * out-of-range float to int conversion. */
TEST(noise_is_zero_for_huge_and_non_finite_input) {
    MovieNoise noise;
    movie_noise_init(&noise, 5489u);
    ASSERT_FLOAT_EQ(movie_noise_1d(&noise, 8388608.0f), 0.0f, 0.0);
    ASSERT_FLOAT_EQ(movie_noise_1d(&noise, 1e10f), 0.0f, 0.0);
    ASSERT_FLOAT_EQ(movie_noise_1d(&noise, -1e10f), 0.0f, 0.0);
    ASSERT_FLOAT_EQ(movie_noise_1d(&noise, INFINITY), 0.0f, 0.0);
    ASSERT_FLOAT_EQ(movie_noise_1d(&noise, NAN), 0.0f, 0.0);
    ASSERT_TRUE(fabsf(movie_noise_1d(&noise, 8388607.5f)) <= 1.0f);
    ASSERT_TRUE(fabsf(movie_noise_1d(&noise, -8388607.5f)) <= 1.0f);
}

static MovieNoise g_noise;

typedef struct ShakeHost {
    MovieQuat entity_rotation;
    MovieQuat last_set;
    u32 sets;
} ShakeHost;

static void shake_get_transform(void *user, MovieVec3 *position, MovieQuat *rotation,
                                MovieVec3 *scale) {
    (void)position;
    (void)scale;
    *rotation = ((ShakeHost *)user)->entity_rotation;
}

static void shake_set_rotation(void *user, MovieQuat rotation) {
    ShakeHost *host = (ShakeHost *)user;
    host->last_set = rotation;
    host->entity_rotation = rotation;
    host->sets++;
}

/* A camera node with entity 9 whose entity starts at entity_rotation, and
 * shake A amplitude (1, 2, 3) degrees, frequency (1, 1, 1). */
static void shake_camera(MovieCameraNode *cam, ShakeHost *host, MovieQuat entity_rotation) {
    MovieEntityNodeHooks hooks;
    memset(host, 0, sizeof(*host));
    host->entity_rotation = entity_rotation;
    memset(&hooks, 0, sizeof(hooks));
    hooks.user = host;
    hooks.get_transform = shake_get_transform;
    hooks.set_rotation = shake_set_rotation;
    movie_noise_init(&g_noise, 5489u);
    movie_camera_node_init(cam, "cam", 9u, &hooks, NULL);
    cam->noise = &g_noise;
    cam->entity.rotate = entity_rotation;
    cam->shake[0].amplitude = (MovieVec3){1.0f, 2.0f, 3.0f};
    movie_camera_node_create_shake_track(cam);
}

static void assert_quat(MovieQuat q, f32 w, f32 x, f32 y, f32 z) {
    ASSERT_FLOAT_EQ(q.w, w, 2e-6);
    ASSERT_FLOAT_EQ(q.x, x, 2e-6);
    ASSERT_FLOAT_EQ(q.y, y, 2e-6);
    ASSERT_FLOAT_EQ(q.z, z, 2e-6);
}

/* Shake A with amplitude and frequency multipliers 1 from the track. The
 * first frame (frame time 0.5) sets the phase from the time: (t + 15,
 * t + 55.1, t + 101.2) * frequency * mult; later frames add (time - prev)
 * * frequency * mult. Each frame the noise angles (degrees) are added to
 * the entity's angles (GetAnglesXYZ) and the result is written back, so
 * the shake builds on the last frame's shaken rotation. */
TEST(the_shake_track_adds_noise_to_the_entity_angles) {
    static MovieCameraNode cam;
    ShakeHost host;
    static const f32 expect[3][4] = {
        {0.99998859f, 0.00004307f, 0.00055511f, -0.00474551f},
        {0.99998297f, -0.00045755f, 0.00077512f, -0.00576576f},
        {0.99999949f, -0.00046197f, 0.00089410f, -0.00004593f},
    };
    static const f32 frames[3] = {0.5f, 0.75f, 1.0f};
    const MovieQuat identity = {1.0f, 0.0f, 0.0f, 0.0f};
    shake_camera(&cam, &host, identity);
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[0], 0.0f, 1.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[2], 0.0f, 1.0f, false));
    for (u32 i = 0u; i < 3u; ++i) {
        movie_camera_node_animate_shake(&cam, 0.1f * (f32)i, frames[i], false);
        assert_quat(host.last_set, expect[i][0], expect[i][1], expect[i][2], expect[i][3]);
        assert_quat(cam.entity.rotate, expect[i][0], expect[i][1], expect[i][2], expect[i][3]);
    }
    ASSERT_EQ(host.sets, 3u);
    ASSERT_FLOAT_EQ(cam.shake[0].amplitude_mult, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[0].frequency_mult, 1.0f, 0.0);
}

/* On an entity turned 90 degrees about z the noise is added to its own
 * angles. */
TEST(the_shake_builds_on_the_entity_rotation) {
    static MovieCameraNode cam;
    ShakeHost host;
    const MovieQuat z90 = {0.70710678f, 0.0f, 0.0f, 0.70710678f};
    shake_camera(&cam, &host, z90);
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[0], 0.0f, 1.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[2], 0.0f, 1.0f, false));
    movie_camera_node_animate_shake(&cam, 0.0f, 0.5f, false);
    assert_quat(host.last_set, 0.71045429f, -0.00036207f, 0.00042298f, 0.70374313f);
}

/* Shake B adds on top of A, with its own noise multipliers (noise amp mult
 * 1 and noise freq mult 0.5, scaled by B's own multipliers) and a time
 * offset of 3. The noise and time-offset values are the node's (the
 * reference SHAKENOISE / SHAKEWORKING params), the multipliers the track's. */
TEST(two_shakes_with_noise_and_a_time_offset) {
    static MovieCameraNode cam;
    ShakeHost host;
    const MovieQuat identity = {1.0f, 0.0f, 0.0f, 0.0f};
    shake_camera(&cam, &host, identity);
    cam.shake[1].amplitude = (MovieVec3){4.0f, 0.0f, 0.0f};
    cam.shake[1].frequency = (MovieVec3){2.0f, 1.0f, 1.0f};
    cam.shake[1].noise_amp_mult = 1.0f;
    cam.shake[1].noise_freq_mult = 0.5f;
    cam.shake[1].time_offset = 3.0f;
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[0], 0.0f, 1.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[1], 0.0f, 0.5f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[2], 0.0f, 1.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[3], 0.0f, 2.0f, false));
    movie_camera_node_animate_shake(&cam, 0.0f, 0.5f, false);
    host.entity_rotation = identity;
    cam.entity.rotate = identity;
    movie_camera_node_animate_shake(&cam, 0.0f, 0.75f, false);
    assert_quat(host.last_set, 0.99999598f, 0.00263766f, 0.00021446f, -0.00102122f);
}

/* No shake: without the track, with both amplitude multipliers 0, on a
 * single frame (a seek or the stop's last frame), or without an entity
 * the rotation is left alone. A multiplier change still marks the node as
 * animated, which the result reports. */
TEST(the_shake_needs_the_track_a_multiplier_an_entity_and_playback) {
    static MovieCameraNode cam;
    ShakeHost host;
    const MovieQuat identity = {1.0f, 0.0f, 0.0f, 0.0f};
    shake_camera(&cam, &host, identity);
    cam.has_shake_mult = false;
    cam.shake[0].amplitude_mult = 1.0f;
    cam.shake[0].frequency_mult = 1.0f;
    ASSERT_FALSE(movie_camera_node_animate_shake(&cam, 0.0f, 0.5f, false));
    ASSERT_EQ(host.sets, 0u);
    shake_camera(&cam, &host, identity);
    ASSERT_FALSE(movie_camera_node_animate_shake(&cam, 0.0f, 0.5f, false));
    ASSERT_EQ(host.sets, 0u);
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[0], 0.0f, 1.0f, false));
    ASSERT_TRUE(movie_camera_node_animate_shake(&cam, 0.0f, 0.5f, true));
    ASSERT_EQ(host.sets, 0u);
    cam.entity_id = 0u;
    ASSERT_FALSE(movie_camera_node_animate_shake(&cam, 0.0f, 0.75f, false));
    ASSERT_EQ(host.sets, 0u);
    cam.entity_id = 9u;
    ASSERT_TRUE(movie_camera_node_animate_shake(&cam, 0.0f, 1.0f, false));
    ASSERT_EQ(host.sets, 1u);
}

/* CreateTrack(APARAM_SHAKEMULT) seeds each sub-track's default with the
 * node's multipliers, so an empty track keeps them. */
TEST(the_shake_track_defaults_to_the_node_multipliers) {
    static MovieCameraNode cam;
    ShakeHost host;
    const MovieQuat identity = {1.0f, 0.0f, 0.0f, 0.0f};
    shake_camera(&cam, &host, identity);
    cam.shake[0].amplitude_mult = 0.25f;
    cam.shake[1].frequency_mult = 3.0f;
    movie_camera_node_create_shake_track(&cam);
    ASSERT_TRUE(movie_camera_node_animate_shake(&cam, 0.0f, 0.5f, false));
    ASSERT_FLOAT_EQ(cam.shake[0].amplitude_mult, 0.25f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[1].frequency_mult, 3.0f, 0.0);
    ASSERT_EQ(host.sets, 1u);
}

/* The phase is set from the time on the first frame, then advanced by
 * (time - prev) * frequency * mult with the multiplier of that frame: with
 * a frequency multiplier track rising from 1 at 0 to 3 at 1 the phase is
 * not the first frame's formula with the new multiplier. A shake whose
 * amplitude multiplier is 0 is not applied, so its phase stays to be set. */
TEST(the_phase_advances_with_each_frames_multiplier) {
    static MovieCameraNode cam;
    ShakeHost host;
    f32 m1, m2;
    const MovieQuat identity = {1.0f, 0.0f, 0.0f, 0.0f};
    shake_camera(&cam, &host, identity);
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[0], 0.0f, 1.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[2], 0.0f, 1.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[2], 1.0f, 3.0f, false));
    movie_camera_node_animate_shake(&cam, 0.25f, 0.5f, false);
    m1 = cam.shake[0].frequency_mult;
    ASSERT_FLOAT_EQ(cam.shake[0].phase.x, 15.5f * m1, 1e-5);
    movie_camera_node_animate_shake(&cam, 0.75f, 0.75f, false);
    m2 = cam.shake[0].frequency_mult;
    ASSERT_TRUE(m2 > m1 + 0.5f);
    ASSERT_FLOAT_EQ(cam.shake[0].phase.x, 15.5f * m1 + 0.25f * m2, 1e-5);
    ASSERT_FLOAT_EQ(cam.shake[0].phase.y, 55.6f * m1 + 0.25f * m2, 1e-4);
    ASSERT_TRUE(cam.shake[1].reset_phase);
}

/* ---- depth of field (APARAM_DEPTH_OF_FIELD) and the focus entity ---- */

typedef struct PostFx {
    char names[16][24];
    f32 values[16];
    u32 count;
} PostFx;

static void record_post_effect(void *user, const char *name, f32 value) {
    PostFx *fx = (PostFx *)user;
    if (fx->count >= 16u) return;
    snprintf(fx->names[fx->count], sizeof(fx->names[0]), "%s", name);
    fx->values[fx->count] = value;
    fx->count++;
}

static u32 focus_entity(void *user, const char *name) {
    (void)user;
    return strcmp(name, "target") == 0 ? 77u : 0u;
}

/* While the node's entity is the movie camera: with a DoF track (focus
 * distance, range, blur) it sets Dof_Active 1 and the three values at the
 * time; without one it sets Dof_Active 0. When it is not the camera it sets
 * nothing. */
TEST(the_dof_track_drives_the_post_effect_while_it_is_the_camera) {
    static MovieCameraNode cam;
    PostFx fx;
    MovieCameraParams params = {5u, 0.0f, false};
    memset(&fx, 0, sizeof(fx));
    movie_camera_node_init(&cam, "c", 5u, NULL, &params);
    cam.post_effect = record_post_effect;
    cam.post_effect_user = &fx;
    movie_camera_node_animate(&cam, 0.5f, false);
    ASSERT_EQ(fx.count, 1u);
    ASSERT_STR_EQ(fx.names[0], "Dof_Active");
    ASSERT_FLOAT_EQ(fx.values[0], 0.0f, 0.0);
    cam.has_dof = true;
    ASSERT_TRUE(movie_float_track_set_value(&cam.dof[0], 0.0f, 2.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.dof[0], 1.0f, 6.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.dof[1], 0.0f, 1.5f, true));
    ASSERT_TRUE(movie_float_track_set_value(&cam.dof[2], 0.0f, 0.25f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.dof[2], 1.0f, 0.75f, false));
    fx.count = 0u;
    movie_camera_node_animate(&cam, 1.0f, false);
    ASSERT_EQ(fx.count, 4u);
    ASSERT_STR_EQ(fx.names[0], "Dof_Active");
    ASSERT_FLOAT_EQ(fx.values[0], 1.0f, 0.0);
    ASSERT_STR_EQ(fx.names[1], "Dof_FocusDistance");
    ASSERT_FLOAT_EQ(fx.values[1], 6.0f, 1e-6);
    ASSERT_STR_EQ(fx.names[2], "Dof_FocusRange");
    ASSERT_FLOAT_EQ(fx.values[2], 1.5f, 0.0);
    ASSERT_STR_EQ(fx.names[3], "Dof_BlurAmount");
    ASSERT_FLOAT_EQ(fx.values[3], 0.75f, 1e-6);
    ASSERT_FLOAT_EQ(cam.dof_value.x, 6.0f, 1e-6);
    params.camera_entity = 6u;
    fx.count = 0u;
    movie_camera_node_animate(&cam, 1.0f, false);
    ASSERT_EQ(fx.count, 0u);
}

/* The FocusEntity select track (APARAM_FOCUS_ENTITY): a new active key
 * looks its entity up by name (0 when none); on a single frame only a key
 * exactly at the time applies; the reset forgets the last key. */
TEST(the_focus_track_picks_the_focus_entity) {
    static MovieCameraNode cam;
    MovieKey key;
    movie_camera_node_init(&cam, "c", 5u, NULL, NULL);
    cam.find_entity = focus_entity;
    cam.has_focus = true;
    memset(&key, 0, sizeof(key));
    key.time = 0.5f;
    snprintf(key.u.select.selection, sizeof(key.u.select.selection), "target");
    ASSERT_EQ(movie_track_add_key(&cam.focus, &key), 0);
    key.time = 1.5f;
    snprintf(key.u.select.selection, sizeof(key.u.select.selection), "nobody");
    ASSERT_EQ(movie_track_add_key(&cam.focus, &key), 1);
    movie_camera_node_animate_focus(&cam, 0.25f, false);
    ASSERT_EQ(cam.focus_entity, 0u);
    movie_camera_node_animate_focus(&cam, 0.75f, true);
    ASSERT_EQ(cam.focus_entity, 0u);
    ASSERT_EQ(cam.last_focus_key, 0);
    movie_camera_node_reset(&cam);
    ASSERT_EQ(cam.last_focus_key, -1);
    movie_camera_node_animate_focus(&cam, 0.5f, true);
    ASSERT_EQ(cam.focus_entity, 77u);
    movie_camera_node_animate_focus(&cam, 1.75f, false);
    ASSERT_EQ(cam.focus_entity, 0u);
    /* a key with an empty name clears the focus too */
    cam.focus_entity = 77u;
    cam.focus.keys[1].u.select.selection[0] = '\0';
    movie_camera_node_reset(&cam);
    movie_camera_node_animate_focus(&cam, 1.75f, false);
    ASSERT_EQ(cam.focus_entity, 0u);
    movie_camera_node_reset(&cam);
    movie_camera_node_animate_focus(&cam, 0.75f, false);
    ASSERT_EQ(cam.focus_entity, 77u);
}

/* SetParamValue writes the shake parameters but still returns the entity
 * node's false for them. GetParamValue returns them. Frequency and working
 * parameters reset the phase; amplitude, multipliers and noise do not. */
TEST(shake_param_setters_and_getters_match_the_reference) {
    static MovieCameraNode cam;
    MovieVec3 v3 = {2.0f, 3.0f, 4.0f};
    MovieVec3 other3 = {5.0f, 6.0f, 7.0f};
    MovieVec3 out3;
    MovieVec4 v4 = {1.0f, 2.0f, 3.0f, 4.0f};
    MovieVec4 out4;
    movie_camera_node_init(&cam, "c", 5u, NULL, NULL);
    ASSERT_TRUE(movie_camera_node_get_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_AMP_A, &out3));
    ASSERT_FLOAT_EQ(out3.x, 1.0f, 0.0);
    ASSERT_FALSE(movie_camera_node_set_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_AMP_A, v3));
    ASSERT_FLOAT_EQ(cam.shake[0].amplitude.y, 3.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[1].amplitude.x, 1.0f, 0.0);
    cam.shake[0].reset_phase = false;
    ASSERT_FALSE(movie_camera_node_set_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_AMP_B, other3));
    ASSERT_FLOAT_EQ(cam.shake[1].amplitude.z, 7.0f, 0.0);
    ASSERT_FALSE(cam.shake[0].reset_phase);
    ASSERT_TRUE(movie_camera_node_get_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_AMP_A, &out3));
    ASSERT_FLOAT_EQ(out3.x, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(out3.z, 4.0f, 0.0);
    ASSERT_TRUE(movie_camera_node_get_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_AMP_B, &out3));
    ASSERT_FLOAT_EQ(out3.y, 6.0f, 0.0);
    ASSERT_FALSE(movie_camera_node_set_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_FREQ_A, v3));
    ASSERT_TRUE(cam.shake[0].reset_phase);
    cam.shake[1].reset_phase = false;
    ASSERT_FALSE(movie_camera_node_set_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_FREQ_B, v3));
    ASSERT_TRUE(cam.shake[1].reset_phase);
    ASSERT_TRUE(movie_camera_node_get_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_FREQ_A, &out3));
    ASSERT_FLOAT_EQ(out3.x, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(out3.z, 4.0f, 0.0);
    ASSERT_TRUE(movie_camera_node_get_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_FREQ_B, &out3));
    ASSERT_FLOAT_EQ(out3.y, 3.0f, 0.0);

    ASSERT_FALSE(movie_camera_node_set_param_vec4(&cam, 0.0f, MOVIE_CAMERA_SHAKE_MULT, v4));
    ASSERT_FLOAT_EQ(cam.shake[0].amplitude_mult, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[1].amplitude_mult, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[0].frequency_mult, 3.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[1].frequency_mult, 4.0f, 0.0);
    cam.shake[0].reset_phase = false;
    cam.shake[1].reset_phase = false;
    ASSERT_FALSE(movie_camera_node_set_param_vec4(&cam, 0.0f, MOVIE_CAMERA_SHAKE_NOISE, v4));
    ASSERT_FLOAT_EQ(cam.shake[0].noise_amp_mult, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[1].noise_amp_mult, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[0].noise_freq_mult, 3.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[1].noise_freq_mult, 4.0f, 0.0);
    ASSERT_FALSE(cam.shake[0].reset_phase);
    ASSERT_FALSE(cam.shake[1].reset_phase);
    ASSERT_TRUE(movie_camera_node_get_param_vec4(&cam, 0.0f, MOVIE_CAMERA_SHAKE_NOISE, &out4));
    ASSERT_FLOAT_EQ(out4.x, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(out4.w, 4.0f, 0.0);
    ASSERT_FALSE(movie_camera_node_set_param_vec4(&cam, 0.0f, MOVIE_CAMERA_SHAKE_WORKING, v4));
    ASSERT_FLOAT_EQ(cam.shake[0].time_offset, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[1].time_offset, 2.0f, 0.0);
    ASSERT_TRUE(cam.shake[0].reset_phase);
    ASSERT_TRUE(cam.shake[1].reset_phase);
    ASSERT_TRUE(movie_camera_node_get_param_vec4(&cam, 0.0f, MOVIE_CAMERA_SHAKE_WORKING, &out4));
    ASSERT_FLOAT_EQ(out4.x, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(out4.y, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(out4.z, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(out4.w, 0.0f, 0.0);
    ASSERT_TRUE(movie_camera_node_get_param_vec4(&cam, 0.0f, MOVIE_CAMERA_SHAKE_MULT, &out4));
    ASSERT_FLOAT_EQ(out4.x, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(out4.w, 4.0f, 0.0);
    ASSERT_FALSE(movie_camera_node_get_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_MULT, &out3));
    ASSERT_FALSE(movie_camera_node_get_param_vec4(&cam, 0.0f, MOVIE_CAMERA_SHAKE_AMP_A, &out4));
    ASSERT_FALSE(movie_camera_node_set_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_MULT, v3));
    ASSERT_FALSE(movie_camera_node_set_param_vec4(NULL, 0.0f, MOVIE_CAMERA_SHAKE_MULT, v4));
    ASSERT_FALSE(movie_camera_node_get_param_vec3(NULL, 0.0f, MOVIE_CAMERA_SHAKE_AMP_A, &out3));
    ASSERT_FALSE(movie_camera_node_get_param_vec4(NULL, 0.0f, MOVIE_CAMERA_SHAKE_MULT, &out4));
    ASSERT_FALSE(movie_camera_node_get_param_vec4(&cam, 0.0f, MOVIE_CAMERA_SHAKE_MULT, NULL));
}

/* A non-finite shake parameter is refused whole: the stored values and
 * the phase flags stay. */
TEST(shake_param_setters_refuse_non_finite_values) {
    static MovieCameraNode cam;
    MovieVec3 v3 = {2.0f, NAN, 4.0f};
    MovieVec4 v4 = {1.0f, 2.0f, 3.0f, INFINITY};
    movie_camera_node_init(&cam, "c", 5u, NULL, NULL);
    cam.shake[0].reset_phase = false;
    cam.shake[1].reset_phase = false;
    ASSERT_FALSE(movie_camera_node_set_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_AMP_A, v3));
    ASSERT_FALSE(movie_camera_node_set_param_vec3(&cam, 0.0f, MOVIE_CAMERA_SHAKE_FREQ_A, v3));
    ASSERT_FLOAT_EQ(cam.shake[0].amplitude.x, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[0].amplitude.y, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[0].frequency.y, 1.0f, 0.0);
    ASSERT_FALSE(cam.shake[0].reset_phase);
    ASSERT_FALSE(movie_camera_node_set_param_vec4(&cam, 0.0f, MOVIE_CAMERA_SHAKE_MULT, v4));
    ASSERT_FALSE(movie_camera_node_set_param_vec4(&cam, 0.0f, MOVIE_CAMERA_SHAKE_NOISE, v4));
    ASSERT_FALSE(movie_camera_node_set_param_vec4(&cam, 0.0f, MOVIE_CAMERA_SHAKE_WORKING, v4));
    ASSERT_FLOAT_EQ(cam.shake[0].amplitude_mult, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[1].frequency_mult, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[0].noise_amp_mult, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(cam.shake[0].time_offset, 0.0f, 0.0);
    ASSERT_FALSE(cam.shake[0].reset_phase);
    ASSERT_FALSE(cam.shake[1].reset_phase);
}

/* The camera shares the entity mask: FOV (4) leaves Shake (19) idle, while
 * Shake alone keeps the previous FOV and applies noise. */
TEST(track_mask_separates_camera_fov_and_shake) {
    static MovieCameraNode cam;
    ShakeHost host;
    MovieCameraParams params = {9u, 0.0f, false};
    const MovieQuat identity = {1.0f, 0.0f, 0.0f, 0.0f};
    shake_camera(&cam, &host, identity);
    cam.camera_params = &params;
    cam.has_fov = true;
    ASSERT_TRUE(movie_float_track_set_value(&cam.fov, 0.0f, 40.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.fov, 1.0f, 80.0f, false));
    ASSERT_TRUE(movie_float_track_set_value(&cam.shake_mult[0], 0.0f, 1.0f, false));
    cam.entity.track_mask = 1u << 4;
    movie_camera_node_animate(&cam, 0.0f, false);
    ASSERT_FALSE(movie_camera_node_animate_shake(&cam, 0.0f, 0.5f, false));
    ASSERT_EQ(host.sets, 0u);
    ASSERT_FLOAT_EQ(params.fov, 40.0f * kDegToRad, 1e-6);
    cam.entity.track_mask = 1u << 19;
    movie_camera_node_animate(&cam, 0.5f, false);
    ASSERT_FLOAT_EQ(params.fov, 40.0f * kDegToRad, 1e-6);
    ASSERT_TRUE(movie_camera_node_animate_shake(&cam, 0.5f, 0.5f, false));
    ASSERT_EQ(host.sets, 1u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(the_active_camera_node_drives_the_movie_fov);
    RUN_TEST(fov_track_defaults_to_the_node_fov);
    RUN_TEST(node_without_entity_is_not_the_movie_camera);
    RUN_TEST(noise_matches_the_reference_tables);
    RUN_TEST(noise_is_zero_for_huge_and_non_finite_input);
    RUN_TEST(the_shake_track_adds_noise_to_the_entity_angles);
    RUN_TEST(the_shake_builds_on_the_entity_rotation);
    RUN_TEST(two_shakes_with_noise_and_a_time_offset);
    RUN_TEST(the_shake_needs_the_track_a_multiplier_an_entity_and_playback);
    RUN_TEST(the_shake_track_defaults_to_the_node_multipliers);
    RUN_TEST(the_phase_advances_with_each_frames_multiplier);
    RUN_TEST(the_dof_track_drives_the_post_effect_while_it_is_the_camera);
    RUN_TEST(the_focus_track_picks_the_focus_entity);
    RUN_TEST(shake_param_setters_and_getters_match_the_reference);
    RUN_TEST(shake_param_setters_refuse_non_finite_values);
    RUN_TEST(track_mask_separates_camera_fov_and_shake);
TEST_MAIN_END()
