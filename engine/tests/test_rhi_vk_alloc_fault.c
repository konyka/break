/* 真 GPU 分配/映射/等待故障注入。无 Vulkan 构建或无可建窗口/GPU 的环境
 * return 77（注册处 SKIP_RETURN_CODE 77 → CTest 记为跳过而非通过）。 */
#include "engine.h"
#include "rhi/rhi.h"
#include "platform/platform.h"
#include <stdio.h>
#include <stdlib.h>

static void expect_true(int condition, const char *message, int *failures) {
    if (!condition) {
        fprintf(stderr, "%s\n", message);
        ++*failures;
    }
}

int main(void) {
#ifndef ENGINE_VULKAN
    return 77;
#else
    PlatformConfig cfg = { 640u, 480u, "rhi-alloc-fault", NULL, NULL, false, false, false, 0.0f };
    Platform *platform = platform_create(&cfg);
    RHIDevice *dev;
    RHITextureDesc desc = { 256u, 256u, RHI_FORMAT_R8G8B8A8_UNORM, 1u, NULL };
    static u8 texture_data[256u * 256u * 4u];
    u8 initial[4] = {1u, 2u, 3u, 4u};
    RHIBufferDesc buffer_desc = { RHI_BUFFER_USAGE_VERTEX, sizeof(initial), initial };
    RHITexture tex;
    RHITexture recovered;
    RHIBuffer buffer;
    RHIBuffer recovered_buffer;
    u32 w = 0u, h = 0u;
    int failures = 0;
    if (platform == NULL) return 77;
    platform_get_drawable_size(platform, &w, &h);
    dev = rhi_device_create(RHI_BACKEND_VULKAN, platform_surface_native(platform),
                            platform_display_native(platform), w, h);
    if (dev == NULL) { platform_destroy(platform); return 77; }

    rhi_vk_set_alloc_failure_for_test(true);
    tex = rhi_texture_create(dev, &desc);
    rhi_vk_set_alloc_failure_for_test(false);
    expect_true(!rhi_handle_valid(tex), "allocation failure returned a texture", &failures);
    if (rhi_handle_valid(tex)) rhi_texture_destroy(dev, tex);
    recovered = rhi_texture_create(dev, &desc);
    expect_true(rhi_handle_valid(recovered), "texture allocation did not recover", &failures);
    if (rhi_handle_valid(recovered)) rhi_texture_destroy(dev, recovered);

    rhi_vk_set_alloc_failure_after_for_test(1u);
    buffer = rhi_buffer_create(dev, &buffer_desc);
    rhi_vk_set_alloc_failure_after_for_test(UINT32_MAX);
    expect_true(!rhi_handle_valid(buffer), "staging allocation failure returned a buffer", &failures);
    if (rhi_handle_valid(buffer)) rhi_buffer_destroy(dev, buffer);
    recovered_buffer = rhi_buffer_create(dev, &buffer_desc);
    expect_true(rhi_handle_valid(recovered_buffer), "buffer staging allocation did not recover", &failures);
    if (rhi_handle_valid(recovered_buffer)) rhi_buffer_destroy(dev, recovered_buffer);

    buffer_desc.usage = RHI_BUFFER_USAGE_UNIFORM;
    rhi_vk_set_map_failure_for_test(true);
    buffer = rhi_buffer_create(dev, &buffer_desc);
    rhi_vk_set_map_failure_for_test(false);
    expect_true(!rhi_handle_valid(buffer), "persistent map failure returned a buffer", &failures);
    if (rhi_handle_valid(buffer)) rhi_buffer_destroy(dev, buffer);
    recovered_buffer = rhi_buffer_create(dev, &buffer_desc);
    expect_true(rhi_handle_valid(recovered_buffer), "buffer mapping did not recover", &failures);
    if (rhi_handle_valid(recovered_buffer)) rhi_buffer_destroy(dev, recovered_buffer);

    buffer_desc.usage = RHI_BUFFER_USAGE_VERTEX;
    rhi_vk_set_queue_wait_failure_for_test(true);
    buffer = rhi_buffer_create(dev, &buffer_desc);
    rhi_vk_set_queue_wait_failure_for_test(false);
    expect_true(!rhi_handle_valid(buffer), "queue wait failure returned a buffer", &failures);
    if (rhi_handle_valid(buffer)) rhi_buffer_destroy(dev, buffer);
    recovered_buffer = rhi_buffer_create(dev, &buffer_desc);
    expect_true(rhi_handle_valid(recovered_buffer), "buffer queue wait did not recover", &failures);
    if (rhi_handle_valid(recovered_buffer)) rhi_buffer_destroy(dev, recovered_buffer);

    desc.data = texture_data;
    rhi_vk_set_fence_wait_failure_for_test(true);
    tex = rhi_texture_create(dev, &desc);
    rhi_vk_set_fence_wait_failure_for_test(false);
    expect_true(!rhi_handle_valid(tex), "texture fence wait failure returned a texture", &failures);
    if (rhi_handle_valid(tex)) rhi_texture_destroy(dev, tex);
    recovered = rhi_texture_create(dev, &desc);
    expect_true(rhi_handle_valid(recovered), "texture fence wait did not recover", &failures);
    if (rhi_handle_valid(recovered)) rhi_texture_destroy(dev, recovered);

    rhi_device_destroy(dev);
    platform_destroy(platform);
    return failures == 0 ? 0 : 1;
#endif
}
