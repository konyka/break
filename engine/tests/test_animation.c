/* ==========================================================================
 *  test_animation.c — Unit tests for animation blend state + IK + clip.
 * ========================================================================== */

#include "test_framework.h"
#include <stdint.h>
#include <animation/animation.h>
#include <animation/animation_test_hooks.h>
#include <core/log.h>
#include <animation/skeleton.h>
#include "../src/animation/skeleton_socket.c"
#include "../src/animation/anim_locomotion.c"
#include <math.h>

/* RHI stubs for skeleton.c linkage */
RHIBuffer rhi_buffer_create(RHIDevice *dev, const RHIBufferDesc *desc) {
    (void)dev; (void)desc;
    RHIBuffer b = {.index = 1, .generation = 1};
    return b;
}
void rhi_buffer_destroy(RHIDevice *dev, RHIBuffer buf) { (void)dev; (void)buf; }
void rhi_buffer_update(RHIDevice *dev, RHIBuffer buf, const void *data, usize size) {
    (void)dev; (void)buf; (void)data; (void)size;
}
void rhi_buffer_update_region(RHIDevice *dev, RHIBuffer buf, usize offset,
                              const void *data, usize size) {
    (void)dev; (void)buf; (void)offset; (void)data; (void)size;
}
u32 rhi_frame_index(RHIDevice *dev) { (void)dev; return 0u; }

/* ---- Helpers to build simple AnimClips ---- */

/* AnimClip is ~328KB, must be static to avoid stack overflow */
static AnimClip g_clips[9];

static void init_translation_clip(AnimClip *clip, u32 joint, f32 dur,
                                 f32 x0, f32 y0, f32 z0,
                                 f32 x1, f32 y1, f32 z1)
{
    anim_clip_init(clip, dur, false);
    f32 times[2] = {0.0f, dur};
    f32 values[2][4] = {{x0, y0, z0, 0.0f}, {x1, y1, z1, 0.0f}};
    anim_clip_add_channel(clip, joint, ANIM_PATH_TRANSLATION, 2,
                          times, (const f32 *)values);
}

/* ----------------------------------------------------------------------- */
/*  Blend state lifecycle                                                    */
/* ----------------------------------------------------------------------- */

TEST(blend_state_init)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 10);
    ASSERT_EQ(st.bone_count, 10u);
    ASSERT_EQ(st.layer_count, 0u);
    /* Bind pose: identity rotations */
    ASSERT_TRUE(fabsf(st.local_rotations[0].e[3] - 1.0f) < 0.001f);
    /* Bind pose: zero translations */
    ASSERT_TRUE(fabsf(st.local_positions[0].e[0]) < 0.001f);
    anim_blend_state_destroy(&st);
}

/* ----------------------------------------------------------------------- */
/*  Layer operations                                                         */
/* ----------------------------------------------------------------------- */

TEST(layer_play_sets_active)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    anim_layer_play(&st, 0, 0, 1.0f, true);
    ASSERT_TRUE(st.layers[0].active);
    ASSERT_TRUE(fabsf(st.layers[0].speed - 1.0f) < 0.001f);
    ASSERT_TRUE(st.layers[0].looping);
    ASSERT_EQ(st.layer_count, 1u);
    anim_blend_state_destroy(&st);
}

TEST(layer_weight_clamped)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    anim_layer_set_weight(&st, 0, 1.5f);
    ASSERT_TRUE(fabsf(st.layers[0].weight - 1.0f) < 0.001f);
    anim_layer_set_weight(&st, 0, -0.5f);
    ASSERT_TRUE(fabsf(st.layers[0].weight) < 0.001f);
    anim_blend_state_destroy(&st);
}

TEST(layer_stop)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    anim_layer_play(&st, 0, 0, 1.0f, true);
    ASSERT_TRUE(st.layers[0].active);
    anim_layer_stop(&st, 0);
    ASSERT_TRUE(!st.layers[0].active);
    ASSERT_TRUE(fabsf(st.layers[0].weight) < 0.001f);
    anim_blend_state_destroy(&st);
}

TEST(bone_mask_filters)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    /* Mask: only bone 0 */
    anim_layer_set_bone_mask(&st, 0, 1ULL << 0);
    ASSERT_EQ(st.layers[0].bone_mask, 1ULL);
    /* Mask 0 = no filtering */
    anim_layer_set_bone_mask(&st, 0, 0);
    ASSERT_EQ(st.layers[0].bone_mask, 0ULL);
    anim_blend_state_destroy(&st);
}

TEST(joint_enable_defaults_and_all_joints)
{
    AnimBlendState st;
    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    for (u32 layer = 0; layer < ANIM_MAX_LAYERS; ++layer) {
        for (u32 joint = 0; joint < ANIM_BLEND_MAX_BONES; ++joint) {
            ASSERT_TRUE(anim_layer_joint_enabled(&st, layer, joint));
            ASSERT_TRUE(anim_layer_set_joint_enabled(&st, layer, joint, false));
            ASSERT_FALSE(anim_layer_joint_enabled(&st, layer, joint));
            ASSERT_TRUE(anim_layer_set_joint_enabled(&st, layer, joint, true));
            ASSERT_TRUE(anim_layer_joint_enabled(&st, layer, joint));
        }
    }
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 2u, 64u, false));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 2u, 64u, false));
    ASSERT_EQ(st.layers[2].joint_enabled[64], 0u);
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 2u, 63u));
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 1u, 64u));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 2u, 64u, true));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 2u, 64u, true));
    ASSERT_EQ(st.layers[2].joint_enabled[64], 1u);
    anim_blend_state_destroy(&st);
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, 0u));
}

TEST(joint_enable_invalid_calls_are_atomic)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 layer = 0; layer < ANIM_MAX_LAYERS; ++layer) {
        for (u32 joint = 0; joint < ANIM_BLEND_MAX_BONES; ++joint) {
            ASSERT_EQ(st.layers[layer].joint_enabled[joint], 1u);
        }
    }
    AnimBlendState before;
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_set_joint_enabled(NULL, 0u, 0u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, ANIM_MAX_LAYERS, 0u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, ANIM_MAX_LAYERS + 1u, 0u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 0u, 4u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 0u, 5u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 0u, 127u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 0u, 128u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_joint_enabled(NULL, 0u, 0u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, ANIM_MAX_LAYERS, 0u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, ANIM_MAX_LAYERS + 1u, 0u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, 4u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, 5u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, 127u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, 128u));
    anim_blend_state_destroy(&st);
}

/* ----------------------------------------------------------------------- */
/*  Blend evaluation with translation clip                                 */
/* ----------------------------------------------------------------------- */

TEST(blend_evaluate_translation)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);

    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);

    anim_layer_play(&st, 0, 0, 1.0f, false);
    /* Evaluate at t=0 → position should be near (0,0,0) */
    anim_blend_evaluate(&st, 0.0f, g_clips, 1);
    ASSERT_TRUE(fabsf(st.local_positions[0].e[0]) < 0.1f);

    /* Evaluate at dt=0.5 → position should be near (5,0,0) */
    anim_blend_evaluate(&st, 0.5f, g_clips, 1);
    ASSERT_TRUE(fabsf(st.local_positions[0].e[0] - 5.0f) < 0.5f);

    /* Evaluate at dt=0.5 more → position near (10,0,0) */
    anim_blend_evaluate(&st, 0.5f, g_clips, 1);
    ASSERT_TRUE(fabsf(st.local_positions[0].e[0] - 10.0f) < 0.5f);

    anim_blend_state_destroy(&st);
}

TEST(blend_evaluate_two_layers)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);

    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 1, 1.0f, 0, 0, 0, 0, 20, 0);

    anim_layer_play(&st, 0, 0, 1.0f, false);
    anim_layer_set_bone_mask(&st, 0, 1ULL << 0);  /* only bone 0 */
    anim_layer_play(&st, 1, 1, 1.0f, false);
    anim_layer_set_bone_mask(&st, 1, 1ULL << 1);  /* only bone 1 */
    anim_blend_evaluate(&st, 0.5f, g_clips, 2);
    /* Bone 0.x should be > 0 (animated by layer 0) */
    ASSERT_TRUE(st.local_positions[0].e[0] > 0.5f);
    /* Bone 1.y should be > 0 (animated by layer 1) */
    ASSERT_TRUE(st.local_positions[1].e[1] > 0.5f);

    anim_blend_state_destroy(&st);
}

TEST(joint_enable_filters_high_bones_and_respects_legacy_mask)
{
    AnimBlendState st;
    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    init_translation_clip(&g_clips[0], 64u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 8.0f, 1e-6f);

    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 0u, 64u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 0.0f, 1e-6f);

    anim_layer_set_bone_mask(&st, 0u, 0u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 0.0f, 1e-6f);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 0.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 0u, 64u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(joint_enable_is_per_layer_through_last_bone)
{
    AnimBlendState st;
    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    init_translation_clip(&g_clips[0], 127u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 127u, 1.0f, 10, 0, 0, 10, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 1u, 1.0f, false);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 0);
    anim_layer_set_bone_mask(&st, 1u, 1ULL << 0);

    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[127].e[0], 10.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 1u, 127u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[127].e[0], 6.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 0u, 127u));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 1u, 127u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[127].e[0], 10.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(joint_enable_composes_with_legacy_bit_63)
{
    AnimBlendState st;
    init_translation_clip(&g_clips[0], 63u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 63);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 8.0f, 1e-6f);

    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 63);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 0u, 63u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    anim_layer_set_bone_mask(&st, 0u, 0u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 0u, 63u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(legacy_mask_still_excludes_unselected_low_bone)
{
    AnimBlendState st;
    anim_blend_state_init(&st, ANIM_BLEND_MAX_BONES);
    init_translation_clip(&g_clips[0], 63u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    anim_layer_set_bone_mask(&st, 0u, 1ULL << 63);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(additive_layer_leaves_unaddressed_bones_untouched)
{
    /* R305: an additive layer must only affect the bones its clip animates.
     * Bones the additive clip does NOT address must keep the value produced by
     * the layers below it. The old code seeded the scratch buffer from the
     * running output for additive layers too, so an unaddressed bone had
     *   pos += pos*w  (=> doubled at w=1), rot *= frac(rot), scale rescaled,
     * corrupting every bone outside the additive clip's channels. */
    AnimBlendState st;
    anim_blend_state_init(&st, 4);

    /* Base (OVERRIDE) layer places bone 1 at x=6 and leaves bone 0 at bind. */
    init_translation_clip(&g_clips[0], 1, 1.0f, 6, 0, 0, 6, 0, 0);
    /* Additive layer animates ONLY bone 0 (delta +2 on x); never touches bone 1. */
    init_translation_clip(&g_clips[1], 0, 1.0f, 2, 0, 0, 2, 0, 0);

    anim_layer_play(&st, 0, 0, 1.0f, false);
    anim_layer_play(&st, 1, 1, 1.0f, false);
    anim_layer_set_mode(&st, 1, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1, 1.0f);

    anim_blend_evaluate(&st, 0.0f, g_clips, 2);

    /* Bone 0: additive delta applied on top of bind (0) → x ≈ 2. */
    ASSERT_TRUE(fabsf(st.local_positions[0].e[0] - 2.0f) < 0.01f);
    /* Bone 1: NOT animated by the additive clip → must stay at the base x=6.
     * Pre-fix it became 6 + 6*1 = 12 (its own transform added back onto itself). */
    ASSERT_TRUE(fabsf(st.local_positions[1].e[0] - 6.0f) < 0.01f);

    anim_blend_state_destroy(&st);
}

TEST(additive_crossfade_leaves_unaddressed_bones_untouched)
{
    /* R350: crossfade TO-clip seed must use bind pose for ADDITIVE layers
     * (same contract as the main sample path / R305). Seeding from local_*
     * made unaddressed bones lerp toward the running pose then add that delta. */
    AnimBlendState st;
    anim_blend_state_init(&st, 4);

    init_translation_clip(&g_clips[0], 1, 1.0f, 6, 0, 0, 6, 0, 0); /* base bone1 */
    init_translation_clip(&g_clips[1], 0, 1.0f, 2, 0, 0, 2, 0, 0); /* add from bone0 */
    init_translation_clip(&g_clips[2], 0, 1.0f, 4, 0, 0, 4, 0, 0); /* add to bone0 */

    anim_layer_play(&st, 0, 0, 1.0f, false);
    anim_layer_play(&st, 1, 1, 1.0f, false);
    anim_layer_set_mode(&st, 1, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1, 1.0f);
    anim_crossfade(&st, 1, 2, 1.0f);

    anim_blend_evaluate(&st, 0.5f, g_clips, 3);
    ASSERT_TRUE(st.crossfade.active);
    /* Bone 1 must remain the base OVERRIDE value; pre-fix drifted toward ~9. */
    ASSERT_TRUE(fabsf(st.local_positions[1].e[0] - 6.0f) < 0.01f);

    anim_blend_state_destroy(&st);
}

/* ----------------------------------------------------------------------- */
/*  Crossfade                                                                */
/* ----------------------------------------------------------------------- */

TEST(crossfade_instant)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);

    anim_layer_play(&st, 0, 0, 1.0f, false);
    /* Instant crossfade (duration=0) */
    anim_crossfade(&st, 0, 1, 0.0f);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_TRUE(!st.crossfade.active);
    anim_blend_state_destroy(&st);
}

TEST(crossfade_gradual)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0, 1.0f, 0, 0, 0, 20, 0, 0);

    anim_layer_play(&st, 0, 0, 1.0f, false);
    anim_crossfade(&st, 0, 1, 1.0f);
    ASSERT_TRUE(st.crossfade.active);

    /* Evaluate halfway through crossfade */
    anim_blend_evaluate(&st, 0.5f, g_clips, 2);
    /* R269: at t=0.5, fade_t=0.5, from-clip x=10*0.5=5, to-clip x=20*0.5=10,
     * so the blended x must be lerp(5,10,0.5)=7.5 — the to-clip MUST contribute.
     * The pre-fix code never sampled the to-clip and produced x=5 (from only),
     * which still passed the old loose 1<x<19 bound. */
    f32 x = st.local_positions[0].e[0];
    ASSERT_TRUE(x > 1.0f && x < 19.0f);
    ASSERT_FLOAT_EQ(x, 7.5f, 0.01f);

    /* Complete the crossfade */
    anim_blend_evaluate(&st, 0.6f, g_clips, 2);
    ASSERT_TRUE(!st.crossfade.active);
    ASSERT_EQ(st.layers[0].clip_index, 1u);

    anim_blend_state_destroy(&st);
}

TEST(crossfade_gradual_nonloop_restarts_at_origin)
{
    /* R351: after a gradual crossfade completes on a non-looping layer, time
     * must reset to 0 (like instant crossfade). Leaving the from-clip clock
     * made the next evaluate clamp to to_duration and snap to the end pose. */
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0, 1.0f, 0, 0, 0, 20, 0, 0);

    anim_layer_play(&st, 0, 0, 1.0f, false);
    anim_crossfade(&st, 0, 1, 1.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2);
    anim_blend_evaluate(&st, 0.6f, g_clips, 2);
    ASSERT_TRUE(!st.crossfade.active);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 1e-5f);

    /* Sample at the restarted origin — to-clip key0 is x=0, not end x=20. */
    anim_blend_evaluate(&st, 0.0f, g_clips, 2);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 0.0f, 0.01f);

    anim_blend_state_destroy(&st);
}

TEST(play_cancels_active_crossfade)
{
    /* R351: play/stop must clear crossfade or fade_done overwrites clip_index. */
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0, 1.0f, 0, 0, 0, 20, 0, 0);

    anim_layer_play(&st, 0, 0, 1.0f, true);
    anim_crossfade(&st, 0, 1, 1.0f);
    ASSERT_TRUE(st.crossfade.active);
    anim_layer_play(&st, 0, 0, 1.0f, true);
    ASSERT_TRUE(!st.crossfade.active);
    ASSERT_EQ(st.layers[0].clip_index, 0u);

    anim_crossfade(&st, 0, 1, 1.0f);
    ASSERT_TRUE(st.crossfade.active);
    anim_layer_stop(&st, 0);
    ASSERT_TRUE(!st.crossfade.active);

    anim_blend_state_destroy(&st);
}

TEST(crossfade_other_layer_commits_previous)
{
    /* R352: starting a crossfade on layer B must commit layer A's pending fade. */
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0, 1.0f, 0, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[2], 0, 1.0f, 0, 0, 0, 30, 0, 0);

    anim_layer_play(&st, 0, 0, 1.0f, false);
    anim_layer_play(&st, 1, 0, 1.0f, false);
    anim_crossfade(&st, 0, 1, 1.0f);
    ASSERT_TRUE(st.crossfade.active);
    ASSERT_EQ(st.crossfade.layer_index, 0u);

    anim_crossfade(&st, 1, 2, 1.0f);
    ASSERT_EQ(st.layers[0].clip_index, 1u); /* committed to_clip */
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 1e-5f);
    ASSERT_TRUE(st.crossfade.active);
    ASSERT_EQ(st.crossfade.layer_index, 1u);

    anim_blend_state_destroy(&st);
}

TEST(nonloop_negative_speed_clamps_to_origin)
{
    /* R352: non-looping negative speed must clamp time to 0, not go negative. */
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);

    anim_layer_play(&st, 0, 0, -1.0f, false);
    st.layers[0].time = 0.25f;
    anim_blend_evaluate(&st, 0.5f, g_clips, 1);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 1e-5f);

    anim_blend_state_destroy(&st);
}

TEST(ik_solve_skips_out_of_range_bones)
{
    /* R352: out-of-range chain indices must not touch rotations[]. */
    AnimBlendState st;
    anim_blend_state_init(&st, 2);
    Quat before0 = st.local_rotations[0];
    Quat before1 = st.local_rotations[1];
    Mat4 world[2];
    world[0] = mat4_identity();
    world[1] = mat4_identity();

    IKSystem ik;
    anim_ik_init(&ik);
    anim_ik_set_target(&ik, 0, 0, 1, 99, (Vec3){{0, 1, 0}}, (Vec3){{1, 0, 0}});
    anim_ik_set_weight(&ik, 0, 1.0f);
    anim_ik_solve(&ik, st.local_positions, st.local_rotations, world, 2);

    ASSERT_TRUE(fabsf(st.local_rotations[0].e[0] - before0.e[0]) < 1e-6f);
    ASSERT_TRUE(fabsf(st.local_rotations[0].e[3] - before0.e[3]) < 1e-6f);
    ASSERT_TRUE(fabsf(st.local_rotations[1].e[0] - before1.e[0]) < 1e-6f);
    ASSERT_TRUE(fabsf(st.local_rotations[1].e[3] - before1.e[3]) < 1e-6f);

    anim_blend_state_destroy(&st);
}

/* ----------------------------------------------------------------------- */
/*  AnimClip                                                                 */
/* ----------------------------------------------------------------------- */

TEST(anim_clip_init_basic)
{
    AnimClip clip;
    anim_clip_init(&clip, 2.5f, true);
    ASSERT_TRUE(fabsf(clip.duration - 2.5f) < 0.001f);
    ASSERT_TRUE(clip.loop);
    ASSERT_TRUE(clip.playing);
    ASSERT_EQ(clip.channel_count, 0u);
}

TEST(blend_evaluate_step_holds_keyframe)
{
    /* R251: a STEP sampler must hold keyframe k0 across the segment, not lerp.
     * A LINEAR clip 0->10 over 1s reads 5 at t=0.5; STEP must read 0, then jump
     * to 10 only once time reaches the final keyframe. */
    AnimBlendState st;
    anim_blend_state_init(&st, 4);

    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    g_clips[0].channels[0].interp = ANIM_INTERP_STEP;

    anim_layer_play(&st, 0, 0, 1.0f, false);

    /* t=0.5: held at keyframe 0 (0.0), NOT the linear midpoint (5.0). */
    anim_blend_evaluate(&st, 0.5f, g_clips, 1);
    ASSERT_TRUE(fabsf(st.local_positions[0].e[0]) < 0.001f);

    /* Advance to the end (time -> 1.0, clamped): STEP now yields the last key. */
    anim_blend_evaluate(&st, 0.5f, g_clips, 1);
    ASSERT_TRUE(fabsf(st.local_positions[0].e[0] - 10.0f) < 0.001f);

    anim_blend_state_destroy(&st);
}

TEST(skeleton_evaluate_step_holds_keyframe)
{
    /* R252: skeleton_evaluate (legacy skinning path, used when BREAK_ANIM_BLEND is
     * unset) must honor STEP like clip_sample. LINEAR 0->10 over 1s reads 5 at
     * t=0.5; STEP must hold 0, then reach 10 only at the final keyframe. */
    Skeleton sk;
    skeleton_init(&sk, NULL);
    u32 parents[1] = { UINT32_MAX };          /* single root joint */
    Mat4 inv_bind[1] = { mat4_identity() };
    skeleton_set_joints(&sk, 1, parents, inv_bind);

    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    g_clips[0].channels[0].interp = ANIM_INTERP_STEP;

    /* Single joint + identity inverse-bind: current_pose[0] == local TRS;
     * translation is the column-major e[3][*] row. */
    g_clips[0].time = 0.5f;
    skeleton_evaluate(&sk, &g_clips[0], 0.0f);
    ASSERT_TRUE(fabsf(sk.current_pose[0].e[3][0]) < 0.001f);   /* held at key 0 */

    g_clips[0].time = 1.0f;
    skeleton_evaluate(&sk, &g_clips[0], 0.0f);
    ASSERT_TRUE(fabsf(sk.current_pose[0].e[3][0] - 10.0f) < 0.001f); /* final key */

    skeleton_shutdown(&sk);
}

TEST(anim_clip_add_channel)
{
    AnimClip clip;
    anim_clip_init(&clip, 1.0f, false);
    f32 times[3] = {0.0f, 0.5f, 1.0f};
    f32 values[3][4] = {{1,0,0,0}, {2,0,0,0}, {3,0,0,0}};
    anim_clip_add_channel(&clip, 0, ANIM_PATH_TRANSLATION, 3,
                          times, (const f32 *)values);
    ASSERT_EQ(clip.channel_count, 1u);
    ASSERT_EQ(clip.channels[0].keyframe_count, 3u);
    ASSERT_EQ(clip.channels[0].joint_index, 0u);
}

/* ----------------------------------------------------------------------- */
/*  IK system                                                                */
/* ----------------------------------------------------------------------- */

/* Apply the world-space delta rotations from anim_ik_two_bone to the chain
 * and return the resulting tip position: the root delta swings the whole
 * chain about root_pos, then the mid delta bends the tip about the already
 * rotated mid joint. The mid delta is expressed in the (rotated) root frame
 * — anim_ik_solve pre-multiplies each bone's local rotation by its delta —
 * so the tip vector is rotated by root_rot * mid_rot. */
static Vec3 ik_solved_tip(Vec3 root_pos, Vec3 mid_pos, Vec3 tip_pos,
                          Quat root_rot, Quat mid_rot)
{
    Vec3 mid2 = vec3_add(root_pos,
        quat_rotate_vec3(root_rot, vec3_sub(mid_pos, root_pos)));
    Quat tip_rot = quat_mul(root_rot, mid_rot);
    return vec3_add(mid2,
        quat_rotate_vec3(tip_rot, vec3_sub(tip_pos, mid_pos)));
}

/* The chain 1 -> 2 -> 3 hangs under joint 0, which is rotated 1 rad about
 * Z. anim_ik_solve must convert the world-space deltas into each joint's
 * local frame so the recomputed tip lands on the reachable target; applying
 * them directly to the local rotations only works under an unrotated parent. */
static Skeleton g_ik_skel;

TEST(ik_solve_reaches_target_under_rotated_parent)
{
    const u32 parents[4] = {UINT32_MAX, 0u, 1u, 2u};
    Mat4 inv_bind[4];
    for (u32 i = 0; i < 4u; i++) inv_bind[i] = mat4_identity();
    skeleton_init(&g_ik_skel, NULL);
    skeleton_set_joints(&g_ik_skel, 4u, parents, inv_bind);

    Vec3 pos[4] = {{{0, 0, 0}}, {{0, 1, 0}}, {{0.2f, 1, 0}}, {{0, 1, 0.1f}}};
    Quat rot[4] = {
        quat_from_axis_angle((Vec3){{0, 0, 1}}, 1.0f),
        QUAT_IDENTITY, QUAT_IDENTITY, QUAT_IDENTITY,
    };
    Vec3 scl[4] = {{{1, 1, 1}}, {{1, 1, 1}}, {{1, 1, 1}}, {{1, 1, 1}}};
    Mat4 world[4];
    skeleton_compute_world_transforms(&g_ik_skel, pos, rot, scl, world);

    Vec3 root = {{world[1].e[3][0], world[1].e[3][1], world[1].e[3][2]}};
    Vec3 target = vec3_add(root, (Vec3){{0.9f, 0.4f, 0.7f}});

    IKSystem ik;
    anim_ik_init(&ik);
    anim_ik_set_target(&ik, 0, 1u, 2u, 3u, target, (Vec3){{0, 0, 5}});
    anim_ik_solve(&ik, pos, rot, world, 4u);
    skeleton_compute_world_transforms(&g_ik_skel, pos, rot, scl, world);

    ASSERT_FLOAT_EQ(world[3].e[3][0], target.e[0], 2e-3f);
    ASSERT_FLOAT_EQ(world[3].e[3][1], target.e[1], 2e-3f);
    ASSERT_FLOAT_EQ(world[3].e[3][2], target.e[2], 2e-3f);
    /* Joint 0 is not part of the chain and keeps its rotation. */
    ASSERT_FLOAT_EQ(world[0].e[0][1], sinf(1.0f), 1e-5f);
    skeleton_shutdown(&g_ik_skel);
}

TEST(ik_init)
{
    IKSystem ik;
    anim_ik_init(&ik);
    ASSERT_EQ(ik.target_count, 0u);
}

TEST(ik_set_target)
{
    IKSystem ik;
    anim_ik_init(&ik);
    Vec3 target = {{5, 0, 0}};
    Vec3 pole   = {{0, 1, 0}};
    anim_ik_set_target(&ik, 0, 0, 1, 2, target, pole);
    ASSERT_TRUE(ik.targets[0].active);
    ASSERT_EQ(ik.target_count, 1u);
    ASSERT_EQ(ik.targets[0].chain_root, 0u);
    ASSERT_EQ(ik.targets[0].chain_mid, 1u);
    ASSERT_EQ(ik.targets[0].chain_tip, 2u);
}

TEST(ik_weight_clamped)
{
    IKSystem ik;
    anim_ik_init(&ik);
    Vec3 t = {{0,0,0}}, p = {{0,1,0}};
    anim_ik_set_target(&ik, 0, 0, 1, 2, t, p);
    anim_ik_set_weight(&ik, 0, 2.0f);
    ASSERT_TRUE(fabsf(ik.targets[0].weight - 1.0f) < 0.001f);
    anim_ik_set_weight(&ik, 0, -1.0f);
    ASSERT_TRUE(fabsf(ik.targets[0].weight) < 0.001f);
}

TEST(ik_two_bone_solver)
{
    /* Simple 2-bone chain: root(0,0,0) -> mid(0,1,0) -> tip(0,2,0)
     * Target: (1, 1, 0) — should produce non-identity rotations */
    Vec3 root_pos = {{0, 0, 0}};
    Vec3 mid_pos  = {{0, 1, 0}};
    Vec3 tip_pos  = {{0, 2, 0}};
    Vec3 target   = {{1, 1, 0}};
    Vec3 pole     = {{0, 0, 1}};

    Quat root_rot, mid_rot;
    anim_ik_two_bone(root_pos, mid_pos, tip_pos, target, pole,
                     &root_rot, &mid_rot);

    /* Rotations should be non-identity (some rotation applied) */
    f32 root_angle = fabsf(root_rot.e[0]) + fabsf(root_rot.e[1]) +
                     fabsf(root_rot.e[2]);
    f32 mid_angle  = fabsf(mid_rot.e[0]) + fabsf(mid_rot.e[1]) +
                     fabsf(mid_rot.e[2]);
    ASSERT_TRUE(root_angle > 0.01f || mid_angle > 0.01f);

    /* R551-G: the solved chain tip must actually reach the target. */
    Vec3 tip = ik_solved_tip(root_pos, mid_pos, tip_pos, root_rot, mid_rot);
    ASSERT_FLOAT_EQ(tip.e[0], target.e[0], 1e-3f);
    ASSERT_FLOAT_EQ(tip.e[1], target.e[1], 1e-3f);
    ASSERT_FLOAT_EQ(tip.e[2], target.e[2], 1e-3f);
}

TEST(ik_two_bone_unreachable_target)
{
    /* Target beyond full extension: |(3,3,0)| ~= 4.24 > lab+lcb = 2.
     * anim_ik_two_bone clamps the reach to lab+lcb-0.001 and extends the
     * chain straight at the target, so the tip must land on the nearest
     * reachable point along the target direction. */
    Vec3 root_pos = {{0, 0, 0}};
    Vec3 mid_pos  = {{0, 1, 0}};
    Vec3 tip_pos  = {{0, 2, 0}};
    Vec3 target   = {{3, 3, 0}};
    Vec3 pole     = {{0, 0, 1}};

    Quat root_rot, mid_rot;
    anim_ik_two_bone(root_pos, mid_pos, tip_pos, target, pole,
                     &root_rot, &mid_rot);

    Vec3 tip = ik_solved_tip(root_pos, mid_pos, tip_pos, root_rot, mid_rot);
    Vec3 dir = vec3_normalize(vec3_sub(target, root_pos));
    Vec3 expected = vec3_add(root_pos, vec3_scale(dir, 2.0f - 0.001f));
    ASSERT_FLOAT_EQ(tip.e[0], expected.e[0], 1e-3f);
    ASSERT_FLOAT_EQ(tip.e[1], expected.e[1], 1e-3f);
    ASSERT_FLOAT_EQ(tip.e[2], expected.e[2], 1e-3f);
}

TEST(ik_two_bone_zero_length)
{
    /* Degenerate case: zero-length bones → identity */
    Vec3 pos = {{0, 0, 0}};
    Vec3 target = {{1, 0, 0}};
    Vec3 pole   = {{0, 1, 0}};
    Quat r0, r1;
    anim_ik_two_bone(pos, pos, pos, target, pole, &r0, &r1);
    ASSERT_TRUE(fabsf(r0.e[3] - 1.0f) < 0.01f);
    ASSERT_TRUE(fabsf(r1.e[3] - 1.0f) < 0.01f);
}

/* ----------------------------------------------------------------------- */
/*  Edge Cases                                                              */
/* ----------------------------------------------------------------------- */

TEST(blend_evaluate_zero_layers)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    /* Evaluate with no layers - should not crash and return bind pose */
    anim_blend_evaluate(&st, 1.0f, g_clips, 0);
    /* Bind pose: identity rotations */
    ASSERT_TRUE(fabsf(st.local_rotations[0].e[3] - 1.0f) < 0.001f);
    anim_blend_state_destroy(&st);
}

TEST(layer_zero_weight_no_effect)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);

    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);

    anim_layer_play(&st, 0, 0, 1.0f, false);
    anim_layer_set_weight(&st, 0, 0.0f);

    anim_blend_evaluate(&st, 0.5f, g_clips, 1);
    /* With zero weight, should stay at bind pose (zero translation) */
    ASSERT_TRUE(fabsf(st.local_positions[0].e[0]) < 0.1f);

    anim_blend_state_destroy(&st);
}

TEST(ik_collinear_bones)
{
    /* Collinear bones: root(0,0,0) -> mid(1,0,0) -> tip(2,0,0)
     * Target on the same line */
    Vec3 root_pos = {{0, 0, 0}};
    Vec3 mid_pos  = {{1, 0, 0}};
    Vec3 tip_pos  = {{2, 0, 0}};
    Vec3 target   = {{3, 0, 0}};
    Vec3 pole     = {{0, 1, 0}};

    Quat root_rot, mid_rot;
    anim_ik_two_bone(root_pos, mid_pos, tip_pos, target, pole,
                     &root_rot, &mid_rot);
    /* Should not crash - result is implementation-defined */
    ASSERT_TRUE(fabsf(root_rot.e[3]) > 0.5f || fabsf(root_rot.e[3]) < 0.5f);
}

TEST(crossfade_zero_duration)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0, 1.0f, 0, 0, 0, 20, 0, 0);

    anim_layer_play(&st, 0, 0, 1.0f, false);
    /* Zero duration crossfade should complete immediately */
    anim_crossfade(&st, 0, 1, 0.0f);
    ASSERT_TRUE(!st.crossfade.active);
    ASSERT_EQ(st.layers[0].clip_index, 1u);

    anim_blend_state_destroy(&st);
}

/* An instant crossfade on a layer that was never played must still reach
 * anim_blend_evaluate: the layer is counted in layer_count and gets weight 1. */
TEST(crossfade_instant_on_fresh_layer_is_evaluated)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0, 1.0f, 4, 0, 0, 20, 0, 0);

    anim_crossfade(&st, 2, 1, 0.0f);
    ASSERT_EQ(st.layer_count, 3u);
    ASSERT_FLOAT_EQ(st.layers[2].weight, 1.0f, 1e-6);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-5);

    /* An existing weight is kept, as with anim_layer_play. */
    anim_layer_set_weight(&st, 2, 0.5f);
    anim_crossfade(&st, 2, 1, -1.0f);
    ASSERT_FLOAT_EQ(st.layers[2].weight, 0.5f, 1e-6);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 2.0f, 1e-5);
    anim_blend_state_destroy(&st);
}

/* NaN or infinite durations would arm a fade whose progress never reaches 1;
 * they switch instantly instead. */
TEST(crossfade_nonfinite_duration_is_instant)
{
    const f32 bad[3] = {NAN, INFINITY, -INFINITY};
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0, 1.0f, 4, 0, 0, 20, 0, 0);
    for (u32 i = 0; i < 3u; i++) {
        AnimBlendState st;
        anim_blend_state_init(&st, 4);
        anim_layer_play(&st, 0, 0, 1.0f, false);
        anim_blend_evaluate(&st, 0.25f, g_clips, 2);
        anim_crossfade(&st, 0, 1, bad[i]);
        ASSERT_TRUE(!st.crossfade.active);
        ASSERT_EQ(st.layers[0].clip_index, 1u);
        anim_blend_evaluate(&st, 0.0f, g_clips, 2);
        ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-5);
        anim_blend_state_destroy(&st);
    }
}

/* A NaN weight is stored as 0 so the layer cannot poison the pose. */
TEST(layer_weight_nan_is_zero)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 3, 0, 0, 3, 0, 0);
    anim_layer_play(&st, 0, 0, 1.0f, false);
    anim_layer_set_weight(&st, 0, NAN);
    ASSERT_TRUE(st.layers[0].weight == 0.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 1);
    for (u32 b = 0; b < st.bone_count; b++) {
        ASSERT_TRUE(st.local_positions[b].e[0] == 0.0f);
        ASSERT_TRUE(st.local_rotations[b].e[3] == 1.0f);
        ASSERT_TRUE(st.local_scales[b].e[0] == 1.0f);
    }
    anim_blend_state_destroy(&st);
}

/* ----------------------------------------------------------------------- */
/*  Animation events (R101)                                                 */
/* ----------------------------------------------------------------------- */

static int g_evt_count;
static char g_evt_name[32];
static float g_evt_time;

static void test_event_cb(const char *name, f32 time, void *user_data) {
    (void)user_data;
    g_evt_count++;
    /* Copy name safely */
    usize i = 0;
    for (; i < 31 && name[i] != '\0'; i++) g_evt_name[i] = name[i];
    g_evt_name[i] = '\0';
    g_evt_time = time;
}

TEST(event_fires_when_crossed)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 2.0f, 0, 0, 0, 10, 0, 0);
    anim_clip_add_event(&g_clips[0], 0.5f, "footstep");

    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 0, 0, 1.0f, false);

    /* dt=0.3: time 0 -> 0.3, event at 0.5 not crossed */
    anim_blend_evaluate(&st, 0.3f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 0);

    /* dt=0.3: time 0.3 -> 0.6, event at 0.5 crossed */
    anim_blend_evaluate(&st, 0.3f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "footstep");
    ASSERT_FLOAT_EQ(g_evt_time, 0.5f, 0.001f);

    /* dt=0.3: time 0.6 -> 0.9, no new event */
    anim_blend_evaluate(&st, 0.3f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 1);

    anim_blend_state_destroy(&st);
}

TEST(event_at_duration_nonlooping_fires)
{
    /* R246: a non-looping clip is clamped to its duration; an event at exactly
     * clip->duration must still fire (half-open [t0,t1) would drop it). */
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 2.0f, 0, 0, 0, 10, 0, 0);
    anim_clip_add_event(&g_clips[0], 2.0f, "clip_end");  /* et == duration */

    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 0, 0, 1.0f, false);  /* non-looping */

    /* Advance past the end: time 0 -> clamped to 2.0; end event must fire once. */
    anim_blend_evaluate(&st, 2.5f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "clip_end");
    ASSERT_FLOAT_EQ(g_evt_time, 2.0f, 0.001f);

    /* Further frames stay clamped — no duplicate firing. */
    anim_blend_evaluate(&st, 0.5f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 1);

    anim_blend_state_destroy(&st);
}

TEST(event_looping_wrap)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    anim_clip_add_event(&g_clips[0], 0.5f, "hit");

    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 0, 0, 1.0f, true);  /* looping */

    /* dt=0.6: time 0 -> 0.6, event at 0.5 fires (1st) */
    anim_blend_evaluate(&st, 0.6f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 1);

    /* dt=0.6: time 0.6 -> 0.2 (wrap), no event in [0.6,1.0) or [0,0.2) */
    anim_blend_evaluate(&st, 0.6f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 1);

    /* dt=0.6: time 0.2 -> 0.8, event at 0.5 fires (2nd) */
    anim_blend_evaluate(&st, 0.6f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 2);

    anim_blend_state_destroy(&st);
}

TEST(event_negative_speed_wrap)
{
    /* R427: with negative speed a looping wrap made time < prev look like a
     * forward wrap, firing nearly the whole timeline backwards. Reverse
     * playback must fire exactly the events crossed going down. */
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    anim_clip_add_event(&g_clips[0], 0.3f, "low");
    anim_clip_add_event(&g_clips[0], 0.7f, "high");

    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 0, 0, -1.0f, true);  /* looping, reverse */

    /* dt=0.5: time 0 -> 0.5 (backward wrap through 0/dur). Only the events in
     * [0.5, dur] were crossed: "high" fires, "low" must NOT. */
    anim_blend_evaluate(&st, 0.5f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "high");
    ASSERT_FLOAT_EQ(g_evt_time, 0.7f, 0.001f);

    /* dt=0.3: time 0.5 -> 0.2 (no wrap): only "low" crossed going down. */
    anim_blend_evaluate(&st, 0.3f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 2);
    ASSERT_STR_EQ(g_evt_name, "low");
    ASSERT_FLOAT_EQ(g_evt_time, 0.3f, 0.001f);

    /* dt=0.1: time 0.2 -> 0.1, nothing crossed. */
    anim_blend_evaluate(&st, 0.1f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 2);

    anim_blend_state_destroy(&st);
}

TEST(event_looping_at_duration_fires)
{
    /* R427: an event at exactly et == duration on a looping clip used to fall
     * between the wrap ranges ([prev, dur) + [0, time)) and never fired; the
     * loop-tail range is now end-inclusive, firing it once per loop. */
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    anim_clip_add_event(&g_clips[0], 1.0f, "loop_end");  /* et == duration */

    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 0, 0, 1.0f, true);  /* looping */

    /* dt=0.6: time 0 -> 0.6, not crossed yet */
    anim_blend_evaluate(&st, 0.6f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 0);

    /* dt=0.6: time 0.6 -> 0.2 (wrap), et == duration crossed (1st) */
    anim_blend_evaluate(&st, 0.6f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "loop_end");
    ASSERT_FLOAT_EQ(g_evt_time, 1.0f, 0.001f);

    /* dt=0.6: time 0.2 -> 0.8, no fire */
    anim_blend_evaluate(&st, 0.6f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 1);

    /* dt=0.6: time 0.8 -> 0.4 (wrap), fires again — exactly once per loop */
    anim_blend_evaluate(&st, 0.6f, g_clips, 1);
    ASSERT_EQ(g_evt_count, 2);

    anim_blend_state_destroy(&st);
}

TEST(event_no_callback_safe)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    init_translation_clip(&g_clips[0], 0, 1.0f, 0, 0, 0, 10, 0, 0);
    anim_clip_add_event(&g_clips[0], 0.5f, "test");

    /* No callback set — should not crash */
    anim_layer_play(&st, 0, 0, 1.0f, false);
    anim_blend_evaluate(&st, 1.0f, g_clips, 1);

    anim_blend_state_destroy(&st);
}

TEST(event_add_max_clamped)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4);
    anim_clip_init(&g_clips[0], 1.0f, false);

    /* Add SKELETON_MAX_EVENTS events */
    for (u32 i = 0; i < SKELETON_MAX_EVENTS; i++) {
        anim_clip_add_event(&g_clips[0], (f32)i * 0.01f, "evt");
    }
    ASSERT_EQ(g_clips[0].event_count, SKELETON_MAX_EVENTS);

    /* Adding one more should be silently ignored */
    anim_clip_add_event(&g_clips[0], 0.99f, "overflow");
    ASSERT_EQ(g_clips[0].event_count, SKELETON_MAX_EVENTS);

    anim_blend_state_destroy(&st);
}

/* ----------------------------------------------------------------------- */
/*  Cross-architecture golden                                               */
/* ----------------------------------------------------------------------- */

static u64 pose_hash(const AnimBlendState *st)
{
    u64 h = 0xcbf29ce484222325ull;
    for (u32 b = 0; b < st->bone_count; b++) {
        const f32 *parts[3] = {st->local_positions[b].e, st->local_rotations[b].e,
                               st->local_scales[b].e};
        const u32 counts[3] = {3u, 4u, 3u};
        for (u32 p = 0; p < 3u; p++) {
            for (u32 i = 0; i < counts[p]; i++) {
                u32 bits;
                memcpy(&bits, &parts[p][i], sizeof bits);
                for (u32 k = 0; k < 4u; k++) {
                    h ^= (bits >> (8u * k)) & 0xffu;
                    h *= 0x100000001b3ull;
                }
            }
        }
    }
    return h;
}

/* Two looping clips (a walk with translation, rotation and scale keys on
 * four bones, and a lean that rotates two of them), played on two layers:
 * a full-weight base, an additive masked lean at 0.35, a crossfade from
 * walk to lean midway, and odd frame times. Sampling and blending use only
 * +, *, / and sqrt, which IEEE 754 rounds exactly, and math sources build
 * without FMA contraction, so every architecture must reach the same bits.
 * IK is left out of these hashes. */
TEST(blending_matches_the_cross_architecture_golden_hashes)
{
    static AnimClip clips[2];
    const f32 t4[4] = {0.0f, 0.3f, 0.7f, 1.1f};
    const f32 walk_pos[4][4] = {{0, 0, 0, 0}, {0.1f, 0.02f, 0, 0}, {0.2f, 0, 0.05f, 0}, {0, 0, 0, 0}};
    const f32 walk_rot[4][4] = {{0, 0, 0, 1}, {0.0998f, 0, 0, 0.995f},
                                {0, 0.1987f, 0, 0.9801f}, {0, 0, 0, 1}};
    const f32 walk_scale[4][4] = {{1, 1, 1, 0}, {1.05f, 1, 1, 0}, {1, 0.97f, 1, 0}, {1, 1, 1, 0}};
    const f32 t3[3] = {0.0f, 0.45f, 0.9f};
    const f32 lean_rot[3][4] = {{0, 0, 0, 1}, {0, 0, 0.2588f, 0.9659f}, {0, 0, 0, 1}};
    anim_clip_init(&clips[0], 1.1f, true);
    anim_clip_init(&clips[1], 0.9f, true);
    for (u32 j = 0; j < 4u; j++) {
        anim_clip_add_channel(&clips[0], j, ANIM_PATH_TRANSLATION, 4u, t4, &walk_pos[0][0]);
        anim_clip_add_channel(&clips[0], j, ANIM_PATH_ROTATION, 4u, t4, &walk_rot[0][0]);
        anim_clip_add_channel(&clips[0], j, ANIM_PATH_SCALE, 4u, t4, &walk_scale[0][0]);
    }
    anim_clip_add_channel(&clips[1], 1u, ANIM_PATH_ROTATION, 3u, t3, &lean_rot[0][0]);
    anim_clip_add_channel(&clips[1], 2u, ANIM_PATH_ROTATION, 3u, t3, &lean_rot[0][0]);

    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.3f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 0.35f);
    anim_layer_set_bone_mask(&st, 1u, 0x6u);
    u64 hashes[3] = {0, 0, 0};
    for (u32 frame = 0; frame < 240u; frame++) {
        if (frame == 100u) anim_crossfade(&st, 0u, 1u, 0.4f);
        anim_blend_evaluate(&st, frame % 3u == 0u ? 0.0171f : 0.0163f, clips, 2u);
        if (frame == 39u) hashes[0] = pose_hash(&st);
        if (frame == 119u) hashes[1] = pose_hash(&st);
        if (frame == 239u) hashes[2] = pose_hash(&st);
    }
    if (hashes[0] != UINT64_C(0xfa2bd7f029209261) || hashes[1] != UINT64_C(0x92c812b961e0c01d) ||
        hashes[2] != UINT64_C(0xbb97a8ecf93f0a69)) {
        printf("    hashes %016llx %016llx %016llx\n", (unsigned long long)hashes[0],
               (unsigned long long)hashes[1], (unsigned long long)hashes[2]);
    }
    ASSERT_EQ(hashes[0], UINT64_C(0xfa2bd7f029209261));
    ASSERT_EQ(hashes[1], UINT64_C(0x92c812b961e0c01d));
    ASSERT_EQ(hashes[2], UINT64_C(0xbb97a8ecf93f0a69));
    anim_blend_state_destroy(&st);
}

static u64 quat_bits_hash(u64 h, Quat q)
{
    for (u32 i = 0; i < 4u; i++) {
        u32 bits;
        memcpy(&bits, &q.e[i], sizeof bits);
        for (u32 k = 0; k < 4u; k++) {
            h ^= (bits >> (8u * k)) & 0xffu;
            h *= 0x100000001b3ull;
        }
    }
    return h;
}

/* Two-bone IK over 64 targets around the chain, bent and nearly straight,
 * reachable and not. Its angles go through math_atan2f, which uses only
 * IEEE + - * /, so the deltas are the same bits on every libm and
 * architecture; each solved tip must still reach a reachable target. */
TEST(two_bone_ik_matches_the_cross_platform_golden_hash)
{
    const Vec3 root_pos = {{0, 0, 0}};
    const Vec3 mid_pos = {{0.05f, 1, 0}};
    const Vec3 tip_pos = {{0, 2, 0.02f}};
    const Vec3 pole = {{0, 0, 1}};
    u64 h = 0xcbf29ce484222325ull;
    u32 reached = 0u;
    for (u32 i = 0; i < 64u; i++) {
        f32 a = (f32)i * 0.0981747704f; /* 2*pi/64 */
        f32 s, c;
        math_sincosf(a, &s, &c);
        f32 radius = 0.6f + 0.025f * (f32)(i % 37u); /* up to 1.5, plus unreachable 2.0+ */
        if (i % 9u == 0u) radius = 2.4f;
        Vec3 target = {{radius * c, radius * s, 0.3f * s * c}};
        Quat r0, r1;
        anim_ik_two_bone(root_pos, mid_pos, tip_pos, target, pole, &r0, &r1);
        h = quat_bits_hash(quat_bits_hash(h, r0), r1);
        if (radius < 1.9f) {
            Vec3 tip = ik_solved_tip(root_pos, mid_pos, tip_pos, r0, r1);
            ASSERT_FLOAT_EQ(tip.e[0], target.e[0], 2e-3f);
            ASSERT_FLOAT_EQ(tip.e[1], target.e[1], 2e-3f);
            ASSERT_FLOAT_EQ(tip.e[2], target.e[2], 2e-3f);
            reached++;
        }
    }
    ASSERT_TRUE(reached > 50u);
    if (h != UINT64_C(0x0bb2f478718fddc5)) printf("    hash %016llx\n", (unsigned long long)h);
    ASSERT_EQ(h, UINT64_C(0x0bb2f478718fddc5));
}

TEST(joint_enable_covers_255_joint_capacity)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 255u);
    ASSERT_EQ(st.bone_count, 255u);
    init_translation_clip(&g_clips[0], 65u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 128u, 1.0f, 10, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[2], 254u, 1.0f, 14, 0, 0, 14, 0, 0);
    for (u32 layer = 0; layer < 3u; layer++) {
        anim_layer_play(&st, layer, layer, 1.0f, false);
        anim_layer_set_bone_mask(&st, layer, 1ULL << 0);
    }
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[65].e[0], 6.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[128].e[0], 10.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 14.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[66].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[127].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[129].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[253].e[0], 0.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 1u, 128u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[65].e[0], 6.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[128].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 14.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 1u, 128u, true));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 2u, 254u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[65].e[0], 6.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[128].e[0], 10.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 0.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 2u, 254u, true));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 0u, 65u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[65].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[128].e[0], 10.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 14.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 0u, 65u, true));
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 1u, 128u));
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 2u, 254u));

    AnimBlendState before;
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 0u, 255u, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 0u, UINT32_MAX, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, 255u));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 0u, UINT32_MAX));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
}

TEST(skeleton_255_joint_parent_socket_and_ik)
{
    static Skeleton sk;
    u32 parents[255];
    Mat4 inv_bind[255];
    Vec3 pos[255];
    Quat rot[255];
    Vec3 scl[255];
    Mat4 world[255];
    for (u32 i = 0; i < 255u; i++) {
        parents[i] = i == 0u ? UINT32_MAX : i - 1u;
        inv_bind[i] = mat4_identity();
        pos[i] = (Vec3){{0, 0, 0}};
        rot[i] = QUAT_IDENTITY;
        scl[i] = (Vec3){{1, 1, 1}};
    }
    pos[253] = (Vec3){{0, 1, 0}};
    pos[254] = (Vec3){{0, 1, 0}};
    skeleton_init(&sk, NULL);
    skeleton_set_joints(&sk, 255u, parents, inv_bind);
    ASSERT_EQ(sk.joint_count, 255u);
    skeleton_apply_local_trs(&sk, pos, rot, scl);
    skeleton_compute_world_transforms(&sk, pos, rot, scl, world);
    ASSERT_EQ(sk.joint_parents[254], 253u);
    ASSERT_FLOAT_EQ(world[253].e[3][1], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(world[254].e[3][1], 2.0f, 1e-6f);

    ASSERT_TRUE(skeleton_socket_set(&sk, "tip", 254u, (Vec3){{1, 0, 0}}));
    Vec3 socket;
    ASSERT_TRUE(skeleton_socket_get(&sk, "tip", &socket));
    ASSERT_FLOAT_EQ(socket.e[0], 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(socket.e[1], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(socket.e[2], 0.0f, 1e-6f);
    ASSERT_FALSE(skeleton_socket_set(&sk, "invalid", 255u, (Vec3){{0, 0, 0}}));
    ASSERT_EQ(sk.socket_count, 1u);

    IKSystem ik;
    anim_ik_init(&ik);
    Vec3 target = {{0.9f, 0.4f, 0.7f}};
    anim_ik_set_slot(&ik, ANIM_IK_SLOT_AIM, 252u, 253u, 254u,
                     target, (Vec3){{0, 0, 5}}, 1.0f);
    anim_ik_solve(&ik, pos, rot, world, 255u);
    skeleton_compute_world_transforms(&sk, pos, rot, scl, world);
    ASSERT_FLOAT_EQ(world[254].e[3][0], target.e[0], 2e-3f);
    ASSERT_FLOAT_EQ(world[254].e[3][1], target.e[1], 2e-3f);
    ASSERT_FLOAT_EQ(world[254].e[3][2], target.e[2], 2e-3f);

    rot[252] = QUAT_IDENTITY;
    rot[253] = QUAT_IDENTITY;
    skeleton_compute_world_transforms(&sk, pos, rot, scl, world);
    anim_ik_init(&ik);
    anim_ik_set_slot(&ik, ANIM_IK_SLOT_LOOK, 252u, 253u, 254u,
                     target, (Vec3){{0, 0, 5}}, 1.0f);
    anim_ik_solve(&ik, pos, rot, world, 255u);
    skeleton_compute_world_transforms(&sk, pos, rot, scl, world);
    ASSERT_FLOAT_EQ(world[254].e[3][0], target.e[0], 2e-3f);
    ASSERT_FLOAT_EQ(world[254].e[3][1], target.e[1], 2e-3f);
    ASSERT_FLOAT_EQ(world[254].e[3][2], target.e[2], 2e-3f);

    Quat before[255];
    memcpy(before, rot, sizeof(before));
    anim_ik_init(&ik);
    IKSystem ik_before;
    memcpy(&ik_before, &ik, sizeof(ik_before));
    anim_ik_set_slot(&ik, ANIM_IK_SLOT_AIM, 252u, 253u, 255u,
                     target, (Vec3){{0, 0, 5}}, 1.0f);
    ASSERT_TRUE(memcmp(&ik_before, &ik, sizeof(ik)) == 0);
    anim_ik_solve(&ik, pos, rot, world, 255u);
    ASSERT_TRUE(memcmp(before, rot, sizeof(before)) == 0);

    AnimBlendState st;
    anim_blend_state_init(&st, 255u);
    ASSERT_EQ(st.bone_count, 255u);
    init_translation_clip(&g_clips[0], 252u, 1.0f, 5, 0, 0, 5, 0, 0);
    const f32 times[2] = {0.0f, 1.0f};
    const f32 values[2][4] = {{7, 0, 0, 0}, {7, 0, 0, 0}};
    anim_clip_add_channel(&g_clips[0], 254u, ANIM_PATH_TRANSLATION, 2u,
                          times, (const f32 *)values);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 0u, 252u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[252].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 7.0f, 1e-6f);
    anim_blend_state_destroy(&st);
    skeleton_shutdown(&sk);
}

TEST(skeleton_joint_count_clamps_at_255)
{
    static Skeleton sk;
    u32 parents[256];
    Mat4 inv_bind[256];
    for (u32 i = 0; i < 256u; i++) {
        parents[i] = UINT32_MAX;
        inv_bind[i] = mat4_identity();
    }
    skeleton_init(&sk, NULL);
    skeleton_set_joints(&sk, 256u, parents, inv_bind);
    ASSERT_EQ(sk.joint_count, 255u);
    ASSERT_EQ(sk.joint_parents[254], UINT32_MAX);
    init_translation_clip(&g_clips[0], 254u, 1.0f, 9, 0, 0, 9, 0, 0);
    skeleton_evaluate(&sk, &g_clips[0], 0.0f);
    ASSERT_FLOAT_EQ(sk.current_pose[254].e[3][0], 9.0f, 1e-6f);

    AnimBlendState st;
    anim_blend_state_init(&st, 256u);
    ASSERT_EQ(st.bone_count, 255u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 9.0f, 1e-6f);

    anim_blend_state_init(&st, 128u);
    init_translation_clip(&g_clips[0], 127u, 1.0f, 5, 0, 0, 5, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_EQ(st.bone_count, 128u);
    ASSERT_FLOAT_EQ(st.local_positions[126].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[127].e[0], 5.0f, 1e-6f);
    anim_blend_state_destroy(&st);
    skeleton_shutdown(&sk);
}

TEST(animation_16_layers_initialize_and_reject_layer_16)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 255u);
    ASSERT_EQ(ANIM_MAX_LAYERS, 16u);
    for (u32 layer = 0u; layer < 16u; ++layer) {
        ASSERT_FLOAT_EQ(st.layers[layer].speed, 1.0f, 0.0f);
        ASSERT_FLOAT_EQ(st.layers[layer].weight, 0.0f, 0.0f);
        ASSERT_EQ(st.layers[layer].mode, ANIM_BLEND_OVERRIDE);
        ASSERT_TRUE(st.layers[layer].looping);
        ASSERT_FALSE(st.layers[layer].active);
        for (u32 joint = 0u; joint < 255u; ++joint)
            ASSERT_EQ(st.layers[layer].joint_enabled[joint], 1u);
    }
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 15u, 254u, false));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 15u, 254u));
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 15u, 254u, true));

    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 16u, 0u, false));
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 17u, 0u, false));
    ASSERT_FALSE(anim_layer_joint_enabled(&st, 16u, 0u));
    anim_layer_play(&st, 16u, 0u, 1.0f, false);
    anim_layer_set_weight(&st, 16u, 1.0f);
    anim_layer_set_bone_mask(&st, 16u, 1u);
    anim_layer_set_mode(&st, 16u, ANIM_BLEND_ADDITIVE);
    anim_layer_stop(&st, 16u);
    anim_crossfade(&st, 16u, 1u, 1.0f);
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
}

TEST(high_layers_preserve_override_order)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 7u, 1u, 1.0f, false);
    anim_layer_play(&st, 8u, 0u, 1.0f, false);
    anim_layer_play(&st, 15u, 1u, 1.0f, false);
    anim_layer_set_weight(&st, 0u, 1.0f);
    anim_layer_set_weight(&st, 7u, 0.5f);
    anim_layer_set_weight(&st, 8u, 0.5f);
    anim_layer_set_weight(&st, 15u, 0.25f);
    ASSERT_EQ(st.layer_count, 16u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    /* 4 -> lerp(4,8,.5)=6 -> lerp(6,4,.5)=5 -> lerp(5,8,.25)=5.75. */
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 5.75f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(layer_15_additive_and_joint_254_mask)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 255u);
    init_translation_clip(&g_clips[0], 254u, 1.0f, 5, 0, 0, 5, 0, 0);
    init_translation_clip(&g_clips[1], 254u, 1.0f, 3, 0, 0, 3, 0, 0);
    anim_layer_play(&st, 8u, 0u, 1.0f, false);
    anim_layer_play(&st, 15u, 1u, 1.0f, false);
    anim_layer_set_mode(&st, 15u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 15u, 0.5f);
    ASSERT_EQ(st.layer_count, 16u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 6.5f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 15u, 254u, false));
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 8u, 254u));
    ASSERT_TRUE(anim_layer_joint_enabled(&st, 14u, 254u));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 5.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 15u, 254u, true));
    anim_layer_set_bone_mask(&st, 15u, 1ULL << 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 6.5f, 1e-6f);
    anim_layer_set_bone_mask(&st, 15u, 0u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 6.5f, 1e-6f);
    ASSERT_FALSE(anim_layer_set_joint_enabled(&st, 15u, 255u, false));
    anim_blend_state_destroy(&st);
}

TEST(layer_15_crossfade_and_high_layer_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 0, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 30, 0, 0, 30, 0, 0);
    anim_clip_add_event(&g_clips[0], 0.25f, "high_layer");
    ASSERT_EQ(g_clips[0].event_count, 1u);
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);

    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    anim_crossfade(&st, 15u, 1u, 1.0f);
    ASSERT_EQ(st.layer_count, 16u);
    ASSERT_TRUE(st.crossfade.active);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.5f, 1e-5f);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "high_layer");
    ASSERT_FLOAT_EQ(g_evt_time, 0.25f, 0.001f);
    anim_blend_evaluate(&st, 0.6f, g_clips, 3u);
    ASSERT_FALSE(st.crossfade.active);
    ASSERT_EQ(st.layers[15].clip_index, 1u);
    ASSERT_EQ(g_evt_count, 1);

    anim_crossfade(&st, 15u, 0u, 1.0f);
    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    ASSERT_FALSE(st.crossfade.active);
    anim_crossfade(&st, 15u, 1u, 1.0f);
    anim_layer_stop(&st, 15u);
    ASSERT_FALSE(st.crossfade.active);

    anim_layer_play(&st, 8u, 0u, 1.0f, false);
    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    anim_crossfade(&st, 15u, 1u, 1.0f);
    anim_crossfade(&st, 8u, 2u, 1.0f);
    ASSERT_EQ(st.layers[15].clip_index, 1u);
    ASSERT_EQ(st.crossfade.layer_index, 8u);
    ASSERT_TRUE(st.crossfade.active);

    anim_blend_state_init(&st, 4u);
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 8u, 0u, 1.0f, false);
    anim_blend_evaluate(&st, 0.6f, g_clips, 3u);
    ASSERT_EQ(g_evt_count, 1);
    anim_blend_state_destroy(&st);
}

TEST(whole_layer_joint_mask_values_and_atomic_bounds)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 255u);
    ASSERT_TRUE(anim_layer_set_joint_enabled(&st, 14u, 64u, false));
    const u64 legacy_mask = (1ULL << 0) | (1ULL << 63);
    anim_layer_set_bone_mask(&st, 15u, legacy_mask);
    const u8 values[4] = {0u, 2u, 1u, 3u};
    for (u32 i = 0u; i < 4u; ++i) {
        ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, values[i]));
        ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, values[i]));
        const u8 expected = (u8)(values[i] & 1u);
        for (u32 joint = 0u; joint < 255u; ++joint)
            ASSERT_EQ(st.layers[15].joint_enabled[joint], expected);
        ASSERT_FALSE(anim_layer_joint_enabled(&st, 14u, 64u));
        ASSERT_EQ(st.layers[15].bone_mask, legacy_mask);
    }

    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_set_all_joints_enabled(NULL, 0u, 0u));
    ASSERT_FALSE(anim_layer_set_all_joints_enabled(&st, 16u, 0u));
    ASSERT_FALSE(anim_layer_set_all_joints_enabled(&st, 17u, 1u));
    ASSERT_FALSE(anim_layer_set_all_joints_enabled(&st, UINT32_MAX, 1u));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);

    AnimBlendState small;
    anim_blend_state_init(&small, 4u);
    memset(small.layers[15].joint_enabled + 4u, 0xa7, 251u);
    memset(small.layers[14].joint_enabled, 0x5c, 255u);
    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&small, 15u, 0u));
    for (u32 joint = 0u; joint < 4u; ++joint)
        ASSERT_EQ(small.layers[15].joint_enabled[joint], 0u);
    for (u32 joint = 4u; joint < 255u; ++joint)
        ASSERT_EQ(small.layers[15].joint_enabled[joint], 0xa7u);
    for (u32 joint = 0u; joint < 255u; ++joint)
        ASSERT_EQ(small.layers[14].joint_enabled[joint], 0x5cu);
    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&small, 15u, 3u));
    for (u32 joint = 0u; joint < 4u; ++joint)
        ASSERT_EQ(small.layers[15].joint_enabled[joint], 1u);
    for (u32 joint = 4u; joint < 255u; ++joint)
        ASSERT_EQ(small.layers[15].joint_enabled[joint], 0xa7u);
    anim_blend_state_destroy(&small);

    AnimBlendState empty;
    anim_blend_state_init(&empty, 0u);
    memcpy(&before, &empty, sizeof(empty));
    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&empty, 15u, 2u));
    ASSERT_TRUE(memcmp(&before, &empty, sizeof(empty)) == 0);
    anim_blend_state_destroy(&empty);
}

TEST(whole_layer_joint_mask_controls_evaluated_pose)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 255u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    const f32 times[2] = {0.0f, 1.0f};
    const f32 v63[2][4] = {{6, 0, 0, 0}, {6, 0, 0, 0}};
    const f32 v64[2][4] = {{8, 0, 0, 0}, {8, 0, 0, 0}};
    const f32 v254[2][4] = {{10, 0, 0, 0}, {10, 0, 0, 0}};
    anim_clip_add_channel(&g_clips[0], 63u, ANIM_PATH_TRANSLATION, 2u,
                          times, (const f32 *)v63);
    anim_clip_add_channel(&g_clips[0], 64u, ANIM_PATH_TRANSLATION, 2u,
                          times, (const f32 *)v64);
    anim_clip_add_channel(&g_clips[0], 254u, ANIM_PATH_TRANSLATION, 2u,
                          times, (const f32 *)v254);
    init_translation_clip(&g_clips[1], 1u, 1.0f, 12, 0, 0, 12, 0, 0);
    anim_layer_play(&st, 14u, 1u, 1.0f, false);
    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    ASSERT_EQ(st.layer_count, 16u);

    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, 0u));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 12.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, 1u));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 6.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 8.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 10.0f, 1e-6f);

    anim_layer_set_bone_mask(&st, 15u, 1ULL << 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 8.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 10.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, 2u));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 12.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_all_joints_enabled(&st, 15u, 3u));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[63].e[0], 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[64].e[0], 8.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[254].e[0], 10.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 12.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(additive_weight_defaults_and_atomic_input_validation)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    ASSERT_FLOAT_EQ(st.layers[0].additive_weight, 0.0f, 0.0f);
    for (u32 layer = 1u; layer < 16u; ++layer)
        ASSERT_FLOAT_EQ(st.layers[layer].additive_weight, 1.0f, 0.0f);

    AnimBlendState expected;
    memcpy(&expected, &st, sizeof(st));
    expected.layers[15].additive_weight = 0.25f;
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.25f));
    ASSERT_TRUE(memcmp(&expected, &st, sizeof(st)) == 0);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.25f));
    ASSERT_FLOAT_EQ(st.layers[14].additive_weight, 1.0f, 0.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.0f));
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 1.0f));

    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_set_additive_weight(NULL, 0u, 0.5f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 16u, 0.5f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 17u, 0.5f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, UINT32_MAX, 0.5f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 15u, -0.01f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 15u, 1.01f));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 15u, NAN));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 15u, INFINITY));
    ASSERT_FALSE(anim_layer_set_additive_weight(&st, 15u, -INFINITY));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.0f, 0.0f);
}

TEST(additive_weight_scales_override_and_additive_layers)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 1u, 1.0f, false);
    anim_layer_set_weight(&st, 1u, 0.5f);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.5f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 1.0f));
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 0u, 1.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 15u, 1u, 1.0f, false);
    anim_layer_set_mode(&st, 15u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 15u, 0.5f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.25f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 5.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 1.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(additive_weight_persists_across_play_stop_and_crossfade)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.25f));
    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    anim_layer_stop(&st, 15u);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.25f, 0.0f);
    anim_layer_play(&st, 15u, 0u, 1.0f, false);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.25f, 0.0f);

    anim_crossfade(&st, 15u, 1u, 1.0f);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.25f, 0.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 1.5f, 1e-5f);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.25f, 0.0f);
    anim_blend_evaluate(&st, 0.6f, g_clips, 2u);
    ASSERT_FALSE(st.crossfade.active);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 2.0f, 1e-5f);
    ASSERT_FLOAT_EQ(st.layers[15].additive_weight, 0.25f, 0.0f);
    anim_blend_state_destroy(&st);
}

TEST(multilayer_gate_defaults_and_atomic_setter)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 layer = 0u; layer < 16u; ++layer)
        ASSERT_FALSE(st.layers[layer].disable_multilayer);

    AnimBlendState expected;
    memcpy(&expected, &st, sizeof(st));
    expected.layers[0].disable_multilayer = true;
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    ASSERT_TRUE(memcmp(&expected, &st, sizeof(st)) == 0);
    expected.layers[15].disable_multilayer = true;
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 15u, true));
    ASSERT_TRUE(memcmp(&expected, &st, sizeof(st)) == 0);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 15u, false));
    expected.layers[15].disable_multilayer = false;
    ASSERT_TRUE(memcmp(&expected, &st, sizeof(st)) == 0);

    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_set_multilayer_disabled(NULL, 0u, true));
    ASSERT_FALSE(anim_layer_set_multilayer_disabled(&st, 16u, true));
    ASSERT_FALSE(anim_layer_set_multilayer_disabled(&st, 17u, true));
    ASSERT_FALSE(anim_layer_set_multilayer_disabled(&st, UINT32_MAX, true));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
    ASSERT_FALSE(st.layers[0].disable_multilayer);
}

TEST(multilayer_gate_scales_only_nonbase_layers)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 1u, 1.0f, false);
    anim_layer_set_weight(&st, 1u, 0.5f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.5f));
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 15u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 5.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 5.0f, 1e-6f);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 15u, 1u, 1.0f, false);
    anim_layer_set_mode(&st, 15u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 15u, 0.5f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.5f));
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 15u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(multilayer_gate_play_stop_and_crossfade_lifecycle)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 1u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_layer_stop(&st, 0u);
    ASSERT_TRUE(st.layers[0].disable_multilayer);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_FALSE(st.layers[0].disable_multilayer);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 15u, true));
    anim_layer_play(&st, 15u, 1u, 1.0f, false);
    ASSERT_FALSE(st.layers[15].disable_multilayer);

    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_crossfade(&st, 0u, 1u, 1.0f);
    ASSERT_TRUE(st.layers[0].disable_multilayer);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-5f);
    ASSERT_TRUE(st.layers[0].disable_multilayer);
    anim_blend_evaluate(&st, 0.6f, g_clips, 2u);
    ASSERT_FALSE(st.crossfade.active);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-5f);
    ASSERT_TRUE(st.layers[0].disable_multilayer);
    anim_blend_state_destroy(&st);
}

TEST(layer_blend_defaults_and_atomic_fade_validation)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    ASSERT_FLOAT_EQ(st.layers[0].layer_blend, 1.0f, 0.0f);
    for (u32 layer = 1u; layer < 16u; ++layer) {
        ASSERT_FLOAT_EQ(st.layers[layer].layer_blend, 0.0f, 0.0f);
        ASSERT_FLOAT_EQ(st.layers[layer].layer_blend_time, 0.0f, 0.0f);
    }
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 0.0f);
    anim_layer_stop(&st, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.0f, 0.0f);

    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    const f32 bad[4] = {-0.1f, NAN, INFINITY, -INFINITY};
    for (u32 i = 0u; i < 4u; ++i) {
        ASSERT_FALSE(anim_layer_fade_in(&st, 1u, 0u, 1.0f, false, bad[i]));
        ASSERT_FALSE(anim_layer_fade_out(&st, 1u, bad[i]));
    }
    ASSERT_FALSE(anim_layer_fade_in(NULL, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_fade_out(NULL, 1u, 1.0f));
    ASSERT_FALSE(anim_layer_fade_in(&st, 0u, 0u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_fade_out(&st, 0u, 1.0f));
    ASSERT_FALSE(anim_layer_fade_in(&st, 16u, 0u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_fade_out(&st, 16u, 1.0f));
    ASSERT_FALSE(anim_layer_fade_in(&st, 17u, 0u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_fade_out(&st, 17u, 1.0f));
    ASSERT_FALSE(anim_layer_fade_in(&st, UINT32_MAX, 0u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_fade_out(&st, UINT32_MAX, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
}

TEST(layer_fade_in_out_matches_linear_envelope)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 5.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 1.0f, 0.0f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.5f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    const f32 stopped_time = st.layers[1].time;
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, stopped_time, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(layer_fade_zero_duration_and_weight_chain)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, false, 0.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.001f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_fade_in(&st, 15u, 1u, 1.0f, false, 0.0f));
    anim_layer_set_mode(&st, 15u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 15u, 0.5f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 15u, 0.5f));
    anim_blend_evaluate(&st, 0.001f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, false));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    ASSERT_TRUE(anim_layer_fade_out(&st, 15u, 0.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.001f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[15].layer_blend, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(layer_fade_out_composes_with_clip_crossfade)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 12, 0, 0, 12, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, false, 0.0f));
    anim_blend_evaluate(&st, 0.001f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_crossfade(&st, 1u, 2u, 1.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 10.0f, 1e-5f);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 9.25f, 1e-5f);
    anim_blend_evaluate(&st, 0.75f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_queue_start_append_and_loop_hold)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 0u);
    ASSERT_EQ(anim_layer_queue_count(NULL, 1u), 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 16u), 0u);
    ASSERT_FALSE(anim_layer_queue_clip(NULL, 1u, 0u, 1.0f, false));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 16u, 0u, 1.0f, false));

    anim_queue_test_reset();
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, true));
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    ASSERT_TRUE(st.layers[1].active);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 0.5f, false));
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].queued_clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.5f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    ASSERT_EQ(anim_queue_test_realloc_calls(), 1u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 2u);

    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 4, 0, 0);
    anim_blend_evaluate(&st, 1.25f, g_clips, 1u);
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);
    anim_blend_state_destroy(&st);
}

typedef struct {
    u32 warn_count;
    u32 error_count;
    u32 fatal_count;
    char last_warn[LOG_MESSAGE_CAPACITY];
} AnimationLogCapture;

static void animation_capture_log(const LogRecord *record, void *user) {
    AnimationLogCapture *capture = user;
    if (record->level == LOG_WARN) {
        ++capture->warn_count;
        snprintf(capture->last_warn, sizeof(capture->last_warn), "%s", record->message);
    } else if (record->level == LOG_ERROR) {
        ++capture->error_count;
    } else if (record->level == LOG_FATAL) {
        ++capture->fatal_count;
    }
}

static void animation_fifo_warning_assertions(AnimBlendState *st,
                                               AnimationLogCapture *capture) {
    ASSERT_FALSE(anim_layer_queue_clip(NULL, 1u, 0u, 1.0f, false));
    ASSERT_FALSE(anim_layer_queue_clip(st, 16u, 0u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 0u);
    for (u32 i = 0; i < 16u; ++i)
        ASSERT_TRUE(anim_layer_queue_clip(st, 1u, i % 3u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 0u);
    ASSERT_EQ(capture->error_count, 0u);
    ASSERT_EQ(capture->fatal_count, 0u);

    ASSERT_TRUE(anim_layer_queue_clip(st, 1u, 0u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 1u);
    ASSERT_STR_EQ(capture->last_warn,
        "Animation-queue overflow. More then 17 entries. This is a serious performance problem.");
    ASSERT_TRUE(anim_layer_queue_clip(st, 1u, 1u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 2u);
    ASSERT_STR_EQ(capture->last_warn,
        "Animation-queue overflow. More then 18 entries. This is a serious performance problem.");

    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_clip(st, 1u, 2u, 1.0f, false));
    ASSERT_EQ(anim_layer_queue_count(st, 1u), 18u);
    ASSERT_EQ(capture->warn_count, 2u);
    ASSERT_TRUE(anim_layer_queue_clip(st, 1u, 2u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 3u);
    ASSERT_STR_EQ(capture->last_warn,
        "Animation-queue overflow. More then 19 entries. This is a serious performance problem.");

    for (u32 count = 20u; count <= 129u; ++count)
        ASSERT_TRUE(anim_layer_queue_clip(st, 1u, count % 3u, 1.0f, false));
    ASSERT_EQ(anim_layer_queue_count(st, 1u), 129u);
    ASSERT_EQ(capture->warn_count, 113u);
    ASSERT_STR_EQ(capture->last_warn,
        "Animation-queue overflow. More then 129 entries. This is a serious performance problem.");
    ASSERT_EQ(capture->error_count, 0u);
    ASSERT_EQ(capture->fatal_count, 0u);

    u32 saved_count = st->layers[1].queued_tail_count;
    u32 saved_capacity = st->layers[1].queued_tail_capacity;
    st->layers[1].queued_tail_count = UINT32_MAX - 2u;
    st->layers[1].queued_tail_capacity = UINT32_MAX - 2u;
    ASSERT_FALSE(anim_layer_queue_clip(st, 1u, 0u, 1.0f, false));
    ASSERT_EQ(capture->warn_count, 113u);
    st->layers[1].queued_tail_count = saved_count;
    st->layers[1].queued_tail_capacity = saved_capacity;
}

TEST(animation_fifo_overflow_warning_threshold_failure_and_129)
{
    AnimBlendState st;
    AnimationLogCapture capture;
    memset(&capture, 0, sizeof(capture));
    anim_blend_state_init(&st, 4u);
    anim_queue_test_reset();
    bool old_stderr = log_stderr_enabled();
    log_set_stderr_enabled(false);
    LogSinkHandle sink = log_add_sink(animation_capture_log, &capture, LOG_TRACE);
    if (sink == 0u) {
        log_set_stderr_enabled(old_stderr);
        anim_blend_state_destroy(&st);
        ASSERT_TRUE(sink != 0u);
        return;
    }
    animation_fifo_warning_assertions(&st, &capture);
    bool removed = log_remove_sink(sink);
    log_set_stderr_enabled(old_stderr);
    anim_blend_state_destroy(&st);
    ASSERT_TRUE(removed);
}

static void animation_dynamic_fifo_seventeen_assertions(AnimBlendState *st) {
    anim_queue_test_reset();
    for (u32 i = 0; i < 17u; ++i)
        ASSERT_TRUE(anim_layer_queue_clip(st, 1u, i % 3u, 1.0f, false));
    ASSERT_EQ(anim_layer_queue_count(st, 1u), 17u);
    ASSERT_TRUE(st->layers[1].has_queued_clip);
    ASSERT_EQ(st->layers[1].queued_tail_count, 15u);
    ASSERT_TRUE(st->layers[1].queued_tail_capacity >= 15u);
}

TEST(animation_dynamic_fifo_accepts_seventeen_entries)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    bool old_stderr = log_stderr_enabled();
    log_set_stderr_enabled(false);
    animation_dynamic_fifo_seventeen_assertions(&st);
    log_set_stderr_enabled(old_stderr);
    anim_blend_state_destroy(&st);
}

TEST(animation_dynamic_fifo_oom_and_overflow_are_atomic)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    anim_queue_test_reset();
    for (u32 i = 0; i < 6u; ++i)
        ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, i % 3u, 1.0f, false));
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    AnimBlendState before;
    AnimQueuedClip tail_before[8];
    memcpy(&before, &st, sizeof(st));
    memcpy(tail_before, st.layers[1].queued_tail,
           4u * sizeof(*tail_before));
    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(tail_before, st.layers[1].queued_tail,
                       4u * sizeof(*tail_before)) == 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    for (u32 i = 0; i < 3u; ++i)
        ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, i, 1.0f, false));
    ASSERT_EQ(st.layers[1].queued_tail_count, 8u);

    memcpy(&before, &st, sizeof(st));
    memcpy(tail_before, st.layers[1].queued_tail, sizeof(tail_before));
    anim_queue_test_set_byte_limit(8u * sizeof(AnimQueuedClip));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(tail_before, st.layers[1].queued_tail,
                       sizeof(tail_before)) == 0);
    anim_queue_test_set_byte_limit(SIZE_MAX);

    u32 saved_count = st.layers[1].queued_tail_count;
    u32 saved_capacity = st.layers[1].queued_tail_capacity;
    st.layers[1].queued_tail_count = UINT32_MAX - 2u;
    st.layers[1].queued_tail_capacity = UINT32_MAX - 2u;
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(tail_before, st.layers[1].queued_tail,
                       sizeof(tail_before)) == 0);
    st.layers[1].queued_tail_count = saved_count;
    st.layers[1].queued_tail_capacity = saved_capacity;
    anim_queue_test_reset();
    anim_blend_state_destroy(&st);
}

TEST(animation_queue_nonloop_advances_after_old_end)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_clip_add_event(&g_clips[0], 1.0f, "old_end");
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));

    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "old_end");
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_queue_fadeout_advances_or_removes)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 2, 0, 0, 2, 0, 0);
    anim_layer_play(&st, 0u, 2u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 3.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 2.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);

    anim_layer_stop(&st, 1u);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 2u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_fade_out(&st, 2u, 1.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[2].weight, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_count(&st, 2u), 0u);
    const f32 stopped_time = st.layers[2].time;
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[2].time, stopped_time, 0.0f);
    anim_blend_state_destroy(&st);
}

TEST(animation_queue_lifecycle_and_fade_done_order)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 12, 0, 0, 12, 0, 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    anim_layer_play(&st, 1u, 2u, 1.0f, false);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);

    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    anim_layer_stop(&st, 1u);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 0u);

    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    anim_crossfade(&st, 1u, 2u, 1.0f);
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    anim_layer_stop(&st, 1u);

    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    st.layers[1].time = 0.75f;
    anim_crossfade(&st, 1u, 2u, 0.5f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_queue_nonloop_end_waits_for_fadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 2.0f));

    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_queue_looping_fadeout_promotes_at_zero)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, true));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_queue_already_zero_fadeout_requeue_starts)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);

    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 0.5f, true));
    ASSERT_TRUE(st.layers[1].active);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_queue_zero_weight_current_reaches_pending)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    anim_layer_set_weight(&st, 1u, 0.0f);

    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_TRUE(st.layers[1].active);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_queue_zero_weight_fadeout_promotes_at_zero)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, true));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);

    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_TRUE(st.layers[1].active);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_queue_zero_weight_prefadeout_append_preserves_fifo)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 12, 0, 0, 12, 0, 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);

    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 0.75f, true));
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].queued_clip_index, 1u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].speed, 0.75f, 0.0f);
    ASSERT_TRUE(st.layers[1].queued_tail[1].looping);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);

    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 0u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 12.0f, 1e-6f);

    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.75f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    anim_layer_play(&st, 1u, 2u, 1.0f, false);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    anim_layer_stop(&st, 1u);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 0u);
    anim_blend_state_destroy(&st);
}

TEST(animation_queue_promoted_state_applies_metadata)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    anim_layer_set_weight(&st, 1u, 0.6f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.4f));
    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 1u, true));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 0.5f, true));

    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_TRUE(st.layers[1].active);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.6f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].additive_weight, 0.4f, 0.0f);
    ASSERT_FALSE(st.layers[1].disable_multilayer);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.6f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].additive_weight, 0.4f, 0.0f);
    anim_blend_state_destroy(&st);
}

static void animation_dynamic_fifo_order_assertions(AnimBlendState *st) {
    for (u32 i = 0; i < 3u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    for (u32 i = 0; i < 17u; ++i)
        ASSERT_TRUE(anim_layer_queue_clip(st, 1u, i % 3u, 1.0f, false));
    anim_queue_test_reset();
    for (u32 expected = 1; expected < 17u; ++expected) {
        anim_blend_evaluate(st, 1.0f, g_clips, 3u);
        ASSERT_EQ(st->layers[1].clip_index, expected % 3u);
        ASSERT_FLOAT_EQ(st->layers[1].time, 0.0f, 0.0f);
        ASSERT_EQ(anim_layer_queue_count(st, 1u), 17u - expected);
    }
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    ASSERT_FALSE(st->layers[1].has_queued_clip);
    ASSERT_EQ(st->layers[1].queued_tail_count, 0u);
    anim_blend_evaluate(st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st->local_positions[0].e[0], 8.0f, 1e-6f);
}

TEST(animation_dynamic_fifo_promotes_in_order)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    bool old_stderr = log_stderr_enabled();
    log_set_stderr_enabled(false);
    animation_dynamic_fifo_order_assertions(&st);
    log_set_stderr_enabled(old_stderr);
    anim_blend_state_destroy(&st);
}

TEST(animation_dynamic_fifo_lifecycle_preserves_tail)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 3u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 0.5f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 0.75f, true));
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 4u);
    anim_crossfade(&st, 1u, 2u, 1.0f);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.75f, 0.0f);
    ASSERT_TRUE(st.layers[1].queued_tail[0].looping);

    anim_blend_evaluate(&st, 2.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.75f, 0.0f);
    ASSERT_TRUE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.75f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.375f, 1e-6f);
    anim_blend_evaluate(&st, 2.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.875f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);

    anim_queue_test_reset();
    AnimQueuedClip *tail = st.layers[1].queued_tail;
    u32 capacity = st.layers[1].queued_tail_capacity;
    anim_layer_play(&st, 1u, 2u, 1.0f, false);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_TRUE(st.layers[1].queued_tail == tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, capacity);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    anim_layer_stop(&st, 1u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 0u);
    ASSERT_TRUE(st.layers[1].queued_tail == tail);
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    AnimBlendState zero;
    memset(&zero, 0, sizeof(zero));
    anim_blend_state_destroy(&st);
    ASSERT_TRUE(memcmp(&zero, &st, sizeof(st)) == 0);
}

TEST(animation_active_transition_api_and_atomic_reject)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(NULL, 1u), 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 16u), 0u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, -1.0f));
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_TRUE(st.layers[1].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.0f, 0.0f);

    anim_layer_play(&st, 2u, 0u, 1.0f, false);
    anim_crossfade(&st, 2u, 1u, 1.0f);
    ASSERT_TRUE(st.crossfade.active && st.crossfade.layer_index == 2u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    AnimBlendState before;
    AnimQueuedClip before_tail[6];
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    memcpy(&before, &st, sizeof(st));
    memcpy(before_tail, st.layers[1].queued_tail, sizeof(before_tail));
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_tail, st.layers[1].queued_tail,
                       sizeof(before_tail)) == 0);
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_fade_in(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_crossfade(&st, 1u, 2u, 1.0f);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);

    anim_layer_play(&st, 1u, 2u, 1.0f, false);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FALSE(st.layers[1].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0f, 0.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    anim_layer_stop(&st, 1u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 0u);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.0f, 0.0f);

    anim_layer_set_weight(&st, 1u, 1.0f);
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    anim_layer_set_mode(&st, 1u, (AnimBlendMode)2);
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    anim_crossfade(&st, 1u, 1u, 1.0f);
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, NAN));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, INFINITY));
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, -INFINITY));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_additive_activation_and_mode_guard)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    AnimQueuedClip *old_tail = st.layers[1].queued_tail;
    u32 old_capacity = st.layers[1].queued_tail_capacity;
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_TRUE(st.layers[1].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0f, 0.0f);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_OVERRIDE);
    ASSERT_EQ(st.layers[1].mode, ANIM_BLEND_ADDITIVE);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    ASSERT_EQ(st.layers[1].mode, ANIM_BLEND_ADDITIVE);

    anim_layer_play(&st, 2u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 1u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 0u, 1.0f, true, 1.0f));
    ASSERT_EQ(anim_layer_queue_active_count(&st, 2u), 3u);
    ASSERT_EQ(st.layers[2].queued_tail_count, 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_additive_oom_and_mode_guard)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_queue_test_reset();
    AnimQueuedClip *old_tail = st.layers[1].queued_tail;
    u32 old_capacity = st.layers[1].queued_tail_capacity;
    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 2u, 0.125f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    anim_queue_test_reset();
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.125f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_TRUE(st.layers[1].queued_tail[0].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_time, 1.0f, 0.0f);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_OVERRIDE);
    ASSERT_EQ(st.layers[1].mode, ANIM_BLEND_ADDITIVE);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    ASSERT_EQ(st.layers[1].mode, ANIM_BLEND_ADDITIVE);

    AnimQueuedClip tail_before = st.layers[1].queued_tail[0];
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(&tail_before, &st.layers[1].queued_tail[0],
                       sizeof(tail_before)) == 0);

    AnimBlendState override_st;
    anim_blend_state_init(&override_st, 4u);
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_active_count(&override_st, 1u), 4u);
    ASSERT_EQ(override_st.layers[1].queued_tail_count, 2u);
    anim_blend_state_destroy(&st);
    anim_blend_state_destroy(&override_st);
}

TEST(animation_four_active_additive_oom_and_mode_guard)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 4u; ++i) {
        f32 x = 4.0f + 2.0f * (f32)i;
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.125f, false, 1.0f));
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, 4u);

    anim_queue_test_reset();
    AnimQueuedClip *old_tail = st.layers[1].queued_tail;
    u32 old_capacity = st.layers[1].queued_tail_capacity;
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.0625f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    ASSERT_TRUE(st.layers[1].queued_tail[1].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_time, 1.0f, 0.0f);

    anim_layer_set_mode(&st, 1u, ANIM_BLEND_OVERRIDE);
    ASSERT_EQ(st.layers[1].mode, ANIM_BLEND_ADDITIVE);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    ASSERT_EQ(st.layers[1].mode, ANIM_BLEND_ADDITIVE);

    AnimBlendState before;
    AnimQueuedClip before_tail[2];
    memcpy(&before, &st, sizeof(st));
    memcpy(before_tail, st.layers[1].queued_tail, sizeof(before_tail));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_tail, st.layers[1].queued_tail,
                       sizeof(before_tail)) == 0);
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.125f, false, 1.0f));
    st.layers[1].queued_tail_capacity = st.layers[1].queued_tail_count;
    old_tail = st.layers[1].queued_tail;
    old_capacity = st.layers[1].queued_tail_capacity;
    AnimQueuedClip before_oom_tail = st.layers[1].queued_tail[0];
    memcpy(&before, &st, sizeof(st));
    anim_queue_test_reset();
    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 3u, 0.0625f, false, 1.0f));
    ASSERT_EQ(anim_queue_test_realloc_calls(), 1u);
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(&before_oom_tail, &st.layers[1].queued_tail[0],
                       sizeof(before_oom_tail)) == 0);
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    anim_queue_test_reset();
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.0625f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    anim_blend_state_destroy(&st);

    AnimBlendState override_st;
    anim_blend_state_init(&override_st, 4u);
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 3u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_active_count(&override_st, 1u), 5u);
    ASSERT_EQ(override_st.layers[1].queued_tail_count, 3u);
    anim_blend_state_destroy(&override_st);
}

TEST(animation_five_active_additive_oom_and_mode_guard)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 5u; ++i) {
        f32 x = 4.0f + 2.0f * (f32)i;
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.0625f, false, 1.0f));
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, 4u);

    anim_queue_test_reset();
    AnimQueuedClip *old_tail = st.layers[1].queued_tail;
    u32 old_capacity = st.layers[1].queued_tail_capacity;
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.03125f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[2].looping);
    ASSERT_TRUE(st.layers[1].queued_tail[2].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_time, 1.0f, 0.0f);

    AnimBlendState before;
    AnimQueuedClip before_tail[3];
    memcpy(&before, &st, sizeof(st));
    memcpy(before_tail, st.layers[1].queued_tail, sizeof(before_tail));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_tail, st.layers[1].queued_tail,
                       sizeof(before_tail)) == 0);
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.0625f, false, 1.0f));
    st.layers[1].queued_tail_capacity = st.layers[1].queued_tail_count;
    old_tail = st.layers[1].queued_tail;
    old_capacity = st.layers[1].queued_tail_capacity;
    AnimQueuedClip before_oom_tail[2];
    memcpy(before_oom_tail, st.layers[1].queued_tail, sizeof(before_oom_tail));
    memcpy(&before, &st, sizeof(st));
    anim_queue_test_reset();
    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 4u, 0.03125f, false, 1.0f));
    ASSERT_EQ(anim_queue_test_realloc_calls(), 1u);
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_oom_tail, st.layers[1].queued_tail,
                       sizeof(before_oom_tail)) == 0);
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    anim_queue_test_reset();
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.03125f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    anim_blend_state_destroy(&st);

    AnimBlendState override_st;
    anim_blend_state_init(&override_st, 4u);
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 3u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 4u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&override_st, 1u, 5u, 1.0f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_active_count(&override_st, 1u), 6u);
    ASSERT_EQ(override_st.layers[1].queued_tail_count, 4u);
    anim_blend_state_destroy(&override_st);
}

TEST(animation_six_active_additive_oom_and_mode_guard)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 7u; ++i) {
        f32 x = 4.0f + 2.0f * (f32)i;
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.03125f, false, 1.0f));
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, 4u);

    AnimBlendState oom_st;
    anim_blend_state_init(&oom_st, 4u);
    anim_layer_play(&oom_st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&oom_st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&oom_st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 2u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 3u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 4u, 0.03125f, false, 1.0f));
    oom_st.layers[1].queued_tail_capacity = oom_st.layers[1].queued_tail_count;
    AnimQueuedClip *oom_old_tail = oom_st.layers[1].queued_tail;
    u32 oom_old_capacity = oom_st.layers[1].queued_tail_capacity;
    AnimQueuedClip before_oom_tail[3];
    memcpy(before_oom_tail, oom_st.layers[1].queued_tail,
           sizeof(before_oom_tail));
    AnimBlendState before_oom;
    memcpy(&before_oom, &oom_st, sizeof(oom_st));
    anim_queue_test_reset();
    anim_queue_test_fail_next_realloc();
    bool oom_queued = anim_layer_queue_transition(
        &oom_st, 1u, 5u, 0.015625f, false, 1.0f);
    usize oom_realloc_calls = anim_queue_test_realloc_calls();
    bool oom_state_unchanged = memcmp(&before_oom, &oom_st, sizeof(oom_st)) == 0;
    bool oom_tail_unchanged = memcmp(
        before_oom_tail, oom_st.layers[1].queued_tail,
        sizeof(before_oom_tail)) == 0;
    bool oom_pointer_unchanged = oom_st.layers[1].queued_tail == oom_old_tail;
    bool oom_capacity_unchanged =
        oom_st.layers[1].queued_tail_capacity == oom_old_capacity;
    bool oom_count_unchanged = oom_st.layers[1].queued_tail_count == 3u;
    anim_queue_test_reset();
    bool oom_retry = anim_layer_queue_transition(
        &oom_st, 1u, 5u, 0.015625f, false, 1.0f);

    AnimBlendState override_st;
    anim_blend_state_init(&override_st, 4u);
    anim_layer_play(&override_st, 1u, 0u, 1.0f, true);
    bool override_ok = true;
    for (u32 i = 1u; i < 7u; ++i) {
        override_ok = anim_layer_queue_transition(
            &override_st, 1u, i, 1.0f, false, 1.0f) && override_ok;
    }

    anim_queue_test_reset();
    AnimQueuedClip *old_tail = st.layers[1].queued_tail;
    u32 old_capacity = st.layers[1].queued_tail_capacity;
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    bool sixth_queued = anim_layer_queue_transition(
        &st, 1u, 5u, 0.015625f, false, 1.0f);
    usize sixth_realloc_calls = anim_queue_test_realloc_calls();

    AnimBlendState before;
    AnimQueuedClip before_tail[4] = {{0}};
    memcpy(&before, &st, sizeof(st));
    u32 before_tail_count = st.layers[1].queued_tail_count;
    memcpy(before_tail, st.layers[1].queued_tail,
           before_tail_count * sizeof(*before_tail));
    bool fifo_queued = anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false);
    bool fifo_state_unchanged = memcmp(&before, &st, sizeof(st)) == 0;
    bool fifo_tail_unchanged = memcmp(
        before_tail, st.layers[1].queued_tail,
        before_tail_count * sizeof(*before_tail)) == 0;
    usize fifo_realloc_calls = anim_queue_test_realloc_calls();

    ASSERT_TRUE(sixth_queued);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(sixth_realloc_calls, 0u);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[3].looping);
    ASSERT_TRUE(st.layers[1].queued_tail[3].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_time, 1.0f, 0.0f);

    ASSERT_EQ(before_tail_count, 4u);
    ASSERT_FALSE(fifo_queued);
    ASSERT_TRUE(fifo_state_unchanged);
    ASSERT_TRUE(fifo_tail_unchanged);
    ASSERT_EQ(fifo_realloc_calls, 0u);

    ASSERT_FALSE(oom_queued);
    ASSERT_EQ(oom_realloc_calls, 1u);
    ASSERT_TRUE(oom_state_unchanged);
    ASSERT_TRUE(oom_tail_unchanged);
    ASSERT_TRUE(oom_pointer_unchanged);
    ASSERT_TRUE(oom_capacity_unchanged);
    ASSERT_TRUE(oom_count_unchanged);
    ASSERT_TRUE(oom_retry);
    ASSERT_EQ(anim_layer_queue_active_count(&oom_st, 1u), 6u);
    ASSERT_EQ(oom_st.layers[1].queued_tail_count, 4u);

    ASSERT_TRUE(override_ok);
    ASSERT_EQ(anim_layer_queue_active_count(&override_st, 1u), 7u);
    ASSERT_EQ(override_st.layers[1].queued_tail_count, 5u);

    anim_blend_state_destroy(&override_st);
    anim_blend_state_destroy(&oom_st);
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_additive_oom_and_mode_guard)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 8u; ++i) {
        f32 x = 4.0f + 2.0f * (f32)i;
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.015625f, false, 1.0f));
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, 4u);

    anim_queue_test_reset();
    AnimQueuedClip previous_tail[4];
    memcpy(previous_tail, st.layers[1].queued_tail, sizeof(previous_tail));
    usize initial_realloc_calls = anim_queue_test_realloc_calls();
    bool seventh_queued = anim_layer_queue_transition(
        &st, 1u, 6u, 0.0078125f, false, 1.0f);
    usize seventh_realloc_calls = anim_queue_test_realloc_calls();
    u32 seventh_capacity = 0u;
    bool seventh_tail_preserved = false;
    if (seventh_queued && st.layers[1].queued_tail_count == 5u &&
        st.layers[1].queued_tail != NULL) {
        seventh_tail_preserved = memcmp(
            previous_tail, st.layers[1].queued_tail, sizeof(previous_tail)) == 0;
        seventh_capacity = st.layers[1].queued_tail_capacity;
    }

    AnimBlendState before;
    AnimQueuedClip before_tail[5] = {{0}};
    memcpy(&before, &st, sizeof(st));
    u32 before_tail_count = st.layers[1].queued_tail_count;
    if (st.layers[1].queued_tail != NULL) {
        memcpy(before_tail, st.layers[1].queued_tail,
               before_tail_count * sizeof(*before_tail));
    }
    anim_queue_test_reset();
    bool fifo_queued = anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false);
    usize fifo_realloc_calls = anim_queue_test_realloc_calls();
    bool fifo_state_unchanged = memcmp(&before, &st, sizeof(st)) == 0;
    bool fifo_tail_unchanged = memcmp(
        before_tail, st.layers[1].queued_tail,
        before_tail_count * sizeof(*before_tail)) == 0;

    AnimBlendState oom_st;
    anim_blend_state_init(&oom_st, 4u);
    anim_layer_play(&oom_st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&oom_st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&oom_st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 2u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 3u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 4u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 5u, 0.015625f, false, 1.0f));
    oom_st.layers[1].queued_tail_capacity = oom_st.layers[1].queued_tail_count;
    AnimQueuedClip *oom_old_tail = oom_st.layers[1].queued_tail;
    u32 oom_old_capacity = oom_st.layers[1].queued_tail_capacity;
    AnimQueuedClip before_oom_tail[4];
    memcpy(before_oom_tail, oom_st.layers[1].queued_tail,
           sizeof(before_oom_tail));
    AnimBlendState before_oom;
    memcpy(&before_oom, &oom_st, sizeof(oom_st));
    anim_queue_test_reset();
    anim_queue_test_fail_next_realloc();
    bool oom_queued = anim_layer_queue_transition(
        &oom_st, 1u, 6u, 0.0078125f, false, 1.0f);
    usize oom_realloc_calls = anim_queue_test_realloc_calls();
    bool oom_state_unchanged = memcmp(&before_oom, &oom_st, sizeof(oom_st)) == 0;
    bool oom_tail_unchanged = memcmp(
        before_oom_tail, oom_st.layers[1].queued_tail,
        sizeof(before_oom_tail)) == 0;
    bool oom_pointer_unchanged = oom_st.layers[1].queued_tail == oom_old_tail;
    bool oom_capacity_unchanged =
        oom_st.layers[1].queued_tail_capacity == oom_old_capacity;
    bool oom_count_unchanged = oom_st.layers[1].queued_tail_count == 4u;
    anim_queue_test_reset();
    bool oom_retry = anim_layer_queue_transition(
        &oom_st, 1u, 6u, 0.0078125f, false, 1.0f);
    usize oom_retry_realloc_calls = anim_queue_test_realloc_calls();

    AnimBlendState override_st;
    anim_blend_state_init(&override_st, 4u);
    anim_layer_play(&override_st, 1u, 0u, 1.0f, true);
    bool override_ok = true;
    for (u32 i = 1u; i < 8u; ++i) {
        override_ok = anim_layer_queue_transition(
            &override_st, 1u, i, 1.0f, false, 1.0f) && override_ok;
    }

    ASSERT_EQ(initial_realloc_calls, 0u);
    ASSERT_TRUE(seventh_queued);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    ASSERT_TRUE(st.layers[1].queued_tail != NULL);
    ASSERT_EQ(seventh_capacity, 8u);
    ASSERT_EQ(seventh_realloc_calls, 1u);
    ASSERT_TRUE(seventh_tail_preserved);
    ASSERT_EQ(st.layers[1].queued_tail[4].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].speed, 0.0078125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[4].looping);
    ASSERT_TRUE(st.layers[1].queued_tail[4].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_time, 1.0f, 0.0f);

    ASSERT_EQ(before_tail_count, 5u);
    ASSERT_FALSE(fifo_queued);
    ASSERT_TRUE(fifo_state_unchanged);
    ASSERT_TRUE(fifo_tail_unchanged);
    ASSERT_EQ(fifo_realloc_calls, 0u);

    ASSERT_FALSE(oom_queued);
    ASSERT_EQ(oom_realloc_calls, 1u);
    ASSERT_TRUE(oom_state_unchanged);
    ASSERT_TRUE(oom_tail_unchanged);
    ASSERT_TRUE(oom_pointer_unchanged);
    ASSERT_TRUE(oom_capacity_unchanged);
    ASSERT_TRUE(oom_count_unchanged);
    ASSERT_TRUE(oom_retry);
    ASSERT_EQ(oom_retry_realloc_calls, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&oom_st, 1u), 7u);
    ASSERT_EQ(oom_st.layers[1].queued_tail_count, 5u);
    ASSERT_EQ(oom_st.layers[1].queued_tail_capacity, 8u);

    ASSERT_TRUE(override_ok);
    ASSERT_EQ(anim_layer_queue_active_count(&override_st, 1u), 8u);
    ASSERT_EQ(override_st.layers[1].queued_tail_count, 6u);

    anim_blend_state_destroy(&override_st);
    anim_blend_state_destroy(&oom_st);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_additive_activation_oom_and_ninth_reject)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 9u; ++i) {
        f32 x = 4.0f + 2.0f * (f32)i;
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.015625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.0078125f, false, 1.0f));
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, 8u);

    anim_queue_test_reset();
    AnimQueuedClip *old_tail = st.layers[1].queued_tail;
    u32 old_capacity = st.layers[1].queued_tail_capacity;
    ASSERT_EQ(anim_queue_test_realloc_calls(), 0u);
    bool eighth_queued = anim_layer_queue_transition(
        &st, 1u, 7u, 0.00390625f, false, 1.0f);
    usize eighth_realloc_calls = anim_queue_test_realloc_calls();

    bool ninth_fixture_ready = false;
    bool ninth_queued = false;
    bool ninth_state_unchanged = false;
    bool ninth_tail_unchanged = false;
    bool fifo_queued = false;
    bool fifo_state_unchanged = false;
    bool fifo_tail_unchanged = false;
    usize ninth_realloc_calls = 0u;
    usize fifo_realloc_calls = 0u;
    if (eighth_queued && st.layers[1].queued_tail_count == 6u &&
        st.layers[1].queued_tail != NULL) {
        AnimBlendState before;
        AnimQueuedClip before_tail[6];
        memcpy(&before, &st, sizeof(st));
        memcpy(before_tail, st.layers[1].queued_tail, sizeof(before_tail));
        ninth_queued = anim_layer_queue_transition(
            &st, 1u, 8u, 0.001953125f, false, 1.0f);
        ninth_realloc_calls = anim_queue_test_realloc_calls();
        ninth_state_unchanged = memcmp(&before, &st, sizeof(st)) == 0;
        ninth_tail_unchanged = memcmp(
            before_tail, st.layers[1].queued_tail, sizeof(before_tail)) == 0;
        fifo_queued = anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false);
        fifo_realloc_calls = anim_queue_test_realloc_calls();
        fifo_state_unchanged = memcmp(&before, &st, sizeof(st)) == 0;
        fifo_tail_unchanged = memcmp(
            before_tail, st.layers[1].queued_tail, sizeof(before_tail)) == 0;
        ninth_fixture_ready = true;
    }

    AnimBlendState oom_st;
    anim_blend_state_init(&oom_st, 4u);
    anim_layer_play(&oom_st, 1u, 0u, 1.0f, true);
    anim_layer_set_mode(&oom_st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&oom_st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 1u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 2u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 3u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 4u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 5u, 0.015625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&oom_st, 1u, 6u, 0.0078125f, false, 1.0f));
    oom_st.layers[1].queued_tail_capacity = oom_st.layers[1].queued_tail_count;
    AnimQueuedClip *oom_old_tail = oom_st.layers[1].queued_tail;
    u32 oom_old_capacity = oom_st.layers[1].queued_tail_capacity;
    u32 oom_old_count = oom_st.layers[1].queued_tail_count;
    AnimQueuedClip before_oom_tail[5];
    memcpy(before_oom_tail, oom_st.layers[1].queued_tail,
           sizeof(before_oom_tail));
    AnimBlendState before_oom;
    memcpy(&before_oom, &oom_st, sizeof(oom_st));
    anim_queue_test_reset();
    anim_queue_test_fail_next_realloc();
    bool oom_queued = anim_layer_queue_transition(
        &oom_st, 1u, 7u, 0.00390625f, false, 1.0f);
    usize oom_realloc_calls = anim_queue_test_realloc_calls();
    bool oom_state_unchanged = memcmp(&before_oom, &oom_st, sizeof(oom_st)) == 0;
    bool oom_tail_unchanged = memcmp(
        before_oom_tail, oom_st.layers[1].queued_tail,
        sizeof(before_oom_tail)) == 0;
    bool oom_pointer_unchanged = oom_st.layers[1].queued_tail == oom_old_tail;
    bool oom_capacity_unchanged =
        oom_st.layers[1].queued_tail_capacity == oom_old_capacity;
    bool oom_count_unchanged = oom_st.layers[1].queued_tail_count == oom_old_count;
    anim_queue_test_reset();
    bool oom_retry = anim_layer_queue_transition(
        &oom_st, 1u, 7u, 0.00390625f, false, 1.0f);
    usize oom_retry_realloc_calls = anim_queue_test_realloc_calls();

    AnimBlendState override_st;
    anim_blend_state_init(&override_st, 4u);
    anim_layer_play(&override_st, 1u, 0u, 1.0f, true);
    bool override_ok = true;
    for (u32 i = 1u; i < 8u; ++i) {
        override_ok = anim_layer_queue_transition(
            &override_st, 1u, i, 1.0f, false, 1.0f) && override_ok;
    }
    AnimQueuedClip *override_old_tail = override_st.layers[1].queued_tail;
    u32 override_old_capacity = override_st.layers[1].queued_tail_capacity;
    u32 override_old_count = override_st.layers[1].queued_tail_count;
    AnimBlendState before_override;
    AnimQueuedClip before_override_tail[6];
    memcpy(&before_override, &override_st, sizeof(override_st));
    memcpy(before_override_tail, override_st.layers[1].queued_tail,
           sizeof(before_override_tail));
    anim_queue_test_reset();
    bool override_ninth_queued = anim_layer_queue_transition(
        &override_st, 1u, 8u, 1.0f, false, 1.0f);
    usize override_realloc_calls = anim_queue_test_realloc_calls();
    bool override_state_unchanged =
        memcmp(&before_override, &override_st, sizeof(override_st)) == 0;
    bool override_tail_unchanged = memcmp(
        before_override_tail, override_st.layers[1].queued_tail,
        sizeof(before_override_tail)) == 0;
    bool override_pointer_unchanged =
        override_st.layers[1].queued_tail == override_old_tail;
    bool override_capacity_unchanged =
        override_st.layers[1].queued_tail_capacity == override_old_capacity;
    bool override_count_unchanged =
        override_st.layers[1].queued_tail_count == override_old_count;

    ASSERT_TRUE(eighth_queued);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 6u);
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(eighth_realloc_calls, 0u);
    ASSERT_TRUE(st.layers[1].queued_tail[5].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[5].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].speed, 0.00390625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[5].looping);

    ASSERT_TRUE(ninth_fixture_ready);
    ASSERT_FALSE(ninth_queued);
    ASSERT_TRUE(ninth_state_unchanged);
    ASSERT_TRUE(ninth_tail_unchanged);
    ASSERT_EQ(ninth_realloc_calls, 0u);
    ASSERT_FALSE(fifo_queued);
    ASSERT_TRUE(fifo_state_unchanged);
    ASSERT_TRUE(fifo_tail_unchanged);
    ASSERT_EQ(fifo_realloc_calls, 0u);

    ASSERT_FALSE(oom_queued);
    ASSERT_EQ(oom_realloc_calls, 1u);
    ASSERT_TRUE(oom_state_unchanged);
    ASSERT_TRUE(oom_tail_unchanged);
    ASSERT_TRUE(oom_pointer_unchanged);
    ASSERT_TRUE(oom_capacity_unchanged);
    ASSERT_TRUE(oom_count_unchanged);
    ASSERT_TRUE(oom_retry);
    ASSERT_EQ(oom_retry_realloc_calls, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&oom_st, 1u), 8u);
    ASSERT_EQ(oom_st.layers[1].queued_tail_count, 6u);
    ASSERT_EQ(oom_st.layers[1].queued_tail_capacity, 10u);

    ASSERT_TRUE(override_ok);
    ASSERT_EQ(anim_layer_queue_active_count(&override_st, 1u), 8u);
    ASSERT_EQ(override_st.layers[1].queued_tail_count, 6u);
    ASSERT_FALSE(override_ninth_queued);
    ASSERT_EQ(override_realloc_calls, 0u);
    ASSERT_TRUE(override_state_unchanged);
    ASSERT_TRUE(override_tail_unchanged);
    ASSERT_TRUE(override_pointer_unchanged);
    ASSERT_TRUE(override_capacity_unchanged);
    ASSERT_TRUE(override_count_unchanged);

    anim_blend_state_destroy(&override_st);
    anim_blend_state_destroy(&oom_st);
    anim_blend_state_destroy(&st);
}

static u32 g_two_active_event_count;
static char g_two_active_events[8][32];

static void two_active_event_cb(const char *name, f32 time, void *user) {
    (void)time;
    (void)user;
    if (g_two_active_event_count < 8u) {
        snprintf(g_two_active_events[g_two_active_event_count], 32u, "%s", name);
    }
    ++g_two_active_event_count;
}

static void init_two_active_additive_trs_clips(void) {
    init_translation_clip(&g_clips[0], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    f32 times[2] = {0.0f, 1.0f};
    f32 identity_rot[2][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}};
    f32 new_rot[2][4] = {
        {0, 0, 0.70710678f, 0.70710678f},
        {0, 0, 0.70710678f, 0.70710678f},
    };
    f32 base_scale[2][4] = {{2, 2, 2, 0}, {2, 2, 2, 0}};
    f32 unit_scale[2][4] = {{1, 1, 1, 0}, {1, 1, 1, 0}};
    f32 new_scale[2][4] = {{3, 3, 3, 0}, {3, 3, 3, 0}};
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)identity_rot);
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)base_scale);
    anim_clip_add_channel(&g_clips[1], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)identity_rot);
    anim_clip_add_channel(&g_clips[1], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)unit_scale);
    anim_clip_add_channel(&g_clips[2], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)new_rot);
    anim_clip_add_channel(&g_clips[2], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)new_scale);
}

static void init_three_active_additive_trs_clips(void) {
    init_two_active_additive_trs_clips();
    f32 times[2] = {0.0f, 1.0f};
    f32 base_bone1_pos[2][4] = {{6, 0, 0, 0}, {6, 0, 0, 0}};
    f32 identity_rot[2][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}};
    f32 base_bone1_scale[2][4] = {{2, 2, 2, 0}, {2, 2, 2, 0}};
    anim_clip_add_channel(&g_clips[0], 1u, ANIM_PATH_TRANSLATION, 2u,
                          times, (const f32 *)base_bone1_pos);
    anim_clip_add_channel(&g_clips[0], 1u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)identity_rot);
    anim_clip_add_channel(&g_clips[0], 1u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)base_bone1_scale);

    init_translation_clip(&g_clips[3], 0u, 0.0625f,
                          12.5f, 0, 0, 12.5f, 0, 0);
    f32 third_times[2] = {0.0f, 0.0625f};
    f32 third_rot[2][4] = {{0, 0, 1, 0}, {0, 0, 1, 0}};
    f32 third_scale[2][4] = {{5, 5, 5, 0}, {5, 5, 5, 0}};
    anim_clip_add_channel(&g_clips[3], 0u, ANIM_PATH_ROTATION, 2u,
                          third_times, (const f32 *)third_rot);
    anim_clip_add_channel(&g_clips[3], 0u, ANIM_PATH_SCALE, 2u,
                          third_times, (const f32 *)third_scale);
}

static void init_four_active_additive_trs_clips(void) {
    init_two_active_additive_trs_clips();
    f32 times[2] = {0.0f, 1.0f};
    f32 base_bone1_pos[2][4] = {{6, 0, 0, 0}, {6, 0, 0, 0}};
    f32 base_bone1_rot[2][4] = {
        {0, 0, 0.70710678f, 0.70710678f},
        {0, 0, 0.70710678f, 0.70710678f},
    };
    f32 base_bone1_scale[2][4] = {{2, 2, 2, 0}, {2, 2, 2, 0}};
    anim_clip_add_channel(&g_clips[0], 1u, ANIM_PATH_TRANSLATION, 2u,
                          times, (const f32 *)base_bone1_pos);
    anim_clip_add_channel(&g_clips[0], 1u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)base_bone1_rot);
    anim_clip_add_channel(&g_clips[0], 1u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)base_bone1_scale);

    init_translation_clip(&g_clips[3], 0u, 0.0625f,
                          12.5f, 0, 0, 12.5f, 0, 0);
    f32 third_times[2] = {0.0f, 0.0625f};
    f32 third_rot[2][4] = {{0, 0, 1, 0}, {0, 0, 1, 0}};
    f32 third_scale[2][4] = {{5, 5, 5, 0}, {5, 5, 5, 0}};
    anim_clip_add_channel(&g_clips[3], 0u, ANIM_PATH_ROTATION, 2u,
                          third_times, (const f32 *)third_rot);
    anim_clip_add_channel(&g_clips[3], 0u, ANIM_PATH_SCALE, 2u,
                          third_times, (const f32 *)third_scale);

    init_translation_clip(&g_clips[4], 0u, 0.03125f,
                          20, 0, 0, 20, 0, 0);
    f32 fourth_times[2] = {0.0f, 0.03125f};
    f32 fourth_rot[2][4] = {
        {0, 0, 0.3826834324f, 0.9238795325f},
        {0, 0, 0.3826834324f, 0.9238795325f},
    };
    f32 fourth_scale[2][4] = {{7, 7, 7, 0}, {7, 7, 7, 0}};
    anim_clip_add_channel(&g_clips[4], 0u, ANIM_PATH_ROTATION, 2u,
                          fourth_times, (const f32 *)fourth_rot);
    anim_clip_add_channel(&g_clips[4], 0u, ANIM_PATH_SCALE, 2u,
                          fourth_times, (const f32 *)fourth_scale);
}

static void init_five_active_additive_trs_clips(void) {
    init_four_active_additive_trs_clips();
    init_translation_clip(&g_clips[5], 0u, 0.015625f,
                          27.5f, 0, 0, 27.5f, 0, 0);
    f32 fifth_times[2] = {0.0f, 0.015625f};
    f32 fifth_rot[2][4] = {
        {0, 0, 0.9238795325f, 0.3826834324f},
        {0, 0, 0.9238795325f, 0.3826834324f},
    };
    f32 fifth_scale[2][4] = {{9, 9, 9, 0}, {9, 9, 9, 0}};
    anim_clip_add_channel(&g_clips[5], 0u, ANIM_PATH_ROTATION, 2u,
                          fifth_times, (const f32 *)fifth_rot);
    anim_clip_add_channel(&g_clips[5], 0u, ANIM_PATH_SCALE, 2u,
                          fifth_times, (const f32 *)fifth_scale);
}

static void init_six_active_additive_trs_clips(void) {
    init_five_active_additive_trs_clips();
    init_translation_clip(&g_clips[6], 0u, 0.0078125f,
                          35.0f, 0, 0, 35.0f, 0, 0);
    f32 sixth_times[2] = {0.0f, 0.0078125f};
    f32 sixth_rot[2][4] = {
        {0, 0, 0.5f, 0.8660254038f},
        {0, 0, 0.5f, 0.8660254038f},
    };
    f32 sixth_scale[2][4] = {{11, 11, 11, 0}, {11, 11, 11, 0}};
    anim_clip_add_channel(&g_clips[6], 0u, ANIM_PATH_ROTATION, 2u,
                          sixth_times, (const f32 *)sixth_rot);
    anim_clip_add_channel(&g_clips[6], 0u, ANIM_PATH_SCALE, 2u,
                          sixth_times, (const f32 *)sixth_scale);
}

static void init_seven_active_additive_trs_clips(void) {
    init_six_active_additive_trs_clips();
    init_translation_clip(&g_clips[7], 0u, 0.00390625f,
                          42.5f, 0, 0, 42.5f, 0, 0);
    f32 seventh_times[2] = {0.0f, 0.00390625f};
    f32 seventh_rot[2][4] = {
        {0, 0, 0.2588190451f, 0.9659258263f},
        {0, 0, 0.2588190451f, 0.9659258263f},
    };
    f32 seventh_scale[2][4] = {{13, 13, 13, 0}, {13, 13, 13, 0}};
    anim_clip_add_channel(&g_clips[7], 0u, ANIM_PATH_ROTATION, 2u,
                          seventh_times, (const f32 *)seventh_rot);
    anim_clip_add_channel(&g_clips[7], 0u, ANIM_PATH_SCALE, 2u,
                          seventh_times, (const f32 *)seventh_scale);
}

static void init_eight_active_additive_trs_clips(void) {
    init_seven_active_additive_trs_clips();
    init_translation_clip(&g_clips[8], 0u, 0.001953125f,
                          50.0f, 0, 0, 50.0f, 0, 0);
    f32 eighth_times[2] = {0.0f, 0.001953125f};
    f32 eighth_rot[2][4] = {
        {0, 0, 0.1305261922f, 0.9914448614f},
        {0, 0, 0.1305261922f, 0.9914448614f},
    };
    f32 eighth_scale[2][4] = {{15, 15, 15, 0}, {15, 15, 15, 0}};
    anim_clip_add_channel(&g_clips[8], 0u, ANIM_PATH_ROTATION, 2u,
                          eighth_times, (const f32 *)eighth_rot);
    anim_clip_add_channel(&g_clips[8], 0u, ANIM_PATH_SCALE, 2u,
                          eighth_times, (const f32 *)eighth_scale);
}

TEST(animation_four_active_additive_weights_time_trs_events_and_promote)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_four_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f / 32.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f / 32.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 5.0f / 32.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 25.0f / 32.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 2677.0f / 256.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 75.0f / 16.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[1].e[0], 2.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.70710678f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 0.70710678f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.1394800533f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9902248809f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[0].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_FALSE(st.layers[1].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 11.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 5.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0970662752f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9952779201f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_additive_weights_time_trs_events_and_promote)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_five_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 25.0f / 3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 25.0f / 3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 113.0f / 3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 565.0f / 3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 2825.0f / 3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 43968.0f / 3553.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 20352.0f / 3553.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.2420905894f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9702536506f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[1].e[0], 2.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.70710678f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 0.70710678f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[0].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[0].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_FALSE(st.layers[1].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 103.0f / 8.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.2634702856f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9646675120f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    anim_blend_state_destroy(&st);
}

TEST(animation_six_active_additive_weights_time_trs_events_and_promote)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_six_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.005f, "additive_sixth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 2825.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight,
                    2825.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight,
                    12025.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight,
                    54353.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight,
                    271765.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight,
                    1358825.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 97155217.0f / 6810472.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 11476355.0f / 1702618.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.1526471599f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9882807519f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[1].e[0], 2.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.70710678f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 0.70710678f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 4u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_STR_EQ(g_two_active_events[3], "additive_sixth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[0].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[2].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[1].looping);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[0].looping);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_FALSE(st.layers[1].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 59.0f / 4.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 7.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.1282635287f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9917401208f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 4u);
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_additive_weights_time_trs_events_and_promote)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_seven_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.005f, "additive_sixth_mid");
    anim_clip_add_event(&g_clips[7], 0.002f, "additive_seventh_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 0.0078125f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.5f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight,
                    271765.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight,
                    271765.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight,
                    1121525.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight,
                    4773925.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight,
                    21578141.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight,
                    107890705.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight,
                    539453525.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0],
                    87233384943.0f / 5402890808.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0],
                    5230046531.0f / 675361351.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0830484342f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9965455120f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[1].e[0], 2.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.70710678f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 0.70710678f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 5u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_STR_EQ(g_two_active_events[3], "additive_sixth_mid");
    ASSERT_STR_EQ(g_two_active_events[4], "additive_seventh_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[0].looping);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[1].looping);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[2].looping);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].speed, 0.0078125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[3].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.0078125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.0078125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_FALSE(st.layers[1].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 133.0f / 8.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 8.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0651221584f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9978772993f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 5u);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_additive_weights_time_trs_events_and_promote)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_eight_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.005f, "additive_sixth_mid");
    anim_clip_add_event(&g_clips[7], 0.002f, "additive_seventh_mid");
    anim_clip_add_event(&g_clips[8], 0.001f, "additive_eighth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 0.0078125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 8u, 0.00390625f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 9u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.001953125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    for (u32 i = 0; i < 6u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.5f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight,
                    107890705.0f / 1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight,
                    107890705.0f / 1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight,
                    438356945.0f / 1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight,
                    1809019825.0f / 1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight,
                    7700341025.0f / 1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight,
                    34805541433.0f / 1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight,
                    174027707165.0f / 1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_weight,
                    870138535825.0f / 1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0],
                    157029654930259.0f / 8713082269024.0f, 4e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0],
                    2381161824089.0f / 272283820907.0f, 4e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0430188721f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9990742598f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[1].e[0], 2.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.70710678f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 0.70710678f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 6u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_STR_EQ(g_two_active_events[3], "additive_sixth_mid");
    ASSERT_STR_EQ(g_two_active_events[4], "additive_seventh_mid");
    ASSERT_STR_EQ(g_two_active_events[5], "additive_eighth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[0].looping);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[1].looping);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[2].looping);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].speed, 0.0078125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[3].looping);
    ASSERT_EQ(st.layers[1].queued_tail[4].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.001953125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].speed, 0.00390625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_tail[4].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.001953125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.001953125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.001953125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.0078125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.001953125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.0078125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.001953125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.00390625f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.001953125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.00390625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_FALSE(st.layers[1].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.001953125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 37.0f / 2.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 9.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0326840182f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9994657348f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 6u);
    anim_blend_state_destroy(&st);
}

typedef struct {
    bool setup_ok;
    f32 position;
    f32 scale;
    f32 fifth_time;
    u32 active_count;
    u32 event_count;
    char events[3][32];
} FiveActiveMissingResult;

static void eval_five_active_additive_missing(u32 missing,
                                               FiveActiveMissingResult *result) {
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_five_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, missing == 1u ? 99u : 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    result->setup_ok = anim_layer_set_additive_weight(&st, 1u, 0.25f);
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 2u ? 99u : 2u, 0.5f, true, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 3u ? 99u : 3u, 0.125f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 4u ? 99u : 4u, 0.0625f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 5u ? 99u : 5u, 0.03125f, false, 1.0f) && result->setup_ok;
    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    result->position = st.local_positions[0].e[0];
    result->scale = st.local_scales[0].e[0];
    result->fifth_time = st.layers[1].queued_tail_count > 2u
        ? st.layers[1].queued_tail[2].time : -1.0f;
    result->active_count = anim_layer_queue_active_count(&st, 1u);
    result->event_count = g_two_active_event_count;
    memcpy(result->events, g_two_active_events, sizeof(result->events));
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_additive_missing_clips_use_neutral_seed)
{
    static const struct {
        u32 missing;
        f32 position;
        f32 scale;
        u32 event_count;
        const char *events[3];
    } cases[5] = {
        {5u, 196369.0f / 28424.0f, 9052.0f / 3553.0f, 2u,
         {"additive_third_mid", "additive_fourth_mid", NULL}},
        {4u, 41143.0f / 3553.0f, 18657.0f / 3553.0f, 2u,
         {"additive_third_mid", "additive_fifth_mid", NULL}},
        {3u, 348919.0f / 28424.0f, 20126.0f / 3553.0f, 2u,
         {"additive_fourth_mid", "additive_fifth_mid", NULL}},
        {2u, 87861.0f / 7106.0f, 20327.0f / 3553.0f, 3u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid"}},
        {1u, 87911.0f / 7106.0f, 20352.0f / 3553.0f, 3u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid"}},
    };
    FiveActiveMissingResult results[5];
    for (u32 i = 0; i < 5u; ++i) {
        eval_five_active_additive_missing(cases[i].missing, &results[i]);
    }
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_TRUE(results[i].setup_ok);
        ASSERT_FLOAT_EQ(results[i].position, cases[i].position, 2e-5f);
        ASSERT_FLOAT_EQ(results[i].scale, cases[i].scale, 2e-5f);
        ASSERT_FLOAT_EQ(results[i].fifth_time, 0.015625f, 1e-6f);
        ASSERT_EQ(results[i].active_count, 5u);
        ASSERT_EQ(results[i].event_count, cases[i].event_count);
        for (u32 e = 0; e < cases[i].event_count; ++e) {
            ASSERT_STR_EQ(results[i].events[e], cases[i].events[e]);
        }
    }
}

TEST(animation_four_active_additive_missing_clips_use_neutral_seed)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_four_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 99u, 0.0625f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 1677.0f / 256.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 75.0f / 32.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_four_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 99u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 319.0f / 32.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 35.0f / 8.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_fourth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_four_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 99u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 2665.0f / 256.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 149.0f / 32.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_four_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 99u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 2673.0f / 256.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 75.0f / 16.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_state_destroy(&st);
}

TEST(animation_four_active_additive_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_four_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);

    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 11.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 5.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 4.0f, 12.5f, 0, 0, 12.5f, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 4.0f, 20, 0, 0, 20, 0, 0);
    anim_clip_add_event(&g_clips[3], 0.4f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.4f, "additive_fourth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 1.0f, true, 1.0f));

    anim_blend_evaluate(&st, 0.25f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 1.0f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 0u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_four_active_additive_loop_wrap_and_full_cycle_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 1.0f, 12.5f, 0, 0, 12.5f, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 1.0f, 20, 0, 0, 20, 0, 0);
    anim_clip_add_event(&g_clips[4], 1.0f, "additive_fourth_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 1.0f, true, 4.0f));

    anim_blend_evaluate(&st, 1.0f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_fourth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fourth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_state_destroy(&st);
}

TEST(animation_four_active_additive_weight_layer_blend_and_multilayer)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_four_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, true, 2.0f));
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.5f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4213.0f / 512.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 107.0f / 32.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    for (u32 b = 0u; b < 2u; ++b) {
        ASSERT_FLOAT_EQ(st.local_positions[b].e[0], 6.0f, 2e-5f);
        ASSERT_FLOAT_EQ(st.local_scales[b].e[0], 2.0f, 2e-5f);
    }
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 1.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.70710678f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 0.70710678f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_state_destroy(&st);
}

TEST(animation_four_active_additive_zero_duration_and_reverse_dt)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_four_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, -0.0625f, false, -1.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f / 32.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f / 32.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 5.0f / 32.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 25.0f / 32.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 2677.0f / 256.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 75.0f / 16.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_four_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, -0.0625f, false, 0.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[0].time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[0].transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[0].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[0].transition_time));
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 11.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 5.0f, 2e-5f);
    ASSERT_TRUE(isfinite(st.local_positions[0].e[0]));
    ASSERT_TRUE(isfinite(st.local_scales[0].e[0]));
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_time));
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_additive_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_five_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);

    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 103.0f / 8.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 6.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 4.0f, 12.5f, 0, 0, 12.5f, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 4.0f, 20, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[5], 0u, 4.0f, 27.5f, 0, 0, 27.5f, 0, 0);
    anim_clip_add_event(&g_clips[3], 0.4f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.4f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.4f, "additive_fifth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 1.0f, true, 1.0f));

    anim_blend_evaluate(&st, 0.25f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.5f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 1.0f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 0u);
    ASSERT_EQ(g_two_active_event_count, 3u);
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_additive_loop_wrap_and_full_cycle_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 1.0f, 12.5f, 0, 0, 12.5f, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 1.0f, 20, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[5], 0u, 1.0f, 27.5f, 0, 0, 27.5f, 0, 0);
    anim_clip_add_event(&g_clips[5], 1.0f, "additive_fifth_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 1.0f, true, 4.0f));

    anim_blend_evaluate(&st, 1.0f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.0f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_fifth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fifth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_additive_weight_layer_blend_and_multilayer)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_five_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, true, 2.0f));
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.5f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 32643.0f / 3553.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 13729.0f / 3553.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    for (u32 b = 0u; b < 2u; ++b) {
        ASSERT_FLOAT_EQ(st.local_positions[b].e[0], 6.0f, 2e-5f);
        ASSERT_FLOAT_EQ(st.local_scales[b].e[0], 2.0f, 2e-5f);
    }
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 1.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.70710678f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 0.70710678f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_additive_zero_duration_and_reverse_dt)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_five_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, -0.0625f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, -0.03125f, false, -1.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 25.0f / 3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 25.0f / 3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 113.0f / 3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 565.0f / 3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 2825.0f / 3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 43968.0f / 3553.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 20352.0f / 3553.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_five_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, -0.0625f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, -0.03125f, false, 0.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[0].time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[0].transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[0].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[0].transition_time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[1].transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_tail[1].transition_time));
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.0625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.03125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 103.0f / 8.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 6.0f, 2e-5f);
    ASSERT_TRUE(isfinite(st.local_positions[0].e[0]));
    ASSERT_TRUE(isfinite(st.local_scales[0].e[0]));
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_time));
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));
    anim_blend_state_destroy(&st);
}

typedef struct {
    bool setup_ok;
    f32 position;
    f32 scale;
    f32 sixth_time;
    u32 active_count;
    u32 event_count;
    char events[4][32];
} SixActiveMissingResult;

static void eval_six_active_additive_missing(u32 missing,
                                              SixActiveMissingResult *result) {
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_six_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.005f, "additive_sixth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, missing == 1u ? 99u : 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    result->setup_ok = anim_layer_set_additive_weight(&st, 1u, 0.25f);
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 2u ? 99u : 2u, 0.5f, true, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 3u ? 99u : 3u, 0.125f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 4u ? 99u : 4u, 0.0625f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 5u ? 99u : 5u, 0.03125f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 6u ? 99u : 6u, 0.015625f, false, 1.0f) && result->setup_ok;
    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    result->position = st.local_positions[0].e[0];
    result->scale = st.local_scales[0].e[0];
    result->sixth_time = st.layers[1].queued_tail_count > 3u
        ? st.layers[1].queued_tail[3].time : -1.0f;
    result->active_count = anim_layer_queue_active_count(&st, 1u);
    result->event_count = g_two_active_event_count;
    memcpy(result->events, g_two_active_events, sizeof(result->events));
    anim_blend_state_destroy(&st);
}

TEST(animation_six_active_additive_missing_clips_use_neutral_seed)
{
    static const struct {
        u32 missing;
        f32 position;
        f32 scale;
        u32 event_count;
        const char *events[4];
    } cases[6] = {
        {6u, 24798171.0f / 3405236.0f, 2341115.0f / 851309.0f, 3u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid", NULL}},
        {5u, 179363359.0f / 13620944.0f, 611135.0f / 100154.0f, 3u,
         {"additive_third_mid", "additive_fourth_mid", "additive_sixth_mid", NULL}},
        {4u, 96068157.0f / 6810472.0f, 332744.0f / 50077.0f, 3u,
         {"additive_third_mid", "additive_fifth_mid", "additive_sixth_mid", NULL}},
        {3u, 194009809.0f / 13620944.0f, 673665.0f / 100154.0f, 3u,
         {"additive_fourth_mid", "additive_fifth_mid", "additive_sixth_mid", NULL}},
        {2u, 97138267.0f / 6810472.0f, 5736765.0f / 851309.0f, 4u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid",
          "additive_sixth_mid"}},
        {1u, 97149567.0f / 6810472.0f, 11476355.0f / 1702618.0f, 4u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid",
          "additive_sixth_mid"}},
    };
    SixActiveMissingResult results[6];
    for (u32 i = 0; i < 6u; ++i) {
        eval_six_active_additive_missing(cases[i].missing, &results[i]);
    }
    for (u32 i = 0; i < 6u; ++i) {
        ASSERT_TRUE(results[i].setup_ok);
        ASSERT_FLOAT_EQ(results[i].position, cases[i].position, 2e-5f);
        ASSERT_FLOAT_EQ(results[i].scale, cases[i].scale, 2e-5f);
        ASSERT_FLOAT_EQ(results[i].sixth_time, 0.0078125f, 1e-6f);
        ASSERT_EQ(results[i].active_count, 6u);
        ASSERT_EQ(results[i].event_count, cases[i].event_count);
        for (u32 e = 0; e < cases[i].event_count; ++e) {
            ASSERT_STR_EQ(results[i].events[e], cases[i].events[e]);
        }
    }
}

TEST(animation_six_active_additive_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_six_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.005f, "additive_sixth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, false, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);

    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 4u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_STR_EQ(g_two_active_events[3], "additive_sixth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 59.0f / 4.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 7.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 4u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 4.0f, 12.5f, 0, 0, 12.5f, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 4.0f, 20, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[5], 0u, 4.0f, 27.5f, 0, 0, 27.5f, 0, 0);
    init_translation_clip(&g_clips[6], 0u, 4.0f, 35, 0, 0, 35, 0, 0);
    anim_clip_add_event(&g_clips[3], 0.4f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.4f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.4f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.4f, "additive_sixth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 1.0f, true, 1.0f));

    anim_blend_evaluate(&st, 0.25f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    for (u32 i = 0; i < 4u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].time, 0.25f, 1e-6f);
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.25f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    for (u32 i = 0; i < 4u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].time, 0.5f, 1e-6f);
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.5f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 4u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_STR_EQ(g_two_active_events[3], "additive_sixth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    for (u32 i = 0; i < 4u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].time, 0.75f, 1e-6f);
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.75f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 1.0f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 0u);
    ASSERT_EQ(g_two_active_event_count, 4u);
    anim_blend_state_destroy(&st);
}

TEST(animation_six_active_additive_loop_wrap_and_full_cycle_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 1.0f, 12.5f, 0, 0, 12.5f, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 1.0f, 20, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[5], 0u, 1.0f, 27.5f, 0, 0, 27.5f, 0, 0);
    init_translation_clip(&g_clips[6], 0u, 1.0f, 35, 0, 0, 35, 0, 0);
    anim_clip_add_event(&g_clips[6], 1.0f, "additive_sixth_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 1.0f, true, 4.0f));

    anim_blend_evaluate(&st, 1.0f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_sixth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "additive_sixth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "additive_sixth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_state_destroy(&st);
}

TEST(animation_six_active_additive_weight_layer_blend_and_multilayer)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_six_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, true, 2.0f));
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.5f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 138018049.0f / 13620944.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 14881591.0f / 3405236.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    for (u32 b = 0u; b < 2u; ++b) {
        ASSERT_FLOAT_EQ(st.local_positions[b].e[0], 6.0f, 2e-5f);
        ASSERT_FLOAT_EQ(st.local_scales[b].e[0], 2.0f, 2e-5f);
    }
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 1.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.70710678f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 0.70710678f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_state_destroy(&st);
}

TEST(animation_six_active_additive_zero_duration_and_reverse_dt)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_six_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, -0.0625f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, -0.03125f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, -0.015625f, false, -1.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 2825.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight,
                    2825.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight,
                    12025.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight,
                    54353.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight,
                    271765.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight,
                    1358825.0f / 1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 97155217.0f / 6810472.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 11476355.0f / 1702618.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_six_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, -0.0625f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, -0.03125f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, -0.015625f, false, 0.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_time));
    for (u32 i = 0; i < 3u; ++i) {
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].time));
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].transition_priority));
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].transition_weight));
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].transition_time));
    }
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.015625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 59.0f / 4.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 7.0f, 2e-5f);
    ASSERT_TRUE(isfinite(st.local_positions[0].e[0]));
    ASSERT_TRUE(isfinite(st.local_scales[0].e[0]));
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_time));
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));
    anim_blend_state_destroy(&st);
}

typedef struct {
    bool setup_ok;
    f32 position;
    f32 scale;
    f32 seventh_time;
    u32 active_count;
    u32 event_count;
    char events[5][32];
} SevenActiveMissingResult;

static void eval_seven_active_additive_missing(u32 missing,
                                                SevenActiveMissingResult *result) {
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_seven_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.005f, "additive_sixth_mid");
    anim_clip_add_event(&g_clips[7], 0.002f, "additive_seventh_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, missing == 1u ? 99u : 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    result->setup_ok = anim_layer_set_additive_weight(&st, 1u, 0.25f);
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 2u ? 99u : 2u, 0.5f, true, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 3u ? 99u : 3u, 0.125f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 4u ? 99u : 4u, 0.0625f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 5u ? 99u : 5u, 0.03125f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 6u ? 99u : 6u, 0.015625f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 7u ? 99u : 7u, 0.0078125f, false, 1.0f) && result->setup_ok;
    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    result->position = st.local_positions[0].e[0];
    result->scale = st.local_scales[0].e[0];
    result->seventh_time = st.layers[1].queued_tail_count > 4u
        ? st.layers[1].queued_tail[4].time : -1.0f;
    result->active_count = anim_layer_queue_active_count(&st, 1u);
    result->event_count = g_two_active_event_count;
    memcpy(result->events, g_two_active_events, sizeof(result->events));
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_additive_missing_clips_use_neutral_seed)
{
    static const struct {
        u32 missing;
        f32 position;
        f32 scale;
        u32 event_count;
        const char *events[5];
    } cases[7] = {
        {7u, 20689917659.0f / 2701445404.0f, 1993325381.0f / 675361351.0f, 4u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid",
          "additive_sixth_mid", NULL}},
        {6u, 79681035593.0f / 5402890808.0f, 4690593006.0f / 675361351.0f, 4u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid",
          "additive_seventh_mid", NULL}},
        {5u, 21511646797.0f / 1350722702.0f, 5143733967.0f / 675361351.0f, 4u,
         {"additive_third_mid", "additive_fourth_mid", "additive_sixth_mid",
          "additive_seventh_mid", NULL}},
        {4u, 87042427943.0f / 5402890808.0f, 5215724756.0f / 675361351.0f, 4u,
         {"additive_third_mid", "additive_fifth_mid", "additive_sixth_mid",
          "additive_seventh_mid", NULL}},
        {3u, 43602673409.0f / 2701445404.0f, 5227803481.0f / 675361351.0f, 4u,
         {"additive_fourth_mid", "additive_fifth_mid", "additive_sixth_mid",
          "additive_seventh_mid", NULL}},
        {2u, 87230123763.0f / 5402890808.0f, 5229774766.0f / 675361351.0f, 5u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid",
          "additive_sixth_mid", "additive_seventh_mid"}},
        {1u, 87232297883.0f / 5402890808.0f, 5230046531.0f / 675361351.0f, 5u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid",
          "additive_sixth_mid", "additive_seventh_mid"}},
    };
    SevenActiveMissingResult results[7];
    for (u32 i = 0; i < 7u; ++i) {
        eval_seven_active_additive_missing(cases[i].missing, &results[i]);
    }
    for (u32 i = 0; i < 7u; ++i) {
        ASSERT_TRUE(results[i].setup_ok);
        ASSERT_FLOAT_EQ(results[i].position, cases[i].position, 2e-5f);
        ASSERT_FLOAT_EQ(results[i].scale, cases[i].scale, 2e-5f);
        ASSERT_FLOAT_EQ(results[i].seventh_time, 0.00390625f, 1e-6f);
        ASSERT_EQ(results[i].active_count, 7u);
        ASSERT_EQ(results[i].event_count, cases[i].event_count);
        for (u32 e = 0; e < cases[i].event_count; ++e) {
            ASSERT_STR_EQ(results[i].events[e], cases[i].events[e]);
        }
    }
}

typedef struct {
    bool setup_ok;
    f32 position;
    f32 scale;
    f32 eighth_time;
    u32 active_count;
    u32 event_count;
    char events[6][32];
} EightActiveMissingResult;

static void eval_eight_active_additive_missing(u32 missing,
                                                EightActiveMissingResult *result) {
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_eight_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.005f, "additive_sixth_mid");
    anim_clip_add_event(&g_clips[7], 0.002f, "additive_seventh_mid");
    anim_clip_add_event(&g_clips[8], 0.001f, "additive_eighth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, missing == 1u ? 99u : 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    result->setup_ok = anim_layer_set_additive_weight(&st, 1u, 0.25f);
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 2u ? 99u : 2u, 0.5f, true, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 3u ? 99u : 3u, 0.125f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 4u ? 99u : 4u, 0.0625f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 5u ? 99u : 5u, 0.03125f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 6u ? 99u : 6u, 0.015625f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 7u ? 99u : 7u, 0.0078125f, false, 1.0f) && result->setup_ok;
    result->setup_ok = anim_layer_queue_transition(
        &st, 1u, missing == 8u ? 99u : 8u, 0.00390625f, false, 1.0f) && result->setup_ok;
    anim_blend_evaluate(&st, 0.5f, g_clips, 9u);
    result->position = st.local_positions[0].e[0];
    result->scale = st.local_scales[0].e[0];
    result->eighth_time = st.layers[1].queued_tail_count > 5u
        ? st.layers[1].queued_tail[5].time : -1.0f;
    result->active_count = anim_layer_queue_active_count(&st, 1u);
    result->event_count = g_two_active_event_count;
    memcpy(result->events, g_two_active_events, sizeof(result->events));
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_additive_missing_clips_use_neutral_seed)
{
    static const struct {
        u32 missing;
        f32 position;
        f32 scale;
        u32 event_count;
        const char *events[6];
    } cases[8] = {
        {8u, 70015801347759.0f / 8713082269024.0f,
         3433677545581.0f / 1089135283628.0f, 5u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid",
          "additive_sixth_mid", "additive_seventh_mid", NULL}},
        {7u, 71118649910617.0f / 4356541134512.0f,
         605748646669.0f / 77795377402.0f, 5u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid",
          "additive_sixth_mid", "additive_eighth_mid", NULL}},
        {6u, 154593267029949.0f / 8713082269024.0f,
         9350619589191.0f / 1089135283628.0f, 5u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid",
          "additive_seventh_mid", "additive_eighth_mid", NULL}},
        {5u, 39151534043471.0f / 2178270567256.0f,
         339065926152.0f / 38897688701.0f, 5u,
         {"additive_third_mid", "additive_fourth_mid", "additive_sixth_mid",
          "additive_seventh_mid", "additive_eighth_mid", NULL}},
        {4u, 22422470591037.0f / 1244726038432.0f,
         9519220236881.0f / 1089135283628.0f, 5u,
         {"additive_third_mid", "additive_fifth_mid", "additive_sixth_mid",
          "additive_seventh_mid", "additive_eighth_mid", NULL}},
        {3u, 11215621143331.0f / 622363019216.0f,
         680269327319.0f / 77795377402.0f, 5u,
         {"additive_fourth_mid", "additive_fifth_mid", "additive_sixth_mid",
          "additive_seventh_mid", "additive_eighth_mid", NULL}},
        {2u, 157028360241799.0f / 8713082269024.0f,
         9524539405651.0f / 1089135283628.0f, 6u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid",
          "additive_sixth_mid", "additive_seventh_mid", "additive_eighth_mid"}},
        {1u, 157029223367439.0f / 8713082269024.0f,
         2381161824089.0f / 272283820907.0f, 6u,
         {"additive_third_mid", "additive_fourth_mid", "additive_fifth_mid",
          "additive_sixth_mid", "additive_seventh_mid", "additive_eighth_mid"}},
    };
    EightActiveMissingResult results[8];
    for (u32 i = 0; i < 8u; ++i) {
        eval_eight_active_additive_missing(cases[i].missing, &results[i]);
    }
    for (u32 i = 0; i < 8u; ++i) {
        ASSERT_TRUE(results[i].setup_ok);
        ASSERT_FLOAT_EQ(results[i].position, cases[i].position, 2e-5f);
        ASSERT_FLOAT_EQ(results[i].scale, cases[i].scale, 2e-5f);
        ASSERT_FLOAT_EQ(results[i].eighth_time, 0.001953125f, 1e-6f);
        ASSERT_EQ(results[i].active_count, 8u);
        ASSERT_EQ(results[i].event_count, cases[i].event_count);
        for (u32 e = 0; e < cases[i].event_count; ++e) {
            ASSERT_STR_EQ(results[i].events[e], cases[i].events[e]);
        }
    }
}

TEST(animation_seven_active_additive_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_seven_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.005f, "additive_sixth_mid");
    anim_clip_add_event(&g_clips[7], 0.002f, "additive_seventh_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 0.0078125f, false, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);

    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.5f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 5u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_STR_EQ(g_two_active_events[3], "additive_sixth_mid");
    ASSERT_STR_EQ(g_two_active_events[4], "additive_seventh_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 133.0f / 8.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 8.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 5u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 4.0f, 12.5f, 0, 0, 12.5f, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 4.0f, 20, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[5], 0u, 4.0f, 27.5f, 0, 0, 27.5f, 0, 0);
    init_translation_clip(&g_clips[6], 0u, 4.0f, 35, 0, 0, 35, 0, 0);
    init_translation_clip(&g_clips[7], 0u, 4.0f, 42.5f, 0, 0, 42.5f, 0, 0);
    anim_clip_add_event(&g_clips[3], 0.4f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.4f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.4f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.4f, "additive_sixth_mid");
    anim_clip_add_event(&g_clips[7], 0.4f, "additive_seventh_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 1.0f, true, 1.0f));

    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].time, 0.25f, 1e-6f);
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.25f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].time, 0.5f, 1e-6f);
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.5f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 5u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_STR_EQ(g_two_active_events[3], "additive_sixth_mid");
    ASSERT_STR_EQ(g_two_active_events[4], "additive_seventh_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].time, 0.75f, 1e-6f);
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.75f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 1.0f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 0u);
    ASSERT_EQ(g_two_active_event_count, 5u);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_additive_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_eight_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.02f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.01f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.005f, "additive_sixth_mid");
    anim_clip_add_event(&g_clips[7], 0.002f, "additive_seventh_mid");
    anim_clip_add_event(&g_clips[8], 0.001f, "additive_eighth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 0.0078125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 8u, 0.00390625f, false, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);

    anim_blend_evaluate(&st, 0.5f, g_clips, 9u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.001953125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    for (u32 i = 0; i < 6u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.5f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 6u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_STR_EQ(g_two_active_events[3], "additive_sixth_mid");
    ASSERT_STR_EQ(g_two_active_events[4], "additive_seventh_mid");
    ASSERT_STR_EQ(g_two_active_events[5], "additive_eighth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_EQ(st.layers[1].queued_tail[i].clip_index, 4u + i);
    }
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    for (u32 i = 0; i < 4u; ++i) {
        ASSERT_EQ(st.layers[1].queued_tail[i].clip_index, 5u + i);
    }
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    for (u32 i = 0; i < 3u; ++i) {
        ASSERT_EQ(st.layers[1].queued_tail[i].clip_index, 6u + i);
    }
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 8u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 8u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 8u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.001953125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.001953125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 37.0f / 2.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 9.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 6u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    static const f32 positions[9] = {6, 2, 6, 12.5f, 20, 27.5f, 35, 42.5f, 50};
    for (u32 i = 0; i < 9u; ++i) {
        init_translation_clip(&g_clips[i], 0u, 4.0f,
                              positions[i], 0, 0, positions[i], 0, 0);
    }
    anim_clip_add_event(&g_clips[3], 0.4f, "additive_third_mid");
    anim_clip_add_event(&g_clips[4], 0.4f, "additive_fourth_mid");
    anim_clip_add_event(&g_clips[5], 0.4f, "additive_fifth_mid");
    anim_clip_add_event(&g_clips[6], 0.4f, "additive_sixth_mid");
    anim_clip_add_event(&g_clips[7], 0.4f, "additive_seventh_mid");
    anim_clip_add_event(&g_clips[8], 0.4f, "additive_eighth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    for (u32 i = 2u; i < 9u; ++i) {
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true, 1.0f));
    }

    anim_blend_evaluate(&st, 0.25f, g_clips, 9u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.25f, 1e-6f);
    for (u32 i = 0; i < 6u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].time, 0.25f, 1e-6f);
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.25f, 1e-6f);
    }
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 9u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    for (u32 i = 0; i < 6u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].time, 0.5f, 1e-6f);
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.5f, 1e-6f);
    }
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 6u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_STR_EQ(g_two_active_events[1], "additive_fourth_mid");
    ASSERT_STR_EQ(g_two_active_events[2], "additive_fifth_mid");
    ASSERT_STR_EQ(g_two_active_events[3], "additive_sixth_mid");
    ASSERT_STR_EQ(g_two_active_events[4], "additive_seventh_mid");
    ASSERT_STR_EQ(g_two_active_events[5], "additive_eighth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 9u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.75f, 1e-6f);
    for (u32 i = 0; i < 6u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].time, 0.75f, 1e-6f);
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.75f, 1e-6f);
    }
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_EQ(st.layers[1].queued_tail[i].clip_index, 4u + i);
    }
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 8u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 8u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 1.0f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 0u);
    ASSERT_EQ(g_two_active_event_count, 6u);
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_additive_loop_wrap_and_full_cycle_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 1.0f, 12.5f, 0, 0, 12.5f, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 1.0f, 20, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[5], 0u, 1.0f, 27.5f, 0, 0, 27.5f, 0, 0);
    init_translation_clip(&g_clips[6], 0u, 1.0f, 35, 0, 0, 35, 0, 0);
    init_translation_clip(&g_clips[7], 0u, 1.0f, 42.5f, 0, 0, 42.5f, 0, 0);
    anim_clip_add_event(&g_clips[7], 1.0f, "additive_seventh_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 1.0f, true, 4.0f));

    anim_blend_evaluate(&st, 1.0f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.0f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_seventh_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "additive_seventh_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "additive_seventh_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_additive_loop_wrap_and_full_cycle_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    static const f32 positions[9] = {6, 2, 6, 12.5f, 20, 27.5f, 35, 42.5f, 50};
    for (u32 i = 0; i < 9u; ++i) {
        init_translation_clip(&g_clips[i], 0u, 1.0f,
                              positions[i], 0, 0, positions[i], 0, 0);
    }
    anim_clip_add_event(&g_clips[8], 1.0f, "additive_eighth_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    for (u32 i = 2u; i < 9u; ++i) {
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true, 4.0f));
    }

    anim_blend_evaluate(&st, 1.0f, g_clips, 9u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.0f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_eighth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 9u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "additive_eighth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 9u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "additive_eighth_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_additive_weight_layer_blend_and_multilayer)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_seven_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, true, 2.0f));
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.5f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 0.0078125f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0],
                    119650729791.0f / 10805781616.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0],
                    6580769233.0f / 1350722702.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);

    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    for (u32 b = 0u; b < 2u; ++b) {
        ASSERT_FLOAT_EQ(st.local_positions[b].e[0], 6.0f, 2e-5f);
        ASSERT_FLOAT_EQ(st.local_scales[b].e[0], 2.0f, 2e-5f);
    }
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 1.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.70710678f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 0.70710678f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_additive_weight_layer_blend_and_multilayer)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_eight_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, true, 2.0f));
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.5f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 0.0078125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 8u, 0.00390625f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 9u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.001953125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0],
                    209308148544403.0f / 17426164538048.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0],
                    2925729465903.0f / 544567641814.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);

    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    for (u32 b = 0u; b < 2u; ++b) {
        ASSERT_FLOAT_EQ(st.local_positions[b].e[0], 6.0f, 2e-5f);
        ASSERT_FLOAT_EQ(st.local_scales[b].e[0], 2.0f, 2e-5f);
    }
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 1.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.70710678f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 0.70710678f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_additive_zero_duration_and_reverse_dt)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_seven_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, -0.0625f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, -0.03125f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, -0.015625f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, -0.0078125f, false, -1.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.5f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight,
                    271765.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight,
                    271765.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight,
                    1121525.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight,
                    4773925.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight,
                    21578141.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight,
                    107890705.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight,
                    539453525.0f / 675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0],
                    87233384943.0f / 5402890808.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0],
                    5230046531.0f / 675361351.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_seven_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, -0.0625f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, -0.03125f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, -0.015625f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, -0.0078125f, false, 0.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_time));
    for (u32 i = 0; i < 4u; ++i) {
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].time));
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].transition_priority));
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].transition_weight));
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].transition_time));
    }
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.0078125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 133.0f / 8.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 8.0f, 2e-5f);
    ASSERT_TRUE(isfinite(st.local_positions[0].e[0]));
    ASSERT_TRUE(isfinite(st.local_scales[0].e[0]));
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_time));
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_additive_zero_duration_and_reverse_dt)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_eight_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, -0.0625f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, -0.03125f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, -0.015625f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, -0.0078125f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 8u, -0.00390625f, false, -1.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 9u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.001953125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    for (u32 i = 0; i < 6u; ++i) {
        ASSERT_FLOAT_EQ(st.layers[1].queued_tail[i].transition_priority,
                        0.5f, 1e-6f);
    }
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0],
                    157029654930259.0f / 8713082269024.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0],
                    2381161824089.0f / 272283820907.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_eight_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, -0.0625f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, -0.03125f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, -0.015625f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, -0.0078125f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 8u, -0.00390625f, false, 0.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[4].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.001953125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_time));
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].time));
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].transition_priority));
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].transition_weight));
        ASSERT_TRUE(isfinite(st.layers[1].queued_tail[i].transition_time));
    }
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 8u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.00390625f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 8u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.001953125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.00390625f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 9u);
    ASSERT_EQ(st.layers[1].clip_index, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.001953125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 37.0f / 2.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 9.0f, 2e-5f);
    ASSERT_TRUE(isfinite(st.local_positions[0].e[0]));
    ASSERT_TRUE(isfinite(st.local_scales[0].e[0]));
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_time));
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_additive_missing_clips_use_neutral_seed)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    f32 times[2] = {0.0f, 1.0f};
    f32 base_scale[2][4] = {{2, 2, 2, 0}, {2, 2, 2, 0}};
    f32 unit_scale[2][4] = {{1, 1, 1, 0}, {1, 1, 1, 0}};
    f32 new_scale[2][4] = {{2, 2, 2, 0}, {2, 2, 2, 0}};
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)base_scale);
    anim_clip_add_channel(&g_clips[1], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)unit_scale);
    anim_clip_add_channel(&g_clips[2], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)new_scale);
    anim_clip_add_event(&g_clips[1], 0.2f, "additive_missing_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 99u, 0.5f, true, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.25f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_missing_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_clip_add_event(&g_clips[2], 0.2f, "additive_missing_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 99u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.75f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.25f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_missing_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_additive_weights_time_trs_events_and_promote)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_two_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[2], 0.2f, "additive_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.5f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.09706628f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.99527794f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.5f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.18736555f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.98229026f, 2e-4f);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.5f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.18736555f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.98229026f, 2e-4f);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_additive_missing_clips_use_neutral_seed)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_three_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 99u, 0.125f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 44.0f / 7.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 15.0f / 7.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_three_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 99u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 465.0f / 56.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 24.0f / 7.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_three_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 99u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 473.0f / 56.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 25.0f / 7.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_additive_weights_time_trs_events_and_promote)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_three_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f / 7.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f / 7.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 5.0f / 7.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 477.0f / 56.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 25.0f / 7.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.2768558238f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.9609114698f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_positions[1].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[1].e[0], 2.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[2], 0.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[1].e[3], 1.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_TRUE(st.layers[1].queued_transition_active);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.125f, 0.0f);
    ASSERT_FALSE(st.layers[1].looping);
    ASSERT_FALSE(st.layers[1].queued_transition_active);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 73.0f / 8.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 4.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.31622777f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.94868330f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_additive_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_three_active_additive_trs_clips();
    anim_clip_add_event(&g_clips[3], 0.05f, "additive_third_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);

    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.0f, 2e-5f);

    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 73.0f / 8.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 4.0f, 2e-5f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 4.0f, 12.5f, 0, 0, 12.5f, 0, 0);
    anim_clip_add_event(&g_clips[3], 0.4f, "additive_third_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 1.0f));

    anim_blend_evaluate(&st, 0.25f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_mid");
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 1.0f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 0u);
    ASSERT_EQ(g_two_active_event_count, 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_additive_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_two_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);

    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.0f, 2e-5f);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.5f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3.0f, 2e-5f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    anim_clip_add_event(&g_clips[2], 0.2f, "additive_prefade_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 1.0f));

    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_prefade_mid");
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 1.0f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend_time, 0.25f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 0u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_additive_loop_wrap_and_full_cycle_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 1.0f, 12.5f, 0, 0, 12.5f, 0, 0);
    anim_clip_add_event(&g_clips[3], 1.0f, "additive_third_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 4.0f));

    anim_blend_evaluate(&st, 1.0f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_third_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "additive_third_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "additive_third_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_additive_loop_wrap_and_full_cycle_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    anim_clip_add_event(&g_clips[2], 1.0f, "additive_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, 1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 4.0f));

    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "additive_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "additive_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "additive_loop_end");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_additive_weight_layer_blend_and_multilayer)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_three_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, true, 2.0f));
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.5f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 813.0f / 112.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 39.0f / 14.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    for (u32 b = 0u; b < 2u; ++b) {
        ASSERT_FLOAT_EQ(st.local_positions[b].e[0], 6.0f, 2e-5f);
        ASSERT_FLOAT_EQ(st.local_scales[b].e[0], 2.0f, 2e-5f);
        ASSERT_FLOAT_EQ(st.local_rotations[b].e[2], 0.0f, 2e-5f);
        ASSERT_FLOAT_EQ(st.local_rotations[b].e[3], 1.0f, 2e-5f);
    }
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_additive_weight_layer_blend_and_multilayer)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_two_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_in(&st, 1u, 1u, 1.0f, true, 2.0f));
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.5f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.5f, true, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.5f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.25f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    ASSERT_TRUE(anim_layer_set_multilayer_disabled(&st, 0u, true));
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 1.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_additive_zero_duration_and_reverse_dt)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_three_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, -1.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 477.0f / 56.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 25.0f / 7.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_three_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, -0.125f, false, 0.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_time));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_time));
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));

    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 73.0f / 8.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 4.0f, 2e-5f);
    ASSERT_TRUE(isfinite(st.local_positions[0].e[0]));
    ASSERT_TRUE(isfinite(st.local_scales[0].e[0]));
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_additive_zero_duration_and_reverse_dt)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_two_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, -1.0f));
    st.layers[1].layer_blend_time = 1e30f;

    anim_blend_evaluate(&st, -0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 2.5f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_two_active_additive_trs_clips();
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    anim_layer_play(&st, 1u, 1u, -1.0f, true);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_additive_weight(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, -0.5f, true, 0.0f));
    st.layers[1].layer_blend_time = 1e30f;
    anim_blend_evaluate(&st, -0.5f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, -0.5f, 0.0f);
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.layers[1].transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_weight));
    ASSERT_TRUE(isfinite(st.layers[1].time));
    ASSERT_TRUE(isfinite(st.layers[1].queued_time));
    ASSERT_TRUE(isfinite(st.layers[1].weight));
    ASSERT_TRUE(isfinite(st.layers[1].additive_weight));
    ASSERT_TRUE(isfinite(st.layers[1].layer_blend));
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.5f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.5f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_transition_weights_and_independent_time)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 8, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, -1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, false, -1.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.1f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.4f, 1e-6f);

    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);

    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 0.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_transition_events_and_old_end)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 8, 0, 0, 8, 0, 0);
    anim_clip_add_event(&g_clips[0], 1.0f, "old_end");
    anim_clip_add_event(&g_clips[1], 0.5f, "new_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 4.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[0], "old_end");
    ASSERT_STR_EQ(g_two_active_events[1], "new_mid");
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.4f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_transition_zero_duration_and_reverse_dt)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 8, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 0.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 0.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_TRUE(isfinite(st.layers[1].queued_transition_priority));
    ASSERT_TRUE(isfinite(st.local_positions[0].e[0]));
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.1f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 0u, 1.0f, false, 1.0f));
    st.layers[0].time = 0.5f;
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 1u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, -0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.4f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);

    anim_layer_set_weight(&st, 0u, 0.0f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].weight, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].weight, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_transition_time_varying_trs_and_wrap_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 12, 0, 0);
    f32 times[2] = {0.0f, 1.0f};
    f32 rotations[2][4] = {{0, 0, 0, 1}, {0, 0, 1, 0}};
    f32 scales[2][4] = {{1, 1, 1, 0}, {3, 3, 3, 0}};
    anim_clip_add_channel(&g_clips[1], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)rotations);
    anim_clip_add_channel(&g_clips[1], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)scales);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 1u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.0f, 1e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 1.5f, 1e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[1], 1.5f, 1e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[2], 1.5f, 1e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.38268343f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.92387953f, 2e-4f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_clip_add_event(&g_clips[1], 1.0f, "loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 0u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 1u, 1.0f, true, 4.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 2u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 2u);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_two_active_transition_prefadeout_no_revive)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 8, 0, 0, 8, 0, 0);
    anim_clip_add_event(&g_clips[1], 0.5f, "fade_new_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, true, 1.0f));

    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "fade_new_mid");
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_FALSE(st.layers[1].queued_transition_active);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 0u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_oom_and_fifo_reject)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    anim_queue_test_reset();
    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_TRUE(st.layers[1].queued_tail[0].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.0f, 0.0f);
    memcpy(&before, &st, sizeof(st));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
}

TEST(animation_four_active_oom_and_fifo_reject)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    AnimQueuedClip *old_tail = st.layers[1].queued_tail;
    u32 old_capacity = st.layers[1].queued_tail_capacity;
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.25f, true, 2.0f));
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    ASSERT_TRUE(st.layers[1].queued_tail[1].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_time, 2.0f, 0.0f);
    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    AnimQueuedClip before_tail[2];
    memcpy(before_tail, st.layers[1].queued_tail, sizeof(before_tail));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_tail, st.layers[1].queued_tail,
                       sizeof(before_tail)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    st.layers[1].queued_tail_capacity = st.layers[1].queued_tail_count;
    anim_queue_test_reset();
    memcpy(&before, &st, sizeof(st));
    AnimQueuedClip before_oom_tail;
    memcpy(&before_oom_tail, st.layers[1].queued_tail, sizeof(before_oom_tail));
    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(&before_oom_tail, st.layers[1].queued_tail,
                       sizeof(before_oom_tail)) == 0);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, false, 1.0f));
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_oom_and_fifo_reject)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, false, 1.0f));
    AnimQueuedClip *old_tail = st.layers[1].queued_tail;
    u32 old_capacity = st.layers[1].queued_tail_capacity;
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, true, 2.0f));
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 5u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    ASSERT_TRUE(st.layers[1].queued_tail[2].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_time, 2.0f, 0.0f);
    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    AnimQueuedClip before_tail[3];
    memcpy(before_tail, st.layers[1].queued_tail, sizeof(before_tail));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_tail, st.layers[1].queued_tail,
                       sizeof(before_tail)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, false, 1.0f));
    st.layers[1].queued_tail_capacity = st.layers[1].queued_tail_count;
    anim_queue_test_reset();
    memcpy(&before, &st, sizeof(st));
    AnimQueuedClip before_oom_tail[2];
    memcpy(before_oom_tail, st.layers[1].queued_tail, sizeof(before_oom_tail));
    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 4u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_oom_tail, st.layers[1].queued_tail,
                       sizeof(before_oom_tail)) == 0);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 1.0f, false, 1.0f));
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    anim_blend_state_destroy(&st);
}

TEST(animation_six_active_oom_and_fifo_reject)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false, 1.0f));
    }
    AnimQueuedClip *old_tail = st.layers[1].queued_tail;
    u32 old_capacity = st.layers[1].queued_tail_capacity;
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, true, 2.0f));
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 6u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    ASSERT_TRUE(st.layers[1].queued_tail[3].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_time, 2.0f, 0.0f);
    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    AnimQueuedClip before_tail[4];
    memcpy(before_tail, st.layers[1].queued_tail, sizeof(before_tail));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_tail, st.layers[1].queued_tail,
                       sizeof(before_tail)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 5u; ++i) {
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false, 1.0f));
    }
    st.layers[1].queued_tail_capacity = st.layers[1].queued_tail_count;
    anim_queue_test_reset();
    memcpy(&before, &st, sizeof(st));
    AnimQueuedClip before_oom_tail[3];
    memcpy(before_oom_tail, st.layers[1].queued_tail, sizeof(before_oom_tail));
    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 5u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_oom_tail, st.layers[1].queued_tail,
                       sizeof(before_oom_tail)) == 0);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 1.0f, false, 1.0f));
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_oom_and_fifo_reject)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 6u; ++i) {
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false, 1.0f));
    }
    u32 old_capacity = st.layers[1].queued_tail_capacity;
    ASSERT_EQ(old_capacity, 4u);
    AnimQueuedClip before_growth[4];
    memcpy(before_growth, st.layers[1].queued_tail, sizeof(before_growth));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, true, 2.0f));
    ASSERT_EQ(st.layers[1].queued_tail_capacity, 8u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    ASSERT_TRUE(memcmp(before_growth, st.layers[1].queued_tail,
                       sizeof(before_growth)) == 0);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    ASSERT_TRUE(st.layers[1].queued_tail[4].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_time, 2.0f, 0.0f);
    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    AnimQueuedClip before_tail[5];
    memcpy(before_tail, st.layers[1].queued_tail, sizeof(before_tail));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_tail, st.layers[1].queued_tail,
                       sizeof(before_tail)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 6u; ++i) {
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false, 1.0f));
    }
    st.layers[1].queued_tail_capacity = st.layers[1].queued_tail_count;
    anim_queue_test_reset();
    memcpy(&before, &st, sizeof(st));
    AnimQueuedClip before_oom_tail[4];
    memcpy(before_oom_tail, st.layers[1].queued_tail, sizeof(before_oom_tail));
    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 6u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_oom_tail, st.layers[1].queued_tail,
                       sizeof(before_oom_tail)) == 0);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 1.0f, false, 1.0f));
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, 8u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 7u; ++i) {
        ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, i, 1.0f, false));
    }
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    ASSERT_FALSE(st.layers[1].queued_tail[4].transition_active);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_oom_and_ninth_reject)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 7u; ++i) {
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false, 1.0f));
    }
    AnimQueuedClip *old_tail = st.layers[1].queued_tail;
    u32 old_capacity = st.layers[1].queued_tail_capacity;
    ASSERT_EQ(old_capacity, 8u);
    anim_queue_test_reset();
    anim_queue_test_fail_next_realloc();
    bool eighth_queued = anim_layer_queue_transition(&st, 1u, 7u, 0.0078125f,
                                                     true, 2.0f);
    anim_queue_test_reset();
    ASSERT_TRUE(eighth_queued);
    ASSERT_TRUE(st.layers[1].queued_tail == old_tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, old_capacity);
    ASSERT_EQ(st.layers[1].queued_tail_count, 6u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 8u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    ASSERT_TRUE(st.layers[1].queued_tail[5].transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_time, 2.0f, 0.0f);
    AnimBlendState before;
    memcpy(&before, &st, sizeof(st));
    AnimQueuedClip before_tail[6];
    memcpy(before_tail, st.layers[1].queued_tail, sizeof(before_tail));
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_tail, st.layers[1].queued_tail,
                       sizeof(before_tail)) == 0);
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_tail, st.layers[1].queued_tail,
                       sizeof(before_tail)) == 0);
    anim_blend_state_destroy(&st);

    for (u32 invalid = 0; invalid < 5u; ++invalid) {
        anim_blend_state_init(&st, 4u);
        for (u32 i = 0; i < 7u; ++i) {
            ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false, 1.0f));
        }
        st.layers[1].queued_tail[invalid].transition_active = false;
        memcpy(&before, &st, sizeof(st));
        AnimQueuedClip before_invalid_tail[5];
        memcpy(before_invalid_tail, st.layers[1].queued_tail,
               sizeof(before_invalid_tail));
        ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 7u, 1.0f, false, 1.0f));
        ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
        ASSERT_TRUE(memcmp(before_invalid_tail, st.layers[1].queued_tail,
                           sizeof(before_invalid_tail)) == 0);
        anim_blend_state_destroy(&st);
    }

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 7u; ++i) {
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false, 1.0f));
    }
    st.layers[1].queued_tail_capacity = st.layers[1].queued_tail_count;
    anim_queue_test_reset();
    memcpy(&before, &st, sizeof(st));
    AnimQueuedClip before_oom_tail[5];
    memcpy(before_oom_tail, st.layers[1].queued_tail, sizeof(before_oom_tail));
    anim_queue_test_fail_next_realloc();
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 7u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&before, &st, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(before_oom_tail, st.layers[1].queued_tail,
                       sizeof(before_oom_tail)) == 0);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 1.0f, false, 1.0f));
    ASSERT_EQ(st.layers[1].queued_tail_count, 6u);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, 10u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 8u; ++i) {
        ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, i, 1.0f, false));
    }
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 8u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 6u);
    ASSERT_FALSE(st.layers[1].queued_tail[5].transition_active);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_weights_times_and_two_step_removal)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 3u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.25f, true, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f/7.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f/7.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 5.0f/7.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 72.0f/7.0f, 1e-5f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 12.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 0.25f, 0.0f);
    ASSERT_TRUE(st.layers[1].queued_looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.25f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.375f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_four_active_weights_times_and_three_step_removal)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 4u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.25f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, true, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f/32.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 1.0f/32.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 5.0f/32.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 25.0f/32.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 14.75f, 1e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 16.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.125f, 0.0f);
    ASSERT_TRUE(st.layers[1].queued_tail[0].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.1875f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_weights_times_and_four_step_removal)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 5u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.25f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, true, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 25.0f/3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 25.0f/3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 113.0f/3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 565.0f/3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 2825.0f/3553.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 67196.0f/3553.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 20.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.125f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].speed, 0.0625f, 0.0f);
    ASSERT_TRUE(st.layers[1].queued_tail[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.09375f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_six_active_weights_times_and_five_step_removal)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 6u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.25f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, true, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 2825.0f/1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 2825.0f/1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 12025.0f/1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 54353.0f/1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 271765.0f/1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight, 1358825.0f/1702618.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 19547474.0f/851309.0f, 2e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 24.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.125f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].speed, 0.0625f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].speed, 0.03125f, 0.0f);
    ASSERT_TRUE(st.layers[1].queued_tail[2].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.03125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.03125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.046875f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_weights_times_and_six_step_removal)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 7u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.25f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, true, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 271765.0f/675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 271765.0f/675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 1121525.0f/675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 4773925.0f/675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 21578141.0f/675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight, 107890705.0f/675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight, 539453525.0f/675361351.0f, 2e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 18218740720.0f/675361351.0f, 3e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 28.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.125f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].speed, 0.0625f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].speed, 0.03125f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].speed, 0.015625f, 0.0f);
    ASSERT_TRUE(st.layers[1].queued_tail[3].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.015625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.015625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.015625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0234375f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_weights_times_and_seven_step_removal)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 8u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 0.25f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 0.125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 0.0078125f, true, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight,
                    107890705.0f/1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight,
                    107890705.0f/1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight,
                    438356945.0f/1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight,
                    1809019825.0f/1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight,
                    7700341025.0f/1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight,
                    34805541433.0f/1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight,
                    174027707165.0f/1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_weight,
                    870138535825.0f/1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0],
                    8435512012728.0f/272283820907.0f, 4e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 32.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].speed, 0.125f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].speed, 0.0625f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].speed, 0.03125f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].speed, 0.015625f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[4].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].speed, 0.0078125f, 0.0f);
    ASSERT_TRUE(st.layers[1].queued_tail[4].looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 2u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0078125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);

    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.01171875f, 1e-6f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 8u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
        f32 transition_time = i == 2u ? 0.5f : 2.0f;
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true,
                                                transition_time));
    }
    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_first_completes_before_third)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 3u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 4.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.4f, 1e-5f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_speed, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].queued_looping);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_time, 4.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.1f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 1.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.3125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_time_varying_trs_and_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 8, 0, 0, 12, 0, 0);
    f32 times[2] = {0.0f, 1.0f};
    f32 rotations[2][4] = {{0, 0, 0, 1}, {0, 0, 1, 0}};
    f32 scales[2][4] = {{1, 1, 1, 0}, {3, 3, 3, 0}};
    anim_clip_add_channel(&g_clips[2], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)rotations);
    anim_clip_add_channel(&g_clips[2], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)scales);
    anim_clip_add_event(&g_clips[2], 0.25f, "third_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 2u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 62.0f/7.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 12.0f/7.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.53827497f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.84276928f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "third_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 3u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 3u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[2], 1.0f, "third_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 0u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 1u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 2u, 1.0f, true, 4.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "third_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[0].time, 0.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 3u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 3u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[0].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 3u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 3u);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[0].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 3u);
    anim_blend_state_destroy(&st);
}

static void animation_active_loop_event_assertions(u32 active_count, f32 dt,
                                                   u32 expected_count,
                                                   f32 expected_time) {
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 3u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    u32 target = active_count - 1u;
    const char *name = target == 1u ? "second_loop_end" : "third_loop_end";
    anim_clip_add_event(&g_clips[target], 1.0f, name);
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < active_count; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, i, 1.0f, true, 4.0f));

    anim_blend_evaluate(&st, dt, g_clips, 3u);
    ASSERT_EQ(g_two_active_event_count, expected_count);
    for (u32 i = 0; i < expected_count; ++i)
        ASSERT_STR_EQ(g_two_active_events[i], name);
    f32 actual_time = target == 1u ? st.layers[0].queued_time
                                   : st.layers[0].queued_tail[0].time;
    ASSERT_FLOAT_EQ(actual_time, expected_time, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), active_count);
    anim_blend_state_destroy(&st);
}

TEST(animation_second_active_loop_forward_1_25)
{
    animation_active_loop_event_assertions(2u, 1.25f, 1u, 0.25f);
}

TEST(animation_second_active_loop_forward_two_cycles)
{
    animation_active_loop_event_assertions(2u, 2.0f, 2u, 0.0f);
}

TEST(animation_second_active_loop_reverse_two_cycles)
{
    animation_active_loop_event_assertions(2u, -2.0f, 2u, 0.0f);
}

TEST(animation_third_active_loop_forward_1_25)
{
    animation_active_loop_event_assertions(3u, 1.25f, 1u, 0.25f);
}

TEST(animation_third_active_loop_forward_two_cycles)
{
    animation_active_loop_event_assertions(3u, 2.0f, 2u, 0.0f);
}

TEST(animation_third_active_loop_reverse_two_cycles)
{
    animation_active_loop_event_assertions(3u, -2.0f, 2u, 0.0f);
}

TEST(animation_three_active_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 3u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 3u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[2], 0.4f, "third_fade_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 2.0f));
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "third_fade_mid");
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_missing_second_still_samples_third)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 12, 0, 0, 12, 0, 0);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 99u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 2u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 64.0f/7.0f, 1e-5f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 3u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 99u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_three_active_missing_third_uses_seeded_pose)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 8, 0, 0, 8, 0, 0);
    f32 times[2] = {0.0f, 4.0f};
    f32 base_rot[2][4] = {
        {0, 0, 0.70710678f, 0.70710678f},
        {0, 0, 0.70710678f, 0.70710678f},
    };
    f32 identity_rot[2][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}};
    f32 base_scale[2][4] = {{2, 2, 2, 0}, {2, 2, 2, 0}};
    f32 unit_scale[2][4] = {{1, 1, 1, 0}, {1, 1, 1, 0}};
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)base_rot);
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)base_scale);
    for (u32 i = 1u; i < 3u; ++i) {
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_ROTATION, 2u,
                              times, (const f32 *)identity_rot);
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_SCALE, 2u,
                              times, (const f32 *)unit_scale);
    }
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 99u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 22.0f/7.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 12.0f/7.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.53827497f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.84276928f, 2e-4f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 2u), 3u);
    anim_blend_state_destroy(&st);
}

TEST(animation_four_active_missing_second_or_third_still_samples_fourth)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 12, 0, 0, 12, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 4.0f, 16, 0, 0, 16, 0, 0);
    anim_clip_add_event(&g_clips[3], 0.25f, "fourth_missing_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 99u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 3u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 29.0f/2.0f, 1e-5f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "fourth_missing_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 4u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 4.0f, 16, 0, 0, 16, 0, 0);
    anim_clip_add_event(&g_clips[3], 0.25f, "fourth_missing_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 99u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 3u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 103.0f/8.0f, 1e-5f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "fourth_missing_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 4u);
    anim_blend_state_destroy(&st);
}

TEST(animation_four_active_missing_fourth_uses_seeded_pose)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 4.0f, 12, 0, 0, 12, 0, 0);
    f32 times[2] = {0.0f, 4.0f};
    f32 base_rot[2][4] = {
        {0, 0, 0.70710678f, 0.70710678f},
        {0, 0, 0.70710678f, 0.70710678f},
    };
    f32 identity_rot[2][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}};
    f32 base_scale[2][4] = {{2, 2, 2, 0}, {2, 2, 2, 0}};
    f32 unit_scale[2][4] = {{1, 1, 1, 0}, {1, 1, 1, 0}};
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)base_rot);
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)base_scale);
    for (u32 i = 1u; i < 4u; ++i) {
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_ROTATION, 2u,
                              times, (const f32 *)identity_rot);
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_SCALE, 2u,
                              times, (const f32 *)unit_scale);
    }
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 3u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 99u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 61.0f/16.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 57.0f/32.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.58234495f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.81294179f, 2e-4f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 2u), 4u);
    anim_blend_state_destroy(&st);
}

TEST(animation_four_active_first_two_complete_before_fourth)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 4u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, false, 4.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 12.4f, 1e-5f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.9f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 0.1f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_time, 4.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_four_active_time_varying_trs_and_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 12, 0, 0, 12, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 1.0f, 12, 0, 0, 16, 0, 0);
    f32 times[2] = {0.0f, 1.0f};
    f32 rotations[2][4] = {{0, 0, 0, 1}, {0, 0, 1, 0}};
    f32 scales[2][4] = {{1, 1, 1, 0}, {3, 3, 3, 0}};
    anim_clip_add_channel(&g_clips[3], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)rotations);
    anim_clip_add_channel(&g_clips[3], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)scales);
    anim_clip_add_event(&g_clips[3], 0.25f, "fourth_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 3u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 211.0f/16.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 57.0f/32.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.58234495f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.81294179f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "fourth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 4u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 4u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[3], 1.0f, "fourth_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 0u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 1u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 2u, 1.0f, true, 4.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 3u, 1.0f, true, 4.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 4u);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "fourth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[1].time, 0.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 4u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 4u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "fourth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[1].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 4u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 4u);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "fourth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[1].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 4u);
    anim_blend_state_destroy(&st);
}

TEST(animation_four_active_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 4u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 4u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[3], 0.4f, "fourth_fade_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 1.0f));
    anim_blend_evaluate(&st, 0.25f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "fourth_fade_mid");
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.75f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 4u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_missing_earlier_still_samples_fifth)
{
    const f32 expected[3] = {
        66996.0f/3553.0f,
        65840.0f/3553.0f,
        58156.0f/3553.0f,
    };
    for (u32 missing = 1u; missing <= 3u; ++missing) {
        AnimBlendState st;
        anim_blend_state_init(&st, 4u);
        for (u32 i = 0; i < 5u; ++i) {
            f32 x = 4.0f * (f32)(i + 1u);
            init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
        }
        anim_clip_add_event(&g_clips[4], 0.25f, "fifth_missing_mid");
        g_two_active_event_count = 0u;
        anim_set_event_callback(&st, two_active_event_cb, NULL);
        for (u32 i = 0; i < 5u; ++i) {
            u32 clip = i == missing ? 99u : i;
            ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, clip, 1.0f, false, 1.0f));
        }
        anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
        ASSERT_FLOAT_EQ(st.local_positions[0].e[0], expected[missing - 1u], 2e-5f);
        ASSERT_FLOAT_EQ(st.layers[0].queued_tail[2].time, 0.5f, 1e-6f);
        ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 5u);
        ASSERT_EQ(g_two_active_event_count, 1u);
        ASSERT_STR_EQ(g_two_active_events[0], "fifth_missing_mid");
        anim_blend_state_destroy(&st);
    }
}

TEST(animation_five_active_missing_fifth_uses_seeded_pose)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 4.0f, 12, 0, 0, 12, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 4.0f, 16, 0, 0, 16, 0, 0);
    f32 times[2] = {0.0f, 4.0f};
    f32 base_rot[2][4] = {
        {0, 0, 0.70710678f, 0.70710678f},
        {0, 0, 0.70710678f, 0.70710678f},
    };
    f32 identity_rot[2][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}};
    f32 base_scale[2][4] = {{2, 2, 2, 0}, {2, 2, 2, 0}};
    f32 unit_scale[2][4] = {{1, 1, 1, 0}, {1, 1, 1, 0}};
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)base_rot);
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)base_scale);
    for (u32 i = 1u; i < 5u; ++i) {
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_ROTATION, 2u,
                              times, (const f32 *)identity_rot);
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_SCALE, 2u,
                              times, (const f32 *)unit_scale);
    }
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 3u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 4u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 99u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 16346.0f/3553.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 6378.0f/3553.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.59113665f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.80657142f, 2e-4f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 2u), 5u);
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_first_four_complete_before_fifth)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 5u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 1.0f, false, 4.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 0.1f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 16.4f, 1e-5f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 0.1f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_time, 4.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_time_varying_trs_and_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 12, 0, 0, 12, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 1.0f, 16, 0, 0, 16, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 1.0f, 16, 0, 0, 20, 0, 0);
    f32 times[2] = {0.0f, 1.0f};
    f32 rotations[2][4] = {{0, 0, 0, 1}, {0, 0, 1, 0}};
    f32 scales[2][4] = {{1, 1, 1, 0}, {3, 3, 3, 0}};
    anim_clip_add_channel(&g_clips[4], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)rotations);
    anim_clip_add_channel(&g_clips[4], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)scales);
    anim_clip_add_event(&g_clips[4], 0.25f, "fifth_mid");
    anim_clip_add_event(&g_clips[4], 0.75f, "fifth_complete_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < 5u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, i, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[2].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 61546.0f/3553.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 6378.0f/3553.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.59113665f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.80657142f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "fifth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 5u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "fifth_complete_mid");
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 20.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[1], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[2], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 1.0f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.0f, 2e-4f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 4u);
    ASSERT_EQ(st.layers[0].queued_tail_count, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[1].time, 1.0f, 1e-6f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 5u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[4], 1.0f, "fifth_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < 5u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, i, 1.0f, true, 4.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 5u);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "fifth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[2].time, 0.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 5u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 5u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "fifth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[2].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 5u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 5u);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "fifth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[2].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 5u);
    anim_blend_state_destroy(&st);
}

TEST(animation_five_active_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 5u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 0u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 3u, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 4u, 0.0625f, true, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.03125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.0625f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 5u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[4], 0.4f, "fifth_fade_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    for (u32 i = 1u; i < 5u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true, 1.0f));
    anim_blend_evaluate(&st, 0.25f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.5f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "fifth_fade_mid");
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.75f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 1.0f, 0.0f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 5u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_six_active_missing_earlier_still_samples_sixth)
{
    const f32 expected[4] = {
        19536174.0f/851309.0f,
        19475324.0f/851309.0f,
        19112650.0f/851309.0f,
        16829824.0f/851309.0f,
    };
    for (u32 missing = 1u; missing <= 4u; ++missing) {
        AnimBlendState st;
        anim_blend_state_init(&st, 4u);
        for (u32 i = 0; i < 6u; ++i) {
            f32 x = 4.0f * (f32)(i + 1u);
            init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
        }
        anim_clip_add_event(&g_clips[5], 0.25f, "sixth_missing_mid");
        g_two_active_event_count = 0u;
        anim_set_event_callback(&st, two_active_event_cb, NULL);
        for (u32 i = 0; i < 6u; ++i) {
            u32 clip = i == missing ? 99u : i;
            ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, clip, 1.0f, false, 1.0f));
        }
        anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
        ASSERT_FLOAT_EQ(st.local_positions[0].e[0], expected[missing - 1u], 2e-5f);
        ASSERT_FLOAT_EQ(st.layers[0].queued_tail[3].time, 0.5f, 1e-6f);
        ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 6u);
        ASSERT_EQ(g_two_active_event_count, 1u);
        ASSERT_STR_EQ(g_two_active_events[0], "sixth_missing_mid");
        anim_blend_state_destroy(&st);
    }
}

TEST(animation_six_active_missing_sixth_uses_seeded_pose)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 4.0f, 12, 0, 0, 12, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 4.0f, 16, 0, 0, 16, 0, 0);
    init_translation_clip(&g_clips[5], 0u, 4.0f, 20, 0, 0, 20, 0, 0);
    f32 times[2] = {0.0f, 4.0f};
    f32 base_rot[2][4] = {
        {0, 0, 0.70710678f, 0.70710678f},
        {0, 0, 0.70710678f, 0.70710678f},
    };
    f32 identity_rot[2][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}};
    f32 base_scale[2][4] = {{2, 2, 2, 0}, {2, 2, 2, 0}};
    f32 unit_scale[2][4] = {{1, 1, 1, 0}, {1, 1, 1, 0}};
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)base_rot);
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)base_scale);
    for (u32 i = 1u; i < 6u; ++i) {
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_ROTATION, 2u,
                              times, (const f32 *)identity_rot);
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_SCALE, 2u,
                              times, (const f32 *)unit_scale);
    }
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 3u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 4u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 5u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 99u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4600399.0f/851309.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3061443.0f/1702618.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.59301102f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.80519435f, 2e-4f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 2u), 6u);
    anim_blend_state_destroy(&st);
}

TEST(animation_six_active_first_five_complete_before_sixth)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 6u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    for (u32 i = 0; i < 6u; ++i) {
        f32 transition_time = i == 5u ? 4.0f : 1.0f;
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false,
                                                transition_time));
    }
    anim_blend_evaluate(&st, 1.0f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 20.4f, 1e-5f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 0.1f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_time, 4.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_six_active_time_varying_trs_and_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 12, 0, 0, 12, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 1.0f, 16, 0, 0, 16, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 1.0f, 20, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[5], 0u, 1.0f, 20, 0, 0, 24, 0, 0);
    f32 times[2] = {0.0f, 1.0f};
    f32 rotations[2][4] = {{0, 0, 0, 1}, {0, 0, 1, 0}};
    f32 scales[2][4] = {{1, 1, 1, 0}, {3, 3, 3, 0}};
    anim_clip_add_channel(&g_clips[5], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)rotations);
    anim_clip_add_channel(&g_clips[5], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)scales);
    anim_clip_add_event(&g_clips[5], 0.25f, "sixth_mid");
    anim_clip_add_event(&g_clips[5], 0.75f, "sixth_complete_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < 6u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, i, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[3].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 18188649.0f/851309.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3061443.0f/1702618.0f, 2e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.59301102f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.80519435f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "sixth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 6u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "sixth_complete_mid");
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 24.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[1], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[2], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 1.0f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.0f, 2e-4f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 5u);
    ASSERT_EQ(st.layers[0].queued_tail_count, 3u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[2].time, 1.0f, 1e-6f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 6u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[5], 1.0f, "sixth_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < 6u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, i, 1.0f, true, 4.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 6u);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "sixth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[3].time, 0.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 6u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 6u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "sixth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[3].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 6u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 6u);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "sixth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[3].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 6u);
    anim_blend_state_destroy(&st);
}

TEST(animation_six_active_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 6u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[5], 0.02f, "sixth_zero_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < 5u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 5u, 0.03125f, true, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.015625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.03125f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "sixth_zero_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.03125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 6u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[5], 0.4f, "sixth_fade_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    for (u32 i = 1u; i < 6u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true, 1.0f));
    anim_blend_evaluate(&st, 0.25f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.5f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "sixth_fade_mid");
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.75f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 6u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_first_seven_complete_before_eighth)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 8u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    for (u32 i = 0; i < 8u; ++i) {
        f32 transition_time = i == 7u ? 4.0f : 1.0f;
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false,
                                                transition_time));
    }
    anim_blend_evaluate(&st, 1.0f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 28.4f, 1e-5f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight, 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_weight, 0.1f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[4].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_time, 4.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_time_varying_trs_and_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 7u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    init_translation_clip(&g_clips[7], 0u, 1.0f, 28, 0, 0, 32, 0, 0);
    f32 times[2] = {0.0f, 1.0f};
    f32 rotations[2][4] = {{0, 0, 0, 1}, {0, 0, 1, 0}};
    f32 scales[2][4] = {{1, 1, 1, 0}, {3, 3, 3, 0}};
    anim_clip_add_channel(&g_clips[7], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)rotations);
    anim_clip_add_channel(&g_clips[7], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)scales);
    anim_clip_add_event(&g_clips[7], 0.25f, "eighth_mid");
    anim_clip_add_event(&g_clips[7], 0.75f, "eighth_complete_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < 8u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, i, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[5].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0],
                    2285840784233.0f/77795377402.0f, 4e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0],
                    1959273819453.0f/1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.59354285f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.80480239f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "eighth_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 8u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "eighth_complete_mid");
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 32.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[1], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[2], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 1.0f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.0f, 2e-4f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 7u);
    ASSERT_EQ(st.layers[0].queued_tail_count, 5u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[4].time, 1.0f, 1e-6f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 8u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[7], 1.0f, "eighth_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < 8u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, i, 1.0f, true, 4.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 8u);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "eighth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[5].time, 0.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 8u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 8u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "eighth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[5].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 8u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 8u);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "eighth_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[5].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 8u);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 8u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[7], 0.005f, "eighth_zero_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < 7u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 7u, 0.0078125f, true, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.00390625f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "eighth_zero_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0078125f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 8u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[7], 0.4f, "eighth_fade_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    for (u32 i = 1u; i < 8u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true, 1.0f));
    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_priority, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_priority, 0.5f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "eighth_fade_mid");
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_TRUE(st.layers[1].transition_weight > 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[5].transition_priority, 0.75f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[4].clip_index, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 8u);
    ASSERT_EQ(st.layers[1].clip_index, 7u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 8u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    for (u32 i = 1u; i < 8u; ++i) {
        f32 transition_time = i == 2u ? 0.5f : 2.0f;
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true,
                                                transition_time));
    }
    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 8u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 5u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_first_six_complete_before_seventh)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 7u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    for (u32 i = 0; i < 7u; ++i) {
        f32 transition_time = i == 6u ? 4.0f : 1.0f;
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, false,
                                                transition_time));
    }
    anim_blend_evaluate(&st, 1.0f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 24.4f, 1e-5f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_weight, 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_weight, 0.1f, 1e-6f);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 3u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 4u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 5u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_time, 4.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[2].clip_index, 6u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[1].clip_index, 6u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_tail[0].clip_index, 6u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_EQ(st.layers[1].queued_clip_index, 6u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_time_varying_trs_and_events)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 12, 0, 0, 12, 0, 0);
    init_translation_clip(&g_clips[3], 0u, 1.0f, 16, 0, 0, 16, 0, 0);
    init_translation_clip(&g_clips[4], 0u, 1.0f, 20, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[5], 0u, 1.0f, 24, 0, 0, 24, 0, 0);
    init_translation_clip(&g_clips[6], 0u, 1.0f, 24, 0, 0, 28, 0, 0);
    f32 times[2] = {0.0f, 1.0f};
    f32 rotations[2][4] = {{0, 0, 0, 1}, {0, 0, 1, 0}};
    f32 scales[2][4] = {{1, 1, 1, 0}, {3, 3, 3, 0}};
    anim_clip_add_channel(&g_clips[6], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)rotations);
    anim_clip_add_channel(&g_clips[6], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)scales);
    anim_clip_add_event(&g_clips[6], 0.25f, "seventh_mid");
    anim_clip_add_event(&g_clips[6], 0.75f, "seventh_complete_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < 7u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, i, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[4].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 17139833670.0f/675361351.0f, 3e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 1214814876.0f/675361351.0f, 3e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.59344030f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.80487801f, 2e-4f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "seventh_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 7u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "seventh_complete_mid");
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 28.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[1], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[2], 3.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 1.0f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.0f, 2e-4f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 6u);
    ASSERT_EQ(st.layers[0].queued_tail_count, 4u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[3].time, 1.0f, 1e-6f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 7u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 1.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[6], 1.0f, "seventh_loop_end");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < 7u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, i, 1.0f, true, 4.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 7u);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "seventh_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[4].time, 0.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 7u);
    anim_blend_evaluate(&st, -0.25f, g_clips, 7u);
    ASSERT_EQ(g_two_active_event_count, 2u);
    ASSERT_STR_EQ(g_two_active_events[1], "seventh_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[4].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 7u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 7u);
    ASSERT_EQ(g_two_active_event_count, 3u);
    ASSERT_STR_EQ(g_two_active_events[2], "seventh_loop_end");
    ASSERT_FLOAT_EQ(st.layers[0].queued_tail[4].time, 0.75f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 7u);
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_zero_weight_and_prefadeout)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 7u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[6], 0.01f, "seventh_zero_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    for (u32 i = 0; i < 6u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 6u, 0.015625f, true, 1.0f));
    anim_layer_set_weight(&st, 1u, 0.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.0078125f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[0].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[1].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[2].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 0u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 0.015625f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "seventh_zero_mid");
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.015625f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 7u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    anim_clip_add_event(&g_clips[6], 0.4f, "seventh_fade_mid");
    g_two_active_event_count = 0u;
    anim_set_event_callback(&st, two_active_event_cb, NULL);
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 0.25f));
    for (u32 i = 1u; i < 7u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true, 1.0f));
    anim_blend_evaluate(&st, 0.25f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 0.25f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.5f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 0.5f, 1e-6f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_STR_EQ(g_two_active_events[0], "seventh_fade_mid");
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].time, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[4].transition_priority, 0.75f, 1e-6f);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 7u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].queued_clip_index, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].queued_tail[3].clip_index, 6u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].time, 1.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_tail[3].transition_priority, 1.0f, 0.0f);
    ASSERT_EQ(g_two_active_event_count, 1u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 6u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 2u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 5u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 3u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 4u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 4u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 5u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 7u);
    ASSERT_EQ(st.layers[1].clip_index, 6u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_missing_earlier_still_samples_eighth)
{
    const f32 expected[6] = {
        8435296231318.0f/272283820907.0f,
        8434196941893.0f/272283820907.0f,
        8428275933428.0f/272283820907.0f,
        8397010307603.0f/272283820907.0f,
        8226678764130.0f/272283820907.0f,
        7217318062573.0f/272283820907.0f,
    };
    for (u32 missing = 1u; missing <= 6u; ++missing) {
        AnimBlendState st;
        anim_blend_state_init(&st, 4u);
        for (u32 i = 0; i < 8u; ++i) {
            f32 x = 4.0f * (f32)(i + 1u);
            init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
        }
        anim_clip_add_event(&g_clips[7], 0.25f, "eighth_missing_mid");
        g_two_active_event_count = 0u;
        anim_set_event_callback(&st, two_active_event_cb, NULL);
        for (u32 i = 0; i < 8u; ++i) {
            u32 clip = i == missing ? 99u : i;
            ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, clip, 1.0f, false, 1.0f));
        }
        anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
        ASSERT_FLOAT_EQ(st.local_positions[0].e[0], expected[missing - 1u], 4e-5f);
        ASSERT_FLOAT_EQ(st.layers[0].queued_tail[5].time, 0.5f, 1e-6f);
        ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 8u);
        ASSERT_EQ(g_two_active_event_count, 1u);
        ASSERT_STR_EQ(g_two_active_events[0], "eighth_missing_mid");
        anim_blend_state_destroy(&st);
    }
}

TEST(animation_eight_active_missing_eighth_uses_seeded_pose)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    f32 times[2] = {0.0f, 4.0f};
    f32 base_rot[2][4] = {
        {0, 0, 0.70710678f, 0.70710678f},
        {0, 0, 0.70710678f, 0.70710678f},
    };
    f32 identity_rot[2][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}};
    f32 base_scale[2][4] = {{2, 2, 2, 0}, {2, 2, 2, 0}};
    f32 unit_scale[2][4] = {{1, 1, 1, 0}, {1, 1, 1, 0}};
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)base_rot);
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)base_scale);
    for (u32 i = 1u; i < 8u; ++i) {
        f32 x = 4.0f * (f32)i;
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_ROTATION, 2u,
                              times, (const f32 *)identity_rot);
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_SCALE, 2u,
                              times, (const f32 *)unit_scale);
    }
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    for (u32 i = 1u; i < 8u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, i, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 99u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 8u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0],
                    545563712583.0f/77795377402.0f, 4e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0],
                    1959273819453.0f/1089135283628.0f, 3e-6f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.59354285f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.80480239f, 2e-4f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 2u), 8u);
    anim_blend_state_destroy(&st);
}

TEST(animation_seven_active_missing_earlier_still_samples_seventh)
{
    const f32 expected[5] = {
        18216566600.0f/675361351.0f,
        18205282420.0f/675361351.0f,
        18142357920.0f/675361351.0f,
        17787177900.0f/675361351.0f,
        15629363800.0f/675361351.0f,
    };
    for (u32 missing = 1u; missing <= 5u; ++missing) {
        AnimBlendState st;
        anim_blend_state_init(&st, 4u);
        for (u32 i = 0; i < 7u; ++i) {
            f32 x = 4.0f * (f32)(i + 1u);
            init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
        }
        anim_clip_add_event(&g_clips[6], 0.25f, "seventh_missing_mid");
        g_two_active_event_count = 0u;
        anim_set_event_callback(&st, two_active_event_cb, NULL);
        for (u32 i = 0; i < 7u; ++i) {
            u32 clip = i == missing ? 99u : i;
            ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, clip, 1.0f, false, 1.0f));
        }
        anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
        ASSERT_FLOAT_EQ(st.local_positions[0].e[0], expected[missing - 1u], 3e-5f);
        ASSERT_FLOAT_EQ(st.layers[0].queued_tail[4].time, 0.5f, 1e-6f);
        ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 7u);
        ASSERT_EQ(g_two_active_event_count, 1u);
        ASSERT_STR_EQ(g_two_active_events[0], "seventh_missing_mid");
        anim_blend_state_destroy(&st);
    }
}

TEST(animation_seven_active_missing_seventh_uses_seeded_pose)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 2, 0, 0, 2, 0, 0);
    f32 times[2] = {0.0f, 4.0f};
    f32 base_rot[2][4] = {
        {0, 0, 0.70710678f, 0.70710678f},
        {0, 0, 0.70710678f, 0.70710678f},
    };
    f32 identity_rot[2][4] = {{0, 0, 0, 1}, {0, 0, 0, 1}};
    f32 base_scale[2][4] = {{2, 2, 2, 0}, {2, 2, 2, 0}};
    f32 unit_scale[2][4] = {{1, 1, 1, 0}, {1, 1, 1, 0}};
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_ROTATION, 2u,
                          times, (const f32 *)base_rot);
    anim_clip_add_channel(&g_clips[0], 0u, ANIM_PATH_SCALE, 2u,
                          times, (const f32 *)base_scale);
    for (u32 i = 1u; i < 7u; ++i) {
        f32 x = 4.0f * (f32)i;
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_ROTATION, 2u,
                              times, (const f32 *)identity_rot);
        anim_clip_add_channel(&g_clips[i], 0u, ANIM_PATH_SCALE, 2u,
                              times, (const f32 *)unit_scale);
    }
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    for (u32 i = 1u; i < 7u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, i, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 2u, 99u, 1.0f, false, 1.0f));
    anim_blend_evaluate(&st, 0.5f, g_clips, 7u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4192949070.0f/675361351.0f, 3e-5f);
    ASSERT_FLOAT_EQ(st.local_scales[0].e[0], 1214814876.0f/675361351.0f, 3e-5f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[2], 0.59344030f, 2e-4f);
    ASSERT_FLOAT_EQ(st.local_rotations[0].e[3], 0.80487801f, 2e-4f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 2u), 7u);
    anim_blend_state_destroy(&st);
}

TEST(animation_eight_active_shaping_keeps_tiny_current_weight)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 8u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true, 16.0f));
    }
    anim_blend_evaluate(&st, 15.0f, g_clips, 8u);
    ASSERT_TRUE(st.layers[1].transition_weight > 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    for (u32 i = 0; i < 8u; ++i) {
        f32 x = 4.0f * (f32)(i + 1u);
        init_translation_clip(&g_clips[i], 0u, 4.0f, x, 0, 0, x, 0, 0);
    }
    anim_layer_play(&st, 1u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    for (u32 i = 1u; i < 8u; ++i)
        ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, i, 1.0f, true, 16.0f));
    anim_blend_evaluate(&st, 1.0f, g_clips, 8u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_evaluate(&st, 14.0f, g_clips, 8u);
    ASSERT_TRUE(st.layers[1].transition_weight > 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].layer_blend, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 8u);
    anim_blend_state_destroy(&st);
}

TEST(animation_repeat_last_key_api_defaults_and_atomic_validation)
{
    AnimBlendState st;
    AnimBlendState before;
    anim_blend_state_init(&st, 4u);
    for (u32 layer = 0u; layer < ANIM_MAX_LAYERS; ++layer) {
        ASSERT_FALSE(st.layers[layer].repeat_last_key);
        ASSERT_EQ(st.layers[layer].repeat_count, 0u);
    }
    for (u32 layer = 0u; layer < ANIM_MAX_LAYERS; ++layer) {
        memcpy(&before, &st, sizeof(before));
        ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, layer, true));
        ASSERT_TRUE(st.layers[layer].repeat_last_key);
        ASSERT_EQ(st.layers[layer].repeat_count, 0u);
        for (u32 other = 0u; other < ANIM_MAX_LAYERS; ++other) {
            if (other != layer) {
                ASSERT_TRUE(memcmp(&st.layers[other], &before.layers[other],
                                   sizeof(st.layers[other])) == 0);
            }
        }
        st.layers[layer].repeat_count = 1u;
        memcpy(&before, &st, sizeof(before));
        ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, layer, false));
        ASSERT_FALSE(st.layers[layer].repeat_last_key);
        ASSERT_EQ(st.layers[layer].repeat_count, 0u);
        for (u32 other = 0u; other < ANIM_MAX_LAYERS; ++other) {
            if (other != layer) {
                ASSERT_TRUE(memcmp(&st.layers[other], &before.layers[other],
                                   sizeof(st.layers[other])) == 0);
            }
        }
    }
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_set_repeat_last_key(NULL, 0u, true));
    ASSERT_FALSE(anim_layer_set_repeat_last_key(&st, ANIM_MAX_LAYERS, true));
    ASSERT_FALSE(anim_layer_set_repeat_last_key(&st, ANIM_MAX_LAYERS + 1u, true));
    ASSERT_FALSE(anim_layer_set_repeat_last_key(&st, UINT32_MAX, true));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
}

TEST(animation_repeat_last_key_forward_hold_pose_event_and_replay)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    anim_clip_add_event(&g_clips[0], 1.0f, "repeat_end");
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));

    anim_blend_evaluate(&st, 1.25f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 10.0f, 1e-6f);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "repeat_end");
    anim_blend_evaluate(&st, 0.25f, g_clips, 1u);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);

    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_TRUE(st.layers[0].repeat_last_key);
    anim_blend_evaluate(&st, 1.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_EQ(g_evt_count, 2);
    anim_blend_evaluate(&st, 0.25f, g_clips, 1u);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    ASSERT_EQ(g_evt_count, 2);
    anim_blend_state_destroy(&st);
}

TEST(animation_repeat_last_key_reverse_hold_and_loop_precedence)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    anim_clip_add_event(&g_clips[0], 1.0f, "repeat_end");
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, -1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    st.layers[0].time = 0.25f;

    anim_blend_evaluate(&st, 0.5f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 0.0f, 1e-6f);
    ASSERT_EQ(g_evt_count, 0);

    st.layers[0].looping = true;
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    anim_blend_evaluate(&st, -1.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "repeat_end");
    anim_blend_evaluate(&st, 1.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_EQ(g_evt_count, 2);
    ASSERT_STR_EQ(g_evt_name, "repeat_end");
    ASSERT_TRUE(st.layers[0].repeat_last_key);

    anim_layer_play(&st, 0u, 0u, -1.0f, false);
    st.layers[0].time = 0.5f;
    g_evt_count = 0;
    anim_blend_evaluate(&st, 0.5f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 1u);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_state_destroy(&st);
}

TEST(animation_repeat_last_key_play_stop_crossfade_and_locomotion_reset)
{
    AnimBlendState st;

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    anim_blend_evaluate(&st, 1.25f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
    st.layers[0].repeat_count = 1u;
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_TRUE(st.layers[0].repeat_last_key);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    anim_blend_evaluate(&st, 1.25f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
    st.layers[0].repeat_count = 1u;
    anim_layer_stop(&st, 0u);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_TRUE(st.layers[0].repeat_last_key);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 0, 0, 0, 20, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    anim_blend_evaluate(&st, 1.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
    st.layers[0].repeat_count = 1u;
    anim_crossfade(&st, 0u, 1u, 0.0f);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_TRUE(st.layers[0].repeat_last_key);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 0, 0, 0, 20, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    anim_blend_evaluate(&st, 1.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
    st.layers[0].repeat_count = 1u;
    anim_crossfade(&st, 0u, 1u, 1.0f);
    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_TRUE(st.crossfade.active);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    anim_blend_evaluate(&st, 0.6f, g_clips, 2u);
    ASSERT_FALSE(st.crossfade.active);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_TRUE(st.layers[0].repeat_last_key);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 0, 0, 0, 20, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 0, 0, 0, 30, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 1u, true));
    anim_blend_evaluate(&st, 1.25f, g_clips, 3u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
    st.layers[0].repeat_count = 1u;
    anim_crossfade(&st, 0u, 1u, 1.0f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_TRUE(st.crossfade.active);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    anim_crossfade(&st, 1u, 2u, 1.0f);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_TRUE(st.layers[0].repeat_last_key);
    ASSERT_TRUE(st.layers[1].repeat_last_key);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 0, 0, 0, 20, 0, 0);
    AnimLocoSample samples[2] = {{0.0f, 0u}, {4.0f, 1u}};
    AnimLoco1D loco;
    ASSERT_TRUE(anim_loco1d_init(&loco, 0u, samples, 2u));
    for (u32 layer = 0u; layer < 2u; ++layer) {
        ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, layer, true));
        st.layers[layer].repeat_count = 1u;
    }
    anim_loco1d_apply(&loco, &st, 2.0f);
    for (u32 layer = 0u; layer < 2u; ++layer) {
        ASSERT_EQ(st.layers[layer].repeat_count, 0u);
        ASSERT_TRUE(st.layers[layer].repeat_last_key);
    }
    anim_blend_state_destroy(&st);
}

TEST(animation_repeat_last_key_fifo_hold_and_fadeout_release)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 1u, true));
    AnimQueuedClip *tail = st.layers[1].queued_tail;
    u32 tail_capacity = st.layers[1].queued_tail_capacity;

    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].queued_clip_index, 1u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_TRUE(st.layers[1].queued_tail == tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, tail_capacity);

    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 1u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    ASSERT_TRUE(st.layers[1].has_queued_clip);
    ASSERT_EQ(st.layers[1].queued_clip_index, 1u);
    ASSERT_EQ(st.layers[1].queued_tail_count, 0u);
    ASSERT_TRUE(st.layers[1].queued_tail == tail);
    ASSERT_EQ(st.layers[1].queued_tail_capacity, tail_capacity);

    anim_layer_set_weight(&st, 1u, 0.0f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_EQ(st.layers[1].repeat_count, 1u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 1u, false));
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 1u, true));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_blend_evaluate(&st, 1.25f, g_clips, 2u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    ASSERT_TRUE(st.layers[1].repeat_last_key);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 1u, true));
    ASSERT_TRUE(anim_layer_fade_out(&st, 1u, 1.0f));
    anim_blend_evaluate(&st, 1.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 0u);
    const f32 stopped_time = st.layers[1].time;
    st.layers[1].repeat_count = 1u;
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].weight, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    ASSERT_FALSE(st.layers[1].active);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].time, stopped_time, 0.0f);
    anim_blend_state_destroy(&st);
}

TEST(animation_repeat_last_key_transition_end_and_zero_weight_release)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 1u, true));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 0.5f, true, 4.0f));

    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.5f, 0.0f);

    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 2u);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    ASSERT_EQ(st.layers[1].repeat_count, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.625f, 0.0f);
    ASSERT_TRUE(st.layers[1].transition_weight > 0.0f);

    anim_blend_evaluate(&st, 2.75f, g_clips, 2u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].speed, 0.5f, 0.0f);
    ASSERT_TRUE(st.layers[1].looping);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    ASSERT_TRUE(st.layers[1].repeat_last_key);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 1.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_repeat_last_key_exact_end_and_zero_duration_compatibility)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    anim_blend_evaluate(&st, 1.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    anim_blend_evaluate(&st, 0.01f, g_clips, 1u);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 0.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 1u, true));
    anim_layer_set_weight(&st, 1u, 0.0f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, -1.0f, 4, 0, 0, 4, 0, 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 1u, true));
    anim_layer_set_weight(&st, 1u, 0.0f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    ASSERT_EQ(st.layers[1].clip_index, 0u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 8u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 1u, true));
    anim_layer_set_weight(&st, 1u, 0.0f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    ASSERT_EQ(st.layers[1].clip_index, 8u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 0, 0, 0, 10, 0, 0);
    anim_layer_play(&st, 0u, 0u, 0.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    anim_blend_evaluate(&st, 1.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_FALSE(st.layers[0].repeat_last_key);
    anim_blend_evaluate(&st, 0.5f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.5f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 5.0f, 1e-6f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    anim_blend_evaluate(&st, 0.5f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 10.0f, 1e-6f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    anim_blend_evaluate(&st, 0.25f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 10.0f, 1e-6f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 20, 0, 0, 20, 0, 0);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 1.0f, false));
    ASSERT_FALSE(st.layers[1].repeat_last_key);
    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_EQ(st.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 20.0f, 1e-6f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 0.25f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 20.0f, 1e-6f);
    ASSERT_EQ(st.layers[1].repeat_count, 0u);
    anim_blend_state_destroy(&st);
}

TEST(animation_start_after_api_defaults_and_atomic_reject)
{
    AnimBlendState st;
    AnimBlendState before;
    anim_blend_state_init(&st, 4u);
    for (u32 layer = 0u; layer < ANIM_MAX_LAYERS; ++layer) {
        ASSERT_FALSE(st.layers[layer].queued_start_after);
    }

    ASSERT_TRUE(anim_layer_queue_start_after(&st, 0u, 0u, 0.5f, true, 1.0f));
    ASSERT_TRUE(st.layers[0].active);
    ASSERT_EQ(st.layers[0].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[0].speed, 0.5f, 0.0f);
    ASSERT_TRUE(st.layers[0].looping);
    ASSERT_FALSE(st.layers[0].queued_start_after);
    ASSERT_FALSE(st.layers[0].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_count(&st, 0u), 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);

    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_queue_start_after(NULL, 0u, 1u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_queue_start_after(&st, 16u, 1u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_queue_start_after(&st, 17u, 1u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_queue_start_after(&st, UINT32_MAX, 1u, 1.0f, false, 1.0f));
    ASSERT_FALSE(anim_layer_queue_start_after(&st, 0u, 1u, 1.0f, false, NAN));
    ASSERT_FALSE(anim_layer_queue_start_after(&st, 0u, 1u, 1.0f, false, INFINITY));
    ASSERT_FALSE(anim_layer_queue_start_after(&st, 0u, 1u, 1.0f, false, -INFINITY));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 0.5f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 0.25f, true));
    AnimQueuedClip fifo_tail = st.layers[1].queued_tail[0];
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_queue_start_after(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(&fifo_tail, st.layers[1].queued_tail,
                       sizeof(fifo_tail)) == 0);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    AnimQueuedClip active_tail = st.layers[1].queued_tail[0];
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_queue_start_after(&st, 1u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(&active_tail, st.layers[1].queued_tail,
                       sizeof(active_tail)) == 0);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_TRUE(st.layers[1].queued_tail[0].transition_active);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_start_after(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(st.layers[1].queued_start_after);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_queue_start_after(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_fade_in(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_fade_out(&st, 1u, 1.0f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_crossfade(&st, 1u, 2u, 1.0f);
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);

    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_FALSE(st.layers[1].queued_start_after);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 1u);
    ASSERT_TRUE(anim_layer_queue_start_after(&st, 1u, 1u, 1.0f, false, 1.0f));
    anim_layer_stop(&st, 1u);
    ASSERT_FALSE(st.layers[1].queued_start_after);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 0u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    anim_crossfade(&st, 0u, 1u, 1.0f);
    ASSERT_TRUE(st.crossfade.active && st.crossfade.layer_index == 0u);
    ASSERT_TRUE(anim_layer_queue_start_after(&st, 1u, 1u, 1.0f, false, 1.0f));
    memcpy(&before, &st, sizeof(before));
    anim_crossfade(&st, 1u, 2u, 1.0f);
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_EQ(st.layers[0].clip_index, 0u);
    ASSERT_TRUE(st.crossfade.active && st.crossfade.layer_index == 0u);
    anim_blend_state_destroy(&st);
}

TEST(animation_start_after_repeat_forward_clock_weights_and_promote)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_clip_add_event(&g_clips[1], 0.5f, "start_after_mid");
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    ASSERT_TRUE(anim_layer_queue_start_after(&st, 0u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(st.layers[0].queued_start_after);
    ASSERT_FALSE(st.layers[0].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_count(&st, 0u), 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_weight, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].transition_weight, 1.0f, 0.0f);

    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_TRUE(st.layers[0].queued_start_after);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    ASSERT_EQ(g_evt_count, 0);

    anim_blend_evaluate(&st, 0.75f, g_clips, 2u);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    ASSERT_TRUE(st.layers[0].queued_start_after);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.0f, 0.0f);
    ASSERT_EQ(g_evt_count, 0);

    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FALSE(st.layers[0].queued_start_after);
    ASSERT_TRUE(st.layers[0].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].transition_weight, 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_weight, 0.1f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.4f, 1e-5f);
    ASSERT_EQ(g_evt_count, 0);

    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, false));
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_FALSE(st.layers[0].queued_start_after);
    ASSERT_TRUE(st.layers[0].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);

    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 7.6f, 1e-5f);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "start_after_mid");
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_FALSE(st.layers[0].queued_start_after);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_start_after_reverse_repeat_activates_next_evaluation)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, -1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    st.layers[0].time = 0.25f;
    ASSERT_TRUE(anim_layer_queue_start_after(&st, 0u, 1u, 1.0f, false, 1.0f));

    anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    ASSERT_TRUE(st.layers[0].queued_start_after);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.0f, 0.0f);

    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FALSE(st.layers[0].queued_start_after);
    ASSERT_TRUE(st.layers[0].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);

    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, false));
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_FALSE(st.layers[0].queued_start_after);
    ASSERT_TRUE(st.layers[0].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FALSE(st.layers[0].queued_start_after);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_start_after_loop_fallback_and_no_delay_control)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_queue_start_after(&st, 0u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(st.layers[0].queued_start_after);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);

    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FALSE(st.layers[0].queued_start_after);
    ASSERT_TRUE(st.layers[0].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].transition_weight, 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_weight, 0.1f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.4f, 1e-5f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 1u, 1.0f, false, 1.0f));
    ASSERT_FALSE(st.layers[0].queued_start_after);
    ASSERT_TRUE(st.layers[0].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    anim_blend_state_destroy(&st);
}

TEST(animation_start_after_nonrepeat_fifo_fallback_and_wait)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 8, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_start_after(&st, 0u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(st.layers[0].queued_start_after);

    anim_blend_evaluate(&st, 1.0f, g_clips, 2u);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_FALSE(st.layers[0].queued_start_after);
    ASSERT_FALSE(st.layers[0].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_count(&st, 0u), 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 0.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    ASSERT_TRUE(anim_layer_queue_start_after(&st, 0u, 1u, 1.0f, false, 1.0f));
    for (u32 i = 0u; i < 4u; ++i) {
        anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
        ASSERT_TRUE(st.layers[0].queued_start_after);
        ASSERT_FALSE(st.layers[0].queued_transition_active);
        ASSERT_EQ(st.layers[0].repeat_count, 0u);
        ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.0f, 0.0f);
        ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.0f, 0.0f);
        ASSERT_EQ(anim_layer_queue_count(&st, 0u), 2u);
        ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    }
    anim_blend_state_destroy(&st);
}

TEST(animation_start_after_additive_and_lifecycle)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 1.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 1.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 1.0f, 4, 0, 0, 4, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 1u, 1.0f, false);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 1u, true));
    ASSERT_TRUE(anim_layer_queue_start_after(&st, 1u, 2u, 1.0f, false, 1.0f));

    anim_blend_evaluate(&st, 1.25f, g_clips, 3u);
    ASSERT_EQ(st.layers[1].repeat_count, 1u);
    ASSERT_TRUE(st.layers[1].queued_start_after);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 0.0f, 0.0f);
    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_FALSE(st.layers[1].queued_start_after);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.1f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.2f, 1e-5f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    AnimQueuedClip *tails[2];
    u32 capacities[2];
    for (u32 layer = 0u; layer < 2u; ++layer) {
        anim_layer_play(&st, layer, 0u, 1.0f, false);
        ASSERT_TRUE(anim_layer_queue_clip(&st, layer, 1u, 1.0f, false));
        ASSERT_TRUE(anim_layer_queue_clip(&st, layer, 2u, 1.0f, false));
        ASSERT_EQ(anim_layer_queue_count(&st, layer), 3u);
        ASSERT_EQ(st.layers[layer].queued_tail_count, 1u);
        ASSERT_TRUE(st.layers[layer].queued_tail != NULL);
        ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, layer, true));
        anim_layer_play(&st, layer, 0u, 1.0f, false);
        ASSERT_EQ(anim_layer_queue_count(&st, layer), 1u);
        ASSERT_TRUE(anim_layer_queue_start_after(&st, layer, 1u, 1.0f, false, 1.0f));
        tails[layer] = st.layers[layer].queued_tail;
        capacities[layer] = st.layers[layer].queued_tail_capacity;
    }
    for (u32 layer = 0u; layer < 2u; ++layer) {
        anim_layer_play(&st, layer, 0u, 1.0f, false);
        ASSERT_FALSE(st.layers[layer].queued_start_after);
        ASSERT_EQ(st.layers[layer].queued_tail_count, 0u);
        ASSERT_TRUE(st.layers[layer].queued_tail == tails[layer]);
        ASSERT_EQ(st.layers[layer].queued_tail_capacity, capacities[layer]);
        ASSERT_TRUE(st.layers[layer].repeat_last_key);
        ASSERT_EQ(anim_layer_queue_count(&st, layer), 1u);

        ASSERT_TRUE(anim_layer_queue_start_after(&st, layer, 1u, 1.0f, false, 1.0f));
        anim_layer_stop(&st, layer);
        ASSERT_FALSE(st.layers[layer].queued_start_after);
        ASSERT_EQ(st.layers[layer].queued_tail_count, 0u);
        ASSERT_TRUE(st.layers[layer].queued_tail == tails[layer]);
        ASSERT_EQ(st.layers[layer].queued_tail_capacity, capacities[layer]);
        ASSERT_TRUE(st.layers[layer].repeat_last_key);
        ASSERT_EQ(anim_layer_queue_count(&st, layer), 0u);
    }

    AnimLocoSample samples[2] = {{0.0f, 0u}, {4.0f, 1u}};
    AnimLoco1D loco;
    ASSERT_TRUE(anim_loco1d_init(&loco, 0u, samples, 2u));
    for (u32 layer = 0u; layer < 2u; ++layer) {
        anim_layer_play(&st, layer, 0u, 1.0f, false);
        ASSERT_TRUE(anim_layer_queue_start_after(&st, layer, 1u, 1.0f, false, 1.0f));
        ASSERT_TRUE(st.layers[layer].queued_start_after);
    }
    anim_loco1d_apply(&loco, &st, 2.0f);
    for (u32 layer = 0u; layer < 2u; ++layer) {
        ASSERT_FALSE(st.layers[layer].queued_start_after);
        ASSERT_EQ(st.layers[layer].queued_tail_count, 0u);
        ASSERT_TRUE(st.layers[layer].queued_tail == tails[layer]);
        ASSERT_EQ(st.layers[layer].queued_tail_capacity, capacities[layer]);
        ASSERT_TRUE(st.layers[layer].repeat_last_key);
        ASSERT_EQ(anim_layer_queue_count(&st, layer), 1u);
    }
    anim_blend_state_destroy(&st);
}

TEST(animation_start_at_keytime_api_defaults_and_atomic_reject)
{
    AnimBlendState st;
    AnimBlendState before;
    anim_blend_state_init(&st, 4u);
    for (u32 layer = 0u; layer < ANIM_MAX_LAYERS; ++layer) {
        ASSERT_FALSE(st.layers[layer].queued_start_at_keytime);
        ASSERT_FLOAT_EQ(st.layers[layer].queued_keytime, 0.0f, 0.0f);
    }
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(NULL, 0u, 1u, 1.0f,
                                                   false, 1.0f, 0.5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 16u, 1u, 1.0f,
                                                   false, 1.0f, 0.5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 17u, 1u, 1.0f,
                                                   false, 1.0f, 0.5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, UINT32_MAX, 1u, 1.0f,
                                                   false, 1.0f, 0.5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, 1.0f, -0.001f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, 1.0f, 1.001f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, 1.0f, NAN));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, 1.0f, INFINITY));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, 1.0f, -INFINITY));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, NAN, 0.5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, INFINITY, 0.5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, -INFINITY, 0.5f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 1u, 0.5f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&st, 1u, 2u, 0.25f, true));
    AnimQueuedClip fifo_tail = st.layers[1].queued_tail[0];
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 1u, 0u, 1.0f,
                                                   false, 1.0f, 0.5f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(&fifo_tail, st.layers[1].queued_tail,
                       sizeof(fifo_tail)) == 0);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 1u, 1.0f, false, 1.0f));
    ASSERT_TRUE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    AnimQueuedClip active_tail = st.layers[1].queued_tail[0];
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 1u, 0u, 1.0f,
                                                   false, 1.0f, 0.5f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_TRUE(memcmp(&active_tail, st.layers[1].queued_tail,
                       sizeof(active_tail)) == 0);
    ASSERT_EQ(st.layers[1].queued_tail_count, 1u);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 3u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 3u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_start_after(&st, 1u, 1u, 1.0f, false, 1.0f));
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 1u, 2u, 1.0f,
                                                   false, 1.0f, 0.5f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 1u, 1u, 1.0f,
                                                  false, 1.0f, 0.5f));
    ASSERT_TRUE(st.layers[1].queued_start_at_keytime);
    ASSERT_FALSE(st.layers[1].queued_start_after);
    ASSERT_FALSE(st.layers[1].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_keytime, 0.5f, 0.0f);
    ASSERT_EQ(anim_layer_queue_count(&st, 1u), 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_queue_clip(&st, 1u, 2u, 1.0f, false));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_queue_transition(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_queue_start_after(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 1u, 2u, 1.0f,
                                                   false, 1.0f, 0.25f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_fade_in(&st, 1u, 2u, 1.0f, false, 1.0f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_FALSE(anim_layer_fade_out(&st, 1u, 1.0f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_crossfade(&st, 1u, 2u, 1.0f);
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 0u, 1.0f, false);
    anim_crossfade(&st, 0u, 1u, 1.0f);
    ASSERT_TRUE(st.crossfade.active && st.crossfade.layer_index == 0u);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 1u, 1u, 1.0f,
                                                  false, 1.0f, 0.5f));
    memcpy(&before, &st, sizeof(before));
    anim_crossfade(&st, 1u, 2u, 1.0f);
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    ASSERT_EQ(st.layers[0].clip_index, 0u);
    ASSERT_TRUE(st.crossfade.active && st.crossfade.layer_index == 0u);
    anim_blend_state_destroy(&st);
}

TEST(animation_start_at_keytime_exact_activation_seek_events_and_promote)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 2.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    anim_clip_add_event(&g_clips[1], 1.9f, "pre_key");
    anim_clip_add_event(&g_clips[1], 2.1f, "post_key");
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    st.layers[0].time = 1.0f;
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                  false, 1.0f, 0.5f));

    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
    ASSERT_FALSE(st.layers[0].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_count(&st, 0u), 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_EQ(g_evt_count, 0);

    anim_blend_evaluate(&st, 0.000001f, g_clips, 2u);
    ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
    ASSERT_FALSE(st.layers[0].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.000001f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    ASSERT_EQ(g_evt_count, 0);

    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FALSE(st.layers[0].queued_start_at_keytime);
    ASSERT_TRUE(st.layers[0].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 2.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].transition_weight, 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_transition_weight, 0.1f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.05f, 1e-5f);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "post_key");

    anim_blend_evaluate(&st, 0.75f, g_clips, 2u);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 3.0f, 1e-6f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_FALSE(st.layers[0].queued_start_at_keytime);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    ASSERT_EQ(g_evt_count, 1);
    anim_blend_state_destroy(&st);
}

TEST(animation_start_at_keytime_large_step_and_reverse_crossing_do_not_activate)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 2.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                  false, 1.0f, 0.5f));
    anim_blend_evaluate(&st, 1.25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.25f, 1e-6f);
    ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
    ASSERT_FALSE(st.layers[0].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, -1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    st.layers[0].time = 1.5f;
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                  false, 1.0f, 0.5f));
    anim_blend_evaluate(&st, 1.500001f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
    ASSERT_FALSE(st.layers[0].queued_transition_active);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    anim_blend_state_destroy(&st);
}

TEST(animation_start_at_keytime_loop_and_zero_speed_boundaries)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 2.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, true);
    st.layers[0].time = 1.0f;
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                  false, 1.0f, 0.5f));
    anim_blend_evaluate(&st, 0.000001f, g_clips, 2u);
    ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
    anim_blend_evaluate(&st, 0.25f, g_clips, 2u);
    ASSERT_FALSE(st.layers[0].queued_start_at_keytime);
    ASSERT_TRUE(st.layers[0].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 2.25f, 1e-6f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 0.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                  false, 1.0f, 0.0f));
    for (u32 i = 0u; i < 4u; ++i) {
        anim_blend_evaluate(&st, 0.5f, g_clips, 2u);
        ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
        ASSERT_FALSE(st.layers[0].queued_transition_active);
        ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
        ASSERT_FLOAT_EQ(st.layers[0].queued_time, 0.0f, 0.0f);
        ASSERT_FLOAT_EQ(st.layers[0].queued_transition_priority, 0.0f, 0.0f);
        ASSERT_EQ(st.layers[0].repeat_count, 0u);
        ASSERT_EQ(anim_layer_queue_count(&st, 0u), 2u);
        ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    }
    anim_blend_state_destroy(&st);
}

TEST(animation_start_at_keytime_nonrepeat_fallback_preserves_seek)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 2.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    anim_clip_add_event(&g_clips[1], 2.9f, "pre_key");
    anim_clip_add_event(&g_clips[1], 3.1f, "post_key");
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                  false, 1.0f, 0.75f));

    anim_blend_evaluate(&st, 2.0f, g_clips, 2u);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 3.0f, 1e-6f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_FALSE(st.layers[0].queued_start_at_keytime);
    ASSERT_FALSE(st.layers[0].queued_transition_active);
    ASSERT_EQ(anim_layer_queue_count(&st, 0u), 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 6.0f, 1e-6f);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_state_destroy(&st);
}

TEST(animation_start_at_keytime_additive_and_lifecycle)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 2.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 2.0f, 2, 0, 0, 2, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_play(&st, 1u, 1u, 1.0f, false);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    anim_layer_set_weight(&st, 1u, 1.0f);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 1u, true));
    st.layers[1].time = 1.000001f;
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 1u, 2u, 1.0f,
                                                  false, 1.0f, 0.5f));

    anim_blend_evaluate(&st, 0.25f, g_clips, 3u);
    ASSERT_FALSE(st.layers[1].queued_start_at_keytime);
    ASSERT_TRUE(st.layers[1].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[1].queued_time, 2.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].transition_weight, 0.9f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[1].queued_transition_weight, 0.1f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.2f, 1e-5f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    AnimQueuedClip *tails[2];
    u32 capacities[2];
    for (u32 layer = 0u; layer < 2u; ++layer) {
        anim_layer_play(&st, layer, 0u, 1.0f, false);
        ASSERT_TRUE(anim_layer_queue_clip(&st, layer, 1u, 1.0f, false));
        ASSERT_TRUE(anim_layer_queue_clip(&st, layer, 2u, 1.0f, false));
        ASSERT_EQ(anim_layer_queue_count(&st, layer), 3u);
        ASSERT_EQ(st.layers[layer].queued_tail_count, 1u);
        ASSERT_TRUE(st.layers[layer].queued_tail != NULL);
        ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, layer, true));
        anim_layer_play(&st, layer, 0u, 1.0f, false);
        ASSERT_EQ(anim_layer_queue_count(&st, layer), 1u);
        ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, layer, 1u, 1.0f,
                                                      false, 1.0f, 0.5f));
        tails[layer] = st.layers[layer].queued_tail;
        capacities[layer] = st.layers[layer].queued_tail_capacity;
    }
    for (u32 layer = 0u; layer < 2u; ++layer) {
        anim_layer_play(&st, layer, 0u, 1.0f, false);
        ASSERT_FALSE(st.layers[layer].queued_start_at_keytime);
        ASSERT_FLOAT_EQ(st.layers[layer].queued_keytime, 0.0f, 0.0f);
        ASSERT_EQ(st.layers[layer].queued_tail_count, 0u);
        ASSERT_TRUE(st.layers[layer].queued_tail == tails[layer]);
        ASSERT_EQ(st.layers[layer].queued_tail_capacity, capacities[layer]);
        ASSERT_TRUE(st.layers[layer].repeat_last_key);
        ASSERT_EQ(anim_layer_queue_count(&st, layer), 1u);

        ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, layer, 1u, 1.0f,
                                                      false, 1.0f, 0.5f));
        anim_layer_stop(&st, layer);
        ASSERT_FALSE(st.layers[layer].queued_start_at_keytime);
        ASSERT_FLOAT_EQ(st.layers[layer].queued_keytime, 0.0f, 0.0f);
        ASSERT_EQ(st.layers[layer].queued_tail_count, 0u);
        ASSERT_TRUE(st.layers[layer].queued_tail == tails[layer]);
        ASSERT_EQ(st.layers[layer].queued_tail_capacity, capacities[layer]);
        ASSERT_TRUE(st.layers[layer].repeat_last_key);
        ASSERT_EQ(anim_layer_queue_count(&st, layer), 0u);
    }

    AnimLocoSample samples[2] = {{0.0f, 0u}, {4.0f, 1u}};
    AnimLoco1D loco;
    ASSERT_TRUE(anim_loco1d_init(&loco, 0u, samples, 2u));
    for (u32 layer = 0u; layer < 2u; ++layer) {
        anim_layer_play(&st, layer, 0u, 1.0f, false);
        ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, layer, 1u, 1.0f,
                                                      false, 1.0f, 0.5f));
        ASSERT_TRUE(st.layers[layer].queued_start_at_keytime);
    }
    anim_loco1d_apply(&loco, &st, 2.0f);
    for (u32 layer = 0u; layer < 2u; ++layer) {
        ASSERT_FALSE(st.layers[layer].queued_start_at_keytime);
        ASSERT_FLOAT_EQ(st.layers[layer].queued_keytime, 0.0f, 0.0f);
        ASSERT_EQ(st.layers[layer].queued_tail_count, 0u);
        ASSERT_TRUE(st.layers[layer].queued_tail == tails[layer]);
        ASSERT_EQ(st.layers[layer].queued_tail_capacity, capacities[layer]);
        ASSERT_TRUE(st.layers[layer].repeat_last_key);
        ASSERT_EQ(anim_layer_queue_count(&st, layer), 1u);
    }
    anim_blend_state_destroy(&st);
}

TEST(animation_initial_keytime_empty_seek_pose_events_and_consumption)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    anim_clip_add_event(&g_clips[0], 1.9f, "pre_key");
    anim_clip_add_event(&g_clips[0], 2.1f, "post_key");
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);

    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, 1.0f,
                                                  false, 1.0f, .5f));
    ASSERT_TRUE(st.layers[0].active);
    ASSERT_FALSE(st.layers[0].has_queued_clip);
    ASSERT_TRUE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, .5f, 0.0f);
    ASSERT_EQ(anim_layer_queue_count(&st, 0u), 1u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].time, 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.0f, 1e-6f);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_evaluate(&st, .25f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 2.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 4.5f, 1e-6f);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "post_key");
    anim_blend_evaluate(&st, .75f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 3.0f, 1e-6f);
    ASSERT_EQ(g_evt_count, 1);
    anim_blend_state_destroy(&st);
}

TEST(animation_initial_keytime_zero_one_invalid_and_additive)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, 1.0f,
                                                  false, 1.0f, 0.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 0.0f, 0.0f);
    anim_blend_evaluate(&st, .25f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, .25f, 1e-6f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_clip_add_event(&g_clips[0], 4.0f, "tail");
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, 1.0f,
                                                  false, 1.0f, 1.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].time, 4.0f, 1e-6f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_evaluate(&st, .25f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 4.0f, 1e-6f);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_evaluate(&st, .25f, g_clips, 1u);
    ASSERT_EQ(st.layers[0].repeat_count, 1u);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 99u, 1.0f,
                                                  false, 1.0f, .5f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 0.0f, 0.0f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_clip_init(&g_clips[0], 0.0f, false);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, 1.0f,
                                                  false, 1.0f, .5f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 0.0f, 0.0f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 6, 0, 0, 6, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 0, 0, 0, 4, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    anim_layer_set_mode(&st, 1u, ANIM_BLEND_ADDITIVE);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 1u, 1u, 1.0f,
                                                  false, 1.0f, .5f));
    ASSERT_FALSE(st.layers[1].has_queued_clip);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FALSE(st.layers[1].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[1].initial_keytime, 0.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.layers[1].time, 2.0f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 1u), 1u);
    anim_blend_evaluate(&st, .25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[1].time, 2.25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.25f, 1e-6f);
    anim_blend_state_destroy(&st);
}

TEST(animation_keytime_loop_endpoint_has_no_zero_delta_wrap)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    anim_clip_add_event(&g_clips[0], 4.0f, "tail");
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, 1.0f,
                                                  true, 1.0f, 1.0f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].time, 4.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 4.0f, 0.0f);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_evaluate(&st, .25f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, .25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], .5f, 1e-6f);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "tail");
    anim_blend_evaluate(&st, 0.0f, g_clips, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, .25f, 1e-6f);
    ASSERT_EQ(g_evt_count, 1);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 2.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    anim_clip_add_event(&g_clips[1], 4.0f, "tail");
    g_evt_count = 0;
    anim_set_event_callback(&st, test_event_cb, NULL);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                  true, 1.0f, 1.0f));
    anim_blend_evaluate(&st, 2.0f, g_clips, 2u);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 4.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 4.0f, 0.0f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], 8.0f, 1e-6f);
    ASSERT_EQ(g_evt_count, 0);
    anim_blend_evaluate(&st, .25f, g_clips, 2u);
    ASSERT_FLOAT_EQ(st.layers[0].time, .25f, 1e-6f);
    ASSERT_FLOAT_EQ(st.local_positions[0].e[0], .5f, 1e-6f);
    ASSERT_EQ(g_evt_count, 1);
    ASSERT_STR_EQ(g_evt_name, "tail");
    anim_blend_state_destroy(&st);
}

TEST(animation_start_at_keytime_near_window_reverse_preserves_strict_comparison)
{
    AnimBlendState st;
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 2.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, -1.0f, false);
    st.layers[0].time = 1.000001f;
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                  false, 1.0f, .5f));
    anim_blend_evaluate(&st, 0.0f, g_clips, 2u);
    ASSERT_FALSE(st.layers[0].queued_start_at_keytime);
    ASSERT_TRUE(st.layers[0].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.000001f, 1e-6f);
    ASSERT_FLOAT_EQ(st.layers[0].queued_time, 2.0f, 1e-6f);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 2u);
    anim_blend_state_destroy(&st);
}

static void animation_arm_initial_keytime_on_event(const char *name, f32 time,
                                                    void *user_data) {
    (void)name;
    (void)time;
    AnimBlendState *state = user_data;
    state->layers[0].initial_keytime_pending = true;
    state->layers[0].initial_keytime = .5f;
}

TEST(animation_initial_keytime_lifecycle_reset)
{
    AnimBlendState st;
    AnimQueuedClip *tails[2];
    u32 capacities[2];
    anim_blend_state_init(&st, 4u);
    init_translation_clip(&g_clips[0], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[2], 0u, 4.0f, 12, 0, 0, 12, 0, 0);
    anim_clip_add_event(&g_clips[0], 3.0f, "arm_initial");
    for (u32 layer = 0u; layer < 2u; ++layer) {
        anim_layer_play(&st, layer, 0u, 1.0f, false);
        ASSERT_TRUE(anim_layer_queue_clip(&st, layer, 1u, 1.0f, false));
        ASSERT_TRUE(anim_layer_queue_clip(&st, layer, 2u, 1.0f, false));
        ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, layer, true));
        anim_layer_stop(&st, layer);
        tails[layer] = st.layers[layer].queued_tail;
        capacities[layer] = st.layers[layer].queued_tail_capacity;
        ASSERT_TRUE(tails[layer] != NULL);
        ASSERT_TRUE(capacities[layer] > 0u);
    }

    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, 1.0f,
                                                  false, 1.0f, .5f));
    anim_layer_play(&st, 0u, 1u, 1.0f, false);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);

    anim_layer_stop(&st, 0u);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, 1.0f,
                                                  false, 1.0f, .5f));
    anim_layer_stop(&st, 0u);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);

    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, 1.0f,
                                                  false, 1.0f, .5f));
    anim_crossfade(&st, 0u, 1u, 0.0f);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);

    anim_layer_stop(&st, 0u);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, 1.0f,
                                                  false, 1.0f, .5f));
    anim_crossfade(&st, 0u, 1u, 1.0f);
    ASSERT_TRUE(st.crossfade.active);
    ASSERT_TRUE(st.layers[0].initial_keytime_pending);
    anim_blend_evaluate(&st, 0.0f, g_clips, 3u);
    ASSERT_TRUE(st.crossfade.active);
    ASSERT_EQ(st.layers[0].clip_index, 0u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 2.0f, 1e-6f);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);

    anim_layer_stop(&st, 0u);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, -1.0f,
                                                  false, 1.0f, 1.0f));
    anim_crossfade(&st, 0u, 1u, 1.0f);
    anim_set_event_callback(&st, animation_arm_initial_keytime_on_event, &st);
    anim_blend_evaluate(&st, 1.0f, g_clips, 3u);
    ASSERT_FALSE(st.crossfade.active);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
    anim_set_event_callback(&st, NULL, NULL);

    anim_layer_stop(&st, 0u);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 0u, 1.0f,
                                                  false, 1.0f, .5f));
    anim_crossfade(&st, 0u, 1u, 1.0f);
    ASSERT_TRUE(st.layers[0].initial_keytime_pending);
    anim_crossfade(&st, 1u, 2u, 1.0f);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);

    anim_layer_stop(&st, 0u);
    anim_layer_stop(&st, 1u);
    for (u32 layer = 0u; layer < 2u; ++layer) {
        ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, layer, 0u, 1.0f,
                                                      false, 1.0f, .5f));
        ASSERT_TRUE(st.layers[layer].initial_keytime_pending);
    }
    AnimLocoSample samples[2] = {{0.0f, 0u}, {4.0f, 1u}};
    AnimLoco1D loco;
    ASSERT_TRUE(anim_loco1d_init(&loco, 0u, samples, 2u));
    anim_loco1d_apply(&loco, &st, 2.0f);
    for (u32 layer = 0u; layer < 2u; ++layer) {
        ASSERT_FALSE(st.layers[layer].initial_keytime_pending);
        ASSERT_FLOAT_EQ(st.layers[layer].initial_keytime, 0.0f, 0.0f);
        ASSERT_TRUE(st.layers[layer].queued_tail == tails[layer]);
        ASSERT_EQ(st.layers[layer].queued_tail_capacity, capacities[layer]);
        ASSERT_TRUE(st.layers[layer].repeat_last_key);
        ASSERT_EQ(anim_layer_queue_count(&st, layer), 1u);
    }
    anim_blend_state_destroy(&st);
}

TEST(animation_initial_keytime_existing_pending_and_atomic_compatibility)
{
    AnimBlendState st;
    AnimBlendState before;
    anim_blend_state_init(&st, 4u);
    for (u32 layer = 0u; layer < ANIM_MAX_LAYERS; ++layer) {
        ASSERT_FALSE(st.layers[layer].initial_keytime_pending);
        ASSERT_FLOAT_EQ(st.layers[layer].initial_keytime, 0.0f, 0.0f);
    }
    init_translation_clip(&g_clips[0], 0u, 2.0f, 4, 0, 0, 4, 0, 0);
    init_translation_clip(&g_clips[1], 0u, 4.0f, 0, 0, 0, 8, 0, 0);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_set_repeat_last_key(&st, 0u, true));
    st.layers[0].time = 1.0f;
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                  false, 1.0f, .5f));
    ASSERT_TRUE(st.layers[0].has_queued_clip);
    ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
    ASSERT_FLOAT_EQ(st.layers[0].queued_keytime, .5f, 0.0f);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
    ASSERT_EQ(anim_layer_queue_count(&st, 0u), 2u);
    ASSERT_EQ(anim_layer_queue_active_count(&st, 0u), 1u);
    anim_blend_evaluate(&st, .000001f, g_clips, 2u);
    ASSERT_TRUE(st.layers[0].queued_start_at_keytime);
    ASSERT_FALSE(st.layers[0].queued_transition_active);
    ASSERT_FLOAT_EQ(st.layers[0].time, 1.000001f, 1e-6f);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    anim_blend_evaluate(&st, .25f, g_clips, 2u);
    ASSERT_FALSE(st.layers[0].queued_start_at_keytime);
    ASSERT_TRUE(st.layers[0].queued_transition_active);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    anim_layer_play(&st, 0u, 0u, 1.0f, false);
    ASSERT_TRUE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                  false, 1.0f, .75f));
    anim_blend_evaluate(&st, 2.0f, g_clips, 2u);
    ASSERT_EQ(st.layers[0].clip_index, 1u);
    ASSERT_FLOAT_EQ(st.layers[0].time, 3.0f, 1e-6f);
    ASSERT_EQ(st.layers[0].repeat_count, 0u);
    ASSERT_FALSE(st.layers[0].queued_start_at_keytime);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
    anim_blend_state_destroy(&st);

    anim_blend_state_init(&st, 4u);
    ASSERT_TRUE(anim_layer_queue_start_after(&st, 0u, 0u, 1.0f, false, 1.0f));
    ASSERT_TRUE(st.layers[0].active);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
    anim_layer_stop(&st, 0u);
    ASSERT_TRUE(anim_layer_queue_transition(&st, 0u, 1u, 1.0f, false, 0.0f));
    ASSERT_TRUE(st.layers[0].active);
    ASSERT_FALSE(st.layers[0].has_queued_clip);
    ASSERT_FALSE(st.layers[0].initial_keytime_pending);
    ASSERT_FLOAT_EQ(st.layers[0].initial_keytime, 0.0f, 0.0f);
    anim_layer_stop(&st, 0u);

    memcpy(&before, &st, sizeof(before));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(NULL, 0u, 1u, 1.0f,
                                                   false, 1.0f, .5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 16u, 1u, 1.0f,
                                                   false, 1.0f, .5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 17u, 1u, 1.0f,
                                                   false, 1.0f, .5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, UINT32_MAX, 1u, 1.0f,
                                                   false, 1.0f, .5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, 1.0f, -.001f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, 1.0f, 1.001f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, 1.0f, NAN));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, 1.0f, INFINITY));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, 1.0f, -INFINITY));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, NAN, .5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, INFINITY, .5f));
    ASSERT_FALSE(anim_layer_queue_start_at_keytime(&st, 0u, 1u, 1.0f,
                                                   false, -INFINITY, .5f));
    ASSERT_TRUE(memcmp(&st, &before, sizeof(st)) == 0);
    anim_blend_state_destroy(&st);
}

TEST_MAIN_BEGIN()
    RUN_TEST(animation_initial_keytime_empty_seek_pose_events_and_consumption);
    RUN_TEST(animation_initial_keytime_zero_one_invalid_and_additive);
    RUN_TEST(animation_initial_keytime_lifecycle_reset);
    RUN_TEST(animation_initial_keytime_existing_pending_and_atomic_compatibility);
    RUN_TEST(animation_start_at_keytime_api_defaults_and_atomic_reject);
    RUN_TEST(animation_start_at_keytime_exact_activation_seek_events_and_promote);
    RUN_TEST(animation_start_at_keytime_large_step_and_reverse_crossing_do_not_activate);
    RUN_TEST(animation_start_at_keytime_near_window_reverse_preserves_strict_comparison);
    RUN_TEST(animation_keytime_loop_endpoint_has_no_zero_delta_wrap);
    RUN_TEST(animation_start_at_keytime_loop_and_zero_speed_boundaries);
    RUN_TEST(animation_start_at_keytime_nonrepeat_fallback_preserves_seek);
    RUN_TEST(animation_start_at_keytime_additive_and_lifecycle);
    RUN_TEST(animation_start_after_api_defaults_and_atomic_reject);
    RUN_TEST(animation_start_after_repeat_forward_clock_weights_and_promote);
    RUN_TEST(animation_start_after_reverse_repeat_activates_next_evaluation);
    RUN_TEST(animation_start_after_loop_fallback_and_no_delay_control);
    RUN_TEST(animation_start_after_nonrepeat_fifo_fallback_and_wait);
    RUN_TEST(animation_start_after_additive_and_lifecycle);
    RUN_TEST(animation_repeat_last_key_api_defaults_and_atomic_validation);
    RUN_TEST(animation_repeat_last_key_forward_hold_pose_event_and_replay);
    RUN_TEST(animation_repeat_last_key_reverse_hold_and_loop_precedence);
    RUN_TEST(animation_repeat_last_key_play_stop_crossfade_and_locomotion_reset);
    RUN_TEST(animation_repeat_last_key_fifo_hold_and_fadeout_release);
    RUN_TEST(animation_repeat_last_key_transition_end_and_zero_weight_release);
    RUN_TEST(animation_repeat_last_key_exact_end_and_zero_duration_compatibility);
    RUN_TEST(animation_eight_active_shaping_keeps_tiny_current_weight);
    RUN_TEST(animation_eight_active_missing_eighth_uses_seeded_pose);
    RUN_TEST(animation_eight_active_missing_earlier_still_samples_eighth);
    RUN_TEST(animation_eight_active_weights_times_and_seven_step_removal);
    RUN_TEST(animation_eight_active_first_seven_complete_before_eighth);
    RUN_TEST(animation_eight_active_time_varying_trs_and_events);
    RUN_TEST(animation_eight_active_zero_weight_and_prefadeout);
    RUN_TEST(animation_eight_active_oom_and_ninth_reject);
    RUN_TEST(animation_seven_active_missing_seventh_uses_seeded_pose);
    RUN_TEST(animation_seven_active_missing_earlier_still_samples_seventh);
    RUN_TEST(animation_seven_active_weights_times_and_six_step_removal);
    RUN_TEST(animation_seven_active_first_six_complete_before_seventh);
    RUN_TEST(animation_seven_active_time_varying_trs_and_events);
    RUN_TEST(animation_seven_active_zero_weight_and_prefadeout);
    RUN_TEST(animation_seven_active_oom_and_fifo_reject);
    RUN_TEST(animation_six_active_missing_sixth_uses_seeded_pose);
    RUN_TEST(animation_six_active_missing_earlier_still_samples_sixth);
    RUN_TEST(animation_six_active_weights_times_and_five_step_removal);
    RUN_TEST(animation_six_active_first_five_complete_before_sixth);
    RUN_TEST(animation_six_active_time_varying_trs_and_events);
    RUN_TEST(animation_six_active_zero_weight_and_prefadeout);
    RUN_TEST(animation_six_active_oom_and_fifo_reject);
    RUN_TEST(animation_five_active_missing_fifth_uses_seeded_pose);
    RUN_TEST(animation_five_active_missing_earlier_still_samples_fifth);
    RUN_TEST(animation_five_active_weights_times_and_four_step_removal);
    RUN_TEST(animation_five_active_first_four_complete_before_fifth);
    RUN_TEST(animation_five_active_time_varying_trs_and_events);
    RUN_TEST(animation_five_active_zero_weight_and_prefadeout);
    RUN_TEST(animation_five_active_oom_and_fifo_reject);
    RUN_TEST(animation_four_active_missing_fourth_uses_seeded_pose);
    RUN_TEST(animation_four_active_missing_second_or_third_still_samples_fourth);
    RUN_TEST(animation_four_active_weights_times_and_three_step_removal);
    RUN_TEST(animation_four_active_first_two_complete_before_fourth);
    RUN_TEST(animation_four_active_time_varying_trs_and_events);
    RUN_TEST(animation_four_active_zero_weight_and_prefadeout);
    RUN_TEST(animation_four_active_oom_and_fifo_reject);
    RUN_TEST(animation_three_active_missing_third_uses_seeded_pose);
    RUN_TEST(animation_three_active_missing_second_still_samples_third);
    RUN_TEST(animation_three_active_weights_times_and_two_step_removal);
    RUN_TEST(animation_three_active_first_completes_before_third);
    RUN_TEST(animation_three_active_time_varying_trs_and_events);
    RUN_TEST(animation_second_active_loop_forward_1_25);
    RUN_TEST(animation_second_active_loop_forward_two_cycles);
    RUN_TEST(animation_second_active_loop_reverse_two_cycles);
    RUN_TEST(animation_third_active_loop_forward_1_25);
    RUN_TEST(animation_third_active_loop_forward_two_cycles);
    RUN_TEST(animation_third_active_loop_reverse_two_cycles);
    RUN_TEST(animation_three_active_zero_weight_and_prefadeout);
    RUN_TEST(animation_three_active_oom_and_fifo_reject);
    RUN_TEST(animation_two_active_transition_prefadeout_no_revive);
    RUN_TEST(animation_two_active_transition_time_varying_trs_and_wrap_events);
    RUN_TEST(animation_two_active_transition_weights_and_independent_time);
    RUN_TEST(animation_two_active_transition_events_and_old_end);
    RUN_TEST(animation_two_active_transition_zero_duration_and_reverse_dt);
    RUN_TEST(animation_two_active_additive_missing_clips_use_neutral_seed);
    RUN_TEST(animation_two_active_additive_weights_time_trs_events_and_promote);
    RUN_TEST(animation_two_active_additive_zero_weight_and_prefadeout);
    RUN_TEST(animation_two_active_additive_loop_wrap_and_full_cycle_events);
    RUN_TEST(animation_two_active_additive_weight_layer_blend_and_multilayer);
    RUN_TEST(animation_two_active_additive_zero_duration_and_reverse_dt);
    RUN_TEST(animation_four_active_additive_missing_clips_use_neutral_seed);
    RUN_TEST(animation_four_active_additive_weights_time_trs_events_and_promote);
    RUN_TEST(animation_four_active_additive_zero_weight_and_prefadeout);
    RUN_TEST(animation_four_active_additive_loop_wrap_and_full_cycle_events);
    RUN_TEST(animation_four_active_additive_weight_layer_blend_and_multilayer);
    RUN_TEST(animation_four_active_additive_zero_duration_and_reverse_dt);
    RUN_TEST(animation_four_active_additive_oom_and_mode_guard);
    RUN_TEST(animation_five_active_additive_missing_clips_use_neutral_seed);
    RUN_TEST(animation_five_active_additive_weights_time_trs_events_and_promote);
    RUN_TEST(animation_five_active_additive_zero_weight_and_prefadeout);
    RUN_TEST(animation_five_active_additive_loop_wrap_and_full_cycle_events);
    RUN_TEST(animation_five_active_additive_weight_layer_blend_and_multilayer);
    RUN_TEST(animation_five_active_additive_zero_duration_and_reverse_dt);
    RUN_TEST(animation_five_active_additive_oom_and_mode_guard);
    RUN_TEST(animation_six_active_additive_missing_clips_use_neutral_seed);
    RUN_TEST(animation_six_active_additive_weights_time_trs_events_and_promote);
    RUN_TEST(animation_six_active_additive_zero_weight_and_prefadeout);
    RUN_TEST(animation_six_active_additive_loop_wrap_and_full_cycle_events);
    RUN_TEST(animation_six_active_additive_weight_layer_blend_and_multilayer);
    RUN_TEST(animation_six_active_additive_zero_duration_and_reverse_dt);
    RUN_TEST(animation_six_active_additive_oom_and_mode_guard);
    RUN_TEST(animation_seven_active_additive_missing_clips_use_neutral_seed);
    RUN_TEST(animation_seven_active_additive_weights_time_trs_events_and_promote);
    RUN_TEST(animation_seven_active_additive_zero_weight_and_prefadeout);
    RUN_TEST(animation_seven_active_additive_loop_wrap_and_full_cycle_events);
    RUN_TEST(animation_seven_active_additive_weight_layer_blend_and_multilayer);
    RUN_TEST(animation_seven_active_additive_zero_duration_and_reverse_dt);
    RUN_TEST(animation_eight_active_additive_missing_clips_use_neutral_seed);
    RUN_TEST(animation_eight_active_additive_weights_time_trs_events_and_promote);
    RUN_TEST(animation_eight_active_additive_zero_weight_and_prefadeout);
    RUN_TEST(animation_eight_active_additive_loop_wrap_and_full_cycle_events);
    RUN_TEST(animation_eight_active_additive_weight_layer_blend_and_multilayer);
    RUN_TEST(animation_eight_active_additive_zero_duration_and_reverse_dt);
    RUN_TEST(animation_eight_active_additive_activation_oom_and_ninth_reject);
    RUN_TEST(animation_seven_active_additive_oom_and_mode_guard);
    RUN_TEST(animation_three_active_additive_missing_clips_use_neutral_seed);
    RUN_TEST(animation_three_active_additive_weights_time_trs_events_and_promote);
    RUN_TEST(animation_three_active_additive_zero_weight_and_prefadeout);
    RUN_TEST(animation_three_active_additive_loop_wrap_and_full_cycle_events);
    RUN_TEST(animation_three_active_additive_weight_layer_blend_and_multilayer);
    RUN_TEST(animation_three_active_additive_zero_duration_and_reverse_dt);
    RUN_TEST(animation_three_active_additive_oom_and_mode_guard);
    RUN_TEST(animation_two_active_additive_activation_and_mode_guard);
    RUN_TEST(animation_active_transition_api_and_atomic_reject);
    RUN_TEST(animation_queue_nonloop_end_waits_for_fadeout);
    RUN_TEST(animation_queue_looping_fadeout_promotes_at_zero);
    RUN_TEST(animation_queue_already_zero_fadeout_requeue_starts);
    RUN_TEST(animation_queue_zero_weight_current_reaches_pending);
    RUN_TEST(animation_queue_zero_weight_fadeout_promotes_at_zero);
    RUN_TEST(animation_queue_zero_weight_prefadeout_append_preserves_fifo);
    RUN_TEST(animation_queue_promoted_state_applies_metadata);
    RUN_TEST(animation_dynamic_fifo_promotes_in_order);
    RUN_TEST(animation_dynamic_fifo_lifecycle_preserves_tail);
    RUN_TEST(animation_fifo_overflow_warning_threshold_failure_and_129);
    RUN_TEST(animation_dynamic_fifo_accepts_seventeen_entries);
    RUN_TEST(animation_dynamic_fifo_oom_and_overflow_are_atomic);
    RUN_TEST(animation_queue_start_append_and_loop_hold);
    RUN_TEST(animation_queue_nonloop_advances_after_old_end);
    RUN_TEST(animation_queue_fadeout_advances_or_removes);
    RUN_TEST(animation_queue_lifecycle_and_fade_done_order);
    RUN_TEST(layer_blend_defaults_and_atomic_fade_validation);
    RUN_TEST(layer_fade_in_out_matches_linear_envelope);
    RUN_TEST(layer_fade_zero_duration_and_weight_chain);
    RUN_TEST(layer_fade_out_composes_with_clip_crossfade);
    RUN_TEST(multilayer_gate_defaults_and_atomic_setter);
    RUN_TEST(multilayer_gate_scales_only_nonbase_layers);
    RUN_TEST(multilayer_gate_play_stop_and_crossfade_lifecycle);
    RUN_TEST(additive_weight_defaults_and_atomic_input_validation);
    RUN_TEST(additive_weight_scales_override_and_additive_layers);
    RUN_TEST(additive_weight_persists_across_play_stop_and_crossfade);
    RUN_TEST(whole_layer_joint_mask_values_and_atomic_bounds);
    RUN_TEST(whole_layer_joint_mask_controls_evaluated_pose);
    RUN_TEST(animation_16_layers_initialize_and_reject_layer_16);
    RUN_TEST(high_layers_preserve_override_order);
    RUN_TEST(layer_15_additive_and_joint_254_mask);
    RUN_TEST(layer_15_crossfade_and_high_layer_events);
    RUN_TEST(joint_enable_covers_255_joint_capacity);
    RUN_TEST(skeleton_255_joint_parent_socket_and_ik);
    RUN_TEST(skeleton_joint_count_clamps_at_255);
    RUN_TEST(blend_state_init);
    RUN_TEST(layer_play_sets_active);
    RUN_TEST(layer_weight_clamped);
    RUN_TEST(layer_stop);
    RUN_TEST(bone_mask_filters);
    RUN_TEST(joint_enable_defaults_and_all_joints);
    RUN_TEST(joint_enable_invalid_calls_are_atomic);
    RUN_TEST(blend_evaluate_translation);
    RUN_TEST(blend_evaluate_two_layers);
    RUN_TEST(joint_enable_filters_high_bones_and_respects_legacy_mask);
    RUN_TEST(joint_enable_is_per_layer_through_last_bone);
    RUN_TEST(joint_enable_composes_with_legacy_bit_63);
    RUN_TEST(legacy_mask_still_excludes_unselected_low_bone);
    RUN_TEST(additive_layer_leaves_unaddressed_bones_untouched);
    RUN_TEST(additive_crossfade_leaves_unaddressed_bones_untouched);
    RUN_TEST(crossfade_instant);
    RUN_TEST(crossfade_gradual);
    RUN_TEST(crossfade_gradual_nonloop_restarts_at_origin);
    RUN_TEST(play_cancels_active_crossfade);
    RUN_TEST(crossfade_other_layer_commits_previous);
    RUN_TEST(nonloop_negative_speed_clamps_to_origin);
    RUN_TEST(ik_solve_skips_out_of_range_bones);
    RUN_TEST(anim_clip_init_basic);
    RUN_TEST(blend_evaluate_step_holds_keyframe);
    RUN_TEST(skeleton_evaluate_step_holds_keyframe);
    RUN_TEST(anim_clip_add_channel);
    RUN_TEST(ik_init);
    RUN_TEST(ik_set_target);
    RUN_TEST(ik_weight_clamped);
    RUN_TEST(ik_two_bone_solver);
    RUN_TEST(ik_two_bone_unreachable_target);
    RUN_TEST(ik_two_bone_zero_length);
    RUN_TEST(ik_solve_reaches_target_under_rotated_parent);
    /* Edge cases */
    RUN_TEST(blend_evaluate_zero_layers);
    RUN_TEST(layer_zero_weight_no_effect);
    RUN_TEST(ik_collinear_bones);
    RUN_TEST(crossfade_zero_duration);
    RUN_TEST(crossfade_instant_on_fresh_layer_is_evaluated);
    RUN_TEST(crossfade_nonfinite_duration_is_instant);
    RUN_TEST(layer_weight_nan_is_zero);
    /* Animation events (R101) */
    RUN_TEST(event_fires_when_crossed);
    RUN_TEST(event_at_duration_nonlooping_fires);
    RUN_TEST(event_looping_wrap);
    RUN_TEST(event_negative_speed_wrap);
    RUN_TEST(event_looping_at_duration_fires);
    RUN_TEST(event_no_callback_safe);
    RUN_TEST(event_add_max_clamped);
    RUN_TEST(blending_matches_the_cross_architecture_golden_hashes);
    RUN_TEST(two_bone_ik_matches_the_cross_platform_golden_hash);
TEST_MAIN_END()
