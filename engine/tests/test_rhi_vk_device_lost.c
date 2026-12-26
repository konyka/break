/* Real-device present failure propagation and lost-device teardown.
 * Return 77 only when no native window/device can be created. */
#include "engine.h"
#include "rhi/rhi.h"
#include "rhi/rhi_native_vulkan.h"
#include "platform/platform.h"
#include <vulkan/vulkan.h>
#include <stdio.h>

void rhi_vk_set_present_result_for_test(i32 result);
void rhi_vk_test_blocking_wait_counts(u64 *device_idle, u64 *fences,
                                      u64 *command_resets);
void rhi_vk_test_resource_counts(u64 *buffers, u64 *memories);

typedef struct {
    u64 idle;
    u64 fences;
    u64 resets;
} WaitCounts;

static void expect_true(int condition, const char *message, int *failures) {
    if (!condition) {
        fprintf(stderr, "%s\n", message);
        ++*failures;
    }
}

static WaitCounts wait_counts(void) {
    WaitCounts counts;
    rhi_vk_test_blocking_wait_counts(&counts.idle, &counts.fences, &counts.resets);
    return counts;
}

static int wait_counts_equal(WaitCounts a, WaitCounts b) {
    return a.idle == b.idle && a.fences == b.fences && a.resets == b.resets;
}

int main(void) {
#ifndef ENGINE_VULKAN
    return 77;
#else
    PlatformConfig cfg = { 64u, 64u, "rhi-device-lost", NULL, NULL, false, false, false, 0.0f };
    Platform *platform = platform_create(&cfg);
    RHIDevice *dev;
    u32 w = 0u, h = 0u;
    int failures = 0;
    if (platform == NULL) return 77;
    platform_get_drawable_size(platform, &w, &h);
    dev = rhi_device_create(RHI_BACKEND_VULKAN, platform_surface_native(platform),
                            platform_display_native(platform), w, h);
    if (dev == NULL) {
        platform_destroy(platform);
        return 77;
    }

    WaitCounts before = wait_counts();
    expect_true(rhi_device_idle(dev), "baseline device idle failed", &failures);
    WaitCounts after = wait_counts();
    expect_true(after.idle == before.idle + 1u,
                "baseline device idle did not reach the Vulkan driver", &failures);

    RHIResult begin_result = RHI_RESULT_ERROR;
    RHICmdBuffer *cmd = rhi_frame_begin_ex(dev, &begin_result);
    expect_true(cmd != NULL && begin_result == RHI_RESULT_OK,
                "baseline frame begin failed", &failures);
    if (cmd == NULL) {
        rhi_device_destroy(dev);
        platform_destroy(platform);
        return 1;
    }
    rhi_cmd_clear_color(cmd, 0.0f, 0.0f, 0.0f, 1.0f);
    RHIResult end_result = rhi_frame_end_ex(dev);
    expect_true(end_result == RHI_RESULT_OK, "baseline frame end failed", &failures);
    if (end_result != RHI_RESULT_OK) {
        rhi_device_destroy(dev);
        platform_destroy(platform);
        return 1;
    }

    rhi_vk_set_present_result_for_test(-4);
    RHIResult present_result = rhi_present_ex(dev);
    rhi_vk_set_present_result_for_test(0);
    expect_true(present_result == RHI_RESULT_DEVICE_LOST,
                "present DEVICE_LOST was not propagated", &failures);
    expect_true(rhi_device_lost(dev), "present DEVICE_LOST was not latched", &failures);

    before = wait_counts();
    expect_true(!rhi_device_idle(dev), "lost device idle returned success", &failures);
    after = wait_counts();
    expect_true(wait_counts_equal(before, after),
                "lost device idle issued another blocking call", &failures);

    RHINativeDevice native;
    if (!rhi_device_get_native_device(dev, &native)) {
        expect_true(0, "native Vulkan device was unavailable", &failures);
    } else {
        VkResult drain = vkDeviceWaitIdle((VkDevice)native.device);
        expect_true(drain == VK_SUCCESS, "test GPU drain failed", &failures);
    }

    before = wait_counts();
    rhi_device_destroy(dev);
    after = wait_counts();
    if (!wait_counts_equal(before, after)) {
        fprintf(stderr,
                "lost-device destroy calls: idle %llu -> %llu, fences %llu -> %llu, resets %llu -> %llu\n",
                (unsigned long long)before.idle, (unsigned long long)after.idle,
                (unsigned long long)before.fences, (unsigned long long)after.fences,
                (unsigned long long)before.resets, (unsigned long long)after.resets);
        expect_true(0, "lost-device destroy issued a wait or command reset", &failures);
    }
    u64 buffers = 0u, memories = 0u;
    rhi_vk_test_resource_counts(&buffers, &memories);
    expect_true(buffers == 0u && memories == 0u,
                "lost-device destroy leaked buffer or memory objects", &failures);

    platform_destroy(platform);
    return failures == 0 ? 0 : 1;
#endif
}
