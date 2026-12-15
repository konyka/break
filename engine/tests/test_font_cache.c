/* test_font_cache.c - the reference font texture slot cache (CFontTexture:
 * Create, CreateSlotList, CreateGradientSlot, PreCacheString, GetLRUSlot,
 * UpdateSlot). A 64 x 32 texture in 4 x 2 cells of 16 x 16. */

#include "test_framework.h"

#include <string.h>
#include <ui/font_cache.h>

typedef struct Raster {
    u8 pixels[4 * 3];
    u32 calls;
    u32 refuse;
} Raster;

/* Every glyph is 4 x 3 with offset (1, -2); 'X' cannot be rendered. */
static bool raster(void *user, u32 ch, FontCacheGlyph *out) {
    Raster *r = (Raster *)user;
    r->calls++;
    if (ch == r->refuse) return false;
    memset(r->pixels, (int)(ch & 0xffu), sizeof(r->pixels));
    out->coverage = r->pixels;
    out->width = 4;
    out->height = 3;
    out->offset_x = 1;
    out->offset_y = -2;
    return true;
}

static void utf32(const char *s, u32 *out) {
    while (*s) *out++ = (u8)*s++;
    *out = 0u;
}

static i32 precache(FontCache *c, const char *s, u32 *updated) {
    u32 t[64];
    utf32(s, t);
    return font_cache_precache(c, t, updated);
}

/* Slot texcoords are the cell origin plus half a texel; slot 0 is the
 * gradient: 14 x 14, row y = y * 255 / 13, never released. */
TEST(slots_and_the_gradient_follow_the_reference) {
    static u8 texture[64 * 32];
    static FontCache cache;
    Raster r = {{0}, 0u, 'X'};
    ASSERT_TRUE(font_cache_init(&cache, texture, 64u, 32u, 4u, 2u, raster, &r));
    ASSERT_EQ(cache.slot_count, 8u);
    ASSERT_EQ(cache.cell_width, 16u);
    ASSERT_FLOAT_EQ(cache.slots[5].u, 16.0f / 64.0f + 0.5f / 64.0f, 1e-7);
    ASSERT_FLOAT_EQ(cache.slots[5].v, 16.0f / 32.0f + 0.5f / 32.0f, 1e-7);
    ASSERT_EQ(cache.slots[0].usage, FONT_CACHE_NOT_REUSABLE);
    ASSERT_EQ(cache.slots[0].width, 14u);
    ASSERT_EQ(texture[0], 0u);
    ASSERT_EQ(texture[3 + 7 * 64], (u8)(7u * 255u / 13u));
    ASSERT_EQ(texture[13 * 64], 255u);
    ASSERT_EQ(texture[14 * 64], 0u);
    ASSERT_FALSE(font_cache_init(&cache, texture, 64u, 32u, 64u, 32u, raster, &r));
}

/* PreCacheString: each call stamps the next usage; a new character takes a
 * free slot (slot 1 first, slot 0 is the gradient) and blits into its cell;
 * a cached one only gets the new stamp. 1 when something was filled, 2 when
 * nothing was. With every slot used, the lowest stamp is replaced; a glyph
 * that cannot be rendered fails the call. */
TEST(precache_fills_and_replaces_least_recently_used) {
    static u8 texture[64 * 32];
    static FontCache cache;
    Raster r = {{0}, 0u, 'X'};
    FontGlyphSlot slot;
    u32 updated = 0u;
    ASSERT_TRUE(font_cache_init(&cache, texture, 64u, 32u, 4u, 2u, raster, &r));
    ASSERT_EQ(precache(&cache, "ab", &updated), 1);
    ASSERT_EQ(updated, 2u);
    ASSERT_EQ(cache.slots[1].codepoint, 'a');
    ASSERT_EQ(cache.slots[2].codepoint, 'b');
    ASSERT_EQ(cache.slots[1].usage, 1u);
    /* 'b' sits in cell (2, 0): pixels at x 32..35, rows 0..2 */
    ASSERT_EQ(texture[32 + 2 * 64], 'b');
    ASSERT_EQ(texture[36 + 2 * 64], 0u);
    ASSERT_EQ(precache(&cache, "a", &updated), 2);
    ASSERT_EQ(updated, 0u);
    ASSERT_EQ(cache.slots[1].usage, 2u);
    ASSERT_EQ(r.calls, 2u);
    /* fill the rest: c..g take slots 3..7 with stamp 3 */
    ASSERT_EQ(precache(&cache, "cdefg", &updated), 1);
    /* 'b' (stamp 1) is now the least recently used: 'h' replaces it */
    ASSERT_EQ(precache(&cache, "h", &updated), 1);
    ASSERT_EQ(cache.slots[2].codepoint, 'h');
    ASSERT_FALSE(font_cache_slot(&cache, 'b', &slot));
    ASSERT_EQ(font_cache_char_width(&cache, 'b'), 0);
    ASSERT_TRUE(font_cache_slot(&cache, 'h', &slot));
    ASSERT_FLOAT_EQ(slot.u, cache.slots[2].u, 0.0);
    ASSERT_EQ(slot.offset_y, -2);
    ASSERT_EQ(font_cache_char_width(&cache, 'h'), 5);
    ASSERT_EQ(precache(&cache, "X", &updated), 0);
}

/* The cache feeds the layout and the quads: a cached glyph draws with its
 * slot texcoords. */
TEST(the_cache_feeds_layout_and_quads) {
    static u8 texture[64 * 32];
    static FontCache cache;
    Raster r = {{0}, 0u, 'X'};
    FontDesc desc;
    FontLayout layout;
    FontDrawState state;
    FontQuad q[4];
    u32 text[4];
    ASSERT_TRUE(font_cache_init(&cache, texture, 64u, 32u, 4u, 2u, raster, &r));
    utf32("a", text);
    ASSERT_EQ(font_cache_precache(&cache, text, NULL), 1);
    font_desc_init(&desc);
    font_layout_init(&layout, 800u, 600u, font_cache_char_width, &cache);
    ASSERT_FLOAT_EQ(font_layout_text_size(&layout, text, true).x, (5.0f + 1.0f) * 0.5f, 1e-6);
    memset(&state, 0, sizeof(state));
    state.layout = &layout;
    state.effect = &desc.effects[0];
    state.slot = font_cache_slot;
    state.user = &cache;
    state.texture_width = 64u;
    state.texture_height = 32u;
    ASSERT_EQ(font_draw_string(&state, 0.0f, 0.0f, text, true, q, 4u), 1u);
    ASSERT_FLOAT_EQ(q[0].u0, cache.slots[1].u - 1.0f / 64.0f, 1e-7);
}

/* A glyph that fails to render leaves its slot free and unfindable, so
 * later lookups do not report a glyph that was never blitted; the free-slot
 * marker codepoint is never a hit and is skipped. */
TEST(a_failed_glyph_does_not_keep_its_slot) {
    static u8 texture[64 * 32];
    static FontCache cache;
    Raster r = {{0}, 0u, 'X'};
    FontGlyphSlot slot;
    u32 text[3] = {FONT_CACHE_NO_CHAR, 'a', 0u};
    ASSERT_TRUE(font_cache_init(&cache, texture, 64u, 32u, 4u, 2u, raster, &r));
    ASSERT_FALSE(font_cache_slot(&cache, FONT_CACHE_NO_CHAR, &slot));
    ASSERT_EQ(font_cache_char_width(&cache, FONT_CACHE_NO_CHAR), 0);
    ASSERT_EQ(precache(&cache, "X", NULL), 0);
    ASSERT_FALSE(font_cache_slot(&cache, 'X', &slot));
    ASSERT_EQ(font_cache_char_width(&cache, 'X'), 0);
    ASSERT_EQ(cache.slots[1].usage, 0u);
    ASSERT_EQ(r.calls, 1u);
    ASSERT_EQ(precache(&cache, "X", NULL), 0);
    ASSERT_EQ(r.calls, 2u);
    ASSERT_EQ(font_cache_precache(&cache, text, NULL), 1);
    ASSERT_EQ(cache.slots[1].codepoint, 'a');
    ASSERT_EQ(cache.slots[2].codepoint, FONT_CACHE_NO_CHAR);
}

/* The 16-bit usage stamp never reaches the gradient's 0xffff or the free 0:
 * the stamps are shifted down first, keeping their order, so the least
 * recently used glyph is still the one replaced and the gradient stays. */
TEST(the_usage_stamp_wraps_without_losing_order) {
    static u8 texture[64 * 32];
    static FontCache cache;
    Raster r = {{0}, 0u, 'X'};
    ASSERT_TRUE(font_cache_init(&cache, texture, 64u, 32u, 4u, 2u, raster, &r));
    ASSERT_EQ(precache(&cache, "abcdefg", NULL), 1);
    cache.usage_stamp = 0xfff0u;
    ASSERT_EQ(precache(&cache, "bcdefg", NULL), 2);
    for (u32 i = 0u; i < 0x0eu; ++i) ASSERT_EQ(precache(&cache, "a", NULL), 2);
    ASSERT_EQ(cache.usage_stamp, 0xffffu);
    ASSERT_EQ(precache(&cache, "a", NULL), 2);
    ASSERT_NEQ(cache.slots[1].usage, FONT_CACHE_NOT_REUSABLE);
    ASSERT_EQ(precache(&cache, "h", NULL), 1);
    ASSERT_NEQ(cache.slots[2].usage, 0u);
    ASSERT_EQ(precache(&cache, "i", NULL), 1);
    ASSERT_EQ(cache.slots[0].usage, FONT_CACHE_NOT_REUSABLE);
    ASSERT_EQ(cache.slots[1].codepoint, 'a');
    ASSERT_EQ(cache.slots[2].codepoint, 'h');
    ASSERT_EQ(cache.slots[3].codepoint, 'i');
}

/* The smallest cells (3 px) give a 1 px gradient, row 0 = 0, without
 * dividing by h - 1 = 0. */
TEST(the_smallest_cells_make_a_one_pixel_gradient) {
    static u8 texture[12 * 6];
    static FontCache cache;
    Raster r = {{0}, 0u, 'X'};
    memset(texture, 0xab, sizeof(texture));
    ASSERT_TRUE(font_cache_init(&cache, texture, 12u, 6u, 4u, 2u, raster, &r));
    ASSERT_EQ(cache.slots[0].width, 1u);
    ASSERT_EQ(cache.slots[0].height, 1u);
    ASSERT_EQ(texture[0], 0u);
}

TEST_MAIN_BEGIN()
    RUN_TEST(slots_and_the_gradient_follow_the_reference);
    RUN_TEST(precache_fills_and_replaces_least_recently_used);
    RUN_TEST(the_cache_feeds_layout_and_quads);
    RUN_TEST(a_failed_glyph_does_not_keep_its_slot);
    RUN_TEST(the_usage_stamp_wraps_without_losing_order);
    RUN_TEST(the_smallest_cells_make_a_one_pixel_gradient);
TEST_MAIN_END()
