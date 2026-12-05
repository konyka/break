#pragma once
#include <core/types.h>
#include <rhi/rhi.h>

/* Vulkan present 结果的纯逻辑（不包含 <vulkan/vulkan.h>）。VkResult 数值：
 * VK_SUCCESS = 0，VK_TIMEOUT = 2，VK_SUBOPTIMAL_KHR = 1000001003，
 * VK_ERROR_DEVICE_LOST = -4，VK_ERROR_OUT_OF_DATE_KHR = -1000001004；
 * 由 rhi_vk.c 的 _Static_assert 组钉死。 */

static inline RHIResult rhi_vk_present_classify(i32 vk_result) {
    if (vk_result == 0) return RHI_RESULT_OK;
    if (vk_result == -4) return RHI_RESULT_DEVICE_LOST;
    if (vk_result == -1000001004 || vk_result == 1000001003)
        return RHI_RESULT_OUT_OF_DATE;
    return RHI_RESULT_ERROR;
}

static inline bool rhi_vk_present_needs_recreate(i32 vk_result) {
    return vk_result == -1000001004 || vk_result == 1000001003;
}

/* 严重度：OK < OUT_OF_DATE < ERROR < 其他失败（交换链重建失败等） <
 * DEVICE_LOST。同级保留先出现的结果。 */
static inline int rhi_vk_present_severity(RHIResult result) {
    if (result == RHI_RESULT_OK) return 0;
    if (result == RHI_RESULT_OUT_OF_DATE) return 1;
    if (result == RHI_RESULT_ERROR) return 2;
    if (result == RHI_RESULT_DEVICE_LOST) return 4;
    return 3;
}

static inline RHIResult rhi_vk_present_merge(RHIResult current, RHIResult next) {
    return rhi_vk_present_severity(next) > rhi_vk_present_severity(current)
               ? next : current;
}

/* CPU readback 的 fence 等待结果。TIMEOUT 只表示本帧放弃 post，不锁存
 * 设备丢失；DEVICE_LOST 交给调用方锁存。 */
typedef enum {
    RHI_VK_SCREEN_READBACK_OK = 0,
    RHI_VK_SCREEN_READBACK_TIMEOUT,
    RHI_VK_SCREEN_READBACK_DEVICE_LOST,
    RHI_VK_SCREEN_READBACK_FAILED,
} RHIVkScreenReadbackStatus;

static inline RHIVkScreenReadbackStatus rhi_vk_screen_readback_status(i32 vk_result) {
    if (vk_result == 0) return RHI_VK_SCREEN_READBACK_OK;
    if (vk_result == 2) return RHI_VK_SCREEN_READBACK_TIMEOUT;
    if (vk_result == -4) return RHI_VK_SCREEN_READBACK_DEVICE_LOST;
    return RHI_VK_SCREEN_READBACK_FAILED;
}

static inline RHIResult rhi_vk_screen_readback_result(RHIVkScreenReadbackStatus status) {
    if (status == RHI_VK_SCREEN_READBACK_OK) return RHI_RESULT_OK;
    if (status == RHI_VK_SCREEN_READBACK_DEVICE_LOST) return RHI_RESULT_DEVICE_LOST;
    return RHI_RESULT_ERROR;
}

/* swapchain 格式到 Screen 字节序（小端 SCREEN_FORMAT_RGBA8888 = B,G,R,A）。
 * 只接受 8 位四通道 RGBA/BGRA（UNORM/SRGB）：VK_FORMAT_B8G8R8A8_UNORM = 44，
 * _SRGB = 50，VK_FORMAT_R8G8B8A8_UNORM = 37，_SRGB = 43；其余格式拒绝
 * readback。 */
typedef enum {
    RHI_VK_SCREEN_PIXELS_UNSUPPORTED = 0,
    RHI_VK_SCREEN_PIXELS_BGRA,
    RHI_VK_SCREEN_PIXELS_RGBA,
} RHIVkScreenPixelLayout;

static inline RHIVkScreenPixelLayout rhi_vk_screen_pixel_layout(u32 vk_format) {
    if (vk_format == 44u || vk_format == 50u) return RHI_VK_SCREEN_PIXELS_BGRA;
    if (vk_format == 37u || vk_format == 43u) return RHI_VK_SCREEN_PIXELS_RGBA;
    return RHI_VK_SCREEN_PIXELS_UNSUPPORTED;
}

static inline bool rhi_vk_screen_convert_pixels(RHIVkScreenPixelLayout layout,
                                                const u8 *src, u8 *dst, usize count) {
    if (src == NULL || dst == NULL) return false;
    if (layout == RHI_VK_SCREEN_PIXELS_BGRA) {
        for (usize i = 0; i < count * 4u; ++i) dst[i] = src[i];
        return true;
    }
    if (layout != RHI_VK_SCREEN_PIXELS_RGBA) return false;
    for (usize i = 0; i < count; ++i) {
        dst[i * 4u + 0u] = src[i * 4u + 2u];
        dst[i * 4u + 1u] = src[i * 4u + 1u];
        dst[i * 4u + 2u] = src[i * 4u + 0u];
        dst[i * 4u + 3u] = src[i * 4u + 3u];
    }
    return true;
}

/* vkQueuePresentKHR 等待的信号量：本帧 readback 已提交（它消费了 render
 * 信号量）时等该 image 的 readback-done 信号量，否则（未启用、跳过、在提交前
 * 失败）等 render 信号量。两组信号量都按 image_index 一张一个。 */
typedef enum {
    RHI_VK_PRESENT_WAIT_RENDER = 0,
    RHI_VK_PRESENT_WAIT_READBACK,
} RHIVkPresentWaitSource;

static inline RHIVkPresentWaitSource rhi_vk_present_wait_source(bool post_enabled,
                                                                bool readback_submitted) {
    return post_enabled && readback_submitted ? RHI_VK_PRESENT_WAIT_READBACK
                                              : RHI_VK_PRESENT_WAIT_RENDER;
}

static inline u32 rhi_vk_present_wait_index(u32 image_index, u32 semaphore_count) {
    return image_index < semaphore_count ? image_index : UINT32_MAX;
}
