#include "font_raster.h"

#include <math.h>

static f32 factor(i32 mode, f32 source_color, f32 destination_color,
                  f32 src_alpha, f32 dst_alpha, bool dst) {
    if (!dst) {
        switch (mode) {
        case FONT_BLSRC_ZERO: return 0.0f;
        case FONT_BLSRC_ONE: return 1.0f;
        case FONT_BLSRC_DSTCOL: return destination_color;
        case FONT_BLSRC_ONEMINUSDSTCOL: return 1.0f - destination_color;
        case FONT_BLSRC_SRCALPHA: return src_alpha;
        case FONT_BLSRC_ONEMINUSSRCALPHA: return 1.0f - src_alpha;
        case FONT_BLSRC_DSTALPHA: return dst_alpha;
        case FONT_BLSRC_ONEMINUSDSTALPHA: return 1.0f - dst_alpha;
        default: return -1.0f;
        }
    }
    switch (mode) {
    case FONT_BLDST_ZERO: return 0.0f;
    case FONT_BLDST_ONE: return 1.0f;
    case FONT_BLDST_SRCCOL: return source_color;
    case FONT_BLDST_ONEMINUSSRCCOL: return 1.0f - source_color;
    case FONT_BLDST_SRCALPHA: return src_alpha;
    case FONT_BLDST_ONEMINUSSRCALPHA: return 1.0f - src_alpha;
    case FONT_BLDST_DSTALPHA: return dst_alpha;
    case FONT_BLDST_ONEMINUSDSTALPHA: return 1.0f - dst_alpha;
    default: return -1.0f;
    }
}

static u8 to_u8(f32 v) {
    if (v <= 0.0f) return 0u;
    if (v >= 255.0f) return 255u;
    return (u8)(v + 0.5f);
}

static i32 clamp_index(f32 v, u32 limit) {
    if (!(v > 0.0f)) return 0;
    if (v >= (f32)limit) return (i32)limit;
    return (i32)v;
}

void font_raster_quads(FontImage *image, const u8 *texture, u32 texture_width,
                       u32 texture_height, const FontQuad *quads, u32 count) {
    if (!image || !image->rgba || !texture || !quads || texture_width == 0u ||
        texture_height == 0u) {
        return;
    }
    for (u32 n = 0u; n < count; ++n) {
        const FontQuad *q = &quads[n];
        const f32 w = q->x1 - q->x0;
        const f32 h = q->y1 - q->y0;
        i32 px0, py0, px1, py1;
        if (!(w > 0.0f) || !(h > 0.0f)) continue;
        px0 = clamp_index(ceilf(q->x0 - 0.5f), image->width);
        py0 = clamp_index(ceilf(q->y0 - 0.5f), image->height);
        px1 = clamp_index(ceilf(q->x1 - 0.5f), image->width);
        py1 = clamp_index(ceilf(q->y1 - 0.5f), image->height);
        for (i32 py = py0; py < py1; ++py) {
            for (i32 px = px0; px < px1; ++px) {
                const f32 s = ((f32)px + 0.5f - q->x0) / w;
                const f32 t = ((f32)py + 0.5f - q->y0) / h;
                const f32 u = q->u0 + (q->u1 - q->u0) * s;
                const f32 v = q->v0 + (q->v1 - q->v0) * t;
                i32 tx = clamp_index(floorf(u * (f32)texture_width), texture_width);
                i32 ty = clamp_index(floorf(v * (f32)texture_height), texture_height);
                f32 coverage, src_a, fs, fd;
                u8 *d = &image->rgba[((usize)py * image->width + (usize)px) * 4u];
                if (tx >= (i32)texture_width) tx = (i32)texture_width - 1;
                if (ty >= (i32)texture_height) ty = (i32)texture_height - 1;
                coverage = (f32)texture[(usize)ty * texture_width + (usize)tx] / 255.0f;
                src_a = coverage * (f32)q->a / 255.0f;
                fs = factor(q->blend_src, (f32)q->r / 255.0f, (f32)d[0] / 255.0f,
                            src_a, (f32)d[3] / 255.0f, false);
                fd = factor(q->blend_dst, (f32)q->r / 255.0f, (f32)d[0] / 255.0f,
                            src_a, (f32)d[3] / 255.0f, true);
                if (fs < 0.0f || fd < 0.0f) continue;
                d[0] = to_u8((f32)q->r * fs + (f32)d[0] * fd);
                fs = factor(q->blend_src, (f32)q->g / 255.0f, (f32)d[1] / 255.0f,
                            src_a, (f32)d[3] / 255.0f, false);
                fd = factor(q->blend_dst, (f32)q->g / 255.0f, (f32)d[1] / 255.0f,
                            src_a, (f32)d[3] / 255.0f, true);
                if (fs < 0.0f || fd < 0.0f) continue;
                d[1] = to_u8((f32)q->g * fs + (f32)d[1] * fd);
                fs = factor(q->blend_src, (f32)q->b / 255.0f, (f32)d[2] / 255.0f,
                            src_a, (f32)d[3] / 255.0f, false);
                fd = factor(q->blend_dst, (f32)q->b / 255.0f, (f32)d[2] / 255.0f,
                            src_a, (f32)d[3] / 255.0f, true);
                if (fs < 0.0f || fd < 0.0f) continue;
                d[2] = to_u8((f32)q->b * fs + (f32)d[2] * fd);
                fs = factor(q->blend_src, src_a, (f32)d[3] / 255.0f,
                            src_a, (f32)d[3] / 255.0f, false);
                fd = factor(q->blend_dst, src_a, (f32)d[3] / 255.0f,
                            src_a, (f32)d[3] / 255.0f, true);
                if (fs < 0.0f || fd < 0.0f) continue;
                d[3] = to_u8(src_a * 255.0f * fs + (f32)d[3] * fd);
            }
        }
    }
}
