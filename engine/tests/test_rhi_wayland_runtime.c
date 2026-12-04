#include "test_framework.h"

#include "platform/platform.h"
#include "rhi/rhi.h"
#include "rhi/rhi_backend_internal.h"

#include <glad.h>
#include <wayland-client.h>

static bool g_runtime_skip;

static bool wayland_runtime_available(void)
{
    struct wl_display *display = wl_display_connect(NULL);
    if (display == NULL) return false;
    wl_display_disconnect(display);
    return true;
}

static void runtime_log_device(RHIDevice *device)
{
    RHIDeviceInfo info;
    memset(&info, 0, sizeof(info));
    (void)rhi_device_get_info(device, &info);
    printf("GPU RUNTIME backend=opengl device=%s\n", info.device_name);
}

TEST(wayland_egl_damage_frame_lifecycle)
{
    const PlatformConfig config = {.width = 320, .height = 240, .title = "Break EGL damage runtime"};
    Platform *platform = platform_create(&config);
    RHIDevice *device = NULL;
    RHICapabilities capabilities;
    RHIPresentRect damage = {0, 0, 32u, 24u};
    u32 drawable_width = 0u;
    u32 drawable_height = 0u;
    u32 frame;

    if (platform == NULL) {
        printf("  FAIL: platform_create returned NULL\n");
        g_test_fail++;
        return;
    }
    platform_get_drawable_size(platform, &drawable_width, &drawable_height);
    device = rhi_device_create(RHI_BACKEND_OPENGL,
                                platform_window_native(platform),
                                platform_display_native(platform),
                                drawable_width, drawable_height);
    if (device == NULL) {
        printf("UNAVAILABLE backend=opengl reason=device-create\n");
        g_runtime_skip = true;
        platform_destroy(platform);
        return;
    }
    runtime_log_device(device);
    rhi_set_vsync(device, false);
    if (!rhi_device_get_capabilities(device, &capabilities)) {
        printf("  FAIL: EGL capabilities query failed\n");
        g_test_fail++;
    } else {
        if (capabilities.present_target_preserved &&
            (!capabilities.present_damage_supported ||
             !capabilities.present_buffer_age_supported)) {
            printf("  FAIL: EGL retained-present capability is incomplete\n");
            g_test_fail++;
        }
        for (frame = 0u; frame < 3u; ++frame) {
            RHIPresentRect effective[RHI_MAX_PRESENT_DAMAGE_RECTS];
            RHICmdBuffer *cmd;
            u32 effective_count = 0u;
            bool partial = false;
            cmd = rhi_frame_begin_damage(device, &damage, 1u, &partial);
            if (cmd == NULL) {
                printf("  FAIL: EGL damage frame begin failed\n");
                g_test_fail++;
                break;
            }
            if (!rhi_frame_get_damage(device, effective,
                                      RHI_MAX_PRESENT_DAMAGE_RECTS,
                                      &effective_count) ||
                effective_count == 0u) {
                printf("  FAIL: EGL effective damage was empty\n");
                g_test_fail++;
            }
            (void)partial;
            rhi_frame_end(device);
            rhi_present(device);
        }
    }
    rhi_device_destroy(device);
    platform_destroy(platform);
}

static bool run_one_frame_to_reclaim_retire_queue(RHIDevice *device)
{
    RHICmdBuffer *cmd = rhi_frame_begin(device);
    if (cmd == NULL) return false;
    rhi_frame_end(device);
    rhi_present(device);
    return true;
}

TEST(wayland_gl_depth_cubemap_destroy_releases_texture)
{
    const PlatformConfig config = {.width = 320, .height = 240,
                                   .title = "Break GL depth cube lifetime runtime"};
    Platform *platform = platform_create(&config);
    RHIDevice *device = NULL;
    u32 drawable_width = 0u, drawable_height = 0u;
    u32 baseline_usage = 0u;
    u32 create_failures = 0u, slot_failures = 0u;
    u32 create_name_failures = 0u, retire_frame_failures = 0u;
    u32 live_after_destroy = 0u, handle_clear_failures = 0u;
    u32 usage_failures = 0u;
    u32 iteration;
    bool baseline_valid;

    if (platform == NULL) {
        printf("  FAIL: platform_create returned NULL\n");
        g_test_fail++;
        return;
    }
    platform_get_drawable_size(platform, &drawable_width, &drawable_height);
    device = rhi_device_create(RHI_BACKEND_OPENGL,
                                platform_window_native(platform),
                                platform_display_native(platform),
                                drawable_width, drawable_height);
    if (device == NULL) {
        printf("UNAVAILABLE backend=opengl reason=device-create\n");
        g_runtime_skip = true;
        platform_destroy(platform);
        return;
    }
    runtime_log_device(device);
    rhi_set_vsync(device, false);
    baseline_valid = rhi_device_resource_usage(device, &baseline_usage, NULL);
    if (!baseline_valid) {
        rhi_device_destroy(device);
        platform_destroy(platform);
    }
    ASSERT_TRUE(baseline_valid);

    for (iteration = 0u; iteration < 32u; ++iteration) {
        RHICubemapDepthFBO fbo = rhi_cubemap_depth_fbo_create(device, 16u);
        RHICubemapDepthFBO zero_fbo;
        RHIResourceSlot depth_slot;
        GLuint depth_name = 0u;
        GLboolean alive_at_create = GL_FALSE;
        GLboolean alive_after_retire = GL_FALSE;
        u32 used = 0u;
        bool frame_ran;

        memset(&zero_fbo, 0, sizeof(zero_fbo));
        memset(&depth_slot, 0, sizeof(depth_slot));
        if (!rhi_handle_valid(fbo.fb) || !rhi_handle_valid(fbo.depth_tex) ||
            fbo.depth_tex.index >= RHI_MAX_RESOURCES) {
            create_failures++;
        } else {
            depth_slot = device->slots[fbo.depth_tex.index];
            if (depth_slot.ptr == NULL || depth_slot.type != RHI_RES_CUBEMAP) {
                slot_failures++;
            } else {
                memcpy(&depth_name, depth_slot.ptr, sizeof(depth_name));
                alive_at_create = glIsTexture(depth_name);
                if (alive_at_create != GL_TRUE) create_name_failures++;
            }
        }

        rhi_cubemap_depth_fbo_destroy(device, &fbo);
        frame_ran = run_one_frame_to_reclaim_retire_queue(device);
        if (!frame_ran) retire_frame_failures++;
        if (depth_name != 0u) {
            alive_after_retire = glIsTexture(depth_name);
            if (alive_after_retire != GL_FALSE) {
                live_after_destroy++;
                printf("  depth cubemap iteration %u leaked GL texture %u\n",
                       iteration, (unsigned)depth_name);
                glDeleteTextures(1, &depth_name);
                free(depth_slot.ptr);
            }
        }
        if (memcmp(&fbo, &zero_fbo, sizeof(fbo)) != 0) handle_clear_failures++;
        if (!rhi_device_resource_usage(device, &used, NULL) || used != baseline_usage) {
            usage_failures++;
        }
    }

    rhi_device_destroy(device);
    platform_destroy(platform);

    ASSERT_EQ(create_failures, 0u);
    ASSERT_EQ(slot_failures, 0u);
    ASSERT_EQ(create_name_failures, 0u);
    ASSERT_EQ(retire_frame_failures, 0u);
    ASSERT_EQ(live_after_destroy, 0u);
    ASSERT_EQ(handle_clear_failures, 0u);
    ASSERT_EQ(usage_failures, 0u);
}

TEST(wayland_gl_f16_cubemap_roundtrip)
{
    /* R696: the R624/R625 color-cube byte contract on the GL backend —
     * RGBA16F faces upload natively at create and read back face-major
     * mip 0 byte-exactly (8B/px f16 quads). */
    const PlatformConfig config = {.width = 320, .height = 240, .title = "Break GL f16 cube runtime"};
    Platform *platform = platform_create(&config);
    RHIDevice *device = NULL;
    RHICubemapDesc desc;
    RHICubemap cm;
    /* 4x4 RGBA f16 quads per face; the face index encodes into the R
     * channel's f16 bit pattern so faces never alias. */
    static u16 faces[6][4u * 4u * 4u];
    static u16 readback[6][4u * 4u * 4u];
    u32 drawable_width = 0u, drawable_height = 0u;
    int f, i;

    if (platform == NULL) {
        printf("  FAIL: platform_create returned NULL\n");
        g_test_fail++;
        return;
    }
    platform_get_drawable_size(platform, &drawable_width, &drawable_height);
    device = rhi_device_create(RHI_BACKEND_OPENGL,
                                platform_window_native(platform),
                                platform_display_native(platform),
                                drawable_width, drawable_height);
    if (device == NULL) {
        printf("UNAVAILABLE backend=opengl reason=device-create\n");
        g_runtime_skip = true;
        platform_destroy(platform);
        return;
    }
    runtime_log_device(device);
    for (f = 0; f < 6; ++f) {
        for (i = 0; i < 4 * 4 * 4; i += 4) {
            faces[f][i + 0u] = (u16)(0x3C00u + (u16)f); /* R: 1.0h + face */
            faces[f][i + 1u] = 0x3800u;                 /* G: 0.5h */
            faces[f][i + 2u] = 0x4000u;                 /* B: 2.0h */
            faces[f][i + 3u] = 0x3C00u;                 /* A: 1.0h */
        }
    }
    memset(&desc, 0, sizeof(desc));
    desc.size = 4u;
    for (f = 0; f < 6; ++f) {
        desc.faces[f] = faces[f];
    }
    desc.format = RHI_FORMAT_R16G16B16A16_SFLOAT;
    desc.mip_levels = 1u;
    cm = rhi_cubemap_create(device, &desc);
    if (!rhi_handle_valid(cm)) {
        printf("  FAIL: GL f16 cubemap create failed\n");
        g_test_fail++;
        rhi_device_destroy(device);
        platform_destroy(platform);
        return;
    }
    if (!rhi_texture_read_pixels(device, cm, readback, sizeof(readback))) {
        printf("  FAIL: GL f16 cubemap readback failed\n");
        g_test_fail++;
    } else {
        for (f = 0; f < 6; ++f) {
            if (memcmp(readback[f], faces[f], sizeof(faces[f])) != 0) {
                printf("  FAIL: GL f16 cubemap face %d bytes differ\n", f);
                g_test_fail++;
                break;
            }
        }
    }
    rhi_cubemap_destroy(device, cm);
    rhi_device_destroy(device);
    platform_destroy(platform);
}

int main(void)
{
    if (!wayland_runtime_available()) {
        printf("UNAVAILABLE backend=opengl reason=no-wayland-compositor\n");
        return 77;
    }
    printf("=== Running Tests ===\n");
    RUN_TEST(wayland_egl_damage_frame_lifecycle);
    RUN_TEST(wayland_gl_depth_cubemap_destroy_releases_texture);
    RUN_TEST(wayland_gl_f16_cubemap_roundtrip);
    printf("\n=== Results: %d passed, %d failed, %d total ===\n",
           g_test_pass, g_test_fail, g_test_count);
    if (g_runtime_skip && g_test_fail == 0) {
        printf("UNAVAILABLE backend=opengl reason=runtime-incomplete\n");
        return 77;
    }
    if (g_test_fail == 0) {
        printf("PASS backend=opengl tests=%d\n", g_test_count);
    }
    return g_test_fail > 0 ? 1 : 0;
}
