/* test_font_cache_myui.c - the font slot cache fed by myui's built-in 8 x 8
 * bitmap font. */

#include "test_framework.h"

#include <string.h>
#include <ui/font_cache_myui.h>

/* 'A' at size 8: an 8 x 8 bitmap with the baseline at the cell bottom
 * (bearing_y = ascent = 8), so offset_y is 0. The cell for slot 1 is at
 * x 16..31 of a 64 x 32 texture in 16 x 16 cells; its pixels are the font's
 * bitmap byte for byte. */
TEST(myui_bitmap_glyphs_fill_the_cache) {
    static u8 texture[64 * 32];
    static FontCache cache;
    static FontCacheMyui source;
    my_font_t *font = my_font_bitmap_create(NULL);
    my_glyph_t glyph;
    u32 text[3] = {'A', 'B', 0u};
    FontGlyphSlot slot;
    ASSERT_NOT_NULL(font);
    font_cache_myui_init(&source, font, 8);
    ASSERT_TRUE(font_cache_init(&cache, texture, 64u, 32u, 4u, 2u, font_cache_myui_raster,
                                &source));
    ASSERT_EQ(font_cache_precache(&cache, text, NULL), 1);
    ASSERT_TRUE(font_cache_slot(&cache, 'A', &slot));
    ASSERT_EQ(slot.width, 8);
    ASSERT_EQ(slot.height, 8);
    ASSERT_EQ(slot.offset_x, 0);
    ASSERT_EQ(slot.offset_y, 0);
    ASSERT_EQ(font_cache_char_width(&cache, 'A'), 9);
    ASSERT_EQ(my_font_get_glyph(font, 'A', 8, &glyph), MY_RET_OK);
    for (i32 y = 0; y < 8; ++y) {
        ASSERT_EQ(memcmp(&texture[(u32)y * 64u + 16u], &glyph.bitmap[y * 8], 8u), 0);
    }
    /* 'B' is in the next cell, x 32..39 */
    my_font_glyph_release(&glyph);
    ASSERT_EQ(my_font_get_glyph(font, 'B', 8, &glyph), MY_RET_OK);
    ASSERT_EQ(memcmp(&texture[3u * 64u + 32u], &glyph.bitmap[3 * 8], 8u), 0);
    ASSERT_TRUE(memcmp(&texture[3u * 64u + 32u], &texture[3u * 64u + 16u], 8u) != 0);
    my_font_glyph_release(&glyph);
    my_font_destroy(font);
}

/* A glyph larger than a cell fails the precache, as does a missing font. */
TEST(oversized_and_missing_fonts_fail) {
    static u8 texture[64 * 32];
    static FontCache cache;
    static FontCacheMyui source;
    my_font_t *font = my_font_bitmap_create(NULL);
    u32 text[2] = {'A', 0u};
    FontCacheGlyph glyph;
    ASSERT_NOT_NULL(font);
    font_cache_myui_init(&source, font, 8);
    /* 16 x 8 cells of 4 x 4 cannot hold the 8 x 8 bitmap glyph */
    ASSERT_TRUE(font_cache_init(&cache, texture, 64u, 32u, 16u, 8u, font_cache_myui_raster,
                                &source));
    ASSERT_EQ(font_cache_precache(&cache, text, NULL), 0);
    font_cache_myui_init(&source, NULL, 8);
    ASSERT_FALSE(font_cache_myui_raster(&source, 'A', &glyph));
    font_cache_myui_init(&source, font, 0);
    ASSERT_FALSE(font_cache_myui_raster(&source, 'A', &glyph));
    my_font_destroy(font);
}

TEST_MAIN_BEGIN()
    RUN_TEST(myui_bitmap_glyphs_fill_the_cache);
    RUN_TEST(oversized_and_missing_fonts_fail);
TEST_MAIN_END()
