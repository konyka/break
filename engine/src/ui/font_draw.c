#include "font_draw.h"

#include <math.h>
#include <string.h>

/* The reference g_cColorTable. */
static const u8 kColourTable[10][3] = {
    {0x00, 0x00, 0x00}, {0xff, 0xff, 0xff}, {0x00, 0x00, 0xff}, {0x00, 0xff, 0x00},
    {0xff, 0x00, 0x00}, {0x00, 0xff, 0xff}, {0xff, 0xff, 0x00}, {0xff, 0x00, 0xff},
    {0xff, 0x80, 0x00}, {0x8f, 0x8f, 0x8f},
};

/* The reference frame colour 2768701191 = 0xa5070707 (ABGR): dark grey, 65 %. */
#define FONT_FRAME_A 0xa5u
#define FONT_FRAME_RGB 0x07u

/* The reference stops a pass at 682 quads, the frame included; the quad
 * that reaches the limit is written but not drawn. */
#define FONT_DRAW_MAX_GLYPHS_PER_PASS 682u

typedef struct Emit {
    FontQuad *out;
    u32 capacity;
    u32 count;
} Emit;

static FontQuad *emit(Emit *e) {
    FontQuad *q = e->count < e->capacity ? &e->out[e->count] : NULL;
    e->count++;
    if (q) memset(q, 0, sizeof(*q));
    return q;
}

static bool is_digit(u32 c) { return c >= '0' && c <= '9'; }

u32 font_draw_string(const FontDrawState *state, f32 base_x, f32 base_y, const u32 *text,
                     bool ascii_multiline, FontQuad *out, u32 capacity) {
    const FontLayout *layout;
    const FontEffect *effect;
    Emit e = {out, capacity, 0u};
    FontLayoutVec2 size, scale, base;
    f32 rcp_cell_width;
    u32 alpha_blend;
    u8 pass_colour[2][4];
    f32 shift;
    if (!state || !state->layout || !state->effect || !text || (!out && capacity != 0u) ||
        state->effect->pass_count == 0u ||
        state->effect->pass_count > FONT_LAYOUT_MAX_PASSES || state->texture_width == 0u ||
        state->texture_height == 0u) {
        return 0u;
    }
    layout = state->layout;
    effect = state->effect;
    shift = state->half_pixel_shift_needed ? 0.0f : 0.5f;
    /* m_cPassColor holds the first two passes' colours */
    for (u32 i = 0u; i < 2u; ++i) {
        const FontPass *p = &effect->passes[i < effect->pass_count ? i : 0u];
        pass_colour[i][0] = p->r;
        pass_colour[i][1] = p->g;
        pass_colour[i][2] = p->b;
        pass_colour[i][3] = p->a;
    }
    alpha_blend = pass_colour[0][3];
    if (alpha_blend > 128u) ++alpha_blend;
    size = layout->size;
    if (layout->size_in_800x600) {
        size.x *= (f32)layout->screen_width / 800.0f;
        size.y *= (f32)layout->screen_height / 600.0f;
    }
    if (layout->proportional) {
        rcp_cell_width = (1.0f / (512.0f / 16.0f)) * size.x;
        scale.x = rcp_cell_width * layout->width_scale;
        scale.y = size.y / 32.0f;
    } else {
        rcp_cell_width = size.x / 16.0f;
        scale.x = rcp_cell_width * layout->width_scale;
        scale.y = size.y * layout->width_scale / 16.0f;
    }
    if (layout->size_in_800x600) {
        base.x = base_x * (f32)layout->screen_width / 800.0f;
        base.y = base_y * (f32)layout->screen_height / 600.0f;
    } else {
        base.x = base_x;
        base.y = base_y;
    }
    base.x = floorf(base.x);
    base.y = floorf(base.y);
    if (scale.x < 0.9f) base.x += 0.5f;
    if (scale.y < 0.9f) base.y += 0.25f;

    for (i32 i = (i32)effect->pass_count - 1; i >= 0; --i) {
        const FontPass *pass = &effect->passes[i];
        const u8 *pc = pass_colour[i < 2 ? i : 1];
        u8 colour[4] = {pc[0], pc[1], pc[2], pc[3]};
        const FontLayoutVec2 offset = pass->offset;
        f32 char_x = base.x + offset.x;
        f32 char_y = base.y + offset.y;
        u32 quads = 0u;
        const u32 *c = text;
        u32 ch;
        if (i == 0) alpha_blend = 256u;
        if (state->framed && i == (i32)effect->pass_count - 1) {
            /* the frame uses the unscaled base and GetTextSizeW */
            const FontLayoutVec2 text_size = font_layout_text_size(layout, text, true);
            FontQuad *q = emit(&e);
            if (q) {
                q->pass = (u32)i;
                q->frame = true;
                q->x0 = base_x - 3.0f;
                q->y0 = base_y;
                q->x1 = base_x + text_size.x + 2.0f;
                q->y1 = base_y + text_size.y;
                q->u0 = q->u1 = state->frame_uv_min.x;
                q->v0 = q->v1 = state->frame_uv_max.y;
                q->r = q->g = q->b = FONT_FRAME_RGB;
                q->a = FONT_FRAME_A;
                q->blend_src = pass->blend_src;
                q->blend_dst = pass->blend_dst;
            }
            quads++;
        }
        while ((ch = *c++) != 0u) {
            FontGlyphSlot slot;
            f32 uv[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            i32 char_w, size_x = 0, size_y = 0, off_x = 0, off_y = 0;
            f32 width, advance, fx, fy, fr, fb, nx, ny, nr, nb;
            if (ch == '\\' && *c == 'n' && ascii_multiline) {
                ++c;
                ch = '\n';
            }
            if (ch == '\n') {
                char_x = base.x + offset.x;
                char_y += size.y;
                continue;
            }
            if (ch == '\r') {
                char_x = base.x + offset.x;
                continue;
            }
            if (ch == '\t') {
                char_x += layout->proportional
                              ? FONT_LAYOUT_TAB_CHARS * size.x * FONT_LAYOUT_SPACE_SIZE
                              : FONT_LAYOUT_TAB_CHARS * size.x * layout->width_scale;
                continue;
            }
            if (ch == ' ') {
                char_x += layout->proportional ? size.x * FONT_LAYOUT_SPACE_SIZE
                                               : size.x * layout->width_scale;
                continue;
            }
            if (ch == '$') {
                if (*c == '$') {
                    ++c;
                } else if (is_digit(*c)) {
                    if (i == 0) {
                        const u8 *t = kColourTable[*c - '0'];
                        colour[0] = t[0];
                        colour[1] = t[1];
                        colour[2] = t[2];
                    }
                    ++c;
                    continue;
                } else if (*c == 'O' || *c == 'o') {
                    if (i == 0) memcpy(colour, pc, sizeof(colour));
                    ++c;
                    continue;
                }
                /* any other '$x' draws the '$' (the reference skip is
                 * commented out) */
            }
            memset(&slot, 0, sizeof(slot));
            if (state->slot) (void)state->slot(state->user, ch, &slot);
            char_w = slot.found ? slot.width + 1 : 0;
            width = (f32)char_w * rcp_cell_width;
            if (slot.found) {
                /* CFontTexture::GetTextureCoord */
                const f32 inv_w = 1.0f / (f32)state->texture_width;
                const f32 inv_h = 1.0f / (f32)state->texture_height;
                uv[0] = slot.u - inv_w;
                uv[1] = slot.v - inv_h;
                uv[2] = slot.u + (f32)slot.width * inv_w;
                uv[3] = slot.v + (f32)slot.height * inv_h;
                size_x = slot.width + 1;
                size_y = slot.height + 1;
                off_x = slot.offset_x;
                off_y = slot.offset_y;
            }
            if (layout->proportional) {
                advance = (f32)(char_w + FONT_LAYOUT_GLYPH_PROP_SPACING) * scale.x;
                off_x = 0;
            } else {
                advance = size.x * layout->width_scale;
            }
            fx = char_x + (f32)off_x * scale.x;
            fy = char_y + (f32)off_y * scale.y;
            fr = fx + (f32)size_x * scale.x;
            fb = fy + (f32)size_y * scale.y;
            nx = fx;
            ny = fy;
            nr = fr;
            nb = fb;
            if (state->clip) {
                if (fx >= state->clip_r || fy >= state->clip_b || fr < state->clip_x ||
                    fb < state->clip_y) {
                    char_x += advance;
                    continue;
                }
                if (width <= 0.0f || size.y <= 0.0f) {
                    char_x += advance;
                    continue;
                }
                {
                    const f32 rcp_w = 1.0f / width;
                    const f32 rcp_h = 1.0f / size.y;
                    const f32 tex_w = uv[2] - uv[0];
                    const f32 tex_h = uv[3] - uv[1];
                    nx = fmaxf(state->clip_x, fx);
                    ny = fmaxf(state->clip_y, fy);
                    nr = fminf(state->clip_r, fr);
                    nb = fminf(state->clip_b, fb);
                    uv[0] = uv[0] + (tex_w * ((nx - fx) * rcp_w));
                    uv[2] = uv[2] + (tex_w * ((nr - (fx + width)) * rcp_w));
                    uv[1] = uv[1] + (tex_h * ((ny - fy) * rcp_h));
                    uv[3] = uv[3] + (tex_h * ((nb - (fy + size.y)) * rcp_h));
                }
            }
            if (quads >= FONT_DRAW_MAX_GLYPHS_PER_PASS) break;
            {
                FontQuad *q = emit(&e);
                if (q) {
                    q->pass = (u32)i;
                    q->x0 = nx + shift;
                    q->y0 = ny + shift;
                    q->x1 = nr + shift;
                    q->y1 = nb + shift;
                    q->u0 = uv[0];
                    q->v0 = uv[1];
                    q->u1 = uv[2];
                    q->v1 = uv[3];
                    q->r = colour[0];
                    q->g = colour[1];
                    q->b = colour[2];
                    q->a = (u8)(((u32)colour[3] * alpha_blend) >> 8);
                    q->blend_src = pass->blend_src;
                    q->blend_dst = pass->blend_dst;
                }
            }
            ++quads;
            char_x += advance;
        }
    }
    return e.count > capacity ? capacity + 1u : e.count;
}
