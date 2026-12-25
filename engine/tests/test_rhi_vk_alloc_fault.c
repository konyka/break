/* 真 GPU 分配/映射/等待故障注入。无 Vulkan 构建或无可建窗口/GPU 的环境
 * return 77（注册处 SKIP_RETURN_CODE 77 → CTest 记为跳过而非通过）。 */
#include "engine.h"
#include "rhi/rhi.h"
#include "platform/platform.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void expect_true(int condition, const char *message, int *failures) {
    if (!condition) {
        fprintf(stderr, "%s\n", message);
        ++*failures;
    }
}

void rhi_vk_test_resource_counts(u64 *buffers, u64 *memories);

static void expect_counts(const char *label, u64 buffers, u64 memories,
                          u64 expected_buffers, u64 expected_memories,
                          int *failures) {
    if (buffers != expected_buffers || memories != expected_memories) {
        fprintf(stderr,
                "%s: buffers=%llu memories=%llu, expected %llu/%llu\n",
                label, (unsigned long long)buffers,
                (unsigned long long)memories,
                (unsigned long long)expected_buffers,
                (unsigned long long)expected_memories);
        ++*failures;
    }
}

static void expect_readback_map_recovery(RHIDevice *dev, RHITexture tex,
                                         u8 *pixels, usize size,
                                         const u8 *expected,
                                         const char *label, int *failures) {
    u64 before_buffers, before_memories, after_buffers, after_memories;
    char message[160];
    bool ok;
    rhi_vk_test_resource_counts(&before_buffers, &before_memories);
    rhi_vk_set_map_failure_for_test(true);
    ok = rhi_texture_read_pixels(dev, tex, pixels, size);
    rhi_vk_set_map_failure_for_test(false);
    snprintf(message, sizeof(message), "%s map failure returned success", label);
    expect_true(!ok, message, failures);
    rhi_vk_test_resource_counts(&after_buffers, &after_memories);
    snprintf(message, sizeof(message), "%s map failure resource counts", label);
    expect_counts(message, after_buffers, after_memories,
                  before_buffers, before_memories, failures);

    memset(pixels, 0, size);
    ok = rhi_texture_read_pixels(dev, tex, pixels, size);
    snprintf(message, sizeof(message), "%s readback did not recover", label);
    expect_true(ok, message, failures);
    rhi_vk_test_resource_counts(&after_buffers, &after_memories);
    snprintf(message, sizeof(message), "%s recovered resource counts", label);
    expect_counts(message, after_buffers, after_memories,
                  before_buffers, before_memories, failures);
    if (ok) {
        snprintf(message, sizeof(message), "%s recovered pixels differ", label);
        expect_true(memcmp(pixels, expected, size) == 0, message, failures);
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

    {
        u64 before_buffers, before_memories, after_buffers, after_memories;
        rhi_vk_test_resource_counts(&before_buffers, &before_memories);
        rhi_vk_set_bind_image_failure_for_test(true);
        tex = rhi_texture_array_create(dev, 2u, 2u, 2u, RHI_FORMAT_R8G8B8A8_UNORM);
        rhi_vk_set_bind_image_failure_for_test(false);
        expect_true(!rhi_handle_valid(tex), "array bind failure returned a texture", &failures);
        if (rhi_handle_valid(tex)) rhi_texture_destroy(dev, tex);
        rhi_vk_test_resource_counts(&after_buffers, &after_memories);
        expect_counts("array bind failure resource counts", after_buffers, after_memories,
                      before_buffers, before_memories, &failures);
        recovered = rhi_texture_array_create(dev, 2u, 2u, 2u, RHI_FORMAT_R8G8B8A8_UNORM);
        expect_true(rhi_handle_valid(recovered), "texture array bind did not recover", &failures);
        if (rhi_handle_valid(recovered)) rhi_texture_destroy(dev, recovered);
    }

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

    {
        u8 source[2u * 2u * 4u];
        u8 pixels[sizeof(source)];
        RHITextureDesc readback_desc = {
            2u, 2u, RHI_FORMAT_R8G8B8A8_UNORM, 1u, source
        };
        for (u32 i = 0u; i < sizeof(source); ++i)
            source[i] = (u8)(3u + i * 7u);
        tex = rhi_texture_create(dev, &readback_desc);
        expect_true(rhi_handle_valid(tex), "readback texture creation failed", &failures);
        if (rhi_handle_valid(tex)) {
            expect_readback_map_recovery(dev, tex, pixels, sizeof(pixels),
                                         source, "texture", &failures);
            rhi_texture_destroy(dev, tex);
        }
    }

    {
        RHICubemapDesc cube_desc = {0};
        u8 faces[6][4];
        u8 pixels[sizeof(faces)];
        for (u32 face = 0u; face < 6u; ++face) {
            for (u32 i = 0u; i < 4u; ++i)
                faces[face][i] = (u8)(20u + face * 30u + i);
            cube_desc.faces[face] = faces[face];
        }
        cube_desc.size = 1u;
        cube_desc.format = RHI_FORMAT_R8G8B8A8_UNORM;
        RHICubemap cube = rhi_cubemap_create(dev, &cube_desc);
        expect_true(rhi_handle_valid(cube), "readback cubemap creation failed", &failures);
        if (rhi_handle_valid(cube)) {
            expect_readback_map_recovery(dev, cube, pixels, sizeof(pixels),
                                         &faces[0][0], "cubemap", &failures);
            rhi_cubemap_destroy(dev, cube);
        }
    }

    rhi_device_destroy(dev);
    u64 final_buffers, final_memories;
    rhi_vk_test_resource_counts(&final_buffers, &final_memories);
    expect_counts("device destroy resource counts", final_buffers, final_memories,
                  0u, 0u, &failures);
    platform_destroy(platform);
    return failures == 0 ? 0 : 1;
#endif
}
