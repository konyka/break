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

/* ---- Font description (the reference FFontXML.cpp) ---- */

#define FONT_DESC_MAX_EFFECTS 16u
#define FONT_DESC_NAME_SIZE 64u
#define FONT_DESC_PATH_SIZE 256u

/* The reference GS_BLSRC_* / GS_BLDST_* render state values. */
#define FONT_BLSRC_ZERO 0x1
#define FONT_BLSRC_ONE 0x2
#define FONT_BLSRC_DSTCOL 0x3
#define FONT_BLSRC_ONEMINUSDSTCOL 0x4
#define FONT_BLSRC_SRCALPHA 0x5
#define FONT_BLSRC_ONEMINUSSRCALPHA 0x6
#define FONT_BLSRC_DSTALPHA 0x7
#define FONT_BLSRC_ONEMINUSDSTALPHA 0x8
#define FONT_BLDST_ZERO 0x10
#define FONT_BLDST_ONE 0x20
#define FONT_BLDST_SRCCOL 0x30
#define FONT_BLDST_ONEMINUSSRCCOL 0x40
#define FONT_BLDST_SRCALPHA 0x50
#define FONT_BLDST_ONEMINUSSRCALPHA 0x60
#define FONT_BLDST_DSTALPHA 0x70
#define FONT_BLDST_ONEMINUSDSTALPHA 0x80

typedef enum FontSmooth {
    FONT_SMOOTH_NONE = 0,
    FONT_SMOOTH_BLUR,
    FONT_SMOOTH_SUPERSAMPLE,
} FontSmooth;

/* SRenderingPass: colour 0xffffffff, offset 0, src-alpha / one-minus-src-alpha. */
typedef struct FontPass {
    u8 r, g, b, a;
    FontLayoutVec2 offset;
    i32 blend_src;
    i32 blend_dst;
} FontPass;

typedef struct FontEffect {
    char name[FONT_DESC_NAME_SIZE];
    FontPass passes[FONT_LAYOUT_MAX_PASSES];
    u32 pass_count;
} FontEffect;

typedef struct FontDesc {
    char path[FONT_DESC_PATH_SIZE]; /* the TrueType file the <font> names */
    i32 texture_width;              /* 512 when the description gives 0 */
    i32 texture_height;
    bool no_rescale;
    FontSmooth smooth;
    i32 smooth_amount;
    FontEffect effects[FONT_DESC_MAX_EFFECTS];
    u32 effect_count;
    u32 current_effect; /* SetEffect("default") after loading */
} FontDesc;

/* The reference constructor: one effect "default" with one default pass. */
void font_desc_init(FontDesc *desc);
/* SetEffect: the effect with that name, else the first; NULL is "default". */
void font_desc_set_effect(FontDesc *desc, const char *name);
/* Uses the current effect's pass offsets for layout. */
void font_layout_use_effect(FontLayout *layout, const FontDesc *desc);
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
