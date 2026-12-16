/* test_font_gpu.c - the font chain on a real GPU. The reference glyph quads
 * from myui's 8 x 8 bitmap font are composited into an RGBA image on the CPU
 * (font_raster), uploaded as a texture by myui's Break RHI canvas and drawn
 * 1:1 into an offscreen target on the device; the read-back must match the
 * CPU image. Real device (Vulkan or OpenGL, whatever the build links).
 * Skips (77) without a display or device. */

#include "test_framework.h"

#include <engine.h>
#include <platform/platform.h>
#include <rhi/rhi.h>
#include <stdlib.h>
#include <string.h>
#include <ui/font_cache_myui.h>
#include <ui/font_gpu.h>
#include <ui/font_raster.h>

#include "myr/my_vgcanvas.h"
#include "myr/my_vgcanvas_break_rhi.h"

#define W 64u
#define H 32u

static Platform *g_platform;
static RHIDevice *g_dev;

/* "Hi" at (4, 8), 16 px fixed, one texel per pixel, white on black, opaque
 * (the image is composited onto opaque black so the device blend does not
 * matter). */
static void cpu_text(u8 *rgba) {
    static u8 texture[128 * 64];
    static FontCache cache;
    static FontCacheMyui source;
    my_font_t *font = my_font_bitmap_create(NULL);
    FontDesc desc;
    FontLayout layout;
    FontDrawState state;
    FontQuad quads[8];
    FontImage image = {rgba, W, H};
    u32 text[3] = {'H', 'i', 0u};
    u32 count;
    font_cache_myui_init(&source, font, 8);
    (void)font_cache_init(&cache, texture, 128u, 64u, 8u, 4u, font_cache_myui_raster, &source);
    (void)font_cache_precache(&cache, text, NULL);
    font_desc_init(&desc);
    font_layout_init(&layout, 800u, 600u, font_cache_char_width, &cache);
    layout.proportional = false;
    layout.size_in_800x600 = false;
    memset(&state, 0, sizeof(state));
    state.layout = &layout;
    state.effect = &desc.effects[0];
    state.slot = font_cache_slot;
    state.user = &cache;
    state.texture_width = 128u;
    state.texture_height = 64u;
    state.half_pixel_shift_needed = true;
    count = font_draw_string(&state, 4.0f, 8.0f, text, true, quads, 8u);
    for (u32 i = 0u; i < W * H; ++i) {
        rgba[i * 4u + 0u] = rgba[i * 4u + 1u] = rgba[i * 4u + 2u] = 0u;
        rgba[i * 4u + 3u] = 255u;
    }
    font_raster_quads(&image, texture, 128u, 64u, quads, count);
    for (u32 i = 0u; i < W * H; ++i) rgba[i * 4u + 3u] = 255u;
    my_font_destroy(font);
}

TEST(the_font_chain_draws_on_the_device) {
    static u8 cpu[W * H * 4];
    static u8 gpu[W * H * 4];
    RHIOffscreenFBODesc fd;
    RHIOffscreenFBO fbo;
    my_vgcanvas_t *vg;
    RHICmdBuffer *cmd;
    u32 lit = 0u, max_diff = 0u;
    cpu_text(cpu);
    memset(&fd, 0, sizeof(fd));
    fd.width = W;
    fd.height = H;
    fd.color_format = RHI_FORMAT_R8G8B8A8_UNORM;
    fd.sample_count = 1u;
    fbo = rhi_offscreen_fbo_create_desc(g_dev, &fd);
    vg = my_vgcanvas_break_rhi_create(NULL, g_dev, W, H);
    ASSERT_TRUE(rhi_handle_valid(fbo.fb) && vg != NULL);
    cmd = rhi_frame_begin(g_dev);
    ASSERT_NOT_NULL(cmd);
    rhi_offscreen_fbo_set_clear_color(g_dev, &fbo, 0.0f, 0.0f, 0.0f, 1.0f);
    rhi_offscreen_fbo_bind(cmd, &fbo);
    my_vgcanvas_break_rhi_set_target(vg, &fbo);
    my_vgcanvas_break_rhi_set_cmd(vg, cmd);
    (void)my_vgcanvas_begin_frame(vg, NULL);
    (void)my_vgcanvas_set_scale_filter(vg, MY_SCALE_FILTER_NEAREST);
    {
        my_rectf_t dst = {0.0f, 0.0f, (float)W, (float)H};
        ASSERT_EQ(my_vgcanvas_draw_image(vg, cpu, (int32_t)W, (int32_t)H, &dst, NULL), MY_RET_OK);
    }
    (void)my_vgcanvas_end_frame(vg);
    rhi_offscreen_fbo_unbind(cmd, W, H);
    rhi_frame_end(g_dev);
    memset(gpu, 0, sizeof(gpu));
    (void)rhi_texture_read_pixels(g_dev, fbo.color_tex, gpu, sizeof(gpu));
    rhi_present(g_dev);
    my_vgcanvas_break_rhi_set_cmd(vg, NULL);
    my_vgcanvas_destroy(vg);
    rhi_offscreen_fbo_destroy(g_dev, &fbo);
    /* The read-back is bottom row first (the canvas's viewport is the RHI's
     * bottom-left-origin one), so canvas row y is read-back row H - 1 - y. */
    for (u32 y = 0u; y < H; ++y) {
        for (u32 x = 0u; x < W; ++x) {
            const u8 *a = &cpu[(y * W + x) * 4u];
            const u8 *b = &gpu[((H - 1u - y) * W + x) * 4u];
            for (u32 c = 0u; c < 3u; ++c) {
                const u32 d = a[c] > b[c] ? a[c] - b[c] : b[c] - a[c];
                if (d > max_diff) max_diff = d;
            }
            if (a[0] > 128u) lit++;
        }
    }
    printf("  lit=%u max_diff=%u\n", lit, max_diff);
    ASSERT_TRUE(lit >= 20u);
    ASSERT_TRUE(max_diff <= 2u);
}

TEST(direct_font_quads_sample_the_cache_on_gpu) {
    static u8 texture[128 * 64];
    static u8 cpu[W * H * 4];
    static u8 gpu[W * H * 4];
    FontCache cache;
    FontCacheMyui source;
    my_font_t *font = my_font_bitmap_create(NULL);
    FontDesc desc;
    FontLayout layout;
    FontDrawState state;
    FontQuad quads[8];
    u32 text[3] = {'H', 'i', 0u};
    ASSERT_NOT_NULL(font);
    font_cache_myui_init(&source, font, 8);
    ASSERT_TRUE(font_cache_init(&cache, texture, 128u, 64u, 8u, 4u, font_cache_myui_raster,
                                &source));
    ASSERT_EQ(font_cache_precache(&cache, text, NULL), 1);
    font_desc_init(&desc);
    font_layout_init(&layout, 800u, 600u, font_cache_char_width, &cache);
    layout.proportional = false;
    layout.size_in_800x600 = false;
    memset(&state, 0, sizeof(state));
    state.layout = &layout;
    state.effect = &desc.effects[0];
    state.slot = font_cache_slot;
    state.user = &cache;
    state.texture_width = 128u;
    state.texture_height = 64u;
    state.half_pixel_shift_needed = true;
    const u32 count = font_draw_string(&state, 4.0f, 8.0f, text, true, quads, 8u);
    ASSERT_EQ(count, 2u);

    FontGpu renderer;
    ASSERT_TRUE(font_gpu_init(&renderer, g_dev));
    RHIOffscreenFBODesc fd;
    memset(&fd, 0, sizeof(fd));
    fd.width = W;
    fd.height = H;
    fd.color_format = RHI_FORMAT_R8G8B8A8_UNORM;
    fd.sample_count = 1u;
    RHIOffscreenFBO fbo = rhi_offscreen_fbo_create_desc(g_dev, &fd);
    ASSERT_TRUE(rhi_handle_valid(fbo.fb));
    RHICmdBuffer *cmd = rhi_frame_begin(g_dev);
    ASSERT_NOT_NULL(cmd);
    rhi_offscreen_fbo_set_clear_color(g_dev, &fbo, 0.0f, 0.0f, 0.0f, 1.0f);
    rhi_offscreen_fbo_bind(cmd, &fbo);
    ASSERT_TRUE(font_gpu_draw(&renderer, cmd, texture, 128u, 64u, quads, count, W, H));
    rhi_offscreen_fbo_unbind(cmd, W, H);
    rhi_frame_end(g_dev);
    memset(gpu, 0, sizeof(gpu));
    (void)rhi_texture_read_pixels(g_dev, fbo.color_tex, gpu, sizeof(gpu));
    rhi_present(g_dev);
    font_gpu_destroy(&renderer);
    rhi_offscreen_fbo_destroy(g_dev, &fbo);
    my_font_destroy(font);
    cpu_text(cpu);
    u32 lit = 0u, max_diff = 0u;
    for (u32 y = 0u; y < H; ++y) {
        for (u32 x = 0u; x < W; ++x) {
            const u8 *a = &cpu[(y * W + x) * 4u];
            const u8 *b = &gpu[((H - 1u - y) * W + x) * 4u];
            for (u32 c = 0u; c < 3u; ++c) {
                const u32 d = a[c] > b[c] ? a[c] - b[c] : b[c] - a[c];
                if (d > max_diff) max_diff = d;
            }
            if (a[0] > 128u) lit++;
        }
    }
    printf("  direct lit=%u max_diff=%u\n", lit, max_diff);
    ASSERT_TRUE(lit >= 20u);
    ASSERT_TRUE(max_diff <= 2u);
}

int main(void) {
    PlatformConfig pc;
    memset(&pc, 0, sizeof(pc));
    pc.width = W;
    pc.height = W;
    pc.title = "font gpu";
    g_platform = platform_create(&pc);
    if (g_platform == NULL) return 77;
    g_dev = rhi_device_create_compiled(platform_window_native(g_platform),
                                       platform_surface_native(g_platform),
                                       platform_display_native(g_platform), W, W);
    if (g_dev == NULL) {
        platform_destroy(g_platform);
        return 77;
    }
    rhi_set_vsync(g_dev, false);
    printf("=== Running Tests ===\n");
    RUN_TEST(the_font_chain_draws_on_the_device);
    RUN_TEST(direct_font_quads_sample_the_cache_on_gpu);
    rhi_device_destroy(g_dev);
    platform_destroy(g_platform);
    printf("\n=== Results: %d passed, %d failed, %d total ===\n", g_test_pass, g_test_fail,
           g_test_count);
    return g_test_fail > 0 ? 1 : 0;
}
