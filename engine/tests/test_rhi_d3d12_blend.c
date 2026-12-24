#include "test_framework.h"

#if defined(_WIN32)
#include <rhi/rhi_blend.h>
#else
#include "../src/rhi/rhi_d3d12.c"
#endif

TEST(d3d12_alpha_blend_never_uses_color_factors) {
    for (u32 factor = RHI_BLEND_DEFAULT; factor <= RHI_BLEND_ONE_MINUS_DST_COLOR; ++factor) {
        const RHIBlendFactor src = rhi_d3d12_alpha_blend_factor(factor, false);
        const RHIBlendFactor dst = rhi_d3d12_alpha_blend_factor(factor, true);
        ASSERT_TRUE(src != RHI_BLEND_SRC_COLOR && src != RHI_BLEND_DST_COLOR);
        ASSERT_TRUE(dst != RHI_BLEND_SRC_COLOR && dst != RHI_BLEND_DST_COLOR);
    }
    ASSERT_EQ(rhi_d3d12_alpha_blend_factor(RHI_BLEND_SRC_COLOR, false),
              RHI_BLEND_SRC_ALPHA);
    ASSERT_EQ(rhi_d3d12_alpha_blend_factor(RHI_BLEND_ONE_MINUS_SRC_COLOR, false),
              RHI_BLEND_ONE_MINUS_SRC_ALPHA);
    ASSERT_EQ(rhi_d3d12_alpha_blend_factor(RHI_BLEND_DST_COLOR, false),
              RHI_BLEND_DST_ALPHA);
    ASSERT_EQ(rhi_d3d12_alpha_blend_factor(RHI_BLEND_ONE_MINUS_DST_COLOR, false),
              RHI_BLEND_ONE_MINUS_DST_ALPHA);
    ASSERT_EQ(rhi_d3d12_alpha_blend_factor(RHI_BLEND_SRC_COLOR, true),
              RHI_BLEND_SRC_ALPHA);
    ASSERT_EQ(rhi_d3d12_alpha_blend_factor(RHI_BLEND_ONE_MINUS_SRC_COLOR, true),
              RHI_BLEND_ONE_MINUS_SRC_ALPHA);
    ASSERT_EQ(rhi_d3d12_alpha_blend_factor(RHI_BLEND_DST_COLOR, true),
              RHI_BLEND_DST_ALPHA);
    ASSERT_EQ(rhi_d3d12_alpha_blend_factor(RHI_BLEND_ONE_MINUS_DST_COLOR, true),
              RHI_BLEND_ONE_MINUS_DST_ALPHA);
    ASSERT_EQ(rhi_d3d12_alpha_blend_factor(RHI_BLEND_DEFAULT, false),
              RHI_BLEND_SRC_ALPHA);
    ASSERT_EQ(rhi_d3d12_alpha_blend_factor(RHI_BLEND_DEFAULT, true),
              RHI_BLEND_ONE_MINUS_SRC_ALPHA);
}

#if !defined(_WIN32)
TEST(d3d12_swapchain_explicit_viewport_keeps_ndc_up_on_top) {
    f32 top = 0.0f, height = 0.0f;
    rhi_d3d12_explicit_viewport_y(1u, false, 3.0f, 24.0f, &top, &height);
    ASSERT_EQ(top, 3.0f);
    ASSERT_EQ(height, 24.0f);
}

TEST(d3d12_offscreen_and_mrt_explicit_viewports_match_vk_metal) {
    f32 top = 0.0f, height = 0.0f;
    rhi_d3d12_explicit_viewport_y(1u, true, 3.0f, 24.0f, &top, &height);
    ASSERT_EQ(top, 27.0f);
    ASSERT_EQ(height, -24.0f);
    rhi_d3d12_explicit_viewport_y(5u, true, 3.0f, 24.0f, &top, &height);
    ASSERT_EQ(top, 27.0f);
    ASSERT_EQ(height, -24.0f);
}

TEST(d3d12_depth_only_explicit_viewport_keeps_existing_direction) {
    f32 top = 0.0f, height = 0.0f;
    rhi_d3d12_explicit_viewport_y(0u, true, 3.0f, 24.0f, &top, &height);
    ASSERT_EQ(top, 3.0f);
    ASSERT_EQ(height, 24.0f);
}
#endif

TEST_MAIN_BEGIN()
    RUN_TEST(d3d12_alpha_blend_never_uses_color_factors);
#if !defined(_WIN32)
    RUN_TEST(d3d12_swapchain_explicit_viewport_keeps_ndc_up_on_top);
    RUN_TEST(d3d12_offscreen_and_mrt_explicit_viewports_match_vk_metal);
    RUN_TEST(d3d12_depth_only_explicit_viewport_keeps_existing_direction);
#endif
TEST_MAIN_END()
