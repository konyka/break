#include "font_cache.h"

#include <string.h>

static void slot_reset(FontCacheSlot *slot) {
    slot->usage = 0u;
    slot->codepoint = FONT_CACHE_NO_CHAR;
    slot->width = slot->height = 0u;
    slot->offset_x = slot->offset_y = 0;
}

bool font_cache_init(FontCache *cache, u8 *texture, u32 width, u32 height, u32 cells_x,
                     u32 cells_y, FontCacheRasterFn raster, void *user) {
    FontCacheSlot *gradient;
    if (!cache) return false;
    memset(cache, 0, sizeof(*cache));
    if (cells_x == 0u) cells_x = 16u;
    if (cells_y == 0u) cells_y = 16u;
    if (!texture || width == 0u || height == 0u || cells_x * cells_y > FONT_CACHE_MAX_SLOTS ||
        width / cells_x < 3u || height / cells_y < 3u) {
        return false;
    }
    memset(texture, 0, (usize)width * height);
    cache->texture = texture;
    cache->width = width;
    cache->height = height;
    cache->cells_x = cells_x;
    cache->cells_y = cells_y;
    cache->cell_width = width / cells_x;
    cache->cell_height = height / cells_y;
    cache->slot_count = cells_x * cells_y;
    cache->usage_stamp = 1u;
    cache->raster = raster;
    cache->user = user;
    {
        const f32 cell_u = (f32)cache->cell_width / (f32)width;
        const f32 cell_v = (f32)cache->cell_height / (f32)height;
        for (u32 i = 0u; i < cache->slot_count; ++i) {
            const u32 y = i / cells_x;
            const u32 x = i % cells_x;
            slot_reset(&cache->slots[i]);
            cache->slots[i].u = (f32)x * cell_u + (0.5f / (f32)width);
            cache->slots[i].v = (f32)y * cell_v + (0.5f / (f32)height);
        }
    }
    /* CreateGradientSlot */
    gradient = &cache->slots[0];
    slot_reset(gradient);
    gradient->width = (u8)(cache->cell_width - 2u);
    gradient->height = (u8)(cache->cell_height - 2u);
    gradient->usage = FONT_CACHE_NOT_REUSABLE;
    for (u32 y = 0u; y < gradient->height; ++y) {
        for (u32 x = 0u; x < gradient->width; ++x) {
            texture[x + y * width] =
                gradient->height > 1u ? (u8)(y * 255u / (gradient->height - 1u)) : 0u;
        }
    }
    return true;
}

static FontCacheSlot *find(FontCache *cache, u32 codepoint) {
    if (codepoint == FONT_CACHE_NO_CHAR) return NULL;
    for (u32 i = 0u; i < cache->slot_count; ++i) {
        if (cache->slots[i].codepoint == codepoint) return &cache->slots[i];
    }
    return NULL;
}

/* GetLRUSlot: a free slot (usage 0) if any, else the lowest usage, the
 * first such in slot order. */
static FontCacheSlot *lru(FontCache *cache) {
    u16 min_usage = 0xffffu;
    FontCacheSlot *best = NULL;
    for (u32 i = 0u; i < cache->slot_count; ++i) {
        FontCacheSlot *slot = &cache->slots[i];
        if (slot->usage == 0u) return slot;
        if (slot->usage < min_usage) {
            best = slot;
            min_usage = slot->usage;
        }
    }
    return best;
}

/* UpdateSlot */
static bool update(FontCache *cache, FontCacheSlot *slot, u16 usage, u32 codepoint) {
    const u32 index = (u32)(slot - cache->slots);
    const u32 cx = index % cache->cells_x;
    const u32 cy = index / cache->cells_x;
    FontCacheGlyph glyph;
    slot->usage = usage;
    slot->codepoint = codepoint;
    memset(&glyph, 0, sizeof(glyph));
    if (!cache->raster || !cache->raster(cache->user, codepoint, &glyph) || glyph.width < 0 ||
        glyph.height < 0 || (u32)glyph.width > cache->cell_width ||
        (u32)glyph.height > cache->cell_height) {
        slot_reset(slot);
        return false;
    }
    slot->width = (u8)glyph.width;
    slot->height = (u8)glyph.height;
    slot->offset_x = (i8)glyph.offset_x;
    slot->offset_y = (i8)glyph.offset_y;
    /* BlitTo8 into the cell; a blank glyph leaves the old pixels */
    if (glyph.coverage) {
        for (i32 y = 0; y < glyph.height; ++y) {
            memcpy(&cache->texture[(cy * cache->cell_height + (u32)y) * cache->width +
                                   cx * cache->cell_width],
                   &glyph.coverage[(usize)y * (usize)glyph.width], (usize)glyph.width);
        }
    }
    return true;
}

i32 font_cache_precache(FontCache *cache, const u32 *text, u32 *out_updated) {
    u16 usage;
    u32 updated = 0u;
    if (out_updated) *out_updated = 0u;
    if (!cache || !text) return 0;
    if (cache->usage_stamp == 0u || cache->usage_stamp == FONT_CACHE_NOT_REUSABLE) {
        for (u32 i = 0u; i < cache->slot_count; ++i) {
            FontCacheSlot *slot = &cache->slots[i];
            if (slot->usage == 0u || slot->usage == FONT_CACHE_NOT_REUSABLE) continue;
            slot->usage = slot->usage > 0x8000u ? (u16)(slot->usage - 0x7fffu) : 1u;
        }
        cache->usage_stamp = 0x8000u;
    }
    usage = cache->usage_stamp++;
    for (const u32 *c = text; *c; ++c) {
        FontCacheSlot *slot;
        if (*c == FONT_CACHE_NO_CHAR) continue;
        slot = find(cache, *c);
        if (!slot) {
            slot = lru(cache);
            if (!slot) return 0;
            if (!update(cache, slot, usage, *c)) return 0;
            ++updated;
        } else {
            slot->usage = usage;
        }
    }
    if (out_updated) *out_updated = updated;
    return updated ? 1 : 2;
}

bool font_cache_slot(void *user, u32 codepoint, FontGlyphSlot *out) {
    FontCache *cache = (FontCache *)user;
    const FontCacheSlot *slot = cache && out ? find(cache, codepoint) : NULL;
    if (!slot) return false;
    out->found = true;
    out->u = slot->u;
    out->v = slot->v;
    out->width = slot->width;
    out->height = slot->height;
    out->offset_x = slot->offset_x;
    out->offset_y = slot->offset_y;
    return true;
}

i32 font_cache_char_width(void *user, u32 codepoint) {
    FontCache *cache = (FontCache *)user;
    const FontCacheSlot *slot = cache ? find(cache, codepoint) : NULL;
    return slot ? (i32)slot->width + 1 : 0;
}
