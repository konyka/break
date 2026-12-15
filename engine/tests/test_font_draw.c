/* test_font_draw.c - the reference glyph quads (SFontRenderContext::
 * RT_DrawStringW). Font 16 x 16 px, proportional, 800 x 600, cache texture
 * 512 x 512; every glyph is 7 x 9 px in its slot at (u, v) = (0.25, 0.5)
 * with offset (1, 2). Then scale = (16/32, 16/32) = 0.5, the advance is
 * (8 + 1) * 0.5 = 4.5 and the quad is (7 + 1) * 0.5 = 4 wide and
 * (9 + 1) * 0.5 = 5 high; the proportional offset x is dropped, y is
 * 2 * 0.5 = 1. A scale under 0.9 adds 0.5 to the base x and 0.25 to the
 * base y; the half texel shift adds 0.5. */

#include "test_framework.h"

#include <string.h>
#include <ui/font_draw.h>

static bool slot_7x9(void *user, u32 ch, FontGlyphSlot *out) {
    (void)user;
    if (ch == 'Z') return false;
    out->found = true;
    out->u = 0.25f;
    out->v = 0.5f;
    out->width = 7;
    out->height = 9;
    out->offset_x = 1;
    out->offset_y = 2;
    return true;
}

/* GetCharacterWidth for the same cache: the slot width + 1. */
static i32 width_7(void *user, u32 ch) {
    (void)user;
    return ch == 'Z' ? 0 : 8;
}

static void utf32(const char *s, u32 *out) {
    while (*s) *out++ = (u8)*s++;
    *out = 0u;
}

static void setup(FontDesc *desc, FontLayout *layout, FontDrawState *state) {
    font_desc_init(desc);
    font_layout_init(layout, 800u, 600u, width_7, NULL);
    memset(state, 0, sizeof(*state));
    state->layout = layout;
    state->effect = &desc->effects[0];
    state->slot = slot_7x9;
    state->texture_width = 512u;
    state->texture_height = 512u;
}

static u32 draw(const FontDrawState *s, f32 x, f32 y, const char *text, FontQuad *q, u32 cap) {
    u32 t[256];
    utf32(text, t);
    return font_draw_string(s, x, y, t, true, q, cap);
}

TEST(glyph_quads_follow_the_reference_metrics) {
    FontDesc desc;
    FontLayout layout;
    FontDrawState s;
    FontQuad q[8];
    setup(&desc, &layout, &s);
    ASSERT_EQ(draw(&s, 10.7f, 20.2f, "ab", q, 8u), 2u);
    /* base floor(10.7) + 0.5 = 10.5, floor(20.2) + 0.25 = 20.25 */
    ASSERT_FLOAT_EQ(q[0].x0, 10.5f + 0.5f, 1e-5);
    ASSERT_FLOAT_EQ(q[0].y0, 20.25f + 1.0f + 0.5f, 1e-5);
    ASSERT_FLOAT_EQ(q[0].x1, 10.5f + 4.0f + 0.5f, 1e-5);
    ASSERT_FLOAT_EQ(q[0].y1, 20.25f + 1.0f + 5.0f + 0.5f, 1e-5);
    ASSERT_FLOAT_EQ(q[1].x0, 10.5f + 4.5f + 0.5f, 1e-5);
    /* texcoords: one texel of padding before, the glyph size after */
    ASSERT_FLOAT_EQ(q[0].u0, 0.25f - 1.0f / 512.0f, 1e-7);
    ASSERT_FLOAT_EQ(q[0].v0, 0.5f - 1.0f / 512.0f, 1e-7);
    ASSERT_FLOAT_EQ(q[0].u1, 0.25f + 7.0f / 512.0f, 1e-7);
    ASSERT_FLOAT_EQ(q[0].v1, 0.5f + 9.0f / 512.0f, 1e-7);
    ASSERT_EQ(q[0].a, 255u);
    ASSERT_EQ(q[0].blend_src, FONT_BLSRC_SRCALPHA);
    /* the half pixel shift is off when the renderer says it is needed */
    s.half_pixel_shift_needed = true;
    ASSERT_EQ(draw(&s, 10.7f, 20.2f, "a", q, 8u), 1u);
    ASSERT_FLOAT_EQ(q[0].x0, 10.5f, 1e-5);
    /* an uncached glyph draws a degenerate quad and advances by 1 * 0.5 */
    ASSERT_EQ(draw(&s, 0.0f, 0.0f, "Za", q, 8u), 2u);
    ASSERT_FLOAT_EQ(q[0].x1 - q[0].x0, 0.0f, 0.0);
    ASSERT_FLOAT_EQ(q[1].x0, 0.5f + 0.5f, 1e-5);
}

/* Passes draw last first, each from its own offset; the first two passes'
 * colours are used (pass 2 and later use pass 1's). Pass 0's alpha is the
 * colour alpha in full; earlier-drawn passes are scaled by pass 0's alpha
 * (+1 above 128). $N recolours only pass 0, keeping its alpha; $O restores
 * it; $$ draws a '$'; any other $x draws the '$' too. */
TEST(passes_colours_and_colour_codes) {
    FontDesc desc;
    FontLayout layout;
    FontDrawState s;
    FontQuad q[16];
    setup(&desc, &layout, &s);
    desc.effects[0].pass_count = 2u;
    desc.effects[0].passes[0].r = 10;
    desc.effects[0].passes[0].a = 200;
    desc.effects[0].passes[1] = desc.effects[0].passes[0];
    desc.effects[0].passes[1].r = 20;
    desc.effects[0].passes[1].a = 255;
    desc.effects[0].passes[1].offset.x = 2.0f;
    ASSERT_EQ(draw(&s, 0.0f, 0.0f, "a$4b$Oc", q, 16u), 6u);
    /* pass 1 first: offset 2, alpha 255 * 201 >> 8 = 200 (199 without the
     * +1 above 128), codes ignored */
    ASSERT_EQ(q[0].pass, 1u);
    ASSERT_FLOAT_EQ(q[0].x0, 0.5f + 2.0f + 0.5f, 1e-5);
    ASSERT_EQ(q[0].a, 200u);
    ASSERT_EQ(q[1].r, 20u);
    /* pass 0: alpha 200 * 256 >> 8 = 200; $4 (red) on b, $O back on c */
    ASSERT_EQ(q[3].pass, 0u);
    ASSERT_EQ(q[3].a, 200u);
    ASSERT_EQ(q[3].r, 10u);
    ASSERT_EQ(q[4].r, 0xffu);
    ASSERT_EQ(q[4].g, 0u);
    ASSERT_EQ(q[4].a, 200u);
    ASSERT_EQ(q[5].r, 10u);
    desc.effects[0].pass_count = 1u;
    ASSERT_EQ(draw(&s, 0.0f, 0.0f, "$$a$xb", q, 16u), 5u);
}

/* Clipping drops glyphs wholly outside and trims the rest, moving their
 * texcoords; the frame quad is the text size around the unscaled base. */
TEST(clipping_and_frame) {
    FontDesc desc;
    FontLayout layout;
    FontDrawState s;
    FontQuad q[8];
    setup(&desc, &layout, &s);
    s.clip = true;
    s.clip_x = 0.0f;
    s.clip_y = 0.0f;
    s.clip_r = 3.0f;
    s.clip_b = 100.0f;
    /* a at x 0.5..4.5 is trimmed to 0.5..3; b at 5..9 starts past the clip */
    ASSERT_EQ(draw(&s, 0.0f, 0.0f, "ab", q, 8u), 1u);
    ASSERT_FLOAT_EQ(q[0].x1, 3.0f + 0.5f, 1e-5);
    /* u1 moves by tex_w * (3 - (0.5 + width)) / width, width = 8 * 0.5 = 4 */
    {
        const f32 tex_w = 8.0f / 512.0f;
        const f32 want = 0.25f + 7.0f / 512.0f + tex_w * ((3.0f - (0.5f + 4.0f)) / 4.0f);
        ASSERT_FLOAT_EQ(q[0].u1, want, 1e-7);
    }
    s.clip = false;
    s.framed = true;
    s.frame_uv_min.x = 0.1f;
    s.frame_uv_max.y = 0.9f;
    ASSERT_EQ(draw(&s, 100.0f, 50.0f, "ab", q, 8u), 3u);
    ASSERT_TRUE(q[0].frame);
    ASSERT_FLOAT_EQ(q[0].x0, 97.0f, 0.0);
    ASSERT_FLOAT_EQ(q[0].x1, 100.0f + 2.0f * 4.5f + 2.0f, 1e-5);
    ASSERT_FLOAT_EQ(q[0].y1, 50.0f + 16.0f, 0.0);
    ASSERT_EQ(q[0].a, 0xa5u);
    ASSERT_FLOAT_EQ(q[0].v0, 0.9f, 0.0);
    ASSERT_EQ(draw(&s, 0.0f, 0.0f, "ab", q, 2u), 3u);
}

/* A pass count past the fixed passes and a NULL out with room are refused;
 * a NULL out with capacity 0 still counts the quads. */
TEST(bad_effects_and_outputs_are_refused) {
    FontDesc desc;
    FontLayout layout;
    FontDrawState s;
    FontQuad q[4];
    setup(&desc, &layout, &s);
    ASSERT_EQ(draw(&s, 0.0f, 0.0f, "ab", NULL, 0u), 1u);
    ASSERT_EQ(draw(&s, 0.0f, 0.0f, "ab", NULL, 4u), 0u);
    desc.effects[0].pass_count = FONT_LAYOUT_MAX_PASSES + 1u;
    ASSERT_EQ(draw(&s, 0.0f, 0.0f, "ab", q, 4u), 0u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(glyph_quads_follow_the_reference_metrics);
    RUN_TEST(passes_colours_and_colour_codes);
    RUN_TEST(clipping_and_frame);
    RUN_TEST(bad_effects_and_outputs_are_refused);
TEST_MAIN_END()
