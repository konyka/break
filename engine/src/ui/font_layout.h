#pragma once

/* The reference font layout rules (CFFont in the reference font module, FFont.cpp)
 * without rasterising: text size, visible length and word wrap, with glyph
 * widths from a callback (the reference CFontTexture::GetCharacterWidth,
 * the glyph's pixel width + 1). Text is UTF-32. */

#include <core/types.h>

#define FONT_LAYOUT_MAX_PASSES 8u
/* The reference FONT_SPACE_SIZE and FONT_GLYPH_PROP_SPACING. */
#define FONT_LAYOUT_SPACE_SIZE 0.5f
#define FONT_LAYOUT_GLYPH_PROP_SPACING 1
#define FONT_LAYOUT_TAB_CHARS 4

typedef struct FontLayoutVec2 {
    f32 x;
    f32 y;
} FontLayoutVec2;

/* Returns the glyph width in pixels the reference cache reports (0 for a
 * glyph that is not cached). */
typedef i32 (*FontLayoutGlyphWidthFn)(void *user, u32 codepoint);

typedef struct FontLayout {
    FontLayoutVec2 size;      /* m_vSize, 16 x 16 by default */
    f32 width_scale;          /* m_fWidthScale, 1 */
    bool proportional;        /* m_bProportional, true */
    bool size_in_800x600;     /* m_bSizeIn800x600, true */
    u32 screen_width;         /* the renderer size ScaleCoordX/Y divide by */
    u32 screen_height;
    FontLayoutVec2 pass_offsets[FONT_LAYOUT_MAX_PASSES]; /* the effect's passes */
    u32 pass_count;
    FontLayoutGlyphWidthFn glyph_width;
    void *user;
} FontLayout;

/* The reference constructor and Reset: size 16 x 16, width scale 1,
 * proportional, size in 800 x 600 units, one pass at offset 0. */
void font_layout_init(FontLayout *layout, u32 screen_width, u32 screen_height,
                      FontLayoutGlyphWidthFn glyph_width, void *user);
/* GetTextSizeW: the widest line and total height over every pass. NULL
 * text is (0, 0). */
FontLayoutVec2 font_layout_text_size(const FontLayout *layout, const u32 *text,
                                     bool ascii_multiline);
/* GetTextLengthW: characters left after control characters and colour
 * codes. */
u32 font_layout_text_length(const u32 *text, bool ascii_multiline);
/* WrapText: copies text to out (capacity in code points, including the
 * terminator) and turns a space within the last 16 characters, or else the
 * character itself, into a newline wherever a line would reach max_width.
 * False when out is too small or the input is NULL. */
bool font_layout_wrap(const FontLayout *layout, f32 max_width, const u32 *text, u32 *out,
                      u32 capacity);
