/* test_movie_view.c - the reference view system camera hand-over
 * (CViewSystem::SetActiveCamera / ClearCutsceneViews, CView::Update and the
 * SViewParams blend). */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_environment_shake.h>
#include <movie/movie_view.h>
#include <movie/movie_view_shake_node.h>

typedef struct Scene {
    MovieVec3 position[64];
    MovieQuat rotation[64];
    bool gone[64];
    u32 updates[64];
} Scene;

static bool scene_update(void *user, u32 entity_id, MovieViewParams *params) {
    Scene *scene = (Scene *)user;
    if (entity_id >= 64u || scene->gone[entity_id]) return false;
    scene->updates[entity_id]++;
    params->position = scene->position[entity_id];
    params->rotation = scene->rotation[entity_id];
    return true;
}

static MovieQuat z_rotation(f32 degrees) {
    const f32 half = degrees * 3.14159265f / 360.0f;
    MovieQuat q = {cosf(half), 0.0f, 0.0f, sinf(half)};
    return q;
}

static void scene_init(Scene *scene) {
    memset(scene, 0, sizeof(*scene));
    for (u32 i = 0u; i < 64u; ++i) scene->rotation[i] = z_rotation(0.0f);
}

TEST(params_start_like_the_reference_constructor) {
    MovieViewParams p;
    movie_view_params_init(&p);
    ASSERT_TRUE(p.blend);
    ASSERT_FLOAT_EQ(p.blend_pos_speed, 5.0f, 0.0f);
    ASSERT_FLOAT_EQ(p.blend_rot_speed, 10.0f, 0.0f);
    ASSERT_FLOAT_EQ(p.rotation.w, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(p.blend_rot_offset.w, 1.0f, 0.0f);
    ASSERT_EQ(p.view_id, 0u);
    ASSERT_EQ(p.view_id_last, 0u);
    ASSERT_FALSE(p.just_activated);
}

/* BlendFrom(old) then three updates at (10, 0, 0) with speed 5, dt 0.05:
 * the first SaveLast only turns 0xff into 0xfe; UpdateBlending sees a new id,
 * so the offset is old - new = (-10, 0, 0) and the view sits at the old
 * position. Each later frame removes min(1, 5 * 0.05) = 0.25 of the offset:
 * -7.5 (position 2.5), then -5.625 (4.375). Rotation: 90 degrees about z
 * from the identity, rot speed 10: the first offset is !rot * identity, so
 * the view keeps the old rotation; then slerp(offset, I, 0.5) halves it, so
 * the view turns 45 degrees, then 67.5. */
TEST(blend_from_starts_at_the_old_view_and_closes_the_gap) {
    MovieViewParams old, p;
    movie_view_params_init(&old);
    movie_view_params_init(&p);
    movie_view_params_blend_from(&p, &old);
    ASSERT_EQ(p.view_id_last, 0xffu);
    const f32 expect_x[3] = {0.0f, 2.5f, 4.375f};
    const f32 expect_deg[3] = {0.0f, 45.0f, 67.5f};
    for (u32 frame = 0u; frame < 3u; ++frame) {
        movie_view_params_save_last(&p);
        if (frame == 0u) ASSERT_EQ(p.view_id_last, 0xfeu);
        p.position.x = 10.0f;
        p.position.y = 0.0f;
        p.position.z = 0.0f;
        p.rotation = z_rotation(90.0f);
        movie_view_params_update_blending(&p, 0.05f);
        ASSERT_FLOAT_EQ(p.position.x, expect_x[frame], 1e-5);
        const f32 deg = 2.0f * atan2f(p.rotation.z, p.rotation.w) * 180.0f / 3.14159265f;
        ASSERT_FLOAT_EQ(deg, expect_deg[frame], 1e-3);
        ASSERT_EQ(p.view_id_last, p.view_id);
    }
}

/* A large step removes the whole offset at once (min(1, speed * dt)). */
TEST(blend_offset_never_overshoots) {
    MovieViewParams old, p;
    movie_view_params_init(&old);
    movie_view_params_init(&p);
    movie_view_params_blend_from(&p, &old);
    movie_view_params_save_last(&p);
    p.position.x = 10.0f;
    movie_view_params_update_blending(&p, 1.0f);
    movie_view_params_save_last(&p);
    p.position.x = 10.0f;
    movie_view_params_update_blending(&p, 1.0f);
    ASSERT_FLOAT_EQ(p.position.x, 10.0f, 0.0f);
    ASSERT_FLOAT_EQ(p.blend_pos_offset.x, 0.0f, 0.0f);
}

/* The rotation offset is clamped the same way: dt 0.25 at speed 10 lands on
 * the new rotation instead of slerping 2.5 times past it. */
TEST(blend_rotation_offset_never_overshoots) {
    MovieViewParams old, p;
    movie_view_params_init(&old);
    movie_view_params_init(&p);
    movie_view_params_blend_from(&p, &old);
    movie_view_params_save_last(&p);
    p.rotation = z_rotation(90.0f);
    movie_view_params_update_blending(&p, 0.25f);
    movie_view_params_save_last(&p);
    p.rotation = z_rotation(90.0f);
    movie_view_params_update_blending(&p, 0.25f);
    const f32 deg = 2.0f * atan2f(p.rotation.z, p.rotation.w) * 180.0f / 3.14159265f;
    ASSERT_FLOAT_EQ(deg, 90.0f, 1e-3);
    ASSERT_FLOAT_EQ(p.blend_rot_offset.w, 1.0f, 1e-6);
}

/* blend off: the offsets are zeroed and the view is where it was put. */
TEST(blend_off_clears_the_offsets) {
    MovieViewParams old, p;
    movie_view_params_init(&old);
    movie_view_params_init(&p);
    movie_view_params_blend_from(&p, &old);
    p.blend = false;
    p.blend_pos_offset.x = 3.0f;
    movie_view_params_save_last(&p);
    p.position.x = 10.0f;
    movie_view_params_update_blending(&p, 0.05f);
    ASSERT_FLOAT_EQ(p.position.x, 10.0f, 0.0f);
    ASSERT_FLOAT_EQ(p.blend_pos_offset.x, 0.0f, 0.0f);
    ASSERT_EQ(p.view_id_last, p.view_id);
}

/* Without blend speeds (the PlaySequence node's defaults are 0 and no blend
 * out) the sequence camera cuts in and the hand-back cuts out. */
TEST(default_camera_switch_is_a_cut_both_ways) {
    MovieViewSystem vs;
    Scene scene;
    bool just = false;
    scene_init(&scene);
    scene.position[7].x = 1.0f;
    scene.position[42].x = 20.0f;
    movie_view_system_init(&vs);
    const u32 own = movie_view_system_create_view(&vs, 7u);
    ASSERT_EQ(own, MOVIE_VIEW_FIRST_ID);
    movie_view_system_set_active_view(&vs, own);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_FALSE(just);

    movie_view_system_begin_cut_scene(&vs);
    movie_view_system_set_active_camera(&vs, 42u, 1.0f, true);
    const u32 cam = movie_view_system_active_view_id(&vs);
    ASSERT_EQ(cam, MOVIE_VIEW_FIRST_ID + 1u);
    ASSERT_EQ(vs.pre_sequence_view_id, own);
    ASSERT_TRUE(vs.active_view_from_sequence);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_TRUE(just);
    ASSERT_FLOAT_EQ(movie_view_system_view(&vs, cam)->params.position.x, 20.0f, 0.0f);
    ASSERT_FLOAT_EQ(movie_view_system_view(&vs, cam)->params.fov, 1.0f, 0.0f);
    /* The flag is for one frame only. */
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_FALSE(just);
    /* Only the active view is updated. */
    ASSERT_EQ(scene.updates[7], 1u);

    movie_view_system_set_active_camera(&vs, 0u, 0.0f, true);
    ASSERT_EQ(movie_view_system_active_view_id(&vs), own);
    ASSERT_EQ(vs.pre_sequence_view_id, MOVIE_VIEW_INVALID);
    ASSERT_FALSE(vs.active_view_from_sequence);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_TRUE(just);
    ASSERT_FLOAT_EQ(movie_view_system_view(&vs, own)->params.position.x, 1.0f, 0.0f);
}

/* Both blend-in speeds positive: the sequence view blends from the view
 * that was active, at the given speeds. */
TEST(blend_in_starts_the_sequence_camera_at_the_previous_view) {
    MovieViewSystem vs;
    Scene scene;
    bool just = false;
    scene_init(&scene);
    scene.position[42].x = 10.0f;
    movie_view_system_init(&vs);
    const u32 own = movie_view_system_create_view(&vs, 7u);
    movie_view_system_set_active_view(&vs, own);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    movie_view_system_set_blend_params(&vs, 5.0f, 10.0f, false);
    movie_view_system_set_active_camera(&vs, 42u, 1.0f, true);
    const u32 cam = movie_view_system_active_view_id(&vs);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_FLOAT_EQ(movie_view_system_view(&vs, cam)->params.position.x, 0.0f, 1e-6);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_FLOAT_EQ(movie_view_system_view(&vs, cam)->params.position.x, 2.5f, 1e-5);
}

/* One blend-in speed 0: no blend in. */
TEST(blend_in_needs_both_speeds) {
    MovieViewSystem vs;
    Scene scene;
    bool just = false;
    scene_init(&scene);
    scene.position[42].x = 10.0f;
    movie_view_system_init(&vs);
    const u32 own = movie_view_system_create_view(&vs, 7u);
    movie_view_system_set_active_view(&vs, own);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    movie_view_system_set_blend_params(&vs, 5.0f, 0.0f, false);
    movie_view_system_set_active_camera(&vs, 42u, 1.0f, true);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_FLOAT_EQ(
        movie_view_system_view(&vs, movie_view_system_active_view_id(&vs))->params.position.x,
        10.0f, 0.0f);
}

/* Blend out: the pre-sequence view blends from the sequence camera with its
 * own speeds (the constructor's 5 and 10). */
TEST(blend_out_starts_the_own_view_at_the_sequence_camera) {
    MovieViewSystem vs;
    Scene scene;
    bool just = false;
    scene_init(&scene);
    scene.position[42].x = 10.0f;
    movie_view_system_init(&vs);
    const u32 own = movie_view_system_create_view(&vs, 7u);
    movie_view_system_set_active_view(&vs, own);
    movie_view_system_set_blend_params(&vs, 0.0f, 0.0f, true);
    movie_view_system_set_active_camera(&vs, 42u, 1.0f, true);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    movie_view_system_set_active_camera(&vs, 0u, 0.0f, true);
    ASSERT_EQ(movie_view_system_active_view_id(&vs), own);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_TRUE(just);
    ASSERT_FLOAT_EQ(movie_view_system_view(&vs, own)->params.position.x, 10.0f, 1e-6);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_FALSE(just);
    ASSERT_FLOAT_EQ(movie_view_system_view(&vs, own)->params.position.x, 7.5f, 1e-5);
}

/* Camera to camera inside one sequence: the pre-sequence view stays the
 * first one, and the second camera does not blend in (only the first switch
 * away from the own view does). */
TEST(second_sequence_camera_keeps_the_pre_sequence_view) {
    MovieViewSystem vs;
    Scene scene;
    bool just = false;
    scene_init(&scene);
    scene.position[42].x = 10.0f;
    scene.position[43].x = 30.0f;
    movie_view_system_init(&vs);
    const u32 own = movie_view_system_create_view(&vs, 7u);
    movie_view_system_set_active_view(&vs, own);
    movie_view_system_set_blend_params(&vs, 5.0f, 10.0f, false);
    movie_view_system_set_active_camera(&vs, 42u, 1.0f, true);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    movie_view_system_set_active_camera(&vs, 43u, 1.0f, true);
    ASSERT_EQ(vs.pre_sequence_view_id, own);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_TRUE(just);
    ASSERT_FLOAT_EQ(
        movie_view_system_view(&vs, movie_view_system_active_view_id(&vs))->params.position.x,
        30.0f, 0.0f);
    /* Asking for the active camera again does not raise the flag. */
    movie_view_system_set_active_camera(&vs, 43u, 1.0f, true);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_FALSE(just);
}

/* The views created while a cut scene plays go away when it ends, and the
 * end hands back to the pre-sequence view. GetActiveViewId reports the cut
 * scene camera while the cut scene plays. */
TEST(end_cut_scene_hands_back_and_removes_its_views) {
    MovieViewSystem vs;
    Scene scene;
    bool just = false;
    scene_init(&scene);
    movie_view_system_init(&vs);
    const u32 own = movie_view_system_create_view(&vs, 7u);
    movie_view_system_set_active_view(&vs, own);
    const u32 before = movie_view_system_create_view(&vs, 8u);
    movie_view_system_begin_cut_scene(&vs);
    movie_view_system_set_active_camera(&vs, 42u, 1.0f, true);
    const u32 cam = movie_view_system_active_view_id(&vs);
    ASSERT_EQ(vs.cutscene_view_id, cam);
    ASSERT_EQ(vs.view_count, 3u);
    movie_view_system_end_cut_scene(&vs);
    ASSERT_EQ(movie_view_system_active_view_id(&vs), own);
    ASSERT_TRUE(movie_view_system_view(&vs, cam) == NULL);
    ASSERT_TRUE(movie_view_system_view(&vs, before) != NULL);
    ASSERT_EQ(vs.view_count, 2u);
    ASSERT_EQ(vs.cutscene_count, 0u);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_TRUE(just);
    /* A second end does not go below zero. */
    movie_view_system_end_cut_scene(&vs);
    ASSERT_EQ(vs.cutscene_count, 0u);
}

/* Without a cut scene, GetActiveViewId is the active view even when the
 * sequence camera's id was recorded; an existing view for the entity is
 * reused. */
TEST(camera_reuses_the_entity_view) {
    MovieViewSystem vs;
    movie_view_system_init(&vs);
    const u32 own = movie_view_system_create_view(&vs, 7u);
    const u32 cam = movie_view_system_create_view(&vs, 42u);
    movie_view_system_set_active_view(&vs, own);
    movie_view_system_set_active_camera(&vs, 42u, 1.0f, true);
    ASSERT_EQ(movie_view_system_active_view_id(&vs), cam);
    ASSERT_EQ(vs.view_count, 2u);
}

/* Outside a cut scene the recorded sequence camera does not override the
 * active view: GetActiveViewId only prefers it while m_cutsceneCount > 0. */
TEST(sequence_camera_overrides_the_active_view_only_in_a_cut_scene) {
    MovieViewSystem vs;
    movie_view_system_init(&vs);
    const u32 own = movie_view_system_create_view(&vs, 7u);
    const u32 other = movie_view_system_create_view(&vs, 8u);
    movie_view_system_set_active_camera(&vs, 42u, 1.0f, true);
    const u32 cam = vs.cutscene_view_id;
    ASSERT_NEQ(cam, MOVIE_VIEW_INVALID);
    movie_view_system_set_active_view(&vs, other);
    ASSERT_EQ(movie_view_system_active_view_id(&vs), other);
    movie_view_system_begin_cut_scene(&vs);
    ASSERT_EQ(movie_view_system_active_view_id(&vs), cam);
    (void)own;
}

/* The first blend offset is (rotationLast / rotation) = !rotation *
 * rotationLast, applied as rotation * offset, so the view keeps exactly the
 * old rotation even when the two do not commute (90 degrees about x, then
 * 90 degrees about z). */
TEST(blend_rotation_offset_keeps_a_non_commuting_old_rotation) {
    MovieViewParams old, p;
    const f32 h = 0.70710678f;
    movie_view_params_init(&old);
    movie_view_params_init(&p);
    old.rotation.w = h;
    old.rotation.x = h;
    movie_view_params_blend_from(&p, &old);
    movie_view_params_save_last(&p);
    p.rotation = z_rotation(90.0f);
    movie_view_params_update_blending(&p, 0.05f);
    ASSERT_FLOAT_EQ(p.rotation.w, h, 1e-5);
    ASSERT_FLOAT_EQ(p.rotation.x, h, 1e-5);
    ASSERT_FLOAT_EQ(p.rotation.y, 0.0f, 1e-5);
    ASSERT_FLOAT_EQ(p.rotation.z, 0.0f, 1e-5);
}

/* A linked entity that is gone unlinks the view. */
TEST(update_unlinks_a_gone_entity) {
    MovieViewSystem vs;
    Scene scene;
    bool just = true;
    scene_init(&scene);
    movie_view_system_init(&vs);
    const u32 own = movie_view_system_create_view(&vs, 7u);
    movie_view_system_set_active_view(&vs, own);
    scene.gone[7] = true;
    ASSERT_FALSE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
    ASSERT_EQ(movie_view_system_view(&vs, own)->entity_id, 0u);
    ASSERT_FALSE(movie_view_system_update(&vs, 0.05f, scene_update, &scene, &just));
}

/* A full table: no view, and asking for a camera changes nothing. */
TEST(full_table_refuses_new_views) {
    MovieViewSystem vs;
    movie_view_system_init(&vs);
    const u32 own = movie_view_system_create_view(&vs, 1u);
    movie_view_system_set_active_view(&vs, own);
    for (u32 i = 1u; i < MOVIE_VIEW_MAX; ++i) {
        ASSERT_NEQ(movie_view_system_create_view(&vs, 100u + i), MOVIE_VIEW_INVALID);
    }
    ASSERT_EQ(movie_view_system_create_view(&vs, 999u), MOVIE_VIEW_INVALID);
    movie_view_system_set_active_camera(&vs, 999u, 1.0f, true);
    ASSERT_EQ(movie_view_system_active_view_id(&vs), own);
    ASSERT_EQ(vs.pre_sequence_view_id, MOVIE_VIEW_INVALID);
}


/* ---- CView shaking (View.cpp SetViewShakeEx / ProcessShaking) ---- */

static f32 z_degrees(MovieQuat q) {
    return 2.0f * atan2f(q.z, q.w) * 180.0f / 3.14159265f;
}

/* One linked view at the origin with the identity rotation, active. */
static u32 shake_view(MovieViewSystem *vs, Scene *scene) {
    u32 id;
    scene_init(scene);
    movie_view_system_init(vs);
    id = movie_view_system_create_view(vs, 1u);
    movie_view_system_set_active_view(vs, id);
    return id;
}

TEST(shake_params_start_like_the_reference_constructor) {
    MovieViewShakeParams p;
    movie_view_shake_params_init(&p);
    ASSERT_FLOAT_EQ(p.fade_out, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(p.fade_in, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(p.sustain, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(p.frequency, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(p.randomness, 0.0f, 0.0);
    ASSERT_TRUE(p.flip);
    ASSERT_FALSE(p.update_only);
    ASSERT_FALSE(p.ground_only);
    ASSERT_FALSE(p.permanent);
}

/* Shift (2, 0, 0), fade-out 1 s, frequency 0.5, dt 0.25, no randomness.
 * Ratio 1 - t / 1. A new goal every 0.5 s, damped by 1 - ratio^2 and
 * flipped each time; the shake moves half way (dt / frequency) to it each
 * frame: 0.5625, 0.84375, 0.359375 (goal -0.125), 0.1171875. Past the end
 * the final damping lerps to zero by 5 * dt = 1.25, overshooting to
 * -0.029296875, and the shake stops. */
TEST(shake_fades_out_flips_and_stops) {
    MovieViewSystem vs;
    Scene scene;
    MovieViewShakeParams p;
    static const f32 expect_x[6] = {0.5625f, 0.84375f, 0.359375f, 0.1171875f,
                                    -0.029296875f, 0.0f};
    static const f32 expect_ratio[6] = {0.75f, 0.5f, 0.25f, 0.0f, 0.0f, 0.0f};
    const u32 id = shake_view(&vs, &scene);
    movie_view_shake_params_init(&p);
    p.shift.x = 2.0f;
    p.fade_out = 1.0f;
    p.frequency = 0.5f;
    p.id = 3;
    movie_view_set_shake(&vs, id, &p);
    for (u32 frame = 0u; frame < 6u; ++frame) {
        MovieView *view;
        ASSERT_TRUE(movie_view_system_update(&vs, 0.25f, scene_update, &scene, NULL));
        view = movie_view_system_view(&vs, id);
        ASSERT_FLOAT_EQ(view->params.position.x, expect_x[frame], 1e-6);
        ASSERT_FLOAT_EQ(view->params.position.y, 0.0f, 0.0);
        ASSERT_FLOAT_EQ(view->params.shaking_ratio, expect_ratio[frame], 1e-6);
    }
    ASSERT_FALSE(movie_view_system_view(&vs, id)->shakes[0].updating);
}

/* A permanent shake with angle z 0.4 and shift (1, 0, 0), frequency and dt
 * 0.5 (the shake reaches its goal each frame), on an entity turned 90
 * degrees about z. The view rotation becomes rotation * shake, and the
 * shift is turned by the view's rotation from before this frame's update:
 * the first frame by the identity (1, 0, 0), the second (goal flipped to
 * -0.4 and (-1, 0, 0)) by the first frame's shaken 90 degrees + 0.4 rad. */
TEST(shake_turns_the_view_and_its_shift_by_the_last_rotation) {
    MovieViewSystem vs;
    Scene scene;
    MovieViewShakeParams p;
    MovieView *view;
    const u32 id = shake_view(&vs, &scene);
    const f32 a = 3.14159265f / 2.0f + 0.4f;
    scene.rotation[1] = z_rotation(90.0f);
    movie_view_shake_params_init(&p);
    p.angle.z = 0.4f;
    p.shift.x = 1.0f;
    p.frequency = 0.5f;
    p.permanent = true;
    movie_view_set_shake(&vs, id, &p);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.5f, scene_update, &scene, NULL));
    view = movie_view_system_view(&vs, id);
    ASSERT_FLOAT_EQ(view->params.position.x, 1.0f, 1e-6);
    ASSERT_FLOAT_EQ(view->params.position.y, 0.0f, 1e-6);
    ASSERT_FLOAT_EQ(z_degrees(view->params.rotation), 90.0f + 0.4f * 180.0f / 3.14159265f,
                    1e-3);
    ASSERT_FLOAT_EQ(view->params.shaking_ratio, 1.0f, 0.0);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.5f, scene_update, &scene, NULL));
    ASSERT_FLOAT_EQ(view->params.position.x, -cosf(a), 1e-5);
    ASSERT_FLOAT_EQ(view->params.position.y, -sinf(a), 1e-5);
    ASSERT_FLOAT_EQ(z_degrees(view->params.rotation), 90.0f - 0.4f * 180.0f / 3.14159265f,
                    1e-3);
}

/* StopShake: the ratio falls by dt / 0.5 a frame (1, 0.5, 0); once below
 * 0.05 the final damping takes over and the shake stops. An unknown id
 * changes nothing. */
TEST(stop_shake_fades_it_out_in_half_a_second) {
    MovieViewSystem vs;
    Scene scene;
    MovieViewShakeParams p;
    MovieView *view;
    const u32 id = shake_view(&vs, &scene);
    movie_view_shake_params_init(&p);
    p.shift.x = 1.0f;
    p.frequency = 0.25f;
    p.permanent = true;
    p.id = 5;
    movie_view_set_shake(&vs, id, &p);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.25f, scene_update, &scene, NULL));
    view = movie_view_system_view(&vs, id);
    ASSERT_FLOAT_EQ(view->params.shaking_ratio, 1.0f, 0.0);
    movie_view_stop_shake(&vs, id, 6);
    ASSERT_FALSE(view->shakes[0].interrupted);
    movie_view_stop_shake(&vs, id, 5);
    ASSERT_TRUE(view->shakes[0].interrupted);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.25f, scene_update, &scene, NULL));
    ASSERT_FLOAT_EQ(view->params.shaking_ratio, 0.5f, 1e-6);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.25f, scene_update, &scene, NULL));
    ASSERT_FLOAT_EQ(view->params.shaking_ratio, 0.0f, 0.0);
    for (u32 i = 0u; i < 10u && view->shakes[0].updating; ++i) {
        ASSERT_TRUE(movie_view_system_update(&vs, 0.25f, scene_update, &scene, NULL));
        ASSERT_FLOAT_EQ(view->params.shaking_ratio, 0.0f, 0.0);
    }
    ASSERT_FALSE(view->shakes[0].updating);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.25f, scene_update, &scene, NULL));
    ASSERT_FLOAT_EQ(view->params.position.x, 0.0f, 0.0);
}

/* The same id reuses its shake (timeDone back to 0); bUpdateOnly changes
 * only the frequency; c_shakeMult scales the amounts and below 0.001 the
 * call is ignored; SetViewShake fades out over its duration from the
 * start. */
TEST(set_shake_reuses_the_id_and_follows_the_multiplier) {
    MovieViewSystem vs;
    Scene scene;
    MovieViewShakeParams p;
    MovieView *view;
    const u32 id = shake_view(&vs, &scene);
    MovieVec3 angle = {0.0f, 0.0f, 0.0f};
    MovieVec3 shift = {4.0f, 0.0f, 0.0f};
    view = movie_view_system_view(&vs, id);
    movie_view_shake_params_init(&p);
    p.shift.x = 2.0f;
    p.frequency = 0.5f;
    p.id = 1;
    movie_view_system_set_shake_mult(&vs, 0.0005f);
    movie_view_set_shake(&vs, id, &p);
    ASSERT_EQ(view->shake_count, 0u);
    movie_view_system_set_shake_mult(&vs, 0.5f);
    movie_view_set_shake(&vs, id, &p);
    ASSERT_EQ(view->shake_count, 1u);
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 1.0f, 0.0);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.25f, scene_update, &scene, NULL));
    ASSERT_FLOAT_EQ(view->shakes[0].time_done, 0.25f, 0.0);
    p.update_only = true;
    p.frequency = 2.0f;
    p.shift.x = 9.0f;
    movie_view_set_shake(&vs, id, &p);
    ASSERT_EQ(view->shake_count, 1u);
    ASSERT_FLOAT_EQ(view->shakes[0].frequency, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].time_done, 0.25f, 0.0);
    p.frequency = 0.0f;
    movie_view_set_shake(&vs, id, &p);
    ASSERT_FLOAT_EQ(view->shakes[0].frequency, 0.00001f, 0.0);
    movie_view_set_view_shake(&vs, id, angle, shift, 3.0f, 0.5f, 0.0f, 1, true, false, true);
    ASSERT_EQ(view->shake_count, 1u);
    ASSERT_FLOAT_EQ(view->shakes[0].time_done, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].fade_out, 3.0f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].fade_in, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].sustain, 0.0f, 0.0);
    ASSERT_TRUE(view->shakes[0].ground_only);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.25f, scene_update, &scene, NULL));
    ASSERT_TRUE(view->params.ground_only);
    movie_view_reset_shaking(&vs, id);
    ASSERT_FALSE(view->shakes[0].updating);
    ASSERT_FLOAT_EQ(view->shakes[0].time_done, 0.0f, 0.0);
}

/* The random part comes from the reference's Mersenne Twister
 * (CMTRand_int32, seeded 5489 until ESYSTEM_EVENT_RANDOM_SEED), each draw
 * (rand & 0x7fff) / 32767 * 2 - 1. The angular part draws three before the
 * shift's three, each Vec3 / Ang3 right to left (the MSVC order of the
 * reference PC build). With shift (3, 0, 0), randomness 1 (len 1) and a
 * permanent shake reaching its goal at once, the shift is (3 + r6, r5, r4):
 * draws 4..6 of seed 5489 are -0.50822473, -0.16916412, -0.12698752. */
TEST(shake_randomness_follows_the_reference_generator) {
    MovieViewSystem vs;
    Scene scene;
    MovieViewShakeParams p;
    MovieView *view;
    const u32 id = shake_view(&vs, &scene);
    movie_view_shake_params_init(&p);
    p.shift.x = 3.0f;
    p.frequency = 0.5f;
    p.randomness = 1.0f;
    p.permanent = true;
    movie_view_set_shake(&vs, id, &p);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.5f, scene_update, &scene, NULL));
    view = movie_view_system_view(&vs, id);
    ASSERT_FLOAT_EQ(view->params.position.x, 3.0f - 0.12698752f, 1e-6);
    ASSERT_FLOAT_EQ(view->params.position.y, -0.16916412f, 1e-6);
    ASSERT_FLOAT_EQ(view->params.position.z, -0.50822473f, 1e-6);
    /* reseeding restarts the same stream */
    movie_view_reset_shaking(&vs, id);
    movie_view_system_seed(&vs, 5489u);
    movie_view_set_shake(&vs, id, &p);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.5f, scene_update, &scene, NULL));
    ASSERT_FLOAT_EQ(view->params.position.z, -0.50822473f, 1e-6);
    movie_view_reset_shaking(&vs, id);
    movie_view_system_seed(&vs, 7u);
    movie_view_set_shake(&vs, id, &p);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.5f, scene_update, &scene, NULL));
    ASSERT_TRUE(fabsf(view->params.position.z + 0.50822473f) > 1e-3f);
}

/* A full shake table ignores a new id; a missing view ignores the call. */
TEST(full_shake_table_ignores_new_ids) {
    MovieViewSystem vs;
    Scene scene;
    MovieViewShakeParams p;
    MovieView *view;
    const u32 id = shake_view(&vs, &scene);
    view = movie_view_system_view(&vs, id);
    movie_view_shake_params_init(&p);
    for (u32 i = 0u; i <= MOVIE_VIEW_MAX_SHAKES; ++i) {
        p.id = (i32)i;
        movie_view_set_shake(&vs, id, &p);
    }
    ASSERT_EQ(view->shake_count, MOVIE_VIEW_MAX_SHAKES);
    movie_view_set_shake(&vs, 999u, &p);
    movie_view_stop_shake(&vs, 999u, 0);
    movie_view_reset_shaking(&vs, 999u);
}

/* Past the end the rotation damps like the shift: each frame slerps it to
 * the identity by 5 * dt, so at dt 0.1 a frame keeps half the angle. */
TEST(final_damping_halves_the_rotation_at_a_tenth_of_a_second) {
    MovieViewSystem vs;
    Scene scene;
    MovieViewShakeParams p;
    MovieView *view;
    const u32 id = shake_view(&vs, &scene);
    movie_view_shake_params_init(&p);
    p.angle.z = 0.8f;
    p.frequency = 0.1f;
    p.fade_out = 1.0f;
    p.sustain = 0.2f;
    p.flip = false;
    movie_view_set_shake(&vs, id, &p);
    view = movie_view_system_view(&vs, id);
    /* sustain: ratio 1, t = min(1, 0.1 / 0.1) reaches the goal 0.8 */
    ASSERT_TRUE(movie_view_system_update(&vs, 0.1f, scene_update, &scene, NULL));
    ASSERT_FLOAT_EQ(z_degrees(view->params.rotation), 0.8f * 180.0f / 3.14159265f, 1e-3);
    /* past the end (fade-in + sustain + fade-out = 1.2 s) */
    view->shakes[0].time_done = 5.0f;
    ASSERT_TRUE(movie_view_system_update(&vs, 0.1f, scene_update, &scene, NULL));
    ASSERT_FLOAT_EQ(z_degrees(view->params.rotation), 0.4f * 180.0f / 3.14159265f, 1e-3);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.1f, scene_update, &scene, NULL));
    ASSERT_FLOAT_EQ(z_degrees(view->params.rotation), 0.2f * 180.0f / 3.14159265f, 1e-3);
}

/* A frame longer than the frequency moves the shake exactly to its goal
 * (t = min(1, dt / frequency)), never past it. */
TEST(a_long_frame_does_not_overshoot_the_goal) {
    MovieViewSystem vs;
    Scene scene;
    MovieViewShakeParams p;
    MovieView *view;
    const u32 id = shake_view(&vs, &scene);
    movie_view_shake_params_init(&p);
    p.shift.x = 2.0f;
    p.angle.z = 0.3f;
    p.frequency = 0.1f;
    p.permanent = true;
    movie_view_set_shake(&vs, id, &p);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.25f, scene_update, &scene, NULL));
    view = movie_view_system_view(&vs, id);
    ASSERT_FLOAT_EQ(view->params.position.x, 2.0f, 1e-6);
    ASSERT_FLOAT_EQ(z_degrees(view->params.rotation), 0.3f * 180.0f / 3.14159265f, 1e-3);
}

/* The view rotation is rotation * shake: on an entity turned 90 degrees
 * about z, a shake of 0.5 rad about x turns about the view's own x axis.
 * The expected quaternion is z90 * x0.5 multiplied out by hand. */
TEST(shake_rotation_applies_in_the_view_frame) {
    MovieViewSystem vs;
    Scene scene;
    MovieViewShakeParams p;
    MovieView *view;
    const u32 id = shake_view(&vs, &scene);
    const f32 h = 0.25f;
    scene.rotation[1] = z_rotation(90.0f);
    movie_view_shake_params_init(&p);
    p.angle.x = 0.5f;
    p.frequency = 0.5f;
    p.permanent = true;
    movie_view_set_shake(&vs, id, &p);
    ASSERT_TRUE(movie_view_system_update(&vs, 0.5f, scene_update, &scene, NULL));
    view = movie_view_system_view(&vs, id);
    {
        /* z90 = (c, 0, 0, c), x0.5 = (cos h, sin h, 0, 0); z90 * x0.5 */
        const f32 c = 0.70710678f;
        const f32 w = c * cosf(h), x = c * sinf(h), y = c * sinf(h), z = c * cosf(h);
        ASSERT_FLOAT_EQ(view->params.rotation.w, w, 1e-5);
        ASSERT_FLOAT_EQ(view->params.rotation.x, x, 1e-5);
        ASSERT_FLOAT_EQ(view->params.rotation.y, y, 1e-5);
        ASSERT_FLOAT_EQ(view->params.rotation.z, z, 1e-5);
    }
}

static bool gone_update(void *user, u32 entity_id, MovieViewParams *params) {
    (void)user;
    (void)entity_id;
    params->fov = 2.0f;
    return false;
}

/* CView::Update's frustum: a field of view below 0.001 is DEFAULT_FOV
 * (75 degrees), a near plane above 0.01 is the view's own, otherwise the
 * cl_camera_nearz default (DEFAULT_NEAR 0.25); the far plane is the host's
 * max view distance. An update that fails leaves the frustum alone. */
static f32 g_fov, g_near;
static bool lens_update(void *user, u32 entity_id, MovieViewParams *params) {
    (void)user;
    (void)entity_id;
    params->fov = g_fov;
    params->nearplane = g_near;
    return true;
}

TEST(the_view_frustum_follows_the_reference_defaults) {
    MovieViewSystem vs;
    MovieView *view;
    u32 id;
    movie_view_system_init(&vs);
    ASSERT_FLOAT_EQ(vs.default_near, 0.25f, 0.0);
    ASSERT_FLOAT_EQ(vs.max_view_distance, 1024.0f, 0.0);
    id = movie_view_system_create_view(&vs, 1u);
    movie_view_system_set_active_view(&vs, id);
    view = movie_view_system_view(&vs, id);
    g_fov = 0.0f;
    g_near = 0.0f;
    ASSERT_TRUE(movie_view_system_update(&vs, 0.1f, lens_update, NULL, NULL));
    ASSERT_FLOAT_EQ(view->camera_fov, 75.0f * 3.14159265f / 180.0f, 1e-6);
    ASSERT_FLOAT_EQ(view->camera_near, 0.25f, 0.0);
    ASSERT_FLOAT_EQ(view->camera_far, 1024.0f, 0.0);
    g_fov = 0.0009f;
    g_near = 0.01f;
    ASSERT_TRUE(movie_view_system_update(&vs, 0.1f, lens_update, NULL, NULL));
    ASSERT_FLOAT_EQ(view->camera_fov, 75.0f * 3.14159265f / 180.0f, 1e-6);
    ASSERT_FLOAT_EQ(view->camera_near, 0.25f, 0.0);
    g_fov = 0.001f;
    g_near = 0.011f;
    ASSERT_TRUE(movie_view_system_update(&vs, 0.1f, lens_update, NULL, NULL));
    ASSERT_FLOAT_EQ(view->camera_fov, 0.001f, 0.0);
    ASSERT_FLOAT_EQ(view->camera_near, 0.011f, 0.0);
    movie_view_system_set_default_near(&vs, 0.5f);
    movie_view_system_set_max_view_distance(&vs, 300.0f);
    g_fov = 1.2f;
    g_near = 0.0f;
    ASSERT_TRUE(movie_view_system_update(&vs, 0.1f, lens_update, NULL, NULL));
    ASSERT_FLOAT_EQ(view->camera_fov, 1.2f, 0.0);
    ASSERT_FLOAT_EQ(view->camera_near, 0.5f, 0.0);
    ASSERT_FLOAT_EQ(view->camera_far, 300.0f, 0.0);
    ASSERT_FALSE(movie_view_system_update(&vs, 0.1f, gone_update, NULL, NULL));
    ASSERT_FLOAT_EQ(view->camera_fov, 1.2f, 0.0);
}

/* ---- Camera:ViewShake / Camera:ViewShakeEx (FlowCameraNodes.cpp) ---- */

static MovieViewShakeNodeHost shake_host(u32 player_view, u32 active_view) {
    MovieViewShakeNodeHost host;
    memset(&host, 0, sizeof(host));
    host.entity_is_local_player = true;
    host.has_client_actor = true;
    host.player_view = player_view;
    host.active_view = active_view;
    return host;
}

/* The node's port defaults (GetConfiguration). */
TEST(view_shake_node_ports_default_like_the_reference) {
    MovieViewShakeNodeInputs in;
    movie_view_shake_node_defaults(&in, false);
    ASSERT_FLOAT_EQ(in.duration, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(in.frequency, 10.0f, 0.0);
    ASSERT_FLOAT_EQ(in.randomness, 0.1f, 0.0);
    ASSERT_FLOAT_EQ(in.range_max, 30.0f, 0.0);
    ASSERT_FLOAT_EQ(in.angle.x, 0.0f, 0.0);
    movie_view_shake_node_defaults(&in, true);
    ASSERT_FLOAT_EQ(in.angle.y, 0.7f, 0.0);
    ASSERT_FLOAT_EQ(in.shift.z, 0.01f, 0.0);
    ASSERT_FLOAT_EQ(in.frequency, 12.0f, 0.0);
    ASSERT_FLOAT_EQ(in.randomness, 1.0f, 0.0);
    ASSERT_FLOAT_EQ(in.fade_out, 3.0f, 0.0);
    ASSERT_EQ(in.preset, 0);
}

/* ViewShake Trigger: angles in degrees become radians, the frequency port
 * is shakes per second (the view takes the period 1 / f), the amounts fall
 * off with distance as clamp((max - d) / (max - min), 0, 1), and the shake
 * id is FLOWGRAPH_SHAKE_ID 24, fading out over Duration. */
TEST(view_shake_node_trigger_sets_the_player_view_shake) {
    MovieViewSystem vs;
    MovieViewShakeNodeInputs in;
    MovieViewShakeNodeHost host;
    MovieView *view;
    u32 id;
    movie_view_system_init(&vs);
    id = movie_view_system_create_view(&vs, 1u);
    movie_view_system_set_active_view(&vs, id);
    host = shake_host(id, id);
    movie_view_shake_node_defaults(&in, false);
    in.angle = (MovieVec3){90.0f, 0.0f, 45.0f};
    in.shift = (MovieVec3){2.0f, 0.0f, 0.0f};
    in.duration = 2.5f;
    in.frequency = 4.0f;
    in.distance = 20.0f;
    in.range_min = 10.0f;
    in.range_max = 30.0f;
    in.ground_only = true;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
    view = movie_view_system_view(&vs, id);
    ASSERT_EQ(view->shake_count, 1u);
    ASSERT_EQ(view->shakes[0].id, 24);
    ASSERT_FLOAT_EQ(view->shakes[0].amount.x, 0.5f * 3.14159265f / 2.0f, 1e-6);
    ASSERT_FLOAT_EQ(view->shakes[0].amount.z, 0.5f * 3.14159265f / 4.0f, 1e-6);
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 1.0f, 1e-6);
    ASSERT_FLOAT_EQ(view->shakes[0].frequency, 0.25f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].randomness, 0.1f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].fade_out, 2.5f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].sustain, 0.0f, 0.0);
    ASSERT_TRUE(view->shakes[0].ground_only);
    ASSERT_TRUE(view->shakes[0].do_flip);
    /* beyond RangeMax nothing shakes; inside RangeMin it is full strength */
    in.distance = 40.0f;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 0.0f, 0.0);
    in.distance = 0.0f;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 2.0f, 0.0);
    /* a Frequency change alone updates only the frequency */
    in.frequency = 8.0f;
    in.shift.x = 9.0f;
    view->shakes[0].time_done = 0.3f;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, false, false, true, false));
    ASSERT_FLOAT_EQ(view->shakes[0].frequency, 0.125f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].time_done, 0.3f, 0.0);
    /* a zero frequency is passed as is (the view clamps it) */
    in.frequency = 0.0f;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
    ASSERT_FLOAT_EQ(view->shakes[0].frequency, 0.00001f, 0.0);
}

/* The node acts only for the local player's entity, on the first-person
 * view when it is the active view (or on the active view with View =
 * Current), and honours the vehicle restriction. Neither port active:
 * nothing. */
TEST(view_shake_node_needs_the_local_player_and_the_active_view) {
    MovieViewSystem vs;
    MovieViewShakeNodeInputs in;
    MovieViewShakeNodeHost host;
    u32 player, other;
    movie_view_system_init(&vs);
    player = movie_view_system_create_view(&vs, 1u);
    other = movie_view_system_create_view(&vs, 2u);
    movie_view_system_set_active_view(&vs, other);
    movie_view_shake_node_defaults(&in, false);
    in.shift.x = 1.0f;
    host = shake_host(player, other);
    ASSERT_FALSE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
    in.view = MOVIE_VIEW_SHAKE_CURRENT;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
    ASSERT_EQ(movie_view_system_view(&vs, other)->shake_count, 1u);
    ASSERT_EQ(movie_view_system_view(&vs, player)->shake_count, 0u);
    ASSERT_FALSE(movie_view_shake_node_activate(&vs, &host, &in, false, false, false, false));
    host.entity_is_local_player = false;
    ASSERT_FALSE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
    host = shake_host(player, player);
    in.view = MOVIE_VIEW_SHAKE_FIRST_PERSON;
    host.has_client_actor = false;
    ASSERT_FALSE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
    host.has_client_actor = true;
    in.restriction = MOVIE_VIEW_SHAKE_IN_VEHICLE;
    ASSERT_FALSE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
    host.in_vehicle = true;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
    in.restriction = MOVIE_VIEW_SHAKE_NO_VEHICLE;
    ASSERT_FALSE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
    host.player_view = 0u;
    in.restriction = MOVIE_VIEW_SHAKE_ANY;
    ASSERT_FALSE(movie_view_shake_node_activate(&vs, &host, &in, false, true, false, false));
}

/* ViewShakeEx: sustain, fade-in and fade-out, a sustain of -1 is
 * permanent, Stop fades the node's shake out, and a preset (1..4) replaces
 * every parameter port with its row (angles in degrees). */
TEST(view_shake_ex_node_sustains_stops_and_uses_presets) {
    MovieViewSystem vs;
    MovieViewShakeNodeInputs in;
    MovieViewShakeNodeHost host;
    MovieView *view;
    u32 id;
    movie_view_system_init(&vs);
    id = movie_view_system_create_view(&vs, 1u);
    movie_view_system_set_active_view(&vs, id);
    view = movie_view_system_view(&vs, id);
    host = shake_host(id, id);
    movie_view_shake_node_defaults(&in, true);
    in.sustain = 1.5f;
    in.fade_in = 0.5f;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, true, true, false, false));
    ASSERT_FLOAT_EQ(view->shakes[0].amount.x, 0.7f * 3.14159265f / 180.0f, 1e-7);
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.y, 0.01f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].frequency, 1.0f / 12.0f, 1e-7);
    ASSERT_FLOAT_EQ(view->shakes[0].sustain, 1.5f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].fade_in, 0.5f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].fade_out, 3.0f, 0.0);
    ASSERT_FALSE(view->shakes[0].permanent);
    in.sustain = -1.0f;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, true, true, false, false));
    ASSERT_TRUE(view->shakes[0].permanent);
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, true, true, false, true));
    ASSERT_TRUE(view->shakes[0].interrupted);
    /* preset 2, CloseExplosion: 0.9 degrees, shift 0.015, 14 Hz, fade 0 / 2.7 */
    in.preset = 2;
    in.angle = (MovieVec3){50.0f, 50.0f, 50.0f};
    in.distance = 100.0f;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, true, true, false, false));
    ASSERT_FLOAT_EQ(view->shakes[0].amount.y, 0.9f * 3.14159265f / 180.0f, 1e-7);
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 0.015f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].frequency, 1.0f / 14.0f, 1e-7);
    ASSERT_FLOAT_EQ(view->shakes[0].fade_in, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].fade_out, 2.7f, 1e-7);
    ASSERT_FALSE(view->shakes[0].interrupted);
    /* preset 3, SmallTremor: sustain 2, fade-in 1.2, 20 Hz */
    in.preset = 3;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, true, true, false, false));
    ASSERT_FLOAT_EQ(view->shakes[0].sustain, 2.0f, 0.0);
    ASSERT_FLOAT_EQ(view->shakes[0].fade_in, 1.2f, 1e-7);
    ASSERT_FLOAT_EQ(view->shakes[0].frequency, 1.0f / 20.0f, 1e-7);
    /* preset 4, SmallTremor2: 17 Hz */
    in.preset = 4;
    ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, true, true, false, false));
    ASSERT_FLOAT_EQ(view->shakes[0].frequency, 1.0f / 17.0f, 1e-7);
    /* an out-of-range preset uses the ports */
    in.angle = (MovieVec3){0.0f, 0.0f, 0.0f};
    in.shift = (MovieVec3){0.5f, 0.0f, 0.0f};
    in.frequency = 2.0f;
    in.distance = 0.0f;
    for (i32 preset = -1; preset <= 1000; preset += 1001 / 3) {
        in.preset = preset == 0 ? 5 : preset;
        ASSERT_TRUE(movie_view_shake_node_activate(&vs, &host, &in, true, true, false, false));
        ASSERT_FLOAT_EQ(view->shakes[0].amount.y, 0.0f, 0.0);
        ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 0.5f, 0.0);
        ASSERT_FLOAT_EQ(view->shakes[0].frequency, 0.5f, 0.0);
    }
}

TEST(environment_shake_defaults_and_zero_distance_match_the_reference) {
    MovieEnvironmentShake shake;
    MovieViewSystem vs;
    Scene scene;
    MovieVec3 origin = {0.0f, 0.0f, 0.0f};
    u32 id = shake_view(&vs, &scene);
    MovieView *view = movie_view_system_view(&vs, id);
    movie_environment_shake_init(&shake);
    ASSERT_FLOAT_EQ(shake.radius, 30.0f, 0.0f);
    ASSERT_FLOAT_EQ(shake.shake, 0.05f, 0.0f);
    ASSERT_EQ(view->entity_id, 1u);
    ASSERT_TRUE(movie_environment_shake_update(&shake, &vs, 1u, origin));
    ASSERT_EQ(view->shake_count, 1u);
    ASSERT_FLOAT_EQ(view->shakes[0].amount.x, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(view->shakes[0].amount.y, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(view->shakes[0].amount.z, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 0.025f, 1e-7f);
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.y, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.z, 0.025f, 1e-7f);
    ASSERT_FLOAT_EQ(view->shakes[0].fade_in, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(view->shakes[0].fade_out, 0.1f, 0.0f);
    ASSERT_FLOAT_EQ(view->shakes[0].sustain, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(view->shakes[0].frequency, 0.0225f, 0.0f);
    ASSERT_FLOAT_EQ(view->shakes[0].randomness, 1.5f, 0.0f);
    ASSERT_EQ(view->shakes[0].id, 1);
    ASSERT_TRUE(view->shakes[0].do_flip);
    ASSERT_FALSE(view->shakes[0].ground_only);
    ASSERT_TRUE(movie_environment_shake_update(&shake, &vs, 1u, origin));
    ASSERT_EQ(view->shake_count, 1u);
}

TEST(environment_shake_uses_squared_distance_falloff_and_a_strict_boundary) {
    MovieEnvironmentShake shake;
    MovieViewSystem vs;
    Scene scene;
    MovieVec3 client = {15.0f, 0.0f, 0.0f};
    u32 id = shake_view(&vs, &scene);
    MovieView *view = movie_view_system_view(&vs, id);
    movie_environment_shake_init(&shake);
    shake.position.x = 5.0f;
    shake.shake = 0.2f;
    ASSERT_TRUE(movie_environment_shake_update(&shake, &vs, 1u, client));
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 0.2f * (1.0f - 100.0f / 900.0f) * 0.5f, 1e-7f);
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.z, view->shakes[0].amount_vector.x, 0.0f);
    client.x = 5.0f;
    client.y = 6.0f;
    client.z = 8.0f;
    movie_view_reset_shaking(&vs, id);
    ASSERT_TRUE(movie_environment_shake_update(&shake, &vs, 1u, client));
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 0.2f * (1.0f - 100.0f / 900.0f) * 0.5f, 1e-7f);
    view->shakes[0].time_done = 0.25f;
    client.y = 0.0f;
    client.z = 0.0f;
    client.x = 35.0f;
    ASSERT_FALSE(movie_environment_shake_update(&shake, &vs, 1u, client));
    ASSERT_FLOAT_EQ(view->shakes[0].time_done, 0.25f, 0.0f);
    client.x = 36.0f;
    ASSERT_FALSE(movie_environment_shake_update(&shake, &vs, 1u, client));
    ASSERT_FLOAT_EQ(view->shakes[0].time_done, 0.25f, 0.0f);
    shake.radius = 20.0f;
    client.x = 5.0f + 10.0f;
    movie_view_reset_shaking(&vs, id);
    ASSERT_TRUE(movie_environment_shake_update(&shake, &vs, 1u, client));
    ASSERT_FLOAT_EQ(view->shakes[0].amount_vector.x, 0.2f * 0.75f * 0.5f, 1e-7f);
}

TEST(environment_shake_range_query_matches_the_strict_update_boundary) {
    MovieEnvironmentShake shake;
    MovieViewSystem vs;
    Scene scene;
    MovieVec3 client = {0.0f, 0.0f, 0.0f};
    (void)shake_view(&vs, &scene);
    movie_environment_shake_init(&shake);
    ASSERT_TRUE(movie_environment_shake_in_range(&shake, client));
    ASSERT_TRUE(movie_environment_shake_update(&shake, &vs, 1u, client));
    client.x = 30.0f;
    ASSERT_FALSE(movie_environment_shake_in_range(&shake, client));
    ASSERT_FALSE(movie_environment_shake_update(&shake, &vs, 1u, client));
    client.x = 31.0f;
    ASSERT_FALSE(movie_environment_shake_in_range(&shake, client));
    ASSERT_FALSE(movie_environment_shake_update(&shake, &vs, 1u, client));
    shake.radius = 20.0f;
    client.x = 15.0f;
    ASSERT_TRUE(movie_environment_shake_in_range(&shake, client));
    ASSERT_TRUE(movie_environment_shake_update(&shake, &vs, 1u, client));
}

TEST(environment_shake_requires_the_client_view_not_an_active_other_view) {
    MovieEnvironmentShake shake;
    MovieViewSystem vs;
    Scene scene;
    MovieVec3 origin = {0.0f, 0.0f, 0.0f};
    movie_view_system_init(&vs);
    scene_init(&scene);
    u32 other = movie_view_system_create_view(&vs, 8u);
    movie_view_system_set_active_view(&vs, other);
    movie_environment_shake_init(&shake);
    ASSERT_FALSE(movie_environment_shake_update(&shake, &vs, 1u, origin));
    ASSERT_EQ(movie_view_system_view(&vs, other)->shake_count, 0u);
    u32 client = movie_view_system_create_view(&vs, 1u);
    ASSERT_TRUE(movie_environment_shake_update(&shake, &vs, 1u, origin));
    ASSERT_EQ(movie_view_system_view(&vs, client)->shake_count, 1u);
    ASSERT_EQ(movie_view_system_view(&vs, other)->shake_count, 0u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(params_start_like_the_reference_constructor);
    RUN_TEST(blend_from_starts_at_the_old_view_and_closes_the_gap);
    RUN_TEST(blend_offset_never_overshoots);
    RUN_TEST(blend_rotation_offset_never_overshoots);
    RUN_TEST(blend_off_clears_the_offsets);
    RUN_TEST(default_camera_switch_is_a_cut_both_ways);
    RUN_TEST(blend_in_starts_the_sequence_camera_at_the_previous_view);
    RUN_TEST(blend_in_needs_both_speeds);
    RUN_TEST(blend_out_starts_the_own_view_at_the_sequence_camera);
    RUN_TEST(second_sequence_camera_keeps_the_pre_sequence_view);
    RUN_TEST(end_cut_scene_hands_back_and_removes_its_views);
    RUN_TEST(camera_reuses_the_entity_view);
    RUN_TEST(sequence_camera_overrides_the_active_view_only_in_a_cut_scene);
    RUN_TEST(blend_rotation_offset_keeps_a_non_commuting_old_rotation);
    RUN_TEST(update_unlinks_a_gone_entity);
    RUN_TEST(full_table_refuses_new_views);
    RUN_TEST(shake_params_start_like_the_reference_constructor);
    RUN_TEST(shake_fades_out_flips_and_stops);
    RUN_TEST(shake_turns_the_view_and_its_shift_by_the_last_rotation);
    RUN_TEST(stop_shake_fades_it_out_in_half_a_second);
    RUN_TEST(set_shake_reuses_the_id_and_follows_the_multiplier);
    RUN_TEST(shake_randomness_follows_the_reference_generator);
    RUN_TEST(full_shake_table_ignores_new_ids);
    RUN_TEST(final_damping_halves_the_rotation_at_a_tenth_of_a_second);
    RUN_TEST(a_long_frame_does_not_overshoot_the_goal);
    RUN_TEST(shake_rotation_applies_in_the_view_frame);
    RUN_TEST(the_view_frustum_follows_the_reference_defaults);
    RUN_TEST(view_shake_node_ports_default_like_the_reference);
    RUN_TEST(view_shake_node_trigger_sets_the_player_view_shake);
    RUN_TEST(view_shake_node_needs_the_local_player_and_the_active_view);
    RUN_TEST(view_shake_ex_node_sustains_stops_and_uses_presets);
    RUN_TEST(environment_shake_defaults_and_zero_distance_match_the_reference);
    RUN_TEST(environment_shake_uses_squared_distance_falloff_and_a_strict_boundary);
    RUN_TEST(environment_shake_range_query_matches_the_strict_update_boundary);
    RUN_TEST(environment_shake_requires_the_client_view_not_an_active_other_view);
TEST_MAIN_END()
