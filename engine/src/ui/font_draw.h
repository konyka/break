#pragma once

/* The reference glyph quads (SFontRenderContext::RT_DrawStringW in the
 * reference font module, FFont.cpp): one quad per drawn glyph per pass, the
 * last pass first, with pass colours, $N colour codes, clipping and the half
 * texel shift. The glyph cache is the caller's (the reference
 * CFontTexture::GetTextureCoord). */

#include "font_layout.h"

/* A cached glyph slot: its texture origin (u, v), the glyph's pixel size
 * and offset (iCharWidth, iCharHeight, iCharOffsetX/Y) and the cache
 * texture size. found false is a glyph that is not cached. */
typedef struct FontGlyphSlot {
    bool found;
    f32 u;
    f32 v;
    i32 width;
    i32 height;
    i32 offset_x;
    i32 offset_y;
} FontGlyphSlot;

typedef bool (*FontGlyphSlotFn)(void *user, u32 codepoint, FontGlyphSlot *out);

typedef struct FontQuad {
    u32 pass;          /* the effect pass index */
    f32 x0, y0, x1, y1; /* pixels, after the half texel shift */
    f32 u0, v0, u1, v1;
    u8 r, g, b, a;
    i32 blend_src;
    i32 blend_dst;
    bool frame;        /* the background frame quad, not a glyph */
} FontQuad;

typedef struct FontDrawState {
    const FontLayout *layout;
    const FontEffect *effect;
    FontGlyphSlotFn slot;
    void *user;
    u32 texture_width;   /* the cache texture, m_iWidth / m_iHeight */
    u32 texture_height;
    bool half_pixel_shift_needed; /* EFQ_HalfPixelShiftNeeded: true = no 0.5 shift */
    bool framed;
    bool clip;
    f32 clip_x, clip_y, clip_r, clip_b;
    FontLayoutVec2 frame_uv_min; /* GetGradientTextureCoord */
    FontLayoutVec2 frame_uv_max;
} FontDrawState;

/* RT_DrawStringW into out[0..capacity). Returns the quad count, or
 * capacity + 1 when they do not fit (out then holds the first capacity).
 * 0 for a NULL out with a non-zero capacity or an effect with no passes or
 * more than FONT_LAYOUT_MAX_PASSES. */
u32 font_draw_string(const FontDrawState *state, f32 base_x, f32 base_y, const u32 *text,
                     bool ascii_multiline, FontQuad *out, u32 capacity);
