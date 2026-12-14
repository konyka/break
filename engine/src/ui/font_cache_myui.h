#pragma once

/* Feeds a FontCache from a myui font (the reference CGlyphCache::GetGlyph):
 * each glyph is rasterised by my_font_get_glyph at the cell height and
 * copied out of the font's lease. The offsets follow the reference cell
 * layout: offset_x is the bearing, offset_y the distance from the cell top
 * (the font ascent) down to the glyph's top. */

#include "font_cache.h"

#include <myr/my_font.h>

typedef struct FontCacheMyui {
    my_font_t *font;
    i32 pixel_size;
    u8 scratch[256 * 256]; /* the copy handed to the cache */
} FontCacheMyui;

void font_cache_myui_init(FontCacheMyui *source, my_font_t *font, i32 pixel_size);
/* A FontCacheRasterFn (user is the FontCacheMyui). False when the font fails
 * or the glyph is larger than the scratch. */
bool font_cache_myui_raster(void *user, u32 codepoint, FontCacheGlyph *out);
