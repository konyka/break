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
