#pragma once

#include <rhi/rhi.h>
#include <ui/font_draw.h>

typedef struct FontGpuVertex FontGpuVertex;

typedef struct FontGpuResource {
    RHITexture texture;
    RHIBuffer vertex_buffer;
    u8 *rgba;
    FontGpuVertex *vertices;
    u32 age;
    bool used;
} FontGpuResource;

#define FONT_GPU_RESOURCE_SLOTS 8u

typedef struct FontGpu {
    RHIDevice *device;
    RHIShader vertex_shader;
    RHIShader fragment_shader;
    RHIPipeline pipelines[64];
    RHISampler sampler;
    FontGpuResource resources[FONT_GPU_RESOURCE_SLOTS];
    u32 last_frame;
    bool frame_valid;
} FontGpu;

bool font_gpu_init(FontGpu *gpu, RHIDevice *device);
bool font_gpu_draw(FontGpu *gpu, RHICmdBuffer *cmd,
                   const u8 *coverage, u32 texture_width, u32 texture_height,
                   const FontQuad *quads, u32 quad_count,
                   u32 viewport_width, u32 viewport_height);
/* While a frame is active or the device cannot become idle, retains all
 * resources; retry after present/owner release and the device has quiesced. */
void font_gpu_destroy(FontGpu *gpu);
