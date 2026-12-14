#include "font_raster.h"

#include <math.h>

static f32 factor(i32 mode, f32 src_alpha, bool dst) {
    if (!dst) {
        switch (mode) {
        case FONT_BLSRC_ZERO: return 0.0f;
        case FONT_BLSRC_ONE: return 1.0f;
        case FONT_BLSRC_SRCALPHA: return src_alpha;
        case FONT_BLSRC_ONEMINUSSRCALPHA: return 1.0f - src_alpha;
        default: return -1.0f;
        }
    }
    switch (mode) {
    case FONT_BLDST_ZERO: return 0.0f;
    case FONT_BLDST_ONE: return 1.0f;
    case FONT_BLDST_SRCALPHA: return src_alpha;
    case FONT_BLDST_ONEMINUSSRCALPHA: return 1.0f - src_alpha;
    default: return -1.0f;
    }
}

static u8 to_u8(f32 v) {
    if (v <= 0.0f) return 0u;
    if (v >= 255.0f) return 255u;
    return (u8)(v + 0.5f);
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
        px0 = (i32)ceilf(q->x0 - 0.5f);
        py0 = (i32)ceilf(q->y0 - 0.5f);
        px1 = (i32)ceilf(q->x1 - 0.5f);
        py1 = (i32)ceilf(q->y1 - 0.5f);
        if (px0 < 0) px0 = 0;
        if (py0 < 0) py0 = 0;
        if (px1 > (i32)image->width) px1 = (i32)image->width;
        if (py1 > (i32)image->height) py1 = (i32)image->height;
        for (i32 py = py0; py < py1; ++py) {
            for (i32 px = px0; px < px1; ++px) {
                const f32 s = ((f32)px + 0.5f - q->x0) / w;
                const f32 t = ((f32)py + 0.5f - q->y0) / h;
                const f32 u = q->u0 + (q->u1 - q->u0) * s;
                const f32 v = q->v0 + (q->v1 - q->v0) * t;
                i32 tx = (i32)floorf(u * (f32)texture_width);
                i32 ty = (i32)floorf(v * (f32)texture_height);
                f32 coverage, src_a, fs, fd;
                u8 *d = &image->rgba[((u32)py * image->width + (u32)px) * 4u];
                if (tx < 0) tx = 0;
                if (ty < 0) ty = 0;
                if (tx >= (i32)texture_width) tx = (i32)texture_width - 1;
                if (ty >= (i32)texture_height) ty = (i32)texture_height - 1;
                coverage = (f32)texture[(u32)ty * texture_width + (u32)tx] / 255.0f;
                src_a = coverage * (f32)q->a / 255.0f;
                fs = factor(q->blend_src, src_a, false);
                fd = factor(q->blend_dst, src_a, true);
                if (fs < 0.0f || fd < 0.0f) continue;
                d[0] = to_u8((f32)q->r * fs + (f32)d[0] * fd);
                d[1] = to_u8((f32)q->g * fs + (f32)d[1] * fd);
                d[2] = to_u8((f32)q->b * fs + (f32)d[2] * fd);
                d[3] = to_u8(src_a * 255.0f * fs + (f32)d[3] * fd);
            }
        }
    }
}
