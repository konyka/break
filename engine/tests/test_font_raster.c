/* test_font_raster.c - the font chain end to end on the CPU: myui's 8 x 8
 * bitmap font fills the slot cache, the layout and the reference quads
 * place a glyph, and the software blend draws it into an image. */

#include "test_framework.h"

#include <string.h>
#include <ui/font_cache_myui.h>
#include <ui/font_raster.h>

/* A fixed-width 16 px font with width scale 1 maps one glyph texel to one
 * pixel (scale = size / 16). With the size not in 800 x 600 units and the
 * base at (10, 20), scale 1 is not under 0.9, so the base stays put, and the
 * half texel shift is off. The quad starts at (10 + offset_x, 20 + offset_y)
 * = (10, 20) and is (8 + 1) x (8 + 1) texels: the 8 x 8 glyph plus the
 * padding column and row of the reference texcoords. */
TEST(a_glyph_reaches_the_image_texel_for_texel) {
    static u8 texture[128 * 64];
    static u8 pixels[64 * 64 * 4];
    static FontCache cache;
    static FontCacheMyui source;
    my_font_t *font = my_font_bitmap_create(NULL);
    my_glyph_t glyph;
    FontDesc desc;
    FontLayout layout;
    FontDrawState state;
    FontQuad quads[4];
    FontImage image = {pixels, 64u, 64u};
    u32 text[2] = {'A', 0u};
    u32 drawn = 0u;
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
    ASSERT_EQ(font_draw_string(&state, 10.0f, 20.0f, text, true, quads, 4u), 1u);
    ASSERT_FLOAT_EQ(quads[0].x0, 10.0f, 0.0);
    ASSERT_FLOAT_EQ(quads[0].x1, 19.0f, 0.0);
    memset(pixels, 0, sizeof(pixels));
    font_raster_quads(&image, texture, 128u, 64u, quads, 1u);
    ASSERT_EQ(my_font_get_glyph(font, 'A', 8, &glyph), MY_RET_OK);
    /* The slot origin is the cell plus half a texel and the reference
     * texcoords start one texel before it, so u0 is at texel 15.5 of the
     * cell at 16: pixel x (centre x + 0.5 of 9 over 9 texels) samples texel
     * 16 + x, glyph column x. Pixel 8 samples the cell past the glyph. */
    for (u32 y = 0u; y < 8u; ++y) {
        for (u32 x = 0u; x < 8u; ++x) {
            const u8 want = glyph.bitmap[y * 8u + x];
            const u8 *p = &pixels[((20u + y) * 64u + 10u + x) * 4u];
            ASSERT_EQ(p[3], want);
            ASSERT_EQ(p[0], (u8)((255u * want + 127u) / 255u));
        }
    }
    /* outside the quad nothing is drawn */
    for (u32 i = 0u; i < sizeof(pixels) / 4u; ++i) {
        const u32 x = i % 64u, y = i / 64u;
        if (x >= 10u && x < 19u && y >= 20u && y < 29u) continue;
        if (pixels[i * 4u + 3u] != 0u) drawn++;
    }
    ASSERT_EQ(drawn, 0u);
    my_font_glyph_release(&glyph);
    my_font_destroy(font);
}

/* Additive blending adds to the image; zero / one leaves it. */
TEST(blend_modes) {
    static u8 texture[4] = {255u, 255u, 255u, 255u};
    static u8 pixels[4 * 4 * 4];
    FontImage image = {pixels, 4u, 4u};
    FontQuad q;
    memset(&q, 0, sizeof(q));
    q.x0 = 0.0f;
    q.y0 = 0.0f;
    q.x1 = 4.0f;
    q.y1 = 4.0f;
    q.u1 = 1.0f;
    q.v1 = 1.0f;
    q.r = 100u;
    q.a = 255u;
    q.blend_src = FONT_BLSRC_SRCALPHA;
    q.blend_dst = FONT_BLDST_ONE;
    memset(pixels, 50, sizeof(pixels));
    font_raster_quads(&image, texture, 2u, 2u, &q, 1u);
    ASSERT_EQ(pixels[0], 150u);
    q.blend_src = FONT_BLSRC_ZERO;
    font_raster_quads(&image, texture, 2u, 2u, &q, 1u);
    ASSERT_EQ(pixels[0], 150u);
    q.blend_dst = FONT_BLDST_SRCCOL;
    q.blend_src = FONT_BLSRC_DSTCOL;
    font_raster_quads(&image, texture, 2u, 2u, &q, 1u);
    ASSERT_EQ(pixels[0], 118u);
    /* a full-coverage quad covers exactly the pixels whose centres are in
     * [x0, x1): x 1..2 for [0.6, 3.4) */
    memset(pixels, 0, sizeof(pixels));
    q.x0 = 0.6f;
    q.x1 = 3.4f;
    q.y0 = 0.0f;
    q.y1 = 1.0f;
    q.blend_src = FONT_BLSRC_ONE;
    q.blend_dst = FONT_BLDST_ZERO;
    font_raster_quads(&image, texture, 2u, 2u, &q, 1u);
    ASSERT_EQ(pixels[0 * 4], 0u);
    ASSERT_EQ(pixels[1 * 4], 100u);
    ASSERT_EQ(pixels[2 * 4], 100u);
    ASSERT_EQ(pixels[3 * 4], 0u);
    ASSERT_EQ(pixels[(4 + 1) * 4], 0u);
}

/* Coordinates far outside the i32 range clamp to the image and texture
 * instead of overflowing the integer conversion. */
TEST(huge_coordinates_clamp) {
    static u8 texture[4] = {255u, 255u, 255u, 255u};
    static u8 pixels[4 * 4 * 4];
    FontImage image = {pixels, 4u, 4u};
    FontQuad q;
    memset(&q, 0, sizeof(q));
    memset(pixels, 0, sizeof(pixels));
    q.x0 = -1e30f;
    q.y0 = -1e30f;
    q.x1 = 1e30f;
    q.y1 = 1e30f;
    q.u0 = -1e30f;
    q.v0 = -1e30f;
    q.u1 = 1e30f;
    q.v1 = 1e30f;
    q.r = 100u;
    q.a = 255u;
    q.blend_src = FONT_BLSRC_ONE;
    q.blend_dst = FONT_BLDST_ZERO;
    font_raster_quads(&image, texture, 2u, 2u, &q, 1u);
    ASSERT_EQ(pixels[0], 100u);
    ASSERT_EQ(pixels[(4u * 4u - 1u) * 4u], 100u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(a_glyph_reaches_the_image_texel_for_texel);
    RUN_TEST(blend_modes);
    RUN_TEST(huge_coordinates_clamp);
TEST_MAIN_END()
