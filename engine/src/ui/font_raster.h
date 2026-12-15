#pragma once

/* Draws FontQuads into an RGBA8 image on the CPU: the quad's texture
 * coordinates sample the font cache texture (nearest texel, coverage as
 * alpha), the quad colour modulates it, and the pass blend mode combines it
 * with the image. A software stand-in for the renderer's font pass, so the
 * whole chain (layout, cache, quads) can be checked pixel for pixel. */

#include "font_draw.h"

typedef struct FontImage {
    u8 *rgba;
    u32 width;
    u32 height;
} FontImage;

/* Blends every quad in order. The reference blend factors supported are
 * zero, one, src alpha and one minus src alpha for source and destination;
 * others leave the pixel. Pixel centres at +0.5; a pixel is covered when
 * its centre is inside [x0, x1) x [y0, y1). Coordinates of any size clamp
 * to the image and the texture. */
void font_raster_quads(FontImage *image, const u8 *texture, u32 texture_width,
                       u32 texture_height, const FontQuad *quads, u32 count);
