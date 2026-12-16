#pragma once

#include <rhi/rhi.h>

static inline RHIBlendFactor rhi_d3d12_alpha_blend_factor(u32 factor, bool destination) {
    switch (factor) {
    case RHI_BLEND_ZERO:
    case RHI_BLEND_ONE:
    case RHI_BLEND_SRC_ALPHA:
    case RHI_BLEND_ONE_MINUS_SRC_ALPHA:
    case RHI_BLEND_DST_ALPHA:
    case RHI_BLEND_ONE_MINUS_DST_ALPHA:
        return (RHIBlendFactor)factor;
    case RHI_BLEND_SRC_COLOR: return RHI_BLEND_SRC_ALPHA;
    case RHI_BLEND_ONE_MINUS_SRC_COLOR: return RHI_BLEND_ONE_MINUS_SRC_ALPHA;
    case RHI_BLEND_DST_COLOR: return RHI_BLEND_DST_ALPHA;
    case RHI_BLEND_ONE_MINUS_DST_COLOR: return RHI_BLEND_ONE_MINUS_DST_ALPHA;
    default: return destination ? RHI_BLEND_ONE_MINUS_SRC_ALPHA : RHI_BLEND_SRC_ALPHA;
    }
}
