/* test_movie_view.c - the reference view system camera hand-over
 * (CViewSystem::SetActiveCamera / ClearCutsceneViews, CView::Update and the
 * SViewParams blend). */

#include "test_framework.h"

#include <math.h>
#include <movie/movie_view.h>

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

TEST_MAIN_BEGIN()
    RUN_TEST(params_start_like_the_reference_constructor);
    RUN_TEST(blend_from_starts_at_the_old_view_and_closes_the_gap);
    RUN_TEST(blend_offset_never_overshoots);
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
TEST_MAIN_END()
