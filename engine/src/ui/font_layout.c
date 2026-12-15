#include "font_layout.h"

#include <string.h>

void font_layout_init(FontLayout *layout, u32 screen_width, u32 screen_height,
                      FontLayoutGlyphWidthFn glyph_width, void *user) {
    if (!layout) return;
    memset(layout, 0, sizeof(*layout));
    layout->size.x = 16.0f;
    layout->size.y = 16.0f;
    layout->width_scale = 1.0f;
    layout->proportional = true;
    layout->size_in_800x600 = true;
    layout->screen_width = screen_width;
    layout->screen_height = screen_height;
    layout->pass_count = 1u;
    layout->glyph_width = glyph_width;
    layout->user = user;
}

static i32 glyph_width(const FontLayout *layout, u32 ch) {
    return layout->glyph_width ? layout->glyph_width(layout->user, ch) : 0;
}

FontLayoutVec2 font_layout_text_size(const FontLayout *layout, const u32 *text,
                                     bool ascii_multiline) {
    FontLayoutVec2 result = {0.0f, 0.0f};
    FontLayoutVec2 size, scale;
    f32 max_w = 0.0f;
    f32 max_h = 0.0f;
    if (!layout || !text) return result;
    size = layout->size;
    if (layout->size_in_800x600) {
        size.x *= (f32)layout->screen_width / 800.0f;
        size.y *= (f32)layout->screen_height / 600.0f;
    }
    if (layout->proportional) {
        const f32 rcp_cell_width = (1.0f / (512.0f / 16.0f)) * size.x;
        scale.x = rcp_cell_width;
        scale.y = size.y / 32.0f;
    } else {
        const f32 rcp_cell_width = size.x / 16.0f;
        scale.x = rcp_cell_width * layout->width_scale;
        scale.y = size.y * layout->width_scale / 16.0f;
    }
    (void)scale.y;
    if (layout->pass_count > FONT_LAYOUT_MAX_PASSES) return result;
    for (i32 p = (i32)layout->pass_count - 1; p >= 0; --p) {
        const FontLayoutVec2 offset = layout->pass_offsets[p];
        f32 char_x = offset.x;
        f32 char_y = offset.y + size.y;
        const u32 *c = text;
        u32 ch;
        if (char_y > max_h) max_h = char_y;
        while ((ch = *c++) != 0u) {
            f32 advance;
            /* The reference falls through from '\\' into '\n' for "\\n". */
            if (ch == '\\' && *c == 'n' && ascii_multiline) {
                ++c;
                ch = '\n';
            }
            switch (ch) {
            case '\n':
                if (char_x > max_w) max_w = char_x;
                char_x = offset.x;
                char_y += size.y;
                if (char_y > max_h) max_h = char_y;
                continue;
            case '\r':
                if (char_x > max_w) max_w = char_x;
                char_x = offset.x;
                continue;
            case '\t':
                if (layout->proportional) {
                    char_x += FONT_LAYOUT_TAB_CHARS * size.x * FONT_LAYOUT_SPACE_SIZE;
                } else {
                    char_x += FONT_LAYOUT_TAB_CHARS * size.x * layout->width_scale;
                }
                continue;
            case ' ':
                char_x += FONT_LAYOUT_SPACE_SIZE * size.x;
                continue;
            case '$':
                if (*c == '$') {
                    ++c;
                } else if (*c) {
                    ++c;
                    continue;
                }
                break;
            default:
                break;
            }
            if (layout->proportional) {
                const i32 width = glyph_width(layout, ch);
                advance = (f32)(width + FONT_LAYOUT_GLYPH_PROP_SPACING) * scale.x;
            } else {
                advance = size.x * layout->width_scale;
            }
            char_x += advance;
        }
        if (char_x > max_w) max_w = char_x;
    }
    result.x = max_w;
    result.y = max_h;
    return result;
}

u32 font_layout_text_length(const u32 *text, bool ascii_multiline) {
    u32 length = 0u;
    const u32 *c = text;
    u32 ch;
    if (!text) return 0u;
    while ((ch = *c++) != 0u) {
        if (ch == '\\' && *c == 'n' && ascii_multiline) {
            ++c;
            continue;
        }
        switch (ch) {
        case '\n':
        case '\r':
        case '\t':
            continue;
        case '$':
            if (*c == '$') {
                ++c;
            } else if (*c) {
                ++c;
                continue;
            }
            break;
        default:
            break;
        }
        ++length;
    }
    return length;
}

bool font_layout_wrap(const FontLayout *layout, f32 max_width, const u32 *text, u32 *out,
                      u32 capacity) {
    u32 n = 0u;
    FontLayoutVec2 string_size;
    i32 last_space = -1;
    f32 last_space_width = 0.0f;
    f32 current_char_width;
    f32 current_line_width = 0.0f;
    f32 biggest_line_width = 0.0f;
    f32 width_sum = 0.0f;
    i32 current_char = 0;
    u32 *p;
    u32 one[2] = {0u, 0u};
    if (!layout || !text || !out) return false;
    while (text[n] != 0u) ++n;
    if (n + 1u > capacity) return false;
    memcpy(out, text, (n + 1u) * sizeof(u32));
    if (layout->size_in_800x600) max_width *= (f32)layout->screen_width / 800.0f;
    string_size = font_layout_text_size(layout, out, true);
    if (string_size.x <= max_width) return true;
    p = out;
    while ((one[0] = *p++) != 0u) {
        if (one[0] == '$') {
            if (*p) {
                ++p;
                ++current_char;
                if (*p != '$') {
                    ++current_char;
                    continue;
                }
                one[0] = *p;
            }
        }
        current_char_width = font_layout_text_size(layout, one, true).x;
        if (one[0] == ' ') {
            last_space = current_char;
            last_space_width = current_line_width + current_char_width;
        }
        if ((current_line_width + current_char_width >= max_width) && *p) {
            if (last_space > 0 && (current_char - last_space) < 16 &&
                current_char - last_space > 0) {
                out[last_space] = '\n';
                p = out + current_char + 1;
                if (last_space_width > biggest_line_width) biggest_line_width = last_space_width;
                current_line_width = current_line_width - last_space_width + current_char_width;
                width_sum += current_line_width;
            } else {
                out[current_char] = '\n';
                p = out + current_char + 1;
                if (current_line_width > biggest_line_width) {
                    biggest_line_width = current_line_width;
                }
                width_sum += current_line_width;
                current_line_width = current_char_width;
            }
            if (string_size.x - width_sum <= max_width) break;
            last_space_width = 0;
            last_space = 0;
        } else {
            current_line_width += current_char_width;
        }
        ++current_char;
    }
    return true;
}

static void pass_reset(FontPass *pass) {
    pass->r = pass->g = pass->b = pass->a = 0xffu;
    pass->offset.x = 0.0f;
    pass->offset.y = 0.0f;
    pass->blend_src = FONT_BLSRC_SRCALPHA;
    pass->blend_dst = FONT_BLDST_ONEMINUSSRCALPHA;
}

void font_desc_init(FontDesc *desc) {
    if (!desc) return;
    memset(desc, 0, sizeof(*desc));
    strcpy(desc->effects[0].name, "default");
    pass_reset(&desc->effects[0].passes[0]);
    desc->effects[0].pass_count = 1u;
    desc->effect_count = 1u;
    desc->current_effect = 0u;
}

void font_desc_set_effect(FontDesc *desc, const char *name) {
    if (!desc) return;
    if (!name) name = "default";
    for (u32 i = 0u; i < desc->effect_count; ++i) {
        if (strcmp(desc->effects[i].name, name) == 0) {
            desc->current_effect = i;
            return;
        }
    }
    desc->current_effect = 0u;
}

void font_layout_use_effect(FontLayout *layout, const FontDesc *desc) {
    const FontEffect *effect;
    if (!layout || !desc || desc->current_effect >= desc->effect_count ||
        desc->current_effect >= FONT_DESC_MAX_EFFECTS ||
        desc->effects[desc->current_effect].pass_count > FONT_LAYOUT_MAX_PASSES) {
        return;
    }
    effect = &desc->effects[desc->current_effect];
    layout->pass_count = effect->pass_count;
    for (u32 i = 0u; i < effect->pass_count; ++i) layout->pass_offsets[i] = effect->passes[i].offset;
}
