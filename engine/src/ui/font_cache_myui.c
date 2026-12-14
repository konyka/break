#include "font_cache_myui.h"

#include <string.h>

void font_cache_myui_init(FontCacheMyui *source, my_font_t *font, i32 pixel_size) {
    if (!source) return;
    memset(source, 0, sizeof(*source));
    source->font = font;
    source->pixel_size = pixel_size;
}

bool font_cache_myui_raster(void *user, u32 codepoint, FontCacheGlyph *out) {
    FontCacheMyui *source = (FontCacheMyui *)user;
    my_glyph_t glyph;
    i32 ascent;
    if (!source || !out || !source->font || source->pixel_size <= 0) return false;
    memset(out, 0, sizeof(*out));
    if (my_font_get_glyph(source->font, codepoint, source->pixel_size, &glyph) != MY_RET_OK) {
        return false;
    }
    if (glyph.w < 0 || glyph.h < 0 || (usize)glyph.w * (usize)glyph.h > sizeof(source->scratch)) {
        my_font_glyph_release(&glyph);
        return false;
    }
    ascent = my_font_ascent(source->font, source->pixel_size);
    out->width = glyph.w;
    out->height = glyph.h;
    out->offset_x = glyph.bearing_x;
    out->offset_y = ascent - glyph.bearing_y;
    if (glyph.bitmap && glyph.w > 0 && glyph.h > 0) {
        memcpy(source->scratch, glyph.bitmap, (usize)glyph.w * (usize)glyph.h);
        out->coverage = source->scratch;
    }
    my_font_glyph_release(&glyph);
    return true;
}
