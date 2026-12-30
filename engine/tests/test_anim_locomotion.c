#include "test_framework.h"
#include <animation/animation.h>
#include <math.h>

TEST(loco_blends_walk_and_run) {
    AnimLoco1D loco;
    memset(&loco, 0x5a, sizeof(loco));
    AnimLocoSample bad[2] = {{2.0f, 0}, {1.0f, 1}};
    ASSERT_FALSE(anim_loco1d_init(&loco, 0, bad, 2));
    unsigned char *bytes = (unsigned char *)&loco;
    for (u32 i = 0; i < sizeof(loco); i++) {
        ASSERT_EQ(bytes[i], 0x5au);
    }
    AnimLocoSample samples[2] = {{0.0f, 1}, {4.0f, 2}};
    ASSERT_TRUE(anim_loco1d_init(&loco, 0, samples, 2));
    AnimBlendState state;
    anim_blend_state_init(&state, 4);
    anim_loco1d_apply(&loco, &state, 2.0f);
    ASSERT_FLOAT_EQ(state.layers[0].weight, 0.5f, 1e-4);
    ASSERT_FLOAT_EQ(state.layers[1].weight, 0.5f, 1e-4);
    anim_loco1d_apply(&loco, &state, 4.0f);
    ASSERT_EQ(state.layers[0].clip_index, 2u);
    ASSERT_FLOAT_EQ(state.layers[0].weight, 1.0f, 1e-4);
    ASSERT_EQ(state.layers[1].clip_index, 1u);
    ASSERT_FLOAT_EQ(state.layers[1].weight, 0.0f, 1e-4);
    anim_blend_state_destroy(&state);
}

static void init_three(AnimLoco1D *loco, u32 layer) {
    AnimLocoSample samples[3] = {{0.0f, 10}, {2.0f, 20}, {6.0f, 30}};
    ASSERT_TRUE(anim_loco1d_init(loco, layer, samples, 3));
}

/* With three samples the pair that brackets the speed is used: 4.0 lies
 * halfway between 2.0 and 6.0, so clips 20 and 30 share the weight. */
TEST(loco_picks_the_bracketing_pair_of_three_samples) {
    AnimLoco1D loco;
    init_three(&loco, 0);
    AnimBlendState state;
    anim_blend_state_init(&state, 4);
    anim_loco1d_apply(&loco, &state, 4.0f);
    ASSERT_EQ(state.layers[0].clip_index, 20u);
    ASSERT_EQ(state.layers[1].clip_index, 30u);
    ASSERT_FLOAT_EQ(state.layers[0].weight, 0.5f, 1e-5);
    ASSERT_FLOAT_EQ(state.layers[1].weight, 0.5f, 1e-5);
    anim_loco1d_apply(&loco, &state, 5.0f);
    ASSERT_EQ(state.layers[0].clip_index, 30u);
    ASSERT_FLOAT_EQ(state.layers[0].weight, 0.75f, 1e-5);
    ASSERT_EQ(state.layers[1].clip_index, 20u);
    ASSERT_FLOAT_EQ(state.layers[1].weight, 0.25f, 1e-5);
    ASSERT_TRUE(state.layers[0].active && state.layers[1].active);
    anim_blend_state_destroy(&state);
}

/* Below the first sample the first clip has all the weight; the second
 * layer is inactive. */
TEST(loco_clamps_below_the_slowest_sample) {
    AnimLoco1D loco;
    init_three(&loco, 0);
    AnimBlendState state;
    anim_blend_state_init(&state, 4);
    anim_loco1d_apply(&loco, &state, -3.0f);
    ASSERT_EQ(state.layers[0].clip_index, 10u);
    ASSERT_FLOAT_EQ(state.layers[0].weight, 1.0f, 1e-6);
    ASSERT_TRUE(state.layers[0].active);
    ASSERT_FALSE(state.layers[1].active);
    anim_loco1d_apply(&loco, &state, 100.0f);
    ASSERT_EQ(state.layers[0].clip_index, 30u);
    ASSERT_FLOAT_EQ(state.layers[0].weight, 1.0f, 1e-6);
    anim_blend_state_destroy(&state);
}

/* The blend writes its layer pair only, at the configured layer. */
TEST(loco_writes_only_its_layer_pair) {
    AnimLoco1D loco;
    init_three(&loco, 2);
    AnimBlendState state;
    anim_blend_state_init(&state, 4);
    state.layers[0].clip_index = 99u;
    state.layers[0].weight = 0.3f;
    state.layers[4].clip_index = 77u;
    anim_loco1d_apply(&loco, &state, 1.0f);
    ASSERT_EQ(state.layers[2].clip_index, 10u);
    ASSERT_EQ(state.layers[3].clip_index, 20u);
    ASSERT_EQ(state.layers[0].clip_index, 99u);
    ASSERT_FLOAT_EQ(state.layers[0].weight, 0.3f, 1e-6);
    ASSERT_EQ(state.layers[4].clip_index, 77u);
    anim_blend_state_destroy(&state);
}

/* Non-finite speeds leave the state untouched; bad configurations are
 * refused without writing the output. */
TEST(loco_rejects_bad_speeds_and_configurations) {
    AnimLoco1D loco;
    init_three(&loco, 0);
    AnimBlendState state;
    anim_blend_state_init(&state, 4);
    anim_loco1d_apply(&loco, &state, 4.0f);
    AnimationLayer saved[2] = {state.layers[0], state.layers[1]};
    anim_loco1d_apply(&loco, &state, NAN);
    anim_loco1d_apply(&loco, &state, INFINITY);
    ASSERT_EQ(memcmp(saved, state.layers, sizeof(saved)), 0);
    anim_blend_state_destroy(&state);

    AnimLoco1D other;
    memset(&other, 0x33, sizeof(other));
    AnimLocoSample one[1] = {{0.0f, 1}};
    AnimLocoSample equal[2] = {{1.0f, 1}, {1.0f, 2}};
    AnimLocoSample nan[2] = {{0.0f, 1}, {NAN, 2}};
    AnimLocoSample five[5] = {{0, 1}, {1, 2}, {2, 3}, {3, 4}, {4, 5}};
    AnimLocoSample ok[2] = {{0.0f, 1}, {1.0f, 2}};
    ASSERT_FALSE(anim_loco1d_init(&other, 0, one, 1));
    ASSERT_FALSE(anim_loco1d_init(&other, 0, equal, 2));
    ASSERT_FALSE(anim_loco1d_init(&other, 0, nan, 2));
    ASSERT_FALSE(anim_loco1d_init(&other, 0, five, 5));
    ASSERT_FALSE(anim_loco1d_init(&other, ANIM_MAX_LAYERS - 1u, ok, 2));
    ASSERT_FALSE(anim_loco1d_init(&other, 0, NULL, 2));
    unsigned char *bytes = (unsigned char *)&other;
    for (u32 i = 0; i < sizeof(other); i++) ASSERT_EQ(bytes[i], 0x33u);
    ASSERT_TRUE(anim_loco1d_init(&other, ANIM_MAX_LAYERS - 2u, ok, 2));
}

/* layer + 1 wraps to 0 for UINT32_MAX; such a layer must still be refused
 * by init, and apply must not write through a corrupted layer index. */
TEST(loco_rejects_a_layer_index_that_wraps) {
    AnimLoco1D loco;
    memset(&loco, 0x33, sizeof(loco));
    AnimLocoSample ok[2] = {{0.0f, 1}, {1.0f, 2}};
    ASSERT_FALSE(anim_loco1d_init(&loco, UINT32_MAX, ok, 2));
    unsigned char *bytes = (unsigned char *)&loco;
    for (u32 i = 0; i < sizeof(loco); i++) ASSERT_EQ(bytes[i], 0x33u);

    ASSERT_TRUE(anim_loco1d_init(&loco, 0, ok, 2));
    loco.layer = UINT32_MAX;
    AnimBlendState state;
    anim_blend_state_init(&state, 4);
    AnimBlendState before;
    memcpy(&before, &state, sizeof(state));
    anim_loco1d_apply(&loco, &state, 0.5f);
    ASSERT_EQ(memcmp(&before, &state, sizeof(state)), 0);
}

/* One constant translation-x channel on joint 0. AnimClip is large, so the
 * clips are static. */
static AnimClip g_loco_clips[2];

static void init_constant_x_clip(AnimClip *clip, f32 x) {
    memset(clip, 0, sizeof(*clip));
    clip->duration = 1.0f;
    clip->loop = true;
    clip->channel_count = 1u;
    clip->channels[0].path = ANIM_PATH_TRANSLATION;
    clip->channels[0].joint_index = 0u;
    clip->channels[0].keyframe_count = 1u;
    clip->channels[0].values[0][0] = x;
}

/* The applied layer pair must reach anim_blend_evaluate: layer_count covers
 * both layers whether the state is fresh or already has fewer layers. With
 * weights 0.75 / 0.25 the override chain gives lerp(lerp(0, 2, .75), 6, .25). */
TEST(loco_layers_are_evaluated_into_the_pose) {
    init_constant_x_clip(&g_loco_clips[0], 2.0f);
    init_constant_x_clip(&g_loco_clips[1], 6.0f);
    AnimLocoSample samples[2] = {{0.0f, 0}, {4.0f, 1}};
    AnimLoco1D loco;
    ASSERT_TRUE(anim_loco1d_init(&loco, 0, samples, 2));
    AnimBlendState state;
    anim_blend_state_init(&state, 4);
    anim_loco1d_apply(&loco, &state, 1.0f);
    ASSERT_EQ(state.layer_count, 2u);
    anim_blend_evaluate(&state, 0.0f, g_loco_clips, 2);
    ASSERT_FLOAT_EQ(state.local_positions[0].e[0], 2.625f, 1e-5);

    AnimLoco1D upper;
    ASSERT_TRUE(anim_loco1d_init(&upper, 2, samples, 2));
    anim_blend_state_init(&state, 4);
    state.layer_count = 1u;
    anim_loco1d_apply(&upper, &state, 1.0f);
    ASSERT_EQ(state.layer_count, 4u);
    anim_blend_evaluate(&state, 0.0f, g_loco_clips, 2);
    ASSERT_FLOAT_EQ(state.local_positions[0].e[0], 2.625f, 1e-5);

    state.layer_count = 6u;
    anim_loco1d_apply(&upper, &state, 1.0f);
    ASSERT_EQ(state.layer_count, 6u);
    anim_blend_state_destroy(&state);
}

TEST(loco_uses_layers_14_and_15)
{
    init_constant_x_clip(&g_loco_clips[0], 2.0f);
    init_constant_x_clip(&g_loco_clips[1], 6.0f);
    AnimLocoSample samples[2] = {{0.0f, 0u}, {4.0f, 1u}};
    AnimLoco1D loco;
    ASSERT_TRUE(anim_loco1d_init(&loco, 14u, samples, 2u));
    AnimBlendState state;
    anim_blend_state_init(&state, 4u);
    anim_loco1d_apply(&loco, &state, 1.0f);
    ASSERT_EQ(state.layer_count, 16u);
    ASSERT_EQ(state.layers[14].clip_index, 0u);
    ASSERT_EQ(state.layers[15].clip_index, 1u);
    ASSERT_FLOAT_EQ(state.layers[14].weight, 0.75f, 1e-6f);
    ASSERT_FLOAT_EQ(state.layers[15].weight, 0.25f, 1e-6f);
    anim_blend_evaluate(&state, 0.0f, g_loco_clips, 2u);
    ASSERT_FLOAT_EQ(state.local_positions[0].e[0], 2.625f, 1e-5f);

    AnimLoco1D rejected;
    memset(&rejected, 0x33, sizeof(rejected));
    ASSERT_FALSE(anim_loco1d_init(&rejected, 15u, samples, 2u));
    const unsigned char *bytes = (const unsigned char *)&rejected;
    for (u32 i = 0u; i < sizeof(rejected); ++i) ASSERT_EQ(bytes[i], 0x33u);

    AnimBlendState before;
    memcpy(&before, &state, sizeof(state));
    loco.layer = 15u;
    anim_loco1d_apply(&loco, &state, 1.0f);
    ASSERT_TRUE(memcmp(&before, &state, sizeof(state)) == 0);
    anim_blend_state_destroy(&state);
}

TEST(loco_apply_clears_queued_clips)
{
    init_constant_x_clip(&g_loco_clips[0], 2.0f);
    init_constant_x_clip(&g_loco_clips[1], 6.0f);
    AnimLocoSample samples[2] = {{0.0f, 0u}, {4.0f, 1u}};
    AnimLoco1D loco;
    ASSERT_TRUE(anim_loco1d_init(&loco, 0u, samples, 2u));
    AnimBlendState state;
    anim_blend_state_init(&state, 4u);
    ASSERT_TRUE(anim_layer_queue_clip(&state, 0u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&state, 0u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&state, 0u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&state, 1u, 0u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&state, 1u, 1u, 1.0f, false));
    ASSERT_TRUE(anim_layer_queue_clip(&state, 1u, 0u, 1.0f, false));
    anim_loco1d_apply(&loco, &state, 1.0f);
    ASSERT_FALSE(state.layers[0].has_queued_clip);
    ASSERT_FALSE(state.layers[1].has_queued_clip);
    ASSERT_EQ(state.layers[0].queued_tail_count, 0u);
    ASSERT_EQ(state.layers[1].queued_tail_count, 0u);
    ASSERT_EQ(anim_layer_queue_count(&state, 0u), 1u);
    ASSERT_EQ(anim_layer_queue_count(&state, 1u), 1u);
    anim_blend_evaluate(&state, 0.0f, g_loco_clips, 2u);
    ASSERT_FLOAT_EQ(state.local_positions[0].e[0], 2.625f, 1e-5f);
    anim_blend_state_destroy(&state);
}

TEST(loco_apply_clears_active_transitions)
{
    init_constant_x_clip(&g_loco_clips[0], 2.0f);
    init_constant_x_clip(&g_loco_clips[1], 6.0f);
    AnimLocoSample samples[2] = {{0.0f, 0u}, {4.0f, 1u}};
    AnimLoco1D loco;
    ASSERT_TRUE(anim_loco1d_init(&loco, 0u, samples, 2u));
    AnimBlendState state;
    anim_blend_state_init(&state, 4u);
    for (u32 layer = 0u; layer < 2u; ++layer) {
        ASSERT_TRUE(anim_layer_queue_transition(&state, layer, 0u, 1.0f, false, -1.0f));
        ASSERT_TRUE(anim_layer_queue_transition(&state, layer, 1u, 1.0f, false, 1.0f));
        ASSERT_TRUE(anim_layer_queue_transition(&state, layer, 0u, 1.0f, false, 1.0f));
        ASSERT_TRUE(anim_layer_queue_transition(&state, layer, 1u, 1.0f, false, 1.0f));
        ASSERT_TRUE(anim_layer_queue_transition(&state, layer, 0u, 1.0f, false, 1.0f));
        ASSERT_TRUE(anim_layer_queue_transition(&state, layer, 1u, 1.0f, false, 1.0f));
        ASSERT_TRUE(anim_layer_queue_transition(&state, layer, 0u, 1.0f, false, 1.0f));
        ASSERT_TRUE(anim_layer_queue_transition(&state, layer, 1u, 1.0f, false, 1.0f));
        ASSERT_EQ(anim_layer_queue_active_count(&state, layer), 8u);
    }
    anim_loco1d_apply(&loco, &state, 1.0f);
    for (u32 layer = 0u; layer < 2u; ++layer) {
        ASSERT_EQ(anim_layer_queue_count(&state, layer), 1u);
        ASSERT_EQ(anim_layer_queue_active_count(&state, layer), 1u);
        ASSERT_EQ(state.layers[layer].queued_tail_count, 0u);
        ASSERT_FALSE(state.layers[layer].queued_transition_active);
        ASSERT_FLOAT_EQ(state.layers[layer].queued_time, 0.0f, 0.0f);
        ASSERT_FLOAT_EQ(state.layers[layer].queued_transition_priority, 0.0f, 0.0f);
        ASSERT_FLOAT_EQ(state.layers[layer].queued_transition_weight, 0.0f, 0.0f);
        ASSERT_FLOAT_EQ(state.layers[layer].queued_transition_time, 0.0f, 0.0f);
        ASSERT_FLOAT_EQ(state.layers[layer].transition_weight, 1.0f, 0.0f);
    }
    anim_blend_evaluate(&state, 0.0f, g_loco_clips, 2u);
    ASSERT_FLOAT_EQ(state.local_positions[0].e[0], 2.625f, 1e-5f);
    anim_blend_state_destroy(&state);
}

TEST_MAIN_BEGIN()
    RUN_TEST(loco_apply_clears_active_transitions);
    RUN_TEST(loco_apply_clears_queued_clips);
    RUN_TEST(loco_blends_walk_and_run);
    RUN_TEST(loco_picks_the_bracketing_pair_of_three_samples);
    RUN_TEST(loco_clamps_below_the_slowest_sample);
    RUN_TEST(loco_writes_only_its_layer_pair);
    RUN_TEST(loco_rejects_bad_speeds_and_configurations);
    RUN_TEST(loco_rejects_a_layer_index_that_wraps);
    RUN_TEST(loco_layers_are_evaluated_into_the_pose);
    RUN_TEST(loco_uses_layers_14_and_15);
TEST_MAIN_END()
