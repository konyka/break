#include "font_gpu.h"

#include <core/shader_io.h>

#include <math.h>
#include <stdlib.h>
#include <string.h>

struct FontGpuVertex {
    f32 x, y, u, v, r, g, b, a;
};

bool font_gpu_init(FontGpu *gpu, RHIDevice *device) {
    if (!gpu || !device) return false;
    memset(gpu, 0, sizeof(*gpu));
    gpu->device = device;
    RHISamplerDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.min_filter = RHI_FILTER_NEAREST;
    desc.mag_filter = RHI_FILTER_NEAREST;
    desc.wrap_u = RHI_WRAP_CLAMP_TO_EDGE;
    desc.wrap_v = RHI_WRAP_CLAMP_TO_EDGE;
    desc.wrap_w = RHI_WRAP_CLAMP_TO_EDGE;
    gpu->sampler = rhi_sampler_create(device, &desc);
    return rhi_handle_valid(gpu->sampler);
}

static void font_gpu_resource_release(FontGpu *gpu, FontGpuResource *resource) {
    if (rhi_handle_valid(resource->texture)) {
        rhi_texture_destroy(gpu->device, resource->texture);
    }
    if (rhi_handle_valid(resource->vertex_buffer)) {
        rhi_buffer_destroy(gpu->device, resource->vertex_buffer);
    }
    free(resource->rgba);
    free(resource->vertices);
    memset(resource, 0, sizeof(*resource));
}

void font_gpu_destroy(FontGpu *gpu) {
    if (!gpu) return;
    if (gpu->device &&
        (rhi_device_frame_active(gpu->device) || !rhi_device_idle(gpu->device))) {
        return;
    }
    for (u32 i = 0u; i < 64u; ++i) {
        if (rhi_handle_valid(gpu->pipelines[i])) rhi_pipeline_destroy(gpu->device, gpu->pipelines[i]);
    }
    if (rhi_handle_valid(gpu->vertex_shader)) rhi_shader_destroy(gpu->device, gpu->vertex_shader);
    if (rhi_handle_valid(gpu->fragment_shader)) {
        rhi_shader_destroy(gpu->device, gpu->fragment_shader);
    }
    for (u32 i = 0u; i < FONT_GPU_RESOURCE_SLOTS; ++i) {
        font_gpu_resource_release(gpu, &gpu->resources[i]);
    }
    if (rhi_handle_valid(gpu->sampler)) rhi_sampler_destroy(gpu->device, gpu->sampler);
    memset(gpu, 0, sizeof(*gpu));
}

static FontGpuResource *font_gpu_resource_acquire(FontGpu *gpu) {
    const u32 frame = rhi_frame_index(gpu->device);
    if (gpu->frame_valid && frame != gpu->last_frame) {
        for (u32 i = 0u; i < FONT_GPU_RESOURCE_SLOTS; ++i) {
            FontGpuResource *resource = &gpu->resources[i];
            if (!resource->used) continue;
            if (resource->age < 3u) ++resource->age;
            if (resource->age > 2u) font_gpu_resource_release(gpu, resource);
        }
    }
    gpu->last_frame = frame;
    gpu->frame_valid = true;
    for (u32 i = 0u; i < FONT_GPU_RESOURCE_SLOTS; ++i) {
        if (!gpu->resources[i].used) return &gpu->resources[i];
    }
    return NULL;
}

static i32 font_gpu_blend_index(i32 src, i32 dst) {
    if (src < FONT_BLSRC_ZERO || src > FONT_BLSRC_ONEMINUSDSTALPHA ||
        dst < FONT_BLDST_ZERO || dst > FONT_BLDST_ONEMINUSDSTALPHA || (dst & 0xf) != 0) {
        return -1;
    }
    return (src - 1) * 8 + (dst >> 4) - 1;
}

static RHIBlendFactor font_gpu_factor(i32 flag, bool destination) {
    if (!destination) {
        switch (flag) {
        case FONT_BLSRC_ZERO: return RHI_BLEND_ZERO;
        case FONT_BLSRC_ONE: return RHI_BLEND_ONE;
        case FONT_BLSRC_DSTCOL: return RHI_BLEND_DST_COLOR;
        case FONT_BLSRC_ONEMINUSDSTCOL: return RHI_BLEND_ONE_MINUS_DST_COLOR;
        case FONT_BLSRC_SRCALPHA: return RHI_BLEND_SRC_ALPHA;
        case FONT_BLSRC_ONEMINUSSRCALPHA: return RHI_BLEND_ONE_MINUS_SRC_ALPHA;
        case FONT_BLSRC_DSTALPHA: return RHI_BLEND_DST_ALPHA;
        case FONT_BLSRC_ONEMINUSDSTALPHA: return RHI_BLEND_ONE_MINUS_DST_ALPHA;
        default: return RHI_BLEND_DEFAULT;
        }
    }
    switch (flag) {
    case FONT_BLDST_ZERO: return RHI_BLEND_ZERO;
    case FONT_BLDST_ONE: return RHI_BLEND_ONE;
    case FONT_BLDST_SRCCOL: return RHI_BLEND_SRC_COLOR;
    case FONT_BLDST_ONEMINUSSRCCOL: return RHI_BLEND_ONE_MINUS_SRC_COLOR;
    case FONT_BLDST_SRCALPHA: return RHI_BLEND_SRC_ALPHA;
    case FONT_BLDST_ONEMINUSSRCALPHA: return RHI_BLEND_ONE_MINUS_SRC_ALPHA;
    case FONT_BLDST_DSTALPHA: return RHI_BLEND_DST_ALPHA;
    case FONT_BLDST_ONEMINUSDSTALPHA: return RHI_BLEND_ONE_MINUS_DST_ALPHA;
    default: return RHI_BLEND_DEFAULT;
    }
}

static bool font_gpu_shaders(FontGpu *gpu) {
    if (rhi_handle_valid(gpu->vertex_shader) && rhi_handle_valid(gpu->fragment_shader)) {
        return true;
    }
    RHICapabilities caps;
    char vertex_path[96], fragment_path[96];
    if (!rhi_device_get_capabilities(gpu->device, &caps) ||
        !shader_variant_path("shaders/font.vert", (RHIShaderVariant)caps.shader_variant,
                             vertex_path, sizeof(vertex_path)) ||
        !shader_variant_path("shaders/font.frag", (RHIShaderVariant)caps.shader_variant,
                             fragment_path, sizeof(fragment_path))) {
        return false;
    }
    if (!rhi_handle_valid(gpu->vertex_shader)) {
        gpu->vertex_shader = rhi_shader_create_path(gpu->device, vertex_path, false);
        if (!rhi_handle_valid(gpu->vertex_shader)) return false;
    }
    if (!rhi_handle_valid(gpu->fragment_shader)) {
        gpu->fragment_shader = rhi_shader_create_path(gpu->device, fragment_path, true);
        if (!rhi_handle_valid(gpu->fragment_shader)) return false;
    }
    return true;
}

static bool font_gpu_pipeline(FontGpu *gpu, u32 index) {
    if (index >= 64u) return false;
    if (rhi_handle_valid(gpu->pipelines[index])) return true;
    if (!font_gpu_shaders(gpu)) return false;
    RHIPipelineDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.vert = gpu->vertex_shader;
    desc.frag = gpu->fragment_shader;
    desc.vertex_stride = (u32)sizeof(FontGpuVertex);
    desc.uses_textures = true;
    desc.depth_write_disable = true;
    desc.disable_culling = true;
    desc.alpha_blend = true;
    desc.font_vertex = true;
    desc.blend_src = font_gpu_factor((i32)(index / 8u + 1u), false);
    desc.blend_dst = font_gpu_factor((i32)((index % 8u + 1u) * 0x10), true);
    gpu->pipelines[index] = rhi_pipeline_create(gpu->device, &desc);
    return rhi_handle_valid(gpu->pipelines[index]);
}

static bool font_gpu_quad_vertices(const FontQuad *quad, f32 width, f32 height,
                                   FontGpuVertex out[6]);

static bool font_gpu_texture(FontGpu *gpu, FontGpuResource *resource,
                             const u8 *coverage, u32 width, u32 height) {
    const usize texel_count = (usize)width * (usize)height;
    const usize size = texel_count * 4u;
    resource->rgba = (u8 *)malloc(size);
    if (!resource->rgba) return false;
    for (usize i = 0u; i < texel_count; ++i) {
        resource->rgba[i * 4u + 0u] = 255u;
        resource->rgba[i * 4u + 1u] = 255u;
        resource->rgba[i * 4u + 2u] = 255u;
        resource->rgba[i * 4u + 3u] = coverage[i];
    }
    RHITextureDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.width = width;
    desc.height = height;
    desc.format = RHI_FORMAT_R8G8B8A8_UNORM;
    desc.mip_levels = 1u;
    desc.data = resource->rgba;
    resource->texture = rhi_texture_create(gpu->device, &desc);
    return rhi_handle_valid(resource->texture);
}

static bool font_gpu_vertices(FontGpu *gpu, FontGpuResource *resource,
                              const FontQuad *quads, u32 quad_count,
                              f32 width, f32 height) {
    const usize size = (usize)quad_count * 6u * sizeof(FontGpuVertex);
    resource->vertices = (FontGpuVertex *)malloc(size);
    if (!resource->vertices) return false;
    for (u32 i = 0u; i < quad_count; ++i) {
        if (!font_gpu_quad_vertices(&quads[i], width, height,
                                    &resource->vertices[(usize)i * 6u])) {
            return false;
        }
    }
    RHIBufferDesc desc;
    memset(&desc, 0, sizeof(desc));
    desc.usage = RHI_BUFFER_USAGE_VERTEX;
    desc.size = size;
    desc.initial_data = resource->vertices;
    resource->vertex_buffer = rhi_buffer_create(gpu->device, &desc);
    return rhi_handle_valid(resource->vertex_buffer);
}

static bool font_gpu_quad_vertices(const FontQuad *quad, f32 width, f32 height,
                                   FontGpuVertex out[6]) {
    const f32 x0 = quad->x0 / width * 2.0f - 1.0f;
    const f32 x1 = quad->x1 / width * 2.0f - 1.0f;
    const f32 y0 = 1.0f - quad->y0 / height * 2.0f;
    const f32 y1 = 1.0f - quad->y1 / height * 2.0f;
    if (!isfinite(x0) || !isfinite(x1) || !isfinite(y0) || !isfinite(y1)) return false;
    const f32 r = (f32)quad->r / 255.0f;
    const f32 g = (f32)quad->g / 255.0f;
    const f32 b = (f32)quad->b / 255.0f;
    const f32 a = (f32)quad->a / 255.0f;
    out[0] = (FontGpuVertex){x0, y0, quad->u0, quad->v0, r, g, b, a};
    out[1] = (FontGpuVertex){x1, y0, quad->u1, quad->v0, r, g, b, a};
    out[2] = (FontGpuVertex){x0, y1, quad->u0, quad->v1, r, g, b, a};
    out[3] = (FontGpuVertex){x1, y0, quad->u1, quad->v0, r, g, b, a};
    out[4] = (FontGpuVertex){x1, y1, quad->u1, quad->v1, r, g, b, a};
    out[5] = (FontGpuVertex){x0, y1, quad->u0, quad->v1, r, g, b, a};
    return true;
}

bool font_gpu_draw(FontGpu *gpu, RHICmdBuffer *cmd,
                   const u8 *coverage, u32 texture_width, u32 texture_height,
                   const FontQuad *quads, u32 quad_count,
                   u32 viewport_width, u32 viewport_height) {
    if (!gpu || !cmd) return false;
    if (quad_count == 0u) return true;
    if (!gpu->device || !coverage || !quads || texture_width == 0u || texture_height == 0u ||
        viewport_width == 0u || viewport_height == 0u ||
        texture_width > RHI_MAX_DRAWABLE_DIMENSION ||
        texture_height > RHI_MAX_DRAWABLE_DIMENSION ||
        viewport_width > RHI_MAX_DRAWABLE_DIMENSION ||
        viewport_height > RHI_MAX_DRAWABLE_DIMENSION ||
        quad_count > UINT32_MAX / 6u) {
        return false;
    }
#if SIZE_MAX <= UINT32_MAX
    if ((usize)quad_count > SIZE_MAX / (6u * sizeof(FontGpuVertex))) return false;
#endif
    for (u32 i = 0u; i < quad_count; ++i) {
        const FontQuad *q = &quads[i];
        FontGpuVertex validated[6];
        if (!isfinite(q->x0) || !isfinite(q->y0) || !isfinite(q->x1) || !isfinite(q->y1) ||
            !isfinite(q->u0) || !isfinite(q->v0) || !isfinite(q->u1) || !isfinite(q->v1) ||
            font_gpu_blend_index(q->blend_src, q->blend_dst) < 0 ||
            !font_gpu_quad_vertices(q, (f32)viewport_width, (f32)viewport_height, validated)) {
            return false;
        }
    }
    for (u32 i = 0u; i < quad_count; ++i) {
        const u32 index = (u32)font_gpu_blend_index(quads[i].blend_src, quads[i].blend_dst);
        if (!font_gpu_pipeline(gpu, index)) return false;
    }
    FontGpuResource *resource = font_gpu_resource_acquire(gpu);
    if (!resource) return false;
    if (!font_gpu_texture(gpu, resource, coverage, texture_width, texture_height) ||
        !font_gpu_vertices(gpu, resource, quads, quad_count,
                           (f32)viewport_width, (f32)viewport_height)) {
        font_gpu_resource_release(gpu, resource);
        return false;
    }
    resource->age = 0u;
    resource->used = true;
    rhi_cmd_set_viewport(cmd, 0.0f, 0.0f, (f32)viewport_width, (f32)viewport_height, 0.0f, 1.0f);
    rhi_cmd_set_scissor(cmd, 0, 0, viewport_width, viewport_height);
    for (u32 first = 0u; first < quad_count;) {
        u32 last = first + 1u;
        while (last < quad_count && quads[last].blend_src == quads[first].blend_src &&
               quads[last].blend_dst == quads[first].blend_dst) {
            ++last;
        }
        const u32 draw_count = last - first;
        if (draw_count > UINT32_MAX / 6u) return false;
        const u32 index = (u32)font_gpu_blend_index(quads[first].blend_src,
                                                    quads[first].blend_dst);
        rhi_cmd_bind_pipeline(cmd, gpu->pipelines[index]);
        rhi_cmd_bind_texture(cmd, resource->texture, gpu->sampler, 0u);
        rhi_cmd_bind_vertex_buffer(cmd, resource->vertex_buffer,
                                   (usize)first * 6u * sizeof(FontGpuVertex));
        rhi_cmd_draw_base(cmd, draw_count * 6u, 1u, 0u);
        first = last;
    }
    return true;
}
