#pragma once

/* The reference font texture slot cache (CFontTexture in the reference font
 * module, FontTexture.cpp): a grid of cells in one texture, one glyph per
 * cell, replaced least recently used by a usage stamp. The glyph raster is
 * the caller's (the reference CGlyphCache); this keeps the slots, their
 * texture origins and metrics, and blits the caller's 8-bit coverage. */

#include "font_draw.h"

#define FONT_CACHE_MAX_SLOTS 1024u
#define FONT_CACHE_NO_CHAR 0xffffffffu /* the reference cCurrentChar ~0 */
#define FONT_CACHE_NOT_REUSABLE 0xffffu

typedef struct FontCacheGlyph {
    const u8 *coverage; /* width * height bytes, row-major; NULL blank */
    i32 width;
    i32 height;
    i32 offset_x;
    i32 offset_y;
} FontCacheGlyph;

/* CGlyphCache::GetGlyph: false when the glyph cannot be rendered. */
typedef bool (*FontCacheRasterFn)(void *user, u32 codepoint, FontCacheGlyph *out);

typedef struct FontCacheSlot {
    u16 usage;    /* wSlotUsage, 0 free, 0xffff never released */
    u32 codepoint;
    f32 u, v;     /* vTexCoord: the cell origin plus half a texel */
    u8 width, height;
    i8 offset_x, offset_y;
} FontCacheSlot;

typedef struct FontCache {
    u8 *texture; /* width * height, the caller's */
    u32 width, height;
    u32 cells_x, cells_y;
    u32 cell_width, cell_height;
    FontCacheSlot slots[FONT_CACHE_MAX_SLOTS];
    u32 slot_count;
    u16 usage_stamp; /* m_wSlotUsage, starts at 1 */
    FontCacheRasterFn raster;
    void *user;
} FontCache;

/* CFontTexture::Create with the reference 16 x 16 cells by default (pass 0
 * for that) and CreateGradientSlot: slot 0 becomes a non-reusable vertical
 * gradient (cell - 2 square, row y = y * 255 / (h - 1)). The texture is
 * cleared. False on bad sizes. */
bool font_cache_init(FontCache *cache, u8 *texture, u32 width, u32 height, u32 cells_x,
                     u32 cells_y, FontCacheRasterFn raster, void *user);
/* PreCacheString: 1 when a slot was filled, 2 when every character was
 * already cached, 0 when no slot or glyph is available (the slot of a glyph
 * that fails is left free). FONT_CACHE_NO_CHAR is skipped. Before the stamp
 * would reach 0 or 0xffff, the stamps are shifted down in order. */
i32 font_cache_precache(FontCache *cache, const u32 *text, u32 *out_updated);
/* A slot for FontDrawState.slot (user is the FontCache). */
bool font_cache_slot(void *cache, u32 codepoint, FontGlyphSlot *out);
/* GetCharacterWidth (slot width + 1, 0 when not cached) for FontLayout. */
i32 font_cache_char_width(void *cache, u32 codepoint);
