#pragma once

#include <rhi/rhi.h>
#include <ui/font_draw.h>

typedef struct FontGpu {
    RHIDevice *device;
    RHIShader vertex_shader;
    RHIShader fragment_shader;
    RHIPipeline pipelines[64];
    RHITexture texture;
    RHISampler sampler;
    RHIBuffer vertex_buffer;
    usize vertex_capacity;
    u8 *rgba;
    usize rgba_size;
    u32 texture_width;
    u32 texture_height;
} FontGpu;

bool font_gpu_init(FontGpu *gpu, RHIDevice *device);
bool font_gpu_draw(FontGpu *gpu, RHICmdBuffer *cmd,
                   const u8 *coverage, u32 texture_width, u32 texture_height,
                   const FontQuad *quads, u32 quad_count,
                   u32 viewport_width, u32 viewport_height);
void font_gpu_destroy(FontGpu *gpu);
