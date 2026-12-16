/* test_font_gpu.c - CPU-composited and direct glyph paths on a real GPU.
 * The direct path samples the font cache, preserves per-call inputs and
 * covers every blend pair; readback is compared with the CPU raster.
 * Real device (Vulkan or OpenGL, whatever the build selects).
 * Skips (77) without a display or device. */

#include "test_framework.h"

#include <engine.h>
#include <float.h>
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

static u32 blend_case_max_diff(FontGpu *renderer, i32 src, i32 dst) {
    static u8 cpu[W * H * 4];
    static u8 gpu[W * H * 4];
    const u8 coverage = 128u;
    for (u32 i = 0u; i < W * H; ++i) {
        cpu[i * 4u + 0u] = 20u;
        cpu[i * 4u + 1u] = 40u;
        cpu[i * 4u + 2u] = 60u;
        cpu[i * 4u + 3u] = 80u;
    }
    FontQuad quad;
    memset(&quad, 0, sizeof(quad));
    quad.x0 = 1.0f;
    quad.y0 = 2.0f;
    quad.x1 = 9.0f;
    quad.y1 = 10.0f;
    quad.u1 = 1.0f;
    quad.v1 = 1.0f;
    quad.r = 200u;
    quad.g = 150u;
    quad.b = 100u;
    quad.a = 128u;
    quad.blend_src = src;
    quad.blend_dst = dst;
    FontImage image = {cpu, W, H};
    font_raster_quads(&image, &coverage, 1u, 1u, &quad, 1u);

    RHIOffscreenFBODesc fd;
    memset(&fd, 0, sizeof(fd));
    fd.width = W;
    fd.height = H;
    fd.color_format = RHI_FORMAT_R8G8B8A8_UNORM;
    fd.sample_count = 1u;
    RHIOffscreenFBO fbo = rhi_offscreen_fbo_create_desc(g_dev, &fd);
    if (!rhi_handle_valid(fbo.fb)) return UINT32_MAX;
    RHICmdBuffer *cmd = rhi_frame_begin(g_dev);
    if (!cmd) {
        rhi_offscreen_fbo_destroy(g_dev, &fbo);
        return UINT32_MAX;
    }
    rhi_offscreen_fbo_set_clear_color(g_dev, &fbo, 20.0f / 255.0f, 40.0f / 255.0f,
                                      60.0f / 255.0f, 80.0f / 255.0f);
    rhi_offscreen_fbo_bind(cmd, &fbo);
    const bool ok = font_gpu_draw(renderer, cmd, &coverage, 1u, 1u, &quad, 1u, W, H);
    rhi_offscreen_fbo_unbind(cmd, W, H);
    rhi_frame_end(g_dev);
    memset(gpu, 0, sizeof(gpu));
    (void)rhi_texture_read_pixels(g_dev, fbo.color_tex, gpu, sizeof(gpu));
    rhi_present(g_dev);
    rhi_offscreen_fbo_destroy(g_dev, &fbo);
    if (!ok) return UINT32_MAX;
    u32 max_diff = 0u;
    for (u32 y = 0u; y < H; ++y) {
        for (u32 x = 0u; x < W; ++x) {
            const u8 *a = &cpu[(y * W + x) * 4u];
            const u8 *b = &gpu[((H - 1u - y) * W + x) * 4u];
            for (u32 c = 0u; c < 4u; ++c) {
                const u32 d = a[c] > b[c] ? a[c] - b[c] : b[c] - a[c];
                if (d > max_diff) max_diff = d;
            }
        }
    }
    return max_diff;
}

TEST(font_gpu_supports_all_pass_blend_factors) {
    FontGpu renderer;
    ASSERT_TRUE(font_gpu_init(&renderer, g_dev));
    for (i32 src = FONT_BLSRC_ZERO; src <= FONT_BLSRC_ONEMINUSDSTALPHA; ++src) {
        for (i32 dst = FONT_BLDST_ZERO; dst <= FONT_BLDST_ONEMINUSDSTALPHA; dst += 0x10) {
            const u32 diff = blend_case_max_diff(&renderer, src, dst);
            if (diff > 2u) printf("  blend src=0x%x dst=0x%x diff=%u\n", src, dst, diff);
            ASSERT_TRUE(diff <= 2u);
        }
    }
    font_gpu_destroy(&renderer);
}

static u32 rgba_max_diff_flipped(const u8 *expected, const u8 *actual) {
    u32 max_diff = 0u;
    for (u32 y = 0u; y < H; ++y) {
        for (u32 x = 0u; x < W; ++x) {
            const u8 *a = &expected[(y * W + x) * 4u];
            const u8 *b = &actual[((H - 1u - y) * W + x) * 4u];
            for (u32 c = 0u; c < 4u; ++c) {
                const u32 d = a[c] > b[c] ? a[c] - b[c] : b[c] - a[c];
                if (d > max_diff) max_diff = d;
            }
        }
    }
    return max_diff;
}

TEST(font_gpu_two_calls_preserve_immutable_inputs) {
    static u8 expected[W * H * 4];
    static u8 actual[W * H * 4];
    const u8 first_coverage = 128u, second_coverage = 64u;
    FontQuad first, second;
    memset(&first, 0, sizeof(first));
    second = first;
    first.x0 = second.x0 = 1.0f;
    first.y0 = second.y0 = 2.0f;
    first.x1 = second.x1 = 9.0f;
    first.y1 = second.y1 = 10.0f;
    first.u1 = second.u1 = 1.0f;
    first.v1 = second.v1 = 1.0f;
    first.r = 200u;
    first.g = 150u;
    first.b = 100u;
    first.a = 128u;
    second.r = 50u;
    second.g = 75u;
    second.b = 100u;
    second.a = 64u;
    first.blend_src = second.blend_src = FONT_BLSRC_SRCALPHA;
    first.blend_dst = second.blend_dst = FONT_BLDST_ONEMINUSSRCALPHA;
    memset(expected, 0, sizeof(expected));
    FontImage image = {expected, W, H};
    font_raster_quads(&image, &first_coverage, 1u, 1u, &first, 1u);
    font_raster_quads(&image, &second_coverage, 1u, 1u, &second, 1u);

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
    rhi_offscreen_fbo_set_clear_color(g_dev, &fbo, 0.0f, 0.0f, 0.0f, 0.0f);
    rhi_offscreen_fbo_bind(cmd, &fbo);
    ASSERT_TRUE(font_gpu_draw(&renderer, cmd, &first_coverage, 1u, 1u, &first, 1u, W, H));
    ASSERT_TRUE(font_gpu_draw(&renderer, cmd, &second_coverage, 1u, 1u, &second, 1u, W, H));
    rhi_offscreen_fbo_unbind(cmd, W, H);
    rhi_frame_end(g_dev);
    (void)rhi_texture_read_pixels(g_dev, fbo.color_tex, actual, sizeof(actual));
    rhi_present(g_dev);
    rhi_offscreen_fbo_destroy(g_dev, &fbo);
    font_gpu_destroy(&renderer);
    const u32 diff = rgba_max_diff_flipped(expected, actual);
    printf("  two calls max_diff=%u\n", diff);
    ASSERT_TRUE(diff <= 2u);
}

TEST(font_gpu_frames_preserve_immutable_inputs) {
    static u8 expected_a[W * H * 4], expected_b[W * H * 4];
    static u8 actual_a[W * H * 4], actual_b[W * H * 4];
    FontQuad quad;
    memset(&quad, 0, sizeof(quad));
    quad.x0 = 1.0f;
    quad.y0 = 2.0f;
    quad.x1 = 9.0f;
    quad.y1 = 10.0f;
    quad.u1 = 1.0f;
    quad.v1 = 1.0f;
    quad.r = 200u;
    quad.g = 150u;
    quad.b = 100u;
    quad.a = 255u;
    quad.blend_src = FONT_BLSRC_ONE;
    quad.blend_dst = FONT_BLDST_ZERO;
    const u8 first_coverage = 255u, second_coverage = 0u;
    memset(expected_a, 0, sizeof(expected_a));
    memset(expected_b, 0, sizeof(expected_b));
    FontImage first_image = {expected_a, W, H};
    FontImage second_image = {expected_b, W, H};
    font_raster_quads(&first_image, &first_coverage, 1u, 1u, &quad, 1u);
    quad.r = 50u;
    quad.g = 75u;
    font_raster_quads(&second_image, &second_coverage, 1u, 1u, &quad, 1u);
    quad.r = 200u;
    quad.g = 150u;

    FontGpu renderer;
    ASSERT_TRUE(font_gpu_init(&renderer, g_dev));
    RHIOffscreenFBODesc fd;
    memset(&fd, 0, sizeof(fd));
    fd.width = W;
    fd.height = H;
    fd.color_format = RHI_FORMAT_R8G8B8A8_UNORM;
    fd.sample_count = 1u;
    RHIOffscreenFBO first_fbo = rhi_offscreen_fbo_create_desc(g_dev, &fd);
    RHIOffscreenFBO second_fbo = rhi_offscreen_fbo_create_desc(g_dev, &fd);
    ASSERT_TRUE(rhi_handle_valid(first_fbo.fb) && rhi_handle_valid(second_fbo.fb));
    RHICmdBuffer *cmd = rhi_frame_begin(g_dev);
    ASSERT_NOT_NULL(cmd);
    rhi_offscreen_fbo_set_clear_color(g_dev, &first_fbo, 0.0f, 0.0f, 0.0f, 0.0f);
    rhi_offscreen_fbo_bind(cmd, &first_fbo);
    ASSERT_TRUE(font_gpu_draw(&renderer, cmd, &first_coverage, 1u, 1u, &quad, 1u, W, H));
    rhi_offscreen_fbo_unbind(cmd, W, H);
    rhi_frame_end(g_dev);
    rhi_present(g_dev);
    quad.r = 50u;
    quad.g = 75u;
    cmd = rhi_frame_begin(g_dev);
    ASSERT_NOT_NULL(cmd);
    rhi_offscreen_fbo_set_clear_color(g_dev, &second_fbo, 0.0f, 0.0f, 0.0f, 0.0f);
    rhi_offscreen_fbo_bind(cmd, &second_fbo);
    ASSERT_TRUE(font_gpu_draw(&renderer, cmd, &second_coverage, 1u, 1u, &quad, 1u, W, H));
    rhi_offscreen_fbo_unbind(cmd, W, H);
    rhi_frame_end(g_dev);
    (void)rhi_texture_read_pixels(g_dev, first_fbo.color_tex, actual_a, sizeof(actual_a));
    (void)rhi_texture_read_pixels(g_dev, second_fbo.color_tex, actual_b, sizeof(actual_b));
    rhi_present(g_dev);
    rhi_offscreen_fbo_destroy(g_dev, &first_fbo);
    rhi_offscreen_fbo_destroy(g_dev, &second_fbo);
    font_gpu_destroy(&renderer);
    const u32 first_diff = rgba_max_diff_flipped(expected_a, actual_a);
    const u32 second_diff = rgba_max_diff_flipped(expected_b, actual_b);
    printf("  frames first=%u second=%u\n", first_diff, second_diff);
    ASSERT_TRUE(first_diff <= 2u);
    ASSERT_TRUE(second_diff <= 2u);
}

TEST(font_gpu_destroy_defers_until_frame_end) {
    FontGpu renderer;
    ASSERT_TRUE(font_gpu_init(&renderer, g_dev));
    RHICmdBuffer *cmd = rhi_frame_begin(g_dev);
    ASSERT_NOT_NULL(cmd);
    font_gpu_destroy(&renderer);
    const bool deferred = renderer.device == g_dev && rhi_handle_valid(renderer.sampler);
    rhi_frame_end(g_dev);
    rhi_present(g_dev);
    font_gpu_destroy(&renderer);
    ASSERT_TRUE(deferred);
    ASSERT_TRUE(renderer.device == NULL);
}

TEST(font_gpu_rejects_nonfinite_ndc) {
    FontGpu renderer;
    ASSERT_TRUE(font_gpu_init(&renderer, g_dev));
    FontQuad quad;
    memset(&quad, 0, sizeof(quad));
    quad.x0 = FLT_MAX;
    quad.x1 = FLT_MAX;
    quad.y1 = 1.0f;
    quad.u1 = 1.0f;
    quad.v1 = 1.0f;
    quad.blend_src = FONT_BLSRC_ONE;
    quad.blend_dst = FONT_BLDST_ZERO;
    const u8 coverage = 128u;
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
    rhi_offscreen_fbo_bind(cmd, &fbo);
    ASSERT_FALSE(font_gpu_draw(&renderer, cmd, &coverage, 1u, 0x40000000u, &quad, 1u, 1u, H));
    ASSERT_FALSE(font_gpu_draw(&renderer, cmd, &coverage, 1u, 1u, &quad, 1u, 1u, H));
    rhi_offscreen_fbo_unbind(cmd, W, H);
    rhi_frame_end(g_dev);
    rhi_present(g_dev);
    rhi_offscreen_fbo_destroy(g_dev, &fbo);
    font_gpu_destroy(&renderer);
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
    RUN_TEST(font_gpu_supports_all_pass_blend_factors);
    RUN_TEST(font_gpu_two_calls_preserve_immutable_inputs);
    RUN_TEST(font_gpu_frames_preserve_immutable_inputs);
    RUN_TEST(font_gpu_destroy_defers_until_frame_end);
    RUN_TEST(font_gpu_rejects_nonfinite_ndc);
    rhi_device_destroy(g_dev);
    platform_destroy(g_platform);
    printf("\n=== Results: %d passed, %d failed, %d total ===\n", g_test_pass, g_test_fail,
           g_test_count);
    return g_test_fail > 0 ? 1 : 0;
}
