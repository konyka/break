#include "test_framework.h"

#include <rhi/rhi_blend.h>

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

TEST_MAIN_BEGIN()
    RUN_TEST(d3d12_alpha_blend_never_uses_color_factors);
TEST_MAIN_END()
